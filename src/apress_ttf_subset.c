/*
 * apress_ttf_subset.c - TrueType and TrueType collections for the PDF writer: the table
 * directory, cmap (formats 4 and 12), hhea / hmtx metrics, OS/2, post and name; glyph
 * outlines (simple and composite, followed 8 deep); the subsetter, which keeps the glyphs
 * drawn plus the components of the composite ones, renumbers them 0, 1, 2 ... in the order
 * first used, rewrites glyf / loca / hmtx / hhea / maxp / head / post and a small cmap, and
 * computes every table checksum and checkSumAdjustment; and the ToUnicode CMap that maps the
 * new glyph ids back to the text. Also the UTF-8 helpers of the boundary.
 *
 * Every offset read from a font is checked against the file: a malformed font is refused or
 * gives empty glyphs, never a read outside the data.
 *
 * Part of the stand-alone PDF boundary: only apress_core.h and the C library.
 */
#include "apress_core.h"

#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------------- UTF-8 */

int apress_utf8_next(const char *str, size_t len, size_t *i, uint32_t *cp) {
    const uint8_t *s = (const uint8_t *)str;
    size_t p = *i;
    uint32_t c, min;
    int n, k;
    if (p >= len) return 0;
    c = s[p];
    if (c < 0x80) {
        *cp = c;
        *i = p + 1;
        return 1;
    }
    if (c >= 0xC2 && c <= 0xDF) n = 1, c &= 0x1F, min = 0x80;
    else if (c >= 0xE0 && c <= 0xEF) n = 2, c &= 0x0F, min = 0x800;
    else if (c >= 0xF0 && c <= 0xF4) n = 3, c &= 0x07, min = 0x10000;
    else {
        *cp = 0xFFFD;
        *i = p + 1;
        return 1;
    }
    if (len - p <= (size_t)n) {
        *cp = 0xFFFD;
        *i = p + 1;
        return 1;
    }
    for (k = 1; k <= n; k++) {
        if ((s[p + (size_t)k] & 0xC0) != 0x80) {
            *cp = 0xFFFD;
            *i = p + 1;
            return 1;
        }
        c = (c << 6) | (s[p + (size_t)k] & 0x3F);
    }
    if (c < min || c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF)) {
        *cp = 0xFFFD;
        *i = p + 1;
        return 1;
    }
    *cp = c;
    *i = p + (size_t)n + 1;
    return 1;
}

APRESS_COLD int apress_utf8_put(uint32_t cp, char out[4]) {
    if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

int apress_is_wide(uint32_t cp) {
    return (cp >= 0x1100 && cp <= 0x115F) || (cp >= 0x2E80 && cp <= 0x303E) || (cp >= 0x3041 && cp <= 0x33FF) ||
           (cp >= 0x3400 && cp <= 0x4DBF) || (cp >= 0x4E00 && cp <= 0x9FFF) || (cp >= 0xA000 && cp <= 0xA4CF) ||
           (cp >= 0xAC00 && cp <= 0xD7A3) || (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0xFE30 && cp <= 0xFE4F) ||
           (cp >= 0xFF00 && cp <= 0xFF60) || (cp >= 0xFFE0 && cp <= 0xFFE6) || (cp >= 0x20000 && cp <= 0x3FFFD);
}

int apress_is_invisible(uint32_t cp) {
    return cp < 0x20 || (cp >= 0x7F && cp <= 0x9F) || cp == 0xAD || (cp >= 0x200B && cp <= 0x200F) ||
           (cp >= 0x2028 && cp <= 0x202E) || (cp >= 0x2060 && cp <= 0x2064) || (cp >= 0xFE00 && cp <= 0xFE0F) ||
           cp == 0xFEFF || (cp >= 0xE0100 && cp <= 0xE01EF);
}

/* ---------------------------------------------------------------- reading */

static unsigned u16(const uint8_t *p) { return (unsigned)p[0] << 8 | p[1]; }
static int s16(const uint8_t *p) {
    int v = (int)u16(p);
    return v >= 32768 ? v - 65536 : v;
}
static uint32_t u32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
APRESS_COLD static void w16(uint8_t *p, unsigned v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}
APRESS_COLD static void w32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

#define TAG(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))
#define MAX_TABLES 64

typedef struct ttab {
    uint32_t tag, off, len;
} ttab;

struct apress_ttf {
    const uint8_t *data;
    size_t size;
    ttab t[MAX_TABLES];
    int ntab;
    const uint8_t *head, *hhea, *maxp, *hmtx, *loca, *glyf, *os2, *post;
    uint32_t hmtx_len, loca_len, glyf_len, os2_len, post_len, maxp_len;
    int loca_long, num_glyphs, num_hmetrics;
    uint16_t *bmp;                 /* the Basic Multilingual Plane: code point -> glyph */
    const uint8_t *groups;         /* cmap format 12 groups, for the code points beyond it */
    uint32_t ngroups;
    int symbol;                    /* a (3, 0) symbol cmap: U+F000 + code */
    apress_ttf_info info;
    /* colour (R5): COLR's version 0 records (version 1 starts with them) and CPAL's first palette; pictures in CBLC /
     * CBDT or sbix. Each checked at open: a table that does not hold together is left out (the font stays usable) */
    const uint8_t *colr, *cpal, *cblc, *cbdt, *sbix;
    uint32_t colr_len, cpal_len, cblc_len, cbdt_len, sbix_len;
    /* COLR version 1 (R6): the BaseGlyphList, LayerList and ClipList within the table (0: none), their counts */
    uint32_t bgl, ll, cl, nbg, nll;
};

APRESS_COLD static const ttab *find_tab(const apress_ttf *f, uint32_t tag) {
    int i;
    for (i = 0; i < f->ntab; i++)
        if (f->t[i].tag == tag) return &f->t[i];
    return NULL;
}

APRESS_COLD int apress_ttf_face_count(const uint8_t *d, size_t n) {
    uint32_t v;
    if (!d || n < 12) return 0;
    v = u32(d);
    if (v == TAG('t', 't', 'c', 'f')) {
        uint32_t k = u32(d + 8);
        if (k == 0 || k > 4096 || 12 + (size_t)k * 4 > n) return 0;
        return (int)k;
    }
    return v == 0x00010000u || v == TAG('t', 'r', 'u', 'e') ? 1 : 0;
}

/* a name record (UTF-16BE or Mac Roman) as UTF-8 */
APRESS_COLD static void name_copy(const uint8_t *s, unsigned len, int utf16, char *out, size_t cap) {
    size_t o = 0;
    unsigned i;
    if (utf16) {
        for (i = 0; i + 1 < len;) {
            uint32_t c = u16(s + i);
            char b[4];
            int k, m;
            i += 2;
            if (c >= 0xD800 && c <= 0xDBFF && i + 1 < len) {
                uint32_t lo = u16(s + i);
                if (lo >= 0xDC00 && lo <= 0xDFFF) {
                    c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00);
                    i += 2;
                }
            }
            m = apress_utf8_put(c, b);
            if (o + (size_t)m >= cap) break;
            for (k = 0; k < m; k++) out[o++] = b[k];
        }
    } else {
        for (i = 0; i < len && o + 1 < cap; i++) out[o++] = s[i] < 0x80 ? (char)s[i] : '?';
    }
    out[o] = 0;
}

APRESS_COLD static void read_names(apress_ttf *f) {
    const ttab *t = find_tab(f, TAG('n', 'a', 'm', 'e'));
    const uint8_t *nm;
    unsigned count, sto, i;
    int best_fam = 99, best_ps = 99;
    if (!t || t->len < 6) return;
    nm = f->data + t->off;
    count = u16(nm + 2);
    sto = u16(nm + 4);
    if (6 + (size_t)count * 12 > t->len) return;
    for (i = 0; i < count; i++) {
        const uint8_t *r = nm + 6 + i * 12;
        unsigned plat = u16(r), enc = u16(r + 2), lang = u16(r + 4), id = u16(r + 6), len = u16(r + 8), off = u16(r + 10);
        int utf16, rank;
        if ((size_t)sto + off + len > t->len) continue;
        if (plat == 3 && (enc == 1 || enc == 10)) utf16 = 1, rank = lang == 0x0409 ? 0 : 1;
        else if (plat == 0) utf16 = 1, rank = 2;
        else if (plat == 1 && enc == 0) utf16 = 0, rank = 3;
        else continue;
        if (id == 16 || id == 1) {
            int r2 = rank * 2 + (id == 16 ? 0 : 1);
            if (r2 < best_fam) {
                best_fam = r2;
                name_copy(nm + sto + off, len, utf16, f->info.family, sizeof f->info.family);
            }
        } else if (id == 6 && rank < best_ps) {
            best_ps = rank;
            name_copy(nm + sto + off, len, utf16, f->info.psname, sizeof f->info.psname);
        }
    }
}

