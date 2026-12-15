/*
 * pdf_seam_test.c - the hard boundary, proven: this program includes apress_pdf.h alone (and the
 * test font made in memory) and is linked with apress_pdf.c, apress_ttf_subset.c and
 * apress_deflate.c only: no Markdown parser, no layout, no acuens/ui. It writes a three-page
 * Chinese and English vector PDF (A4, A4, 16:9) with text in two fonts, bold, italic and
 * spaced text, rounded and transparent rectangles, dashed lines, Bezier paths filled even-odd,
 * a clipped RGBA image with a soft mask, outlines, an internal link and a URI link, then
 * checks its cross-reference table byte by byte.
 *
 *   pdf_seam_test OUT.pdf [FONT.ttf [FACE]] [--deterministic]
 *
 * OUT.pdf.txt receives the text drawn, one line per text call, for test/pdf_audit.py to find
 * again through the ToUnicode maps. Exit code 0 when everything holds.
 */
#include "apress_pdf.h"
#include "test_font.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
static const char INVISIBLE[] = "\xEF\xBB\xBF\n\t"; /* a byte order mark, a newline, a tab */
static FILE *expect;

static void check(int cond, const char *what) {
    if (!cond) {
        fprintf(stderr, "pdf_seam_test: FAIL: %s\n", what);
        fails++;
    }
}

/* draws a line of text and records it for the audit */
static float say(apress_pdf *pdf, int font, float x, float y, const char *s, float size, uint32_t rgba) {
    float w = apress_pdf_text(pdf, font, x, y, s, strlen(s), size, rgba);
    if (expect) fprintf(expect, "%s\n", s);
    return w;
}

/* greedy word wrap with the measuring calls alone: what a caller without any layout engine does */
static float wrap(apress_pdf *pdf, int font, float x, float y, float width, const char *text, float size, float lead) {
    char line[512];
    size_t n = 0, i = 0, len = strlen(text);
    while (i < len) {
        size_t j = i, k;
        while (j < len && text[j] != ' ') j++;
        k = n ? n + 1 : 0;
        if (k + (j - i) >= sizeof line) break;
        if (n) line[n] = ' ';
        memcpy(line + k, text + i, j - i);
        if (n && apress_pdf_text_width(pdf, font, line, k + (j - i), size) > width) {
            line[n] = 0;
            say(pdf, font, x, y, line, size, 0x1A1A18FFu);
            y += lead;
            memmove(line, text + i, j - i);
            n = j - i;
        } else
            n = k + (j - i);
        i = j < len ? j + 1 : j;
    }
    if (n) {
        line[n] = 0;
        say(pdf, font, x, y, line, size, 0x1A1A18FFu);
        y += lead;
    }
    return y;
}

static size_t find(const uint8_t *p, size_t n, const char *s, size_t from) {
    size_t k = strlen(s), i;
    for (i = from; i + k <= n; i++)
        if (!memcmp(p + i, s, k)) return i;
    return (size_t)-1;
}

/* the cross-reference table: every in-use entry points at "N 0 obj" */
static int check_xref(const uint8_t *p, size_t n, int *objects) {
    size_t sx = n, at, i;
    long xref, count, k;
    char *end;
    if (n < 64 || memcmp(p, "%PDF-1.7\n", 9)) return -1;
    while (sx > 0 && memcmp(p + sx - 1, "startxref", 9)) sx--;
    if (sx == 0) return -1;
    xref = strtol((const char *)p + sx + 9, &end, 10);
    if (xref <= 0 || (size_t)xref >= n || memcmp(p + xref, "xref\n0 ", 7)) return -1;
    count = strtol((const char *)p + xref + 7, &end, 10);
    at = (size_t)(end - (const char *)p) + 1;
    if (count < 2 || at + (size_t)count * 20 > n) return -1;
    for (k = 1; k < count; k++) {
        const uint8_t *e = p + at + (size_t)k * 20;
        char want[32];
        long off = strtol((const char *)e, NULL, 10);
        if (e[17] != 'n' || e[18] != ' ' || e[19] != '\n') return -1;
        snprintf(want, sizeof want, "%ld 0 obj\n", k);
        if (off <= 0 || (size_t)off >= n || memcmp(p + off, want, strlen(want))) return -1;
    }
    i = find(p, n, "trailer\n<< /Size ", at);
    if (i == (size_t)-1 || strtol((const char *)p + i + 17, NULL, 10) != count) return -1;
    *objects = (int)count - 1;
    return 0;
}

