/*
 * test_r5.h - R5's tests, included by test_press.c after its helpers: the engine's boundaries (F-01 - F-07),
 * colour emoji (COLR / CPAL, sbix, /ActualText), the print CSS layer and the SVG subset.
 */

/* ---------------------------------------------------------------- helpers */

static apress_doc *open_font(const char *md, const uint8_t *font, size_t size, char *err, size_t cap) {
    apress_options o;
    memset(&o, 0, sizeof o);
    o.font_data = font;
    o.font_size = size;
    o.mono_data = font;
    o.mono_size = size;
    o.no_system_fonts = 1;
    o.deterministic = 1;
    return apress_open_memory(md, strlen(md), &o, err, cap);
}

/* a message containing s */
static int warn_has(const apress_doc *d, const char *s) {
    int i;
    for (i = 0; d && i < apress_warning_count(d); i++)
        if (strstr(apress_warning_get(d, i), s)) return 1;
    return 0;
}

/* two messages alike */
static int warn_dups(const apress_doc *d) {
    int i, k, n = 0;
    for (i = 0; d && i < apress_warning_count(d); i++)
        for (k = 0; k < i; k++) n += !strcmp(apress_warning_get(d, i), apress_warning_get(d, k));
    return n;
}

/* the width of a text item as drawn */
static float text_w(apress_doc *d, const apress_item *it) {
    size_t i = 0;
    uint32_t cp;
    float w = 0;
    while (apress_utf8_next(it->u.text.s, (size_t)it->u.text.len, &i, &cp)) w += apress_advance(d, it->font, cp, it->a);
    return w;
}

/* every item of every box on the pages within [x0, x1] across and [y0, y1] down (baselines for text) */
static int pages_within(apress_doc *d, float x0, float x1, float y0, float y1, int *bad) {
    int p, q, k, n = 0;
    *bad = 0;
    for (p = 0; p < d->npages; p++)
        for (q = 0; q < d->pages[p].npl; q++) {
            const apress_place *pl = &d->pages[p].pl[q];
            for (k = 0; k < pl->box->nitems; k++) {
                const apress_item *it = &pl->box->items[k];
                float a = 0, b = 0, c = 0, e = 0;
                if (it->kind == IT_TEXT) a = it->x, b = it->x + text_w(d, it), c = e = it->y;
                else if (it->kind == IT_PATH) path_box(it, &a, &c, &b, &e);
                else continue;
                a += pl->x, b += pl->x, c += pl->y, e += pl->y;
                n++;
                if (a < x0 - 0.05f || b > x1 + 0.05f || c < y0 - 0.05f || e > y1 + 0.05f) {
                    if (getenv("R5DBG") && !*bad)
                        fprintf(stderr, "out: kind %d x %g-%g y %g-%g (limits %g-%g %g-%g)\n", it->kind, (double)a, (double)b, (double)c, (double)e,
                                (double)x0, (double)x1, (double)y0, (double)y1);
                    (*bad)++;
                }
            }
        }
    return n;
}

/* a text item containing s (a word of a line set as one run) */
static int text_in(const apress_item *it, const void *arg) {
    const char *s = (const char *)arg;
    size_t k = strlen(s);
    int i;
    if (it->kind != IT_TEXT) return 0;
    for (i = 0; i + (int)k <= it->u.text.len; i++)
        if (!memcmp(it->u.text.s + i, s, k) && (i + (int)k == it->u.text.len || it->u.text.s[i + k] == ' ')) return 1;
    return 0;
}

/* the pages a text item equal to s is placed on */
static int pages_with(const apress_doc *d, const char *s) {
    int p, q, k, n = 0;
    for (p = 0; p < d->npages; p++) {
        int on = 0;
        for (q = 0; q < d->pages[p].npl && !on; q++)
            for (k = 0; k < d->pages[p].pl[q].box->nitems; k++)
                if (is_text(&d->pages[p].pl[q].box->items[k], s)) on = 1;
        n += on;
    }
    return n;
}

static void put_utf8(char *out, int cap, int *n, uint32_t cp) {
    char t[4];
    int k = apress_utf8_put(cp, t), j;
    for (j = 0; j < k && *n < cap - 1; j++) out[(*n)++] = t[j];
}

static int hexv(int c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; }

/* UTF-16BE hex (after <, up to >) as UTF-8 into out */
static const char *utf16_hex(const char *s, char *out, int cap, int *n) {
    uint32_t hi = 0;
    while (*s && *s != '>') {
        uint32_t u = 0;
        int k;
        for (k = 0; k < 4 && hexv(s[k]) >= 0; k++) u = u * 16 + (uint32_t)hexv(s[k]);
        if (k < 4) break;
        s += 4;
        if (u >= 0xD800 && u < 0xDC00) hi = u;
        else if (u >= 0xDC00 && u < 0xE000) put_utf8(out, cap, n, 0x10000 + ((hi - 0xD800) << 10) + (u - 0xDC00));
        else if (u != 0xFEFF) put_utf8(out, cap, n, u);
    }
    return s;
}

/* the text of a PDF as a reader copies it: the glyphs of TJ through the ToUnicode map (one font), a marked
 * span's /ActualText in place of its glyphs; text objects joined without a separator */
static int pdf_unicode(const uint8_t *pdf, size_t len, char *out, int cap) {
    apress_buf ops;
    uint32_t *map = (uint32_t *)calloc(65536, sizeof(uint32_t));
    const char *s, *e;
    int n = 0, actual = 0;
    if (!map) return 0;
    pdf_ops(pdf, len, &ops);
    apress_buf_byte(&ops, 0);
    for (s = (const char *)ops.p; (s = strstr(s, "beginbfchar\n")) != NULL;) {
        e = strstr(s, "endbfchar");
        for (s += 12; e && s < e && *s == '<';) {
            unsigned cid = (unsigned)strtoul(s + 1, NULL, 16);
            char u[8];
            int un = 0;
            s = strchr(s, '>') + 3;
            s = utf16_hex(s, u, (int)sizeof u, &un);
            if (un) {
                size_t i = 0;
                uint32_t cp = 0;
                apress_utf8_next(u, (size_t)un, &i, &cp);
                map[cid & 0xFFFF] = cp;
            }
            while (*s && *s != '\n') s++;
            if (*s) s++;
        }
    }
    for (s = (const char *)ops.p; *s; s++) {
        if (!strncmp(s, "/ActualText <", 13)) {
            s = utf16_hex(s + 13, out, cap, &n);
            actual = 1;
        } else if (!strncmp(s, "\nEMC", 4))
            actual = 0;
        else if (*s == '[' && !actual) {
            for (s++; *s && *s != ']'; s++)
                if (*s == '<')
                    for (s++; hexv(s[0]) >= 0 && hexv(s[1]) >= 0 && hexv(s[2]) >= 0 && hexv(s[3]) >= 0; s += 4) {
                        unsigned cid = (unsigned)(hexv(s[0]) << 12 | hexv(s[1]) << 8 | hexv(s[2]) << 4 | hexv(s[3]));
                        if (map[cid]) put_utf8(out, cap, &n, map[cid]);
                    }
            if (!*s) break;
        }
    }
    out[n] = 0;
    apress_buf_free(&ops);
    free(map);
    return n;
}

/* a book's PDF (NULL: none) */
static uint8_t *book_pdf(apress_doc *d, size_t *n) {
    uint8_t *p = NULL;
    *n = 0;
    if (!d || apress_build_pdf(d, &p, n)) return NULL;
    return p;
}

/* a sink that keeps the colours it fills with (the first 64 and the last) and counts its pictures */
typedef struct csink {
    uint32_t fills[64], last;
    int nfills, images, strokes;
} csink;
static void cs_fill(void *u, const apress_pt *p, int n, uint32_t c) {
    csink *k = (csink *)u;
    (void)p, (void)n;
    if (k->nfills < 64) k->fills[k->nfills] = c;
    k->last = c;
    k->nfills++;
}
static void cs_stroke(void *u, const apress_pt *p, int n, float w, uint32_t c, int closed) {
    (void)p, (void)n, (void)w, (void)c, (void)closed;
    ((csink *)u)->strokes++;
}
static void cs_rect(void *u, float x, float y, float w, float h, float r, uint32_t f, uint32_t s, float sw) {
    (void)u, (void)x, (void)y, (void)w, (void)h, (void)r, (void)f, (void)s, (void)sw;
}
static void cs_image(void *u, const uint8_t *px, int iw, int ih, int st, float x, float y, float w, float h, float r) {
    (void)px, (void)iw, (void)ih, (void)st, (void)x, (void)y, (void)w, (void)h, (void)r;
    ((csink *)u)->images++;
}
static void cs_clip(void *u, float x, float y, float w, float h) { (void)u, (void)x, (void)y, (void)w, (void)h; }
static int cs_has(const csink *k, uint32_t c) {
    int i;
    for (i = 0; i < k->nfills && i < 64; i++)
        if (k->fills[i] == c) return 1;
    return 0;
}
static void cs_run(apress_doc *d, csink *k) {
    apress_sink s;
    memset(k, 0, sizeof *k);
    memset(&s, 0, sizeof s);
    s.user = k, s.fill = cs_fill, s.stroke = cs_stroke, s.rect = cs_rect, s.image = cs_image, s.clip = cs_clip;
    apress_render_sink(d, 0, 1, &s);
}

/* a font of the test into a file (for --emoji-font and the like); its path in path */
static int font_file(int flags, char *path, size_t cap) {
    size_t n;
    uint8_t *f = tf_build_ex(&n, flags);
    FILE *fp;
    snprintf(path, cap, "test-press-r5-%d-%u.ttf", flags, (unsigned)rnd());
    fp = fopen(path, "wb");
    if (fp) fwrite(f, 1, n, fp), fclose(fp);
    free(f);
    return fp ? 0 : -1;
}

/* ---------------------------------------------------------------- colour emoji */

