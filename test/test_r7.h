/*
 * test_r7.h - R7's tests, included by test_press.c after test_r6.h: @font-face faces (their sources, weights and styles,
 * a second face for another script, their own bold and italic: no synthetic stroke or slant over them, one subset of a
 * file), smooth box-shadows and fades (native shadings under soft masks), mitered borders of sides of their own colours,
 * overflow: hidden clipping round corners (grid, flex, a padded box, across pages), the page's own header and footer,
 * cards in columns, anchors and links (#ch1, ::: a href=, [text](#id){.a}).
 */

/* ---------------------------------------------------------------- helpers */

/* a book of the test font with style sheets by path */
static apress_doc *r7_open(const char *md, const char *const *styles, int nstyles, char *err, size_t cap) {
    apress_options o;
    memset(&o, 0, sizeof o);
    o.font_data = o.mono_data = g_font, o.font_size = o.mono_size = g_font_size, o.no_system_fonts = 1, o.deterministic = 1;
    o.style_paths = styles, o.nstyles = nstyles;
    return apress_open_memory(md, strlen(md), &o, err, cap);
}

/* the PDF of a book (free it) and its content streams inflated (free them) */
static uint8_t *r7_pdf(apress_doc *d, size_t *n, apress_buf *ops) {
    uint8_t *p = NULL;
    *n = 0;
    memset(ops, 0, sizeof *ops);
    if (!d || apress_build_pdf(d, &p, n)) return NULL;
    pdf_ops(p, *n, ops);
    return p;
}

/* the messages that hold s */
static int r7_warned(apress_doc *d, const char *s) {
    int k, n = 0;
    for (k = 0; d && k < apress_warning_count(d); k++) n += strstr(apress_warning_get(d, k), s) != NULL;
    return n;
}

/* the slot of the font opened from a file whose path ends with tail (-1: none) */
static int r7_slot(const apress_doc *d, const char *tail) {
    int i;
    size_t k = strlen(tail);
    for (i = 0; i < d->nfonts; i++) {
        size_t l = strlen(d->fonts[i].path);
        if (d->fonts[i].ttf && l >= k && !strcmp(d->fonts[i].path + l - k, tail)) return i;
    }
    return -1;
}

static int r7_shadow(const apress_item *it, const void *arg) { return it->kind == IT_RECT && it->u.deco && it->u.deco->shadow == *(const int *)arg; }
static int r7_clip(const apress_item *it, const void *arg) { /* a clip: of a path (arg 1) or of a rectangle (0) */
    return it->kind == IT_CLIP && ((it->flags & IF_PATH) != 0) == *(const int *)arg;
}
static int r7_link(const apress_item *it, const void *arg) { return it->kind == IT_LINK && it->u.href && !strcmp(it->u.href, (const char *)arg); }

/* the brightness of a pixel (R + G + B); -1 outside */
static int r7_lum(const uint8_t *px, int w, int h, float x, float y) {
    long c = r6_px(px, w, h, x, y);
    return c < 0 ? -1 : (int)((c >> 16) + ((c >> 8) & 255) + (c & 255));
}

/* ---------------------------------------------------------------- F-R7-1: @font-face */

