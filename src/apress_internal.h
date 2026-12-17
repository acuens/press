/*
 * apress_internal.h - the engine's own structures, shared by its modules (no platform header).
 *
 *   apress_parse.c   the arena, lint messages, frontmatter, the Markdown+ blocks and inlines,
 *                    code tokens
 *   apress_math.c    sqrt / sin / cos / atan2 / log / exp without libm; TeX math boxes
 *   apress_chart.c   declarative charts and the SVG subset, as vector items
 *   apress_flow.c    themes, fonts and fallback, measurement, line breaking (CJK rules and
 *                    spacing), the blocks as boxes, pagination, the table of contents, the API
 *   apress_render.c  the Page Display Tree to PDF (apress_pdf), to pixels (a scanline
 *                    rasterizer of its own) and to any apress_sink
 *   apress_os.c      files (UTF-8 names everywhere), memory maps, clocks, the system's fonts
 *   apress_epub.c    1.1: the laid-out book as EPUB 3.3 (OCF ZIP, package, navigation, XHTML, SVG, sheets, fonts)
 *
 * Direction of the dependencies: the engine uses the PDF boundary (apress_pdf.h, apress_core.h),
 * never the reverse.
 */
#ifndef APRESS_INTERNAL_H
#define APRESS_INTERNAL_H

#include "acuens_press.h"
#include "apress_core.h"
#include "apress_pdf.h"

#include <stddef.h>
#include <stdint.h>

#define AP_MIN(a, b) ((a) < (b) ? (a) : (b))
#define AP_MAX(a, b) ((a) > (b) ? (a) : (b))
#define AP_PI 3.14159265358979f
#define AP_MM 2.8346457f          /* points per millimetre */

/* ---------------------------------------------------------------- math without libm */

float apress_sqrtf(float x);
float apress_sinf(float x);
float apress_cosf(float x);
float apress_atan2f(float y, float x);
float apress_logf(float x);       /* natural */
float apress_expf(float x);
float apress_floorf(float x);
float apress_ceilf(float x);
float apress_fabsf(float x);
double apress_pow10(int e);       /* 10^e, exact for |e| <= 22 */
/* a number as text with at most 'decimals' digits after the point (trailing zeros trimmed) */
int apress_fmt_num(char *out, size_t cap, double v, int decimals);

/* ---------------------------------------------------------------- arena and messages */

typedef struct apress_chunk apress_chunk;
typedef struct apress_arena {
    apress_chunk *head;
    size_t total;
    int oom;
} apress_arena;
void *apress_alloc(apress_arena *a, size_t n);                 /* zeroed, 8-aligned; NULL (and oom) when out of memory */
char *apress_strndup(apress_arena *a, const char *s, size_t n);
void apress_arena_free(apress_arena *a);

void apress_warn(apress_doc *d, int line, const char *fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 3, 4)))
#endif
    ;

/* ---------------------------------------------------------------- the parsed book */

enum { IL_TEXT, IL_CODE, IL_MATH, IL_BREAK, IL_FNREF };
enum { ST_BOLD = 1, ST_ITALIC = 2, ST_STRIKE = 4, ST_HL = 8, ST_LINK = 16, ST_PILL = 32, ST_SPAN = 64, ST_COLOR = 128, ST_STRONG = 256 };
/* ST_STRONG (R6): bold the book asked for (**text**), told apart from a capsule's: in a book with style sheets a strong element, whatever span it is in */

typedef struct apress_inline {
    struct apress_inline *next;
    int kind, style;
    const char *s;
    int len;
    const char *href;          /* ST_LINK: "#anchor" or a URI */
    int fn;                    /* IL_FNREF: the footnote's number */
    uint32_t color;            /* ST_PILL: the colour of an ==@teal:text== capsule; ST_COLOR: [text]{#B91C1C} */
    const char *cls;           /* ST_SPAN: [text]{.a .b}: its classes, " a b " */
    const void *span;          /* the span it belongs to (one for all its pieces) */
    const char *acls, *aid;    /* R7: [text](href){.a #id}: the link's (its a element's) classes " a b " and id */
} apress_inline;

enum {
    BK_PARA, BK_HEADING, BK_LIST, BK_ITEM, BK_QUOTE, BK_CODE, BK_TABLE, BK_HR, BK_PAGEBREAK, BK_TOC, BK_MATH, BK_DIV, BK_IMAGE
};
enum {
    DV_NOTE, DV_TIP, DV_IMPORTANT, DV_WARNING, DV_CAUTION, DV_CARD, DV_COLUMNS, DV_COL, DV_FIGURE, DV_SVG, DV_CHART, DV_COVER,
    DV_BANNER, DV_GOAL, DV_TOC, DV_STYLE, DV_DIV, DV_OTHER
};

