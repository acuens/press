/*
 * acuens_press.h - Acuens Press 1.1, a pure C99 publishing engine: Markdown+ books (YAML
 * frontmatter, CJK and Latin text, tables, code, TeX math, vector charts and SVG, cards,
 * columns, footnotes, a table of contents) laid out into pages and written as true vector
 * PDF 1.7, PNG images or a stream of vector primitives for any rasterizer; and (1.1) the same
 * book as a reflowable EPUB 3.3.
 *
 * One public header, apress_ prefix, no platform headers. A document is parsed, laid out and
 * paginated when it is opened; it is then immutable and may be rendered any number of times.
 * Text is UTF-8, file names are UTF-8 on every system, lengths are in points (1/72 inch).
 *
 * MIT License. See LICENSE.
 */
#ifndef ACUENS_PRESS_H
#define ACUENS_PRESS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define APRESS_VERSION "1.1.2"
#define APRESS_SCHEMA "acuens-press/1"

typedef struct apress_doc apress_doc;

typedef struct apress_options {
    const char *theme;            /* "paper", "print" or "dark"; NULL: the frontmatter's, else paper */
    const char *page;             /* "A4", "A5", "Letter", "16:9" or "W x H mm"; NULL: frontmatter, else A4 */
    const char *font_path;        /* body font (.ttf / .ttc); NULL: frontmatter font:, else the system's */
    const char *mono_path;        /* monospace font; NULL: frontmatter mono:, else the system's */
    const uint8_t *font_data;     /* a body font in memory (wins over font_path); must outlive the document */
    size_t font_size;
    const uint8_t *mono_data;     /* a monospace font in memory */
    size_t mono_size;
    int no_system_fonts;          /* 1: never look for fonts on the system (only those given) */
    int deterministic;            /* 1: the same input gives the same PDF bytes (no clock) */
    int64_t timestamp;            /* PDF dates, seconds since 1970 UTC; 0: now (none when deterministic) */
    const char *base_dir;         /* folder of relative image paths; NULL: the Markdown file's */
    /* R5 (appended; a zeroed struct keeps every default) */
    const char *emoji_path;       /* the colour emoji font (COLR / CPAL, CBDT, sbix); NULL: frontmatter emoji_font:, else the system's */
    const char *const *style_paths; /* style sheets (.css) after the frontmatter's style:, in this order */
    int nstyles;
} apress_options;

/* Opens a book: parse, fonts, layout, pagination. NULL on failure, with a message in err. */
apress_doc *apress_open_file(const char *utf8_path, const apress_options *opt, char *err, size_t errcap);
apress_doc *apress_open_memory(const char *markdown, size_t len, const apress_options *opt, char *err, size_t errcap);
void apress_close(apress_doc *doc);

/* ---------------------------------------------------------------- what was laid out */

typedef struct apress_stats {
    int pages;
    float page_w, page_h;
    int blocks, boxes, words;
    double parse_ms, layout_ms;   /* opening: parsing, then fonts, layout and pagination */
    const char *title;            /* UTF-8, never NULL */
    const char *theme;
} apress_stats;
void apress_get_stats(const apress_doc *doc, apress_stats *st);
int apress_page_count(const apress_doc *doc);
void apress_page_size(const apress_doc *doc, int page, float *w, float *h);

typedef struct apress_toc_entry {
    int level;                    /* 1 - 4 */
    const char *title;            /* with its number when headings are numbered */
    const char *id;               /* the anchor, for [text](#id) */
    int page;                     /* 0-based */
    float y;                      /* points from the top of that page */
} apress_toc_entry;
int apress_toc_count(const apress_doc *doc);
const apress_toc_entry *apress_toc_get(const apress_doc *doc, int i);

/* lint messages: malformed math, unknown anchors, missing glyphs, images that cannot be read... */
int apress_warning_count(const apress_doc *doc);
const char *apress_warning_get(const apress_doc *doc, int i);

typedef struct apress_font_info {
    const char *role;             /* "body", "mono" or "fallback" */
    const char *family;
    const char *path;             /* "" for a font given in memory */
    size_t file_bytes;            /* the font file */
    size_t subset_bytes;          /* the TrueType subset of the last PDF built (0 before, or unused) */
    size_t embedded_bytes;        /* its compressed stream in that PDF */
    int glyphs;                   /* glyphs in that subset */
} apress_font_info;
int apress_font_count(const apress_doc *doc);
const apress_font_info *apress_font_get(const apress_doc *doc, int i);

