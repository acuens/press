/*
 * apress_epub.c - 1.1: the book as EPUB 3.3, from the same parsed and laid-out document as its PDF.
 *
 * An OCF container written here (ZIP: the mimetype first and stored, then every entry deflated by apress_deflate.c, or
 * stored when that would not be smaller; CRC-32, UTF-8 names, fixed times when deterministic), with content.opf, nav.xhtml,
 * toc.ncx, the style sheets (book.css from the theme; author.css: the book's own sheets without @page, @font-face and local
 * paths, their url() pictures bundled; fonts.css for embedded subsets) and one XHTML5 document per chapter.
 *
 * Chapters: a level-1 heading, a ::: section, a ::: banner or a page break at the top level starts one (never an empty
 * one). The book is written twice: the first pass gives every anchor its chapter and an XML id unique in its document
 * (an NCName: "id-" before what does not start with a Latin letter or _), the second writes the documents with each link to
 * its place (#x, chNNN.xhtml#x; a link to nothing becomes a span). Elements follow the tags the print CSS layer gives the
 * book (apress_flow.c: css_tag), so a book's sheets style its EPUB as they style its PDF; the built-in containers come with
 * ap-* classes styled by book.css. Charts and TeX are drawn as inline SVG from the display list, the book's ::: svg
 * cleaned into well-formed XML. No class name of a book means anything here: they are copied, never read.
 */
#include "apress_internal.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ---------------------------------------------------------------- writing */

#define BS(b, s) apress_buf_str(b, s)
#define O (&e->x)
static const char KIND[] = "note\0tip\0important\0warning\0caution"; /* the callouts' classes: ap-note ... */
static const char XMLDECL[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
static const char SVGNS[] = "<svg xmlns=\"http://www.w3.org/2000/svg\"";

/* text (attr 0) or an attribute's value (1), escaped for XML; invalid UTF-8 as U+FFFD, the controls XML 1.0 forbids left out */
APRESS_COLD static void xesc(apress_buf *b, const char *s, size_t n, int attr) {
    size_t i = 0, run = 0;
    if (!s) return;
    while (i < n) {
        unsigned char c = (unsigned char)s[i];
        size_t at = i;
        uint32_t cp;
        if (c >= 0x20 && c < 0x80 && c != '&' && c != '<' && c != '>' && c != '"') {
            i++;
            continue;
        }
        apress_buf_put(b, s + run, at - run);
        if (c < 0x80) {
            i++;
            if (c == '&') BS(b, "&amp;");
            else if (c == '<') BS(b, "&lt;");
            else if (c == '>') BS(b, "&gt;");
            else if (c == '"') BS(b, attr ? "&quot;" : "\"");
            else if (c == '\n' || c == '\t' || c == '\r') apress_buf_byte(b, attr ? ' ' : c);
        } else {
            apress_utf8_next(s, n, &i, &cp);
            if (cp == 0xFFFD && i == at + 1) BS(b, "\xEF\xBF\xBD"); /* a byte that starts nothing */
            else if (cp != 0xFFFE && cp != 0xFFFF) apress_buf_put(b, s + at, i - at);
        }
        run = i;
    }
    apress_buf_put(b, s + run, n - run);
}

/* a colour for CSS: #rrggbb, or rgba() below full alpha */
APRESS_COLD static const char *css_col(char *t, uint32_t c) {
    if ((c & 255) == 255) snprintf(t, 40, "#%06X", (unsigned)(c >> 8));
    else snprintf(t, 40, "rgba(%u,%u,%u,%.3g)", (unsigned)(c >> 24), (unsigned)(c >> 16 & 255), (unsigned)(c >> 8 & 255), (double)(c & 255) / 255.0);
    return t;
}

/* the writer's printf: %s a string, %t text and %a an attribute value escaped (NULL: nothing), %d an int, %D an int of three
 * digits at least, %n a number (a double: two decimals at most), %c a colour for CSS (0xRRGGBBAA), %% a percent sign */
APRESS_COLD static void xf(apress_buf *b, const char *f, ...) {
    va_list ap;
    char t[48];
    va_start(ap, f);
    for (;;) {
        const char *p = strchr(f, '%'), *s;
        if (!p) {
            BS(b, f);
            break;
        }
        apress_buf_put(b, f, (size_t)(p - f));
        switch (p[1]) {
        case 's': case 't': case 'a':
            if ((s = va_arg(ap, const char *)) != NULL) {
                if (p[1] == 's') BS(b, s);
                else xesc(b, s, strlen(s), p[1] == 'a');
            }
            break;
        case 'd': case 'D':
            snprintf(t, sizeof t, p[1] == 'D' ? "%03d" : "%d", va_arg(ap, int));
            BS(b, t);
            break;
        case 'n':
            apress_fmt_num(t, sizeof t, va_arg(ap, double), 2);
            BS(b, t);
            break;
        case 'c':
            BS(b, css_col(t, va_arg(ap, unsigned)));
            break;
        default:
            apress_buf_byte(b, '%');
        }
        if (!p[1]) break;
        f = p + 2;
    }
    va_end(ap);
}

/* the k-th of the words of s (between NULs) */
APRESS_COLD static const char *nth(const char *s, int k) {
    while (k-- > 0) s += strlen(s) + 1;
    return s;
}

/* the words of " a b " for a class attribute (one space between them, one before them when sep) */
APRESS_COLD static void words(apress_buf *b, const char *s, int sep) {
    while (s && *s) {
        const char *w;
        while (*s == ' ') s++;
        for (w = s; *s && *s != ' '; s++) {}
        if (s > w) {
            if (sep++) apress_buf_byte(b, ' ');
            xesc(b, w, (size_t)(s - w), 1);
        }
    }
}

/* ---------------------------------------------------------------- the writer's state */

typedef struct zent { /* a ZIP entry: its name, its bytes as stored (deflated or not) */
    char name[48];
    uint8_t *data;
    size_t csize, usize;
    uint32_t crc;
    int method;
} zent;

typedef struct aent { /* an anchor: as the book writes it, its chapter, its XML id there */
    const char *raw, *xid;
    int ch;
} aent;

typedef struct dargs { /* ::: name key=value ... title */
    const char *v[15], *rest;
    int n[15], nrest;
} dargs;
enum { DA_BG, DA_KICKER, DA_KICKERC, DA_GOAL, DA_HEAD, DA_BADGE, DA_BAR, DA_TOP, DA_BORDER, DA_ALIGN, DA_DARK };

typedef struct ep {
    apress_doc *d;
    apress_epub_opts o;
    apress_arena A;
    apress_buf x;              /* the document being written */
    int pass, ch, nch, err;
    const apress_block **top;  /* the top-level blocks, their chapters (-1: left out) */
    int *topch, ntop;
    const apress_block *cover_blk;
    int cover;                 /* 0 none, 1 page 0 drawn, 2 the frontmatter's cover_image */
    uint8_t *cover_data;
    size_t cover_size;
    int cover_jpeg, navspine;
    aent *an;                  /* anchors (the first of each raw id) and their index */
    int nan, can, *ah, ahcap;
    struct idk {
        const char *s;
        int ch;
    } *ids;                    /* XML ids given out, by chapter */
    int nids, idcap;
    const char **chtitle;      /* each chapter's first heading (pass 1) */
    uint8_t *chsvg;            /* each chapter holds an svg element (pass 2) */
    int *fnch, *fnfirst, nfn;  /* by footnote number: the chapter of its first reference, that reference written */
    const char **fnxid, **fnrxid;
    const apress_footnote **fnby;
    int *pend, npend;          /* the footnotes of the chapter, in the order first met */
    int fig, eq, svgk, nsvg, nolink, depth, incols;
    const void *last_aid;
    int *tocix, tocixcap;      /* headings -> contents entries (by the id's pointer) */
    int *imgno, nimgno, nimg;  /* d->images -> img001 ... */
    zent *z;
    int nz, cz;
    uint8_t cps[8192];         /* the code points the book writes (BMP), and those of its code */
    uint8_t cpm[8192];
    char modified[24];
    const char *lang, *title;
} ep;

/* ---------------------------------------------------------------- ZIP (OCF 3.3) */

/* the bytes of an entry: deflated (raw RFC 1951: the zlib stream without its 2-byte head and Adler-32) when smaller */
APRESS_COLD static void zadd(ep *e, const char *name, const uint8_t *p, size_t n, int pack) {
    zent *z;
    apress_buf c;
    if (e->err) return;
    if (e->nz == e->cz) {
        int nc = e->cz ? e->cz * 2 : 32;
        zent *q = (zent *)realloc(e->z, sizeof(zent) * (size_t)nc);
        if (!q) {
            e->err = 1;
            return;
        }
        e->z = q;
        e->cz = nc;
    }
    z = &e->z[e->nz];
    memset(z, 0, sizeof *z);
    snprintf(z->name, sizeof z->name, "%s", name);
    z->usize = n;
    z->crc = apress_crc32(0, p, n);
    memset(&c, 0, sizeof c);
    if (pack && n > 0 && !apress_zlib_compress(p, n, APRESS_ZLIB_DEFAULT, &c) && !c.err && c.n > 6 && c.n - 6 < n) {
        z->method = 8;
        z->csize = c.n - 6;
        memmove(c.p, c.p + 2, z->csize);
        z->data = c.p;
    } else {
        apress_buf_free(&c);
        z->data = (uint8_t *)malloc(n ? n : 1);
        if (!z->data) {
            e->err = 1;
            return;
        }
        if (n) memcpy(z->data, p, n);
        z->csize = n;
    }
    e->nz++;
}

APRESS_COLD static void le(apress_buf *b, uint32_t v, int bytes) {
    while (bytes-- > 0) apress_buf_byte(b, (int)(v & 255)), v >>= 8;
}

/* seconds since 1970 to a civil date and time, UTC (H. Hinnant's days_from_civil, backwards) */
APRESS_COLD static void civil(int64_t t, int *v) {
    int64_t days = t >= 0 ? t / 86400 : -((-t + 86399) / 86400), rem = t - days * 86400, z = days + 719468, era, doe, yoe, doy, mp;
    era = (z >= 0 ? z : z - 146096) / 146097;
    doe = z - era * 146097;
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp = (5 * doy + 2) / 153;
    v[2] = (int)(doy - (153 * mp + 2) / 5 + 1);
    v[1] = (int)(mp < 10 ? mp + 3 : mp - 9);
    v[0] = (int)(yoe + era * 400 + (v[1] <= 2));
    v[3] = (int)(rem / 3600), v[4] = (int)(rem / 60 % 60), v[5] = (int)(rem % 60);
}

/* the container: local headers and data, the central directory, its end; every entry's time 2026-01-01 00:00 when when is 0 */
APRESS_COLD static int zfinish(ep *e, int64_t when, apress_buf *out) {
    unsigned dt = 0, dd = 0x5C21;
    size_t cd = 0, off;
    int i, v[6], pass;
    if (when) {
        civil(when, v);
        if (v[0] >= 1980 && v[0] <= 2107) dt = (unsigned)(v[3] << 11 | v[4] << 5 | v[5] / 2), dd = (unsigned)((v[0] - 1980) << 9 | v[1] << 5 | v[2]);
    }
    for (pass = 0; pass < 2; pass++) { /* the local headers with their data, then the central directory */
        if (pass) cd = out->n;
        for (i = 0, off = 0; i < e->nz; i++) {
            zent *z = &e->z[i];
            size_t nl = strlen(z->name);
            le(out, pass ? 0x02014B50u : 0x04034B50u, 4);
            if (pass) le(out, 20, 2); /* made by: MS-DOS, 2.0 */
            le(out, 20, 2);
            le(out, i ? 0x0800 : 0, 2); /* UTF-8 names (the mimetype: no flag at all) */
            le(out, (uint32_t)z->method, 2);
            le(out, dt, 2);
            le(out, dd, 2);
            le(out, z->crc, 4);
            le(out, (uint32_t)z->csize, 4);
            le(out, (uint32_t)z->usize, 4);
            le(out, (uint32_t)nl, 2);
            le(out, 0, 2);
            if (pass) le(out, 0, 6), le(out, 0, 4), le(out, (uint32_t)off, 4); /* comment, disk, attributes; the local header */
            apress_buf_put(out, z->name, nl);
            if (!pass) apress_buf_put(out, z->data, z->csize);
            off += 30 + nl + z->csize;
        }
    }
    off = out->n - cd;
    le(out, 0x06054B50u, 4);
    le(out, 0, 4);
    le(out, (uint32_t)e->nz, 2);
    le(out, (uint32_t)e->nz, 2);
    le(out, (uint32_t)off, 4);
    le(out, (uint32_t)cd, 4);
    le(out, 0, 2);
    return out->err || out->n > 0xFFFFFFF0u || e->nz > 0xFFFF ? -1 : 0;
}

/* ---------------------------------------------------------------- anchors and XML ids */

static unsigned hstr(const char *s, int ch) { return apress_hash(s) * 31u + (unsigned)ch; }

APRESS_COLD static const aent *afind(const ep *e, const char *raw) {
    unsigned h, m;
    if (!raw || !e->ahcap) return NULL;
    m = (unsigned)e->ahcap - 1;
    for (h = apress_hash(raw) & m; e->ah[h]; h = (h + 1) & m)
        if (!strcmp(e->an[e->ah[h] - 1].raw, raw)) return &e->an[e->ah[h] - 1];
    return NULL;
}

APRESS_COLD static void aadd(ep *e, const char *raw, const char *xid) {
    unsigned h, m;
    int i;
    if (!raw || !raw[0] || afind(e, raw)) return;
    if (e->nan == e->can) {
        int nc = e->can ? e->can * 2 : 64;
        aent *q = (aent *)realloc(e->an, sizeof(aent) * (size_t)nc);
        if (!q) {
            e->err = 1;
            return;
        }
        e->an = q;
        e->can = nc;
    }
    if ((e->nan + 1) * 2 > e->ahcap) {
        int nc = e->ahcap ? e->ahcap * 2 : 128;
        int *q = (int *)calloc((size_t)nc, sizeof(int));
        if (!q) {
            e->err = 1;
            return;
        }
        free(e->ah);
        e->ah = q;
        e->ahcap = nc;
        for (i = 0; i < e->nan; i++) {
            for (h = apress_hash(e->an[i].raw) & (unsigned)(nc - 1); e->ah[h]; h = (h + 1) & (unsigned)(nc - 1)) {}
            e->ah[h] = i + 1;
        }
    }
    e->an[e->nan].raw = raw;
    e->an[e->nan].xid = xid;
    e->an[e->nan].ch = e->ch;
    m = (unsigned)e->ahcap - 1;
    for (h = apress_hash(raw) & m; e->ah[h]; h = (h + 1) & m) {}
    e->ah[h] = ++e->nan;
}

/* 1 when (chapter, s) was given out already; else it is taken */
APRESS_COLD static int idtake(ep *e, const char *s) {
    unsigned h, m;
    int i;
    if ((e->nids + 1) * 2 > e->idcap) {
        int nc = e->idcap ? e->idcap * 2 : 256;
        struct idk *q = (struct idk *)calloc((size_t)nc, sizeof *q);
        if (!q) {
            e->err = 1;
            return 0;
        }
        for (i = 0; i < e->idcap; i++)
            if (e->ids[i].s) {
                for (h = hstr(e->ids[i].s, e->ids[i].ch) & (unsigned)(nc - 1); q[h].s; h = (h + 1) & (unsigned)(nc - 1)) {}
                q[h] = e->ids[i];
            }
        free(e->ids);
        e->ids = q;
        e->idcap = nc;
    }
    m = (unsigned)e->idcap - 1;
    for (h = hstr(s, e->ch) & m; e->ids[h].s; h = (h + 1) & m)
        if (e->ids[h].ch == e->ch && !strcmp(e->ids[h].s, s)) return 1;
    e->ids[h].s = s;
    e->ids[h].ch = e->ch;
    e->nids++;
    return 0;
}

/* a character an id keeps: NameChar's ranges without the colon and '-' (above U+00BF NameStartChar's and the combining marks),
 * but the CJK and fullwidth punctuation, U+3001 - U+303F and U+FF00 - U+FFEF, and the specials after them */
APRESS_COLD static int name_cp(uint32_t c) {
    static const uint32_t R[] = {'.', '.', '0', '9', 'A', 'Z', '_', '_', 'a', 'z', 0xB7, 0xB7, 0xC0, 0xD6, 0xD8, 0xF6, 0xF8, 0x37D,
                                 0x37F, 0x1FFF, 0x200C, 0x200D, 0x2070, 0x218F, 0x2C00, 0x2FEF, 0x3040, 0xD7FF, 0xF900, 0xFDCF,
                                 0xFDF0, 0xFEFF, 0x10000, 0xEFFFF}; /* (first, last) */
    unsigned i;
    for (i = 0; i < sizeof R / sizeof R[0]; i += 2)
        if (c - R[i] <= R[i + 1] - R[i]) return 1;
    return 0;
}

/* an XML id of raw, unique in the chapter: an NCName (the characters it cannot hold '-', never two '-' together nor one at its
 * end), "id-" before one that does not start with [A-Za-z_] (or starts with ap-, the writer's own), -2, -3 ... after one already
 * given out */
APRESS_COLD static const char *xmlid(ep *e, const char *raw) {
    size_t n = raw ? strlen(raw) : 0, i = 0;
    char *s = (char *)apress_alloc(&e->A, n * 3 + 16);
    uint32_t cp;
    int k = 0, dup;
    if (!s) {
        e->err = 1;
        return "id";
    }
    while (i < n && apress_utf8_next(raw, n, &i, &cp)) {
        if (!k && (!(((cp | 32) >= 'a' && (cp | 32) <= 'z') || cp == '_') || (n >= 3 && !memcmp(raw, "ap-", 3)))) memcpy(s, "id-", 3), k = 3;
        if (name_cp(cp)) k += apress_utf8_put(cp, s + k);
        else if (s[k - 1] != '-') s[k++] = '-'; /* (k > 0: a first character not a letter has "id-" before it) */
    }
    while (k && s[k - 1] == '-') k--;
    if (!k) memcpy(s, "id", 2), k = 2;
    s[k] = 0;
    for (dup = 2; idtake(e, s) && dup < 100000; dup++) {
        char *q = (char *)apress_alloc(&e->A, (size_t)k + 12);
        if (!q) return s;
        snprintf(q, (size_t)k + 12, "%s-%d", s, dup);
        if (!idtake(e, q)) return q;
    }
    return s;
}

/* an anchor of the book: its XML id here; the first of a raw id (pass 1) is what links reach */
APRESS_COLD static const char *anchor(ep *e, const char *raw) {
    const char *x = xmlid(e, raw);
    if (e->pass == 1) aadd(e, raw, x);
    return x;
}

/* " id=..." of an anchor (none for NULL); its XML id */
APRESS_COLD static const char *put_id(ep *e, const char *raw) {
    const char *x;
    if (!raw || !raw[0]) return NULL;
    xf(O, " id=\"%a\"", x = anchor(e, raw));
    return x;
}

/* an anchor the writer makes ("fn-3", "eq-2", "fig-1"): its raw name in the arena */
APRESS_COLD static const char *rawf(ep *e, const char *f, int n) {
    char t[32];
    snprintf(t, sizeof t, f, n);
    return apress_strndup(&e->A, t, strlen(t));
}

/* where a link goes: 1 an anchor of the book (*a), 2 a web or mail address, 0 nowhere (a missing anchor, a local file) */
APRESS_COLD static int target(const ep *e, const char *h, const aent **a) {
    *a = NULL;
    if (!h || !h[0]) return 0;
    if (h[0] == '#') return (*a = afind(e, h + 1)) != NULL;
    return !strncmp(h, "http://", 7) || !strncmp(h, "https://", 8) || !strncmp(h, "mailto:", 7) ? 2 : 0;
}

/* " href=..." to an anchor (from chapter here; pre: the chapters' folder from where it is written), or an address */
APRESS_COLD static void put_href(ep *e, const char *h, const aent *a, const char *pre, int here) {
    if (!a) xf(O, " href=\"%a\"", h);
    else if (a->ch != here || pre[0]) xf(O, " href=\"%sch%D.xhtml#%a\"", pre, a->ch + 1, a->xid);
    else xf(O, " href=\"#%a\"", a->xid);
}

/* ---------------------------------------------------------------- SVG from the display list (charts, TeX) */

#define MATH_INK 0x010203FFu /* math drawn in this colour comes out in the text's own (currentColor) */

APRESS_COLD static void svg_paint(ep *e, const char *what, uint32_t c) {
    if (!(c & 255)) xf(O, " %s=\"none\"", what);
    else if (c == MATH_INK) xf(O, " %s=\"currentColor\"", what);
    else xf(O, " %s=\"%c\"", what, c | 255);
    if ((c & 255) && (c & 255) < 255) xf(O, " %s-opacity=\"%n\"", what, (double)(c & 255) / 255.0);
}

/* a stroke: its colour, width and dashes */
APRESS_COLD static void svg_stroke(ep *e, const apress_item *it, float w) {
    svg_paint(e, "stroke", it->stroke);
    xf(O, " stroke-width=\"%n\"", (double)(w > 0 ? w : 1));
    if (it->kind != IT_RECT && it->b > 0) xf(O, " stroke-dasharray=\"%n %n\"", (double)it->b, (double)(it->c > 0 ? it->c : it->b));
}

/* the items of a chart or of TeX (rectangles, lines, paths, text) as SVG elements, inside an <svg> already open */
APRESS_COLD static void svg_items(ep *e, const apress_item *v, int n) {
    int i, k;
    for (i = 0; i < n && !O->err; i++) {
        const apress_item *it = &v[i];
        switch (it->kind) {
        case IT_RECT:
            if (!(it->fill & 255) && !((it->stroke & 255) && it->b > 0)) break;
            xf(O, "<rect x=\"%n\" y=\"%n\" width=\"%n\" height=\"%n\" rx=\"%n\"", (double)it->x, (double)it->y, (double)(it->w > 0 ? it->w : 0),
               (double)(it->h > 0 ? it->h : 0), (double)(it->a > 0 ? it->a : 0));
            svg_paint(e, "fill", it->fill);
            if ((it->stroke & 255) && it->b > 0) svg_stroke(e, it, it->b);
            BS(O, "/>");
            break;
        case IT_LINE:
            xf(O, "<line x1=\"%n\" y1=\"%n\" x2=\"%n\" y2=\"%n\"", (double)it->x, (double)it->y, (double)it->w, (double)it->h);
            svg_stroke(e, it, it->a);
            BS(O, "/>");
            break;
        case IT_PATH: {
            const float *p = it->u.path.pts;
            BS(O, "<path d=\"");
            for (k = 0; k < it->u.path.nops; k++) {
                int op = it->u.path.ops[k], m = op == 'C' ? 3 : op == 'Z' ? 0 : 1, q;
                apress_buf_byte(O, op == 'M' || op == 'L' || op == 'C' ? op : 'Z');
                for (q = 0; q < m; q++, p += 2) xf(O, q ? " %n %n" : "%n %n", (double)p[0], (double)p[1]);
            }
            apress_buf_byte(O, '"');
            svg_paint(e, "fill", it->fill);
            if (it->flags & IF_EVENODD) BS(O, " fill-rule=\"evenodd\"");
            if ((it->stroke & 255) && it->a > 0) svg_stroke(e, it, it->a);
            BS(O, "/>");
            break;
        }
        case IT_TEXT: {
            const char *s = it->u.text.s;
            size_t j = 0, len = (size_t)(it->u.text.len > 0 ? it->u.text.len : 0);
            float adv = 0;
            uint32_t cp;
            int q = 0;
            if (!s || !len) break;
            while (apress_utf8_next(s, len, &j, &cp)) adv += apress_advance(e->d, it->font, cp, it->a) + (it->u.text.extra ? it->u.text.extra[q] : 0), q++;
            xf(O, "<text x=\"%n\" y=\"%n\" font-size=\"%n\"%s%s", (double)it->x, (double)it->y, (double)it->a, it->flags & IF_BOLD ? " font-weight=\"bold\"" : "",
               it->flags & IF_ITALIC ? " font-style=\"italic\"" : "");
            svg_paint(e, "fill", it->fill);
            if (it->b != 0) xf(O, " transform=\"rotate(%n %n %n)\"", (double)(it->b * 180.0f / AP_PI), (double)it->x, (double)it->y);
            if (q > 1 && adv > 0) xf(O, " textLength=\"%n\"", (double)adv); /* the run as wide as in the PDF, whatever the reader's font */
            apress_buf_byte(O, '>');
            xesc(O, s, len, 0);
            BS(O, "</text>");
            break;
        }
        default: /* charts and TeX hold no gradient, clip or picture */
            break;
        }
    }
}

/* an <svg> of the box (x0, y0, w, h) of its items' space, left open for more attributes: em > 0 (inline math) sized in ems of
 * the text, else as wide as its box at most (book.css) */
APRESS_COLD static void svg_open(ep *e, float x0, float y0, float w, float h, float em, const char *cls) {
    e->chsvg[e->ch] = 1;
    e->nsvg++;
    if (w <= 0) w = 1;
    if (h <= 0) h = 1;
    xf(O, "%s xml:space=\"preserve\" viewBox=\"%n %n %n %n\" class=\"%s\" role=\"img\"", SVGNS, (double)x0, (double)y0, (double)w, (double)h, cls);
    if (em > 0) xf(O, " width=\"%nem\" height=\"%nem\" style=\"vertical-align:%nem\"", (double)(w / em), (double)(h / em), (double)(-(y0 + h) / em));
    else xf(O, " width=\"%n\" height=\"%n\"", (double)w, (double)h);
}

/* TeX as SVG: inline (display 0) in ems of the text, display as a block */
APRESS_COLD static void math_svg(ep *e, const char *tex, int len, int display, int line) {
    apress_mbox m;
    float size = e->d->base > 0 ? e->d->base : 10;
    if (e->pass == 1) return;
    apress_math(e->d, tex, len, size, display, MATH_INK, line, &m);
    svg_open(e, 0, -m.asc, m.w, m.asc + m.desc, size, display ? "ap-math-d" : "ap-math-i");
    BS(O, " aria-label=\"");
    xesc(O, tex, (size_t)(len > 0 ? len : 0), 1);
    BS(O, "\">");
    svg_items(e, m.items, m.n);
    BS(O, "</svg>");
}

/* ---------------------------------------------------------------- ::: svg: the book's own SVG as well-formed XML */

/* the names SVG spells with capitals (the others are written as the book writes them) */
static const char SVG_TAGS[] = " clipPath linearGradient radialGradient textPath feBlend feColorMatrix feComponentTransfer feComposite feFlood "
                               "feGaussianBlur feMerge feMergeNode feOffset feDropShadow ";
static const char SVG_ATTRS[] = " viewBox refX refY markerWidth markerHeight markerUnits gradientUnits gradientTransform preserveAspectRatio "
                                "spreadMethod patternUnits patternContentUnits patternTransform clipPathUnits maskUnits maskContentUnits "
                                "textLength lengthAdjust startOffset stdDeviation filterUnits primitiveUnits pathLength ";

/* the spelling a name has in SVG (viewBox for viewbox ...) from a list, else the name as written */
APRESS_COLD static void svg_name(apress_buf *b, const char *list, const char *s, int n) {
    const char *p = list;
    while (*p) {
        const char *w;
        int k;
        while (*p == ' ') p++;
        for (w = p; *p && *p != ' '; p++) {}
        for (k = 0; p - w == n && k < n && (w[k] | 32) == (s[k] | 32); k++) {}
        if (p - w == n && k == n) {
            s = w;
            break;
        }
    }
    apress_buf_put(b, s, (size_t)n);
}

APRESS_COLD static int is_name(char c, int first) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == ':' || (!first && ((c >= '0' && c <= '9') || c == '-' || c == '.'));
}

