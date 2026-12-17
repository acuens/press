/*
 * apress_render.c - one Page Display Tree, three outputs:
 *
 *   PDF      apress_pdf: rectangles, lines, Bezier paths and text runs stay vectors and text;
 *            fonts and images are registered when first drawn; headings become the outline
 *            tree, [links](#anchor) and the contents become /Link annotations.
 *   a sink   the same page as primitives in pixels: curves flattened to a quarter pixel,
 *            every glyph an outline (slanted for italic, stroked for bold, as in the PDF);
 *            the studio turns them into acuens/ui's display list.
 *   pixels   the engine's own sink: an anti-aliased scanline rasterizer (signed areas
 *            accumulated per cell, non-zero winding), round joins and caps, bilinear images,
 *            in strips of 64 rows; PNG through apress_png_encode.
 *
 * And apress_selftest: the engine's checks on built-in inputs.
 */
#include "apress_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------------- walking a page */

typedef void (*item_fn)(void *ctx, const apress_item *it, float dx, float dy);

APRESS_COLD static void walk_page(apress_doc *d, int pg, item_fn fn, void *ctx) {
    static const apress_item UN = {IT_UNCLIP, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, {{0, 0, 0}}};
    const apress_page *p = &d->pages[pg];
    int i, k, z, q, stack[AP_MAX_NEST], ns = 0;
    for (i = 0; i < p->nunder; i++) fn(ctx, &p->under[i], 0, 0);
    for (i = 0; i < p->npl; i++) {
        const apress_place *pl = &p->pl[i];
        int want[AP_MAX_NEST], nw = 0;
        for (z = 0; z < pl->box->nframes && p->nclips; z++) /* R7: within the clips of its overflow: hidden frames */
            for (q = 0; q < p->nclips; q++)
                if (p->clipk[q] == pl->box->frames[z]) {
                    want[nw++] = q;
                    break;
                }
        for (k = 0; k < ns && k < nw && stack[k] == want[k]; k++) {}
        for (; ns > k; ns--) fn(ctx, &UN, 0, 0);
        for (; k < nw; k++) fn(ctx, &p->clips[stack[ns++] = want[k]], 0, 0);
        for (k = 0; k < pl->box->nitems; k++) fn(ctx, &pl->box->items[k], pl->x, pl->y);
    }
    for (; ns > 0; ns--) fn(ctx, &UN, 0, 0);
    for (i = 0; i < p->nover; i++) fn(ctx, &p->over[i], 0, 0);
}

/* ---------------------------------------------------------------- PDF */

typedef struct pctx {
    apress_doc *d;
    apress_pdf *pdf;
    int round;
} pctx;

APRESS_COLD static int pdf_font(pctx *c, int f) {
    apress_font *font;
    if (f < 0 || f >= c->d->nfonts) f = 0;
    font = &c->d->fonts[f];
    if (font->state == 9) return pdf_font(c, 0); /* the body font drawing code */
    if (font->pdf_id < 0) font->pdf_id = apress_pdf_font_add_memory(c->pdf, font->data, font->size, font->face, font->path);
    return font->pdf_id;
}

APRESS_COLD static void pdf_round(pctx *c, int round) {
    if (round != c->round) {
        apress_pdf_line_style(c->pdf, round, round);
        c->round = round;
    }
}

/* a path's operators to the PDF (the path begun) */
APRESS_COLD static void pdf_ops(apress_pdf *pdf, const apress_item *it, float dx, float dy) {
    int k, p = 0;
    const float *pt = it->u.path.pts;
    for (k = 0; k < it->u.path.nops; k++) {
        switch (it->u.path.ops[k]) {
        case 'M': apress_pdf_path_move(pdf, pt[p] + dx, pt[p + 1] + dy), p += 2; break;
        case 'L': apress_pdf_path_line(pdf, pt[p] + dx, pt[p + 1] + dy), p += 2; break;
        case 'C':
            apress_pdf_path_cubic(pdf, pt[p] + dx, pt[p + 1] + dy, pt[p + 2] + dx, pt[p + 3] + dy, pt[p + 4] + dx, pt[p + 5] + dy);
            p += 6;
            break;
        default: apress_pdf_path_close(pdf); break;
        }
    }
}

APRESS_COLD static void pdf_item(void *ctx, const apress_item *it, float dx, float dy) {
    pctx *c = (pctx *)ctx;
    apress_pdf *pdf = c->pdf;
    switch (it->kind) {
    case IT_RECT:
        if (it->u.deco) { /* R5: corners of their own, a gradient of many stops */
            const apress_deco *g = it->u.deco;
            float x = it->x + dx, y = it->y + dy;
            if (g->shadow) { /* R7: a blurred box-shadow: native shadings under a soft mask */
                float prof[8], box[4];
                int k;
                for (k = 0; k < g->nstops && k < 8; k++) prof[k] = (float)(g->stops[k].rgba & 255) / 255.0f;
                box[0] = x + g->m[0], box[1] = y + g->m[1], box[2] = g->m[2], box[3] = g->m[3];
                apress_pdf_shadow(pdf, x, y, it->w, it->h, g->r, g->rc[0], prof, g->nstops, it->fill, g->shadow == 2 ? box : NULL);
                break;
            }
            if (g->nstops && g->radial) { /* R6: a radial shading, its space taken onto the page */
                float m[6];
                memcpy(m, g->m, sizeof m);
                m[4] += x, m[5] += y;
                apress_pdf_rect_radial(pdf, x, y, it->w, it->h, g->r, g->rc[0], g->rc[1], g->rc[2], g->rc[3], g->rc[4], g->rc[5], m, g->stops, g->nstops);
            } else if (g->nstops)
                apress_pdf_rect_gradient_ex(pdf, x, y, it->w, it->h, g->r, x + g->gx0, y + g->gy0, x + g->gx1, y + g->gy1, g->stops, g->nstops);
            apress_pdf_rect_r4(pdf, x, y, it->w, it->h, g->r, g->nstops ? 0 : it->fill, it->stroke, it->b);
        } else if (it->grad && (it->fill & 255)) { /* a native axial shading, then the border */
            apress_pdf_rect_gradient(pdf, it->x + dx, it->y + dy, it->w, it->h, it->a, it->fill, it->fill2, it->grad);
            apress_pdf_rect(pdf, it->x + dx, it->y + dy, it->w, it->h, it->a, 0, it->stroke, it->b);
        } else
            apress_pdf_rect(pdf, it->x + dx, it->y + dy, it->w, it->h, it->a, it->fill, it->stroke, it->b);
        break;
    case IT_LINE:
        pdf_round(c, (it->flags & IF_ROUND) ? 1 : 0);
        apress_pdf_line(pdf, it->x + dx, it->y + dy, it->w + dx, it->h + dy, it->stroke, it->a, it->b, it->c);
        break;
    case IT_PATH: {
        pdf_round(c, (it->flags & IF_ROUND) ? 1 : 0);
        apress_pdf_path_begin(pdf);
        if (it->b > 0) apress_pdf_path_dash(pdf, it->b, it->c);
        pdf_ops(pdf, it, dx, dy);
        if (it->u.path.deco && it->u.path.deco->nstops && (it->fill & 255)) { /* R5: an SVG gradient in the path, then its stroke */
            const apress_deco *g = it->u.path.deco;
            float ox = it->x + dx, oy = it->y + dy;
            if (g->radial) {
                float m[6];
                memcpy(m, g->m, sizeof m);
                m[4] += ox, m[5] += oy;
                apress_pdf_path_radial(pdf, g->rc[0], g->rc[1], g->rc[2], g->rc[3], g->rc[4], g->rc[5], m, g->stops, g->nstops, (it->flags & IF_EVENODD) != 0);
            } else
                apress_pdf_path_gradient(pdf, ox + g->gx0, oy + g->gy0, ox + g->gx1, oy + g->gy1, g->stops, g->nstops, (it->flags & IF_EVENODD) != 0);
            if ((it->stroke & 255) && it->a > 0) {
                apress_item one = *it;
                one.fill = 0;
                one.u.path.deco = NULL;
                pdf_item(ctx, &one, dx, dy);
            }
            break;
        }
        apress_pdf_path_paint(pdf, it->fill, it->stroke, it->a, (it->flags & IF_EVENODD) != 0);
        break;
    }
    case IT_TEXT: {
        apress_pdf_text_style st;
        memset(&st, 0, sizeof st);
        st.font_id = pdf_font(c, it->font);
        st.size = it->a;
        st.rgba = it->fill;
        /* font_synthesis: none: no stroke of a synthetic bold (2 Tr) anywhere */
        st.flags = ((it->flags & IF_BOLD) && !c->d->nosynth ? APRESS_PDF_TEXT_BOLD : 0) | ((it->flags & IF_ITALIC) ? APRESS_PDF_TEXT_ITALIC : 0);
        if (it->b != 0) apress_pdf_text_rotate(pdf, apress_cosf(it->b), apress_sinf(it->b));
        if (st.font_id >= 0) apress_pdf_text_ex(pdf, &st, it->x + dx, it->y + dy, it->u.text.s, (size_t)it->u.text.len, it->u.text.extra);
        if (it->b != 0) apress_pdf_text_rotate(pdf, 1, 0);
        break;
    }
    case IT_IMAGE: {
        apress_image *im = it->u.img >= 0 && it->u.img < c->d->nimages ? &c->d->images[it->u.img] : NULL;
        if (!im) break;
        if (im->pdf_id < 0) {
            if (im->jpeg) im->pdf_id = apress_pdf_image_jpeg(pdf, im->jpeg, im->jpeg_size);
            else if (im->rgba) im->pdf_id = apress_pdf_image_rgba(pdf, im->rgba, im->w, im->h, im->w * 4);
        }
        if (im->pdf_id >= 0 && it->c > 0) { /* R6: at an opacity */
            float r4[4];
            r4[0] = r4[1] = r4[2] = r4[3] = it->a;
            apress_pdf_draw_image_ex(pdf, im->pdf_id, it->x + dx, it->y + dy, it->w, it->h, r4, 1 - it->c);
        } else if (im->pdf_id >= 0)
            apress_pdf_draw_image(pdf, im->pdf_id, it->x + dx, it->y + dy, it->w, it->h, it->a);
        break;
    }
    case IT_CLIP:
        apress_pdf_save(pdf);
        if (it->flags & IF_PATH) { /* R7: a clip of a path (a mitered border's ring) */
            apress_pdf_path_begin(pdf);
            pdf_ops(pdf, it, dx, dy);
            apress_pdf_path_clip(pdf, (it->flags & IF_EVENODD) != 0);
        } else if (it->u.deco) apress_pdf_clip_rrect4(pdf, it->x + dx, it->y + dy, it->w, it->h, it->u.deco->r);
        else apress_pdf_clip_rect(pdf, it->x + dx, it->y + dy, it->w, it->h);
        break;
    case IT_UNCLIP:
        apress_pdf_restore(pdf);
        break;
    case IT_LINK: {
        const char *h = it->u.href;
        if (!h) break;
        if (h[0] == '#') {
            const apress_anchor *a = apress_anchor_find(c->d, h + 1);
            if (a) apress_pdf_link_internal(pdf, it->x + dx, it->y + dy, it->w, it->h, a->page, a->y > 12 ? a->y - 12 : 0);
        } else
            apress_pdf_link_uri(pdf, it->x + dx, it->y + dy, it->w, it->h, h);
        break;
    }
    default:
        break;
    }
}

