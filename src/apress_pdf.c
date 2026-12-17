/*
 * apress_pdf.c - the PDF 1.7 writer (see include/apress_pdf.h).
 *
 * Layout of a file: the header; per page a Flate content stream written as soon as the page
 * ends (pages never wait in memory as drawing calls); images as they are added; then at
 * apress_pdf_finish the fonts (Type0 / CIDFontType2 with Identity-H, the TrueType subset as
 * FontFile2, a /W widths array and a ToUnicode CMap), one resource dictionary shared by every
 * page, the link annotations, the page objects, the page tree, the outlines, the document
 * information, the catalog and a classic cross-reference table whose every offset points at
 * its "N 0 obj" line.
 *
 * The graphics state is tracked (colour, alpha through a shared table of ExtGState
 * dictionaries, line width, dashes, caps, joins, text render mode), so that operators are
 * written only when a value changes; q / Q keep the tracking in step.
 *
 * Deterministic mode: no clock is read and the /ID comes from the bytes themselves, so the
 * same calls give the same file, byte for byte.
 *
 * Part of the stand-alone PDF boundary: apress_pdf.h, apress_core.h and the C library only
 * (plus the Windows API for UTF-8 file names).
 */
#include "apress_pdf.h"
#include "apress_core.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(_WIN32)
#include <windows.h>
#endif

#define GSTACK 32
#define MAX_GS 4096
#define K_CIRCLE 0.55228475f

typedef struct gstate {
    uint32_t fill, stroke;   /* RGB (alpha bits 0) */
    int fa, sa;              /* current alpha pair, 0-255 */
    float lw, dash_on, dash_off;
    int cap, join, tr;
} gstate;

typedef struct pfont {
    apress_ttf *ttf;
    uint8_t *own;            /* the file, when read by apress_pdf_font_add_file */
    apress_subset *sub;
    int used;
    apress_pdf_fstats st;
    int *pics, npics, cpics; /* colour pictures: (glyph, image id or -1, size) triples, each decoded once */
    int *v1, nv1, cv1;       /* COLR version 1 glyphs (R6): (glyph, text colour, form or -1) triples, each drawn once */
} pfont;

typedef struct ppage {
    float w, h;
    int obj, contents;
} ppage;

typedef struct plink {
    int page;
    float r[4];              /* PDF space: x0 y0 x1 y1 */
    int target;
    float ty;                /* top-down y on the target page */
    char *uri;
} plink;

typedef struct poutl {
    int parent, first, last, next, prev, count, page, obj;
    float y;
    char *title;
} poutl;

/* R7: a shading written once for all who draw it (a gradient in its own space, a shadow's profile): its text, its index,
 * the soft mask of it (gray: -1 none yet) */
typedef struct pshare {
    uint32_t h;
    int idx, mask;
    size_t n;
    char *txt;
} pshare;

struct apress_pdf { /* (what the writer uses most first: offsets of one byte) */
    apress_buf cs;             /* the open page's content stream */
    gstate g;
    apress_buf out;
    poutl *outl;
    int npages;
    float ph;
    int noutl, path_open;
    apress_buf path;
    apress_pdf_opts o;
    char *title, *author, *subject, *keywords, *creator, *lang;
    uint64_t *xref;            /* the offset of every object: past 4 GB too */
    int nobj, xcap;
    int page_open;
    ppage *pages;
    int pcap;
    pfont *fonts;
    int nfonts, fcap;
    int *images;             /* object id of each image */
    int nimages, icap;
    int *shades;             /* object id of each shading (axial, radial) */
    int nshades, scap;
    int *masks, nmasks, mcap; /* R6: graphics states of a soft mask (a gradient's alphas): /M */
    int *forms, nforms, fmcap; /* R6: COLR version 1 glyphs as form XObjects: /C */
    pshare *share;           /* R7: shadings written once */
    int nshare, shcap;
    float pd_on, pd_off;     /* the dash of the open path */
    float tc, ts;            /* the text's rotation: 1 - cos, sin (0, 0: upright) */
    plink *links;
    int nlinks, lcap;
    int ocap, otop;          /* otop: the last top-level item (-1: none) */
    uint16_t gs[MAX_GS];     /* (fill alpha << 8) | stroke alpha */
    int ngs;
    gstate gstack[GSTACK];
    int gdepth, gskip;
    int finished;
    char err[160];           /* fatal: the document is lost */
    char last[160];          /* the last refused call (a bad font or image): the document goes on */
};

/* ---------------------------------------------------------------- helpers */

APRESS_COLD static void note(char *dst, const char *msg) {
    size_t n = strlen(msg);
    if (n > 159) n = 159;
    memcpy(dst, msg, n);
    dst[n] = 0;
}

APRESS_COLD static void fail(apress_pdf *pdf, const char *msg) {
    if (!pdf->err[0]) note(pdf->err, msg);
}

APRESS_COLD static int bad(apress_pdf *pdf) {
    if (pdf->out.err || pdf->cs.err || pdf->path.err) fail(pdf, "out of memory");
    return pdf->err[0] != 0;
}

APRESS_COLD static int grow(void **p, int *cap, int need, size_t elem) {
    void *q;
    int nc;
    if (need <= *cap) return 0;
    nc = *cap ? *cap * 2 : 16;
    while (nc < need) nc *= 2;
    q = realloc(*p, (size_t)nc * elem);
    if (!q) return -1;
    memset((char *)q + (size_t)*cap * elem, 0, (size_t)(nc - *cap) * elem);
    *p = q;
    *cap = nc;
    return 0;
}

APRESS_COLD static char *dupstr(const char *s) {
    size_t n;
    char *d;
    if (!s) return NULL;
    n = strlen(s);
    d = (char *)malloc(n + 1);
    if (d) memcpy(d, s, n + 1);
    return d;
}

/* an unsigned decimal */
APRESS_COLD static void udec(apress_buf *b, unsigned long long u) {
    char d[24];
    int n = 24;
    do {
        d[--n] = (char)('0' + u % 10);
        u /= 10;
    } while (u);
    apress_buf_put(b, d + n, (size_t)(24 - n));
}

/* a number with at most three decimals, no exponent, no "-0" */
APRESS_COLD static void num(apress_buf *b, double v) {
    long long q;
    int fp, k;
    if (!(v == v) || v > 1e9 || v < -1e9) v = 0;
    q = (long long)(v * 1000.0 + (v >= 0 ? 0.5 : -0.5));
    if (q < 0) {
        apress_buf_byte(b, '-');
        q = -q;
    }
    udec(b, (unsigned long long)(q / 1000));
    fp = (int)(q % 1000);
    if (fp) {
        char t[4];
        t[0] = '.';
        t[1] = (char)('0' + fp / 100);
        t[2] = (char)('0' + fp / 10 % 10);
        t[3] = (char)('0' + fp % 10);
        for (k = 4; t[k - 1] == '0'; k--) {}
        apress_buf_put(b, t, (size_t)k);
    }
}

static const char HX[] = "0123456789ABCDEF";

/* four hex digits */
APRESS_COLD static void put_hex4(apress_buf *b, unsigned u) {
    char t[4];
    t[0] = HX[(u >> 12) & 15], t[1] = HX[(u >> 8) & 15], t[2] = HX[(u >> 4) & 15], t[3] = HX[u & 15];
    apress_buf_put(b, t, 4);
}

/* a text string (n bytes of UTF-8): UTF-16BE with a byte order mark, in hex */
APRESS_COLD static void text_string(apress_buf *b, const char *s, size_t n) {
    size_t i = 0;
    uint32_t cp;
    apress_buf_str(b, "<FEFF");
    while (apress_utf8_next(s, n, &i, &cp)) {
        if (cp >= 0x10000) put_hex4(b, 0xD800u + ((cp - 0x10000) >> 10)), cp = 0xDC00u + ((cp - 0x10000) & 0x3FF);
        put_hex4(b, cp);
    }
    apress_buf_byte(b, '>');
}

/* an ASCII literal string: ( ) \ escaped, bytes outside printable ASCII percent-encoded */
APRESS_COLD static void lit_string(apress_buf *b, const char *s) {
    apress_buf_byte(b, '(');
    for (; *s; s++) {
        uint8_t c = (uint8_t)*s;
        if (c == '(' || c == ')' || c == '\\') apress_buf_byte(b, '\\');
        if (c < 0x21 || c > 0x7E) {
            apress_buf_byte(b, '%');
            apress_buf_byte(b, HX[c >> 4]);
            c = (uint8_t)HX[c & 15];
        }
        apress_buf_byte(b, c);
    }
    apress_buf_byte(b, ')');
}

/* PDF syntax: %d int, %u unsigned long long, %n number (double, 3 decimals), %r object reference, %c char,
 * %s C string, %t text string, %l literal string */
APRESS_COLD static void pf(apress_buf *b, const char *fmt, ...) {
    va_list ap;
    const char *p = fmt, *run = fmt;
    va_start(ap, fmt);
    for (; *p; p++) {
        if (*p != '%') continue;
        apress_buf_put(b, run, (size_t)(p - run));
        switch (*++p) {
        case 'd': {
            long long v = va_arg(ap, int); /* wide enough to negate INT_MIN */
            if (v < 0) {
                apress_buf_byte(b, '-');
                v = -v;
            }
            udec(b, (unsigned long long)v);
            break;
        }
        case 'u': udec(b, va_arg(ap, unsigned long long)); break;
        case 'n': num(b, va_arg(ap, double)); break;
        case 'r':
            udec(b, (unsigned long long)va_arg(ap, int));
            apress_buf_str(b, " 0 R");
            break;
        case 's': apress_buf_str(b, va_arg(ap, const char *)); break;
        case 'c': apress_buf_byte(b, va_arg(ap, int)); break;
        case 't': {
            const char *s = va_arg(ap, const char *);
            text_string(b, s, s ? strlen(s) : 0);
            break;
        }
        case 'l': lit_string(b, va_arg(ap, const char *)); break;
        default: apress_buf_byte(b, *p); break;
        }
        run = p + 1;
    }
    apress_buf_put(b, run, (size_t)(p - run));
    va_end(ap);
}

APRESS_COLD static int new_obj(apress_pdf *pdf) {
    if (grow((void **)&pdf->xref, &pdf->xcap, pdf->nobj + 2, sizeof(uint64_t))) {
        fail(pdf, "out of memory");
        return 0;
    }
    return ++pdf->nobj;
}

/* starts object id (its offset goes to the xref table), then the text start if any; the caller
 * writes the rest and "endobj" */
APRESS_COLD static void obj(apress_pdf *pdf, int id, const char *start) {
    if (id <= 0 || id > pdf->nobj) return;
    if ((uint64_t)pdf->out.n > 9999999999ull) fail(pdf, "the file passes the xref's ten digits");
    pdf->xref[id] = (uint64_t)pdf->out.n;
    pf(&pdf->out, "%d 0 obj\n%s", id, start ? start : "");
}

/* a stream object: dict holds the keys after /Length and /Filter (may be ""); compress: Flate */
APRESS_COLD static size_t put_stream(apress_pdf *pdf, int id, const char *dict, const uint8_t *data, size_t n, int compress) {
    apress_buf z;
    memset(&z, 0, sizeof z);
    if (compress && apress_zlib_compress(data, n, APRESS_ZLIB_DEFAULT, &z)) {
        fail(pdf, "out of memory");
        apress_buf_free(&z);
        return 0;
    }
    if (compress) {
        data = z.p;
        n = z.n;
    }
    obj(pdf, id, NULL);
    pf(&pdf->out, "<< /Length %u%s %s >>\nstream\n", (unsigned long long)n, compress ? " /Filter /FlateDecode" : "", dict);
    apress_buf_put(&pdf->out, data, n);
    apress_buf_str(&pdf->out, "\nendstream\nendobj\n");
    apress_buf_free(&z);
    return n;
}

/* ---------------------------------------------------------------- files */

APRESS_COLD static FILE *pdf_fopen(const char *path, const char *mode) {
#if defined(_WIN32)
    wchar_t wp[1024], wm[8];
    int i;
    if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, wp, 1024)) return NULL;
    for (i = 0; mode[i] && i < 7; i++) wm[i] = (wchar_t)mode[i];
    wm[i] = 0;
    return _wfopen(wp, wm);
#else
    return fopen(path, mode);
#endif
}

/* ---------------------------------------------------------------- document */

