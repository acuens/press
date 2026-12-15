/*
 * test_r6.h - R6's tests, included by test_press.c after test_r5.h: the four fixes of the real books (SVG attribute
 * names in any case, a flex item's inline paddings measured, an inline ground on the glyphs, COLR version 1 and the
 * radial shading), and the rest of print CSS (radial-gradient() and <radialGradient>, opacity, text-indent, hsl() and
 * the slash syntax, box-shadow, position: absolute and z-index, float and clear, columns, background-image).
 */

/* ---------------------------------------------------------------- helpers */

/* a book of the test font: a style sheet (::: style) and a body */
static apress_doc *r6_book(const char *css, const char *body, char *err, size_t cap) {
    size_t n = strlen(css) + strlen(body) + 128;
    char *md = (char *)malloc(n);
    apress_doc *d;
    if (!md) return NULL;
    snprintf(md, n, "---\nheader: none\nfooter: none\n---\n::: style\n%s\n:::\n\n%s\n", css, body);
    d = open_md(md, strlen(md), err, cap);
    free(md);
    return d;
}

typedef struct r6_hit { /* an item where it is on its page */
    const apress_item *it;
    float x, y;
    int page, where; /* where: 0 under the boxes, 1 in a box, 2 over them */
    int order;       /* its place in the page's drawing */
} r6_hit;

/* every item of the book, in the order it is drawn, for which f says 1 (up to max); how many */
typedef int (*r6_pred)(const apress_item *it, const void *arg);
static int r6_find(const apress_doc *d, r6_pred f, const void *arg, r6_hit *out, int max) {
    int p, q, k, n = 0, order;
    for (p = 0; p < d->npages; p++) {
        order = 0;
        for (k = 0; k < d->pages[p].nunder; k++, order++)
            if (f(&d->pages[p].under[k], arg) && n < max) out[n].it = &d->pages[p].under[k], out[n].x = out[n].y = 0, out[n].page = p, out[n].where = 0, out[n++].order = order;
        for (q = 0; q < d->pages[p].npl; q++)
            for (k = 0; k < d->pages[p].pl[q].box->nitems; k++, order++)
                if (f(&d->pages[p].pl[q].box->items[k], arg) && n < max)
                    out[n].it = &d->pages[p].pl[q].box->items[k], out[n].x = d->pages[p].pl[q].x, out[n].y = d->pages[p].pl[q].y, out[n].page = p, out[n].where = 1,
                    out[n++].order = order;
        for (k = 0; k < d->pages[p].nover; k++, order++)
            if (f(&d->pages[p].over[k], arg) && n < max) out[n].it = &d->pages[p].over[k], out[n].x = out[n].y = 0, out[n].page = p, out[n].where = 2, out[n++].order = order;
    }
    return n;
}

static int r6_rgb(const apress_item *it, const void *arg) { /* a rectangle or a path filled in this colour (alpha aside) */
    return (it->kind == IT_RECT || it->kind == IT_PATH) && (it->fill >> 8) == (*(const uint32_t *)arg >> 8) && (it->fill & 255);
}
static int r6_text(const apress_item *it, const void *arg) { return text_in(it, arg); }
static int r6_any_text(const apress_item *it, const void *arg) { return (void)arg, it->kind == IT_TEXT; }
static int r6_radial(const apress_item *it, const void *arg) {
    const apress_deco *g = it->kind == IT_RECT ? it->u.deco : it->kind == IT_PATH ? it->u.path.deco : NULL;
    return (void)arg, g && g->radial && g->nstops;
}
static int r6_kind(const apress_item *it, const void *arg) { return it->kind == *(const int *)arg; }

/* a pixel of a page drawn at a scale (RGB, 0xRRGGBB); -1 outside it */
static long r6_px(const uint8_t *px, int w, int h, float x, float y) {
    int ix = (int)x, iy = (int)y;
    const uint8_t *p;
    if (ix < 0 || iy < 0 || ix >= w || iy >= h) return -1;
    p = px + ((size_t)iy * (size_t)w + (size_t)ix) * 4;
    return (long)p[0] << 16 | (long)p[1] << 8 | p[2];
}
static int r6_far(long a, long b, int k) { /* two colours more than k apart in a channel */
    int i;
    for (i = 0; i < 3; i++) {
        int x = (int)((a >> (16 - 8 * i)) & 255), y = (int)((b >> (16 - 8 * i)) & 255);
        if (x - y > k || y - x > k) return 1;
    }
    return 0;
}

/* ---------------------------------------------------------------- F-R6-1: SVG attribute names in any case */

static void test_r6_svg_case(void) {
    static const char CAMEL[] =
        "<defs><marker id=\"a\" viewBox=\"0 0 10 10\" refX=\"8\" refY=\"5\" markerWidth=\"6\" markerHeight=\"6\" markerUnits=\"strokeWidth\" "
        "orient=\"auto-start-reverse\"><path d=\"M0 0 L10 5 L0 10 z\" fill=\"#C2410C\"/></marker>"
        "<linearGradient id=\"g\" gradientUnits=\"userSpaceOnUse\" x1=\"10\" y1=\"0\" x2=\"90\" y2=\"0\"><stop offset=\"0\" stop-color=\"red\"/>"
        "<stop offset=\"1\" stop-color=\"blue\"/></linearGradient></defs>"
        "<line x1=\"10\" y1=\"30\" x2=\"90\" y2=\"30\" stroke=\"black\" stroke-width=\"2\" marker-start=\"url(#a)\" marker-end=\"url(#a)\"/>"
        "<rect x=\"10\" y=\"50\" width=\"80\" height=\"30\" fill=\"url(#g)\"/>";
    static const char LOWER[] =
        "<defs><marker id=\"a\" viewbox=\"0 0 10 10\" refx=\"8\" refy=\"5\" markerwidth=\"6\" markerheight=\"6\" markerunits=\"strokeWidth\" "
        "orient=\"auto-start-reverse\"><path d=\"M0 0 L10 5 L0 10 z\" fill=\"#C2410C\"/></marker>"
        "<lineargradient id=\"g\" gradientunits=\"userSpaceOnUse\" x1=\"10\" y1=\"0\" x2=\"90\" y2=\"0\"><stop offset=\"0\" stop-color=\"red\"/>"
        "<stop offset=\"1\" stop-color=\"blue\"/></lineargradient></defs>"
        "<line x1=\"10\" y1=\"30\" x2=\"90\" y2=\"30\" stroke=\"black\" stroke-width=\"2\" marker-start=\"url(#a)\" marker-end=\"url(#a)\"/>"
        "<rect x=\"10\" y=\"50\" width=\"80\" height=\"30\" fill=\"url(#g)\"/>";
    static const char NOBOX[] =
        "<defs><marker id=\"a\" refX=\"8\" refY=\"5\" markerWidth=\"6\" markerHeight=\"6\" markerUnits=\"strokeWidth\" "
        "orient=\"auto-start-reverse\"><path d=\"M0 0 L10 5 L0 10 z\" fill=\"#C2410C\"/></marker>"
        "<linearGradient id=\"g\" gradientUnits=\"userSpaceOnUse\" x1=\"10\" y1=\"0\" x2=\"90\" y2=\"0\"><stop offset=\"0\" stop-color=\"red\"/>"
        "<stop offset=\"1\" stop-color=\"blue\"/></linearGradient></defs>"
        "<line x1=\"10\" y1=\"30\" x2=\"90\" y2=\"30\" stroke=\"black\" stroke-width=\"2\" marker-start=\"url(#a)\" marker-end=\"url(#a)\"/>"
        "<rect x=\"10\" y=\"50\" width=\"80\" height=\"30\" fill=\"url(#g)\"/>";
    size_t na, nb, nc;
    int wa, wb, wc;
    uint8_t *a = svg_pdf(CAMEL, &na, &wa), *b = svg_pdf(LOWER, &nb, &wb), *c = svg_pdf(NOBOX, &nc, &wc);
    CHECK(a && b && na == nb && !memcmp(a, b, na), "F-R6-1: viewbox refx refy markerwidth markerheight markerunits gradientunits lineargradient in lower case: "
                                                    "the same PDF bytes as camelCase (%u / %u bytes)", (unsigned)na, (unsigned)nb);
    CHECK(!wa && !wb, "F-R6-1: no message (%d, %d)", wa, wb);
    CHECK(a && c && (na != nc || memcmp(a, c, na)), "F-R6-1: the marker's viewBox is read (without it the arrows differ)");
    free(a), free(b), free(c);
    printf("r6 svg: viewbox, refx, refy, markerwidth, markerheight, markerunits, gradientunits and <lineargradient> in lower case: the same bytes\n");
}

