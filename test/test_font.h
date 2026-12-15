/*
 * test_font.h - a small TrueType font made in memory for the tests, so that they run the same
 * on a machine without any font: ASCII, a few CJK ideographs and punctuation, glyphs of
 * straight lines and quadratic curves, holes, and one composite glyph (U+4E2D) made of two
 * others, scaled and moved. Units per em 1000; Latin advance 600 (space 300), CJK 1000.
 *
 * tf_build_ex(size, flags) adds (R5): TF_ALIAS, code points drawn by a glyph another one has
 * (U+2011 U+2012 U+2013 as '-', U+223C as '~', U+00B7 U+2219 as '.'); TF_COLR, five glyphs more,
 * U+1F9ED (compass) and U+2B50 (star) in colour (COLR version 0 layers, a CPAL palette of three,
 * one layer in the text's colour) and U+1F600 without colour; TF_SBIX, the same five glyphs as
 * PNG pictures (sbix) and no outlines at all (no glyf, no loca); TF_CBDT, the same as pictures in
 * CBLC / CBDT (a strike of 20 ppem: index format 1 with image format 17 for three glyphs, index
 * format 3 with image format 18 for two), no outlines either. These use a format 12 cmap. R6: TF_COLR1 (with TF_COLR) makes the
 * COLR table version 1 (tf_colr1: every kind of paint of the colour glyphs); TF_DEEP a descent of 0.244 em in hhea. R7:
 * TF_LATIN maps no CJK code point (a Latin face for a font-family of two scripts).
 *
 * Only <stddef.h>, <stdint.h>, <stdlib.h> and <string.h>.
 */
#ifndef APRESS_TEST_FONT_H
#define APRESS_TEST_FONT_H

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct tf_buf {
    uint8_t *p;
    size_t n, cap;
} tf_buf;

static void tf_put(tf_buf *b, const void *d, size_t n) {
    if (b->n + n > b->cap) {
        size_t c = b->cap ? b->cap * 2 : 1024;
        uint8_t *q;
        while (c < b->n + n) c *= 2;
        q = (uint8_t *)realloc(b->p, c);
        if (!q) abort();
        b->p = q;
        b->cap = c;
    }
    memcpy(b->p + b->n, d, n);
    b->n += n;
}
static void tf_16(tf_buf *b, int v) {
    uint8_t t[2];
    t[0] = (uint8_t)((unsigned)v >> 8);
    t[1] = (uint8_t)v;
    tf_put(b, t, 2);
}
static void tf_32(tf_buf *b, uint32_t v) {
    uint8_t t[4];
    t[0] = (uint8_t)(v >> 24);
    t[1] = (uint8_t)(v >> 16);
    t[2] = (uint8_t)(v >> 8);
    t[3] = (uint8_t)v;
    tf_put(b, t, 4);
}
static void tf_pad(tf_buf *b) {
    while (b->n & 3) tf_put(b, "", 1);
}
static uint32_t tf_sum(const uint8_t *p, size_t n) {
    uint32_t s = 0;
    size_t i;
    for (i = 0; i < n; i += 4) {
        uint32_t w = 0;
        int k;
        for (k = 0; k < 4; k++) w = (w << 8) | (i + (size_t)k < n ? p[i + (size_t)k] : 0);
        s += w;
    }
    return s;
}

/* the code points of the font, in glyph order from glyph 1 */
static const uint32_t TF_CJK[] = {0x4E2D, 0x6587, 0x5B57, 0x4F53, 0x6D4B, 0x8BD5, 0x6392, 0x7248, 0x51FA, 0x77E2,
                                  0x91CF, 0x4F60, 0x597D, 0x4E16, 0x754C, 0x96F6, 0x8026, 0x5408, 0x9875, 0x7801,
                                  0x76EE, 0x5F55, 0x7AE0, 0x8282, 0x3002, 0xFF0C, 0x201C, 0x201D, 0x4E00, 0x4E8C};
#define TF_NCJK ((int)(sizeof TF_CJK / sizeof TF_CJK[0]))
#define TF_NASCII 95 /* U+0020 .. U+007E */

static uint32_t tf_cp(int gid) { return gid <= TF_NASCII ? (uint32_t)(0x1F + gid) : TF_CJK[gid - TF_NASCII - 1]; }

