/*
 * apress_os.c - the engine's thin platform layer: files by UTF-8 name on every system (wide
 * calls on Windows), read-only memory maps for fonts (a 25 MB font costs only the pages its
 * drawn glyphs touch), a monotonic clock, the peak resident memory, modification times (the
 * studio's hot reload) and the system's fonts, found once per process: LXGW WenKai GB Screen
 * and its monospace sibling first, then the usual CJK, Latin and symbol fonts of Windows,
 * Linux (XDG_DATA_HOME included) and macOS. Only TrueType (glyf) fonts are taken.
 *
 * No _GNU_SOURCE: POSIX 2008 only, so that Linux builds need no glibc newer than 2.34.
 */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "apress_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define PSAPI_VERSION 2
#include <windows.h>
#include <psapi.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#endif

/* ---------------------------------------------------------------- files */

#if defined(_WIN32)
APRESS_COLD static int widen(const char *s, wchar_t *w, int cap) { return MultiByteToWideChar(CP_UTF8, 0, s, -1, w, cap) > 0 ? 0 : -1; }

APRESS_COLD static FILE *open_utf8(const char *path, const wchar_t *mode) {
    wchar_t w[1024];
    if (widen(path, w, 1024)) return NULL;
    return _wfopen(w, mode);
}
#else
APRESS_COLD static FILE *open_utf8(const char *path, const char *mode) { return fopen(path, mode); }
#endif

APRESS_COLD int apress_os_read(const char *path, uint8_t **data, size_t *size, size_t max) {
    FILE *f;
    long n = 0;
    uint8_t *p;
    *data = NULL;
    *size = 0;
#if defined(_WIN32)
    f = open_utf8(path, L"rb");
#else
    f = open_utf8(path, "rb");
#endif
    if (!f) return -1;
    if (fseek(f, 0, SEEK_END) || (n = ftell(f)) < 0 || (size_t)n > max || fseek(f, 0, SEEK_SET)) {
        int big = !ferror(f) && (n < 0 || (size_t)n > max); /* the end found: larger than max (or than a long) */
        fclose(f);
        return big ? -2 : -1;
    }
    p = (uint8_t *)malloc((size_t)n + 1);
    if (!p || fread(p, 1, (size_t)n, f) != (size_t)n) {
        free(p);
        fclose(f);
        return -1;
    }
    fclose(f);
    p[n] = 0;
    *data = p;
    *size = (size_t)n;
    return 0;
}

APRESS_COLD int apress_os_write(const char *path, const void *data, size_t n) {
    FILE *f;
    int rc;
#if defined(_WIN32)
    f = open_utf8(path, L"wb");
#else
    f = open_utf8(path, "wb");
#endif
    if (!f) return -1;
    rc = fwrite(data, 1, n, f) == n ? 0 : -1;
    if (fclose(f)) rc = -1;
    return rc;
}

APRESS_COLD int apress_os_map(const char *path, apress_file *out) {
    memset(out, 0, sizeof *out);
#if defined(_WIN32)
    {
        wchar_t w[1024];
        HANDLE fh, mh;
        LARGE_INTEGER sz;
        void *view;
        if (widen(path, w, 1024)) return -1;
        fh = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (fh == INVALID_HANDLE_VALUE) return -1;
        if (!GetFileSizeEx(fh, &sz) || sz.QuadPart <= 0 || sz.QuadPart > ((LONGLONG)1 << 30)) {
            CloseHandle(fh);
            return -1;
        }
        mh = CreateFileMappingW(fh, NULL, PAGE_READONLY, 0, 0, NULL);
        CloseHandle(fh);
        if (!mh) return -1;
        view = MapViewOfFile(mh, FILE_MAP_READ, 0, 0, 0);
        CloseHandle(mh); /* the view keeps the mapping */
        if (!view) return -1;
        out->data = (uint8_t *)view;
        out->size = (size_t)sz.QuadPart;
        out->handle = view;
        return 0;
    }
#else
    {
        int fd = open(path, O_RDONLY);
        struct stat st;
        void *p;
        if (fd < 0) return -1;
        if (fstat(fd, &st) || st.st_size <= 0 || (long long)st.st_size > ((long long)1 << 30)) {
            close(fd);
            return -1;
        }
        p = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
        close(fd);
        if (p == MAP_FAILED) { /* no maps here: read it */
            return apress_os_read(path, &out->data, &out->size, (size_t)1 << 30);
        }
        out->data = (uint8_t *)p;
        out->size = (size_t)st.st_size;
        out->handle = p;
        return 0;
    }
#endif
}

