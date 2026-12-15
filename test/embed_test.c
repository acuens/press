/*
 * embed_test.c - acuens/press from the outside: this program includes acuens_press.h alone and
 * links build/libacuens_press.a, as an application embedding the engine would.
 *
 *   embed_test BOOK.md
 *
 * It opens the book with the system's fonts, reads its pages, contents and fonts, builds the
 * PDF in memory, draws a page as RGBA and as PNG, streams a page's vectors through a sink of
 * its own, and opens a book from memory. Exit code 0 when everything holds.
 */
#include "acuens_press.h"

#include <stdio.h>
#include <string.h>

static int fails;

static void check(int cond, const char *what) {
    if (!cond) {
        fprintf(stderr, "embed_test: FAIL: %s\n", what);
        fails++;
    }
}

typedef struct counts {
    int fills, strokes, rects, images, clips;
} counts;

static void c_fill(void *u, const apress_pt *p, int n, uint32_t c) {
    (void)p, (void)n, (void)c;
    ((counts *)u)->fills++;
}
static void c_stroke(void *u, const apress_pt *p, int n, float w, uint32_t c, int closed) {
    (void)p, (void)n, (void)w, (void)c, (void)closed;
    ((counts *)u)->strokes++;
}
static void c_rect(void *u, float x, float y, float w, float h, float r, uint32_t f, uint32_t s, float sw) {
    (void)x, (void)y, (void)w, (void)h, (void)r, (void)f, (void)s, (void)sw;
    ((counts *)u)->rects++;
}
static void c_image(void *u, const uint8_t *px, int iw, int ih, int st, float x, float y, float w, float h, float r) {
    (void)px, (void)iw, (void)ih, (void)st, (void)x, (void)y, (void)w, (void)h, (void)r;
    ((counts *)u)->images++;
}
static void c_clip(void *u, float x, float y, float w, float h) {
    (void)x, (void)y, (void)w, (void)h;
    ((counts *)u)->clips++;
}

int main(int argc, char **argv) {
    char err[512], path[600];
    apress_doc *d;
    apress_stats st;
    uint8_t *pdf = NULL, *px = NULL, *png = NULL, *epub = NULL;
    size_t npdf = 0, npng = 0, nepub = 0;
    apress_epub_opts eo;
    int w = 0, h = 0, i;
    counts c;
    apress_sink sink;
    if (argc != 2) {
        fprintf(stderr, "usage: embed_test BOOK.md\n");
        return 2;
    }
    if (apress_find_font(0, path, sizeof path)) {
        printf("embed_test: no system font for the body: skipped (install LXGW WenKai GB Screen or DejaVu Sans)\n");
        return 0;
    }
    check(!strcmp(apress_version(), APRESS_VERSION), "the version");
    d = apress_open_file(argv[1], NULL, err, sizeof err);
    if (!d) {
        fprintf(stderr, "embed_test: %s\n", err);
        return 1;
    }
    apress_get_stats(d, &st);
    check(st.pages >= 1 && st.pages == apress_page_count(d), "pages");
    check(apress_toc_count(d) >= 1 && apress_toc_get(d, 0)->page >= 0, "the contents");
    check(apress_font_count(d) >= 1 && apress_font_get(d, 0)->file_bytes > 0, "the fonts");
    check(!apress_build_pdf(d, &pdf, &npdf) && npdf > 1000 && !memcmp(pdf, "%PDF-1.7", 8), "the PDF in memory");
    check(apress_font_get(d, 0)->subset_bytes > 0 && apress_font_get(d, 0)->subset_bytes < apress_font_get(d, 0)->file_bytes,
          "the body font was subset");
    check(!apress_render_rgba(d, 0, 0.5f, &px, &w, &h) && w > 100 && h > 100, "a page as RGBA");
    check(!apress_render_png(d, 0, 36, &png, &npng) && npng > 100 && png && png[1] == 'P', "a page as PNG");
    memset(&c, 0, sizeof c);
    memset(&sink, 0, sizeof sink);
    sink.user = &c;
    sink.fill = c_fill;
    sink.stroke = c_stroke;
    sink.rect = c_rect;
    sink.image = c_image;
    sink.clip = c_clip;
    check(!apress_render_sink(d, st.pages > 2 ? 2 : 0, 1.0f, &sink) && c.fills > 10 && c.rects >= 1, "a page through a sink");
    check(apress_render_sink(d, st.pages, 1.0f, &sink) != 0, "a page past the end is refused");
    /* 1.1: the same book as EPUB 3.3 (a zeroed apress_epub_opts: every default; NULL as well) */
    memset(&eo, 0, sizeof eo);
    eo.no_cover = 1;
    check(!apress_build_epub(d, &eo, &epub, &nepub) && nepub > 1000 && !memcmp(epub, "PK\x03\x04", 4) && !memcmp(epub + 30, "mimetype", 8) &&
              !memcmp(epub + 38, "application/epub+zip", 20),
          "the EPUB in memory: the mimetype first, stored");
    apress_free(epub);
    epub = NULL;
    npng = nepub; /* (its size, printed below) */
    check(apress_build_epub(NULL, NULL, &epub, &nepub) != 0 && !epub && apress_build_epub(d, NULL, NULL, &nepub) != 0, "an EPUB of nothing is refused");
    apress_free(pdf);
    apress_free(px);
    apress_free(png);
    printf("embed_test: %s: %d pages, %d contents entries, %d fonts, PDF %lu B, EPUB %lu B, page 1 %d x %d px, sink: %d fills %d strokes %d rects\n",
           argv[1], st.pages, apress_toc_count(d), apress_font_count(d), (unsigned long)npdf, (unsigned long)npng, w, h, c.fills, c.strokes, c.rects);
    apress_close(d);
    {
        static const char md[] = "# 嵌入 Embedded\n\nfrom memory\n";
        d = apress_open_memory(md, sizeof md - 1, NULL, err, sizeof err);
        check(d && apress_page_count(d) == 1, "a book from memory");
        for (i = 0; d && i < apress_warning_count(d); i++) printf("  warning: %s\n", apress_warning_get(d, i));
        apress_close(d);
    }
    if (fails) return 1;
    printf("embed_test: PASS (acuens_press.h and libacuens_press.a only)\n");
    return 0;
}