static void test_r5_emoji(void) {
    char colr[96], sbix[96], err[200], got[256];
    apress_options o;
    apress_doc *d;
    size_t pn;
    uint8_t *pdf;
    if (font_file(TF_COLR, colr, sizeof colr) || font_file(TF_SBIX, sbix, sizeof sbix)) {
        CHECK(0, "R5 emoji: the test fonts cannot be written");
        return;
    }
    memset(&o, 0, sizeof o);
    o.font_data = o.mono_data = g_font;
    o.font_size = o.mono_size = g_font_size;
    o.no_system_fonts = 1;
    o.deterministic = 1;
    o.emoji_path = colr;
    {
        static const char md[] = "---\nheader: none\nfooter: none\n---\n**Go** \xF0\x9F\xA7\xAD\xEF\xB8\x8F north \xE2\xAD\x90 star\n";
        d = apress_open_memory(md, strlen(md), &o, err, sizeof err);
        CHECK(d && apress_warning_count(d) == 0, "R5 emoji: the compass and the star drawn, no message (%d: %s)", d ? apress_warning_count(d) : -1,
              d && apress_warning_count(d) ? apress_warning_get(d, 0) : "");
        CHECK(d && d->emoji_state == 1 && d->fonts[AP_EMOJI].ttf && apress_ttf_has_color(d->fonts[AP_EMOJI].ttf) == 1, "R5 emoji: the COLR font in the emoji slot");
        if (d) {
            int k, i, in_emoji = 0;
            for (i = 0; i < d->nboxes; i++)
                for (k = 0; k < d->boxes[i]->nitems; k++)
                    if (d->boxes[i]->items[k].kind == IT_TEXT && d->boxes[i]->items[k].font == AP_EMOJI) in_emoji++;
            CHECK(in_emoji == 2, "R5 emoji: two runs in the emoji font, ahead of the body font (%d)", in_emoji);
        }
        pdf = book_pdf(d, &pn);
        got[0] = 0;
        if (pdf) {
            apress_buf ops;
            pdf_unicode(pdf, pn, got, (int)sizeof got);
            pdf_ops(pdf, pn, &ops);
            CHECK(strstr(got, "\xF0\x9F\xA7\xAD\xEF\xB8\x8F north") && strstr(got, "\xE2\xAD\x90 star") && strstr(got, "Go"),
                  "R5 emoji: copied back through /ActualText: '%s'", got);
            CHECK(op_count(&ops, "0.898 0.224 0.208 rg") >= 1 && op_count(&ops, "0.118 0.533 0.898 rg") >= 1, "R5 emoji: the palette's colours as rg");
            CHECK(op_count(&ops, "2 Tr") == 1, "R5 emoji: the stroke of bold on **Go** only (%d)", op_count(&ops, "2 Tr"));
            apress_buf_free(&ops);
        }
        free(pdf);
        if (d) {
            csink k;
            cs_run(d, &k);
            CHECK(cs_has(&k, 0xE53935FFu) && cs_has(&k, 0x1E88E5FFu) && cs_has(&k, 0xFDD83580u) && cs_has(&k, d->th->ink),
                  "R5 emoji: the pixels' layers in the palette's red, blue and half yellow, one in the text's ink");
        }
        apress_close(d);
    }
    { /* U+FE0E: the text's presentation, never the colour font */
        static const char md[] = "a \xE2\xAD\x90\xEF\xB8\x8E b\n";
        d = apress_open_memory(md, strlen(md), &o, err, sizeof err);
        CHECK(d && warn_has(d, "no font has U+2B50"), "R5 emoji: U+FE0E after the star: text presentation (not the colour font)");
        apress_close(d);
    }
    { /* a font of pictures alone (sbix): the picture drawn, copied back */
        static const char md[] = "---\nheader: none\nfooter: none\n---\nsmile \xF0\x9F\x98\x80 here\n";
        o.emoji_path = sbix;
        d = apress_open_memory(md, strlen(md), &o, err, sizeof err);
        CHECK(d && apress_warning_count(d) == 0 && d->fonts[AP_EMOJI].ttf && apress_ttf_has_color(d->fonts[AP_EMOJI].ttf) == 2,
              "R5 emoji: an sbix font without outlines opens and draws U+1F600");
        pdf = book_pdf(d, &pn);
        got[0] = 0;
        if (pdf) pdf_unicode(pdf, pn, got, (int)sizeof got);
        CHECK(pdf && has(pdf, pn, "/Subtype /Image") && strstr(got, "smile \xF0\x9F\x98\x80 here"), "R5 emoji: the PNG as an image, '%s'", got);
        free(pdf);
        if (d) {
            csink k;
            cs_run(d, &k);
            CHECK(k.images == 1, "R5 emoji: the picture in pixels (%d)", k.images);
        }
        apress_close(d);
    }
    { /* a font of pictures in CBLC / CBDT (Noto Color Emoji's tables): index formats 1 and 3, image formats 17 and 18 */
        static const char md[] = "---\nheader: none\nfooter: none\n---\ncompass \xF0\x9F\xA7\xAD smile \xF0\x9F\x98\x80 here\n";
        char cbdt[96];
        int made = !font_file(TF_CBDT, cbdt, sizeof cbdt);
        o.emoji_path = cbdt;
        d = made ? apress_open_memory(md, strlen(md), &o, err, sizeof err) : NULL;
        CHECK(d && apress_warning_count(d) == 0 && d->fonts[AP_EMOJI].ttf && apress_ttf_has_color(d->fonts[AP_EMOJI].ttf) == 2,
              "R5 emoji: a CBLC / CBDT font without outlines opens and draws U+1F9ED and U+1F600 (%d)", d ? apress_warning_count(d) : -1);
        if (d && d->fonts[AP_EMOJI].ttf) { /* a glyph of each subtable: its 20 x 20 picture, 16 px above the baseline, at 20 ppem */
            const apress_ttf *t = d->fonts[AP_EMOJI].ttf;
            int k, good = 0;
            for (k = 0; k < 2; k++) {
                uint8_t *px = NULL;
                int w = 0, h = 0;
                float bx = -1, by = -1, pp = -1;
                if (!apress_ttf_color_bitmap(t, apress_ttf_glyph(t, k ? TF_SMILE : TF_EMOJI), 20, &px, &w, &h, &bx, &by, &pp))
                    good += w == 20 && h == 20 && bx == 0 && by == 16 && pp == 20 && px[(10 * 20 + 3) * 4 + 3] > 0;
                free(px);
            }
            CHECK(good == 2, "R5 emoji: CBDT image formats 17 and 18 (index formats 1 and 3): both pictures and their metrics (%d)", good);
        }
        pdf = book_pdf(d, &pn);
        got[0] = 0;
        if (pdf) pdf_unicode(pdf, pn, got, (int)sizeof got);
        CHECK(pdf && has(pdf, pn, "/Subtype /Image") && strstr(got, "compass \xF0\x9F\xA7\xAD smile \xF0\x9F\x98\x80 here"),
              "R5 emoji: the CBDT pictures as images, copied back: '%s'", got);
        free(pdf);
        if (d) {
            csink k;
            cs_run(d, &k);
            CHECK(k.images == 2, "R5 emoji: the CBDT pictures in pixels (%d)", k.images);
        }
        apress_close(d);
        if (made) remove(cbdt);
    }
    { /* a missing or broken emoji font: said, the text still laid out */
        o.emoji_path = "no-such-emoji-font.ttf";
        d = apress_open_memory("x \xF0\x9F\xA7\xAD y\n", 9, &o, err, sizeof err);
        CHECK(d && warn_has(d, "cannot use the emoji font no-such-emoji-font.ttf"), "R5 emoji: a missing --emoji-font said");
        apress_close(d);
    }
    { /* the tables cut short or lying: no colour, never a crash */
        size_t n, cut;
        uint8_t *f = tf_build_ex(&n, TF_COLR | TF_SBIX | TF_CBDT);
        int bad = 0;
        for (cut = 12; cut < n; cut += 97) {
            apress_ttf *t = apress_ttf_open(f, cut, 0);
            apress_colr_layer l[8];
            uint8_t *px = NULL;
            int w, h;
            float bx, by, pp;
            if (t) {
                bad += apress_ttf_colr_layers(t, 126, l, 8) < 0;
                if (!apress_ttf_color_bitmap(t, 130, 20, &px, &w, &h, &bx, &by, &pp)) free(px);
                apress_ttf_close(t);
            }
        }
        { /* every byte of the colour tables flipped in turn */
            size_t i;
            for (i = 0; i + 4 < n; i += 3) {
                uint8_t keep = f[i];
                apress_ttf *t;
                f[i] ^= 0xA5;
                if ((t = apress_ttf_open(f, n, 0)) != NULL) {
                    apress_colr_layer l[64];
                    uint8_t *px = NULL;
                    int w, h, g;
                    float bx, by, pp;
                    for (g = 126; g < 131; g++) {
                        bad += apress_ttf_colr_layers(t, (unsigned)g, l, 64) > 64;
                        if (!apress_ttf_color_bitmap(t, (unsigned)g, 20, &px, &w, &h, &bx, &by, &pp)) free(px);
                    }
                    apress_ttf_close(t);
                }
                f[i] = keep;
            }
        }
        CHECK(!bad, "R5 emoji: COLR / CPAL / sbix / CBLC / CBDT cut short or damaged byte by byte: no crash, never more layers than room");
        free(f);
    }
    remove(colr);
    remove(sbix);
    printf("r5 emoji: COLR layers (palette and text colour) ahead of the body font, /ActualText copied back, no stroke on them, "
           "U+FE0E as text, sbix and CBLC / CBDT fonts of pictures alone, damaged tables survived\n");
}

/* ---------------------------------------------------------------- SVG */

/* a path item of v with a point at (x, y) */
static int path_has(const apress_ivec *v, float x, float y) {
    int i, k, np;
    for (i = 0; i < v->n; i++) {
        const apress_item *it = &v->p[i];
        if (it->kind != IT_PATH) continue;
        for (k = np = 0; k < it->u.path.nops; k++) np += it->u.path.ops[k] == 'C' ? 3 : it->u.path.ops[k] == 'Z' ? 0 : 1;
        for (k = 0; k < np; k++)
            if (apress_fabsf(it->u.path.pts[k * 2] - x) < 0.01f && apress_fabsf(it->u.path.pts[k * 2 + 1] - y) < 0.01f) return 1;
    }
    return 0;
}

/* the PDF of a book of one ::: svg (NULL: none) */
static uint8_t *svg_pdf(const char *svg, size_t *n, int *warnings) {
    char md[4096], err[200];
    apress_doc *d;
    uint8_t *p;
    snprintf(md, sizeof md, "---\nheader: none\nfooter: none\n---\n::: svg viewbox=100 100\n%s\n:::\n", svg);
    d = open_str(md, err, sizeof err);
    p = book_pdf(d, n);
    *warnings = d ? apress_warning_count(d) : -1;
    apress_close(d);
    return p;
}