/* ---------------------------------------------------------------- F-R6-2: a flex item's inline paddings measured */

static void test_r6_pills(void) {
    char err[200];
    r6_hit h[64];
    int n, i, lines = 1;
    float y0;
    apress_doc *d = r6_book(".pills { display: flex; flex-wrap: wrap; gap: 3mm; } .pill { padding: 1.8mm 3.8mm; border: 1px solid #94A3B8; border-radius: 6px; }"
                            " .pill strong { padding: 0 0.5mm; background: linear-gradient(transparent 70%, rgba(168, 76, 18, 0.13) 70%); }",
                            "::: div .pills\n[Aa **Bb Cc**]{.pill} [Dd **Ee Ff**]{.pill} [Gg **Hh Ii**]{.pill}\n:::\n", err, sizeof err);
    n = d ? r6_find(d, r6_any_text, NULL, h, 64) : 0;
    y0 = n ? h[0].y + h[0].it->y : 0;
    for (i = 1; i < n; i++) lines += apress_fabsf(h[i].y + h[i].it->y - y0) > 0.01f;
    CHECK(d && n >= 3 && lines == 1, "F-R6-2: three pills of strong text with padding: every word on one line (%d text runs, %d off the first baseline)", n, lines - 1);
    CHECK(d && !apress_warning_count(d), "F-R6-2: no message");
    apress_close(d);
    { /* a class named pill (R4's capsule word) or badge is a class like any other: renamed, the same bytes; the book's bold in a span stays bold */
        static const char *const NM[3] = {"pill", "badge", "q9-z"};
        uint8_t *pp[3];
        size_t pn[3];
        int bold = 0;
        for (i = 0; i < 3; i++) {
            char css[400], body[300];
            snprintf(css, sizeof css, ".row { display: flex; gap: 2mm; } .%s { padding: 1mm 2mm; border: 1px solid #94A3B8; } .%s strong { padding: 0 0.5mm; "
                                      "color: #0F766E; background: #F0FDFA; }", NM[i], NM[i]);
            snprintf(body, sizeof body, "::: div .row\n[Aa **Bb Cc**]{.%s} [Dd **Ee**]{.%s}\n:::\n\nIn a line: [Ff **Gg Hh**]{.%s} after.\n", NM[i], NM[i], NM[i]);
            d = r6_book(css, body, err, sizeof err);
            pp[i] = book_pdf(d, &pn[i]);
            if (i == 2) {
                r6_hit g[4];
                int ng = r6_find(d, r6_text, "Gg", g, 4);
                bold = ng == 1 && (g[0].it->flags & IF_BOLD);
            }
            apress_close(d);
        }
        CHECK(pp[0] && pp[1] && pp[2] && pn[0] == pn[2] && pn[1] == pn[2] && !memcmp(pp[0], pp[2], pn[2]) && !memcmp(pp[1], pp[2], pn[2]),
              "class names: .pill, .badge and .q9-z give the same bytes (%u, %u, %u)", (unsigned)pn[0], (unsigned)pn[1], (unsigned)pn[2]);
        CHECK(bold, "the book's **bold** inside a span: a strong element, bold");
        for (i = 0; i < 3; i++) free(pp[i]);
    }
    printf("r6 pills: flex-wrap items measured with their inline paddings and borders: %d runs on one baseline, no premature wrap; .pill a class "
           "like any other\n", n);
}

/* ---------------------------------------------------------------- F-R6-3: an inline ground on the glyphs */

static void test_r6_highlight(void) {
    char err[200];
    size_t fs;
    uint8_t *font = tf_build_ex(&fs, TF_DEEP);
    r6_hit t[8];
    int nt, i, inl = 0;
    const char *md = "---\nheader: none\nfooter: none\n---\n::: style\nstrong { background: linear-gradient(transparent 72%, rgba(168, 76, 18, 0.13) 72%); }\n"
                     ".no-hl strong { background: none; }\n:::\n\nPlain **Mark** text.\n\n::: div .no-hl\nPlain **Bare** text.\n:::\n";
    apress_doc *d = open_font(md, font, fs, err, sizeof err);
    for (i = 0; d && i < d->npages; i++) {
        int q, k;
        for (q = 0; q < d->pages[i].npl; q++)
            for (k = 0; k < d->pages[i].pl[q].box->nitems; k++) {
                const apress_item *it = &d->pages[i].pl[q].box->items[k];
                inl += it->kind == IT_RECT && it->u.deco && it->u.deco->nstops == 2;
            }
    }
    nt = d ? r6_find(d, r6_text, "Mark", t, 8) : 0;
    if (d && nt == 1 && inl == 1) {
        const apress_item *r = NULL, *tx = t[0].it;
        int q, k;
        for (q = 0; q < d->pages[t[0].page].npl && !r; q++)
            for (k = 0; k < d->pages[t[0].page].pl[q].box->nitems; k++) {
                const apress_item *it = &d->pages[t[0].page].pl[q].box->items[k];
                if (it->kind == IT_RECT && it->u.deco && it->u.deco->nstops == 2) r = it;
            }
        CHECK(r && apress_fabsf(r->y + r->h - (tx->y + tx->a * 0.18f)) < 0.02f && apress_fabsf(r->y - (tx->y - tx->a * 0.88f)) < 0.02f,
              "F-R6-3: a deep descent (0.244 em): the ground from 0.88 em above the baseline to 0.18 em below it (%g .. %g, baseline %g, size %g)",
              r ? (double)r->y : 0.0, r ? (double)(r->y + r->h) : 0.0, (double)tx->y, (double)tx->a);
        CHECK(r && r->y + r->h * 0.72f < tx->y, "F-R6-3: the band of 72 %% - 100 %% starts above the baseline: over the glyphs' lower strokes");
    } else
        CHECK(0, "F-R6-3: one strong with a ground (%d texts, %d grounds)", nt, inl);
    CHECK(d && inl == 1, "F-R6-3: .no-hl strong { background: none } takes the ground away (%d grounds for two strong)", inl);
    apress_close(d);
    free(font);
    printf("r6 highlight: an inline ground hugs the glyphs where the font's descent is deep (0.88 / 0.18 em); background: none removes it\n");
}

