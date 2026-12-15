/*
 * apress_studio.c - acuens-press-studio: a book and its pages side by side, live.
 *
 *   acuens-press-studio [book.md] [--light | --dark] [--frames N]
 *   acuens-press-studio --snapshot DIR [book.md] [--scale S]   studio-light.png, studio-dark.png
 *   acuens-press-studio --selftest [book.md] | --version
 *
 * Drawn by acuens/ui (pinned in deps.lock): a title bar of its own (the book, its pages and
 * the time of the last layout, zoom, one or two pages a row, the theme, Export PDF, the
 * window's buttons), the contents on the left (a click scrolls to the chapter), the pages in
 * the middle with their shadows. Every page is the engine's vector stream (apress_sink) made
 * into acuens/ui's display list (aui_cmd_list: paths, rectangles, images) and rasterized by
 * aui_raster at the screen's own resolution, then kept until the zoom, the theme or the book
 * changes. The book's file is checked twice a second (nothing else runs while idle); a save
 * lays it out again at the page that was shown. Drop a .md on the window to open it.
 *
 * Keys: PgUp / PgDn, Home / End, Ctrl+E export, Ctrl+0 fit the width, Ctrl+= / Ctrl+- zoom,
 * Ctrl+wheel zoom, T theme, B the contents, D one or two pages.
 */
#include "acuens_ui.h"
#include "aui_internal.h" /* the wheel, the buttons and the modifiers of the frame */
#include "apress_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_CACHE 8
#define GAP 22.0f

typedef struct pcache {
    int page;
    float scale;        /* device pixels per point */
    int theme;
    uint8_t *px;
    int w, h;
    uint32_t gen;
} pcache;

static struct studio {
    aui_ctx *ctx;
    apress_doc *doc;
    char path[1024];
    int64_t mtime;
    double next_check;
    char status[300];
    int dark, two_up, sidebar, snapshot;
    float zoom, scroll, target;    /* zoom: points to logical units; scroll: logical, from the top */
    int fit;
    double layout_ms;
    pcache cache[MAX_CACHE];
    uint32_t gen;
    int pending;                   /* pages still to draw */
    aui_cmd_list cl;
} S;

static const char WELCOME[] =
    "---\ntitle: Acuens Press Studio\nsubtitle: 书稿与页面，并排实时\n---\n\n"
    "# 欢迎 Welcome\n\n把一份 `.md` 书稿拖进窗口，或在命令行写上它的路径。保存书稿，页面在二十毫秒内重新排好，停在原来那一页。"
    "Drop a Markdown+ book on this window, or name it on the command line. Save it and the pages follow.\n\n"
    "::: tip 快捷键 Keys\nPgUp / PgDn 翻页，Ctrl+E 导出 PDF，Ctrl+0 适配宽度，Ctrl+滚轮缩放，T 主题，B 目录，D 单双页。\n:::\n\n"
    "$$\nE = mc^2, \\qquad \\int_0^1 x^2 \\, dx = \\frac{1}{3}\n$$\n";

/* ---------------------------------------------------------------- the book */

APRESS_COLD static void say(const char *msg) {
    snprintf(S.status, sizeof S.status, "%s", msg);
}

APRESS_COLD static void cache_clear(void) {
    int i;
    for (i = 0; i < MAX_CACHE; i++) {
        free(S.cache[i].px);
        memset(&S.cache[i], 0, sizeof S.cache[i]);
        S.cache[i].page = -1;
    }
}

/* lays the book out again (the file when there is one); keeps the page shown */
APRESS_COLD static int load(const char *path) {
    apress_options o;
    apress_doc *d;
    char err[300];
    double t0 = apress_os_now();
    int keep_page = -1;
    memset(&o, 0, sizeof o);
    o.theme = S.dark ? "dark" : NULL;
    d = path && path[0] ? apress_open_file(path, &o, err, sizeof err) : apress_open_memory(WELCOME, sizeof WELCOME - 1, &o, err, sizeof err);
    if (!d) {
        char msg[400];
        snprintf(msg, sizeof msg, "无法排版 %s：%s", path ? path : "", err);
        say(msg);
        return -1;
    }
    if (S.doc && (!path || !strcmp(path, S.path))) {
        float pw, ph;
        apress_page_size(S.doc, 0, &pw, &ph);
        keep_page = (int)(S.scroll / (ph * S.zoom + GAP) + 0.5f);
    }
    apress_close(S.doc);
    S.doc = d;
    S.layout_ms = (apress_os_now() - t0) * 1000.0;
    if (path && path != S.path) snprintf(S.path, sizeof S.path, "%s", path);
    if (!path) S.path[0] = 0;
    S.mtime = S.path[0] ? apress_os_mtime(S.path) : 0;
    cache_clear();
    S.gen++;
    if (keep_page >= 0) {
        float pw, ph;
        apress_page_size(d, 0, &pw, &ph);
        if (keep_page >= apress_page_count(d)) keep_page = apress_page_count(d) - 1;
        S.scroll = S.target = (float)keep_page * (ph * S.zoom + GAP);
    } else
        S.scroll = S.target = 0;
    {
        char msg[300];
        snprintf(msg, sizeof msg, "%d 页 · 排版 %.1f ms · %d 条提示", apress_page_count(d), S.layout_ms, apress_warning_count(d));
        say(msg);
    }
    return 0;
}