APRESS_COLD int apress_build_pdf(apress_doc *d, uint8_t **out, size_t *size) {
    apress_pdf_opts o;
    apress_pdf *pdf;
    pctx c;
    int pg, i, parents[5], rc;
    char creator[64];
    if (out) *out = NULL;
    if (size) *size = 0;
    if (!d || !out || !size) return -1;
    memset(&o, 0, sizeof o);
    o.deterministic = d->opt.deterministic;
    o.timestamp = d->opt.timestamp;
    o.title = d->src.meta.title;
    o.author = d->src.meta.author;
    o.subject = d->src.meta.subtitle;
    snprintf(creator, sizeof creator, "%s", APRESS_PDF_CREATOR); /* 1.1: the layout's version, its PDFs 1.0.0's to the byte */
    o.creator = creator;
    o.lang = d->lang && d->lang[0] == 'z' ? "zh-CN" : "en";
    pdf = apress_pdf_create(&o);
    if (!pdf) return -1;
    for (i = 0; i < d->nfonts; i++) d->fonts[i].pdf_id = -1;
    for (i = 0; i < d->nimages; i++) d->images[i].pdf_id = -1;
    memset(&c, 0, sizeof c);
    c.d = d;
    c.pdf = pdf;
    for (pg = 0; pg < d->npages; pg++) {
        apress_pdf_page_begin(pdf, d->pw, d->ph);
        c.round = 0;
        walk_page(d, pg, pdf_item, &c);
        apress_pdf_page_end(pdf);
    }
    /* the outline: headings 1 - 3 under their parents */
    for (i = 0; i < 5; i++) parents[i] = -1;
    for (i = 0; i < d->ntoc; i++) {
        const apress_toc_entry *e = &d->toc[i];
        int lv = e->level < 1 ? 1 : e->level > 3 ? 3 : e->level, par = -1, k, id;
        for (k = lv - 1; k >= 1; k--)
            if (parents[k] >= 0) {
                par = parents[k];
                break;
            }
        id = apress_pdf_outline_add(pdf, par, e->title, e->page, e->y > 12 ? e->y - 12 : 0);
        parents[lv] = id;
        for (k = lv + 1; k < 5; k++) parents[k] = -1;
    }
    rc = apress_pdf_finish(pdf, out, size);
    for (i = 0; i < d->nfonts; i++) {
        apress_pdf_fstats st;
        apress_font *f = &d->fonts[i];
        if (f->state == 9) continue;
        f->info.subset_bytes = f->info.embedded_bytes = 0;
        f->info.glyphs = 0;
        if (f->pdf_id >= 0 && !apress_pdf_font_stats(pdf, f->pdf_id, &st)) {
            f->info.subset_bytes = st.subset_bytes;
            f->info.embedded_bytes = st.embedded_bytes;
            f->info.glyphs = st.glyphs;
        }
    }
    if (rc) apress_warn(d, 0, "PDF: %s", apress_pdf_error(pdf));
    apress_pdf_destroy(pdf);
    return rc;
}

APRESS_COLD int apress_write_pdf(apress_doc *d, const char *path) {
    uint8_t *data;
    size_t n;
    int rc;
    if (apress_build_pdf(d, &data, &n)) return -1;
    rc = apress_os_write(path, data, n);
    free(data);
    return rc;
}

/* ---------------------------------------------------------------- vectors in pixels */

typedef struct ptvec {
    apress_pt *p;
    int n, cap;
} ptvec;

APRESS_COLD static void pv_add(ptvec *v, float x, float y) {
    if (v->n == v->cap) {
        int nc = v->cap ? v->cap * 2 : 256;
        apress_pt *p = (apress_pt *)realloc(v->p, sizeof(apress_pt) * (size_t)nc);
        if (!p) return;
        v->p = p;
        v->cap = nc;
    }
    v->p[v->n].x = x;
    v->p[v->n].y = y;
    v->n++;
}

APRESS_COLD static void pv_move(ptvec *v) {
    if (v->n && v->p[v->n - 1].x != APRESS_PT_MOVE) pv_add(v, APRESS_PT_MOVE, 0);
}

APRESS_COLD static void flat_cubic(ptvec *v, float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3) {
    float dd = apress_fabsf(x0 - 2 * x1 + x2) + apress_fabsf(y0 - 2 * y1 + y2) + apress_fabsf(x1 - 2 * x2 + x3) + apress_fabsf(y1 - 2 * y2 + y3);
    int n = (int)apress_sqrtf(dd * 1.5f) + 1, i;
    if (n > 64) n = 64;
    for (i = 1; i <= n; i++) {
        float t = (float)i / (float)n, u = 1 - t;
        float a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, e = t * t * t;
        pv_add(v, a * x0 + b * x1 + c * x2 + e * x3, a * y0 + b * y1 + c * y2 + e * y3);
    }
}

APRESS_COLD static void flat_quad(ptvec *v, float x0, float y0, float cx, float cy, float x1, float y1) {
    float dd = apress_fabsf(x0 - 2 * cx + x1) + apress_fabsf(y0 - 2 * cy + y1);
    int n = (int)apress_sqrtf(dd * 2.0f) + 1, i;
    if (n > 32) n = 32;
    for (i = 1; i <= n; i++) {
        float t = (float)i / (float)n, u = 1 - t;
        pv_add(v, u * u * x0 + 2 * u * t * cx + t * t * x1, u * u * y0 + 2 * u * t * cy + t * t * y1);
    }
}

typedef struct rast {
    uint8_t *px;
    int w, h;
    float cx0, cy0, cx1, cy1;   /* clip */
    float *acc;
    size_t acc_cap;
    ptvec tmp;
    uint8_t *mask;              /* R7: the coverage of the shaped clips in force, a byte a pixel (NULL: none) */
    uint8_t *mkout;             /* R7: a clip's coverage being made: r_fill writes it there */
    int eo, alpha;              /* R7: even-odd for that coverage; a picture of its own (transparent at first, premultiplied) */
} rast;

typedef struct sctx { /* (what the drawing reads most first: offsets of one byte) */
    apress_doc *d;
    const apress_sink *s;
    float scale;
    ptvec v;
    /* glyph outlines: font units to pixels */
    float gx, gy, gs, skew, px, py;
    int nclip;                  /* the clips in force (clip) */
    int ncap, ccap, cdepth;
    struct capit *cap;
    float clip[16][4];          /* the clips in force, nested: each within the one before (pixels: x0 y0 x1 y1) */
    /* R7: shaped clips (round corners, a path). Our rasterizer: their coverage, a mask, the one before kept for each
     * level (mown: that level made one). A sink of others (a rectangle at most): what such a clip holds kept (cap), then
     * drawn apart through our rasterizer into a picture of its own */
    uint8_t *mstk[16], mown[16];
    apress_item unclip;
} sctx;

typedef struct capit {
    apress_item it;
    float dx, dy;
} capit;

static void r_fill(void *user, const apress_pt *pts, int n, uint32_t color);
static void cap_draw(sctx *c);
static void pic_shadow(sctx *c, const apress_item *it, float dx, float dy);
static void pic_radial(sctx *c, const apress_item *it, float dx, float dy);

/* a path's operators and points, moved by (dx, dy), as polygons in pixels in c->v */
APRESS_COLD static void flatten(sctx *c, const uint8_t *ops, int nops, const float *pt, float dx, float dy) {
    float k = c->scale, cx = 0, cy = 0, sx = 0, sy = 0;
    int q, p = 0;
    c->v.n = 0;
    for (q = 0; q < nops; q++) {
        switch (ops[q]) {
        case 'M':
            pv_move(&c->v);
            cx = sx = (pt[p] + dx) * k;
            cy = sy = (pt[p + 1] + dy) * k;
            pv_add(&c->v, cx, cy);
            p += 2;
            break;
        case 'L':
            cx = (pt[p] + dx) * k;
            cy = (pt[p + 1] + dy) * k;
            pv_add(&c->v, cx, cy);
            p += 2;
            break;
        case 'C':
            flat_cubic(&c->v, cx, cy, (pt[p] + dx) * k, (pt[p + 1] + dy) * k, (pt[p + 2] + dx) * k, (pt[p + 3] + dy) * k, (pt[p + 4] + dx) * k,
                       (pt[p + 5] + dy) * k);
            cx = (pt[p + 4] + dx) * k;
            cy = (pt[p + 5] + dy) * k;
            p += 6;
            break;
        default:
            pv_add(&c->v, sx, sy);
            cx = sx, cy = sy;
            break;
        }
    }
}

/* R7: a clip's shape in c->v when it is more than a rectangle (round corners, a path): 1, else 0 */
APRESS_COLD static int clip_shape(sctx *c, const apress_item *it, float dx, float dy) {
    const apress_deco *g = it->u.deco;
    apress_pathb pb;
    if (it->flags & IF_PATH) {
        flatten(c, it->u.path.ops, it->u.path.nops, it->u.path.pts, dx, dy);
        return 1;
    }
    if (!g || !(g->r[0] > 0.01f || g->r[1] > 0.01f || g->r[2] > 0.01f || g->r[3] > 0.01f)) return 0;
    memset(&pb, 0, sizeof pb);
    apress_pb_rrect4(&pb, it->x, it->y, it->w, it->h, g->r, 0);
    flatten(c, pb.ops, pb.nops, pb.pts, dx, dy);
    apress_pb_free(&pb);
    return 1;
}

/* R7: an item kept for the picture of a shaped clip */
APRESS_COLD static void cap_add(sctx *c, const apress_item *it, float dx, float dy) {
    if (c->ncap == c->ccap) {
        capit *q = (capit *)realloc(c->cap, sizeof(capit) * (size_t)(c->ccap * 2 + 16));
        if (!q) return;
        c->cap = q, c->ccap = c->ccap * 2 + 16;
    }
    c->cap[c->ncap].it = *it, c->cap[c->ncap].dx = dx, c->cap[c->ncap++].dy = dy;
}

APRESS_COLD static void glyph_cb(void *user, int op, float x, float y, float cx, float cy) {
    sctx *c = (sctx *)user;
    float X = c->gx + (x + c->skew * y) * c->gs, Y = c->gy - y * c->gs;
    switch (op) {
    case APRESS_OUT_MOVE:
        pv_move(&c->v);
        pv_add(&c->v, X, Y);
        break;
    case APRESS_OUT_LINE: pv_add(&c->v, X, Y); break;
    case APRESS_OUT_QUAD: flat_quad(&c->v, c->px, c->py, c->gx + (cx + c->skew * cy) * c->gs, c->gy - cy * c->gs, X, Y); break;
    default: break;
    }
    c->px = X;
    c->py = Y;
}

/* the outlines gathered in c->v, turned with the item, filled in rgba (and stroked as the PDF's optical bold) */
APRESS_COLD static void text_flush(sctx *c, const apress_item *it, float dx, uint32_t rgba, int bold) {
    int k;
    float s = c->scale;
    if (it->b != 0) { /* turned about the origin, clockwise as seen */
        float co = apress_cosf(it->b), si = apress_sinf(it->b), ox = (it->x + dx) * s, oy = c->gy;
        for (k = 0; k < c->v.n; k++) {
            apress_pt *p = &c->v.p[k];
            float X = p->x - ox, Y = p->y - oy;
            if (p->x == APRESS_PT_MOVE) continue;
            p->x = ox + X * co - Y * si;
            p->y = oy + X * si + Y * co;
        }
    }
    if (c->v.n) {
        c->s->fill(c->s->user, c->v.p, c->v.n, rgba);
        if (bold) { /* the optical bold of the PDF: the outline stroked (not with font_synthesis: none) */
            int a = 0, b;
            while (a < c->v.n) {
                while (a < c->v.n && c->v.p[a].x == APRESS_PT_MOVE) a++;
                b = a;
                while (b < c->v.n && c->v.p[b].x != APRESS_PT_MOVE) b++;
                if (b - a >= 2) c->s->stroke(c->s->user, c->v.p + a, b - a, it->a * 0.032f * s, rgba, 1);
                a = b;
            }
        }
    }
    c->v.n = 0;
}

/* a colour glyph's picture (CBDT, sbix), decoded once into the arena (a sink may draw it later) */
typedef struct apress_pic {
    struct apress_pic *next;
    const void *key;            /* a gradient's item (its picture), else NULL */
    const apress_ttf *ttf;
    unsigned g;
    int w, h, ok;
    float bx, by, ppem;
    uint8_t *px;
    /* R6: pictures made here (kind 1 a COLR version 1 glyph, 2 a radial gradient, 3 an image at an opacity): the scale,
     * turn, text colour and place they were made for, their top left from it */
    int kind;
    float s, a, ox, oy, x0, y0;
    uint32_t fg;
} apress_pic;

static int pic_colr(sctx *c, const apress_ttf *t, unsigned g, float gs, float angle, uint32_t fg, float x, float y);
static void pic_radial(sctx *c, const apress_item *it, float dx, float dy);
static void pic_faded(sctx *c, const apress_image *im, const apress_item *it, float dx, float dy);

APRESS_COLD static apress_pic *glyph_pic(apress_doc *d, const apress_ttf *t, unsigned g) {
    apress_pic *p;
    uint8_t *rgba = NULL;
    for (p = d->pics; p; p = p->next)
        if (!p->kind && !p->key && p->ttf == t && p->g == g) return p->ok ? p : NULL;
    if (!(p = (apress_pic *)apress_alloc(&d->A, sizeof *p))) return NULL;
    p->ttf = t, p->g = g;
    if (!apress_ttf_color_bitmap(t, g, 128, &rgba, &p->w, &p->h, &p->bx, &p->by, &p->ppem) && p->ppem > 0 &&
        (p->px = (uint8_t *)apress_alloc(&d->A, (size_t)p->w * (size_t)p->h * 4)) != NULL) {
        memcpy(p->px, rgba, (size_t)p->w * (size_t)p->h * 4);
        p->ok = 1;
    }
    free(rgba);
    p->next = d->pics;
    d->pics = p;
    return p->ok ? p : NULL;
}