/* ---------------------------------------------------------------- F-R6-4: COLR version 1 and radial shadings */

/* the number of times s is in the PDF's bytes (its dictionaries are not compressed) */
static int r6_count(const uint8_t *p, size_t n, const char *s) {
    size_t k = strlen(s), i;
    int c = 0;
    for (i = 0; p && i + k <= n; i++)
        if (!memcmp(p + i, s, k)) c++;
    return c;
}

static void test_r6_colr1(void) {
    char path[96], err[200], got[512];
    apress_options o;
    apress_doc *d;
    size_t n;
    uint8_t *pdf, *px = NULL;
    int w = 0, h = 0, k;
    const char *md = "---\nheader: none\nfooter: none\n---\nA \xF0\x9F\xA7\xAD \xE2\xAD\x90 **\xF0\x9F\x98\x80** z\n";
    if (font_file(TF_COLR | TF_COLR1, path, sizeof path)) {
        CHECK(0, "COLR1: the font file");
        return;
    }
    { /* the paint graph read directly */
        size_t fs;
        uint8_t *f = tf_build_ex(&fs, TF_COLR | TF_COLR1);
        apress_ttf *t = apress_ttf_open(f, fs, 0);
        apress_colr_fill F[16];
        float box[4];
        int hb = 0, ng = 1 + TF_NASCII + TF_NCJK, nf = t ? apress_ttf_colr_paint(t, (unsigned)ng, F, 16, box, &hb) : 0, kinds = 0;
        for (k = 0; k < nf; k++) kinds |= 1 << F[k].kind;
        CHECK(t && apress_ttf_colr_v1(t, (unsigned)ng) && nf == 4 && kinds == 7 && hb && box[0] == 0 && box[3] == 900,
              "COLR1: the compass: 4 fills (a colour, linear, radial), its ClipBox (%d fills, kinds %x, box %d)", nf, kinds, hb);
        CHECK(t && nf == 4 && F[0].gid == (unsigned)ng + 2 && F[1].gid == (unsigned)ng + 1 && F[1].m[0] == 0.5f && F[1].m[3] == 0.75f && F[2].kind == 1 &&
                  F[2].m[0] > 0.79f && F[2].m[0] < 0.81f && F[2].m[4] == 100 && F[2].m[5] == -150 && F[3].kind == 2 && F[3].n == 2 && F[3].c[5] == 420,
              "COLR1: SRC_OVER (backdrop, then the source under PaintScale 0.5 0.75), PaintTransform (0.8, moved 100 -150), the radial's circles");
        CHECK(t && nf == 4 && apress_fabsf(F[2].c[2] - 961.538f) < 0.01f && apress_fabsf(F[2].c[3] + 192.308f) < 0.01f,
              "COLR1: the linear gradient's p1 brought square to p0 p2 (%g %g)", nf == 4 ? (double)F[2].c[2] : 0.0, nf == 4 ? (double)F[2].c[3] : 0.0);
        CHECK(t && nf == 4 && F[2].n == 3 && F[2].fg[1] && !F[2].fg[0] && (F[3].rgba[0] & 255) == 0x80, "COLR1: the text's colour (0xFFFF), the palette's alpha");
        CHECK(t && apress_ttf_colr_paint(t, (unsigned)ng + 3, F, 16, box, &hb) == 4, "COLR1: the star: PaintColrGlyph of the compass");
        CHECK(t && apress_ttf_colr_v1(t, (unsigned)ng + 4) && apress_ttf_colr_paint(t, (unsigned)ng + 4, F, 16, box, &hb) == 0,
              "COLR1: the smile: PaintColrGlyph of itself, a cycle refused");
        CHECK(t && apress_ttf_colr_paint(t, (unsigned)ng, F, 2, box, &hb) == 0, "COLR1: more fills than room: refused whole (version 0 then)");
        apress_ttf_close(t);
        free(f);
    }
    memset(&o, 0, sizeof o);
    o.font_data = o.mono_data = g_font, o.font_size = o.mono_size = g_font_size;
    o.no_system_fonts = 1, o.deterministic = 1, o.emoji_path = path;
    d = apress_open_memory(md, strlen(md), &o, err, sizeof err);
    pdf = book_pdf(d, &n);
    CHECK(pdf && r6_count(pdf, n, "/ShadingType 3") >= 1 && r6_count(pdf, n, "/ShadingType 2") >= 1,
          "COLR1: native shadings in the PDF: radial (%d) and axial (%d)", r6_count(pdf, n, "/ShadingType 3"), r6_count(pdf, n, "/ShadingType 2"));
    CHECK(pdf && r6_count(pdf, n, "/Group << /S /Transparency >> /Resources") == 2, "COLR1: the compass and the star as forms, the smile's cycle not one (%d)",
          r6_count(pdf, n, "/Group << /S /Transparency >> /Resources"));
    CHECK(pdf && r6_count(pdf, n, "/S /Luminosity") >= 1 && r6_count(pdf, n, "/ColorSpace /DeviceGray") >= 1, "COLR1: the yellow at half: a soft mask of the alphas");
    { /* /ActualText and no stroke on the emoji */
        apress_buf ops;
        int span = 0;
        size_t i;
        CHECK(pdf && pdf_unicode(pdf, n, got, sizeof got) > 0 && strstr(got, "\xF0\x9F\xA7\xAD") && strstr(got, "\xE2\xAD\x90") && strstr(got, "\xF0\x9F\x98\x80"),
              "COLR1: copied back: the compass, the star, the smile");
        pdf_ops(pdf, pdf ? n : 0, &ops);
        apress_buf_byte(&ops, 0);
        for (i = 0; ops.p && i + 34 <= ops.n; i++)
            if (!memcmp(ops.p + i, "/Span << /ActualText <FEFFD83EDDED", 34)) {
                const char *e = strstr((const char *)ops.p + i, "EMC");
                span = e && strstr((const char *)ops.p + i, "Do\n") && strstr((const char *)ops.p + i, "Do\n") < e &&
                       !(strstr((const char *)ops.p + i, " Tr") && strstr((const char *)ops.p + i, " Tr") < e);
                break;
            }
        CHECK(span, "COLR1: the compass in its /ActualText span as its form (Do), no text render mode (no stroke) in it");
        apress_buf_free(&ops);
    }
    if (d && !apress_render_rgba(d, 0, 8, &px, &w, &h)) { /* the pixels: the radial from its centre (yellow at half) to its rim (blue) */
        float x, y;
        const apress_item *it = text_at(d, "\xF0\x9F\xA7\xAD", &x, &y);
        if (it) {
            float s = it->a, cx = (x + s * 0.5f) * 8, cy = (y - s * 0.324f) * 8, rx = (x + s * 0.86f) * 8;
            long c0 = r6_px(px, w, h, cx, cy), c1 = r6_px(px, w, h, rx, cy), l0 = r6_px(px, w, h, (x + s * 0.25f) * 8, (y + s * 0.05f) * 8),
                 l1 = r6_px(px, w, h, (x + s * 0.75f) * 8, (y + s * 0.05f) * 8); /* the bar below the baseline, the diamond above it */
            CHECK(c0 >= 0 && c1 >= 0 && r6_far(c0, c1, 40) && ((c1 & 255) > ((c1 >> 16) & 255)), "COLR1 pixels: the radial's centre %06lX and its rim %06lX (blue)", c0, c1);
            CHECK(l0 >= 0 && l1 >= 0 && r6_far(l0, l1, 30), "COLR1 pixels: the linear gradient under the transform: %06lX left, %06lX right", l0, l1);
        } else
            CHECK(0, "COLR1: the compass's text");
    }
    free(px);
    free(pdf);
    apress_close(d);
    remove(path);
    { /* Windows: Segoe UI Emoji, COLR version 1: the real book's emoji */
        const char *wd = getenv("WINDIR");
        char seg[300];
        FILE *fp;
        snprintf(seg, sizeof seg, "%s/Fonts/seguiemj.ttf", wd ? wd : "C:/Windows");
        if (wd && (fp = fopen(seg, "rb")) != NULL) {
            static const char *const E[8] = {"\xF0\x9F\x9F\xA2", "\xF0\x9F\x94\xB5", "\xF0\x9F\x92\xA1", "\xE2\x9A\xA0\xEF\xB8\x8F", "\xF0\x9F\x93\x8A",
                                             "\xE2\x9C\x8D\xEF\xB8\x8F", "\xF0\x9F\xA7\xAD", "\xF0\x9F\x93\x90"};
            char body[400];
            int missing = 0, glossy = 0;
            fclose(fp);
            snprintf(body, sizeof body, "---\nheader: none\nfooter: none\n---\n%s %s %s %s %s %s %s %s\n", E[0], E[1], E[2], E[3], E[4], E[5], E[6], E[7]);
            o.emoji_path = seg;
            d = apress_open_memory(body, strlen(body), &o, err, sizeof err);
            pdf = book_pdf(d, &n);
            got[0] = 0;
            if (pdf) pdf_unicode(pdf, n, got, sizeof got);
            for (k = 0; k < 8; k++) missing += !strstr(got, E[k]);
            CHECK(pdf && r6_count(pdf, n, "/ShadingType 3") > 0 && !missing, "Segoe UI Emoji: %d radial shadings, %d of 8 emoji not copied back",
                  r6_count(pdf, n, "/ShadingType 3"), missing);
            if (d && !apress_render_rgba(d, 0, 6, &px, &w, &h)) {
                for (k = 0; k < 2; k++) { /* the green and the blue ball: their centre and their rim differ (a gloss, not a flat disc) */
                    float x, y;
                    const apress_item *it = text_at(d, E[k], &x, &y);
                    if (it) { /* the ball found in the pixels: across its middle row, then down its middle column */
                        float s = it->a;
                        long bg = r6_px(px, w, h, 2, 2);
                        int row = (int)((y - s * 0.3f) * 6), x0 = -1, x1 = -1, y0 = -1, y1 = -1, X, Y;
                        for (X = (int)(x * 6); X < (int)((x + s * 1.6f) * 6) && X < w; X++)
                            if (r6_far(r6_px(px, w, h, (float)X, (float)row), bg, 12)) x1 = X, x0 = x0 < 0 ? X : x0;
                        X = (x0 + x1) / 2;
                        for (Y = (int)((y - s * 1.2f) * 6); x0 >= 0 && Y < (int)((y + s * 0.4f) * 6) && Y < h; Y++)
                            if (r6_far(r6_px(px, w, h, (float)X, (float)Y), bg, 12)) y1 = Y, y0 = y0 < 0 ? Y : y0;
                        if (x1 - x0 > 8 && y1 - y0 > 8) {
                            long c0 = r6_px(px, w, h, (float)X, (float)((y0 + y1) / 2)), c1 = r6_px(px, w, h, (float)(x0 + (x1 - x0) / 8), (float)((y0 + y1) / 2));
                            glossy += r6_far(c0, c1, 24);
                        }
                    }
                }
                free(px);
                px = NULL;
            }
            CHECK(glossy == 2, "Segoe UI Emoji: the green and blue balls glossy in pixels (centre and rim differ): %d of 2", glossy);
            printf("r6 colr: Segoe UI Emoji (COLR version 1): %d radial shadings, 8 emoji copied back, %d of 2 balls glossy\n", r6_count(pdf, n, "/ShadingType 3"), glossy);
            free(pdf);
            apress_close(d);
        }
    }
    printf("r6 colr: COLR version 1 paints (layers, glyphs, radial and linear gradients, transform, scale, composite, a ClipBox, PaintColrGlyph, a cycle "
           "refused) as forms of native shadings, soft masks for their alphas, /ActualText, no stroke; the pixels from centre to rim\n");
}

