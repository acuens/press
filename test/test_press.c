/*
 * test_press.c - the engine's unit tests, its mutation fuzzer and a hundred-page stress run.
 *
 *   test_press [--fuzz N] [--seed S] [--scale SECTIONS] [--scale-pdf FILE]
 *
 * Fonts: the test font made in memory (test_font.h), and no system font at all, so that every
 * machine runs the same tests with the same metrics. Checks: Deflate both ways (levels, sizes,
 * kinds of data, corrupted streams), CRC-32, Adler-32, PNG and JPEG headers; TrueType parsing,
 * outlines of simple and composite glyphs, the subset read back as a font (every table
 * checksum, checkSumAdjustment, composite components renumbered) and its ToUnicode map; the
 * PDF writer (xref offsets, determinism); the Markdown+ parser; TeX boxes and malformed TeX;
 * charts; pagination (no heading at a page's foot, a table's header repeated, the contents'
 * page numbers, footnotes on their page); then N mutated books (bytes flipped, inserted,
 * deleted, tokens injected) laid out, written as PDF and drawn, and a hundred pages.
 * R3: the design tokens, gradients (the PDF's axial shadings and the pixels), the full-bleed cover,
 * banners, styled cards, ::: toc and capsules; the fourteen defects of the books in print; a contents
 * line of ten thousand pages; a thousand pages, card frames and anchors laid out in linear time
 * (--scale-pdf writes that PDF for pdf_audit.py).
 */
#include "apress_internal.h"
#include "test_font.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails, checks;
static uint8_t *g_font;
static size_t g_font_size;

#define CHECK(c, ...)                                                    \
    do {                                                                 \
        checks++;                                                        \
        if (!(c)) {                                                      \
            fails++;                                                     \
            fprintf(stderr, "test_press: FAIL line %d: ", __LINE__);     \
            fprintf(stderr, __VA_ARGS__);                                \
            fprintf(stderr, "\n");                                       \
        }                                                                \
    } while (0)

static uint32_t rng = 2463534242u;
static uint32_t rnd(void) {
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}

static apress_doc *open_md(const char *md, size_t len, char *err, size_t cap) {
    apress_options o;
    memset(&o, 0, sizeof o);
    o.font_data = g_font;
    o.font_size = g_font_size;
    o.mono_data = g_font;
    o.mono_size = g_font_size;
    o.no_system_fonts = 1;
    o.deterministic = 1;
    return apress_open_memory(md, len, &o, err, cap);
}

/* ---------------------------------------------------------------- Deflate, CRC, PNG, JPEG */

static void test_deflate(void) {
    static const size_t sizes[] = {0, 1, 2, 3, 4, 7, 100, 258, 259, 4096, 32768, 32769, 65535, 65536, 70000, 300000};
    size_t si;
    int kind, level, total = 0;
    uint8_t *src = (uint8_t *)malloc(300000);
    if (!src) return;
    for (kind = 0; kind < 4; kind++)
        for (si = 0; si < sizeof sizes / sizeof sizes[0]; si++) {
            size_t n = sizes[si], i;
            for (i = 0; i < n; i++) {
                uint32_t v = kind == 0 ? 7u : kind == 1 ? rnd() : kind == 2 ? (uint32_t)("the quick brown fox "[i % 20] ^ (i % 1009 == 0))
                                                                            : (i / 300) % 2 ? rnd() : (uint32_t)(i & 7);
                src[i] = (uint8_t)v;
            }
            for (level = 0; level <= 9; level += 3) {
                apress_buf z, o;
                memset(&z, 0, sizeof z);
                memset(&o, 0, sizeof o);
                CHECK(!apress_zlib_compress(src, n, level, &z), "deflate %d bytes, level %d", (int)n, level);
                CHECK(!apress_zlib_decompress(z.p, z.n, &o, n) && o.n == n && (!n || !memcmp(o.p, src, n)), "inflate %d bytes, kind %d, level %d",
                      (int)n, kind, level);
                if (kind == 0 && n == 300000) CHECK(z.n < 2000 || level == 0, "a run compresses (%d bytes)", (int)z.n);
                /* a damaged stream fails cleanly or gives other bytes, never a crash */
                if (z.n > 8) {
                    int k;
                    for (k = 0; k < 4; k++) {
                        apress_buf o2;
                        memset(&o2, 0, sizeof o2);
                        z.p[2 + rnd() % (z.n - 2)] ^= (uint8_t)(1 + rnd() % 255);
                        (void)apress_zlib_decompress(z.p, z.n, &o2, n + 16);
                        CHECK(o2.n <= n + 16, "inflate stays within its limit");
                        apress_buf_free(&o2);
                    }
                }
                apress_buf_free(&z);
                apress_buf_free(&o);
                total++;
            }
        }
    free(src);
    CHECK(apress_crc32(0, (const uint8_t *)"123456789", 9) == 0xCBF43926u, "CRC-32 check value");
    CHECK(apress_adler32(1, (const uint8_t *)"Wikipedia", 9) == 0x11E60398u, "Adler-32 check value");
    printf("deflate: %d round trips (4 kinds, 16 sizes, levels 0 3 6 9), damaged streams refused, CRC-32 and Adler-32\n", total);
}

static void test_png_jpeg(void) {
    uint8_t px[37 * 23 * 4], *back;
    apress_buf b;
    int w, h, i, comps, adobe, ok = 1;
    static const uint8_t jpg[] = {0xFF, 0xD8, 0xFF, 0xE0, 0, 16, 'J', 'F', 'I', 'F', 0, 1, 1, 0, 0, 1, 0, 1, 0, 0,
                                  0xFF, 0xC0, 0, 17, 8, 0, 48, 0, 64, 3, 1, 0x22, 0, 2, 0x11, 1, 3, 0x11, 1, 0xFF, 0xD9};
    for (i = 0; i < 37 * 23 * 4; i++) px[i] = (uint8_t)(i * 7 + (i >> 3));
    for (i = 0; i < 2; i++) {
        memset(&b, 0, sizeof b);
        CHECK(!apress_png_encode(px, 37, 23, 37 * 4, i, &b), "PNG encode");
        back = apress_png_decode(b.p, b.n, &w, &h, 1 << 20);
        CHECK(back && w == 37 && h == 23, "PNG decode");
        if (back) {
            int k;
            for (k = 0; k < 37 * 23; k++) {
                if (memcmp(back + k * 4, px + k * 4, 3) || back[k * 4 + 3] != (i ? px[k * 4 + 3] : 255)) ok = 0;
            }
        }
        CHECK(ok, "PNG round trip of %s pixels", i ? "RGBA" : "RGB");
        free(back);
        apress_buf_free(&b);
    }
    CHECK(apress_png_decode((const uint8_t *)"\x89PNG\r\n\x1a\nxx", 10, &w, &h, 100) == NULL, "a broken PNG is refused");
    CHECK(!apress_jpeg_info(jpg, sizeof jpg, &w, &h, &comps, &adobe) && w == 64 && h == 48 && comps == 3, "JPEG SOF");
    CHECK(apress_jpeg_info(jpg, 10, &w, &h, &comps, &adobe) != 0, "a cut JPEG is refused");
    printf("png and jpeg: RGB and RGBA round trips, the SOF of a JPEG, broken files refused\n");
}

/* ---------------------------------------------------------------- TrueType and subsets */

typedef struct ocount {
    int moves, lines, quads, closes;
} ocount;

static void count_cb(void *u, int op, float x, float y, float cx, float cy) {
    ocount *c = (ocount *)u;
    (void)x, (void)y, (void)cx, (void)cy;
    if (op == APRESS_OUT_MOVE) c->moves++;
    else if (op == APRESS_OUT_LINE) c->lines++;
    else if (op == APRESS_OUT_QUAD) c->quads++;
    else c->closes++;
}

static unsigned be16(const uint8_t *p) { return (unsigned)p[0] << 8 | p[1]; }
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

/* the format of a font program's first cmap subtable, its encoding in *enc */
static int cmap_format(const apress_buf *b, unsigned *enc) {
    unsigned nt = be16(b->p + 4), t;
    for (t = 0; t < nt; t++) {
        const uint8_t *e = b->p + 12 + t * 16;
        if (!memcmp(e, "cmap", 4)) {
            const uint8_t *c = b->p + be32(e + 8);
            *enc = be16(c + 6);
            return (int)be16(c + be32(c + 8));
        }
    }
    return -1;
}

static void test_ttf(void) {
    apress_ttf *f = apress_ttf_open(g_font, g_font_size, 0), *sf;
    apress_subset *s;
    apress_buf prog, cmap;
    ocount oc;
    unsigned g_a, g_zh, n, i;
    int k;
    CHECK(f != NULL, "the test font opens");
    if (!f) return;
    CHECK(apress_ttf_get_info(f)->units_per_em == 1000 && !strcmp(apress_ttf_get_info(f)->family, "Acuens Test"), "head and name");
    g_a = apress_ttf_glyph(f, 'A');
    g_zh = apress_ttf_glyph(f, 0x4E2D);
    CHECK(g_a == 34 && g_zh > 95 && apress_ttf_glyph(f, 0x9F8D) == 0, "cmap lookups");
    CHECK(apress_ttf_advance(f, g_a) == 600 && apress_ttf_advance(f, g_zh) == 1000, "advances");
    memset(&oc, 0, sizeof oc);
    CHECK(apress_ttf_outline(f, g_a, count_cb, &oc) >= 1 && oc.moves == oc.closes && oc.moves >= 1, "a simple glyph's outline");
    memset(&oc, 0, sizeof oc);
    k = apress_ttf_outline(f, g_zh, count_cb, &oc);
    CHECK(k >= 2 && oc.moves == k, "a composite glyph's outline: its two components (%d contours)", k);
    memset(&oc, 0, sizeof oc);
    CHECK(apress_ttf_outline(f, g_a, count_cb, &oc) >= 1 && oc.quads > 0, "quadratic curves");
    CHECK(apress_ttf_open(g_font, 40, 0) == NULL && apress_ttf_open((const uint8_t *)"OTTO0000000000000000", 20, 0) == NULL,
          "cut and CFF fonts are refused");
    /* the subset */
    s = apress_subset_new(f);
    CHECK(s != NULL, "a subset");
    if (!s) return;
    CHECK(apress_subset_use(s, g_zh, 0x4E2D) == 1 && apress_subset_use(s, g_a, 'A') == 2 && apress_subset_use(s, g_zh, 0x4E2D) == 1,
          "new ids in the order first used");
    CHECK(apress_subset_missing(s, 0x9F8D, 1000) == 3 && apress_subset_missing(s, 0x9F8D, 1000) == 3, "an empty stand-in, once");
    memset(&prog, 0, sizeof prog);
    memset(&cmap, 0, sizeof cmap);
    CHECK(!apress_subset_build(s, &prog) && !apress_subset_tounicode(s, &cmap), "build the subset");
    n = (unsigned)apress_subset_count(s);
    CHECK(n == 5 || n == 6, "the components joined the subset (%u glyphs)", n);
    /* every table's checksum and the whole file's */
    {
        unsigned nt = be16(prog.p + 4), t;
        uint32_t sum = 0;
        for (t = 0; t < nt; t++) {
            const uint8_t *e = prog.p + 12 + t * 16;
            uint32_t off = be32(e + 8), len = be32(e + 12), cs = be32(e + 4), got;
            CHECK(off + len <= prog.n && off % 4 == 0, "table %u inside the program", t);
            if (!memcmp(e, "head", 4)) {
                uint8_t tmp[54];
                memcpy(tmp, prog.p + off, 54);
                memset(tmp + 8, 0, 4);
                got = apress_ttf_checksum(tmp, 54);
            } else
                got = apress_ttf_checksum(prog.p + off, len);
            CHECK(got == cs, "the checksum of table %.4s", (const char *)e);
        }
        sum = apress_ttf_checksum(prog.p, prog.n);
        CHECK(sum == 0xB1B0AFBAu, "checkSumAdjustment");
    }
    sf = apress_ttf_open(prog.p, prog.n, 0);
    CHECK(sf != NULL && apress_ttf_get_info(sf)->num_glyphs == (int)n, "the subset is a font of %u glyphs", n);
    if (sf) {
        memset(&oc, 0, sizeof oc);
        CHECK(apress_ttf_outline(sf, 1, count_cb, &oc) >= 2, "the composite of the subset draws with renumbered components");
        CHECK(apress_ttf_glyph(sf, 0x4E2D) == 1 && apress_ttf_glyph(sf, 'A') == 2, "the subset's cmap");
        for (i = 0; i < n; i++) CHECK(apress_ttf_advance(sf, i) == apress_subset_advance(s, (int)i), "advance of new glyph %u", i);
        apress_ttf_close(sf);
    }
    CHECK(strstr((const char *)cmap.p, "<0001> <4E2D>") && strstr((const char *)cmap.p, "<0002> <0041>") &&
              strstr((const char *)cmap.p, "<0003> <9F8D>"),
          "ToUnicode maps the new ids back");
    {
        unsigned enc = 0;
        CHECK(cmap_format(&prog, &enc) == 4 && enc == 1, "a small subset: cmap format 4 (3, 1)");
    }
    apress_buf_free(&prog);
    apress_buf_free(&cmap);
    apress_subset_free(s);
    {
        /* R1 F-06: 8,500 code points in reverse order (8,500 runs: more than format 4's 16-bit length
         * holds), then one past the BMP: format 12 (3, 10), read back whole */
        int r;
        for (r = 0; r < 2; r++) {
            apress_subset *big = apress_subset_new(f);
            const int nb = r ? 1 : 8500;
            int ok = big != NULL;
            unsigned enc = 0;
            memset(&prog, 0, sizeof prog);
            for (k = 0; big && k < nb; k++)
                ok &= apress_subset_missing(big, r ? 0x1F600 : 0x4E00 + 2 * (uint32_t)(nb - 1 - k), 1000) == k + 1;
            CHECK(ok && !apress_subset_build(big, &prog), "a subset of %d stand-ins", nb);
            CHECK(prog.p && cmap_format(&prog, &enc) == 12 && enc == 10, "%s: cmap format 12 (3, 10)", r ? "past the BMP" : "8,500 runs");
            sf = prog.p ? apress_ttf_open(prog.p, prog.n, 0) : NULL;
            CHECK(sf != NULL, "the subset with format 12 opens");
            if (sf && r) CHECK(apress_ttf_glyph(sf, 0x1F600) == 1, "U+1F600 read back");
            if (sf && !r)
                CHECK(apress_ttf_glyph(sf, 0x4E00 + 2 * 8499) == 1 && apress_ttf_glyph(sf, 0x4E00) == 8500 &&
                          apress_ttf_glyph(sf, 0x4E00 + 2 * 4000) == 4500 && apress_ttf_glyph(sf, 0x4E01) == 0,
                      "8,500 code points read back, the first, the last, one between, and a gap");
            apress_ttf_close(sf);
            apress_buf_free(&prog);
            apress_subset_free(big);
        }
    }
    apress_ttf_close(f);
    printf("truetype: lookups, simple and composite outlines, the subset read back (checksums, components, cmap), ToUnicode\n");
}

/* ---------------------------------------------------------------- the PDF writer */

static int xref_ok(const uint8_t *p, size_t n) {
    size_t sx = n;
    long x, cnt, k;
    char *end;
    while (sx > 9 && memcmp(p + sx - 9, "startxref", 9)) sx--;
    if (sx <= 9) return 0;
    x = strtol((const char *)p + sx, &end, 10);
    if (x <= 0 || (size_t)x >= n || memcmp(p + x, "xref\n0 ", 7)) return 0;
    cnt = strtol((const char *)p + x + 7, &end, 10);
    for (k = 1; k < cnt; k++) {
        const char *e = end + 1 + k * 20;
        long off = strtol(e, NULL, 10);
        char want[32]; /* a 64-bit long has 20 digits */
        snprintf(want, sizeof want, "%ld 0 obj", k);
        if (off <= 0 || (size_t)off >= n || memcmp(p + off, want, strlen(want))) return 0;
    }
    return 1;
}

static int has(const uint8_t *p, size_t n, const char *s) {
    size_t k = strlen(s), i;
    for (i = 0; i + k <= n; i++)
        if (!memcmp(p + i, s, k)) return 1;
    return 0;
}