/* fills the BMP table and finds the format 12 groups: (3,10) > (0,4..6) > (3,1) > (0,0..3) */
APRESS_COLD static int read_cmap(apress_ttf *f) {
    const ttab *t = find_tab(f, TAG('c', 'm', 'a', 'p'));
    const uint8_t *cm, *best = NULL;
    uint32_t i, n, best_end = 0;
    int best_rank = 99;
    if (!t || t->len < 4) return -1;
    cm = f->data + t->off;
    n = u16(cm + 2);
    if (4 + (size_t)n * 8 > t->len) return -1;
    for (i = 0; i < n; i++) {
        unsigned plat = u16(cm + 4 + i * 8), enc = u16(cm + 6 + i * 8);
        uint32_t off = u32(cm + 8 + i * 8);
        unsigned fmt;
        int rank;
        if (off > t->len - 4) continue;
        fmt = u16(cm + off);
        if (fmt != 4 && fmt != 12) continue;
        if (plat == 3 && enc == 10 && fmt == 12) rank = 0;
        else if (plat == 0 && enc >= 4 && fmt == 12) rank = 1;
        else if (plat == 3 && enc == 1 && fmt == 4) rank = 2;
        else if (plat == 0 && enc <= 3 && fmt == 4) rank = 3;
        else if (plat == 3 && enc == 0 && fmt == 4) rank = 4;
        else continue;
        if (rank < best_rank) {
            best_rank = rank;
            best = cm + off;
            best_end = t->len - off;
            f->symbol = rank == 4;
        }
    }
    if (!best) return -1;
    if (u16(best) == 4) {
        unsigned seg2, segs, s;
        const uint8_t *endc, *startc, *delta, *ro;
        if (best_end < 14) return -1;
        seg2 = u16(best + 6);
        segs = seg2 / 2;
        if (14 + (size_t)seg2 * 4 + 2 > best_end) return -1;
        endc = best + 14;
        startc = endc + seg2 + 2;
        delta = startc + seg2;
        ro = delta + seg2;
        for (s = 0; s < segs; s++) {
            uint32_t e = u16(endc + s * 2), st = u16(startc + s * 2), c;
            unsigned d = u16(delta + s * 2), r = u16(ro + s * 2);
            if (st > e) continue;
            for (c = st; c <= e && c < 0xFFFF; c++) {
                unsigned g;
                if (r == 0) g = (c + d) & 0xFFFF;
                else {
                    size_t addr = (size_t)(ro - best) + s * 2 + r + 2 * (size_t)(c - st);
                    if (addr + 2 > best_end) break;
                    g = u16(best + addr);
                    if (g) g = (g + d) & 0xFFFF;
                }
                if (g && (int)g < f->num_glyphs && !f->bmp[c]) f->bmp[c] = (uint16_t)g;
            }
        }
    } else {
        uint32_t ng, k;
        if (best_end < 16) return -1;
        ng = u32(best + 12);
        if (ng > (best_end - 16) / 12) return -1;
        f->groups = best + 16;
        f->ngroups = ng;
        for (k = 0; k < ng; k++) {
            uint32_t st = u32(f->groups + k * 12), e = u32(f->groups + k * 12 + 4), g0 = u32(f->groups + k * 12 + 8), c;
            if (st > e || st > 0xFFFF) continue;
            for (c = st; c <= e && c < 0xFFFF; c++) {
                uint32_t g = g0 + (c - st);
                if (g && g < (uint32_t)f->num_glyphs && !f->bmp[c]) f->bmp[c] = (uint16_t)g;
            }
        }
    }
    return 0;
}

APRESS_COLD apress_ttf *apress_ttf_open(const uint8_t *d, size_t n, int face) {
    apress_ttf *f;
    size_t dir = 0;
    uint32_t ver, i, nt;
    const ttab *t;
    int count = apress_ttf_face_count(d, n);
    if (count <= 0 || face < 0 || face >= count) return NULL;
    if (u32(d) == TAG('t', 't', 'c', 'f')) dir = u32(d + 12 + 4 * (size_t)face);
    if (dir > n || n - dir < 12) return NULL;
    ver = u32(d + dir);
    if (ver != 0x00010000u && ver != TAG('t', 'r', 'u', 'e')) return NULL;
    nt = u16(d + dir + 4);
    if (nt == 0 || nt > MAX_TABLES || dir + 12 + (size_t)nt * 16 > n) return NULL;
    f = (apress_ttf *)calloc(1, sizeof *f);
    if (!f) return NULL;
    f->data = d;
    f->size = n;
    for (i = 0; i < nt; i++) {
        const uint8_t *e = d + dir + 12 + i * 16;
        uint32_t off = u32(e + 8), len = u32(e + 12);
        if (off > n || len > n - off) continue;
        f->t[f->ntab].tag = u32(e);
        f->t[f->ntab].off = off;
        f->t[f->ntab].len = len;
        f->ntab++;
    }
#define NEED(ptr, tg, minlen, lenvar)                                     \
    t = find_tab(f, tg);                                                  \
    if (!t || t->len < (minlen)) goto bad;                                \
    ptr = d + t->off;                                                     \
    lenvar = t->len;
    {
        uint32_t hl, hhl;
        NEED(f->head, TAG('h', 'e', 'a', 'd'), 54, hl)
        NEED(f->hhea, TAG('h', 'h', 'e', 'a'), 36, hhl)
        (void)hl;
        (void)hhl;
    }
    NEED(f->maxp, TAG('m', 'a', 'x', 'p'), 6, f->maxp_len)
    NEED(f->hmtx, TAG('h', 'm', 't', 'x'), 4, f->hmtx_len)
#undef NEED
#define OPT(ptr, tg, minlen, lenvar)                                      \
    if ((t = find_tab(f, tg)) != NULL && t->len >= (minlen)) ptr = d + t->off, lenvar = t->len;
    OPT(f->loca, TAG('l', 'o', 'c', 'a'), 4, f->loca_len)
    OPT(f->glyf, TAG('g', 'l', 'y', 'f'), 1, f->glyf_len)
    OPT(f->colr, TAG('C', 'O', 'L', 'R'), 14, f->colr_len)
    OPT(f->cpal, TAG('C', 'P', 'A', 'L'), 14, f->cpal_len)
    OPT(f->cblc, TAG('C', 'B', 'L', 'C'), 8, f->cblc_len)
    OPT(f->cbdt, TAG('C', 'B', 'D', 'T'), 4, f->cbdt_len)
    OPT(f->sbix, TAG('s', 'b', 'i', 'x'), 8, f->sbix_len)
#undef OPT
    if (!f->cblc || !f->cbdt) f->cblc = f->cbdt = NULL;
    /* outlines, or (a colour emoji font of pictures alone: Noto Color Emoji, Apple Color Emoji) pictures */
    if ((!f->loca || !f->glyf) && !f->cblc && !f->sbix) goto bad;
    if (!f->loca || !f->glyf) f->loca = f->glyf = NULL, f->loca_len = f->glyf_len = 0;
    t = find_tab(f, TAG('O', 'S', '/', '2'));
    if (t && t->len >= 78) {
        f->os2 = d + t->off;
        f->os2_len = t->len;
    }
    t = find_tab(f, TAG('p', 'o', 's', 't'));
    if (t && t->len >= 32) {
        f->post = d + t->off;
        f->post_len = t->len;
    }
    f->info.units_per_em = (int)u16(f->head + 18);
    if (f->info.units_per_em < 16 || f->info.units_per_em > 16384) goto bad;
    f->loca_long = s16(f->head + 50) != 0;
    f->num_glyphs = (int)u16(f->maxp + 4);
    f->num_hmetrics = (int)u16(f->hhea + 34);
    if (f->num_glyphs < 1 || f->num_hmetrics < 1 || f->num_hmetrics > f->num_glyphs) goto bad;
    if ((size_t)f->num_hmetrics * 4 > f->hmtx_len) goto bad;
    if (f->loca && ((size_t)f->num_glyphs + 1) * (f->loca_long ? 4u : 2u) > f->loca_len) goto bad;
    if (f->colr) { /* the base and layer records within the table; version 1's lists within it too (else left out) */
        uint32_t nb = u16(f->colr + 2), bo = u32(f->colr + 4), lo = u32(f->colr + 8), nl = u16(f->colr + 12), L = f->colr_len, b, l, c;
        if (u16(f->colr) >= 1 && L >= 26) {
            b = u32(f->colr + 14), l = u32(f->colr + 18), c = u32(f->colr + 22);
            if (b && b <= L - 4 && u32(f->colr + b) <= (L - b - 4) / 6) f->bgl = b, f->nbg = u32(f->colr + b);
            if (l && l <= L - 4 && u32(f->colr + l) <= (L - l - 4) / 4) f->ll = l, f->nll = u32(f->colr + l);
            if (c && c <= L - 5 && f->colr[c] == 1 && u32(f->colr + c + 1) <= (L - c - 5) / 7) f->cl = c;
        }
        if (bo > L || nb * 6u > L - bo || lo > L || nl * 4u > L - lo || (!nb && !f->nbg)) f->colr = NULL;
    }
    if (f->cpal) { /* palette 0: its first record and its entries within the records */
        uint32_t ne = u16(f->cpal + 2), np = u16(f->cpal + 4), nr = u16(f->cpal + 6), ro = u32(f->cpal + 8), first = u16(f->cpal + 12);
        if (!ne || !np || ro > f->cpal_len || nr * 4u > f->cpal_len - ro || first + ne > nr) f->cpal = NULL;
    }
    if (!f->cpal) f->colr = NULL;
    f->info.num_glyphs = f->num_glyphs;
    f->info.bbox[0] = s16(f->head + 36);
    f->info.bbox[1] = s16(f->head + 38);
    f->info.bbox[2] = s16(f->head + 40);
    f->info.bbox[3] = s16(f->head + 42);
    f->info.ascent = s16(f->hhea + 4);
    f->info.descent = s16(f->hhea + 6);
    f->info.line_gap = s16(f->hhea + 8);
    f->info.weight = 400;
    if (f->os2) {
        f->info.weight = (int)u16(f->os2 + 4);
        f->info.fs_type = (int)u16(f->os2 + 8);
        if ((u16(f->os2 + 62) & 0x80) || f->info.ascent <= 0) {
            f->info.ascent = s16(f->os2 + 68);
            f->info.descent = s16(f->os2 + 70);
            f->info.line_gap = s16(f->os2 + 72);
        }
        if (u16(f->os2) >= 2 && f->os2_len >= 90) {
            f->info.x_height = s16(f->os2 + 86);
            f->info.cap_height = s16(f->os2 + 88);
        }
    }
    if (f->info.ascent <= 0) f->info.ascent = f->info.units_per_em * 4 / 5;
    if (f->info.descent >= 0) f->info.descent = -(f->info.units_per_em / 5);
    if (f->info.cap_height <= 0) f->info.cap_height = f->info.units_per_em * 7 / 10;
    if (f->info.x_height <= 0) f->info.x_height = f->info.units_per_em / 2;
    if (f->post) {
        f->info.italic_angle = (int)u32(f->post + 4);
        f->info.fixed_pitch = u32(f->post + 12) != 0;
    }
    read_names(f);
    if (!f->info.psname[0]) memcpy(f->info.psname, "Font", 5);
    {
        /* PostScript names keep [A-Za-z0-9-_] only (they are written into the PDF as names) */
        char *s = f->info.psname, *o = s;
        for (; *s; s++)
            if ((*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || *s == '-' || *s == '_')
                *o++ = *s;
        *o = 0;
        if (!f->info.psname[0]) memcpy(f->info.psname, "Font", 5);
    }
    if (!f->info.family[0]) memcpy(f->info.family, f->info.psname, strlen(f->info.psname) + 1);
    f->bmp = (uint16_t *)calloc(65536, sizeof(uint16_t));
    if (!f->bmp || read_cmap(f)) goto bad;
    return f;
bad:
    apress_ttf_close(f);
    return NULL;
}

APRESS_COLD int apress_ttf_has_color(const apress_ttf *f) { return !f ? 0 : f->colr ? 1 : f->cblc || f->sbix ? 2 : 0; }

APRESS_COLD int apress_ttf_colr_layers(const apress_ttf *f, unsigned gid, apress_colr_layer *out, int max) {
    uint32_t lo = 0, hi, bo, lr, nl, ne, first, k;
    const uint8_t *r = NULL;
    int n = 0;
    if (!f || !f->colr || max <= 0) return 0;
    hi = u16(f->colr + 2), bo = u32(f->colr + 4), lr = u32(f->colr + 8), nl = u16(f->colr + 12);
    while (lo < hi) { /* the base records, sorted by glyph */
        uint32_t mid = (lo + hi) / 2;
        unsigned g = u16(f->colr + bo + mid * 6);
        if (g == gid) {
            r = f->colr + bo + mid * 6;
            break;
        }
        if (g < gid) lo = mid + 1;
        else hi = mid;
    }
    if (!r) return 0;
    ne = u16(f->cpal + 2), first = u16(f->cpal + 12);
    for (k = u16(r + 2); k < (uint32_t)u16(r + 2) + u16(r + 4) && k < nl && n < max; k++) {
        const uint8_t *l = f->colr + lr + k * 4;
        unsigned lg = u16(l), pi = u16(l + 2);
        if ((int)lg >= f->num_glyphs) continue;
        out[n].gid = lg;
        out[n].use_fg = pi == 0xFFFF || pi >= ne; /* 0xFFFF: the text's colour (an index past the palette: the same) */
        out[n].rgba = 0;
        if (!out[n].use_fg) {
            const uint8_t *c = f->cpal + u32(f->cpal + 8) + (first + pi) * 4; /* B G R A */
            out[n].rgba = (uint32_t)c[2] << 24 | (uint32_t)c[1] << 16 | (uint32_t)c[0] << 8 | c[3];
        }
        n++;
    }
    return n;
}

/* ---------------------------------------------------------------- COLR version 1 (R6) */

/* sine and cosine of a half turns (COLR's angles: 1.0 is 180 degrees), without libm: the angle brought within a
 * quarter turn of 0, then Taylor's series (an error under 1e-7) */
APRESS_COLD static void half_turns(float a, float *s, float *c) {
    double t = (double)a * 0.5, x, x2, sn, cs;
    int flip = 0;
    t -= (double)(long)t; /* (-1, 1) turns */
    if (t > 0.5) t -= 1;
    if (t < -0.5) t += 1;
    x = t * 6.283185307179586; /* [-pi, pi] */
    if (x > 1.5707963267948966) x = 3.141592653589793 - x, flip = 1;
    else if (x < -1.5707963267948966) x = -3.141592653589793 - x, flip = 1;
    x2 = x * x;
    sn = x * (1 - x2 / 6 * (1 - x2 / 20 * (1 - x2 / 42 * (1 - x2 / 72 * (1 - x2 / 110)))));
    cs = 1 - x2 / 2 * (1 - x2 / 12 * (1 - x2 / 30 * (1 - x2 / 56 * (1 - x2 / 90 * (1 - x2 / 132)))));
    *s = (float)sn;
    *c = (float)(flip ? -cs : cs);
}

typedef struct cwalk {
    const apress_ttf *f;
    const uint8_t *t;         /* the COLR table */
    uint32_t len;
    apress_colr_fill *out;
    int n, max, bad, depth, budget;
    unsigned stack[32];       /* the glyphs of PaintColrGlyph being drawn: a cycle is refused */
    int nstack;
} cwalk;

typedef struct cclip {
    unsigned gid, gid2;
    int has2;
    float m[6], m2[6];
} cclip;

APRESS_COLD static uint32_t u24(const uint8_t *p) { return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2]; }
APRESS_COLD static float f2dot14(const uint8_t *p) { return (float)s16(p) / 16384.0f; }