APRESS_COLD static void export_pdf(void) {
    char out[1100], msg[1300];
    size_t n = strlen(S.path);
    uint8_t *pdf = NULL;
    size_t size = 0;
    if (!S.doc) return;
    if (n > 3 && (!strcmp(S.path + n - 3, ".md") || !strcmp(S.path + n - 3, ".MD"))) snprintf(out, sizeof out, "%.*s.pdf", (int)(n - 3), S.path);
    else if (n) snprintf(out, sizeof out, "%s.pdf", S.path);
    else snprintf(out, sizeof out, "acuens-press.pdf");
    if (apress_build_pdf(S.doc, &pdf, &size) || apress_os_write(out, pdf, size)) snprintf(msg, sizeof msg, "导出失败：%s", out);
    else snprintf(msg, sizeof msg, "已导出 %s · %d 页 · %lu KB", out, apress_page_count(S.doc), (unsigned long)(size + 1023) / 1024);
    if (pdf) apress_free(pdf);
    say(msg);
}

/* ---------------------------------------------------------------- pages through acuens/ui */

static void k_fill(void *u, const apress_pt *pts, int n, uint32_t c) {
    aui_cmd_add_path((aui_cmd_list *)u, (const aui_vec2 *)(const void *)pts, (uint32_t)n, 0, c, AUI_PATH_FILL | AUI_PATH_CLOSED);
}

static void k_stroke(void *u, const apress_pt *pts, int n, float w, uint32_t c, int closed) {
    aui_cmd_add_path((aui_cmd_list *)u, (const aui_vec2 *)(const void *)pts, (uint32_t)n, w, c,
                     AUI_PATH_STROKE | (closed ? AUI_PATH_CLOSED : 0));
}

static void k_rect(void *u, float x, float y, float w, float h, float r, uint32_t fill, uint32_t stroke, float sw) {
    aui_cmd_rect c;
    memset(&c, 0, sizeof c);
    c.x = x, c.y = y, c.w = w, c.h = h;
    c.r[0] = c.r[1] = c.r[2] = c.r[3] = r;
    c.fill = fill;
    if (fill & 255) aui_cmd_add_rect((aui_cmd_list *)u, &c);
    if ((stroke & 255) && sw > 0) { /* acuens/ui strokes inside the rectangle, PDF on its edge */
        c.x -= sw / 2, c.y -= sw / 2, c.w += sw, c.h += sw;
        c.r[0] = c.r[1] = c.r[2] = c.r[3] = r > 0 ? r + sw / 2 : 0;
        c.fill = 0;
        c.stroke = stroke;
        c.stroke_w = sw;
        aui_cmd_add_rect((aui_cmd_list *)u, &c);
    }
}

static void k_image(void *u, const uint8_t *rgba, int iw, int ih, int stride, float x, float y, float w, float h, float r) {
    aui_cmd_image im;
    memset(&im, 0, sizeof im);
    im.x = x, im.y = y, im.w = w, im.h = h;
    im.sw = (float)iw, im.sh = (float)ih;
    im.pixels = rgba;
    im.img_w = iw, im.img_h = ih, im.stride = stride;
    im.gen = (uint32_t)(size_t)rgba;
    im.radius = r;
    im.tint = 0xFFFFFFFFu;
    im.filter = AUI_FILTER_BILINEAR;
    aui_cmd_add_image((aui_cmd_list *)u, &im);
}

static void k_clip(void *u, float x, float y, float w, float h) {
    aui_irect c;
    c.x = (int32_t)x, c.y = (int32_t)y;
    c.w = w > 0 ? (int32_t)(w + 0.999f) : 0x7FFFFFF;
    c.h = h > 0 ? (int32_t)(h + 0.999f) : 0x7FFFFFF;
    if (w <= 0) c.x = c.y = 0;
    aui_cmd_add_clip((aui_cmd_list *)u, c);
}