typedef struct apress_block {
    struct apress_block *next, *child;
    int kind, sub, level, line;
    int ordered, start, task;  /* lists: ordered, first number; items: -1 or a task box 0 / 1 */
    apress_inline *in;             /* paragraph, heading, list item text */
    const char *text;          /* code, math, chart / svg source, a div's argument */
    int len;
    const char *lang;          /* code language */
    const char *id;            /* heading anchor */
    int notoc;                 /* a heading marked {.notoc}: out of the contents and the outline */
    const char *tag;           /* math: \tag{...} */
    float weight;              /* ::: col weight */
    int ncols, nrows;          /* tables: rows include the header */
    int *align;                /* 0 left, 1 centre, 2 right */
    apress_inline **cells;
    const char *src, *alt;     /* images */
    const char *cls;           /* R5: its classes, " a b " ({.a .b}, ::: name .a .b); NULL: none */
    const char *css_id;        /* its #id for the style sheets (a heading's is id) */
    const char *widths;        /* a table's widths=18,22,30,30 */
    const char *href;          /* R7: ::: a href=#ch1 (any container's href=): the whole block a link */
} apress_block;

typedef struct apress_footnote {
    const char *id;
    apress_inline *in;
    int number;                /* 1.. in the order of the first reference, 0: never referenced */
    int line;
} apress_footnote;

typedef struct apress_meta {
    const char *title, *subtitle, *author, *date, *page, *margin, *theme, *header, *footer, *font, *mono, *lang;
    /* design tokens (R3): colours, and the styles of code, headings, tables, figures and contents */
    const char *primary, *accent, *page_bg, *card_bg, *ink, *ink2, *line, *code_theme, *heading_style, *table_style, *figure_frame,
        *toc_depth, *toc_style, *strong_mark;
    /* R4: the stroke of synthetic bold, the type size and leading, the density, the contents' subtitle */
    const char *font_synthesis, *font_size, *line_height, *density, *toc_subtitle;
    /* R5: the colour emoji font; the style sheets (one or more paths, by commas or spaces) */
    const char *emoji_font, *style;
    /* 1.1: the publishing metadata of the EPUB (dc:identifier, dc:publisher, dc:rights, dc:description) and its cover picture
     * (a PNG or JPEG file, before a ::: cover drawn as one); the PDF reads none of them */
    const char *identifier, *publisher, *rights, *description, *cover_image;
    int toc, number_headings, equation_numbers; /* -1: not set */
} apress_meta;

typedef struct apress_source {
    apress_meta meta;
    apress_block *blocks;
    apress_footnote *fns;
    int nfns;
    int nblocks;
} apress_source;

int apress_parse(apress_doc *d, const char *src, size_t len, apress_source *out);
/* the token classes of one line of code: 0 plain, 1 keyword, 2 string, 3 comment, 4 number,
 * 5 type / builtin, 6 punctuation; *state carries block comments and strings across lines */
enum { TK_PLAIN, TK_KEYWORD, TK_STRING, TK_COMMENT, TK_NUMBER, TK_TYPE, TK_PUNCT };
void apress_code_tokens(const char *lang, const char *s, int len, int *state, uint8_t *cls);
/* the index of s (n bytes) in " a b c " (words between spaces), or -1; ci: s's capitals fold */
int apress_word_index(const char *list, const char *s, int n, int ci);
/* FNV-1a of a C string (the slugs' and the anchors' hashes) */
unsigned apress_hash(const char *s);
/* a colour: #rgb, #rrggbb, #rrggbbaa, rgb(r, g, b) or rgba(r, g, b, a) as 0xRRGGBBAA; -1 when it is none of them */
int apress_color(const char *s, int n, uint32_t *out);
/* one colour or two (a gradient: "#a,#b" or "#a #b"): their count, 0 when not colours */
int apress_colors(const char *s, int n, uint32_t *c0, uint32_t *c1);

/* ---------------------------------------------------------------- the Page Display Tree */

enum { IT_RECT, IT_LINE, IT_PATH, IT_TEXT, IT_IMAGE, IT_CLIP, IT_UNCLIP, IT_LINK };
enum { IF_BOLD = 1, IF_ITALIC = 2, IF_ROUND = 4, IF_EVENODD = 8, IF_PATH = 16 }; /* IF_PATH (R7): an IT_CLIP of a path */

/* a rectangle's two-colour gradient: from fill to fill2, left to right, top to bottom or diagonal */
enum { GR_NONE, GR_H, GR_V, GR_D };