APRESS_COLD static void sink_text(sctx *c, const apress_item *it, float dx, float dy) {
    apress_doc *d = c->d;
    int f = it->font < d->nfonts ? it->font : 0, k = 0, bold = (it->flags & IF_BOLD) && !d->nosynth, colour;
    apress_font *font = &d->fonts[f];
    size_t i = 0;
    uint32_t cp;
    float s = c->scale, x = (it->x + dx) * s, size = it->a;
    if (!font->ttf) return;
    colour = apress_ttf_has_color(font->ttf);
    c->v.n = 0;
    c->gs = size / font->upem * s;
    c->gy = (it->y + dy) * s;
    c->skew = (it->flags & IF_ITALIC) ? 0.2126f : 0;
    while (apress_utf8_next(it->u.text.s, (size_t)it->u.text.len, &i, &cp)) {
        float e = it->u.text.extra ? it->u.text.extra[k] : 0;
        k++;
        if (apress_is_invisible(cp)) {
            x += e * s;
            continue;
        }
        {
            unsigned g = apress_ttf_glyph(font->ttf, cp);
            apress_colr_layer L[64];
            apress_pic *p;
            int v1 = colour == 1 && g && apress_ttf_colr_v1(font->ttf, g), nl = colour && g && !v1 ? apress_ttf_colr_layers(font->ttf, g, L, 64) : 0, q;
            if (v1) { /* R6: COLR version 1 as a picture of its fills (its layers when its paint does not hold together) */
                text_flush(c, it, dx, it->fill, bold);
                if (pic_colr(c, font->ttf, g, c->gs, it->b, it->fill, x, c->gy) && (nl = apress_ttf_colr_layers(font->ttf, g, L, 64)) == 0) {
                    c->gx = x;
                    apress_ttf_outline(font->ttf, g, glyph_cb, c);
                }
            }
            if (nl) { /* layers, bottom first, each in its colour; never stroked */
                text_flush(c, it, dx, it->fill, bold);
                for (q = 0; q < nl; q++) {
                    uint32_t col = L[q].use_fg ? it->fill : L[q].rgba;
                    c->gx = x;
                    apress_ttf_outline(font->ttf, L[q].gid, glyph_cb, c);
                    text_flush(c, it, dx, (col & 0xFFFFFF00u) | ((col & 255) * (it->fill & 255) / 255), 0);
                }
            } else if (v1) {
            } else if (colour && g && (p = glyph_pic(d, font->ttf, g)) != NULL) { /* a picture */
                float k2 = size / p->ppem * s;
                c->s->image(c->s->user, p->px, p->w, p->h, p->w * 4, x + p->bx * k2, c->gy - p->by * k2, (float)p->w * k2, (float)p->h * k2, 0);
            } else if (g) {
                c->gx = x;
                apress_ttf_outline(font->ttf, g, glyph_cb, c);
            }
            x += g ? (float)apress_ttf_advance(font->ttf, g) * c->gs : (apress_is_wide(cp) ? size : size * 0.5f) * s;
        }
        x += e * s;
    }
    text_flush(c, it, dx, it->fill, bold);
}

/* a polyline stroked, in dashes when the item has them (on b, off c): the pattern runs on from one segment to
 * the next; rest is what is left of the dash or the gap in progress */
APRESS_COLD static void dashed(const apress_sink *s, const apress_pt *pts, int n, const apress_item *it, float k) {
    float on = it->b * k, off = (it->c > 0 ? it->c : it->b) * k, rest = on, w = it->a * k;
    int i, guard = 0, dash = 1;
    if (!(it->b > 0) || n < 2) {
        s->stroke(s->user, pts, n, w, it->stroke, 0);
        return;
    }
    for (i = 0; i + 1 < n; i++) {
        float x0 = pts[i].x, y0 = pts[i].y, ex = pts[i + 1].x - x0, ey = pts[i + 1].y - y0, len = apress_sqrtf(ex * ex + ey * ey), u = 0;
        while (u < len && guard++ < 20000) {
            float e = u + rest < len ? u + rest : len;
            if (dash && e > u) {
                apress_pt p[2];
                p[0].x = x0 + ex * u / len, p[0].y = y0 + ey * u / len;
                p[1].x = x0 + ex * e / len, p[1].y = y0 + ey * e / len;
                s->stroke(s->user, p, 2, w, it->stroke, 0);
            }
            rest -= e - u;
            if (rest <= (on + off) * 1e-4f || e <= u) { /* the dash or the gap done (or too small to advance): the next */
                dash = !dash;
                rest = dash ? on : off;
            }
            u = e;
        }
    }
}


/* the colour of a gradient's stops at t (straight alpha; a transparent stop takes its neighbour's colour) */
APRESS_COLD static uint32_t stop_at(const apress_deco *g, float t) {
    int i, q;
    uint32_t a, b, out = 0;
    float u;
    if (t <= g->stops[0].offset || g->nstops == 1) return g->stops[0].rgba;
    for (i = 1; i < g->nstops && t > g->stops[i].offset; i++) {}
    if (i == g->nstops) return g->stops[g->nstops - 1].rgba;
    a = g->stops[i - 1].rgba, b = g->stops[i].rgba;
    if (!(a & 255)) a = b & 0xFFFFFF00u;
    if (!(b & 255)) b = a & 0xFFFFFF00u;
    u = g->stops[i].offset > g->stops[i - 1].offset ? (t - g->stops[i - 1].offset) / (g->stops[i].offset - g->stops[i - 1].offset) : 1;
    for (q = 0; q < 4; q++) {
        float x = (float)((a >> (24 - 8 * q)) & 255), y = (float)((b >> (24 - 8 * q)) & 255);
        out |= (uint32_t)(x + (y - x) * u + 0.5f) << (24 - 8 * q);
    }
    return out;
}

static void sink_item(void *ctx, const apress_item *it, float dx, float dy);

/* the points of a polygon on one side of a line across a gradient's axis: t(p) >= k (ge) or <= k (Sutherland-Hodgman) */
APRESS_COLD static int half_clip(const apress_pt *in, int n, float ox, float oy, float ax, float ay, float k, int ge, apress_pt *out) {
    int i, m = 0;
    for (i = 0; i < n; i++) {
        const apress_pt *a = &in[i], *b = &in[(i + 1) % n];
        float fa = ((a->x - ox) * ax + (a->y - oy) * ay) - k, fb = ((b->x - ox) * ax + (b->y - oy) * ay) - k;
        int ia = ge ? fa >= 0 : fa <= 0, ib = ge ? fb >= 0 : fb <= 0;
        if (ia) out[m++] = *a;
        if (ia != ib && fa != fb) {
            float u = fa / (fa - fb);
            out[m].x = a->x + (b->x - a->x) * u, out[m].y = a->y + (b->y - a->y) * u;
            m++;
        }
    }
    return m;
}

/* a gradient in a path, in pixels (ours and a sink's of its own, the studio's): 128 bands across its axis, each the
 * path's part within it in its colour (a step of under 1 % of the colours' distance: smooth to the eye) */
APRESS_COLD static void grad_path(sctx *c, const apress_item *it, float dx, float dy) {
    const apress_deco *g = it->u.path.deco;
    float k = c->scale, ox = (it->x + dx + g->gx0) * k, oy = (it->y + dy + g->gy0) * k, ax = (g->gx1 - g->gx0) * k, ay = (g->gy1 - g->gy0) * k,
          l2 = ax * ax + ay * ay, pad = l2 > 0 ? 0.4f / apress_sqrtf(l2) : 0;
    apress_pt *A = (apress_pt *)malloc(sizeof(apress_pt) * (size_t)(c->v.n * 8 + 32)), *B = A ? A + c->v.n * 4 + 16 : NULL; /* a clip at most doubles */
    ptvec out;
    int b, i, j;
    memset(&out, 0, sizeof out);
    if (!A || l2 <= 0) {
        if (l2 <= 0) c->s->fill(c->s->user, c->v.p, c->v.n, stop_at(g, 1));
        free(A);
        return;
    }
    ax /= l2, ay /= l2; /* t = (p - o) . a */
    for (b = 0; b < 128; b++) {
        float t0 = b ? (float)b / 128 - pad : -1000, t1 = b < 127 ? (float)(b + 1) / 128 + pad : 1001, tm = ((float)b + 0.5f) / 128;
        out.n = 0;
        for (i = 0; i < c->v.n; i = j) { /* each subpath apart */
            int n = 0;
            while (i < c->v.n && c->v.p[i].x == APRESS_PT_MOVE) i++;
            for (j = i; j < c->v.n && c->v.p[j].x != APRESS_PT_MOVE; j++) A[n++] = c->v.p[j];
            if (n < 3) continue;
            n = half_clip(A, n, ox, oy, ax, ay, t0, 1, B);
            n = half_clip(B, n, ox, oy, ax, ay, t1, 0, A);
            if (n < 3) continue;
            pv_move(&out);
            for (n--; n >= 0; n--) pv_add(&out, A[n].x, A[n].y);
        }
        if (out.n) c->s->fill(c->s->user, out.p, out.n, stop_at(g, tm));
    }
    free(out.p);
    free(A);
}

/* a decorated rectangle in pixels: the fill or the gradient, then the border, along corners of their own */
APRESS_COLD static void deco_rect(sctx *c, const apress_item *it, float dx, float dy) {
    const apress_deco *g = it->u.deco;
    const apress_sink *s = c->s;
    float k = c->scale, x = (it->x + dx) * k, y = (it->y + dy) * k, w = it->w * k, h = it->h * k, r[4];
    (void)s;
    int i, mixed = 0;
    for (i = 0; i < 4; i++) r[i] = g->r[i] * k, mixed |= g->r[i] != g->r[0];
    if (w <= 0 || h <= 0) return;
    if ((it->fill & 255) && !mixed && !g->nstops) s->rect(s->user, x, y, w, h, r[0], it->fill, 0, 0);
    if (!mixed && !g->nstops) {
        if ((it->stroke & 255) && it->b > 0) s->rect(s->user, x, y, w, h, r[0], 0, it->stroke, it->b * k);
    } else { /* corners of their own, a gradient: the outline as a path (the gradient in bands across it) */
        apress_pathb pb;
        apress_item p;
        memset(&pb, 0, sizeof pb);
        memset(&p, 0, sizeof p);
        apress_pb_rrect4(&pb, it->x, it->y, it->w, it->h, g->r, 0);
        p.kind = IT_PATH, p.fill = it->fill, p.stroke = it->stroke, p.a = it->b, p.x = it->x, p.y = it->y;
        p.u.path.ops = pb.ops, p.u.path.pts = pb.pts, p.u.path.nops = pb.nops, p.u.path.deco = g->nstops ? g : NULL;
        sink_item(c, &p, dx, dy);
        apress_pb_free(&pb);
    }
}