/* page p at scale device pixels per point: RGBA8, acuens/ui's display list and raster */
APRESS_COLD static uint8_t *draw_page(int p, float scale, int *ow, int *oh) {
    apress_sink k;
    aui_target t;
    aui_irect all;
    float pw, ph;
    int w, h, i;
    uint8_t *px;
    uint32_t bg;
    apress_page_size(S.doc, p, &pw, &ph);
    w = (int)(pw * scale); /* as apress_render_rgba: every pixel inside the page */
    h = (int)(ph * scale);
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (w < 1 || h < 1 || (size_t)w * (size_t)h > ((size_t)64 << 20)) return NULL;
    px = (uint8_t *)malloc((size_t)w * (size_t)h * 4);
    if (!px) return NULL;
    bg = S.doc->th->page;
    for (i = 0; i < w * h; i++) {
        px[i * 4] = (uint8_t)(bg >> 24);
        px[i * 4 + 1] = (uint8_t)(bg >> 16);
        px[i * 4 + 2] = (uint8_t)(bg >> 8);
        px[i * 4 + 3] = 255;
    }
    aui_cmd_reset(&S.cl);
    memset(&k, 0, sizeof k);
    k.user = &S.cl;
    k.fill = k_fill;
    k.stroke = k_stroke;
    k.rect = k_rect;
    k.image = k_image;
    k.clip = k_clip;
    apress_render_sink(S.doc, p, scale, &k);
    t.pixels = px;
    t.w = w;
    t.h = h;
    t.stride = w * 4;
    t.format = AUI_PIX_RGBA8;
    all.x = all.y = 0;
    all.w = w;
    all.h = h;
    aui_raster(&t, &S.cl, NULL, all);
    *ow = w;
    *oh = h;
    return px;
}

/* the cached bitmap of page p at this scale, drawn now if the frame still has time */
APRESS_COLD static pcache *page_bitmap(int p, float scale, int *budget) {
    int i, oldest = 0;
    for (i = 0; i < MAX_CACHE; i++)
        if (S.cache[i].px && S.cache[i].page == p && S.cache[i].scale == scale && S.cache[i].theme == S.dark) return &S.cache[i];
    if (*budget <= 0) {
        S.pending++;
        return NULL;
    }
    (*budget)--;
    for (i = 0; i < MAX_CACHE; i++) {
        if (!S.cache[i].px) {
            oldest = i;
            break;
        }
        if (S.cache[i].gen < S.cache[oldest].gen) oldest = i;
    }
    free(S.cache[oldest].px);
    S.cache[oldest].px = draw_page(p, scale, &S.cache[oldest].w, &S.cache[oldest].h);
    S.cache[oldest].page = p;
    S.cache[oldest].scale = scale;
    S.cache[oldest].theme = S.dark;
    S.cache[oldest].gen = ++S.gen;
    return S.cache[oldest].px ? &S.cache[oldest] : NULL;
}

/* ---------------------------------------------------------------- the frame */

APRESS_COLD static float fit_zoom(float view_w) {
    float pw, ph, z;
    apress_page_size(S.doc, 0, &pw, &ph);
    z = (view_w - 64) / (S.two_up ? 2 * pw + GAP : pw);
    return z < 0.2f ? 0.2f : z > 4 ? 4 : z;
}

APRESS_COLD static void set_zoom(float z, float view_h) {
    float pw, ph, page;
    if (z < 0.2f) z = 0.2f;
    if (z > 4) z = 4;
    apress_page_size(S.doc, 0, &pw, &ph);
    /* keep the page in the middle of the view where it was */
    page = (S.scroll + view_h / 2) / (ph * S.zoom + GAP);
    S.zoom = z;
    S.scroll = S.target = page * (ph * z + GAP) - view_h / 2;
    if (S.scroll < 0) S.scroll = S.target = 0;
}

