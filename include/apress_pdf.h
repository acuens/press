/*
 * apress_pdf.h - the PDF 1.7 writer of acuens/press: true vector pages, TrueType / TTC fonts
 * subset on the fly and embedded as Type0 / CIDFontType2 with a ToUnicode CMap, Flate
 * streams, images with soft masks, transparency, clipping, outlines and links.
 *
 * Stand-alone: it knows nothing of Markdown, page layout or any user interface. Its three
 * sources (apress_pdf.c, apress_ttf_subset.c, apress_deflate.c) build and link alone
 * (test/pdf_seam_test.c proves it), so the writer can leave the repository as acuens/pdf.
 *
 * Coordinates: points (1/72 inch) with the origin at the top-left corner of the page and y
 * going down; the writer turns them into PDF's bottom-up space. Colours: 0xRRGGBBAA,
 * straight alpha (alpha 0: not painted). Text: UTF-8.
 *
 * Errors: a call that fails (out of memory, a bad argument) marks the document; the drawing
 * calls after it do nothing and apress_pdf_finish returns -1. apress_pdf_error says why.
 *
 * MIT License. See LICENSE.
 */
#ifndef APRESS_PDF_H
#define APRESS_PDF_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define APRESS_PDF_VERSION "1.0.0"

typedef struct apress_pdf apress_pdf;

typedef struct apress_pdf_opts {
    int deterministic;  /* 1: no clock and no randomness: the same calls give the same bytes */
    int64_t timestamp;  /* seconds since 1970-01-01 UTC for the dates; 0: now (none when deterministic) */
    int uncompressed;   /* 1: plain content streams (debugging); 0: Flate */
    const char *title, *author, *subject, *keywords, *creator; /* document information; NULL: none */
    const char *lang;   /* BCP 47 language of the text, e.g. "zh-CN"; NULL: none */
} apress_pdf_opts;

/* opts may be NULL (defaults). Returns NULL when out of memory. */
apress_pdf *apress_pdf_create(const apress_pdf_opts *opts);
void apress_pdf_destroy(apress_pdf *pdf);
/* Ends the open page, subsets and writes the fonts, the outlines and the cross-reference
 * table. *out_data is freed with apress_pdf_free. Returns 0 on success. Once only. */
int apress_pdf_finish(apress_pdf *pdf, uint8_t **out_data, size_t *out_size);
/* apress_pdf_finish, then the bytes to a file (UTF-8 path). Returns 0 on success. */
int apress_pdf_write_file(apress_pdf *pdf, const char *utf8_path);
void apress_pdf_free(void *p);
const char *apress_pdf_error(const apress_pdf *pdf); /* "" when nothing failed */

/* ---------------------------------------------------------------- fonts */

/* A TrueType font (glyf outlines; .ttf, or face face_index of a .ttc). ttf must stay valid
 * until apress_pdf_destroy: it is not copied. name: the resource name used in messages (may be
 * NULL). Returns the font id (>= 0) or -1. Only the glyphs drawn are embedded. */
int apress_pdf_font_add_memory(apress_pdf *pdf, const uint8_t *ttf, size_t size, int face_index, const char *name);
/* The same from a file (UTF-8 path), read into memory owned by the document. */
int apress_pdf_font_add_file(apress_pdf *pdf, const char *utf8_path, int face_index);
/* 1 when the font maps the code point to a glyph of its own */
int apress_pdf_font_has(apress_pdf *pdf, int font_id, uint32_t cp);
/* Advance width of the UTF-8 text at size_pt, as apress_pdf_text draws it. */
float apress_pdf_text_width(apress_pdf *pdf, int font_id, const char *utf8, size_t len, float size_pt);

typedef struct apress_pdf_fmetrics {
    float ascent, descent;   /* points at the size asked: ascent > 0, descent < 0 */
    float line_gap;
    float cap_height, x_height;
    int units_per_em, glyphs;
    char family[64];         /* the family name in the font, UTF-8 */
} apress_pdf_fmetrics;
int apress_pdf_font_metrics(apress_pdf *pdf, int font_id, float size_pt, apress_pdf_fmetrics *m);