APRESS_COLD static void sink_item(void *ctx, const apress_item *it, float dx, float dy) {
    sctx *c = (sctx *)ctx;
    const apress_sink *s = c->s;
    float k = c->scale;
    if (c->cdepth) { /* R7: inside a shaped clip on a sink of others: kept, drawn apart at its end */
        c->cdepth += it->kind == IT_CLIP;
        cap_add(c, it, dx, dy);
        if (it->kind == IT_UNCLIP && !--c->cdepth) cap_draw(c);
        return;
    }
    switch (it->kind) {
    case IT_RECT:
        if (it->grad && (it->fill & 255) && !it->u.deco) { /* R3's two colours across, down or corner to corner: those two stops */
            apress_deco g;
            apress_item t = *it;
            memset(&g, 0, sizeof g);
            g.r[0] = g.r[1] = g.r[2] = g.r[3] = it->a;
            g.gx1 = it->grad == GR_V ? 0 : it->w, g.gy1 = it->grad == GR_H ? 0 : it->h;
            g.nstops = 2, g.stops[1].offset = 1, g.stops[0].rgba = it->fill, g.stops[1].rgba = (it->fill2 & 0xFFFFFF00u) | (it->fill & 255);
            t.u.deco = &g;
            deco_rect(c, &t, dx, dy);
        } else if (it->u.deco && it->u.deco->shadow)
            pic_shadow(c, it, dx, dy); /* R7 */
        else if (it->u.deco)
            deco_rect(c, it, dx, dy);
        else if ((it->fill & 255) || ((it->stroke & 255) && it->b > 0))
            s->rect(s->user, (it->x + dx) * k, (it->y + dy) * k, it->w * k, it->h * k, it->a * k, it->fill, it->stroke, it->b * k);
        break;
    case IT_LINE: {
        apress_pt p[2];
        p[0].x = (it->x + dx) * k, p[0].y = (it->y + dy) * k, p[1].x = (it->w + dx) * k, p[1].y = (it->h + dy) * k;
        if ((it->stroke & 255) && it->a > 0) dashed(s, p, 2, it, k);
        break;
    }
    case IT_PATH: {
        const apress_deco *g = it->u.path.deco;
        int q, see = 0;
        flatten(c, it->u.path.ops, it->u.path.nops, it->u.path.pts, dx, dy);
        if (!c->v.n) break;
        for (q = 0; g && q < g->nstops; q++) see |= (g->stops[q].rgba & 255) != 255; /* R7: alphas of its own */
        if ((it->fill & 255) && g && g->nstops && (g->radial || see))
            pic_radial(c, it, dx, dy); /* R6: a radial gradient as pixels of the path's coverage; R7: a linear one with alphas too (smooth) */
        else if ((it->fill & 255) && it->u.path.deco && it->u.path.deco->nstops)
            grad_path(c, it, dx, dy);
        else if (it->fill & 255)
            s->fill(s->user, c->v.p, c->v.n, it->fill);
        if ((it->stroke & 255) && it->a > 0) {
            int a = 0, b;
            while (a < c->v.n) {
                while (a < c->v.n && c->v.p[a].x == APRESS_PT_MOVE) a++;
                b = a;
                while (b < c->v.n && c->v.p[b].x != APRESS_PT_MOVE) b++;
                if (b - a >= 1) dashed(s, c->v.p + a, b - a, it, k);
                a = b;
            }
        }
        break;
    }
    case IT_TEXT:
        if (it->fill & 255) sink_text(c, it, dx, dy);
        break;
    case IT_IMAGE: {
        apress_image *im = it->u.img >= 0 && it->u.img < c->d->nimages ? &c->d->images[it->u.img] : NULL;
        if (!im) break;
        if (im->rgba && it->c > 0) pic_faded(c, im, it, dx, dy); /* R6: at an opacity */
        else if (im->rgba) s->image(s->user, im->rgba, im->w, im->h, im->w * 4, (it->x + dx) * k, (it->y + dy) * k, it->w * k, it->h * k, it->a * k);
        else /* a JPEG: shown in the PDF; here its place */
            s->rect(s->user, (it->x + dx) * k, (it->y + dy) * k, it->w * k, it->h * k, it->a * k, c->d->th->card, c->d->th->line, k);
        break;
    }
    case IT_CLIP: { /* nested: each within the one before (a sink knows one rectangle); R7: and its shape */
        int shaped = clip_shape(c, it, dx, dy);
        if (shaped && c->s->fill != r_fill) { /* a sink of others: what it holds drawn apart (cap_draw) */
            c->cdepth = 1, c->ncap = 0;
            cap_add(c, it, dx, dy);
            break;
        }
        if (c->nclip < 16) {
            float *r = c->clip[c->nclip], x0 = (it->x + dx) * k, y0 = (it->y + dy) * k;
            r[0] = x0, r[1] = y0, r[2] = x0 + it->w * k, r[3] = y0 + it->h * k;
            if (c->nclip) {
                const float *o = c->clip[c->nclip - 1];
                r[0] = AP_MAX(r[0], o[0]), r[1] = AP_MAX(r[1], o[1]), r[2] = AP_MIN(r[2], o[2]), r[3] = AP_MIN(r[3], o[3]);
                if (r[2] < r[0]) r[2] = r[0];
                if (r[3] < r[1]) r[3] = r[1];
            }
            s->clip(s->user, r[0], r[1], r[2] - r[0], r[3] - r[1]);
            c->mown[c->nclip] = 0;
            if (shaped) { /* R7: our rasterizer: its coverage (within the one before) a mask */
                rast *ra = (rast *)s->user;
                uint8_t *m = (uint8_t *)calloc((size_t)ra->w * (size_t)ra->h, 1);
                if (m) {
                    ra->mkout = m, ra->eo = (it->flags & IF_EVENODD) != 0;
                    r_fill(ra, c->v.p, c->v.n, 0xFFFFFFFFu);
                    ra->mkout = NULL, ra->eo = 0;
                    c->mstk[c->nclip] = ra->mask, ra->mask = m, c->mown[c->nclip] = 1;
                }
            }
        }
        c->nclip++;
        break;
    }
    case IT_UNCLIP:
        if (c->nclip > 0) c->nclip--;
        if (c->nclip < 16 && c->mown[c->nclip]) {
            rast *ra = (rast *)s->user;
            free(ra->mask);
            ra->mask = c->mstk[c->nclip], c->mown[c->nclip] = 0;
        }
        if (c->nclip > 0 && c->nclip <= 16) {
            const float *r = c->clip[c->nclip - 1];
            s->clip(s->user, r[0], r[1], r[2] - r[0], r[3] - r[1]);
        } else if (c->nclip == 0)
            s->clip(s->user, 0, 0, -1, -1);
        break;
    default:
        break;
    }
}

APRESS_COLD int apress_render_sink(apress_doc *d, int page, float scale, const apress_sink *sink) {
    sctx c;
    if (!d || !sink || page < 0 || page >= d->npages || !(scale > 0 && scale <= 16)) return -1;
    if (!sink->fill || !sink->stroke || !sink->rect || !sink->image || !sink->clip) return -1;
    memset(&c, 0, sizeof c);
    c.d = d;
    c.s = sink;
    c.scale = scale;
    c.unclip.kind = IT_UNCLIP;
    apress_render_tmp_free(d); /* R7: the last drawing's pictures, drawn by now */
    sink->clip(sink->user, 0, 0, -1, -1);
    if (!d->th->paint_page) sink->rect(sink->user, 0, 0, d->pw * scale, d->ph * scale, 0, 0xFFFFFFFFu, 0, 0);
    walk_page(d, page, sink_item, &c);
    if (c.cdepth) cap_draw(&c); /* never left open */
    while (c.nclip > 0) sink_item(&c, &c.unclip, 0, 0);
    free(c.v.p);
    free(c.cap);
    return 0;
}

/* ---------------------------------------------------------------- the rasterizer */

#define STRIP 64


APRESS_COLD static void blend(uint8_t *p, uint32_t c, float a) {
    float r = (float)(c >> 24), g = (float)((c >> 16) & 255), b = (float)((c >> 8) & 255);
    if (a <= 0) return;
    if (a >= 1) {
        p[0] = (uint8_t)r;
        p[1] = (uint8_t)g;
        p[2] = (uint8_t)b;
        return;
    }
    p[0] = (uint8_t)((float)p[0] + (r - (float)p[0]) * a + 0.5f);
    p[1] = (uint8_t)((float)p[1] + (g - (float)p[1]) * a + 0.5f);
    p[2] = (uint8_t)((float)p[2] + (b - (float)p[2]) * a + 0.5f);
}

/* R7: pixel (x, y) painted with c at coverage a: within the shaped clips; into a clip's coverage being made; over a
 * picture of its own (premultiplied) or the page */
APRESS_COLD static void put(rast *r, int x, int y, uint32_t c, float a) {
    size_t i = (size_t)y * (size_t)r->w + (size_t)x;
    uint8_t *p = r->px + i * 4;
    if (r->mask) a *= (float)r->mask[i] * (1.0f / 255);
    if (r->mkout) {
        r->mkout[i] = (uint8_t)(a * 255 + 0.5f);
        return;
    }
    if (r->alpha && a > 0) {
        float q;
        a = a > 1 ? 1 : a, q = 1 - a;
        p[0] = (uint8_t)((float)(c >> 24) * a + (float)p[0] * q + 0.5f);
        p[1] = (uint8_t)((float)((c >> 16) & 255) * a + (float)p[1] * q + 0.5f);
        p[2] = (uint8_t)((float)((c >> 8) & 255) * a + (float)p[2] * q + 0.5f);
        p[3] = (uint8_t)(255 * a + (float)p[3] * q + 0.5f);
        return;
    }
    blend(p, c, a);
}

APRESS_COLD static int ifloor(float v) {
    int i = (int)v;
    return (float)i > v ? i - 1 : i;
}

APRESS_COLD static void acc_add(float *row, int w, int i, float v) {
    if (i < 0) i = 0;
    if (i < w) row[i] += v;
}

/* one row of an edge: the signed area right of it, spread over the cells it crosses (the
 * accumulation of font-rs); xa, xb from the row's origin, d the signed height */
APRESS_COLD static void acc_span(float *row, int w, float xa, float xb, float d) {
    float lo = xa < xb ? xa : xb, hi = xa < xb ? xb : xa, lof = apress_floorf(lo), hic = apress_ceilf(hi);
    int loi = (int)lof, hii = (int)hic;
    if (hii <= loi + 1) {
        float xm = 0.5f * (xa + xb) - lof;
        acc_add(row, w, loi, d - d * xm);
        acc_add(row, w, loi + 1, d * xm);
    } else {
        float s = 1.0f / (hi - lo), x0f = lo - lof, a0 = 0.5f * s * (1 - x0f) * (1 - x0f), x1f = hi - hic + 1, am = 0.5f * s * x1f * x1f;
        acc_add(row, w, loi, d * a0);
        if (hii == loi + 2) acc_add(row, w, loi + 1, d * (1 - a0 - am));
        else {
            float a1 = s * (1.5f - x0f), a2 = a1 + (float)(hii - loi - 3) * s;
            int xi;
            acc_add(row, w, loi + 1, d * (a1 - a0));
            for (xi = loi + 2; xi < hii - 1; xi++) acc_add(row, w, xi, d * s);
            acc_add(row, w, hii - 1, d * (1 - a2 - am));
        }
        acc_add(row, w, hii, d * am);
    }
}

/* fills a polygon (subpaths split by APRESS_PT_MOVE, each closed) with non-zero winding */
/* a box of pixels kept within the picture */
APRESS_COLD static void in_picture(const rast *r, int *x0, int *y0, int *x1, int *y1) {
    if (*x0 < 0) *x0 = 0;
    if (*y0 < 0) *y0 = 0;
    if (*x1 > r->w) *x1 = r->w;
    if (*y1 > r->h) *y1 = r->h;
}

APRESS_COLD static void r_fill(void *user, const apress_pt *pts, int n, uint32_t color) {
    rast *r = (rast *)user;
    float bx0 = 1e30f, by0 = 1e30f, bx1 = -1e30f, by1 = -1e30f, alpha = (float)(color & 255) / 255.0f;
    int i, x0, x1, y0, y1, w, ys;
    if (n < 3 || alpha <= 0) return;
    for (i = 0; i < n; i++) {
        if (pts[i].x == APRESS_PT_MOVE) continue;
        if (!(pts[i].x > -1e7f && pts[i].x < 1e7f && pts[i].y > -1e7f && pts[i].y < 1e7f)) return;
        if (pts[i].x < bx0) bx0 = pts[i].x;
        if (pts[i].x > bx1) bx1 = pts[i].x;
        if (pts[i].y < by0) by0 = pts[i].y;
        if (pts[i].y > by1) by1 = pts[i].y;
    }
    x0 = ifloor(AP_MAX(bx0, r->cx0));
    x1 = (int)apress_ceilf(AP_MIN(bx1, r->cx1));
    y0 = ifloor(AP_MAX(by0, r->cy0));
    y1 = (int)apress_ceilf(AP_MIN(by1, r->cy1));
    in_picture(r, &x0, &y0, &x1, &y1);
    if (x1 <= x0 || y1 <= y0) return;
    /* accumulation from the left edge of the bounding box (left of the clip too) */
    {
        int ax0 = ifloor(bx0);
        if (ax0 > x0) ax0 = x0;
        if (ax0 < x0 - 4096) ax0 = x0 - 4096;
        w = x1 - ax0 + 2;
        if ((size_t)w * STRIP > r->acc_cap) {
            float *a = (float *)realloc(r->acc, sizeof(float) * (size_t)w * STRIP);
            if (!a) return;
            r->acc = a;
            r->acc_cap = (size_t)w * STRIP;
        }
        for (ys = y0; ys < y1; ys += STRIP) {
            int ye = ys + STRIP < y1 ? ys + STRIP : y1, rows = ye - ys, start = 0, y;
            memset(r->acc, 0, sizeof(float) * (size_t)w * (size_t)rows);
            for (i = 0; i <= n; i++) {
                int end = i == n || pts[i].x == APRESS_PT_MOVE, k;
                if (!end) continue;
                /* the subpath [start, i), closed */
                for (k = start; k < i; k++) {
                    float ax = pts[k].x, ay = pts[k].y, bx = pts[k + 1 < i ? k + 1 : start].x, by = pts[k + 1 < i ? k + 1 : start].y;
                    float dir = 1, dxdy;
                    int row, r0, r1;
                    if (ay == by) continue;
                    if (ay > by) {
                        float t = ax;
                        ax = bx, bx = t;
                        t = ay, ay = by, by = t;
                        dir = -1;
                    }
                    if (by <= (float)ys || ay >= (float)ye) continue;
                    dxdy = (bx - ax) / (by - ay);
                    r0 = ifloor(ay);
                    r1 = (int)apress_ceilf(by);
                    if (r0 < ys) r0 = ys;
                    if (r1 > ye) r1 = ye;
                    for (row = r0; row < r1; row++) {
                        float yt = (float)row > ay ? (float)row : ay, yb = (float)(row + 1) < by ? (float)(row + 1) : by;
                        float xt = ax + (yt - ay) * dxdy, xb = ax + (yb - ay) * dxdy, d = (yb - yt) * dir;
                        acc_span(r->acc + (size_t)(row - ys) * (size_t)w, w, xt - (float)ax0, xb - (float)ax0, d);
                    }
                }
                start = i + 1;
            }
            for (y = ys; y < ye; y++) {
                const float *acc = r->acc + (size_t)(y - ys) * (size_t)w;
                float s = 0;
                int x;
                for (x = ax0; x < x1; x++) {
                    float cov;
                    s += acc[x - ax0];
                    if (x < x0) continue;
                    cov = s < 0 ? -s : s;
                    if (r->eo) cov -= 2 * apress_floorf(cov * 0.5f), cov = cov > 1 ? 2 - cov : cov; /* R7: even-odd (a clip's ring) */
                    if (cov > 1) cov = 1;
                    if (cov > 0.002f && (float)y >= r->cy0 && (float)y < r->cy1 && (float)x >= r->cx0 && (float)x < r->cx1)
                        put(r, x, y, color, cov * alpha);
                }
            }
        }
    }
}