APRESS_COLD apress_pdf *apress_pdf_create(const apress_pdf_opts *opts) {
    apress_pdf *pdf = (apress_pdf *)calloc(1, sizeof *pdf);
    if (!pdf) return NULL;
    if (opts) pdf->o = *opts;
    pdf->title = dupstr(pdf->o.title);
    pdf->author = dupstr(pdf->o.author);
    pdf->subject = dupstr(pdf->o.subject);
    pdf->keywords = dupstr(pdf->o.keywords);
    pdf->creator = dupstr(pdf->o.creator);
    pdf->lang = dupstr(pdf->o.lang);
    pdf->nobj = 4; /* 1 catalog, 2 page tree, 3 resources, 4 information */
    pdf->otop = -1;
    if (grow((void **)&pdf->xref, &pdf->xcap, 64, sizeof(uint64_t))) {
        apress_pdf_destroy(pdf);
        return NULL;
    }
    apress_buf_str(&pdf->out, "%PDF-1.7\n%\xE2\xE3\xCF\xD3\n");
    if (pdf->out.err) {
        apress_pdf_destroy(pdf);
        return NULL;
    }
    return pdf;
}

APRESS_COLD void apress_pdf_destroy(apress_pdf *pdf) {
    int i;
    if (!pdf) return;
    for (i = 0; i < pdf->nfonts; i++) {
        apress_subset_free(pdf->fonts[i].sub);
        apress_ttf_close(pdf->fonts[i].ttf);
        free(pdf->fonts[i].own);
        free(pdf->fonts[i].pics);
        free(pdf->fonts[i].v1);
    }
    free(pdf->masks);
    for (i = 0; i < pdf->nshare; i++) free(pdf->share[i].txt);
    free(pdf->share);
    free(pdf->forms);
    for (i = 0; i < pdf->nlinks; i++) free(pdf->links[i].uri);
    for (i = 0; i < pdf->noutl; i++) free(pdf->outl[i].title);
    free(pdf->fonts);
    free(pdf->links);
    free(pdf->outl);
    free(pdf->pages);
    free(pdf->images);
    free(pdf->shades);
    free(pdf->xref);
    free(pdf->title);
    free(pdf->author);
    free(pdf->subject);
    free(pdf->keywords);
    free(pdf->creator);
    free(pdf->lang);
    apress_buf_free(&pdf->out);
    apress_buf_free(&pdf->cs);
    apress_buf_free(&pdf->path);
    free(pdf);
}

APRESS_COLD void apress_pdf_free(void *p) { free(p); }

APRESS_COLD const char *apress_pdf_error(const apress_pdf *pdf) { return !pdf ? "no document" : pdf->err[0] ? pdf->err : pdf->last; }

/* ---------------------------------------------------------------- fonts */

APRESS_COLD static int font_add(apress_pdf *pdf, const uint8_t *data, size_t size, int face, uint8_t *own) {
    pfont *f;
    apress_ttf *ttf = NULL;
    if (!bad(pdf) && !pdf->finished) ttf = apress_ttf_open(data, size, face);
    if (!ttf) {
        if (!pdf->err[0]) note(pdf->last, "not a TrueType font with glyf outlines");
        free(own);
        return -1;
    }
    if (grow((void **)&pdf->fonts, &pdf->fcap, pdf->nfonts + 1, sizeof(pfont))) {
        apress_ttf_close(ttf);
        free(own);
        fail(pdf, "out of memory");
        return -1;
    }
    f = &pdf->fonts[pdf->nfonts];
    memset(f, 0, sizeof *f);
    f->ttf = ttf;
    f->own = own;
    f->sub = apress_subset_new(ttf);
    f->st.original_bytes = size;
    if (!f->sub) {
        apress_ttf_close(ttf);
        free(own);
        fail(pdf, "out of memory");
        return -1;
    }
    return pdf->nfonts++;
}

APRESS_COLD int apress_pdf_font_add_memory(apress_pdf *pdf, const uint8_t *ttf, size_t size, int face_index, const char *name) {
    (void)name;
    if (!pdf || !ttf) return -1;
    return font_add(pdf, ttf, size, face_index, NULL);
}

APRESS_COLD int apress_pdf_font_add_file(apress_pdf *pdf, const char *path, int face_index) {
    FILE *fp;
    long n = 0;
    uint8_t *data = NULL;
    if (!pdf || !path) return -1;
    fp = pdf_fopen(path, "rb");
    if (fp && !fseek(fp, 0, SEEK_END) && (n = ftell(fp)) > 0 && n <= (1L << 28) && !fseek(fp, 0, SEEK_SET)) {
        data = (uint8_t *)malloc((size_t)n);
        if (data && fread(data, 1, (size_t)n, fp) != (size_t)n) {
            free(data);
            data = NULL;
        }
    }
    if (fp) fclose(fp);
    if (!data) {
        note(pdf->last, "cannot read the font file");
        return -1;
    }
    return font_add(pdf, data, (size_t)n, face_index, data);
}

APRESS_COLD static pfont *get_font(apress_pdf *pdf, int id) { return pdf && id >= 0 && id < pdf->nfonts ? &pdf->fonts[id] : NULL; }

APRESS_COLD int apress_pdf_font_has(apress_pdf *pdf, int font_id, uint32_t cp) {
    pfont *f = get_font(pdf, font_id);
    return f && apress_ttf_glyph(f->ttf, cp) != 0;
}

/* the advance of a code point in font units, as drawn */
APRESS_COLD static int cp_advance(const pfont *f, uint32_t cp) {
    unsigned g = apress_ttf_glyph(f->ttf, cp);
    int upem = apress_ttf_get_info(f->ttf)->units_per_em;
    if (g) return apress_ttf_advance(f->ttf, g);
    return apress_is_wide(cp) ? upem : upem / 2;
}

APRESS_COLD float apress_pdf_text_width(apress_pdf *pdf, int font_id, const char *utf8, size_t len, float size_pt) {
    pfont *f = get_font(pdf, font_id);
    size_t i = 0;
    uint32_t cp;
    long sum = 0;
    if (!f || !utf8) return 0;
    while (apress_utf8_next(utf8, len, &i, &cp))
        if (!apress_is_invisible(cp)) sum += cp_advance(f, cp);
    return (float)sum * size_pt / (float)apress_ttf_get_info(f->ttf)->units_per_em;
}

APRESS_COLD int apress_pdf_font_metrics(apress_pdf *pdf, int font_id, float size, apress_pdf_fmetrics *m) {
    pfont *f = get_font(pdf, font_id);
    const apress_ttf_info *in;
    float s;
    if (!f || !m) return -1;
    in = apress_ttf_get_info(f->ttf);
    s = size / (float)in->units_per_em;
    m->ascent = (float)in->ascent * s;
    m->descent = (float)in->descent * s;
    m->line_gap = (float)in->line_gap * s;
    m->cap_height = (float)in->cap_height * s;
    m->x_height = (float)in->x_height * s;
    m->units_per_em = in->units_per_em;
    m->glyphs = in->num_glyphs;
    note(m->family, in->family);
    m->family[63] = 0;
    return 0;
}

APRESS_COLD int apress_pdf_font_stats(const apress_pdf *pdf, int font_id, apress_pdf_fstats *st) {
    if (!pdf || font_id < 0 || font_id >= pdf->nfonts || !st) return -1;
    *st = pdf->fonts[font_id].st;
    return 0;
}

/* ---------------------------------------------------------------- pages and state */

APRESS_COLD int apress_pdf_page_begin(apress_pdf *pdf, float w, float h) {
    if (!pdf || pdf->finished || bad(pdf)) return -1;
    if (pdf->page_open) apress_pdf_page_end(pdf);
    if (!(w >= 1 && w <= 14400 && h >= 1 && h <= 14400)) {
        fail(pdf, "a page size outside 1 - 14400 points");
        return -1;
    }
    if (pdf->npages >= 1000000 || grow((void **)&pdf->pages, &pdf->pcap, pdf->npages + 1, sizeof(ppage))) {
        fail(pdf, "too many pages");
        return -1;
    }
    pdf->pages[pdf->npages].w = w;
    pdf->pages[pdf->npages].h = h;
    pdf->pages[pdf->npages].obj = new_obj(pdf);
    pdf->ph = h;
    pdf->page_open = 1;
    pdf->path_open = 0;
    pdf->cs.n = 0;
    memset(&pdf->g, 0, sizeof pdf->g);
    pdf->g.fa = pdf->g.sa = 255;
    pdf->g.lw = 1.0f;
    pdf->gdepth = pdf->gskip = 0;
    return pdf->npages++;
}

APRESS_COLD void apress_pdf_page_end(apress_pdf *pdf) {
    int id;
    if (!pdf || !pdf->page_open) return;
    while (pdf->gdepth > 0) {
        apress_buf_str(&pdf->cs, "Q\n");
        pdf->gdepth--;
    }
    pdf->page_open = 0;
    if (bad(pdf)) return;
    id = new_obj(pdf);
    pdf->pages[pdf->npages - 1].contents = id;
    put_stream(pdf, id, "", pdf->cs.p, pdf->cs.n, !pdf->o.uncompressed);
    pdf->cs.n = 0;
}

APRESS_COLD int apress_pdf_page_count(const apress_pdf *pdf) { return pdf ? pdf->npages : 0; }

APRESS_COLD static int drawing(apress_pdf *pdf) { return pdf && pdf->page_open && !pdf->finished && !bad(pdf); }

#define Y(v) (pdf->ph - (v))

APRESS_COLD static void set_alpha(apress_pdf *pdf, int fa, int sa) {
    int i;
    uint16_t key;
    if (fa == pdf->g.fa && sa == pdf->g.sa) return;
    key = (uint16_t)(fa << 8 | sa);
    for (i = 0; i < pdf->ngs && pdf->gs[i] != key; i++) {}
    if (i == pdf->ngs) {
        if (pdf->ngs < MAX_GS) pdf->gs[pdf->ngs++] = key;
        else { /* table full: the closest pair */
            int best = 0, bd = 1 << 30, k;
            for (k = 0; k < pdf->ngs; k++) {
                int d = abs((pdf->gs[k] >> 8) - fa) + abs((pdf->gs[k] & 255) - sa);
                if (d < bd) bd = d, best = k;
            }
            i = best;
        }
    }
    pf(&pdf->cs, "/G%d gs\n", i);
    pdf->g.fa = pdf->gs[i] >> 8;
    pdf->g.sa = pdf->gs[i] & 255;
}

APRESS_COLD static void set_color(apress_pdf *pdf, uint32_t rgba, int stroke) {
    uint32_t rgb = rgba & 0xFFFFFF00u, *cur = stroke ? &pdf->g.stroke : &pdf->g.fill;
    if (rgb == *cur) return;
    pf(&pdf->cs, "%n %n %n %s\n", (double)(rgba >> 24) / 255.0, (double)((rgba >> 16) & 255) / 255.0,
       (double)((rgba >> 8) & 255) / 255.0, stroke ? "RG" : "rg");
    *cur = rgb;
}

APRESS_COLD static void set_stroke(apress_pdf *pdf, uint32_t rgba, float w) {
    set_color(pdf, rgba, 1);
    if (w != pdf->g.lw) {
        pf(&pdf->cs, "%n w\n", (double)w);
        pdf->g.lw = w;
    }
}

APRESS_COLD static void set_dash(apress_pdf *pdf, float on, float off) {
    if (on <= 0) on = off = 0;
    if (on == pdf->g.dash_on && off == pdf->g.dash_off) return;
    if (on > 0) pf(&pdf->cs, "[%n %n] 0 d\n", (double)on, (double)(off > 0 ? off : on));
    else apress_buf_str(&pdf->cs, "[] 0 d\n");
    pdf->g.dash_on = on;
    pdf->g.dash_off = off;
}

APRESS_COLD void apress_pdf_line_style(apress_pdf *pdf, int cap, int join) {
    if (!drawing(pdf)) return;
    if (cap < 0 || cap > 2) cap = 0;
    if (join < 0 || join > 2) join = 0;
    if (cap != pdf->g.cap) pf(&pdf->cs, "%d J\n", cap);
    if (join != pdf->g.join) pf(&pdf->cs, "%d j\n", join);
    pdf->g.cap = cap;
    pdf->g.join = join;
}

APRESS_COLD void apress_pdf_save(apress_pdf *pdf) {
    if (!drawing(pdf)) return;
    if (pdf->gdepth >= GSTACK) {
        pdf->gskip++;
        return;
    }
    pdf->gstack[pdf->gdepth++] = pdf->g;
    apress_buf_str(&pdf->cs, "q\n");
}

APRESS_COLD void apress_pdf_restore(apress_pdf *pdf) {
    if (!drawing(pdf)) return;
    if (pdf->gskip) {
        pdf->gskip--;
        return;
    }
    if (pdf->gdepth <= 0) return;
    pdf->g = pdf->gstack[--pdf->gdepth];
    apress_buf_str(&pdf->cs, "Q\n");
}