/* occurrences of s in p */
static int count(const uint8_t *p, size_t n, const char *s) {
    size_t at = 0;
    int c = 0;
    while ((at = find(p, n, s, at)) != (size_t)-1) c++, at++;
    return c;
}

/* R5, the writer alone: colour glyphs (COLR layers over a CPAL palette, sbix pictures) in spans whose /ActualText is
 * the emoji, never stroked as bold; four corners of their own; gradients of many stops, at an angle, with alpha */
static void r5_colour(void) {
    static const float R4[4] = {0, 8, 8, 0};
    static const apress_pdf_stop S3[3] = {{0, 0x0D1B2AFFu}, {0.48f, 0x16283EFFu}, {1, 0x102A3AFFu}};
    static const apress_pdf_stop HARD[2] = {{0.72f, 0x00000000u}, {0.72f, 0xA84C1221u}};
    apress_pdf_opts o;
    apress_pdf *pdf;
    size_t fs, bs, n = 0;
    uint8_t *cf = tf_build_ex(&fs, TF_COLR), *bf = tf_build_ex(&bs, TF_SBIX), *p = NULL;
    apress_pdf_text_style ts;
    int f, b;
    memset(&o, 0, sizeof o);
    o.deterministic = 1;
    o.uncompressed = 1;
    pdf = apress_pdf_create(&o);
    f = apress_pdf_font_add_memory(pdf, cf, fs, 0, "colour");
    b = apress_pdf_font_add_memory(pdf, bf, bs, 0, "pictures");
    check(f >= 0, "R5: a COLR / CPAL font registers");
    check(b >= 0, "R5: a font of sbix pictures and no outlines registers");
    check(apress_pdf_font_add_memory(pdf, (const uint8_t *)"OTTO not a font", 15, 0, NULL) < 0, "R5: a bad file is still refused");
    apress_pdf_page_begin(pdf, 400, 300);
    memset(&ts, 0, sizeof ts);
    ts.font_id = f;
    ts.size = 20;
    ts.rgba = 0x123456FFu;
    ts.flags = APRESS_PDF_TEXT_BOLD;
    apress_pdf_text_ex(pdf, &ts, 20, 40, "A\xF0\x9F\xA7\xAD\xEF\xB8\x8F" "B\xE2\xAD\x90", 12, NULL);
    ts.font_id = b;
    ts.flags = 0;
    apress_pdf_text_ex(pdf, &ts, 20, 80, "\xF0\x9F\x98\x80", 4, NULL);
    apress_pdf_rect_r4(pdf, 20, 100, 200, 60, R4, 0xFFFBEBFFu, 0xD97706FFu, 1);
    apress_pdf_rect_gradient_ex(pdf, 20, 170, 200, 60, R4, 20, 230, 220, 170, S3, 3);
    apress_pdf_rect_gradient_ex(pdf, 240, 170, 100, 20, NULL, 240, 170, 240, 190, HARD, 2);
    apress_pdf_path_begin(pdf);
    apress_pdf_path_move(pdf, 250, 40);
    apress_pdf_path_line(pdf, 350, 40);
    apress_pdf_path_line(pdf, 300, 120);
    apress_pdf_path_close(pdf);
    apress_pdf_path_gradient(pdf, 250, 40, 350, 120, S3, 3, 0);
    check(apress_pdf_finish(pdf, &p, &n) == 0, "R5: the colour document finishes");
    if (p && getenv("R5_PDF")) { /* the document, for a look */
        FILE *q = fopen(getenv("R5_PDF"), "wb");
        if (q) fwrite(p, 1, n, q), fclose(q);
    }
    if (p) {
        check(count(p, n, "/Span << /ActualText <FEFFD83EDDEDFE0F> >> BDC") == 1, "R5: the compass in a span, /ActualText U+1F9ED U+FE0F");
        check(count(p, n, "/Span << /ActualText <FEFF2B50> >> BDC") == 1, "R5: the star in a span, /ActualText U+2B50");
        check(count(p, n, "/Span << /ActualText <FEFFD83DDE00> >> BDC") == 1, "R5: the sbix picture in a span, /ActualText U+1F600");
        check(count(p, n, "EMC\n") == 3, "R5: three spans closed");
        check(count(p, n, "0.898 0.224 0.208 rg") == 1 && count(p, n, "0.118 0.533 0.898 rg") == 1 && count(p, n, "0.992 0.847 0.208 rg") == 1 &&
                  count(p, n, "0.071 0.204 0.337 rg") >= 2,
              "R5: the layers in the palette's red, blue and yellow and in the text's colour");
        check(count(p, n, "2 Tr") == 2 && count(p, n, "0 Tr") == 2, "R5: the bold stroke on A and B only, never on a colour layer");
        check(count(p, n, "/SMask") - count(p, n, "/S /Luminosity") == 1 && count(p, n, "/I0 Do\n") == 1,
              "R5: the sbix PNG drawn once as an image with its alpha (R7: the soft masks of a gradient's alphas aside)");
        check(count(p, n, "/FunctionType 3") >= 2 && count(p, n, "/Bounds [0.48]") >= 2, "R5: three stops: a stitching function, bound at 48 %");
        check(count(p, n, "/ShadingType 2") >= 2, "R5: axial shadings");
        check(count(p, n, " c\n") >= 2 && count(p, n, " l h\n") >= 2 && count(p, n, " re\n") >= 1, "R5: four corners of their own: two rounded, two square");
        check(count(p, n, "%%EOF") == 1, "R5: the file ends once");
    }
    apress_pdf_free(p);
    apress_pdf_destroy(pdf);
    free(cf);
    free(bf);
    printf("pdf_seam_test: R5 colour: COLR layers and an sbix picture in /ActualText spans, no stroke on them; four corners; "
           "gradients of three stops, at an angle, and a hard stop to transparent\n");
}