/* R5: the decoration of an IT_RECT (or the shape of an IT_CLIP): corners of their own and a gradient of up to 8 stops
 * along any axis (CSS linear-gradient), the axis counted from the item's top left */
typedef struct apress_deco {
    float r[4];                /* corner radii: top left, top right, bottom right, bottom left */
    float gx0, gy0, gx1, gy1;
    int nstops;                /* 0: the item's fill */
    apress_pdf_stop stops[8];
    /* R6: a radial gradient (CSS radial-gradient(), SVG <radialGradient>): the circles rc (x0 y0 r0 x1 y1 r1) in its
     * own space, which m takes into the item's (from its x, y: x' = m0 x + m2 y + m4, y' = m1 x + m3 y + m5) */
    int radial;
    float rc[6], m[6];
    /* R7: a box-shadow, blurred (1 outer, 2 inset): the item its plateau (r its corners), rc[0] the fade, the stops' alphas
     * its profile out from the plateau, the item's fill its colour; inset: m[0 - 3] the box it covers (from the item's top
     * left). R7 too: an IT_CLIP of a path (flags IF_PATH): its u.path */
    int shadow;
} apress_deco;

typedef struct apress_item {
    uint8_t kind, flags, font, grad; /* grad: GR_* of an IT_RECT (with fill2) */
    float x, y, w, h;          /* box; IT_TEXT: x, baseline y; IT_LINE: x0 y0 x1 y1 */
    float a, b, c;             /* RECT: radius, stroke width; LINE and PATH: width, dash on, dash off; TEXT: size, angle (radians);
                                  IMAGE: radius, -, its transparency (R6: 1 - opacity, 0 opaque) */
    uint32_t fill, stroke;     /* TEXT: fill */
    uint32_t fill2;            /* RECT: the gradient's second colour */
    union {
        struct {
            const char *s;
            int len;
            const float *extra; /* per code point, may be NULL */
        } text;
        struct {
            const uint8_t *ops; /* 'M' 'L' 'C' 'Z' */
            const float *pts;
            int nops;
            const struct apress_deco *deco; /* R5: a gradient fill (SVG's url(#id)), its axis from (x, y); NULL: fill */
        } path;
        int img;
        const char *href;       /* IT_LINK: "#anchor" or a URI */
        const apress_deco *deco; /* IT_RECT, IT_CLIP (R5): corners, a gradient; NULL: none */
    } u;
} apress_item;

typedef struct apress_ivec {
    apress_item *p;
    int n, cap;
    int oom;
} apress_ivec;
apress_item *apress_iv_add(apress_ivec *v, int kind);
apress_item *apress_add_rect(apress_ivec *v, float x, float y, float w, float h, float r, uint32_t fill);
apress_item *apress_add_line(apress_ivec *v, float x0, float y0, float x1, float y1, float width, uint32_t color);
void apress_iv_free(apress_ivec *v);
/* translates every item of v from index 'from' on */
void apress_iv_shift(apress_ivec *v, int from, float dx, float dy);
void apress_iv_move(apress_ivec *v, int i0, int i1, float dx, float dy); /* the items [i0, i1) only */
/* R7: an item whose u.path holds its own points (moved with it): a path, a clip of a path */
#define AP_PATHED(it) ((it)->kind == IT_PATH || ((it)->kind == IT_CLIP && ((it)->flags & IF_PATH)))
void apress_render_tmp_free(apress_doc *d); /* R7: the pictures kept for a sink, freed */

typedef struct apress_pathb {
    uint8_t *ops;
    float *pts;
    int nops, npts, cops, cpts;
    int oom;
} apress_pathb;
void apress_pb_move(apress_pathb *b, float x, float y);
void apress_pb_line(apress_pathb *b, float x, float y);
void apress_pb_cubic(apress_pathb *b, float x1, float y1, float x2, float y2, float x, float y);
void apress_pb_close(apress_pathb *b);
void apress_pb_rrect(apress_pathb *b, float x, float y, float w, float h, float r);
void apress_pb_rrect4(apress_pathb *b, float x, float y, float w, float h, const float *r4, int rev); /* corners of their own (R5); rev: anticlockwise */
void apress_pb_ellipse(apress_pathb *b, float cx, float cy, float rx, float ry);
/* the path as an IT_PATH item of v (copied into the document's arena); resets b */
apress_item *apress_pb_commit(apress_doc *d, apress_ivec *v, apress_pathb *b, uint32_t fill, uint32_t stroke, float sw, int flags);
void apress_pb_free(apress_pathb *b);