#define AP_PDF_MIN(a, b) ((a) < (b) ? (a) : (b))
#define AP_PDF_MAX(a, b) ((a) > (b) ? (a) : (b))
APRESS_COLD static float apress_pdf_absmax(float a, float b) {
    a = a < 0 ? -a : a;
    b = b < 0 ? -b : b;
    return a > b ? a : b;
}

/* a rectangle's path, its corners top left, top right, bottom right, bottom left rounded by r (scaled down
 * together when they do not fit, as CSS does); four equal radii give the path of R1 - R4 to the byte */
APRESS_COLD int apress_pdf_radii(float w, float h, const float r4[4], float r[4]) {
    float f = 1;
    int i, round = 0;
    for (i = 0; i < 4; i++) r[i] = r4[i] > 0 ? r4[i] : 0;
    if (r[0] == r[1] && r[1] == r[2] && r[2] == r[3]) { /* one radius: at most half of each side */
        if (r[0] > w / 2) r[0] = w / 2;
        if (r[0] > h / 2) r[0] = h / 2;
        r[1] = r[2] = r[3] = r[0];
    } else {
        for (i = 0; i < 4; i++) { /* a side's two corners at most its length, all scaled alike */
            float side = i & 1 ? h : w, sum = r[i] + r[(i + 1) & 3];
            if (sum > side) f = AP_PDF_MIN(f, side / sum);
        }
        for (i = 0; i < 4; i++) r[i] *= f;
    }
    for (i = 0; i < 4; i++) round |= r[i] > 0.01f;
    return round;
}

APRESS_COLD static void put_rect_path4(apress_buf *b, float ph, float x, float y, float w, float h, const float *r4) {
    double x0 = x, x1 = x + w, yt = ph - y, yb = ph - (y + h), k;
    float r[4];
    int i;
    if (!apress_pdf_radii(w, h, r4, r)) {
        pf(b, "%n %n %n %n re\n", x0, yb, (double)w, (double)h);
        return;
    }
    pf(b, "%n %n m ", x0 + r[0], yt);
    for (i = 1; i <= 4; i++) { /* top right, bottom right, bottom left, top left: the side up to the corner, its arc */
        static const signed char CX[4] = {0, 1, 1, 0}, CY[4] = {1, 1, 0, 0}, IX[4] = {0, 1, 0, -1}, IY[4] = {1, 0, -1, 0};
        int c = i & 3, o = (c + 1) & 3;
        double cx = CX[c] ? x1 : x0, cy = CY[c] ? yt : yb, lx = cx - r[c] * IX[c], ly = cy - r[c] * IY[c], ex = cx + r[c] * IX[o], ey = cy + r[c] * IY[o];
        pf(b, "%n %n l ", lx, ly);
        if (r[c] > 0.01f) {
            k = r[c] * K_CIRCLE;
            pf(b, "%n %n %n %n %n %n c%s", lx + k * IX[c], ly + k * IY[c], ex - k * IX[o], ey - k * IY[o], ex, ey, i == 4 ? " h\n" : "\n");
        } else
            apress_buf_str(b, i == 4 ? "h\n" : "\n");
    }
}

APRESS_COLD static void put_rect_path(apress_buf *b, float ph, float x, float y, float w, float h, float r) {
    float r4[4];
    r4[0] = r4[1] = r4[2] = r4[3] = r;
    put_rect_path4(b, ph, x, y, w, h, r4);
}

APRESS_COLD static int norm_box(float *x, float *y, float *w, float *h) {
    if (!(*x == *x) || !(*y == *y) || !(*w == *w) || !(*h == *h)) return -1;
    if (*w < 0) *x += *w, *w = -*w;
    if (*h < 0) *y += *h, *h = -*h;
    return 0;
}

APRESS_COLD void apress_pdf_clip_roundrect(apress_pdf *pdf, float x, float y, float w, float h, float r) {
    if (!drawing(pdf) || norm_box(&x, &y, &w, &h)) return;
    put_rect_path(&pdf->cs, pdf->ph, x, y, w, h, r);
    apress_buf_str(&pdf->cs, "W n\n");
}

APRESS_COLD void apress_pdf_clip_rect(apress_pdf *pdf, float x, float y, float w, float h) { apress_pdf_clip_roundrect(pdf, x, y, w, h, 0); }

APRESS_COLD void apress_pdf_clip_rrect4(apress_pdf *pdf, float x, float y, float w, float h, const float r[4]) {
    static const float Z[4] = {0, 0, 0, 0};
    if (!drawing(pdf) || norm_box(&x, &y, &w, &h)) return;
    put_rect_path4(&pdf->cs, pdf->ph, x, y, w, h, r ? r : Z);
    apress_buf_str(&pdf->cs, "W n\n");
}

/* the colours and alphas of a paint, then the operator: fill, stroke or both */
APRESS_COLD static const char *paint_setup(apress_pdf *pdf, uint32_t fill, uint32_t stroke, float sw) {
    int f = (fill & 255) != 0, s = (stroke & 255) != 0 && sw > 0;
    if (!f && !s) return NULL;
    set_alpha(pdf, f ? (int)(fill & 255) : pdf->g.fa, s ? (int)(stroke & 255) : pdf->g.sa);
    if (f) set_color(pdf, fill, 0);
    if (s) {
        set_stroke(pdf, stroke, sw);
        set_dash(pdf, 0, 0);
    }
    return f && s ? "B" : f ? "f" : "S";
}

APRESS_COLD void apress_pdf_rect(apress_pdf *pdf, float x, float y, float w, float h, float radius, uint32_t fill, uint32_t stroke,
                                 float sw) {
    const char *op;
    if (!drawing(pdf) || norm_box(&x, &y, &w, &h) || !(op = paint_setup(pdf, fill, stroke, sw))) return;
    put_rect_path(&pdf->cs, pdf->ph, x, y, w, h, radius);
    pf(&pdf->cs, "%s\n", op);
}

APRESS_COLD void apress_pdf_rect_r4(apress_pdf *pdf, float x, float y, float w, float h, const float r[4], uint32_t fill, uint32_t stroke,
                                    float sw) {
    static const float Z[4] = {0, 0, 0, 0};
    const char *op;
    if (!drawing(pdf) || norm_box(&x, &y, &w, &h) || !(op = paint_setup(pdf, fill, stroke, sw))) return;
    put_rect_path4(&pdf->cs, pdf->ph, x, y, w, h, r ? r : Z);
    pf(&pdf->cs, "%s\n", op);
}

APRESS_COLD void apress_pdf_line(apress_pdf *pdf, float x0, float y0, float x1, float y1, uint32_t stroke, float width, float on,
                                 float off) {
    if (!drawing(pdf) || (stroke & 255) == 0 || !(width > 0)) return;
    set_alpha(pdf, pdf->g.fa, (int)(stroke & 255));
    set_stroke(pdf, stroke, width);
    set_dash(pdf, on, off);
    pf(&pdf->cs, "%n %n m %n %n l S\n", (double)x0, (double)Y(y0), (double)x1, (double)Y(y1));
}

APRESS_COLD void apress_pdf_path_begin(apress_pdf *pdf) {
    if (!drawing(pdf)) return;
    pdf->path.n = 0;
    pdf->path_open = 1;
    pdf->pd_on = pdf->pd_off = 0;
}

APRESS_COLD void apress_pdf_path_dash(apress_pdf *pdf, float on, float off) {
    if (!drawing(pdf) || !pdf->path_open || !(on > 0 && on < 1e4f)) return;
    pdf->pd_on = on;
    pdf->pd_off = off > 0 && off < 1e4f ? off : on;
}

/* an axial shading object from (x0, y0) to (x1, y1) (page space, top down) through the colours of n stops (alpha
 * aside): its index for /Sh, -1 when out of memory. One interval: /FunctionType 2; more: /FunctionType 3 of them,
 * an interval of one colour before the first stop and after the last, none of zero length (a hard stop) */
/* R6: a shading of type 2 (axial: co x0 y0 x1 y1) or 3 (radial: x0 y0 r0 x1 y1 r1), the coordinates as given; gray:
 * the stops' alphas as a DeviceGray (a soft mask's), else their colours. Up to 32 stops (COLR's) */
#define MAXST 34
APRESS_COLD static int shade(apress_pdf *pdf, int type, const double *co, const apress_pdf_stop *st, int n, int gray, int share) {
    float hi[MAXST];
    uint32_t ca[MAXST], cb[MAXST], hs = 2166136261u;
    int id, i, m = 0, k;
    float prev = 0;
    uint32_t pc = st[0].rgba;
    apress_buf keep = pdf->out, b; /* the text apart first (R7: the same written once when shared) */
    for (i = 0; i <= n; i++) {
        float t = i < n ? st[i].offset : 1;
        uint32_t c = i < n ? st[i].rgba : pc;
        if (t > prev && m < MAXST) hi[m] = t, ca[m] = pc, cb[m] = c, m++;
        if (t > prev) prev = t;
        pc = c;
    }
    if (!m) hi[0] = 1, ca[0] = cb[0] = pc, m = 1;
    memset(&pdf->out, 0, sizeof pdf->out);
    apress_buf_str(&pdf->out, type == 3 ? "<< /ShadingType 3 /ColorSpace /Device" : "<< /ShadingType 2 /ColorSpace /Device");
    apress_buf_str(&pdf->out, gray ? "Gray /Coords [" : "RGB /Coords [");
    for (i = 0; i < (type == 3 ? 6 : 4); i++) pf(&pdf->out, i ? " %n" : "%n", co[i]);
    apress_buf_str(&pdf->out, "] /Function ");
    if (m > 1) apress_buf_str(&pdf->out, "<< /FunctionType 3 /Domain [0 1] /Functions [");
    for (i = 0; i < m; i++) {
        apress_buf_str(&pdf->out, "<< /FunctionType 2 /Domain [0 1] /C0 [");
        for (k = 0; k < 2; k++) {
            uint32_t c = k ? cb[i] : ca[i];
            if (gray) pf(&pdf->out, "%n]%s", (double)(c & 255) / 255.0, k ? " /N 1 >>" : " /C1 [");
            else
                pf(&pdf->out, "%n %n %n]%s", (double)(c >> 24) / 255.0, (double)((c >> 16) & 255) / 255.0, (double)((c >> 8) & 255) / 255.0,
                   k ? " /N 1 >>" : " /C1 [");
        }
    }
    if (m > 1) {
        apress_buf_str(&pdf->out, "] /Bounds [");
        for (i = 0; i + 1 < m; i++) pf(&pdf->out, i ? " %n" : "%n", (double)hi[i]);
        apress_buf_str(&pdf->out, "] /Encode [");
        for (i = 0; i < m; i++) apress_buf_str(&pdf->out, i ? " 0 1" : "0 1");
        apress_buf_str(&pdf->out, "] >>");
    }
    apress_buf_str(&pdf->out, " /Extend [true true] >>\nendobj\n");
    b = pdf->out, pdf->out = keep;
    for (i = 0; i < (int)b.n; i++) hs = (hs ^ (uint8_t)b.p[i]) * 16777619u;
    for (i = 0; share && i < pdf->nshare; i++)
        if (pdf->share[i].h == hs && pdf->share[i].n == b.n && !memcmp(pdf->share[i].txt, b.p, b.n)) {
            apress_buf_free(&b);
            return pdf->share[i].idx;
        }
    if (b.err || pdf->nshades >= 1000000 || grow((void **)&pdf->shades, &pdf->scap, pdf->nshades + 1, sizeof(int)) || !(id = new_obj(pdf)) ||
        (share && grow((void **)&pdf->share, &pdf->shcap, pdf->nshare + 1, sizeof(pshare)))) {
        apress_buf_free(&b);
        fail(pdf, "out of memory");
        return -1;
    }
    obj(pdf, id, NULL);
    apress_buf_put(&pdf->out, b.p, b.n);
    if (share) {
        pshare *x = &pdf->share[pdf->nshare++];
        x->h = hs, x->idx = pdf->nshades, x->mask = -1, x->n = b.n, x->txt = (char *)b.p;
    } else
        apress_buf_free(&b);
    pdf->shades[pdf->nshades] = id;
    return pdf->nshades++;
}

/* R1 - R5's axial shading in page space (top down): the same bytes as ever */
APRESS_COLD static int shading(apress_pdf *pdf, float x0, float y0, float x1, float y1, const apress_pdf_stop *st, int n) {
    double co[4];
    co[0] = (double)x0, co[1] = (double)Y(y0), co[2] = (double)x1, co[3] = (double)Y(y1);
    return shade(pdf, 2, co, st, n, 0, 0);
}

/* R6: a soft mask of the stops' alphas along the same axis (a luminosity group of their gray shading): the graphics
 * state that sets it, its index for /M; -1 when out of memory */