/* a circle as a polygon of the subpath being built, counter-clockwise */

APRESS_COLD static void circle_poly(ptvec *v, float cx, float cy, float rr) {
    int k, n = rr < 2 ? 8 : rr < 6 ? 12 : 20;
    pv_move(v);
    for (k = 0; k < n; k++) {
        float a = 2 * AP_PI * (float)k / (float)n;
        pv_add(v, cx + rr * apress_cosf(a), cy + rr * apress_sinf(a));
    }
}

/* a stroke as polygons of one orientation: a quad per segment and a disc per joint and cap */
APRESS_COLD static void r_stroke(void *user, const apress_pt *pts, int n, float w, uint32_t color, int closed) {
    rast *r = (rast *)user;
    float hw = w * 0.5f;
    int i, segs;
    if (n < 1 || !(w > 0)) return;
    if (hw < 0.35f) { /* hairlines: a wider line, lighter */
        color = (color & 0xFFFFFF00u) | (uint32_t)((float)(color & 255) * hw / 0.35f + 0.5f);
        hw = 0.35f;
    }
    r->tmp.n = 0;
    segs = closed ? n : n - 1;
    for (i = 0; i < segs; i++) {
        apress_pt a = pts[i], b = pts[(i + 1) % n];
        float dx = b.x - a.x, dy = b.y - a.y, len = apress_sqrtf(dx * dx + dy * dy), nx, ny;
        if (len < 1e-4f) continue;
        nx = -dy / len * hw;
        ny = dx / len * hw;
        pv_move(&r->tmp);
        /* counter-clockwise in a y-down space: a + n, b + n, b - n, a - n reversed as needed */
        pv_add(&r->tmp, a.x - nx, a.y - ny);
        pv_add(&r->tmp, b.x - nx, b.y - ny);
        pv_add(&r->tmp, b.x + nx, b.y + ny);
        pv_add(&r->tmp, a.x + nx, a.y + ny);
    }
    for (i = 0; i < n; i++) {
        if (!closed && n > 1 && (i == 0 || i == n - 1) && hw < 0.8f) continue; /* hairline ends: butt */
        circle_poly(&r->tmp, pts[i].x, pts[i].y, hw);
    }
    /* every quad and disc the same way round: the non-zero rule unites them */
    {
        int a = 0;
        while (a < r->tmp.n) {
            int b, k;
            float area = 0;
            while (a < r->tmp.n && r->tmp.p[a].x == APRESS_PT_MOVE) a++;
            b = a;
            while (b < r->tmp.n && r->tmp.p[b].x != APRESS_PT_MOVE) b++;
            for (k = a; k < b; k++) {
                apress_pt p = r->tmp.p[k], q = r->tmp.p[k + 1 < b ? k + 1 : a];
                area += p.x * q.y - q.x * p.y;
            }
            if (area < 0)
                for (k = 0; k < (b - a) / 2; k++) {
                    apress_pt t = r->tmp.p[a + k];
                    r->tmp.p[a + k] = r->tmp.p[b - 1 - k];
                    r->tmp.p[b - 1 - k] = t;
                }
            a = b;
        }
    }
    if (r->tmp.n >= 3) {
        ptvec keep = r->tmp;
        memset(&r->tmp, 0, sizeof r->tmp); /* r_fill does not use tmp: safe, but keep it ours */
        r_fill(r, keep.p, keep.n, color);
        r->tmp = keep;
    }
}

APRESS_COLD static void rrect_poly(ptvec *v, float x, float y, float w, float h, float rr, int reverse) {
    int corner, k, steps;
    float cxs[4], cys[4], a0[4];
    if (rr > w / 2) rr = w / 2;
    if (rr > h / 2) rr = h / 2;
    if (rr < 0) rr = 0;
    steps = rr < 1 ? 1 : rr < 4 ? 4 : 8;
    cxs[0] = x + w - rr, cys[0] = y + rr, a0[0] = -AP_PI / 2;
    cxs[1] = x + w - rr, cys[1] = y + h - rr, a0[1] = 0;
    cxs[2] = x + rr, cys[2] = y + h - rr, a0[2] = AP_PI / 2;
    cxs[3] = x + rr, cys[3] = y + rr, a0[3] = AP_PI;
    pv_move(v);
    {
        int start = v->n;
        for (corner = 0; corner < 4; corner++)
            for (k = 0; k <= steps; k++) {
                float a = a0[corner] + (AP_PI / 2) * (float)k / (float)steps;
                pv_add(v, cxs[corner] + rr * apress_cosf(a), cys[corner] + rr * apress_sinf(a));
            }
        if (reverse)
            for (k = 0; k < (v->n - start) / 2; k++) {
                apress_pt t = v->p[start + k];
                v->p[start + k] = v->p[v->n - 1 - k];
                v->p[v->n - 1 - k] = t;
            }
    }
}

APRESS_COLD static void r_rect(void *user, float x, float y, float w, float h, float radius, uint32_t fill, uint32_t stroke, float sw) {
    rast *r = (rast *)user;
    if (!(w > 0 && h > 0)) return;
    if (fill & 255) {
        if (radius <= 0.01f && x > -1e6f && x < 1e6f && y > -1e6f && y < 1e6f && w < 1e6f && h < 1e6f && x == (float)(int)x &&
            y == (float)(int)y && w == (float)(int)w && h == (float)(int)h) { /* in range before any cast to int */
            /* a pixel-aligned rectangle: straight to the pixels */
            int x0 = (int)AP_MAX(x, r->cx0), y0 = (int)AP_MAX(y, r->cy0), x1 = (int)AP_MIN(x + w, r->cx1), y1 = (int)AP_MIN(y + h, r->cy1), yy, xx;
            float a = (float)(fill & 255) / 255.0f;
            in_picture(r, &x0, &y0, &x1, &y1);
            for (yy = y0; yy < y1; yy++)
                for (xx = x0; xx < x1; xx++) put(r, xx, yy, fill, a);
        } else {
            r->tmp.n = 0;
            rrect_poly(&r->tmp, x, y, w, h, radius, 0);
            {
                ptvec keep = r->tmp;
                memset(&r->tmp, 0, sizeof r->tmp);
                r_fill(r, keep.p, keep.n, fill);
                r->tmp = keep;
            }
        }
    }
    if ((stroke & 255) && sw > 0) {
        float hw = sw / 2;
        r->tmp.n = 0;
        rrect_poly(&r->tmp, x - hw, y - hw, w + sw, h + sw, radius + hw, 0);
        if (w > sw && h > sw) rrect_poly(&r->tmp, x + hw, y + hw, w - sw, h - sw, radius > hw ? radius - hw : 0, 1);
        {
            ptvec keep = r->tmp;
            memset(&r->tmp, 0, sizeof r->tmp);
            r_fill(r, keep.p, keep.n, stroke);
            r->tmp = keep;
        }
    }
}

APRESS_COLD static void r_image(void *user, const uint8_t *rgba, int iw, int ih, int stride, float x, float y, float w, float h, float radius) {
    rast *r = (rast *)user;
    int x0 = ifloor(AP_MAX(x, r->cx0)), y0 = ifloor(AP_MAX(y, r->cy0)), x1 = (int)apress_ceilf(AP_MIN(x + w, r->cx1));
    int y1 = (int)apress_ceilf(AP_MIN(y + h, r->cy1)), px, py;
    if (!(w > 0 && h > 0) || iw <= 0 || ih <= 0) return;
    in_picture(r, &x0, &y0, &x1, &y1);
    for (py = y0; py < y1; py++)
        for (px = x0; px < x1; px++) {
            float u = ((float)px + 0.5f - x) / w * (float)iw - 0.5f, v = ((float)py + 0.5f - y) / h * (float)ih - 0.5f, fu, fv, cov = 1;
            int iu = ifloor(u), iv = ifloor(v), k, s[4][2];
            float col[4] = {0, 0, 0, 0};
            fu = u - (float)iu;
            fv = v - (float)iv;
            s[0][0] = iu, s[0][1] = iv, s[1][0] = iu + 1, s[1][1] = iv, s[2][0] = iu, s[2][1] = iv + 1, s[3][0] = iu + 1, s[3][1] = iv + 1;
            for (k = 0; k < 4; k++) {
                int sx = s[k][0] < 0 ? 0 : s[k][0] >= iw ? iw - 1 : s[k][0], sy = s[k][1] < 0 ? 0 : s[k][1] >= ih ? ih - 1 : s[k][1];
                const uint8_t *p = rgba + (size_t)sy * (size_t)stride + (size_t)sx * 4;
                float wt = (k & 1 ? fu : 1 - fu) * (k & 2 ? fv : 1 - fv);
                col[0] += p[0] * wt;
                col[1] += p[1] * wt;
                col[2] += p[2] * wt;
                col[3] += p[3] * wt;
            }
            if (radius > 0) { /* the round corners, anti-aliased */
                float cxp = (float)px + 0.5f, cyp = (float)py + 0.5f, qx = 0, qy = 0;
                if (cxp < x + radius) qx = x + radius - cxp;
                else if (cxp > x + w - radius) qx = cxp - (x + w - radius);
                if (cyp < y + radius) qy = y + radius - cyp;
                else if (cyp > y + h - radius) qy = cyp - (y + h - radius);
                if (qx > 0 && qy > 0) {
                    float dist = apress_sqrtf(qx * qx + qy * qy);
                    cov = radius - dist + 0.5f;
                    if (cov < 0) cov = 0;
                    if (cov > 1) cov = 1;
                }
            }
            {
                uint32_t c = (uint32_t)(col[0] + 0.5f) << 24 | (uint32_t)(col[1] + 0.5f) << 16 | (uint32_t)(col[2] + 0.5f) << 8 | 255u;
                put(r, px, py, c, cov * col[3] / 255.0f);
            }
        }
}

APRESS_COLD static void r_clip(void *user, float x, float y, float w, float h) {
    rast *r = (rast *)user;
    if (w <= 0 || h <= 0) {
        r->cx0 = 0;
        r->cy0 = 0;
        r->cx1 = (float)r->w;
        r->cy1 = (float)r->h;
    } else {
        r->cx0 = AP_MAX(0, x);
        r->cy0 = AP_MAX(0, y);
        r->cx1 = AP_MIN((float)r->w, x + w);
        r->cy1 = AP_MIN((float)r->h, y + h);
    }
}

/* ---------------------------------------------------------------- pictures of our own (R6) */

/* What a sink cannot draw (it fills and strokes in one colour): a radial gradient, a COLR version 1 glyph, an image at
 * an opacity, made here as pixels (the coverage of each outline times its paint, evaluated at every pixel, composited
 * premultiplied) and given to the sink's image(). For our own rasterizer the pixels are freed at once; for a sink of
 * its own (the studio's, which may draw them later) they stay in the document's arena, made once for a scale. */