/* r = a b (a applied after b) */
APRESS_COLD static void mmul(float *r, const float *a, const float *b) {
    float o[6];
    o[0] = a[0] * b[0] + a[2] * b[1], o[1] = a[1] * b[0] + a[3] * b[1];
    o[2] = a[0] * b[2] + a[2] * b[3], o[3] = a[1] * b[2] + a[3] * b[3];
    o[4] = a[0] * b[4] + a[2] * b[5] + a[4], o[5] = a[1] * b[4] + a[3] * b[5] + a[5];
    memcpy(r, o, sizeof o);
}

/* the paint of a base glyph (BaseGlyphList, sorted): its offset in the table, 0 when none */
APRESS_COLD static uint32_t base_paint(const apress_ttf *f, unsigned gid) {
    uint32_t lo = 0, hi = f->nbg;
    if (!f->colr || !f->bgl) return 0;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        const uint8_t *r = f->colr + f->bgl + 4 + mid * 6;
        unsigned g = u16(r);
        if (g == gid) {
            uint32_t o = u32(r + 2);
            return o && o < f->colr_len - f->bgl ? f->bgl + o : 0;
        }
        if (g < gid) lo = mid + 1;
        else hi = mid;
    }
    return 0;
}

APRESS_COLD int apress_ttf_colr_v1(const apress_ttf *f, unsigned gid) { return f && base_paint(f, gid) != 0; }

/* a palette entry with an alpha (0 - 1) as 0xRRGGBBAA, *fg when it is the text's colour (0xFFFF, or past the palette) */
APRESS_COLD static uint32_t pal_color(const apress_ttf *f, unsigned pi, float alpha, uint8_t *fg) {
    unsigned ne = u16(f->cpal + 2), first = u16(f->cpal + 12);
    float a = alpha < 0 ? 0 : alpha > 1 ? 1 : alpha;
    if (pi == 0xFFFF || pi >= ne) {
        *fg = 1;
        return (uint32_t)(a * 255 + 0.5f);
    }
    {
        const uint8_t *c = f->cpal + u32(f->cpal + 8) + (first + pi) * 4; /* B G R A */
        *fg = 0;
        return (uint32_t)c[2] << 24 | (uint32_t)c[1] << 16 | (uint32_t)c[0] << 8 | (uint32_t)((float)c[3] * a + 0.5f);
    }
}

APRESS_COLD static int in_table(const cwalk *w, uint32_t o, uint32_t need) { return o < w->len && need <= w->len - o; }

/* a ColorLine at o (var: VarColorStops of 10 bytes) into the fill's stops: sorted, offsets kept within 0 - 1 by moving
 * the geometry's ends (a stop at t of the line: the point t of the way); alpha: the paint's */
APRESS_COLD static int color_line(cwalk *w, uint32_t o, int var, apress_colr_fill *F, float alpha) {
    uint32_t n, k, sz = var ? 10 : 6;
    float lo, hi;
    int i, j;
    if (!in_table(w, o, 3)) return -1;
    n = u16(w->t + o + 1);
    if (!n || !in_table(w, o + 3, n * sz)) return -1;
    F->n = 0;
    for (k = 0; k < n && F->n < APRESS_COLR_STOPS; k++) {
        const uint8_t *s = w->t + o + 3 + k * sz;
        float off = f2dot14(s);
        uint8_t fg;
        uint32_t c = pal_color(w->f, u16(s + 2), f2dot14(s + 4) * alpha, &fg);
        for (i = F->n; i > 0 && F->off[i - 1] > off; i--) F->off[i] = F->off[i - 1], F->rgba[i] = F->rgba[i - 1], F->fg[i] = F->fg[i - 1];
        F->off[i] = off, F->rgba[i] = c, F->fg[i] = fg, F->n++;
    }
    lo = F->off[0], hi = F->off[F->n - 1];
    if (lo < 0 || hi > 1) { /* the line's ends moved to the first and the last stop */
        float d = hi - lo, a[6];
        if (!(d > 1e-6f)) { /* every stop at one place: its last colour */
            F->rgba[0] = F->rgba[F->n - 1], F->fg[0] = F->fg[F->n - 1];
            F->kind = 0, F->n = 1;
            return 0;
        }
        memcpy(a, F->c, sizeof a);
        if (F->kind == 1)
            for (j = 0; j < 2; j++) F->c[j] = a[j] + (a[j + 2] - a[j]) * lo, F->c[j + 2] = a[j] + (a[j + 2] - a[j]) * hi;
        else
            for (j = 0; j < 3; j++) F->c[j] = a[j] + (a[j + 3] - a[j]) * lo, F->c[j + 3] = a[j] + (a[j + 3] - a[j]) * hi;
        if (F->kind == 2 && F->c[2] < 0) F->c[2] = 0;
        if (F->kind == 2 && F->c[5] < 0) F->c[5] = 0;
        for (i = 0; i < F->n; i++) F->off[i] = (F->off[i] - lo) / d;
    }
    return 0;
}

static void walk_paint(cwalk *w, uint32_t o, const float *M, const cclip *cl, float alpha);