/* an attribute's value or text: & kept when it starts an entity XML knows (&#160; for &nbsp;), else &amp; */
APRESS_COLD static void svg_text(apress_buf *b, const char *s, int n, int attr) {
    int i = 0, run = 0;
    while (i < n) {
        int k = i + 1, hex;
        if (s[i] != '&') {
            i++;
            continue;
        }
        xesc(b, s + run, (size_t)(i - run), attr);
        hex = k + 1 < n && s[k] == '#' && (s[k + 1] | 32) == 'x';
        if (k < n && s[k] == '#')
            for (k += 1 + hex; k < n && ((s[k] >= '0' && s[k] <= '9') || (hex && (s[k] | 32) >= 'a' && (s[k] | 32) <= 'f')); k++) {}
        else
            while (k < n && (s[k] | 32) >= 'a' && (s[k] | 32) <= 'z') k++;
        if (k < n && s[k] == ';' && k > i + 2 + hex && (s[i + 1] == '#' || apress_word_index(" amp lt gt quot apos ", s + i + 1, k - i - 1, 0) >= 0)) {
            long v = s[i + 1] != '#' ? 32 : strtol(s + i + 2 + hex, NULL, hex ? 16 : 10);
            if (v == 9 || v == 10 || v == 13 || (v >= 32 && v <= 0xD7FF) || (v >= 0xE000 && v <= 0xFFFD) || (v >= 0x10000 && v <= 0x10FFFF))
                apress_buf_put(b, s + i, (size_t)(k - i + 1));
            i = k + 1;
        } else if (k < n && s[k] == ';' && k - i == 5 && !memcmp(s + i + 1, "nbsp", 4)) {
            BS(b, "&#160;");
            i = k + 1;
        } else {
            BS(b, "&amp;");
            i++;
        }
        run = i;
    }
    xesc(b, s + run, (size_t)(n - run), attr);
}

/* a value with each url(#x) (and, for an href, a leading #x) renamed #ap-sK-x: the drawing's ids, apart from every other's in the
 * chapter (a colour's #rrggbb left alone) */
APRESS_COLD static void svg_value(ep *e, int k, const char *s, int n, int href) {
    int i, run = 0;
    for (i = 0; i < n; i++)
        if (s[i] == '#' && (i == 0 ? href : s[i - 1] == '(' || ((s[i - 1] == '"' || s[i - 1] == '\'') && i > 1 && s[i - 2] == '('))) {
            svg_text(O, s + run, i - run, 1);
            xf(O, "#ap-s%d-", k);
            run = i + 1;
        }
    svg_text(O, s + run, n - run, 1);
}

/* the book's SVG source as XML, in one pass: its own root (viewBox from the block's argument or from an <svg> of the source),
 * each element and attribute name as SVG spells it, every element closed, ids and references renamed apart from the chapter's,
 * no script, event attribute, foreign object or reference outside the drawing; theme colours (ink, accent ...) as the book's
 * own, a colour of var() moved into style (where CSS reads it); the theme's ink the fill of what sets none */