/* R6, the writer alone: a COLR version 1 font (layers of glyphs round radial and linear gradients, a transform, a scale,
 * a composite) drawn from its paint as a form of native shadings, its yellow at half through a soft mask, in its
 * /ActualText span and never stroked; radial gradients of the API: a circle in a rounded rectangle, an ellipse (a
 * matrix) in a path, a fade to transparent (a soft mask, no dark fringe); an image at an opacity */
static void r6_colour(void) {
    static const float R4[4] = {6, 6, 6, 6}, M[6] = {60, 0, 0, 25, 300, 200};
    static const apress_pdf_stop TWO[2] = {{0, 0xFDE68AFFu}, {1, 0xC2410CFFu}}, FADE[2] = {{0, 0x0F766EFFu}, {1, 0x0F766E00u}};
    apress_pdf_opts o;
    apress_pdf *pdf;
    size_t fs, n = 0;
    uint8_t *cf = tf_build_ex(&fs, TF_COLR | TF_COLR1), *p = NULL, px[16];
    apress_pdf_text_style ts;
    int f, img, k;
    memset(&o, 0, sizeof o);
    o.deterministic = 1;
    o.uncompressed = 1;
    pdf = apress_pdf_create(&o);
    f = apress_pdf_font_add_memory(pdf, cf, fs, 0, "colr1");
    check(f >= 0, "R6: a COLR version 1 font registers");
    for (k = 0; k < 16; k++) px[k] = (uint8_t)(k % 4 == 3 ? 255 : 40 * k);
    img = apress_pdf_image_rgba(pdf, px, 2, 2, 8);
    apress_pdf_page_begin(pdf, 400, 300);
    memset(&ts, 0, sizeof ts);
    ts.font_id = f;
    ts.size = 40;
    ts.rgba = 0x123456FFu;
    ts.flags = APRESS_PDF_TEXT_BOLD;
    apress_pdf_text_ex(pdf, &ts, 20, 60, "A\xF0\x9F\xA7\xAD" "B\xF0\x9F\xA7\xAD", 10, NULL); /* the compass twice: one form */
    apress_pdf_rect_radial(pdf, 20, 100, 160, 80, R4, 60, 120, 0, 100, 140, 90, NULL, TWO, 2);
    apress_pdf_path_begin(pdf);
    apress_pdf_path_move(pdf, 240, 175);
    apress_pdf_path_line(pdf, 360, 175);
    apress_pdf_path_line(pdf, 360, 225);
    apress_pdf_path_line(pdf, 240, 225);
    apress_pdf_path_close(pdf);
    apress_pdf_path_radial(pdf, 0, 0, 0, 0, 0, 1, M, FADE, 2, 0);
    apress_pdf_draw_image_ex(pdf, img, 20, 200, 40, 40, R4, 0.5f);
    check(apress_pdf_finish(pdf, &p, &n) == 0, "R6: the document finishes");
    if (p && getenv("R6_PDF")) {
        FILE *q = fopen(getenv("R6_PDF"), "wb");
        if (q) fwrite(p, 1, n, q), fclose(q);
    }
    if (p) {
        check(count(p, n, "/Span << /ActualText <FEFFD83EDDED> >> BDC") == 2 && count(p, n, "/C0 Do\n") == 2, "R6: the compass twice in its span, one form");
        check(count(p, n, "/Group << /S /Transparency >> /Resources 3 0 R") == 1, "R6: the COLR version 1 glyph's form: a transparency group, made once");
        check(count(p, n, "/ShadingType 3") >= 3 && count(p, n, "/ShadingType 2") >= 1, "R6: radial shadings (the glyph's, a rectangle's, a path's) and the glyph's axial one");
        check(count(p, n, "/S /Luminosity") >= 2 && count(p, n, "/CS /DeviceGray") >= 2, "R6: soft masks of the alphas: the glyph's yellow at half, the fade to transparent");
        check(count(p, n, "60 0 0 -25 300 641.89") + count(p, n, "60 0 0 -25 300 100 cm") >= 1, "R6: the ellipse: its matrix onto the page (y up)");
        check(count(p, n, "2 Tr") == 1 && count(p, n, "0 Tr") == 0, "R6: the bold stroke set once for A and B (the form between them in q / Q), none in the colour glyph's form");
        check(count(p, n, "/I0 Do\n") == 1 && count(p, n, "W n\n") >= 4, "R6: the image at an opacity, clipped to its corners");
        check(count(p, n, "%%EOF") == 1, "R6: the file ends once");
    }
    apress_pdf_free(p);
    apress_pdf_destroy(pdf);
    free(cf);
    printf("pdf_seam_test: R6 colour: a COLR version 1 glyph as one form of radial and axial shadings (a soft mask for its alphas) in /ActualText "
           "spans, no stroke in it; radial gradients of a circle and an ellipse, a fade to transparent; an image at an opacity\n");
}