typedef struct apress_pdf_fstats {
    size_t original_bytes;   /* the font file (or face) given */
    size_t subset_bytes;     /* the embedded subset: the TrueType program before compression */
    size_t embedded_bytes;   /* the FontFile2 stream in the PDF (compressed) */
    int glyphs;              /* glyphs in the subset, .notdef included */
} apress_pdf_fstats;
/* Valid after apress_pdf_finish; a font never drawn has 0 glyphs and is not embedded. */
int apress_pdf_font_stats(const apress_pdf *pdf, int font_id, apress_pdf_fstats *st);

/* ---------------------------------------------------------------- pages */

/* Starts a page (ending the open one). Returns its 0-based index, or -1. */
int apress_pdf_page_begin(apress_pdf *pdf, float w_pt, float h_pt);
void apress_pdf_page_end(apress_pdf *pdf);
int apress_pdf_page_count(const apress_pdf *pdf);

/* ---------------------------------------------------------------- drawing */

void apress_pdf_save(apress_pdf *pdf);    /* q: pushes the graphics state (32 deep) */
void apress_pdf_restore(apress_pdf *pdf); /* Q */
void apress_pdf_clip_rect(apress_pdf *pdf, float x, float y, float w, float h);
void apress_pdf_clip_roundrect(apress_pdf *pdf, float x, float y, float w, float h, float radius);

/* A rectangle with four equal round corners (radius 0: square), filled and / or stroked
 * (stroke centred on the edge; stroke_w <= 0 or alpha 0: none). */
void apress_pdf_rect(apress_pdf *pdf, float x, float y, float w, float h, float radius, uint32_t fill_rgba,
                     uint32_t stroke_rgba, float stroke_w);
/* A straight line; dash_on > 0 dashes it (dash_on, dash_off points). */
void apress_pdf_line(apress_pdf *pdf, float x0, float y0, float x1, float y1, uint32_t stroke_rgba, float width,
                     float dash_on, float dash_off);
/* Paths: begin, then move / line / cubic / close, then paint (which ends the path). */
void apress_pdf_path_begin(apress_pdf *pdf);
void apress_pdf_path_move(apress_pdf *pdf, float x, float y);
void apress_pdf_path_line(apress_pdf *pdf, float x, float y);
void apress_pdf_path_cubic(apress_pdf *pdf, float x1, float y1, float x2, float y2, float x, float y);
void apress_pdf_path_close(apress_pdf *pdf);
void apress_pdf_path_paint(apress_pdf *pdf, uint32_t fill_rgba, uint32_t stroke_rgba, float stroke_w, int even_odd);
/* line caps and joins of the strokes that follow: 0 butt / miter, 1 round, 2 square / bevel */
void apress_pdf_line_style(apress_pdf *pdf, int cap, int join);
/* The dash of the open path's stroke (between path_begin and path_paint): dash_on > 0 dashes it. */
void apress_pdf_path_dash(apress_pdf *pdf, float dash_on, float dash_off);
/* A rectangle (four equal round corners) filled with a two-colour linear gradient, a native
 * axial shading (/ShadingType 2): dir 1 left to right, 2 top to bottom, 3 top left to bottom
 * right; the colour at a point is c0 + t (c1 - c0), t its projection on that axis, clamped.
 * The alpha of c0 applies to the whole. */
void apress_pdf_rect_gradient(apress_pdf *pdf, float x, float y, float w, float h, float radius, uint32_t c0_rgba,
                              uint32_t c1_rgba, int dir);

/* R5: a rectangle whose four corners have radii of their own: r = {top left, top right, bottom right, bottom left};
 * radii too large for the sides are scaled down together, as CSS does. */
void apress_pdf_rect_r4(apress_pdf *pdf, float x, float y, float w, float h, const float r[4], uint32_t fill_rgba, uint32_t stroke_rgba,
                        float stroke_w);