/* a fill of the paint at o (a colour or a gradient) in the clip in force */
APRESS_COLD static void leaf(cwalk *w, uint32_t o, int fmt, const float *M, const cclip *cl, float alpha) {
    apress_colr_fill *F;
    const uint8_t *p = w->t + o;
    int i;
    if (w->n >= w->max) {
        w->bad = 1;
        return;
    }
    F = &w->out[w->n];
    memset(F, 0, sizeof *F);
    F->gid = cl->gid, F->gid2 = cl->gid2, F->has2 = cl->has2;
    memcpy(F->m, cl->m, sizeof F->m), memcpy(F->m2, cl->m2, sizeof F->m2), memcpy(F->g, M, sizeof F->g);
    if (fmt == 2 || fmt == 3) { /* PaintSolid */
        if (!in_table(w, o, 5)) {
            w->bad = 1;
            return;
        }
        F->n = 1;
        F->rgba[0] = pal_color(w->f, u16(p + 1), f2dot14(p + 3) * alpha, &F->fg[0]);
    } else if (fmt >= 4 && fmt <= 9) { /* gradients: the ColorLine first, the geometry after it */
        if (!in_table(w, o, fmt <= 5 ? 16 : fmt <= 7 ? 16 : 12)) {
            w->bad = 1;
            return;
        }
        if (fmt <= 5) { /* linear: p1 brought square to p0 p2 (the line of one colour), OpenType's rule */
            float x0 = (float)s16(p + 4), y0 = (float)s16(p + 6), x1 = (float)s16(p + 8), y1 = (float)s16(p + 10), x2 = (float)s16(p + 12),
                  y2 = (float)s16(p + 14), nx = y2 - y0, ny = -(x2 - x0), l2 = nx * nx + ny * ny;
            F->kind = 1;
            F->c[0] = x0, F->c[1] = y0, F->c[2] = x1, F->c[3] = y1;
            if (l2 > 1e-6f) {
                float k = ((x1 - x0) * nx + (y1 - y0) * ny) / l2;
                F->c[2] = x0 + nx * k, F->c[3] = y0 + ny * k;
            }
        } else if (fmt <= 7) {
            F->kind = 2;
            F->c[0] = (float)s16(p + 4), F->c[1] = (float)s16(p + 6), F->c[2] = (float)u16(p + 8);
            F->c[3] = (float)s16(p + 10), F->c[4] = (float)s16(p + 12), F->c[5] = (float)u16(p + 14);
        }
        if (color_line(w, o + u24(p + 1), fmt & 1, F, alpha)) {
            w->bad = 1;
            return;
        }
        if (fmt >= 8) { /* a sweep: its stops' mean colour */
            float s[4] = {0, 0, 0, 0};
            int q;
            for (i = 0; i < F->n; i++)
                for (q = 0; q < 4; q++) s[q] += (float)((F->rgba[i] >> (24 - 8 * q)) & 255);
            F->rgba[0] = 0;
            for (q = 0; q < 4; q++) F->rgba[0] |= (uint32_t)(s[q] / (float)F->n + 0.5f) << (24 - 8 * q);
            F->kind = 0, F->n = 1;
        }
    }
    w->n++;
}

/* the paint at o under M (its space into the glyph's), in the clip cl, its alpha times alpha */
APRESS_COLD static void walk_paint(cwalk *w, uint32_t o, const float *M, const cclip *cl, float alpha) {
    const uint8_t *p;
    int fmt;
    float T[6] = {1, 0, 0, 1, 0, 0}, R[6];
    uint32_t child;
    if (w->bad || !in_table(w, o, 1) || w->depth >= 32 || --w->budget < 0) {
        w->bad = 1;
        return;
    }
    p = w->t + o;
    fmt = p[0];
    w->depth++;
    if (fmt == 1) { /* PaintColrLayers: numLayers paints of the LayerList from firstLayerIndex */
        uint32_t k, n, first;
        if (!in_table(w, o, 6) || !w->f->ll) w->bad = 1;
        else
            for (n = p[1], first = u32(p + 2), k = 0; k < n && !w->bad; k++) {
                uint32_t i = first + k, po;
                if (i >= w->f->nll || i < first) {
                    w->bad = 1;
                    break;
                }
                po = u32(w->t + w->f->ll + 4 + i * 4);
                walk_paint(w, w->f->ll + po < w->f->ll ? w->len : w->f->ll + po, M, cl, alpha);
            }
    } else if (fmt >= 2 && fmt <= 9)
        leaf(w, o, fmt, M, cl, alpha);
    else if (fmt == 10) { /* PaintGlyph: the glyph's outline clips its paint (a clip within one: the second) */
        cclip c2 = *cl;
        if (!in_table(w, o, 6) || u16(p + 4) >= (unsigned)w->f->num_glyphs) w->bad = 1;
        else {
            if (cl->gid == APRESS_COLR_NOCLIP) c2.gid = u16(p + 4), memcpy(c2.m, M, sizeof c2.m);
            else c2.gid2 = u16(p + 4), c2.has2 = 1, memcpy(c2.m2, M, sizeof c2.m2);
            walk_paint(w, o + u24(p + 1), M, &c2, alpha);
        }
    } else if (fmt == 11) { /* PaintColrGlyph: another base glyph's paint, never one being drawn */
        unsigned g = in_table(w, o, 3) ? u16(p + 1) : 0;
        int i;
        uint32_t bp = base_paint(w->f, g);
        for (i = 0; i < w->nstack; i++)
            if (w->stack[i] == g) bp = 0;
        if (!bp || w->nstack >= 32) w->bad = 1;
        else {
            w->stack[w->nstack++] = g;
            walk_paint(w, bp, M, cl, alpha);
            w->nstack--;
        }
    } else if (fmt >= 12 && fmt <= 31) { /* the transforms: each its matrix after the one in force */
        static const uint8_t NEED[10] = {7, 8, 8, 12, 6, 10, 6, 10, 8, 12};
        int k = (fmt - 12) / 2;
        float s, c;
        if (!in_table(w, o, NEED[k])) {
            w->bad = 1;
            w->depth--;
            return;
        }
        if (k == 0) { /* PaintTransform: an Affine2x3 of 16.16 numbers */
            uint32_t to = o + u24(p + 4), i;
            if (!in_table(w, to, 24)) w->bad = 1;
            for (i = 0; i < 6 && !w->bad; i++) {
                uint32_t v = u32(w->t + to + i * 4);
                T[i] = (float)((double)(v >= 0x80000000u ? (double)v - 4294967296.0 : (double)v) / 65536.0);
            }
        } else if (k == 1) T[4] = (float)s16(p + 4), T[5] = (float)s16(p + 6);
        else if (k == 2 || k == 3) T[0] = f2dot14(p + 4), T[3] = f2dot14(p + 6);
        else if (k == 4 || k == 5) T[0] = T[3] = f2dot14(p + 4);
        else if (k == 6 || k == 7) { /* counter-clockwise */
            half_turns(f2dot14(p + 4), &s, &c);
            T[0] = c, T[1] = s, T[2] = -s, T[3] = c;
        } else { /* skew: x by -tan(x angle), y by tan(y angle) */
            float s2, c2;
            half_turns(f2dot14(p + 4), &s, &c);
            half_turns(f2dot14(p + 6), &s2, &c2);
            T[2] = c > 1e-4f || c < -1e-4f ? -s / c : 0, T[1] = c2 > 1e-4f || c2 < -1e-4f ? s2 / c2 : 0;
        }
        if (k == 3 || k == 5 || k == 7 || k == 9) { /* about a centre: moved there and back */
            int at = k == 3 || k == 9 ? 8 : k == 5 ? 6 : 6;
            float cx = (float)s16(p + at), cy = (float)s16(p + at + 2);
            T[4] = cx - (T[0] * cx + T[2] * cy), T[5] = cy - (T[1] * cx + T[3] * cy);
        }
        child = o + u24(p + 1);
        mmul(R, M, T);
        if (!w->bad) walk_paint(w, child, R, cl, alpha);
    } else if (fmt == 32) { /* PaintComposite: source over backdrop, the other way, either alone, or source in backdrop */
        uint32_t src, bd;
        int mode;
        if (!in_table(w, o, 8)) {
            w->bad = 1;
            w->depth--;
            return;
        }
        src = o + u24(p + 1), mode = p[4], bd = o + u24(p + 5);
        if (mode == 0) {
        } else if (mode == 1) walk_paint(w, src, M, cl, alpha);
        else if (mode == 2) walk_paint(w, bd, M, cl, alpha);
        else if (mode == 4) {
            walk_paint(w, src, M, cl, alpha);
            walk_paint(w, bd, M, cl, alpha);
        } else if ((mode == 5 || mode == 9) && in_table(w, bd, 7) && (w->t[bd] == 2 || w->t[bd] == 3 || w->t[bd] == 10)) {
            const uint8_t *b = w->t + bd;
            if (mode == 9) walk_paint(w, bd, M, cl, alpha); /* atop: the backdrop, then the source inside it */
            if (b[0] != 10) { /* in a colour (which covers the clip): the source at that colour's alpha */
                uint8_t fg;
                uint32_t c = pal_color(w->f, u16(b + 1), f2dot14(b + 3), &fg);
                walk_paint(w, src, M, cl, mode == 9 ? alpha : alpha * (float)(c & 255) / 255.0f);
            } else if (u16(b + 4) < (unsigned)w->f->num_glyphs) { /* in a glyph: the source clipped by it too */
                cclip c2 = *cl;
                if (c2.gid == APRESS_COLR_NOCLIP) c2.gid = u16(b + 4), memcpy(c2.m, M, sizeof c2.m);
                else c2.gid2 = u16(b + 4), c2.has2 = 1, memcpy(c2.m2, M, sizeof c2.m2);
                walk_paint(w, src, M, &c2, alpha);
            } else
                w->bad = 1;
        } else { /* source over (and every other mode drawn as it) */
            walk_paint(w, bd, M, cl, alpha);
            walk_paint(w, src, M, cl, alpha);
        }
    } else
        w->bad = 1;
    w->depth--;
}