/* a simple glyph: contours of points (x, y, on) */
static void tf_simple(tf_buf *g, const int *pts, const int *ends, int nc) {
    int npts = ends[nc - 1] + 1, i, xmin = 32767, ymin = 32767, xmax = -32768, ymax = -32768, px = 0, py = 0;
    for (i = 0; i < npts; i++) {
        int x = pts[i * 3], y = pts[i * 3 + 1];
        if (x < xmin) xmin = x;
        if (y < ymin) ymin = y;
        if (x > xmax) xmax = x;
        if (y > ymax) ymax = y;
    }
    tf_16(g, nc);
    tf_16(g, xmin);
    tf_16(g, ymin);
    tf_16(g, xmax);
    tf_16(g, ymax);
    for (i = 0; i < nc; i++) tf_16(g, ends[i]);
    tf_16(g, 0);
    for (i = 0; i < npts; i++) {
        uint8_t f = (uint8_t)(pts[i * 3 + 2] ? 1 : 0);
        tf_put(g, &f, 1);
    }
    for (i = 0; i < npts; i++) {
        tf_16(g, pts[i * 3] - px);
        px = pts[i * 3];
    }
    for (i = 0; i < npts; i++) {
        tf_16(g, pts[i * 3 + 1] - py);
        py = pts[i * 3 + 1];
    }
    tf_pad(g);
}

/* glyph gid of the font: a frame with a hole, a curved diamond or a bar, sized by gid */
static void tf_glyph(tf_buf *g, int gid, int adv) {
    int w = adv - 120, h = 500 + (gid * 37) % 220, k = gid % 3;
    if (gid > 0 && tf_cp(gid) == ' ') return;
    if (k == 0 || gid == 0) {
        int pts[24], ends[2] = {3, 7};
        int t = 70, x0 = 60, x1 = 60 + w;
        int a[24] = {x0, 0, 1, x0, h, 1, x1, h, 1, x1, 0, 1, x0 + t, t, 1, x1 - t, t, 1, x1 - t, h - t, 1, x0 + t, h - t, 1};
        memcpy(pts, a, sizeof a);
        tf_simple(g, pts, ends, 2);
    } else if (k == 1) {
        int cx = adv / 2, pts[24], ends[1] = {7};
        int a[24] = {cx, 0, 1, cx + w / 2, 0, 0, cx + w / 2, h / 2, 1, cx + w / 2, h, 0,
                     cx, h, 1, cx - w / 2, h, 0, cx - w / 2, h / 2, 1, cx - w / 2, 0, 0};
        memcpy(pts, a, sizeof a);
        tf_simple(g, pts, ends, 1);
    } else {
        int pts[12], ends[1] = {3};
        int a[12] = {80, 0, 1, 80, h, 1, adv - 80, h - 60, 1, adv - 80, 0, 1};
        memcpy(pts, a, sizeof a);
        tf_simple(g, pts, ends, 1);
    }
}

enum { TF_ALIAS = 1, TF_COLR = 2, TF_SBIX = 4, TF_CBDT = 8, TF_COLR1 = 16, TF_DEEP = 32, TF_LATIN = 64 };
#define TF_EMOJI 0x1F9ED /* the compass, in colour */
#define TF_STAR 0x2B50   /* the star, in colour */
#define TF_SMILE 0x1F600 /* no layers (TF_COLR); a picture (TF_SBIX) */