static void test_pdf(void) {
    uint8_t *a = NULL, *b = NULL;
    size_t na = 0, nb = 0;
    int r;
    for (r = 0; r < 2; r++) {
        apress_pdf_opts o;
        apress_pdf *pdf;
        int fid;
        memset(&o, 0, sizeof o);
        o.deterministic = 1;
        o.title = "测试 Test";
        pdf = apress_pdf_create(&o);
        fid = apress_pdf_font_add_memory(pdf, g_font, g_font_size, 0, "t");
        apress_pdf_page_begin(pdf, 300, 200);
        apress_pdf_rect(pdf, 10, 10, 100, 50, 8, 0xA84C1280u, 0x000000FFu, 1);
        apress_pdf_text(pdf, fid, 20, 40, "中文 Text", 10, 12, 0x000000FFu);
        apress_pdf_outline_add(pdf, -1, "一", 0, 0);
        apress_pdf_link_internal(pdf, 0, 0, 10, 10, 0, 0);
        apress_pdf_page_begin(pdf, 300, 200);
        CHECK(apress_pdf_finish(pdf, r ? &b : &a, r ? &nb : &na) == 0, "finish");
        apress_pdf_destroy(pdf);
    }
    CHECK(a && b && na == nb && !memcmp(a, b, na), "deterministic: the same bytes twice");
    {
        /* a book of a hundred thousand pages has as many bookmarks: more than R2's limit of 100 000 */
        apress_pdf_opts o;
        apress_pdf *pdf;
        uint8_t *big = NULL;
        size_t nbig = 0;
        int k, ok = 1;
        memset(&o, 0, sizeof o);
        o.deterministic = 1;
        pdf = apress_pdf_create(&o);
        apress_pdf_page_begin(pdf, 300, 200);
        for (k = 0; k < 100001 && ok; k++) ok = apress_pdf_outline_add(pdf, k % 3 ? k - k % 3 : -1, "b", 0, 0) == k;
        CHECK(ok && apress_pdf_finish(pdf, &big, &nbig) == 0 && xref_ok(big, nbig), "100 001 bookmarks in a tree: the PDF written");
        apress_pdf_free(big);
        apress_pdf_destroy(pdf);
    }
    CHECK(a && xref_ok(a, na), "every xref offset points at its object");
    CHECK(a && has(a, na, "/Type /Catalog") && has(a, na, "/Outlines"), "catalog and outlines");
    apress_pdf_free(a);
    apress_pdf_free(b);
    printf("pdf: xref exact, deterministic, outlines and links\n");
}

/* ---------------------------------------------------------------- the parser */

static void test_parse(void) {
    static const char md[] =
        "---\ntitle: \"T 题\"\ntoc: yes\nnumber_headings: true\nbogus: 1\n---\n"
        "# One {#first}\n\nA **b** *i* ==h== ~~s~~ `c` $x^2$ [l](#first) <https://e.org> x[^n].\n\n"
        "## Two\n\n- a\n- b\n  1. c\n  2. d\n- [x] e\n\n> q\n\n```py\nprint(1)\n```\n\n"
        "| A | B |\n|:-:|--:|\n| 1 | 2 |\n\n$$\nE=mc^2 \\tag{9}\n$$\n\n---pagebreak---\n\n"
        "::: note T\nn\n:::\n\n::: columns\n::: col\nx\n:::\n::: col 2\ny\n:::\n:::\n\n{{toc}}\n\n---\n\n"
        "[^n]: the note\n\n```\nunclosed\n";
    char err[200];
    apress_doc *d = open_md(md, sizeof md - 1, err, sizeof err);
    const apress_block *b;
    int kinds[32], n = 0, i;
    static const int want[] = {BK_HEADING, BK_PARA, BK_HEADING, BK_LIST, BK_QUOTE, BK_CODE, BK_TABLE, BK_MATH, BK_PAGEBREAK,
                               BK_DIV, BK_DIV, BK_TOC, BK_HR, BK_CODE};
    CHECK(d != NULL, "parse: %s", err);
    if (!d) return;
    for (b = d->src.blocks; b && n < 32; b = b->next) kinds[n++] = b->kind;
    CHECK(n == (int)(sizeof want / sizeof want[0]), "%d blocks", n);
    for (i = 0; i < n && i < (int)(sizeof want / sizeof want[0]); i++) CHECK(kinds[i] == want[i], "block %d is kind %d, not %d", i, kinds[i], want[i]);
    CHECK(!strcmp(d->src.meta.title, "T 题") && d->src.meta.toc == 1 && d->src.meta.number_headings == 1, "frontmatter");
    b = d->src.blocks;
    CHECK(!strcmp(b->id, "first") && b->level == 1, "a heading's own anchor");
    {
        const apress_inline *in = b->next->in;
        int styles = 0, code = 0, math = 0, link = 0, fn = 0;
        for (; in; in = in->next) {
            styles |= in->style;
            code += in->kind == IL_CODE;
            math += in->kind == IL_MATH;
            link += (in->style & ST_LINK) != 0;
            fn += in->kind == IL_FNREF && in->fn == 1;
        }
        CHECK((styles & (ST_BOLD | ST_ITALIC | ST_HL | ST_STRIKE | ST_LINK)) == (ST_BOLD | ST_ITALIC | ST_HL | ST_STRIKE | ST_LINK),
              "inline styles");
        CHECK(code == 1 && math == 1 && link >= 2 && fn == 1, "code, math, links and a footnote");
    }
    for (b = d->src.blocks; b; b = b->next) {
        if (b->kind == BK_LIST) CHECK(b->child && b->child->next && b->child->next->child && b->child->next->child->next &&
                                          b->child->next->child->next->kind == BK_LIST && b->child->next->child->next->ordered,
                                      "a nested ordered list");
        if (b->kind == BK_TABLE) CHECK(b->ncols == 2 && b->nrows == 2 && b->align[0] == 1 && b->align[1] == 2, "table columns and alignment");
        if (b->kind == BK_MATH) CHECK(b->tag && !strcmp(b->tag, "9"), "\\tag");
        if (b->kind == BK_CODE && b->lang && !strcmp(b->lang, "py")) CHECK(b->len == 8, "code text");
    }
    {
        int unclosed = 0, unknown = 0;
        for (i = 0; i < apress_warning_count(d); i++) {
            unclosed |= strstr(apress_warning_get(d, i), "not closed") != NULL;
            unknown |= strstr(apress_warning_get(d, i), "bogus") != NULL;
        }
        CHECK(unclosed && unknown, "lint: an unclosed fence and an unknown key");
    }
    apress_close(d);
    printf("parser: frontmatter, 14 kinds of blocks, nested lists and containers, inline styles, footnotes, lint\n");
}

/* ---------------------------------------------------------------- math and charts */

static void test_math(void) {
    char err[200], *deep;
    apress_doc *d = open_md("x", 1, err, sizeof err);
    apress_mbox m1, m2, m3;
    int i, n;
    CHECK(d != NULL, "a document for math");
    if (!d) return;
    CHECK(apress_math(d, "x", 1, 10, 0, 0xFF, 1, &m1) == 0, "x");
    CHECK(apress_math(d, "\\frac{a+b}{c}", 13, 10, 1, 0xFF, 1, &m2) == 0 && m2.asc + m2.desc > (m1.asc + m1.desc) * 1.8f, "a fraction is taller");
    CHECK(apress_math(d, "\\sqrt[3]{x^2+y^2}", 17, 10, 0, 0xFF, 1, &m3) == 0 && m3.w > m1.w * 4, "a root");
    CHECK(apress_math(d, "\\begin{pmatrix} a & b \\\\ c & d \\end{pmatrix}", 44, 10, 1, 0xFF, 1, &m2) == 0 && m2.asc + m2.desc > 20,
          "a matrix of two rows");
    CHECK(apress_math(d, "\\int_0^\\infty e^{-x^2} dx", 25, 10, 1, 0xFF, 1, &m2) == 0, "an integral with limits");
    for (i = 0, n = 0; i < m2.n; i++)
        if (m2.items[i].kind == IT_TEXT && m2.items[i].y < -3) n++;
    CHECK(n >= 1, "the upper limit is raised");
    CHECK(apress_math(d, "\\left( \\frac{1}{2} \\right)", 26, 10, 1, 0xFF, 1, &m2) == 0, "stretched delimiters");
    CHECK(apress_math(d, "\\frac{1", 7, 10, 0, 0xFF, 1, &m2) == -1 && m2.w > 0, "an unclosed brace becomes text");
    CHECK(apress_math(d, "x^^2", 4, 10, 0, 0xFF, 1, &m2) == -1, "a double superscript is refused");
    CHECK(apress_math(d, "\\begin{nothing} \\end{nothing}", 29, 10, 0, 0xFF, 1, &m2) == -1, "an unknown environment");
    deep = (char *)malloc(200 * 7 + 10);
    if (deep) {
        int k = 0;
        for (i = 0; i < 200; i++) k += sprintf(deep + k, "\\frac{");
        k += sprintf(deep + k, "x");
        CHECK(apress_math(d, deep, k, 10, 1, 0xFF, 1, &m2) == -1, "200 nested fractions: text, no stack overflow");
        for (i = 0; i < 1300; i++) deep[i] = (char)("x+"[i & 1]);
        CHECK(apress_math(d, deep, 1300, 10, 1, 0xFF, 1, &m2) == 0, "a long formula");
        free(deep);
    }
    {
        /* R1 F-03: commands at the very end of an exact-length buffer (nothing after them, not even a
         * terminator: under ASan any read past the end is an error) */
        static const char *const ends[] = {"\\bm", "\\text{a}", "\\mbox{a}", "\\text", "\\mbox", "\\mathbb", "\\textbf", "\\bigl(", "\\bigg"};
        for (i = 0; i < (int)(sizeof ends / sizeof ends[0]); i++) {
            size_t l = strlen(ends[i]);
            char *b = (char *)malloc(l);
            if (!b) continue;
            memcpy(b, ends[i], l);
            n = apress_math(d, b, (int)l, 10, 0, 0xFF, 1, &m2);
            CHECK(n == 0 || n == -1, "%s at the end of an exact buffer", ends[i]);
            free(b);
        }
    }
    {
        /* the font commands, told apart by their index: bold and italic as TeX means them here */
        static const struct {
            const char *tex;
            int on, off;
        } fonts[] = {{"\\mathbf{x}", IF_BOLD, 0},       {"\\bm{x}", IF_BOLD, 0},      {"\\boldsymbol{x}", IF_BOLD | IF_ITALIC, 0},
                     {"\\mathrm{x}", 0, IF_ITALIC},     {"\\mathsf{x}", 0, IF_ITALIC}, {"\\mathtt{x}", 0, IF_ITALIC},
                     {"\\mathit{x}", IF_ITALIC, IF_BOLD}, {"\\textbf{ab}", IF_BOLD, IF_ITALIC}, {"\\textit{ab}", IF_ITALIC, IF_BOLD},
                     {"\\text{ab}", 0, IF_BOLD | IF_ITALIC}};
        for (i = 0; i < (int)(sizeof fonts / sizeof fonts[0]); i++) {
            int k, fl = -1;
            n = apress_math(d, fonts[i].tex, (int)strlen(fonts[i].tex), 10, 0, 0xFF, 1, &m2);
            for (k = 0; k < m2.n && fl < 0; k++)
                if (m2.items[k].kind == IT_TEXT) fl = m2.items[k].flags;
            CHECK(n == 0 && fl >= 0 && (fl & fonts[i].on) == fonts[i].on && !(fl & fonts[i].off), "%s: flags %d", fonts[i].tex, fl);
        }
        CHECK(apress_math(d, "\\mathbb{R}", 10, 10, 0, 0xFF, 1, &m2) == 0 && m2.n >= 1 && m2.items[0].kind == IT_TEXT &&
                  m2.items[0].u.text.len == 3 && !memcmp(m2.items[0].u.text.s, "\xE2\x84\x9D", 3),
              "\\mathbb{R} is the double-struck R");
    }
    apress_close(d);
    printf("math: fractions, roots, matrices, limits, delimiters; malformed and 200-deep TeX as text\n");
}

static const char SVG1[] = "<path d=\"M0 0 L10 10 A5 5 0 1 1 20 20 Q30 0 40 10 Z\" fill=\"red\"/><circle cx=\"5\" cy=\"5\" r=\"3\"/>";

static const char BARS[] = "type: bar\nseries \"A\": 50, 60, 70\n"; /* ticks 0, 20 ... 80: none is 1, 2 or 3 */
static const char SVG2[] ="<text x=\"1\" y=\"5\"/><rect width=\"9\" height=\"9\"/>";

static int finite(float f) { return f == f && f < 1e30f && f > -1e30f; }

/* every coordinate of every item is a finite number (paths: every point) */
static int items_finite(const apress_ivec *v) {
    int i, k;
    for (i = 0; i < v->n; i++) {
        const apress_item *it = &v->p[i];
        if (!finite(it->x) || !finite(it->y) || !finite(it->w) || !finite(it->h) || !finite(it->a)) return 0;
        if (it->kind == IT_PATH) {
            int np = 0;
            for (k = 0; k < it->u.path.nops; k++) np += it->u.path.ops[k] == 'C' ? 3 : it->u.path.ops[k] == 'Z' ? 0 : 1;
            for (k = 0; k < np * 2; k++)
                if (!finite(it->u.path.pts[k])) return 0;
        }
    }
    return 1;
}

/* the texts of v equal to s */
static int count_text(const apress_ivec *v, const char *s) {
    int i, n = 0;
    for (i = 0; i < v->n; i++)
        if (v->p[i].kind == IT_TEXT && v->p[i].u.text.len == (int)strlen(s) && !memcmp(v->p[i].u.text.s, s, strlen(s))) n++;
    return n;
}

static void test_chart(void) {
    static const char spec[] = "type: line\ntitle: P\nzero_line: true\nx: 70, 80, 90, 100, 108, 120, 130, 140\n"
                               "series \"L\" #A84C12: -8, -8, -8, -8, 0, 12, 22, 32\nseries \"S\": 8, 8, 8, 8, 0, -12, -22, -32\n";
    char err[200];
    apress_doc *d = open_md("x", 1, err, sizeof err);
    apress_ivec v;
    float h = 0;
    int i, has40 = 0, hasm40 = 0, paths = 0;
    if (!d) return;
    memset(&v, 0, sizeof v);
    CHECK(apress_chart(d, spec, (int)sizeof spec - 1, 400, &v, &h, 1) == 0 && h > 100, "a chart");
    for (i = 0; i < v.n; i++) {
        if (v.p[i].kind == IT_TEXT && v.p[i].u.text.len == 2 && !memcmp(v.p[i].u.text.s, "40", 2)) has40 = 1;
        if (v.p[i].kind == IT_TEXT && v.p[i].u.text.len == 3 && !memcmp(v.p[i].u.text.s, "-40", 3)) hasm40 = 1;
        paths += v.p[i].kind == IT_PATH;
    }
    CHECK(has40 && hasm40, "nice ticks from -40 to 40");
    CHECK(paths >= 2 + 16, "two lines and their sixteen points");
    apress_iv_free(&v);
    memset(&v, 0, sizeof v);
    /* R5: the view box clips (IT_CLIP first, IT_UNCLIP last), so two items more than before */
    CHECK(apress_svg(d, SVG1, (int)strlen(SVG1), "viewbox=50 50", 200, &v, &h, 1) == 0 &&
              v.n == 4 && v.p[0].kind == IT_CLIP && v.p[3].kind == IT_UNCLIP && h > 190,
          "an SVG path with an arc and a quadratic, a circle, in the view box's clip");
    apress_iv_free(&v);
    {
        /* R1 F-05: values that are not finite, series without values, bars without x */
        static const char *const bad[] = {
            "series \"Empty\":\n",
            "x: 1, 2\nseries \"Empty\":\n",
            "ymin: -inf\nymax: inf\nheight: nan\nseries \"A\": 1, 2, 3\n",
            "ymin: 1e30\nymax: -1e30\nseries \"A\": 1, 2, 3\n",
            "series \"A\": 1e12, 1e12\n",
            "type: area\nx: 1e12, 1e12\nseries \"A\": -1e12, -1e12\n",
            "series \"A\": inf, nan, 3\n",
        };
        int warn0;
        for (i = 0; i < (int)(sizeof bad / sizeof bad[0]); i++) {
            int r;
            memset(&v, 0, sizeof v);
            warn0 = apress_warning_count(d);
            r = apress_chart(d, bad[i], (int)strlen(bad[i]), 400, &v, &h, 1);
            CHECK(items_finite(&v), "chart %d: no NaN or infinite coordinate", i);
            CHECK(i > 1 || (r == -1 && v.n == 0), "chart %d: nothing to draw is refused", i);
            CHECK(i == 4 || i == 5 || apress_warning_count(d) > warn0, "chart %d: a message", i);
            apress_iv_free(&v);
        }
        memset(&v, 0, sizeof v);
        CHECK(apress_chart(d, BARS, (int)sizeof BARS - 1, 400, &v, &h, 1) == 0 && count_text(&v, "1") == 1 &&
                  count_text(&v, "2") == 1 && count_text(&v, "3") == 1,
              "bars without x: labelled 1, 2, 3");
        apress_iv_free(&v);
        /* R1 F-10: <text .../> has no body: what follows it is drawn */
        memset(&v, 0, sizeof v);
        CHECK(apress_svg(d, SVG2, (int)sizeof SVG2 - 1, "viewbox=10 10", 100, &v, &h, 1) == 0 &&
                  v.n == 3 && v.p[1].kind == IT_PATH,
              "a self-closing text, then a rectangle");
        apress_iv_free(&v);
    }
    apress_close(d);
    printf("charts and svg: nice ticks, series, points, arcs\n");
}

/* ---------------------------------------------------------------- layout and pagination */