/* ---------------------------------------------------------------- themes and fonts */

typedef struct apress_theme {
    const char *name;
    int dark, paint_page;
    uint32_t page, card, ink, ink2, muted, line, accent, green, red, hl, link;
    uint32_t note, tip, important, warning, caution;
    uint32_t code_bg, code_ink, kw, str, com, num, typ;
    uint32_t primary;          /* the book's brand colour: solid table heads, banners (default: ink) */
} apress_theme;
const apress_theme *apress_theme_get(const char *name); /* NULL: unknown */

enum { ROLE_BODY = 0, ROLE_MONO = 1, ROLE_EMOJI = 3 };
/* the fonts' slots: 0 body, 1 monospace, 2 - 11 the system's fallbacks (opened when first needed), 12 the colour emoji
 * font, 13 - 44 the faces of the style sheets' @font-face (R7: 32 of them) */
#define AP_MAX_FONTS 45
#define AP_FB_END 12
#define AP_EMOJI 12
#define AP_FACE0 13

typedef struct apress_font {
    apress_ttf *ttf;
    const uint8_t *data;
    size_t size;
    void *map;                 /* the platform mapping (apress_os.c) */
    int role;                  /* ROLE_BODY, ROLE_MONO, 2: fallback */
    int state;                 /* fallbacks: 0 not opened yet, 1 open, -1 unusable */
    char path[512];
    int face;
    float upem, asc, desc;     /* font units */
    int pdf_id;
    apress_font_info info;
} apress_font;

/* the font that draws cp: the role's own font when it has the glyph, else the first fallback
 * that has it (opened on demand), else the role's font (an empty glyph, and a warning) */
int apress_font_for(apress_doc *d, uint32_t cp, int role);
/* the same with the code point after cp: an emoji (U+FE0F after it, or one shown as an emoji by default and not
 * followed by U+FE0E) the colour emoji font draws in colour goes to that font, ahead of every other */
int apress_font_pick(apress_doc *d, uint32_t cp, uint32_t next, int role);
/* the code points shown as emoji when nothing says otherwise (Emoji_Presentation) */
int apress_is_emoji_presentation(uint32_t cp);
int apress_font_has(apress_doc *d, int font, uint32_t cp);
/* the ink of cp's glyph above and below the baseline at size (points, >= 0); 0 when it has none */
int apress_glyph_extent(apress_doc *d, int font, uint32_t cp, float size, float *asc, float *desc);
float apress_advance(apress_doc *d, int font, uint32_t cp, float size);
float apress_measure(apress_doc *d, const char *s, int len, float size, int role);
/* text items for s at (x, baseline), split by font where fallbacks are needed; returns the advance */
float apress_text(apress_doc *d, apress_ivec *v, float x, float baseline, const char *s, int len, float size, uint32_t color, int role,
              int flags);
/* ascent and descent (points, both > 0) of the role's font at size */
void apress_font_extent(apress_doc *d, int role, float size, float *asc, float *desc);

/* ---------------------------------------------------------------- math, charts, SVG */

typedef struct apress_mbox {
    float w, asc, desc;        /* asc, desc > 0 */
    apress_item *items;            /* relative to (0, baseline) */
    int n;
} apress_mbox;
/* lays out TeX at size; display: the display style. Returns 0; -1 when the source was not valid
 * TeX and was set as plain text instead (a warning names the line). */
int apress_math(apress_doc *d, const char *tex, int len, float size, int display, uint32_t color, int line, apress_mbox *out);

/* a ::: chart block in width; items appended to v from (0, 0); *h the height used */
int apress_chart(apress_doc *d, const char *src, int len, float width, apress_ivec *v, float *h, int line);
/* a ::: svg block: arg holds "viewbox=W H" (or W H), fitted to width */
int apress_svg(apress_doc *d, const char *src, int len, const char *arg, float width, apress_ivec *v, float *h, int line);
/* 1.1: an SVG colour as ::: svg reads it (#hex, rgb(), the theme's names: ink, accent ...): 0xRRGGBBAA, *ok 0 when none */
uint32_t apress_svg_color(const apress_doc *d, const char *s, int n, int *ok);
/* ---------------------------------------------------------------- the print CSS layer (apress_css.c) */

/* a length: pt points plus pct per cent of the containing block (calc() keeps both); set 0: not given; a: auto */
typedef struct css_len {
    float pt, pct;
    uint8_t set, a;
} css_len;
#define CSS_LEN(l, ref) ((l).pt + (l).pct * (ref) / 100.0f)

/* a linear-gradient(): its angle (degrees, CSS's: 0 up, 90 right) or a corner (1 - 4: top right, bottom right, bottom
 * left, top left: the angle from the box), its stops (positions in per cent, or -1 to be spread) */