APRESS_COLD int apress_ttf_colr_paint(const apress_ttf *f, unsigned gid, apress_colr_fill *out, int max, float box[4], int *has_box) {
    static const float I[6] = {1, 0, 0, 1, 0, 0};
    cwalk w;
    cclip cl;
    uint32_t o = f ? base_paint(f, gid) : 0;
    *has_box = 0;
    if (!o || !out || max <= 0) return 0;
    memset(&w, 0, sizeof w);
    memset(&cl, 0, sizeof cl);
    w.f = f, w.t = f->colr, w.len = f->colr_len, w.out = out, w.max = max, w.budget = 4096;
    w.stack[w.nstack++] = gid;
    cl.gid = APRESS_COLR_NOCLIP;
    walk_paint(&w, o, I, &cl, 1);
    if (w.bad) return 0;
    if (f->cl) { /* the ClipBox of the glyph's range (format 1, or 2 read alike) */
        uint32_t lo = 0, hi = u32(f->colr + f->cl + 1);
        while (lo < hi) {
            uint32_t mid = (lo + hi) / 2, bo;
            const uint8_t *r = f->colr + f->cl + 5 + mid * 7;
            if (gid < u16(r)) hi = mid;
            else if (gid > u16(r + 2)) lo = mid + 1;
            else {
                bo = f->cl + u24(r + 4);
                if (bo < f->colr_len && f->colr_len - bo >= 9 && (f->colr[bo] == 1 || f->colr[bo] == 2)) {
                    box[0] = (float)s16(f->colr + bo + 1), box[1] = (float)s16(f->colr + bo + 3);
                    box[2] = (float)s16(f->colr + bo + 5), box[3] = (float)s16(f->colr + bo + 7);
                    *has_box = box[2] > box[0] && box[3] > box[1];
                }
                break;
            }
        }
    }
    return w.n;
}

/* the PNG of a glyph in an sbix strike: data and length, the picture's origin (pixels, y up); a 'dupe' followed once */
APRESS_COLD static const uint8_t *sbix_png(const apress_ttf *f, unsigned gid, int target, uint32_t *len, int *ox, int *oy, int *ppem) {
    uint32_t ns = u32(f->sbix + 4), i, best = 0, so = 0, a, b;
    int bp = -1, hop;
    if (ns > (f->sbix_len - 8) / 4) return NULL;
    for (i = 0; i < ns; i++) { /* the smallest strike at least as large as asked, else the largest */
        uint32_t o = u32(f->sbix + 8 + i * 4);
        int p;
        if (o > f->sbix_len - 4 || ((size_t)f->num_glyphs + 1) * 4 > f->sbix_len - o - 4) continue;
        p = (int)u16(f->sbix + o);
        if (bp < 0 || (p >= target && (bp < target || p < bp)) || (bp < target && p > bp)) bp = p, best = o;
    }
    if (bp <= 0) return NULL;
    for (hop = 0; hop < 2; hop++) {
        so = best + 4 + gid * 4;
        a = u32(f->sbix + so), b = u32(f->sbix + so + 4);
        if (a > b || b > f->sbix_len - best || b - a < 9) return NULL;
        a += best;
        if (!memcmp(f->sbix + a + 4, "dupe", 4) && b - (a - best) >= 10 && !hop) {
            gid = u16(f->sbix + a + 8);
            if ((int)gid >= f->num_glyphs) return NULL;
            continue;
        }
        if (memcmp(f->sbix + a + 4, "png ", 4)) return NULL;
        *len = b - (a - best) - 8;
        *ox = s16(f->sbix + a), *oy = s16(f->sbix + a + 2), *ppem = bp;
        return f->sbix + a + 8;
    }
    return NULL;
}

/* the PNG of a glyph in CBLC / CBDT (index formats 1 - 5, image formats 17 - 19), with its metrics */
APRESS_COLD static const uint8_t *cbdt_png(const apress_ttf *f, unsigned gid, int target, uint32_t *len, int *bx, int *by, int *ppem) {
    uint32_t ns = u32(f->cblc + 4), i, best = 0, k, nsub, arr, ioff = 0, size = 0, io;
    int bp = -1, fmt = 0, ifmt;
    const uint8_t *m = NULL, *g;
    if (ns > (f->cblc_len - 8) / 48) return NULL;
    for (i = 0; i < ns; i++) {
        const uint8_t *s = f->cblc + 8 + i * 48;
        int p = s[45];
        if (gid < u16(s + 40) || gid > u16(s + 42)) continue;
        if (bp < 0 || (p >= target && (bp < target || p < bp)) || (bp < target && p > bp)) bp = p, best = 8 + i * 48;
    }
    if (bp <= 0) return NULL;
    arr = u32(f->cblc + best), nsub = u32(f->cblc + best + 8);
    if (arr > f->cblc_len || nsub > (f->cblc_len - arr) / 8) return NULL;
    for (k = 0; k < nsub; k++) {
        const uint8_t *e = f->cblc + arr + k * 8, *h;
        uint32_t first = u16(e), last = u16(e + 2), st = arr + u32(e + 4), j, gi = gid - first, ng;
        int w;
        if (gid < first || gid > last || st > f->cblc_len - 8) continue;
        h = f->cblc + st;
        ifmt = (int)u16(h), fmt = (int)u16(h + 2), io = u32(h + 4);
        if (ifmt == 1 || ifmt == 3) { /* offsets of 32 or 16 bits: the glyph's image between two of them */
            w = ifmt == 1 ? 4 : 2;
            if ((size_t)(gi + 2) * (size_t)w > f->cblc_len - st - 8) return NULL;
            ioff = w == 4 ? u32(h + 8 + gi * 4) : u16(h + 8 + gi * 2);
            size = (w == 4 ? u32(h + 12 + gi * 4) : u16(h + 10 + gi * 2)) - ioff;
            if ((int32_t)size <= 0) return NULL;
            ioff += io;
        } else if (ifmt == 2 || ifmt == 5 || ifmt == 4) { /* images of one size (big metrics here; 5: of the glyphs listed), (glyph, offset) pairs */
            int pairs = ifmt == 4;
            uint32_t at = pairs ? 12 : ifmt == 5 ? 24 : 0, step = pairs ? 4 : 2;
            if (st > f->cblc_len - (ifmt == 5 ? 24 : ifmt == 2 ? 20 : 16) || (!pairs && (size = u32(h + 8), m = h + 12, 0))) return NULL;
            ng = pairs ? u32(h + 8) : ifmt == 5 ? u32(h + 20) : 0;
            if (ng > (f->cblc_len - st - at) / step - pairs) return NULL;
            for (j = 0; j < ng && u16(h + at + j * step) != gid; j++) {}
            if (ifmt != 2 && j == ng) return NULL;
            if (pairs) ioff = io + u16(h + 14 + j * 4), size = u16(h + 18 + j * 4) - u16(h + 14 + j * 4);
            else ioff = io + (ifmt == 2 ? gi : j) * size;
        } else
            return NULL;
        break;
    }
    if (k == nsub || ioff > f->cbdt_len || size > f->cbdt_len - ioff) return NULL;
    g = f->cbdt + ioff;
    if (fmt == 17 && size >= 9) m = NULL, *bx = (signed char)g[2], *by = (signed char)g[3], *len = u32(g + 5), g += 9, size -= 9;
    else if (fmt == 18 && size >= 12) *bx = (signed char)g[2], *by = (signed char)g[3], *len = u32(g + 8), g += 12, size -= 12;
    else if (fmt == 19 && m && size >= 4) *bx = (signed char)m[2], *by = (signed char)m[3], *len = u32(g), g += 4, size -= 4;
    else return NULL;
    if (*len > size) return NULL;
    *ppem = bp;
    return g;
}

APRESS_COLD int apress_ttf_color_bitmap(const apress_ttf *f, unsigned gid, int target_ppem, uint8_t **rgba, int *w, int *h, float *bx, float *by,
                                        float *ppem) {
    const uint8_t *png = NULL;
    uint32_t len = 0;
    int x = 0, y = 0, p = 0;
    *rgba = NULL;
    if (!f || (int)gid >= f->num_glyphs) return -1;
    if (f->cblc) png = cbdt_png(f, gid, target_ppem, &len, &x, &y, &p);
    if (png && (*rgba = apress_png_decode(png, len, w, h, (size_t)1 << 22)) != NULL) {
        *bx = (float)x, *by = (float)y, *ppem = (float)p;
        return 0;
    }
    if (f->sbix) png = sbix_png(f, gid, target_ppem, &len, &x, &y, &p);
    if (f->sbix && png && (*rgba = apress_png_decode(png, len, w, h, (size_t)1 << 22)) != NULL) {
        *bx = (float)x, *by = (float)(y + *h), *ppem = (float)p; /* sbix: the picture's bottom left; the top above the baseline */
        return 0;
    }
    return -1;
}

APRESS_COLD void apress_ttf_close(apress_ttf *f) {
    if (!f) return;
    free(f->bmp);
    free(f);
}

APRESS_COLD const apress_ttf_info *apress_ttf_get_info(const apress_ttf *f) { return &f->info; }

APRESS_COLD const uint8_t *apress_ttf_face_data(const apress_ttf *f, size_t *size) {
    *size = f->size;
    return f->data;
}

unsigned apress_ttf_glyph(const apress_ttf *f, uint32_t cp) {
    if (cp < 0xFFFF) {
        unsigned g = f->bmp[cp];
        if (!g && f->symbol && cp < 0x100) g = f->bmp[0xF000 + cp];
        return g;
    }
    if (f->groups) {
        uint32_t lo = 0, hi = f->ngroups;
        while (lo < hi) {
            uint32_t mid = (lo + hi) / 2;
            const uint8_t *g = f->groups + mid * 12;
            if (cp < u32(g)) hi = mid;
            else if (cp > u32(g + 4)) lo = mid + 1;
            else {
                uint32_t gid = u32(g + 8) + (cp - u32(g));
                return gid < (uint32_t)f->num_glyphs ? gid : 0;
            }
        }
    }
    return 0;
}

int apress_ttf_advance(const apress_ttf *f, unsigned gid) {
    if ((int)gid >= f->num_glyphs) gid = 0;
    if ((int)gid >= f->num_hmetrics) gid = (unsigned)f->num_hmetrics - 1;
    return (int)u16(f->hmtx + gid * 4);
}