static void test_r5_svg(void) {
    char err[200];
    apress_doc *d = open_str("x\n", err, sizeof err);
    apress_ivec v;
    float h;
    int w0;
    if (!d) return;
    memset(&v, 0, sizeof v);
    { /* <g transform> and what a group gives its children */
        static const char plain[] = "<rect x=\"0\" y=\"0\" width=\"10\" height=\"10\"/>";
        static const char group[] = "<g transform=\"translate(100,30)\" fill=\"#123456\"><rect x=\"0\" y=\"0\" width=\"10\" height=\"10\"/></g>";
        static const char nest[] = "<g transform=\"translate(50,50)\"><g transform=\"rotate(90)\"><g transform=\"scale(2)\" stroke=\"#ff0000\" stroke-width=\"3\">"
                                   "<rect x=\"0\" y=\"0\" width=\"10\" height=\"5\"/></g></g></g><g transform=\"matrix(1,0,0,1,5,7) translate(1 1)\">"
                                   "<circle cx=\"0\" cy=\"0\" r=\"2\"/></g>";
        apress_svg(d, plain, (int)sizeof plain - 1, "viewbox=200 100", 200, &v, &h, 1);
        CHECK(path_has(&v, 0, 0) && path_has(&v, 10, 10), "R5 svgPlain: the rectangle at its place");
        v.n = 0;
        apress_svg(d, group, (int)sizeof group - 1, "viewbox=200 100", 200, &v, &h, 1);
        CHECK(path_has(&v, 100, 30) && path_has(&v, 110, 40) && !path_has(&v, 0, 0) && v.n == 3 && v.p[1].fill == 0x123456FFu,
              "R5 svgGroup: translate(100,30) moves it, the group's fill inherited");
        v.n = 0;
        apress_svg(d, nest, (int)sizeof nest - 1, "viewbox=200 100", 200, &v, &h, 1);
        CHECK(path_has(&v, 50, 50) && path_has(&v, 50, 70) && path_has(&v, 40, 70) && v.p[1].stroke == 0xFF0000FFu && apress_fabsf(v.p[1].a - 6) < 1e-3f,
              "R5 svgGroup: translate, rotate(90), scale(2) nested: (10, 0) at (50, 70), the stroke inherited and scaled (%g)", (double)v.p[1].a);
        CHECK(path_has(&v, 8, 8), "R5 svgGroup: matrix() then translate() in one attribute");
        v.n = 0;
        w0 = apress_warning_count(d);
        {
            static const char sk[] = "<g transform=\"skewX(10)\"><rect width=\"5\" height=\"5\"/></g>";
            apress_svg(d, sk, (int)strlen(sk), "viewbox=10 10", 10, &v, &h, 1);
        }
        CHECK(apress_warning_count(d) == w0 + 1 && warn_has(d, "svg: transform skewX is not supported"), "R5 svgGroup: skewX said, not ignored");
    }
    { /* real markers: a triangle and a square differ; orient="auto" turns them with the line */
        static const char ma[] = "<defs><marker id=\"m\" markerWidth=\"6\" markerHeight=\"6\" refX=\"3\" refY=\"3\" orient=\"auto\">"
                                 "<path d=\"M0,0 L6,3 L0,6 z\" fill=\"#00aa00\"/></marker></defs><line x1=\"10\" y1=\"10\" x2=\"10\" y2=\"90\" stroke=\"#000\" marker-end=\"url(#m)\"/>";
        static const char mb[] = "<defs><marker id=\"m\" markerWidth=\"6\" markerHeight=\"6\" refX=\"3\" refY=\"3\" orient=\"auto\">"
                                 "<rect x=\"0\" y=\"0\" width=\"6\" height=\"6\" fill=\"#00aa00\"/></marker></defs><line x1=\"10\" y1=\"10\" x2=\"10\" y2=\"90\" stroke=\"#000\" marker-end=\"url(#m)\"/>";
        size_t na, nb;
        int wa, wb;
        uint8_t *pa = svg_pdf(ma, &na, &wa), *pb = svg_pdf(mb, &nb, &wb);
        v.n = 0;
        apress_svg(d, ma, (int)sizeof ma - 1, "viewbox=100 100", 100, &v, &h, 1);
        CHECK(v.n == 4 && v.p[2].fill == 0x00AA00FFu && v.p[2].u.path.nops == 4 && path_has(&v, 13, 87) && path_has(&v, 10, 93),
              "R5 markerA: the triangle's three points, turned down the line (tip at 10, 93)");
        v.n = 0;
        apress_svg(d, mb, (int)sizeof mb - 1, "viewbox=100 100", 100, &v, &h, 1);
        CHECK(v.n == 4 && v.p[2].u.path.nops == 5 && path_has(&v, 13, 87) && path_has(&v, 7, 93), "R5 markerB: the square's four corners");
        CHECK(pa && pb && wa == 0 && wb == 0 && (na != nb || memcmp(pa, pb, na)), "R5 markerA / markerB: two different PDFs, no message");
        free(pa);
        free(pb);
        v.n = 0;
        w0 = apress_warning_count(d);
        {
            static const char nm[] = "<line x1=\"0\" y1=\"0\" x2=\"5\" y2=\"5\" stroke=\"#000\" marker-end=\"url(#nope)\"/>";
            apress_svg(d, nm, (int)strlen(nm), "viewbox=10 10", 10, &v, &h, 1);
        }
        CHECK(warn_has(d, "url(#nope) names no marker"), "R5 marker: an unknown marker said");
    }
    { /* the view box clips; white space folds */
        static const char clip[] = "<rect x=\"-50\" y=\"-50\" width=\"300\" height=\"300\" fill=\"#ff0000\"/>";
        static const char ws[] = "<text x=\"0\" y=\"10\">Call   (  A )\n\t </text><text x=\"0\" y=\"30\" xml:space=\"preserve\">a  b</text>";
        size_t n;
        int w;
        uint8_t *p = svg_pdf(clip, &n, &w);
        if (p) {
            apress_buf ops;
            pdf_ops(p, n, &ops);
            apress_buf_byte(&ops, 0);
            CHECK(strstr((const char *)ops.p, "q\n") && strstr((const char *)ops.p, " re\nW n\n") && strstr((const char *)ops.p, "Q\n"),
                  "R5 svgClip: the view box as a clip (re W n) inside q ... Q");
            apress_buf_free(&ops);
        }
        free(p);
        v.n = 0;
        apress_svg(d, ws, (int)sizeof ws - 1, "viewbox=100 40", 100, &v, &h, 1);
        CHECK(count_text(&v, "Call ( A )") == 1 && count_text(&v, "a  b") == 1, "R5 svgWhitespace: 'Call ( A )'; xml:space=\"preserve\" keeps 'a  b'");
    }
    { /* <linearGradient>: a native shading in the shape, its stops' colours */
        static const char g[] = "<defs><linearGradient id=\"g\" x1=\"0\" y1=\"0\" x2=\"1\" y2=\"0\"><stop offset=\"0\" stop-color=\"#ff0000\"/>"
                                "<stop offset=\"50%\" style=\"stop-color: #00ff00; stop-opacity: 1\"/><stop offset=\"100%\" stop-color=\"#0000ff\"/>"
                                "</linearGradient></defs><rect width=\"100\" height=\"50\" fill=\"url(#g)\"/>";
        size_t n;
        int w;
        uint8_t *p = svg_pdf(g, &n, &w);
        CHECK(p && w == 0 && has(p, n, "/ShadingType 2") && has(p, n, "/FunctionType 3") && has(p, n, "/C0 [1 0 0]") && has(p, n, "/C1 [0 0 1]"),
              "R5 svgLinearGradient: fill=\"url(#g)\" a /ShadingType 2 of three stops, no message (%d)", w);
        free(p);
        v.n = 0;
        apress_svg(d, g, (int)sizeof g - 1, "viewbox=100 100", 100, &v, &h, 1);
        CHECK(v.n == 3 && v.p[1].u.path.deco && v.p[1].u.path.deco->nstops == 3 && v.p[1].u.path.deco->stops[1].rgba == 0x00FF00FFu,
              "R5 svgLinearGradient: three stops on the path (style=\"stop-color\" read)");
        w0 = apress_warning_count(d);
        v.n = 0;
        {
            static const char um[] = "<rect width=\"5\" height=\"5\" fill=\"url(#missing)\"/>";
            apress_svg(d, um, (int)strlen(um), "viewbox=10 10", 10, &v, &h, 1);
        }
        CHECK(warn_has(d, "url(#missing) names no gradient"), "R5 svgLinearGradient: url(#missing) said");
        if (d) {
            csink k;
            apress_doc *dd;
            char md[1024];
            snprintf(md, sizeof md, "---\nheader: none\nfooter: none\n---\n::: svg viewbox=100 100\n%s\n:::\n", g);
            dd = open_str(md, err, sizeof err);
            if (dd) {
                uint8_t *px = NULL;
                int pw = 0, ph = 0, y, xl = -1, xr = -1;
                cs_run(dd, &k);
                CHECK(k.nfills >= 40 && k.fills[0] != k.last, "R5 svgLinearGradient: a sink of its own (the studio's): bands of the gradient (%d fills)",
                      k.nfills);
                /* our pixels: the colour by the pixel along the axis, red on the left, blue on the right */
                if (!apress_render_rgba(dd, 0, 1, &px, &pw, &ph) && px) {
                    for (y = 0; y < ph && xl < 0; y++) { /* the row through the rectangle: its first and last red-or-blue pixel */
                        int x;
                        for (x = 0; x < pw; x++) {
                            const uint8_t *q = px + ((size_t)y * (size_t)pw + (size_t)x) * 4;
                            if (q[0] > 200 && q[1] < 60 && q[2] < 60 && xl < 0) xl = x;
                            if (q[2] > 200 && q[0] < 60 && q[1] < 60) xr = x;
                        }
                    }
                }
                CHECK(xl >= 0 && xr > xl + 20, "R5 svgLinearGradient: in pixels, red at its left (%d), blue at its right (%d)", xl, xr);
                free(px);
                apress_close(dd);
            }
        }
    }
    apress_iv_free(&v);
    apress_close(d);
    printf("r5 svg: <g> transforms nested (translate, rotate, scale, matrix) and inherited paint, skewX said; markers of their own "
           "shapes turned with orient=auto; the view box clips; white space folds; <linearGradient> as a native shading\n");
}