/* ---------------------------------------------------------------- output */

/* The PDF 1.7 of the document; *out is freed with apress_free. Returns 0 on success. */
int apress_build_pdf(apress_doc *doc, uint8_t **out, size_t *size);
int apress_write_pdf(apress_doc *doc, const char *utf8_path);
/* 1.1: EPUB 3.3 output options (a zeroed struct keeps every default). */
typedef struct apress_epub_opts {
    int embed_fonts;              /* 1: embed subsetted TrueType fonts + @font-face rules; 0 (default): reader/system fonts */
    int no_cover;                 /* 1: omit cover image & cover.xhtml; 0 (default): include cover when available */
    const char *identifier;       /* dc:identifier (ISBN / UUID / URI); NULL: frontmatter, else deterministic urn:acuens:press:<hex> */
    const char *publisher;        /* dc:publisher; NULL: frontmatter or omitted */
    const char *rights;           /* dc:rights; NULL: frontmatter or omitted */
} apress_epub_opts;

/* Builds a standards-compliant EPUB 3.3 container (.epub ZIP) in memory; *out is freed with apress_free.
 * Returns 0 on success, -1 on failure. opts may be NULL (every default). The same book, options and
 * timestamp give the same bytes when the document was opened with deterministic set. */
int apress_build_epub(apress_doc *doc, const apress_epub_opts *opts, uint8_t **out, size_t *size);
int apress_write_epub(apress_doc *doc, const apress_epub_opts *opts, const char *utf8_path);

/* Page page as RGBA8 pixels at scale pixels per point (scale 1: 72 dpi), the page's size times scale rounded down (every
 * pixel inside the page); free with apress_free. */
int apress_render_rgba(apress_doc *doc, int page, float scale, uint8_t **rgba, int *w, int *h);
/* The same as a PNG file in memory, at dpi dots per inch. */
int apress_render_png(apress_doc *doc, int page, float dpi, uint8_t **png, size_t *size);

/* The page as vector primitives in pixels (points x scale), every curve flattened and every glyph
 * an outline: what a rasterizer of its own needs (the studio feeds acuens/ui's display list
 * with it; apress_render_rgba feeds the engine's own scanline rasterizer). */
#define APRESS_PT_MOVE 3.0e38f    /* a point whose x is APRESS_PT_MOVE starts a new subpath */
typedef struct apress_pt {
    float x, y;
} apress_pt;
typedef struct apress_sink {
    void *user;
    /* a filled outline, non-zero winding (glyph runs and filled paths) */
    void (*fill)(void *user, const apress_pt *pts, int n, uint32_t rgba);
    /* a stroked polyline of width w */
    void (*stroke)(void *user, const apress_pt *pts, int n, float w, uint32_t rgba, int closed);
    /* a rectangle with round corners, filled and / or stroked (stroke centred on the edge) */
    void (*rect)(void *user, float x, float y, float w, float h, float radius, uint32_t fill, uint32_t stroke, float sw);
    /* RGBA8 pixels (straight alpha) drawn into the box; they stay valid until the document is drawn
     * again or closed (R7: what a clip of round corners or of a path holds comes as such a picture) */
    void (*image)(void *user, const uint8_t *rgba, int iw, int ih, int stride, float x, float y, float w, float h, float radius);
    /* the clip rectangle of what follows; w <= 0: no clip */
    void (*clip)(void *user, float x, float y, float w, float h);
} apress_sink;
int apress_render_sink(apress_doc *doc, int page, float scale, const apress_sink *sink);

void apress_free(void *p);
const char *apress_version(void);

/* The font the engine would choose on this system: role 0 body (LXGW WenKai GB Screen first),
 * 1 monospace (LXGW WenKai Mono GB Screen first). Returns 0 and the path, -1 when none. */
int apress_find_font(int role, char *path, size_t cap);

/* The engine's own checks (Deflate, TrueType, PDF, parser, math, charts, layout, 1.1: an EPUB
 * built, inflated and read back as XML) on built-in inputs; a line of results in report. Returns 0
 * when all pass. */
int apress_selftest(char *report, size_t cap);

#ifdef __cplusplus
}
#endif
#endif /* ACUENS_PRESS_H */