static void test_r7_fonts(void) {
    static const char md[] = "---\ntitle: Faces\nheader: none\nfooter: none\n---\n\nPlain words here.\n\n"
                             "The **bold run \xE4\xB8\xAD\xE6\x96\x87** and *italic run* and [semi text]{.semi}.\n";
    char err[256], css[2048], ital[600], url[700], *u;
    const char *tmp = getenv("TMPDIR"), *styles[1];
    size_t lsize = 0, csize = 0, n;
    uint8_t *latin = tf_build_ex(&lsize, TF_LATIN), *cjk = tf_build_ex(&csize, 0), *pdf;
    apress_doc *d;
    apress_buf ops;
    float x, y;
    const apress_item *plain, *bold, *han, *it, *semi;
    int sr, sb, si, sc, faces = 0, i;
    if (!tmp || !*tmp) tmp = getenv("TEMP");
    if (!tmp || !*tmp) tmp = getenv("TMP");
    if (!tmp || !*tmp) tmp = "/tmp";
    apress_os_mkdir("build");
    apress_os_mkdir("build/r7");
    snprintf(ital, sizeof ital, "%s/apress r7 italic.ttf", tmp); /* an absolute path with a space: file:///...%20... */
    CHECK(latin && cjk && !apress_os_write("build/r7/latin-regular.ttf", latin, lsize) && !apress_os_write("build/r7/latin-bold.ttf", latin, lsize) &&
              !apress_os_write("build/r7/cjk.ttf", cjk, csize) && !apress_os_write(ital, latin, lsize),
          "R7 fonts: the faces written");
    for (u = url + snprintf(url, sizeof url, "file://%s", ital[0] == '/' ? "" : "/"), i = 0; ital[i] && u < url + sizeof url - 4; i++)
        if (ital[i] == ' ') memcpy(u, "%20", 3), u += 3;
        else *u++ = ital[i] == '\\' ? '/' : ital[i];
    *u = 0;
    snprintf(css, sizeof css,
             "@font-face { font-family: \"Latin\"; src: local('Latin Regular'), url(http://example.invalid/x.ttf), url(\"latin-regular.ttf\") format(\"truetype\"); "
             "font-weight: normal; }\n"
             "@font-face { font-family: Latin; src: url(latin-bold.ttf); font-weight: bold; }\n"
             "@font-face { font-family: 'latin'; src: url('latin-bold.ttf'); font-weight: 600; }\n"
             "@font-face { font-family: 'Latin'; src: url('%s') format('truetype'); font-style: italic; }\n"
             "@font-face { font-family: 'CJKFace'; src: url(data:font/ttf;base64,AAAA), url(cjk.ttf); font-weight: 400 500; }\n"
             "body { font-family: 'Latin', 'CJKFace', sans-serif; }\n.semi { font-weight: 600; }\n",
             url);
    CHECK(!apress_os_write("build/r7/faces.css", css, strlen(css)), "R7 fonts: the sheet written");
    styles[0] = "build/r7/faces.css";
    d = r7_open(md, styles, 1, err, sizeof err);
    CHECK(d && apress_warning_count(d) == 0, "F-R7-1: @font-face: url(\"...\"), url(...), url('file:///...%%20...') each loaded, local(), http: and data: passed over, 0 "
                                             "messages (%d: %s)", d ? apress_warning_count(d) : -1, d && apress_warning_count(d) ? apress_warning_get(d, 0) : "");
    if (!d) goto done;
    sr = r7_slot(d, "latin-regular.ttf"), sb = r7_slot(d, "latin-bold.ttf"), si = r7_slot(d, "r7 italic.ttf"), sc = r7_slot(d, "cjk.ttf");
    for (i = 0; i < d->nfonts; i++) faces += d->fonts[i].ttf && d->fonts[i].info.role && !strcmp(d->fonts[i].info.role, "face");
    CHECK(sr >= AP_FACE0 && sb >= AP_FACE0 && si >= AP_FACE0 && sc >= AP_FACE0 && faces == 4,
          "F-R7-1: four faces opened (regular, bold, italic, CJK; the 600 one the bold's file: no fifth) (%d %d %d %d, %d)", sr, sb, si, sc, faces);
    plain = text_at(d, "Plain", &x, &y), bold = text_at(d, "bold", &x, &y), han = text_at(d, "\xE4\xB8\xAD\xE6\x96\x87", &x, &y);
    it = text_at(d, "italic", &x, &y), semi = text_at(d, "semi", &x, &y);
    CHECK(plain && plain->font == sr && !(plain->flags & (IF_BOLD | IF_ITALIC)), "F-R7-1: body text in the regular face (%d)", plain ? plain->font : -1);
    CHECK(bold && bold->font == sb && !(bold->flags & IF_BOLD), "F-R7-1: <strong> in the family's bold face, no synthetic bold (%d, %d)", bold ? bold->font : -1,
          bold ? bold->flags : -1);
    CHECK(han && han->font == sc && (han->flags & IF_BOLD), "F-R7-1: its CJK in the second face of font-family, bold synthesized there alone (%d, %d)",
          han ? han->font : -1, han ? han->flags : -1);
    CHECK(it && it->font == si && !(it->flags & IF_ITALIC), "F-R7-1: <em> in the italic face (file:///, %%20), no synthetic slant (%d, %d)", it ? it->font : -1,
          it ? it->flags : -1);
    CHECK(semi && semi->font == sb && !(semi->flags & IF_BOLD), "F-R7-1: font-weight: 600 in the 600 face (the bold's file, one slot), its own bold (%d)",
          semi ? semi->font : -1);
    if ((pdf = r7_pdf(d, &n, &ops)) != NULL) {
        CHECK(op_count(&ops, "2 Tr") == 1 && r6_count(ops.p, ops.n, "0.2126") == 0, "F-R7-1: the PDF: one 2 Tr (the CJK run), no slant (%d %d)",
              op_count(&ops, "2 Tr"), r6_count(ops.p, ops.n, "0.2126"));
        CHECK(r6_count(pdf, n, "/FontFile2") == 4, "F-R7-1: four subsets embedded (the bold's file once for 600 and 700) (%d)", r6_count(pdf, n, "/FontFile2"));
        apress_buf_free(&ops);
        free(pdf);
    }
    apress_close(d);
    { /* a face that does not open: said once, the next family used */
        static const char m2[] = "---\nheader: none\nfooter: none\n---\n::: style\n@font-face { font-family: 'Gone'; src: url(build/r7/no-such-face.ttf); }\n"
                                 "body { font-family: 'Gone', serif; }\nh1 { font-family: Gone; }\n:::\n\n# Title\n\nText and more text.\n";
        d = open_str(m2, err, sizeof err);
        CHECK(d && r7_warned(d, "cannot load @font-face 'Gone': build/r7/no-such-face.ttf") == 1 && apress_warning_count(d) == 1 &&
                  text_at(d, "Text", &x, &y) && text_at(d, "Text", &x, &y)->font == 0,
              "F-R7-1: a missing file: one message (never silent), the body's font instead (%d)", d ? apress_warning_count(d) : -1);
        apress_close(d);
    }
done:
    remove(ital);
    free(latin);
    free(cjk);
    printf("r7 fonts: @font-face url(\"...\"), url(...), url('file:///...%%20...') loaded (local(), http:, data: passed over), weights (normal, bold, 600, 400 500) and italic matched, a second face for CJK, one subset for one file; native bold and italic: one 2 Tr (the CJK run), no slant; a missing face said once\n");
}

/* ---------------------------------------------------------------- F-R7-2: smooth shadows and fades */