/* the coverage (0 - 255, in a byte of four) of a polygon in pixels within the w x h cells from (x0, y0) */
APRESS_COLD static uint8_t *pic_cover(const apress_pt *pts, int n, int x0, int y0, int w, int h) {
    rast r;
    apress_pt *q = (apress_pt *)malloc(sizeof(apress_pt) * (size_t)(n > 0 ? n : 1));
    int i;
    memset(&r, 0, sizeof r);
    r.w = w, r.h = h;
    r.px = (uint8_t *)calloc((size_t)w * (size_t)h, 4);
    if (!q || !r.px) {
        free(q);
        free(r.px);
        return NULL;
    }
    for (i = 0; i < n; i++) q[i] = pts[i], q[i].x = pts[i].x == APRESS_PT_MOVE ? APRESS_PT_MOVE : pts[i].x - (float)x0, q[i].y -= pts[i].x == APRESS_PT_MOVE ? 0 : (float)y0;
    r_clip(&r, 0, 0, -1, -1);
    r_fill(&r, q, n, 0xFFFFFFFFu);
    free(q);
    free(r.acc);
    free(r.tmp.p);
    return r.px;
}

APRESS_COLD static int m_inv(const float *m, float *o) {
    float det = m[0] * m[3] - m[1] * m[2];
    if (!(det > 1e-12f || det < -1e-12f)) return -1;
    o[0] = m[3] / det, o[1] = -m[1] / det, o[2] = -m[2] / det, o[3] = m[0] / det;
    o[4] = -(o[0] * m[4] + o[2] * m[5]), o[5] = -(o[1] * m[4] + o[3] * m[5]);
    return 0;
}

/* the colour of stops at t (padded at both ends), premultiplied (out: r g b a, 0 - 1): a transparent stop takes its
 * neighbour's colour, as CSS and COLR interpolate */
APRESS_COLD static void pic_stops(const apress_pdf_stop *st, int n, float t, float *out) {
    int i, q;
    float u = 0, a0, a1;
    uint32_t c0, c1;
    if (t <= st[0].offset || n == 1) i = 1, u = 0, c0 = c1 = st[0].rgba;
    else {
        for (i = 1; i < n && t > st[i].offset; i++) {}
        if (i == n) c0 = c1 = st[n - 1].rgba;
        else c0 = st[i - 1].rgba, c1 = st[i].rgba, u = st[i].offset > st[i - 1].offset ? (t - st[i - 1].offset) / (st[i].offset - st[i - 1].offset) : 1;
    }
    a0 = (float)(c0 & 255) / 255.0f, a1 = (float)(c1 & 255) / 255.0f;
    for (q = 0; q < 3; q++)
        out[q] = ((float)((c0 >> (24 - 8 * q)) & 255) * a0 * (1 - u) + (float)((c1 >> (24 - 8 * q)) & 255) * a1 * u) / 255.0f;
    out[3] = a0 * (1 - u) + a1 * u;
}

/* t of the point (u, v) of a gradient's space: linear (c: x0 y0 x1 y1) its place along the axis; radial (x0 y0 r0 x1 y1
 * r1) the largest t whose circle passes through it with a radius >= 0 (PDF's, CSS's and COLR's two circles). -1: none */
APRESS_COLD static int pic_t(int kind, const float *c, float u, float v, float *t) {
    if (kind == 1) {
        float ax = c[2] - c[0], ay = c[3] - c[1], l2 = ax * ax + ay * ay;
        *t = l2 > 0 ? ((u - c[0]) * ax + (v - c[1]) * ay) / l2 : 1;
        return 0;
    } else {
        float cdx = c[3] - c[0], cdy = c[4] - c[1], dr = c[5] - c[2], pdx = u - c[0], pdy = v - c[1];
        float a = cdx * cdx + cdy * cdy - dr * dr, b = pdx * cdx + pdy * cdy + c[2] * dr, cc = pdx * pdx + pdy * pdy - c[2] * c[2];
        if (a > -1e-6f && a < 1e-6f) {
            if (b > -1e-9f && b < 1e-9f) return -1;
            *t = cc / (2 * b);
            return c[2] + *t * dr >= 0 ? 0 : -1;
        } else {
            float disc = b * b - a * cc, sq, t1, t2;
            if (disc < 0) return -1;
            sq = apress_sqrtf(disc), t1 = (b + sq) / a, t2 = (b - sq) / a;
            if (t1 < t2) {
                float x = t1;
                t1 = t2, t2 = x;
            }
            if (c[2] + t1 * dr >= 0) *t = t1;
            else if (c[2] + t2 * dr >= 0) *t = t2;
            else return -1;
            return 0;
        }
    }
}

/* one paint over the picture (premultiplied floats, w x h from (x0, y0)) where cov (and cov2) covers it: a colour
 * (kind 0, st[0]) or a gradient whose space inv takes the pixels' centres into */
APRESS_COLD static void pic_paint(float *acc, int w, int h, int x0, int y0, const uint8_t *cov, const uint8_t *cov2, int kind, const float *c,
                                  const float *inv, const apress_pdf_stop *st, int n) {
    int x, y, q;
    float col[4];
    if (kind == 0) pic_stops(st, 1, 0, col);
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            size_t i = (size_t)y * (size_t)w + (size_t)x;
            float cv = cov ? (float)cov[i * 4] / 255.0f : 1, k, *p = acc + i * 4;
            if (cov2) cv *= (float)cov2[i * 4] / 255.0f;
            if (cv <= 0) continue;
            if (kind) {
                float X = (float)(x0 + x) + 0.5f, Y = (float)(y0 + y) + 0.5f, t;
                if (pic_t(kind, c, inv[0] * X + inv[2] * Y + inv[4], inv[1] * X + inv[3] * Y + inv[5], &t)) continue;
                pic_stops(st, n, t, col);
            }
            k = 1 - col[3] * cv;
            for (q = 0; q < 4; q++) p[q] = col[q] * cv + p[q] * k;
        }
}

/* the picture's floats as straight RGBA8: into the arena (a sink of its own) or the heap (ours: freed after) */
APRESS_COLD static uint8_t *pic_bytes(sctx *c, const float *acc, int w, int h, int ours) {
    size_t n = (size_t)w * (size_t)h, i;
    uint8_t *px = ours ? (uint8_t *)malloc(n * 4) : (uint8_t *)apress_alloc(&c->d->A, n * 4);
    int q;
    if (!px) return NULL;
    for (i = 0; i < n; i++) {
        const float *p = acc + i * 4;
        float a = p[3] > 1 ? 1 : p[3];
        for (q = 0; q < 3; q++) {
            float v = a > 0 ? p[q] / a : 0;
            px[i * 4 + q] = (uint8_t)(v >= 1 ? 255 : v <= 0 ? 0 : v * 255 + 0.5f);
        }
        px[i * 4 + 3] = (uint8_t)(a <= 0 ? 0 : a * 255 + 0.5f);
    }
    return px;
}

/* a picture already made for this (a sink of its own) */
APRESS_COLD static apress_pic *pic_find(sctx *c, int kind, const void *key, const apress_ttf *t, unsigned g, float s, float a, uint32_t fg, float ox, float oy) {
    apress_pic *p;
    for (p = c->d->pics; p; p = p->next)
        if (p->kind == kind && p->key == key && p->ttf == t && p->g == g && p->s == s && p->a == a && p->fg == fg && p->ox == ox && p->oy == oy) return p;
    return NULL;
}

APRESS_COLD static apress_pic *pic_keep(sctx *c, int kind, const void *key, const apress_ttf *t, unsigned g, float s, float a, uint32_t fg, float ox, float oy) {
    apress_pic *p = (apress_pic *)apress_alloc(&c->d->A, sizeof *p);
    if (!p) return NULL;
    p->kind = kind, p->key = key, p->ttf = t, p->g = g, p->s = s, p->a = a, p->fg = fg, p->ox = ox, p->oy = oy;
    p->next = c->d->pics;
    c->d->pics = p;
    return p;
}

typedef struct pic_glyph { /* an outline in pixels: font units through m */
    ptvec *v;
    float m[6], px, py;
} pic_glyph;

APRESS_COLD static void pic_glyph_cb(void *user, int op, float x, float y, float cx, float cy) {
    pic_glyph *g = (pic_glyph *)user;
    float X = g->m[0] * x + g->m[2] * y + g->m[4], Y = g->m[1] * x + g->m[3] * y + g->m[5];
    if (op == APRESS_OUT_MOVE) {
        pv_move(g->v);
        pv_add(g->v, X, Y);
    } else if (op == APRESS_OUT_LINE)
        pv_add(g->v, X, Y);
    else if (op == APRESS_OUT_QUAD)
        flat_quad(g->v, g->px, g->py, g->m[0] * cx + g->m[2] * cy + g->m[4], g->m[1] * cx + g->m[3] * cy + g->m[5], X, Y);
    if (op != APRESS_OUT_CLOSE) g->px = X, g->py = Y;
}

/* the coverage of a glyph's outline through m (pixels from the picture's (x0, y0)); the whole picture for NOCLIP */
APRESS_COLD static uint8_t *pic_glyph_cover(const apress_ttf *t, unsigned gid, const float *m, int x0, int y0, int w, int h) {
    ptvec v;
    pic_glyph g;
    uint8_t *cov;
    if (gid == APRESS_COLR_NOCLIP) return NULL;
    memset(&v, 0, sizeof v);
    memset(&g, 0, sizeof g);
    g.v = &v;
    memcpy(g.m, m, sizeof g.m);
    apress_ttf_outline(t, gid, pic_glyph_cb, &g);
    cov = v.n >= 3 ? pic_cover(v.p, v.n, x0, y0, w, h) : (uint8_t *)calloc((size_t)w * (size_t)h, 4);
    free(v.p);
    return cov;
}

/* a COLR version 1 glyph at the pen (x, baseline y; pixels), gs pixels a font unit, turned by angle: 0 when drawn */
APRESS_COLD static int pic_colr(sctx *c, const apress_ttf *t, unsigned g, float gs, float angle, uint32_t fg, float x, float y) {
    int ours = c->s->fill == r_fill, i, k, n, has_box, x0, y0, w, h;
    apress_pic *p = ours ? NULL : pic_find(c, 1, NULL, t, g, gs, angle, fg, 0, 0);
    float box[4], B[6], co = apress_cosf(angle), si = apress_sinf(angle), bx0 = 1e30f, by0 = 1e30f, bx1 = -1e30f, by1 = -1e30f, *acc;
    apress_colr_fill *F;
    uint8_t *px;
    if (p) {
        if (p->ok) c->s->image(c->s->user, p->px, p->w, p->h, p->w * 4, x + p->x0, y + p->y0, (float)p->w, (float)p->h, 0);
        return p->ok ? 0 : -1;
    }
    if (!(F = (apress_colr_fill *)malloc(sizeof *F * 256))) return -1;
    n = apress_ttf_colr_paint(t, g, F, 256, box, &has_box);
    if (!has_box) {
        const apress_ttf_info *in = apress_ttf_get_info(t);
        for (k = 0; k < 4; k++) box[k] = (float)in->bbox[k];
    }
    /* font units (y up) into pixels from the pen (y down), turned clockwise as seen */
    B[0] = gs * co, B[1] = gs * si, B[2] = gs * si, B[3] = -gs * co, B[4] = 0, B[5] = 0;
    for (k = 0; k < 4; k++) {
        float u = box[k & 1 ? 2 : 0], v = box[k & 2 ? 3 : 1], X = B[0] * u + B[2] * v, Y = B[1] * u + B[3] * v;
        bx0 = AP_MIN(bx0, X), bx1 = AP_MAX(bx1, X), by0 = AP_MIN(by0, Y), by1 = AP_MAX(by1, Y);
    }
    x0 = ifloor(bx0), y0 = ifloor(by0), w = (int)apress_ceilf(bx1) - x0, h = (int)apress_ceilf(by1) - y0;
    if (n <= 0 || w <= 0 || h <= 0 || w > 2048 || h > 2048 || !(acc = (float *)calloc((size_t)w * (size_t)h, 4 * sizeof(float)))) {
        free(F);
        if (!ours && (p = pic_keep(c, 1, NULL, t, g, gs, angle, fg, 0, 0)) != NULL) p->ok = 0;
        return -1;
    }
    for (i = 0; i < n; i++) {
        const apress_colr_fill *f = &F[i];
        apress_pdf_stop st[APRESS_COLR_STOPS];
        float M[6], G[6], inv[6];
        uint8_t *cov, *cov2 = NULL;
        for (k = 0; k < f->n; k++) st[k].offset = f->off[k], st[k].rgba = f->fg[k] ? (fg & 0xFFFFFF00u) | (f->rgba[k] & 255) : f->rgba[k];
        memcpy(M, B, sizeof M);
        { /* B after the fill's matrices */
            float T[6];
            T[0] = B[0] * f->m[0] + B[2] * f->m[1], T[1] = B[1] * f->m[0] + B[3] * f->m[1], T[2] = B[0] * f->m[2] + B[2] * f->m[3];
            T[3] = B[1] * f->m[2] + B[3] * f->m[3], T[4] = B[0] * f->m[4] + B[2] * f->m[5], T[5] = B[1] * f->m[4] + B[3] * f->m[5];
            memcpy(M, T, sizeof M);
            G[0] = B[0] * f->g[0] + B[2] * f->g[1], G[1] = B[1] * f->g[0] + B[3] * f->g[1], G[2] = B[0] * f->g[2] + B[2] * f->g[3];
            G[3] = B[1] * f->g[2] + B[3] * f->g[3], G[4] = B[0] * f->g[4] + B[2] * f->g[5], G[5] = B[1] * f->g[4] + B[3] * f->g[5];
        }
        cov = pic_glyph_cover(t, f->gid, M, x0, y0, w, h);
        if (f->has2) {
            float M2[6];
            M2[0] = B[0] * f->m2[0] + B[2] * f->m2[1], M2[1] = B[1] * f->m2[0] + B[3] * f->m2[1], M2[2] = B[0] * f->m2[2] + B[2] * f->m2[3];
            M2[3] = B[1] * f->m2[2] + B[3] * f->m2[3], M2[4] = B[0] * f->m2[4] + B[2] * f->m2[5], M2[5] = B[1] * f->m2[4] + B[3] * f->m2[5];
            cov2 = pic_glyph_cover(t, f->gid2, M2, x0, y0, w, h);
        }
        if ((f->gid == APRESS_COLR_NOCLIP || cov) && (!f->kind || !m_inv(G, inv)))
            pic_paint(acc, w, h, x0, y0, cov, cov2, f->kind, f->c, inv, st, f->n);
        free(cov);
        free(cov2);
    }
    free(F);
    px = pic_bytes(c, acc, w, h, ours);
    free(acc);
    if (!px) return -1;
    c->s->image(c->s->user, px, w, h, w * 4, x + (float)x0, y + (float)y0, (float)w, (float)h, 0);
    if (ours) free(px);
    else if ((p = pic_keep(c, 1, NULL, t, g, gs, angle, fg, 0, 0)) != NULL)
        p->px = px, p->w = w, p->h = h, p->x0 = (float)x0, p->y0 = (float)y0, p->ok = 1;
    return 0;
}