APRESS_COLD static int ttf_lsb(const apress_ttf *f, unsigned gid) {
    size_t off;
    if ((int)gid < f->num_hmetrics) return s16(f->hmtx + gid * 4 + 2);
    off = (size_t)f->num_hmetrics * 4 + ((size_t)gid - (size_t)f->num_hmetrics) * 2;
    return off + 2 <= f->hmtx_len ? s16(f->hmtx + off) : 0;
}

/* the bytes of a glyph in glyf; *len 0 for an empty glyph; NULL when out of range */
static const uint8_t *glyph_data(const apress_ttf *f, unsigned gid, uint32_t *len) {
    uint32_t a, b;
    if ((int)gid >= f->num_glyphs || !f->loca) return NULL;
    if (f->loca_long) {
        a = u32(f->loca + gid * 4);
        b = u32(f->loca + gid * 4 + 4);
    } else {
        a = 2u * u16(f->loca + gid * 2);
        b = 2u * u16(f->loca + gid * 2 + 2);
    }
    if (a > b || b > f->glyf_len) return NULL;
    *len = b - a;
    return f->glyf + a;
}

APRESS_COLD int apress_ttf_glyph_box(const apress_ttf *f, unsigned gid, int box[4]) {
    uint32_t len;
    const uint8_t *g = glyph_data(f, gid, &len);
    box[0] = box[1] = box[2] = box[3] = 0;
    if (!g || len < 10) return -1;
    box[0] = s16(g + 2);
    box[1] = s16(g + 4);
    box[2] = s16(g + 6);
    box[3] = s16(g + 8);
    return 0;
}

/* ---------------------------------------------------------------- outlines */

typedef struct octx {
    apress_outline_fn fn;
    void *user;
    int calls;                /* glyphs visited (composites included) */
    long points;              /* points emitted */
} octx;

APRESS_COLD static void opoint(octx *o, const float *m, int op, float x, float y, float cx, float cy) {
    float tx = m[0] * x + m[2] * y + m[4], ty = m[1] * x + m[3] * y + m[5];
    float tcx = m[0] * cx + m[2] * cy + m[4], tcy = m[1] * cx + m[3] * cy + m[5];
    o->fn(o->user, op, tx, ty, tcx, tcy);
}

APRESS_COLD static int outline_rec(const apress_ttf *f, unsigned gid, const float *m, int depth, octx *o) {
    const uint8_t *g, *end, *p;
    uint32_t len;
    int nc;
    if (depth > 8 || ++o->calls > 2048) return -1;
    g = glyph_data(f, gid, &len);
    if (!g) return -1;
    if (len == 0) return 0;
    if (len < 10) return -1;
    end = g + len;
    nc = s16(g);
    if (nc >= 0) {
        int i, npts, ilen, c, start = 0;
        uint8_t *fl;
        float *xy;
        if (nc == 0) return 0;
        if ((size_t)(end - g) < 12 + (size_t)nc * 2) return -1;
        npts = (int)u16(g + 10 + (nc - 1) * 2) + 1;
        ilen = (int)u16(g + 10 + nc * 2);
        p = g + 12 + nc * 2 + ilen;
        if (p > end) return -1;
        if ((o->points += npts) > 4000000L) return -1;
        fl = (uint8_t *)malloc((size_t)npts);
        xy = (float *)malloc((size_t)npts * 2 * sizeof(float));
        if (!fl || !xy) {
            free(fl);
            free(xy);
            return -1;
        }
        for (i = 0; i < npts;) {
            int rep = 0, k;
            uint8_t flag;
            if (p >= end) goto malformed;
            flag = *p++;
            if (flag & 8) {
                if (p >= end) goto malformed;
                rep = *p++;
            }
            for (k = 0; k <= rep && i < npts; k++) fl[i++] = flag;
        }
        {
            int v = 0;
            for (i = 0; i < npts; i++) {
                if (fl[i] & 2) {
                    if (p >= end) goto malformed;
                    v += (fl[i] & 16) ? *p : -(int)*p;
                    p++;
                } else if (!(fl[i] & 16)) {
                    if (p + 2 > end) goto malformed;
                    v += s16(p);
                    p += 2;
                }
                xy[i * 2] = (float)v;
            }
            v = 0;
            for (i = 0; i < npts; i++) {
                if (fl[i] & 4) {
                    if (p >= end) goto malformed;
                    v += (fl[i] & 32) ? *p : -(int)*p;
                    p++;
                } else if (!(fl[i] & 32)) {
                    if (p + 2 > end) goto malformed;
                    v += s16(p);
                    p += 2;
                }
                xy[i * 2 + 1] = (float)v;
            }
        }
        for (c = 0; c < nc; c++) {
            int e = (int)u16(g + 10 + c * 2), n, i0, cnt, k, pending = 0;
            float sx, sy, qx = 0, qy = 0;
            if (e < start || e >= npts) goto malformed;
            n = e - start + 1;
            if (n < 2) {
                start = e + 1;
                continue;
            }
            if (fl[start] & 1) {
                sx = xy[start * 2];
                sy = xy[start * 2 + 1];
                i0 = start + 1;
                cnt = n - 1;
            } else if (fl[e] & 1) {
                sx = xy[e * 2];
                sy = xy[e * 2 + 1];
                i0 = start;
                cnt = n - 1;
            } else {
                sx = 0.5f * (xy[start * 2] + xy[e * 2]);
                sy = 0.5f * (xy[start * 2 + 1] + xy[e * 2 + 1]);
                i0 = start;
                cnt = n;
            }
            opoint(o, m, APRESS_OUT_MOVE, sx, sy, 0, 0);
            for (k = 0; k < cnt; k++) {
                int idx = i0 + k;
                float x = xy[idx * 2], y = xy[idx * 2 + 1];
                if (fl[idx] & 1) {
                    if (pending) opoint(o, m, APRESS_OUT_QUAD, x, y, qx, qy);
                    else opoint(o, m, APRESS_OUT_LINE, x, y, 0, 0);
                    pending = 0;
                } else {
                    if (pending) opoint(o, m, APRESS_OUT_QUAD, 0.5f * (qx + x), 0.5f * (qy + y), qx, qy);
                    qx = x;
                    qy = y;
                    pending = 1;
                }
            }
            if (pending) opoint(o, m, APRESS_OUT_QUAD, sx, sy, qx, qy);
            else opoint(o, m, APRESS_OUT_LINE, sx, sy, 0, 0);
            opoint(o, m, APRESS_OUT_CLOSE, 0, 0, 0, 0);
            start = e + 1;
        }
        free(fl);
        free(xy);
        return nc;
    malformed:
        free(fl);
        free(xy);
        return -1;
    } else {
        int total = 0;
        unsigned flags;
        p = g + 10;
        do {
            unsigned comp;
            float a = 1, b = 0, c = 0, dd = 1, dx = 0, dy = 0, cm[6];
            int r;
            if (p + 4 > end) return -1;
            flags = u16(p);
            comp = u16(p + 2);
            p += 4;
            if (flags & 1) {
                if (p + 4 > end) return -1;
                if (flags & 2) {
                    dx = (float)s16(p);
                    dy = (float)s16(p + 2);
                }
                p += 4;
            } else {
                if (p + 2 > end) return -1;
                if (flags & 2) {
                    dx = (float)(int8_t)p[0];
                    dy = (float)(int8_t)p[1];
                }
                p += 2;
            }
            if (flags & 8) {
                if (p + 2 > end) return -1;
                a = dd = (float)s16(p) / 16384.0f;
                p += 2;
            } else if (flags & 0x40) {
                if (p + 4 > end) return -1;
                a = (float)s16(p) / 16384.0f;
                dd = (float)s16(p + 2) / 16384.0f;
                p += 4;
            } else if (flags & 0x80) {
                if (p + 8 > end) return -1;
                a = (float)s16(p) / 16384.0f;
                b = (float)s16(p + 2) / 16384.0f;
                c = (float)s16(p + 4) / 16384.0f;
                dd = (float)s16(p + 6) / 16384.0f;
                p += 8;
            }
            /* parent m times the component's [a b c d dx dy] */
            cm[0] = m[0] * a + m[2] * b;
            cm[1] = m[1] * a + m[3] * b;
            cm[2] = m[0] * c + m[2] * dd;
            cm[3] = m[1] * c + m[3] * dd;
            cm[4] = m[0] * dx + m[2] * dy + m[4];
            cm[5] = m[1] * dx + m[3] * dy + m[5];
            r = outline_rec(f, comp, cm, depth + 1, o);
            if (r < 0) return -1;
            total += r;
        } while (flags & 0x20);
        return total;
    }
}

APRESS_COLD int apress_ttf_outline(const apress_ttf *f, unsigned gid, apress_outline_fn fn, void *user) {
    static const float id[6] = {1, 0, 0, 1, 0, 0};
    octx o;
    o.fn = fn;
    o.user = user;
    o.calls = 0;
    o.points = 0;
    return outline_rec(f, gid, id, 0, &o);
}

/* ---------------------------------------------------------------- subsetting */

#define NO_OLD 0xFFFFFFFFu

struct apress_subset {
    const apress_ttf *f;
    uint16_t *map;          /* old glyph -> new id + 1 (0: not in the subset) */
    uint32_t *old;          /* new id -> old glyph, NO_OLD for an empty stand-in */
    uint32_t *cp;           /* new id -> code point for ToUnicode (0: none) */
    int *adv;               /* new id -> advance of an empty stand-in */
    int n, cap;
    int *tab;               /* the stand-ins and a glyph's other code points: open addressing of new id + 1, keyed by
                               (old glyph, code point) and checked against old[] and cp[] */
    int tcap, tn;
    int closed;             /* the components of composite glyphs were added */
};