static void test_r7_shadows(void) {
    static const char css[] = ".card { background: #FFFFFF; border-radius: 10pt; padding: 12pt; min-height: 80pt; margin: 40pt 60pt; box-shadow: 0 8pt 20pt rgba(15, 23, 42, 0.25); }\n"
                              ".ins { background: #E2E8F0; border-radius: 12pt; padding: 18pt; margin: 30pt 60pt; box-shadow: inset 0 4pt 14pt rgba(15, 23, 42, 0.45); }\n"
                              ".tiny { width: 10pt; height: 10pt; border-radius: 50%; background: #38BDF8; margin: 40pt 80pt; box-shadow: 0 0 24pt rgba(14, 165, 233, 0.9); }\n"
                              ".fade { height: 40pt; margin: 30pt 60pt; background: linear-gradient(180deg, rgba(15, 23, 42, 0.8), rgba(15, 23, 42, 0)); }\n";
    static const char body[] = "::: div .card\nA card.\n:::\n\n::: div .ins\nInset.\n:::\n\n::: div .tiny\n:::\n\n::: div .fade\n:::\n";
    char err[256];
    apress_doc *d = r6_book(css, body, err, sizeof err);
    r6_hit h[8], t[2];
    int one = 1, two = 2, k, j, mono = 1, sane = 1, rings, n2, w = 0, ht = 0;
    uint32_t white = 0xFFFFFFFFu;
    uint32_t c0f = 0x0F172AFFu;
    uint8_t *pdf, *px = NULL;
    size_t n;
    apress_buf ops;
    CHECK(d && apress_warning_count(d) == 0, "F-R7-2: the book (%s)", d && apress_warning_count(d) ? apress_warning_get(d, 0) : err);
    if (!d) return;
    k = r6_find(d, r7_shadow, &one, h, 8);
    j = r6_find(d, r7_shadow, &two, h + 4, 4);
    for (n2 = 0; n2 < k + j && n2 < 8; n2++) { /* each: eight stops from the plateau out (outer: 255 to 0; inset: up to 255), sane numbers */
        const r6_hit *e = &h[n2 < k ? n2 : 4 + n2 - k];
        const apress_deco *g = e->it->u.deco;
        int q, inset = g->shadow == 2;
        sane &= g->nstops == 8 && e->it->w >= 0 && e->it->h >= 0 && g->rc[0] > 0 && g->rc[0] < 1e4f;
        for (q = 0; q < 4; q++) sane &= g->r[q] >= 0 && g->r[q] == g->r[q];
        for (q = 1; q < 8; q++) mono &= inset ? (g->stops[q].rgba & 255) >= (g->stops[q - 1].rgba & 255) : (g->stops[q].rgba & 255) <= (g->stops[q - 1].rgba & 255);
        mono &= inset ? (g->stops[7].rgba & 255) == 255 : (g->stops[7].rgba & 255) == 0 && ((g->stops[0].rgba & 255) == 255 || e->it->w < 1);
    }
    CHECK(k == 2 && j == 1 && sane && mono, "F-R7-2: two outer blurred shadows and an inset one, each one item of an eight-stop Gaussian profile (%d %d, %d %d)", k, j,
          sane, mono);
    CHECK(k == 2 && h[1].it->w < 1 && h[1].it->h < 1 && h[1].it->u.deco->rc[0] > 28.99f && h[1].it->u.deco->rc[0] < 29.01f && h[1].it->u.deco->r[0] == 0,
          "F-R7-2: 10 pt x 10 pt, blur 24, border-radius: 50%%: the plateau shrunk to its centre, a fade of 5 + 24 pt, no negative corner (%g %g %g)",
          k == 2 ? (double)h[1].it->w : -1, k == 2 ? (double)h[1].it->u.deco->rc[0] : -1, k == 2 ? (double)h[1].it->u.deco->r[0] : -1);
    CHECK(k >= 1 && h[0].it->u.deco->rc[0] > 39.99f && h[0].it->u.deco->rc[0] < 40.01f && h[0].it->u.deco->r[0] == 0,
          "F-R7-2: 0 8pt 20pt: the plateau 20 pt inside, a fade of 40 pt, the corners of 10 pt gone in it (%g)", k ? (double)h[0].it->u.deco->rc[0] : -1);
    rings = r6_find(d, r6_rgb, &c0f, h, 8) - k - j; /* the shadow colour's rectangles and paths, the shadows aside: none (no rings) */
    CHECK(rings <= 1, "F-R7-2: no staircase of rings (%d more items of the shadow's colour: the fade alone)", rings);
    if ((pdf = r7_pdf(d, &n, &ops)) != NULL) {
        int s2 = r6_count(pdf, n, "/ShadingType 2"), s3 = r6_count(pdf, n, "/ShadingType 3"), lum = r6_count(pdf, n, "/S /Luminosity");
        CHECK(s2 >= 1 && s3 >= 1 && lum >= 4, "F-R7-2: the shadows and the fade as axial (%d) and radial (%d) shadings under soft masks (%d luminosity groups)", s2, s3, lum);
        CHECK(s2 <= 6, "F-R7-2: a shadow's four strips one shading (written once): %d axial shadings for twelve strips and a fade", s2);
        CHECK(r6_count(pdf, n, "/Coords [0 0 1 0]") >= 2, "F-R7-2: the fade's gradient in its axis's own space under cm, its colours and its alphas (%d)",
              r6_count(pdf, n, "/Coords [0 0 1 0]"));
        CHECK(op_count(&ops, "q") == op_count(&ops, "Q") && op_count(&ops, "q") > 0, "F-R7-2: q and Q in pairs (%d %d)", op_count(&ops, "q"), op_count(&ops, "Q"));
        apress_buf_free(&ops);
        free(pdf);
    }
    if (!apress_render_rgba(d, 0, 2, &px, &w, &ht)) { /* below the card: from dark to the page, smoothly; the glow round the tiny one */
        int a = r6_find(d, r6_rgb, &white, t, 2), y0, steps = 0, back = 0, prev = -1, first, last, glow, page;
        float cx = 0, by = 0;
        if (a) cx = (t[0].x + t[0].it->x + t[0].it->w / 2) * 2, by = (t[0].y + t[0].it->y + t[0].it->h) * 2;
        first = r7_lum(px, w, ht, cx, by + 2), last = r7_lum(px, w, ht, cx, by + 60), page = r7_lum(px, w, ht, 4, 4);
        for (y0 = (int)by + 1; y0 < (int)by + 60; y0++) {
            int l = r7_lum(px, w, ht, cx, (float)y0);
            if (prev >= 0 && l < prev - 2) back++;
            if (prev >= 0 && l - prev > 18) steps++;
            prev = l;
        }
        CHECK(a && first < page - 30 && last >= page - 4 && !back && !steps,
              "F-R7-2 pixels: under the card from dark (%d) to the page (%d / %d), never darker again, no step (%d %d)", first, last, page, back, steps);
        k = r6_find(d, r7_shadow, &one, h, 8);
        if (k == 2) {
            float gx = (h[1].x + h[1].it->x) * 2, gy = (h[1].y + h[1].it->y) * 2;
            glow = r7_lum(px, w, ht, gx + 30, gy);
            CHECK(glow < page - 10 && r7_lum(px, w, ht, gx + 70, gy) >= page - 3, "F-R7-2 pixels: the tiny box's glow round it (%d), none 35 pt off", glow);
        }
        apress_free(px);
    }
    apress_close(d);
    printf("r7 shadows: box-shadow blurred (outer, inset, 10 pt at blur 24 and 50 %%) as one item of an eight-stop Gaussian profile: axial and radial shadings under soft masks, written once for every strip; a fade to transparent under a soft mask; the pixels smooth, no rings\n");
}

/* ---------------------------------------------------------------- F-R7-3: border longhands, mitered rounded borders */