APRESS_COLD static int soft_mask(apress_pdf *pdf, int type, const double *co, const apress_pdf_stop *st, int n, int share) {
    int sh = shade(pdf, type, co, st, n, 1, share), form, gs, k;
    char cs[24];
    for (k = 0; share && sh >= 0 && k < pdf->nshare; k++) /* R7: a shared one's mask once */
        if (pdf->share[k].idx == sh) {
            if (pdf->share[k].mask >= 0) return pdf->share[k].mask;
            break;
        }
    if (sh < 0 || pdf->nmasks >= 1000000 || grow((void **)&pdf->masks, &pdf->mcap, pdf->nmasks + 1, sizeof(int)) || !(form = new_obj(pdf))) {
        fail(pdf, "out of memory");
        return -1;
    }
    snprintf(cs, sizeof cs, "/Sh%d sh\n", sh);
    put_stream(pdf, form, "/Type /XObject /Subtype /Form /BBox [-32000 -32000 32000 32000] /Group << /S /Transparency /CS /DeviceGray >> /Resources 3 0 R",
               (const uint8_t *)cs, strlen(cs), 0);
    if (!(gs = new_obj(pdf))) return -1;
    obj(pdf, gs, NULL);
    pf(&pdf->out, "<< /Type /ExtGState /SMask << /Type /Mask /S /Luminosity /G %r >> >>\nendobj\n", form);
    pdf->masks[pdf->nmasks] = gs;
    if (share && k < pdf->nshare) pdf->share[k].mask = pdf->nmasks;
    return pdf->nmasks++;
}

/* R6: the gradient in the clip already set (q open): axial (type 2, c: x0 y0 x1 y1) or radial (3, c: x0 y0 r0 x1 y1 r1)
 * in the gradient's space, m (NULL: none) taking it into the page (flip: page space, top down) or into the space in
 * force (a glyph's form). Stops of one alpha are painted at that alpha; stops of several through a soft mask of their
 * alphas, a transparent stop taking its neighbours' colours (premultiplied, as CSS and COLR interpolate) */
APRESS_COLD static void shade_in_clip(apress_pdf *pdf, int type, const float *c, const float *m, int flip, const apress_pdf_stop *in, int n, int share) {
    apress_pdf_stop st[MAXST], col[2 * MAXST];
    double co[6];
    float prev = 0;
    int i, k = type == 3 ? 6 : 4, same = 1, nc = 0, sh, mk = -1;
    if (n < 1) return;
    if (n > 32) n = 32;
    for (i = 0; i < n; i++) { /* offsets kept within 0 - 1, never before the one before */
        st[i] = in[i];
        if (!(st[i].offset >= prev)) st[i].offset = prev;
        if (st[i].offset > 1) st[i].offset = 1;
        prev = st[i].offset;
        same &= (st[i].rgba & 255) == (st[0].rgba & 255);
    }
    if (same && !(st[0].rgba & 255)) return;
    for (i = 0; i < k; i++) co[i] = (double)c[i];
    if (m) {
        double det = (double)m[0] * m[3] - (double)m[1] * m[2];
        if (!(det > 1e-12 || det < -1e-12)) return;
        if (flip) pf(&pdf->cs, "%n %n %n %n %n %n cm\n", (double)m[0], -(double)m[1], (double)m[2], -(double)m[3], (double)m[4], (double)pdf->ph - m[5]);
        else pf(&pdf->cs, "%n %n %n %n %n %n cm\n", (double)m[0], (double)m[1], (double)m[2], (double)m[3], (double)m[4], (double)m[5]);
    } else if (flip) /* the y of both ends turned up */
        co[1] = (double)pdf->ph - co[1], co[type == 3 ? 4 : 3] = (double)pdf->ph - co[type == 3 ? 4 : 3];
    for (i = 0; i < n; i++) { /* the colours: a transparent stop takes each neighbour's (two stops at its place) */
        int l = i > 0 && (st[i - 1].rgba & 255), r = i + 1 < n && (st[i + 1].rgba & 255);
        if (same || (st[i].rgba & 255)) col[nc++] = st[i];
        else {
            if (l) col[nc] = st[i], col[nc++].rgba = st[i - 1].rgba;
            if (r) col[nc] = st[i], col[nc++].rgba = st[i + 1].rgba;
            if (!l && !r) col[nc++] = st[i];
        }
    }
    if (!same && (mk = soft_mask(pdf, type, co, st, n, share)) < 0) return;
    if ((sh = shade(pdf, type, co, col, nc, 0, share)) < 0) return;
    if (mk >= 0) {
        set_alpha(pdf, 255, pdf->g.sa);
        pf(&pdf->cs, "/M%d gs\n", mk);
    } else
        set_alpha(pdf, (int)(st[0].rgba & 255), pdf->g.sa);
    pf(&pdf->cs, "/Sh%d sh\n", sh);
}

APRESS_COLD void apress_pdf_rect_radial(apress_pdf *pdf, float x, float y, float w, float h, const float r[4], float cx0, float cy0, float r0, float cx1,
                                        float cy1, float r1, const float *m6, const apress_pdf_stop *stops, int n) {
    static const float Z[4] = {0, 0, 0, 0};
    float c[6];
    gstate keep;
    if (!drawing(pdf) || norm_box(&x, &y, &w, &h) || !stops || n < 1 || !(r0 >= 0 && r1 >= 0)) return;
    c[0] = cx0, c[1] = cy0, c[2] = r0, c[3] = cx1, c[4] = cy1, c[5] = r1;
    keep = pdf->g;
    apress_buf_str(&pdf->cs, "q\n");
    put_rect_path4(&pdf->cs, pdf->ph, x, y, w, h, r ? r : Z);
    apress_buf_str(&pdf->cs, "W n\n");
    shade_in_clip(pdf, 3, c, m6, 1, stops, n > 8 ? 8 : n, 0);
    apress_buf_str(&pdf->cs, "Q\n");
    pdf->g = keep;
}

/* the gradient in the clip already set (q is open): one shading at one alpha; R7: of several, through a soft mask of
 * them in the axis's own space (0 0 to 1 0 under cm: written once for every gradient of those stops) */
APRESS_COLD static void gradient_in_clip(apress_pdf *pdf, float x0, float y0, float x1, float y1, const apress_pdf_stop *in, int n) {
    apress_pdf_stop st[8];
    float dx = x1 - x0, dy = y1 - y0, prev = 0;
    int i, same = 1, sh;
    if (n < 1) return;
    if (n > 8) n = 8;
    for (i = 0; i < n; i++) { /* offsets clamped to 0 - 1, never before the one before (CSS) */
        st[i] = in[i];
        if (!(st[i].offset >= prev)) st[i].offset = prev;
        if (st[i].offset > 1) st[i].offset = 1;
        prev = st[i].offset;
        same &= (st[i].rgba & 255) == (st[0].rgba & 255);
    }
    if (apress_pdf_absmax(dx, dy) < 1e-3f) { /* no axis: the last colour */
        set_alpha(pdf, (int)(st[n - 1].rgba & 255), pdf->g.sa);
        set_color(pdf, st[n - 1].rgba, 0);
        apress_buf_str(&pdf->cs, "-99999 -99999 199998 199998 re f\n");
        return;
    }
    if (same) {
        if (!(st[0].rgba & 255) || (sh = shading(pdf, x0, y0, x1, y1, st, n)) < 0) return;
        set_alpha(pdf, (int)(st[0].rgba & 255), pdf->g.sa);
        pf(&pdf->cs, "/Sh%d sh\n", sh);
        return;
    }
    {
        float c[4] = {0, 0, 1, 0}, m[6];
        m[0] = dx, m[1] = dy, m[2] = -dy, m[3] = dx, m[4] = x0, m[5] = y0;
        shade_in_clip(pdf, 2, c, m, 1, st, n, 1);
    }
}

/* the path just written as the clip (q open, the state to restore in keep), the gradient in it, Q */
APRESS_COLD static void clip_gradient(apress_pdf *pdf, gstate keep, int even_odd, float x0, float y0, float x1, float y1, const apress_pdf_stop *stops,
                                      int n) {
    apress_buf_str(&pdf->cs, even_odd ? "W* n\n" : "W n\n");
    gradient_in_clip(pdf, x0, y0, x1, y1, stops, n);
    apress_buf_str(&pdf->cs, "Q\n");
    pdf->g = keep;
}

APRESS_COLD void apress_pdf_rect_gradient_ex(apress_pdf *pdf, float x, float y, float w, float h, const float r[4], float x0, float y0, float x1,
                                             float y1, const apress_pdf_stop *stops, int n) {
    static const float Z[4] = {0, 0, 0, 0};
    gstate keep;
    if (!drawing(pdf) || norm_box(&x, &y, &w, &h) || !stops || n < 1) return;
    keep = pdf->g;
    apress_buf_str(&pdf->cs, "q\n");
    set_alpha(pdf, (int)(stops[0].rgba & 255), pdf->g.sa); /* one alpha (the most): set before the path, as R3 did */
    put_rect_path4(&pdf->cs, pdf->ph, x, y, w, h, r ? r : Z);
    clip_gradient(pdf, keep, 0, x0, y0, x1, y1, stops, n);
}

/* a two-colour gradient (R3): dir 1 left to right, 2 top to bottom, 3 top left to bottom right; the alpha of c0 */
APRESS_COLD void apress_pdf_rect_gradient(apress_pdf *pdf, float x, float y, float w, float h, float radius, uint32_t c0, uint32_t c1, int dir) {
    apress_pdf_stop st[2];
    float r[4];
    if (!drawing(pdf) || norm_box(&x, &y, &w, &h) || !(c0 & 255)) return;
    if (dir < 1 || dir > 3) {
        apress_pdf_rect(pdf, x, y, w, h, radius, c0, 0, 0);
        return;
    }
    st[0].offset = 0, st[0].rgba = c0, st[1].offset = 1, st[1].rgba = (c1 & 0xFFFFFF00u) | (c0 & 255);
    r[0] = r[1] = r[2] = r[3] = radius;
    apress_pdf_rect_gradient_ex(pdf, x, y, w, h, r, x, y, dir == 2 ? x : x + w, dir == 1 ? y : y + h, st, 2);
}

APRESS_COLD static int path_ok(apress_pdf *pdf) { return drawing(pdf) && pdf->path_open; }

APRESS_COLD void apress_pdf_path_gradient(apress_pdf *pdf, float x0, float y0, float x1, float y1, const apress_pdf_stop *stops, int n, int even_odd) {
    gstate keep;
    if (!path_ok(pdf)) return;
    pdf->path_open = 0;
    if (!pdf->path.n || !stops || n < 1) return;
    keep = pdf->g;
    apress_buf_str(&pdf->cs, "q\n");
    apress_buf_put(&pdf->cs, pdf->path.p, pdf->path.n);
    pdf->path.n = 0;
    clip_gradient(pdf, keep, even_odd, x0, y0, x1, y1, stops, n);
}

APRESS_COLD void apress_pdf_path_radial(apress_pdf *pdf, float cx0, float cy0, float r0, float cx1, float cy1, float r1, const float *m6,
                                        const apress_pdf_stop *stops, int n, int even_odd) {
    float c[6];
    gstate keep;
    if (!path_ok(pdf)) return;
    pdf->path_open = 0;
    if (!pdf->path.n || !stops || n < 1 || !(r0 >= 0 && r1 >= 0)) return;
    c[0] = cx0, c[1] = cy0, c[2] = r0, c[3] = cx1, c[4] = cy1, c[5] = r1;
    keep = pdf->g;
    apress_buf_str(&pdf->cs, "q\n");
    apress_buf_put(&pdf->cs, pdf->path.p, pdf->path.n);
    pdf->path.n = 0;
    apress_buf_str(&pdf->cs, even_odd ? "W* n\n" : "W n\n");
    shade_in_clip(pdf, 3, c, m6, 1, stops, n > 8 ? 8 : n, 0);
    apress_buf_str(&pdf->cs, "Q\n");
    pdf->g = keep;
}

/* R7: the open path as the clip of what follows (until apress_pdf_restore) */
APRESS_COLD void apress_pdf_path_clip(apress_pdf *pdf, int even_odd) {
    if (!path_ok(pdf)) return;
    pdf->path_open = 0;
    if (!pdf->path.n) apress_buf_str(&pdf->path, "0 0 0 0 re\n"); /* no path: nothing passes */
    apress_buf_put(&pdf->cs, pdf->path.p, pdf->path.n);
    apress_buf_str(&pdf->cs, even_odd ? "W* n\n" : "W n\n");
    pdf->path.n = 0;
}