APRESS_COLD static void topbar(aui_ctx *ctx, aui_rect bar, float view_w, float view_h) {
    const aui_theme *t = aui_theme_get(ctx);
    aui_rect r = bar, b;
    char info[400], zoom[16];
    apress_stats st;
    apress_get_stats(S.doc, &st);
    aui_draw_rect(ctx, bar, 0, t->canvas, 0, 0);
    aui_window_drag_rect(ctx, bar);
    aui_window_controls(ctx, &r);
    aui_draw_line(ctx, bar.x, bar.y + bar.h - .5f, bar.x + bar.w, bar.y + bar.h - .5f, 1, t->line);
    r.x += 16;
    r.w -= 24;
    r = aui_inset(r, 0, 9);
    b = aui_cut_left(&r, aui_text_width(ctx, "Acuens", -1, 17, 0) + 4);
    aui_text_box(ctx, b, "Acuens", 17, t->ink, 0);
    b = aui_cut_left(&r, aui_text_width(ctx, "/ press", -1, 17, 0) + 18);
    aui_text_box(ctx, b, "/ press", 17, t->accent, 0);
    /* the right: export, theme, one / two pages, zoom */
    b = aui_cut_right(&r, aui_button_width(ctx, "Export PDF"));
    if (aui_button(ctx, b, "Export PDF", AUI_BTN_PRIMARY, !S.doc)) export_pdf();
    aui_tooltip(ctx, b, "导出矢量 PDF，写在书稿旁边\tCtrl+E");
    aui_cut_right(&r, 8);
    b = aui_cut_right(&r, 32);
    if (aui_icon_button(ctx, b, S.dark ? AUI_ICON_SUN : AUI_ICON_MOON, "theme", AUI_BTN_SUBTLE, 0, 0)) {
        S.dark = !S.dark;
        aui_theme_set_dark(ctx, S.dark);
        load(S.path[0] ? S.path : NULL);
    }
    aui_tooltip(ctx, b, S.dark ? "暖纸主题\tT" : "墨黑主题\tT");
    aui_cut_right(&r, 6);
    {
        static const char *const VIEWS[2] = {"单页", "双页"};
        int v = S.two_up;
        b = aui_cut_right(&r, aui_tabs_width(ctx, VIEWS, 2));
        if (aui_tabs(ctx, b, VIEWS, 2, &v) && v != S.two_up) {
            S.two_up = v;
            if (S.fit) S.zoom = fit_zoom(view_w);
        }
        aui_tooltip(ctx, b, "一行一页或两页\tD");
    }
    aui_cut_right(&r, 10);
    b = aui_cut_right(&r, aui_button_width(ctx, "Fit"));
    if (aui_button(ctx, b, "Fit", S.fit ? AUI_BTN_SECONDARY : AUI_BTN_SUBTLE, 0)) {
        S.fit = 1;
        set_zoom(fit_zoom(view_w), view_h);
    }
    aui_tooltip(ctx, b, "适配宽度\tCtrl+0");
    b = aui_cut_right(&r, 30);
    if (aui_icon_button(ctx, b, AUI_ICON_PLUS, "zoom+", AUI_BTN_SUBTLE, 0, 0)) {
        S.fit = 0;
        set_zoom(S.zoom * 1.25f, view_h);
    }
    snprintf(zoom, sizeof zoom, "%d%%", (int)(S.zoom * 100 + 0.5f));
    b = aui_cut_right(&r, aui_button_width(ctx, "100%") + 4);
    if (aui_button(ctx, b, zoom, AUI_BTN_SUBTLE, 0)) {
        S.fit = 0;
        set_zoom(1, view_h);
    }
    aui_tooltip(ctx, b, "实际大小（1 pt = 1 px）");
    b = aui_cut_right(&r, 30);
    if (aui_icon_button(ctx, b, AUI_ICON_MINUS, "zoom-", AUI_BTN_SUBTLE, 0, 0)) {
        S.fit = 0;
        set_zoom(S.zoom / 1.25f, view_h);
    }
    aui_cut_right(&r, 14);
    snprintf(info, sizeof info, "%d 页 · %.1f ms", st.pages, S.layout_ms);
    b = aui_cut_right(&r, aui_badge_width(ctx, info, AUI_TEXT_TNUM));
    aui_badge(ctx, aui_inset(b, 0, 4), info, AUI_TONE_ACCENT, AUI_TEXT_TNUM);
    aui_cut_right(&r, 12);
    aui_text_box(ctx, r, st.title[0] ? st.title : "未命名书稿", 14, t->ink2, AUI_TEXT_ELLIPSIS);
}