static void test_r7_borders(void) {
    static const char css[] = ".card { border: 1pt solid #CBD5E1; border-top-width: 3pt; border-top-style: solid; border-top-color: #EC4899; border-radius: 8pt; "
                              "padding: 10pt; margin: 30pt; }\n"
                              ".top { border-top: 4pt solid #0F172A; border-radius: 8pt; padding: 10pt; margin: 30pt; }\n"
                              ".all { color: #00AA00; --c: #123456; border: 1pt solid #111111; border-top-width: thin; border-right-width: medium; "
                              "border-bottom-width: thick; border-left-width: 6pt; border-top-style: dashed; border-right-style: solid; border-bottom-style: none; "
                              "border-left-style: dotted; border-top-color: currentColor; border-right-color: hsl(0, 100%, 50%); "
                              "border-bottom-color: rgba(0, 0, 255, 0.5); border-left-color: var(--c); margin: 30pt; padding: 6pt; }\n"
                              ".over { border: 2pt solid #111111; border-left: 5pt solid #22C55E; border-left-width: 1pt; margin: 30pt; padding: 6pt; }\n"
                              ".narrow { width: 24pt; height: 60pt; border-left: 8pt solid #FF0000; border-right: 8pt solid #0000FF; "
                              "border-top: 1pt solid #00FF00; border-radius: 4pt; margin: 30pt; box-sizing: border-box; }\n";
    static const char body[] = "::: div .card\nPink top.\n:::\n\n::: div .top\nTop alone.\n:::\n\n::: div .all\nAll twelve.\n:::\n\n::: div .over\nOverride.\n:::\n\n"
                               "::: div .narrow\n:::\n";
    char err[256];
    apress_doc *d = r6_book(css, body, err, sizeof err);
    int one = 1, k, all = 0, over = 0, w = 0, h = 0, pink = 0, gray = 0;
    uint32_t pk = 0xEC4899FFu, gr = 0xCBD5E1FFu, nv = 0x0F172AFFu;
    r6_hit c[4], p[4];
    uint8_t *pdf, *px = NULL;
    size_t n;
    apress_buf ops;
    CHECK(d && apress_warning_count(d) == 0, "F-R7-3: the twelve border-{top,right,bottom,left}-{width,style,color}: 0 messages (%s)",
          d && apress_warning_count(d) ? apress_warning_get(d, 0) : err);
    if (!d) return;
    for (k = 0; k < d->nframes; k++) {
        const css_style *s = d->frames[k].cs;
        if (!s) continue;
        if (s->bw[3] == 6)
            all = s->bw[0] == 0.75f && s->bw[1] == 2.25f && s->bw[2] == 3.75f && s->bs[0] == 2 && s->bs[1] == 1 && s->bs[2] == 0 && s->bs[3] == 3 &&
                  s->bc[0] == 0x00AA00FFu && s->bc[1] == 0xFF0000FFu && s->bc[2] == 0x0000FF80u && s->bc[3] == 0x123456FFu;
        if (s->bc[3] == 0x22C55EFFu) over = s->bw[3] == 1 && s->bw[0] == 2 && s->bs[3] == 1;
    }
    CHECK(all && over, "F-R7-3: thin / medium / thick / 6pt, dashed / solid / none / dotted, currentColor / hsl() / rgba() / var(): each side its own, over border: (%d %d)",
          all, over);
    k = r6_find(d, r7_clip, &one, c, 4);
    CHECK(k == 3 && (c[0].it->flags & IF_EVENODD), "F-R7-3: sides of other colours: the ring an even-odd path clip (%d)", k);
    pink = r6_find(d, r6_rgb, &pk, p, 4), gray = r6_find(d, r6_rgb, &gr, p, 4);
    CHECK(pink == 1 && gray >= 3 && p[0].order > c[0].order, "F-R7-3: the pink top and the gray sides as miter polygons inside it (%d %d)", pink, gray);
    CHECK(r6_find(d, r6_rgb, &nv, p, 4) == 1 && (p[0].it->flags & IF_EVENODD) && p[0].it->kind == IT_PATH,
          "F-R7-3: a top border alone: one ring of its colour round both top corners, no clip");
    if ((pdf = r7_pdf(d, &n, &ops)) != NULL) {
        CHECK(op_count(&ops, "W* n") >= 2 && op_count(&ops, "q") == op_count(&ops, "Q"), "F-R7-3: the PDF: W* n (%d), q and Q in pairs", op_count(&ops, "W* n"));
        apress_buf_free(&ops);
        free(pdf);
    }
    if (k && !apress_render_rgba(d, 0, 4, &px, &w, &h)) { /* the top left corner: the pink band follows the arc; the left side gray below its miter */
        float x0 = (c[0].x + c[0].it->x) * 4, y0 = (c[0].y + c[0].it->y) * 4;
        long a = r6_px(px, w, h, x0 + 2 * 4, y0 + 3.8f * 4), b = r6_px(px, w, h, x0 + 0.5f * 4, y0 + 12 * 4);
        CHECK(a >= 0 && (a >> 16) > 200 && ((a >> 8) & 255) < 120, "F-R7-3 pixels: on the top left arc the pink top (%06lX), no gray nub", a);
        CHECK(b >= 0 && (b >> 16) > 170 && ((b >> 8) & 255) > 170 && (b & 255) > 170, "F-R7-3 pixels: down the left side its gray (%06lX)", b);
        if (k == 3) { /* 24 pt wide, sides of 8 pt: each miter stops where the box is shared out between its sides */
            float nx = (c[2].x + c[2].it->x) * 4, ny = (c[2].y + c[2].it->y) * 4;
            long l = r6_px(px, w, h, nx + 4 * 4, ny + 30 * 4), r = r6_px(px, w, h, nx + 20 * 4, ny + 30 * 4);
            CHECK(l == 0xFF0000 && r == 0x0000FF, "F-R7-3 pixels: a narrow box: its left side red, its right side blue (%06lX %06lX)", l, r);
        }
        apress_free(px);
    }
    apress_close(d);
    printf("r7 borders: border-{top,right,bottom,left}-{width,style,color} (thin / medium / thick, currentColor, hsl(), var()) over border:; sides of other colours mitered round the corners inside an even-odd clip (W* n), no gray nub in pixels\n");
}

/* ---------------------------------------------------------------- F-R7-4: overflow: hidden clips round corners */