/* R7: a box-shadow (see apress_pdf.h): one fill of its colour under a soft mask, a luminosity group that paints in gray
 * the value beyond the fade (inset), the plateau, four strips (axial: 0 0 to 1 0 under cm, the edge out) and four
 * corners (radial: concentric about the corner's centre under cm), each a little over the next (opaque in the mask: no
 * seam where they meet); their shadings written once for every shadow of that profile */
APRESS_COLD void apress_pdf_shadow(apress_pdf *pdf, float x, float y, float w, float h, const float r4[4], float fade, const float *prof, int n,
                                   uint32_t rgba, const float *box) {
    static const double AX[4] = {0, 0, 1, 0};
    static const float Z[4] = {0, 0, 0, 0};
    apress_pdf_stop st[8];
    apress_buf b;
    float r[4], W = fade, e = 0.5f, bx[4];
    double ph = (double)pdf->ph, co[6];
    int i, k, sh, form, gs, mk;
    gstate keep;
    if (!drawing(pdf) || norm_box(&x, &y, &w, &h) || !(rgba & 255) || !prof || n < 2 || n > 8 || !(fade > 0.01f && fade < 1e5f)) return;
    for (i = 0; i < n; i++) st[i].offset = (float)i / (float)(n - 1), st[i].rgba = (uint32_t)(AP_PDF_MIN(1, AP_PDF_MAX(0, prof[i])) * 255 + 0.5f);
    apress_pdf_radii(w, h, r4 ? r4 : Z, r);
    if (box) bx[0] = box[0], bx[1] = box[1], bx[2] = box[2], bx[3] = box[3];
    else bx[0] = x - W - e, bx[1] = y - W - e, bx[2] = w + 2 * (W + e), bx[3] = h + 2 * (W + e);
    if (!(bx[2] > 0 && bx[3] > 0)) return;
    memset(&b, 0, sizeof b);
    if (st[n - 1].rgba && box) pf(&b, "%n g %n %n %n %n re f\n", (double)prof[n - 1], (double)bx[0], ph - bx[1] - bx[3], (double)bx[2], (double)bx[3]);
    pf(&b, "%n g %n %n %n %n re f\n", (double)prof[0], (double)x, ph - y - h, (double)w, (double)h);
    if ((sh = shade(pdf, 2, AX, st, n, 1, 1)) < 0) return;
    for (k = 0; k < 4; k++) { /* the strips: top, right, bottom, left */
        float sx = k == 1 ? x + w - e : k == 3 ? x - W - e : x + r[k == 0 ? 0 : 3] - e, sy = k == 0 ? y - W - e : k == 2 ? y + h - e : y + r[k == 1 ? 1 : 0] - e;
        float sw = k & 1 ? W + 2 * e : w - r[k == 0 ? 0 : 3] - r[k == 0 ? 1 : 2] + 2 * e, shh = k & 1 ? h - r[k == 1 ? 1 : 0] - r[k == 1 ? 2 : 3] + 2 * e : W + 2 * e;
        if (sw <= 0 || shh <= 0) continue;
        pf(&b, "q %n %n %n %n re W n ", (double)sx, ph - sy - shh, (double)sw, (double)shh);
        if (k & 1) pf(&b, "%n 0 0 1 %n 0 cm /Sh%d sh Q\n", (double)(k == 1 ? W : -W), (double)(k == 1 ? x + w : x), sh);
        else pf(&b, "0 %n 1 0 0 %n cm /Sh%d sh Q\n", (double)(k == 0 ? W : -W), k == 0 ? ph - y : ph - y - h, sh);
    }
    for (k = 0; k < 4; k++) { /* the corners: top left, top right, bottom right, bottom left */
        float R = r[k] + W, cx = k == 1 || k == 2 ? x + w - r[k] : x + r[k], cy = k >= 2 ? y + h - r[k] : y + r[k];
        float sx = k == 1 || k == 2 ? cx - e : cx - R - e, sy = k >= 2 ? cy - e : cy - R - e;
        apress_pdf_stop cs[9];
        float kk = r[k] / R;
        co[0] = co[1] = co[2] = co[3] = co[4] = 0, co[5] = 1; /* from the centre (no inner circle: every viewer fills it alike) */
        cs[0] = st[0], cs[0].offset = 0;
        for (i = 0; i < n; i++) cs[i + 1] = st[i], cs[i + 1].offset = kk + (1 - kk) * st[i].offset; /* the plateau's arc, then the profile */
        if ((sh = shade(pdf, 3, co, cs, n + 1, 1, 1)) < 0) return;
        pf(&b, "q %n %n %n %n re W n %n 0 0 %n %n %n cm /Sh%d sh Q\n", (double)sx, ph - sy - R - 2 * e, (double)(R + 2 * e), (double)(R + 2 * e),
           (double)R, (double)R, (double)cx, ph - cy, sh);
    }
    if (b.err || pdf->nmasks >= 1000000 || grow((void **)&pdf->masks, &pdf->mcap, pdf->nmasks + 1, sizeof(int)) || !(form = new_obj(pdf))) {
        apress_buf_free(&b);
        fail(pdf, "out of memory");
        return;
    }
    {
        char dict[200];
        snprintf(dict, sizeof dict, "/Type /XObject /Subtype /Form /BBox [%d %d %d %d] /Group << /S /Transparency /CS /DeviceGray >> /Resources 3 0 R",
                 (int)bx[0] - 1, (int)(ph - bx[1] - bx[3]) - 1, (int)(bx[0] + bx[2]) + 2, (int)(ph - bx[1]) + 2);
        put_stream(pdf, form, dict, b.p, b.n, 1);
    }
    apress_buf_free(&b);
    if (!(gs = new_obj(pdf))) return;
    obj(pdf, gs, NULL);
    pf(&pdf->out, "<< /Type /ExtGState /SMask << /Type /Mask /S /Luminosity /G %r >> >>\nendobj\n", form);
    pdf->masks[mk = pdf->nmasks++] = gs;
    keep = pdf->g;
    apress_buf_str(&pdf->cs, "q\n");
    set_alpha(pdf, (int)(rgba & 255), pdf->g.sa);
    pf(&pdf->cs, "/M%d gs\n", mk);
    set_color(pdf, rgba, 0);
    pf(&pdf->cs, "%n %n %n %n re f\nQ\n", (double)bx[0], ph - bx[1] - bx[3], (double)bx[2], (double)bx[3]);
    pdf->g = keep;
}

APRESS_COLD void apress_pdf_path_move(apress_pdf *pdf, float x, float y) {
    if (path_ok(pdf)) pf(&pdf->path, "%n %n m\n", (double)x, (double)Y(y));
}

APRESS_COLD void apress_pdf_path_line(apress_pdf *pdf, float x, float y) {
    if (path_ok(pdf)) pf(&pdf->path, "%n %n l\n", (double)x, (double)Y(y));
}

APRESS_COLD void apress_pdf_path_cubic(apress_pdf *pdf, float x1, float y1, float x2, float y2, float x, float y) {
    if (path_ok(pdf))
        pf(&pdf->path, "%n %n %n %n %n %n c\n", (double)x1, (double)Y(y1), (double)x2, (double)Y(y2), (double)x, (double)Y(y));
}

APRESS_COLD void apress_pdf_path_close(apress_pdf *pdf) {
    if (path_ok(pdf)) apress_buf_str(&pdf->path, "h\n");
}

APRESS_COLD void apress_pdf_path_paint(apress_pdf *pdf, uint32_t fill, uint32_t stroke, float sw, int even_odd) {
    const char *op;
    if (!path_ok(pdf)) return;
    pdf->path_open = 0;
    if (!pdf->path.n || !(op = paint_setup(pdf, fill, stroke, sw))) return;
    if (op[0] != 'f') set_dash(pdf, pdf->pd_on, pdf->pd_off);
    apress_buf_put(&pdf->cs, pdf->path.p, pdf->path.n);
    pf(&pdf->cs, "%s%s\n", op, even_odd && op[0] != 'S' ? "*" : "");
    pdf->path.n = 0;
}

/* ---------------------------------------------------------------- text */

/* a glyph's colour picture (CBDT, sbix) as an image: its id (-1: none), decoded once a glyph; *pw, *ph its size and
 * *ox, *oy its top left from the origin (points at size) */
APRESS_COLD static int glyph_picture(apress_pdf *pdf, pfont *f, unsigned g, float size, float *ox, float *oy, float *pw, float *ph) {
    int i, id = -1, w = 0, h = 0;
    uint8_t *rgba = NULL;
    float bx = 0, by = 0, ppem = 0;
    for (i = 0; i < f->npics; i++)
        if (f->pics[i * 6] == (int)g) break;
    if (i == f->npics) { /* (glyph, image, then w, h, bearing x, bearing y in 1/4096 em) */
        if (f->npics >= 4096 || grow((void **)&f->pics, &f->cpics, (f->npics + 1) * 6, sizeof(int))) return -1;
        if (!apress_ttf_color_bitmap(f->ttf, g, 128, &rgba, &w, &h, &bx, &by, &ppem) && ppem > 0) {
            id = apress_pdf_image_rgba(pdf, rgba, w, h, w * 4);
            free(rgba);
        }
        if (!(ppem > 0)) ppem = 1;
        f->pics[i * 6] = (int)g, f->pics[i * 6 + 1] = id;
        f->pics[i * 6 + 2] = (int)((float)w * 4096 / ppem), f->pics[i * 6 + 3] = (int)((float)h * 4096 / ppem);
        f->pics[i * 6 + 4] = (int)(bx * 4096 / ppem), f->pics[i * 6 + 5] = (int)(by * 4096 / ppem);
        f->npics++;
    }
    id = f->pics[i * 6 + 1];
    *pw = (float)f->pics[i * 6 + 2] * size / 4096, *ph = (float)f->pics[i * 6 + 3] * size / 4096;
    *ox = (float)f->pics[i * 6 + 4] * size / 4096, *oy = (float)f->pics[i * 6 + 5] * size / 4096;
    return id;
}

/* R6: a glyph's outline into b, its font units through m (no page flip: a form's space) */
typedef struct gpath {
    apress_buf *b;
    const float *m;
    double px, py;
} gpath;

APRESS_COLD static void gpath_cb(void *u, int op, float x, float y, float cx, float cy) {
    gpath *g = (gpath *)u;
    const float *m = g->m;
    double X = (double)m[0] * x + (double)m[2] * y + m[4], Yv = (double)m[1] * x + (double)m[3] * y + m[5];
    if (op == APRESS_OUT_CLOSE) {
        apress_buf_str(g->b, "h\n");
        return;
    }
    if (op == APRESS_OUT_MOVE) pf(g->b, "%n %n m\n", X, Yv);
    else if (op == APRESS_OUT_LINE) pf(g->b, "%n %n l\n", X, Yv);
    else { /* a quadratic as a cubic */
        double qx = (double)m[0] * cx + (double)m[2] * cy + m[4], qy = (double)m[1] * cx + (double)m[3] * cy + m[5];
        pf(g->b, "%n %n %n %n %n %n c\n", g->px + (qx - g->px) * 2 / 3, g->py + (qy - g->py) * 2 / 3, X + (qx - X) * 2 / 3, Yv + (qy - Yv) * 2 / 3, X, Yv);
    }
    g->px = X, g->py = Yv;
}

/* the outline of glyph gid through m into the content stream (APRESS_COLR_NOCLIP: the box) */
APRESS_COLD static void glyph_path(apress_pdf *pdf, const pfont *f, unsigned gid, const float *m, const float *box) {
    gpath g;
    if (gid == APRESS_COLR_NOCLIP) {
        pf(&pdf->cs, "%n %n %n %n re\n", (double)box[0], (double)box[1], (double)(box[2] - box[0]), (double)(box[3] - box[1]));
        return;
    }
    memset(&g, 0, sizeof g);
    g.b = &pdf->cs, g.m = m;
    apress_ttf_outline(f->ttf, gid, gpath_cb, &g);
}

/* R6: a COLR version 1 glyph drawn once as a form XObject in font units (a transparency group, so that the text's
 * alpha takes it whole): each fill its outline filled, or clipped round its gradient; fg: the text's colour. Its index
 * for /C, -1 when the glyph has no paint that holds together (its version 0 layers then) */
