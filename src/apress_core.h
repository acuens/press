/*
 * apress_core.h - the private interface of the PDF writer's three sources: growing byte
 * buffers, zlib / Deflate (RFC 1950 / 1951) both ways, CRC-32, PNG and JPEG headers, UTF-8,
 * and TrueType: parsing, metrics, outlines, subsetting and the ToUnicode CMap.
 *
 * Part of the stand-alone PDF boundary (apress_pdf.c, apress_ttf_subset.c, apress_deflate.c):
 * nothing here knows the Markdown parser, the layout or any UI. The engine may use it; it
 * never uses the engine. Only <stddef.h> and <stdint.h>.
 */
#ifndef APRESS_CORE_H
#define APRESS_CORE_H

#include <stddef.h>
#include <stdint.h>

/* Code optimized for size: everything but the inner loops of compression, glyph lookup and
 * rasterization, which keep -O2. A hundred pages still build in a few tens of milliseconds;
 * the programs stay small. */
#if defined(__clang__)
#define APRESS_COLD __attribute__((cold, minsize))
#elif defined(__GNUC__)
#define APRESS_COLD __attribute__((cold))
#else
#define APRESS_COLD
#endif

/* ---------------------------------------------------------------- byte buffers */

typedef struct apress_buf {
    uint8_t *p;
    size_t n, cap;
    int err;          /* an allocation failed: the buffer stops growing */
} apress_buf;

int apress_buf_reserve(apress_buf *b, size_t extra); /* 0 when there is room for extra more bytes */
void apress_buf_put(apress_buf *b, const void *data, size_t n);
void apress_buf_byte(apress_buf *b, int c);
void apress_buf_str(apress_buf *b, const char *s);
void apress_buf_u16(apress_buf *b, unsigned v);   /* big-endian */
void apress_buf_u32(apress_buf *b, uint32_t v);   /* big-endian */
void apress_buf_free(apress_buf *b);

/* ---------------------------------------------------------------- zlib, CRC, PNG, JPEG */

#define APRESS_ZLIB_FAST 1
#define APRESS_ZLIB_DEFAULT 6
#define APRESS_ZLIB_BEST 9
/* Appends the zlib stream (RFC 1950) of src to out. level 0: stored blocks. Returns 0. */
int apress_zlib_compress(const uint8_t *src, size_t n, int level, apress_buf *out);
/* Appends the inflated data of a zlib stream to out, at most max_out bytes (a larger result
 * fails). Checks the Adler-32. Returns 0 on success, -1 on any malformed input. */
int apress_zlib_decompress(const uint8_t *src, size_t n, apress_buf *out, size_t max_out);
/* The same for a raw Deflate stream (RFC 1951); *used: the bytes consumed. */
int apress_inflate(const uint8_t *src, size_t n, apress_buf *out, size_t max_out, size_t *used);
uint32_t apress_crc32(uint32_t crc, const uint8_t *p, size_t n);
uint32_t apress_adler32(uint32_t adler, const uint8_t *p, size_t n);

/* An 8-bit RGBA (alpha 1) or RGB (alpha 0) PNG of the pixels, appended to out. Returns 0. */
int apress_png_encode(const uint8_t *rgba, int w, int h, int stride, int alpha, apress_buf *out);
/* Decodes a non-interlaced PNG (grey, RGB, palette, with alpha or tRNS; 1 to 16 bits) into
 * malloc'd RGBA8 (free()). max_pixels bounds w * h. NULL when malformed or too large. */
uint8_t *apress_png_decode(const uint8_t *data, size_t n, int *w, int *h, size_t max_pixels);
/* Size and components of a JPEG from its SOF marker; *adobe: an Adobe APP14 marker (CMYK
 * inverted). Returns 0 on success. */
int apress_jpeg_info(const uint8_t *data, size_t n, int *w, int *h, int *comps, int *adobe);
/* A Unix time in UTC (H. Hinnant's days_from_civil, backwards): its year, and its month, day, hour, minute and second in
 * mdhms[0..4] (the PDF's dates, the EPUB's) */
int64_t apress_civil(int64_t t, int *mdhms);