/* ---------------------------------------------------------------- F-01 - F-07 */

static void test_r5_bounds(void) {
    char *md = (char *)malloc(200000), err[200];
    int n, k, bad, items;
    apress_doc *d;
    if (!md) return;
    /* F-01 table65: 65 columns, none lost; LASTCOL and LASTROW whole */
    n = 0;
    for (k = 1; k <= 65; k++) n += sprintf(md + n, k == 65 ? "| LASTCOL |\n" : "| C%d ", k);
    for (k = 1; k <= 65; k++) n += sprintf(md + n, k == 65 ? "|---|\n" : "|---");
    for (k = 1; k <= 65; k++) n += sprintf(md + n, k == 65 ? "| v65 |\n" : "| v%d ", k);
    for (k = 1; k <= 65; k++) n += sprintf(md + n, k == 1 ? "| LASTROW " : k == 65 ? "| z |\n" : "| z ");
    d = open_md(md, (size_t)n, err, sizeof err);
    CHECK(d && d->src.blocks && d->src.blocks->ncols == 65, "F-01 table65: 65 columns parsed (%d)", d && d->src.blocks ? d->src.blocks->ncols : -1);
    if (d) {
        int lost = 0;
        char t[16];
        for (k = 1; k < 65; k++) {
            snprintf(t, sizeof t, "C%d", k);
            lost += !find_text(d, t);
            snprintf(t, sizeof t, "v%d", k);
            lost += !find_text(d, t);
        }
        CHECK(!lost && find_text(d, "LASTCOL") && find_text(d, "LASTROW") && find_text(d, "v65"), "F-01 table65: every cell drawn whole (%d lost)", lost);
        CHECK(warn_has(d, "too wide: set in") && !warn_has(d, "table row has"), "F-01 table65: set in parts of the width, said; no row longer than its header");
        items = pages_within(d, d->ml, d->pw - d->mr, d->mt, d->ph - d->mb, &bad);
        CHECK(items > 130 && bad == 0, "F-01 table65: every cell inside the page (%d of %d out)", bad, items);
    }
    apress_close(d);
    /* F-01 tableExtra: a row of 3 cells under a header of 2: said, the third cell kept */
    d = open_str("| a | b |\n|---|---|\n| 1 | 2 | LOSTCELL |\n| 3 | 4 |\n", err, sizeof err);
    CHECK(d && warn_has(d, "table row has 3 cells, header defines 2") && find_text(d, "LOSTCELL") && d->src.blocks->ncols == 3,
          "F-01 tableExtra: a warning, LOSTCELL drawn, the table 3 wide");
    apress_close(d);
    /* 3.5.3: cards side by side as tall as the tallest; ::: columns align=top: their own heights */
    for (k = 0; k < 2; k++) {
        float h1, h2;
        int f1, f2;
        n = sprintf(md, "::: columns%s\n::: col\n::: card bg=#111111 Short\nOne line.\n:::\n:::\n::: col\n::: card bg=#222222 Long\n",
                    k ? " align=top" : "");
        for (items = 0; items < 12; items++) n += sprintf(md + n, "Line %d of a longer card.\n\n", items);
        n += sprintf(md + n, ":::\n:::\n:::\n");
        d = open_md(md, (size_t)n, err, sizeof err);
        h1 = h2 = 0, f1 = f2 = 0;
        for (items = 0; d && items < d->nboxes; items++) { /* the cards' grounds, drawn in the row's box */
            int q;
            for (q = 0; q < d->boxes[items]->nitems; q++) {
                const apress_item *t = &d->boxes[items]->items[q];
                if (t->kind == IT_RECT && t->fill == 0x111111FFu) h1 = t->h, f1++;
                if (t->kind == IT_RECT && t->fill == 0x222222FFu) h2 = t->h, f2++;
            }
        }
        CHECK(f1 == 1 && f2 == 1 && h2 > 100 && (k ? h1 < h2 / 2 : h1 == h2), "R5 3.5.3: ::: columns%s: the short card %s (%g, %g)",
              k ? " align=top" : "", k ? "its own height" : "as tall as the long one", (double)h1, (double)h2);
        apress_close(d);
    }
    /* F-02 columns7: seven columns, the seventh on a second row */
    n = sprintf(md, "::: columns\n");
    for (k = 1; k <= 7; k++) n += sprintf(md + n, "::: col\nCOL%d\n:::\n", k);
    n += sprintf(md + n, ":::\n");
    d = open_md(md, (size_t)n, err, sizeof err);
    CHECK(d && warn_has(d, "::: columns has 7 columns (at most 6 per row): wrapping onto next row") && find_text(d, "COL7") && find_text(d, "COL1"),
          "F-02 columns7: said, COL7 drawn");
    if (d) {
        int b1 = find_box(d, "COL1"), b7 = find_box(d, "COL7");
        CHECK(b1 >= 0 && b7 > b1, "F-02 columns7: COL7 in a row below COL1 (%d, %d)", b1, b7);
    }
    apress_close(d);
    /* F-03 tableTall: one row taller than a 240 pt page: cut between lines, the header again, all inside the page */
    n = sprintf(md, "---\npage: 120 x 85 mm\nmargin: 10mm\nheader: none\n---\n| HEAD | B |\n|---|---|\n| ");
    for (k = 0; k < 160; k++) n += sprintf(md + n, "w%d ", k);
    n += sprintf(md + n, "TAILWORD | short |\n| next | row |\n");
    d = open_md(md, (size_t)n, err, sizeof err);
    CHECK(d && d->ph < 250, "F-03 tableTall: a page %.0f pt tall", d ? (double)d->ph : 0.0);
    if (d) {
        items = pages_within(d, d->ml, d->pw - d->mr, d->mt, d->ph - d->mb, &bad);
        CHECK(d->npages >= 2 && pages_with(d, "HEAD") >= 2 && count_box_items(d, text_in, "TAILWORD") && count_box_items(d, text_in, "w0") &&
                  count_box_items(d, text_in, "w159"),
              "F-03 tableTall: split over %d pages, the header on %d of them, the first and last words kept", d->npages, pages_with(d, "HEAD"));
        CHECK(bad == 0 && items > 20, "F-03 tableTall: every baseline inside the page (%d of %d out)", bad, items);
        for (k = 0; k < d->nboxes; k++)
            if (d->boxes[k]->h > d->ch + 0.01f) break;
        CHECK(k == d->nboxes, "F-03 tableTall: no box taller than the page's text area");
    }
    apress_close(d);
    /* F-04 eqWide: scaled to fit; far too wide: wrapped as text; never outside the column */
    {
        int mode;
        for (mode = 0; mode < 2; mode++) {
            n = sprintf(md, "$$\n");
            for (k = 0; k < (mode ? 260 : 26); k++) n += sprintf(md + n, "x_{%d}+", k);
            n += sprintf(md + n, "y\n$$\n");
            d = open_md(md, (size_t)n, err, sizeof err);
            if (!d) continue;
            items = pages_within(d, d->ml, d->pw - d->mr, 0, d->ph, &bad);
            CHECK(bad == 0 && items > 0, "F-04 eqWide %s: nothing outside the column (%d of %d out)", mode ? "far too wide" : "wide", bad, items);
            CHECK(mode == warn_has(d, "math: expression wider than column: wrapped as text"), "F-04 eqWide %s: %s", mode ? "far too wide" : "wide",
                  mode ? "wrapped as text, said" : "scaled to fit, no message");
            apress_close(d);
        }
    }
    /* F-05 ttfAlias: code points sharing a glyph copy back as themselves */
    {
        size_t fs, pn;
        uint8_t *font = tf_build_ex(&fs, TF_ALIAS), *pdf;
        static const char want[] = "a-b\xE2\x80\x91" "c \xE2\x80\x92\xE2\x80\x93 ~\xE2\x88\xBC \xC2\xB7\xE2\x88\x99";
        char got[256];
        snprintf(md, 200000, "---\nheader: none\nfooter: none\n---\n%s\n", want);
        d = open_font(md, font, fs, err, sizeof err);
        pdf = book_pdf(d, &pn);
        got[0] = 0;
        if (pdf) pdf_unicode(pdf, pn, got, (int)sizeof got);
        CHECK(pdf && !strcmp(got, want), "F-05 ttfAlias: '%s' read back as '%s'", want, got);
        free(pdf);
        apress_close(d);
        free(font);
    }
    /* F-06 longHeading: 470+ bytes of ASCII and of CJK, whole in the contents and the outline, UTF-8 intact */
    {
        static const char *const UNIT[2] = {"Long heading words ", "\xE4\xB8\xAD\xE6\x96\x87\xE5\xAD\x97"};
        char h[2][1200];
        int m;
        size_t pn;
        uint8_t *pdf;
        for (m = 0; m < 2; m++) {
            h[m][0] = 0;
            while (strlen(h[m]) < 480) strcat(h[m], UNIT[m]);
            if (!m) h[m][strlen(h[m]) - 1] = 0; /* no space at the end: a heading's text is trimmed */
        }
        n = sprintf(md, "---\ntoc: true\n---\n# %s\n\ntext\n\n# %s\n\nmore\n", h[0], h[1]);
        d = open_md(md, (size_t)n, err, sizeof err);
        CHECK(d && apress_toc_count(d) == 2 && !strcmp(apress_toc_get(d, 0)->title, h[0]) && !strcmp(apress_toc_get(d, 1)->title, h[1]),
              "F-06 longHeading: %d and %d bytes whole in the contents", (int)strlen(h[0]), (int)strlen(h[1]));
        pdf = book_pdf(d, &pn);
        if (pdf) {
            apress_buf t;
            char *full;
            memset(&t, 0, sizeof t);
            /* the outline's /Title: the heading's UTF-16, whole */
            for (m = 0; m < 2; m++) {
                size_t i = 0;
                uint32_t cp;
                t.n = 0;
                apress_buf_str(&t, "/Title <FEFF");
                while (apress_utf8_next(h[m], strlen(h[m]), &i, &cp)) {
                    char x[8];
                    snprintf(x, sizeof x, "%04X", (unsigned)cp);
                    apress_buf_str(&t, x);
                }
                apress_buf_str(&t, ">");
                apress_buf_byte(&t, 0);
                full = (char *)t.p;
                CHECK(has(pdf, pn, full), "F-06 longHeading: the outline's title %d whole", m + 1);
            }
            apress_buf_free(&t);
        }
        free(pdf);
        apress_close(d);
    }
    /* F-07: booleans, enumerations, units, nesting, margins: said; math messages once */
    d = open_str("---\ntoc: maybe\ncode_theme: neon\nheading_style: wavy\ntable_style: dots\nfigure_frame: perhaps\ntoc_style: fancy\n"
                 "toc_depth: 9\nstrong_mark: loud\n---\nx\n",
                 err, sizeof err);
    CHECK(d && warn_has(d, "'maybe' is not a boolean") && warn_has(d, "code_theme: 'neon'") && warn_has(d, "heading_style: 'wavy'") &&
              warn_has(d, "table_style: 'dots'") && warn_has(d, "figure_frame: 'perhaps'") && warn_has(d, "toc_style: 'fancy'") &&
              warn_has(d, "toc_depth: '9'") && warn_has(d, "strong_mark: 'loud'"),
          "F-07 badValues: a boolean and seven enumerations, each said (%d messages)", d ? apress_warning_count(d) : -1);
    apress_close(d);
    d = open_str("---\nmargin: 11foo\nfont_size: 11ptx\nline_height: 1.5x\n---\nx\n", err, sizeof err);
    CHECK(d && warn_has(d, "margin '11foo' is not a length") && warn_has(d, "font_size '11ptx'") && warn_has(d, "line_height '1.5x'"),
          "F-07 numSuffix: 11foo, 11ptx and 1.5x refused, said");
    apress_close(d);
    d = open_str("---\nmargin: 10mmx 5mm\n---\nx\n", err, sizeof err);
    CHECK(d && warn_has(d, "is not a length"), "F-07 numSuffix: a unit with letters after it (10mmx) refused");
    apress_close(d);
    d = open_str("---\nmargin: 300mm\n---\nx\n", err, sizeof err);
    CHECK(d && warn_has(d, "margin clamped to"), "F-07 wideMargin: 300mm clamped, said");
    apress_close(d);
    d = open_str("---\nmargin: 10mm 400mm\n---\nx\n", err, sizeof err);
    CHECK(d && warn_has(d, "margin clamped to") && d->mr <= d->pw / 3 + 0.01f, "F-07 wideMargin: a side of 400mm clamped to a third, said");
    apress_close(d);
    d = open_str("---\nmargin: 12mm\nfont_size: 9pt\nline_height: 18pt\n---\nx\n", err, sizeof err);
    CHECK(d && apress_warning_count(d) == 0 && d->base == 9.0f, "F-07 good lengths: no message (%d)", d ? apress_warning_count(d) : -1);
    apress_close(d);
    n = 0;
    for (k = 0; k < 34; k++) n += sprintf(md + n, "::: card L%d\n", k);
    n += sprintf(md + n, "deep\n");
    for (k = 0; k < 34; k++) n += sprintf(md + n, ":::\n");
    d = open_md(md, (size_t)n, err, sizeof err);
    CHECK(d && warn_has(d, "nested deeper than 32"), "F-07 nest: 34 containers deep, said");
    apress_close(d);
    d = open_str("| a | b |\n|---|---|\n| $\\nosuch{x}$ | y |\n", err, sizeof err);
    CHECK(d && apress_warning_count(d) == 1 && warn_has(d, "line 1: math: unknown command"),
          "F-07 said once: a table cell's formula, measured then laid out: one message, on the table's line (%d)", d ? apress_warning_count(d) : -1);
    apress_close(d);
    d = open_str("$$\\frac{a}{\n$$\n\n$$\\begin{pmatrix} a & b \\\\ c \\end{bmatrix}$$\n\n$$\\nosuch{x}$$\n", err, sizeof err);
    CHECK(d && apress_warning_count(d) >= 2 && warn_dups(d) == 0, "F-07 eqBad / eqMatrix: %d messages, none twice", d ? apress_warning_count(d) : -1);
    apress_close(d);
    free(md);
    printf("r5 bounds: 65 columns in parts, an extra cell kept, 7 columns in two rows, a row taller than the page cut with its header, wide "
           "math scaled or wrapped, aliased glyphs copied back, 480-byte headings whole, every bad value said once\n");
}