APRESS_COLD static void contents(aui_ctx *ctx, aui_rect r, float view_h) {
    const aui_theme *t = aui_theme_get(ctx);
    int i, n = apress_toc_count(S.doc);
    float y = r.y + 12;
    aui_rect b;
    aui_draw_rect(ctx, r, 0, t->canvas, 0, 0);
    aui_draw_line(ctx, r.x + r.w - .5f, r.y, r.x + r.w - .5f, r.y + r.h, 1, t->line);
    b.x = r.x + 16, b.y = y, b.w = r.w - 32, b.h = 22;
    aui_text_box(ctx, b, "目录 Contents", 13, t->muted, 0);
    y += 30;
    aui_push_clip(ctx, r);
    for (i = 0; i < n && y < r.y + r.h; i++) {
        const apress_toc_entry *e = apress_toc_get(S.doc, i);
        char id[64];
        aui_rect it;
        it.x = r.x + 8 + (float)(e->level - 1) * 14;
        it.y = y;
        it.w = r.w - 16 - (float)(e->level - 1) * 14;
        it.h = 28;
        snprintf(id, sizeof id, "##toc%d", i);
        if (aui_mouse_in(ctx, it)) aui_draw_rect(ctx, it, 6, t->hover, 0, 0);
        if (aui_mouse_in(ctx, it) && ctx->pressed[AUI_MOUSE_LEFT]) {
            float pw, ph;
            apress_page_size(S.doc, 0, &pw, &ph);
            S.target = (float)(S.two_up ? e->page / 2 : e->page) * (ph * S.zoom + GAP) + e->y * S.zoom - 12;
            if (S.target < 0) S.target = 0;
        }
        {
            aui_rect tx = aui_inset(it, 8, 0);
            char num[16];
            snprintf(num, sizeof num, "%d", e->page + 1);
            aui_rect pr = aui_cut_right(&tx, 30);
            aui_text_box(ctx, tx, e->title, e->level == 1 ? 13.5f : 12.5f, e->level == 1 ? t->ink : t->ink2, AUI_TEXT_ELLIPSIS);
            aui_text_box(ctx, pr, num, 12, t->muted, AUI_TEXT_RIGHT | AUI_TEXT_TNUM);
        }
        (void)id;
        y += 30;
    }
    aui_pop_clip(ctx);
    (void)view_h;
}

/* the pages: their places, their shadows and their bitmaps; returns the content height */
APRESS_COLD static float canvas(aui_ctx *ctx, aui_rect view) {
    const aui_theme *t = aui_theme_get(ctx);
    float pw, ph, zoom = S.zoom, scale = aui_scale(ctx) * S.zoom, total, x0, rowh;
    int n = apress_page_count(S.doc), per = S.two_up ? 2 : 1, rows, row, budget = S.snapshot ? 64 : 2;
    apress_page_size(S.doc, 0, &pw, &ph);
    rowh = ph * zoom + GAP;
    rows = (n + per - 1) / per;
    total = (float)rows * rowh + GAP;
    x0 = view.x + (view.w - (pw * zoom * (float)per + GAP * (float)(per - 1))) / 2;
    if (x0 < view.x + 12) x0 = view.x + 12;
    aui_draw_rect(ctx, view, 0, t->page, 0, 0);
    aui_push_clip(ctx, view);
    S.pending = 0;
    for (row = 0; row < rows; row++) {
        float y = view.y + GAP + (float)row * rowh - S.scroll;
        int c;
        if (y + ph * zoom < view.y - 200 || y > view.y + view.h + 200) continue;
        for (c = 0; c < per && row * per + c < n; c++) {
            int p = row * per + c;
            aui_rect pr, sh;
            pcache *pc;
            pr.x = x0 + (float)c * (pw * zoom + GAP);
            pr.y = y;
            pr.w = pw * zoom;
            pr.h = ph * zoom;
            /* a soft shadow: three widening layers */
            sh = aui_inset(pr, -1, -1);
            sh.y += 2;
            aui_draw_rect(ctx, aui_inset(sh, -4, -3), 8, AUI_ALPHA(0x000000FFu, t->dark ? 60 : 10), 0, 0);
            aui_draw_rect(ctx, aui_inset(sh, -2, -1), 6, AUI_ALPHA(0x000000FFu, t->dark ? 80 : 18), 0, 0);
            aui_draw_rect(ctx, sh, 3, AUI_ALPHA(0x000000FFu, t->dark ? 120 : 30), 0, 0);
            pc = (y + ph * zoom >= view.y && y <= view.y + view.h) ? page_bitmap(p, scale, &budget) : NULL;
            if (pc) {
                aui_image img;
                aui_rect src;
                img.pixels = pc->px;
                img.w = pc->w;
                img.h = pc->h;
                img.stride = pc->w * 4;
                img.gen = pc->gen;
                src.x = src.y = 0;
                src.w = (float)pc->w;
                src.h = (float)pc->h;
                aui_draw_image(ctx, pr, src, &img, AUI_FILTER_BILINEAR, 0, 0xFFFFFFFFu, 0);
            } else
                aui_draw_rect(ctx, pr, 0, S.doc->th->page, t->line, 1);
        }
    }
    aui_pop_clip(ctx);
    if (S.pending) aui_request_frame(ctx, 0);
    return total;
}