APRESS_COLD static int colr_form(apress_pdf *pdf, pfont *f, unsigned g, uint32_t fg) {
    apress_colr_fill *F;
    apress_buf keep_cs;
    gstate keep_g;
    float box[4];
    int i, k, n, has_box, slot, id;
    char dict[200];
    for (i = 0; i < f->nv1; i++)
        if (f->v1[i * 3] == (int)g && f->v1[i * 3 + 1] == (int)(fg >> 8)) return f->v1[i * 3 + 2];
    if (f->nv1 >= 65536 || grow((void **)&f->v1, &f->cv1, (f->nv1 + 1) * 3, sizeof(int))) return -1;
    slot = f->nv1++;
    f->v1[slot * 3] = (int)g, f->v1[slot * 3 + 1] = (int)(fg >> 8), f->v1[slot * 3 + 2] = -1;
    if (!(F = (apress_colr_fill *)malloc(sizeof *F * 256))) return -1;
    n = apress_ttf_colr_paint(f->ttf, g, F, 256, box, &has_box);
    if (n <= 0 || pdf->nforms >= 1000000 || grow((void **)&pdf->forms, &pdf->fmcap, pdf->nforms + 1, sizeof(int))) {
        free(F);
        return -1;
    }
    if (!has_box) { /* the box: the font's */
        const apress_ttf_info *in = apress_ttf_get_info(f->ttf);
        for (k = 0; k < 4; k++) box[k] = (float)in->bbox[k];
    }
    keep_cs = pdf->cs, keep_g = pdf->g;
    memset(&pdf->cs, 0, sizeof pdf->cs);
    pdf->g.fill = pdf->g.stroke = 1, pdf->g.fa = -1, pdf->g.sa = 255; /* a form starts knowing no colour */
    if (has_box) pf(&pdf->cs, "%n %n %n %n re W n\n", (double)box[0], (double)box[1], (double)(box[2] - box[0]), (double)(box[3] - box[1]));
    for (i = 0; i < n; i++) {
        const apress_colr_fill *c = &F[i];
        apress_pdf_stop st[APRESS_COLR_STOPS];
        for (k = 0; k < c->n; k++) st[k].offset = c->off[k], st[k].rgba = c->fg[k] ? (fg & 0xFFFFFF00u) | (c->rgba[k] & 255) : c->rgba[k];
        if (c->kind == 0 && !c->has2) { /* a colour: the outline filled */
            if (!(st[0].rgba & 255)) continue;
            set_alpha(pdf, (int)(st[0].rgba & 255), pdf->g.sa);
            set_color(pdf, st[0].rgba, 0);
            glyph_path(pdf, f, c->gid, c->m, box);
            apress_buf_str(&pdf->cs, "f\n");
        } else { /* the outline (and the second) as the clip, the paint in it */
            gstate kk = pdf->g;
            apress_buf_str(&pdf->cs, "q\n");
            glyph_path(pdf, f, c->gid, c->m, box);
            apress_buf_str(&pdf->cs, "W n\n");
            if (c->has2) {
                glyph_path(pdf, f, c->gid2, c->m2, box);
                apress_buf_str(&pdf->cs, "W n\n");
            }
            if (c->kind == 0) {
                set_alpha(pdf, (int)(st[0].rgba & 255), pdf->g.sa);
                set_color(pdf, st[0].rgba, 0);
                glyph_path(pdf, f, APRESS_COLR_NOCLIP, c->m, box);
                apress_buf_str(&pdf->cs, "f\n");
            } else
                shade_in_clip(pdf, c->kind == 1 ? 2 : 3, c->c, c->g, 0, st, c->n, 0);
            apress_buf_str(&pdf->cs, "Q\n");
            pdf->g = kk;
        }
    }
    free(F);
    id = new_obj(pdf);
    snprintf(dict, sizeof dict, "/Type /XObject /Subtype /Form /BBox [%d %d %d %d] /Group << /S /Transparency >> /Resources 3 0 R", (int)box[0] - 1,
             (int)box[1] - 1, (int)box[2] + 1, (int)box[3] + 1);
    if (id) put_stream(pdf, id, dict, pdf->cs.p, pdf->cs.n, !pdf->o.uncompressed);
    apress_buf_free(&pdf->cs);
    pdf->cs = keep_cs, pdf->g = keep_g;
    if (!id || bad(pdf)) return -1;
    pdf->forms[pdf->nforms] = id;
    return f->v1[slot * 3 + 2] = pdf->nforms++;
}

static float text_plain(apress_pdf *pdf, const apress_pdf_text_style *st, float x, float baseline, const char *utf8, size_t len, const float *extra);

/* text in a font with colour glyphs: plain runs as text, each colour glyph (layers or a picture) in a span of its own
 * whose /ActualText is the code point (and a U+FE0F after it) */
APRESS_COLD static float text_color(apress_pdf *pdf, pfont *f, const apress_pdf_text_style *st, float x, float baseline, const char *utf8,
                                    size_t len, const float *extra) {
    size_t i = 0, run = 0, at;
    uint32_t cp;
    int k = 0, kr = 0, upem = apress_ttf_get_info(f->ttf)->units_per_em;
    float x0 = x, scale = st->size / (float)upem;
    for (;;) {
        apress_colr_layer L[64];
        unsigned g = 0;
        int nl = 0, img = -1, q, form = -1;
        float ox = 0, oy = 0, pw = 0, ph = 0, e;
        at = i;
        if (apress_utf8_next(utf8, len, &i, &cp)) {
            if (!apress_is_invisible(cp) && (g = apress_ttf_glyph(f->ttf, cp)) != 0) {
                if (apress_ttf_colr_v1(f->ttf, g)) form = colr_form(pdf, f, g, st->rgba); /* R6: version 1 first */
                if (form < 0) nl = apress_ttf_colr_layers(f->ttf, g, L, 64);
                if (!nl && form < 0) img = glyph_picture(pdf, f, g, st->size, &ox, &oy, &pw, &ph);
            }
            if (!nl && img < 0 && form < 0) {
                k++;
                continue;
            }
        }
        if (at > run) { /* the plain run before */
            x += text_plain(pdf, st, x, baseline, utf8 + run, at - run, extra ? extra + kr : NULL);
            if (at < len) x += st->letter_spacing;
        }
        if (at >= len) break;
        e = (extra ? extra[k] : 0) + st->letter_spacing;
        k++;
        { /* the span: /ActualText of the code point, U+FE0F with it when it follows */
            size_t j = i;
            uint32_t nx = 0;
            apress_buf_str(&pdf->cs, "/Span << /ActualText ");
            text_string(&pdf->cs, utf8 + at, (apress_utf8_next(utf8, len, &j, &nx) && nx == 0xFE0F ? j : i) - at);
            apress_buf_str(&pdf->cs, " >> BDC\n");
        }
        if (nl) { /* the layers, bottom first, in their colours (0xFFFF: the text's); never the stroke of a synthetic bold */
            double c = 1.0 - pdf->tc, s = -pdf->ts;
            f->used = 1;
            pf(&pdf->cs, "BT\n/F%d %n Tf\n", st->font_id, (double)st->size);
            if (pdf->g.tr) pf(&pdf->cs, "%d Tr\n", pdf->g.tr = 0);
            for (q = 0; q < nl; q++) {
                uint32_t col = L[q].use_fg ? st->rgba : L[q].rgba;
                int id = apress_subset_use(f->sub, L[q].gid, 0), a = (int)((col & 255) * (st->rgba & 255) / 255);
                if (id < 0 || !a) continue;
                set_alpha(pdf, a, pdf->g.sa);
                set_color(pdf, col, 0);
                pf(&pdf->cs, "%n %n %n %n %n %n Tm\n[<", c, s, -s, c, (double)x, (double)Y(baseline));
                put_hex4(&pdf->cs, (unsigned)id);
                apress_buf_str(&pdf->cs, ">] TJ\n");
            }
            apress_buf_str(&pdf->cs, "ET\n");
        } else if (form >= 0) { /* the glyph's form in font units at the pen, turned with the text, at the text's alpha */
            double k2 = st->size / (double)upem, c = (1.0 - pdf->tc) * k2, s = -pdf->ts * k2;
            gstate kk = pdf->g;
            apress_buf_str(&pdf->cs, "q\n");
            set_alpha(pdf, (int)(st->rgba & 255), pdf->g.sa);
            pf(&pdf->cs, "%n %n %n %n %n %n cm\n/C%d Do\nQ\n", c, s, -s, c, (double)x, (double)Y(baseline), form);
            pdf->g = kk;
        } else
            apress_pdf_draw_image_ex(pdf, img, x + ox, baseline - oy, pw, ph, NULL, (float)(st->rgba & 255) / 255.0f);
        apress_buf_str(&pdf->cs, "EMC\n");
        x += (float)apress_ttf_advance(f->ttf, g) * scale + e;
        run = i, kr = k;
    }
    return x - x0;
}

APRESS_COLD float apress_pdf_text_ex(apress_pdf *pdf, const apress_pdf_text_style *st, float x, float baseline, const char *utf8,
                                     size_t len, const float *extra) {
    pfont *f;
    if (!drawing(pdf) || !st || !utf8 || !(f = get_font(pdf, st->font_id)) || !(st->size > 0 && st->size < 10000)) return 0;
    if ((st->rgba & 255) && apress_ttf_has_color(f->ttf)) return text_color(pdf, f, st, x, baseline, utf8, len, extra);
    return text_plain(pdf, st, x, baseline, utf8, len, extra);
}

APRESS_COLD static float text_plain(apress_pdf *pdf, const apress_pdf_text_style *st, float x, float baseline, const char *utf8, size_t len,
                                    const float *extra) {
    pfont *f = get_font(pdf, st->font_id);
    size_t i = 0;
    uint32_t cp;
    int k = 0, open = 0, n = 0, bold, upem, visible;
    float scale, adv = 0, pending = 0;
    /* nothing to draw (empty, or invisible code points only): no text object, the font unused */
    while (!n && apress_utf8_next(utf8, len, &i, &cp)) n = !apress_is_invisible(cp);
    if (!n) return 0;
    i = 0;
    n = 0;
    upem = apress_ttf_get_info(f->ttf)->units_per_em;
    scale = st->size / (float)upem;
    bold = (st->flags & APRESS_PDF_TEXT_BOLD) != 0;
    visible = (st->rgba & 255) != 0;
    if (visible) {
        set_alpha(pdf, (int)(st->rgba & 255), bold ? (int)(st->rgba & 255) : pdf->g.sa);
        set_color(pdf, st->rgba, 0);
        if (bold) set_stroke(pdf, st->rgba, st->size * 0.032f);
        pf(&pdf->cs, "BT\n/F%d %n Tf\n", st->font_id, (double)st->size);
        f->used = 1;
        if ((bold ? 2 : 0) != pdf->g.tr) {
            pdf->g.tr = bold ? 2 : 0;
            pf(&pdf->cs, "%d Tr\n", pdf->g.tr);
        }
        if (pdf->tc != 0 || pdf->ts != 0) {
            /* the text matrix: a rotation (y up: the angle seen clockwise turns the other way), then the slant */
            double c = 1.0 - pdf->tc, s = -pdf->ts, k = (st->flags & APRESS_PDF_TEXT_ITALIC) ? 0.2126 : 0;
            pf(&pdf->cs, "%n %n %n %n %n %n Tm\n[", c, s, k * c - s, k * s + c, (double)x, (double)Y(baseline));
        } else
            pf(&pdf->cs, "1 0 %s 1 %n %n Tm\n[", (st->flags & APRESS_PDF_TEXT_ITALIC) ? "0.2126" : "0", (double)x, (double)Y(baseline));
    }
    while (apress_utf8_next(utf8, len, &i, &cp)) {
        float e = (extra ? extra[k] : 0) + (cp == ' ' ? st->word_spacing : 0) + st->letter_spacing;
        k++;
        if (!apress_is_invisible(cp)) {
            unsigned g = apress_ttf_glyph(f->ttf, cp);
            int id = 0, a = g ? apress_ttf_advance(f->ttf, g) : apress_is_wide(cp) ? upem : upem / 2;
            if (visible) {
                id = g ? apress_subset_use(f->sub, g, cp) : apress_subset_missing(f->sub, cp, a);
                if (id < 0) {
                    fail(pdf, "a font uses more than 65535 glyphs");
                    return adv;
                }
                if (n > 0 && (pending > 0.0005f || pending < -0.0005f)) {
                    pf(&pdf->cs, "%s %n", open ? ">" : "", (double)(-pending * 1000.0f / st->size));
                    open = 0;
                }
                if (!open) apress_buf_byte(&pdf->cs, '<');
                put_hex4(&pdf->cs, (unsigned)id);
                open = 1;
            }
            pending = 0;
            adv += (float)a * scale;
            n++;
        }
        pending += e;
        adv += e;
    }
    if (st->letter_spacing != 0 && k > 0) adv -= st->letter_spacing; /* none after the last glyph */
    if (visible) pf(&pdf->cs, "%s] TJ\nET\n", open ? ">" : "");
    return adv;
}

APRESS_COLD void apress_pdf_text_rotate(apress_pdf *pdf, float c, float s) {
    if (!pdf || !(c >= -1.001f && c <= 1.001f && s >= -1.001f && s <= 1.001f)) return;
    pdf->tc = 1 - c;
    pdf->ts = s;
}