/* ---------------------------------------------------------------- UTF-8 */

/* Decodes the code point at s[*i] (RFC 3629) and advances *i; an invalid sequence gives
 * U+FFFD and consumes one byte. Returns 0 at the end of the text, 1 otherwise. */
int apress_utf8_next(const char *s, size_t len, size_t *i, uint32_t *cp);
int apress_utf8_put(uint32_t cp, char out[4]); /* bytes written (1-4) */
/* 1 for ideographs, kana, hangul and fullwidth forms: the characters a CJK line breaks
 * between and that take a full em */
int apress_is_wide(uint32_t cp);
/* code points drawn as nothing: controls, zero-width marks, variation selectors, BOM */
int apress_is_invisible(uint32_t cp);

/* ---------------------------------------------------------------- TrueType */

typedef struct apress_ttf apress_ttf;

typedef struct apress_ttf_info {
    int units_per_em;
    int ascent, descent, line_gap;  /* font units, descent < 0 (OS/2 typographic or hhea) */
    int cap_height, x_height;
    int num_glyphs;
    int bbox[4];                    /* xMin yMin xMax yMax */
    int italic_angle;               /* degrees x 65536 (post) */
    int fixed_pitch;
    int weight;                     /* OS/2 usWeightClass */
    int fs_type;                    /* OS/2 embedding bits */
    char family[64];                /* UTF-8 */
    char psname[64];                /* PostScript name: [A-Za-z0-9-_] */
} apress_ttf_info;

/* Number of faces in a .ttc (1 for a .ttf), 0 when not a TrueType font. */
int apress_ttf_face_count(const uint8_t *data, size_t size);
/* Parses face 'face' of data (not copied: data must outlive the font). Only glyf outlines, or (a colour
 * emoji font of pictures) none at all with CBLC / CBDT or sbix. NULL when malformed, CFF, or out of memory. */
apress_ttf *apress_ttf_open(const uint8_t *data, size_t size, int face);
void apress_ttf_close(apress_ttf *f);
const apress_ttf_info *apress_ttf_get_info(const apress_ttf *f);
const uint8_t *apress_ttf_face_data(const apress_ttf *f, size_t *size); /* the file and its size */
/* The glyph of a code point, 0 when the font has none. */
unsigned apress_ttf_glyph(const apress_ttf *f, uint32_t cp);
/* Advance of a glyph, font units. */
int apress_ttf_advance(const apress_ttf *f, unsigned gid);
/* The glyph's bounding box from its glyf header (font units, y up): xMin yMin xMax yMax.
 * Returns 0, or -1 for an empty or missing glyph (box all zero). */
int apress_ttf_glyph_box(const apress_ttf *f, unsigned gid, int box[4]);

/* Colour glyphs. 1: COLR (version 0 layers, version 1 paints: apress_ttf_colr_paint) over CPAL's first palette;
 * 2: PNG pictures (CBLC / CBDT, sbix); 0: none. A table that does not hold together is ignored. */
int apress_ttf_has_color(const apress_ttf *f);
typedef struct apress_colr_layer {
    unsigned gid;
    uint32_t rgba;   /* 0xRRGGBBAA when !use_fg */
    int use_fg;      /* 1 when paletteIndex == 0xFFFF (inherit text color) */
} apress_colr_layer;
/* The layers of gid, bottom first, at most max: their count (0: not a colour glyph). */
int apress_ttf_colr_layers(const apress_ttf *f, unsigned gid, apress_colr_layer *out, int max);

/* R6: COLR version 1. A glyph's paint graph (PaintColrLayers, PaintSolid, PaintLinearGradient, PaintRadialGradient,
 * PaintSweepGradient as its stops' mean colour, PaintGlyph, PaintColrGlyph, the transforms, PaintComposite) walked
 * (32 deep, 256 fills, every read within the table) into fills, bottom first: each the outline of a glyph clipping a
 * colour or a gradient. Matrices map a space into the glyph's (font units, y up): x' = m0 x + m2 y + m4,
 * y' = m1 x + m3 y + m5. Variable paints are read with their default values. */