static void frame(aui_ctx *ctx, void *user) {
    const aui_theme *t = aui_theme_get(ctx);
    aui_vec2 size = aui_size(ctx);
    aui_rect all, bar, body, side, view, status;
    const char *const *dropped;
    float total, maxs, k = aui_scale(ctx);
    int nd;
    (void)user;
    all.x = all.y = 0;
    all.w = size.x;
    all.h = size.y;
    aui_draw_rect(ctx, all, 0, t->page, 0, 0);
    bar = aui_cut_top(&all, 50);
    status = aui_cut_bottom(&all, 26);
    body = all;
    side = S.sidebar ? aui_cut_left(&body, 250) : aui_cut_left(&body, 0);
    view = body;
    if (S.fit) {
        float z = fit_zoom(view.w);
        if (z != S.zoom) set_zoom(z, view.h);
    }
    topbar(ctx, bar, view.w, view.h);
    if (S.sidebar) contents(ctx, side, view.h);
    total = canvas(ctx, view);
    /* the status line */
    aui_draw_rect(ctx, status, 0, t->canvas, 0, 0);
    aui_draw_line(ctx, status.x, status.y + .5f, status.x + status.w, status.y + .5f, 1, t->line);
    {
        aui_rect s = aui_inset(status, 14, 0), b;
        b = aui_cut_left(&s, 26);
        if (aui_icon_button(ctx, b, AUI_ICON_SIDEBAR, "side", AUI_BTN_SUBTLE, 0, S.sidebar)) S.sidebar = !S.sidebar;
        aui_tooltip(ctx, b, "目录\tB");
        aui_cut_left(&s, 8);
        b = aui_cut_right(&s, s.w * 0.45f);
        aui_text_box(ctx, b, S.status, 12, t->muted, AUI_TEXT_RIGHT | AUI_TEXT_ELLIPSIS);
        aui_text_box(ctx, s, S.path[0] ? S.path : "内置欢迎页 · 拖入 .md 书稿打开", 12, t->muted, AUI_TEXT_ELLIPSIS | AUI_TEXT_MONO);
    }
    /* input: the wheel scrolls (Ctrl: zooms), keys turn pages */
    if (!ctx->blocked && aui_mouse_in(ctx, view) && ctx->wheel_y != 0) {
        if (ctx->mods & AUI_MOD_CTRL) {
            S.fit = 0;
            set_zoom(S.zoom * (ctx->wheel_y > 0 ? 1.1f : 1 / 1.1f), view.h);
        } else
            S.target -= ctx->wheel_y * 90;
    }
    {
        float pw, ph, page;
        apress_page_size(S.doc, 0, &pw, &ph);
        page = ph * S.zoom + GAP;
        if (aui_key_pressed(ctx, AUI_KEY_PAGEDOWN, 0) || aui_key_pressed(ctx, AUI_KEY_SPACE, 0)) S.target += page;
        if (aui_key_pressed(ctx, AUI_KEY_PAGEUP, 0)) S.target -= page;
        if (aui_key_pressed(ctx, AUI_KEY_DOWN, 0)) S.target += 60;
        if (aui_key_pressed(ctx, AUI_KEY_UP, 0)) S.target -= 60;
        if (aui_key_pressed(ctx, AUI_KEY_HOME, 0)) S.target = 0;
        if (aui_key_pressed(ctx, AUI_KEY_END, 0)) S.target = 1e9f;
        if (aui_key_pressed(ctx, AUI_KEY_E, AUI_MOD_CTRL)) export_pdf();
        if (aui_key_pressed(ctx, AUI_KEY_0, AUI_MOD_CTRL)) {
            S.fit = 1;
            set_zoom(fit_zoom(view.w), view.h);
        }
        if (aui_key_pressed(ctx, AUI_KEY_PLUS, AUI_MOD_CTRL)) S.fit = 0, set_zoom(S.zoom * 1.25f, view.h);
        if (aui_key_pressed(ctx, AUI_KEY_MINUS, AUI_MOD_CTRL)) S.fit = 0, set_zoom(S.zoom / 1.25f, view.h);
        if (aui_key_pressed(ctx, AUI_KEY_T, 0)) {
            S.dark = !S.dark;
            aui_theme_set_dark(ctx, S.dark);
            load(S.path[0] ? S.path : NULL);
        }
        if (aui_key_pressed(ctx, AUI_KEY_B, 0)) S.sidebar = !S.sidebar;
        if (aui_key_pressed(ctx, AUI_KEY_D, 0)) S.two_up = !S.two_up;
    }
    maxs = total - view.h;
    if (maxs < 0) maxs = 0;
    if (S.target > maxs) S.target = maxs;
    if (S.target < 0) S.target = 0;
    if (S.snapshot) S.scroll = S.target;
    if (S.scroll != S.target) { /* smooth: a third of the way each frame */
        float dlt = S.target - S.scroll;
        S.scroll = apress_fabsf(dlt) < 0.5f / k ? S.target : S.scroll + dlt * 0.35f;
        aui_request_frame(ctx, 1.0 / 60.0);
    }
    /* a dropped book */
    nd = aui_dropped(ctx, &dropped);
    if (nd > 0) load(dropped[0]);
    /* hot reload: the file's time, twice a second */
    if (S.path[0] && !S.snapshot) {
        double now = aui_time();
        if (now >= S.next_check) {
            int64_t m = apress_os_mtime(S.path);
            S.next_check = now + 0.5;
            if (m != S.mtime && m != -1) {
                double t0 = apress_os_now();
                if (!load(S.path)) {
                    char msg[300];
                    snprintf(msg, sizeof msg, "已重新排版 · %d 页 · %.1f ms", apress_page_count(S.doc), (apress_os_now() - t0) * 1000.0);
                    say(msg);
                }
            }
        }
        aui_request_frame(ctx, S.next_check - now > 0 ? S.next_check - now : 0.5);
    }
}