APRESS_COLD float apress_pdf_text(apress_pdf *pdf, int font_id, float x, float baseline, const char *utf8, size_t len, float size,
                                  uint32_t rgba) {
    apress_pdf_text_style st;
    memset(&st, 0, sizeof st);
    st.font_id = font_id;
    st.size = size;
    st.rgba = rgba;
    return apress_pdf_text_ex(pdf, &st, x, baseline, utf8, len, NULL);
}

/* ---------------------------------------------------------------- images */

APRESS_COLD static int image_obj(apress_pdf *pdf, int w, int h, const char *cs, const char *extra, const uint8_t *data, size_t n,
                                 int compress) {
    char dict[200];
    int id = new_obj(pdf);
    snprintf(dict, sizeof dict, "/Type /XObject /Subtype /Image /Width %d /Height %d /ColorSpace /%s /BitsPerComponent 8%s", w, h, cs, extra);
    put_stream(pdf, id, dict, data, n, compress);
    return id;
}

APRESS_COLD static int add_image(apress_pdf *pdf, int obj_id) {
    if (bad(pdf) || grow((void **)&pdf->images, &pdf->icap, pdf->nimages + 1, sizeof(int))) {
        fail(pdf, "out of memory");
        return -1;
    }
    pdf->images[pdf->nimages] = obj_id;
    return pdf->nimages++;
}

APRESS_COLD int apress_pdf_image_rgba(apress_pdf *pdf, const uint8_t *rgba, int w, int h, int stride) {
    uint8_t *rgb, *a;
    size_t px, i;
    int x, y, opaque = 1, id;
    char extra[40];
    if (!pdf || pdf->finished || bad(pdf) || !rgba || w <= 0 || h <= 0 || w > 30000 || h > 30000 || stride < w * 4) return -1;
    px = (size_t)w * (size_t)h;
    rgb = (uint8_t *)malloc(px * 4);
    if (!rgb) {
        fail(pdf, "out of memory");
        return -1;
    }
    a = rgb + px * 3;
    for (y = 0, i = 0; y < h; y++)
        for (x = 0; x < w; x++, i++) {
            const uint8_t *s = rgba + (size_t)y * (size_t)stride + (size_t)x * 4;
            rgb[i * 3] = s[0];
            rgb[i * 3 + 1] = s[1];
            rgb[i * 3 + 2] = s[2];
            a[i] = s[3];
            opaque &= s[3] == 255;
        }
    extra[0] = 0;
    if (!opaque) snprintf(extra, sizeof extra, " /SMask %d 0 R", image_obj(pdf, w, h, "DeviceGray", "", a, px, 1));
    id = image_obj(pdf, w, h, "DeviceRGB", extra, rgb, px * 3, 1);
    free(rgb);
    return add_image(pdf, id);
}

APRESS_COLD int apress_pdf_image_jpeg(apress_pdf *pdf, const uint8_t *jpeg, size_t size) {
    int w, h, comps, adobe;
    if (!pdf || pdf->finished || bad(pdf) || !jpeg) return -1;
    if (apress_jpeg_info(jpeg, size, &w, &h, &comps, &adobe)) {
        note(pdf->last, "not a JPEG image");
        return -1;
    }
    return add_image(pdf, image_obj(pdf, w, h, comps == 1 ? "DeviceGray" : comps == 3 ? "DeviceRGB" : "DeviceCMYK",
                                    comps == 4 && adobe ? " /Filter /DCTDecode /Decode [1 0 1 0 1 0 1 0]" : " /Filter /DCTDecode", jpeg,
                                    size, 0));
}

APRESS_COLD void apress_pdf_draw_image(apress_pdf *pdf, int img, float x, float y, float w, float h, float radius) {
    if (!drawing(pdf) || img < 0 || img >= pdf->nimages || norm_box(&x, &y, &w, &h) || w <= 0 || h <= 0) return;
    apress_buf_str(&pdf->cs, "q\n");
    if (radius > 0) {
        put_rect_path(&pdf->cs, pdf->ph, x, y, w, h, radius);
        apress_buf_str(&pdf->cs, "W n\n");
    }
    pf(&pdf->cs, "%n 0 0 %n %n %n cm\n/I%d Do\nQ\n", (double)w, (double)h, (double)x, (double)Y(y + h), img);
}

/* R6: an image at an opacity (0 - 1), clipped to corners of their own (NULL: square) */
APRESS_COLD void apress_pdf_draw_image_ex(apress_pdf *pdf, int img, float x, float y, float w, float h, const float r[4], float opacity) {
    float q[4];
    gstate keep;
    int a = opacity >= 1 ? 255 : opacity > 0 ? (int)(opacity * 255 + 0.5f) : 0;
    if (!drawing(pdf) || img < 0 || img >= pdf->nimages || norm_box(&x, &y, &w, &h) || w <= 0 || h <= 0 || !a) return;
    if (a == 255 && (!r || !apress_pdf_radii(w, h, r, q))) { /* opaque and square: as ever */
        apress_pdf_draw_image(pdf, img, x, y, w, h, 0);
        return;
    }
    keep = pdf->g;
    apress_buf_str(&pdf->cs, "q\n");
    if (r) {
        put_rect_path4(&pdf->cs, pdf->ph, x, y, w, h, r);
        apress_buf_str(&pdf->cs, "W n\n");
    }
    set_alpha(pdf, a, pdf->g.sa);
    pf(&pdf->cs, "%n 0 0 %n %n %n cm\n/I%d Do\nQ\n", (double)w, (double)h, (double)x, (double)Y(y + h), img);
    pdf->g = keep;
}

/* ---------------------------------------------------------------- outlines and links */

APRESS_COLD int apress_pdf_outline_add(apress_pdf *pdf, int parent, const char *title, int page, float y) {
    poutl *o;
    int id, k;
    if (!pdf || pdf->finished || bad(pdf) || !title) return -1;
    if (parent < -1 || parent >= pdf->noutl || page < 0 || page >= pdf->npages) return -1;
    if (pdf->noutl >= 1000000 || grow((void **)&pdf->outl, &pdf->ocap, pdf->noutl + 1, sizeof(poutl))) {
        fail(pdf, "out of memory");
        return -1;
    }
    id = pdf->noutl;
    o = &pdf->outl[id];
    o->parent = parent;
    o->first = o->last = o->next = o->prev = -1;
    o->page = page;
    o->y = y;
    if (!(o->title = dupstr(title))) {
        fail(pdf, "out of memory");
        return -1;
    }
    pdf->noutl++;
    /* the last sibling before it: the parent's last child so far */
    k = parent >= 0 ? pdf->outl[parent].last : pdf->otop;
    if (parent < 0) pdf->otop = id;
    if (k >= 0) {
        pdf->outl[k].next = id;
        o->prev = k;
    }
    if (parent >= 0) {
        if (pdf->outl[parent].first < 0) pdf->outl[parent].first = id;
        pdf->outl[parent].last = id;
    }
    return id;
}

APRESS_COLD static plink *new_link(apress_pdf *pdf, float x, float y, float w, float h) {
    plink *l;
    if (!drawing(pdf) || norm_box(&x, &y, &w, &h)) return NULL;
    if (pdf->nlinks >= 1000000 || grow((void **)&pdf->links, &pdf->lcap, pdf->nlinks + 1, sizeof(plink))) {
        fail(pdf, "out of memory");
        return NULL;
    }
    l = &pdf->links[pdf->nlinks++];
    l->page = pdf->npages - 1;
    l->r[0] = x;
    l->r[1] = Y(y + h);
    l->r[2] = x + w;
    l->r[3] = Y(y);
    l->target = -1;
    return l;
}

APRESS_COLD void apress_pdf_link_internal(apress_pdf *pdf, float x, float y, float w, float h, int target_page, float target_y) {
    plink *l = target_page >= 0 ? new_link(pdf, x, y, w, h) : NULL;
    if (!l) return;
    l->target = target_page;
    l->ty = target_y;
}

APRESS_COLD void apress_pdf_link_uri(apress_pdf *pdf, float x, float y, float w, float h, const char *uri) {
    plink *l = uri && uri[0] ? new_link(pdf, x, y, w, h) : NULL;
    if (l && !(l->uri = dupstr(uri))) {
        pdf->nlinks--;
        fail(pdf, "out of memory");
    }
}

/* ---------------------------------------------------------------- finishing */

APRESS_COLD static int write_font(apress_pdf *pdf, pfont *f) {
    const apress_ttf_info *in = apress_ttf_get_info(f->ttf);
    apress_buf prog, cmap;
    char tag[8], dict[40];
    uint32_t h;
    int i, n, ff, tu, fd, cf, t0;
    double s = 1000.0 / (double)in->units_per_em;
    memset(&prog, 0, sizeof prog);
    memset(&cmap, 0, sizeof cmap);
    if (apress_subset_build(f->sub, &prog) || apress_subset_tounicode(f->sub, &cmap)) fail(pdf, "out of memory");
    n = apress_subset_count(f->sub);
    h = apress_subset_hash(f->sub);
    for (i = 0; i < 6; i++) {
        tag[i] = (char)('A' + h % 26);
        h = h / 26 + (h % 7) * 104729u;
    }
    tag[6] = 0;
    ff = new_obj(pdf);
    tu = new_obj(pdf);
    fd = new_obj(pdf);
    cf = new_obj(pdf);
    t0 = new_obj(pdf);
    snprintf(dict, sizeof dict, "/Length1 %lu", (unsigned long)prog.n);
    f->st.subset_bytes = prog.n;
    f->st.embedded_bytes = put_stream(pdf, ff, dict, prog.p, prog.n, 1);
    f->st.glyphs = n;
    put_stream(pdf, tu, "", cmap.p, cmap.n, 1);
    apress_buf_free(&prog);
    apress_buf_free(&cmap);
    obj(pdf, fd, NULL);
    pf(&pdf->out,
       "<< /Type /FontDescriptor /FontName /%s+%s /Flags %d /FontBBox [%n %n %n %n] /ItalicAngle %n /Ascent %n /Descent %n "
       "/CapHeight %n /XHeight %n /StemV 80 /FontFile2 %r >>\nendobj\n",
       tag, in->psname, 4 | (in->fixed_pitch ? 1 : 0) | (in->italic_angle ? 64 : 0), in->bbox[0] * s, in->bbox[1] * s, in->bbox[2] * s,
       in->bbox[3] * s, (double)in->italic_angle / 65536.0, in->ascent * s, in->descent * s, in->cap_height * s, in->x_height * s, ff);
    obj(pdf, cf, NULL);
    pf(&pdf->out,
       "<< /Type /Font /Subtype /CIDFontType2 /BaseFont /%s+%s /CIDSystemInfo << /Registry (Adobe) /Ordering (Identity) "
       "/Supplement 0 >> /FontDescriptor %r /DW 1000 /W [0 [",
       tag, in->psname, fd);
    for (i = 0; i < n; i++) pf(&pdf->out, "%s%n", i ? (i % 16 ? " " : "\n") : "", apress_subset_advance(f->sub, i) * s);
    pf(&pdf->out, "]] /CIDToGIDMap /Identity >>\nendobj\n");
    obj(pdf, t0, NULL);
    pf(&pdf->out, "<< /Type /Font /Subtype /Type0 /BaseFont /%s+%s /Encoding /Identity-H /DescendantFonts [%r] /ToUnicode %r >>\nendobj\n",
       tag, in->psname, cf, tu);
    return t0;
}

APRESS_COLD static int count_outline(apress_pdf *pdf, int id, int depth) {
    poutl *o = &pdf->outl[id];
    int c, total = 0;
    if (depth > 64) return 0;
    for (c = o->first; c >= 0; c = pdf->outl[c].next) total += 1 + count_outline(pdf, c, depth + 1);
    return o->count = total;
}

APRESS_COLD int64_t apress_civil(int64_t t, int *mdhms) {
    int64_t days = t / 86400, rem = t % 86400, m, era, doe, yoe, doy, mp;
    if (rem < 0) {
        rem += 86400;
        days--;
    }
    days += 719468;
    era = (days >= 0 ? days : days - 146096) / 146097;
    doe = days - era * 146097;
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp = (5 * doy + 2) / 153;
    m = mp < 10 ? mp + 3 : mp - 9;
    mdhms[0] = (int)m, mdhms[1] = (int)(doy - (153 * mp + 2) / 5 + 1);
    mdhms[2] = (int)(rem / 3600), mdhms[3] = (int)(rem / 60 % 60), mdhms[4] = (int)(rem % 60);
    return yoe + era * 400 + (m <= 2);
}