static void test_layout(void) {
    char *md = (char *)malloc(200000), err[200];
    int n = 0, i, p, repeated = 0, heading_at_foot = 0, toc_ok = 1, fn_ok = 0, pages;
    apress_doc *d;
    if (!md) return;
    n += sprintf(md + n, "---\ntoc: true\n---\n");
    for (i = 0; i < 12; i++) {
        int k;
        n += sprintf(md + n, "# Chapter %d\n\n", i + 1);
        for (k = 0; k < 4; k++)
            n += sprintf(md + n, "Some words of chapter %d, paragraph %d, long enough to fill a few lines of the page with "
                                 "text that wraps and justifies, again and again, until the line ends.%s\n\n",
                         i + 1, k, i == 5 && k == 2 ? "[^f]" : "");
        if (i == 3) {
            n += sprintf(md + n, "| A | B |\n|---|---|\n");
            for (k = 0; k < 70; k++) n += sprintf(md + n, "| row %d | %d |\n", k, k * k);
            n += sprintf(md + n, "\n");
        }
        n += sprintf(md + n, "## Section %d.1\n\nMore text.\n\n", i + 1);
    }
    n += sprintf(md + n, "[^f]: The note.\n");
    d = open_md(md, (size_t)n, err, sizeof err);
    CHECK(d != NULL, "layout: %s", err);
    if (!d) {
        free(md);
        return;
    }
    pages = apress_page_count(d);
    CHECK(pages >= 8, "%d pages", pages);
    for (p = 0; p < d->npages; p++) {
        apress_page *pg = &d->pages[p];
        int last = pg->npl - 1;
        while (last >= 0 && (pg->pl[last].box->anchor && !strncmp(pg->pl[last].box->anchor, "fn-", 3))) last--;
        if (last >= 0 && pg->pl[last].box->heading && p + 1 < d->npages) heading_at_foot++;
        if (pg->npl >= 2 && pg->pl[1].box->repeat && pg->pl[1].box->repeat == pg->pl[0].box) repeated++;
        for (i = 0; i < pg->npl; i++) {
            apress_box *b = pg->pl[i].box;
            int k, q;
            for (k = 0; k < b->nfns; k++)
                for (q = 0; q < pg->npl; q++)
                    if (pg->pl[q].box->anchor && !strcmp(pg->pl[q].box->anchor, "fn-1")) fn_ok = 1;
        }
    }
    CHECK(heading_at_foot == 0, "no heading at the foot of a page (%d)", heading_at_foot);
    CHECK(repeated >= 1, "a long table repeats its header on the next page");
    CHECK(fn_ok, "the footnote is on the page of its reference");
    for (i = 0; i < apress_toc_count(d); i++) {
        const apress_toc_entry *e = apress_toc_get(d, i);
        apress_box *b = d->toc_box[i] >= 0 ? d->boxes[d->toc_box[i]] : NULL;
        int k, found = 0;
        char num[16];
        snprintf(num, sizeof num, "%d", e->page + 1);
        for (k = 0; b && k < b->nitems; k++)
            if (b->items[k].kind == IT_TEXT && b->items[k].u.text.len == (int)strlen(num) && !memcmp(b->items[k].u.text.s, num, strlen(num))) found = 1;
        if (!found) toc_ok = 0;
    }
    CHECK(apress_toc_count(d) == 24 && toc_ok, "the contents carry the page numbers of the headings");
    {
        uint8_t *a = NULL, *b = NULL, *px = NULL;
        size_t na, nb;
        int w, h;
        CHECK(!apress_build_pdf(d, &a, &na) && !apress_build_pdf(d, &b, &nb) && na == nb && !memcmp(a, b, na), "the same PDF twice");
        CHECK(a && xref_ok(a, na), "the book's xref");
        CHECK(!apress_render_rgba(d, 1, 0.5f, &px, &w, &h) && w == (int)(d->pw * 0.5f), "a page drawn");
        free(a);
        free(b);
        free(px);
    }
    apress_close(d);
    {
        /* R1 F-07: a heading "0": its contents line keeps the title, the page number goes after the leader */
        static const char zero[] = "---\ntoc: true\n---\n# 0\n\nText.\n\n# Two\n\nMore.\n";
        d = open_md(zero, sizeof zero - 1, err, sizeof err);
        CHECK(d && apress_toc_count(d) == 2, "# 0: two contents entries");
        if (d) {
            apress_box *b = d->toc_box[0] >= 0 ? d->boxes[d->toc_box[0]] : NULL;
            const apress_toc_entry *e = apress_toc_get(d, 0);
            int first = -1, last = -1, k;
            char num[16];
            snprintf(num, sizeof num, "%d", e->page + 1);
            for (k = 0; b && k < b->nitems; k++)
                if (b->items[k].kind == IT_TEXT) {
                    if (first < 0) first = k;
                    last = k;
                }
            CHECK(first >= 0 && first < last && b->items[first].u.text.len == 1 && b->items[first].u.text.s[0] == '0', "# 0: the title stays 0");
            CHECK(last > 0 && e->page >= 1 && b->items[last - 1].kind == IT_LINE && b->items[last].u.text.len == (int)strlen(num) &&
                      !memcmp(b->items[last].u.text.s, num, strlen(num)),
                  "# 0: page number %s after the leader", num);
            apress_close(d);
        }
    }
    {
        /* R1 F-08: ::: columns taller than a page, without ::: col: each block once, at full width */
        int hits[6] = {0}, k, q;
        n = sprintf(md, "::: columns\n");
        for (k = 1; k <= 5; k++) {
            n += sprintf(md + n, "UNIQUE_PARA_%d", k);
            for (q = 0; q < 120; q++) n += sprintf(md + n, " words of a long paragraph in a narrow column");
            n += sprintf(md + n, "\n\n");
        }
        n += sprintf(md + n, ":::\n");
        d = open_md(md, (size_t)n, err, sizeof err);
        CHECK(d != NULL, "tall columns: %s", err);
        for (i = 0; d && i < d->nboxes; i++)
            for (k = 0; k < d->boxes[i]->nitems; k++) {
                const apress_item *it = &d->boxes[i]->items[k];
                if (it->kind != IT_TEXT) continue;
                for (q = 0; q + 13 <= it->u.text.len; q++)
                    if (!memcmp(it->u.text.s + q, "UNIQUE_PARA_", 12) && it->u.text.s[q + 12] >= '1' && it->u.text.s[q + 12] <= '5')
                        hits[it->u.text.s[q + 12] - '0']++;
            }
        CHECK(d && hits[1] == 1 && hits[2] == 1 && hits[3] == 1 && hits[4] == 1 && hits[5] == 1, "tall columns: each paragraph once (%d %d %d %d %d)",
              hits[1], hits[2], hits[3], hits[4], hits[5]);
        apress_close(d);
    }
    free(md);
    printf("layout: %d pages; headings kept with their text, table header repeated, footnote on its page, contents filled, "
           "deterministic\n",
           pages);
}

/* ---------------------------------------------------------------- R3: the design system, its defects, its scale */

typedef int (*item_pred)(const apress_item *it, const void *arg);

/* the items of the book (its boxes, the pages' backgrounds, headers and footers) for which f holds */
static int count_items(const apress_doc *d, item_pred f, const void *arg) {
    int i, k, n = 0;
    for (i = 0; i < d->nboxes; i++)
        for (k = 0; k < d->boxes[i]->nitems; k++) n += f(&d->boxes[i]->items[k], arg);
    for (i = 0; i < d->npages; i++) {
        for (k = 0; k < d->pages[i].nunder; k++) n += f(&d->pages[i].under[k], arg);
        for (k = 0; k < d->pages[i].nover; k++) n += f(&d->pages[i].over[k], arg);
    }
    return n;
}

/* the same in the boxes alone (not the pages' headers and footers) */
static int count_box_items(const apress_doc *d, item_pred f, const void *arg) {
    int i, k, n = 0;
    for (i = 0; i < d->nboxes; i++)
        for (k = 0; k < d->boxes[i]->nitems; k++) n += f(&d->boxes[i]->items[k], arg);
    return n;
}

static int is_rect(const apress_item *it, const void *arg) { return it->kind == IT_RECT && it->fill == *(const uint32_t *)arg; }
static int is_text(const apress_item *it, const void *arg) {
    const char *s = (const char *)arg;
    return it->kind == IT_TEXT && it->u.text.len == (int)strlen(s) && !memcmp(it->u.text.s, s, strlen(s));
}
static int is_bar(const apress_item *it, const void *arg) { return it->kind == IT_RECT && it->w == 3.5f && it->fill == *(const uint32_t *)arg; }
static int is_grad(const apress_item *it, const void *arg) {
    const uint32_t *c = (const uint32_t *)arg; /* fill, fill2, direction */
    return it->kind == IT_RECT && it->fill == c[0] && it->fill2 == c[1] && it->grad == c[2];
}
static int is_framed(const apress_item *it, const void *arg) {
    return it->kind == IT_RECT && it->stroke == *(const uint32_t *)arg && it->b == 1;
}

/* the box with a text item equal to s, or -1; the last such box */
static int find_box_last(const apress_doc *d, const char *s) {
    int i, k;
    for (i = d->nboxes - 1; i >= 0; i--)
        for (k = 0; k < d->boxes[i]->nitems; k++)
            if (is_text(&d->boxes[i]->items[k], s)) return i;
    return -1;
}

/* the box with a text item equal to s, or -1 */
static int find_box(const apress_doc *d, const char *s) {
    int i, k;
    for (i = 0; i < d->nboxes; i++)
        for (k = 0; k < d->boxes[i]->nitems; k++)
            if (is_text(&d->boxes[i]->items[k], s)) return i;
    return -1;
}

/* the first text item equal to s */
static const apress_item *find_text(const apress_doc *d, const char *s) {
    int i = find_box(d, s), k;
    for (k = 0; i >= 0 && k < d->boxes[i]->nitems; k++)
        if (is_text(&d->boxes[i]->items[k], s)) return &d->boxes[i]->items[k];
    return NULL;
}

/* the page a box is placed on, or -1 */
static int page_of(const apress_doc *d, int box) {
    int p, q;
    for (p = 0; box >= 0 && p < d->npages; p++)
        for (q = 0; q < d->pages[p].npl; q++)
            if (d->pages[p].pl[q].box == d->boxes[box]) return p;
    return -1;
}

/* the bounding box of a path's points */
static void path_box(const apress_item *it, float *x0, float *y0, float *x1, float *y1) {
    int k, np = 0;
    *x0 = *y0 = 1e30f;
    *x1 = *y1 = -1e30f;
    for (k = 0; k < it->u.path.nops; k++) np += it->u.path.ops[k] == 'C' ? 3 : it->u.path.ops[k] == 'Z' ? 0 : 1;
    for (k = 0; k < np; k++) {
        float x = it->u.path.pts[k * 2], y = it->u.path.pts[k * 2 + 1];
        if (x < *x0) *x0 = x;
        if (x > *x1) *x1 = x;
        if (y < *y0) *y0 = y;
        if (y > *y1) *y1 = y;
    }
}

/* a sink that counts: strokes, filled outlines and their extent, pictures */
typedef struct ksink {
    int strokes, fills, images;
    float x0, y0, x1, y1;
} ksink;
static void ks_fill(void *u, const apress_pt *p, int n, uint32_t c) {
    ksink *k = (ksink *)u;
    int i;
    (void)c;
    k->fills++;
    for (i = 0; i < n; i++) {
        if (p[i].x == APRESS_PT_MOVE) continue;
        if (p[i].x < k->x0) k->x0 = p[i].x;
        if (p[i].x > k->x1) k->x1 = p[i].x;
        if (p[i].y < k->y0) k->y0 = p[i].y;
        if (p[i].y > k->y1) k->y1 = p[i].y;
    }
}
static void ks_stroke(void *u, const apress_pt *p, int n, float w, uint32_t c, int closed) {
    (void)p, (void)n, (void)w, (void)c, (void)closed;
    ((ksink *)u)->strokes++;
}
static void ks_rect(void *u, float x, float y, float w, float h, float r, uint32_t f, uint32_t s, float sw) {
    (void)u, (void)x, (void)y, (void)w, (void)h, (void)r, (void)f, (void)s, (void)sw;
}
static void ks_image(void *u, const uint8_t *px, int iw, int ih, int st, float x, float y, float w, float h, float r) {
    (void)px, (void)iw, (void)ih, (void)st, (void)x, (void)y, (void)w, (void)h, (void)r;
    ((ksink *)u)->images++;
}
static void ks_clip(void *u, float x, float y, float w, float h) { (void)u, (void)x, (void)y, (void)w, (void)h; }

static void ks_run(apress_doc *d, int page, ksink *k) {
    apress_sink s;
    memset(k, 0, sizeof *k);
    k->x0 = k->y0 = 1e30f;
    k->x1 = k->y1 = -1e30f;
    memset(&s, 0, sizeof s);
    s.user = k;
    s.fill = ks_fill;
    s.stroke = ks_stroke;
    s.rect = ks_rect;
    s.image = ks_image;
    s.clip = ks_clip;
    apress_render_sink(d, page, 1, &s);
}

/* S1: the frontmatter's design tokens; none: the theme as it was */
static void test_tokens(void) {
    static const char md[] = "---\nprimary: \"#162436\"\naccent: \"#0F766E\"\npage_bg: \"#F4F1EA\"\ncard_bg: \"#F8F7F4\"\nink: \"#263240\"\n"
                             "ink2: \"#5A6B7C\"\nline: \"#DCE3EB\"\ncode_theme: dark\nheading_style: bar\ntable_style: solid\nfigure_frame: true\n"
                             "toc_depth: 2\ntoc_style: pill\nstrong_mark: true\ntoc: true\n---\n"
                             "# Part 1: One\n\nText with **bold** words.\n\n## Two\n\n### Three\n\n```c\nint x;\n```\n\n"
                             "| Head | B |\n|---|---|\n| 1 | 2 |\n| 3 | 4 |\n\n"
                             "::: figure Cap\n::: svg viewbox=10 10\n<rect width=\"10\" height=\"10\"/>\n:::\n:::\n";
    static const char white[] = "---\npage_bg: \"#FFFFFF\"\naccent: nope\n---\nx\n";
    static const char plain[] = "# A\n\nText **bold**.\n\n## B\n\n```c\nint x;\n```\n\n| H | B |\n|---|---|\n| 1 | 2 |\n";
    char err[200];
    apress_doc *d = open_md(md, sizeof md - 1, err, sizeof err);
    uint32_t c;
    int i, ok = 0, mono;
    CHECK(d != NULL, "tokens: %s", err);
    if (!d) return;
    CHECK(d->th->primary == 0x162436FFu && d->th->accent == 0x0F766EFFu && d->th->link == 0x0F766EFFu && d->th->hl >> 8 == 0x0F766Eu,
          "tokens: primary; accent with the links and the highlight");
    CHECK(d->th->page == 0xF4F1EAFFu && d->th->paint_page && d->th->card == 0xF8F7F4FFu && d->th->ink == 0x263240FFu &&
              d->th->ink2 == 0x5A6B7CFFu && d->th->line == 0xDCE3EBFFu,
          "tokens: page_bg (painted), card_bg, ink, ink2, line");
    c = 0x11161CFFu;
    CHECK(count_items(d, is_rect, &c) >= 1, "code_theme: dark: the code block on #11161C");
    CHECK(find_text(d, "int") && (find_text(d, "int")->fill == 0x7DD3FCFFu || find_text(d, "int")->fill == 0x5EEAD4FFu),
          "code_theme: dark: the dark palette's keywords");
    c = 0x0F766EFFu;
    CHECK(count_items(d, is_bar, &c) == 1, "heading_style: bar: a 3.5 pt accent bar on the H2 alone");
    c = 0x162436FFu;
    CHECK(count_items(d, is_rect, &c) >= 1 && find_text(d, "Head") && find_text(d, "Head")->fill == 0xFFFFFFFFu &&
              (find_text(d, "Head")->flags & IF_BOLD),
          "table_style: solid: the head in the primary colour, its text white and bold");
    c = 0x1624360Du;
    CHECK(count_items(d, is_rect, &c) >= 1, "table_style: solid: stripes of the primary at 5 %%");
    c = 0xDCE3EBFFu;
    CHECK(count_items(d, is_framed, &c) == 1, "figure_frame: a card with a 1 pt border round the figure");
    CHECK(d->toc_depth == 2 && d->ntoc == 2, "toc_depth: 2: the H1 and the H2 only (%d)", d->ntoc);
    c = 0x0F766E26u;
    CHECK(count_items(d, is_rect, &c) == 1, "toc_style: pill: the chapter's first part in an accent capsule");
    CHECK(find_text(d, "Part 1") != NULL, "toc_style: pill: \"Part 1\" before the colon in the capsule");
    mono = apress_font_for(d, '0', ROLE_MONO);
    for (i = 0; i < d->nboxes; i++)
        if (d->boxes[i]->toc >= 0) {
            const apress_item *pn = NULL;
            int k;
            for (k = 0; k < d->boxes[i]->nitems; k++)
                if (d->boxes[i]->items[k].kind == IT_TEXT) pn = &d->boxes[i]->items[k];
            ok += pn && pn->font == mono && (pn->flags & IF_BOLD);
        }
    CHECK(ok == 2, "toc_style: pill: page numbers bold and monospaced (%d of 2)", ok);
    c = 0x0F766E21u;
    CHECK(count_items(d, is_rect, &c) >= 1, "strong_mark: the bold of a paragraph on the accent at 13 %%");
    apress_close(d);
    /* no token: the theme as it was */
    d = open_md(plain, sizeof plain - 1, err, sizeof err);
    if (d) {
        c = 0xA84C12FFu;
        CHECK(d->th->primary == d->th->ink && d->th->paint_page == 1 && d->th->accent == 0xA84C12FFu && count_items(d, is_bar, &c) == 0,
              "no token: the paper theme, no bar");
        c = 0xF1EDE5FFu;
        CHECK(count_items(d, is_rect, &c) >= 1, "no token: the light code block");
        c = 0xA84C1221u;
        CHECK(count_items(d, is_rect, &c) == 0 && find_text(d, "H") && find_text(d, "H")->fill == d->th->ink, "no token: no mark, the plain head");
        apress_close(d);
    }
    d = open_md(white, sizeof white - 1, err, sizeof err);
    if (d) {
        CHECK(d->th->paint_page == 0 && d->th->accent == 0xA84C12FFu && apress_warning_count(d) >= 1,
              "page_bg: #FFFFFF: a clean page; a bad colour: a message, the theme's");
        apress_close(d);
    }
    printf("r3 tokens: primary accent page_bg card_bg ink ink2 line, code_theme, heading_style, table_style, figure_frame, toc_depth, "
           "toc_style, strong_mark; none set: the theme unchanged\n");
}