/* ---------------------------------------------------------------- headless */

APRESS_COLD static int render_to(const char *path, int w, int h, float scale) {
    uint8_t *px = (uint8_t *)calloc((size_t)w * (size_t)h, 4);
    aui_target tg;
    aui_irect rects[32];
    apress_buf png;
    int i, rc;
    if (!px) return -1;
    tg.pixels = px;
    tg.w = w;
    tg.h = h;
    tg.stride = w * 4;
    tg.format = AUI_PIX_RGBA8;
    aui_invalidate_all(S.ctx);
    for (i = 0; i < 4; i++) {
        aui_begin(S.ctx, w, h, scale, 100.0 + i);
        frame(S.ctx, NULL);
        aui_end(S.ctx);
        aui_render(S.ctx, &tg, rects, 32);
    }
    memset(&png, 0, sizeof png);
    rc = apress_png_encode(px, w, h, w * 4, 0, &png) || apress_os_write(path, png.p, png.n) ? -1 : 0;
    if (!rc) printf("snapshot %s  %d x %d  %lu bytes\n", path, w, h, (unsigned long)png.n);
    apress_buf_free(&png);
    free(px);
    return rc;
}

APRESS_COLD static int snapshot(const char *dir, float scale) {
    char path[1200];
    int w = (int)(1280 * scale + .5f), h = (int)(800 * scale + .5f), i;
    if (apress_os_mkdir(dir)) {
        fprintf(stderr, "acuens-press-studio: cannot create %s\n", dir);
        return 1;
    }
    S.snapshot = 1;
    for (i = 0; i < 2; i++) {
        S.dark = i == 1;
        aui_theme_set_dark(S.ctx, S.dark);
        if (load(S.path[0] ? S.path : NULL)) return 1;
        /* two pages a row, fitted to the width; the second row (text, a table) when there is one */
        S.two_up = 1;
        S.fit = 1;
        S.zoom = fit_zoom(1280 - 250);
        S.scroll = S.target = 0;
        if (apress_page_count(S.doc) > 2) {
            float pw, ph;
            apress_page_size(S.doc, 0, &pw, &ph);
            S.scroll = S.target = ph * S.zoom + GAP;
        }
        snprintf(path, sizeof path, "%s/%s", dir, i ? "studio-dark.png" : "studio-light.png");
        if (render_to(path, w, h, scale)) {
            fprintf(stderr, "acuens-press-studio: cannot write %s\n", path);
            return 1;
        }
    }
    return 0;
}

