/*
 * apress_cli.c - acuens-press, the headless publishing command (no GUI library at all).
 *
 *   acuens-press build <input.md> -o <out.pdf|out.epub> [--format pdf|epub] [--theme paper|print|dark]
 *                [--page A4|A5|Letter|16:9] [--font FILE] [--mono FILE] [--deterministic] [--json]
 *                [--embed-fonts] [--no-cover] [--identifier STR] [--publisher STR]   (EPUB 3.3, 1.1)
 *   acuens-press render <input.md> -o <dir> [--dpi 150] [--pages 1-5] [--theme ...] [--page ...]
 *                [--font FILE] [--mono FILE]
 *   acuens-press inspect <input.md> [--json] [--theme ...] [--page ...] [--font FILE] [--mono FILE]
 *   acuens-press --selftest | --bench [--pages N] [--json] [--gate-ms N] [--gate-mib N] [--gate-epub-ms N] | --version | --help
 *
 * Exit codes: 0 success; 1 input / output, font or layout failure; 2 a bad command line (every
 * command refuses options it does not know). JSON (build and inspect): RFC 8259, schema
 * "acuens-press/1". On Windows the arguments arrive as UTF-8 through wmain and the console gets
 * UTF-16, so Chinese file names and titles work everywhere.
 */
#include "apress_internal.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#endif

/* ---------------------------------------------------------------- output */

APRESS_COLD static void out_bytes(FILE *f, const char *s, size_t n) {
#if defined(_WIN32)
    HANDLE h = GetStdHandle(f == stderr ? STD_ERROR_HANDLE : STD_OUTPUT_HANDLE);
    DWORD mode;
    if (h != INVALID_HANDLE_VALUE && GetConsoleMode(h, &mode)) {
        int wn = MultiByteToWideChar(CP_UTF8, 0, s, (int)n, NULL, 0);
        wchar_t *w = wn > 0 ? (wchar_t *)malloc(sizeof(wchar_t) * (size_t)wn) : NULL;
        if (w) {
            DWORD done;
            MultiByteToWideChar(CP_UTF8, 0, s, (int)n, w, wn);
            WriteConsoleW(h, w, (DWORD)wn, &done, NULL);
            free(w);
            return;
        }
    }
#endif
    fwrite(s, 1, n, f);
}