/* R7: a clip of a path (even-odd: a ring), a fade of two gradients of the same stops (one shading, one soft mask, under
 * cm), box-shadows (outer, inset, a tiny one) as shadings under soft masks */
static void r7_paint(void) {
    static const float R4[4] = {10, 10, 10, 10}, Z4[4] = {0, 0, 0, 0}, OUT[8] = {1, 0.9f, 0.7f, 0.45f, 0.24f, 0.1f, 0.03f, 0},
                       IN[8] = {0, 0.03f, 0.1f, 0.24f, 0.45f, 0.7f, 0.9f, 1}, BOX[4] = {200, 160, 160, 100};
    static const apress_pdf_stop FADE[2] = {{0, 0x0F172ACCu}, {1, 0x0F172A00u}};
    apress_pdf_opts o;
    apress_pdf *pdf;
    size_t n = 0;
    uint8_t *p = NULL;
    memset(&o, 0, sizeof o);
    o.deterministic = 1;
    o.uncompressed = 1;
    pdf = apress_pdf_create(&o);
    apress_pdf_page_begin(pdf, 400, 300);
    apress_pdf_save(pdf); /* the ring: a rectangle less a smaller one, even-odd; a pink polygon in it */
    apress_pdf_path_begin(pdf);
    apress_pdf_path_move(pdf, 20, 20), apress_pdf_path_line(pdf, 180, 20), apress_pdf_path_line(pdf, 180, 120), apress_pdf_path_line(pdf, 20, 120),
        apress_pdf_path_close(pdf);
    apress_pdf_path_move(pdf, 24, 26), apress_pdf_path_line(pdf, 176, 26), apress_pdf_path_line(pdf, 176, 116), apress_pdf_path_line(pdf, 24, 116),
        apress_pdf_path_close(pdf);
    apress_pdf_path_clip(pdf, 1);
    apress_pdf_path_begin(pdf);
    apress_pdf_path_move(pdf, 20, 20), apress_pdf_path_line(pdf, 180, 20), apress_pdf_path_line(pdf, 160, 40), apress_pdf_path_line(pdf, 40, 40),
        apress_pdf_path_close(pdf);
    apress_pdf_path_paint(pdf, 0xEC4899FFu, 0, 0, 0);
    apress_pdf_restore(pdf);
    apress_pdf_rect_gradient_ex(pdf, 220, 20, 100, 40, Z4, 220, 20, 220, 60, FADE, 2);
    apress_pdf_rect_gradient_ex(pdf, 220, 80, 100, 40, Z4, 220, 80, 220, 120, FADE, 2);
    apress_pdf_shadow(pdf, 40, 170, 100, 60, R4, 30, OUT, 8, 0x0F172A40u, NULL);
    apress_pdf_shadow(pdf, 60, 250, 0, 0, Z4, 29, OUT, 8, 0x0EA5E9E6u, NULL);
    apress_pdf_save(pdf);
    apress_pdf_clip_rrect4(pdf, BOX[0], BOX[1], BOX[2], BOX[3], R4);
    apress_pdf_shadow(pdf, 214, 178, 132, 64, Z4, 28, IN, 8, 0x0F172A73u, BOX);
    apress_pdf_restore(pdf);
    check(apress_pdf_finish(pdf, &p, &n) == 0, "R7: the document finishes");
    if (p && getenv("R7_PDF")) {
        FILE *q = fopen(getenv("R7_PDF"), "wb");
        if (q) fwrite(p, 1, n, q), fclose(q);
    }
    if (p) {
        check(count(p, n, "W* n\n") == 1 && count(p, n, "0.925 0.282 0.6 rg") == 1, "R7: apress_pdf_path_clip: the ring an even-odd clip (W* n), the polygon in it");
        check(count(p, n, "/Coords [0 0 1 0]") >= 3 && count(p, n, "/M0 gs\n/Sh1 sh\n") == 2,
              "R7: the two fades in the axis's own space (0 0 1 0) under cm: one soft mask, one shading, used twice");
        check(count(p, n, "/ShadingType 2") == 4, "R7: two fades of one gradient: one colour shading and one gray (written once); a shadow profile's strips: one each");
        check(count(p, n, "/ShadingType 3") >= 2 && count(p, n, "/S /Luminosity") >= 4, "R7: the shadows' corners radial shadings, every shadow a luminosity group");
        check(count(p, n, "/Coords [0 0 0 0 0 1]") >= 2 && count(p, n, "/Bounds [0.25 ") == 1,
              "R7: a corner from its centre (no inner circle): the plateau's arc (10 of 40 pt) its first interval");
        check(count(p, n, "q\n") == count(p, n, "Q\n"), "R7: q and Q in pairs");
        check(count(p, n, "%%EOF") == 1, "R7: the file ends once");
    }
    apress_pdf_free(p);
    apress_pdf_destroy(pdf);
    printf("pdf_seam_test: R7 paint: a clip of a path (even-odd), fades of one gradient through one shading and soft mask in their axis's own space, "
           "box-shadows (outer, tiny, inset) as axial and radial shadings under soft masks\n");
}