static void test_r7_overflow(void) {
    static const char css[] = ".pass { border: 1pt solid #0F172A; border-radius: 10pt; overflow: hidden; display: grid; grid-template-columns: 2fr 1fr; margin: 30pt; }\n"
                              ".main { background: #E0F2FE; padding: 10pt 12pt; }\n.stub { background: #0EA5E9; padding: 10pt 12pt; }\n"
                              ".stub-top { background: #0369A1; margin: -10pt -12pt 8pt -12pt; padding: 6pt 12pt; }\n"
                              ".box { padding: 12pt; border-radius: 14pt; overflow: hidden; background: #FEF3C7; margin: 30pt; }\n"
                              ".banner { background: #B45309; margin: -12pt -12pt 8pt -12pt; padding: 8pt 12pt; }\n"
                              ".flex { display: flex; overflow: hidden; border-radius: 10pt; border: 1pt solid #000000; margin: 30pt; }\n"
                              ".cell { background: #22C55E; padding: 8pt; flex: 1; }\n"
                              ".g2 { display: grid; grid-template-columns: 1fr 1fr; margin: 30pt; }\n"
                              ".ocell { overflow: hidden; border-radius: 12pt; background: #FEF9C3; padding: 6pt; }\n"
                              ".bb { background: #7C3AED; margin: -6pt -6pt 4pt -6pt; padding: 4pt; }\n"
                              ".bare { overflow: hidden; border-radius: 12pt; padding: 8pt; margin: 30pt; }\n"
                              ".bc { background: #DB2777; margin: -8pt -8pt 4pt -8pt; padding: 4pt; }\n"
                              ".c2 { column-count: 2; margin: 30pt; }\n.oc { overflow: hidden; border-radius: 10pt; background: #ECFCCB; padding: 6pt; }\n"
                              ".ob { background: #0891B2; margin: -6pt -6pt 4pt -6pt; padding: 4pt; }\n";
    static const char body[] = "::: div .pass\n::: div .main\nSHA to TYO\n:::\n::: div .stub\n::: div .stub-top\nSTUB\n:::\nSeat 4A\n:::\n:::\n\n"
                               "::: div .box\n::: div .banner\nBanner\n:::\nBody of the box.\n:::\n\n"
                               "::: div .flex\n::: div .cell\nLeft\n:::\n::: div .cell\nRight\n:::\n:::\n\n"
                               "::: div .g2\n::: div .ocell\n::: div .bb\nIn a cell\n:::\nText.\n:::\n::: div\nOther cell.\n:::\n:::\n\n"
                               "::: div .bare\n::: div .bc\nNo ground\n:::\nText.\n:::\n\n"
                               "::: div .c2\n::: div .oc\n::: div .ob\nIn a column\n:::\nText.\n:::\n:::\n";
    char err[256], *md;
    apress_doc *d = r6_book(css, body, err, sizeof err);
    int zero = 0, k, w = 0, h = 0, q;
    uint32_t sand = 0xFEF3C7FFu, green = 0x22C55EFFu;
    r6_hit c[8], g[4];
    uint8_t *pdf, *px = NULL;
    size_t n;
    apress_buf ops;
    CHECK(d && apress_warning_count(d) == 0, "F-R7-4: the book (%s)", d && apress_warning_count(d) ? apress_warning_get(d, 0) : err);
    if (!d) return;
    CHECK(d->npages == 1 && d->pages[0].nclips == 4, "F-R7-4: the grid, the padded box, the flex row and the box of no ground clip what they hold (%d)",
          d->pages[0].nclips);
    for (k = 0, q = 0; k < d->pages[0].nclips; k++) q += d->pages[0].clips[k].u.deco && d->pages[0].clips[k].u.deco->r[0] > 8.99f;
    CHECK(q == 4, "F-R7-4: each clip its padding box's inner corners (10 - 1, 14, 10 - 1, 12 pt) (%d)", q);
    k = r6_find(d, r7_clip, &zero, c, 8);
    if ((pdf = r7_pdf(d, &n, &ops)) != NULL) {
        CHECK(op_count(&ops, "W n") >= 3 && op_count(&ops, "q") == op_count(&ops, "Q"), "F-R7-4: the PDF: W n round the cells and banners (%d), q and Q in pairs (%d %d)",
              op_count(&ops, "W n"), op_count(&ops, "q"), op_count(&ops, "Q"));
        apress_buf_free(&ops);
        free(pdf);
    }
    if (!apress_render_rgba(d, 0, 4, &px, &w, &h)) {
        long page = r6_px(px, w, h, 8, 8), a, b, e;
        float x0, y0, x1;
        const apress_item *cl = &d->pages[0].clips[0];
        x0 = cl->x * 4 - 4, y0 = cl->y * 4 - 4, x1 = (cl->x + cl->w) * 4 + 4; /* the pass's border box */
        a = r6_px(px, w, h, x1 - 1.5f * 4, y0 + 1.5f * 4), b = r6_px(px, w, h, x1 - 16 * 4, y0 + 3 * 4);
        CHECK(a == page && b >= 0 && (b & 255) > 120 && ((b >> 16) & 255) < 40,
              "F-R7-4 pixels: the stub's banner (pulled up by margin: -10pt) up to the pass's top (%06lX), none of it out of the round corner (%06lX)", b, a);
        (void)x0;
        k = r6_find(d, r6_rgb, &sand, g, 4);
        if (k) {
            float bx = (g[0].x + g[0].it->x) * 4, by = (g[0].y + g[0].it->y) * 4;
            a = r6_px(px, w, h, bx + 1.5f * 4, by + 1.5f * 4), e = r6_px(px, w, h, bx + 20 * 4, by + 2 * 4);
            CHECK(a == page && e >= 0 && ((e >> 16) & 255) > 150 && ((e >> 8) & 255) < 110,
                  "F-R7-4 pixels: a padded box's banner full bleed to its top (%06lX), cut by its 14 pt corner (%06lX)", e, a);
        }
        { /* a banner at the corner of a clipping box: in a grid's cell, of no ground, in a column */
            static const uint32_t B[3] = {0x7C3AEDFFu, 0xDB2777FFu, 0x0891B2FFu};
            static const char *const W[3] = {"a grid's cell", "a box of no ground", "a column's card"};
            int z;
            for (z = 0; z < 3; z++)
                if (r6_find(d, r6_rgb, &B[z], g, 4) == 1) {
                    float bx = (g[0].x + g[0].it->x) * 4, by = (g[0].y + g[0].it->y) * 4;
                    long cn = r6_px(px, w, h, bx + 1.2f * 4, by + 1.2f * 4), in = r6_px(px, w, h, bx + 30 * 4, by + 3 * 4);
                    CHECK(cn == page && in == (long)(B[z] >> 8), "F-R7-4 pixels: overflow: hidden in %s: its banner cut by the 12 / 10 pt corner (%06lX, %06lX)", W[z], cn,
                          in);
                } else
                    CHECK(0, "F-R7-4: the banner in %s", W[z]);
        }
        k = r6_find(d, r6_rgb, &green, g, 4);
        if (k) {
            float bx = (g[0].x + g[0].it->x) * 4, by = (g[0].y + g[0].it->y) * 4;
            CHECK(r6_px(px, w, h, bx + 1.2f * 4, by + 1.2f * 4) != 0x22C55E, "F-R7-4 pixels: a flex item's ground inside the flex box's round corner");
        }
        apress_free(px);
    }
    apress_close(d);
    /* across pages: the clip on each, q and Q in pairs */
    if ((md = (char *)malloc(16384)) != NULL) {
        int m = snprintf(md, 16384, "---\nheader: none\nfooter: none\n---\n::: style\n.long { overflow: hidden; border-radius: 12pt; border: 1pt solid #333333; "
                                    "background: #F8FAFC; padding: 6pt; }\n:::\n\n::: div .long\n");
        for (k = 0; k < 70 && m < 15000; k++) m += snprintf(md + m, (size_t)(16384 - m), "Paragraph %d of a box that runs over pages, clipped on each.\n\n", k);
        snprintf(md + m, (size_t)(16384 - m), ":::\n");
        d = open_str(md, err, sizeof err);
        CHECK(d && d->npages >= 2 && d->pages[0].nclips == 1 && d->pages[1].nclips == 1 && d->pages[0].clips[0].u.deco->r[2] == 0 &&
                  d->pages[1].clips[0].u.deco->r[0] == 0,
              "F-R7-4: a box over %d pages: its clip on each (square where the page cuts it)", d ? d->npages : 0);
        if (d && (pdf = r7_pdf(d, &n, &ops)) != NULL) {
            CHECK(op_count(&ops, "q") == op_count(&ops, "Q"), "F-R7-4: q and Q in pairs on every page (%d %d)", op_count(&ops, "q"), op_count(&ops, "Q"));
            apress_buf_free(&ops);
            free(pdf);
        }
        apress_close(d);
        free(md);
    }
    printf("r7 overflow: hidden: the padding box round its corners clips a grid's cells, a flex row's items, a padded box's banner pulled up by a negative margin, a box over pages (square where cut); q and Q in pairs; no pixel out of a corner\n");
}