/* the date of a Unix time as PDF wants it: D:YYYYMMDDHHmmSSZ */
APRESS_COLD static void pdf_date(char *out, int64_t t) {
    int v[5];
    int64_t y = apress_civil(t, v);
    y = y < 0 ? 0 : y > 9999 ? 9999 : y;
    snprintf(out, 32, "D:%04d%02d%02d%02d%02d%02dZ", (int)y, v[0], v[1], v[2], v[3], v[4]);
}

/* the object of the page tree's j-th kid of level lv: a page (level 0) or a node */
#define KID(lv, j) ((lv) ? node[at[lv] + (j)] : pdf->pages[j].obj)

APRESS_COLD int apress_pdf_finish(apress_pdf *pdf, uint8_t **out_data, size_t *out_size) {
    int i, *font_obj = NULL, *annot_obj = NULL, outlines = 0, *node = NULL, cnt[8], at[8], nl = 0, lv, total = 0;
    size_t xref_at, k;
    uint64_t h1 = 1469598103934665603ull, h2 = 1099511628211ull ^ 0x5bd1e995u;
    apress_buf *o;
    if (out_data) *out_data = NULL;
    if (out_size) *out_size = 0;
    if (!pdf || pdf->finished) return -1;
    if (pdf->page_open) apress_pdf_page_end(pdf);
    if (!pdf->npages && apress_pdf_page_begin(pdf, 595.28f, 841.89f) >= 0) apress_pdf_page_end(pdf);
    pdf->finished = 1;
    o = &pdf->out;
    font_obj = (int *)calloc((size_t)pdf->nfonts + 1, sizeof(int));
    annot_obj = (int *)calloc((size_t)pdf->nlinks + 1, sizeof(int));
    if (!font_obj || !annot_obj) fail(pdf, "out of memory");
    if (bad(pdf)) goto out;
    for (i = 0; i < pdf->nfonts; i++)
        if (pdf->fonts[i].used) font_obj[i] = write_font(pdf, &pdf->fonts[i]);
    /* the resources every page shares */
    obj(pdf, 3, "<< /ProcSet [/PDF /Text /ImageB /ImageC /ImageI]\n/Font <<");
    for (i = 0; i < pdf->nfonts; i++)
        if (font_obj[i]) pf(o, " /F%d %r", i, font_obj[i]);
    apress_buf_str(o, " >>\n/ExtGState <<");
    for (i = 0; i < pdf->ngs; i++)
        pf(o, "\n/G%d << /Type /ExtGState /ca %n /CA %n >>", i, (double)(pdf->gs[i] >> 8) / 255.0, (double)(pdf->gs[i] & 255) / 255.0);
    for (i = 0; i < pdf->nmasks; i++) pf(o, "\n/M%d %r", i, pdf->masks[i]);
    apress_buf_str(o, " >>\n/XObject <<");
    for (i = 0; i < pdf->nimages; i++) pf(o, " /I%d %r", i, pdf->images[i]);
    for (i = 0; i < pdf->nforms; i++) pf(o, " /C%d %r", i, pdf->forms[i]);
    apress_buf_str(o, " >>");
    if (pdf->nshades) {
        apress_buf_str(o, "\n/Shading <<");
        for (i = 0; i < pdf->nshades; i++) pf(o, "%s/Sh%d %r", i % 8 ? " " : "\n", i, pdf->shades[i]);
        apress_buf_str(o, " >>");
    }
    apress_buf_str(o, " >>\nendobj\n");
    /* link annotations */
    for (i = 0; i < pdf->nlinks; i++) {
        plink *l = &pdf->links[i];
        if (l->target >= pdf->npages || (l->target < 0 && !l->uri)) continue;
        obj(pdf, annot_obj[i] = new_obj(pdf), NULL);
        pf(o, "<< /Type /Annot /Subtype /Link /Rect [%n %n %n %n] /Border [0 0 0] ", (double)l->r[0], (double)l->r[1], (double)l->r[2],
           (double)l->r[3]);
        if (l->uri) pf(o, "/A << /S /URI /URI %l >> >>\nendobj\n", l->uri);
        else pf(o, "/Dest [%r /XYZ 0 %n null] >>\nendobj\n", pdf->pages[l->target].obj, (double)(pdf->pages[l->target].h - l->ty));
    }
    /* the page tree (ISO 32000-1 7.7.3): up to 64 pages flat under the root 2 0 R; more in a balanced tree, nodes of
     * up to 64 kids and every page at the same depth (1 000 000 pages: three levels), so that a viewer opening any
     * page reads a few nodes, never a /Kids array of a million */
    cnt[0] = pdf->npages;
    at[0] = 0;
    while (cnt[nl] > 64 && nl < 6) {
        cnt[nl + 1] = (cnt[nl] + 63) / 64;
        nl++;
        at[nl] = total;
        total += cnt[nl];
    }
    if (total && !(node = (int *)calloc((size_t)total, sizeof(int)))) fail(pdf, "out of memory");
    for (i = 0; i < total && !bad(pdf); i++) node[i] = new_obj(pdf);
    if (bad(pdf)) goto out;
    /* pages; links are made page after page, so a cursor finds each page's */
    for (i = 0, k = 0; i < pdf->npages; i++) {
        ppage *p = &pdf->pages[i];
        int any = 0;
        obj(pdf, p->obj, NULL);
        pf(o, "<< /Type /Page /Parent %r /MediaBox [0 0 %n %n] /Resources 3 0 R /Contents %r", nl ? node[at[1] + i / 64] : 2, (double)p->w,
           (double)p->h, p->contents);
        for (; k < (size_t)pdf->nlinks && pdf->links[k].page <= i; k++)
            if (annot_obj[k] && pdf->links[k].page == i) {
                pf(o, "%s%r", any ? " " : " /Annots [", annot_obj[k]);
                any = 1;
            }
        pf(o, "%s >>\nendobj\n", any ? "]" : "");
    }
    for (lv = 1; lv <= nl; lv++) /* the nodes: the j-th of level lv holds the kids j*64 ... of the level below */
        for (i = 0; i < cnt[lv]; i++) {
            long long span = 1, first, n;
            int j, end = i * 64 + 64 < cnt[lv - 1] ? i * 64 + 64 : cnt[lv - 1];
            for (j = 0; j < lv; j++) span *= 64;
            first = span * i;
            n = pdf->npages - first < span ? pdf->npages - first : span;
            obj(pdf, node[at[lv] + i], NULL);
            pf(o, "<< /Type /Pages /Parent %r /Count %d /Kids [", lv == nl ? 2 : node[at[lv + 1] + i / 64], (int)n);
            for (j = i * 64; j < end; j++) pf(o, "%s%r", j > i * 64 ? (j % 10 ? " " : "\n") : "", KID(lv - 1, j));
            apress_buf_str(o, "] >>\nendobj\n");
        }
    obj(pdf, 2, NULL);
    pf(o, "<< /Type /Pages /Count %d /Kids [", pdf->npages);
    for (i = 0; i < cnt[nl]; i++) pf(o, "%s%r", i ? (i % 10 ? " " : "\n") : "", KID(nl, i));
    apress_buf_str(o, "] >>\nendobj\n");
    /* outlines */
    if (pdf->noutl) {
        int first = -1, last = -1, total = 0;
        outlines = new_obj(pdf);
        for (i = 0; i < pdf->noutl; i++) pdf->outl[i].obj = new_obj(pdf);
        for (i = 0; i < pdf->noutl; i++)
            if (pdf->outl[i].parent == -1) {
                if (first < 0) first = i;
                last = i;
                total += 1 + count_outline(pdf, i, 0);
            }
        obj(pdf, outlines, NULL);
        pf(o, "<< /Type /Outlines /First %r /Last %r /Count %d >>\nendobj\n", pdf->outl[first].obj, pdf->outl[last].obj, total);
        for (i = 0; i < pdf->noutl; i++) {
            poutl *t = &pdf->outl[i];
            obj(pdf, t->obj, NULL);
            pf(o, "<< /Title %t /Parent %r", t->title, t->parent >= 0 ? pdf->outl[t->parent].obj : outlines);
            if (t->prev >= 0) pf(o, " /Prev %r", pdf->outl[t->prev].obj);
            if (t->next >= 0) pf(o, " /Next %r", pdf->outl[t->next].obj);
            if (t->first >= 0) pf(o, " /First %r /Last %r /Count %d", pdf->outl[t->first].obj, pdf->outl[t->last].obj, t->count);
            pf(o, " /Dest [%r /XYZ 0 %n null] >>\nendobj\n", pdf->pages[t->page].obj, (double)(pdf->pages[t->page].h - t->y));
        }
    }
    /* document information */
    obj(pdf, 4, "<<");
    {
        const char *key = "Title\0Author\0Subject\0Keywords\0Creator", *vals[5];
        vals[0] = pdf->title, vals[1] = pdf->author, vals[2] = pdf->subject, vals[3] = pdf->keywords, vals[4] = pdf->creator;
        for (i = 0; i < 5; i++, key += strlen(key) + 1)
            if (vals[i] && vals[i][0]) pf(o, " /%s %t", key, vals[i]);
    }
    apress_buf_str(o, " /Producer (acuens/press PDF " APRESS_PDF_VERSION ")");
    if (pdf->o.timestamp || !pdf->o.deterministic) {
        char date[32];
        pdf_date(date, pdf->o.timestamp ? pdf->o.timestamp : (int64_t)time(NULL));
        pf(o, " /CreationDate (%s) /ModDate (%s)", date, date);
    }
    apress_buf_str(o, " >>\nendobj\n");
    obj(pdf, 1, "<< /Type /Catalog /Pages 2 0 R");
    if (outlines) pf(o, " /Outlines %r /PageMode /UseOutlines", outlines);
    if (pdf->lang && pdf->lang[0]) pf(o, " /Lang %l", pdf->lang);
    apress_buf_str(o, " /ViewerPreferences << /DisplayDocTitle true >> >>\nendobj\n");
    if (bad(pdf)) goto out;
    /* the cross-reference table: every object written, its offset exact */
    for (i = 1; i <= pdf->nobj; i++)
        if (!pdf->xref[i]) {
            fail(pdf, "an object was not written");
            goto out;
        }
    xref_at = o->n;
    pf(o, "xref\n0 %d\n0000000000 65535 f \n", pdf->nobj + 1);
    for (i = 1; i <= pdf->nobj; i++) { /* ten digits, 64-bit: "%010llu" without the C library's printf */
        char e[20];
        uint64_t v = pdf->xref[i];
        int q;
        for (q = 9; q >= 0; q--, v /= 10) e[q] = (char)('0' + (int)(v % 10));
        memcpy(e + 10, " 00000 n \n", 10);
        apress_buf_put(o, e, 20);
    }
    for (k = 0; k < o->n && !o->err; k++) {
        h1 = (h1 ^ o->p[k]) * 1099511628211ull;
        h2 = (h2 ^ o->p[k]) * 1099511628211ull + 0x9E3779B97F4A7C15ull;
    }
    if (!pdf->o.deterministic) {
        h1 ^= (uint64_t)time(NULL) * 0x9E3779B97F4A7C15ull;
        h2 ^= (uint64_t)clock() * 0xBF58476D1CE4E5B9ull;
    }
    {
        char id[40];
        snprintf(id, sizeof id, "<%08lX%08lX%08lX%08lX>", (unsigned long)(h1 >> 32), (unsigned long)(h1 & 0xFFFFFFFFu),
                 (unsigned long)(h2 >> 32), (unsigned long)(h2 & 0xFFFFFFFFu));
        pf(o, "trailer\n<< /Size %d /Root 1 0 R /Info 4 0 R /ID [%s%s] >>\nstartxref\n%u", pdf->nobj + 1, id, id, (unsigned long long)xref_at);
        apress_buf_str(o, "\n%%EOF\n"); /* the end-of-file marker as it is: pf() reads "%%" as one "%" (ISO 32000-1 7.5.5) */
    }
    if (bad(pdf)) goto out;
    if (out_data && out_size) {
        *out_data = o->p;
        *out_size = o->n;
        o->p = NULL;
        o->n = o->cap = 0;
    }
out:
    free(font_obj);
    free(annot_obj);
    free(node);
    return pdf->err[0] ? -1 : 0;
}
#undef KID

APRESS_COLD int apress_pdf_write_file(apress_pdf *pdf, const char *path) {
    uint8_t *data = NULL;
    size_t n = 0;
    FILE *fp;
    int rc;
    if (!pdf || !path || apress_pdf_finish(pdf, &data, &n)) return -1;
    fp = pdf_fopen(path, "wb");
    rc = fp && fwrite(data, 1, n, fp) == n ? 0 : -1;
    if (fp && fclose(fp)) rc = -1;
    free(data);
    if (rc) fail(pdf, "cannot write the output file");
    return rc;
}

#undef Y