static uint32_t tf_crc(uint32_t c, const uint8_t *p, size_t n) {
    size_t i;
    int k;
    c = ~c;
    for (i = 0; i < n; i++)
        for (c ^= p[i], k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
    return ~c;
}

static void tf_chunk(tf_buf *o, const char *type, const uint8_t *d, size_t n) {
    size_t at;
    tf_32(o, (uint32_t)n);
    at = o->n;
    tf_put(o, type, 4);
    if (n) tf_put(o, d, n);
    tf_32(o, tf_crc(0, o->p + at, n + 4));
}

/* a w x h RGBA PNG (stored zlib, no compression): a disc of colour c on a clear ground, a yellow middle */
static void tf_png(tf_buf *o, int w, int h, uint32_t c) {
    tf_buf raw, z, ih;
    uint32_t a = 1, b = 0;
    size_t i;
    int x, y;
    memset(&raw, 0, sizeof raw);
    memset(&z, 0, sizeof z);
    memset(&ih, 0, sizeof ih);
    for (y = 0; y < h; y++) {
        tf_put(&raw, "", 1);
        for (x = 0; x < w; x++) {
            int dx = 2 * x + 1 - w, dy = 2 * y + 1 - h, r2 = dx * dx + dy * dy;
            uint32_t px = r2 <= w * w / 9 ? 0xFDD835FFu : r2 <= w * w - w ? c : 0;
            tf_32(&raw, px);
        }
    }
    for (i = 0; i < raw.n; i++) {
        a = (a + raw.p[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    tf_put(&z, "\x78\x01\x01", 3);
    {
        uint8_t ln[4];
        ln[0] = (uint8_t)raw.n, ln[1] = (uint8_t)(raw.n >> 8), ln[2] = (uint8_t)~raw.n, ln[3] = (uint8_t)(~raw.n >> 8);
        tf_put(&z, ln, 4);
    }
    tf_put(&z, raw.p, raw.n);
    tf_32(&z, (b << 16) | a);
    tf_put(o, "\x89PNG\r\n\x1a\n", 8);
    tf_32(&ih, (uint32_t)w);
    tf_32(&ih, (uint32_t)h);
    tf_put(&ih, "\x08\x06\x00\x00\x00", 5);
    tf_chunk(o, "IHDR", ih.p, ih.n);
    tf_chunk(o, "IDAT", z.p, z.n);
    tf_chunk(o, "IEND", NULL, 0);
    free(raw.p);
    free(z.p);
    free(ih.p);
}

static void tf_24(tf_buf *b, uint32_t v) {
    uint8_t t[3];
    t[0] = (uint8_t)(v >> 16), t[1] = (uint8_t)(v >> 8), t[2] = (uint8_t)v;
    tf_put(b, t, 3);
}
static void tf_set24(tf_buf *b, size_t at, size_t v) {
    b->p[at] = (uint8_t)(v >> 16), b->p[at + 1] = (uint8_t)(v >> 8), b->p[at + 2] = (uint8_t)v;
}
static void tf_set32(tf_buf *b, size_t at, size_t v) {
    b->p[at] = (uint8_t)(v >> 24), b->p[at + 1] = (uint8_t)(v >> 16), b->p[at + 2] = (uint8_t)(v >> 8), b->p[at + 3] = (uint8_t)v;
}
static void tf_f2(tf_buf *b, double v) { tf_16(b, (int)(v * 16384) & 0xFFFF); }
/* a ColorLine: n stops (offset, palette index, alpha) */
static void tf_line(tf_buf *b, int n, const double *st) {
    int i;
    tf_put(b, "", 1); /* extend: pad */
    tf_16(b, n);
    for (i = 0; i < n; i++) tf_f2(b, st[i * 3]), tf_16(b, (int)st[i * 3 + 1]), tf_f2(b, st[i * 3 + 2]);
}

/* R6 (TF_COLR1): COLR version 1 after the version 0 records. The compass (ng): PaintColrLayers of three layers, bottom
 * first: a PaintComposite (SRC_OVER) of a PaintScale (0.5, 0.75) of the diamond (ng + 1) in red at half over the bar
 * (ng + 2) in blue; a PaintTransform (0.8, moved 100 -150) of the bar round a PaintLinearGradient (red, the text's colour,
 * blue; its third point askew, so that p1 is brought square to p0 p2); the
 * diamond round a PaintRadialGradient (yellow at half to blue: a soft mask's alphas) on top; a ClipBox. The star (ng + 3):
 * PaintColrGlyph of the compass. The smile (ng + 4): PaintColrGlyph of itself, a cycle refused (no colour then). */
static void tf_colr1(tf_buf *t, int ng) {
    static const int REC[14] = {0, 0, 2, 3, 2, 2, 1, 0, 2, 0xFFFF, 1, 1, 2, 2};
    static const double CL0[6] = {0, 2, 1, 1, 1, 1}, CL1[9] = {0, 0, 1, 0.5, 0xFFFF, 1, 1, 1, 1};
    size_t bgl, ll, cl, p0, l0, r0, l1, t1, g1, lg1, l2, s2, g2, sol2, b2, sol3, c0, c1, star, smile, clb;
    int i;
    tf_16(t, 1);
    tf_16(t, 2);
    tf_32(t, 34);
    tf_32(t, 46);
    tf_16(t, 4);
    tf_32(t, 0), tf_32(t, 0), tf_32(t, 0), tf_32(t, 0), tf_32(t, 0); /* the lists' offsets: set below */
    for (i = 0; i < 14; i++) tf_16(t, i % 3 == 0 && i < 6 ? ng + REC[i] : i >= 6 && i % 2 == 0 ? ng + REC[i] : REC[i]);
    bgl = t->n; /* BaseGlyphList: the compass, the star, the smile */
    tf_32(t, 3);
    for (i = 0; i < 3; i++) tf_16(t, ng + (i == 0 ? 0 : i == 1 ? 3 : 4)), tf_32(t, 0);
    ll = t->n; /* LayerList */
    tf_32(t, 3);
    tf_32(t, 0), tf_32(t, 0), tf_32(t, 0);
    cl = t->n; /* ClipList: the compass's box */
    tf_put(t, "\1", 1);
    tf_32(t, 1);
    tf_16(t, ng), tf_16(t, ng), tf_24(t, 0);
    clb = t->n;
    tf_put(t, "\1", 1);
    tf_16(t, 0), tf_16(t, -100), tf_16(t, 1000), tf_16(t, 900);
    tf_set24(t, cl + 9, clb - cl);
    p0 = t->n; /* the compass: three layers from the first */
    tf_put(t, "\1\3", 2);
    tf_32(t, 0);
    l0 = t->n; /* PaintGlyph(diamond) -> PaintRadialGradient */
    tf_put(t, "\x0A", 1), tf_24(t, 0), tf_16(t, ng + 1);
    r0 = t->n;
    tf_put(t, "\x06", 1), tf_24(t, 0), tf_16(t, 500), tf_16(t, 324), tf_16(t, 0), tf_16(t, 500), tf_16(t, 324), tf_16(t, 420);
    c0 = t->n;
    tf_line(t, 2, CL0);
    tf_set24(t, l0 + 1, r0 - l0), tf_set24(t, r0 + 1, c0 - r0);
    l1 = t->n; /* PaintTransform -> PaintGlyph(bar) -> PaintLinearGradient */
    tf_put(t, "\x0C", 1), tf_24(t, 0), tf_24(t, 0);
    t1 = t->n;
    tf_32(t, 0xCCCCu), tf_32(t, 0), tf_32(t, 0), tf_32(t, 0xCCCCu), tf_32(t, 100u << 16), tf_32(t, 0xFF6A0000u); /* dy -150: below the diamond */
    g1 = t->n;
    tf_put(t, "\x0A", 1), tf_24(t, 0), tf_16(t, ng + 2);
    lg1 = t->n;
    tf_put(t, "\x04", 1), tf_24(t, 0), tf_16(t, 0), tf_16(t, 0), tf_16(t, 1000), tf_16(t, 0), tf_16(t, 200), tf_16(t, 1000); /* p2 askew */
    c1 = t->n;
    tf_line(t, 3, CL1);
    tf_set24(t, l1 + 1, g1 - l1), tf_set24(t, l1 + 4, t1 - l1), tf_set24(t, g1 + 1, lg1 - g1), tf_set24(t, lg1 + 1, c1 - lg1);
    l2 = t->n; /* PaintComposite(SRC_OVER): PaintScale -> diamond in red at half, over the bar in blue */
    tf_put(t, "\x20", 1), tf_24(t, 0), tf_put(t, "\3", 1), tf_24(t, 0);
    s2 = t->n;
    tf_put(t, "\x10", 1), tf_24(t, 0), tf_f2(t, 0.5), tf_f2(t, 0.75);
    g2 = t->n;
    tf_put(t, "\x0A", 1), tf_24(t, 0), tf_16(t, ng + 1);
    sol2 = t->n;
    tf_put(t, "\x02", 1), tf_16(t, 0), tf_f2(t, 0.5);
    b2 = t->n;
    tf_put(t, "\x0A", 1), tf_24(t, 0), tf_16(t, ng + 2);
    sol3 = t->n;
    tf_put(t, "\x02", 1), tf_16(t, 1), tf_f2(t, 1);
    tf_set24(t, l2 + 1, s2 - l2), tf_set24(t, l2 + 5, b2 - l2), tf_set24(t, s2 + 1, g2 - s2), tf_set24(t, g2 + 1, sol2 - g2), tf_set24(t, b2 + 1, sol3 - b2);
    star = t->n; /* PaintColrGlyph(compass) */
    tf_put(t, "\x0B", 1), tf_16(t, ng);
    smile = t->n; /* PaintColrGlyph(itself): a cycle */
    tf_put(t, "\x0B", 1), tf_16(t, ng + 4);
    tf_set32(t, 14, bgl), tf_set32(t, 18, ll), tf_set32(t, 22, cl);
    tf_set32(t, bgl + 6, p0 - bgl), tf_set32(t, bgl + 12, star - bgl), tf_set32(t, bgl + 18, smile - bgl);
    tf_set32(t, ll + 4, l2 - ll), tf_set32(t, ll + 8, l1 - ll), tf_set32(t, ll + 12, l0 - ll); /* bottom first: the radial on top */
}

/* the font file; *size its bytes; free() it */
static uint8_t *tf_build_ex(size_t *size, int flags) {
    int ng = 1 + TF_NASCII + TF_NCJK, i, nt = 0, comp = 1 + TF_NASCII; /* U+4E2D is the composite */
    int extra = (flags & (TF_COLR | TF_SBIX | TF_CBDT)) ? 5 : 0, total = ng + extra, outlines = !(flags & (TF_SBIX | TF_CBDT));
    tf_buf glyf, loca, hmtx, cmap, t[15], out;
    const char *tags[15];
    size_t off, head_at = 0;
    memset(&glyf, 0, sizeof glyf);
    memset(&loca, 0, sizeof loca);
    memset(&hmtx, 0, sizeof hmtx);
    memset(&cmap, 0, sizeof cmap);
    memset(t, 0, sizeof t);
    memset(&out, 0, sizeof out);
    for (i = 0; i < total; i++) {
        uint32_t cp = i && i < ng ? tf_cp(i) : 0;
        int adv = i >= ng ? 1000 : i == 0 ? 600 : cp == ' ' ? 300 : cp >= 0x2000 && cp != 0x201C && cp != 0x201D ? 1000 : 600;
        tf_32(&loca, (uint32_t)glyf.n);
        if (i >= ng) /* the colour glyphs: frames (bases), a diamond and a bar (layers) */
            tf_glyph(&glyf, i - ng == 1 ? 4 : i - ng == 2 ? 2 : 0, adv);
        else if (i == comp) {
            /* two components: glyph 34 ('A') at the left, glyph 66 ('a') scaled by 0.5 at the right */
            tf_16(&glyf, -1);
            tf_16(&glyf, 0);
            tf_16(&glyf, 0);
            tf_16(&glyf, 1000);
            tf_16(&glyf, 800);
            tf_16(&glyf, 0x0001 | 0x0002 | 0x0020); /* words, xy values, more */
            tf_16(&glyf, 34);
            tf_16(&glyf, 0);
            tf_16(&glyf, 0);
            tf_16(&glyf, 0x0001 | 0x0002 | 0x0008); /* words, xy values, a scale */
            tf_16(&glyf, 66);
            tf_16(&glyf, 500);
            tf_16(&glyf, 100);
            tf_16(&glyf, 0x2000); /* 0.5 in F2Dot14 */
            tf_pad(&glyf);
        } else
            tf_glyph(&glyf, i, adv);
        tf_16(&hmtx, adv);
        tf_16(&hmtx, 60);
    }
    tf_32(&loca, (uint32_t)glyf.n);
    if (flags) { /* cmap: format 12, a group per code point */
        static const uint32_t AL[12] = {0xB7, '.', 0x2011, '-', 0x2012, '-', 0x2013, '-', 0x2219, '.', 0x223C, '~'};
        uint32_t cps[1 + TF_NASCII + TF_NCJK + 12], gids[1 + TF_NASCII + TF_NCJK + 12], c;
        int n = 0, j, g;
        for (i = 1; i < ng; i++)
            if (!(flags & TF_LATIN) || i <= TF_NASCII) cps[n] = tf_cp(i), gids[n++] = (uint32_t)i;
        for (i = 0; (flags & TF_ALIAS) && i < 12; i += 2) cps[n] = AL[i], gids[n++] = AL[i + 1] - 0x1F;
        if (extra) {
            cps[n] = TF_EMOJI, gids[n++] = (uint32_t)ng;
            cps[n] = TF_STAR, gids[n++] = (uint32_t)ng + 3;
            cps[n] = TF_SMILE, gids[n++] = (uint32_t)ng + 4;
        }
        for (i = 1; i < n; i++) {
            c = cps[i], g = (int)gids[i];
            for (j = i - 1; j >= 0 && cps[j] > c; j--) cps[j + 1] = cps[j], gids[j + 1] = gids[j];
            cps[j + 1] = c, gids[j + 1] = (uint32_t)g;
        }
        tf_16(&cmap, 0);
        tf_16(&cmap, 1);
        tf_16(&cmap, 3);
        tf_16(&cmap, 10);
        tf_32(&cmap, 12);
        tf_16(&cmap, 12);
        tf_16(&cmap, 0);
        tf_32(&cmap, (uint32_t)(16 + n * 12));
        tf_32(&cmap, 0);
        tf_32(&cmap, (uint32_t)n);
        for (i = 0; i < n; i++) tf_32(&cmap, cps[i]), tf_32(&cmap, cps[i]), tf_32(&cmap, gids[i]);
    } else { /* cmap: format 4, one segment per code point, sorted */
        uint32_t cps[1 + TF_NASCII + TF_NCJK];
        int gids[1 + TF_NASCII + TF_NCJK], n = ng - 1, j, segs, sr = 1, es = 0;
        for (i = 0; i < n; i++) {
            cps[i] = tf_cp(i + 1);
            gids[i] = i + 1;
        }
        for (i = 1; i < n; i++) {
            uint32_t c = cps[i];
            int gg = gids[i];
            j = i - 1;
            while (j >= 0 && cps[j] > c) {
                cps[j + 1] = cps[j];
                gids[j + 1] = gids[j];
                j--;
            }
            cps[j + 1] = c;
            gids[j + 1] = gg;
        }
        segs = n + 1;
        while (sr * 2 <= segs) {
            sr *= 2;
            es++;
        }
        tf_16(&cmap, 0);
        tf_16(&cmap, 1);
        tf_16(&cmap, 3);
        tf_16(&cmap, 1);
        tf_32(&cmap, 12);
        tf_16(&cmap, 4);
        tf_16(&cmap, 16 + segs * 8);
        tf_16(&cmap, 0);
        tf_16(&cmap, segs * 2);
        tf_16(&cmap, sr * 2);
        tf_16(&cmap, es);
        tf_16(&cmap, segs * 2 - sr * 2);
        for (i = 0; i < n; i++) tf_16(&cmap, (int)cps[i]);
        tf_16(&cmap, 0xFFFF);
        tf_16(&cmap, 0);
        for (i = 0; i < n; i++) tf_16(&cmap, (int)cps[i]);
        tf_16(&cmap, 0xFFFF);
        for (i = 0; i < n; i++) tf_16(&cmap, (int)((gids[i] - (int)cps[i]) & 0xFFFF));
        tf_16(&cmap, 1);
        for (i = 0; i <= n; i++) tf_16(&cmap, 0);
    }
    memset(tags, 0, sizeof tags);
    tags[0] = "OS/2", tags[1] = "cmap", tags[2] = "glyf", tags[3] = "head", tags[4] = "hhea", tags[5] = "hmtx", tags[6] = "loca";
    tags[7] = "maxp", tags[8] = "name", tags[9] = "post";
    /* OS/2 (version 4, 96 bytes) */
    tf_16(&t[0], 4);
    tf_16(&t[0], 600);
    tf_16(&t[0], 400);
    tf_16(&t[0], 5);
    tf_16(&t[0], 0); /* fsType: installable */
    for (i = 0; i < 26; i++) tf_16(&t[0], 0);
    tf_16(&t[0], 0x40); /* fsSelection: regular (offset 62) */
    tf_16(&t[0], 0x20);
    tf_16(&t[0], 0xFFFF);
    tf_16(&t[0], 880);  /* typo ascender (68) */
    tf_16(&t[0], -120); /* typo descender */
    tf_16(&t[0], 0);
    tf_16(&t[0], 900);
    tf_16(&t[0], 200);
    tf_32(&t[0], 1);
    tf_32(&t[0], 0);
    tf_16(&t[0], 500); /* x height (86) */
    tf_16(&t[0], 700); /* cap height (88) */
    tf_16(&t[0], 0);
    tf_16(&t[0], 32);
    tf_16(&t[0], 0);
    while (t[0].n < 96) tf_16(&t[0], 0);
    tf_put(&t[1], cmap.p, cmap.n);
    tf_put(&t[2], glyf.p, glyf.n);
    /* head */
    tf_32(&t[3], 0x00010000u);
    tf_32(&t[3], 0x00010000u);
    tf_32(&t[3], 0);
    tf_32(&t[3], 0x5F0F3CF5u);
    tf_16(&t[3], 0x000B);
    tf_16(&t[3], 1000);
    for (i = 0; i < 4; i++) tf_32(&t[3], 0);
    tf_16(&t[3], 0);
    tf_16(&t[3], -150);
    tf_16(&t[3], 1000);
    tf_16(&t[3], 900);
    tf_16(&t[3], 0);
    tf_16(&t[3], 8);
    tf_16(&t[3], 2);
    tf_16(&t[3], 1); /* long loca */
    tf_16(&t[3], 0);
    /* hhea */
    tf_32(&t[4], 0x00010000u);
    tf_16(&t[4], 880);
    tf_16(&t[4], flags & TF_DEEP ? -244 : -120); /* R6 TF_DEEP: a descent as deep as LXGW WenKai's hhea (0.244 em) */
    tf_16(&t[4], 0);
    tf_16(&t[4], 1000);
    for (i = 0; i < 11; i++) tf_16(&t[4], i == 3 ? 1 : 0);
    tf_16(&t[4], total);
    tf_put(&t[5], hmtx.p, hmtx.n);
    tf_put(&t[6], loca.p, loca.n);
    /* maxp 1.0 */
    tf_32(&t[7], 0x00010000u);
    tf_16(&t[7], total);
    for (i = 0; i < 13; i++) tf_16(&t[7], i == 2 ? 2 : i < 2 ? 64 : 1);
    /* name: family "Acuens Test" (1) and PostScript name "AcuensTest" (6), Windows UTF-16 */
    {
        static const char fam[] = "Acuens Test", ps[] = "AcuensTest";
        int lf = (int)strlen(fam) * 2, lp = (int)strlen(ps) * 2;
        tf_16(&t[8], 0);
        tf_16(&t[8], 2);
        tf_16(&t[8], 6 + 24);
        tf_16(&t[8], 3);
        tf_16(&t[8], 1);
        tf_16(&t[8], 0x409);
        tf_16(&t[8], 1);
        tf_16(&t[8], lf);
        tf_16(&t[8], 0);
        tf_16(&t[8], 3);
        tf_16(&t[8], 1);
        tf_16(&t[8], 0x409);
        tf_16(&t[8], 6);
        tf_16(&t[8], lp);
        tf_16(&t[8], lf);
        for (i = 0; fam[i]; i++) tf_16(&t[8], fam[i]);
        for (i = 0; ps[i]; i++) tf_16(&t[8], ps[i]);
    }
    /* post 3.0 */
    tf_32(&t[9], 0x00030000u);
    for (i = 0; i < 7; i++) tf_32(&t[9], 0);
    nt = 10;
    if (flags & TF_COLR) { /* COLR 0: the compass (red, the text's colour), the star (blue, yellow at half); CPAL: three colours */
        static const int REC[14] = {0, 0, 2, 3, 2, 2, /* base glyph, first layer, layers */ 1, 0, 2, 0xFFFF, 1, 1, 2, 2 /* layer glyph, palette index */};
        tags[nt] = "COLR";
        if (flags & TF_COLR1) tf_colr1(&t[nt], ng); /* R6: version 1 */
        else {
            tf_16(&t[nt], 0);
            tf_16(&t[nt], 2);
            tf_32(&t[nt], 14);
            tf_32(&t[nt], 26);
            tf_16(&t[nt], 4);
            for (i = 0; i < 14; i++) tf_16(&t[nt], i % 3 == 0 && i < 6 ? ng + REC[i] : i >= 6 && i % 2 == 0 ? ng + REC[i] : REC[i]);
        }
        nt++;
        tags[nt] = "CPAL";
        tf_16(&t[nt], 0);
        tf_16(&t[nt], 3);
        tf_16(&t[nt], 1);
        tf_16(&t[nt], 3);
        tf_32(&t[nt], 14);
        tf_16(&t[nt], 0);
        tf_put(&t[nt], "\x35\x39\xE5\xFF\xE5\x88\x1E\xFF\x35\xD8\xFD\x80", 12); /* B G R A: #E53935, #1E88E5, #FDD835 at 50 % */
        nt++;
    }
    if (flags & TF_SBIX) { /* sbix: one strike of 20 ppem, a PNG for each of the five glyphs */
        tf_buf png;
        tags[nt] = "sbix";
        tf_16(&t[nt], 1);
        tf_16(&t[nt], 1);
        tf_32(&t[nt], 1);
        tf_32(&t[nt], 12);
        tf_16(&t[nt], 20);
        tf_16(&t[nt], 72);
        memset(&png, 0, sizeof png);
        for (i = 0; i < total; i++) {
            size_t at = png.n;
            tf_32(&t[nt], (uint32_t)(4 + (total + 1) * 4 + at));
            if (i >= ng) {
                tf_16(&png, 0);
                tf_16(&png, -4);
                tf_put(&png, "png ", 4);
                tf_png(&png, 20, 20, i == ng + 4 ? 0xF9A825FFu : i == ng + 3 ? 0x1E88E5FFu : 0xE53935FFu);
            }
        }
        tf_32(&t[nt], (uint32_t)(4 + (total + 1) * 4 + png.n));
        tf_put(&t[nt], png.p, png.n);
        free(png.p);
        nt++;
    }
    if (flags & TF_CBDT) { /* CBLC / CBDT: one strike of 20 ppem, the five glyphs in two index subtables */
        tf_buf img;
        uint32_t off[5], at = 4;
        memset(&img, 0, sizeof img);
        tf_16(&img, 3);
        tf_16(&img, 0);
        for (i = 0; i < 5; i++) { /* format 17 (small metrics) for the first three, 18 (big metrics) for the last two */
            tf_buf png;
            memset(&png, 0, sizeof png);
            tf_png(&png, 20, 20, i == 4 ? 0x43A047FFu : i == 3 ? 0x8E24AAFFu : 0xFB8C00FFu);
            off[i] = (uint32_t)img.n;
            tf_put(&img, "\x14\x14\x00\x10\x14", 5); /* height, width, bearing x, bearing y, advance */
            if (i >= 3) tf_put(&img, "\x00\x00\x14", 3); /* vertical bearings and advance */
            tf_32(&img, (uint32_t)png.n);
            tf_put(&img, png.p, png.n);
            free(png.p);
        }
        tags[nt] = "CBLC";
        tf_16(&t[nt], 3);
        tf_16(&t[nt], 0);
        tf_32(&t[nt], 1);
        tf_32(&t[nt], 56);              /* the index subtable array */
        tf_32(&t[nt], 16 + 24 + 16);    /* its size */
        tf_32(&t[nt], 2);               /* two subtables */
        tf_32(&t[nt], 0);
        tf_put(&t[nt], "\x10\xFC\x14\x00\x00\x00\x00\x00\x00\x00\x00\x00", 12); /* hori: ascender 16, descender -4, width 20 */
        for (i = 0; i < 12; i++) tf_put(&t[nt], "", 1);
        tf_16(&t[nt], ng);
        tf_16(&t[nt], ng + 4);
        tf_put(&t[nt], "\x14\x14\x20\x01", 4); /* 20 x 20 ppem, 32 bits, horizontal */
        tf_16(&t[nt], ng);             /* the array: glyphs ng .. ng+2 at 16, ng+3 .. ng+4 at 40 */
        tf_16(&t[nt], ng + 2);
        tf_32(&t[nt], 16);
        tf_16(&t[nt], ng + 3);
        tf_16(&t[nt], ng + 4);
        tf_32(&t[nt], 40);
        tf_16(&t[nt], 1);              /* index format 1: 32-bit offsets; image format 17 */
        tf_16(&t[nt], 17);
        tf_32(&t[nt], at);
        for (i = 0; i < 4; i++) tf_32(&t[nt], off[i] - off[0]);
        tf_16(&t[nt], 3);              /* index format 3: 16-bit offsets; image format 18 */
        tf_16(&t[nt], 18);
        tf_32(&t[nt], at + off[3] - off[0]);
        tf_16(&t[nt], 0);
        tf_16(&t[nt], off[4] - off[3]);
        tf_16(&t[nt], (uint32_t)img.n - off[3]);
        tf_16(&t[nt], 0);              /* padding to four bytes */
        nt++;
        tags[nt] = "CBDT";
        tf_put(&t[nt], img.p, img.n);
        free(img.p);
        nt++;
    }
    if (!outlines) { /* no glyf, no loca */
        free(t[2].p), free(t[6].p);
        memset(&t[2], 0, sizeof t[2]);
        memset(&t[6], 0, sizeof t[6]);
        for (i = 0; i < nt; i++)
            if (i == 2 || i == 6) tags[i] = NULL;
    }
    { /* the directory sorted by tag, without the tables left out */
        int j, m = 0;
        for (i = 0; i < nt; i++)
            if (tags[i]) tags[m] = tags[i], t[m++] = t[i];
        nt = m;
        for (i = 1; i < nt; i++) {
            const char *tg = tags[i];
            tf_buf tb = t[i];
            for (j = i - 1; j >= 0 && memcmp(tags[j], tg, 4) > 0; j--) tags[j + 1] = tags[j], t[j + 1] = t[j];
            tags[j + 1] = tg, t[j + 1] = tb;
        }
    }
    /* the file */
    tf_32(&out, 0x00010000u);
    tf_16(&out, nt);
    {
        int sr = 1, es = 0;
        while (sr * 2 <= nt) sr *= 2, es++;
        tf_16(&out, sr * 16);
        tf_16(&out, es);
        tf_16(&out, nt * 16 - sr * 16);
    }
    off = 12 + (size_t)nt * 16;
    for (i = 0; i < nt; i++) {
        tf_put(&out, tags[i], 4);
        tf_32(&out, tf_sum(t[i].p, t[i].n));
        tf_32(&out, (uint32_t)off);
        tf_32(&out, (uint32_t)t[i].n);
        off += (t[i].n + 3) & ~(size_t)3;
    }
    for (i = 0; i < nt; i++) {
        if (!memcmp(tags[i], "head", 4)) head_at = out.n;
        tf_put(&out, t[i].p, t[i].n);
        tf_pad(&out);
        free(t[i].p);
    }
    {
        uint32_t adj = 0xB1B0AFBAu - tf_sum(out.p, out.n);
        out.p[head_at + 8] = (uint8_t)(adj >> 24);
        out.p[head_at + 9] = (uint8_t)(adj >> 16);
        out.p[head_at + 10] = (uint8_t)(adj >> 8);
        out.p[head_at + 11] = (uint8_t)adj;
    }
    free(glyf.p);
    free(loca.p);
    free(hmtx.p);
    free(cmap.p);
    *size = out.n;
    return out.p;
}

static uint8_t *tf_build(size_t *size) { return tf_build_ex(size, 0); }

#endif /* APRESS_TEST_FONT_H */