/* Clips what follows (until apress_pdf_restore) to such a rectangle. */
void apress_pdf_clip_rrect4(apress_pdf *pdf, float x, float y, float w, float h, const float r[4]);
/* The radii a w x h rectangle's corners get (r4 into r): one radius at most half of each side, four of their own
 * scaled down together where two of them are longer than their side (CSS). Returns 0 when none is above 0.01 pt. */
int apress_pdf_radii(float w, float h, const float r4[4], float r[4]);
/* A colour stop of a gradient: offset 0 - 1 along its axis, the colour (straight alpha). */
typedef struct apress_pdf_stop {
    float offset;
    uint32_t rgba;
} apress_pdf_stop;
/* A linear gradient of 1 - 8 stops (offsets in order) along the axis (x0, y0) - (x1, y1) in page space, painted in
 * the rectangle (r: its corners, NULL: square): a native axial shading (/ShadingType 2), two stops one
 * /FunctionType 2, more a /FunctionType 3 stitching them, extended at both ends. Stops of one alpha: that alpha
 * over the whole. R7: stops of different alphas: one shading under a soft mask of their alphas (a luminosity group,
 * as the radial gradient's), a transparent stop taking its neighbours' colours, so that a fade to transparent is
 * smooth and has no dark fringe; drawn in the axis's own space (0 0 to 1 0 under cm), its shadings written once for
 * every gradient of the same stops. */
void apress_pdf_rect_gradient_ex(apress_pdf *pdf, float x, float y, float w, float h, const float r[4], float x0, float y0, float x1, float y1,
                                 const apress_pdf_stop *stops, int nstops);
/* The same in the open path (path_begin ... ), which it ends, as path_paint does. */
void apress_pdf_path_gradient(apress_pdf *pdf, float x0, float y0, float x1, float y1, const apress_pdf_stop *stops, int nstops, int even_odd);

/* R6: a radial gradient, a native radial shading (/ShadingType 3) from the circle (cx0, cy0, r0) to (cx1, cy1, r1),
 * extended at both ends, through 1 - 8 stops (the stop functions of the axial shading), painted in the rectangle (r:
 * its corners, NULL: square). The circles are in the gradient's space, which m6 = {a, b, c, d, e, f} takes into the page
 * (x' = a x + c y + e, y' = b x + d y + f, top down; NULL: the page itself): an ellipse is a circle under a scale. Stops of
 * one alpha are painted at that alpha; stops of several through a soft mask of their alphas (a luminosity group), a
 * transparent stop taking its neighbours' colours, so that a fade to transparent has no dark fringe. */
void apress_pdf_rect_radial(apress_pdf *pdf, float x, float y, float w, float h, const float r[4], float cx0, float cy0, float r0, float cx1,
                            float cy1, float r1, const float *m6, const apress_pdf_stop *stops, int nstops);
/* The same in the open path (path_begin ... ), which it ends, as path_paint does. */
void apress_pdf_path_radial(apress_pdf *pdf, float cx0, float cy0, float r0, float cx1, float cy1, float r1, const float *m6,
                            const apress_pdf_stop *stops, int nstops, int even_odd);

/* R7: clips what follows (until apress_pdf_restore) to the open path (path_begin ... ; even_odd: W* n, else W n) and
 * ends the path. Call apress_pdf_save before it. */
void apress_pdf_path_clip(apress_pdf *pdf, int even_odd);

/* R7: a blurred box-shadow, smooth: the colour rgba (its alpha the shadow's) at the full of profile[0] over the plateau
 * (x, y, w, h; corners r, NULL: square), falling off with the distance outside it over fade points through the n (2 - 8)
 * values of profile (1 at the plateau's edge to 0 at fade out: an outer shadow; 0 to 1: an inset one, its hole the
 * plateau), the last value beyond. Painted over box (x, y, w, h; NULL: the plateau grown by fade) as one fill under a
 * soft mask whose luminosity group draws the plateau, four strips (axial shadings, /ShadingType 2) and four corners
 * (radial, /ShadingType 3, about each corner's centre), a little over one another so that no seam shows; their shadings
 * written once for every shadow of the same profile. An inset shadow is clipped by the caller (its padding box). */