static void say(FILE *f, const char *fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;

APRESS_COLD static void say(FILE *f, const char *fmt, ...) {
    char buf[4096], *p = buf;
    int n;
    va_list ap;
    va_start(ap, fmt);
    n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if ((size_t)n >= sizeof buf) {
        p = (char *)malloc((size_t)n + 1);
        if (!p) return;
        va_start(ap, fmt);
        vsnprintf(p, (size_t)n + 1, fmt, ap);
        va_end(ap);
    }
    out_bytes(f, p, (size_t)n);
    if (p != buf) free(p);
}

/* a JSON string: quotes, backslashes and controls escaped, invalid UTF-8 replaced */
typedef struct jbuf {
    char *p;
    size_t n, cap;
} jbuf;

APRESS_COLD static void jput(jbuf *j, const char *s, size_t n) {
    if (j->n + n + 1 > j->cap) {
        size_t c = j->cap ? j->cap * 2 : 4096;
        char *q;
        while (c < j->n + n + 1) c *= 2;
        q = (char *)realloc(j->p, c);
        if (!q) return;
        j->p = q;
        j->cap = c;
    }
    memcpy(j->p + j->n, s, n);
    j->n += n;
    j->p[j->n] = 0;
}

static void jputs(jbuf *j, const char *s) { jput(j, s, strlen(s)); }

static void jf(jbuf *j, const char *fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;

APRESS_COLD static void jf(jbuf *j, const char *fmt, ...) {
    char buf[512];
    int n;
    va_list ap;
    va_start(ap, fmt);
    n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n > 0) jput(j, buf, (size_t)n < sizeof buf ? (size_t)n : sizeof buf - 1);
}

APRESS_COLD static void jstr(jbuf *j, const char *s) {
    size_t i = 0, n = s ? strlen(s) : 0;
    uint32_t cp;
    jputs(j, "\"");
    while (apress_utf8_next(s, n, &i, &cp)) {
        char t[8];
        if (cp == '"' || cp == '\\') {
            t[0] = '\\';
            t[1] = (char)cp;
            jput(j, t, 2);
        } else if (cp < 0x20) {
            snprintf(t, sizeof t, "\\u%04x", (unsigned)cp);
            jput(j, t, 6);
        } else
            jput(j, t, (size_t)apress_utf8_put(cp, t));
    }
    jputs(j, "\"");
}

/* a number for JSON: finite, plain */
APRESS_COLD static void jnum(jbuf *j, double v) {
    char t[48];
    apress_fmt_num(t, sizeof t, v, 3);
    jput(j, t, strlen(t));
}

/* ---------------------------------------------------------------- the command line */

typedef struct args {
    const char *input, *out, *theme, *page, *font, *mono, *pages, *emoji;
    const char *styles[16];
    int cmd, json, det, dpi, bench_pages, gate_ms, gate_mib, nstyles, nosys;
    /* 1.1: EPUB */
    int format, embed, nocover, gate_epub_ms, epub_only; /* format: -1 by the output's name, 0 PDF, 1 EPUB */
    const char *identifier, *publisher;
} args;

/* the commands (the first four take options), the options, and those each command takes: one bit
 * per option, in the order of OPTS */
enum { C_BUILD, C_RENDER, C_INSPECT, C_BENCH, C_VERSION, C_HELP, C_H, C_SELFTEST };
static const char CMDS[] = " build render inspect --bench --version --help -h --selftest ";
static const char OPTS[] = " -o --output --theme --page --font --mono --json --deterministic --dpi --pages --gate-ms --gate-mib --emoji-font --style "
                           "--no-system-fonts --format --embed-fonts --no-cover --identifier --publisher --gate-epub-ms ";
static const unsigned long TAKES[4] = {0xFF0FFul, 0x733Ful, 0x707Cul, 0x100E40ul};

APRESS_COLD static int usage(FILE *f, int rc) {
    say(f, "acuens-press %s - Markdown+ books to true vector PDF 1.7 and EPUB 3.3, pure C99\n\n"
           "usage:\n"
           "  acuens-press build <input.md> -o <out.pdf> [--theme paper|print|dark] [--page A4|A5|Letter|16:9]\n"
           "               [--font FILE] [--mono FILE] [--emoji-font FILE] [--style FILE.css]... [--no-system-fonts]\n"
           "               [--deterministic] [--json]\n"
           "  acuens-press build <input.md> -o <out.epub> [--format pdf|epub] [--embed-fonts] [--no-cover] [--identifier S]\n"
           "               [--publisher S] and the PDF build's options: the book as EPUB 3.3\n"
           "  acuens-press render <input.md> -o <dir> [--dpi 150] [--pages 1-5] [--theme T] [--page P] [--font FILE] [--mono FILE]\n"
           "               [--emoji-font FILE] [--style FILE.css]... [--no-system-fonts]\n"
           "  acuens-press inspect <input.md> [--json] [--theme T] [--page P] [--font FILE] [--mono FILE] [--emoji-font FILE]\n"
           "               [--style FILE.css]... [--no-system-fonts]\n"
           "  acuens-press --selftest | --bench [--pages N] [--json] | --version | --help\n\n"
           "Fonts: LXGW WenKai GB Screen and LXGW WenKai Mono GB Screen first, then the system's CJK and\n"
           "Latin fonts; --font and --mono (or font: and mono: in the frontmatter) choose others, --emoji-font (emoji_font:)\n"
           "the colour emoji font. --style adds a print style sheet after the frontmatter's style:.\n"
           "Exit codes: 0 success, 1 input / output or font failure, 2 a bad command line.\n",
        APRESS_VERSION);
    return rc;
}

APRESS_COLD static int bad_args(const char *msg, const char *what) {
    say(stderr, "acuens-press: %s%s%s (see acuens-press --help)\n", msg, what ? ": " : "", what ? what : "");
    return 2;
}

APRESS_COLD static int parse_args(int argc, char **argv, args *a) {
    int i;
    memset(a, 0, sizeof *a);
    a->dpi = 150;
    a->bench_pages = 100;
    a->gate_ms = 70;
    a->gate_mib = 16;
    a->gate_epub_ms = 25;
    a->format = -1;
    if (argc < 2) return bad_args("no command", NULL);
    a->cmd = apress_word_index(CMDS, argv[1], (int)strlen(argv[1]), 0);
    if (a->cmd < 0) return bad_args(argv[1][0] == '-' ? "unknown option" : "unknown command", argv[1]);
    if (a->cmd > C_BENCH) return argc > 2 ? bad_args("unexpected argument", argv[2]) : 0;
    for (i = 2; i < argc; i++) {
        const char *s = argv[i], *v = NULL;
        int o = apress_word_index(OPTS, s, (int)strlen(s), 0), g;
        char *e;
        if (o < 0 || !(TAKES[a->cmd] >> o & 1ul)) {
            if (s[0] == '-' && s[1]) return bad_args("unknown option", s);
            if (a->cmd == C_BENCH || a->input) return bad_args("unexpected argument", s);
            a->input = s;
            continue;
        }
        if (o != 6 && o != 7 && o != 14 && o != 16 && o != 17) { /* all but --json, --deterministic, --no-system-fonts, --embed-fonts, --no-cover */
            if (i + 1 >= argc) return bad_args("a value is missing after", s);
            v = argv[++i];
        }
        switch (o) {
        case 0: case 1: a->out = v; break;
        case 2:
            a->theme = v;
            if (apress_word_index(" paper print dark ", v, (int)strlen(v), 0) < 0) return bad_args("--theme is paper, print or dark", v);
            break;
        case 3: a->page = v; break;
        case 4: a->font = v; break;
        case 5: a->mono = v; break;
        case 6: a->json = 1; break;
        case 7: a->det = 1; break;
        case 12: a->emoji = v; break;
        case 13:
            if (a->nstyles >= 16) return bad_args("at most 16 --style", v);
            a->styles[a->nstyles++] = v;
            break;
        case 14: a->nosys = 1; break;
        case 15:
            if ((a->format = apress_word_index(" pdf epub ", v, (int)strlen(v), 1)) < 0) return bad_args("--format is pdf or epub", v);
            break;
        case 16: a->embed = 1, a->epub_only = 1; break;
        case 17: a->nocover = 1, a->epub_only = 1; break;
        case 18: a->identifier = v, a->epub_only = 1; break;
        case 19: a->publisher = v, a->epub_only = 1; break;
        case 8:
            g = (int)strtol(v, &e, 10);
            if (*e || g < 18 || g > 600) return bad_args("--dpi wants 18 - 600", v);
            a->dpi = g;
            break;
        case 9:
            if (a->cmd == C_RENDER) {
                a->pages = v;
                break;
            }
            a->bench_pages = atoi(v);
            if (a->bench_pages < 1 || a->bench_pages > 2000) return bad_args("--pages wants 1 - 2000", v);
            break;
        default: /* --gate-ms, --gate-mib, --gate-epub-ms */
            g = atoi(v);
            if (g < 1 || g > 100000) return bad_args("a gate wants 1 - 100000", v);
            if (o == 10) a->gate_ms = g;
            else if (o == 11) a->gate_mib = g;
            else a->gate_epub_ms = g;
        }
    }
    if (a->cmd == C_BENCH) return 0;
    if (!a->input) return bad_args("no input file", NULL);
    if (a->cmd != C_INSPECT && !a->out) return bad_args("no output (-o)", NULL);
    if (a->cmd == C_BUILD && a->format < 0) { /* the output's name: .epub (any case) an EPUB, else a PDF */
        size_t n = strlen(a->out);
        a->format = n >= 5 && a->out[n - 5] == '.' && apress_word_index(" epub ", a->out + n - 4, 4, 1) == 0;
    }
    if (a->cmd == C_BUILD && !a->format && a->epub_only) return bad_args("--embed-fonts, --no-cover, --identifier and --publisher are for EPUB output", NULL);
    return 0;
}

/* the book of the command line; NULL (the reason said) when it cannot be read or laid out */
APRESS_COLD static apress_doc *open_input(const args *a) {
    char err[512];
    apress_options o;
    apress_doc *d;
    memset(&o, 0, sizeof o);
    o.theme = a->theme;
    o.page = a->page;
    o.font_path = a->font;
    o.mono_path = a->mono;
    o.emoji_path = a->emoji;
    o.style_paths = a->styles;
    o.nstyles = a->nstyles;
    o.no_system_fonts = a->nosys;
    o.deterministic = a->det;
    if (a->det) {
        const char *e = getenv("SOURCE_DATE_EPOCH");
        if (e && *e) o.timestamp = (int64_t)strtoll(e, NULL, 10);
    }
    d = apress_open_file(a->input, &o, err, sizeof err);
    if (!d) say(stderr, "acuens-press: %s\n", err);
    return d;
}

/* format: NULL (inspect), "pdf" or "epub" (its fonts: the subsets embedded, none unless --embed-fonts) */
APRESS_COLD static void json_common(jbuf *j, apress_doc *d, const char *cmd, const char *format) {
    apress_stats st;
    int i, epub = format && format[0] == 'e', nf = epub ? d->epub.nfonts : apress_font_count(d);
    apress_get_stats(d, &st);
    jf(j, "{\n  \"schema\": \"%s\",\n  \"version\": \"%s\",\n  \"command\": \"%s\",\n", APRESS_SCHEMA, APRESS_VERSION, cmd);
    if (format) jf(j, "  \"format\": \"%s\",\n", format);
    jputs(j, "  \"title\": ");
    jstr(j, st.title);
    jf(j, ",\n  \"theme\": \"%s\",\n  \"pages\": %d,\n  \"page_size\": [", st.theme, st.pages);
    jnum(j, st.page_w);
    jputs(j, ", ");
    jnum(j, st.page_h);
    jf(j, "],\n  \"blocks\": %d,\n", st.blocks);
    if (epub) jf(j, "  \"chapters\": %d,\n  \"images\": %d,\n  \"svgs\": %d,\n", d->epub.chapters, d->epub.images, d->epub.svgs);
    jputs(j, "  \"fonts\": [");
    for (i = 0; i < nf; i++) {
        const apress_font_info *f = epub ? &d->epub.fonts[i] : apress_font_get(d, i);
        jputs(j, &",\n    {"[!i]); /* the comma from the second on */
        jf(j, "\"role\": \"%s\", \"family\": ", f->role ? f->role : "");
        jstr(j, f->family);
        if (epub) jf(j, ", \"file\": \"fonts/f%d.ttf\"", i);
        else jputs(j, ", \"path\": "), jstr(j, f->path);
        jf(j, ", \"original_bytes\": %lu, \"subset_bytes\": %lu, \"embedded_bytes\": %lu, \"glyphs\": %d}", (unsigned long)f->file_bytes,
           (unsigned long)f->subset_bytes, (unsigned long)f->embedded_bytes, f->glyphs);
    }
    jputs(j, &"\n  ],\n  \"toc\": ["[3 * !nf]); /* an empty array closes on its own line */
    for (i = 0; i < apress_toc_count(d); i++) {
        const apress_toc_entry *e = apress_toc_get(d, i);
        jputs(j, &",\n    {"[!i]);
        jf(j, "\"level\": %d, \"title\": ", e->level);
        jstr(j, e->title);
        jputs(j, ", \"id\": ");
        jstr(j, e->id);
        jf(j, ", \"page\": %d}", e->page + 1);
    }
    jputs(j, &"\n  ],\n  \"warnings\": ["[3 * !i]);
    for (i = 0; i < apress_warning_count(d); i++) {
        jputs(j, &",\n    "[!i]);
        jstr(j, apress_warning_get(d, i));
    }
    jputs(j, &"\n  ],\n"[3 * !i]);
    jputs(j, "  \"parse_ms\": ");
    jnum(j, st.parse_ms);
    jputs(j, ",\n  \"layout_ms\": ");
    jnum(j, st.layout_ms);
}

APRESS_COLD static void print_warnings(apress_doc *d) {
    int i, n = apress_warning_count(d);
    for (i = 0; i < n && i < 30; i++) say(stderr, "  warning: %s\n", apress_warning_get(d, i));
    if (n > 30) say(stderr, "  ... %d more warnings\n", n - 30);
}

APRESS_COLD static int cmd_build(const args *a) {
    double t0 = apress_os_now(), t1, t2;
    apress_doc *d = open_input(a);
    uint8_t *pdf = NULL;
    size_t n = 0;
    int i, rc;
    apress_epub_opts eo;
    if (!d) return 1;
    memset(&eo, 0, sizeof eo);
    eo.embed_fonts = a->embed, eo.no_cover = a->nocover, eo.identifier = a->identifier, eo.publisher = a->publisher;
    t1 = apress_os_now();
    rc = a->format == 1 ? apress_build_epub(d, &eo, &pdf, &n) : apress_build_pdf(d, &pdf, &n);
    if (rc) {
        say(stderr, "acuens-press: the %s could not be made\n", a->format == 1 ? "EPUB" : "PDF");
        print_warnings(d);
        apress_close(d);
        return 1;
    }
    if (apress_os_write(a->out, pdf, n)) {
        say(stderr, "acuens-press: cannot write %s\n", a->out);
        free(pdf);
        apress_close(d);
        return 1;
    }
    free(pdf);
    t2 = apress_os_now();
    if (a->json) {
        jbuf j;
        memset(&j, 0, sizeof j);
        json_common(&j, d, "build", a->format == 1 ? "epub" : "pdf");
        jputs(&j, a->format == 1 ? ",\n  \"epub_ms\": " : ",\n  \"pdf_ms\": ");
        jnum(&j, (t2 - t1) * 1000.0);
        jputs(&j, ",\n  \"build_ms\": ");
        jnum(&j, (t2 - t0) * 1000.0);
        jputs(&j, ",\n  \"input\": ");
        jstr(&j, a->input);
        jputs(&j, ",\n  \"output\": ");
        jstr(&j, a->out);
        jf(&j, ",\n  \"bytes\": %lu,\n  \"deterministic\": %s\n}\n", (unsigned long)n, a->det ? "true" : "false");
        if (j.p) out_bytes(stdout, j.p, j.n);
        free(j.p);
    } else {
        apress_stats st;
        apress_get_stats(d, &st);
        if (a->format == 1)
            say(stdout, "acuens-press: %s -> %s  EPUB 3.3: %d chapters, %d pictures, %d drawings, %lu bytes, %.0f ms\n", a->input, a->out,
                d->epub.chapters, d->epub.images, d->epub.svgs, (unsigned long)n, (t2 - t0) * 1000.0);
        else
            say(stdout, "acuens-press: %s -> %s  %d pages, %lu bytes, %.0f ms\n", a->input, a->out, st.pages, (unsigned long)n,
                (t2 - t0) * 1000.0);
        for (i = 0; i < (a->format == 1 ? d->epub.nfonts : apress_font_count(d)); i++) {
            const apress_font_info *f = a->format == 1 ? &d->epub.fonts[i] : apress_font_get(d, i);
            if (f->glyphs)
                say(stdout, "  %-8s %s: %lu B file -> %lu B subset, %lu B embedded (%d glyphs)\n", f->role, f->family,
                    (unsigned long)f->file_bytes, (unsigned long)f->subset_bytes, (unsigned long)f->embedded_bytes, f->glyphs);
        }
        print_warnings(d);
    }
    apress_close(d);
    return 0;
}

APRESS_COLD static int parse_pages(const char *s, int total, int *from, int *to) {
    char *e;
    long a, b;
    *from = 1;
    *to = total;
    if (!s) return 0;
    a = strtol(s, &e, 10);
    if (e == s || a < 1) return -1;
    if (!*e) {
        *from = *to = (int)a;
    } else if (*e == '-') {
        if (!e[1]) b = total;
        else {
            char *e2;
            b = strtol(e + 1, &e2, 10);
            if (*e2 || b < a) return -1;
        }
        *from = (int)a;
        *to = (int)(b > total ? total : b);
    } else
        return -1;
    if (*from > total) return -1;
    return 0;
}

APRESS_COLD static int cmd_render(const args *a) {
    char path[1200];
    apress_doc *d;
    int from, to, p, rc = 0, total;
    double t0 = apress_os_now();
    if (a->pages) { /* checked before any work */
        int f, t;
        if (parse_pages(a->pages, 1000000, &f, &t)) return bad_args("--pages wants N, N-M or N-", a->pages);
    }
    d = open_input(a);
    if (!d) return 1;
    total = apress_page_count(d);
    if (parse_pages(a->pages, total, &from, &to)) {
        say(stderr, "acuens-press: --pages %s: the book has %d pages\n", a->pages, total);
        apress_close(d);
        return 2;
    }
    if (apress_os_mkdir(a->out)) {
        say(stderr, "acuens-press: cannot create the folder %s\n", a->out);
        apress_close(d);
        return 1;
    }
    for (p = from; p <= to; p++) {
        uint8_t *png;
        size_t n;
        size_t ol = strlen(a->out);
        int sep = ol && (a->out[ol - 1] == '/' || a->out[ol - 1] == '\\');
        if (apress_render_png(d, p - 1, (float)a->dpi, &png, &n)) {
            say(stderr, "acuens-press: page %d could not be drawn\n", p);
            rc = 1;
            break;
        }
        snprintf(path, sizeof path, "%s%spage-%03d.png", a->out, sep ? "" : "/", p);
        if (apress_os_write(path, png, n)) {
            say(stderr, "acuens-press: cannot write %s\n", path);
            free(png);
            rc = 1;
            break;
        }
        free(png);
        say(stdout, "%s\n", path);
    }
    if (!rc) say(stdout, "acuens-press: %d pages at %d dpi in %.0f ms\n", to - from + 1, a->dpi, (apress_os_now() - t0) * 1000.0);
    print_warnings(d);
    apress_close(d);
    return rc;
}

APRESS_COLD static int cmd_inspect(const args *a) {
    apress_doc *d = open_input(a);
    int i;
    if (!d) return 1;
    if (a->json) {
        jbuf j;
        memset(&j, 0, sizeof j);
        json_common(&j, d, "inspect", NULL);
        jputs(&j, ",\n  \"input\": ");
        jstr(&j, a->input);
        jputs(&j, "\n}\n");
        if (j.p) out_bytes(stdout, j.p, j.n);
        free(j.p);
    } else {
        apress_stats st;
        apress_get_stats(d, &st);
        say(stdout, "%s\n  title    %s\n  pages    %d (%.0f x %.0f pt), theme %s\n  layout   %.1f ms parse, %.1f ms layout\n", a->input,
            st.title, st.pages, st.page_w, st.page_h, st.theme, st.parse_ms, st.layout_ms);
        for (i = 0; i < apress_font_count(d); i++) {
            const apress_font_info *f = apress_font_get(d, i);
            say(stdout, "  %-8s %s  %s  (%lu B)\n", f->role, f->family, f->path[0] ? f->path : "(memory)", (unsigned long)f->file_bytes);
        }
        for (i = 0; i < apress_toc_count(d); i++) {
            const apress_toc_entry *e = apress_toc_get(d, i);
            say(stdout, "  %*s%s  .... %d\n", (e->level - 1) * 2 + 2, "", e->title, e->page + 1);
        }
        print_warnings(d);
    }
    apress_close(d);
    return 0;
}

/* ---------------------------------------------------------------- the benchmark */

/* the sentences of the benchmark's paragraphs, four of each language between NULs */
static const char ZH[] = "排版引擎把纯文本书稿变成矢量页面，\0标点不会落在行首，\0中西文之间留出四分之一字宽，\0公式以矢量路径绘制。";
static const char EN[] = "Plain text books become vector pages. \0Every glyph is subset and mapped back to Unicode. \0"
                         "Tables repeat their header row. \0Charts are paths and text. ";

APRESS_COLD static int gen_book(jbuf *j, int sections, uint32_t seed) {
    int s, k, p;
    jputs(j, "---\ntitle: 百页压力测试 A Hundred Pages\nauthor: acuens-press --bench\ntoc: true\nnumber_headings: true\n---\n\n");
    for (s = 0; s < sections; s++) {
        jf(j, "# 第 %d 章 Chapter %d\n\n", s + 1, s + 1);
        for (p = 0; p < 6; p++) {
            for (k = 0; k < 7; k++) {
                const char *t;
                int q;
                seed = seed * 1664525u + 1013904223u;
                t = seed >> 31 ? ZH : EN;
                for (q = (int)(seed >> 8) % 4; q > 0; q--) t += strlen(t) + 1;
                jputs(j, t);
            }
            if (p == 1) jf(j, "Inline math $a^2 + b^2 = c^2$ and `code` and **bold** text.[^n%d]", s);
            jf(j, "\n\n");
            if (p == 2) {
                int r;
                jf(j, "| 指标 Metric | 数值 Value | 说明 Note |\n|:--|--:|:-:|\n");
                for (r = 0; r < 14; r++) jf(j, "| 行 %d row | %d.%02d | 第 %d 项 |\n", r + 1, (r * 37 + s) % 1000, r * 7 % 100, r);
                jf(j, "\n");
            }
            if (p == 3) jf(j, "$$\n\\frac{\\partial V}{\\partial t} + \\frac{1}{2}\\sigma^2 S^2 \\frac{\\partial^2 V}{\\partial S^2} = rV\n$$\n\n");
            if (p == 4 && s % 2 == 0)
                jf(j, "::: chart\ntype: line\ntitle: Series %d\nx: 1, 2, 3, 4, 5, 6\nseries \"A\" #A84C12: %d, 3, 5, 2, 6, 4\nseries \"B\" #1F5E4B: 2, 4, 1, 5, 3, %d\n:::\n\n",
                   s, s % 7, s % 5);
            if (p == 5 && s % 3 == 0) jf(j, "```c\nint add(int a, int b) { return a + b; } /* section %d */\n```\n\n", s);
        }
        jf(j, "[^n%d]: 第 %d 章的脚注 A footnote.\n\n", s, s + 1);
    }
    return j->p ? 0 : -1;
}

/* five times in order (the median third) */
APRESS_COLD static void sort5(double *t) {
    int x, y;
    for (x = 1; x < 5; x++)
        for (y = x; y > 0 && t[y - 1] > t[y]; y--) {
            double z = t[y];
            t[y] = t[y - 1];
            t[y - 1] = z;
        }
}

APRESS_COLD static int cmd_bench(const args *a) {
    char err[512];
    jbuf book;
    apress_options o;
    apress_doc *d = NULL;
    int sections = 30, pages = 0, tries, r;
    double best = 1e30, times[5], et[5];
    int pass;
    size_t bytes = 0, rss, ebytes = 0;
    memset(&o, 0, sizeof o);
    o.deterministic = 1;
    /* calibration: the number of sections that makes the pages asked for */
    for (tries = 0;; tries++) { /* (the seventh: the last count, not measured again) */
        memset(&book, 0, sizeof book);
        if (gen_book(&book, sections, 7)) return 1;
        if (tries == 6) break;
        d = apress_open_memory(book.p, book.n, &o, err, sizeof err);
        if (!d) {
            say(stderr, "acuens-press --bench: %s\n", err);
            free(book.p);
            return 1;
        }
        pages = apress_page_count(d);
        apress_close(d);
        d = NULL;
        if (pages >= a->bench_pages && pages <= a->bench_pages + 3) break;
        free(book.p);
        sections = (int)((double)sections * (double)a->bench_pages / (double)(pages ? pages : 1) + 0.5);
        if (pages < a->bench_pages) sections++;
        if (sections < 1) sections = 1;
    }
    /* five builds: open (parse, fonts, layout, pages) and the whole PDF in memory */
    for (r = 0; r < 5; r++) {
        uint8_t *pdf = NULL;
        double t0 = apress_os_now();
        d = apress_open_memory(book.p, book.n, &o, err, sizeof err);
        if (!d || apress_build_pdf(d, &pdf, &bytes)) {
            say(stderr, "acuens-press --bench: %s\n", d ? "the PDF failed" : err);
            apress_close(d);
            free(book.p);
            return 1;
        }
        times[r] = (apress_os_now() - t0) * 1000.0;
        if (times[r] < best) best = times[r];
        pages = apress_page_count(d);
        free(pdf);
        { /* 1.1: the EPUB of the same laid-out book (embed_fonts 0, no_cover 1) */
            apress_epub_opts eo;
            uint8_t *ep = NULL;
            memset(&eo, 0, sizeof eo);
            eo.no_cover = 1;
            t0 = apress_os_now();
            if (apress_build_epub(d, &eo, &ep, &ebytes)) {
                say(stderr, "acuens-press --bench: the EPUB failed\n");
                apress_close(d);
                free(book.p);
                return 1;
            }
            et[r] = (apress_os_now() - t0) * 1000.0;
            free(ep);
        }
        apress_close(d);
    }
    {
        double t[5];
        memcpy(t, times, sizeof t);
        sort5(t);
        sort5(et);
        rss = apress_os_peak_rss();
        pass = t[2] < (double)a->gate_ms && rss < ((size_t)a->gate_mib << 20) && et[2] <= (double)a->gate_epub_ms;
        if (a->json) {
            say(stdout,
                "{\n  \"schema\": \"%s\",\n  \"version\": \"%s\",\n  \"command\": \"bench\",\n  \"pages\": %d,\n  \"markdown_bytes\": %lu,\n"
                "  \"pdf_bytes\": %lu,\n  \"median_ms\": %.1f,\n  \"best_ms\": %.1f,\n  \"peak_rss_bytes\": %lu,\n"
                "  \"gate_ms\": %d,\n  \"gate_rss_bytes\": %lu,\n  \"epub_bytes\": %lu,\n  \"epub_median_ms\": %.1f,\n"
                "  \"gate_epub_ms\": %d,\n  \"pass\": %s\n}\n",
                APRESS_SCHEMA, APRESS_VERSION, pages, (unsigned long)book.n, (unsigned long)bytes, t[2], best, (unsigned long)rss,
                a->gate_ms, (unsigned long)a->gate_mib << 20, (unsigned long)ebytes, et[2], a->gate_epub_ms, pass ? "true" : "false");
        } else {
            say(stdout,
                "bench: %d pages (%lu B of Markdown+: text, tables, formulas, charts, code, notes, contents)\n"
                "bench: parse + layout + PDF %lu B: median %.1f ms, best %.1f ms (5 runs); peak memory %.1f MiB\n"
                "bench: EPUB 3.3 of the laid-out book %lu B (no cover, the reader's fonts): median %.1f ms, best %.1f ms (5 runs)\n"
                "bench: gates < %d ms, < %d MiB, EPUB <= %d ms: %s\n",
                pages, (unsigned long)book.n, (unsigned long)bytes, t[2], best, (double)rss / 1048576.0, (unsigned long)ebytes, et[2], et[0],
                a->gate_ms, a->gate_mib, a->gate_epub_ms, pass ? "PASS" : "FAIL");
        }
        free(book.p);
        return pass ? 0 : 1;
    }
}

/* ---------------------------------------------------------------- main */

APRESS_COLD static int run(int argc, char **argv) {
    args a;
    int rc = parse_args(argc, argv, &a);
    if (rc) return rc;
    if (a.cmd == C_VERSION) {
        say(stdout, "acuens-press %s\n", APRESS_VERSION);
        return 0;
    }
    if (a.cmd == C_HELP || a.cmd == C_H) return usage(stdout, 0);
    if (a.cmd == C_SELFTEST) {
        char rep[2048];
        int r = apress_selftest(rep, sizeof rep);
        say(r ? stderr : stdout, "acuens-press --selftest: %s\n", rep);
        return r ? 1 : 0;
    }
    if (a.cmd == C_BENCH) return cmd_bench(&a);
    if (a.cmd == C_BUILD) return cmd_build(&a);
    if (a.cmd == C_RENDER) return cmd_render(&a);
    return cmd_inspect(&a);
}

#if defined(_WIN32)
int wmain(int argc, wchar_t **wargv) {
    char **argv = (char **)calloc((size_t)argc + 1, sizeof(char *));
    int i, rc;
    if (!argv) return 1;
    for (i = 0; i < argc; i++) {
        int n = WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, NULL, 0, NULL, NULL);
        argv[i] = (char *)malloc(n > 0 ? (size_t)n : 1);
        if (!argv[i]) return 1;
        if (n <= 0) argv[i][0] = 0;
        else WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, argv[i], n, NULL, NULL);
    }
    rc = run(argc, argv);
    for (i = 0; i < argc; i++) free(argv[i]);
    free(argv);
    return rc;
}
#else
int main(int argc, char **argv) { return run(argc, argv); }
#endif