/* S2: a native axial shading in the PDF; the same gradient in pixels. S5 #12, #14 at the boundary: dashes, a turned text */
static void test_gradient(void) {
    apress_pdf_opts o;
    apress_pdf *pdf;
    uint8_t *out = NULL, *px = NULL;
    size_t n = 0;
    int fid, w = 0, h = 0;
    char err[200];
    apress_doc *d;
    memset(&o, 0, sizeof o);
    o.deterministic = 1;
    o.uncompressed = 1;
    pdf = apress_pdf_create(&o);
    fid = apress_pdf_font_add_memory(pdf, g_font, g_font_size, 0, "t");
    apress_pdf_page_begin(pdf, 300, 200);
    apress_pdf_rect_gradient(pdf, 10, 20, 100, 50, 6, 0xFF0000FFu, 0x0000FFFFu, 1);
    apress_pdf_rect_gradient(pdf, 10, 20, 100, 50, 0, 0xFF0000FFu, 0x0000FFFFu, 2);
    apress_pdf_rect_gradient(pdf, 10, 20, 100, 50, 0, 0xFF0000FFu, 0x0000FFFFu, 3);
    apress_pdf_path_begin(pdf);
    apress_pdf_path_move(pdf, 10, 100);
    apress_pdf_path_line(pdf, 200, 100);
    apress_pdf_path_dash(pdf, 4, 2);
    apress_pdf_path_paint(pdf, 0, 0x000000FFu, 1, 0);
    apress_pdf_text_rotate(pdf, 0, -1);
    apress_pdf_text(pdf, fid, 50, 150, "Up", 2, 10, 0x000000FFu);
    apress_pdf_text_rotate(pdf, 1, 0);
    apress_pdf_text(pdf, fid, 80, 150, "Flat", 4, 10, 0x000000FFu);
    CHECK(apress_pdf_finish(pdf, &out, &n) == 0 && xref_ok(out, n), "gradients: the PDF, its xref");
    CHECK(out && has(out, n, "<< /ShadingType 2 /ColorSpace /DeviceRGB /Coords [10 180 110 180] /Function << /FunctionType 2 /Domain [0 1] "
                             "/C0 [1 0 0] /C1 [0 0 1] /N 1 >> /Extend [true true] >>"),
          "an axial shading: left to right, red to blue, extended");
    CHECK(out && has(out, n, "/Coords [10 180 10 130]") && has(out, n, "/Coords [10 180 110 130]"), "top to bottom; corner to corner");
    CHECK(out && has(out, n, "W n\n/Sh0 sh\nQ") && has(out, n, "/Sh2 sh") && has(out, n, "/Shading <<"),
          "painted in the rectangle's clip with sh; in the resources");
    CHECK(out && has(out, n, "[4 2] 0 d"), "a dashed path: [4 2] 0 d");
    CHECK(out && has(out, n, "0 1 -1 0 50 50 Tm") && has(out, n, "1 0 0 1 80 50 Tm"), "a text turned by rotate(-90), then upright again");
    apress_pdf_free(out);
    apress_pdf_destroy(pdf);
    /* a full-bleed cover in a diagonal gradient: the PDF's shading and the pixels' */
    d = open_md("::: cover\nbg: #FF0000 #0000FF\n:::\n\nx\n", 38, err, sizeof err);
    CHECK(d != NULL, "gradient cover: %s", err);
    if (!d) return;
    out = NULL;
    CHECK(!apress_build_pdf(d, &out, &n) && has(out, n, "/ShadingType 2") && has(out, n, "/C0 [1 0 0] /C1 [0 0 1]") &&
              has(out, n, "/Coords [0 841.89 "),
          "the cover's gradient: a native shading over the page");
    free(out);
    if (!apress_render_rgba(d, 0, 1, &px, &w, &h) && px) {
        const uint8_t *a = px + (2 * (size_t)w + 2) * 4, *b = px + ((size_t)(h - 3) * (size_t)w + (size_t)(w - 3)) * 4;
        const uint8_t *m = px + ((size_t)(h / 2) * (size_t)w + (size_t)(w / 2)) * 4;
        CHECK(a[0] >= 235 && a[2] <= 20 && b[2] >= 235 && b[0] <= 20, "pixels: red at the top left, blue at the bottom right (%d,%d,%d / %d,%d,%d)",
              a[0], a[1], a[2], b[0], b[1], b[2]);
        CHECK(abs(m[0] - 128) <= 16 && abs(m[2] - 128) <= 16 && m[1] <= 16, "pixels: half and half in the middle (%d,%d,%d)", m[0], m[1], m[2]);
        free(px);
    } else
        CHECK(0, "the cover in pixels");
    apress_close(d);
    printf("r3 gradient: /ShadingType 2 (three axes), sh in a clip, the cover's shading, its pixels from red to blue\n");
}

/* S3: the full-bleed cover; ::: svg fullbleed */
static void test_cover_full(void) {
    static const char md[] = "---\ntitle: T\ntoc: true\n---\n::: cover\nbg: #0D1B2A #102A3A\ntop_left: TL\nbadge: B1\nbadge_color: #5EEAD4\n"
                             "kicker: KICK\ntitle: Big title\nsubtitle: Sub **hl** text\nhighlight_color: #5EEAD4\npills: **A** x | **B** y\n"
                             "footer_left: FL\nfooter_sub: FS\nfooter_right: FR\nfooter_right2: FR2\n"
                             "::: svg viewbox=10 10\n<circle cx=\"5\" cy=\"5\" r=\"4\" fill=\"#FF0000\"/>\n:::\n:::\n\n# One\n\nx\n\n"
                             "::: svg fullbleed viewbox=100 100\n<rect width=\"100\" height=\"100\" fill=\"#123456\"/>\n:::\n\n# Two\n\ny\n";
    char err[200];
    apress_doc *d = open_md(md, sizeof md - 1, err, sizeof err);
    uint32_t c[3];
    int i, k, circle = 0, full = 0, contents = 0;
    float glass_bot = 0, gx0 = 0, gy0 = 0, gx1 = 0, gy1 = 0;
    CHECK(d != NULL, "full-bleed cover: %s", err);
    if (!d) return;
    CHECK(d->npages >= 4 && d->pages[0].cover && (d->boxes[0]->flags & FB_COVER), "the cover: a page of its own");
    CHECK(count_items(d, is_text, "ACUENS PRESS") == 0, "no \"ACUENS PRESS\" on a cover with bg");
    CHECK(find_text(d, "TL") && find_text(d, "B1") && find_text(d, "KICK") && find_text(d, "Big title") && find_text(d, "FL") &&
              find_text(d, "FS") && find_text(d, "FR") && find_text(d, "FR2"),
          "top_left, badge, kicker, title, footer_left, footer_sub, footer_right, footer_right2");
    CHECK(find_text(d, "hl") && find_text(d, "hl")->fill == 0x5EEAD4FFu, "subtitle: inline Markdown, its bold in highlight_color");
    CHECK(find_text(d, "KICK")->fill == 0xF59E0BFFu, "kicker: amber unless kicker_color");
    c[0] = 0x0D1B2AFFu, c[1] = 0x102A3AFFu, c[2] = GR_D;
    CHECK(d->boxes[0]->nitems > 0 && is_grad(&d->boxes[0]->items[0], c) && d->boxes[0]->items[0].w == d->pw && d->boxes[0]->items[0].h == d->ph,
          "bg: the whole page in the diagonal gradient");
    c[0] = 0xFFFFFF1Au;
    CHECK(count_items(d, is_rect, c) == 2, "pills: two glass capsules");
    for (k = 0; k < d->boxes[0]->nitems; k++) {
        const apress_item *it = &d->boxes[0]->items[k];
        if (it->kind == IT_RECT && it->fill == 0x0F172A8Cu) glass_bot = it->y + it->h, gx0 = it->x, gy0 = it->y, gx1 = it->x + it->w, gy1 = it->y + it->h;
        if (it->kind == IT_PATH && it->fill == 0xFF0000FFu) {
            float x0, y0, x1, y1;
            path_box(it, &x0, &y0, &x1, &y1);
            circle = x0 >= gx0 && y0 >= gy0 && x1 <= gx1 && y1 <= gy1;
        }
    }
    CHECK(glass_bot > 0 && circle, "the ::: svg inside: drawn in the glass box rgba(15, 23, 42, 0.55)");
    CHECK(glass_bot < d->ph - d->mb - 30 + 0.01f, "the picture never over the footer");
    for (i = 1; i < d->npages; i++) {
        if (d->pages[i].cover && d->pages[i].npl == 1 && d->pages[i].pl[0].box->h == d->ph)
            for (k = 0; k < d->pages[i].pl[0].box->nitems; k++) {
                const apress_item *it = &d->pages[i].pl[0].box->items[k];
                float x0, y0, x1, y1;
                if (it->kind != IT_PATH || it->fill != 0x123456FFu) continue;
                path_box(it, &x0, &y0, &x1, &y1);
                full = x0 < 0.01f && y0 < 0.01f && x1 > d->pw - 0.01f && y1 > d->ph - 0.01f;
            }
        for (k = 0; k < d->pages[i].npl; k++) contents += d->pages[i].pl[k].box->toc >= 0;
    }
    CHECK(full, "::: svg fullbleed: a page of its own, the view box onto the whole page");
    CHECK(contents == 2, "the contents after the cover, once (%d entries)", contents);
    apress_close(d);
    printf("r3 cover: bg gradient, top bar, badge, kicker, title, subtitle with highlight, pills, a ::: svg in glass, footer; "
           "::: svg fullbleed\n");
}

/* S4: ::: banner (its H1 a real one), ::: goal, styled ::: card, ::: toc where it stands, ==@teal:capsules== */
static void test_banner_cards(void) {
    static const char md[] =
        "---\ntoc: true\n---\n# Preface\n\nP.\n\n::: toc\n:::\n\n"
        "::: banner bg=#162436,#1E3A52 kicker=\"CHAPTER 01\" kicker_color=#5EEAD4 goal_bar=#F59E0B\n# Chapter one {#ch01}\n\nIntro.\n\n"
        "::: goal\n**Goal:** learn\n:::\n:::\n\n"
        "::: card head=#0F766E,#0D9488 badge=\"US Equity\" Head card\nA.\n:::\n\n::: card bar=#123456 Bar card\nB.\n:::\n\n"
        "::: card top=#654321 Top card\n::: columns\nL.\n\nR.\n:::\n:::\n\n"
        "::: card dark=true badge=Py Dark card\n```c\nint x;\n```\n:::\n\n::: card align=center Centre\nShort.\n:::\n\n"
        "Pills ==@teal:Call== and ==#B91C1C:Put== here.\n";
    char err[200];
    apress_doc *d = open_md(md, sizeof md - 1, err, sizeof err);
    const apress_item *t;
    uint32_t c[3];
    int i, toc = -1, pg;
    uint8_t *pdf = NULL;
    size_t n = 0;
    CHECK(d != NULL, "banner: %s", err);
    if (!d) return;
    /* the banner's H1 (the contents have its title too: the last one): white, 19 pt, in the contents, the outline, the header */
    i = find_box_last(d, "Chapter one");
    for (t = NULL, pg = 0; i >= 0 && pg < d->boxes[i]->nitems; pg++)
        if (is_text(&d->boxes[i]->items[pg], "Chapter one")) t = &d->boxes[i]->items[pg];
    CHECK(t && t->fill == 0xFFFFFFFFu && t->a == 19, "banner: its # title white, 19 pt");
    CHECK(d->ntoc == 2 && d->toc[1].level == 1 && !strcmp(d->toc[1].id, "ch01") && apress_anchor_find(d, "ch01") &&
              d->toc[1].page == apress_anchor_find(d, "ch01")->page,
          "banner: its H1 in the contents, with its anchor and page");
    pg = page_of(d, find_box_last(d, "Chapter one"));
    CHECK(pg >= 0 && d->pages[pg].chapter && !strcmp(d->pages[pg].chapter, "Chapter one"), "banner: its H1 the chapter of the header");
    CHECK(!apress_build_pdf(d, &pdf, &n) && has(pdf, n, "/Outlines") && has(pdf, n, "/Count 2"), "banner: its H1 in the PDF's outline");
    free(pdf);
    c[0] = 0x162436FFu, c[1] = 0x1E3A52FFu, c[2] = GR_D;
    CHECK(count_items(d, is_grad, c) == 1, "banner: bg=#a,#b: a diagonal gradient");
    CHECK(find_text(d, "CHAPTER 01") && find_text(d, "CHAPTER 01")->fill == 0x5EEAD4FFu, "banner: kicker and kicker_color");
    CHECK(find_text(d, "Intro.") && find_text(d, "Intro.")->fill == 0xCBD5E1FFu, "banner: its paragraphs #CBD5E1");
    c[0] = 0xF59E0BFFu;
    CHECK(count_items(d, is_rect, c) == 1 && find_text(d, "Goal:") && find_text(d, "Goal:")->fill == 0xFCD34DFFu,
          "goal: the goal_bar, its bold amber");
    c[0] = 0xFFFFFF17u;
    CHECK(count_items(d, is_rect, c) == 1, "goal: white at 9 %%");
    /* ::: toc where it stands, and only there */
    for (i = 0; i < d->nboxes && toc < 0; i++)
        if (d->boxes[i]->toc >= 0) toc = i;
    /* R4 (F-16): the contents' page has "Contents" as its running header too: counted in the boxes, the contents are once */
    CHECK(toc > find_box(d, "Preface") && toc < find_box_last(d, "Chapter one") && count_box_items(d, is_text, "Contents") == 1,
          "::: toc: the contents after the preface, before chapter one, once");
    /* styled cards */
    c[0] = 0x0F766EFFu, c[1] = 0x0D9488FFu, c[2] = GR_H;
    CHECK(count_items(d, is_grad, c) == 2 && find_text(d, "Head card") && find_text(d, "Head card")->fill == 0xFFFFFFFFu,
          "card head=#a,#b: a gradient bar across the top, the title white");
    CHECK(find_text(d, "US Equity") && find_text(d, "US Equity")->fill == 0xFFFFFFFFu, "card badge=\"US Equity\": on the head");
    c[0] = 0x123456FFu;
    CHECK(count_items(d, is_rect, c) == 1, "card bar=: the left bar");
    c[0] = 0x654321FFu;
    i = find_box(d, "L.");
    CHECK(count_items(d, is_rect, c) == 1 && i >= 0 && d->boxes[i]->nframes >= 1 &&
              d->frames[d->boxes[i]->frames[d->boxes[i]->nframes - 1]].top == 0x654321FFu && find_box(d, "R.") == i,
          "card top=: the top bar; ::: columns inside the card");
    /* R4 (F-15): the code of a dark card on the card itself (one #11161C ground, no frame of its own); the badge teal on its bar */
    c[0] = 0x11161CFFu;
    CHECK(count_items(d, is_rect, c) == 1, "card dark=true: the card on #11161C, its code on the card itself");
    c[0] = 0x1A222CFFu;
    CHECK(count_items(d, is_rect, c) == 2 && find_text(d, "Py") && find_text(d, "Py")->fill == 0x5EEAD4FFu, "card dark=true: the #1A222C head");
    t = find_text(d, "Short.");
    CHECK(t && t->x + apress_measure(d, "Short.", 6, t->a, ROLE_BODY) / 2 - d->cw / 2 < 1 &&
              t->x + apress_measure(d, "Short.", 6, t->a, ROLE_BODY) / 2 - d->cw / 2 > -1,
          "card align=center: centred");
    /* capsules */
    c[0] = 0x0F766E26u;
    CHECK(count_items(d, is_rect, c) == 1 && find_text(d, "Call") && find_text(d, "Call")->fill == 0x0F766EFFu &&
              (find_text(d, "Call")->flags & IF_BOLD),
          "==@teal:Call==: a teal capsule, its text bold");
    c[0] = 0xB91C1C26u;
    CHECK(count_items(d, is_rect, c) == 1 && find_text(d, "Put") && find_text(d, "Put")->fill == 0xB91C1CFFu, "==#B91C1C:Put==");
    apress_close(d);
    printf("r3 banner and cards: banner (H1 in contents, outline, header), goal, card head/badge/bar/top/dark/align + columns, "
           "::: toc in place, capsules\n");
}

/* the code points of a math box's texts */
static int math_has(const apress_mbox *m, uint32_t want) {
    int i;
    for (i = 0; i < m->n; i++)
        if (m->items[i].kind == IT_TEXT) {
            size_t k = 0;
            uint32_t cp;
            while (apress_utf8_next(m->items[i].u.text.s, (size_t)m->items[i].u.text.len, &k, &cp))
                if (cp == want) return 1;
        }
    return 0;
}