typedef struct css_grad {
    float angle;
    int corner, n;
    float pos[8];
    uint32_t col[8];
    /* R6: stops placed by a length (points, with pos); radial-gradient(): its shape (circle), its size (0 farthest-corner,
     * 1 closest-side, 2 closest-corner, 3 farthest-side, 4 the radii rx ry), its centre (at: per cents or lengths) */
    float post[8];
    int radial, circle, size;
    css_len rx, ry, cx, cy;
} css_grad;

typedef struct css_shadow { /* box-shadow: up to four, the first on top */
    int n;
    struct {
        float x, y, blur, spread;
        uint32_t color;
        int inset;
    } s[4];
} css_shadow;

typedef struct css_tracks { /* grid-template-columns: n tracks, each fr (> 0) or a length */
    int n;
    float fr[12];
    css_len len[12];
} css_tracks;

typedef struct css_var css_var;

/* the computed style of an element; the inherited properties first (copied from the parent at once) */
typedef struct css_style {  /* (the fields of one property side by side: inherit and initial copy them at once) */
    float size, letter;        /* font-size (pt); letter-spacing (pt) */
    uint32_t color;
    float lead;                /* line-height: a factor, or a length (pt) when lead_pt */
    uint8_t lead_pt, italic, align, transform, nowrap, list, tabular, nosynth;
    short weight;
    signed char face;          /* its fonts as a role: 0 body, 1 monospace, R7: AP_COMBO0 + k (@font-face faces, apress_combo) */
    struct {
        const char *s;
        int n;
    } fam;                     /* R7: font-family as written: matched against the faces once its weight and style are known */
    const css_var *vars;       /* custom properties in effect */
    css_len indent;            /* R6: text-indent (a length, or per cent of the containing block's width) */
    /* not inherited */
    uint8_t display, overflow, flexdir, wrap, justify, items, self, bbefore, bafter, binside, valign, deco, fixed, pos, bsz;
    uint8_t bs[4];             /* border styles: 0 none, 1 solid, 2 dashed, 3 dotted */
    float bw[4];               /* border widths (pt): top right bottom left */
    uint32_t bc[4];
    float r[4];                /* corner radii (pt): tl tr br bl */
    uint32_t bg;
    const css_grad *grad;
    css_len w, h, minw, maxw, minh, maxh, m[4], p[4], gapr, gapc, basis, top, left, right, bottom;
    float grow, shrink, opacity;
    const css_tracks *tracks;
    const char *page;          /* page: the name of its pages */
    const char *content;       /* ::before / ::after / ::marker: the text */
    int contentl;
    /* R6 */
    const css_shadow *shadow;  /* box-shadow */
    uint8_t floatv, clear, span, bgrep; /* float: 1 left 2 right; clear: 1 left 2 right 3 both; column-span: all;
                                   background-repeat: 0 repeat, 1 no-repeat, 2 repeat-x, 3 repeat-y */
    short z;                   /* z-index (auto: 0) */
    int ncols;                 /* column-count (0: auto), then column-width */
    css_len colw;
    float crw;                 /* column-rule: width, style (as a border's), colour */
    uint8_t crs;
    uint32_t crc;
    int bgimg;                 /* background-image: url(): the image + 1 (0: none) */
    uint8_t bgsz;              /* background-size: 0 auto, 1 cover, 2 contain, 3 lengths (bgw bgh, auto when unset) */
    css_len bgw, bgh, bgx, bgy; /* ... and background-position (0 % 0 % when unset) */
    uint32_t decl;             /* which of the CSSD_* were declared for the element itself */
} css_style;
enum { CSSD_COLOR = 1, CSSD_ALIGN = 2 };
enum { CD_BLOCK, CD_INLINE, CD_IBLOCK, CD_FLEX, CD_GRID, CD_TABLE, CD_THG, CD_NONE, CD_LISTITEM };

/* an element of the book as CSS sees it: its tag, id and classes (" a b "), its parent and the sibling before it */
typedef struct css_node {
    const char *tag, *id, *cls;
    const struct css_node *parent, *prev;
    int index, count;          /* its place among its parent's children (from 1), their number */
    const css_style *st;
} css_node;

/* an @font-face's file opened into the font slot slot (13 - 44): the slot to use (0 or 1, or an @font-face's slot opened
 * already, when it is the same file: one subset), -1 when it cannot be used (apress_flow.c) */