APRESS_COLD static void svg_raw(ep *e, const apress_block *b) {
    const char *s = b->text ? b->text : "", *end = s + (b->len > 0 ? b->len : 0), *p, *skn = NULL;
    float vb[4] = {0, 0, 0, 0};
    int nvb = 0, k = ++e->svgk, depth = 0, skip = 0, skl = 0, rooted = 0;
    struct {
        const char *s;
        int n, out;
    } st[64];
    for (p = b->lang ? b->lang : ""; *p && nvb < 4;) { /* the argument: viewbox=W H, W H, viewbox="x y w h" */
        char *q;
        double v = strtod(p, &q);
        if (q > p && ((*p >= '0' && *p <= '9') || *p == '-' || *p == '.')) vb[nvb++] = (float)v, p = q;
        else p++;
    }
    if (nvb == 2) vb[2] = vb[0], vb[3] = vb[1], vb[0] = vb[1] = 0, nvb = 4;
    else if (nvb != 4) nvb = 0;
    e->chsvg[e->ch] = 1;
    e->nsvg++;
    for (p = s; p <= end && !O->err;) {
        const char *lt = p < end ? (const char *)memchr(p, '<', (size_t)(end - p)) : NULL, *ns, *ne, *an[32], *av[32];
        int close, selfc = 0, nl, i, j, q, pushed, anl[32], avl[32], na = 0, top;
        apress_buf sty;
        if (!lt) lt = end;
        if (rooted && !skip && lt > p) svg_text(O, p, (int)(lt - p), 0);
        if (lt >= end) break;
        p = lt + 1;
        if ((end - p >= 3 && !memcmp(p, "!--", 3)) || (end - p >= 8 && !memcmp(p, "![CDATA[", 8))) { /* a comment; CDATA as text */
            int cd = p[1] == '[';
            const char *c = p + (cd ? 8 : 3);
            while (c + 2 < end && memcmp(c, cd ? "]]>" : "-->", 3)) c++;
            if (cd && rooted && !skip) xesc(O, p + 8, (size_t)((c + 2 < end ? c : end) - (p + 8)), 0);
            p = c + 2 < end ? c + 3 : end;
            continue;
        }
        if (p < end && (*p == '!' || *p == '?')) { /* a declaration, a processing instruction */
            while (p < end && *p != '>') p++;
            p += p < end;
            continue;
        }
        close = p < end && *p == '/';
        ns = p + close;
        for (ne = ns; ne < end && is_name(*ne, ne == ns); ne++) {}
        nl = (int)(ne - ns);
        if (!nl) { /* a lone < */
            if (rooted && !skip) BS(O, "&lt;");
            continue;
        }
        for (p = ne; p < end && *p != '>';) { /* the attributes */
            const char *x0, *v0 = NULL, *v1 = NULL;
            if (*p == '/' && p + 1 < end && p[1] == '>') {
                selfc = 1;
                p++;
                break;
            }
            if (close || !is_name(*p, 1)) {
                p++;
                continue;
            }
            for (x0 = p; p < end && is_name(*p, 0); p++) {}
            q = (int)(p - x0);
            while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
            if (p < end && *p == '=') {
                for (p++; p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'); p++) {}
                if (p < end && (*p == '"' || *p == '\'')) {
                    char qc = *p++;
                    for (v0 = p; p < end && *p != qc; p++) {}
                    v1 = p;
                    p += p < end;
                } else {
                    for (v0 = p; p < end && *p != ' ' && *p != '>' && *p != '\t' && *p != '\n' && *p != '\r' && !(*p == '/' && p + 1 < end && p[1] == '>'); p++) {}
                    v1 = p;
                }
            }
            if (na < 32) an[na] = x0, anl[na] = q, av[na] = v0 ? v0 : x0, avl[na++] = v0 ? (int)(v1 - v0) : q;
        }
        p += p < end;
        if (skip) { /* inside a left-out element: only its own name counts */
            if (nl == skl && !memcmp(ns, skn, (size_t)nl)) skip += close ? -1 : !selfc;
            continue;
        }
        top = nl == 3 && !apress_word_index(" svg ", ns, 3, 1) && depth == 0 && !close;
        if (!rooted) { /* our root, at the first tag: the view box of the source's own root when the argument gives none */
            for (i = 0; top && i < na && !nvb; i++)
                if (anl[i] == 7 && !apress_word_index(" viewbox ", an[i], 7, 1)) {
                    const char *z = av[i], *ze = av[i] + avl[i];
                    while (z < ze && nvb < 4) {
                        char *q2;
                        double v = strtod(z, &q2);
                        if (q2 > z && q2 <= ze) vb[nvb++] = (float)v, z = q2;
                        else z++;
                    }
                    if (nvb != 4) nvb = 0;
                }
            if (!nvb || !(vb[2] > 0 && vb[3] > 0) || vb[2] > 1e6f || vb[3] > 1e6f) vb[0] = vb[1] = 0, vb[2] = 400, vb[3] = 200;
            xf(O, "%s xmlns:xlink=\"http://www.w3.org/1999/xlink\" viewBox=\"%n %n %n %n\" width=\"%n\" height=\"%n\" font-size=\"12\" role=\"img\" fill=\"%c\"",
               SVGNS, (double)vb[0], (double)vb[1], (double)vb[2], (double)vb[3], (double)vb[2], (double)vb[3], e->d->th->ink | 255);
            if (!e->d->css) xf(O, " color=\"%c\"", e->d->th->ink | 255);
            BS(O, " class=\"ap-svg-fluid");
            words(O, b->cls, 1);
            apress_buf_byte(O, '"');
            put_id(e, b->css_id);
            apress_buf_byte(O, '>');
            rooted = 1;
        }
        if (close) {
            for (j = depth - 1; j >= 0 && !(st[j].n == nl && !memcmp(st[j].s, ns, (size_t)nl)); j--) {}
            while (j >= 0 && depth > j) { /* closes what is open above it too; a name not open (a stray </svg>) closes nothing */
                depth--;
                if (st[depth].out) BS(O, "</"), svg_name(O, SVG_TAGS, st[depth].s, st[depth].n), apress_buf_byte(O, '>');
            }
            continue;
        }
        if (top) continue; /* the source's own root: ours stands for it */
        if (apress_word_index(" script foreignobject iframe object embed handler image audio video ", ns, nl, 1) >= 0 || memchr(ns, ':', (size_t)nl)) {
            if (!selfc) skn = ns, skl = nl, skip = 1; /* left out with what it holds */
            continue;
        }
        pushed = !selfc && depth < 64; /* deeper than 64: written closed, what it holds after it */
        if (pushed) st[depth].s = ns, st[depth].n = nl, st[depth++].out = !(nl == 1 && (ns[0] | 32) == 'a'); /* an <a>: its content, not the link */
        if (nl == 1 && (ns[0] | 32) == 'a') continue;
        memset(&sty, 0, sizeof sty);
        apress_buf_byte(O, '<');
        svg_name(O, SVG_TAGS, ns, nl);
        for (i = 0; i < na; i++) {
            const char *v = av[i], *nm = an[i], *z = v;
            int vl = avl[i], n2 = anl[i], col, dup = 0, ok = 0, zl = vl;
            uint32_t c = 0;
            for (j = 0; j < i && !dup; j++) /* the same name in any case (viewbox and viewBox: one viewBox) */
                for (dup = anl[j] == n2, q = 0; dup && q < n2; q++) dup = (an[j][q] | 32) == (nm[q] | 32);
            if (dup || (n2 > 2 && (nm[0] | 32) == 'o' && (nm[1] | 32) == 'n') || (n2 == 5 && !memcmp(nm, "style", 5)) || (n2 >= 5 && !memcmp(nm, "xmlns", 5)))
                continue; /* twice, an event, style (below), a namespace (the root's) */
            if (memchr(nm, ':', (size_t)n2) && !(n2 == 10 && !memcmp(nm, "xlink:href", 10)) && !(n2 == 9 && !memcmp(nm, "xml:space", 9)))
                continue; /* a prefix nothing declares */
            if (((n2 == 4 && !memcmp(nm, "href", 4)) || (n2 == 10 && !memcmp(nm, "xlink:href", 10))) && (vl < 2 || v[0] != '#'))
                continue; /* only within the drawing */
            col = apress_word_index(" fill stroke stop-color color flood-color lighting-color ", nm, n2, 1) >= 0;
            for (q = 0; col && q + 4 <= vl && memcmp(v + q, "var(", 4); q++) {}
            if (col && q + 4 <= vl) { /* var() in a colour: a CSS value */
                apress_buf_put(&sty, nm, (size_t)n2);
                apress_buf_byte(&sty, ':');
                apress_buf_put(&sty, v, (size_t)vl);
                apress_buf_byte(&sty, ';');
                continue;
            }
            apress_buf_byte(O, ' ');
            svg_name(O, SVG_ATTRS, nm, n2);
            BS(O, "=\"");
            while (zl > 0 && *z == ' ') z++, zl--;
            while (zl > 0 && z[zl - 1] == ' ') zl--;
            if (n2 == 2 && !memcmp(nm, "id", 2)) {
                xf(O, "ap-s%d-", k);
                for (q = 0; q < vl; q++) apress_buf_byte(O, is_name(v[q], 0) && v[q] != ':' ? v[q] : '-');
            } else {
                if (col && zl > 2 && z[0] != '#' && apress_word_index(" none transparent currentcolor ", z, zl, 1) < 0 && memcmp(z, "url", 3) && memcmp(z, "rgb", 3))
                    c = apress_svg_color(e->d, z, zl, &ok);
                if (ok) xf(O, "%c", c | 255);
                else svg_value(e, k, v, vl, (n2 == 4 && !memcmp(nm, "href", 4)) || (n2 == 10 && !memcmp(nm, "xlink:href", 10)));
            }
            apress_buf_byte(O, '"');
        }
        for (i = 0; i < na; i++) /* the element's own style attribute, after what var() moved there */
            if (anl[i] == 5 && !memcmp(an[i], "style", 5)) {
                apress_buf_put(&sty, av[i], (size_t)avl[i]);
                break;
            }
        if (sty.n) BS(O, " style=\""), svg_value(e, k, (const char *)sty.p, (int)sty.n, 0), apress_buf_byte(O, '"');
        apress_buf_free(&sty);
        BS(O, pushed ? ">" : "/>");
    }
    if (!rooted) { /* nothing but text: an empty drawing of its box */
        if (!nvb || !(vb[2] > 0 && vb[3] > 0) || vb[2] > 1e6f || vb[3] > 1e6f) vb[2] = 400, vb[3] = 200;
        xf(O, "%s viewBox=\"0 0 %n %n\" class=\"ap-svg-fluid\" role=\"img\"", SVGNS, (double)vb[2], (double)vb[3]);
        put_id(e, b->css_id);
        apress_buf_byte(O, '>');
    }
    while (depth > 0)
        if (st[--depth].out) BS(O, "</"), svg_name(O, SVG_TAGS, st[depth].s, st[depth].n), apress_buf_byte(O, '>');
    BS(O, "</svg>");
}

/* ---------------------------------------------------------------- inline content */

/* the elements an inline is in, outermost first: a link (a, or a span with the link's classes and id when it goes nowhere or
 * an <a> holds it already), strong, em, del, mark, a span of classes, of a colour, a capsule */
enum { TG_A, TG_STRONG, TG_EM, TG_DEL, TG_MARK, TG_SPAN, TG_COLOR, TG_PILL };
typedef struct itag {
    int tag, span;             /* span: the link written as a span */
    const void *key;
    uint32_t col;
} itag;

APRESS_COLD static int itags(const ep *e, const apress_inline *in, itag *t) {
    int n = 0, s = in->style;
    memset(t, 0, sizeof(itag) * 8);
    if ((s & ST_LINK) && in->href) t[n].tag = TG_A, t[n++].key = in->href;
    if ((s & ST_STRONG) || ((s & ST_BOLD) && !(s & ST_PILL))) t[n++].tag = TG_STRONG;
    if (s & ST_ITALIC) t[n++].tag = TG_EM;
    if (s & ST_STRIKE) t[n++].tag = TG_DEL;
    if (s & ST_HL) t[n++].tag = TG_MARK;
    if ((s & ST_SPAN) && in->cls) t[n].tag = TG_SPAN, t[n++].key = in->span ? in->span : (const void *)in->cls;
    if (s & ST_COLOR) t[n].tag = TG_COLOR, t[n++].col = in->color;
    if ((s & ST_PILL) && !(e->d->css && ((s & ST_SPAN) || in->acls))) t[n].tag = TG_PILL, t[n++].col = in->color; /* with style sheets {.pill}: a class */
    return n;
}

static const char TAGN[] = "a\0strong\0em\0del\0mark\0span\0span\0span";

APRESS_COLD static void tag_open(ep *e, itag *t, const apress_inline *in) {
    const aent *a = NULL;
    uint32_t c = t->col ? t->col : e->d->th->accent;
    int to;
    switch (t->tag) {
    case TG_A:
        to = e->nolink ? 0 : target(e, in->href, &a);
        t->span = !to;
        BS(O, to ? "<a" : "<span");
        if (in->acls) BS(O, " class=\""), words(O, in->acls, 0), apress_buf_byte(O, '"');
        if (in->aid && in->aid != e->last_aid) put_id(e, in->aid), e->last_aid = in->aid; /* its pieces: one id */
        if (to) put_href(e, in->href, a, "", e->ch);
        apress_buf_byte(O, '>');
        return;
    case TG_SPAN:
        BS(O, "<span class=\"");
        words(O, in->cls, 0);
        BS(O, "\">");
        return;
    case TG_COLOR:
        xf(O, "<span style=\"color:%c\">", t->col);
        return;
    case TG_PILL: /* R4's capsule: its colour at 15 %, a border at 55 %, bold text of the colour */
        xf(O, "<span class=\"ap-pill\" style=\"color:%c;background-color:%c;border:1px solid %c\">", c | 255, (c & 0xFFFFFF00u) | 0x26u, (c & 0xFFFFFF00u) | 0x8Cu);
        return;
    default:
        xf(O, "<%s>", nth(TAGN, t->tag));
    }
}

/* a footnote's reference: a noteref link to it (its first reference: id fnref-N, and the footnote goes at the end of this
 * chapter); inside a link a plain number */
APRESS_COLD static void fnref(ep *e, int n) {
    const char *rx = NULL;
    if (n < 1 || n > e->nfn || !e->fnby[n]) {
        xf(O, "<sup>%d</sup>", n);
        return;
    }
    if (!e->fnfirst[n]) {
        e->fnfirst[n] = 1;
        if (e->pass == 1) e->fnch[n] = e->ch;
        if (e->fnch[n] == e->ch && e->npend <= e->nfn) e->pend[e->npend++] = n;
        rx = anchor(e, rawf(e, "fnref-%d", n));
        if (e->pass == 1) e->fnrxid[n] = rx;
    }
    if (e->nolink) {
        BS(O, "<sup");
        if (rx) xf(O, " id=\"%a\"", rx);
        xf(O, ">%d</sup>", n);
        return;
    }
    BS(O, "<sup><a class=\"ap-fnref\" epub:type=\"noteref\"");
    if (rx) xf(O, " id=\"%a\"", rx);
    if (e->pass == 2 && e->fnxid[n] && e->fnch[n] != e->ch) xf(O, " href=\"ch%D.xhtml#%a\"", e->fnch[n] + 1, e->fnxid[n]);
    else xf(O, " href=\"#%a\"", e->pass == 2 ? e->fnxid[n] : NULL);
    xf(O, ">%d</a></sup>", n);
}

APRESS_COLD static void inlines(ep *e, const apress_inline *in) {
    itag open[8], t[8];
    int no = 0, nt, c, k;
    e->last_aid = NULL;
    for (; in && !O->err; in = in->next) {
        nt = itags(e, in, t);
        for (c = 0; c < no && c < nt && open[c].tag == t[c].tag && open[c].key == t[c].key && open[c].col == t[c].col; c++) {}
        while (no > c) no--, xf(O, "</%s>", open[no].tag == TG_A && open[no].span ? "span" : nth(TAGN, open[no].tag));
        for (k = c; k < nt; k++) tag_open(e, &t[k], in), open[no++] = t[k];
        switch (in->kind) {
        case IL_TEXT: case IL_CODE:
            if (in->kind == IL_CODE) BS(O, "<code>");
            xesc(O, in->s, (size_t)(in->len > 0 ? in->len : 0), 0);
            if (in->kind == IL_CODE) BS(O, "</code>");
            break;
        case IL_MATH:
            math_svg(e, in->s, in->len, 0, 0);
            break;
        case IL_BREAK:
            BS(O, "<br/>");
            break;
        case IL_FNREF:
            fnref(e, in->fn);
            break;
        default:
            break;
        }
    }
    while (no > 0) no--, xf(O, "</%s>", open[no].tag == TG_A && open[no].span ? "span" : nth(TAGN, open[no].tag));
}

/* the footnotes first referenced in this chapter, at its end (and those their own text references) */
APRESS_COLD static void footnotes(ep *e) {
    int i;
    if (!e->npend) return;
    BS(O, "<section class=\"ap-footnotes\" epub:type=\"footnotes\"><hr class=\"ap-fn-rule\"/>\n");
    for (i = 0; i < e->npend && !O->err; i++) {
        int n = e->pend[i];
        const char *x = anchor(e, rawf(e, "fn-%d", n));
        if (e->pass == 1) e->fnxid[n] = x;
        xf(O, "<aside class=\"ap-fn\" epub:type=\"footnote\" id=\"%a\"><p>", x);
        if (e->fnrxid[n]) xf(O, "<a class=\"ap-fnback\" href=\"#%a\">%d.</a> ", e->fnrxid[n], n);
        else xf(O, "<span class=\"ap-fnback\">%d.</span> ", n);
        inlines(e, e->fnby[n]->in);
        BS(O, "</p></aside>\n");
    }
    BS(O, "</section>\n");
    e->npend = 0;
}

/* ---------------------------------------------------------------- blocks */

static void blocks(ep *e, const apress_block *b);
static void blk(ep *e, const apress_block *b);

/* ::: name key=value ... title: as apress_flow.c reads them */
APRESS_COLD static void div_args(const char *s, int len, dargs *a) {
    const char *e = s ? s + len : NULL, *k, *eq, *v, *ve;
    int key;
    memset(a, 0, sizeof *a);
    for (; s; s = ve < e ? ve + (*ve == '"') : e) {
        while (s < e && *s == ' ') s++;
        for (k = eq = s; eq < e && *eq != '=' && *eq != ' '; eq++) {}
        if (eq >= e || *eq != '=' ||
            (key = apress_word_index(" bg kicker kicker_color goal_bar head badge bar top border align dark icon header toc_tag toc_title ", k, (int)(eq - k), 1)) < 0)
            break;
        v = eq + 1 + (eq + 1 < e && eq[1] == '"');
        for (ve = v; ve < e && *ve != (v > eq + 1 ? '"' : ' '); ve++) {}
        a->v[key] = v;
        a->n[key] = (int)(ve - v);
    }
    a->rest = s;
    a->nrest = s ? (int)(e - s) : 0;
    while (a->nrest > 0 && a->rest[a->nrest - 1] == ' ') a->nrest--;
}

/* " class=..": the writer's own classes, then the book's (copied as they are) */
APRESS_COLD static void attrs(ep *e, const char *ap, const apress_block *b) {
    const char *p = b ? b->cls : NULL;
    while (p && *p == ' ') p++;
    if ((ap && ap[0]) || (p && *p)) {
        xf(O, " class=\"%s", ap);
        words(O, p, ap && ap[0]);
        apress_buf_byte(O, '"');
    }
}

/* <tag class=.. id=.. (left open for more attributes) */
APRESS_COLD static void open_el(ep *e, const char *tag, const char *ap, const apress_block *b, const char *idraw) {
    xf(O, "<%s", tag);
    attrs(e, ap, b);
    put_id(e, idraw);
}

/* a container's ground (one colour, or two: a gradient along dir) into its style */
APRESS_COLD static void style_bg(apress_buf *st, const char *v, int n, const char *dir) {
    uint32_t c0, c1;
    int k = v ? apress_colors(v, n, &c0, &c1) : 0;
    if (k == 1) xf(st, "background:%c;", c0);
    else if (k == 2) xf(st, "background:%c;background:linear-gradient(%s,%c,%c);", c0, dir, c0, c1);
}

/* a colour of an argument into a style declaration */
APRESS_COLD static void style_col(apress_buf *st, const char *f, const char *v, int n) {
    uint32_t c;
    if (v && !apress_color(v, n, &c)) xf(st, f, c);
}

APRESS_COLD static void style_put(ep *e, apress_buf *st) {
    if (st->n) {
        BS(O, " style=\"");
        xesc(O, (const char *)st->p, st->n, 1);
        apress_buf_byte(O, '"');
    }
    apress_buf_free(st);
}

/* the whole container a link (any container's href=): its content in an <a> */
APRESS_COLD static int link_open(ep *e, const char *href) {
    const aent *a;
    if (!href || e->nolink || !target(e, href, &a)) return 0;
    BS(O, "<a class=\"ap-blocklink\"");
    put_href(e, href, a, "", e->ch);
    apress_buf_byte(O, '>');
    e->nolink++;
    return 1;
}

/* a container's content, inside its link when it has one */
APRESS_COLD static void content(ep *e, const apress_block *b, const apress_block *kids) {
    int lk = link_open(e, b->href);
    blocks(e, kids);
    if (lk) BS(O, "</a>"), e->nolink--;
}

/* a heading: its number (number_headings: the contents' own) before its text */
APRESS_COLD static void heading(ep *e, const apress_block *b) {
    int lv = b->level < 1 ? 1 : b->level > 4 ? 4 : b->level, t = -1;
    const char *x;
    if (b->id) {
        unsigned m = (unsigned)e->tocixcap - 1, h = (unsigned)(((uintptr_t)b->id >> 3) * 2654435761u) & m;
        for (; e->tocix[h]; h = (h + 1) & m)
            if (e->d->toc[e->tocix[h] - 1].id == b->id) {
                t = e->tocix[h] - 1;
                break;
            }
    }
    xf(O, "<h%d", lv);
    attrs(e, NULL, b);
    x = put_id(e, b->id ? b->id : b->css_id);
    if (e->pass == 1 && b->id && b->css_id) aadd(e, b->css_id, x);
    apress_buf_byte(O, '>');
    if (t >= 0 && e->d->src.meta.number_headings == 1 && e->d->toc[t].title && strchr(e->d->toc[t].title, ' ')) {
        BS(O, "<span class=\"ap-num\">");
        xesc(O, e->d->toc[t].title, (size_t)(strchr(e->d->toc[t].title, ' ') - e->d->toc[t].title), 0);
        BS(O, "</span> ");
    }
    inlines(e, b->in);
    xf(O, "</h%d>\n", lv);
    if (e->pass == 1 && !e->chtitle[e->ch] && t >= 0) e->chtitle[e->ch] = e->d->toc[t].title; /* the chapter's title: its first heading's in the contents */
}

APRESS_COLD static void list(ep *e, const apress_block *b) {
    const apress_block *it;
    const char *tag = b->ordered ? "ol" : "ul";
    open_el(e, tag, NULL, b, b->css_id);
    if (b->ordered && b->start != 1) xf(O, " start=\"%d\"", b->start);
    BS(O, ">\n");
    for (it = b->child; it; it = it->next) {
        if (it->kind != BK_ITEM) {
            BS(O, "<li>");
            blk(e, it);
            BS(O, "</li>\n");
            continue;
        }
        open_el(e, "li", it->task >= 0 ? "ap-task" : NULL, it, it->css_id);
        apress_buf_byte(O, '>');
        if (it->task >= 0) xf(O, "<span class=\"ap-check\">%s</span>", it->task ? "\xE2\x98\x91" : "\xE2\x98\x90");
        if (it->child && it->child->kind == BK_PARA && !it->child->cls && !it->child->css_id) { /* its first paragraph: its own text */
            inlines(e, it->child->in);
            blocks(e, it->child->next);
        } else
            blocks(e, it->child);
        BS(O, "</li>\n");
    }
    xf(O, "</%s>\n", tag);
}

/* code: the tokens apress_code_tokens finds, as span.kw .str .cm .num .fn .punct (the print CSS layer's names) */
APRESS_COLD static void code(ep *e, const apress_block *b) {
    const char *p = b->text ? b->text : "", *end = p + (b->len > 0 ? b->len : 0);
    int state = 0;
    uint8_t *cls = e->pass == 2 && end > p ? (uint8_t *)malloc((size_t)(end - p)) : NULL;
    open_el(e, "pre", "ap-code", b, b->css_id);
    BS(O, "><code>");
    for (;;) {
        const char *q = (const char *)memchr(p, '\n', (size_t)(end - p));
        int len, i, j;
        if (!q) q = end;
        len = (int)(q - p);
        if (cls && len > 0) apress_code_tokens(b->lang, p, len, &state, cls);
        for (i = 0; i < len; i = j) {
            int c = cls ? cls[i] : 0;
            for (j = i + 1; j < len && (!cls || cls[j] == c); j++) {}
            if (c > TK_PLAIN && c <= TK_PUNCT) xf(O, "<span class=\"%s\">", nth("\0kw\0str\0cm\0num\0fn\0punct", c));
            xesc(O, p + i, (size_t)(j - i), 0);
            if (c > TK_PLAIN && c <= TK_PUNCT) BS(O, "</span>");
        }
        if (q >= end) break;
        apress_buf_byte(O, '\n');
        p = q + 1;
    }
    free(cls);
    BS(O, "</code></pre>\n");
}

APRESS_COLD static void table(ep *e, const apress_block *b) {
    int r, c, n = 0;
    const char *p = b->widths;
    BS(O, "<div class=\"ap-table\">");
    open_el(e, "table", NULL, b, b->css_id);
    BS(O, ">\n");
    if (p) { /* widths=18,22,30,30: per cents */
        BS(O, "<colgroup>");
        while (*p && n < b->ncols) {
            char *q;
            double v = strtod(p, &q);
            if (q == p) p++;
            else p = q, n++, xf(O, "<col style=\"width:%n%%\"/>", v > 0 && v < 1000 ? v : 0.0);
        }
        BS(O, "</colgroup>\n");
    }
    for (r = 0; r < b->nrows; r++) {
        BS(O, r == 1 ? "<tbody>\n<tr>" : r ? "<tr>" : "<thead><tr>");
        for (c = 0; c < b->ncols; c++) {
            int al = b->align ? b->align[c] : 0;
            xf(O, "<%s%s>", r ? "td" : "th", al == 1 ? " class=\"ap-c\"" : al == 2 ? " class=\"ap-r\"" : "");
            inlines(e, b->cells ? b->cells[r * b->ncols + c] : NULL);
            BS(O, r ? "</td>" : "</th>");
        }
        BS(O, r ? "</tr>\n" : "</tr></thead>\n");
    }
    BS(O, b->nrows > 1 ? "</tbody></table></div>\n" : "</table></div>\n");
}

/* the EPUB's name of a picture of the book (img001.png ...), given on first use, into b */
APRESS_COLD static void img_name(ep *e, apress_buf *b, int idx) {
    if (idx >= e->nimgno) {
        int nc = e->d->nimages + 8, *q = (int *)realloc(e->imgno, sizeof(int) * (size_t)nc);
        if (!q) {
            e->err = 1;
            return;
        }
        memset(q + e->nimgno, 0, sizeof(int) * (size_t)(nc - e->nimgno));
        e->imgno = q;
        e->nimgno = nc;
    }
    if (!e->imgno[idx]) e->imgno[idx] = ++e->nimg;
    xf(b, "img%D.%s", e->imgno[idx], e->d->images[idx].jpeg ? "jpg" : "png");
}

APRESS_COLD static void image(ep *e, const apress_block *b) {
    int i, idx = -1;
    for (i = 0; b->src && i < e->d->nimages; i++)
        if (!strcmp(e->d->images[i].path, b->src)) {
            idx = e->d->images[i].rgba || e->d->images[i].jpeg ? i : -2;
            break;
        }
    if (idx == -1 && e->pass == 2) idx = apress_image_load(e->d, b->src, b->line);
    if (idx < 0) { /* what it shows, in words */
        open_el(e, "p", "ap-missing", b, b->css_id);
        xf(O, ">%t</p>\n", b->alt && b->alt[0] ? b->alt : b->src);
        return;
    }
    BS(O, "<div class=\"ap-img\">");
    open_el(e, "img", NULL, b, b->css_id);
    BS(O, " src=\"../images/");
    img_name(e, O, idx);
    xf(O, "\" alt=\"%a\"/></div>\n", b->alt ? b->alt : "");
}

APRESS_COLD static void math_block(ep *e, const apress_block *b) {
    char tag[80];
    int tl = 0;
    const char *x;
    if (b->tag && b->tag[0]) tl = snprintf(tag, sizeof tag, "(%s)", b->tag);
    else if (!b->tag && e->d->src.meta.equation_numbers == 1) tl = snprintf(tag, sizeof tag, "(%d)", ++e->eq);
    open_el(e, "div", "ap-math", b, NULL);
    x = put_id(e, tl > 0 && !(b->tag && b->tag[0]) ? rawf(e, "eq-%d", e->eq) : b->css_id); /* the book's numbering: #eq-N */
    if (e->pass == 1 && x && b->css_id && tl > 0 && !(b->tag && b->tag[0])) aadd(e, b->css_id, x);
    apress_buf_byte(O, '>');
    math_svg(e, b->text, b->len, 1, b->line);
    if (tl > 0) xf(O, "<span class=\"ap-eqno\">%t</span>", tag);
    BS(O, "</div>\n");
}

/* a caption's own number ("图 1-1 ...", "Figure 3.2 ..."): its length, else 0 (as apress_flow.c reads it) */
APRESS_COLD static int fig_label(const char *t, int n) {
    int k = n >= 3 && !memcmp(t, "\xE5\x9B\xBE", 3) ? 3 : n >= 7 && !memcmp(t, "Figure ", 7) ? 7 : n >= 5 && !memcmp(t, "Fig. ", 5) ? 5 : 0;
    if (!k) return 0;
    while (k < n && t[k] == ' ') k++;
    if (k >= n || t[k] < '0' || t[k] > '9') return 0;
    while (k < n && t[k] != ' ' && !((unsigned char)t[k] & 0x80)) k++;
    return k < 40 ? k : 0;
}

APRESS_COLD static void figure(ep *e, const apress_block *b) {
    char lab[64];
    const char *x, *text = b->text ? b->text : "", *r;
    int num = ++e->fig, len = b->text ? b->len : 0, fl = fig_label(text, len);
    r = rawf(e, "fig-%d", num);
    open_el(e, "figure", "ap-figure", b, NULL);
    x = put_id(e, b->css_id ? b->css_id : r);
    if (e->pass == 1 && b->css_id) aadd(e, r, x);
    BS(O, ">\n");
    content(e, b, b->child);
    if (fl) snprintf(lab, sizeof lab, "%.*s", fl, text);
    else snprintf(lab, sizeof lab, e->d->lang && e->d->lang[0] == 'z' ? "%s %d" : "%s %d.", apress_label(e->d, LB_FIGURE), num);
    for (text += fl, len -= fl; len > 0 && *text == ' '; text++, len--) {}
    xf(O, "<figcaption><span class=\"ap-figlabel\">%t</span>%s", lab, len > 0 ? " " : "");
    xesc(O, text, (size_t)(len > 0 ? len : 0), 0);
    BS(O, "</figcaption></figure>\n");
}

/* the contents as a tree, one level deeper at most and never an empty list: nested lists of links (nav.xhtml, a {{toc}}: pre the
 * chapters' folder from where it is written, here its chapter, -1 none) or toc.ncx's navPoints (ncx); its depth */
APRESS_COLD static int toc_tree(ep *e, const char *pre, int here, int ncx) {
    apress_doc *d = e->d;
    int i, depth = 0, maxd = 1;
    for (i = 0; i < d->ntoc; i++) {
        const apress_toc_entry *t = &d->toc[i];
        const aent *a = afind(e, t->id);
        int lv = t->level < 1 ? 1 : t->level;
        if (!depth || lv > depth) BS(O, ncx ? "" : "<ol>"), depth++;
        else
            for (BS(O, ncx ? "</navPoint>\n" : "</li>"); depth > lv; depth--) BS(O, ncx ? "</navPoint>\n" : "</ol></li>");
        if (depth > maxd) maxd = depth;
        if (ncx) xf(O, "<navPoint id=\"np%d\" playOrder=\"%d\"><navLabel><text>%t</text></navLabel><content src=\"text/ch%D.xhtml%s%a\"/>", i + 1, i + 1,
                    t->title && t->title[0] ? t->title : "-", a ? a->ch + 1 : 1, a ? "#" : "", a ? a->xid : NULL);
        else {
            BS(O, "\n<li><a");
            if (a) put_href(e, NULL, a, pre, here);
            else xf(O, " href=\"%sch001.xhtml\"", pre);
            xf(O, ">%t</a>", t->title && t->title[0] ? t->title : "-");
        }
    }
    if (depth && !ncx) BS(O, "</li>");
    for (; depth > 0; depth--) BS(O, ncx ? "</navPoint>\n" : depth > 1 ? "</ol></li>" : "</ol>\n");
    return maxd;
}

/* {{toc}}, ::: toc [subtitle]: the contents where the book puts them */
APRESS_COLD static void toc_block(ep *e, const apress_block *b) {
    const char *sub = b->text;
    int n = b->len;
    if (!(sub && n > 0) && e->d->src.meta.toc_subtitle) sub = e->d->src.meta.toc_subtitle, n = (int)strlen(sub);
    open_el(e, "nav", "ap-toc", b, b->css_id);
    xf(O, ">\n<h2 class=\"ap-toc-title\">%t</h2>\n", apress_label(e->d, LB_CONTENTS));
    if (sub && n > 0) BS(O, "<p class=\"ap-toc-sub\">"), inlines(e, apress_parse_inline(e->d, sub, n)), BS(O, "</p>\n");
    toc_tree(e, "", e->ch, 0);
    BS(O, "</nav>\n");
}

APRESS_COLD static void container(ep *e, const apress_block *b) {
    apress_doc *d = e->d;
    apress_buf st;
    dargs A;
    const char *tag = "div";
    memset(&st, 0, sizeof st);
    div_args(b->text, b->len, &A);
    switch (b->sub) {
    case DV_NOTE: case DV_TIP: case DV_IMPORTANT: case DV_WARNING: case DV_CAUTION:
        xf(O, "<aside class=\"ap-callout ap-%s", nth(KIND, b->sub));
        words(O, b->cls, 1);
        apress_buf_byte(O, '"');
        put_id(e, b->css_id);
        style_bg(&st, A.v[DA_BG], A.n[DA_BG], "180deg");
        style_col(&st, "border-left-color:%c;", A.v[DA_BAR], A.n[DA_BAR]);
        style_put(e, &st);
        BS(O, ">\n<p class=\"ap-callout-title\">");
        if (A.nrest) xesc(O, A.rest, (size_t)A.nrest, 0);
        else xf(O, "%t", apress_label(d, LB_NOTE + b->sub));
        BS(O, "</p>\n");
        content(e, b, b->child);
        BS(O, "</aside>\n");
        return;
    case DV_CARD: case DV_OTHER: {
        int dark = A.v[DA_DARK] && apress_word_index(" true yes on 1 ", A.v[DA_DARK], A.n[DA_DARK], 1) >= 0, nh = 0;
        uint32_t h0 = 0x1A222CFFu, h1 = 0;
        if (A.v[DA_HEAD]) nh = apress_colors(A.v[DA_HEAD], A.n[DA_HEAD], &h0, &h1);
        else if (dark && A.nrest) nh = 1; /* a dark card's title on its own bar */
        open_el(e, "div", dark ? "ap-card ap-dark" : "ap-card", b, b->css_id);
        style_bg(&st, A.v[DA_BG], A.n[DA_BG], "180deg");
        style_col(&st, "border-color:%c;", A.v[DA_BORDER], A.n[DA_BORDER]);
        if (!nh) style_col(&st, "border-top:3px solid %c;", A.v[DA_TOP], A.n[DA_TOP]);
        style_col(&st, "border-left:4px solid %c;", A.v[DA_BAR], A.n[DA_BAR]);
        if (A.v[DA_ALIGN] && apress_word_index(" center centre ", A.v[DA_ALIGN], A.n[DA_ALIGN], 1) >= 0) BS(&st, "text-align:center;");
        style_put(e, &st);
        BS(O, ">\n");
        if (nh) xf(O, nh == 2 ? "<div class=\"ap-card-head\" style=\"background:%c;background:linear-gradient(90deg,%c,%c)\"><span class=\"ap-card-title\">"
                              : "<div class=\"ap-card-head\" style=\"background:%c\"><span class=\"ap-card-title\">",
                   h0, h0, h1);
        if (nh || A.nrest || A.v[DA_BADGE]) {
            if (!nh) BS(O, "<p class=\"ap-card-title\">");
            xesc(O, A.rest, (size_t)A.nrest, 0);
            if (nh) BS(O, "</span>");
            if (A.v[DA_BADGE]) BS(O, "<span class=\"ap-badge\">"), xesc(O, A.v[DA_BADGE], (size_t)A.n[DA_BADGE], 0), BS(O, "</span>");
            BS(O, nh ? "</div>\n" : "</p>\n");
        }
        content(e, b, b->child);
        BS(O, "</div>\n");
        return;
    }
    case DV_COLUMNS: {
        const apress_block *c;
        open_el(e, "div", "ap-columns", b, b->css_id);
        BS(O, ">\n");
        e->incols++;
        for (c = b->child; c; c = c->next)
            if (c->kind == BK_DIV && c->sub == DV_COL) {
                open_el(e, "div", "ap-col", c, c->css_id);
                if (c->weight > 0 && (c->weight < 0.999f || c->weight > 1.001f)) xf(O, " style=\"flex-grow:%n\"", (double)c->weight);
                BS(O, ">\n");
                content(e, c, c->child);
                BS(O, "</div>\n");
            } else {
                BS(O, "<div class=\"ap-col\">\n");
                blk(e, c);
                BS(O, "</div>\n");
            }
        e->incols--;
        BS(O, "</div>\n");
        return;
    }
    case DV_FIGURE:
        figure(e, b);
        return;
    case DV_SVG:
        BS(O, "<div class=\"ap-svg\">");
        if (e->pass == 2) svg_raw(e, b);
        else put_id(e, b->css_id); /* the same ids in both passes */
        BS(O, "</div>\n");
        return;
    case DV_CHART:
        open_el(e, "figure", "ap-chart", b, b->css_id);
        apress_buf_byte(O, '>');
        if (e->pass == 2) {
            apress_ivec v;
            float h = 0, w = d->cw > 0 ? d->cw : 400;
            memset(&v, 0, sizeof v);
            apress_chart(d, b->text, b->len, w, &v, &h, b->line);
            if (h > 0 && !v.oom) {
                svg_open(e, 0, 0, w, h, 0, "ap-svg-fluid");
                BS(O, ">");
                svg_items(e, v.p, v.n);
                BS(O, "</svg>");
            }
            apress_iv_free(&v);
        }
        BS(O, "</figure>\n");
        return;
    case DV_BANNER:
        open_el(e, "header", "ap-banner", b, b->css_id);
        style_bg(&st, A.v[DA_BG], A.n[DA_BG], "135deg");
        style_put(e, &st);
        BS(O, ">\n");
        if (A.v[DA_KICKER]) {
            BS(O, "<p class=\"ap-kicker\"");
            style_col(&st, "color:%c;", A.v[DA_KICKERC], A.n[DA_KICKERC]);
            style_put(e, &st);
            apress_buf_byte(O, '>');
            xesc(O, A.v[DA_KICKER], (size_t)A.n[DA_KICKER], 0);
            BS(O, "</p>\n");
        }
        content(e, b, b->child);
        BS(O, "</header>\n");
        return;
    case DV_GOAL: case DV_COL:
        open_el(e, "div", b->sub == DV_GOAL ? "ap-goal" : "ap-col", b, b->css_id);
        BS(O, ">\n");
        content(e, b, b->child);
        BS(O, "</div>\n");
        return;
    case DV_DIV:
        tag = b->lang && !strcmp(b->lang, "section") ? "section" : b->lang && !strcmp(b->lang, "a") && !e->nolink ? "a" : "div";
        open_el(e, tag, NULL, b, b->css_id);
        if (tag[0] == 'a') { /* ::: a href=#ch1: the element itself the link, nothing in it another */
            const aent *a;
            if (target(e, b->href, &a)) put_href(e, b->href, a, "", e->ch);
            BS(O, ">\n");
            e->nolink++;
            blocks(e, b->child);
            e->nolink--;
        } else {
            BS(O, ">\n");
            content(e, b, b->child);
        }
        xf(O, "</%s>\n", tag);
        return;
    default: /* ::: style: read by the style sheets, nothing shown */
        return;
    }
}

APRESS_COLD static void blk(ep *e, const apress_block *b) {
    if (++e->depth > 40 || O->err) {
        e->depth--;
        return;
    }
    switch (b->kind) {
    case BK_PARA:
        open_el(e, "p", NULL, b, b->css_id);
        apress_buf_byte(O, '>');
        inlines(e, b->in);
        BS(O, "</p>\n");
        break;
    case BK_HEADING:
        heading(e, b);
        break;
    case BK_LIST:
        list(e, b);
        break;
    case BK_ITEM: case BK_QUOTE:
        open_el(e, b->kind == BK_QUOTE ? "blockquote" : "div", NULL, b, b->css_id);
        BS(O, ">\n");
        blocks(e, b->child);
        BS(O, b->kind == BK_QUOTE ? "</blockquote>\n" : "</div>\n");
        break;
    case BK_CODE:
        code(e, b);
        break;
    case BK_TABLE:
        table(e, b);
        break;
    case BK_HR:
        open_el(e, "hr", NULL, b, b->css_id);
        BS(O, "/>\n");
        break;
    case BK_TOC:
        if (!e->incols) toc_block(e, b);
        break;
    case BK_MATH:
        math_block(e, b);
        break;
    case BK_IMAGE:
        image(e, b);
        break;
    case BK_DIV:
        container(e, b);
        break;
    default: /* a page break: the chapters' affair */
        break;
    }
    e->depth--;
}

APRESS_COLD static void blocks(ep *e, const apress_block *b) {
    for (; b && !O->err; b = b->next) blk(e, b);
}

/* ---------------------------------------------------------------- chapters and the cover */

/* a block that shows something (a ::: style, a page break, a ::: cover (the EPUB's cover picture, or none with no_cover) and an
 * empty container do not) */
APRESS_COLD static int shows(const apress_block *b) {
    if (b->kind == BK_PAGEBREAK || (b->kind == BK_DIV && (b->sub == DV_STYLE || b->sub == DV_COVER))) return 0;
    return !(b->kind == BK_DIV && (b->sub == DV_DIV || b->sub == DV_COL || b->sub == DV_COLUMNS || b->sub == DV_GOAL) && !b->child);
}

/* page p a style sheet's page with no margin at all (a full-bleed named page) */
APRESS_COLD static int full_page(apress_doc *d, int p) {
    float m[4];
    return p < d->npages && d->pages[p].pname && !apress_css_page_margins_at(d, d->pages[p].pname, p, m) && m[0] < 0.5f && m[1] < 0.5f && m[2] < 0.5f &&
           m[3] < 0.5f;
}

/* the cover: cover_image: (a PNG or JPEG file), else the first block when it is a ::: cover on its own page, or (style sheets)
 * a container alone on a full-bleed first page of a page name of its own: drawn from page 0. No cover for a book without one */
APRESS_COLD static void find_cover(ep *e) {
    apress_doc *d = e->d;
    const apress_block *first = NULL;
    const char *ci = d->src.meta.cover_image;
    int i, w, h, c;
    for (i = 0; i < e->ntop && !first; i++)
        if (!(e->top[i]->kind == BK_DIV && e->top[i]->sub == DV_STYLE)) first = e->top[i];
    if (ci && ci[0]) {
        char path[1100];
        uint8_t *data = NULL, *px;
        size_t size = 0;
        apress_buf o;
        memset(&o, 0, sizeof o);
        snprintf(path, sizeof path, "%s%s", ci[0] == '/' || ci[0] == '\\' || ci[1] == ':' || !d->base_dir ? "" : d->base_dir, ci);
        if (apress_os_read(path, &data, &size, (size_t)32 << 20)) apress_warn(d, 0, "cover_image %s cannot be read", ci);
        else if (size >= 8 && !memcmp(data, "\x89PNG", 4) && (px = apress_png_decode(data, size, &w, &h, (size_t)40 << 20)) != NULL) {
            if (!apress_png_encode(px, w, h, w * 4, 1, &o) && !o.err) e->cover_data = o.p, e->cover_size = o.n, e->cover = 2, o.p = NULL; /* its pixels only */
            free(px);
        } else if (size >= 4 && !apress_jpeg_info(data, size, &w, &h, &c, &i)) {
            e->cover_data = data, e->cover_size = size, e->cover = 2, e->cover_jpeg = 1;
            data = NULL;
        } else
            apress_warn(d, 0, "cover_image %s: neither PNG nor JPEG", ci);
        apress_buf_free(&o);
        free(data);
    }
    if (first && first->kind == BK_DIV && first->sub == DV_COVER && d->npages > 0 && d->pages[0].cover) e->cover_blk = first;
    else if (first && first->kind == BK_DIV && first->sub == DV_DIV && d->css && full_page(d, 0) &&
             (d->npages < 2 || !d->pages[1].pname || strcmp(d->pages[0].pname, d->pages[1].pname)))
        e->cover_blk = first;
    if (e->cover_blk && !e->cover) {
        if (!apress_render_png(d, 0, 144.0f, &e->cover_data, &e->cover_size)) e->cover = 1;
        else e->cover_blk = NULL; /* not drawn: shown as text */
    }
}

/* the top-level blocks into chapters: a new one at a level-1 heading, a ::: section, a ::: banner or after a page break, once
 * the chapter has something to show; blocks that show nothing go nowhere */
APRESS_COLD static int split(ep *e) {
    const apress_block *b;
    int n = 0, cur = 0, has = 0, brk = 0, i, own = 0;
    for (b = e->d->src.blocks; b; b = b->next) n++;
    e->top = (const apress_block **)malloc(sizeof(*e->top) * (size_t)(n + 1));
    e->topch = (int *)malloc(sizeof(int) * (size_t)(n + 1));
    if (!e->top || !e->topch) return -1;
    for (b = e->d->src.blocks, i = 0; b; b = b->next) e->top[i++] = b;
    e->ntop = n;
    if (!e->o.no_cover) find_cover(e);
    for (i = 0; i < n; i++) {
        b = e->top[i];
        e->topch[i] = -1;
        own |= b->kind == BK_TOC;
        if (b == e->cover_blk) continue;
        brk |= b->kind == BK_PAGEBREAK;
        if (!shows(b)) continue;
        if (has && (brk || (b->kind == BK_HEADING && b->level == 1) || (b->kind == BK_DIV && b->sub == DV_BANNER) ||
                    (b->kind == BK_DIV && b->sub == DV_DIV && b->lang && !strcmp(b->lang, "section"))))
            cur++, has = 0;
        brk = 0;
        e->topch[i] = cur;
        has = 1;
    }
    e->nch = cur + 1;
    e->navspine = e->d->src.meta.toc == 1 && !own && e->d->ntoc > 0; /* toc: true: the contents after the cover */
    return 0;
}

/* ---------------------------------------------------------------- documents and style sheets */

APRESS_COLD static void xhtml_head(ep *e, const char *title, const char *pre, int sheets) {
    int i;
    xf(O, "%s<!DOCTYPE html>\n<html xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\" xml:lang=\"%a\" lang=\"%a\">\n<head>\n"
          "<meta charset=\"UTF-8\"/>\n<title>%t</title>\n",
       XMLDECL, e->lang, e->lang, title && title[0] ? title : e->title);
    for (i = 0; i < 3; i++) /* fonts.css (embedded fonts), book.css, author.css (the book's sheets) */
        if (i == 1 || (sheets & (i ? 2 : 4))) xf(O, "<link rel=\"stylesheet\" type=\"text/css\" href=\"%sstyles/%s.css\"/>\n", pre, nth("fonts\0book\0author", i));
    BS(O, "</head>\n");
}

/* book.css: the theme's colours and the book's design tokens; with style sheets of its own only what the built-in containers
 * and the drawings need (the book's sheets style the rest, as in its PDF). Grounds translucent or with their own ink: a
 * reader's night mode keeps the text readable */
APRESS_COLD static void css_book(ep *e, apress_buf *b) {
    const apress_doc *d = e->d;
    const apress_theme *t = d->th, *ct = d->code_dark ? &d->code_store : t;
    uint32_t kc[5], fade = (t->ink & 0xFFFFFF00u);
    int i;
    kc[0] = t->note, kc[1] = t->tip, kc[2] = t->important, kc[3] = t->warning, kc[4] = t->caution;
    BS(b, "img,svg{max-width:100%;height:auto}svg.ap-math-i{max-width:none;display:inline}\n");
    BS(b, e->o.embed_fonts ? "body{font-family:\"ap-body\",serif}code,pre{font-family:\"ap-mono\",monospace}\n"
                           : "code,pre{font-family:monospace,monospace}\n"); /* (monospace twice: no smaller monospace size) */
    if (!d->css) {
        if (t->dark) xf(b, "html,body{background:%c;color:%c}\n", t->page, t->ink);
        xf(b, "body{margin:0 3%%;line-height:%s;text-align:justify}h1,h2,h3,h4{line-height:1.35;text-align:left;page-break-after:avoid}\n"
              "h1{font-size:1.75em}h1::before{content:\"\";display:block;width:1.3em;height:.14em;background:%c;margin-bottom:.45em}\n"
              "h2{font-size:1.38em}h3{font-size:1.16em}a{color:%c;text-decoration:none}mark{background:%c;color:inherit}\n"
              "code{font-size:.9em;background:%c}blockquote{margin:1em 0;padding-left:1.2em;border-left:.2em solid %c;color:%c}\n"
              "table{border-collapse:collapse;width:100%%;font-size:.92em}th,td{padding:.35em .6em;border-bottom:1px solid %c;text-align:left}\n"
              "th{border-bottom:2px solid %c}tbody tr:nth-child(odd){background:%c}hr{border:0;border-top:1px solid %c}\n"
              "figure{margin:1.2em 0;text-align:center}figcaption{font-size:.9em;color:%c}\n",
           d->compact ? "1.6" : "1.75", t->accent, t->link, t->hl, fade | 0x12u, (t->accent & 0xFFFFFF00u) | 0x99u, t->ink2, t->line, t->accent, fade | 0x08u,
           t->line, t->ink2);
        if (d->heading_bar) xf(b, "h2{border-left:.22em solid %c;padding-left:.5em}\n", t->accent);
        if (d->table_solid) xf(b, "th{background:%c;color:#FFFFFF}\n", t->primary);
        if (d->figure_frame) xf(b, "figure.ap-figure{padding:.8em;border:1px solid %c;border-radius:.5em}\n", t->line);
    }
    xf(b, ".ap-table{overflow-x:auto}.ap-c{text-align:center}.ap-r{text-align:right}.ap-img,.ap-svg{text-align:center;margin:1em 0}\n"
          ".ap-svg svg,svg.ap-svg-fluid{width:100%%;height:auto}.ap-figlabel{color:%c;font-weight:bold}.ap-math{text-align:center;overflow-x:auto}\n"
          ".ap-eqno{float:right;color:%c}.ap-num{color:%c}pre.ap-code{background:%c;color:%c;padding:.8em 1em;border-radius:.4em;"
          "white-space:pre-wrap;font-size:.84em;line-height:1.5}pre.ap-code code{background:none;color:inherit;font-size:1em}\n"
          ".kw{color:%c;font-weight:bold}.str{color:%c}.cm{color:%c;font-style:italic}.num{color:%c}.fn{color:%c}.punct{color:%c}\n"
          ".ap-callout{margin:1em 0;padding:.7em 1em;border-left:.25em solid;border-radius:.4em}.ap-callout-title{font-weight:bold;margin:0 0 .3em}\n",
       t->accent, t->ink2, t->accent, ct->code_bg, ct->code_ink, ct->kw, ct->str, ct->com, ct->num, ct->typ, ct->ink2);
    for (i = 0; i < 5; i++)
        xf(b, ".ap-%s{border-left-color:%c;background:%c}.ap-%s>.ap-callout-title{color:%c}\n", nth(KIND, i), kc[i], (kc[i] & 0xFFFFFF00u) | (t->dark ? 0x22u : 0x14u), nth(KIND, i),
           kc[i]);
    xf(b, ".ap-card{margin:1em 0;padding:.9em 1.1em;border:1px solid %c;border-radius:.5em;background:%c;overflow:hidden}\n"
          ".ap-card-head{margin:-.9em -1.1em .8em;padding:.55em 1.1em;color:#FFFFFF;font-weight:bold;display:flex;justify-content:space-between}\n"
          ".ap-card-title{font-weight:bold;font-size:1.08em;margin:0 0 .4em}.ap-card-head .ap-card-title{margin:0;font-size:1em}\n"
          ".ap-badge{display:inline-block;font-size:.75em;font-weight:bold;padding:0 .7em;border-radius:1em;margin-left:.6em;background:%c;color:%c}\n"
          ".ap-card-head .ap-badge{background:rgba(255,255,255,.2);color:#FFFFFF}.ap-dark{background:#1A222C;color:#E2E8F0}\n"
          ".ap-columns{display:flex;flex-wrap:wrap;gap:1.2em}.ap-col{flex:1 1 12em;min-width:0}\n"
          ".ap-banner{margin:1.2em 0;padding:1.3em 1.5em;border-radius:.7em;background:#162436;color:#CBD5E1}.ap-banner h1,.ap-banner h2{color:#FFFFFF}\n"
          ".ap-banner h1::before{display:none}.ap-kicker{color:#5EEAD4;font-weight:bold;font-size:.85em;margin:0}\n"
          ".ap-goal{margin:1em 0;padding:.7em 1em;border-left:.2em solid %c;border-radius:.4em;background:%c}\n"
          ".ap-banner .ap-goal{background:rgba(255,255,255,.09);border-left-color:#F59E0B}.ap-pill{font-weight:bold;padding:0 .4em;border-radius:.3em}\n"
          "li.ap-task{list-style-type:none}.ap-check{display:inline-block;width:1.3em;margin-left:-1.3em}\n"
          "a.ap-blocklink{display:block;color:inherit;text-decoration:none}nav.ap-toc ol,nav#toc ol{list-style:none;padding-left:1.2em}\n"
          "nav.ap-toc>ol,nav#toc>ol{padding-left:0}.ap-toc-sub{color:%c}.ap-footnotes{margin-top:2em;font-size:.88em}sup{line-height:0}\n"
          ".ap-fnref{text-decoration:none}.ap-missing{font-style:italic;text-align:center;border:1px dashed %c;padding:2em 1em}\n"
          ".ap-cover-page{margin:0;padding:0;text-align:center}.ap-cover-page img{max-width:100%%;max-height:100vh}\n",
       t->line, fade | 0x06u, (t->accent & 0xFFFFFF00u) | 0x26u, t->accent, t->accent, (t->accent & 0xFFFFFF00u) | 0x14u, t->ink2, t->line);
}

/* the end of a {...} group from its '{' (strings, nested groups), or e; with brace 0 the first '{' or ';' outside strings */
APRESS_COLD static const char *scan(const char *p, const char *e, int brace) {
    int depth = 0;
    for (; p < e; p++) {
        if (*p == '"' || *p == '\'') {
            char q = *p;
            for (p++; p < e && *p != q && *p != '\n'; p++)
                if (*p == '\\' && p + 1 < e) p++;
            if (p >= e) return e;
        } else if (!brace && (*p == '{' || *p == ';'))
            return p;
        else if (*p == '{')
            depth++;
        else if (*p == '}' && --depth <= 0 && brace)
            return p + 1;
    }
    return e;
}

/* declarations, each url() a picture bundled (../images/imgNNN) or none */
APRESS_COLD static void css_decls(ep *e, apress_buf *o, const char *p, const char *end, const char *dir) {
    const char *s = p;
    while (p < end) {
        if (*p == '"' || *p == '\'') {
            p = scan(p, end, 0);
            continue;
        }
        if (end - p >= 4 && (p[0] | 32) == 'u' && (p[1] | 32) == 'r' && (p[2] | 32) == 'l' && p[3] == '(' && (p == s || !((p[-1] | 32) >= 'a' && (p[-1] | 32) <= 'z'))) {
            const char *z = p + 4, *a = z, *bb;
            char path[1024];
            int i = -1;
            while (z < end && *z != ')') {
                if (*z == '"' || *z == '\'') {
                    char q = *z;
                    for (z++; z < end && *z != q; z++) {}
                }
                z += z < end;
            }
            apress_buf_put(o, s, (size_t)(p - s));
            for (bb = z; a < bb && (*a == ' ' || *a == '"' || *a == '\''); a++) {}
            while (bb > a && (bb[-1] == ' ' || bb[-1] == '"' || bb[-1] == '\'')) bb--;
            if (bb - a > 9 && !memcmp(a, "file:///", 8)) a += 8 - (a[9] != ':' ? 1 : 0);
            if (bb > a && bb - a < (int)sizeof path && !(bb - a >= 4 && !memcmp(a, "http", 4)) && !(bb - a >= 5 && !memcmp(a, "data:", 5))) {
                memcpy(path, a, (size_t)(bb - a));
                path[bb - a] = 0;
                i = apress_image_load_from(e->d, path, dir ? dir : "", (size_t)32 << 20, 0);
            }
            if (i >= 0) BS(o, "url(\"../images/"), img_name(e, o, i), BS(o, "\")");
            else BS(o, "none");
            p = s = z < end ? z + 1 : end;
            continue;
        }
        p++;
    }
    apress_buf_put(o, s, (size_t)(end - s));
}

/* a sheet as an EPUB reader takes it: @media print and all unwrapped (what the PDF reads: screen alone is not), @media of a
 * feature query, (prefers-color-scheme: dark), (max-width: ...), kept for the reader (but for print alone), @page, @font-face
 * (local files: fonts.css), @import and the rest left out, url() pictures bundled */
APRESS_COLD static void css_rules(ep *e, apress_buf *o, const char *p, const char *end, const char *dir, int depth) {
    while (p < end && !o->err) {
        const char *br, *g, *se;
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == ';' || *p == '}')) p++;
        if (p >= end) break;
        br = scan(p, end, 0);
        if (br >= end || *br == ';') { /* a statement without a block (@import, @charset ...): nothing */
            p = br + (br < end);
            continue;
        }
        g = scan(br, end, 1);
        se = g > br + 1 && g[-1] == '}' ? g - 1 : g;
        if (*p == '@') {
            if (end - p > 6 && !memcmp(p, "@media", 6) && depth < 8) {
                const char *m;
                int screen = 0, print = 0, all = 0, q = 0;
                for (m = p + 6; m < br; m++) {
                    screen |= br - m >= 6 && !memcmp(m, "screen", 6);
                    print |= br - m >= 5 && !memcmp(m, "print", 5);
                    all |= br - m >= 3 && !memcmp(m, "all", 3);
                    q |= *m == '(' ? 1 : *m == '}' ? 2 : 0; /* (a brace in the prelude: never copied) */
                }
                if (q == 1 && (screen || !print)) { /* a feature query: its prelude as written, its rules made safe like the rest */
                    apress_buf_put(o, p, (size_t)(br - p));
                    BS(o, "{\n");
                    css_rules(e, o, br + 1, se, dir, depth + 1);
                    BS(o, "}\n");
                } else if (print || all || !screen)
                    css_rules(e, o, br + 1, se, dir, depth + 1);
            }
            p = g;
            continue;
        }
        for (g = br; g > p && (g[-1] == ' ' || g[-1] == '\n' || g[-1] == '\t' || g[-1] == '\r'); g--) {}
        apress_buf_put(o, p, (size_t)(g - p)); /* the selectors */
        BS(o, " {");
        css_decls(e, o, br + 1, se, dir);
        g = scan(br, end, 1);
        BS(o, "}\n");
        p = g;
    }
}