/* ---------------------------------------------------------------- the print CSS layer */

/* the book's text on page p's margin (its header and footer) holds s */
static int over_has(const apress_doc *d, int p, const char *s) {
    int k;
    size_t n = strlen(s);
    for (k = 0; p < d->npages && k < d->pages[p].nover; k++) {
        const apress_item *it = &d->pages[p].over[k];
        int i;
        for (i = 0; it->kind == IT_TEXT && i + (int)n <= it->u.text.len; i++)
            if (!memcmp(it->u.text.s + i, s, n)) return 1;
    }
    return 0;
}

/* the first text item equal to s, its page's place added (NULL: none) */
static const apress_item *text_at(const apress_doc *d, const char *s, float *x, float *y) {
    int p, q, k;
    for (p = 0; p < d->npages; p++)
        for (q = 0; q < d->pages[p].npl; q++)
            for (k = 0; k < d->pages[p].pl[q].box->nitems; k++) {
                const apress_item *it = &d->pages[p].pl[q].box->items[k];
                if (text_in(it, s)) {
                    *x = d->pages[p].pl[q].x + it->x, *y = d->pages[p].pl[q].y + it->y;
                    return it;
                }
            }
    return NULL;
}

/* rectangles with corners or a gradient of their own (CSS's grounds), on the pages and in their boxes: how many with
 * corner 0 near r0 and corner 1 near r1 (r < 0: any), and of nstops stops (0: any) */
static int decos(const apress_doc *d, float r0, float r1, int nstops) {
    int p, q, k, n = 0;
    for (p = 0; p < d->npages; p++) {
        for (k = 0; k < d->pages[p].nunder + d->pages[p].nover; k++) {
            const apress_item *it = k < d->pages[p].nunder ? &d->pages[p].under[k] : &d->pages[p].over[k - d->pages[p].nunder];
            const apress_deco *g = it->kind == IT_RECT ? it->u.deco : NULL;
            if (g && (r0 < 0 || (g->r[0] > r0 - 0.01f && g->r[0] < r0 + 0.01f)) && (r1 < 0 || (g->r[1] > r1 - 0.01f && g->r[1] < r1 + 0.01f)) &&
                (!nstops || g->nstops == nstops))
                n++;
        }
        for (q = 0; q < d->pages[p].npl; q++)
            for (k = 0; k < d->pages[p].pl[q].box->nitems; k++) {
                const apress_item *it = &d->pages[p].pl[q].box->items[k];
                const apress_deco *g = it->kind == IT_RECT ? it->u.deco : NULL;
                if (g && (r0 < 0 || (g->r[0] > r0 - 0.01f && g->r[0] < r0 + 0.01f)) && (r1 < 0 || (g->r[1] > r1 - 0.01f && g->r[1] < r1 + 0.01f)) &&
                    (!nstops || g->nstops == nstops))
                    n++;
            }
    }
    return n;
}

/* a book of style sheets: every standard construct the two reference books use (their sheets are read from
 * APRESS_REF_CSS when it is set), class names arbitrary. @A@ ... @H@: the class names, replaced */
static const char CSS_BOOK[] =
    "---\nheader: none\nfooter: none\n---\n"
    "::: style\n"
    ":root { --brand: #0F766E; --ink: #162436; --pad: 6pt; }\n"
    "@charset \"utf-8\";\n"
    "/* a comment { with braces } */\n"
    "@media screen { p { color: #FF0000 !important; } }\n"
    "@media print { .@A@ { color: var(--brand); } }\n"
    "@page { size: A4 portrait; margin: 20mm 18mm; -webkit-print-color-adjust: exact; print-color-adjust: exact;\n"
    "  @top-left { content: \"B\\6F ok \" counter(page); color: #445566; border-bottom: 0.5pt solid #DDDDDD; padding-bottom: 2mm;"
    " vertical-align: bottom; }\n"
    "  @bottom-center { content: \"- \" counter(page) \" / \" counter(pages) \" -\"; font-variant-numeric: tabular-nums; } }\n"
    "@page chap { @top-right { content: \"Chapter one\"; } }\n"
    "@page :left { @bottom-left { content: \"left page\"; } }\n"
    "@page :first { @top-left { content: none; } }\n"
    ".@H@ { page: chap; break-before: page; }\n"
    "h2 { color: var(--ink); border-left: 4px solid var(--brand); padding-left: calc(var(--pad) + 2pt); margin: 0 0 4pt 0; }\n"
    ".@B@ { display: grid; grid-template-columns: repeat(2, 1fr); gap: 4mm; break-inside: avoid; }\n"
    ".@C@ { border: 1px solid #CBD5E1; border-radius: 8px 2px 8px 2px; padding: 3mm; box-sizing: border-box;\n"
    "  background: linear-gradient(135deg, #FFFFFF 0%, #F1F5F9 50%, #E2E8F0 100%); }\n"
    ".@C@ > p:first-child { font-weight: 700; }\n"
    ".@C@ p + p { color: #993300; }\n"
    ".@C@ ~ .@C@ { border-top: 2px dashed #0000FF; border-bottom: 2px dotted #00FF00; }\n"
    ".@D@ { display: flex; justify-content: space-between; align-items: center; gap: 2mm; flex-wrap: wrap; }\n"
    ".@D@ .@E@ { flex: 1; text-align: center; }\n"
    ".@F@ { display: inline-block; background: #E0F2F1; border-radius: 9px; padding: 0 4pt; color: var(--brand, #000000); white-space: nowrap; }\n"
    ".@G@ { overflow: hidden; border-radius: 10px; border: 1px solid #94A3B8; }\n"
    ".@G@ > div { background: #FEF3C7; }\n"
    "ul.@A@ { list-style-type: decimal; } ul.@A@ li::marker { color: #CC5500; }\n"
    "li:nth-child(2n+1) { color: #123456; }\n"
    "li:not(:first-child):last-child { text-transform: uppercase; letter-spacing: 1pt; }\n"
    ".hl { background: linear-gradient(transparent 70%, rgba(168, 76, 18, 0.13) 70%); }\n"
    ".@A@-note::before { content: \"Note: \"; color: #0055AA; font-weight: bold; }\n"
    ".@A@-note::after { content: \" (end)\"; }\n"
    ".imp { color: #111111 !important; } .imp { color: #222222; }\n"
    ".inh { color: inherit; } .init { color: initial; }\n"
    "table.@B@-data th { background: #1E293B; color: #FFFFFF; }\n"
    "table.@B@-data tr:nth-child(even) { background: #F8FAFC; } table.@B@-data td { border-bottom: 0.5pt solid #DCE3EB; vertical-align: top; }\n"
    "table.@B@-data .num { text-align: right; }\n"
    ".@E@-fig { --brand: #AA0000; color: #884400; }\n"
    ".node { fill: var(--brand); stroke: currentColor; }\n"
    "figcaption { color: #7A1F1F; }\n"
    ".shift { position: relative; left: 4pt; }\n"
    ":::\n"
    "## Heading two\n\n"
    "[Lead text]{.@A@} and [red]{#B91C1C} and [high]{.hl} and [Imp]{.imp} words.\n\n"
    "::: div .@A@-note\nNoted\n:::\n\n"
    "::: div .@B@\n::: div .@C@\nFirst para\n\nSecond para\n:::\n::: div .@C@\nOther card with more text to make it taller than the first one in its row "
    "of the grid, so that stretch shows.\n:::\n:::\n\n"
    "::: div .@D@\n[left]{.@F@} [mid]{.@E@} [right]{.@F@}\n:::\n\n"
    "::: div .@G@\n::: div\nInside\n:::\n:::\n\n"
    "{.@A@}\n- one\n- two\n- three\n\n"
    "{.@B@-data}\n| Name | Value |\n|---|--:|\n| a | [100.5]{.num} |\n| b | 2 |\n| c | 3 |\n\n"
    "::: div .@E@-fig\n::: svg viewbox=80 10\n<rect class=\"node\" x=\"1\" y=\"1\" width=\"38\" height=\"8\"/>\n:::\n:::\n\n"
    "::: figure The caption\n::: svg viewbox=80 10\n<rect x=\"1\" y=\"1\" width=\"38\" height=\"8\"/>\n:::\n:::\n\n"
    "::: div .shift\nShifted\n:::\n\n"
    "::: div .@H@\n## Chapter page\n\nOn its named page.\n:::\n\n"
    "Page three.\n";