void apress_pdf_shadow(apress_pdf *pdf, float x, float y, float w, float h, const float r[4], float fade, const float *profile, int n,
                       uint32_t rgba, const float *box);

/* Text on a baseline. Every code point is one glyph (no shaping); the glyphs drawn are added
 * to the subset and the ToUnicode map, so that copying and searching give the text back.
 * A code point the font lacks takes an empty glyph of its own: blank, never a box, and
 * still found by search. Control characters are skipped. Returns the advance. */
float apress_pdf_text(apress_pdf *pdf, int font_id, float x, float baseline_y, const char *utf8, size_t len,
                      float size_pt, uint32_t rgba);

enum { APRESS_PDF_TEXT_BOLD = 1, APRESS_PDF_TEXT_ITALIC = 2 };
typedef struct apress_pdf_text_style {
    int font_id;
    float size;              /* points */
    uint32_t rgba;
    float letter_spacing;    /* added after every glyph but the last, points */
    float word_spacing;      /* added after every U+0020, points */
    int flags;               /* APRESS_PDF_TEXT_BOLD: stroked outline (optical bold);
                                APRESS_PDF_TEXT_ITALIC: slanted 12 degrees */
} apress_pdf_text_style;
/* extra, when not NULL: one value per code point of utf8, added after that glyph (points). Colour glyphs (R5): a
 * glyph of COLR layers is drawn layer by layer in the palette's colours (a layer of index 0xFFFF in the text's),
 * never stroked; a glyph with a PNG picture (CBDT, sbix) as that picture; each in a marked span whose /ActualText
 * is its code point, so that it copies and searches as itself. R6: a glyph with a COLR version 1 paint is drawn from
 * it (gradients as native shadings, the outlines as clips) as a form XObject made once per glyph and colour, at the
 * text's alpha; its version 0 layers only when the paint does not hold together. */
float apress_pdf_text_ex(apress_pdf *pdf, const apress_pdf_text_style *st, float x, float baseline_y, const char *utf8,
                         size_t len, const float *extra);
/* The text that follows turns about its origin: the cosine and sine of the angle, clockwise
 * on the page as seen (y down, like an SVG rotate()); (1, 0) sets it upright again. */
void apress_pdf_text_rotate(apress_pdf *pdf, float cos_a, float sin_a);

/* ---------------------------------------------------------------- images */

/* RGBA8 pixels (straight alpha), stride bytes per row: an RGB image with an alpha soft mask
 * when any pixel is not opaque, both Flate. Returns the image id (>= 0) or -1. */
int apress_pdf_image_rgba(apress_pdf *pdf, const uint8_t *rgba, int w, int h, int stride);
/* A baseline or progressive JPEG passed through as /DCTDecode (its size is read from the
 * SOF marker). Returns the image id or -1. */
int apress_pdf_image_jpeg(apress_pdf *pdf, const uint8_t *jpeg, size_t size);
/* Draws an image into the box, its corners rounded by radius (0: square). */
void apress_pdf_draw_image(apress_pdf *pdf, int img_id, float x, float y, float w, float h, float radius);
/* R6: the same at an opacity (0 - 1), its corners of their own (r: top left, top right, bottom right, bottom left; NULL:
 * square). */
void apress_pdf_draw_image_ex(apress_pdf *pdf, int img_id, float x, float y, float w, float h, const float r[4], float opacity);

/* ---------------------------------------------------------------- outlines and links */

/* A bookmark under parent_id (-1: top level) that opens page_idx at y_pt. Returns its id. */
int apress_pdf_outline_add(apress_pdf *pdf, int parent_id, const char *title_utf8, int page_idx, float y_pt);
/* A clickable box on the open page that goes to target_page at target_y_pt. */
void apress_pdf_link_internal(apress_pdf *pdf, float x, float y, float w, float h, int target_page, float target_y_pt);
/* A clickable box on the open page that opens a URI. */
void apress_pdf_link_uri(apress_pdf *pdf, float x, float y, float w, float h, const char *uri);

#ifdef __cplusplus
}
#endif
#endif /* APRESS_PDF_H */