/* ---------------------------------------------------------------- fonts (embed_fonts) */

APRESS_COLD static void cp_add(uint8_t *set, const char *s, size_t n) {
    size_t i = 0;
    uint32_t cp;
    while (s && i < n && apress_utf8_next(s, n, &i, &cp))
        if (cp < 0x10000) set[cp >> 3] |= (uint8_t)(1u << (cp & 7));
}

APRESS_COLD static void cp_code(ep *e, const apress_block *b, int depth) {
    for (; b && depth < 40; b = b->next) {
        const apress_inline *in;
        int k;
        if (b->kind == BK_CODE) cp_add(e->cpm, b->text, (size_t)(b->len > 0 ? b->len : 0));
        for (k = -1; k < (b->kind == BK_TABLE && b->cells ? b->nrows * b->ncols : 0); k++)
            for (in = k < 0 ? b->in : b->cells[k]; in; in = in->next)
                if (in->kind == IL_CODE) cp_add(e->cpm, in->s, (size_t)(in->len > 0 ? in->len : 0));
        cp_code(e, b->child, depth + 1);
    }
}

/* 1 when slots a and b hold one font (the same file opened once, or the same bytes) */
APRESS_COLD static int same_font(const apress_doc *d, int a, int b) {
    return d->fonts[a].ttf == d->fonts[b].ttf || (d->fonts[a].data && d->fonts[a].data == d->fonts[b].data);
}