/* ---------------------------------------------------------------- F-R7-5: the page's own header and footer */

static int r7_over_marks(const apress_doc *d, int pg) { /* the text and lines drawn over a page (header, footer) */
    int k, n = 0;
    for (k = 0; k < d->pages[pg].nover; k++) n += d->pages[pg].over[k].kind == IT_TEXT || d->pages[pg].over[k].kind == IT_LINE;
    return n;
}

static const apress_item *r7_over_text(const apress_doc *d, int pg, const char *s) {
    int k;
    for (k = 0; k < d->pages[pg].nover; k++) {
        const apress_item *it = &d->pages[pg].over[k];
        if (it->kind == IT_TEXT && it->u.text.len == (int)strlen(s) && !memcmp(it->u.text.s, s, strlen(s))) return it;
    }
    return NULL;
}

static void test_r7_page(void) {
    char err[256];
    apress_doc *d;
    const apress_item *a, *b;
    d = open_str("---\ntitle: Dossier\n---\n::: style\n@page { size: A4; margin: 0; }\n.sheet { min-height: 297mm; box-sizing: border-box; padding: 20mm; "
                 "background: #0F172A; color: #E2E8F0; }\n:::\n\n::: div .sheet\n# Dossier\n\nFull bleed.\n:::\n",
                 err, sizeof err);
    CHECK(d && d->npages == 1 && r7_over_marks(d, 0) == 0 && apress_warning_count(d) == 0,
          "F-R7-5: @page { size: A4; margin: 0 } and a 297 mm sheet: one page, no header, footer or rule (%d pages, %d)", d ? d->npages : 0, d ? r7_over_marks(d, 0) : -1);
    apress_close(d);
    d = open_str("---\ntitle: Dossier\n---\n::: style\n@page { size: A4; margin: 0; }\n.sheet { min-height: 842pt; background: #0F172A; }\n:::\n\n::: div .sheet\nA\n:::\n",
                 err, sizeof err);
    CHECK(d && d->npages == 1, "F-R7-5: a sheet 0.11 pt taller than the page: no blank page after it (%d)", d ? d->npages : 0);
    apress_close(d);
    d = open_str("---\ntitle: Ticket\n---\n::: style\n@page { size: 210mm 99mm; margin: 6mm; }\n:::\n\nGate 12, seat 4A.\n", err, sizeof err);
    CHECK(d && d->npages == 1 && r7_over_marks(d, 0) == 0, "F-R7-5: a ticket's @page (6 mm margins): no header or footer (%d)", d ? r7_over_marks(d, 0) : -1);
    apress_close(d);
    d = open_str("---\ntitle: Ticket\nfooter: \"{page}\"\n---\n::: style\n@page { size: 210mm 99mm; margin: 6mm; }\n:::\n\nGate 12.\n", err, sizeof err);
    CHECK(d && r7_over_marks(d, 0) == 0, "F-R7-5: a footer asked for in a 6 mm margin (under 18 pt): left out, never off the page (%d)", d ? r7_over_marks(d, 0) : -1);
    apress_close(d);
    d = open_str("---\ntitle: Report\nfooter: \"{page} / {pages}\"\n---\n::: style\n@page { margin: 18mm; }\n:::\n\nText.\n", err, sizeof err);
    CHECK(d && r7_over_text(d, 0, "1 / 1") && !r7_over_text(d, 0, "Report"), "F-R7-5: @page and the frontmatter's footer: the footer it asks for, no header");
    apress_close(d);
    d = open_str("---\ntitle: Plain\n---\n::: style\np { color: #333333; }\n:::\n\nText.\n", err, sizeof err);
    CHECK(d && r7_over_text(d, 0, "Plain") && r7_over_text(d, 0, "1 / 1") && r7_over_marks(d, 0) == 3,
          "F-R7-5: style sheets without @page: the book's header, rule and footer as ever (%d)", d ? r7_over_marks(d, 0) : -1);
    apress_close(d);
    d = open_str("---\ntitle: Mirror\nheader: \"{title}|{page}\"\n---\n::: style\n@page :right { margin-left: 30mm; }\n@page :left { margin-left: 10mm; }\n:::\n\nOne.\n\n"
                 "\\pagebreak\n\nTwo.\n",
                 err, sizeof err);
    a = d && d->npages >= 2 ? r7_over_text(d, 0, "Mirror") : NULL, b = d && d->npages >= 2 ? r7_over_text(d, 1, "Mirror") : NULL;
    CHECK(a && b && a->x > 30 * AP_MM - 0.01f && a->x < 30 * AP_MM + 0.01f && b->x > 10 * AP_MM - 0.01f && b->x < 10 * AP_MM + 0.01f,
          "F-R7-5: the header at each page's own margin (:right 30 mm, :left 10 mm: %g %g)", a ? (double)a->x : 0, b ? (double)b->x : 0);
    apress_close(d);
    printf("r7 page: a sheet's @page (A4 margin 0 and a 297 mm sheet: one page; a ticket's 6 mm) without the book's header and footer; the frontmatter's footer kept; without @page as ever; the header at :right / :left margins\n");
}