int main(int argc, char **argv) {
    const char *out = NULL, *font_path = NULL;
    int face = 0, det = 0, i, tf, rf = -1, ef, img, o1, pages = 0, objects = 0;
    uint8_t *font, *pdfdata = NULL, rgba[64 * 48 * 4];
    size_t fsize, pdfsize = 0;
    apress_pdf_opts opts;
    apress_pdf *pdf;
    apress_pdf_fmetrics m;
    apress_pdf_fstats st, est;
    apress_pdf_text_style ts;
    char txt[1024];
    FILE *fp;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--deterministic")) det = 1;
        else if (!out) out = argv[i];
        else if (!font_path) font_path = argv[i];
        else face = atoi(argv[i]);
    }
    if (!out) {
        fprintf(stderr, "usage: pdf_seam_test OUT.pdf [FONT.ttf [FACE]] [--deterministic]\n");
        return 2;
    }
    snprintf(txt, sizeof txt, "%s.txt", out);
    expect = fopen(txt, "wb");
    font = tf_build(&fsize);
    memset(&opts, 0, sizeof opts);
    opts.deterministic = det;
    opts.title = "零耦合 PDF 边界 / The PDF seam";
    opts.author = "Acuens";
    opts.subject = "apress_pdf.h alone";
    opts.creator = "pdf_seam_test";
    opts.lang = "zh-CN";
    pdf = apress_pdf_create(&opts);
    check(pdf != NULL, "apress_pdf_create");
    if (!pdf) return 1;
    tf = apress_pdf_font_add_memory(pdf, font, fsize, 0, "test font");
    check(tf == 0, "the test font registers as font 0");
    if (font_path) {
        rf = apress_pdf_font_add_file(pdf, font_path, face);
        check(rf == 1, "the real font registers as font 1");
    }
    check(apress_pdf_font_add_memory(pdf, (const uint8_t *)"not a font at all", 17, 0, NULL) < 0, "garbage is refused as a font");
    check(strstr(apress_pdf_error(pdf), "not a TrueType font") != NULL, "the refusal is reported, the document goes on");
    check(apress_pdf_font_metrics(pdf, tf, 10, &m) == 0 && m.units_per_em == 1000 && m.ascent > 8.7f && m.ascent < 8.9f &&
              !strcmp(m.family, "Acuens Test"),
          "metrics of the test font");
    check(apress_pdf_text_width(pdf, tf, "AB", 2, 10) > 11.99f && apress_pdf_text_width(pdf, tf, "AB", 2, 10) < 12.01f,
          "width of two Latin glyphs");
    check(apress_pdf_text_width(pdf, tf, "中文", 6, 10) > 19.99f, "width of two ideographs");
    check(apress_pdf_font_has(pdf, tf, 0x4E2D) && !apress_pdf_font_has(pdf, tf, 0x9F8D), "cmap lookups");
    if (rf < 0) rf = tf;
    /* R1 F-04: a font that only ever receives nothing to draw */
    ef = apress_pdf_font_add_memory(pdf, font, fsize, 0, "never drawn");
    check(ef > tf, "a third font registers");

    /* page 1 */
    check(apress_pdf_page_begin(pdf, 595.28f, 841.89f) == 0, "page 1");
    apress_pdf_rect(pdf, 0, 0, 595.28f, 841.89f, 0, 0xFAF8F4FFu, 0, 0);
    apress_pdf_rect(pdf, 0, 0, 595.28f, 120, 0, 0xA84C12FFu, 0, 0);
    say(pdf, rf, 56, 72, "零耦合 PDF 边界", 26, 0xFFFFFFFFu);
    say(pdf, rf, 56, 100, "The PDF seam of acuens/press", 14, 0xF1EDE5FFu);
    /* nothing to draw: no text object, and the font stays unused (not embedded, no empty [] TJ) */
    check(apress_pdf_text(pdf, ef, 56, 110, "", 0, 12, 0x000000FFu) == 0, "an empty string draws nothing");
    check(apress_pdf_text(pdf, ef, 56, 110, INVISIBLE, sizeof INVISIBLE - 1, 12, 0x000000FFu) == 0, "invisible code points draw nothing");
    say(pdf, tf, 56, 160, "中文字体测试 排版出版矢量", 16, 0x1A1A18FFu);
    say(pdf, tf, 56, 186, "你好，世界。“零耦合”页码目录章节", 14, 0x5A564EFFu);
    memset(&ts, 0, sizeof ts);
    ts.font_id = rf;
    ts.size = 12;
    ts.rgba = 0x1F5E4BFFu;
    ts.flags = APRESS_PDF_TEXT_BOLD;
    apress_pdf_text_ex(pdf, &ts, 56, 220, "Bold: optical bold by a stroked outline", 39, NULL);
    if (expect) fprintf(expect, "Bold: optical bold by a stroked outline\n");
    ts.flags = APRESS_PDF_TEXT_ITALIC;
    ts.rgba = 0xA3321FFFu;
    apress_pdf_text_ex(pdf, &ts, 56, 240, "Italic: slanted twelve degrees", 30, NULL);
    if (expect) fprintf(expect, "Italic: slanted twelve degrees\n");
    ts.flags = 0;
    ts.rgba = 0x1A1A18FFu;
    ts.letter_spacing = 1.5f;
    ts.word_spacing = 6;
    apress_pdf_text_ex(pdf, &ts, 56, 260, "Spaced letters and wide words", 29, NULL);
    if (expect) fprintf(expect, "Spaced letters and wide words\n");
    apress_pdf_rect(pdf, 56, 290, 220, 110, 12, 0xF1EDE5FFu, 0xDCD6CAFFu, 1);
    apress_pdf_rect(pdf, 300, 290, 220, 110, 12, 0xA84C1240u, 0xA84C12C0u, 2);
    apress_pdf_line(pdf, 56, 420, 520, 420, 0x5A564EFFu, 1, 4, 3);
    apress_pdf_line_style(pdf, 1, 1);
    apress_pdf_path_begin(pdf);
    apress_pdf_path_move(pdf, 120, 440);
    apress_pdf_path_line(pdf, 150, 530);
    apress_pdf_path_line(pdf, 70, 475);
    apress_pdf_path_line(pdf, 170, 475);
    apress_pdf_path_line(pdf, 90, 530);
    apress_pdf_path_close(pdf);
    apress_pdf_path_paint(pdf, 0x1F5E4BFFu, 0x1A1A18FFu, 1.2f, 1);
    apress_pdf_path_begin(pdf);
    apress_pdf_path_move(pdf, 220, 500);
    apress_pdf_path_cubic(pdf, 220, 440, 320, 440, 320, 500);
    apress_pdf_path_cubic(pdf, 320, 530, 270, 540, 270, 560);
    apress_pdf_path_cubic(pdf, 270, 540, 220, 530, 220, 500);
    apress_pdf_path_close(pdf);
    apress_pdf_path_paint(pdf, 0xA3321FB0u, 0, 0, 0);
    for (i = 0; i < 64 * 48; i++) {
        int x = i % 64, y = i / 64;
        rgba[i * 4] = (uint8_t)(x * 4);
        rgba[i * 4 + 1] = (uint8_t)(y * 5);
        rgba[i * 4 + 2] = 160;
        rgba[i * 4 + 3] = (uint8_t)(255 - x * 2);
    }
    img = apress_pdf_image_rgba(pdf, rgba, 64, 48, 64 * 4);
    check(img == 0, "an RGBA image");
    apress_pdf_save(pdf);
    apress_pdf_clip_roundrect(pdf, 360, 440, 160, 120, 16);
    apress_pdf_draw_image(pdf, img, 360, 440, 160, 120, 0);
    apress_pdf_restore(pdf);
    apress_pdf_draw_image(pdf, img, 380, 580, 96, 72, 10);
    say(pdf, rf, 56, 620, "Go to page two", 12, 0xA84C12FFu);
    apress_pdf_link_internal(pdf, 56, 608, 100, 16, 1, 40);
    say(pdf, rf, 56, 645, "https://github.com/acuens", 12, 0xA84C12FFu);
    apress_pdf_link_uri(pdf, 56, 633, 160, 16, "https://github.com/acuens");
    o1 = apress_pdf_outline_add(pdf, -1, "第一页 Page one", 0, 0);
    check(o1 == 0, "outline 1");
    check(apress_pdf_outline_add(pdf, o1, "图形 Shapes", 0, 290) == 1, "outline 1.1");
    check(apress_pdf_outline_add(pdf, 7, "nowhere", 0, 0) < 0, "an outline under a missing parent is refused");
    apress_pdf_page_end(pdf);

    /* page 2: wrapped paragraphs measured by the writer */
    check(apress_pdf_page_begin(pdf, 595.28f, 841.89f) == 1, "page 2");
    say(pdf, rf, 56, 60, "Page two: measured lines", 18, 0x1A1A18FFu);
    {
        float y = 100;
        y = wrap(pdf, rf, 56, y, 480,
                 "The writer measures text with apress_pdf_text_width, so that a caller without any layout engine can break "
                 "lines itself. Every glyph drawn joins the subset and the ToUnicode map: copy and search give the text back.",
                 11, 17);
        y = wrap(pdf, tf, 56, y + 10, 300, "中文 字体 测试 排版 出版 矢量 你好 世界 零耦合 页码 目录 章节 一二", 12, 19);
        (void)y;
    }
    apress_pdf_outline_add(pdf, -1, "第二页 Page two", 1, 0);
    apress_pdf_page_end(pdf);

    /* page 3: 16:9 */
    check(apress_pdf_page_begin(pdf, 960, 540) == 2, "page 3");
    apress_pdf_rect(pdf, 0, 0, 960, 540, 0, 0x0F1113FFu, 0, 0);
    apress_pdf_rect(pdf, 60, 60, 840, 420, 24, 0x171A1EFFu, 0xD98245FFu, 2);
    say(pdf, rf, 100, 160, "16:9 · 零耦合", 48, 0xE9E6DFFFu);
    say(pdf, tf, 100, 240, "Slides from the same writer", 24, 0xD98245FFu);
    apress_pdf_outline_add(pdf, -1, "第三页 Page three (16:9)", 2, 0);
    pages = apress_pdf_page_count(pdf);
    check(pages == 3, "three pages");

    check(apress_pdf_finish(pdf, &pdfdata, &pdfsize) == 0, "apress_pdf_finish");
    check(apress_pdf_finish(pdf, NULL, NULL) != 0, "a second finish is refused");
    check(apress_pdf_font_stats(pdf, tf, &st) == 0 && st.glyphs > 30 && st.subset_bytes > 0 && st.embedded_bytes > 0 &&
              st.original_bytes == fsize,
          "statistics of the test font's subset");
    check(pdfdata && check_xref(pdfdata, pdfsize, &objects) == 0, "the cross-reference table points at every object");
    check(apress_pdf_font_stats(pdf, ef, &est) == 0 && est.glyphs == 0 && est.embedded_bytes == 0, "a font given nothing to draw is not embedded");
    fp = fopen(out, "wb");
    check(fp != NULL, "open the output");
    if (fp) {
        check(fwrite(pdfdata, 1, pdfsize, fp) == pdfsize, "write the output");
        fclose(fp);
    }
    printf("pdf_seam_test: %s: %d pages, %lu bytes, %d objects, xref exact; test font %lu -> %lu B (%d glyphs)", out, pages,
           (unsigned long)pdfsize, objects, (unsigned long)st.original_bytes, (unsigned long)st.subset_bytes, st.glyphs);
    if (rf != tf && apress_pdf_font_stats(pdf, rf, &st) == 0)
        printf("; %s %lu -> %lu B subset, %lu B embedded (%d glyphs)", font_path, (unsigned long)st.original_bytes,
               (unsigned long)st.subset_bytes, (unsigned long)st.embedded_bytes, st.glyphs);
    printf("\n");
    apress_pdf_free(pdfdata);
    apress_pdf_destroy(pdf);
    free(font);
    r5_colour();
    r6_colour();
    r7_paint();
    if (expect) fclose(expect);
    if (fails) {
        fprintf(stderr, "pdf_seam_test: %d failures\n", fails);
        return 1;
    }
    printf("pdf_seam_test: PASS (apress_pdf.c + apress_ttf_subset.c + apress_deflate.c alone)\n");
    return 0;
}