/* a subset of the font of slot s holding every code point of set it has: fonts/fK.ttf; K, -1 when none */
APRESS_COLD static int font_file(ep *e, int s, const uint8_t *set, int *files, int *nfile, const char *role) {
    apress_doc *d = e->d;
    const apress_ttf *f = s >= 0 && s < d->nfonts ? d->fonts[s].ttf : NULL;
    apress_subset *ss;
    apress_buf o;
    uint32_t cp;
    int k;
    char name[48];
    if (!f) return -1;
    for (k = 0; k < *nfile; k++)
        if (same_font(d, s, files[k])) return k;
    if ((apress_ttf_get_info(f)->fs_type & 0x000F) == 0x0002) {
        apress_warn(d, 0, "font %s: its licence forbids embedding (fsType 2): not in the EPUB", apress_ttf_get_info(f)->family);
        return -1;
    }
    if (*nfile >= 16 || !(ss = apress_subset_new(f))) return -1;
    for (cp = 0x20; cp < 0x10000; cp++)
        if (set[cp >> 3] >> (cp & 7) & 1) {
            unsigned g = apress_ttf_glyph(f, cp);
            if (g) apress_subset_use(ss, g, cp);
        }
    memset(&o, 0, sizeof o);
    k = apress_subset_build(ss, &o) || o.err ? -1 : (*nfile)++;
    if (k >= 0) {
        apress_font_info *fi = &d->epub.fonts[d->epub.nfonts++];
        snprintf(name, sizeof name, "OEBPS/fonts/f%d.ttf", k);
        zadd(e, name, o.p, o.n, 1);
        memset(fi, 0, sizeof *fi);
        fi->role = role, fi->family = apress_ttf_get_info(f)->family, fi->path = "", fi->file_bytes = d->fonts[s].size, fi->subset_bytes = o.n;
        fi->embedded_bytes = e->nz ? e->z[e->nz - 1].csize : 0, fi->glyphs = apress_subset_count(ss);
        files[k] = s;
    }
    apress_subset_free(ss);
    apress_buf_free(&o);
    return k;
}