/* ---------------------------------------------------------------- F-R7-6: cards in columns */

static void test_r7_columns(void) {
    static const char css[] = ".cols { column-count: 3; column-gap: 10pt; background: #0F172A; padding: 10pt; }\n"
                              ".c3 { background: #FFFFFF; border: 1pt solid #CBD5E1; color: #0F172A; padding: 6pt; margin-bottom: 8pt; }\n";
    static const char body[] = "::: div .cols\n::: div .c3\nCardone text.\n:::\n::: div .c3\nCardtwo text.\n:::\n::: div .c3\nCardthree text.\n:::\n:::\n";
    static const char *const names[3] = {"Cardone", "Cardtwo", "Cardthree"};
    char err[256];
    apress_doc *d = r6_book(css, body, err, sizeof err);
    uint32_t white = 0xFFFFFFFFu;
    r6_hit g[4], t[1];
    int k, j, under = 0, dark = 0, w = 0, h = 0;
    uint8_t *px = NULL;
    CHECK(d && apress_warning_count(d) == 0, "F-R7-6: the book (%s)", d && apress_warning_count(d) ? apress_warning_get(d, 0) : err);
    if (!d) return;
    k = r6_find(d, r6_rgb, &white, g, 4);
    for (j = 0; j < 3; j++) /* each card's ground drawn before (under) its text */
        if (r6_find(d, r6_text, names[j], t, 1) == 1) {
            int i;
            for (i = 0; i < k; i++) {
                float gx = g[i].x + g[i].it->x, gy = g[i].y + g[i].it->y, tx = t[0].x + t[0].it->x, ty = t[0].y + t[0].it->y;
                if (tx > gx && tx < gx + g[i].it->w && ty > gy && ty < gy + g[i].it->h) under += g[i].order < t[0].order;
            }
        }
    CHECK(k == 3 && under == 3, "F-R7-6: column-count: 3: every card's ground before its text in the drawing (%d grounds, %d under)", k, under);
    if (k == 3 && !apress_render_rgba(d, 0, 3, &px, &w, &h)) { /* dark text pixels inside each white card */
        for (j = 0; j < 3; j++) {
            int x, y, n = 0;
            for (y = (int)((g[j].y + g[j].it->y) * 3); y < (int)((g[j].y + g[j].it->y + g[j].it->h) * 3); y++)
                for (x = (int)((g[j].x + g[j].it->x) * 3); x < (int)((g[j].x + g[j].it->x + g[j].it->w) * 3); x++) n += r7_lum(px, w, h, (float)x, (float)y) < 200;
            dark += n > 20;
        }
        CHECK(dark == 3, "F-R7-6 pixels: the dark text shows in all three cards (%d)", dark);
        apress_free(px);
    }
    apress_close(d);
    printf("r7 columns: cards of their own grounds in three columns under their text (in the drawing and in pixels)\n");
}

/* ---------------------------------------------------------------- F-R7-7: anchors and links */

static const apress_block *r7_block(const apress_block *b, const char *id) {
    for (; b; b = b->next) {
        const apress_block *c;
        if (b->css_id && !strcmp(b->css_id, id)) return b;
        if ((c = r7_block(b->child, id)) != NULL) return c;
    }
    return NULL;
}