/* the widest path of a math box */
static float math_path_w(const apress_mbox *m) {
    int i;
    float best = 0;
    for (i = 0; i < m->n; i++)
        if (m->items[i].kind == IT_PATH) {
            float x0, y0, x1, y1;
            path_box(&m->items[i], &x0, &y0, &x1, &y1);
            if (x1 - x0 > best) best = x1 - x0;
        }
    return best;
}

/* every text item of a box list within [lo, hi] */
static int texts_within(apress_doc *d, const apress_item *p, int n, float lo, float hi) {
    int i;
    for (i = 0; i < n; i++)
        if (p[i].kind == IT_TEXT && (p[i].x < lo - 0.5f || p[i].x + apress_measure(d, p[i].u.text.s, p[i].u.text.len, p[i].a, ROLE_BODY) > hi + 0.5f))
            return 0;
    return 1;
}

/* S5: the fourteen defects of the books in print */
static void test_defects(void) {
    char err[200], md[4000];
    apress_doc *d = open_md("x", 1, err, sizeof err), *e;
    apress_mbox m;
    apress_ivec v;
    float h = 0, wide, narrow;
    int w0, i, n;
    static const uint32_t CAL[8] = {0x212C, 0x2130, 0x2131, 0x210B, 0x2110, 0x2112, 0x2133, 0x211B};
    if (!d) return;
    /* #1 \mathcal and \mathscr: the Letterlike capitals, never the holes of U+1D49C. The test font has none of
     * them ("no font has U+212C"): a hole's message or a math message is what must never come */
    w0 = apress_warning_count(d);
    apress_math(d, "\\mathcal{BEFHILMR} \\mathscr{F}", 30, 10, 0, 0x000000FFu, 1, &m);
    for (i = n = 0; i < 8; i++) n += math_has(&m, CAL[i]);
    for (i = w0; i < apress_warning_count(d); i++)
        if (strstr(apress_warning_get(d, i), "U+1D4") || strstr(apress_warning_get(d, i), "math")) n = -100;
    CHECK(n == 8 && !math_has(&m, 0x1D49D) && !math_has(&m, 0x1D4A1), "#1 \\mathcal{B E F H I L M R}: U+212C ... U+211B, no hole");
    /* #6 \widehat, \widetilde: as wide as their body */
    apress_math(d, "\\widehat{f+g+h}", 15, 10, 0, 0x000000FFu, 1, &m);
    wide = math_path_w(&m) / m.w;
    apress_math(d, "\\hat{f+g+h}", 11, 10, 0, 0x000000FFu, 1, &m);
    narrow = math_path_w(&m) / m.w;
    CHECK(wide > 0.85f && narrow < 0.5f, "#6 \\widehat spans its body (%.2f), \\hat does not (%.2f)", wide, narrow);
    apress_math(d, "\\widetilde{xyz}", 15, 10, 0, 0x000000FFu, 1, &m);
    CHECK(math_path_w(&m) / m.w > 0.85f, "#6 \\widetilde spans its body");
    /* #9 \text{P\&L}: the characters */
    w0 = apress_warning_count(d);
    apress_math(d, "\\text{P\\&L 5\\% a\\_b \\$ \\{\\}} = x \\& y", 37, 10, 0, 0x000000FFu, 1, &m);
    memset(&v, 0, sizeof v);
    v.p = m.items, v.n = m.n;
    CHECK(count_text(&v, "P&L 5% a_b $ {}") == 1 && apress_warning_count(d) == w0, "#9 \\text{P\\&L 5\\%% a\\_b \\$ \\{\\}}: no backslash, no message");
    /* #5 a legend of eight series wraps in a narrow chart */
    {
        int k;
        n = sprintf(md, "x: 1, 2\n");
        for (k = 0; k < 8; k++) n += sprintf(md + n, "series \"Series number %d\": %d, %d\n", k, k, k + 1);
        memset(&v, 0, sizeof v);
        CHECK(apress_chart(d, md, n, 200, &v, &h, 1) == 0 && texts_within(d, v.p, v.n, 0, 200), "#5 eight series' legend wraps inside 200 pt");
        apress_iv_free(&v);
    }
    /* #10 - #14: SVG */
    {
        static const char defs[] = "<defs><marker id=\"a\" markerWidth=\"4\"><path d=\"M0,0 L6,3 L0,6 Z\" fill=\"#FF0000\"/></marker>"
                                   "<linearGradient id=\"g\"><stop offset=\"0\"/></linearGradient></defs>"
                                   "<line x1=\"10\" y1=\"50\" x2=\"90\" y2=\"50\" stroke=\"#000000\" marker-end=\"url(#a)\"/>";
        static const char col[] = "<rect width=\"10\" height=\"10\" fill=\"rgba(255,0,0,0.5)\"/><rect width=\"10\" height=\"10\" fill=\"#00FF0080\"/>"
                                  "<rect width=\"10\" height=\"10\" fill=\"rgb(0, 0, 255)\"/>";
        static const char dash[] = "<path d=\"M0 10 L100 10\" stroke=\"#000\" stroke-dasharray=\"4 2\"/>";
        static const char ent[] = "<text x=\"0\" y=\"10\">A &amp; B &lt;C&gt; &#65;&#x42;&quot;</text>";
        static const char rot[] = "<text x=\"10\" y=\"50\" transform=\"rotate(-90 10 50)\" font-family=\"DejaVu Sans Mono\">Y</text>";
        memset(&v, 0, sizeof v);
        w0 = apress_warning_count(d);
        CHECK(apress_svg(d, defs, (int)sizeof defs - 1, "viewbox=100 100", 100, &v, &h, 1) == 0 && v.n == 4 && v.p[2].fill == 0xFF0000FFu &&
                  v.p[2].u.path.pts[0] == 90 && v.p[2].u.path.pts[1] == 50 && v.p[2].u.path.pts[2] == 96 && apress_warning_count(d) == w0,
              "#10 <defs> skipped (no marker at 0, 0), marker-end: the marker's own red triangle at the line's end, no message");
        apress_iv_free(&v);
        memset(&v, 0, sizeof v);
        CHECK(apress_svg(d, col, (int)sizeof col - 1, "viewbox=10 10", 10, &v, &h, 1) == 0 && v.n == 5 && v.p[1].fill == 0xFF000080u &&
                  v.p[2].fill == 0x00FF0080u && v.p[3].fill == 0x0000FFFFu,
              "#11 rgba(), #rrggbbaa, rgb()");
        apress_iv_free(&v);
        memset(&v, 0, sizeof v);
        CHECK(apress_svg(d, dash, (int)sizeof dash - 1, "viewbox=100 20", 100, &v, &h, 1) == 0 && v.n == 3 && v.p[1].b == 4 && v.p[1].c == 2,
              "#12 stroke-dasharray: 4 on, 2 off");
        apress_iv_free(&v);
        memset(&v, 0, sizeof v);
        CHECK(apress_svg(d, ent, (int)sizeof ent - 1, "viewbox=100 20", 100, &v, &h, 1) == 0 && count_text(&v, "A & B <C> AB\""),
              "#13 XML entities in <text>");
        apress_iv_free(&v);
        memset(&v, 0, sizeof v);
        CHECK(apress_svg(d, rot, (int)sizeof rot - 1, "viewbox=100 100", 100, &v, &h, 1) == 0 && v.n == 3 && v.p[1].b < -1.5707f &&
                  v.p[1].b > -1.5709f && apress_fabsf(v.p[1].x - 10) < 1e-4f && apress_fabsf(v.p[1].y - 50) < 1e-4f &&
                  v.p[1].font == apress_font_for(d, 'Y', ROLE_MONO),
              "#14 rotate(-90 10 50) about its point; font-family mono");
        apress_iv_free(&v);
    }
    apress_close(d);
    /* #12 and #14 in pixels: the dashes of a path, a turned text taller than wide */
    n = sprintf(md, "::: svg viewbox=100 100\n<path d=\"M0 10 L100 10\" stroke=\"#000\" stroke-dasharray=\"4 2\"/>\n:::\n");
    d = open_md(md, (size_t)n, err, sizeof err);
    if (d) {
        ksink k;
        ks_run(d, 0, &k);
        CHECK(k.strokes >= 12, "#12 a dashed path in pixels: its dashes (%d strokes)", k.strokes);
        apress_close(d);
    }
    n = sprintf(md, "---\nheader: none\nfooter: none\n---\n::: svg viewbox=200 200\n"
                    "<text x=\"100\" y=\"100\" font-size=\"20\" transform=\"rotate(-90 100 100)\">WWWWWW</text>\n:::\n");
    d = open_md(md, (size_t)n, err, sizeof err);
    if (d) {
        ksink k;
        ks_run(d, 0, &k);
        CHECK(k.fills >= 1 && k.y1 - k.y0 > 2 * (k.x1 - k.x0), "#14 the turned text in pixels: taller than wide (%.0f x %.0f)", k.x1 - k.x0,
              k.y1 - k.y0);
        apress_close(d);
    }
    /* #2 footnotes inside ::: columns and ::: figure: on the page, their links whole */
    n = sprintf(md, "::: columns\nLeft[^a].\n\nRight.\n:::\n\n::: figure Cap\nInside[^b].\n:::\n\n[^a]: Note a.\n[^b]: Note b.\n");
    d = open_md(md, (size_t)n, err, sizeof err);
    if (d) {
        int notes = 0, links = 0, pg, q, k;
        for (pg = 0; pg < d->npages; pg++)
            for (q = 0; q < d->pages[pg].npl; q++) {
                const apress_box *b = d->pages[pg].pl[q].box;
                notes += b->anchor && (!strcmp(b->anchor, "fn-1") || !strcmp(b->anchor, "fn-2"));
                for (k = 0; k < b->nitems; k++)
                    links += b->items[k].kind == IT_LINK && b->items[k].u.href && !strncmp(b->items[k].u.href, "#fn-", 4);
            }
        CHECK(notes == 2 && links == 2 && apress_warning_count(d) == 0, "#2 footnotes in columns and figures: on the page, linked (%d, %d)", notes,
              links);
        apress_close(d);
    }
    /* #3 a long caption wraps, centred, inside the column */
    n = sprintf(md, "::: figure ");
    for (i = 0; i < 30; i++) n += sprintf(md + n, "caption words ");
    n += sprintf(md + n, "\n::: svg viewbox=10 10\n<rect width=\"10\" height=\"10\"/>\n:::\n:::\n");
    d = open_md(md, (size_t)n, err, sizeof err);
    if (d) {
        i = find_box(d, "caption words");
        if (i < 0)
            for (i = 0; i < d->nboxes && !d->boxes[i]->anchor; i++) {}
        {
            float y0 = -1, y1 = -1;
            int k;
            for (k = 0; i < d->nboxes && k < d->boxes[i]->nitems; k++)
                if (d->boxes[i]->items[k].kind == IT_TEXT) {
                    if (y0 < 0) y0 = d->boxes[i]->items[k].y;
                    y1 = d->boxes[i]->items[k].y;
                }
            CHECK(i < d->nboxes && texts_within(d, d->boxes[i]->items, d->boxes[i]->nitems, 0, d->cw) && y1 > y0 + 5,
                  "#3 a long caption: lines inside the column");
        }
        apress_close(d);
    }
    /* #4 a long subtitle on the classic cover */
    n = sprintf(md, "::: cover\ntitle: T\nsubtitle: ");
    for (i = 0; i < 25; i++) n += sprintf(md + n, "subtitle words ");
    n += sprintf(md + n, "\n:::\n\nx\n");
    d = open_md(md, (size_t)n, err, sizeof err);
    if (d) {
        CHECK(texts_within(d, d->boxes[0]->items, d->boxes[0]->nitems, d->ml, d->pw - d->mr), "#4 a long cover subtitle: lines inside the page");
        apress_close(d);
    }
    /* #7 GFM: \| in a cell, code included, is a pipe */
    n = sprintf(md, "| a | b |\n|---|---|\n| `\\|S-K\\|` | x\\|y |\n");
    d = open_md(md, (size_t)n, err, sizeof err);
    if (d) {
        CHECK(find_text(d, "|S-K|") && find_text(d, "x|y"), "#7 `\\|S-K\\|` and x\\|y in a table: pipes, no backslash");
        apress_close(d);
    }
    /* #8 no rivers: narrow columns ragged right; a line that would stretch too far left as it is */
    n = sprintf(md, "::: columns\n");
    for (i = 0; i < 12; i++) n += sprintf(md + n, "words in a narrow column ");
    n += sprintf(md + n, "\n\nright\n:::\n\nGo ");
    e = open_md("x", 1, err, sizeof err); /* a line of "Go" and a word of three quarters: a quarter to stretch over one space */
    w0 = e ? (int)(e->cw * 0.75f / (e->base * 0.6f)) - 3 : 40;
    apress_close(e);
    for (i = 0; i < w0; i++) md[n++] = 'x';
    md[n++] = ' ';
    for (i = 0; i < w0; i++) md[n++] = 'y';
    n += sprintf(md + n, " end.\n");
    d = open_md(md, (size_t)n, err, sizeof err);
    if (d) {
        int b, k, stretched = 0;
        for (b = 0; b < d->nboxes; b++)
            for (k = 0; k < d->boxes[b]->nitems; k++) {
                const apress_item *it = &d->boxes[b]->items[k];
                int q, cps = 0;
                size_t j = 0;
                uint32_t cp;
                if (it->kind != IT_TEXT || !it->u.text.extra) continue;
                while (apress_utf8_next(it->u.text.s, (size_t)it->u.text.len, &j, &cp)) cps++;
                for (q = 0; q < cps; q++)
                    if (it->u.text.extra[q] > 0.5f) stretched++;
            }
        CHECK(stretched == 0, "#8 narrow columns and an over-stretched line: no space stretched (%d)", stretched);
        apress_close(d);
    }
    /* #8 the rule stands: a wide paragraph is still justified */
    n = 0;
    for (i = 0; i < 40; i++) n += sprintf(md + n, "justified words %d ", i);
    d = open_md(md, (size_t)n, err, sizeof err);
    if (d) {
        int b, k, any = 0;
        for (b = 0; b < d->nboxes; b++)
            for (k = 0; k < d->boxes[b]->nitems; k++) any += d->boxes[b]->items[k].kind == IT_TEXT && d->boxes[b]->items[k].u.text.extra != NULL;
        CHECK(any > 0, "#8 a wide paragraph: still justified");
        apress_close(d);
    }
    printf("r3 defects: \\mathcal, footnotes in columns and figures, captions, cover subtitles and legends wrap, \\widehat, "
           "GFM \\|, no rivers, \\text{P\\&L}, <defs> and markers, rgba, dashes, entities, rotate and mono\n");
}

/* S5 #15 - #18: a page per section, each with an anchored heading, a card frame, links and a footnote; parsed,
 * laid out and written as PDF: every stage linear */
static double g_epub_t;     /* 1.1: the last scale book's EPUB, seconds */
static const char *g_scale_epub;

static double scale_book(int sections, const char *pdf_path, int *pages, int *frames, int *anchors, int *warnings) {
    size_t cap = (size_t)sections * 220 + 200;
    char *md = (char *)malloc(cap), err[200];
    int n, i;
    double t0, t = -1;
    apress_doc *d;
    uint8_t *pdf = NULL;
    size_t np = 0;
    if (!md) return -1;
    n = sprintf(md, "---\ntitle: Scale\ntoc: true\n---\n");
    for (i = 0; i < sections; i++)
        n += sprintf(md + n, "## Section %d {#s%d}\n\n::: card Card %d\nSee [section %d](#s%d) and [the first](#s0)[^n%d].\n:::\n\n"
                             "[^n%d]: Note %d.\n\n\\pagebreak\n\n",
                     i, i, i, i / 2, i / 2, i, i, i);
    t0 = apress_os_now();
    d = open_md(md, (size_t)n, err, sizeof err);
    if (d && !apress_build_pdf(d, &pdf, &np)) {
        t = apress_os_now() - t0;
        *pages = apress_page_count(d);
        *frames = d->nframes;
        *anchors = d->nanchors;
        *warnings = apress_warning_count(d);
        CHECK(xref_ok(pdf, np), "scale: %d sections: the xref", sections);
        if (pdf_path && apress_os_write(pdf_path, pdf, np)) CHECK(0, "scale: cannot write %s", pdf_path);
        free(pdf);
        pdf = NULL;
        { /* 1.1: its EPUB (the reader's fonts, no cover) */
            apress_epub_opts eo;
            char why[200];
            double t1 = apress_os_now();
            memset(&eo, 0, sizeof eo);
            eo.no_cover = 1;
            CHECK(!apress_build_epub(d, &eo, &pdf, &np), "scale: %d sections: the EPUB", sections);
            g_epub_t = apress_os_now() - t1;
            CHECK(apress_epub_check(pdf, np, why, sizeof why) > 6 && d->epub.chapters == sections, "scale: %d sections: its container, a chapter each (%d, %s)",
                  sections, d->epub.chapters, why);
            if (pdf_path && g_scale_epub && apress_os_write(g_scale_epub, pdf, np)) CHECK(0, "scale: cannot write %s", g_scale_epub);
        }
    }
    free(pdf);
    apress_close(d);
    free(md);
    return t;
}

/* the book of `sections` sections (its PDF for pdf_audit.py); then four and sixteen times as many: the second must
 * take about four times as long as the first (R2: twenty times, its quadratic stages showing) */