APRESS_COLD void apress_os_unmap(apress_file *f) {
    if (!f->data) return;
#if defined(_WIN32)
    if (f->handle) UnmapViewOfFile(f->handle);
    else free(f->data);
#else
    if (f->handle) munmap(f->handle, f->size);
    else free(f->data);
#endif
    memset(f, 0, sizeof *f);
}

APRESS_COLD int apress_os_mkdir(const char *path) {
#if defined(_WIN32)
    wchar_t w[1024];
    DWORD a;
    if (widen(path, w, 1024)) return -1;
    if (CreateDirectoryW(w, NULL)) return 0;
    a = GetFileAttributesW(w);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) ? 0 : -1;
#else
    struct stat st;
    if (!mkdir(path, 0755)) return 0;
    return !stat(path, &st) && S_ISDIR(st.st_mode) ? 0 : -1;
#endif
}

APRESS_COLD int apress_os_is_dir(const char *path) {
#if defined(_WIN32)
    wchar_t w[1024];
    DWORD a;
    if (widen(path, w, 1024)) return 0;
    a = GetFileAttributesW(w);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
#else
    struct stat st;
    return !stat(path, &st) && S_ISDIR(st.st_mode);
#endif
}

APRESS_COLD int64_t apress_os_mtime(const char *path) {
#if defined(_WIN32)
    wchar_t w[1024];
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (widen(path, w, 1024) || !GetFileAttributesExW(w, GetFileExInfoStandard, &a)) return -1;
    return (int64_t)((uint64_t)a.ftLastWriteTime.dwHighDateTime << 32 | a.ftLastWriteTime.dwLowDateTime) ^
           ((int64_t)a.nFileSizeLow << 1);
#else
    struct stat st;
    if (stat(path, &st)) return -1;
    return (int64_t)st.st_mtime * 1000000000LL + (int64_t)st.st_size;
#endif
}

APRESS_COLD double apress_os_now(void) {
#if defined(_WIN32)
    static LARGE_INTEGER freq;
    LARGE_INTEGER c;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)freq.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
#endif
}

APRESS_COLD size_t apress_os_peak_rss(void) {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS pm;
    memset(&pm, 0, sizeof pm);
    pm.cb = sizeof pm;
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pm, sizeof pm)) return (size_t)pm.PeakWorkingSetSize;
    return 0;
#else
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru)) return 0;
#if defined(__APPLE__)
    return (size_t)ru.ru_maxrss;
#else
    return (size_t)ru.ru_maxrss * 1024u;
#endif
#endif
}

APRESS_COLD void apress_os_dirname(const char *path, char *out, size_t cap) {
    const char *cut = NULL, *p;
    size_t n;
    for (p = path; *p; p++)
        if (*p == '/' || *p == '\\') cut = p;
    n = cut ? (size_t)(cut - path) + 1 : 0;
    if (n >= cap) n = 0;
    memcpy(out, path, n);
    out[n] = 0;
}

/* ---------------------------------------------------------------- the system's fonts */

#define MAX_FONT_FILES 6000

typedef struct ffile {
    char *name; /* the file name, lower case */
    char *path;
} ffile;

static ffile *g_files;
static int g_nfiles = -1;

APRESS_COLD static void lower(char *s) {
    for (; *s; s++)
        if (*s >= 'A' && *s <= 'Z') *s = (char)(*s + 32);
}

APRESS_COLD static int font_ext(const char *n) {
    size_t l = strlen(n);
    if (l < 5) return 0;
    n += l - 4;
    return (n[0] == '.' && (n[1] == 't' || n[1] == 'T') && (n[2] == 't' || n[2] == 'T') &&
            (n[3] == 'f' || n[3] == 'F' || n[3] == 'c' || n[3] == 'C'));
}

APRESS_COLD static void add_file(const char *dir, const char *name) {
    size_t dl = strlen(dir), nl = strlen(name);
    char *path, *nm;
    if (!g_files || g_nfiles >= MAX_FONT_FILES) return;
    path = (char *)malloc(dl + nl + 2);
    nm = (char *)malloc(nl + 1);
    if (!path || !nm) {
        free(path);
        free(nm);
        return;
    }
    memcpy(path, dir, dl);
#if defined(_WIN32)
    path[dl] = '\\';
#else
    path[dl] = '/';
#endif
    memcpy(path + dl + 1, name, nl + 1);
    memcpy(nm, name, nl + 1);
    lower(nm);
    g_files[g_nfiles].name = nm;
    g_files[g_nfiles].path = path;
    g_nfiles++;
}