/* CSS_BOOK with the class names of names (8, in the order @A@ ... @H@) */
static char *css_book(const char *const *names) {
    size_t cap = sizeof CSS_BOOK * 3, n = 0;
    char *out = (char *)malloc(cap);
    const char *p = CSS_BOOK;
    if (!out) return NULL;
    while (*p && n + 64 < cap) {
        if (p[0] == '@' && p[1] >= 'A' && p[1] <= 'H' && p[2] == '@') {
            const char *s = names[p[1] - 'A'];
            size_t k = strlen(s);
            memcpy(out + n, s, k), n += k, p += 3;
        } else
            out[n++] = *p++;
    }
    out[n] = 0;
    return out;
}

static void test_r5_css(void) {
    static const char *const A[8] = {"lead", "grid", "card", "bar", "grow", "pill", "clip", "chapter"};
    static const char *const B[8] = {"zq-x1", "foo-grid", "bar-card", "baz-row", "qux", "baz-pill", "wrap9", "pg"};
    char err[200];
    char *ma = css_book(A), *mb = css_book(B);
    apress_doc *d = ma ? open_str(ma, err, sizeof err) : NULL;
    size_t na = 0, nb = 0;
    uint8_t *pa = book_pdf(d, &na), *pb;
    apress_buf ops;
    float x, y, x2, y2;
    const apress_item *it;
    CHECK(d && apress_warning_count(d) == 0, "R5 CSS: the fixture of every construct: no message (%d: %s)", d ? apress_warning_count(d) : -1,
          d && apress_warning_count(d) ? apress_warning_get(d, 0) : err);
    if (!d || !pa) {
        free(ma), free(mb), free(pa);
        apress_close(d);
        return;
    }
    pdf_ops(pa, na, &ops);
    /* :root, var(), @media print and screen */
    CHECK(op_count(&ops, "0.059 0.463 0.431 rg") >= 1 && op_count(&ops, "1 0 0 rg") == 0, "R5 CSS: var(--brand) in @media print; @media screen left out");
    CHECK(op_count(&ops, "0.725 0.11 0.11 rg") >= 1, "R5 CSS: [red]{#B91C1C}: its colour");
    CHECK(op_count(&ops, "0.067 0.067 0.067 rg") >= 1 && op_count(&ops, "0.133 0.133 0.133 rg") == 0, "R5 CSS: !important over a later rule");
    CHECK(op_count(&ops, "0.6 0.2 0 rg") >= 1, "R5 CSS: A + B (the second paragraph of a card)");
    CHECK(op_count(&ops, "0.8 0.333 0 rg") >= 1, "R5 CSS: li::marker's colour");
    CHECK(op_count(&ops, "0.071 0.204 0.337 rg") >= 2, "R5 CSS: li:nth-child(2n+1): the first and the third");
    CHECK(op_count(&ops, "0 0.333 0.667 rg") >= 1 && pages_with(d, "Note:") == 1 && pages_with(d, "(end)") == 1, "R5 CSS: ::before and ::after");
    CHECK(op_count(&ops, "0.478 0.122 0.122 rg") >= 1, "R5 CSS: figcaption's colour on the caption and its label");
    CHECK(has(pa, na, "/FunctionType 3") && has(pa, na, "/ShadingType 2"), "R5 CSS: a gradient of three stops at 135deg: a stitched axial shading");
    apress_buf_free(&ops);
    /* @page: margins, margin boxes with counter(page) and counter(pages), :first, :left, a named page */
    {
        char f1[32], fn[32];
        int p, chap = -1, ok = 1;
        snprintf(f1, sizeof f1, "- 1 / %d -", d->npages), snprintf(fn, sizeof fn, "- %d / %d -", d->npages, d->npages);
        CHECK(d->npages >= 3 && !over_has(d, 0, "Book") && over_has(d, 1, "Book 2") && over_has(d, 0, f1) && over_has(d, d->npages - 1, fn),
              "R5 CSS: @page margin boxes, counter(page) / counter(pages), an escape (\\00B7), none on :first (%d pages)", d->npages);
        for (p = 0; p < d->npages; p++) {
            const apress_page *g = &d->pages[p];
            int q, k, here = 0;
            for (q = 0; q < g->npl; q++)
                for (k = 0; k < g->pl[q].box->nitems; k++) here |= text_in(&g->pl[q].box->items[k], "Chapter");
            if (here) chap = p;
            ok &= over_has(d, p, "left page") == (p % 2 == 1) && over_has(d, p, "Chapter one") == here;
        }
        CHECK(chap > 0 && ok, "R5 CSS: @page :left on the even pages; page: chap a page of its own with its header (page %d)", chap + 1);
    }
    /* calc() and the border: the heading's text 4 + 8 pt in from the page's 18 mm */
    it = text_at(d, "Heading", &x, &y);
    CHECK(it && x > 18 * AP_MM + 10.9f && x < 18 * AP_MM + 11.1f, "R5 CSS: padding-left: calc(var(--pad) + 2pt) beside a 4px (3 pt) border (%g)",
          (double)(x - 18 * AP_MM));
    /* the cards: corners of their own, three stops; the second's dashed and dotted sides; as tall as each other (grid) */
    CHECK(decos(d, 6, 1.5f, 3) == 2, "R5 CSS: border-radius: 8px 2px 8px 2px and the gradient on both cards (%d)", decos(d, 6, 1.5f, 3));
    {
        int p, q, k, dashed = 0, dotted = 0;
        float h[4];
        int nh = 0;
        for (p = 0; p < d->npages; p++)
            for (q = 0; q < d->pages[p].npl; q++)
                for (k = 0; k < d->pages[p].pl[q].box->nitems; k++) {
                    const apress_item *t = &d->pages[p].pl[q].box->items[k];
                    if (t->kind == IT_LINE && t->stroke == 0x0000FFFFu && t->b > 1) dashed++;
                    if (t->kind == IT_LINE && t->stroke == 0x00FF00FFu && (t->flags & IF_ROUND)) dotted++;
                    if (t->kind == IT_RECT && t->u.deco && t->u.deco->nstops == 3 && nh < 4) h[nh++] = t->h;
                }
        CHECK(dashed == 1 && dotted == 1, "R5 CSS: A ~ B: four sides of their own, dashed and dotted (%d %d)", dashed, dotted);
        CHECK(nh == 2 && h[0] > 20 && h[0] == h[1], "R5 CSS: display: grid: the cards of a row as tall as the tallest (%g %g)", nh ? (double)h[0] : 0,
              nh > 1 ? (double)h[1] : 0);
    }
    /* flex: space-between, flex: 1; the pills inline-block on their ground */
    {
        const apress_item *l = text_at(d, "left", &x, &y), *r = text_at(d, "right", &x2, &y2);
        float mx, my;
        const apress_item *m = text_at(d, "mid", &mx, &my);
        CHECK(l && r && m && x < 18 * AP_MM + 8 && x2 > d->pw - 18 * AP_MM - 40 && mx > x + 20 && mx < x2 - 20 && y == y2,
              "R5 CSS: display: flex, space-between, flex: 1 (%g %g %g)", (double)x, (double)mx, (double)x2);
    }
    { /* the pills' grounds (9px corners); R7: the child of overflow: hidden within its clip (the parent's 10px less its border: 6.75 pt) */
        int p, q, k, pills = 0, inner = 0, child = 0;
        for (p = 0; p < d->npages; p++)
            for (q = 0; q < d->pages[p].npl + 1; q++) {
                const apress_item *t = q < d->pages[p].npl ? d->pages[p].pl[q].box->items : d->pages[p].under;
                int nt = q < d->pages[p].npl ? d->pages[p].pl[q].box->nitems : d->pages[p].nunder;
                for (k = 0; k < nt; k++) {
                    if (t[k].kind == IT_RECT) pills += t[k].fill == 0xE0F2F1FFu && t[k].a == 6.75f, child += t[k].fill == 0xFEF3C7FFu && inner == 1;
                    if (t[k].kind == IT_CLIP && !(t[k].flags & IF_PATH) && t[k].u.deco && t[k].u.deco->r[0] == 6.75f) inner++;
                }
            }
        CHECK(pills == 2 && inner == 1 && child == 1, "R5 CSS: inline-block pills on their round ground; overflow: hidden: the child within the parent's inner corners (%d %d %d)",
              pills, inner, child);
    }
    /* the table: thead's ground, the even row's, the number to the right */
    { /* the column's numbers to the right (|--:|, and .num): their right edges in line */
        const apress_item *n = text_at(d, "100.5", &x, &y), *two = text_at(d, "2", &x2, &y2);
        CHECK(n && two && x + n->w > x2 + two->w - 0.01f && x + n->w < x2 + two->w + 0.01f && x2 > x, "R5 CSS: |--:| and td .num: text-align: right (%g %g)",
              n ? (double)(x + n->w) : 0, two ? (double)(x2 + two->w) : 0);
    }
    /* position: relative */
    it = text_at(d, "Shifted", &x, &y);
    CHECK(it && x > 18 * AP_MM + 3.9f && x < 18 * AP_MM + 4.1f, "R5 CSS: position: relative; left: 4pt (%g)", it ? (double)(x - 18 * AP_MM) : 0);
    /* class-rename invariance: every class renamed, the same bytes */
    {
        apress_doc *e = mb ? open_str(mb, err, sizeof err) : NULL;
        pb = book_pdf(e, &nb);
        CHECK(pb && na == nb && !memcmp(pa, pb, na), "R5 CSS: every class renamed (lead -> zq-x1, grid -> foo-grid ...): the PDF the same to the byte");
        free(pb);
        apress_close(e);
    }
    free(pa);
    apress_close(d);
    /* the SVG of a drawing: var(--x) of its element (not :root's), currentColor its colour, .class rules */
    {
        static const char md[] = "---\nheader: none\nfooter: none\n---\n::: style\n:root { --brand: #00AA00; }\n.fig { --brand: #AA0000; color: #884400; }\n"
                                 ".node { fill: var(--brand); stroke: currentColor; stroke-width: 2; }\n.ring { fill: none; stroke: var(--brand); }\n:::\n"
                                 "::: div .fig\n::: svg viewbox=40 20\n<rect class=\"node\" x=\"1\" y=\"1\" width=\"18\" height=\"18\"/>"
                                 "<circle class=\"ring\" cx=\"30\" cy=\"10\" r=\"8\"/>\n:::\n:::\n";
        int p, q, k, fill = 0, stroke = 0, ring = 0;
        d = open_str(md, err, sizeof err);
        for (p = 0; d && p < d->npages; p++)
            for (q = 0; q < d->pages[p].npl; q++)
                for (k = 0; k < d->pages[p].pl[q].box->nitems; k++) {
                    const apress_item *t = &d->pages[p].pl[q].box->items[k];
                    if (t->kind != IT_PATH) continue;
                    fill += t->fill == 0xAA0000FFu, stroke += t->stroke == 0x884400FFu, ring += !(t->fill & 255) && t->stroke == 0xAA0000FFu;
                }
        CHECK(d && apress_warning_count(d) == 0 && fill == 1 && stroke == 1 && ring == 1,
              "R5 CSS <-> SVG: .class rules, var(--brand) of the svg's element, currentColor its color (%d %d %d)", fill, stroke, ring);
        apress_close(d);
    }
    /* the reference books' sheets, unmodified, when APRESS_REF_CSS names them ("a.css;b.css") */
    {
        const char *env = getenv("APRESS_REF_CSS");
        int n = 0;
        while (env && *env) {
            char path[1024];
            const char *e = strchr(env, ';');
            size_t len = e ? (size_t)(e - env) : strlen(env);
            if (len && len < sizeof path) {
                apress_options o;
                const char *paths[1];
                static const char md[] = "---\ntitle: R\n---\n# One\n\nText [a]{.tag} and **b**.\n\n- x\n- y\n\n| a | b |\n|---|---|\n| 1 | 2 |\n";
                memcpy(path, env, len), path[len] = 0;
                memset(&o, 0, sizeof o);
                o.font_data = o.mono_data = g_font, o.font_size = o.mono_size = g_font_size, o.deterministic = 1, o.no_system_fonts = 1;
                paths[0] = path, o.style_paths = paths, o.nstyles = 1;
                d = apress_open_memory(md, strlen(md), &o, err, sizeof err);
                { /* the sheet's own messages (the test font lacks glyphs of the book's text: those are not the sheet's) */
                    int k, css = 0;
                    const char *first = "";
                    for (k = 0; d && k < apress_warning_count(d); k++)
                        if (!strncmp(apress_warning_get(d, k), "css:", 4) || strstr(apress_warning_get(d, k), "style sheet")) {
                            if (!css++) first = apress_warning_get(d, k);
                        }
                    CHECK(d && d->css && css == 0, "R5 CSS: the reference sheet %s read whole: no error, no unknown property, no rule left out (%d: %s)",
                          path, css, first);
                    if (d && d->css && !css) printf("r5 css: %s read whole, 0 messages of its own\n", path);
                }
                if (d) n++;
                apress_close(d);
            }
            env = e ? e + 1 : NULL;
        }
        if (!n) printf("r5 css: APRESS_REF_CSS not set: the reference sheets not read here\n");
    }
    /* no class name of a book in the engine's CSS layer or layout */
    {
        static const char *const SRC[2] = {"src/apress_css.c", "src/apress_flow.c"};
        static const char *const BAD[8] = {".cover-page", ".platform-grid", ".callout-intuition", ".tag-call", ".toc-ch-num", ".summary-box", ".quiz-box", ".code-card"};
        int f, k, read = 0, found = 0;
        for (f = 0; f < 2; f++) {
            FILE *fp = fopen(SRC[f], "rb");
            char *t;
            long n;
            if (!fp) continue;
            fseek(fp, 0, SEEK_END), n = ftell(fp), fseek(fp, 0, SEEK_SET);
            t = n > 0 ? (char *)malloc((size_t)n + 1) : NULL;
            if (t && fread(t, 1, (size_t)n, fp) == (size_t)n) {
                t[n] = 0, read++;
                for (k = 0; k < 8; k++) found += strstr(t, BAD[k]) != NULL || strstr(t, BAD[k] + 1) != NULL;
            }
            free(t);
            fclose(fp);
        }
        CHECK(read < 2 || found == 0, "R5 CSS: no book's class name in apress_css.c or apress_flow.c (%d found)", found);
    }
    free(ma), free(mb);
    { /* without style sheets: a banner's toc_tag and toc_title its contents' entry, header= its running header apart */
        static const char md[] = "---\ntoc: true\n---\n::: toc\n:::\n\n::: banner toc_tag=\"Part 1\" toc_title=\"The basics\" header=\"Basics\"\n"
                                 "# A long opening title\n\nThe lead.\n:::\n\nText.\n";
        d = open_str(md, err, sizeof err);
        CHECK(d && apress_toc_count(d) == 1 && !strcmp(apress_toc_get(d, 0)->title, "Part 1 \xC2\xB7 The basics"),
              "R5 3.5: ::: banner toc_tag= toc_title=: the contents' entry '%s'", d && apress_toc_count(d) ? apress_toc_get(d, 0)->title : "");
        apress_close(d);
    }
    { /* var(--undefined, fallback); grid tracks 2fr 1fr in that ratio; border-style: groove drawn (as solid) */
        static const char md[] = "---\nheader: none\nfooter: none\n---\n::: style\n.vf { color: var(--nope, #0A0B0C); }\n"
                                 ".g2 { display: grid; grid-template-columns: 2fr 1fr; gap: 0; }\n"
                                 ".gr { border-style: groove; border-width: 2px; border-color: #0D0E0F; padding: 4px; }\n:::\n\n"
                                 "{.vf}\nFallback text.\n\n::: div .g2\n::: div\nAAA\n:::\n::: div\nBBB\n:::\n:::\n\n::: div .gr\nGrooved.\n:::\n";
        size_t pn = 0;
        uint8_t *pdf;
        apress_buf o;
        float ax = 0, ay, bx = 0, by, cw;
        d = open_str(md, err, sizeof err);
        pdf = book_pdf(d, &pn);
        memset(&o, 0, sizeof o);
        if (pdf) pdf_ops(pdf, pn, &o);
        CHECK(d && apress_warning_count(d) == 0 && op_count(&o, "0.039 0.043 0.047 rg") >= 1, "R5 CSS: var(--nope, #0A0B0C): the fallback");
        cw = d ? d->pw - d->ml - d->mr : 1;
        CHECK(d && text_at(d, "AAA", &ax, &ay) && text_at(d, "BBB", &bx, &by) && ay == by && (bx - ax) / cw > 0.64f && (bx - ax) / cw < 0.69f,
              "R5 CSS: grid-template-columns: 2fr 1fr: the second track at two thirds (%g of %g)", (double)(bx - ax), (double)cw);
        CHECK(op_count(&o, "0.051 0.055 0.059 rg") + op_count(&o, "0.051 0.055 0.059 RG") >= 1, "R5 CSS: border-style: groove drawn");
        apress_buf_free(&o);
        free(pdf);
        apress_close(d);
    }
    { /* ::: table .a #id: no box of its own, the classes and the id the table's (table.a td); {.q} before a quote */
        static const char md[] = "---\nheader: none\nfooter: none\n---\n::: style\ntable.zt td { color: #00FF00; }\n#tid th { color: #0000FF; }\n"
                                 ".q { color: #FF0000; }\n:::\n\n::: table .zt #tid\n| H | I |\n|---|---|\n| TT | 2 |\n:::\n\n{.q}\n> quoted\n";
        size_t pn = 0;
        uint8_t *pdf;
        apress_buf o;
        d = open_str(md, err, sizeof err);
        pdf = book_pdf(d, &pn);
        memset(&o, 0, sizeof o);
        if (pdf) pdf_ops(pdf, pn, &o);
        CHECK(d && apress_warning_count(d) == 0 && op_count(&o, "0 1 0 rg") >= 1 && op_count(&o, "0 0 1 rg") >= 1 && op_count(&o, "1 0 0 rg") >= 1,
              "R5 3.2: ::: table .zt #tid: table.zt td and #tid th, no card, no message; {.q} > quote (%d)", d ? apress_warning_count(d) : -1);
        apress_buf_free(&o);
        free(pdf);
        apress_close(d);
    }
    { /* code_theme: dark: the code blocks dark, inline code as before (the page's theme) */
        static const char md[] = "---\ncode_theme: dark\nheader: none\nfooter: none\n---\nInline `code` here.\n\n```c\nint x;\n```\n";
        int p, q, k, chip = 0, dark = 0;
        d = open_str(md, err, sizeof err);
        for (p = 0; d && p < d->npages; p++) {
            for (q = 0; q < d->pages[p].npl; q++)
                for (k = 0; k < d->pages[p].pl[q].box->nitems; k++) {
                    const apress_item *t = &d->pages[p].pl[q].box->items[k];
                    chip += t->kind == IT_RECT && t->fill == d->th->code_bg && t->fill != 0x11161CFFu;
                }
            for (k = 0; k < d->pages[p].nunder; k++) dark += d->pages[p].under[k].kind == IT_RECT && d->pages[p].under[k].fill == 0x11161CFFu;
        }
        CHECK(chip == 1 && dark >= 1, "R5 3.5: code_theme: dark: the block dark, inline code on the page's own chip (%d %d)", chip, dark);
        apress_close(d);
    }
    printf("r5 css: :root and var(), @media print / screen, @page margin boxes with counter(page), :first / :left / named pages, the four "
           "combinators, :nth-child / :not / ::marker / ::before / ::after, !important, calc(), corners and sides of their own, gradients, "
           "grid and flex, overflow: hidden, position: relative, the table, CSS <-> SVG, class names renamed to the same bytes\n");
}