APRESS_COLD apress_subset *apress_subset_new(const apress_ttf *f) {
    apress_subset *s = (apress_subset *)calloc(1, sizeof *s);
    if (!s) return NULL;
    s->f = f;
    s->map = (uint16_t *)calloc((size_t)f->num_glyphs, sizeof(uint16_t));
    s->cap = 256;
    s->old = (uint32_t *)malloc((size_t)s->cap * sizeof(uint32_t));
    s->cp = (uint32_t *)malloc((size_t)s->cap * sizeof(uint32_t));
    s->adv = (int *)malloc((size_t)s->cap * sizeof(int));
    if (!s->map || !s->old || !s->cp || !s->adv) {
        apress_subset_free(s);
        return NULL;
    }
    s->n = 1;
    s->old[0] = 0;
    s->cp[0] = 0;
    s->adv[0] = 0;
    s->map[0] = 1;
    return s;
}

APRESS_COLD void apress_subset_free(apress_subset *s) {
    if (!s) return;
    free(s->map);
    free(s->old);
    free(s->cp);
    free(s->adv);
    free(s->tab);
    free(s);
}

APRESS_COLD static int sub_append(apress_subset *s, uint32_t old, uint32_t cp, int adv) {
    if (s->n >= 65535) return -1;
    if (s->n == s->cap) {
        int nc = s->cap * 2;
        uint32_t *o = (uint32_t *)realloc(s->old, (size_t)nc * sizeof(uint32_t));
        uint32_t *c;
        int *a;
        if (!o) return -1;
        s->old = o;
        c = (uint32_t *)realloc(s->cp, (size_t)nc * sizeof(uint32_t));
        if (!c) return -1;
        s->cp = c;
        a = (int *)realloc(s->adv, (size_t)nc * sizeof(int));
        if (!a) return -1;
        s->adv = a;
        s->cap = nc;
    }
    s->old[s->n] = old;
    s->cp[s->n] = cp;
    s->adv[s->n] = adv;
    return s->n++;
}

APRESS_COLD static int *slot_of(const apress_subset *s, int *tab, int cap, uint32_t old, uint32_t cp) {
    uint32_t m = (uint32_t)cap - 1, h = ((old * 0x9E3779B1u) ^ ((cp + 1) * 2654435761u)) & m;
    while (tab[h] && !(s->old[tab[h] - 1] == old && s->cp[tab[h] - 1] == cp)) h = (h + 1) & m;
    return &tab[h];
}

/* the new id of (old glyph, code point) beyond a glyph's first: its own, so that each code point copies back as itself */
APRESS_COLD static int keyed_id(apress_subset *s, uint32_t old, uint32_t cp, int adv) {
    int *slot, id;
    if (s->tn * 2 >= s->tcap) {
        int nc = s->tcap ? s->tcap * 2 : 64, i;
        int *t = (int *)calloc((size_t)nc, sizeof(int));
        if (!t) return -1;
        for (i = 0; i < s->tcap; i++)
            if (s->tab[i]) *slot_of(s, t, nc, s->old[s->tab[i] - 1], s->cp[s->tab[i] - 1]) = s->tab[i];
        free(s->tab);
        s->tab = t;
        s->tcap = nc;
    }
    slot = slot_of(s, s->tab, s->tcap, old, cp);
    if (*slot) return *slot - 1;
    if ((id = sub_append(s, old, cp, adv)) < 0) return -1;
    *slot = id + 1;
    s->tn++;
    return id;
}

/* a glyph's first code point takes its id; another code point of the same glyph (LXGW WenKai draws - and U+2011 alike)
 * a new id of its own, the same outline; cp 0 (a component, a colour layer): the glyph's id, its code point untouched */
APRESS_COLD int apress_subset_use(apress_subset *s, unsigned gid, uint32_t cp) {
    int id;
    if ((int)gid >= s->f->num_glyphs) gid = 0;
    if (s->map[gid]) {
        id = s->map[gid] - 1;
        if (!cp || !id || s->cp[id] == cp) return id;
        if (!s->cp[id]) {
            s->cp[id] = cp;
            return id;
        }
        return keyed_id(s, gid, cp, 0);
    }
    id = sub_append(s, gid, cp, 0);
    if (id < 0) return -1;
    s->map[gid] = (uint16_t)(id + 1);
    return id;
}

APRESS_COLD int apress_subset_missing(apress_subset *s, uint32_t cp, int advance) { return keyed_id(s, NO_OLD, cp, advance); }

APRESS_COLD int apress_subset_count(const apress_subset *s) { return s->n; }

APRESS_COLD int apress_subset_advance(const apress_subset *s, int id) {
    if (id < 0 || id >= s->n) return 0;
    return s->old[id] == NO_OLD ? s->adv[id] : apress_ttf_advance(s->f, s->old[id]);
}

APRESS_COLD uint32_t apress_subset_hash(const apress_subset *s) {
    uint32_t h = 2166136261u;
    int i;
    for (i = 0; i < s->n; i++) {
        uint32_t v = s->old[i] == NO_OLD ? 0x80000000u ^ s->cp[i] : s->old[i];
        if (s->old[i] != NO_OLD && s->map[s->old[i]] != (uint16_t)(i + 1)) v ^= s->cp[i] * 0x9E3779B1u; /* a second code point */
        h = (h ^ (v & 0xFF)) * 16777619u;
        h = (h ^ ((v >> 8) & 0xFF)) * 16777619u;
        h = (h ^ ((v >> 16) & 0xFF)) * 16777619u;
        h = (h ^ (v >> 24)) * 16777619u;
    }
    return h;
}

/* walks the components of a composite glyph: calls back with the offset of each glyphIndex */
APRESS_COLD static int components(const uint8_t *g, uint32_t len, int (*fn)(void *, uint32_t), void *user) {
    uint32_t p = 10;
    unsigned flags;
    if (len < 10 || s16(g) >= 0) return 0;
    do {
        uint32_t step;
        if (p + 4 > len) return -1;
        flags = u16(g + p);
        if (fn(user, p + 2)) return -1;
        step = 4 + ((flags & 1) ? 4 : 2) + ((flags & 8) ? 2 : (flags & 0x40) ? 4 : (flags & 0x80) ? 8 : 0);
        if (step > len - p) return -1;
        p += step;
    } while (flags & 0x20);
    return 0;
}

typedef struct close_ctx {
    apress_subset *s;
    const uint8_t *g;
} close_ctx;

APRESS_COLD static int close_one(void *user, uint32_t off) {
    close_ctx *c = (close_ctx *)user;
    unsigned comp = u16(c->g + off);
    if ((int)comp >= c->s->f->num_glyphs) comp = 0;
    return apress_subset_use(c->s, comp, 0) < 0;
}

typedef struct remap_ctx {
    const apress_subset *s;
    uint8_t *g;
} remap_ctx;

APRESS_COLD static int remap_one(void *user, uint32_t off) {
    remap_ctx *c = (remap_ctx *)user;
    unsigned comp = u16(c->g + off);
    if ((int)comp >= c->s->f->num_glyphs) comp = 0;
    w16(c->g + off, c->s->map[comp] ? c->s->map[comp] - 1u : 0u);
    return 0;
}

APRESS_COLD uint32_t apress_ttf_checksum(const uint8_t *p, size_t n) {
    uint32_t sum = 0;
    size_t i;
    for (i = 0; i + 4 <= n; i += 4) sum += u32(p + i);
    if (i < n) {
        uint8_t t[4] = {0, 0, 0, 0};
        memcpy(t, p + i, n - i);
        sum += u32(t);
    }
    return sum;
}

typedef struct otab {
    uint32_t tag;
    apress_buf b;
} otab;

APRESS_COLD static otab *add_table(otab *t, int *n, uint32_t tag) {
    memset(&t[*n], 0, sizeof t[*n]);
    t[*n].tag = tag;
    return &t[(*n)++];
}

APRESS_COLD static int cmp_cp(const void *a, const void *b) {
    const uint32_t *x = (const uint32_t *)a, *y = (const uint32_t *)b;
    return x[0] < y[0] ? -1 : x[0] > y[0];
}

/* the cmap of the subset: format 4 (3, 1) when its code points are in the BMP and its 16-bit
 * length holds, else format 12 (3, 10), which takes any number of groups and any code point. Both
 * are made of the same runs: consecutive code points drawn by consecutive glyphs. */
APRESS_COLD static void build_cmap(const apress_subset *s, apress_buf *b) {
    /* the (code point, glyph) pairs, then the runs (start, end, first glyph) after them */
    uint32_t *pairs = (uint32_t *)malloc(((size_t)s->n + 1) * 5 * sizeof(uint32_t)), *se;
    int np = 0, i, nseg = 0, segs, sr = 1, es = 0, big = 0;
    if (!pairs) {
        b->err = 1;
        return;
    }
    for (i = 1; i < s->n; i++)
        if (s->cp[i]) {
            pairs[np * 2] = s->cp[i];
            pairs[np * 2 + 1] = (uint32_t)i;
            big |= s->cp[i] >= 0xFFFF;
            np++;
        }
    qsort(pairs, (size_t)np, 2 * sizeof(uint32_t), cmp_cp);
    se = pairs + (size_t)np * 2;
    for (i = 0; i < np; i++) {
        uint32_t c = pairs[i * 2], g = pairs[i * 2 + 1];
        if (i > 0 && pairs[(i - 1) * 2] == c) continue;
        if (nseg > 0 && se[nseg * 3 - 2] + 1 == c && se[nseg * 3 - 1] + (c - se[nseg * 3 - 3]) == g)
            se[nseg * 3 - 2] = c;
        else {
            se[nseg * 3] = se[nseg * 3 + 1] = c;
            se[nseg * 3 + 2] = g;
            nseg++;
        }
    }
    /* the last run of format 4: 0xFFFF to glyph 0 (a delta of 1) */
    se[nseg * 3] = se[nseg * 3 + 1] = 0xFFFF;
    se[nseg * 3 + 2] = 0x10000;
    segs = nseg + 1;
    big |= 16 + segs * 8 > 0xFFFF;
    apress_buf_u16(b, 0);
    apress_buf_u16(b, 1);
    apress_buf_u16(b, 3);
    apress_buf_u16(b, big ? 10 : 1);
    apress_buf_u32(b, 12);
    if (big) {
        apress_buf_u16(b, 12);
        apress_buf_u16(b, 0);
        apress_buf_u32(b, (uint32_t)(16 + nseg * 12));
        apress_buf_u32(b, 0);
        apress_buf_u32(b, (uint32_t)nseg);
        for (i = 0; i < nseg * 3; i++) apress_buf_u32(b, se[i]);
    } else {
        while (sr * 2 <= segs) {
            sr *= 2;
            es++;
        }
        apress_buf_u16(b, 4);
        apress_buf_u16(b, (unsigned)(16 + segs * 8));
        apress_buf_u16(b, 0);
        apress_buf_u16(b, (unsigned)(segs * 2));
        apress_buf_u16(b, (unsigned)(sr * 2));
        apress_buf_u16(b, (unsigned)es);
        apress_buf_u16(b, (unsigned)(segs * 2 - sr * 2));
        for (i = 0; i < segs; i++) apress_buf_u16(b, se[i * 3 + 1]);
        apress_buf_u16(b, 0);
        for (i = 0; i < segs; i++) apress_buf_u16(b, se[i * 3]);
        for (i = 0; i < segs; i++) apress_buf_u16(b, (se[i * 3 + 2] - se[i * 3]) & 0xFFFF);
        for (i = 0; i < segs; i++) apress_buf_u16(b, 0);
    }
    free(pairs);
}