APRESS_COLD static void scan(const char *dir, int depth) {
#if defined(_WIN32)
    wchar_t w[1100];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    char pat[1100];
    if (depth > 3 || strlen(dir) > 1000) return;
    snprintf(pat, sizeof pat, "%s\\*", dir);
    if (widen(pat, w, 1100)) return;
    h = FindFirstFileW(w, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        char name[520];
        if (!WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, name, sizeof name, NULL, NULL)) continue;
        if (name[0] == '.') continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            char sub[1100];
            snprintf(sub, sizeof sub, "%s\\%s", dir, name);
            scan(sub, depth + 1);
        } else if (font_ext(name))
            add_file(dir, name);
    } while (FindNextFileW(h, &fd) && g_nfiles < MAX_FONT_FILES);
    FindClose(h);
#else
    DIR *dp;
    struct dirent *e;
    if (depth > 4 || strlen(dir) > 1000) return;
    dp = opendir(dir);
    if (!dp) return;
    while ((e = readdir(dp)) != NULL && g_nfiles < MAX_FONT_FILES) {
        char sub[1100];
        struct stat st;
        if (e->d_name[0] == '.') continue;
        snprintf(sub, sizeof sub, "%s/%s", dir, e->d_name);
        if (font_ext(e->d_name)) add_file(dir, e->d_name);
        else if (!stat(sub, &st) && S_ISDIR(st.st_mode)) scan(sub, depth + 1);
    }
    closedir(dp);
#endif
}

APRESS_COLD static void scan_all(void) {
    char d[1400];
    const char *e;
    if (g_nfiles >= 0) return;
    g_nfiles = 0;
    g_files = (ffile *)calloc(MAX_FONT_FILES, sizeof(ffile));
    if (!g_files) return;
#if defined(_WIN32)
    {
        wchar_t wv[600];
        char v[1200];
        if (GetEnvironmentVariableW(L"LOCALAPPDATA", wv, 600) &&
            WideCharToMultiByte(CP_UTF8, 0, wv, -1, v, sizeof v, NULL, NULL)) {
            snprintf(d, sizeof d, "%s\\Microsoft\\Windows\\Fonts", v);
            scan(d, 0);
        }
        if (GetEnvironmentVariableW(L"WINDIR", wv, 600) && WideCharToMultiByte(CP_UTF8, 0, wv, -1, v, sizeof v, NULL, NULL)) {
            snprintf(d, sizeof d, "%s\\Fonts", v);
            scan(d, 2); /* flat */
        } else
            scan("C:\\Windows\\Fonts", 2);
    }
    (void)e;
#else
    e = getenv("XDG_DATA_HOME");
    if (e && e[0]) {
        snprintf(d, sizeof d, "%s/fonts", e);
        scan(d, 0);
    }
    e = getenv("HOME");
    if (e && e[0]) {
        snprintf(d, sizeof d, "%s/.local/share/fonts", e);
        scan(d, 0);
        snprintf(d, sizeof d, "%s/.fonts", e);
        scan(d, 0);
#if defined(__APPLE__)
        snprintf(d, sizeof d, "%s/Library/Fonts", e);
        scan(d, 0);
#endif
    }
#if defined(__APPLE__)
    scan("/Library/Fonts", 0);
    scan("/System/Library/Fonts", 0);
#else
    scan("/usr/local/share/fonts", 0);
    scan("/usr/share/fonts", 0);
#endif
#endif
}

/* a TrueType file (or collection) whose first face has glyf outlines, by its header */
APRESS_COLD static int is_truetype(const char *path, int face) {
    apress_file f;
    int ok = 0;
    if (apress_os_map(path, &f)) return 0;
    if (f.size >= 12) {
        uint32_t tag = (uint32_t)f.data[0] << 24 | (uint32_t)f.data[1] << 16 | (uint32_t)f.data[2] << 8 | f.data[3];
        if (tag == 0x00010000u || tag == 0x74727565u) ok = face == 0;
        else if (tag == 0x74746366u) { /* ttcf */
            uint32_t n = (uint32_t)f.data[8] << 24 | (uint32_t)f.data[9] << 16 | (uint32_t)f.data[10] << 8 | f.data[11];
            if ((uint32_t)face < n && 16 + 4 * (size_t)face <= f.size) {
                size_t off = (size_t)f.data[12 + 4 * face] << 24 | (size_t)f.data[13 + 4 * face] << 16 | (size_t)f.data[14 + 4 * face] << 8 |
                             f.data[15 + 4 * face];
                if (off + 4 <= f.size) {
                    uint32_t t2 = (uint32_t)f.data[off] << 24 | (uint32_t)f.data[off + 1] << 16 | (uint32_t)f.data[off + 2] << 8 | f.data[off + 3];
                    ok = t2 == 0x00010000u || t2 == 0x74727565u;
                }
            }
        }
    }
    apress_os_unmap(&f);
    return ok;
}