/* the fonts of the book, subsets of what it writes, and their fonts.css; the monospace font's of its code alone, of all the book
 * writes when an @font-face of the sheets is its file too (one subset for both: no character of a label missing) */
APRESS_COLD static void fonts(ep *e, apress_buf *css) {
    int files[16], nfile = 0, k, i, fl, slot, wmin, wmax, it;
    const char *fam;
    const uint8_t *mono = e->cpm;
    for (i = 0; apress_css_face_at(e->d, i, &fam, &fl, &slot, &wmin, &wmax, &it) >= 0; i++)
        if (slot >= 0 && same_font(e->d, slot, 1)) mono = e->cps;
    if ((k = font_file(e, 0, e->cps, files, &nfile, "body")) >= 0) xf(css, "@font-face{font-family:\"ap-body\";src:url(\"../fonts/f%d.ttf\") format(\"truetype\")}\n", k);
    if ((k = font_file(e, 1, mono, files, &nfile, "mono")) >= 0) xf(css, "@font-face{font-family:\"ap-mono\";src:url(\"../fonts/f%d.ttf\") format(\"truetype\")}\n", k);
    for (i = 0; apress_css_face_at(e->d, i, &fam, &fl, &slot, &wmin, &wmax, &it) >= 0; i++) { /* the sheets' own @font-face: their families */
        if (slot < 0 || !fam || fl <= 0 || (k = font_file(e, slot, e->cps, files, &nfile, "face")) < 0) continue;
        BS(css, "@font-face{font-family:\"");
        for (slot = 0; slot < fl; slot++)
            if ((unsigned char)fam[slot] >= 0x20) {
                if (fam[slot] == '"' || fam[slot] == '\\') apress_buf_byte(css, '\\');
                apress_buf_byte(css, fam[slot]);
            }
        xf(css, wmin == wmax ? "\";font-weight:%d" : "\";font-weight:%d %d", wmin, wmax);
        xf(css, ";font-style:%s;src:url(\"../fonts/f%d.ttf\") format(\"truetype\")}\n", it ? "italic" : "normal", k);
    }
    if (!nfile) BS(css, "/* no font could be embedded */\n");
}