APRESS_COLD int apress_subset_build(apress_subset *s, apress_buf *out) {
    const apress_ttf *f = s->f;
    otab t[16];
    int nt = 0, i, j, rc = -1;
    otab *glyf, *loca, *hmtx, *tb;
    size_t start = out->n, off, head_off = 0;
    unsigned sr = 1, es = 0;
    /* the components of composite glyphs join the subset (their own components too) */
    if (!s->closed) {
        for (i = 1; i < s->n; i++) {
            const uint8_t *g;
            uint32_t len;
            close_ctx cc;
            if (s->old[i] == NO_OLD) continue;
            g = glyph_data(f, s->old[i], &len);
            if (!g || len < 10) continue;
            cc.s = s;
            cc.g = g;
            if (components(g, len, close_one, &cc) < 0) {
                /* a broken composite: drawn empty (its data is dropped below) */
            }
        }
        s->closed = 1;
    }
    memset(t, 0, sizeof t);
    glyf = add_table(t, &nt, TAG('g', 'l', 'y', 'f'));
    loca = add_table(t, &nt, TAG('l', 'o', 'c', 'a'));
    hmtx = add_table(t, &nt, TAG('h', 'm', 't', 'x'));
    for (i = 0; i < s->n; i++) {
        const uint8_t *g = NULL;
        uint32_t len = 0;
        int adv, lsb = 0;
        apress_buf_u32(&loca->b, (uint32_t)glyf->b.n);
        if (s->old[i] != NO_OLD) {
            g = glyph_data(f, s->old[i], &len);
            if (!g) len = 0;
            if (g && len >= 10 && s16(g) < 0) {
                size_t at = glyf->b.n;
                remap_ctx rc2;
                apress_buf_put(&glyf->b, g, len);
                if (glyf->b.err) goto done;
                rc2.s = s;
                rc2.g = glyf->b.p + at;
                if (components(rc2.g, len, remap_one, &rc2) < 0) glyf->b.n = at; /* broken: empty */
            } else if (g && len >= 10) {
                apress_buf_put(&glyf->b, g, len);
            }
            lsb = ttf_lsb(f, s->old[i]);
        }
        while (glyf->b.n & 3) apress_buf_byte(&glyf->b, 0);
        adv = apress_subset_advance(s, i);
        apress_buf_u16(&hmtx->b, (unsigned)adv);
        apress_buf_u16(&hmtx->b, (unsigned)(lsb & 0xFFFF));
    }
    apress_buf_u32(&loca->b, (uint32_t)glyf->b.n);
    tb = add_table(t, &nt, TAG('h', 'e', 'a', 'd'));
    apress_buf_put(&tb->b, f->head, 54);
    if (!tb->b.err) {
        w32(tb->b.p + 8, 0);
        w16(tb->b.p + 50, 1);
    }
    tb = add_table(t, &nt, TAG('h', 'h', 'e', 'a'));
    apress_buf_put(&tb->b, f->hhea, 36);
    if (!tb->b.err) w16(tb->b.p + 34, (unsigned)s->n);
    tb = add_table(t, &nt, TAG('m', 'a', 'x', 'p'));
    apress_buf_put(&tb->b, f->maxp, f->maxp_len >= 32 ? 32 : 6);
    if (!tb->b.err) w16(tb->b.p + 4, (unsigned)s->n);
    tb = add_table(t, &nt, TAG('p', 'o', 's', 't'));
    if (f->post) apress_buf_put(&tb->b, f->post, 32);
    else {
        uint8_t z[32];
        memset(z, 0, sizeof z);
        apress_buf_put(&tb->b, z, 32);
    }
    if (!tb->b.err) w32(tb->b.p, 0x00030000u);
    tb = add_table(t, &nt, TAG('c', 'm', 'a', 'p'));
    build_cmap(s, &tb->b);
    {
        static const uint32_t copy[6] = {TAG('O', 'S', '/', '2'), TAG('n', 'a', 'm', 'e'), TAG('c', 'v', 't', ' '),
                                         TAG('f', 'p', 'g', 'm'), TAG('p', 'r', 'e', 'p'), TAG('g', 'a', 's', 'p')};
        for (i = 0; i < 6; i++) {
            const ttab *src = find_tab(f, copy[i]);
            if (!src || !src->len || src->len > (1u << 20)) continue;
            tb = add_table(t, &nt, copy[i]);
            apress_buf_put(&tb->b, f->data + src->off, src->len);
        }
    }
    for (i = 0; i < nt; i++)
        if (t[i].b.err) goto done;
    /* the directory sorted by tag */
    for (i = 1; i < nt; i++) {
        otab x = t[i];
        j = i - 1;
        while (j >= 0 && t[j].tag > x.tag) {
            t[j + 1] = t[j];
            j--;
        }
        t[j + 1] = x;
    }
    while (sr * 2 <= (unsigned)nt) {
        sr *= 2;
        es++;
    }
    apress_buf_u32(out, 0x00010000u);
    apress_buf_u16(out, (unsigned)nt);
    apress_buf_u16(out, sr * 16);
    apress_buf_u16(out, es);
    apress_buf_u16(out, (unsigned)nt * 16 - sr * 16);
    off = 12 + (size_t)nt * 16;
    for (i = 0; i < nt; i++) {
        apress_buf_u32(out, t[i].tag);
        apress_buf_u32(out, apress_ttf_checksum(t[i].b.p, t[i].b.n));
        apress_buf_u32(out, (uint32_t)off);
        apress_buf_u32(out, (uint32_t)t[i].b.n);
        off += (t[i].b.n + 3) & ~(size_t)3;
    }
    for (i = 0; i < nt; i++) {
        static const uint8_t pad[3] = {0, 0, 0};
        if (t[i].tag == TAG('h', 'e', 'a', 'd')) head_off = out->n - start;
        apress_buf_put(out, t[i].b.p, t[i].b.n);
        apress_buf_put(out, pad, ((t[i].b.n + 3) & ~(size_t)3) - t[i].b.n);
    }
    if (out->err) goto done;
    w32(out->p + start + head_off + 8, 0xB1B0AFBAu - apress_ttf_checksum(out->p + start, out->n - start));
    rc = 0;
done:
    for (i = 0; i < nt; i++) apress_buf_free(&t[i].b);
    if (rc) out->err = 1;
    return rc;
}

APRESS_COLD static void hex4(apress_buf *b, unsigned v) {
    static const char hx[] = "0123456789ABCDEF";
    char t[4];
    t[0] = hx[(v >> 12) & 15];
    t[1] = hx[(v >> 8) & 15];
    t[2] = hx[(v >> 4) & 15];
    t[3] = hx[v & 15];
    apress_buf_put(b, t, 4);
}

APRESS_COLD int apress_subset_tounicode(const apress_subset *s, apress_buf *b) {
    int i, n = 0, k;
    apress_buf_str(b, "/CIDInit /ProcSet findresource begin\n12 dict begin\nbegincmap\n"
                      "/CIDSystemInfo << /Registry (Adobe) /Ordering (UCS) /Supplement 0 >> def\n"
                      "/CMapName /Adobe-Identity-UCS def\n/CMapType 2 def\n"
                      "1 begincodespacerange\n<0000> <FFFF>\nendcodespacerange\n");
    for (i = 1; i < s->n; i++)
        if (s->cp[i]) n++;
    for (i = 1, k = 0; i < s->n; i++) {
        uint32_t c = s->cp[i];
        if (!c) continue;
        if (k % 100 == 0) {
            char hdr[32];
            int m = n - k > 100 ? 100 : n - k, l = 0, v = m;
            char digits[8];
            int nd = 0;
            do {
                digits[nd++] = (char)('0' + v % 10);
                v /= 10;
            } while (v);
            while (nd) hdr[l++] = digits[--nd];
            memcpy(hdr + l, " beginbfchar\n", 14);
            apress_buf_str(b, hdr);
        }
        apress_buf_byte(b, '<');
        hex4(b, (unsigned)i);
        apress_buf_str(b, "> <");
        if (c >= 0x10000) {
            uint32_t v = c - 0x10000;
            hex4(b, 0xD800u + (v >> 10));
            hex4(b, 0xDC00u + (v & 0x3FF));
        } else
            hex4(b, c);
        apress_buf_str(b, ">\n");
        k++;
        if (k % 100 == 0 || k == n) apress_buf_str(b, "endbfchar\n");
    }
    apress_buf_str(b, "endcmap\nCMapName currentdict /CMap defineresource pop\nend\nend\n");
    return b->err ? -1 : 0;
}

#undef TAG