/* R7: a sink of others for the fuzzer: every picture it is given read to its last byte (the sanitizers watch) */
static unsigned long fz_sum;
static void fz_fill(void *u, const apress_pt *p, int n, uint32_t c) { (void)u, (void)p, (void)c, fz_sum += (unsigned long)n; }
static void fz_stroke(void *u, const apress_pt *p, int n, float w, uint32_t c, int closed) { (void)u, (void)p, (void)w, (void)c, (void)closed, fz_sum += (unsigned long)n; }
static void fz_rect(void *u, float x, float y, float w, float h, float r, uint32_t f, uint32_t s, float sw) {
    (void)u, (void)x, (void)y, (void)w, (void)h, (void)r, (void)f, (void)s, (void)sw;
}
static void fz_image(void *u, const uint8_t *px, int iw, int ih, int stride, float x, float y, float w, float h, float r) {
    int i, j;
    (void)u, (void)x, (void)y, (void)w, (void)h, (void)r;
    for (j = 0; j < ih; j++)
        for (i = 0; i < iw * 4; i++) fz_sum += px[(size_t)j * (size_t)stride + (size_t)i];
}
static void fz_clip(void *u, float x, float y, float w, float h) { (void)u, (void)x, (void)y, (void)w, (void)h; }

/* mutated style sheets (and their books): parsed, laid out, written, no crash; R7: one in four drawn too, by our rasterizer
 * and through a sink of others */