int apress_font_face(apress_doc *d, const char *path, int slot);
int apress_css_load(apress_doc *d);  /* the book's style sheets (frontmatter style:, --style, ::: style): 0, -1 none */
void apress_css_free(apress_doc *d);
const css_style *apress_css_style(apress_doc *d, css_node *n, int pseudo); /* pseudo: 0, 1 ::marker, 2 ::before, 3 ::after */
const css_style *apress_css_root(apress_doc *d);
/* the CSS gradient's axis for a box of w x h: from (x0, y0) to (x1, y1) from its top left, and its stops */
void apress_css_grad_axis(const css_grad *g, float w, float h, apress_deco *out);
/* a margin box of the page named name (NULL: the default page; first: the book's first page): its text with counter(page)
 * and counter(pages) filled in, its style; 0 when it has none. box: 0 top-left, 1 top-center, 2 top-right, 3 bottom-left,
 * 4 bottom-center, 5 bottom-right */
int apress_css_page_box(apress_doc *d, const char *name, int box, int page, int pages, char *text, int cap, css_style *st);
/* the margins of the page named name (top right bottom left, pt): 0, -1 when the sheets give none */
int apress_css_page_margins(apress_doc *d, const char *name, float *m);
/* R6: the same for page page (0-based): its :first, :left (even) and :right (odd, the first among them) rules too */
int apress_css_page_margins_at(apress_doc *d, const char *name, int page, float *m);
/* R7: 1 when the book's style sheets have an @page rule of their own (the page theirs: no built-in header or footer) */
int apress_css_has_page(const apress_doc *d);
/* 1.1, the EPUB's author.css and fonts.css: the i-th sheet the book read (frontmatter style:, --style, ::: style, in that
 * order; comments out), its folder; the i-th @font-face (its family, the slot of its file (-1: none), its weights and style).
 * 0, or -1 past the last */
int apress_css_sheet(const apress_doc *d, int i, const char **text, int *len, const char **dir);
int apress_css_face_at(const apress_doc *d, int i, const char **family, int *fl, int *slot, int *wmin, int *wmax, int *italic);

/* R5, the style sheets for SVG (apress_css.c): a presentation property of an SVG element by its class (0: none); var(--x)
 * in *v expanded in place (a copy in the arena); a CSS colour (#hex, rgb(), rgba(), names, transparent), *ok 0 when not one;
 * the colour (currentColor) and fill an SVG starts with in its place in the book */
int apress_css_svg_prop(apress_doc *d, const char *s, const char *e, const char *name, const char **v, int *vl);
void apress_css_expand(apress_doc *d, const char **v, int *vl);
uint32_t apress_css_color(apress_doc *d, const char *s, int n, int *ok);
void apress_css_svg_root(apress_doc *d, uint32_t *color);
/* inline Markdown of a string met at layout (a cover's subtitle and pills), in the document's arena */
apress_inline *apress_parse_inline(apress_doc *d, const char *s, int len);

/* ---------------------------------------------------------------- boxes, frames, pages */

enum { FB_KEEP_NEXT = 1, FB_NO_BREAK_BEFORE = 2, FB_PAGE_BEFORE = 4, FB_PAGE_AFTER = 8, FB_COVER = 16, FB_SPACER = 32, FB_TOC = 64 };
#define AP_MAX_NEST 12

/* R6: an element of position: absolute, laid out apart: its items (from its own top left), where they go from its
 * containing block's padding box (a frame's: from the frame's left and top on its first page) or from the page's content
 * box (page: y from the top of the content; else from its anchor box's top), its z-index and its place in the book */
typedef struct apress_abs {
    struct apress_abs *next;
    apress_item *items;
    int n, z, seq, page;
    float x, y;
} apress_abs;

typedef struct apress_box {
    float h, space;            /* height; space above, dropped at the top of a page */
    int flags;
    apress_item *items;            /* relative to (content left, box top) */
    int nitems;
    int frames[AP_MAX_NEST];   /* the frames it lies in, outermost first */
    int nframes;
    struct apress_box *repeat;     /* a table row: the header row to repeat on a new page */
    int *fns;                  /* footnotes referenced */
    int nfns;
    const char *anchor;        /* an anchor defined here (heading, figure, equation) */
    float anchor_y;
    int toc;                   /* the table of contents entry this box draws, -1 */
    int heading;               /* 1 - 4 for a heading's box, else 0 */
    const char *heading_text;
    const char *pname;         /* the style sheets' page: its name (CSS page:), NULL the default page */
    float lx, nat;             /* R6: a line of text: its start and natural width (0: not a line) */
    float reach;               /* R6: how far its items go below its top (a float's box: its height is 0) */
    apress_abs *abs;           /* R6: absolutely positioned elements anchored here (no positioned ancestor) */
} apress_box;