/* a path's radial gradient (deco), the path flattened in c->v (pixels): its coverage times the gradient, within the
 * page and the clip in force */
APRESS_COLD static void pic_radial(sctx *c, const apress_item *it, float dx, float dy) {
    const apress_deco *g = it->u.path.deco;
    int ours = c->s->fill == r_fill, i, x0, y0, w, h;
    float k = c->scale, bx0 = 1e30f, by0 = 1e30f, bx1 = -1e30f, by1 = -1e30f, G[6], inv[6], *acc, ox = it->x + dx, oy = it->y + dy;
    apress_pic *p = ours ? NULL : pic_find(c, 2, g, NULL, 0, k, 0, 0, ox, oy);
    uint8_t *cov, *px;
    if (p) {
        if (p->ok) c->s->image(c->s->user, p->px, p->w, p->h, p->w * 4, p->x0, p->y0, (float)p->w, (float)p->h, 0);
        return;
    }
    for (i = 0; i < c->v.n; i++) {
        if (c->v.p[i].x == APRESS_PT_MOVE) continue;
        bx0 = AP_MIN(bx0, c->v.p[i].x), bx1 = AP_MAX(bx1, c->v.p[i].x), by0 = AP_MIN(by0, c->v.p[i].y), by1 = AP_MAX(by1, c->v.p[i].y);
    }
    if (c->nclip > 0 && c->nclip <= 16) { /* within the clip in force */
        const float *r = c->clip[c->nclip - 1];
        bx0 = AP_MAX(bx0, r[0]), by0 = AP_MAX(by0, r[1]), bx1 = AP_MIN(bx1, r[2]), by1 = AP_MIN(by1, r[3]);
    }
    bx0 = AP_MAX(bx0, 0), by0 = AP_MAX(by0, 0), bx1 = AP_MIN(bx1, c->d->pw * k), by1 = AP_MIN(by1, c->d->ph * k);
    if (!(bx1 > bx0 && by1 > by0)) return;
    x0 = ifloor(bx0), y0 = ifloor(by0), w = (int)apress_ceilf(bx1) - x0, h = (int)apress_ceilf(by1) - y0;
    if (w <= 0 || h <= 0 || (size_t)w * (size_t)h > ((size_t)40 << 20)) return;
    /* the gradient's space into pixels: its matrix, from the item's place, at the scale; R7: a linear one's the item's own */
    G[0] = g->radial ? g->m[0] * k : k, G[1] = g->radial ? g->m[1] * k : 0, G[2] = g->radial ? g->m[2] * k : 0, G[3] = g->radial ? g->m[3] * k : k;
    G[4] = ((g->radial ? g->m[4] : 0) + ox) * k, G[5] = ((g->radial ? g->m[5] : 0) + oy) * k;
    if (m_inv(G, inv) || !(acc = (float *)calloc((size_t)w * (size_t)h, 4 * sizeof(float)))) return;
    if ((cov = pic_cover(c->v.p, c->v.n, x0, y0, w, h)) != NULL) {
        apress_pdf_stop st[8];
        int n = g->nstops > 8 ? 8 : g->nstops;
        for (i = 0; i < n; i++) st[i] = g->stops[i], st[i].rgba = (st[i].rgba & 0xFFFFFF00u) | ((st[i].rgba & 255) * (it->fill & 255) / 255);
        float lin[4];
        lin[0] = g->gx0, lin[1] = g->gy0, lin[2] = g->gx1, lin[3] = g->gy1;
        pic_paint(acc, w, h, x0, y0, cov, NULL, g->radial ? 2 : 1, g->radial ? g->rc : lin, inv, st, n);
        free(cov);
    }
    px = pic_bytes(c, acc, w, h, ours);
    free(acc);
    if (!px) return;
    c->s->image(c->s->user, px, w, h, w * 4, (float)x0, (float)y0, (float)w, (float)h, 0);
    if (ours) free(px);
    else if ((p = pic_keep(c, 2, g, NULL, 0, k, 0, 0, ox, oy)) != NULL) p->px = px, p->w = w, p->h = h, p->x0 = (float)x0, p->y0 = (float)y0, p->ok = 1;
}

/* R7: a picture of n pixels kept to the next drawing (a sink may draw it late) */
APRESS_COLD static uint8_t *tmp_px(apress_doc *d, size_t n) {
    void **b = (void **)malloc(sizeof(void *) * 2 + n);
    if (!b) return NULL;
    b[0] = d->rtmp, d->rtmp = b;
    return (uint8_t *)(b + 2);
}

APRESS_COLD void apress_render_tmp_free(apress_doc *d) {
    while (d && d->rtmp) {
        void **b = (void **)d->rtmp;
        d->rtmp = b[0];
        free(b);
    }
}

/* R7: a blurred box-shadow in pixels: its colour at the profile's alpha for each pixel's distance out from the plateau
 * (from its round corners' circles at its corners), over the plateau grown by the fade, or the box it covers (inset):
 * the very field the PDF's strips and corners draw */
APRESS_COLD static void pic_shadow(sctx *c, const apress_item *it, float dx, float dy) {
    const apress_deco *g = it->u.deco;
    int ours = c->s->fill == r_fill, x, y, x0, y0, w, h, j;
    float k = c->scale, ox = it->x + dx, oy = it->y + dy, W = g->rc[0], r[4], b[4], A = (float)(it->fill & 255) / 255.0f, hx = it->w / 2, hy = it->h / 2;
    apress_pic *p = ours ? NULL : pic_find(c, 4, g, NULL, 0, k, 0, it->fill, ox, oy);
    uint8_t *px;
    if (p) {
        if (p->ok) c->s->image(c->s->user, p->px, p->w, p->h, p->w * 4, p->x0, p->y0, (float)p->w, (float)p->h, 0);
        return;
    }
    if (!(W > 0) || g->nstops < 2) return;
    apress_pdf_radii(it->w, it->h, g->r, r);
    if (g->shadow == 2) b[0] = ox + g->m[0], b[1] = oy + g->m[1], b[2] = b[0] + g->m[2], b[3] = b[1] + g->m[3];
    else b[0] = ox - W, b[1] = oy - W, b[2] = ox + it->w + W, b[3] = oy + it->h + W;
    for (j = 0; j < 4; j++) b[j] *= k;
    if (c->nclip > 0 && c->nclip <= 16) { /* within the clip in force */
        const float *q = c->clip[c->nclip - 1];
        b[0] = AP_MAX(b[0], q[0]), b[1] = AP_MAX(b[1], q[1]), b[2] = AP_MIN(b[2], q[2]), b[3] = AP_MIN(b[3], q[3]);
    }
    b[0] = AP_MAX(b[0], 0), b[1] = AP_MAX(b[1], 0), b[2] = AP_MIN(b[2], c->d->pw * k), b[3] = AP_MIN(b[3], c->d->ph * k);
    x0 = ifloor(b[0]), y0 = ifloor(b[1]), w = (int)apress_ceilf(b[2]) - x0, h = (int)apress_ceilf(b[3]) - y0;
    if (w <= 0 || h <= 0 || (size_t)w * (size_t)h > ((size_t)40 << 20)) return;
    if (!(px = ours ? (uint8_t *)malloc((size_t)w * (size_t)h * 4) : (uint8_t *)apress_alloc(&c->d->A, (size_t)w * (size_t)h * 4))) return;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            float qx = ((float)(x0 + x) + 0.5f) / k - ox - hx, qy = ((float)(y0 + y) + 0.5f) / k - oy - hy, rr = r[qx < 0 ? (qy < 0 ? 0 : 3) : qy < 0 ? 1 : 2];
            float ax = apress_fabsf(qx) - (hx - rr), ay = apress_fabsf(qy) - (hy - rr), mx = AP_MAX(ax, 0), my = AP_MAX(ay, 0), t, v, f;
            uint8_t *o = px + ((size_t)y * (size_t)w + (size_t)x) * 4;
            t = (apress_sqrtf(mx * mx + my * my) + AP_MIN(AP_MAX(ax, ay), 0) - rr) / W * (float)(g->nstops - 1);
            t = t < 0 ? 0 : t > (float)(g->nstops - 1) ? (float)(g->nstops - 1) : t;
            j = (int)t, j = j >= g->nstops - 1 ? g->nstops - 2 : j, f = t - (float)j;
            v = ((float)(g->stops[j].rgba & 255) * (1 - f) + (float)(g->stops[j + 1].rgba & 255) * f) / 255.0f;
            o[0] = (uint8_t)(it->fill >> 24), o[1] = (uint8_t)(it->fill >> 16), o[2] = (uint8_t)(it->fill >> 8), o[3] = (uint8_t)(A * v * 255 + 0.5f);
        }
    c->s->image(c->s->user, px, w, h, w * 4, (float)x0, (float)y0, (float)w, (float)h, 0);
    if (ours) free(px);
    else if ((p = pic_keep(c, 4, g, NULL, 0, k, 0, it->fill, ox, oy)) != NULL) p->px = px, p->w = w, p->h = h, p->x0 = (float)x0, p->y0 = (float)y0, p->ok = 1;
}

/* R7: what a shaped clip holds, on a sink of others: drawn through our rasterizer into a picture of its own (the clip's
 * box within the clip in force; transparent at first), the clip's coverage its mask, then given to the sink */