#define APRESS_COLR_STOPS 32
#define APRESS_COLR_NOCLIP 0xFFFFFFFFu
typedef struct apress_colr_fill {
    unsigned gid, gid2;          /* the outline that clips (APRESS_COLR_NOCLIP: none, the glyph's box), and a second
                                    one when has2 (a source composited in a glyph) */
    int has2, kind;              /* kind: 0 a colour, 1 linear (c: x0 y0 x1 y1), 2 radial (c: x0 y0 r0 x1 y1 r1) */
    float m[6], m2[6];           /* the outlines' units into the glyph's */
    float g[6], c[6];            /* the gradient's space into the glyph's; its geometry there (stops 0 - 1 along it) */
    int n;                       /* stops: offsets in order, colours (straight alpha); fg: the text's colour, at that alpha */
    float off[APRESS_COLR_STOPS];
    uint32_t rgba[APRESS_COLR_STOPS];
    uint8_t fg[APRESS_COLR_STOPS];
} apress_colr_fill;
/* 1 when gid has a COLR version 1 paint */
int apress_ttf_colr_v1(const apress_ttf *f, unsigned gid);
/* The fills of gid's paint, at most max: their count, 0 when it has none or when the graph does not hold together (a
 * cycle, an offset out of the table: then COLR version 0 layers or no colour). box: its ClipBox when *has_box. */
int apress_ttf_colr_paint(const apress_ttf *f, unsigned gid, apress_colr_fill *out, int max, float box[4], int *has_box);
/* Decodes the best-matching embedded PNG strike for gid into malloc'd RGBA8 (caller frees).
 * Returns 0 on success with *w, *h, and metrics (*bearing_x, *bearing_y, *ppem); -1 if none.
 * The bearings are pixels of the strike: the picture's left from the origin, its top above the baseline. */
int apress_ttf_color_bitmap(const apress_ttf *f, unsigned gid, int target_ppem, uint8_t **rgba, int *w, int *h, float *bx, float *by,
                            float *ppem);

enum { APRESS_OUT_MOVE = 0, APRESS_OUT_LINE = 1, APRESS_OUT_QUAD = 2, APRESS_OUT_CLOSE = 3 };
/* Calls fn for each piece of the glyph's outline, in font units with y up: MOVE (x, y), LINE
 * (x, y), QUAD (control cx cy, end x y), CLOSE. Composite glyphs are followed 8 deep.
 * Returns the number of contours, -1 when the glyph data is malformed. */
typedef void (*apress_outline_fn)(void *user, int op, float x, float y, float cx, float cy);
int apress_ttf_outline(const apress_ttf *f, unsigned gid, apress_outline_fn fn, void *user);

/* A subset in the making: glyphs get new ids 0 (.notdef), 1, 2 ... in the order first used. */
typedef struct apress_subset apress_subset;
apress_subset *apress_subset_new(const apress_ttf *f);
void apress_subset_free(apress_subset *s);
/* The new id of glyph gid, drawn for code point cp (the first code point seen of a glyph goes
 * to the ToUnicode map). -1 when out of room (65535 glyphs). */
int apress_subset_use(apress_subset *s, unsigned gid, uint32_t cp);
/* A new empty glyph standing for cp, which the font lacks; advance in font units. */
int apress_subset_missing(apress_subset *s, uint32_t cp, int advance);
int apress_subset_count(const apress_subset *s);
int apress_subset_advance(const apress_subset *s, int new_gid); /* font units */
/* The TrueType program of the subset (composite glyphs' components added and renumbered,
 * table checksums and checkSumAdjustment computed), appended to out. Returns 0. */
int apress_subset_build(apress_subset *s, apress_buf *out);
/* The ToUnicode CMap of the subset (new glyph id to UTF-16), appended to out. */
int apress_subset_tounicode(const apress_subset *s, apress_buf *out);
/* A hash of the glyphs in the subset, for the six-letter subset tag. */
uint32_t apress_subset_hash(const apress_subset *s);

/* The checksum of a TrueType table (big-endian 32-bit words, zero padded). */
uint32_t apress_ttf_checksum(const uint8_t *p, size_t n);

#endif /* APRESS_CORE_H */