static void scale(const char *pdf_path, int sections) {
    int pages = 0, frames = 0, anchors = 0, warnings = 0, p4 = 0, i;
    double one = scale_book(sections, pdf_path, &pages, &frames, &anchors, &warnings), small = 1e9, big = 1e9, e1 = g_epub_t, es = 1e9, eb = 1e9;
    CHECK(pages >= sections && frames >= sections && anchors >= sections && warnings == 0,
          "scale: %d pages, %d card frames, %d anchors, %d messages", pages, frames, anchors, warnings);
    for (i = 0; i < 2; i++) { /* the best of two: the clock's noise out */
        double t = scale_book(sections * 4, NULL, &p4, &frames, &anchors, &warnings);
        if (t >= 0 && t < small) small = t;
        if (g_epub_t < es) es = g_epub_t;
        t = scale_book(sections * 16, NULL, &pages, &frames, &anchors, &warnings);
        if (t >= 0 && t < big) big = t;
        if (g_epub_t < eb) eb = g_epub_t;
    }
    CHECK(eb <= es * 8 + 0.1, "scale: the EPUB linear: four times the book in %.0f ms against %.0f ms (quadratic: sixteen times)", eb * 1000, es * 1000);
#if !defined(__SANITIZE_ADDRESS__) && !defined(APRESS_SANITIZED)
    CHECK(sections != 1000 || e1 <= 0.3, "scale: the EPUB of 1000 sections within 300 ms (%.0f ms)", e1 * 1000);
#endif
    printf("epub scale: %d sections -> EPUB 3.3 in %.0f ms; four and sixteen times as many in %.0f and %.0f ms: ratio %.2f (linear 4)\n", sections,
           e1 * 1000, es * 1000, eb * 1000, es > 0 ? eb / es : 0);
    CHECK(big <= small * 8 + 0.25, "scale: linear: four times the book in %.0f ms against %.0f ms (quadratic: sixteen times)", big * 1000,
          small * 1000);
    printf("r3 scale: %d sections (card, anchor, links, footnote each) -> PDF in %.0f ms%s%s; %d pages in %.0f ms, %d pages in %.0f ms: "
           "ratio %.2f (linear 4, quadratic 16)\n",
           sections, one * 1000, pdf_path ? ": " : "", pdf_path ? pdf_path : "", p4, small * 1000, pages, big * 1000, small > 0 ? big / small : 0);
}

/* S5 #17: page numbers of six digits (a hundred thousand pages): the contents' leader never runs backwards */
static void toc_digits(void) {
    char *md = (char *)malloc(2000000), err[200];
    apress_doc *d, *p = open_md("x", 1, err, sizeof err);
    int n, i, k, cut = p ? (int)((p->cw - p->base * 1.04f * 3.8f) / (p->base * 1.04f * 0.6f)) - 1 : 40, ok = 0;
    apress_close(p);
    if (!md) return;
    n = sprintf(md, "---\ntoc: true\n---\n");
    for (i = 0; i < 100050; i++) n += sprintf(md + n, "p\n\n\\pagebreak\n\n");
    md[n++] = '#', md[n++] = ' ';
    for (i = 0; i < cut; i++) md[n++] = 'a'; /* a title just short of its ellipsis: the leader starts far right */
    n += sprintf(md + n, "\n\nx\n");
    d = open_md(md, (size_t)n, err, sizeof err);
    CHECK(d && d->npages > 100000 && d->ntoc == 1 && d->toc[0].page >= 99999, "a hundred thousand pages (%d)", d ? d->npages : 0);
    for (i = 0; d && i < d->nboxes; i++)
        if (d->boxes[i]->toc == 0)
            for (k = 1; k < d->boxes[i]->nitems; k++) {
                const apress_item *pn = &d->boxes[i]->items[k], *ld = &d->boxes[i]->items[k - 1];
                if (pn->kind == IT_TEXT && ld->kind == IT_LINE)
                    ok = pn->u.text.len == 6 && ld->w >= ld->x && pn->x + apress_measure(d, pn->u.text.s, 6, pn->a, ROLE_BODY) <= d->cw + 0.01f;
            }
    CHECK(ok, "#17 a six-digit page number: in its place, the leader's end never before its start");
    printf("r3 contents: a page number of six digits on a %d-page book, its leader whole\n", d ? d->npages : 0);
    apress_close(d);
    free(md);
}

/* ---------------------------------------------------------------- R4: editorial precision, the PDF's end, the page tree */

static apress_doc *open_str(const char *md, char *err, size_t cap) { return open_md(md, strlen(md), err, cap); }

/* the content streams of a PDF, inflated and joined (font programs and images left out): the operators to count */
static void pdf_ops(const uint8_t *p, size_t n, apress_buf *out) {
    size_t i;
    memset(out, 0, sizeof *out);
    for (i = 1; i + 7 < n; i++) {
        size_t o = i, len;
        const char *dict;
        if (memcmp(p + i, "stream\n", 7) || p[i - 1] != '\n') continue;
        while (o > 4 && memcmp(p + o - 4, "obj\n", 4)) o--; /* the object's dictionary: between "obj" and "stream" */
        dict = (const char *)p + o;
        if (o <= 4 || i - o > 400) continue;
        {
            char head[401];
            memcpy(head, dict, i - o);
            head[i - o] = 0;
            if (strstr(head, "/Length1") || strstr(head, "/Subtype") || !strstr(head, "/Length ")) continue;
            len = (size_t)strtoul(strstr(head, "/Length ") + 8, NULL, 10);
            if (i + 7 + len > n) continue;
            if (strstr(head, "/FlateDecode")) {
                apress_buf z;
                memset(&z, 0, sizeof z);
                if (!apress_zlib_decompress(p + i + 7, len, &z, (size_t)64 << 20)) apress_buf_put(out, z.p, z.n);
                apress_buf_free(&z);
            } else
                apress_buf_put(out, p + i + 7, len);
            apress_buf_byte(out, '\n');
        }
    }
}

/* the lines of a content stream equal to s */
static int op_count(const apress_buf *b, const char *s) {
    size_t k = strlen(s), i;
    int c = 0;
    for (i = 0; i + k + 1 <= b->n; i++)
        if ((i == 0 || b->p[i - 1] == '\n') && !memcmp(b->p + i, s, k) && b->p[i + k] == '\n') c++;
    return c;
}

/* "2 Tr" lines of a book's PDF (-1: no PDF) */
static int bold_strokes(apress_doc *d, int *any_tr) {
    uint8_t *pdf = NULL;
    size_t n = 0;
    apress_buf ops;
    int c = -1;
    if (apress_build_pdf(d, &pdf, &n)) return -1;
    pdf_ops(pdf, n, &ops);
    c = op_count(&ops, "2 Tr");
    if (any_tr) *any_tr = c + op_count(&ops, "0 Tr");
    apress_buf_free(&ops);
    free(pdf);
    return c;
}

/* an object of a PDF through its xref table: its text from "N 0 obj" to "endobj", copied (NULL: none) */
static char *pdf_obj(const uint8_t *p, size_t n, long num) {
    size_t sx = n, e;
    long x, off;
    char *s;
    while (sx > 9 && memcmp(p + sx - 9, "startxref", 9)) sx--;
    x = strtol((const char *)p + sx, NULL, 10);
    if (x <= 0 || (size_t)x >= n || memcmp(p + x, "xref\n0 ", 7)) return NULL;
    for (e = (size_t)x + 7; e < n && p[e] != '\n'; e++) {}
    off = strtol((const char *)p + e + 1 + (size_t)num * 20, NULL, 10);
    if (off <= 0 || (size_t)off >= n) return NULL;
    for (e = (size_t)off; e + 6 < n && memcmp(p + e, "endobj", 6); e++) {}
    if (!(s = (char *)malloc(e - (size_t)off + 1))) return NULL;
    memcpy(s, p + off, e - (size_t)off);
    s[e - (size_t)off] = 0;
    return s;
}

/* the page tree under object num: every node's /Kids at most 64, each kid's /Parent its node, a node's /Count the pages under
 * it, every page at the same depth. Returns the pages (-1: a fault); *nodes: the /Pages nodes met */
static int tree_walk(const uint8_t *p, size_t n, long num, long parent, int depth, int *leaf, int *nodes) {
    char *o = pdf_obj(p, n, num), *k;
    int total = 0, kids = 0;
    long cnt;
    if (!o) return -1;
    if (parent && (!(k = strstr(o, "/Parent ")) || strtol(k + 8, NULL, 10) != parent)) total = -1;
    else if (strstr(o, "/Type /Pages")) {
        (*nodes)++;
        cnt = (k = strstr(o, "/Count ")) ? strtol(k + 7, NULL, 10) : -1;
        for (k = strstr(o, "/Kids [") ? strstr(o, "/Kids [") + 7 : NULL; k && *k && *k != ']' && total >= 0;) {
            char *e;
            long kid = strtol(k, &e, 10);
            int t;
            if (e == k) break;
            kids++;
            t = tree_walk(p, n, kid, num, depth + 1, leaf, nodes);
            total = t < 0 ? -1 : total + t;
            k = strstr(e, " R") ? strstr(e, " R") + 2 : NULL;
            while (k && (*k == ' ' || *k == '\n')) k++;
        }
        if (kids > 64 || total != cnt) total = -1;
    } else if (strstr(o, "/Type /Page")) {
        total = *leaf < 0 || *leaf == depth ? 1 : -1;
        *leaf = depth;
    } else
        total = -1;
    free(o);
    return total;
}

/* F-11: %%EOF; F-18: the balanced page tree, the size of a book */
static void test_r4_pdf(void) {
    static const int NP[4] = {1, 64, 65, 4097};
    int r;
    for (r = 0; r < 4; r++) {
        apress_pdf_opts o;
        apress_pdf *pdf;
        uint8_t *out = NULL;
        size_t n = 0;
        int k, leaf = -1, nodes = 0, pages;
        memset(&o, 0, sizeof o);
        o.deterministic = 1;
        pdf = apress_pdf_create(&o);
        for (k = 0; k < NP[r]; k++) {
            apress_pdf_page_begin(pdf, 300, 200);
            apress_pdf_rect(pdf, 10, 10, 20, 20, 0, 0x000000FFu, 0, 0);
        }
        CHECK(apress_pdf_finish(pdf, &out, &n) == 0 && xref_ok(out, n), "%d pages: written, the xref exact", NP[r]);
        CHECK(out && n > 7 && !memcmp(out + n - 7, "\n%%EOF\n", 7) && has(out, n, "startxref\n") && !has(out, n, "\n%EOF"),
              "F-11 the file ends with %%%%EOF (ISO 32000-1 7.5.5), never %%EOF alone");
        pages = out ? tree_walk(out, n, 2, 0, 0, &leaf, &nodes) : -1;
        CHECK(pages == NP[r], "F-18 %d pages: the tree's counts, parents and at most 64 kids a node (%d pages found)", NP[r], pages);
        CHECK(nodes == (NP[r] <= 64 ? 1 : NP[r] <= 4096 ? 1 + (NP[r] + 63) / 64 : 1 + (NP[r] + 63) / 64 + 2) && leaf == (NP[r] <= 64 ? 1 : NP[r] <= 4096 ? 2 : 3),
              "F-18 %d pages: %s (%d nodes, every page at depth %d)", NP[r], NP[r] <= 64 ? "flat under the root" : "a balanced 64-ary tree", nodes, leaf);
        apress_pdf_free(out);
        apress_pdf_destroy(pdf);
    }
    {
        char err[200], path[64];
        uint8_t *data = NULL;
        size_t sz = 0;
        FILE *f;
        apress_doc *d = apress_open_memory("x", ((size_t)256 << 20) + 1, NULL, err, sizeof err);
        CHECK(!d && strstr(err, "larger than 256 MB"), "F-18 a book over 256 MB in memory: \"%s\"", err);
        d = apress_open_file("no-such-book-r4.md", NULL, err, sizeof err);
        CHECK(!d && strstr(err, "cannot read no-such-book-r4.md"), "F-18 a missing book: \"%s\"", err);
        snprintf(path, sizeof path, "test-press-r4-%u.md", (unsigned)rnd());
        f = fopen(path, "wb");
        if (f) {
            fputs("# A book of twenty-four bytes\n", f);
            fclose(f);
            CHECK(apress_os_read(path, &data, &sz, 8) == -2 && !data, "F-18 a file over the limit: told apart (-2)");
            CHECK(apress_os_read(path, &data, &sz, 1 << 20) == 0 && sz == 30, "F-18 a file within it: read");
            free(data);
            remove(path);
        }
        CHECK(apress_os_read("no-such-book-r4.md", &data, &sz, 8) == -1, "F-18 a missing file: -1, not -2");
    }
    printf("r4 pdf: %%%%EOF at the end; page trees of 1, 64, 65 and 4097 pages (flat, then 64 kids a node, balanced); 256 MB, missing "
           "and too large told apart\n");
}

/* F-12: font_synthesis: none: no 2 Tr in the PDF, no stroked outline in pixels; bold set apart by a deeper ink */
static void test_r4_synthesis(void) {
    static const char body[] = "::: cover\nbg: #0D1B2A\ntitle: Cover title\nkicker: KICK\n:::\n\n# One\n\nText **bold** words.\n\n"
                               "| Head | B |\n|---|---|\n| **cell** | y |\n\n::: card Card title\n**inside** a card\n:::\n\n"
                               "::: card dark=true Dark\n**white** on dark\n:::\n\n::: banner\n# Two\n\n**bright** in a banner\n:::\n\n"
                               "::: svg viewbox=40 10\n<text x=\"1\" y=\"8\" font-weight=\"bold\">SVG</text>\n:::\n";
    char md[2000], err[200];
    int mode, strokes[2] = {-1, -1}, any = 0, n;
    for (mode = 0; mode < 2; mode++) {
        apress_doc *d;
        n = snprintf(md, sizeof md, "---\ntoc: true\n%s---\n%s", mode ? "font_synthesis: none\n" : "", body);
        d = open_md(md, (size_t)n, err, sizeof err);
        CHECK(d != NULL, "font_synthesis: %s", err);
        if (!d) continue;
        strokes[mode] = bold_strokes(d, mode ? &any : NULL);
        if (mode) {
            const apress_item *t = find_text(d, "bold");
            CHECK(d->nosynth && any == 0, "F-12 font_synthesis: none: no Tr operator at all in the PDF (%d)", any);
            CHECK(t && (t->flags & IF_BOLD) && t->fill == 0x0F172AFFu, "F-12 the bold of a paragraph: the deeper ink #0F172A (%08X)", t ? t->fill : 0);
            CHECK(find_text(d, "cell") && find_text(d, "cell")->fill == 0x0F172AFFu && find_text(d, "inside") &&
                      find_text(d, "inside")->fill == 0x0F172AFFu,
                  "F-12 the deeper ink in a table and a card");
            CHECK(find_text(d, "white") && find_text(d, "white")->fill == 0xFFFFFFFFu && find_text(d, "bright") &&
                      find_text(d, "bright")->fill == 0xFFFFFFFFu,
                  "F-12 white on a dark card and in a banner");
            CHECK(find_text(d, "Card title") && find_text(d, "Card title")->fill == d->th->ink, "F-12 a card's title keeps its colour");
        } else {
            const apress_item *t = find_text(d, "bold");
            CHECK(t && t->fill == d->th->ink, "font_synthesis unset: the bold in the text's ink, as before");
        }
        apress_close(d);
    }
    CHECK(strokes[0] > 0, "F-12 font_synthesis: stroke (the default): the 2 Tr of R1 - R3 (%d)", strokes[0]);
    CHECK(strokes[1] == 0, "F-12 font_synthesis: none: 2 Tr exactly 0 times (%d)", strokes[1]);
    /* pixels: the outline stroked with the stroke, never without */
    for (mode = 0; mode < 2; mode++) {
        apress_doc *d;
        ksink k;
        n = snprintf(md, sizeof md, "---\nheader: none\nfooter: none\npage_bg: \"#FFFFFF\"\n%s---\n**Bold** text\n", mode ? "font_synthesis: none\n" : "");
        d = open_md(md, (size_t)n, err, sizeof err);
        if (!d) continue;
        ks_run(d, 0, &k);
        if (mode) CHECK(k.strokes == 0 && k.fills > 0, "F-12 render: no stroke on the bold glyphs (%d strokes, %d fills)", k.strokes, k.fills);
        else CHECK(k.strokes > 0, "render with the stroke: the bold glyphs stroked (%d)", k.strokes);
        apress_close(d);
    }
    {
        apress_doc *d = open_str("---\nfont_synthesis: heavy\n---\nx\n", err, sizeof err);
        CHECK(d && !d->nosynth && apress_warning_count(d) >= 1, "font_synthesis: an unknown value: a message, the stroke");
        apress_close(d);
    }
    printf("r4 font_synthesis: none: 0 of 2 Tr (stroke: %d), no stroke in pixels, the deeper ink (white on dark grounds)\n", strokes[0]);
}

/* the frame of the book whose kind and fill are these, -1 */
static int frame_of(const apress_doc *d, int kind, uint32_t fill) {
    int f;
    for (f = 0; f < d->nframes; f++)
        if (d->frames[f].kind == kind && d->frames[f].fill == fill) return f;
    return -1;
}