static void fuzz_css(int iterations) {
    static const char *const T[] = {"{", "}", ";", ":", "var(--", "calc(", "@page ", "@media print{", "::before", ":nth-child(", "!important", "linear-gradient(",
                                    "url(", "\"", "'", "/*", "*/", ">", "+", "~", ",", "(", ")", "%", "-", "#", ".", "@font-face{src:url(x.ttf)}", "\\",
                                    /* R6's syntax */
                                    "radial-gradient(", "radial-gradient(circle at 30% 30%,red,blue)", "radial-gradient(ellipse closest-side at left top,red 2pt,#0000)",
                                    ";box-shadow:0 4pt 10pt rgba(0,0,0,.2),inset 1pt 1pt red;", "hsl(", "hsl(174 78% 26% / 0.2)", "hsla(1turn,50%,50%,", "rgb(1 2 3 / 50%)",
                                    ";float:left;width:20mm;", ";float:right;", ";clear:both;", ";column-count:3;column-rule:1pt dotted red;", ";column-span:all;",
                                    ";columns:2 30mm;", ";position:absolute;top:1mm;right:-2mm;z-index:-1;", ";position:absolute;bottom:0;", ";z-index:9;",
                                    ";opacity:.3;", ";text-indent:-2em;", ";text-indent:10%;", ";background:url(none.png) center/cover no-repeat;",
                                    ";background-image:url(\"x.png\");background-size:contain;background-position:right 2mm bottom;",
                                    /* R7's: @font-face sources cut, unclosed, empty; the twelve border longhands; blurs huge and none; clips nested */
                                    "@font-face{font-family:F;src:url(", "@font-face{font-family:'F';src:url('file:///", "@font-face{font-family:F;src:;}",
                                    "@font-face{font-family:F;src:local(x),url(\"a b%2.ttf\") format(;font-weight:900 100;font-style:oblique 10deg}",
                                    ";font-family:F,'G',monospace;", ";font-weight:600;font-style:italic;", ";border-top-width:thick;", ";border-left-style:dotted;",
                                    ";border-right-color:currentColor;", ";border-bottom-color:hsl(1 2% 3%/.5);", ";border-top:9pt solid red;border-radius:50%;",
                                    ";border-left-width:-3pt;", ";box-shadow:0 0 9999pt red;", ";box-shadow:0 0 0 0 red,inset 0 0 1e9pt blue;",
                                    ";box-shadow:inset 0 0 4pt 40pt #000;", ";overflow:hidden;border-radius:12pt;", ";overflow:hidden;column-count:3;",
                                    ";margin:-40pt -9pt;", "@page{margin:0}", "@page{size:20mm 10mm;margin:1mm}", ";min-height:297mm;"};
    static const char *const N[8] = {"a", "b", "c", "d", "e", "f", "g", "h"};
    char *base = css_book(N), *buf;
    size_t n0 = base ? strlen(base) : 0, cap = n0 * 2 + 1024;
    int it, refused = 0;
    char err[200];
    if (!base || !(buf = (char *)malloc(cap))) {
        free(base);
        return;
    }
    for (it = 0; it < iterations; it++) {
        size_t n = n0;
        int m, edits = 1 + (int)(rnd() % 6);
        apress_doc *d;
        memcpy(buf, base, n);
        for (m = 0; m < edits; m++) {
            size_t at = 40 + rnd() % (n > 60 ? n - 60 : 1); /* inside the sheet and the book, the frontmatter left */
            if (rnd() % 3 == 0 && n) buf[at] ^= (char)(1 + rnd() % 127);
            else {
                const char *t = T[rnd() % (sizeof T / sizeof T[0])];
                size_t len = strlen(t);
                if (n + len < cap - 1) memmove(buf + at + len, buf + at, n - at), memcpy(buf + at, t, len), n += len;
            }
        }
        d = open_md(buf, n, err, sizeof err);
        if (d) {
            uint8_t *pdf = NULL;
            size_t np;
            if (!apress_build_pdf(d, &pdf, &np)) CHECK(np > 100 && !memcmp(pdf, "%PDF", 4), "fuzz css %d: a PDF", it);
            free(pdf);
            pdf = NULL;
            { /* 1.1: its EPUB: author.css made from the mutated sheet, the container and XML checked */
                apress_epub_opts eo;
                char why[300];
                memset(&eo, 0, sizeof eo);
                eo.no_cover = it % 40 != 0, eo.embed_fonts = it % 7 == 0;
                CHECK(!apress_build_epub(d, &eo, &pdf, &np) && apress_epub_check(pdf, np, why, sizeof why) > 6, "fuzz css %d: an EPUB (%s)", it, why);
                free(pdf);
            }
            if (it % 4 == 0) {
                uint8_t *px = NULL;
                int w, h;
                apress_sink k;
                if (!apress_render_rgba(d, 0, 0.5f, &px, &w, &h)) apress_free(px);
                memset(&k, 0, sizeof k);
                k.fill = fz_fill, k.stroke = fz_stroke, k.rect = fz_rect, k.image = fz_image, k.clip = fz_clip;
                apress_render_sink(d, 0, 0.5f, &k);
            }
            apress_close(d);
        } else
            refused++;
    }
    free(buf), free(base);
    printf("fuzz css: %d mutated style sheets and their books parsed, laid out and written, one in four drawn (pixels, a sink of others): no crash "
           "(%d refused cleanly)\n", iterations, refused);
}

/* a colour font's bytes mutated: opened, its layers and pictures read, the emoji drawn, no crash */
static void fuzz_colr(int iterations) {
    static const int KIND[3] = {TF_COLR, TF_SBIX, TF_CBDT};
    size_t n[3];
    uint8_t *f[3], *g;
    int it, opened = 0, i, ng = 1 + TF_NASCII + TF_NCJK;
    for (i = 0; i < 3; i++) f[i] = tf_build_ex(&n[i], KIND[i]);
    g = f[0] && f[1] && f[2] ? (uint8_t *)malloc(n[0] + n[1] + n[2]) : NULL;
    for (it = 0; g && it < iterations; it++) { /* COLR / CPAL, sbix and CBLC / CBDT fonts in turn, a few bytes changed */
        apress_ttf *t;
        size_t sz = n[it % 3];
        int m;
        memcpy(g, f[it % 3], sz);
        for (m = 0; m < 1 + (int)(rnd() % 8); m++) g[rnd() % sz] = (uint8_t)rnd();
        t = apress_ttf_open(g, sz, 0);
        if (t) {
            apress_colr_layer L[16];
            uint8_t *px = NULL;
            int w, h, k;
            float bx, by, pp;
            opened++;
            for (k = 0; k < 9; k++) { /* glyphs 0 - 3 and the five colour glyphs */
                unsigned gid = (unsigned)(k < 4 ? k : ng + k - 4);
                apress_ttf_colr_layers(t, gid, L, 16);
                if (!apress_ttf_color_bitmap(t, gid, 1 + (int)(rnd() % 64), &px, &w, &h, &bx, &by, &pp)) free(px), px = NULL;
            }
            apress_ttf_close(t);
        }
    }
    for (i = 0; i < 3; i++) free(f[i]);
    free(g);
    printf("fuzz colr: %d mutated colour fonts (COLR / CPAL, sbix, CBLC / CBDT): %d opened, their layers and pictures read, no crash\n",
           iterations, opened);
}