/* ---------------------------------------------------------------- the package */

/* the language: the frontmatter's when it is a BCP 47 tag (two or three letters, then -subtags of 1 - 8 letters or digits: zh,
 * zh-CN, en-US ...), else the book's: zh-CN or en */
APRESS_COLD static const char *language(ep *e) {
    const char *l = e->d->src.meta.lang;
    int i, run = 0, ok = l != NULL;
    for (i = 0; ok && l[i]; i++)
        ok = l[i] == '-' ? run > 0 && (run = 0, i >= 2) : ++run <= 8 && (((l[i] | 32) >= 'a' && (l[i] | 32) <= 'z') || (i > 3 && l[i] >= '0' && l[i] <= '9'));
    return ok && run && i <= 35 && (l[2] == 0 || l[2] == '-' || l[3] == 0 || l[3] == '-') ? l : e->d->lang && e->d->lang[0] == 'z' ? "zh-CN" : "en";
}

static void ep_free(ep *e) {
    int i;
    for (i = 0; i < e->nz; i++) free(e->z[i].data);
    free(e->z), free(e->top), free(e->topch), free(e->an), free(e->ah), free(e->ids), free(e->chtitle), free(e->chsvg), free(e->fnch);
    free((void *)e->fnxid), free(e->tocix), free(e->imgno), free(e->cover_data);
    apress_buf_free(&e->x);
    apress_arena_free(&e->A);
    free(e);
}

/* the order of the entries in the container: the mimetype, META-INF, the package, the navigation, the sheets, the chapters,
 * the pictures, the fonts (each kind in the order written) */
APRESS_COLD static int zkey(const char *n) {
    static const char *const K[8] = {"mimetype", "META-INF/", "OEBPS/content.opf", "OEBPS/nav.xhtml", "OEBPS/toc.ncx", "OEBPS/styles/", "OEBPS/text/", "OEBPS/images/"};
    int k;
    for (k = 0; k < 8 && strncmp(n, K[k], strlen(K[k])); k++) {}
    return k;
}

APRESS_COLD int apress_build_epub(apress_doc *d, const apress_epub_opts *opts, uint8_t **out, size_t *size) {
    ep *e;
    apress_buf z, man, sp, tmp;
    int pass, ch, i, sheets = 0, any, v[6], k, n;
    int64_t when;
    double t0 = apress_os_now();
    char ident[600], name[64];
    const char *s, *dir;
    if (out) *out = NULL;
    if (size) *size = 0;
    if (!d || !out || !size || !(e = (ep *)calloc(1, sizeof *e))) return -1;
    memset(&z, 0, sizeof z), memset(&man, 0, sizeof man), memset(&sp, 0, sizeof sp), memset(&tmp, 0, sizeof tmp);
    e->d = d;
    if (opts) e->o = *opts;
    memset(&d->epub, 0, sizeof d->epub);
    e->title = d->src.meta.title && d->src.meta.title[0] ? d->src.meta.title : "Untitled";
    e->lang = language(e);
    when = d->opt.timestamp ? d->opt.timestamp : d->opt.deterministic ? (int64_t)1767225600 : (int64_t)time(NULL); /* 2026-01-01T00:00:00Z */
    civil(when, v);
    snprintf(e->modified, sizeof e->modified, "%04d-%02d-%02dT%02d:%02d:%02dZ", v[0], v[1], v[2], v[3], v[4], v[5]);
    /* the identifier: the caller's, the frontmatter's, else urn:acuens:press: and 16 hex digits of the title and the manuscript */
    s = e->o.identifier && e->o.identifier[0] ? e->o.identifier : d->src.meta.identifier;
    if (s && s[0]) snprintf(ident, sizeof ident, "%s", s);
    else {
        uint64_t h = 14695981039346656037ull;
        size_t q;
        for (q = 0; e->title[q]; q++) h = (h ^ (uint8_t)e->title[q]) * 1099511628211ull;
        for (h = (h ^ 10) * 1099511628211ull, q = 0; q < d->text_len; q++) h = (h ^ (uint8_t)d->text[q]) * 1099511628211ull;
        snprintf(ident, sizeof ident, "urn:acuens:press:%08lx%08lx", (unsigned long)(h >> 32), (unsigned long)(h & 0xFFFFFFFFu));
    }
    if (split(e)) goto fail;
    /* per chapter, per footnote; headings to their contents entries */
    e->nfn = d->src.nfns;
    e->chtitle = (const char **)calloc((size_t)e->nch, sizeof(char *));
    e->chsvg = (uint8_t *)calloc((size_t)e->nch, 1);
    e->fnch = (int *)calloc(((size_t)e->nfn + 1) * 3, sizeof(int)); /* fnch, fnfirst, pend; fnxid, fnrxid, fnby: one block each */
    e->fnxid = (const char **)calloc(((size_t)e->nfn + 1) * 3, sizeof(char *));
    for (e->tocixcap = 16; e->tocixcap < d->ntoc * 2 + 2; e->tocixcap *= 2) {}
    e->tocix = (int *)calloc((size_t)e->tocixcap, sizeof(int));
    if (!e->chtitle || !e->chsvg || !e->fnch || !e->fnxid || !e->tocix) goto fail;
    e->fnfirst = e->fnch + e->nfn + 1, e->pend = e->fnfirst + e->nfn + 1;
    e->fnrxid = e->fnxid + e->nfn + 1, e->fnby = (const apress_footnote **)(void *)(e->fnrxid + e->nfn + 1);
    for (i = 0; i < d->src.nfns; i++)
        if (d->src.fns[i].number > 0 && d->src.fns[i].number <= e->nfn) e->fnby[d->src.fns[i].number] = &d->src.fns[i];
    for (i = 0; i < d->ntoc; i++) {
        unsigned m = (unsigned)e->tocixcap - 1, h = (unsigned)(((uintptr_t)d->toc[i].id >> 3) * 2654435761u) & m;
        while (e->tocix[h]) h = (h + 1) & m;
        e->tocix[h] = i + 1;
    }
    if (!apress_css_sheet(d, 0, &s, &n, &dir)) sheets |= 2;
    if (e->o.embed_fonts) sheets |= 4;
    /* the container's head: the mimetype first, stored */
    zadd(e, "mimetype", (const uint8_t *)"application/epub+zip", 20, 0);
    xf(&tmp, "%s<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">\n<rootfiles><rootfile full-path=\"OEBPS/content.opf\" "
             "media-type=\"application/oebps-package+xml\"/></rootfiles>\n</container>\n",
       XMLDECL);
    zadd(e, "META-INF/container.xml", tmp.p, tmp.n, 1);
    /* the chapters, twice: the anchors, then the documents */
    for (pass = 1; pass <= 2 && !e->err; pass++) {
        e->pass = pass;
        if (e->ids) memset(e->ids, 0, sizeof(*e->ids) * (size_t)e->idcap);
        e->nids = e->fig = e->eq = e->svgk = e->npend = 0;
        memset(e->fnfirst, 0, sizeof(int) * ((size_t)e->nfn + 1));
        for (ch = 0, i = 0; ch < e->nch && !e->err; ch++) {
            e->ch = ch;
            e->x.n = 0;
            xhtml_head(e, e->chtitle[ch], "../", sheets);
            BS(O, "<body>\n");
            for (any = 0; i < e->ntop && e->topch[i] <= ch; i++)
                if (e->topch[i] >= 0) blk(e, e->top[i]), any = 1;
            if (!any) xf(O, "<h1>%t</h1>\n", e->title); /* an empty book: its title */
            footnotes(e);
            BS(O, "</body>\n</html>\n");
            e->err |= O->err;
            snprintf(name, sizeof name, "OEBPS/text/ch%03d.xhtml", ch + 1);
            if (pass == 2) zadd(e, name, O->p, O->n, 1);
        }
    }
    e->ch = 0;
    /* the cover */
    if (e->cover) { /* (book.css alone: no sheet of the book, no night mode's filter on its picture) */
        e->x.n = 0;
        xhtml_head(e, e->title, "../", 0);
        xf(O, "<body epub:type=\"cover\">\n<section class=\"ap-cover-page\" epub:type=\"cover\"><img src=\"../images/cover.%s\" alt=\"%a\"/></section>\n"
              "</body>\n</html>\n",
           e->cover_jpeg ? "jpg" : "png", e->title);
        zadd(e, "OEBPS/text/cover.xhtml", O->p, O->n, 1);
        zadd(e, e->cover_jpeg ? "OEBPS/images/cover.jpg" : "OEBPS/images/cover.png", e->cover_data, e->cover_size, 0);
    }
    /* the navigation document: the contents (never an empty list), the landmarks */
    e->x.n = 0;
    s = apress_label(d, LB_CONTENTS);
    xhtml_head(e, s, "", sheets);
    xf(O, "<body>\n<nav epub:type=\"toc\" id=\"toc\" role=\"doc-toc\">\n<h1 class=\"ap-toc-title\">%t</h1>\n", s);
    if (d->ntoc) toc_tree(e, "text/", -1, 0);
    else xf(O, "<ol><li><a href=\"text/ch001.xhtml\">%t</a></li></ol>\n", e->title);
    xf(O, "</nav>\n<nav epub:type=\"landmarks\" id=\"landmarks\" hidden=\"hidden\">\n<ol>\n%s<li><a epub:type=\"toc\" href=\"nav.xhtml#toc\">%t</a></li>\n"
          "<li><a epub:type=\"bodymatter\" href=\"text/ch001.xhtml\">%t</a></li>\n</ol>\n</nav>\n</body>\n</html>\n",
       e->cover ? "<li><a epub:type=\"cover\" href=\"text/cover.xhtml\">Cover</a></li>\n" : "", s, e->title);
    zadd(e, "OEBPS/nav.xhtml", O->p, O->n, 1);
    /* toc.ncx (EPUB 2 readers): the same tree, played in order */
    apress_buf_free(&tmp); /* (container.xml's, written) */
    tmp = e->x;
    memset(O, 0, sizeof *O);
    n = d->ntoc ? toc_tree(e, "", -1, 1) : 1;
    if (!d->ntoc) xf(O, "<navPoint id=\"np1\" playOrder=\"1\"><navLabel><text>%t</text></navLabel><content src=\"text/ch001.xhtml\"/></navPoint>\n", e->title);
    sp = e->x, e->x = tmp, e->x.n = 0, memset(&tmp, 0, sizeof tmp);
    xf(O, "%s<ncx xmlns=\"http://www.daisy.org/z3986/2005/ncx/\" version=\"2005-1\" xml:lang=\"%a\">\n<head>\n"
          "<meta name=\"dtb:uid\" content=\"%a\"/>\n<meta name=\"dtb:depth\" content=\"%d\"/>\n<meta name=\"dtb:totalPageCount\" content=\"0\"/>\n"
          "<meta name=\"dtb:maxPageNumber\" content=\"0\"/>\n</head>\n<docTitle><text>%t</text></docTitle>\n<navMap>\n",
       XMLDECL, e->lang, ident, n, e->title);
    apress_buf_put(O, sp.p, sp.n);
    BS(O, "</navMap>\n</ncx>\n");
    sp.n = 0;
    zadd(e, "OEBPS/toc.ncx", O->p, O->n, 1);
    /* the style sheets */
    tmp.n = 0;
    css_book(e, &tmp);
    zadd(e, "OEBPS/styles/book.css", tmp.p, tmp.n, 1);
    if (sheets & 2) {
        tmp.n = 0;
        for (i = 0; !apress_css_sheet(d, i, &s, &n, &dir); i++) css_rules(e, &tmp, s, s + n, dir, 0);
        apress_buf_byte(&tmp, 0); /* (a NUL after the rules for strstr, not written) */
        if (!tmp.err) tmp.n--;
        if (!tmp.err && !d->th->dark && !strstr((const char *)tmp.p, "prefers-color-scheme")) /* a light book's sheets, no night of their own: one */
            BS(&tmp, "@media (prefers-color-scheme: dark){html{filter:invert(.91) hue-rotate(180deg);background:#fff!important}"
                     "img,picture,video{filter:invert(1) hue-rotate(180deg)}}\n");
        zadd(e, "OEBPS/styles/author.css", tmp.p, tmp.n, 1);
    }
    if (sheets & 4) {
        cp_add(e->cps, d->text, d->text_len); /* what the book writes, its labels, printable ASCII; its code for the monospace font */
        for (i = LB_CONTENTS; i <= LB_TABLE; i++) cp_add(e->cps, apress_label(d, i), strlen(apress_label(d, i)));
        cp_add(e->cps, "\xC2\xB7\xE2\x98\x90\xE2\x98\x91\xE2\x80\x94", 11);
        for (i = 0; !apress_css_sheet(d, i, &s, &n, &dir); i++) cp_add(e->cps, s, (size_t)n); /* the sheets' content: "..." */
        for (i = 0x20; i < 0x7F; i++) e->cps[i >> 3] |= (uint8_t)(1u << (i & 7)), e->cpm[i >> 3] |= (uint8_t)(1u << (i & 7));
        cp_code(e, d->src.blocks, 0);
        tmp.n = 0;
        fonts(e, &tmp);
        zadd(e, "OEBPS/styles/fonts.css", tmp.p, tmp.n, 1);
    }
    /* the pictures, in the order first used: JPEG as it is, PNG from its pixels (no chunk of the file's own) */
    for (i = 0; i < e->nimgno && i < d->nimages; i++)
        if (e->imgno[i]) {
            const apress_image *im = &d->images[i];
            size_t q, np = (size_t)im->w * (size_t)im->h;
            for (q = 0, k = 0; im->rgba && q < np && !k; q++) k = im->rgba[q * 4 + 3] != 255;
            tmp.n = 0;
            snprintf(name, sizeof name, "OEBPS/images/img%03d.%s", e->imgno[i], im->jpeg ? "jpg" : "png");
            if (im->jpeg) zadd(e, name, im->jpeg, im->jpeg_size, 0);
            else if (im->rgba && !apress_png_encode(im->rgba, im->w, im->h, im->w * 4, k, &tmp) && !tmp.err) zadd(e, name, tmp.p, tmp.n, 0);
            else e->err = 1;
        }
    /* the package document: its manifest (every file, nothing more), its spine */
    for (i = -6, k = 0; i < e->nz; i++) {
        static const char FIX[] = "nav\0nav.xhtml\0application/xhtml+xml\0 properties=\"nav\"\0ncx\0toc.ncx\0application/x-dtbncx+xml\0\0css-book\0"
                                  "styles/book.css\0text/css\0\0css-author\0styles/author.css\0text/css\0\0css-fonts\0styles/fonts.css\0text/css\0\0cover\0"
                                  "text/cover.xhtml\0application/xhtml+xml\0"; /* id, href, media type, properties of each */
        const char *nm = i >= 0 ? e->z[i].name : "", *sl = strrchr(nm, '/'), *base = sl ? sl + 1 : nm; /* "mimetype": no '/' */
        if (i < 0 && (i == -3 ? sheets & 2 : i == -2 ? sheets & 4 : i == -1 ? e->cover : 1)) {
            const char *r = nth(FIX, (i + 6) * 4), *h = nth(r, 1), *mt = nth(h, 1);
            xf(&man, "<item id=\"%s\" href=\"%s\" media-type=\"%s\"%s/>\n", r, h, mt, nth(mt, 1));
        }
        else if (i >= 0 && (!strncmp(nm, "OEBPS/images/", 13) || !strncmp(nm, "OEBPS/fonts/", 12) || !strncmp(nm, "OEBPS/text/ch", 13))) {
            const char *dot = strchr(base, '.');
            int chap = nm[6] == 't', cov = !strncmp(base, "cover", 5);
            for (k = 0; base + k < dot; k++) name[k] = base[k];
            name[k] = 0;
            if (chap) xf(&sp, "<itemref idref=\"%s\"/>\n", name);
            xf(&man, "<item id=\"%s\" href=\"%s\" media-type=\"%s\"%s/>\n", cov ? "cover-img" : name, nm + 6,
               chap ? "application/xhtml+xml" : nm[6] == 'f' ? "font/ttf" : strstr(base, ".jpg") ? "image/jpeg" : "image/png",
               cov ? " properties=\"cover-image\"" : chap && e->chsvg[atoi(base + 2) - 1] ? " properties=\"svg\"" : "");
        }
    }
    if (e->navspine) { /* toc: true: the contents after the cover */
        apress_buf t2 = sp;
        memset(&sp, 0, sizeof sp);
        BS(&sp, "<itemref idref=\"nav\"/>\n");
        apress_buf_put(&sp, t2.p, t2.n);
        apress_buf_free(&t2);
    }
    if (e->cover) {
        apress_buf t2 = sp;
        memset(&sp, 0, sizeof sp);
        BS(&sp, "<itemref idref=\"cover\" linear=\"yes\"/>\n");
        apress_buf_put(&sp, t2.p, t2.n);
        apress_buf_free(&t2);
    }
    e->x.n = 0;
    xf(O, "%s<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"pub-id\" xml:lang=\"%a\">\n"
          "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">\n<dc:identifier id=\"pub-id\">%t</dc:identifier>\n<dc:title>%t</dc:title>\n"
          "<dc:language>%t</dc:language>\n",
       XMLDECL, e->lang, ident, e->title, e->lang);
    {
        const char *mv[5], *MK = "creator\0publisher\0rights\0description\0date";
        mv[0] = d->src.meta.author, mv[1] = e->o.publisher && e->o.publisher[0] ? e->o.publisher : d->src.meta.publisher;
        mv[2] = e->o.rights && e->o.rights[0] ? e->o.rights : d->src.meta.rights, mv[3] = d->src.meta.description, mv[4] = d->src.meta.date;
        for (k = 0; k < 5; k++) {
            int ok = mv[k] && mv[k][0], len = ok ? (int)strlen(mv[k]) : 0;
            if (k == 4) /* dc:date: YYYY, YYYY-MM or YYYY-MM-DD */
                for (ok = len == 4 || len == 7 || len == 10, i = 0; ok && i < len; i++) ok = i == 4 || i == 7 ? mv[4][i] == '-' : mv[4][i] >= '0' && mv[4][i] <= '9';
            if (ok) xf(O, "<dc:%s>%t</dc:%s>\n", nth(MK, k), mv[k], nth(MK, k));
        }
    }
    xf(O, "<meta property=\"dcterms:modified\">%s</meta>\n%s<meta name=\"generator\" content=\"acuens-press %s\"/>\n</metadata>\n<manifest>\n", e->modified,
       e->cover ? "<meta name=\"cover\" content=\"cover-img\"/>\n" : "", APRESS_VERSION);
    apress_buf_put(O, man.p, man.n);
    BS(O, "</manifest>\n<spine toc=\"ncx\">\n");
    apress_buf_put(O, sp.p, sp.n);
    xf(O, "</spine>\n%s</package>\n", e->cover ? "<guide><reference type=\"cover\" title=\"Cover\" href=\"text/cover.xhtml\"/></guide>\n" : "");
    if (man.err || sp.err || O->err || tmp.err) e->err = 1;
    zadd(e, "OEBPS/content.opf", O->p, O->n, 1);
    if (e->err) goto fail;
    for (i = 1; i < e->nz; i++) { /* the entries in their order (a stable sort), the archive */
        zent t = e->z[i];
        int j = i - 1, kv = zkey(t.name);
        while (j >= 0 && zkey(e->z[j].name) > kv) e->z[j + 1] = e->z[j], j--;
        e->z[j + 1] = t;
    }
    if (zfinish(e, d->opt.deterministic && !d->opt.timestamp ? 0 : when, &z)) goto fail;
    d->epub.chapters = e->nch, d->epub.images = e->nimg + (e->cover > 0), d->epub.svgs = e->nsvg, d->epub.entries = e->nz;
    d->epub.ms = (apress_os_now() - t0) * 1000.0;
    *out = z.p;
    *size = z.n;
    z.p = NULL;
fail:
    apress_buf_free(&z), apress_buf_free(&man), apress_buf_free(&sp), apress_buf_free(&tmp);
    ep_free(e);
    return *out ? 0 : -1;
}