/* F-13: font_size, line_height, margin of 1, 2 and 4 lengths, density: compact */
static const char DENSE[] =
    "# Chapter\n\nIntro paragraph with **bold** words and more words to fill a line or two of the page here.\n\n"
    "## Section two\n\nA paragraph.\n\n### Third level\n\n- one item\n- two item\n\n"
    "::: note\nA note body.\n:::\n\n::: card Card\nCard body text.\n:::\n\n"
    "| A | B |\n|---|---|\n| 1 | 2 |\n| 3 | 4 |\n\n```c\nint x = 1;\n```\n\n$$\na^2 + b^2 = c^2\n$$\n\n"
    "::: columns\nLeft.\n\nRight.\n:::\n\n";
static void test_r4_measure(void) {
    char *md = (char *)malloc(64000), err[200];
    apress_doc *d;
    int n, i, pages[2] = {0, 0}, f;
    float bh[2] = {0, 0}, total[2] = {0, 0};
    if (!md) return;
    n = sprintf(md, "---\nfont_size: 10pt\nline_height: 1.72\nmargin: 19mm 17mm 18.5mm 17mm\nheader: none\nfooter: none\n---\nOne line.\n");
    d = open_md(md, (size_t)n, err, sizeof err);
    CHECK(d && d->base == 10.0f && d->mt == (float)(19 * (double)AP_MM) && d->mr == (float)(17 * (double)AP_MM) &&
              d->mb == (float)(18.5 * (double)AP_MM) && d->ml == (float)(17 * (double)AP_MM),
          "F-13 font_size: 10pt; margin: 19mm 17mm 18.5mm 17mm exact (no 1.08)");
    i = d ? find_box(d, "One line.") : -1;
    CHECK(i >= 0 && d->boxes[i]->h > 17.19f && d->boxes[i]->h < 17.21f, "F-13 line_height: 1.72: a line 17.2 pt (%.3f)", i >= 0 ? d->boxes[i]->h : 0);
    CHECK(d && apress_fabsf(d->cw - (d->pw - 34 * AP_MM)) < 0.01f && apress_warning_count(d) == 0, "F-13 the text 34 mm narrower than the page, no message");
    apress_close(d);
    d = open_str("---\nmargin: 15mm 20mm\n---\nx\n", err, sizeof err);
    CHECK(d && d->mt == (float)(15 * (double)AP_MM) && d->mb == d->mt && d->ml == (float)(20 * (double)AP_MM) && d->mr == d->ml,
          "F-13 margin of two lengths: top and bottom, the sides");
    apress_close(d);
    d = open_str("---\nmargin: 20mm\n---\nx\n", err, sizeof err);
    CHECK(d && d->ml == (float)(20 * (double)AP_MM) && d->mt == d->ml * 1.08f, "F-13 margin of one length: as in R1 - R3 (top and bottom 1.08)");
    apress_close(d);
    d = open_str("---\nfont_size: 40pt\nline_height: 9\n---\nx\n", err, sizeof err);
    CHECK(d && d->base == 10.5f && apress_warning_count(d) == 2, "F-13 font_size and line_height out of range: messages, the defaults");
    apress_close(d);
    /* density: compact against the default: the same book, smaller and closer */
    for (f = 0; f < 2; f++) {
        n = sprintf(md, "---\nfont_size: 10\n%s---\n", f ? "density: compact\n" : "");
        for (i = 0; i < 24; i++) n += sprintf(md + n, "%s", DENSE);
        n += sprintf(md + n, "::: banner kicker=\"CHAPTER 01\"\n# Banner title\n\nA lead-in of two lines that runs on long enough to wrap onto a second line "
                             "of the banner at this width.\n\n::: goal\n**Goal:** two lines of goal text that run on and on and on, long enough to wrap onto a second "
                             "line of the goal box here.\n:::\n:::\n");
        d = open_md(md, (size_t)n, err, sizeof err);
        CHECK(d != NULL, "density: %s", err);
        if (!d) continue;
        pages[f] = d->npages;
        for (i = 0; i < d->nboxes; i++) total[f] += d->boxes[i]->h + d->boxes[i]->space;
        i = frame_of(d, FR_CARD, 0x162436FFu);
        bh[f] = i >= 0 ? d->frames[i].total : 0;
        if (f) {
            const apress_item *h2 = find_text(d, "Section two"), *h3 = find_text(d, "Third level"), *cell = find_text(d, "A"), *code = find_text(d, "int");
            const apress_item *note = find_text(d, "A note body."), *cb = find_text(d, "Card body text."), *bt = find_text(d, "Banner title");
            CHECK(d->compact && h2 && h2->a == 13.0f && h3 && h3->a > 10.69f && h3->a < 10.71f, "F-13 compact: H2 13 pt, H3 10.7 pt at 10 pt");
            CHECK(cell && cell->a > 8.79f && cell->a < 8.81f && code && code->a == 8.0f, "F-13 compact: table cells 0.88 em, code 0.80 em");
            CHECK(note && note->a > 9.29f && note->a < 9.31f && cb && cb->a > 9.09f && cb->a < 9.11f, "F-13 compact: callout text 0.93 em, card text 0.91 em");
            CHECK(bt && bt->a == 17.5f, "F-13 compact: the banner's H1 17.5 pt");
            CHECK(bh[1] > 0 && bh[1] <= 155, "F-13 compact: a banner of kicker, title, two lines and a goal: %.1f pt (at most 155)", bh[1]);
        }
        apress_close(d);
    }
    CHECK(pages[1] > 0 && pages[1] < pages[0] && total[1] < total[0] * 0.95f, "F-13 density: compact: %d pages against %d (%.0f pt of boxes against %.0f)",
          pages[1], pages[0], total[1], total[0]);
    CHECK(bh[1] < bh[0], "F-13 compact: the banner %.1f pt against %.1f pt", bh[1], bh[0]);
    free(md);
    printf("r4 measure: font_size, line_height, margin of 1 / 2 / 4 lengths exact; density: compact %d pages against %d, banner %.0f pt "
           "against %.0f pt\n",
           pages[1], pages[0], bh[1], bh[0]);
}

/* F-14: a cover's footer never under itself; pill_radius; kicker_spacing */
static void test_r4_cover(void) {
    static const char md[] =
        "::: cover\nbg: #0D1B2A\nkicker: KICK\nkicker_spacing: 1.2\ntitle: T\npills: one | two\npill_radius: 6\nbadge: B\n"
        "footer_left: Acuens Press\nfooter_sub: Seven themes: tokens, gradients, covers, banners, cards, contents and capsules, all of them in one "
        "long line of text\nfooter_right: 2026 - first print run\nfooter_right2: v1.0.0 - Acuens Press\n:::\n\nx\n";
    char err[200];
    apress_doc *d = open_md(md, sizeof md - 1, err, sizeof err);
    const apress_box *b;
    float rule = -1, left_r = -1e30f, right_l = 1e30f, low = 0, ys[16];
    int k, ny = 0, q, pills = 0, round6 = 0;
    CHECK(d != NULL, "cover footer: %s", err);
    if (!d) return;
    b = d->boxes[0];
    for (k = 0; k < b->nitems; k++) /* the footer's rule: the lowest full-width line */
        if (b->items[k].kind == IT_LINE && b->items[k].w - b->items[k].x > d->cw - 0.5f && b->items[k].y > rule) rule = b->items[k].y;
    for (k = 0; k < b->nitems; k++) {
        const apress_item *it = &b->items[k];
        if (it->kind == IT_RECT && it->fill == 0xFFFFFF1Au) pills++, round6 += it->a == 6;
        if (it->kind != IT_TEXT || it->y < rule) continue;
        {
            float w = apress_measure(d, it->u.text.s, it->u.text.len, it->a, it->font == 1 ? ROLE_MONO : ROLE_BODY);
            if (it->x < d->ml + d->cw * 0.5f) {
                if (it->x + w > left_r) left_r = it->x + w;
                for (q = 0; q < ny && ys[q] != it->y; q++) {}
                if (q == ny && ny < 16) ys[ny++] = it->y;
            } else if (it->x < right_l)
                right_l = it->x;
            if (it->y > low) low = it->y;
        }
    }
    CHECK(rule > 0 && ny >= 3, "F-14 footer_sub wrapped: the left column in %d lines (footer_left, then footer_sub in two)", ny);
    CHECK(left_r + 15.9f <= right_l, "F-14 the left column (to %.1f) never under the right one (from %.1f): 16 pt apart", left_r, right_l);
    CHECK(low <= d->ph - d->mb * 0.5f && rule < d->ph - d->mb - 30, "F-14 the footer raised by its extra line: its last baseline %.1f on the page", low);
    CHECK(pills == 2 && round6 == 2, "F-14 pill_radius: 6: labels of 6 pt corners (%d of %d)", round6, pills);
    {
        const apress_item *t = find_text(d, "KICK");
        CHECK(t && t->u.text.extra && t->u.text.extra[0] == 1.2f && t->u.text.extra[3] == 1.2f, "F-14 kicker_spacing: 1.2 pt between the letters");
    }
    apress_close(d);
    printf("r4 cover: a long footer_sub wrapped beside footer_right / footer_right2, 16 pt apart, raised; pill_radius; kicker_spacing\n");
}

/* F-15: a dark card's code on the card itself */
static void test_r4_dark_code(void) {
    static const char md[] = "::: card dark=true badge=\"BASH / SHELL\" Deploy script\n```bash\necho hi\n```\n:::\n\n"
                             "::: card dark=true\n```bash\nls -la\n```\n:::\n";
    char err[200];
    apress_doc *d = open_md(md, sizeof md - 1, err, sizeof err);
    uint32_t c = 0x11161CFFu;
    const apress_item *t, *e;
    int f;
    CHECK(d != NULL, "dark code card: %s", err);
    if (!d) return;
    CHECK(count_items(d, is_rect, &c) == 2, "F-15 two dark cards: two #11161C grounds, none for their code (%d)", count_items(d, is_rect, &c));
    for (f = 0; f < d->nframes; f++) CHECK(d->frames[f].kind != FR_CODE, "F-15 no code frame inside a dark card");
    t = find_text(d, "Deploy script");
    e = find_text(d, "echo");
    CHECK(t && e && e->x == t->x, "F-15 the code in line with the card's title (%.2f, %.2f)", e ? e->x : 0, t ? t->x : 0);
    CHECK(count_items(d, is_text, "bash") == 1, "F-15 the language badge: none under the title bar, one in the untitled card");
    CHECK(find_text(d, "BASH / SHELL") && find_text(d, "BASH / SHELL")->fill == 0x5EEAD4FFu, "F-15 the title bar's badge: teal");
    c = 0x5EEAD41Fu;
    CHECK(count_items(d, is_rect, &c) == 1, "F-15 ... on a faint teal ground");
    apress_close(d);
    printf("r4 dark code card: one surface, no inner frame, no second badge, the code in line with the title, a teal badge\n");
}

static int is_tag(const apress_item *it, const void *arg) {
    (void)arg;
    return it->kind == IT_RECT && it->a == 4 && it->b == 0.6f;
}
static int is_rule18(const apress_item *it, const void *arg) {
    return it->kind == IT_RECT && it->h == 1.8f && it->fill == *(const uint32_t *)arg;
}

/* F-16: the contents' running header, its rule and subtitle, toc_style: tag, {.notoc} */
static void test_r4_contents(void) {
    static const char md[] = "---\nlang: zh\ntoc: true\ntoc_style: tag\nprimary: \"#162436\"\n---\n# Preface\n\nP.\n\n## Aside {.notoc}\n\nq\n\n"
                             "::: toc Click any title to go to it\n:::\n\n# Part 1: Start {#c1}\n\n## 1.1 First\n\nx\n\n## Hidden {#h .notoc}\n\ny\n\n"
                             "# Appendix {notoc}\n\nz\n";
    char err[200];
    apress_doc *d = open_md(md, sizeof md - 1, err, sizeof err);
    uint8_t *pdf = NULL;
    size_t n = 0;
    uint32_t c = 0x162436FFu;
    int i, pg = -1, ok = 0, tight = 0;
    CHECK(d != NULL, "contents: %s", err);
    if (!d) return;
    for (i = 0; i < d->nboxes && pg < 0; i++)
        if (d->boxes[i]->toc >= 0) pg = page_of(d, i);
    CHECK(pg >= 0 && d->pages[pg].chapter && !strcmp(d->pages[pg].chapter, "\xE7\x9B\xAE\xE5\xBD\x95"), "F-16 the contents' page: its header \"目录\" (%s)",
          pg >= 0 && d->pages[pg].chapter ? d->pages[pg].chapter : "none");
    CHECK(d->ntoc == 3 && !strcmp(d->toc[0].title, "Preface") && !strcmp(d->toc[1].title, "Part 1: Start") && !strcmp(d->toc[2].title, "1.1 First"),
          "F-16 {.notoc}, {#id .notoc}, {notoc}: out of the contents (%d entries)", d->ntoc);
    CHECK(find_text(d, "Aside") && find_text(d, "Hidden") && find_text(d, "Appendix") && apress_anchor_find(d, "h"),
          "F-16 ... yet set as headings, their anchors kept");
    CHECK(!apress_build_pdf(d, &pdf, &n) && has(pdf, n, "/Type /Outlines") && has(pdf, n, "/Count 3 >>\nendobj"), "F-16 ... and out of the PDF's outline");
    free(pdf);
    CHECK(count_items(d, is_tag, NULL) == 2, "F-16 toc_style: tag: labels of 4 pt corners and a 0.6 pt border (%d)", count_items(d, is_tag, NULL));
    CHECK(count_items(d, is_rule18, &c) == 1, "F-16 a 1.8 pt rule in the primary colour under the title");
    i = find_box(d, "Click any title to go to it");
    CHECK(i >= 0 && (d->boxes[i]->flags & FB_TOC) && find_text(d, "Click any title to go to it")->a == d->base * 0.88f,
          "F-16 the subtitle of ::: toc under the rule, 0.88 em");
    for (i = 0; i < d->nboxes; i++)
        if (d->boxes[i]->toc >= 0) {
            ok++;
            tight += d->boxes[i]->h == (d->toc[d->boxes[i]->toc].level == 1 ? d->base * 1.58f : d->base * 0.86f * 1.48f);
        }
    CHECK(ok == 3 && tight == 3, "F-16 tag: tight lines, 1.58 em (level 2: 0.86 em at 1.48)");
    apress_close(d);
    d = open_str("---\ntoc: true\ntoc_style: tag\n---\n# \xE7\xAB\xA0\xE8\x8A\x82 Notes\n\nx\n", err, sizeof err);
    CHECK(d && count_items(d, is_tag, NULL) == 1 && find_text(d, "\xE7\xAB\xA0\xE8\x8A\x82"), "F-16 tag: a short CJK first word (\"附录 ...\") in a label");
    apress_close(d);
    d = open_str("---\ntoc: true\ntoc_subtitle: From the frontmatter\n---\n# A\n\nx\n", err, sizeof err);
    CHECK(d && find_text(d, "From the frontmatter") && d->pages[0].chapter && !strcmp(d->pages[0].chapter, "Contents"),
          "F-16 toc_subtitle:, and \"Contents\" in English");
    apress_close(d);
    printf("r4 contents: header \"目录\", rule and subtitle, toc_style: tag, tight lines, {.notoc} out of the contents and outline\n");
}

/* the text items of the pages' headers equal to s */
static int header_has(const apress_doc *d, int pg, const char *s) {
    int k;
    for (k = 0; k < d->pages[pg].nover; k++)
        if (is_text(&d->pages[pg].over[k], s)) return 1;
    return 0;
}

/* F-17: the header's room, banner header=, capsules in narrow columns, figure numbers, strong_mark's colour in lists,
 * icon=none, the inline code's border */