/* a PNG of w x h: a white disc on red (for background-image), into a file */
static int r6_png(const char *path, int w, int h) {
    uint8_t *px = (uint8_t *)malloc((size_t)w * (size_t)h * 4);
    apress_buf b;
    int x, y, rc = -1;
    FILE *fp;
    if (!px) return -1;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            uint8_t *p = px + ((size_t)y * (size_t)w + (size_t)x) * 4;
            int in = (x - w / 2) * (x - w / 2) + (y - h / 2) * (y - h / 2) < (h / 3) * (h / 3);
            p[0] = 255, p[1] = in ? 255 : 0, p[2] = in ? 255 : 0, p[3] = 255;
        }
    memset(&b, 0, sizeof b);
    if (!apress_png_encode(px, w, h, w * 4, 1, &b) && (fp = fopen(path, "wb")) != NULL) {
        rc = fwrite(b.p, 1, b.n, fp) == b.n ? 0 : -1;
        fclose(fp);
    }
    apress_buf_free(&b);
    free(px);
    return rc;
}

/* ---------------------------------------------------------------- the rest of print CSS */

static void test_r6_css(void) {
    char err[200], png[64], css[4096];
    r6_hit hit[64];
    apress_doc *d;
    size_t n;
    uint8_t *pdf, *px = NULL;
    int w, h, k, m;
    snprintf(png, sizeof png, "test-press-r6-%u.png", (unsigned)rnd());
    CHECK(!r6_png(png, 40, 20), "css: a picture for background-image");
    snprintf(css, sizeof css,
             ".rad { height: 30mm; background: radial-gradient(circle at 30%% 30%%, #FFFF00 0%%, #0000FF 100%%); }\n"
             ".ell { height: 20mm; background: radial-gradient(ellipse at center, #FF0000, #00FF00); }\n"
             ".op { opacity: 0.4; background: #FF0000; border: 2pt solid #00FF00; color: #0000FF; padding: 2mm; }\n"
             ".ti { text-indent: 2em; }\n.hang { text-indent: -1.5em; padding-left: 1.5em; }\n"
             ".c1 { color: hsl(174, 78%%, 26%%); } .c2 { color: hsla(174, 78%%, 26%%, 0.5); } .c3 { color: rgb(15 118 110 / 20%%); } .c4 { color: hsl(174 78%% 26%% / 0.2); }\n"
             ".c5 { color: hsl(0.5turn 100%% 50%%); } .c6 { color: rgb(100%% 0%% 0%%); }\n"
             ".sh { height: 20mm; margin: 10mm 0; background: #FFFFFF; box-shadow: 0 4pt 10pt rgba(0, 0, 0, 0.18); }\n"
             ".ins { height: 10mm; background: #FFFFFF; box-shadow: inset 0 0 4pt #000000; }\n"
             ".cb { position: relative; height: 40mm; background: #EEEEEE; }\n"
             ".a1 { position: absolute; top: 5mm; left: 10mm; width: 20mm; height: 8mm; z-index: -1; background: #FF0001; }\n"
             ".a2 { position: absolute; bottom: 5mm; right: 10mm; width: 20mm; height: 8mm; z-index: 10; background: #0000FE; }\n"
             ".a3 { position: absolute; top: 1mm; right: 1mm; width: 5mm; height: 5mm; z-index: 20; background: #00FE00; }\n"
             ".fl { float: left; width: 40mm; height: 25mm; margin-right: 4mm; background: #CCCCCD; }\n"
             ".fl2 { float: left; width: 30mm; height: 40mm; background: #CCCDCC; }\n"
             ".fr { float: right; width: 30mm; height: 20mm; background: #CDCDCC; }\n"
             ".cl { clear: both; }\n"
             ".mc { column-count: 2; column-gap: 6mm; column-rule: 0.5pt solid #CBD5E1; } .sp { column-span: all; }\n"
             ".bg { width: 40mm; height: 20mm; border-radius: 4mm; background: url('%s') center / cover no-repeat; }\n"
             ".bgc { width: 60mm; height: 20mm; background-image: url(%s); background-size: contain; background-position: center; background-repeat: no-repeat; }\n"
             ".oimg { opacity: 0.5; }\n",
             png, png);
    {
        char *body = (char *)malloc(16384);
        int i;
        size_t bl = 0;
        if (!body) return;
        bl += (size_t)snprintf(body + bl, 16384 - bl,
                               "::: div .rad\n:::\n\n::: div .ell\n:::\n\n::: div .op\nOpaque text.\n:::\n\n"
                               "{.ti}\nIndented first line of a paragraph long enough to wrap onto a second line in the column of this page.\n\n"
                               "{.hang}\nHanging first line of a paragraph long enough to wrap onto a second line in the column of this page too.\n\n"
                               "[Alpha1]{.c1} [Bravo2]{.c2} [Charlie3]{.c3} [Delta4]{.c4} [Echo5]{.c5} [Foxtrot6]{.c6}\n\n"
                               "::: div .sh\n:::\n\n::: div .ins\n:::\n\n"
                               "::: div .cb\n::: div .a1\n:::\n::: div .a2\n:::\n::: div .a3\n:::\nInside the containing block.\n:::\n\n"
                               "::: div .fl\nFloat.\n:::\n\n::: div .fr\nRight.\n:::\n\n");
        for (i = 0; i < 4; i++) bl += (size_t)snprintf(body + bl, 16384 - bl, "Beside the floats line words go on and on to fill lines next to them %d. ", i);
        bl += (size_t)snprintf(body + bl, 16384 - bl, "\n\n{.cl}\nCleared below both.\n\n::: div .fl2\nTall.\n:::\n\nShort beside.\n\n{.cl}\nCleared again.\n\n"
                                                      "::: div .bg\n:::\n\n::: div .bgc\n:::\n\n::: div .oimg\n::: div .bg\n:::\n:::\n\n"
                                                      "::: div .mc\n### Across {.sp}\n\n");
        for (i = 0; i < 6; i++) bl += (size_t)snprintf(body + bl, 16384 - bl, "Column paragraph %d with words enough to take a few lines of a narrow column.\n\n", i);
        snprintf(body + bl, 16384 - bl, ":::\n");
        d = r6_book(css, body, err, sizeof err);
        free(body);
    }
    CHECK(d != NULL, "css: the book opens (%s)", err);
    if (!d) {
        remove(png);
        return;
    }
    for (k = 0; k < apress_warning_count(d); k++) CHECK(0, "css: no message: %s", apress_warning_get(d, k));
    pdf = book_pdf(d, &n);
    /* CSS-1: radial-gradient(): circle and ellipse as radial shadings */
    m = r6_find(d, r6_radial, NULL, hit, 64);
    CHECK(m >= 2 && pdf && r6_count(pdf, n, "/ShadingType 3") >= 2, "CSS-1: radial-gradient(circle ...), radial-gradient(ellipse ...): %d radial grounds, %d radial shadings",
          m, pdf ? r6_count(pdf, n, "/ShadingType 3") : 0);
    if (m >= 2) {
        const apress_deco *c = hit[0].it->u.deco, *e = hit[1].it->u.deco;
        float bw = hit[0].it->w, bh = hit[0].it->h, far = apress_sqrtf(0.7f * 0.7f * bw * bw + 0.7f * 0.7f * bh * bh);
        CHECK(apress_fabsf(c->m[4] - 0.3f * bw) < 0.01f && apress_fabsf(c->m[5] - 0.3f * bh) < 0.01f && apress_fabsf(c->m[0] - c->m[3]) < 0.01f &&
                  apress_fabsf(c->m[0] - far) < 0.05f,
              "CSS-1: circle at 30%% 30%%: its centre, one radius to the farthest corner (%g, %g)", (double)c->m[0], (double)far);
        CHECK(apress_fabsf(e->m[0] - e->m[3]) > 1 && apress_fabsf(e->m[0] / e->m[3] - hit[1].it->w / hit[1].it->h) < 0.01f,
              "CSS-1: ellipse: rx / ry as the box's sides (%g / %g)", (double)e->m[0], (double)e->m[3]);
    }
    if (!apress_render_rgba(d, 0, 2, &px, &w, &h)) { /* the circle's centre yellow, its far corner blue */
        if (m >= 1) {
            const r6_hit *r = &hit[0];
            float x = r->x + r->it->x, y = r->y + r->it->y;
            long c0 = r6_px(px, w, h, (x + 0.3f * r->it->w) * 2, (y + 0.3f * r->it->h) * 2), c1 = r6_px(px, w, h, (x + r->it->w - 2) * 2, (y + r->it->h - 2) * 2);
            CHECK(c0 >= 0 && ((c0 >> 16) & 255) > 200 && ((c0 >> 8) & 255) > 200 && (c0 & 255) < 80 && (c1 & 255) > 150 && ((c1 >> 16) & 255) < 120,
                  "CSS-1 pixels: the centre %06lX (yellow), the far corner %06lX (blue)", c0, c1);
        }
        { /* CSS-3: box-shadow: darker under the box's bottom edge, the page further down */
            uint32_t white = 0xFFFFFFFFu;
            r6_hit s[16];
            int ns = r6_find(d, r6_rgb, &white, s, 16), i;
            for (i = 0; i < ns; i++) {
                const apress_item *it = s[i].it;
                if (it->kind == IT_RECT && !it->u.deco && it->w > 100 && apress_fabsf(it->h - 20 * AP_MM) < 0.1f && s[i].where == 0) {
                    float x = s[i].x + it->x + it->w / 2, yb = s[i].y + it->y + it->h;
                    long under = r6_px(px, w, h, x * 2, (yb + 4) * 2), far = r6_px(px, w, h, x * 2, (yb + 24) * 2), page = r6_px(px, w, h, 4, 4);
                    CHECK(under >= 0 && far == page && ((under >> 16) & 255) + 8 < ((page >> 16) & 255),
                          "CSS-3 pixels: the shadow darker under the box (%06lX) than the page (%06lX), gone 24 pt down (%06lX)", under, page, far);
                    break;
                }
            }
            CHECK(i < ns, "CSS-3: the shadowed box");
        }
        free(px);
    }
    { /* CSS-2: opacity 0.4 on the ground, the border and the text */
        uint32_t red = 0xFF0000FFu, green = 0x00FF00FFu;
        r6_hit g[4], b[4], t[4];
        int ng = r6_find(d, r6_rgb, &red, g, 4), nb = r6_find(d, r6_rgb, &green, b, 4), nt = r6_find(d, r6_text, "Opaque", t, 4);
        CHECK(ng >= 1 && (g[0].it->fill & 255) == 102, "CSS-2: opacity 0.4: the ground's alpha 102 (%u)", ng ? (unsigned)(g[0].it->fill & 255) : 0);
        CHECK(nb >= 1 && (b[0].it->fill & 255) == 102, "CSS-2: opacity 0.4: the border's alpha 102 (%u)", nb ? (unsigned)(b[0].it->fill & 255) : 0);
        CHECK(nt == 1 && (t[0].it->fill & 255) == 102 && (t[0].it->fill >> 8) == 0x0000FF, "CSS-2: opacity 0.4: the text's alpha 102 (%08X)", nt ? (unsigned)t[0].it->fill : 0);
    }
    { /* CSS-2: an image at opacity 0.5; CSS-7: background-image cover and contain, clipped to the corners */
        int img = IT_IMAGE, clip = IT_CLIP, ni = r6_find(d, r6_kind, &img, hit, 64), i, faded = 0, cover = 0, contain = 0;
        r6_hit cl[16];
        int nc = r6_find(d, r6_kind, &clip, cl, 16), rounded = 0;
        for (i = 0; i < ni; i++) { /* each picture against the clip just before it: its box */
            const apress_item *it = hit[i].it, *c = NULL;
            int j;
            for (j = 0; j < nc; j++)
                if (cl[j].page == hit[i].page && cl[j].where == hit[i].where && cl[j].order < hit[i].order) c = cl[j].it;
            faded += it->c > 0.49f && it->c < 0.51f;
            if (getenv("R6DBG"))
                fprintf(stderr, "image p%d w%d o%d: %g %g %g %g clip %g %g %g\n", hit[i].page, hit[i].where, hit[i].order, (double)it->x, (double)it->y, (double)it->w,
                        (double)it->h, c ? (double)c->x : -1.0, c ? (double)c->y : -1.0, c ? (double)c->w : -1.0);
            if (!c || apress_fabsf(it->w - 40 * AP_MM) > 0.1f || apress_fabsf(it->h - 20 * AP_MM) > 0.1f) continue; /* 40 x 20 pixels into 40 x 20 mm or 60 x 20 mm */
            cover += apress_fabsf(c->w - 40 * AP_MM) < 0.1f && apress_fabsf(it->x - c->x) < 0.05f && apress_fabsf(it->y - c->y) < 0.05f;
            contain += apress_fabsf(c->w - 60 * AP_MM) < 0.1f && apress_fabsf(it->x - (c->x + 10 * AP_MM)) < 0.05f; /* centred: 10 mm each side */
        }
        for (i = 0; i < nc; i++) rounded += cl[i].it->u.deco && apress_fabsf(cl[i].it->u.deco->r[0] - 4 * AP_MM) < 0.05f;
        CHECK(ni >= 3 && cover >= 2 && contain >= 1, "CSS-7: background-image: cover (%d) and contain (%d): %d pictures", cover, contain, ni);
        CHECK(rounded >= 2, "CSS-7: the picture clipped to the box's corners (%d clips of 4 mm)", rounded);
        CHECK(faded >= 1, "CSS-2: opacity 0.5 on a box with a picture: the picture at half (%d)", faded);
        CHECK(pdf && r6_count(pdf, n, "/Subtype /Image") >= 1, "CSS-7: the picture embedded once");
    }
    { /* CSS-2: text-indent 2em: the first line 2 em in, the second at the start; -1.5em: hanging */
        r6_hit t[8];
        int nt = r6_find(d, r6_text, "Indented", t, 8), n2 = 0, i;
        float x0 = nt ? t[0].it->x : 0, size = nt ? t[0].it->a : 0, y0 = nt ? t[0].y + t[0].it->y : 0;
        r6_hit all[64];
        int na = r6_find(d, r6_any_text, NULL, all, 64);
        for (i = 0; i < na; i++)
            if (all[i].page == (nt ? t[0].page : -1) && all[i].y + all[i].it->y > y0 + 1 && all[i].y + all[i].it->y < y0 + size * 3 &&
                apress_fabsf(all[i].it->x - (x0 - 2 * size)) < 0.05f)
                n2++;
        CHECK(nt == 1 && n2 >= 1, "CSS-2: text-indent: 2em: the first line at 2 em (%g), the next at the start (%d)", (double)size, n2);
        nt = r6_find(d, r6_text, "Hanging", t, 8);
        CHECK(nt == 1 && apress_fabsf(t[0].it->x) < 0.05f, "CSS-2: text-indent: -1.5em: the first line out into the padding (%g)", nt ? (double)t[0].it->x : -1.0);
    }
    { /* CSS-2: hsl(), hsla(), rgb(r g b / a), hsl(h s l / a), turn, per cents */
        static const char *const W[6] = {"Alpha1", "Bravo2", "Charlie3", "Delta4", "Echo5", "Foxtrot6"};
        static const uint32_t C[6] = {0x0F766CFFu, 0x0F766C80u, 0x0F766E33u, 0x0F766C33u, 0x00FFFFFFu, 0xFF0000FFu};
        for (k = 0; k < 6; k++) {
            r6_hit t[2];
            int nt = r6_find(d, r6_text, W[k], t, 2);
            CHECK(nt == 1 && t[0].it->fill == C[k], "CSS-2: %s (hsl, hsla, rgb / a, hsl / a, turn, per cents): %08X (%08X)", W[k], (unsigned)C[k],
                  nt ? (unsigned)t[0].it->fill : 0);
        }
    }
    { /* CSS-4: position: absolute from the containing block's padding box; z-index -1 under the flow, 10 and 5 over it, in order */
        uint32_t grey = 0xEEEEEEFFu, a1 = 0xFF0001FFu, a2 = 0x0000FEFFu, a3 = 0x00FE00FFu;
        r6_hit cb[2], h1[2], h2[2], h3[2], tx[2];
        int ncb = r6_find(d, r6_rgb, &grey, cb, 2), n1 = r6_find(d, r6_rgb, &a1, h1, 2), n2 = r6_find(d, r6_rgb, &a2, h2, 2), n3 = r6_find(d, r6_rgb, &a3, h3, 2),
            nt = r6_find(d, r6_text, "Inside", tx, 2);
        if (ncb == 1 && n1 == 1 && n2 == 1 && n3 == 1 && nt == 1) {
            const apress_item *c = cb[0].it, *p1 = h1[0].it, *p2 = h2[0].it;
            CHECK(apress_fabsf(p1->x - (c->x + 10 * AP_MM)) < 0.05f && apress_fabsf(p1->y - (c->y + 5 * AP_MM)) < 0.05f,
                  "CSS-4: top: 5mm; left: 10mm (%g %g from %g %g)", (double)p1->x, (double)p1->y, (double)c->x, (double)c->y);
            CHECK(apress_fabsf(p2->x + p2->w - (c->x + c->w - 10 * AP_MM)) < 0.05f && apress_fabsf(p2->y + p2->h - (c->y + c->h - 5 * AP_MM)) < 0.05f,
                  "CSS-4: bottom: 5mm; right: 10mm (%g %g)", (double)(p2->x + p2->w), (double)(p2->y + p2->h));
            CHECK(h1[0].where == 0 && h1[0].order > cb[0].order && h2[0].where == 2 && h3[0].where == 2 && h2[0].order < h3[0].order,
                  "CSS-4: z-index -1 drawn over the block's ground and under its text, 10 then 20 over everything (the book's order the other way)");
            CHECK(c->h > 40 * AP_MM - 0.1f && c->h < 40 * AP_MM + 0.1f, "CSS-4: out of the flow: the block as tall as its height (%g)", (double)c->h);
        } else
            CHECK(0, "CSS-4: the block and its three positioned children (%d %d %d %d %d)", ncb, n1, n2, n3, nt);
        if (pdf) { /* the order in the content stream: red, then the text, then green, then blue */
            apress_buf ops;
            const char *r, *g, *b;
            pdf_ops(pdf, n, &ops);
            apress_buf_byte(&ops, 0);
            r = ops.p ? strstr((const char *)ops.p, "1 0 0.004 rg") : NULL, g = ops.p ? strstr((const char *)ops.p, "0 0.996 0 rg") : NULL,
            b = ops.p ? strstr((const char *)ops.p, "0 0 0.996 rg") : NULL;
            CHECK(r && g && b && r < b && b < g, "CSS-4: the content stream: z-index -1, then 10, then 20");
            apress_buf_free(&ops);
        }
    }
    { /* CSS-5: float left and right: the lines beside them narrower, past the left one; clear: both below them */
        uint32_t fl = 0xCCCCCDFFu, fr = 0xCDCDCCFFu;
        r6_hit l[2], r[2], t[64], c[2];
        int nl = r6_find(d, r6_rgb, &fl, l, 2), nr = r6_find(d, r6_rgb, &fr, r, 2), nt = r6_find(d, r6_text, "Beside", t, 64), nc = r6_find(d, r6_text, "below", c, 2);
        if (nl == 1 && nr == 1 && nt >= 1 && nc == 1) {
            float lx = l[0].x + l[0].it->x, lr = lx + l[0].it->w, lb = l[0].y + l[0].it->y + l[0].it->h, rx = r[0].x + r[0].it->x, tx = t[0].x + t[0].it->x;
            r6_hit all[256];
            int na = r6_find(d, r6_any_text, NULL, all, 256), i, beside = 0, past = 0;
            CHECK(apress_fabsf(tx - (lr + 4 * AP_MM)) < 0.05f, "CSS-5: the first line beside the left float, past its margin (%g, %g)", (double)tx, (double)(lr + 4 * AP_MM));
            for (i = 0; i < na; i++) {
                float y = all[i].y + all[i].it->y, x = all[i].x + all[i].it->x, x1 = x + text_w(d, all[i].it);
                if (all[i].page != l[0].page || y < l[0].y + l[0].it->y || y > lb + 30) continue;
                if (y < lb - 2 && x1 <= rx + 0.05f && x >= lr) beside++;
                if (y > lb + 2 && apress_fabsf(x - lx) < 0.05f) past++;
            }
            CHECK(beside >= 2 && past >= 1, "CSS-5: lines beside the floats within them (%d), the full width after the left one's bottom (%d)", beside, past);
            CHECK(c[0].page > l[0].page || c[0].y + c[0].it->y > lb, "CSS-5: clear: both: below the floats (%g > %g)", (double)(c[0].y + c[0].it->y), (double)lb);
            { /* a float still there: clear: both below it, the short paragraph beside it */
                uint32_t f2 = 0xCCCDCCFFu;
                r6_hit g2[2], s2[2], c2[2];
                int n2 = r6_find(d, r6_rgb, &f2, g2, 2), ns2 = r6_find(d, r6_text, "Short", s2, 2), nc2 = r6_find(d, r6_text, "again.", c2, 2);
                float fb = n2 ? g2[0].y + g2[0].it->y + g2[0].it->h : 0;
                CHECK(n2 == 1 && ns2 == 1 && nc2 == 1 && s2[0].page == g2[0].page && s2[0].x + s2[0].it->x >= g2[0].x + g2[0].it->x + g2[0].it->w - 0.05f &&
                          (c2[0].page > g2[0].page || c2[0].y + c2[0].it->y > fb),
                      "CSS-5: a paragraph beside a float, clear: both below it (%g > %g)", nc2 ? (double)(c2[0].y + c2[0].it->y) : 0.0, (double)fb);
            }
        } else
            CHECK(0, "CSS-5: the floats and their text (%d %d %d %d)", nl, nr, nt, nc);
    }
    { /* CSS-6: two columns, a rule between them, a heading across them */
        r6_hit t[16], s[2], ln[64];
        int nt = r6_find(d, r6_text, "Column", t, 16), ns = r6_find(d, r6_text, "Across", s, 2), line = IT_LINE, nln = r6_find(d, r6_kind, &line, ln, 64), i, left = 0, right = 0,
            rule = 0;
        float cw = (d->cw - 6 * AP_MM) / 2;
        for (i = 0; i < nt; i++) left += apress_fabsf(t[i].it->x) < 0.05f, right += apress_fabsf(t[i].it->x - (cw + 6 * AP_MM)) < 0.05f;
        for (i = 0; i < nln; i++) rule += apress_fabsf(ln[i].it->x - (cw + 3 * AP_MM)) < 0.05f && ln[i].it->x == ln[i].it->w && ln[i].it->stroke == 0xCBD5E1FFu;
        CHECK(nt == 6 && left >= 2 && right >= 2, "CSS-6: six paragraphs in two columns (%d left, %d right of %d)", left, right, nt);
        CHECK(rule == 1, "CSS-6: column-rule in the middle of the gap (%d)", rule);
        for (i = 0, k = 0; i < nt; i++) k += ns == 1 && t[i].page == s[0].page && t[i].y + t[i].it->y <= s[0].y + s[0].it->y + 1;
        CHECK(ns == 1 && nt && !k && s[0].it->x == 0, "CSS-6: column-span: all: the heading above both columns (%d lines beside it), from the start", k);
    }
    free(pdf);
    apress_close(d);
    { /* CSS-6: columns longer than a page: the first page's columns full, the rest balanced on the next */
        char *body = (char *)malloc(40000);
        size_t bl = 0;
        int i, p0 = 0, p1 = 0;
        r6_hit t[512];
        if (!body) return;
        bl += (size_t)snprintf(body + bl, 40000 - bl, "::: div .mc\n");
        for (i = 0; i < 120; i++) bl += (size_t)snprintf(body + bl, 40000 - bl, "Long %d words enough to take a line or two of a column of this page.\n\n", i);
        snprintf(body + bl, 40000 - bl, ":::\n");
        d = r6_book(".mc { column-count: 2; column-gap: 6mm; }", body, err, sizeof err);
        free(body);
        k = d ? r6_find(d, r6_text, "Long", t, 512) : 0;
        for (i = 0; i < k; i++) p0 += t[i].page == 0, p1 += t[i].page >= 1;
        CHECK(d && k == 120 && p0 > 0 && p1 > 0 && d->npages >= 2, "CSS-6: 120 paragraphs in columns over %d pages (%d on the first, %d after)", d ? d->npages : 0, p0, p1);
        apress_close(d);
    }
    { /* SVG <radialGradient>: a radial shading, its pixels from the focus out */
        int wa;
        uint8_t *p = svg_pdf("<defs><radialGradient id=\"r\" cx=\"50%\" cy=\"50%\" r=\"50%\"><stop offset=\"0\" stop-color=\"#FFFF00\"/><stop offset=\"1\" "
                             "stop-color=\"#0000FF\"/></radialGradient></defs><circle cx=\"50\" cy=\"50\" r=\"40\" fill=\"url(#r)\"/>",
                             &n, &wa);
        CHECK(p && !wa && r6_count(p, n, "/ShadingType 3") == 1, "CSS-1: <radialGradient>: a radial shading (%d), no message", p ? r6_count(p, n, "/ShadingType 3") : 0);
        free(p);
        d = open_str("---\nheader: none\nfooter: none\n---\n::: svg viewbox=100 100\n<defs><radialGradient id=\"r\"><stop offset=\"0\" stop-color=\"#FFFF00\"/>"
                     "<stop offset=\"1\" stop-color=\"#0000FF\"/></radialGradient></defs><circle cx=\"50\" cy=\"50\" r=\"40\" fill=\"url(#r)\"/>\n:::\n",
                     err, sizeof err);
        if (d && !apress_render_rgba(d, 0, 2, &px, &w, &h)) {
            r6_hit r[2];
            int nr = r6_find(d, r6_radial, NULL, r, 2);
            if (nr == 1) {
                const apress_deco *g = r[0].it->u.path.deco;
                float ox = r[0].x + r[0].it->x, oy = r[0].y + r[0].it->y, cx = ox + g->m[0] * 0.5f + g->m[4], cy = oy + g->m[3] * 0.5f + g->m[5];
                long c0 = r6_px(px, w, h, cx * 2, cy * 2), c1 = r6_px(px, w, h, (cx + g->m[0] * 0.47f) * 2, cy * 2);
                CHECK(c0 >= 0 && c1 >= 0 && ((c0 >> 8) & 255) > 180 && (c1 & 255) > 150, "CSS-1 pixels: <radialGradient>: the centre %06lX, near the rim %06lX", c0, c1);
            } else
                CHECK(0, "CSS-1: the circle's radial gradient");
            free(px);
        }
        apress_close(d);
    }
    { /* @page :left / :right: a mirrored gutter, the text as wide as the narrower page */
        char *body = (char *)malloc(20000);
        size_t bl = 0;
        int i;
        if (!body) return;
        for (i = 0; i < 90; i++) bl += (size_t)snprintf(body + bl, 20000 - bl, "Gutter paragraph %d of a trade paperback page.\n\n", i);
        d = r6_book("@page { size: 6in 9in; margin: 0.75in 0.5in; } @page :right { margin-left: 0.875in; } @page :left { margin-right: 0.875in; }",
                    body, err, sizeof err);
        free(body);
        CHECK(d && d->npages >= 3 && d->pw == 432 && apress_fabsf(d->cw - 333) < 0.01f && d->pages[0].npl && d->pages[1].npl && d->pages[2].npl &&
                  apress_fabsf(d->pages[0].pl[0].x - 63) < 0.01f && apress_fabsf(d->pages[1].pl[0].x - 36) < 0.01f && apress_fabsf(d->pages[2].pl[0].x - 63) < 0.01f,
              "@page :right / :left: 0.875 in on the binding side (63 pt on page 1, 36 on page 2), the text 4.625 in wide (%g)", d ? (double)d->cw : 0.0);
        apress_close(d);
    }
    remove(png);
    printf("r6 css: radial-gradient() (circle, ellipse) and <radialGradient> as radial shadings, opacity on grounds, borders, text and pictures, "
           "text-indent (2em, hanging), hsl() / hsla() / slash syntax, box-shadow (outer, inset), position: absolute with z-index (-1, 5, 10), "
           "float left / right and clear, columns (rule, span, a page and more), background-image (cover, contain, corners), @page :left / :right margins\n");
}