APRESS_COLD static void cap_draw(sctx *c) {
    const apress_item *cl = &c->cap[0].it;
    float k = c->scale, b[4];
    int x0, y0, w, h, i;
    rast r;
    apress_sink s;
    sctx c2;
    b[0] = (cl->x + c->cap[0].dx) * k, b[1] = (cl->y + c->cap[0].dy) * k, b[2] = b[0] + cl->w * k, b[3] = b[1] + cl->h * k;
    if (c->nclip > 0 && c->nclip <= 16) {
        const float *q = c->clip[c->nclip - 1];
        b[0] = AP_MAX(b[0], q[0]), b[1] = AP_MAX(b[1], q[1]), b[2] = AP_MIN(b[2], q[2]), b[3] = AP_MIN(b[3], q[3]);
    }
    b[0] = AP_MAX(b[0], 0), b[1] = AP_MAX(b[1], 0), b[2] = AP_MIN(b[2], c->d->pw * k), b[3] = AP_MIN(b[3], c->d->ph * k);
    x0 = ifloor(b[0]), y0 = ifloor(b[1]), w = (int)apress_ceilf(b[2]) - x0, h = (int)apress_ceilf(b[3]) - y0;
    c->cdepth = 0;
    if (w > 0 && h > 0 && (size_t)w * (size_t)h <= ((size_t)40 << 20)) {
        memset(&r, 0, sizeof r);
        memset(&s, 0, sizeof s);
        memset(&c2, 0, sizeof c2);
        r.w = w, r.h = h, r.alpha = 1;
        if ((r.px = tmp_px(c->d, (size_t)w * (size_t)h * 4)) != NULL) {
            memset(r.px, 0, (size_t)w * (size_t)h * 4);
            r_clip(&r, 0, 0, -1, -1);
            s.user = &r, s.fill = r_fill, s.stroke = r_stroke, s.rect = r_rect, s.image = r_image, s.clip = r_clip;
            c2.d = c->d, c2.s = &s, c2.scale = k, c2.unclip.kind = IT_UNCLIP;
            for (i = 0; i < c->ncap; i++) sink_item(&c2, &c->cap[i].it, c->cap[i].dx - (float)x0 / k, c->cap[i].dy - (float)y0 / k);
            while (c2.nclip > 0) sink_item(&c2, &c2.unclip, 0, 0);
            for (i = 0; i < w * h; i++) { /* straight alpha for the sink */
                uint8_t *p = r.px + (size_t)i * 4;
                int q;
                for (q = 0; q < 3 && p[3] && p[3] < 255; q++) p[q] = (uint8_t)AP_MIN(255, (p[q] * 255 + p[3] / 2) / p[3]);
            }
            c->s->image(c->s->user, r.px, w, h, w * 4, (float)x0, (float)y0, (float)w, (float)h, 0);
        }
        free(c2.v.p);
        free(r.acc);
        free(r.tmp.p);
    }
    c->ncap = 0;
}

/* an image at an opacity: its pixels' alphas scaled */
APRESS_COLD static void pic_faded(sctx *c, const apress_image *im, const apress_item *it, float dx, float dy) {
    int ours = c->s->fill == r_fill;
    float k = c->scale, a = 1 - it->c;
    apress_pic *p = ours ? NULL : pic_find(c, 3, im, NULL, 0, a, 0, 0, 0, 0);
    size_t n = (size_t)im->w * (size_t)im->h, i;
    uint8_t *px = p ? p->px : ours ? (uint8_t *)malloc(n * 4) : (uint8_t *)apress_alloc(&c->d->A, n * 4);
    if (a <= 0 || !px) {
        if (ours) free(px);
        return;
    }
    if (!p) {
        memcpy(px, im->rgba, n * 4);
        for (i = 0; i < n; i++) px[i * 4 + 3] = (uint8_t)((float)px[i * 4 + 3] * a + 0.5f);
        if (!ours && (p = pic_keep(c, 3, im, NULL, 0, a, 0, 0, 0, 0)) != NULL) p->px = px, p->ok = 1;
    }
    c->s->image(c->s->user, px, im->w, im->h, im->w * 4, (it->x + dx) * k, (it->y + dy) * k, it->w * k, it->h * k, it->a * k);
    if (ours) free(px);
}

APRESS_COLD int apress_render_rgba(apress_doc *d, int page, float scale, uint8_t **out, int *ow, int *oh) {
    rast r;
    apress_sink s;
    int w, h, i, rc;
    if (out) *out = NULL;
    if (!d || !out || page < 0 || page >= d->npages || !(scale > 0.05f && scale <= 16)) return -1;
    w = (int)(d->pw * scale); /* every pixel inside the page: a full-bleed ground to the last column and row (no white fringe) */
    h = (int)(d->ph * scale);
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (w < 1 || h < 1 || (size_t)w * (size_t)h > ((size_t)80 << 20)) return -1;
    memset(&r, 0, sizeof r);
    r.w = w;
    r.h = h;
    r.px = (uint8_t *)malloc((size_t)w * (size_t)h * 4);
    if (!r.px) return -1;
    for (i = 0; i < w * h; i++) {
        r.px[i * 4] = (uint8_t)(d->th->page >> 24);
        r.px[i * 4 + 1] = (uint8_t)(d->th->page >> 16);
        r.px[i * 4 + 2] = (uint8_t)(d->th->page >> 8);
        r.px[i * 4 + 3] = 255;
    }
    r_clip(&r, 0, 0, -1, -1);
    memset(&s, 0, sizeof s);
    s.user = &r;
    s.fill = r_fill;
    s.stroke = r_stroke;
    s.rect = r_rect;
    s.image = r_image;
    s.clip = r_clip;
    rc = apress_render_sink(d, page, scale, &s);
    free(r.acc);
    free(r.tmp.p);
    if (rc) {
        free(r.px);
        return -1;
    }
    *out = r.px;
    *ow = w;
    *oh = h;
    return 0;
}

APRESS_COLD int apress_render_png(apress_doc *d, int page, float dpi, uint8_t **png, size_t *size) {
    uint8_t *px;
    int w, h;
    apress_buf b;
    if (png) *png = NULL;
    if (!png || !size || apress_render_rgba(d, page, dpi / 72.0f, &px, &w, &h)) return -1;
    memset(&b, 0, sizeof b);
    if (apress_png_encode(px, w, h, w * 4, 0, &b)) {
        free(px);
        apress_buf_free(&b);
        return -1;
    }
    free(px);
    *png = b.p;
    *size = b.n;
    return 0;
}

/* ---------------------------------------------------------------- self-test */

static const char SAMPLE[] =
    "---\ntitle: 自检 Self-test\nauthor: Acuens\ntoc: true\nnumber_headings: true\n---\n"
    "# 第一章 Chapter one\n\n正文包含**加粗**、*倾斜*、==高亮==、~~删除~~、`code` 与公式 $E = mc^2$，"
    "以及脚注[^a]与链接 [two](#two)。A Latin paragraph that is long enough to wrap onto a second line.\n\n"
    "[^a]: 脚注内容 The footnote.\n\n"
    "## Two {#two}\n\n- 项目 one\n- [x] done\n  1. nested\n\n> 引用 A quote.\n\n"
    "| A | B | C |\n|:--|:-:|--:|\n| 1 | 2 | 3 |\n| 四 | 五 | 六 |\n\n"
    "```c\nint main(void) { return 0; } /* ok */\n```\n\n"
    "$$\n\\frac{1}{\\sqrt{2\\pi}} \\int_{-\\infty}^{x} e^{-t^2/2} \\, dt \\tag{1}\n$$\n\n"
    "::: warning\n注意 Mind the gap.\n:::\n\n"
    "::: chart\ntype: bar\nx: Q1, Q2, Q3\nseries \"S\" #A84C12: 1, -2, 3\n:::\n\n"
    "::: svg viewbox=100 50\n<path d=\"M10 40 Q50 0 90 40 A20 20 0 0 1 10 40 Z\" fill=\"accent\"/>\n<circle cx=\"50\" cy=\"25\" r=\"8\"/>\n:::\n";

typedef struct stest {
    char *rep;
    size_t cap;
    int n, fails;
} stest;

/* a check: what goes into the report when ok is 0, and counts as a failure when it says FAIL */
APRESS_COLD static void st_check(stest *t, int ok, const char *what) {
    if (ok) return;
    t->fails += what[0] == 'F';
    if (t->rep && t->cap) t->n += snprintf(t->rep + t->n, t->cap > (size_t)t->n ? t->cap - (size_t)t->n : 0, "%s; ", what);
}

APRESS_COLD int apress_selftest(char *report, size_t cap) {
    stest T;
    int i;
    char tmp[256];
    memset(&T, 0, sizeof T);
    T.rep = report;
    T.cap = cap;
    if (report && cap) report[0] = 0;
    /* checksums */
    st_check(&T, apress_crc32(0, (const uint8_t *)"123456789", 9) == 0xCBF43926u, "FAIL CRC-32");
    st_check(&T, apress_adler32(1, (const uint8_t *)"Wikipedia", 9) == 0x11E60398u, "FAIL Adler-32");
    /* Deflate both ways, four levels, three kinds of data */
    {
        enum { NSRC = 70000 };
        uint8_t *src = (uint8_t *)malloc(NSRC);
        int kind, level;
        uint32_t x = 12345;
        st_check(&T, src != NULL, "FAIL memory");
        for (kind = 0; kind < 3 && src; kind++) {
            for (i = 0; i < NSRC; i++) {
                x = x * 1103515245u + 12345u;
                src[i] = (uint8_t)(kind == 0 ? 0u : kind == 1 ? (x >> 16) : (uint32_t)("acuens press "[i % 13] ^ (i % 977 == 0)));
            }
            for (level = 0; level <= 9; level += 3) {
                apress_buf z, o;
                memset(&z, 0, sizeof z);
                memset(&o, 0, sizeof o);
                st_check(&T, !apress_zlib_compress(src, NSRC, level, &z) && !apress_zlib_decompress(z.p, z.n, &o, NSRC) && o.n == NSRC &&
                                 !memcmp(o.p, src, NSRC),
                         "FAIL deflate round trip");
                apress_buf_free(&z);
                apress_buf_free(&o);
            }
        }
        free(src);
    }
    /* the no-libm helpers */
    apress_fmt_num(tmp, sizeof tmp, -0.25, 2);
    st_check(&T,
             apress_fabsf(apress_sqrtf(2) - 1.41421356f) < 1e-6f && apress_fabsf(apress_sinf(AP_PI / 6) - 0.5f) < 1e-6f &&
                 apress_fabsf(apress_cosf(AP_PI) + 1) < 1e-6f && apress_fabsf(apress_atan2f(1, -1) - 3 * AP_PI / 4) < 1e-4f &&
                 apress_fabsf(apress_logf(10) - 2.30258509f) < 1e-5f && apress_fabsf(apress_expf(1) - 2.7182818f) < 1e-5f &&
                 !strcmp(tmp, "-0.25"),
             "FAIL math helpers");
    /* a book through the whole engine, with the system's fonts */
    if (apress_find_font(0, tmp, sizeof tmp) == 0) {
        char err[256], book[1200];
        apress_options o;
        apress_doc *d;
        int len;
        memset(&o, 0, sizeof o);
        o.deterministic = 1;
        d = apress_open_memory(SAMPLE, sizeof SAMPLE - 1, &o, err, sizeof err);
        st_check(&T, d != NULL, "FAIL open the sample book");
        if (d) {
            uint8_t *pdf = NULL, *px = NULL;
            size_t np = 0;
            int w = 0, h = 0, ink = 0;
            st_check(&T, apress_page_count(d) >= 2, "FAIL pages");
            st_check(&T, apress_toc_count(d) == 2 && !strcmp(apress_toc_get(d, 1)->id, "two"), "FAIL contents");
            st_check(&T, !apress_build_pdf(d, &pdf, &np) && np > 1000 && !memcmp(pdf, "%PDF-1.7", 8), "FAIL PDF");
            if (pdf) {
                const char *sx = NULL;
                size_t k;
                for (k = np - 6; k > np - 40 && k > 0; k--)
                    if (!memcmp(pdf + k, "startxref", 9)) sx = (const char *)pdf + k;
                st_check(&T, sx && !memcmp(pdf + atol(sx + 10), "xref", 4), "FAIL startxref");
            }
            free(pdf);
            pdf = NULL; /* 1.1: the same book as EPUB 3.3, every entry inflated again, its CRC-32 and its XML well-formed */
            st_check(&T, !apress_build_epub(d, NULL, &pdf, &np) && apress_epub_check(pdf, np, tmp, sizeof tmp) >= 7 && d->epub.chapters == 1, "FAIL EPUB");
            free(pdf);
            st_check(&T, !apress_render_rgba(d, apress_page_count(d) - 1, 0.5f, &px, &w, &h) && w > 100, "FAIL raster");
            for (i = 0; px && i < w * h; i++) ink += px[i * 4] < 120;
            st_check(&T, ink > 50, "FAIL raster ink");
            free(px);
            apress_close(d);
        }
        /* malformed math never crashes: it becomes text, with a message */
        len = snprintf(book, sizeof book, "%s", "$\\frac{1$\n\n$\\left( x$\n\n$x^^2$\n\n$\\begin{pmatrix} a & b$\n\n$}$\n\n$\\sqrt[3{x}$\n\n$");
        for (i = 0; i < 120; i++) len += snprintf(book + len, sizeof book - (size_t)len, "\\frac{");
        len += snprintf(book + len, sizeof book - (size_t)len, "x$\n");
        d = apress_open_memory(book, (size_t)len, &o, err, sizeof err);
        st_check(&T, d && apress_warning_count(d) >= 6, "FAIL malformed math as text");
        apress_close(d);
    } else
        st_check(&T, 0, "no system font: the layout checks are skipped");
    st_check(&T, T.fails, "all checks pass");
    if (T.n >= 2 && report && (size_t)T.n <= cap) report[T.n - 2] = 0; /* without the last "; " */
    return T.fails ? -1 : 0;
}