static void test_r4_details(void) {
    char md[4000], title[200], err[200];
    apress_doc *d, *p = open_md("x", 1, err, sizeof err);
    int n, i, k, mode, len = 0;
    uint32_t c;
    float lim = p ? p->cw * 0.62f : 300;
    while (p && apress_measure(p, title, len, p->base * 0.78f, ROLE_BODY) < lim && len < 190) {
        title[len] = (char)(len % 7 == 6 ? ' ' : 'a' + len % 7);
        len++;
    }
    title[len++] = 'z'; /* never a space at its end */
    title[len] = 0;
    apress_close(p);
    for (mode = 0; mode < 2; mode++) { /* title||chapter, title|chapter: the chapter whole, more than 0.48 of the width */
        n = snprintf(md, sizeof md, "---\ntitle: T\nheader: \"{title}%s{chapter}\"\n---\n# %s\n\nx\n", mode ? "|" : "||", title);
        d = open_md(md, (size_t)n, err, sizeof err);
        CHECK(d && header_has(d, 0, title), "F-17 a %s header: the chapter of %.0f%% of the width whole", mode ? "two-part" : "three-part (empty middle)",
              62.0);
        apress_close(d);
    }
    n = snprintf(md, sizeof md, "---\ntitle: T\nheader: \"{title}|mid|{chapter}\"\n---\n# %s\n\nx\n", title);
    d = open_md(md, (size_t)n, err, sizeof err);
    CHECK(d && !header_has(d, 0, title), "F-17 a header with its middle: still cut to its share");
    apress_close(d);
    n = snprintf(md, sizeof md, "::: banner header=\"Short header\"\n# A long banner chapter title\n\nx\n:::\n\ntext\n\n\\pagebreak\n\nmore\n");
    d = open_md(md, (size_t)n, err, sizeof err);
    CHECK(d && d->npages == 2 && d->pages[1].chapter && !strcmp(d->pages[1].chapter, "Short header") && d->ntoc == 1 &&
              !strcmp(d->toc[0].title, "A long banner chapter title"),
          "F-17 ::: banner header=: the running header; the contents keep the H1");
    apress_close(d);
    /* capsules in a narrow column: one line, one box */
    n = snprintf(md, sizeof md, "---\naccent: \"#0F766E\"\n---\n| A | B | C | D | E |\n|---|---|---|---|---|\n| ==@teal:B two - live== | words words words words words words | "
                                "[the pill]{pill} | [gray badge]{badge} | more words in a column of its own here |\n");
    d = open_md(md, (size_t)n, err, sizeof err);
    if (d) {
        float ys[8];
        int ny = 0;
        c = 0x0F766E26u;
        for (i = 0; i < d->nboxes; i++)
            for (k = 0; k < d->boxes[i]->nitems; k++) {
                const apress_item *it = &d->boxes[i]->items[k];
                int q;
                if (it->kind != IT_TEXT || it->fill != 0x0F766EFFu) continue;
                for (q = 0; q < ny && ys[q] != it->y; q++) {}
                if (q == ny && ny < 8) ys[ny++] = it->y;
            }
        CHECK(count_items(d, is_rect, &c) == 2 && ny == 1, "F-17 ==@teal:B two - live== and [the pill]{pill}: one capsule each, on one line (%d rects, %d lines)",
              count_items(d, is_rect, &c), ny);
        c = 0x47556926u;
        CHECK(count_items(d, is_rect, &c) == 1 && find_text(d, "gray badge"), "F-17 [text]{badge}: a slate capsule");
        apress_close(d);
    }
    /* a capsule that would straddle the end of a line goes whole to the next one */
    n = snprintf(md, sizeof md, "aaaaaaa bbbbbbb ccccccc ddddddd eeeeeee fffffff gg ==@teal:p1 p2 p3 p4 p5 p6 p7 p8 p9 p10 p11 p12== tail.\n");
    d = open_md(md, (size_t)n, err, sizeof err);
    if (d) {
        int lines = 0, pills, any;
        c = 0x0F766E26u;
        pills = count_items(d, is_rect, &c);
        for (i = 0; i < d->nboxes; i++) { /* a line is a box: the lines with the capsule's text */
            for (k = 0, any = 0; k < d->boxes[i]->nitems; k++) any |= d->boxes[i]->items[k].kind == IT_TEXT && d->boxes[i]->items[k].fill == 0x0F766EFFu;
            lines += any;
        }
        CHECK(lines == 1 && pills == 1 && d->nboxes == 2, "F-17 a capsule at a line's end: whole on the next line (%d lines, %d capsules, %d lines in all)", lines,
              pills, d->nboxes);
        apress_close(d);
    }
    n = snprintf(md, sizeof md, "---\nlang: zh\n---\n::: figure \xE5\x9B\xBE 1-1 Four layers\n::: svg viewbox=10 10\n<rect width=\"10\" height=\"10\"/>\n:::\n:::\n\n"
                                "::: figure Figure 2.3 English\n::: svg viewbox=10 10\n<rect width=\"10\" height=\"10\"/>\n:::\n:::\n\n"
                                "::: figure Plain\n::: svg viewbox=10 10\n<rect width=\"10\" height=\"10\"/>\n:::\n:::\n");
    d = open_md(md, (size_t)n, err, sizeof err);
    CHECK(d && find_text(d, "\xE5\x9B\xBE 1-1  ") && find_text(d, "\xE5\x9B\xBE 1-1  ")->fill == d->th->accent && find_text(d, "Four layers") &&
              find_text(d, "Figure 2.3  ") && find_text(d, "English") && find_text(d, "\xE5\x9B\xBE 3  ") && !find_text(d, "\xE5\x9B\xBE 1  "),
          "F-17 ::: figure 图 1-1 ...: its own number in the accent, no \"图 N\" before it; a plain caption numbered as before");
    apress_close(d);
    n = snprintf(md, sizeof md, "---\nstrong_mark: \"#0F766E\"\n---\n- an item with **bold**\n\n::: note\n**in a note**\n:::\n\n**para**\n");
    d = open_md(md, (size_t)n, err, sizeof err);
    c = 0x0F766E21u;
    CHECK(d && d->strong_mark && d->mark_rgb == 0x0F766EFFu && count_items(d, is_rect, &c) == 3,
          "F-17 strong_mark: \"#0F766E\": its colour at 13 %% under the bold of a list item, a note and a paragraph (%d)", d ? count_items(d, is_rect, &c) : 0);
    apress_close(d);
    for (mode = 0; mode < 2; mode++) {
        int paths = 0;
        const apress_item *t;
        n = snprintf(md, sizeof md, "::: note%s Plain title\nbody\n:::\n", mode ? " icon=none" : "");
        d = open_md(md, (size_t)n, err, sizeof err);
        if (!d) continue;
        for (i = 0; i < d->nboxes; i++)
            for (k = 0; k < d->boxes[i]->nitems; k++) paths += d->boxes[i]->items[k].kind == IT_PATH;
        t = find_text(d, "Plain title");
        if (mode) CHECK(paths == 0 && t && t->x == find_text(d, "body")->x, "F-17 icon=none: no icon, the title on the text's left edge");
        else CHECK(paths == 2 && t && t->x > find_text(d, "body")->x, "a callout's icon, the title beside it");
        apress_close(d);
    }
    d = open_str("Some `code` here.\n", err, sizeof err);
    for (i = 0, k = 0; d && i < d->boxes[0]->nitems; i++) k += d->boxes[0]->items[i].kind == IT_RECT && d->boxes[0]->items[i].b == 0.45f;
    CHECK(k == 1, "F-17 inline code: a 0.45 pt border");
    apress_close(d);
    printf("r4 details: header room, banner header=, unbroken capsules ([text]{pill}, {badge}), figure numbers, strong_mark colour in "
           "lists and notes, icon=none, the code chip's 0.45 pt border\n");
}

#include "test_r5.h"
#include "test_r6.h"
#include "test_r7.h"
#include "test_epub.h"

/* ---------------------------------------------------------------- fuzzing */

static const char *const SEEDS[] = {
    "---\ntitle: F\ntoc: true\n---\n::: cover\nbadge: b\nx\n:::\n# H {#h}\n\nText **b** *i* `c` $\\frac{a}{b}$ [l](#h)[^1].\n\n"
    "| a | b |\n|:-|-:|\n| 1 | 2 |\n\n```c\nint x; /* c */\n```\n\n[^1]: n\n",
    "$$\n\\left( \\begin{pmatrix} a & b \\\\ c & d \\end{pmatrix} \\right)^{2} \\sum_{i=1}^n \\int_0^1 \\sqrt[3]{x} \\tag{1}\n$$\n\n"
    "Inline $\\hat{x} \\vec{v} \\mathbb{R} \\alpha \\le \\infty$ end.\n",
    "::: chart\ntype: bar\nx: A, B, C\nseries \"S\" #A84C12: 1, -2, 3\nseries \"T\": 3, 2, 1\nlabels: true\n:::\n\n"
    "::: svg viewbox=100 50\n<path d=\"M10 10 C20 0 30 0 40 10 S60 20 70 10 Q80 0 90 10 T95 20 A10 10 0 0 1 10 40 Z\"/>\n"
    "<rect x=\"1\" y=\"1\" width=\"20\" height=\"10\" rx=\"3\" fill=\"accent\"/><text x=\"5\" y=\"5\">t</text>\n:::\n",
    "- a\n  - b\n    - c\n      1. d\n> q\n> > qq\n\n::: columns\n::: col\nx\n:::\n::: col\ny\n:::\n:::\n\n::: warning W\nw\n:::\n\n"
    "::: figure F\n![alt](missing.png)\n:::\n\n---\n\n---pagebreak---\n\n中文段落，标点“测试”。English words.\n",
    /* R5: SVG groups, transforms, markers and gradients */
    "::: svg viewbox=200 100\n<defs><marker id=\"m\" viewBox=\"0 0 10 10\" refX=\"5\" refY=\"5\" markerWidth=\"4\" markerHeight=\"4\" orient=\"auto\">"
    "<path d=\"M0 0 L10 5 L0 10 z\"/></marker><linearGradient id=\"g\" x1=\"0\" x2=\"1\"><stop offset=\"0\" stop-color=\"#f00\"/>"
    "<stop offset=\"1\" stop-color=\"#00f\" stop-opacity=\".5\"/></linearGradient></defs>\n<g transform=\"translate(10,5) rotate(15 50 50) scale(1.2)\">"
    "<g fill=\"url(#g)\" stroke=\"currentColor\"><rect width=\"80\" height=\"30\" rx=\"4\"/><circle cx=\"120\" cy=\"40\" r=\"20\"/></g>"
    "<line x1=\"0\" y1=\"60\" x2=\"150\" y2=\"60\" stroke=\"#333\" marker-end=\"url(#m)\" marker-start=\"url(#m)\"/>"
    "<text x=\"5\" y=\"90\" text-anchor=\"middle\">a   b</text></g>\n:::\n",
};

static const char *const TOKENS[] = {"$", "$$", "\\frac{", "{", "}", "\\\\", "&", ":::", "::: col", "|", "```", "[^", "**", "==",
                                     "<g transform=\"", "</g>", "<marker id=\"", "url(#", "matrix(", "<stop offset=\"",
                                     "<path d=\"M", "\\left(", "\\right)", "\\begin{cases}", "\n", "# ", "- ", "> ", "![](x.png)",
                                     "\\sqrt[", "^", "_", "\xE4\xB8\xAD", "\xFF", "\t", "~~", "[a](", "<https://",
                                     /* R7: anchors and links */
                                     "{#ch1}", "{#abc}", "::: a href=#", "::: div href=\"", "::: section #front .", "](#ch1){.pill #x}", "](#x){"};

static void fuzz(int iterations) {
    int it, crashes_avoided = 0, epubs = 0;
    char err[200];
    size_t cap = 1 << 16;
    char *buf = (char *)malloc(cap);
    double t0 = apress_os_now();
    if (!buf) return;
    for (it = 0; it < iterations; it++) {
        const char *seed = SEEDS[it % (int)(sizeof SEEDS / sizeof SEEDS[0])];
        size_t n = strlen(seed), k;
        int m, edits = 1 + (int)(rnd() % 8);
        apress_doc *d;
        memcpy(buf, seed, n);
        for (m = 0; m < edits; m++) {
            size_t at = n ? rnd() % (n + 1) : 0;
            switch (rnd() % 6) {
            case 0: /* flip a byte */
                if (n) buf[rnd() % n] ^= (char)(1 + rnd() % 255);
                break;
            case 1: /* delete a run */
                if (n) {
                    size_t len = 1 + rnd() % 8;
                    if (at + len > n) len = n - at;
                    memmove(buf + at, buf + at + len, n - at - len);
                    n -= len;
                }
                break;
            case 2: case 3: { /* insert a token */
                const char *t = TOKENS[rnd() % (sizeof TOKENS / sizeof TOKENS[0])];
                size_t len = strlen(t);
                if (n + len < cap - 1) {
                    memmove(buf + at + len, buf + at, n - at);
                    memcpy(buf + at, t, len);
                    n += len;
                }
                break;
            }
            case 4: /* duplicate a run */
                if (n && n * 2 < cap - 1) {
                    size_t len = rnd() % (n - at + 1);
                    memmove(buf + at + len, buf + at, n - at);
                    n += len;
                }
                break;
            default: /* cut */
                n = at;
                break;
            }
        }
        d = open_md(buf, n, err, sizeof err);
        if (d) {
            uint8_t *pdf = NULL, *px = NULL;
            size_t np;
            int w, h;
            apress_epub_opts eo;
            char why[300];
            if (!apress_build_pdf(d, &pdf, &np)) CHECK(np > 100 && !memcmp(pdf, "%PDF", 4), "fuzz %d: a PDF", it);
            if (it % 25 == 0 && apress_page_count(d) > 0) apress_render_rgba(d, it % apress_page_count(d), 0.2f, &px, &w, &h);
            free(pdf);
            pdf = NULL; /* 1.1: its EPUB, the container and every XML entry checked */
            memset(&eo, 0, sizeof eo);
            eo.no_cover = it % 50 != 0, eo.embed_fonts = it % 10 == 0;
            CHECK(!apress_build_epub(d, &eo, &pdf, &np) && apress_epub_check(pdf, np, why, sizeof why) > 6, "fuzz %d: an EPUB (%s)", it, why);
            if (why[0] && getenv("EPUBDBG")) apress_os_write("build/fuzz-fail.md", buf, n), apress_os_write("build/fuzz-fail.epub", pdf, np);
            free(pdf);
            epubs++;
            free(px);
            apress_close(d);
        } else
            crashes_avoided++;
        for (k = 0; k < 1; k++) {}
    }
    free(buf);
    printf("fuzz: %d mutated books (bytes flipped, cut, deleted, duplicated, tokens injected) laid out, written as PDF and "
           "drawn, %d as EPUB 3.3 (its container and XML checked): no crash (%d refused cleanly), %.0f ms\n",
           iterations, epubs, crashes_avoided, (apress_os_now() - t0) * 1000.0);
}

/* ---------------------------------------------------------------- a hundred pages */

static void stress(void) {
    char *md = (char *)malloc(1 << 20), err[200];
    int n = 0, i, k;
    apress_doc *d;
    double t0;
    uint8_t *pdf = NULL;
    size_t np = 0;
    if (!md) return;
    n += sprintf(md + n, "---\ntitle: S\ntoc: true\nnumber_headings: true\n---\n\n");
    for (i = 0; i < 140; i++) {
        n += sprintf(md + n, "# Chapter %d\n\n", i);
        for (k = 0; k < 8; k++)
            n += sprintf(md + n, "中文段落中文段落 with English words and $a^2+b^2=c^2$ inline, filling the lines of page after page "
                                 "so that the book runs past a hundred pages in the end; **bold** and `code` too.\n\n");
        n += sprintf(md + n, "| a | b | c |\n|--|--|--|\n| 1 | 2 | 3 |\n| 4 | 5 | 6 |\n\n$$\n\\frac{\\partial V}{\\partial t} = rV\n$$\n\n");
    }
    t0 = apress_os_now();
    d = open_md(md, (size_t)n, err, sizeof err);
    CHECK(d && apress_page_count(d) >= 100, "a hundred pages (%d)", d ? apress_page_count(d) : 0);
    if (d) {
        CHECK(!apress_build_pdf(d, &pdf, &np) && xref_ok(pdf, np), "their PDF");
        printf("stress: %d pages, %lu B of PDF, %.0f ms (laid out and written), %lu KB peak resident\n", apress_page_count(d),
               (unsigned long)np, (apress_os_now() - t0) * 1000.0, (unsigned long)(apress_os_peak_rss() / 1024));
        free(pdf);
        apress_close(d);
    }
    free(md);
}

int main(int argc, char **argv) {
    int iterations = 6000, i, sections = 1000;
    const char *scale_pdf = NULL;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--fuzz") && i + 1 < argc) iterations = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--seed") && i + 1 < argc) rng = (uint32_t)strtoul(argv[++i], NULL, 10) | 1u;
        else if (!strcmp(argv[i], "--scale-pdf") && i + 1 < argc) scale_pdf = argv[++i];
        else if (!strcmp(argv[i], "--scale-epub") && i + 1 < argc) g_scale_epub = argv[++i];
        else if (!strcmp(argv[i], "--scale") && i + 1 < argc) sections = atoi(argv[++i]);
        else {
            fprintf(stderr, "usage: test_press [--fuzz N] [--seed S] [--scale SECTIONS] [--scale-pdf FILE] [--scale-epub FILE]\n");
            return 2;
        }
    }
    g_font = tf_build(&g_font_size);
    test_deflate();
    test_png_jpeg();
    test_ttf();
    test_pdf();
    test_parse();
    test_math();
    test_chart();
    test_layout();
    test_tokens();
    test_gradient();
    test_cover_full();
    test_banner_cards();
    test_defects();
    toc_digits();
    test_r4_pdf();
    test_r4_synthesis();
    test_r4_measure();
    test_r4_cover();
    test_r4_dark_code();
    test_r4_contents();
    test_r4_details();
    test_r5_bounds();
    test_r5_emoji();
    test_r5_svg();
    test_r5_css();
    test_r6_svg_case();
    test_r6_pills();
    test_r6_highlight();
    test_r6_colr1();
    test_r6_css();
    test_r7_fonts();
    test_r7_shadows();
    test_r7_borders();
    test_r7_overflow();
    test_r7_page();
    test_r7_columns();
    test_r7_links();
    test_r7_more();
    test_epub_ocf();
    test_epub_chapters();
    test_epub_content();
    test_epub_cover_fonts();
    test_epub_privacy();
    fuzz(iterations);
    fuzz_css(iterations >= 2000 ? iterations / 2 : iterations); /* 3000 of the sheets when the books are 6000 */
    fuzz_colr(iterations / 10 + 20);
    fuzz_colr1(iterations / 10 > 500 ? iterations / 10 : 500); /* R6: at least 500 COLR version 1 fonts */
    stress();
    scale(scale_pdf, sections < 8 ? 8 : sections);
    free(g_font);
    if (fails) {
        fprintf(stderr, "test_press: %d of %d checks FAILED\n", fails, checks);
        return 1;
    }
    printf("test_press: %d checks PASS\n", checks);
    return 0;
}