enum { FR_CARD, FR_CALLOUT, FR_CODE, FR_QUOTE, FR_FIGURE, FR_CSS };
typedef struct apress_frame {
    int kind;
    float x, w;                /* relative to the content's left edge */
    uint32_t fill, stroke, bar, fill2, top; /* fill2: a gradient (grad); top: a bar along the top edge */
    uint8_t grad;
    float radius, stroke_w, bar_w, pad;
    int keep;                  /* kept on one page when it fits on one */
    int first, last;           /* its boxes */
    float total;               /* height of its boxes, spaces included */
    const char *label;         /* a code block's language */
    const struct css_style *cs; /* FR_CSS: the element's style (its ground, borders, corners) */
    float tr;                  /* R6: 1 - the opacity it is drawn at (its element's and its ancestors') */
    apress_abs *abs;           /* R6: the absolutely positioned elements whose containing block it is */
    const char *href;          /* R7: ::: a href=...: the frame a link wherever it is drawn */
} apress_frame;

typedef struct apress_place {
    apress_box *box;
    float x, y;                /* the box's top-left on the page */
} apress_place;

typedef struct apress_page {
    apress_place *pl;
    int npl;
    const char *pname;         /* the style sheets' page name of its boxes */
    apress_item *under, *over;     /* drawn before the boxes (page, frames) and after (header, footer, notes) */
    int nunder, nover;
    int cover;
    const char *chapter;
    apress_item *clips;        /* R7: the clips of the overflow: hidden frames on it (their padding boxes), by frame: */
    int *clipk, nclips;        /* walk_page draws each box's items within those of the frames it is in */
} apress_page;

typedef struct apress_anchor {
    const char *id;
    int page;
    float y;
} apress_anchor;
/* the anchor of an id (after layout), or NULL */
const apress_anchor *apress_anchor_find(const apress_doc *d, const char *id);

typedef struct apress_image {
    const char *path;
    uint8_t *rgba;             /* PNG decoded */
    uint8_t *jpeg;             /* JPEG passed through */
    size_t jpeg_size;
    int w, h;
    int pdf_id;
} apress_image;

/* ---------------------------------------------------------------- 1.1: EPUB (apress_epub.c) */

/* the PDF's /Creator: the version of the page layout, which 1.1 left as it was (its PDFs are 1.0.0's to the byte) */
#define APRESS_PDF_CREATOR "acuens-press 1.0.0"

/* what the last EPUB built held (--json): its chapters, pictures (the cover with them), SVG drawings, ZIP entries, the
 * fonts embedded (subsets: role body, mono or face), the time it took */
typedef struct apress_epub_info {
    int chapters, images, svgs, entries, nfonts;
    double ms;
    apress_font_info fonts[16];
} apress_epub_info;
/* the container checked: the mimetype first (stored, its text at offset 38), every entry inflated to its size and CRC-32,
 * clean relative names, every .xml .opf .ncx .xhtml well-formed XML. The number of entries, or -1 and why */
int apress_epub_check(const uint8_t *epub, size_t n, char *why, size_t cap);

/* ---------------------------------------------------------------- the document */

/* R7: the fonts of a style's font-family as a role of its own (AP_COMBO0 + k): its first face (an @font-face's slot, or
 * the body's or monospace font's when the face is their file), a second face for what the first lacks (font-family:
 * 'Latin', 'CJK'; -1 none), the bold and italic each face has of its own (IF_BOLD, IF_ITALIC: no synthetic stroke or
 * slant over them), the kind the rest falls back to (1 monospace) */
#define AP_COMBO0 64
#define AP_MAX_COMBO 63
typedef struct apress_combo {
    signed char prim, fb;
    uint8_t nat, fbnat, mono;
} apress_combo;