/* ---------------------------------------------------------------- fuzzing COLR version 1 */

/* COLR version 1 fonts mutated (its table above all): opened, the paint walked, the emoji written as PDF and drawn; a
 * graph that does not hold together falls back (version 0 layers or no colour) */
static void fuzz_colr1(int iterations) {
    size_t n, colr_at = 0, colr_len = 0, i;
    uint8_t *f = tf_build_ex(&n, TF_COLR | TF_COLR1), *g = f ? (uint8_t *)malloc(n) : NULL;
    int it, opened = 0, painted = 0, ng = 1 + TF_NASCII + TF_NCJK;
    for (i = 12; f && i + 16 <= 12 + 16 * (size_t)be16(f + 4); i += 16) /* the COLR table: where most changes go */
        if (!memcmp(f + i, "COLR", 4)) colr_at = be32(f + i + 8), colr_len = be32(f + i + 12);
    for (it = 0; g && it < iterations; it++) {
        apress_ttf *t;
        int m;
        memcpy(g, f, n);
        for (m = 0; m < 1 + (int)(rnd() % 6); m++) {
            size_t at = colr_len && rnd() % 4 ? colr_at + rnd() % colr_len : rnd() % n;
            g[at] = rnd() % 3 ? (uint8_t)rnd() : (uint8_t)(g[at] ^ (1u << (rnd() % 8)));
        }
        t = apress_ttf_open(g, n, 0);
        if (t) {
            apress_colr_fill F[32];
            float box[4];
            int hb, k;
            opened++;
            for (k = 0; k < 9; k++) painted += apress_ttf_colr_paint(t, (unsigned)(k < 4 ? k : ng + k - 4), F, 32, box, &hb) > 0;
            apress_ttf_close(t);
            if (it % 4 == 0) { /* the whole way: the font as the body's, the emoji written and drawn */
                apress_options o;
                apress_doc *d;
                char err[200];
                const char *md = "---\nheader: none\nfooter: none\n---\n\xF0\x9F\xA7\xAD \xE2\xAD\x90 \xF0\x9F\x98\x80 Az\n";
                memset(&o, 0, sizeof o);
                o.font_data = g, o.font_size = n, o.no_system_fonts = 1, o.deterministic = 1;
                d = apress_open_memory(md, strlen(md), &o, err, sizeof err);
                if (d) {
                    uint8_t *p = NULL, *px = NULL;
                    size_t np;
                    int w, h;
                    if (!apress_build_pdf(d, &p, &np)) CHECK(np > 100 && !memcmp(p, "%PDF", 4), "fuzz colr1 %d: a PDF", it);
                    free(p);
                    if (!apress_render_rgba(d, 0, 1.5f, &px, &w, &h)) free(px);
                    apress_close(d);
                }
            }
        }
    }
    free(f);
    free(g);
    printf("fuzz colr1: %d mutated COLR version 1 fonts: %d opened, %d paints walked, written and drawn (one in four): no crash\n", iterations, opened, painted);
}