APRESS_COLD int apress_write_epub(apress_doc *d, const apress_epub_opts *opts, const char *path) {
    uint8_t *p = NULL;
    size_t n = 0;
    int rc;
    if (!path || apress_build_epub(d, opts, &p, &n)) return -1;
    rc = apress_os_write(path, p, n) ? -1 : 0;
    free(p);
    return rc;
}

/* ---------------------------------------------------------------- the container checked (tests, --selftest) */

APRESS_COLD static int xname(uint8_t c, int first) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == ':' || c >= 0x80 || (!first && ((c >= '0' && c <= '9') || c == '-' || c == '.'));
}
APRESS_COLD static int xsp(uint8_t c) { return c == ' ' || c == '\n' || c == '\t' || c == '\r'; }

/* '&' at s[i]: one of XML's own entities or a character reference: its length, 0 when not */
APRESS_COLD static size_t xent(const uint8_t *s, size_t n, size_t i) {
    size_t k = i + 1, d0;
    int hex = k + 1 < n && s[k] == '#' && s[k + 1] == 'x';
    if (k < n && s[k] == '#') {
        for (d0 = k = k + 1 + (size_t)hex; k < n && ((s[k] >= '0' && s[k] <= '9') || (hex && (s[k] | 32) >= 'a' && (s[k] | 32) <= 'f')); k++) {}
        return k > d0 && k < n && s[k] == ';' ? k - i + 1 : 0;
    }
    while (k < n && (s[k] | 32) >= 'a' && (s[k] | 32) <= 'z') k++;
    return k < n && s[k] == ';' && apress_word_index(" amp lt gt quot apos ", (const char *)s + i + 1, (int)(k - i - 1), 0) >= 0 ? k - i + 1 : 0;
}

/* the end of what starts at s[i] and closes with c (2 or 3 bytes), past it; 0 when never closed */
APRESS_COLD static size_t xpast(const uint8_t *s, size_t n, size_t i, const char *c) {
    size_t l = strlen(c);
    for (; i + l <= n; i++)
        if (!memcmp(s + i, c, l)) return i + l;
    return 0;
}

/* XML 1.0 well-formed as the writer writes it (a DOCTYPE without entities of its own): UTF-8, the characters it allows, one root,
 * tags nested and closed, attributes quoted and once, entities known; 0, or -1 and why */
APRESS_COLD static int xml_ok(const uint8_t *s, size_t n, const char **why) {
    size_t i = 0, a, k, b, stl[256], an[64], al[64];
    const uint8_t *stk[256];
    int depth = 0, roots = 0, na, q;
    uint32_t cp;
#define XBAD(w) return *why = w, -1
    while (i < n) {
        a = i;
        apress_utf8_next((const char *)s, n, &i, &cp);
        if ((cp == 0xFFFD && i == a + 1) || (cp < 0x20 && !xsp((uint8_t)cp)) || cp == 0xFFFE || cp == 0xFFFF) XBAD("a character");
    }
    for (i = n >= 5 && !memcmp(s, "<?xml", 5) ? xpast(s, n, 0, "?>") : 0; i < n;) {
        if (!i && n >= 5 && !memcmp(s, "<?xml", 5)) XBAD("declaration");
        if (s[i] != '<') {
            if (s[i] == '&' && !xent(s, n, i)) XBAD("&");
            if (!depth && !xsp(s[i])) XBAD("text outside");
            i++;
            continue;
        }
        if (n - i >= 2 && (s[i + 1] == '!' || s[i + 1] == '?')) { /* a comment, CDATA (in the root), the DOCTYPE (before it), an instruction */
            k = n - i >= 4 && !memcmp(s + i, "<!--", 4) ? 1 : n - i >= 9 && !memcmp(s + i, "<![CDATA[", 9) ? 2 : s[i + 1] == '?' ? 3 : 0;
            if (k == 2 ? !depth : !k && (depth || roots || n - i < 9 || memcmp(s + i, "<!DOCTYPE", 9)))
                XBAD("<!");
            if (!(i = xpast(s, n, i + (k == 1 ? 4 : k == 2 ? 9 : 2), k == 1 ? "-->" : k == 2 ? "]]>" : k == 3 ? "?>" : ">"))) XBAD("not closed");
            continue;
        }
        if (n - i >= 2 && s[i + 1] == '/') {
            for (b = k = i + 2; k < n && xname(s[k], k == b); k++) {}
            if (!depth || k - b != stl[depth - 1] || memcmp(s + b, stk[depth - 1], k - b)) XBAD("end tag");
            while (k < n && xsp(s[k])) k++;
            if (k >= n || s[k] != '>') XBAD("end tag");
            depth--;
            i = k + 1;
            continue;
        }
        for (b = k = i + 1; k < n && xname(s[k], k == b); k++) {}
        if (k == b) XBAD("<");
        if (!depth && roots++) XBAD("two roots");
        if (depth >= 256) XBAD("depth");
        stk[depth] = s + b, stl[depth] = k - b;
        for (na = 0;;) {
            size_t sp = k, nb;
            uint8_t qc;
            while (k < n && xsp(s[k])) k++;
            if (k >= n) XBAD("tag");
            if (s[k] == '>' || (s[k] == '/' && k + 1 < n && s[k + 1] == '>')) {
                depth += s[k] == '>';
                k += s[k] == '>' ? 1 : 2;
                break;
            }
            for (nb = k; k < n && xname(s[k], k == nb); k++) {}
            if (k == sp || k == nb) XBAD("attribute");
            for (q = 0; q < na; q++)
                if (al[q] == k - nb && !memcmp(s + an[q], s + nb, k - nb)) XBAD("attribute");
            if (na < 64) an[na] = nb, al[na++] = k - nb;
            while (k < n && xsp(s[k])) k++;
            if (k >= n || s[k] != '=') XBAD("attribute");
            for (k++; k < n && xsp(s[k]); k++) {}
            if (k >= n || (s[k] != '"' && s[k] != '\'')) XBAD("attribute");
            for (qc = s[k++]; k < n && s[k] != qc; k++)
                if (s[k] == '<' || (s[k] == '&' && !xent(s, n, k))) XBAD("attribute value");
            if (k++ >= n) XBAD("attribute");
        }
        i = k;
    }
    if (depth || roots != 1) XBAD("not closed");
#undef XBAD
    return 0;
}

static uint32_t rd16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t rd32(const uint8_t *p) { return rd16(p) | rd16(p + 2) << 16; }

APRESS_COLD int apress_epub_check(const uint8_t *z, size_t n, char *why, size_t cap) {
    size_t at, cd, cn, i, lho, nl, csz, usz, data, used;
    int count, k, method;
    const char *w = "";
    char nm[300];
    apress_buf o;
    memset(&o, 0, sizeof o);
    if (why && cap) why[0] = 0;
#define BAD(...)                                             \
    do {                                                     \
        if (why && cap) snprintf(why, cap, __VA_ARGS__);     \
        apress_buf_free(&o);                                 \
        return -1;                                           \
    } while (0)
    if (!z || n < 22 + 58) BAD("too short");
    for (at = n - 22; rd32(z + at) != 0x06054B50u; at--)
        if (at == 0 || n - at > 22 + 65535) BAD("no directory");
    count = (int)rd16(z + at + 10), cn = rd32(z + at + 12), cd = rd32(z + at + 16);
    if (cd > at || cn > at - cd) BAD("no directory");
    for (k = 0, i = cd; k < count; k++, o.n = 0) {
        uint32_t crc;
        if (i + 46 > at || rd32(z + i) != 0x02014B50u) BAD("entry %d", k);
        method = (int)rd16(z + i + 10), crc = rd32(z + i + 16), csz = rd32(z + i + 20), usz = rd32(z + i + 24), nl = rd16(z + i + 28), lho = rd32(z + i + 42);
        if (i + 46 + nl > at || nl == 0 || nl >= sizeof nm) BAD("entry %d", k);
        memcpy(nm, z + i + 46, nl);
        nm[nl] = 0;
        i += 46 + nl + rd16(z + i + 30) + rd16(z + i + 32);
        if (nm[0] == '/' || strstr(nm, "..") || strchr(nm, '\\') || strchr(nm, ':')) BAD("%s: its name", nm);
        if (lho + 30 + nl > cd || rd32(z + lho) != 0x04034B50u || rd16(z + lho + 26) != nl || memcmp(z + lho + 30, nm, nl)) BAD("%s: its header", nm);
        data = lho + 30 + nl + rd16(z + lho + 28);
        if (data > cd || csz > cd - data) BAD("%s: its data", nm);
        if (!k && (strcmp(nm, "mimetype") || method || usz != 20 || data != 38 || memcmp(z + 38, "application/epub+zip", 20)))
            BAD("no stored mimetype at 38");
        if (method == 0 && csz == usz) apress_buf_put(&o, z + data, csz);
        else if (method != 8 || apress_inflate(z + data, csz, &o, usz, &used) || o.n != usz) BAD("%s: inflate", nm);
        if (o.err || apress_crc32(0, o.p, o.n) != crc) BAD("%s: CRC-32", nm);
        if (((nl > 4 && (!strcmp(nm + nl - 4, ".xml") || !strcmp(nm + nl - 4, ".opf") || !strcmp(nm + nl - 4, ".ncx"))) || (nl > 6 && !strcmp(nm + nl - 6, ".xhtml"))) &&
            xml_ok(o.p, o.n, &w))
            BAD("%s: XML (%s)", nm, w);
    }
#undef BAD
    apress_buf_free(&o);
    return count;
}