struct apress_doc {
    apress_arena A;
    /* (first: what the engine reads most, at offsets of one byte: a smaller program) */
    const apress_theme *th;    /* the theme in use: theme_store, or dark_store / code_store for a while */
    struct apress_cssdb *css;  /* the style sheets (apress_css.c); NULL: none, the book as before */
    apress_page *pages;
    apress_frame *frames;
    apress_image *images;
    apress_toc_entry *toc;
    apress_box **boxes;
    float pw, ph, ml, mr, mt, mb, cw, ch, base;
    int ntoc, nfonts, npages;
    apress_options opt;
    apress_source src;
    char *text;                /* the Markdown, owned */
    size_t text_len;
    const char *base_dir;
    apress_theme theme_store;  /* the book's theme: a built-in one with the frontmatter's tokens */
    apress_theme code_store;   /* theme_store with the dark code colours (code_theme: dark) */
    apress_theme dark_store;   /* a dark card in a light book (::: card dark=true) */
    int toc_depth, toc_pill, heading_bar, table_solid, figure_frame, strong_mark, code_dark;
    int nosynth, compact, toc_tag; /* R4: font_synthesis: none; density: compact; toc_style: tag */
    int emoji_state;           /* the colour emoji font: 0 not looked for yet, 1 open, -1 none */
    const struct css_style *svg_cs; /* the ::: svg element's style while it is drawn: its custom properties, its colour */
    uint32_t mark_rgb;         /* strong_mark: #rrggbb (0: the accent) */
    const char *lang;          /* "zh" or "en": captions, labels */
    apress_font fonts[AP_MAX_FONTS];
    apress_combo combo[AP_MAX_COMBO]; /* R7: the style sheets' font roles */
    int ncombo;
    int fallbacks_listed;
    int nboxes, cboxes;
    int nframes, cframes;
    int cpages;
    int ctoc;
    int *toc_box;              /* the box of each entry's line in the printed contents, -1 */
    struct apress_pic *pics;   /* colour emoji pictures decoded for the sinks (arena) */
    void *rtmp;                /* R7: pictures of shaped clips given to a sink, kept to the next drawing (apress_render.c) */
    int *ahash, ahcap;         /* the anchors' index (resolve) */
    apress_anchor *anchors;
    int nanchors, canchors;
    int nimages, cimages;
    apress_box **fnbox;            /* footnote boxes, by number - 1 */
    int nfnbox;
    char **warn;
    int nwarn, cwarn;
    uint32_t missing[64];      /* code points reported as missing (first 64) */
    int nmissing;
    int figures, equations, words;
    int nabs;                  /* R6: absolutely positioned elements laid out (their order) */
    double parse_ms, layout_ms;
    int oom;
    apress_epub_info epub;     /* 1.1: the last EPUB built */
};

int apress_layout(apress_doc *d);  /* fonts, boxes, pagination, contents (apress_flow.c) */
int apress_image_load(apress_doc *d, const char *path, int line); /* index into d->images, -1 */
/* R6: the same with a relative path under dir (a style sheet's folder; NULL: the book's), files of at most max bytes */
int apress_image_load_from(apress_doc *d, const char *path, const char *dir, size_t max, int line);
const char *apress_label(apress_doc *d, int which); /* localized labels (apress_flow.c) */
enum { LB_CONTENTS, LB_FIGURE, LB_NOTE, LB_TIP, LB_IMPORTANT, LB_WARNING, LB_CAUTION, LB_NOTES, LB_TABLE };
/* a container's key=value words before its title ("value" quoted when it has spaces), as the layout and the EPUB read them */
enum { DA_BG, DA_KICKER, DA_KICKERC, DA_GOAL, DA_HEAD, DA_BADGE, DA_BAR, DA_TOP, DA_BORDER, DA_ALIGN, DA_DARK, DA_ICON, DA_HEADER, DA_TOCTAG, DA_TOCTITLE,
       DA_N };
typedef struct dargs {
    const char *v[DA_N], *rest; /* rest: the title after them */
    int n[DA_N], nrest;
} dargs;
void apress_div_args(const char *s, int len, dargs *a);
/* a caption's own number ("图 1-1 ...", "Figure 3.2 ..."): the length of the label, else 0 */
int apress_fig_label(const char *t, int n);

/* ---------------------------------------------------------------- the platform (apress_os.c) */

typedef struct apress_file {
    uint8_t *data;
    size_t size;
    void *handle;              /* the mapping, NULL when read into memory */
} apress_file;
int apress_os_map(const char *path, apress_file *f);
void apress_os_unmap(apress_file *f);
int apress_os_read(const char *path, uint8_t **data, size_t *size, size_t max);
int apress_os_write(const char *path, const void *data, size_t n);
int apress_os_mkdir(const char *path);
int apress_os_is_dir(const char *path);
double apress_os_now(void);              /* monotonic seconds */
size_t apress_os_peak_rss(void);         /* peak resident memory of the process, bytes (0: unknown) */
int64_t apress_os_mtime(const char *path); /* -1 when missing */
/* the n-th font file on the system of a role (0 body, 1 monospace, 2 fallback, 3 colour emoji), the first that exists first */
int apress_os_font(int role, int n, char *path, size_t cap, int *face);
/* the folder of a path (with its trailing separator), into out */
void apress_os_dirname(const char *path, char *out, size_t cap);

#endif /* APRESS_INTERNAL_H */