static void test_r7_links(void) {
    static const char css[] = "a.toc-link { display: flex; text-decoration: none; color: #0F172A; }\n.num { width: 50pt; }\n.title { flex: 1; }\n"
                              ".pill { background: #FDE68A; border-radius: 6pt; }\na { text-decoration: none; }\nsection { break-before: page; }\n"
                              ".row { display: flex; }\n.row > div { flex: 1; }\n";
    static const char body[] = "::: a .toc-link href=#ch1\n[Ch 1]{.num} [Title]{.title} [6]{.pg}\n:::\n\n"
                               "Inline [Jump](#ch1){.pill} and [out](https://acuens.github.io).\n\n"
                               "::: a href=https://acuens.github.io\nSite.\n:::\n\n"
                               "::: div .row\n::: div\nCellintro line.\n\n### Cell head {#cellhead}\n:::\n::: div\nRight cell.\n:::\n:::\n\n"
                               "::: section #front .front\nFront.\n:::\n\n::: section #ch1 .chapter\n# Chapter one {#c-one}\n\nBody.\n:::\n\n"
                               "::: section #appendix .app\nAppendix.\n:::\n";
    char err[256];
    apress_doc *d = r6_book(css, body, err, sizeof err);
    const apress_block *f, *c, *a;
    const apress_anchor *af, *ac, *aa;
    r6_hit h[4];
    uint8_t *pdf;
    size_t n;
    apress_buf ops;
    uint32_t pill = 0xFDE68AFFu;
    int line = IT_LINE, k;
    CHECK(d && apress_warning_count(d) == 0, "F-R7-7: the book: 0 messages (%s)", d && apress_warning_count(d) ? apress_warning_get(d, 0) : err);
    if (!d) return;
    f = r7_block(d->src.blocks, "front"), c = r7_block(d->src.blocks, "ch1"), a = r7_block(d->src.blocks, "appendix");
    CHECK(f && c && a && !memchr(f->text ? f->text : "", '#', (size_t)f->len) && !memchr(a->text ? a->text : "", '#', (size_t)a->len),
          "F-R7-7: ::: section #front, #ch1, #appendix (a - f first): ids, not titles");
    af = apress_anchor_find(d, "front"), ac = apress_anchor_find(d, "ch1"), aa = apress_anchor_find(d, "appendix");
    CHECK(af && ac && aa && af->page < ac->page && ac->page < aa->page && apress_anchor_find(d, "c-one") && apress_anchor_find(d, "cellhead"),
          "F-R7-7: their anchors on their pages (%d %d %d), a heading's {#c-one}, a heading in a flex item {#cellhead}", af ? af->page : -1, ac ? ac->page : -1,
          aa ? aa->page : -1);
    {
        float ix, iy;
        const apress_anchor *ah = apress_anchor_find(d, "cellhead");
        CHECK(text_at(d, "Cellintro", &ix, &iy) && ah && ah->y > iy, "F-R7-7: a heading's anchor in a flex item at its place (%g) below the item's first line (%g)",
              ah ? (double)ah->y : 0, (double)iy);
    }
    k = r6_find(d, r7_link, "#ch1", h, 4);
    CHECK(k == 2 && h[0].where == 0 && h[0].it->w > 300, "F-R7-7: ::: a .toc-link href=#ch1: the whole row a link (%d, %g pt wide), and the inline one", k,
          k ? (double)h[0].it->w : 0);
    CHECK(r6_find(d, r6_rgb, &pill, h, 4) == 1 && r6_find(d, r6_kind, &line, h, 4) == 0,
          "F-R7-7: [Jump](#ch1){.pill}: the a element of class pill on its ground; a { text-decoration: none }: no underline");
    if ((pdf = r7_pdf(d, &n, &ops)) != NULL) {
        CHECK(r6_count(pdf, n, "/Subtype /Link") == 4 && r6_count(pdf, n, "/Border [0 0 0] /Dest [") == 2 && r6_count(pdf, n, "/URI (https://acuens.github.io)") == 2,
              "F-R7-7: the PDF: two /Link of /Dest (to #ch1's page) and two of /URI (%d %d %d)", r6_count(pdf, n, "/Subtype /Link"),
              r6_count(pdf, n, "/Border [0 0 0] /Dest ["), r6_count(pdf, n, "/URI (https://acuens.github.io)"));
        apress_buf_free(&ops);
        free(pdf);
    }
    apress_close(d);
    { /* without style sheets: ::: div's blocks drawn, its link and #id; a colour stays a colour */
        float x, y;
        const apress_item *t;
        d = open_str("---\nheader: none\nfooter: none\n---\n::: div href=#cafe\nInside the div.\n:::\n\n[Hex]{#abc} text.\n\n::: card #cafe\nThe card.\n:::\n\n"
                     "::: div href=#nowhere\nA link to nothing.\n:::\n\n::: card #bad\nHex, not an id.\n:::\n", err, sizeof err);
        t = d ? text_at(d, "Hex", &x, &y) : NULL;
        CHECK(d && text_at(d, "Inside", &x, &y) && r6_find(d, r7_link, "#cafe", h, 4) == 1 && apress_anchor_find(d, "cafe") && !apress_anchor_find(d, "bad") &&
                  t && t->fill == 0xAABBCCFFu &&
                  apress_warning_count(d) == 1 && r7_warned(d, "the link #nowhere goes to no heading or anchor") == 1,
              "F-R7-7: without style sheets ::: div holds its text and its link; ::: card #cafe an anchor (#bad: hex digits, a colour, no id); [Hex]{#abc} a "
              "colour; a block's link to nowhere said");
        apress_close(d);
    }
    printf("r7 links: #front, #ch1, #appendix (a - f first) as ids and anchors, in flex items too; ::: a .toc-link href=#ch1 a whole row of /Link, [Jump](#ch1){.pill} an a of a class, href=https:// a /URI; without style sheets ::: div drawn\n");
}

/* ---------------------------------------------------------------- the rest: radii in per cent, negative margins */

static void test_r7_more(void) {
    static const char css[] = ".dot { width: 40pt; height: 20pt; border-radius: 50%; background: #FF0000; margin: 20pt; }\n"
                              ".wrap { padding: 10pt; background: #EEEEEE; margin: 20pt; }\n.up { margin-top: -10pt; background: #0000FF; height: 10pt; }\n";
    char err[256];
    apress_doc *d = r6_book(css, "::: div .dot\n:::\n\n::: div .wrap\n::: div .up\n:::\n:::\n", err, sizeof err);
    uint32_t red = 0xFF0000FFu, blue = 0x0000FFFFu, grey = 0xEEEEEEFFu;
    r6_hit a[2], b[2], g[2];
    CHECK(d && r6_find(d, r6_rgb, &red, a, 2) == 1 && a[0].it->a > 9.99f && a[0].it->a < 10.01f && !a[0].it->u.deco,
          "R7: border-radius: 50%% on 40 x 20 pt: corners of 10 pt (a pill) (%g)", d && r6_find(d, r6_rgb, &red, a, 2) ? (double)a[0].it->a : -1);
    CHECK(d && r6_find(d, r6_rgb, &blue, b, 2) == 1 && r6_find(d, r6_rgb, &grey, g, 2) == 1 &&
              b[0].y + b[0].it->y > g[0].y + g[0].it->y - 0.01f && b[0].y + b[0].it->y < g[0].y + g[0].it->y + 0.01f,
          "R7: margin-top: -10pt: the child pulled up over its parent's 10 pt padding to its top");
    apress_close(d);
    /* a length out of range in a border's words (the ASan long run of R7 found the colour then read past the value's end) */
    d = r6_book(".z { border: 1pt solid 1e9pt; }\n.y { border-top: 9e99px dashed -; border-left: 2pt solid -.; border-right: 1pt solid 5%.; "
                "border-bottom: 2pt dashed 9pt.; }\n",
                "::: div .z\nZ\n:::\n\n::: div .y\nY\n:::\n", err, sizeof err);
    CHECK(d && d->nframes >= 2 && d->frames[0].cs && d->frames[0].cs->bc[0] == d->frames[0].cs->color,
          "R7: border: 1pt solid 1e9pt: a number out of range neither a width nor a colour, nothing read past it");
    apress_close(d);
    printf("r7 more: border-radius in per cent (a pill); negative margins (pulled up into the padding)\n");
}