/* candidate font files, lower case, each followed by '|'; ":N" chooses a face of a collection.
 * LXGW WenKai first everywhere, then each system's own fonts (Linux and the rest: all of them,
 * since any may have been installed there). */
#define LXGW_BODY "lxgwwenkaigbscreen.ttf|lxgwwenkaiscreen.ttf|lxgwwenkaigb-regular.ttf|lxgwwenkai-regular.ttf|lxgwwenkailite-regular.ttf|"
#define LXGW_MONO "lxgwwenkaimonogbscreen.ttf|lxgwwenkaimonoscreen.ttf|lxgwwenkaimonogb-regular.ttf|lxgwwenkaimono-regular.ttf|" \
                  "lxgwwenkaimonolite-regular.ttf|"
#define WIN_BODY "msyh.ttc|deng.ttf|simhei.ttf|simsun.ttc|"
#define WIN_LATIN "arial.ttf|segoeui.ttf|"
#define WIN_MONO "consola.ttf|cour.ttf|courier new.ttf|"
#define WIN_FALL "seguisym.ttf|cambria.ttc:1|lxgwwenkaigbscreen.ttf|msyh.ttc|simsun.ttc|segoeui.ttf|arial.ttf|"
#define MAC_BODY "stheiti medium.ttc|stheiti light.ttc|songti.ttc|pingfang.ttc|arial unicode.ttf|"
#define MAC_LATIN "arial.ttf|sfns.ttf|"
#define MAC_MONO "menlo.ttc|sfnsmono.ttf|courier new.ttf|"
#define MAC_FALL "lxgwwenkaigbscreen.ttf|songti.ttc|stheiti medium.ttc|pingfang.ttc|arial unicode.ttf|apple symbols.ttf|sfns.ttf|arial.ttf|"
#if defined(_WIN32)
static const char BODY[] = LXGW_BODY WIN_BODY WIN_LATIN;
static const char MONO[] = LXGW_MONO WIN_MONO;
static const char FALLBACK[] = WIN_FALL;
static const char EMOJI[] = "seguiemj.ttf|";
#elif defined(__APPLE__)
static const char BODY[] = LXGW_BODY MAC_BODY MAC_LATIN;
static const char MONO[] = LXGW_MONO MAC_MONO;
static const char FALLBACK[] = MAC_FALL;
static const char EMOJI[] = "apple color emoji.ttc|seguiemj.ttf|twemoji.ttf|";
#else
static const char BODY[] = LXGW_BODY WIN_BODY "wqy-zenhei.ttc|wqy-microhei.ttc|droidsansfallbackfull.ttf|droidsansfallback.ttf|" MAC_BODY
    "dejavusans.ttf|liberationsans-regular.ttf|freesans.ttf|" WIN_LATIN "sfns.ttf|";
static const char MONO[] = LXGW_MONO "dejavusansmono.ttf|liberationmono-regular.ttf|freemono.ttf|" WIN_MONO "menlo.ttc|sfnsmono.ttf|";
static const char FALLBACK[] = "dejavusans.ttf|lxgwwenkaigbscreen.ttf|wqy-zenhei.ttc|droidsansfallbackfull.ttf|freeserif.ttf|"
                               "seguisym.ttf|cambria.ttc:1|msyh.ttc|simsun.ttc|songti.ttc|pingfang.ttc|arial unicode.ttf|"
                               "apple symbols.ttf|segoeui.ttf|arial.ttf|";
static const char EMOJI[] = "notocoloremoji.ttf|twemojicolorsvginopentype.ttf|twemoji.ttf|seguiemj.ttf|openmoji-color.ttf|";
#endif

APRESS_COLD int apress_os_font(int role, int n, char *path, size_t cap, int *face) {
    const char *list = role == 1 ? MONO : role == 2 ? FALLBACK : role == 3 ? EMOJI : BODY;
    int k, seen = 0;
    scan_all();
    while (*list) {
        const char *e = strchr(list, '|'), *c = (const char *)memchr(list, ':', (size_t)(e - list));
        size_t nl = (size_t)((c ? c : e) - list);
        int fc = c ? c[1] - '0' : 0;
        for (k = 0; k < g_nfiles; k++)
            if (strlen(g_files[k].name) == nl && !memcmp(g_files[k].name, list, nl) && is_truetype(g_files[k].path, fc)) {
                if (seen++ == n) {
                    size_t l = strlen(g_files[k].path);
                    if (l >= cap) return -1;
                    memcpy(path, g_files[k].path, l + 1);
                    *face = fc;
                    return 0;
                }
                break;
            }
        list = e + 1;
    }
    return -1;
}