/* the two rasterizers, acuens/ui's and the engine's, on the same page; reload; export */
APRESS_COLD static int selftest(void) {
    int fails = 0, w1 = 0, h1 = 0, w2 = 0, h2 = 0, i, n, diff = 0;
    uint8_t *a, *b = NULL;
    double sum = 0;
    char tmp[1100], msg[200];
#define CHECK(c, what)                                                     \
    do {                                                                   \
        if (!(c)) {                                                        \
            fprintf(stderr, "acuens-press-studio --selftest: FAIL %s\n", what); \
            fails++;                                                       \
        }                                                                  \
    } while (0)
    CHECK(load(S.path[0] ? S.path : NULL) == 0, "the book lays out");
    if (fails) return 1;
    n = apress_page_count(S.doc);
    CHECK(n >= 1, "pages");
    a = draw_page(n > 2 ? 2 : 0, 1.5f, &w1, &h1);
    CHECK(a != NULL, "acuens/ui draws a page");
    CHECK(!apress_render_rgba(S.doc, n > 2 ? 2 : 0, 1.5f, &b, &w2, &h2), "the engine draws the page");
    if (a && b && w1 == w2 && h1 == h2) {
        for (i = 0; i < w1 * h1 * 4; i++) {
            int d = a[i] - b[i];
            if (d < 0) d = -d;
            sum += d;
            if (d > 96) diff++;
        }
        sum /= (double)w1 * h1 * 4;
        snprintf(msg, sizeof msg, "the rasterizers differ by %.2f on average, %.2f %% of samples by more than 96", sum,
                 100.0 * diff / ((double)w1 * h1 * 4));
        printf("acuens-press-studio --selftest: %s\n", msg);
        CHECK(sum < 4.0 && diff < w1 * h1 * 4 / 100, "acuens/ui's and the engine's pages agree");
    } else
        CHECK(0, "the two rasterizers make pages of one size");
    free(a);
    apress_free(b);
    /* hot reload: a book written, read, changed */
    snprintf(tmp, sizeof tmp, "%s", "acuens-press-studio-selftest.md");
    CHECK(!apress_os_write(tmp, "# One\n\nfirst\n", 13), "write a book");
    CHECK(!load(tmp) && apress_toc_count(S.doc) == 1, "open it");
    CHECK(!apress_os_write(tmp, "# One\n\n# Two\n\nsecond\n", 21), "change it");
    S.mtime = -2; /* as a newer time would */
    CHECK(apress_os_mtime(tmp) != S.mtime, "the change is seen");
    CHECK(!load(tmp) && apress_toc_count(S.doc) == 2, "the reload follows it");
    export_pdf();
    {
        uint8_t *p;
        size_t sz;
        CHECK(!apress_os_read("acuens-press-studio-selftest.pdf", &p, &sz, 1 << 24) && sz > 500 && !memcmp(p, "%PDF-1.7", 8), "export PDF");
        free(p);
    }
    remove(tmp);
    remove("acuens-press-studio-selftest.pdf");
    if (!fails) printf("acuens-press-studio --selftest: PASS (pages through aui_cmd_list and aui_raster, hot reload, export)\n");
#undef CHECK
    return fails ? 1 : 0;
}

/* ---------------------------------------------------------------- main */

static int usage(void) {
    fprintf(stderr, "usage: acuens-press-studio [book.md] [--light | --dark] [--frames N]\n"
                    "       acuens-press-studio --snapshot DIR [book.md] [--scale S] | --selftest [book.md] | --version\n");
    return 2;
}

int main(int argc, char **argv) {
    aui_app app;
    const char *snap = NULL, *file = NULL;
    float scale = 1.5f;
    int i, mode = 0, frames = 0, rc = 0;
    aui_main_args(&argc, &argv);
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--snapshot") && i + 1 < argc) {
            mode = 1;
            snap = argv[++i];
        } else if (!strcmp(argv[i], "--selftest")) mode = 2;
        else if (!strcmp(argv[i], "--scale") && i + 1 < argc) scale = (float)atof(argv[++i]);
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--light")) S.dark = 0;
        else if (!strcmp(argv[i], "--dark")) S.dark = 1;
        else if (!strcmp(argv[i], "--version")) {
            printf("acuens-press-studio %s (Acuens UI %s)\n", APRESS_VERSION, AUI_VERSION);
            return 0;
        } else if (argv[i][0] != '-' && !file) file = argv[i];
        else return usage();
    }
    if (!(scale >= 1 && scale <= 3)) scale = 1.5f;
    if (frames < 0) return usage();
    S.ctx = aui_create();
    if (!S.ctx) return 1;
    aui_cmd_init(&S.cl);
    cache_clear();
    S.sidebar = 1;
    S.fit = 1;
    S.zoom = 1;
    aui_font_autodetect(S.ctx);
    aui_theme_set_dark(S.ctx, S.dark);
    if (file) snprintf(S.path, sizeof S.path, "%s", file);
    if (mode == 1) rc = snapshot(snap, scale);
    else if (mode == 2) rc = selftest();
    else {
        load(file);
        memset(&app, 0, sizeof app);
        app.title = "Acuens / press — 出版预览台";
        app.width = 1280;
        app.height = 800;
        app.frame = frame;
        app.exit_after_frames = frames;
        rc = aui_run(S.ctx, &app);
    }
    cache_clear();
    aui_cmd_free(&S.cl);
    apress_close(S.doc);
    aui_destroy(S.ctx);
    return rc;
}
