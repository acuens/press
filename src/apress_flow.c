/*
 * apress_flow.c - from the parsed book to pages.
 *
 * Fonts: the body and monospace fonts (given, named in the frontmatter, or found on the
 * system, LXGW WenKai GB Screen first) and, opened only when a character needs one, the
 * system's fallback fonts; every code point is drawn by the first font that has it.
 *
 * Lines: inline content becomes atoms (a Latin word, one CJK character, a space, a formula,
 * a footnote mark); lines are filled greedily under the CJK rules: closing punctuation never
 * starts a line, opening punctuation never ends one, a quarter em separates ideographs from
 * Latin letters and digits, and justified lines share their slack between spaces (weight 3)
 * and the gaps around CJK characters (weight 1). Each line is a box.
 *
 * Blocks: every block becomes boxes (a line, a table row, a code line, a figure...) with the
 * space above them and how they may break: a heading keeps with what follows, a paragraph
 * keeps two lines together at both ends, a card or a code block stays on one page when it
 * fits on one, table rows repeat their header on a new page. Frames (cards, callouts, code,
 * quotes) are drawn behind their boxes, page by page.
 *
 * Pages: boxes are placed greedily and the break moved back over the keep rules; footnotes
 * go to the bottom of the page of their first reference; headers and footers come from
 * templates. The table of contents is laid out before pagination with the room its page
 * numbers need and filled in afterwards: two passes, the same result every time.
 */
#include "apress_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* density: compact (R4): a value of the publishing scale in place of the default one; d in scope */
#define CP(a, b) (d->compact ? (b) : (a))

/* ---------------------------------------------------------------- item vectors and paths */

APRESS_COLD apress_item *apress_iv_add(apress_ivec *v, int kind) {
    apress_item *it;
    if (v->n == v->cap) {
        int nc = v->cap ? v->cap * 2 : 32;
        apress_item *p;
        if (v->n >= 4000000) {
            v->oom = 1;
            return NULL;
        }
        p = (apress_item *)realloc(v->p, (size_t)nc * sizeof(apress_item));
        if (!p) {
            v->oom = 1;
            return NULL;
        }
        v->p = p;
        v->cap = nc;
    }
    it = &v->p[v->n++];
    memset(it, 0, sizeof *it);
    it->kind = (uint8_t)kind;
    return it;
}

APRESS_COLD void apress_iv_free(apress_ivec *v) {
    free(v->p);
    v->p = NULL;
    v->n = v->cap = 0;
}

APRESS_COLD void apress_iv_shift(apress_ivec *v, int from, float dx, float dy) { apress_iv_move(v, from, v->n, dx, dy); }

APRESS_COLD void apress_iv_move(apress_ivec *v, int i0, int i1, float dx, float dy) {
    int i;
    for (i = i0; i < i1 && i < v->n; i++) {
        apress_item *it = &v->p[i];
        it->x += dx;
        it->y += dy;
        if (it->kind == IT_LINE) {
            it->w += dx;
            it->h += dy;
        } else if (AP_PATHED(it)) {
            float *pts = (float *)it->u.path.pts;
            int k, np = 0;
            for (k = 0; k < it->u.path.nops; k++) np += it->u.path.ops[k] == 'C' ? 3 : it->u.path.ops[k] == 'Z' ? 0 : 1;
            for (k = 0; k < np; k++) {
                pts[k * 2] += dx;
                pts[k * 2 + 1] += dy;
            }
        }
    }
}

APRESS_COLD apress_item *apress_add_rect(apress_ivec *v, float x, float y, float w, float h, float r, uint32_t fill) {
    apress_item *it = apress_iv_add(v, IT_RECT);
    if (it) {
        it->x = x;
        it->y = y;
        it->w = w;
        it->h = h;
        it->a = r;
        it->fill = fill;
    }
    return it;
}

APRESS_COLD apress_item *apress_add_line(apress_ivec *v, float x0, float y0, float x1, float y1, float width, uint32_t color) {
    apress_item *it = apress_iv_add(v, IT_LINE);
    if (it) {
        it->x = x0;
        it->y = y0;
        it->w = x1;
        it->h = y1;
        it->a = width;
        it->stroke = color;
    }
    return it;
}

APRESS_COLD static void pb_op(apress_pathb *b, uint8_t op, const float *p, int n) {
    if (b->nops >= 1000000) {
        b->oom = 1;
        return;
    }
    if (b->nops == b->cops) {
        int nc = b->cops ? b->cops * 2 : 32;
        uint8_t *o = (uint8_t *)realloc(b->ops, (size_t)nc);
        if (!o) {
            b->oom = 1;
            return;
        }
        b->ops = o;
        b->cops = nc;
    }
    if (b->npts + n * 2 > b->cpts) {
        int nc = b->cpts ? b->cpts * 2 : 64;
        float *q;
        while (nc < b->npts + n * 2) nc *= 2;
        q = (float *)realloc(b->pts, (size_t)nc * sizeof(float));
        if (!q) {
            b->oom = 1;
            return;
        }
        b->pts = q;
        b->cpts = nc;
    }
    b->ops[b->nops++] = op;
    if (n) memcpy(b->pts + b->npts, p, (size_t)n * 2 * sizeof(float)); /* Z has no points (and p is NULL) */
    b->npts += n * 2;
}

APRESS_COLD void apress_pb_move(apress_pathb *b, float x, float y) {
    float p[2];
    p[0] = x;
    p[1] = y;
    pb_op(b, 'M', p, 1);
}

APRESS_COLD void apress_pb_line(apress_pathb *b, float x, float y) {
    float p[2];
    p[0] = x;
    p[1] = y;
    if (!b->nops) pb_op(b, 'M', p, 1);
    else pb_op(b, 'L', p, 1);
}

APRESS_COLD void apress_pb_cubic(apress_pathb *b, float x1, float y1, float x2, float y2, float x, float y) {
    float p[6];
    p[0] = x1, p[1] = y1, p[2] = x2, p[3] = y2, p[4] = x, p[5] = y;
    if (!b->nops) pb_op(b, 'M', p, 1);
    pb_op(b, 'C', p, 3);
}

APRESS_COLD void apress_pb_close(apress_pathb *b) {
    if (b->nops) pb_op(b, 'Z', NULL, 0);
}

APRESS_COLD void apress_pb_rrect(apress_pathb *b, float x, float y, float w, float h, float r) {
    float r4[4];
    r4[0] = r4[1] = r4[2] = r4[3] = r;
    apress_pb_rrect4(b, x, y, w, h, r4, 0);
}

/* a rectangle with corners of their own (top left, top right, bottom right, bottom left), scaled down together as CSS does */
APRESS_COLD void apress_pb_rrect4(apress_pathb *b, float x, float y, float w, float h, const float *r4, int rev) {
    static const signed char IX[4] = {0, 1, 0, -1}, IY[4] = {-1, 0, 1, 0}; /* the way into each corner, clockwise */
    float r[4], cx[4], cy[4];
    int i;
    if (rev) { /* counter-clockwise: the mirror image of the outline with its corners swapped */
        int n0 = b->npts;
        r[0] = r4[1], r[1] = r4[0], r[2] = r4[3], r[3] = r4[2];
        apress_pb_rrect4(b, x, y, w, h, r, 0);
        for (i = n0; i < b->npts; i += 2) b->pts[i] = 2 * x + w - b->pts[i];
        return;
    }
    if (!apress_pdf_radii(w, h, r4, r)) { /* square (R1's four points) */
        apress_pb_move(b, x, y);
        apress_pb_line(b, x + w, y);
        apress_pb_line(b, x + w, y + h);
        apress_pb_line(b, x, y + h);
        apress_pb_close(b);
        return;
    }
    cx[0] = cx[3] = x, cx[1] = cx[2] = x + w, cy[0] = cy[1] = y, cy[2] = cy[3] = y + h;
    apress_pb_move(b, x + r[0], y);
    for (i = 1; i <= 4; i++) { /* top right, bottom right, bottom left, top left: the side, the arc */
        int c = i & 3, ix = IX[c], iy = IY[c], ox = IX[(c + 1) & 3], oy = IY[(c + 1) & 3];
        float k = r[c] * 0.55228475f, lx = cx[c] - r[c] * ix, ly = cy[c] - r[c] * iy, ex = cx[c] + r[c] * ox, ey = cy[c] + r[c] * oy;
        apress_pb_line(b, lx, ly);
        if (r[c] > 0) apress_pb_cubic(b, lx + k * ix, ly + k * iy, ex - k * ox, ey - k * oy, ex, ey);
    }
    apress_pb_close(b);
}

APRESS_COLD void apress_pb_ellipse(apress_pathb *b, float cx, float cy, float rx, float ry) {
    float kx = rx * 0.55228475f, ky = ry * 0.55228475f;
    apress_pb_move(b, cx + rx, cy);
    apress_pb_cubic(b, cx + rx, cy + ky, cx + kx, cy + ry, cx, cy + ry);
    apress_pb_cubic(b, cx - kx, cy + ry, cx - rx, cy + ky, cx - rx, cy);
    apress_pb_cubic(b, cx - rx, cy - ky, cx - kx, cy - ry, cx, cy - ry);
    apress_pb_cubic(b, cx + kx, cy - ry, cx + rx, cy - ky, cx + rx, cy);
    apress_pb_close(b);
}

APRESS_COLD apress_item *apress_pb_commit(apress_doc *d, apress_ivec *v, apress_pathb *b, uint32_t fill, uint32_t stroke, float sw, int flags) {
    apress_item *it = NULL;
    if (b->nops && !b->oom && ((fill & 255) || ((stroke & 255) && sw > 0))) {
        uint8_t *ops = (uint8_t *)apress_alloc(&d->A, (size_t)b->nops);
        float *pts = (float *)apress_alloc(&d->A, sizeof(float) * (size_t)(b->npts ? b->npts : 1));
        if (ops && pts) {
            memcpy(ops, b->ops, (size_t)b->nops);
            memcpy(pts, b->pts, sizeof(float) * (size_t)b->npts);
            it = apress_iv_add(v, IT_PATH);
            if (it) {
                it->fill = fill;
                it->stroke = stroke;
                it->a = sw;
                it->flags = (uint8_t)flags;
                it->u.path.ops = ops;
                it->u.path.pts = pts;
                it->u.path.nops = b->nops;
            }
        }
    }
    b->nops = b->npts = 0;
    b->oom = 0;
    return it;
}

APRESS_COLD void apress_pb_free(apress_pathb *b) {
    free(b->ops);
    free(b->pts);
    memset(b, 0, sizeof *b);
}

/* ---------------------------------------------------------------- themes and labels */

#define C(x) ((uint32_t)0x##x##FFu)
#define CA(x, a) (((uint32_t)0x##x##00u) | (uint32_t)(a))
static const apress_theme THEMES[3] = {
    {"paper", 0, 1, C(FAF8F4), C(F1EDE5), C(1A1A18), C(5A564E), C(8A857B), C(DCD6CA), C(A84C12), C(1F5E4B), C(A3321F),
     CA(A84C12, 46), C(A84C12), C(3A6EA5), C(1F5E4B), C(6E4BA0), C(B5651D), C(A3321F), C(F1EDE5), C(2A2824), C(A84C12), C(1F5E4B),
     C(8A857B), C(A3321F), C(3A6EA5), 0},
    {"print", 0, 0, C(FFFFFF), C(F6F6F4), C(141414), C(555550), C(8A8A85), C(DDDDD8), C(A84C12), C(1F5E4B), C(A3321F),
     CA(A84C12, 40), C(A84C12), C(3A6EA5), C(1F5E4B), C(6E4BA0), C(B5651D), C(A3321F), C(F6F6F4), C(1E1E1C), C(A84C12), C(1F5E4B),
     C(808078), C(A3321F), C(3A6EA5), 0},
    {"dark", 1, 1, C(0F1113), C(171A1E), C(E9E6DF), C(A9A49A), C(7A766E), C(2C3036), C(D98245), C(6FB59A), C(E0806A),
     CA(D98245, 70), C(D98245), C(7AA2D6), C(6FB59A), C(A98BD6), C(D9A445), C(E0806A), C(13161A), C(DCD8D0), C(D98245), C(8CC7A8),
     C(7A766E), C(E89A7E), C(8FB4E3), 0}}; /* primary: set with the design tokens */
#undef C
#undef CA

APRESS_COLD const apress_theme *apress_theme_get(const char *name) {
    int i;
    if (!name || !name[0]) return &THEMES[0];
    for (i = 0; i < 3; i++)
        if (!strcmp(name, THEMES[i].name)) return &THEMES[i];
    return NULL;
}

APRESS_COLD const char *apress_label(apress_doc *d, int which) {
    const char *s = d->lang && d->lang[0] == 'z' ? "目录\0图\0注释\0提示\0重要\0警告\0危险\0注释\0表"
                                                  : "Contents\0Figure\0Note\0Tip\0Important\0Warning\0Caution\0Notes\0Table";
    if (which < 0 || which > LB_TABLE) return "";
    while (which--) s += strlen(s) + 1;
    return s;
}

/* ---------------------------------------------------------------- fonts */

/* a font file mapped or read by us, let go */
APRESS_COLD static void font_unmap(apress_font *f) {
    if (f->state == 2 || f->state == 3) {
        apress_file file;
        file.data = (uint8_t *)f->data;
        file.size = f->size;
        file.handle = f->state == 2 ? f->map : NULL;
        apress_os_unmap(&file);
    }
}

APRESS_COLD static int font_open(apress_doc *d, apress_font *f, const uint8_t *data, size_t size, const char *path, int face) {
    const apress_ttf_info *in;
    if (data) {
        f->data = data;
        f->size = size;
    } else {
        apress_file file;
        if (apress_os_map(path, &file)) return -1;
        f->data = file.data;
        f->size = file.size;
        f->map = file.handle ? file.handle : (void *)file.data; /* read into memory: freed at close */
        f->state = file.handle ? 2 : 3;                         /* 2 mapped, 3 owned */
    }
    f->ttf = apress_ttf_open(f->data, f->size, face);
    if (!f->ttf && face == 0 && apress_ttf_face_count(f->data, f->size) > 1) f->ttf = apress_ttf_open(f->data, f->size, 0);
    if (!f->ttf) {
        font_unmap(f);
        f->data = NULL;
        f->state = -1;
        return -1;
    }
    in = apress_ttf_get_info(f->ttf);
    f->upem = (float)in->units_per_em;
    f->asc = (float)in->ascent;
    f->desc = (float)-in->descent;
    f->face = face;
    if (path) {
        size_t n = strlen(path);
        if (n >= sizeof f->path) n = sizeof f->path - 1;
        memcpy(f->path, path, n);
        f->path[n] = 0;
    }
    f->info.family = in->family;
    f->info.path = f->path;
    f->info.file_bytes = f->size;
    f->pdf_id = -1;
    if (f->state != 2 && f->state != 3) f->state = 1;
    (void)d;
    return 0;
}

APRESS_COLD static void font_close(apress_font *f) {
    if (f->ttf) apress_ttf_close(f->ttf);
    font_unmap(f);
    memset(f, 0, sizeof *f);
}

APRESS_COLD static int font_ready(apress_doc *d, int i) {
    apress_font *f = &d->fonts[i];
    if (f->ttf) return 1;
    if (f->state < 0 || i < 2) return 0;
    if (f->state == 0) {
        char path[512];
        int face = 0;
        if (d->opt.no_system_fonts || apress_os_font(2, i - 2, path, sizeof path, &face) || font_open(d, f, NULL, 0, path, face)) {
            f->state = -1;
            return 0;
        }
        f->role = 2;
        f->info.role = "fallback";
    }
    return f->ttf != NULL;
}

APRESS_COLD int apress_font_has(apress_doc *d, int font, uint32_t cp) {
    return font >= 0 && font < d->nfonts && d->fonts[font].ttf && apress_ttf_glyph(d->fonts[font].ttf, cp) != 0;
}

/* R7: a role's combination of faces (NULL: a role of one font) */
APRESS_COLD static const apress_combo *combo_of(const apress_doc *d, int role) {
    return role >= AP_COMBO0 && role < AP_COMBO0 + d->ncombo ? &d->combo[role - AP_COMBO0] : NULL;
}

/* R7: what of bold (IF_BOLD) and italic (IF_ITALIC) font itself is in role: its face's own (no synthetic stroke or slant) */
APRESS_COLD static int native_of(const apress_doc *d, int role, int font) {
    const apress_combo *c = combo_of(d, role);
    return !c ? 0 : font == c->prim ? c->nat : font == c->fb ? c->fbnat : 0;
}

APRESS_COLD int apress_font_for(apress_doc *d, uint32_t cp, int role) {
    int f = role == ROLE_MONO ? 1 : 0, i;
    const apress_combo *c = combo_of(d, role);
    if (c) { /* R7: its first face, its second, then its kind's */
        if (d->fonts[c->prim].ttf && (apress_is_invisible(cp) || cp == ' ' || cp == 0xA0 || apress_ttf_glyph(d->fonts[c->prim].ttf, cp))) return c->prim;
        if (c->fb >= 0 && d->fonts[c->fb].ttf && apress_ttf_glyph(d->fonts[c->fb].ttf, cp)) return c->fb;
        role = f = c->mono;
    }
    if (role >= AP_FACE0 && role < AP_MAX_FONTS && d->fonts[role].ttf) { /* an @font-face's: its glyphs first, then its kind's */
        if (apress_is_invisible(cp) || cp == ' ' || cp == 0xA0 || apress_ttf_glyph(d->fonts[role].ttf, cp)) return role;
        f = d->fonts[role].role == ROLE_MONO ? 1 : 0;
    }
    if (apress_is_invisible(cp) || cp == ' ' || cp == 0xA0) return f;
    /* the role's font, the other one, then the fallbacks, each opened when first needed */
    for (i = 0; i < AP_FB_END; i++) {
        int k = i < 2 ? i ^ f : i;
        if (k >= 2) {
            if (k >= d->nfonts) d->nfonts = k + 1;
            if (!font_ready(d, k)) continue;
        }
        if (apress_font_has(d, k, cp)) return k;
    }
    while (d->nfonts > 2 && !d->fonts[d->nfonts - 1].ttf) d->nfonts--;
    /* no font has it: an empty glyph in the PDF (searchable, never a box) and one message */
    for (i = 0; i < d->nmissing; i++)
        if (d->missing[i] == cp) return f;
    if (d->nmissing < 64) {
        d->missing[d->nmissing++] = cp;
        apress_warn(d, 0, "no font has U+%04X: it is left blank", (unsigned)cp);
    }
    return f;
}

APRESS_COLD int apress_is_emoji_presentation(uint32_t c) {
    static const uint32_t R[] = {0x231A, 0x231B, 0x23E9, 0x23F3, 0x25FD, 0x25FE, 0x2614, 0x2615, 0x2648, 0x2653, 0x267F, 0x267F, 0x2693, 0x2693,
                                 0x26A0, 0x26A1, 0x26AA, 0x26AB, 0x26BD, 0x26BE, 0x26C4, 0x26C5, 0x26CE, 0x26CE, 0x26D4, 0x26D4, 0x26EA, 0x26EA,
                                 0x26F2, 0x26F5, 0x26FA, 0x26FA, 0x26FD, 0x26FD, 0x2705, 0x2705, 0x270A, 0x270B, 0x270D, 0x270D, 0x2728, 0x2728,
                                 0x274C, 0x274C, 0x274E, 0x274E, 0x2753, 0x2755, 0x2757, 0x2757, 0x2795, 0x2797, 0x27B0, 0x27B0, 0x27BF, 0x27BF,
                                 0x2B1B, 0x2B1C, 0x2B50, 0x2B50, 0x2B55, 0x2B55, 0x1F004, 0x1F004, 0x1F0CF, 0x1F0CF, 0x1F18E, 0x1F18E, 0x1F191, 0x1F19A,
                                 0x1F1E6, 0x1F1FF, 0x1F201, 0x1F201, 0x1F21A, 0x1F21A, 0x1F22F, 0x1F22F, 0x1F232, 0x1F236, 0x1F238, 0x1F23A,
                                 0x1F250, 0x1F251, 0x1F300, 0x1FAFF};
    size_t i;
    if (c < 0x231A) return 0;
    for (i = 0; i < sizeof R / sizeof R[0]; i += 2)
        if (c >= R[i] && c <= R[i + 1]) return 1;
    return 0;
}

/* the colour emoji font, opened when first needed: --emoji-font / emoji_font: (said when it cannot be used), else
 * the system's (Segoe UI Emoji, Apple Color Emoji, Noto Color Emoji ...) */
APRESS_COLD static int emoji_ready(apress_doc *d) {
    apress_font *f = &d->fonts[AP_EMOJI];
    if (d->emoji_state) return d->emoji_state > 0;
    d->emoji_state = -1;
    {
        const char *p = d->opt.emoji_path, *m = d->src.meta.emoji_font;
        char path[1024];
        int face = 0;
        if (!p && m && m[0]) {
            if (m[0] == '/' || m[0] == '\\' || (m[0] && m[1] == ':')) p = m;
            else snprintf(path, sizeof path, "%s%s", d->base_dir ? d->base_dir : "", m), p = path;
        }
        if (p) {
            if (font_open(d, f, NULL, 0, p, 0)) {
                apress_warn(d, 0, "cannot use the emoji font %s", p);
                return 0;
            }
        } else if (d->opt.no_system_fonts || apress_os_font(3, 0, path, sizeof path, &face) || font_open(d, f, NULL, 0, path, face))
            return 0;
    }
    f->role = ROLE_EMOJI;
    f->info.role = "emoji";
    if (d->nfonts <= AP_EMOJI) d->nfonts = AP_EMOJI + 1;
    d->emoji_state = 1;
    return 1;
}

/* an @font-face's file in its slot: the body's or the monospace font's own file is theirs, R7: so is an @font-face's
 * opened already (one subset, not two) */
APRESS_COLD int apress_font_face(apress_doc *d, const char *path, int slot) {
    int k;
    for (k = 0; k < AP_MAX_FONTS; k++) { /* the same file: compared without regard to case and slashes */
        if (k == 2) k = AP_FACE0;
        const char *a = path, *b = d->fonts[k].path;
        while (*a && *b && ((*a | 32) == (*b | 32) || ((*a == '/' || *a == '\\') && (*b == '/' || *b == '\\')))) a++, b++;
        if (!*a && !*b && d->fonts[k].ttf) return k;
    }
    if (slot < AP_FACE0 || slot >= AP_MAX_FONTS || font_open(d, &d->fonts[slot], NULL, 0, path, 0)) return -1;
    d->fonts[slot].role = strstr(path, "Mono") || strstr(path, "mono") ? ROLE_MONO : ROLE_BODY;
    d->fonts[slot].info.role = "face";
    if (d->nfonts <= slot) d->nfonts = slot + 1;
    return slot;
}

APRESS_COLD int apress_font_pick(apress_doc *d, uint32_t cp, uint32_t next, int role) {
    if (next != 0xFE0E && (next == 0xFE0F || apress_is_emoji_presentation(cp)) && emoji_ready(d)) {
        const apress_ttf *t = d->fonts[AP_EMOJI].ttf;
        apress_colr_layer l;
        unsigned g = apress_ttf_glyph(t, cp);
        if (g && (apress_ttf_colr_layers(t, g, &l, 1) > 0 || apress_ttf_has_color(t) == 2)) return AP_EMOJI;
    }
    return apress_font_for(d, cp, role);
}

APRESS_COLD float apress_advance(apress_doc *d, int font, uint32_t cp, float size) {
    apress_font *f = &d->fonts[font];
    unsigned g;
    if (apress_is_invisible(cp) || !f->ttf) return 0;
    g = apress_ttf_glyph(f->ttf, cp);
    if (g) return (float)apress_ttf_advance(f->ttf, g) * size / f->upem;
    return apress_is_wide(cp) ? size : size * 0.5f;
}

APRESS_COLD int apress_glyph_extent(apress_doc *d, int font, uint32_t cp, float size, float *asc, float *desc) {
    apress_font *f = &d->fonts[font];
    int box[4];
    unsigned g;
    *asc = *desc = 0;
    if (!f->ttf || !(g = apress_ttf_glyph(f->ttf, cp)) || apress_ttf_glyph_box(f->ttf, g, box)) return 0;
    *asc = box[3] > 0 ? (float)box[3] * size / f->upem : 0;
    *desc = box[1] < 0 ? (float)-box[1] * size / f->upem : 0;
    return 1;
}

APRESS_COLD void apress_font_extent(apress_doc *d, int role, float size, float *asc, float *desc) {
    const apress_combo *c = combo_of(d, role);
    apress_font *f;
    if (c) role = d->fonts[c->prim].ttf ? c->prim : c->mono; /* R7: its first face's */
    f = &d->fonts[role >= AP_FACE0 && role < AP_MAX_FONTS && d->fonts[role].ttf ? role : role == ROLE_MONO ? 1 : 0];
    if (!f->ttf) f = &d->fonts[0];
    *asc = f->asc * size / f->upem;
    *desc = f->desc * size / f->upem;
}

/* the code point after s[i] (0 at the end) */
APRESS_COLD static uint32_t peek_cp(const char *s, size_t len, size_t i) {
    uint32_t c = 0;
    apress_utf8_next(s, len, &i, &c);
    return c;
}

APRESS_COLD float apress_measure(apress_doc *d, const char *s, int len, float size, int role) {
    size_t i = 0;
    uint32_t cp;
    float w = 0;
    while (apress_utf8_next(s, (size_t)len, &i, &cp)) w += apress_advance(d, apress_font_pick(d, cp, peek_cp(s, (size_t)len, i), role), cp, size);
    return w;
}

/* a NUL-terminated string in the body font */
APRESS_COLD static float measure_z(apress_doc *d, const char *s, float size) { return apress_measure(d, s, (int)strlen(s), size, ROLE_BODY); }

APRESS_COLD float apress_text(apress_doc *d, apress_ivec *v, float x, float baseline, const char *s, int len, float size, uint32_t color, int role,
              int flags) {
    size_t i = 0, start = 0, prev;
    uint32_t cp;
    int run = -1;
    float x0 = x, rx = x;
    if (!s || len <= 0) return 0;
    for (;;) {
        int f = -1;
        prev = i;
        if (apress_utf8_next(s, (size_t)len, &i, &cp))
            f = (apress_is_invisible(cp) || cp == ' ') && run >= 0 ? run : apress_font_pick(d, cp, peek_cp(s, (size_t)len, i), role);
        if (f != run || f < 0) {
            if (run >= 0 && prev > start) {
                apress_item *it = apress_iv_add(v, IT_TEXT);
                char *copy = apress_strndup(&d->A, s + start, prev - start);
                if (it && copy) {
                    it->x = rx;
                    it->y = baseline;
                    it->w = x - rx; /* its width (CSS's flex items measure it) */
                    it->a = size;
                    it->fill = color;
                    it->font = (uint8_t)run;
                    it->flags = (uint8_t)(flags & ~native_of(d, role, run)); /* R7: a face's own bold or italic: never synthetic over it */
                    it->u.text.s = copy;
                    it->u.text.len = (int)(prev - start);
                }
            }
            if (f < 0) break;
            run = f;
            start = prev;
            rx = x;
        }
        x += apress_advance(d, f, cp, size);
    }
    return x - x0;
}

APRESS_COLD static float text_z(apress_doc *d, apress_ivec *v, float x, float y, const char *s, float size, uint32_t color, int flags) {
    return apress_text(d, v, x, y, s, (int)strlen(s), size, color, ROLE_BODY, flags);
}

/* ---------------------------------------------------------------- line breaking */

enum { A_TEXT, A_SPACE, A_BOX, A_BREAK };
enum { AL_LEFT, AL_JUSTIFY, AL_CENTER, AL_RIGHT };

/* an inline's CSS (apress_css.c's style of its elements): the box it draws round its run, its padding and borders */
typedef struct cssinl {
    const css_style *s;
    const void *span;          /* the element whose box it is: its pieces (bold inside a span) share one */
    float e[4];                /* its padding and border, side by side */
    int deco;
    int noline;                /* R7: a link whose a element's text-decoration is not underline (a { text-decoration: none }) */
} cssinl;

/* R6: background-image: the picture at its size (auto: its pixels at 96 to the inch; cover; contain; lengths, one auto
 * keeping its shape) and place (in the padding box: per cents of the room left, lengths), repeated as background-repeat
 * says, clipped to the box's corners */
APRESS_COLD static void bg_paint(apress_doc *d, apress_ivec *v, const css_style *s, float x, float y, float w, float h, const float *r) {
    const apress_image *im = &d->images[s->bgimg - 1];
    float bw[4], px, py, pw, ph, iw, ih, ox, oy, nw = (float)im->w * 0.75f, nh = (float)im->h * 0.75f, x0, y0;
    int k, nx, ny, i, j;
    apress_item *c;
    apress_deco *g;
    if (im->w <= 0 || im->h <= 0) return;
    for (k = 0; k < 4; k++) bw[k] = s->bs[k] ? s->bw[k] : 0;
    px = x + bw[3], py = y + bw[0], pw = w - bw[1] - bw[3], ph = h - bw[0] - bw[2];
    if (pw <= 0 || ph <= 0) return;
    if (s->bgsz == 1 || s->bgsz == 2) {
        float a = pw / nw, b = ph / nh, f = s->bgsz == 1 ? AP_MAX(a, b) : AP_MIN(a, b);
        iw = nw * f, ih = nh * f;
    } else if (s->bgsz == 3) {
        iw = s->bgw.set && !s->bgw.a ? CSS_LEN(s->bgw, pw) : -1, ih = s->bgh.set && !s->bgh.a ? CSS_LEN(s->bgh, ph) : -1;
        if (iw < 0 && ih < 0) iw = nw, ih = nh;
        else if (iw < 0) iw = nw * ih / nh;
        else if (ih < 0) ih = nh * iw / nw;
    } else
        iw = nw, ih = nh;
    if (!(iw >= 0.5f && ih >= 0.5f)) return;
    ox = px + CSS_LEN(s->bgx, pw - iw), oy = py + CSS_LEN(s->bgy, ph - ih);
    x0 = s->bgrep == 0 || s->bgrep == 2 ? ox - apress_ceilf((ox - x) / iw) * iw : ox;
    y0 = s->bgrep == 0 || s->bgrep == 3 ? oy - apress_ceilf((oy - y) / ih) * ih : oy;
    nx = s->bgrep == 0 || s->bgrep == 2 ? (int)apress_ceilf((x + w - x0) / iw) : 1;
    ny = s->bgrep == 0 || s->bgrep == 3 ? (int)apress_ceilf((y + h - y0) / ih) : 1;
    if (nx < 1 || ny < 1 || nx * ny > 400) nx = ny = 1; /* tiles past 400: one */
    if (!(c = apress_iv_add(v, IT_CLIP))) return;
    c->x = x, c->y = y, c->w = w, c->h = h;
    if ((g = (apress_deco *)apress_alloc(&d->A, sizeof *g)) != NULL) memcpy(g->r, r, sizeof g->r), v->p[v->n - 1].u.deco = g;
    for (j = 0; j < ny; j++)
        for (i = 0; i < nx; i++)
            if ((c = apress_iv_add(v, IT_IMAGE)) != NULL) c->x = x0 + (float)i * iw, c->y = y0 + (float)j * ih, c->w = iw, c->h = ih, c->u.img = s->bgimg - 1;
    apress_iv_add(v, IT_UNCLIP);
}

/* a box's ground: its colour or gradient, its corners (r); R6: its background image over them */
APRESS_COLD static apress_item *css_ground(apress_doc *d, apress_ivec *v, const css_style *s, float x, float y, float w, float h, const float *r) {
    int at = v->n;
    apress_item *it = apress_add_rect(v, x, y, w, h, r[0], s->grad ? 0xFFFFFFFFu : s->bg);
    apress_deco *g = it && (s->grad || r[0] != r[1] || r[1] != r[2] || r[2] != r[3]) ? (apress_deco *)apress_alloc(&d->A, sizeof *g) : NULL;
    if (g) {
        memcpy(g->r, r, sizeof g->r);
        if (s->grad) apress_css_grad_axis(s->grad, w, h, g);
        it->u.deco = g;
    }
    if (it && s->bgimg > 0 && s->bgimg <= d->nimages) bg_paint(d, v, s, x, y, w, h, r);
    return it ? &v->p[at] : NULL; /* the list may have moved */
}

/* R6: the tail of a Gaussian beyond z (as a logistic: 1 / (1 + e^(1.702 z)), within 1 % of it) */
APRESS_COLD static float gauss_tail(float z) { return 1 / (1 + apress_expf(1.702f * z)); }

/* R6: a box-shadow, outer (under the ground) or inset (over it, inside the padding box): a rounded rectangle of its colour
 * offset and spread. R7: blurred, smooth: the plateau (the shadow's shape less the blur, or less half its side when
 * smaller; an inset one's hole likewise) and a fade over that much and the blur again, its profile a Gaussian of sigma
 * blur / 2 in eight stops (from the full colour to none, normalized: no step at either end); one item drawn by the PDF as
 * native shadings under a soft mask (apress_pdf_shadow), by the sinks pixel by pixel */
APRESS_COLD static void shadow(apress_doc *d, apress_ivec *v, float sx, float sy, float sw, float sh, const float *r, float blur, uint32_t color,
                               int inset, float bx, float by, float bw2, float bh2) {
    float sg = blur / 2;
    int k;
    if (blur > 0.01f && sw > 0 && sh > 0 && blur < 1e4f) {
        float bi = AP_MIN(blur, AP_MIN(sw, sh) / 2), W = bi + blur, t2 = gauss_tail(2), t0 = gauss_tail(-2);
        apress_item *it = apress_add_rect(v, sx + bi, sy + bi, sw - 2 * bi, sh - 2 * bi, 0, color);
        apress_deco *g = it ? (apress_deco *)apress_alloc(&d->A, sizeof *g) : NULL;
        if (!g) return;
        memset(g, 0, sizeof *g);
        for (k = 0; k < 4; k++) g->r[k] = AP_MAX(0, r[k] - bi);
        g->shadow = inset ? 2 : 1, g->rc[0] = W, g->nstops = 8;
        g->m[0] = bx - (sx + bi), g->m[1] = by - (sy + bi), g->m[2] = bw2, g->m[3] = bh2;
        for (k = 0; k < 8; k++) { /* the distance out from the plateau, k / 7 of the fade: inside the shape (outer) or the hole (inset) by bi - that */
            float t = (float)k / 7, z = (inset ? bi - t * W : t * W - bi) / sg, p = (gauss_tail(z) - t2) / (t0 - t2);
            p = k == 7 ? (float)inset : p < 0 ? 0 : p > 1 ? 1 : p;
            g->stops[k].offset = t, g->stops[k].rgba = (color & 0xFFFFFF00u) | (uint32_t)(p * 255 + 0.5f);
        }
        it->u.deco = g;
        return;
    }
    if (!inset) { /* not blurred: the shape itself */
        if (sw > 0 && sh > 0) {
            apress_item *it = apress_add_rect(v, sx, sy, sw, sh, r[0], color);
            apress_deco *dc = it && (r[0] != r[1] || r[1] != r[2] || r[2] != r[3]) ? (apress_deco *)apress_alloc(&d->A, sizeof *dc) : NULL;
            if (dc) memset(dc, 0, sizeof *dc), memcpy(dc->r, r, sizeof dc->r), it->u.deco = dc;
        }
    } else { /* the padding box less the shadow's hole (even-odd) */
        apress_pathb pb;
        float m = apress_fabsf(sx - bx) + apress_fabsf(sy - by) + 4, Z[4] = {0, 0, 0, 0};
        memset(&pb, 0, sizeof pb);
        apress_pb_rrect4(&pb, bx - m, by - m, bw2 + 2 * m, bh2 + 2 * m, Z, 0);
        if (sw > 0 && sh > 0) apress_pb_rrect4(&pb, sx, sy, sw, sh, r, 1);
        apress_pb_commit(d, v, &pb, color, 0, 0, IF_EVENODD);
        apress_pb_free(&pb);
    }
}

/* R7: a style's corner radii for a box w x h: border-radius in per cent (kept negative) of its shorter side (CSS's
 * ellipses of each side's per cent drawn as circles: 50 % a circle, a pill) */
APRESS_COLD static void css_radii(const css_style *s, float w, float h, float *r) {
    int i;
    for (i = 0; i < 4; i++) r[i] = s->r[i] < 0 ? -s->r[i] * AP_MIN(w, h) / 100 : s->r[i];
}

/* position: relative: how far down (top) or up (bottom) */
APRESS_COLD static float css_dy(const css_style *s) { return s->top.set ? CSS_LEN(s->top, 0) : -CSS_LEN(s->bottom, 0); }

/* the padding and the border of each side */
APRESS_COLD static void css_edges(const css_style *s, float ref, float *e) {
    int k;
    for (k = 0; k < 4; k++) e[k] = CSS_LEN(s->p[k], ref) + (s->bs[k] ? s->bw[k] : 0);
}

/* a node for b among its siblings, in the arena */
APRESS_COLD static css_node *css_new(apress_doc *d, const char *tag, const char *cls, const char *id, const css_node *parent, const css_node *prev,
                                     int index, int count) {
    css_node *n = (css_node *)apress_alloc(&d->A, sizeof *n);
    if (n) n->tag = tag, n->cls = cls, n->id = id, n->parent = parent, n->prev = prev, n->index = index, n->count = count;
    return n;
}

/* a style's font as a role for the text (0 body, 1 monospace, an @font-face's slot) */
APRESS_COLD static int css_role(const css_style *s) { return s->face > 1 ? s->face : s->face == 1 ? ROLE_MONO : ROLE_BODY; }

APRESS_COLD static float css_lead(const css_style *s) { return s->lead_pt ? s->lead / (s->size > 0 ? s->size : 1) : s->lead > 0 ? s->lead : 1.2f; }

/* inline content with the element's ::before and ::after: their content as text before and after it (in their colour,
 * bold when they are); a copy, the book's own untouched */
APRESS_COLD static const apress_inline *css_pseudo(apress_doc *d, css_node *n, const apress_inline *in) {
    apress_inline *head = NULL, **tail = &head, *t;
    int k;
    for (k = 2; k <= 3; k++) {
        const css_style *ps = apress_css_style(d, n, k);
        if (k == 3)
            for (; in; in = in->next) { /* the element's own pieces, then ::after */
                if (!(t = (apress_inline *)apress_alloc(&d->A, sizeof *t))) return head;
                *t = *in, t->next = NULL, *tail = t, tail = &t->next;
            }
        if (!ps || !ps->contentl || !(t = (apress_inline *)apress_alloc(&d->A, sizeof *t))) continue;
        t->kind = IL_TEXT, t->s = ps->content, t->len = ps->contentl, t->color = ps->color, t->style = ST_COLOR | (ps->weight >= 600 ? ST_BOLD : 0);
        *tail = t, tail = &t->next;
    }
    return head;
}

/* side k (top, right, bottom, left) of the box (x, y, w, h) as a line t wide inside it: solid, dashed (2) or dotted (3) */
APRESS_COLD static void side_line(apress_ivec *v, int k, float x, float y, float w, float h, float t, uint32_t c, int style) {
    float o = t / 2, x0 = k == 1 ? x + w - o : k == 3 ? x + o : x, y0 = k == 2 ? y + h - o : k == 0 ? y + o : y;
    apress_item *ln = apress_add_line(v, x0, y0, k & 1 ? x0 : x + w, k & 1 ? y + h : y0, t, c);
    if (ln && style > 1) ln->b = style == 2 ? t * 3 : 0.01f, ln->c = style == 2 ? t * 2 : t * 1.6f, ln->flags = style == 3 ? IF_ROUND : 0;
}

typedef struct atom {
    uint8_t kind, cjk, ideo, nobreak, font, code, noend, glued;
    int style;
    const cssinl *ci;          /* its CSS (a book with style sheets), else NULL */
    const char *s;
    int len;
    float w, size, gap, lead, trail, rise;
    uint32_t color;
    const char *href;
    apress_mbox box;
    int fn;
} atom;

typedef struct astate {
    apress_doc *d;
    atom *a;
    int n, cap;
    float size;
    uint32_t color;
    int role, line;
    uint32_t bold;     /* the colour of bold text (0: the text's) */
    int mark;          /* strong_mark: bold text underlaid */
    const struct css_node *node; /* a book with style sheets: the element whose text this is */
    float lead;        /* its line-height (a factor) */
} astate;

static const cssinl *css_inline_of(apress_doc *d, const struct css_node *block, const apress_inline *in);

APRESS_COLD static atom *at_add(astate *S, int kind) {
    atom *a;
    if (S->n == S->cap) {
        int nc = S->cap ? S->cap * 2 : 64;
        atom *p = (atom *)realloc(S->a, (size_t)nc * sizeof(atom));
        if (!p) return NULL;
        S->a = p;
        S->cap = nc;
    }
    a = &S->a[S->n++];
    memset(a, 0, sizeof *a);
    a->kind = (uint8_t)kind;
    return a;
}

/* closing punctuation: never at the start of a line */
APRESS_COLD static int no_start(uint32_t c) {
    static const uint32_t L[] = {0xFF0C, 0x3002, 0x3001, 0xFF1B, 0xFF1A, 0xFF1F, 0xFF01, 0xFF09, 0xFF3D, 0xFF5D, 0x300D, 0x300F,
                                 0x3009, 0x300B, 0x3011, 0x3015, 0x3017, 0x3019, 0x301B, 0x2019, 0x201D, 0x2026, 0x2025, 0x2014,
                                 0x2013, 0xFF5E, 0x00B7, 0x30FB, 0x30FC, 0x3005, 0x309D, 0x309E, 0x30FD, 0x30FE, 0xFF0E, 0x2030,
                                 0x2103, 0x00B0, 0x2032, 0x2033, '.', ',', ';', ':', '?', '!', ')', ']', '}', '%', 0x3041,
                                 0x3043, 0x3045, 0x3047, 0x3049, 0x3063, 0x3083, 0x3085, 0x3087, 0x30A1, 0x30A3, 0x30A5,
                                 0x30A7, 0x30A9, 0x30C3, 0x30E3, 0x30E5, 0x30E7};
    size_t i;
    for (i = 0; i < sizeof L / sizeof L[0]; i++)
        if (L[i] == c) return 1;
    return 0;
}

/* opening punctuation: never at the end of a line */
APRESS_COLD static int no_end(uint32_t c) {
    static const uint32_t L[] = {0xFF08, 0xFF3B, 0xFF5B, 0x300C, 0x300E, 0x3008, 0x300A, 0x3010, 0x3014, 0x3016, 0x3018, 0x301A,
                                 0x2018, 0x201C, '(', '[', '{'};
    size_t i;
    for (i = 0; i < sizeof L / sizeof L[0]; i++)
        if (L[i] == c) return 1;
    return 0;
}

/* an ideograph or kana (not punctuation): the CJK side of the CJK-Latin spacing */
APRESS_COLD static int is_ideo(uint32_t c) {
    return (c >= 0x3400 && c <= 0x9FFF) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0x3040 && c <= 0x30FF && c != 0x30FB && c != 0x30FC) ||
           (c >= 0xAC00 && c <= 0xD7AF) || (c >= 0x20000 && c <= 0x3FFFD);
}

APRESS_COLD static int is_alnum_cp(uint32_t c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= 0xC0 && c < 0x2000); }

/* the font size, colour and role of a style */
APRESS_COLD static void style_of(const astate *S, int style, int code, float *size, uint32_t *color, int *role) {
    *size = code ? S->size * 0.88f : S->size;
    *color = (style & ST_LINK) ? S->d->th->link : code ? S->d->th->code_ink : (style & ST_BOLD) && S->bold ? S->bold : S->color;
    *role = code ? ROLE_MONO : S->role;
}

APRESS_COLD static void add_text_atoms(astate *S, const char *s, int len, int style, int code, const char *href, uint32_t ic) {
    size_t i = 0, prev;
    uint32_t cp;
    float size;
    uint32_t color;
    int role;
    atom *w = NULL; /* the word being built */
    style_of(S, style, code, &size, &color, &role);
    if (ic) color = ic; /* an inline's own colour: a capsule's, a cover's highlight */
    while (1) {
        prev = i;
        if (!apress_utf8_next(s, (size_t)len, &i, &cp)) break;
        if (cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r' || cp == 0x3000) {
            atom *sp;
            w = NULL;
            if (cp == 0x3000) { /* an ideographic space keeps its width */
                atom *a = at_add(S, A_TEXT);
                if (!a) return;
                a->s = s + prev;
                a->len = (int)(i - prev);
                a->font = (uint8_t)apress_font_for(S->d, cp, role);
                a->w = size;
                a->size = size, a->color = color, a->style = style, a->code = (uint8_t)code, a->href = href, a->cjk = 1;
                continue;
            }
            if (S->n > 0 && S->a[S->n - 1].kind == A_SPACE) {
                if (cp != '\n') S->a[S->n - 1].glued = 0; /* a real space joins it */
                continue;
            }
            sp = at_add(S, A_SPACE);
            if (!sp) return;
            sp->s = " ";
            sp->len = 1;
            sp->font = (uint8_t)(role == ROLE_MONO ? 1 : role > 1 ? apress_font_for(S->d, ' ', role) : 0); /* R7: an @font-face its own space */
            sp->w = apress_advance(S->d, sp->font, ' ', size);
            sp->size = size, sp->color = color, sp->style = style, sp->code = (uint8_t)code, sp->href = href;
            sp->glued = cp == '\n'; /* a line end: dropped between two CJK characters */
            continue;
        }
        if (apress_is_invisible(cp)) {
            atom *l = S->n ? &S->a[S->n - 1] : NULL;
            if (w) w->len = (int)(i - (size_t)(w->s - s));
            else if (l && l->kind == A_TEXT && l->font == AP_EMOJI && l->s + l->len == s + prev) l->len += (int)(i - prev); /* U+FE0F: with its emoji */
            continue;
        }
        {
            int f = apress_font_pick(S->d, cp, peek_cp(s, (size_t)len, i), role), wide = apress_is_wide(cp) || no_start(cp) > 0 ? apress_is_wide(cp) : 0;
            float adv = apress_advance(S->d, f, cp, size);
            int cjk = wide || (cp >= 0x2E80 && cp <= 0x303F) || (cp >= 0xFF00 && cp <= 0xFFEF) || f == AP_EMOJI; /* an emoji: a break on either side */
            if (cjk || !w || w->font != f || w->cjk) {
                atom *a = at_add(S, A_TEXT);
                if (!a) return;
                a->s = s + prev;
                a->len = (int)(i - prev);
                a->font = (uint8_t)f;
                a->w = adv;
                a->size = size, a->color = color, a->style = style, a->code = (uint8_t)code, a->href = href;
                a->cjk = (uint8_t)cjk;
                a->ideo = (uint8_t)is_ideo(cp);
                a->noend = (uint8_t)no_end(cp);
                if (no_start(cp)) a->nobreak = 1;
                if (w && !cjk && w->font != f && !w->cjk) a->nobreak = 1; /* a word split by a font change */
                if (S->n >= 2 && S->a[S->n - 2].noend) a->nobreak = 1;
                w = cjk ? NULL : a;
            } else {
                w->len = (int)(i - (size_t)(w->s - s));
                w->w += adv;
                if (no_end(cp)) w->noend = 1;
                /* a break after a hyphen or a slash inside a long word (paths, URLs) */
                if ((cp == '/' || cp == '-') && w->len >= 6) w = NULL;
            }
        }
    }
}

/* the inline content as atoms */
APRESS_COLD static void build_atoms(astate *S, const apress_inline *in) {
    for (; in; in = in->next) {
        switch (in->kind) {
        case IL_TEXT:
        case IL_CODE: { /* code and capsules: room on both sides for their box */
            int first = S->n, k, lo, code = in->kind == IL_CODE;
            float pad = S->size * 0.22f;
            if (S->node && (!(in->style & ST_PILL) || (in->style & ST_SPAN) || in->acls)) { /* the style sheets: the elements it is in give its font, size,
                                                                                  colour, spacing ({.pill}: a class like any other) */
                const cssinl *ci = css_inline_of(S->d, S->node, in);
                const css_style *cs = ci ? ci->s : S->node->st;
                float size0 = S->size, ls = cs->letter;
                int role0 = S->role, st = (in->style & ~(ST_BOLD | ST_ITALIC | ST_PILL)) | (cs->weight >= 600 ? ST_BOLD : 0) | (cs->italic ? ST_ITALIC : 0);
                const char *t = in->s;
                if (cs->transform == 1 || cs->transform == 2) { /* text-transform: uppercase, lowercase (ASCII) */
                    char *u = apress_strndup(&S->d->A, in->s, (size_t)in->len);
                    int q;
                    for (q = 0; u && q < in->len; q++)
                        if (cs->transform == 1 ? (u[q] >= 'a' && u[q] <= 'z') : (u[q] >= 'A' && u[q] <= 'Z')) u[q] = (char)(u[q] ^ 32);
                    if (u) t = u;
                }
                if (cs->deco == 2) st |= ST_STRIKE;
                S->size = cs->size, S->role = css_role(cs);
                add_text_atoms(S, t, in->len, st, 0, (in->style & ST_LINK) ? in->href : NULL, (in->style & ST_COLOR) ? in->color : cs->color ? cs->color : 1u);
                S->size = size0, S->role = role0;
                for (k = first; k < S->n; k++) {
                    atom *a = &S->a[k];
                    a->ci = ci;
                    if (ls != 0 && a->kind == A_TEXT) { /* letter-spacing: after every character */
                        size_t j = 0;
                        uint32_t cp;
                        while (apress_utf8_next(a->s, (size_t)a->len, &j, &cp)) a->w += ls;
                    }
                    if (k > first && ci && (ci->s->display == CD_IBLOCK || ci->s->nowrap == 1)) { /* inline-block, nowrap: one piece */
                        a->nobreak = 1;
                        if (a->kind == A_SPACE && !a->glued) a->kind = A_TEXT;
                    }
                }
                break;
            }
            /* a [text]{pill} without a colour: the accent's */
            add_text_atoms(S, in->s, in->len, in->style, code, (in->style & ST_LINK) ? in->href : NULL,
                           in->color ? in->color : (in->style & ST_PILL) ? S->d->th->accent : 0);
            if (!code && !(in->style & ST_PILL)) break;
            for (k = first; k < S->n && S->a[k].kind == A_SPACE; k++) {}
            if (k < S->n) S->a[k].lead = pad;
            lo = k;
            for (k = S->n - 1; k >= first && S->a[k].kind == A_SPACE; k--) {}
            if (k >= first) S->a[k].trail = pad;
            if (!code) /* a capsule is never cut in two: its words held together, its spaces kept */
                for (; k > lo; k--) {
                    S->a[k].nobreak = 1;
                    if (S->a[k].kind == A_SPACE && !S->a[k].glued) S->a[k].kind = A_TEXT;
                }
            break;
        }
        case IL_MATH: {
            atom *a = at_add(S, A_BOX);
            if (!a) return;
            apress_math(S->d, in->s, in->len, S->size, 0, S->color, S->line, &a->box);
            a->w = a->box.w;
            a->size = S->size;
            a->style = in->style;
            a->href = (in->style & ST_LINK) ? in->href : NULL;
            break;
        }
        case IL_FNREF: {
            atom *a = at_add(S, A_BOX);
            char num[16];
            int n;
            apress_ivec v;
            if (!a) return;
            memset(&v, 0, sizeof v);
            n = snprintf(num, sizeof num, "%d", in->fn);
            a->w = apress_text(S->d, &v, 0, -S->size * 0.36f, num, n, S->size * 0.64f, S->d->th->accent, ROLE_BODY, 0) + S->size * 0.08f;
            a->box.w = a->w;
            a->box.asc = S->size * 0.8f;
            a->box.n = v.n;
            a->box.items = v.n ? (apress_item *)apress_alloc(&S->d->A, sizeof(apress_item) * (size_t)v.n) : NULL;
            if (a->box.items) memcpy(a->box.items, v.p, sizeof(apress_item) * (size_t)v.n);
            apress_iv_free(&v);
            a->fn = in->fn;
            a->nobreak = 1;
            a->size = S->size;
            break;
        }
        case IL_BREAK:
            at_add(S, A_BREAK);
            break;
        default:
            break;
        }
    }
    /* the boxes of the style sheets' spans: their padding and borders beside their first and last pieces */
    if (S->node) {
        int k;
        for (k = 0; k < S->n; k++) {
            atom *a = &S->a[k];
            const cssinl *c = a->ci;
            int j;
            if (!c || !c->deco || !c->span || a->kind == A_SPACE) continue;
            for (j = k - 1; j >= 0 && S->a[j].kind == A_SPACE && S->a[j].ci == c; j--) {}
            if (j < 0 || !S->a[j].ci || S->a[j].ci->span != c->span) a->lead += c->e[3];
            for (j = k + 1; j < S->n && S->a[j].kind == A_SPACE && S->a[j].ci && S->a[j].ci->span == c->span; j++) {}
            if (j >= S->n || !S->a[j].ci || S->a[j].ci->span != c->span) a->trail += c->e[1];
        }
    }
    /* line ends between two CJK characters vanish; CJK-Latin spacing */
    {
        int k;
        for (k = 0; k < S->n; k++) {
            atom *a = &S->a[k];
            if (a->kind == A_SPACE && a->glued && k > 0 && k + 1 < S->n && S->a[k - 1].cjk && S->a[k + 1].cjk) {
                memmove(&S->a[k], &S->a[k + 1], sizeof(atom) * (size_t)(S->n - k - 1));
                S->n--;
                k--;
                continue;
            }
            if (k + 1 < S->n && a->kind == A_TEXT && S->a[k + 1].kind == A_TEXT && !a->code && !S->a[k + 1].code) {
                const atom *b = &S->a[k + 1];
                size_t i0 = 0, j = 0;
                uint32_t last = 0, first = 0;
                while (apress_utf8_next(a->s, (size_t)a->len, &i0, &last)) {}
                apress_utf8_next(b->s, (size_t)b->len, &j, &first);
                if ((a->ideo && !b->cjk && is_alnum_cp(first)) || (!a->cjk && b->ideo && is_alnum_cp(last))) a->gap = a->size * 0.25f;
            }
        }
    }
}

typedef struct lline {
    int b, e;          /* atoms [b, e) */
    float w;           /* natural width */
    int hard, last;    /* ended by a hard break; the paragraph's last line */
} lline;

/* greedy filling: the lines of atoms within width (R6: the first nw lines within widths of their own, beside floats) */
APRESS_COLD static int fill_lines(astate *S, float width, float first_indent, const float *widths, int nw, lline **out) {
    lline *L = NULL;
    int nl = 0, cap = 0, i = 0;
    while (i < S->n) {
        int b, k, last_break = -1, e1;
        float x = 0, x_at_break = 0, lw = (nl < nw ? widths[nl] : width) - (nl == 0 ? first_indent : 0);
        while (i < S->n && S->a[i].kind == A_SPACE) i++; /* no space at a line start */
        if (i >= S->n) break;
        b = i;
        for (k = i; k < S->n; k++) {
            atom *a = &S->a[k];
            float add;
            if (a->kind == A_BREAK) break;
            if (a->kind == A_SPACE) {
                last_break = k;
                x_at_break = x;
                x += a->w;
                continue;
            }
            if (k > b && !a->nobreak && S->a[k - 1].kind != A_SPACE) {
                last_break = k;
                x_at_break = x;
            }
            add = a->lead + a->w + a->trail;
            if (x + add > lw + 0.01f && k > b) {
                if (last_break > b) break;
                /* nothing to break at: the atom goes to the next line (or is cut below) */
                last_break = k;
                x_at_break = x;
                break;
            }
            x += add + a->gap;
        }
        if (nl == cap) {
            int nc = cap ? cap * 2 : 16;
            lline *p = (lline *)realloc(L, (size_t)nc * sizeof(lline));
            if (!p) break;
            L = p;
            cap = nc;
        }
        /* the paragraph's end, unless its last line is one word wider than the line: cut below like any other */
        for (e1 = k; e1 > b + 1 && S->a[e1 - 1].kind == A_SPACE; e1--) {}
        if ((k >= S->n || S->a[k].kind == A_BREAK) &&
            !(e1 == b + 1 && S->a[b].kind == A_TEXT && S->a[b].w > lw + 0.01f && !S->a[b].cjk && S->a[b].len > 1)) {
            int e = k;
            while (e > b && S->a[e - 1].kind == A_SPACE) e--;
            L[nl].b = b;
            L[nl].e = e;
            L[nl].hard = k < S->n;
            L[nl].last = k >= S->n;
            nl++;
            i = k + 1;
        } else {
            int e = last_break;
            if (e <= b) e = b + 1;
            /* a single atom wider than the line: cut a word by characters */
            if (e == b + 1 && S->a[b].kind == A_TEXT && S->a[b].w > lw && !S->a[b].cjk && S->a[b].len > 1) {
                atom *a = &S->a[b];
                size_t j = 0, cut = 0;
                uint32_t cp;
                float acc = 0;
                while (apress_utf8_next(a->s, (size_t)a->len, &j, &cp)) {
                    float adv = apress_advance(S->d, a->font, cp, a->size);
                    if (acc + adv > lw && cut > 0) break;
                    acc += adv;
                    cut = j;
                }
                if (cut > 0 && cut < (size_t)a->len && S->n < S->cap + 100000) {
                    atom rest = *a, *na;
                    rest.s = a->s + cut;
                    rest.len = a->len - (int)cut;
                    rest.w = a->w - acc;
                    rest.nobreak = 0;
                    rest.lead = 0;
                    a->len = (int)cut;
                    a->w = acc;
                    a->trail = 0;
                    a->gap = 0;
                    na = at_add(S, A_TEXT);
                    if (na) {
                        a = &S->a[b];
                        memmove(&S->a[b + 2], &S->a[b + 1], sizeof(atom) * (size_t)(S->n - b - 2));
                        S->a[b + 1] = rest;
                    }
                }
            }
            {
                int ee = e;
                while (ee > b && S->a[ee - 1].kind == A_SPACE) ee--;
                L[nl].b = b;
                L[nl].e = ee;
                L[nl].hard = 0;
                L[nl].last = 0;
                nl++;
            }
            i = e;
        }
        (void)x_at_break;
    }
    if (nl > 0) L[nl - 1].last = 1;
    *out = L;
    return nl;
}

typedef struct runb {
    char *s;
    float *extra;
    int n, cap, ncp;
} runb;

APRESS_COLD static void rb_put(runb *r, const char *s, int len) {
    if (r->n + len + 1 > r->cap) {
        int nc = r->cap ? r->cap * 2 : 256;
        char *p;
        while (nc < r->n + len + 1) nc *= 2;
        p = (char *)realloc(r->s, (size_t)nc);
        if (!p) return;
        r->s = p;
        {
            float *e = (float *)realloc(r->extra, sizeof(float) * (size_t)nc);
            if (!e) return;
            r->extra = e;
        }
        r->cap = nc; /* only when both have grown */
    }
    {
        size_t i = 0;
        uint32_t cp;
        while (apress_utf8_next(s, (size_t)len, &i, &cp)) r->extra[r->ncp++] = 0;
    }
    memcpy(r->s + r->n, s, (size_t)len);
    r->n += len;
}

typedef struct linfo {
    float x, width, top, size;
    int align;
    float natural;     /* R6 (out): the line's natural width, its pieces' paddings in */
} linfo;

/* draws one line's atoms; returns its height. top: the line box's top. */
APRESS_COLD static float emit_line(apress_doc *d, astate *S, const lline *ln, linfo *li, apress_ivec *v, float lead, int *fns, int *nfns,
                       int fncap) {
    float asc, desc, line_h, base, x, extra = 0, natural = 0, wsum = 0, per = 0, half;
    int k, pass;
    float fasc = 0, fdesc = 0, *xs = S->node ? (float *)calloc(2 * (size_t)(ln->e - ln->b + 1), sizeof(float)) : NULL;
    apress_font_extent(d, S->role, li->size, &fasc, &fdesc);
    asc = fasc;
    desc = fdesc;
    for (k = ln->b; k < ln->e; k++) {
        atom *a = &S->a[k];
        if (a->kind == A_BOX) {
            asc = AP_MAX(asc, a->box.asc + li->size * 0.12f);
            desc = AP_MAX(desc, a->box.desc + li->size * 0.08f);
        }
        natural += (a->kind == A_TEXT ? a->lead + a->trail : 0) + a->w + (k + 1 < ln->e ? a->gap : 0);
        if (k + 1 < ln->e) {
            const atom *b = &S->a[k + 1];
            if (a->kind == A_SPACE) wsum += 3;
            else if (b->kind != A_SPACE && (a->cjk || b->cjk) && a->kind == A_TEXT && b->kind == A_TEXT) wsum += 1;
        }
    }
    if (S->node) { /* CSS: each piece's line-height round its glyphs (the half leading), the line as tall as they need */
        float A = half = (li->size * lead - (fasc + fdesc)) / 2 + fasc, D = li->size * lead - A;
        for (k = ln->b; k < ln->e; k++) {
            atom *a = &S->a[k];
            float pa, pd, h2;
            if (a->kind != A_TEXT || a->size <= li->size) continue;
            apress_font_extent(d, a->ci ? css_role(a->ci->s) : S->role, a->size, &pa, &pd);
            h2 = (a->size * lead - (pa + pd)) / 2;
            A = AP_MAX(A, h2 + pa), D = AP_MAX(D, h2 + pd);
        }
        A = AP_MAX(A, asc), D = AP_MAX(D, desc);
        line_h = A + D;
        base = li->top + A;
    } else {
        line_h = AP_MAX(li->size * lead, asc + desc + li->size * 0.25f);
        half = (line_h - (fasc + fdesc)) / 2;
        base = li->top + AP_MAX(half + fasc, asc + li->size * 0.06f);
        if (base + desc > li->top + line_h) line_h = base + desc - li->top + li->size * 0.1f;
    }
    x = li->x;
    li->natural = natural;
    if (li->align == AL_JUSTIFY && !ln->last && !ln->hard && wsum > 0) {
        extra = li->width - natural;
        if (extra > 0 && extra < li->width * 0.35f) per = extra / wsum;
        if (per > li->size * 0.45f) per = 0; /* stretched too far (a short word before a long URL): left as it is */
    } else if (li->align == AL_CENTER) {
        x += (li->width - natural) / 2;
    } else if (li->align == AL_RIGHT) {
        x += li->width - natural;
    }
    /* pass 0: decorations behind the text; pass 1: the text, boxes and links */
    for (pass = 0; pass < 2; pass++) {
        float cx = x;
        runb rb;
        int rstart = -1;
        float rx = 0;
        memset(&rb, 0, sizeof rb);
        for (k = ln->b; k <= ln->e; k++) {
            atom *a = k < ln->e ? &S->a[k] : NULL;
            float share = 0;
            int same = a && rstart >= 0 && a->kind != A_BOX && S->a[rstart].kind == A_TEXT &&
                       (a->kind == A_SPACE ? (k + 1 < ln->e && S->a[k + 1].kind == A_TEXT && S->a[k + 1].font == S->a[rstart].font &&
                                              S->a[k + 1].style == S->a[rstart].style && S->a[k + 1].code == S->a[rstart].code &&
                                              S->a[k + 1].size == S->a[rstart].size && a->style == S->a[rstart].style && a->code == S->a[rstart].code &&
                                              S->a[k + 1].ci == S->a[rstart].ci && S->a[k + 1].color == S->a[rstart].color)
                                           : (a->font == S->a[rstart].font && a->style == S->a[rstart].style && a->code == S->a[rstart].code &&
                                              a->size == S->a[rstart].size && a->color == S->a[rstart].color && a->href == S->a[rstart].href && !a->lead &&
                                              a->ci == S->a[rstart].ci));
            if (rstart >= 0 && !same) {
                /* close the run [rstart, k) */
                atom *r0 = &S->a[rstart];
                float rw = cx - rx - (S->a[k - 1].trail);
                if (pass == 0) {
                    float fa, fd;
                    apress_font_extent(d, r0->code ? ROLE_MONO : S->role, r0->size, &fa, &fd);
                    if (r0->code && !r0->ci) {
                        apress_item *c = apress_add_rect(v, rx - r0->lead + 0.5f, base - fa * 0.9f, rw + r0->lead + S->a[k - 1].trail - 1.0f,
                                                         fa * 0.9f + fd * 1.05f, r0->size * 0.24f, d->th->code_bg);
                        if (c) { /* a fine border round the chip */
                            c->stroke = d->th->line;
                            c->b = 0.45f;
                        }
                    }
                    if (r0->style & ST_PILL) { /* a capsule: its colour at 15 %, a crisp border, bold text of the colour */
                        apress_item *c = apress_add_rect(v, rx - r0->lead + 0.5f, base - fa * 0.92f, rw + r0->lead + S->a[k - 1].trail - 1.0f,
                                                         fa * 0.92f + fd * 1.0f, r0->size * 0.16f, (r0->color & 0xFFFFFF00u) | 0x26u);
                        if (c) {
                            c->stroke = (r0->color & 0xFFFFFF00u) | 0x8Cu;
                            c->b = 0.6f;
                        }
                    } else if (r0->style & ST_HL) {
                        apress_item *c = apress_iv_add(v, IT_RECT);
                        if (c) {
                            c->x = rx - 1.2f;
                            c->y = base - fa * 0.92f;
                            c->w = rw + 2.4f;
                            c->h = fa * 0.92f + fd * 0.9f;
                            c->a = r0->size * 0.2f;
                            c->fill = d->th->hl;
                        }
                    } else if ((r0->style & ST_BOLD) && S->mark && !r0->code && !r0->ci) /* strong_mark: the accent (or its colour) at 13 % under the bold */
                        apress_add_rect(v, rx - 0.6f, base - fa * 0.3f, rw + 1.2f, fa * 0.3f + fd * 0.6f, 1,
                                        ((d->mark_rgb ? d->mark_rgb : d->th->accent) & 0xFFFFFF00u) | 0x21u);
                } else {
                    apress_item *t = apress_iv_add(v, IT_TEXT);
                    char *s = apress_strndup(&d->A, rb.s, (size_t)rb.n);
                    float *ex = NULL;
                    int q, any = 0;
                    for (q = 0; q < rb.ncp; q++)
                        if (rb.extra[q] != 0) any = 1;
                    if (any) {
                        ex = (float *)apress_alloc(&d->A, sizeof(float) * (size_t)rb.ncp);
                        if (ex) memcpy(ex, rb.extra, sizeof(float) * (size_t)rb.ncp);
                    }
                    if (t && s) {
                        t->x = rx;
                        t->y = base;
                        t->w = rw;
                        t->a = r0->size;
                        t->fill = r0->color;
                        t->font = r0->font;
                        t->flags = (uint8_t)((((r0->style & ST_BOLD) ? IF_BOLD : 0) | ((r0->style & ST_ITALIC) ? IF_ITALIC : 0)) &
                                             ~native_of(d, r0->ci ? css_role(r0->ci->s) : S->role, r0->font)); /* R7 */
                        t->u.text.s = s;
                        t->u.text.len = rb.n;
                        t->u.text.extra = ex;
                    }
                    if (r0->style & ST_STRIKE) {
                        apress_add_line(v, rx, base - r0->size * 0.3f, rx + rw, base - r0->size * 0.3f, r0->size * 0.06f, r0->color);
                    }
                    if (r0->href) {
                        apress_item *l = r0->ci && r0->ci->noline ? NULL : apress_iv_add(v, IT_LINE), *lk;
                        if (l) {
                            l->x = rx;
                            l->y = l->h = base + r0->size * 0.14f;
                            l->w = rx + rw;
                            l->a = 0.5f;
                            l->stroke = (r0->color & 0xFFFFFF00u) | 0x80u;
                        }
                        lk = apress_iv_add(v, IT_LINK);
                        if (lk) {
                            lk->x = rx;
                            lk->y = base - r0->size * 0.95f;
                            lk->w = rw;
                            lk->h = r0->size * 1.25f;
                            lk->u.href = r0->href;
                        }
                    }
                }
                rb.n = rb.ncp = 0;
                rstart = -1;
            }
            if (!a) break;
            if (k + 1 < ln->e) {
                const atom *b = &S->a[k + 1];
                if (a->kind == A_SPACE) share = 3 * per;
                else if (b->kind != A_SPACE && (a->cjk || b->cjk) && a->kind == A_TEXT && b->kind == A_TEXT) share = per;
            }
            if (a->kind == A_BOX) {
                if (pass == 1) {
                    int q;
                    for (q = 0; q < a->box.n; q++) {
                        apress_item *it = apress_iv_add(v, a->box.items[q].kind);
                        if (it) {
                            *it = a->box.items[q];
                            if (AP_PATHED(it)) { /* the path's points are its own: copied before moving */
                                int np = 0, z;
                                float *pts;
                                for (z = 0; z < it->u.path.nops; z++) np += it->u.path.ops[z] == 'C' ? 3 : it->u.path.ops[z] == 'Z' ? 0 : 1;
                                pts = (float *)apress_alloc(&d->A, sizeof(float) * (size_t)(np * 2 + 1));
                                if (pts) {
                                    memcpy(pts, it->u.path.pts, sizeof(float) * (size_t)np * 2);
                                    it->u.path.pts = pts;
                                }
                            }
                        }
                    }
                    apress_iv_shift(v, v->n - a->box.n, cx, base);
                    if (a->fn) {
                        apress_item *lk = apress_iv_add(v, IT_LINK);
                        char *h = (char *)apress_alloc(&d->A, 16);
                        if (lk && h) {
                            snprintf(h, 16, "#fn-%d", a->fn);
                            lk->x = cx;
                            lk->y = base - a->size;
                            lk->w = a->w;
                            lk->h = a->size;
                            lk->u.href = h;
                        }
                        if (fns && *nfns < fncap) fns[(*nfns)++] = a->fn;
                    }
                    if (a->href) {
                        apress_item *lk = apress_iv_add(v, IT_LINK);
                        if (lk) {
                            lk->x = cx;
                            lk->y = base - a->box.asc;
                            lk->w = a->w;
                            lk->h = a->box.asc + a->box.desc;
                            lk->u.href = a->href;
                        }
                    }
                }
                cx += a->w + share + a->gap;
                continue;
            }
            if (rstart < 0) {
                rstart = k;
                rx = cx + a->lead;
            }
            if (xs && pass == 0) xs[(k - ln->b) * 2] = cx; /* the piece's place, for the boxes of spans */
            if (a->kind == A_SPACE) {
                /* the space glyph, stretched to its place in the line */
                rb_put(&rb, " ", 1);
                if (rb.ncp) rb.extra[rb.ncp - 1] = a->w + share - apress_advance(d, S->a[rstart].font, ' ', S->a[rstart].size);
                cx += a->w + share;
                if (xs && pass == 0) xs[(k - ln->b) * 2 + 1] = cx;
            } else {
                int cp0 = rb.ncp;
                if (k > rstart && a->lead) cx += a->lead;
                rb_put(&rb, a->s, a->len);
                if (a->ci && a->ci->s->letter != 0) /* letter-spacing: after each character (in a->w already) */
                    for (; cp0 < rb.ncp; cp0++) rb.extra[cp0] += a->ci->s->letter;
                if (xs && pass == 0) xs[(k - ln->b) * 2 + 1] = cx + (k == rstart ? a->lead : 0) + a->w + a->trail;
                cx += (k == rstart ? a->lead : 0) + a->w + a->trail + a->gap + share;
                if (rb.ncp) rb.extra[rb.ncp - 1] += a->gap + share + a->trail;
                /* the run must reproduce the atom widths: fix the advance of its glyphs */
                {
                    size_t j = 0;
                    uint32_t cp;
                    float sum = 0;
                    while (apress_utf8_next(a->s, (size_t)a->len, &j, &cp)) sum += apress_advance(d, a->font, cp, a->size) + (a->ci ? a->ci->s->letter : 0);
                    if (rb.ncp && apress_fabsf(sum - a->w) > 0.001f) rb.extra[rb.ncp - 1] += a->w - sum;
                }
            }
        }
        free(rb.s);
        free(rb.extra);
        if (xs && pass == 0) { /* the spans' boxes: one for each run of pieces of a span on the line, under its text */
            int a0 = ln->b, a1;
            while (a0 < ln->e) {
                const cssinl *c = S->a[a0].ci;
                if (!c || !c->deco || !c->span) {
                    a0++;
                    continue;
                }
                for (a1 = a0 + 1; a1 < ln->e && S->a[a1].ci && S->a[a1].ci->span == c->span; a1++) {}
                {
                    float fa, fd, x0 = xs[(a0 - ln->b) * 2], x1 = xs[(a1 - 1 - ln->b) * 2 + 1], y0, y1;
                    const css_style *s = c->s;
                    apress_item *r;
                    apress_font_extent(d, css_role(s), s->size, &fa, &fd);
                    if (fd > s->size * 0.20f) { /* R6: a deep descent (LXGW WenKai's hhea: 0.244 em): the box on the glyphs' body */
                        fd = AP_MIN(fd, s->size * 0.18f);
                        fa = AP_MIN(fa, s->size * 0.88f);
                    }
                    y0 = base - fa - c->e[0], y1 = base + fd + c->e[2];
                    float rr[4];
                    css_radii(s, x1 - x0, y1 - y0, rr);
                    r = css_ground(d, v, s, x0, y0, x1 - x0, y1 - y0, rr);
                    if (r && (s->bs[0] || s->bs[1])) r->stroke = s->bc[0], r->b = s->bs[0] ? s->bw[0] : s->bw[1]; /* its border (one for all) */
                }
                a0 = a1;
            }
        }
    }
    free(xs);
    return line_h;
}

/* ---------------------------------------------------------------- layout context */

typedef struct lbound { /* the bottoms of the lines laid out by lay_into (a table cell's) */
    float *y;
    int n, cap;
} lbound;

typedef struct lctx {
    apress_doc *d;
    float x, w;
    int frames[AP_MAX_NEST], nframes;
    float size, lead;
    uint32_t color;
    int align;
    apress_box **out;
    int nout, cout;
    int *outn;              /* the count of the list in use */
    float pending;          /* space before the next box */
    int page_before;
    int heading_seq;
    int depth;
    int in_columns;
    uint32_t bold;          /* the colour of bold text (0: the text's) */
    int mark;               /* strong_mark: a paragraph's bold underlaid */
    int banner;             /* inside a ::: banner: its headings white */
    uint32_t goal_bar;      /* the bar of a banner's ::: goal */
    const char *banner_header; /* a banner's header="...": its chapter's running header */
    int in_dark_card;       /* inside a ::: card dark=true: its code on the card itself */
    int dark_card_headed;   /* ... a card with a title bar (and its badge): the code without a badge of its own */
    int into_role, line;    /* the role lay_into lays out in (ROLE_BODY), and its messages' line (a table's, else 0) */
    lbound *ends;           /* lay_into keeps its lines' bottoms here */
    /* the style sheets (R5) */
    struct css_node *node;  /* the element whose blocks are being laid out (a built-in container's) */
    struct css_node *inode; /* the element whose text is being laid out */
    const char *pname;      /* the name of the page the boxes go on (CSS page:) */
    int list_start;         /* the number of a list's first item */
    const uint32_t *code_colors; /* a code block styled by the sheets: its tokens' colours and flags, size, leading, font */
    const uint8_t *code_flags;
    float code_size, code_lead;
    int code_role;
    /* R6 */
    float tr;               /* 1 - the opacity of what is laid out (the open elements' opacities multiplied) */
    int cbf;                /* the frame of the containing block of position: absolute (its index + 1; 0: the page) */
    const apress_block *self; /* the float or absolute element being laid out apart (not taken out of the flow again) */
    struct {
        float w, rem;       /* the width a float takes (margins in), the height it still goes down */
        int side, id;       /* 1 left, 2 right; its order (those of an element: from its start) */
    } fl[8];
    int nfl;
    apress_abs *pabs;       /* elements on the page's box waiting for the next box */
    const char *href;       /* R7: the link of the block whose frame is opened next (::: a href=...) */
    float neg;              /* R7: the most negative margin pending (CSS: the largest positive one plus it) */
} lctx;

/* font_synthesis: none: bold set apart without a stroke, by a deeper ink: the primary when it is darker than the ink,
 * else #0F172A when that is; white on a dark ground (a dark theme or card, a banner). A colour set already stays (the
 * goal's amber); with the stroke, nothing changes */
#define LUM(c) (299 * ((c) >> 24) + 587 * (((c) >> 16) & 255u) + 114 * (((c) >> 8) & 255u))
APRESS_COLD static uint32_t strong_ink(const lctx *L) {
    const apress_theme *t = L->d->th;
    uint32_t c = t->primary;
    if (!L->d->nosynth || L->bold) return L->bold;
    if (t->dark || L->banner) return 0xFFFFFFFFu;
    if (LUM(c) >= LUM(t->ink)) c = 0x0F172AFFu;
    return LUM(c) < LUM(t->ink) ? c : t->ink;
}
#undef LUM

/* R6: paints at an opacity (0 - 1): every colour's alpha, every gradient stop's, every image's times it */
APRESS_COLD static uint32_t fade1(uint32_t c, float op) { return (c & 0xFFFFFF00u) | (uint32_t)((float)(c & 255) * op + 0.5f); }

APRESS_COLD static void fade(apress_item *p, int n, float op) {
    int i, k;
    for (i = 0; i < n; i++) {
        apress_item *it = &p[i];
        apress_deco *g = it->kind == IT_RECT ? (apress_deco *)(uintptr_t)it->u.deco : it->kind == IT_PATH ? (apress_deco *)(uintptr_t)it->u.path.deco : NULL;
        if (it->kind == IT_IMAGE) it->c = 1 - (1 - it->c) * op;
        if (it->kind >= IT_IMAGE) continue;
        it->fill = fade1(it->fill, op), it->stroke = fade1(it->stroke, op), it->fill2 = fade1(it->fill2, op);
        for (k = 0; g && !g->shadow && k < g->nstops; k++) g->stops[k].rgba = fade1(g->stops[k].rgba, op); /* a shadow's: its profile */
    }
}

/* R6: the floats still beside the flow on a side (1 left, 2 right, 3 both): the width they take, the height they go on */
APRESS_COLD static float float_room(const lctx *L, int side, float below, float *rem) {
    float w = 0;
    int k;
    if (rem) *rem = 0;
    for (k = 0; k < L->nfl; k++)
        if ((L->fl[k].side & side) && L->fl[k].rem > below) {
            w += L->fl[k].w;
            if (rem && L->fl[k].rem > *rem) *rem = L->fl[k].rem;
        }
    return w;
}

APRESS_COLD static apress_box *box_add(lctx *L, apress_ivec *v, float h, int flags) {
    apress_doc *d = L->d;
    apress_box *b = (apress_box *)apress_alloc(&d->A, sizeof *b);
    int i, k;
    if (!b) return NULL;
    if (v && v->n && L->tr > 0) fade(v->p, v->n, 1 - L->tr); /* R6: opacity */
    b->h = h;
    b->space = L->pending + L->neg, L->neg = 0;
    b->flags = flags | (L->page_before ? FB_PAGE_BEFORE : 0);
    b->toc = -1;
    b->pname = L->pname;
    b->abs = L->pabs, L->pabs = NULL; /* R6: elements on the page waiting for a box */
    for (k = i = 0; k < L->nfl; k++) { /* R6: the floats go on down past it (kept with the lines beside them) */
        if (L->fl[k].rem > 0.01f) b->flags |= FB_NO_BREAK_BEFORE;
        if ((L->fl[k].rem -= b->space + h) > 0.01f) L->fl[i++] = L->fl[k];
    }
    L->nfl = i;
    L->pending = 0;
    L->page_before = 0;
    b->nframes = L->nframes;
    memcpy(b->frames, L->frames, sizeof(int) * (size_t)L->nframes);
    if (v && v->n) {
        b->items = (apress_item *)apress_alloc(&d->A, sizeof(apress_item) * (size_t)v->n);
        if (b->items) {
            memcpy(b->items, v->p, sizeof(apress_item) * (size_t)v->n);
            b->nitems = v->n;
        }
        if (v->oom) d->oom = 1;
    }
    { /* into the boxes of a column being laid out, or the document's */
        apress_box ***arr = L->out ? &L->out : &d->boxes;
        int *n = L->out ? &L->nout : &d->nboxes, *cap = L->out ? &L->cout : &d->cboxes;
        if (*n == *cap) {
            int nc = *cap ? *cap * 2 : 64;
            apress_box **p = (apress_box **)realloc(*arr, sizeof(apress_box *) * (size_t)nc);
            if (!p) {
                d->oom = 1;
                return b;
            }
            *arr = p;
            *cap = nc;
        }
        (*arr)[(*n)++] = b;
        for (i = 0; i < L->nframes; i++)
            if (d->frames[L->frames[i]].first < 0) d->frames[L->frames[i]].first = *n - 1;
    }
    return b;
}

/* the footnotes a box calls */
APRESS_COLD static void box_fns(apress_doc *d, apress_box *b, const int *fns, int n) {
    if (!b || n <= 0 || !(b->fns = (int *)apress_alloc(&d->A, sizeof(int) * (size_t)n))) return;
    memcpy(b->fns, fns, sizeof(int) * (size_t)n);
    b->nfns = n;
}


APRESS_COLD static int box_count(const lctx *L) { return L->out ? L->nout : L->d->nboxes; }
APRESS_COLD static apress_box *box_at(const lctx *L, int i) { return L->out ? L->out[i] : L->d->boxes[i]; }

APRESS_COLD static int frame_open(lctx *L, int kind, float x, float w, uint32_t fill, uint32_t stroke, uint32_t bar, float radius, float pad,
                      int keep) {
    apress_doc *d = L->d;
    apress_frame *f;
    if (L->nframes >= AP_MAX_NEST) return -1;
    if (d->nframes == d->cframes) {
        int nc = d->cframes ? d->cframes * 2 : 32;
        apress_frame *p = (apress_frame *)realloc(d->frames, sizeof(apress_frame) * (size_t)nc);
        if (!p) {
            d->oom = 1;
            return -1;
        }
        d->frames = p;
        d->cframes = nc;
    }
    f = &d->frames[d->nframes];
    memset(f, 0, sizeof *f);
    f->kind = kind;
    f->x = x;
    f->w = w;
    f->fill = fill;
    f->stroke = stroke;
    f->bar = bar;
    f->radius = radius;
    f->stroke_w = (stroke & 255) ? 0.6f : 0;
    f->bar_w = (bar & 255) ? 3.0f : 0;
    f->pad = pad;
    f->keep = keep;
    f->first = f->last = -1;
    f->tr = L->tr;
    f->href = L->href, L->href = NULL;
    L->frames[L->nframes++] = d->nframes;
    return d->nframes++;
}

APRESS_COLD static void frame_close(lctx *L, int fi) {
    apress_doc *d = L->d;
    apress_frame *f;
    int i;
    if (fi < 0) return;
    f = &d->frames[fi];
    if (L->nframes > 0 && L->frames[L->nframes - 1] == fi) L->nframes--;
    f->last = box_count(L) - 1;
    f->total = 0;
    if (f->first < 0) {
        f->kind = -1; /* empty: nothing to draw */
        return;
    }
    for (i = f->first; i <= f->last; i++) f->total += box_at(L, i)->h + (i > f->first ? box_at(L, i)->space : 0);
}

APRESS_COLD static void spacer(lctx *L, float h, int flags) {
    box_add(L, NULL, h, flags | FB_SPACER);
}

/* R7: a block's #id as an anchor: a box of nothing kept with the next; keep: the space pending left to the block's own
 * margin (the anchor at the end of the space before it), else taken (the anchor at the block's top) */
APRESS_COLD static void anchor_box(lctx *L, const char *id, int keep) {
    float p = L->pending;
    apress_box *ab;
    if (keep) L->pending = 0;
    if ((ab = box_add(L, NULL, 0, FB_KEEP_NEXT | FB_SPACER)) != NULL) ab->anchor = id;
    if (keep) L->pending = p;
}

/* R6: clear: the flow taken below the floats of a side (1 left, 2 right, 3 both); those floats done with */
APRESS_COLD static void clear_floats(lctx *L, int side) {
    float rem;
    int k, i;
    float_room(L, side, 0, &rem);
    if (rem > 0.01f) spacer(L, rem, 0);
    for (k = i = 0; k < L->nfl; k++)
        if (!(L->fl[k].side & side) && L->fl[k].rem > 0.01f) L->fl[i++] = L->fl[k];
    L->nfl = i;
}

/* a framed block's end: its bottom padding, the frame closed, the space after it */
APRESS_COLD static void frame_end(lctx *L, int f, float py, float after) {
    L->pending = 0;
    spacer(L, py, FB_NO_BREAK_BEFORE);
    frame_close(L, f);
    L->pending = after;
}

/* a cover: a page of its own */
APRESS_COLD static void cover_page(lctx *L, apress_ivec *v, float ph) {
    L->pending = 0;
    L->page_before = 1;
    box_add(L, v, ph, FB_COVER | FB_PAGE_AFTER);
    L->page_before = 1;
    apress_iv_free(v);
}

APRESS_COLD static void space_before(lctx *L, float s) {
    if (s < L->neg) L->neg = s; /* R7: a negative margin (a banner pulled up into its box's padding) */
    else if (s > L->pending) L->pending = s;
}

/* paragraph-like inline content as line boxes; marker: items drawn in the first line's box */
APRESS_COLD static void lay_inlines(lctx *L, const apress_inline *in, float size, uint32_t color, int role, int align, float lead, int line,
                        apress_ivec *marker, float marker_base_fix, int keep_flags, const char *anchor, int heading,
                        const char *heading_text) {
    apress_doc *d = L->d;
    astate S;
    lline *lines = NULL;
    int nl, i, fns[32], nfns, nw = 0;
    float indent, xo[64], ws[64];
    if (L->w < d->base * 2) L->w = d->base * 2; /* the callers put their width back */
    memset(&S, 0, sizeof S);
    S.d = d;
    S.size = size;
    S.color = color;
    S.role = role;
    S.line = line;
    S.bold = L->bold;
    S.mark = L->mark;
    S.node = d->css ? L->inode : NULL;
    S.lead = lead;
    indent = S.node && S.node->st ? CSS_LEN(S.node->st->indent, L->w) : 0; /* R6: text-indent, the first line's */
    if (indent < -L->w * 0.5f) indent = -L->w * 0.5f;
    if (indent > L->w * 0.5f) indent = L->w * 0.5f;
    if (align == AL_JUSTIFY && L->w < d->cw * 0.65f) align = AL_LEFT; /* a narrow column: ragged right, never rivers */
    for (; L->nfl && nw < 64; nw++) { /* R6: the lines beside floats (a line as tall as its leading): past them */
        float y = L->pending + size * lead * (float)nw, l = float_room(L, 1, y, NULL), r = float_room(L, 2, y, NULL);
        if (l <= 0 && r <= 0) break;
        xo[nw] = l, ws[nw] = AP_MAX(L->w - l - r, d->base * 2);
    }
    build_atoms(&S, in);
    nl = fill_lines(&S, L->w, indent, ws, nw, &lines);
    if (nl == 0 && marker && marker->n) { /* an empty item: its marker alone */
        float fa, fd;
        apress_box *b;
        apress_font_extent(d, role, size, &fa, &fd);
        apress_iv_shift(marker, 0, 0, size * lead / 2 + fa / 2 - fd / 2 + marker_base_fix);
        b = box_add(L, marker, size * lead, keep_flags);
        (void)b;
    }
    for (i = 0; i < nl; i++) {
        apress_ivec v;
        linfo li;
        float h;
        apress_box *b;
        int flags = keep_flags;
        memset(&v, 0, sizeof v);
        li.x = L->x + (i < nw ? xo[i] : 0) + (i == 0 ? indent : 0); /* R6: beside floats; text-indent */
        li.width = (i < nw ? ws[i] : L->w) - (i == 0 ? indent : 0);
        li.top = 0;
        li.size = size;
        li.align = align;
        nfns = 0;
        if (i == 0 && marker && marker->n) {
            int k;
            for (k = 0; k < marker->n; k++) {
                apress_item *it = apress_iv_add(&v, marker->p[k].kind);
                if (it) *it = marker->p[k];
            }
        }
        h = emit_line(d, &S, &lines[i], &li, &v, lead, fns, &nfns, 32);
        if (i == 0 && marker && marker->n) { /* the marker sits on the first baseline */
            float fa, fd, half;
            apress_font_extent(d, role, size, &fa, &fd);
            half = (size * lead - (fa + fd)) / 2;
            {
                int k;
                for (k = 0; k < marker->n && k < v.n; k++) {
                    v.p[k].y += half + fa + marker_base_fix;
                    if (v.p[k].kind == IT_LINE) v.p[k].h += half + fa + marker_base_fix;
                    if (v.p[k].kind == IT_PATH) {
                        int z, np = 0;
                        float *pts = (float *)v.p[k].u.path.pts;
                        for (z = 0; z < v.p[k].u.path.nops; z++) np += v.p[k].u.path.ops[z] == 'C' ? 3 : v.p[k].u.path.ops[z] == 'Z' ? 0 : 1;
                        for (z = 0; z < np; z++) pts[z * 2 + 1] += half + fa + marker_base_fix;
                    }
                }
            }
        }
        /* orphans and widows: two lines together at both ends of a paragraph */
        if (nl >= 2 && (i == 1 || (i == nl - 1 && nl >= 3))) flags |= FB_NO_BREAK_BEFORE;
        if (heading) flags |= FB_KEEP_NEXT;
        b = box_add(L, &v, h, flags);
        box_fns(d, b, fns, nfns);
        if (b) {
            b->lx = li.x, b->nat = li.natural; /* R6: the line's natural width (a flex item's own) */
            if (i == 0) {
                b->anchor = anchor;
                b->heading = heading;
                b->heading_text = heading_text;
            }
        }
        d->words += lines[i].e - lines[i].b;
        apress_iv_free(&v);
    }
    free(lines);
    free(S.a);
}

/* inline content laid out at (x, w), its lines appended to v from y down; returns their height */
APRESS_COLD static float lay_into(lctx *L, const apress_inline *in, float size, uint32_t color, int align, float lead, float x, float w,
                                  float y, apress_ivec *v, apress_ivec *marker) {
    lctx C = *L;
    float y0 = y;
    int i, q;
    C.x = x;
    C.w = w;
    C.nframes = 0;
    C.pending = C.neg = 0;
    C.page_before = 0;
    C.in_columns = 1;
    C.tr = 0, C.nfl = 0, C.pabs = NULL; /* R6: its opacity, floats and positioned elements its own (the box it goes into takes them) */
    C.nout = 0;
    C.cout = 8;
    C.out = (apress_box **)malloc(sizeof(apress_box *) * 8);
    if (!C.out) return 0;
    lay_inlines(&C, in, size, color, L->into_role, align, lead, L->line, marker, 0, 0, NULL, 0, NULL);
    for (i = 0; i < C.nout; i++) {
        int start = v->n;
        for (q = 0; q < C.out[i]->nitems; q++) {
            apress_item *it = apress_iv_add(v, C.out[i]->items[q].kind);
            if (it) *it = C.out[i]->items[q];
        }
        apress_iv_shift(v, start, 0, y);
        y += C.out[i]->h;
        if (L->ends) {
            lbound *e = L->ends;
            if (e->n == e->cap) {
                float *p = (float *)realloc(e->y, sizeof(float) * (size_t)(e->cap * 2 + 16));
                if (!p) continue;
                e->y = p;
                e->cap = e->cap * 2 + 16;
            }
            e->y[e->n++] = y;
        }
    }
    free(C.out);
    return y - y0;
}

/* the middle of an item, up and down: the line it belongs to */
APRESS_COLD static float item_mid(const apress_item *it) {
    if (it->kind == IT_PATH) return it->u.path.nops ? it->u.path.pts[1] : it->y;
    return it->kind == IT_RECT || it->kind == IT_LINK || it->kind == IT_IMAGE ? it->y + it->h / 2 : it->y;
}

/* src's items appended to dst, moved down by dy; filter: only those whose middle lies in [lo, hi) */
APRESS_COLD static void iv_append(apress_ivec *dst, const apress_ivec *src, float lo, float hi, float dy, int filter) {
    int k, n0 = dst->n;
    for (k = 0; k < src->n; k++) {
        float m = item_mid(&src->p[k]);
        apress_item *it;
        if (filter && (m < lo || m >= hi)) continue;
        if ((it = apress_iv_add(dst, src->p[k].kind)) != NULL) *it = src->p[k];
    }
    if (dy != 0) apress_iv_shift(dst, n0, 0, dy);
}

/* a plain inline of text, for titles and labels */
APRESS_COLD static apress_inline *plain_inline(apress_doc *d, const char *s, int len, int style) {
    apress_inline *t = (apress_inline *)apress_alloc(&d->A, sizeof *t);
    if (t) {
        t->kind = IL_TEXT;
        t->style = style;
        t->s = s;
        t->len = len;
    }
    return t;
}

/* ---------------------------------------------------------------- blocks */

static void lay_blocks(lctx *L, const apress_block *b);
static void lay_builtin(lctx *L, const apress_block *b);

APRESS_COLD static void icon_path(lctx *L, apress_ivec *v, int kind, float x, float y, float s, uint32_t c) {
    apress_pathb pb;
    memset(&pb, 0, sizeof pb);
    apress_pb_ellipse(&pb, x + s / 2, y + s / 2, s / 2 - 0.6f, s / 2 - 0.6f);
    apress_pb_commit(L->d, v, &pb, 0, c, 1.1f, 0);
    if (kind == DV_TIP) { /* a check */
        apress_pb_move(&pb, x + s * 0.28f, y + s * 0.52f);
        apress_pb_line(&pb, x + s * 0.45f, y + s * 0.68f);
        apress_pb_line(&pb, x + s * 0.73f, y + s * 0.34f);
    } else if (kind == DV_NOTE || kind == DV_IMPORTANT) { /* an i */
        apress_pb_move(&pb, x + s / 2, y + s * 0.45f);
        apress_pb_line(&pb, x + s / 2, y + s * 0.74f);
        apress_pb_move(&pb, x + s / 2, y + s * 0.28f);
        apress_pb_line(&pb, x + s / 2, y + s * 0.30f);
    } else { /* an ! */
        apress_pb_move(&pb, x + s / 2, y + s * 0.24f);
        apress_pb_line(&pb, x + s / 2, y + s * 0.56f);
        apress_pb_move(&pb, x + s / 2, y + s * 0.72f);
        apress_pb_line(&pb, x + s / 2, y + s * 0.74f);
    }
    apress_pb_commit(L->d, v, &pb, 0, c, 1.3f, IF_ROUND);
    apress_pb_free(&pb);
}

/* a heading's plain text (its inlines' characters, lines joined), in the arena */
/* a heading's text, whole, in the arena: at most 4,096 bytes, cut between two characters (and said) */
APRESS_COLD static const char *heading_plain(apress_doc *d, const apress_block *b) {
    int n = 0, q, total = 0;
    const apress_inline *p;
    char *s;
    for (p = b->in; p; p = p->next)
        if (p->kind == IL_TEXT || p->kind == IL_CODE || p->kind == IL_MATH) total += p->len;
    if (!(s = (char *)apress_alloc(&d->A, (size_t)AP_MIN(total, 4096) + 1))) return "";
    for (p = b->in; p; p = p->next) {
        if (p->kind != IL_TEXT && p->kind != IL_CODE && p->kind != IL_MATH) continue;
        for (q = 0; q < p->len; q++) {
            if (n == 4096) {
                while (n > 0 && ((unsigned char)p->s[q] & 0xC0) == 0x80 && q > 0) n--, q--; /* back to a character's start */
                s[n] = 0;
                apress_warn(d, b->line, "heading over 4096 bytes: cut in the contents");
                return s;
            }
            s[n++] = p->s[q] == '\n' ? ' ' : p->s[q];
        }
    }
    s[n] = 0;
    return s;
}

APRESS_COLD static void heading(lctx *L, const apress_block *b) {
    apress_doc *d = L->d;
    static const float SCALE[2][5] = {{1, 1.85f, 1.42f, 1.18f, 1.04f}, {1, 1.85f, 1.30f, 1.07f, 1.04f}}; /* density: compact second */
    float size = d->base * SCALE[d->compact][b->level], x0 = L->x, w0 = L->w;
    uint32_t ink = L->banner ? 0xFFFFFFFFu : d->th->ink; /* in a banner: white, its chapter title 19 pt (compact: 1.75 em) */
    apress_ivec marker;
    const apress_toc_entry *te = NULL;
    const char *running;
    int t = L->heading_seq < d->ntoc ? L->heading_seq : -1;
    apress_inline *in = b->in, num;
    memset(&marker, 0, sizeof marker);
    if (t >= 0 && d->toc[t].id == b->id) {
        te = &d->toc[t];
        L->heading_seq++;
    }
    /* the running header's chapter: the contents' title; a banner's header=; a {.notoc} heading's own text */
    running = te ? te->title : NULL;
    if (!te && b->notoc) running = heading_plain(d, b);
    if (L->banner && b->level == 1 && L->banner_header) running = L->banner_header;
    if (L->banner) {
        space_before(L, d->base * 0.3f);
        if (b->level == 1) size = CP(19, d->base * 1.75f);
    } else {
        space_before(L, d->base * (b->level == 1 ? 2.0f : b->level == 2 ? CP(1.5f, 1.25f) : CP(1.1f, 0.9f)));
        if (b->level == 1) apress_add_rect(&marker, L->x, -size * 1.05f, size * 1.3f, 2.4f, 1.2f, d->th->accent); /* a rule above a chapter */
        if (b->level == 2 && d->heading_bar) { /* heading_style: bar: an accent bar, the title 9 pt in */
            apress_add_rect(&marker, L->x, -size * 0.86f, 3.5f, size * 1.08f, 1.2f, d->th->accent);
            L->x += 9;
            L->w -= 9;
        }
    }
    /* the number, when headings are numbered, as a first inline */
    if (te && te->title && b->in) {
        const char *sp = strchr(te->title, ' ');
        int titled = d->src.meta.number_headings == 1 && sp;
        if (titled) {
            memset(&num, 0, sizeof num);
            num.kind = IL_TEXT;
            num.style = ST_BOLD;
            num.s = te->title;
            num.len = (int)(sp - te->title) + 1;
            num.next = b->in;
            in = &num;
        }
    }
    lay_inlines(L, in, size, ink, ROLE_BODY, AL_LEFT, 1.38f, b->line, &marker, 0, 0, b->id, b->level, running);
    L->x = x0;
    L->w = w0;
    L->pending = d->base * (b->level == 1 ? 0.7f : b->level == 2 ? CP(0.7f, 0.45f) : CP(0.45f, 0.32f));
    apress_iv_free(&marker);
}

APRESS_COLD static apress_inline *bolden(apress_doc *d, const apress_inline *in) {
    apress_inline *head = NULL, *tail = NULL;
    for (; in; in = in->next) {
        apress_inline *c = (apress_inline *)apress_alloc(&d->A, sizeof *c);
        if (!c) break;
        *c = *in;
        c->next = NULL;
        c->style |= ST_BOLD;
        if (tail) tail->next = c;
        else head = c;
        tail = c;
    }
    return head;
}

APRESS_COLD static void code_block(lctx *L, const apress_block *b) {
    apress_doc *d = L->d;
    const apress_theme *keep = d->th, *th = d->code_dark ? &d->code_store : keep; /* code_theme: dark, even in a light book */
    float size = d->base * CP(0.84f, 0.80f), lead = CP(1.52f, 1.54f), pad = d->base * CP(0.85f, 0.68f), fa, fd, cw, px;
    /* in a dark card: one surface, the card's; no frame, no ground of its own, the code in line with the card's text,
     * and no badge under a title bar that has one */
    int bare = L->in_dark_card || L->code_colors, badge = b->lang && b->lang[0] && !(bare && L->dark_card_headed) && !L->code_colors;
    int f = -1, state = 0, role = L->code_colors ? L->code_role : ROLE_MONO;
    const char *p = b->text, *end = b->text + b->len;
    uint32_t colors[7];
    uint8_t flags[7] = {0, 0, 0, IF_ITALIC, 0, 0, 0};
    int nlines = 0, li = 0;
    colors[TK_PLAIN] = th->code_ink;
    colors[TK_KEYWORD] = th->kw;
    colors[TK_STRING] = th->str;
    colors[TK_COMMENT] = th->com;
    colors[TK_NUMBER] = th->num;
    colors[TK_TYPE] = th->typ;
    colors[TK_PUNCT] = th->ink2;
    if (L->code_colors) { /* the style sheets': the element's size, leading and font, the spans' colours */
        memcpy(colors, L->code_colors, sizeof colors);
        memcpy(flags, L->code_flags, sizeof flags);
        size = L->code_size, lead = L->code_lead;
    }
    d->th = th;
    apress_font_extent(d, role, size, &fa, &fd);
    px = bare ? 0 : pad;
    cw = L->w - 2 * px;
    if (!L->code_colors) space_before(L, d->base * CP(0.75f, 0.65f));
    if (!bare) f = frame_open(L, FR_CODE, L->x, L->w, th->code_bg, th->line, 0, 6, pad, 1);
    {
        const char *q;
        for (q = p; q <= end; q++)
            if (q == end || *q == '\n') nlines++;
    }
    /* the top padding, with the language badge */
    if (!bare || badge) {
        apress_ivec v;
        float by = bare ? 0 : pad * 0.35f;
        memset(&v, 0, sizeof v);
        if (badge) {
            float bw = apress_measure(d, b->lang, (int)strlen(b->lang), size * 0.82f, ROLE_MONO) + size * 1.0f;
            apress_add_rect(&v, L->x + L->w - bw - px * 0.5f, by, bw, size * 1.35f, size * 0.67f, (th->accent & 0xFFFFFF00u) | 0x24u);
            apress_text(d, &v, L->x + L->w - bw - px * 0.5f + size * 0.5f, by + size * 1.0f, b->lang, (int)strlen(b->lang), size * 0.82f,
                        th->accent, ROLE_MONO, 0);
            if (f >= 0) d->frames[f].label = b->lang;
        }
        if (!L->code_colors) box_add(L, &v, bare ? size * 1.6f : badge ? pad + size * 1.1f : pad, FB_SPACER | FB_KEEP_NEXT);
        apress_iv_free(&v);
    }
    while (p <= end) {
        const char *e = p;
        int len, i, start;
        uint8_t *cls;
        char *exp;
        int elen = 0, col = 0;
        while (e < end && *e != '\n') e++;
        len = (int)(e - p);
        /* tabs to four spaces */
        exp = (char *)malloc((size_t)len * 4 + 1);
        cls = (uint8_t *)malloc((size_t)len * 4 + 1);
        if (!exp || !cls) {
            free(exp);
            free(cls);
            break;
        }
        for (i = 0; i < len; i++) {
            if (p[i] == '\t') {
                int k = 4 - col % 4;
                while (k--) exp[elen++] = ' ', col++;
            } else {
                exp[elen++] = p[i];
                if (((unsigned char)p[i] & 0xC0) != 0x80) col++;
            }
        }
        apress_code_tokens(b->lang, exp, elen, &state, cls);
        /* wrap by width, then draw by token class */
        start = 0;
        do {
            apress_ivec v;
            float x = 0;
            int k = start, cut = elen, first = 1;
            memset(&v, 0, sizeof v);
            {
                size_t j = (size_t)start;
                uint32_t cp;
                while (j < (size_t)elen) {
                    size_t before = j;
                    apress_utf8_next(exp, (size_t)elen, &j, &cp);
                    x += apress_advance(d, apress_font_for(d, cp, role), cp, size);
                    if (x > cw && before > (size_t)start) {
                        cut = (int)before;
                        break;
                    }
                }
            }
            x = L->x + px + (start > 0 ? size * 1.2f : 0);
            while (k < cut) {
                int e2 = k;
                while (e2 < cut && cls[e2] == cls[k]) e2++;
                x += apress_text(d, &v, x, (size * lead - (fa + fd)) / 2 + fa, exp + k, e2 - k, size, colors[cls[k] < 7 ? cls[k] : 0], role,
                                 flags[cls[k] < 7 ? cls[k] : 0]);
                k = e2;
                first = 0;
            }
            (void)first;
            box_add(L, &v, size * lead, (li == 1 || li == nlines - 1) && nlines >= 2 ? FB_NO_BREAK_BEFORE : 0);
            apress_iv_free(&v);
            start = cut;
            li++;
        } while (start < elen);
        free(exp);
        free(cls);
        p = e + 1;
    }
    if (!bare) spacer(L, pad, FB_NO_BREAK_BEFORE);
    frame_close(L, f);
    d->th = keep;
    if (!L->code_colors) L->pending = d->base * CP(0.75f, 0.65f);
}

/* a row's backgrounds and rules (rowh tall), drawn behind its text: CSS's (cn: the cells' elements, the rows' after
 * them: the row's ground, each cell's ground and borders), or the theme's */
APRESS_COLD static void table_bg(lctx *L, apress_ivec *bg, int r, int nr, float rowh, const float *w, int nc, css_node **cn) {
    apress_doc *d = L->d;
    const apress_theme *th = d->th;
    int c;
    if (cn) {
        float gx = L->x, tw = 0;
        for (c = 0; c < nc; c++) tw += w[c];
        if (cn[nc * nr + r]->st->bg & 255) apress_add_rect(bg, L->x, 0, tw, rowh, 0, cn[nc * nr + r]->st->bg);
        for (c = 0; c < nc; gx += w[c++]) {
            const css_style *cs = cn[r * nc + c]->st;
            int k;
            if (cs->bg & 255) apress_add_rect(bg, gx, 0, w[c], rowh, 0, cs->bg);
            for (k = 0; k < 4; k++)
                if (cs->bs[k] && cs->bw[k] > 0) side_line(bg, k, gx, 0, w[c], rowh, cs->bw[k], cs->bc[k], cs->bs[k]);
        }
    } else if (d->table_solid) { /* table_style: solid: the head in the brand colour, a grid, the rows in stripes */
        float gx = L->x;
        apress_add_rect(bg, L->x, 0, L->w, rowh, 0, r == 0 ? th->primary : r % 2 == 0 ? (th->primary & 0xFFFFFF00u) | 0x0Du : 0);
        for (c = 0; r > 0 && c <= nc; gx += c < nc ? w[c] : 0, c++) apress_add_line(bg, gx, 0, gx, rowh, 0.5f, th->line);
        if (r > 0) apress_add_line(bg, L->x, rowh - 0.25f, L->x + L->w, rowh - 0.25f, 0.5f, th->line);
    } else if (r == 0) {
        apress_item *ln;
        apress_add_rect(bg, L->x, 0, L->w, rowh, 0, th->card);
        ln = apress_iv_add(bg, IT_LINE);
        if (ln) {
            ln->x = L->x;
            ln->w = L->x + L->w;
            ln->y = ln->h = rowh - 0.6f;
            ln->a = 1.2f;
            ln->stroke = th->accent;
        }
    } else {
        if (r % 2 == 0) apress_add_rect(bg, L->x, 0, L->w, rowh, 0, (th->card & 0xFFFFFF00u) | (th->dark ? 0xB0u : 0x90u));
        apress_add_line(bg, L->x, rowh - 0.25f, L->x + L->w, rowh - 0.25f, r == nr - 1 ? 0.9f : 0.5f, r == nr - 1 ? th->ink2 : th->line);
    }
}

/* the table: column widths from the content, rows as boxes, the header repeated */
/* a table. tn, ts: its CSS element and style (thead > tr > th, tbody > tr > td styled: each cell's font, colour,
 * alignment, padding, borders, ground and vertical-align, the row's ground; the width from width, table-layout: fixed or
 * widths=), else the theme's look. Columns as wide as their text, a header again on each new page, rows taller than a
 * page cut between lines, too many columns set in parts */
APRESS_COLD static void table_block(lctx *L, const apress_block *b, css_node *tn, const css_style *ts) {
    apress_doc *d = L->d;
    const apress_theme *th = d->th;
    int nc = b->ncols, nr = b->nrows, r, c;
    float size = d->base * CP(0.92f, 0.88f), padx = CP(size * 0.55f, d->base * 0.62f), pady = CP(size * 0.42f, d->base * 0.48f), total = 0, *nat,
          *minw, *w, avail = L->w;
    uint32_t bold0 = L->bold;
    apress_box *header = NULL;
    apress_ivec *cv;
    lbound *lb;
    css_node **cn = NULL;
    if (nc <= 0 || nr <= 0) return;
    if (tn) { /* the elements, each row's tr after the cells */
        css_node *head = css_new(d, "thead", NULL, NULL, tn, NULL, 1, 2), *body = css_new(d, "tbody", NULL, NULL, tn, head, 2, 2), *row = NULL, *prev;
        if (!head || !body || !(cn = (css_node **)apress_alloc(&d->A, sizeof(css_node *) * (size_t)(nc * nr + nr)))) return;
        apress_css_style(d, head, 0);
        apress_css_style(d, body, 0);
        for (r = 0; r < nr; r++) {
            if (!(row = cn[nc * nr + r] = css_new(d, "tr", NULL, NULL, r ? body : head, r > 1 ? row : NULL, r ? r : 1, r ? nr - 1 : 1))) return;
            apress_css_style(d, row, 0);
            for (c = 0, prev = NULL; c < nc; c++) {
                if (!(prev = cn[r * nc + c] = css_new(d, r ? "td" : "th", NULL, NULL, row, prev, c + 1, nc))) return;
                apress_css_style(d, prev, 0);
            }
        }
        padx = 0; /* each cell's own */
        if (ts->w.set && !ts->w.a) avail = CSS_LEN(ts->w, L->w);
    }
    nat = (float *)calloc((size_t)nc * 3, sizeof(float));
    if (!nat) return;
    minw = nat + nc;
    w = minw + nc;
    for (r = 0; r < nr; r++)
        for (c = 0; c < nc; c++) {
            astate S;
            int k;
            float line = 0, longest = 0, chain = 0, px = 0, e[4];
            memset(&S, 0, sizeof S);
            S.d = d;
            S.size = size;
            S.color = th->ink;
            S.line = b->line;
            if (cn) { /* CSS: the cell's size, its padding and border besides its text */
                css_edges(cn[r * nc + c]->st, avail, e);
                S.size = cn[r * nc + c]->st->size, line = px = e[1] + e[3];
            }
            build_atoms(&S, b->cells[r * nc + c]);
            for (k = 0; k < S.n; k++) {
                float aw = S.a[k].w + S.a[k].lead + S.a[k].trail + (S.a[k].kind == A_TEXT ? S.a[k].gap : 0);
                if (S.a[k].kind == A_BREAK) {
                    line = px, chain = 0;
                    continue;
                }
                line += aw;
                if (S.a[k].kind != A_SPACE && aw > longest) longest = aw;
                if (line > nat[c]) nat[c] = line;
                /* a capsule is never cut: its whole width, and room for its padding, is the column's least */
                chain = (S.a[k].style & ST_PILL) ? chain + aw : 0;
                if (chain > 0 && chain + size * 1.1f > longest) longest = chain + size * 1.1f;
            }
            if (r == 0) nat[c] *= 1.04f; /* bold */
            longest += px;
            if (longest > minw[c]) minw[c] = AP_MIN(longest, avail * 0.45f);
            if (minw[c] > nat[c]) nat[c] = minw[c];
            free(S.a);
        }
    for (c = 0; c < nc; c++) {
        nat[c] += 2 * padx;
        minw[c] += 2 * padx;
        total += nat[c];
    }
    { /* far too wide even at its narrowest (65 columns): set in parts, each as many columns as fit, every cell kept */
        float tmin = 0;
        for (c = 0; c < nc; c++) tmin += minw[c];
        if (nc > 1 && tmin > avail * 1.6f) {
            int c0 = 0, parts = 0;
            while (c0 < nc) {
                apress_block sub = *b;
                float sum = minw[c0];
                int k = 1, q;
                while (c0 + k < nc && sum + minw[c0 + k] <= avail) sum += minw[c0 + k++];
                sub.ncols = k;
                sub.align = b->align + c0;
                sub.cells = (apress_inline **)apress_alloc(&d->A, sizeof(apress_inline *) * (size_t)k * (size_t)nr);
                if (!sub.cells) break;
                for (r = 0; r < nr; r++)
                    for (q = 0; q < k; q++) sub.cells[r * k + q] = b->cells[r * nc + c0 + q];
                table_block(L, &sub, tn, ts);
                c0 += k;
                parts++;
            }
            apress_warn(d, b->line, "table of %d columns too wide: set in %d parts", nc, parts);
            free(nat);
            return;
        }
    }
    if (cn && (ts->fixed || b->widths)) { /* table-layout: fixed: equal columns, or widths=18,22,30,30 */
        const char *p = b->widths;
        for (c = 0, total = 0; c < nc; total += w[c++]) {
            w[c] = 1;
            if (p && *p) w[c] = (float)strtod(p, NULL), p = strchr(p, ',') ? strchr(p, ',') + 1 : "";
            if (!(w[c] > 0)) w[c] = 1;
        }
        for (c = 0; c < nc; c++) w[c] = w[c] * avail / total;
    } else if (total <= avail) {
        for (c = 0; c < nc; c++) w[c] = cn && !ts->w.set ? nat[c] : nat[c] + (avail - total) * nat[c] / total; /* full width, by content */
    } else {
        float tmin = 0, rest;
        for (c = 0; c < nc; c++) tmin += minw[c];
        rest = avail - tmin;
        if (rest < 0) {
            for (c = 0; c < nc; c++) w[c] = avail * minw[c] / tmin;
        } else {
            float flex = 0;
            for (c = 0; c < nc; c++) flex += nat[c] - minw[c];
            for (c = 0; c < nc; c++) w[c] = minw[c] + (flex > 0 ? rest * (nat[c] - minw[c]) / flex : rest / (float)nc);
        }
    }
    if (!cn) space_before(L, d->base * CP(0.8f, 0.70f));
    cv = (apress_ivec *)calloc((size_t)nc, sizeof(apress_ivec) + sizeof(lbound));
    if (!cv) {
        free(nat);
        return;
    }
    lb = (lbound *)(cv + nc);
    L->line = b->line; /* the cells' messages on the table's line, as their measure's: each said once */
    for (r = 0; r < nr; r++) {
        apress_ivec v;
        float x = L->x, rowh = 0, maxh;
        apress_box *rb;
        int flags = r == 0 ? FB_KEEP_NEXT : (r == 1 ? FB_NO_BREAK_BEFORE : 0);
        L->bold = r ? strong_ink(L) : bold0; /* the head keeps its colour; the body's bold the deeper ink */
        for (c = 0; c < nc; c++) { /* each cell apart, the bottoms of its lines kept: a row taller than a page is cut between lines */
            float y;
            cv[c].n = 0;
            lb[c].n = 0;
            L->ends = &lb[c];
            if (cn) { /* the cell's font, colour, alignment (its one span's, [100.5]{.num}), leading, padding and border */
                const css_style *cs = cn[r * nc + c]->st;
                const apress_inline *in = b->cells[r * nc + c], *q = in;
                float e[4];
                int al = b->align[c] && !(cs->decl & CSSD_ALIGN) ? (b->align[c] == 1 ? AL_CENTER : AL_RIGHT) : cs->align; /* |--:| as a hint */
                while (q && in && in->span && q->span == in->span) q = q->next;
                if (in && in->span && !q) {
                    const cssinl *ci = css_inline_of(d, cn[r * nc + c], in);
                    if (ci && (ci->s->decl & CSSD_ALIGN)) al = ci->s->align;
                }
                css_edges(cs, avail, e);
                L->inode = cn[r * nc + c], L->into_role = css_role(cs);
                y = nat[c] = e[0] + e[2] + lay_into(L, in, cs->size, cs->color, al, css_lead(cs), x + e[3], w[c] - e[3] - e[1], e[0], &cv[c], NULL);
                L->into_role = ROLE_BODY;
                if (y > rowh) rowh = y;
            } else {
                y = pady + lay_into(L, r == 0 ? bolden(d, b->cells[r * nc + c]) : b->cells[r * nc + c], size, r == 0 && d->table_solid ? 0xFFFFFFFFu : th->ink,
                                    b->align[c] == 1 ? AL_CENTER : b->align[c] == 2 ? AL_RIGHT : AL_LEFT, 1.5f, x + padx, w[c] - 2 * padx, pady, &cv[c], NULL);
                if (y + pady > rowh) rowh = y + pady;
            }
            L->ends = NULL;
            x += w[c];
        }
        maxh = d->ch - (r > 0 && header ? header->h : 0) - 2.0f;
        if (rowh <= maxh || maxh <= size * 3.0f) {
            memset(&v, 0, sizeof v);
            for (c = 0; cn && c < nc; c++) { /* vertical-align: middle, bottom: the cell's text lower */
                int va = cn[r * nc + c]->st->valign;
                if (va >= 2 && nat[c] < rowh) apress_iv_shift(&cv[c], 0, 0, va == 2 ? (rowh - nat[c]) / 2 : rowh - nat[c]);
            }
            table_bg(L, &v, r, nr, rowh, w, nc, cn); /* backgrounds and rules behind the text: first */
            for (c = 0; c < nc; c++) iv_append(&v, &cv[c], 0, 0, 0, 0);
            rb = box_add(L, &v, rowh, flags);
            if (r == 0) header = rb;
            else if (rb) rb->repeat = header;
            apress_iv_free(&v);
        } else { /* slices of at most maxh: each cell goes on from its own last whole line; the header again on each page */
            float *off = (float *)calloc((size_t)nc * 2, sizeof(float)), *cut;
            if (!off) break;
            cut = off + nc;
            for (c = 0; c < nc; c++) off[c] = pady;
            for (;;) {
                float hs = 0;
                int any = 0;
                for (c = 0; c < nc; c++) {
                    float lim = off[c] + maxh - 2 * pady, e = off[c];
                    int q;
                    cut[c] = off[c];
                    if (!lb[c].n || off[c] >= lb[c].y[lb[c].n - 1] - 0.01f) continue;
                    any = 1;
                    for (q = 0; q < lb[c].n; q++)
                        if (lb[c].y[q] <= lim + 0.01f && lb[c].y[q] > e) e = lb[c].y[q];
                    if (e <= off[c] + 0.01f) {
                        e = lim;
                        apress_warn(d, b->line, "a table cell's line taller than a page: cut");
                    }
                    cut[c] = e;
                    hs = AP_MAX(hs, e - off[c]);
                }
                if (!any) break;
                memset(&v, 0, sizeof v);
                table_bg(L, &v, r, nr, hs + 2 * pady, w, nc, cn);
                for (c = 0; c < nc; c++) iv_append(&v, &cv[c], off[c], cut[c], pady - off[c], 1);
                rb = box_add(L, &v, hs + 2 * pady, flags);
                if (r == 0 && !header) header = rb;
                else if (rb && r > 0) rb->repeat = header;
                apress_iv_free(&v);
                flags = 0;
                memcpy(off, cut, sizeof(float) * (size_t)nc);
            }
            free(off);
        }
        L->bold = bold0;
    }
    for (c = 0; c < nc; c++) {
        apress_iv_free(&cv[c]);
        free(lb[c].y);
    }
    L->line = 0;
    free(cv);
    free(nat);
    if (!cn) L->pending = d->base * CP(0.8f, 0.70f);
}

/* a frame's background and bar from top to bot, its x counted from x0; starts: its top is on this page.
 * A card's bar (left) or top bar: the card drawn in the bar's colour, then inside it in its own, so that
 * the bar follows the round corners. */
static void css_frame_draw(apress_doc *d, apress_ivec *v, const apress_frame *fr, float x, float top, float bot, int starts, int ends);

APRESS_COLD static void frame_draw(apress_doc *d, apress_ivec *v, const apress_frame *fr, float x0, float top, float bot, int starts, int ends) {
    apress_item *r;
    if (fr->kind == FR_CSS) {
        if (fr->cs) css_frame_draw(d, v, fr, x0 + fr->x, top, bot, starts, ends);
        return;
    }
    float x = x0 + fr->x, side = fr->kind == FR_CARD && (fr->bar & 255) ? fr->bar_w : 0, lid = starts && (fr->top & 255) ? 3.5f : 0;
    if ((fr->fill & 255) || (fr->stroke & 255)) {
        r = apress_add_rect(v, x, top, fr->w, bot - top, fr->radius, side > 0 ? fr->bar : lid > 0 ? fr->top : fr->fill);
        if (r) {
            float h = fr->stroke_w / 2, l = side > 0 ? side : h, t = lid > 0 ? lid : h;
            r->stroke = fr->stroke;
            r->b = fr->stroke_w;
            if (side > 0 || lid > 0) r = apress_add_rect(v, x + l, top + t, fr->w - l - h, bot - top - t - h, fr->radius, fr->fill);
            if (r) {
                r->fill2 = fr->fill2;
                r->grad = fr->grad;
            }
        }
    }
    if (fr->bar_w > 0 && side <= 0) apress_add_rect(v, x, top, fr->bar_w, bot - top, fr->kind == FR_QUOTE ? 1 : fr->bar_w / 2, fr->bar);
}

/* a frame's colours from a container's bg= / bar= / border= / top= (one colour, or two: a gradient) */
APRESS_COLD static void frame_colors(apress_doc *d, apress_frame *fr, const char *bg, int nbg, int dir, const char *bar, int nbar) {
    if (bg && apress_colors(bg, nbg, &fr->fill, &fr->fill2) == 2) fr->grad = (uint8_t)dir;
    if (bar && !apress_color(bar, nbar, &fr->bar)) fr->bar_w = fr->kind == FR_CARD ? 3.8f : 3.0f;
    (void)d;
}

/* a container's key=value words before its title ("value" quoted when it has spaces) */
enum { DA_BG, DA_KICKER, DA_KICKERC, DA_GOAL, DA_HEAD, DA_BADGE, DA_BAR, DA_TOP, DA_BORDER, DA_ALIGN, DA_DARK, DA_ICON, DA_HEADER, DA_TOCTAG, DA_TOCTITLE,
       DA_N };
typedef struct dargs {
    const char *v[DA_N], *rest; /* rest: the title after them */
    int n[DA_N], nrest;
} dargs;

APRESS_COLD static void div_args(const char *s, int len, dargs *a) {
    const char *e = s ? s + len : NULL, *k, *eq, *v, *ve; /* no arithmetic on NULL */
    int key;
    memset(a, 0, sizeof *a);
    for (; s; s = ve < e ? ve + (*ve == '"') : e) {
        while (s < e && *s == ' ') s++;
        for (k = eq = s; eq < e && *eq != '=' && *eq != ' '; eq++) {}
        if (eq >= e || *eq != '=' ||
            (key = apress_word_index(" bg kicker kicker_color goal_bar head badge bar top border align dark icon header toc_tag toc_title ", k, (int)(eq - k),
                                     1)) < 0)
            break;
        v = eq + 1 + (eq + 1 < e && eq[1] == '"');
        for (ve = v; ve < e && *ve != (v > eq + 1 ? '"' : ' '); ve++) {}
        a->v[key] = v;
        a->n[key] = (int)(ve - v);
    }
    a->rest = s;
    a->nrest = s ? (int)(e - s) : 0;
}

/* a capsule: a round box, its text bold in the middle */
APRESS_COLD static void pill(apress_doc *d, apress_ivec *v, float x, float y, float w, float h, const char *s, int n, float size, uint32_t ink,
                             uint32_t fill, uint32_t stroke) {
    float fa, fd;
    apress_item *r = apress_add_rect(v, x, y, w, h, h / 2, fill);
    if (r && (stroke & 255)) {
        r->stroke = stroke;
        r->b = 0.8f;
    }
    apress_font_extent(d, ROLE_BODY, size, &fa, &fd);
    apress_text(d, v, x + (w - apress_measure(d, s, n, size, ROLE_BODY)) / 2, y + (h - (fa + fd)) / 2 + fa, s, n, size, ink, ROLE_BODY, IF_BOLD);
}

/* the width of inline content on one line */
APRESS_COLD static float inl_width(apress_doc *d, const apress_inline *in, float size) {
    astate S;
    float w = 0;
    int k;
    memset(&S, 0, sizeof S);
    S.d = d;
    S.size = size;
    build_atoms(&S, in);
    for (k = 0; k < S.n; k++) w += S.a[k].w + S.a[k].lead + S.a[k].trail + S.a[k].gap;
    free(S.a);
    return w;
}

/* R6: a positioned element where it is drawn: its record, the origin of its containing block (its frame's border box left
 * and top on the page, or the page's content box) and that frame (overflow: hidden clips it; NULL: the page) */
typedef struct absplace {
    apress_abs *a;
    float ox, oy, top, bot;
    const apress_frame *fr;
} absplace;

typedef struct oclip { /* R7: an overflow: hidden frame's clip where it is drawn (key: its frame, its column) */
    int key;
    apress_item it;
} oclip;

/* its items moved into place (once: they are its own) and copied into v, within its containing block's padding box when
 * that clips (its inner corners) */
APRESS_COLD static void abs_emit(apress_doc *d, apress_ivec *v, const absplace *p) {
    apress_ivec iv;
    int k, clip = p->fr && p->fr->cs && p->fr->cs->overflow;
    if (clip) {
        const css_style *s = p->fr->cs;
        float bw[4];
        apress_item *c = apress_iv_add(v, IT_CLIP);
        apress_deco *g = (apress_deco *)apress_alloc(&d->A, sizeof *g);
        for (k = 0; k < 4; k++) bw[k] = s->bs[k] ? s->bw[k] : 0;
        if (c) c->x = p->ox + bw[3], c->y = p->top + bw[0], c->w = p->fr->w - bw[1] - bw[3], c->h = p->bot - p->top - bw[0] - bw[2], c->u.deco = g;
        if (g) css_radii(s, p->fr->w, p->bot - p->top, g->r);
        for (k = 0; g && k < 4; k++) g->r[k] = AP_MAX(0, g->r[k] - AP_MAX(bw[k], bw[(k + 3) % 4]));
    }
    memset(&iv, 0, sizeof iv);
    iv.p = p->a->items, iv.n = p->a->n;
    apress_iv_move(&iv, 0, iv.n, p->ox + p->a->x, p->oy + p->a->y);
    for (k = 0; k < iv.n; k++) {
        apress_item *it = apress_iv_add(v, iv.p[k].kind);
        if (it) *it = iv.p[k];
    }
    if (clip) apress_iv_add(v, IT_UNCLIP);
}

/* those of z-index >= 0, collected while the page (or the list) was drawn, drawn over it: by z-index, then in the book's order */
APRESS_COLD static void abs_over(apress_doc *d, apress_ivec *v, absplace *P, int n) {
    int i, j;
    for (i = 1; i < n; i++) {
        absplace x = P[i];
        for (j = i - 1; j >= 0 && (P[j].a->z > x.a->z || (P[j].a->z == x.a->z && P[j].a->seq > x.a->seq)); j--) P[j + 1] = P[j];
        P[j + 1] = x;
    }
    for (i = 0; i < n; i++) abs_emit(d, v, &P[i]);
}

APRESS_COLD static void abs_push(absplace **P, int *n, int *cap, const absplace *p) {
    if (*n == *cap) {
        absplace *q = (absplace *)realloc(*P, sizeof(absplace) * (size_t)(*cap * 2 + 8));
        if (!q) return;
        *P = q, *cap = *cap * 2 + 8;
    }
    (*P)[(*n)++] = *p;
}

/* R7: overflow: hidden (or clip): the clip of what a frame holds, its padding box as drawn from top to bot at x (its inner
 * corners, none where the page cuts it) into *it; 0 when it clips nothing */
APRESS_COLD static int frame_clip(apress_doc *d, const apress_frame *fr, float x, float top, float bot, int starts, int ends, apress_item *it) {
    const css_style *s = fr->cs;
    apress_deco *g;
    float bw[4], r[4], dy;
    int k;
    if (fr->kind != FR_CSS || !s || !s->overflow || !(g = (apress_deco *)apress_alloc(&d->A, sizeof *g))) return 0;
    dy = s->pos == 1 ? css_dy(s) : 0;
    css_radii(s, fr->w, bot - top, r);
    for (k = 0; k < 4; k++) bw[k] = s->bs[k] ? s->bw[k] : 0;
    if (!starts) r[0] = r[1] = 0, bw[0] = 0;
    if (!ends) r[2] = r[3] = 0, bw[2] = 0;
    memset(g, 0, sizeof *g);
    for (k = 0; k < 4; k++) g->r[k] = AP_MAX(0, r[k] - AP_MAX(bw[k], bw[(k + 3) % 4]));
    memset(it, 0, sizeof *it);
    it->kind = IT_CLIP, it->x = x + bw[3], it->y = top + dy + bw[0], it->w = fr->w - bw[1] - bw[3], it->h = bot - top - bw[0] - bw[2], it->u.deco = g;
    return it->w > 0 && it->h > 0;
}

/* R7: the place of frame f among a box's frames (outermost first): those before it hold it */
APRESS_COLD static int frame_rank(const apress_box *b, int f) {
    int z;
    for (z = 0; z < b->nframes && b->frames[z] != f; z++) {}
    return z;
}

/* R7: v taken from the clips open (stack, *ns: indexes into c) to those of frames[0 .. n) among the clips recorded (c, nc;
 * a frame's key: f * mul + add): those no longer wanted closed, the new opened (outermost first) */
APRESS_COLD static void clip_to(apress_ivec *v, int *stack, int *ns, const int *frames, int n, int mul, int add, const oclip *c, int nc) {
    int want[AP_MAX_NEST], nw = 0, z, q, k;
    for (z = 0; z < n && nw < AP_MAX_NEST; z++)
        for (q = 0; q < nc; q++)
            if (c[q].key == frames[z] * mul + add) {
                want[nw++] = q;
                break;
            }
    for (k = 0; k < *ns && k < nw && stack[k] == want[k]; k++) {}
    for (; *ns > k; (*ns)--) apress_iv_add(v, IT_UNCLIP);
    for (; k < nw; k++) {
        apress_item *it = apress_iv_add(v, IT_CLIP);
        if (it) *it = c[want[k]].it;
        stack[(*ns)++] = want[k];
    }
}

/* a frame at its opacity, then (where it starts) the positioned elements it contains: z-index < 0 just over its ground,
 * under everything after it; the others collected into P for later */
APRESS_COLD static void frame_paint(apress_doc *d, apress_ivec *v, apress_frame *fr, float x0, float top, float bot, int starts, int ends, absplace **P,
                                    int *np, int *cap) {
    int n0 = v->n;
    apress_abs *a;
    frame_draw(d, v, fr, x0, top, bot, starts, ends);
    if (fr->tr > 0) fade(v->p + n0, v->n - n0, 1 - fr->tr);
    if (fr->href) { /* R7: ::: a href=...: the whole of it a link, on each page it is on */
        apress_item *lk = apress_iv_add(v, IT_LINK);
        float dy = fr->cs && fr->cs->pos == 1 ? css_dy(fr->cs) : 0;
        if (lk) lk->x = x0 + fr->x, lk->y = top + dy, lk->w = fr->w, lk->h = bot - top, lk->u.href = fr->href;
    }
    for (a = starts ? fr->abs : NULL; a; a = a->next) {
        absplace pl;
        pl.a = a, pl.ox = x0 + fr->x, pl.oy = top + (fr->cs && fr->cs->pos == 1 ? css_dy(fr->cs) : 0), pl.top = top, pl.bot = bot, pl.fr = fr;
        if (a->z < 0) abs_emit(d, v, &pl);
        else abs_push(P, np, cap, &pl);
    }
}

/* boxes laid out apart, merged into one list of items; the frames made inside drawn once and for all. stretch > 0: a
 * frame round the whole list reaches down to it (the cards of a row of columns, as tall as the tallest) */
APRESS_COLD static void flatten_into(lctx *L, apress_box **bx, int n, int frame_lo, int frame_hi, apress_ivec *out, float *height, int *fns,
                                      int *nfns, float stretch) {
    apress_doc *d = L->d;
    float y = 0, *pos;
    int i, f, np = 0, pcap = 0;
    absplace *P = NULL;
    oclip *oc = (oclip *)malloc(sizeof(oclip) * (size_t)(frame_hi - frame_lo + 1));
    int stack[AP_MAX_NEST], ns = 0, noc = 0;
    pos = (float *)malloc(sizeof(float) * (size_t)(n + 1));
    if (!pos || !oc) {
        free(pos);
        free(oc);
        return;
    }
    for (i = 0; i < n; i++) {
        y += i ? bx[i]->space : 0;
        pos[i] = y;
        y += bx[i]->h;
    }
    /* the frames made inside, drawn here once and for all */
    for (f = frame_lo; f < frame_hi; f++) {
        apress_frame *fr = &d->frames[f];
        float top, bot;
        if (fr->kind < 0 || fr->first < 0 || fr->last < fr->first || fr->last >= n) continue;
        top = pos[fr->first];
        bot = pos[fr->last] + bx[fr->last]->h;
        if (fr->first == 0 && fr->last == n - 1 && stretch > bot && (fr->kind == FR_CARD || fr->kind == FR_CALLOUT || fr->kind == FR_CSS)) bot = stretch;
        clip_to(out, stack, &ns, bx[fr->first]->frames, frame_rank(bx[fr->first], f), 1, 0, oc, noc); /* R7: within those holding it */
        frame_paint(d, out, fr, 0, top, bot, 1, 1, &P, &np, &pcap);
        if (frame_clip(d, fr, fr->x, top, bot, 1, 1, &oc[noc].it)) oc[noc++].key = f;
        fr->kind = -1;
    }
    for (i = 0; i < n; i++) /* R7: their anchors kept: boxes of nothing before the merged box, at their place in it */
        if (bx[i]->anchor) {
            apress_box *ab = box_add(L, NULL, 0, FB_KEEP_NEXT | FB_SPACER);
            if (ab) ab->anchor = bx[i]->anchor, ab->anchor_y = pos[i] + bx[i]->anchor_y;
        }
    for (i = 0; i < n; i++) { /* R6: the elements anchored to the page in these boxes: to the box they go into */
        apress_abs *a = bx[i]->abs, *nx;
        for (; a; a = nx) {
            nx = a->next;
            if (!a->page) a->y += pos[i];
            a->next = L->pabs, L->pabs = a;
        }
        bx[i]->abs = NULL;
    }
    for (i = 0; i < n; i++) {
        int k, base;
        clip_to(out, stack, &ns, bx[i]->frames, bx[i]->nframes, 1, 0, oc, noc); /* R7: within the clips of its frames */
        base = out->n;
        for (k = 0; k < bx[i]->nfns; k++) { /* the footnotes called inside: the merged box calls them */
            int z;
            for (z = 0; z < *nfns && fns[z] != bx[i]->fns[k]; z++) {}
            if (z == *nfns && z < 64) fns[(*nfns)++] = bx[i]->fns[k];
        }
        for (k = 0; k < bx[i]->nitems; k++) {
            apress_item *it = apress_iv_add(out, bx[i]->items[k].kind);
            if (it) *it = bx[i]->items[k];
        }
        apress_iv_shift(out, base, 0, pos[i]);
    }
    clip_to(out, stack, &ns, NULL, 0, 1, 0, oc, noc);
    free(oc);
    abs_over(d, out, P, np); /* R6: positioned elements over the rest */
    free(P);
    *height = y;
    free(pos);
}

static void css_element(lctx *L, const apress_block *b, css_node *n);

/* a row of items laid out apart, merged into one box: each moved down by its offset (dy, if any), the frames round a whole item as
 * tall as the row when stretch */
APRESS_COLD static void row_box(lctx *L, apress_box ***lists, int *counts, int *flo, int *fhi, const float *dy, int n, float rowh, int stretch) {
    apress_doc *d = L->d;
    apress_ivec v;
    int k, fns[64], nfns = 0;
    memset(&v, 0, sizeof v);
    for (k = 0; k < n; k++) {
        float h;
        int at = v.n;
        apress_abs *a0 = L->pabs, *a;
        flatten_into(L, lists[k], counts[k], flo[k], fhi[k], &v, &h, fns, &nfns, stretch ? rowh - (dy ? dy[k] : 0) : 0);
        if (dy && dy[k] != 0) apress_iv_shift(&v, at, 0, dy[k]);
        for (a = L->pabs; dy && a && a != a0; a = a->next) /* R6: those it brought down with it */
            if (!a->page) a->y += dy[k];
        free(lists[k]);
    }
    box_fns(d, box_add(L, &v, rowh, 0), fns, nfns);
    apress_iv_free(&v);
}

/* boxes laid out apart left out (their frames with them); then the element laid out in place, if any */
APRESS_COLD static void css_drop(lctx *L, apress_box **list, int flo, int fhi, const apress_block *b, css_node *n) {
    int k;
    for (k = flo; k < fhi; k++) L->d->frames[k].kind = -1;
    free(list);
    if (b) css_element(L, b, n);
}

/* lays blocks out at (x, w) into a list of boxes of their own (node: b alone, as that CSS element); returns the list */
APRESS_COLD static apress_box **lay_apart(lctx *L, const apress_block *b, css_node *node, float x, float w, int single, int *n, int *flo, int *fhi) {
    lctx C = *L;
    C.x = x;
    C.w = w;
    C.out = (apress_box **)malloc(sizeof(apress_box *) * 16);
    C.cout = 16;
    C.nout = 0;
    C.nframes = 0;
    C.pending = C.neg = 0;
    C.page_before = 0;
    C.in_columns = 1;
    C.tr = 0, C.nfl = 0, C.pabs = NULL; /* R6: as lay_into */
    *flo = L->d->nframes;
    if (!C.out) {
        *n = 0;
        return NULL;
    }
    if (node)
        css_element(&C, b, node);
    else if (single) {
        apress_block one = *b;
        one.next = NULL;
        lay_blocks(&C, &one);
    } else
        lay_blocks(&C, b);
    { /* R6: its floats enclosed (a block formatting context of its own), its waiting positioned elements on a box */
        float rem;
        float_room(&C, 3, 0, &rem);
        if (rem > 0) spacer(&C, rem, FB_NO_BREAK_BEFORE);
        if (C.pabs) box_add(&C, NULL, 0, FB_SPACER);
    }
    *fhi = L->d->nframes;
    L->heading_seq = C.heading_seq;
    *n = C.nout;
    return C.out;
}

APRESS_COLD static void callout(lctx *L, const apress_block *b) {
    apress_doc *d = L->d;
    const apress_theme *th = d->th;
    uint32_t col = b->sub == DV_NOTE ? th->note : b->sub == DV_TIP ? th->tip : b->sub == DV_IMPORTANT ? th->important
                   : b->sub == DV_WARNING ? th->warning : th->caution;
    float pad = d->base * CP(0.85f, 0.95f), py = CP(pad * 0.8f, d->base * 0.62f), x0 = L->x, w0 = L->w, size0 = L->size, lead0 = L->lead;
    int f, tl, icon;
    dargs A;
    const char *title;
    div_args(b->text, b->len, &A);
    icon = !A.v[DA_ICON] || apress_word_index(" none false no off ", A.v[DA_ICON], A.n[DA_ICON], 1) < 0; /* icon=none: the title alone */
    title = A.nrest ? A.rest : apress_label(d, b->sub == DV_NOTE ? LB_NOTE : b->sub == DV_TIP ? LB_TIP : b->sub == DV_IMPORTANT ? LB_IMPORTANT
                                               : b->sub == DV_WARNING ? LB_WARNING : LB_CAUTION);
    tl = A.nrest ? A.nrest : (int)strlen(title);
    space_before(L, d->base * CP(0.9f, 0.65f));
    f = frame_open(L, FR_CALLOUT, L->x, L->w, (col & 0xFFFFFF00u) | (th->dark ? 0x22u : 0x14u), 0, col, 6, CP(pad, py), 1);
    if (f >= 0) {
        frame_colors(d, &d->frames[f], A.v[DA_BG], A.n[DA_BG], GR_V, A.v[DA_BAR], A.n[DA_BAR]);
        col = d->frames[f].bar; /* the icon and the title in the bar's colour */
    }
    spacer(L, py, FB_KEEP_NEXT);
    L->x += pad + 4;
    L->w -= 2 * pad + 4;
    {
        apress_ivec v;
        float fa, fd, s = d->base * CP(1.02f, 0.99f), ind = icon ? s * 1.45f : 0;
        float h = s * 1.5f;
        memset(&v, 0, sizeof v);
        apress_font_extent(d, ROLE_BODY, s, &fa, &fd);
        if (icon) icon_path(L, &v, b->sub, L->x, (s * 1.5f - s) / 2 + 0.5f, s, col);
        if (apress_measure(d, title, tl, s, ROLE_BODY) <= L->w - ind)
            apress_text(d, &v, L->x + ind, (s * 1.5f - (fa + fd)) / 2 + fa, title, tl, s, col, ROLE_BODY, IF_BOLD);
        else /* too long for a line: wrapped beside the icon */
            h = lay_into(L, plain_inline(d, title, tl, ST_BOLD), s, col, AL_LEFT, 1.5f, L->x + ind, L->w - ind, 0, &v, NULL);
        box_add(L, &v, AP_MAX(h, s * 1.5f), FB_KEEP_NEXT);
        apress_iv_free(&v);
    }
    L->pending = d->base * 0.25f;
    if (d->compact) L->size = d->base * 0.93f, L->lead = 1.60f;
    lay_blocks(L, b->child);
    L->size = size0;
    L->lead = lead0;
    L->x = x0;
    L->w = w0;
    frame_end(L, f, py, d->base * CP(0.9f, 0.65f));
}

/* ::: card [head=#a[,#b]] [badge=..] [bar=#c] [top=#c] [bg=#a[,#b]] [border=#c] [align=center] [dark=true] title */
APRESS_COLD static void card(lctx *L, const apress_block *b) {
    apress_doc *d = L->d;
    const apress_theme *keep = d->th, *th;
    float pad = d->base * CP(1.0f, 0.88f), py = CP(pad * 0.9f, d->base * 0.62f), x0 = L->x, w0 = L->w, bs = d->base * 0.74f, bh = bs * CP(1.9f, 1.7f),
          bw = 0, size0 = L->size, lead0 = L->lead;
    uint32_t c0 = L->color, head = 0, head2 = 0;
    int f, nh = 0, align0 = L->align, dark0 = L->in_dark_card, headed0 = L->dark_card_headed;
    dargs A;
    apress_ivec badge;
    memset(&badge, 0, sizeof badge);
    div_args(b->text, b->len, &A);
    if (A.v[DA_DARK] && apress_word_index(" true yes on 1 ", A.v[DA_DARK], A.n[DA_DARK], 1) >= 0) d->th = &d->dark_store;
    th = d->th;
    if (A.v[DA_HEAD]) nh = apress_colors(A.v[DA_HEAD], A.n[DA_HEAD], &head, &head2);
    else if (th != keep && A.nrest) nh = 1, head = 0x1A222CFFu; /* a dark card's title on its own bar */
    if (A.v[DA_BADGE]) bw = apress_measure(d, A.v[DA_BADGE], A.n[DA_BADGE], bs, ROLE_BODY) + bs * 1.6f;
    space_before(L, d->base * CP(0.9f, 0.65f));
    f = frame_open(L, FR_CARD, L->x, L->w, th->card, th->line, 0, 8, CP(pad, py), 1);
    if (f >= 0) {
        apress_frame *fr = &d->frames[f];
        frame_colors(d, fr, A.v[DA_BG], A.n[DA_BG], GR_V, A.v[DA_BAR], A.n[DA_BAR]);
        if (A.v[DA_BORDER] && !apress_color(A.v[DA_BORDER], A.n[DA_BORDER], &fr->stroke)) fr->stroke_w = 0.6f;
        if (A.v[DA_TOP] && !nh) apress_color(A.v[DA_TOP], A.n[DA_TOP], &fr->top);
    }
    if (!nh) spacer(L, py, FB_KEEP_NEXT);
    L->x += pad;
    L->w -= 2 * pad;
    if (nh) { /* head=: a bar across the top in its colour (or gradient), the title white on it, the badge at its right */
        apress_ivec v;
        float hp = d->base * CP(0.55f, 0.45f), hh;
        int k, auto_head = th != keep && !A.v[DA_HEAD];
        memset(&v, 0, sizeof v);
        for (k = 0; k < 2; k++) { /* round, then its lower corners squared */
            apress_item *r = apress_add_rect(&v, x0, 0, w0, 0, k ? 0 : 8, head);
            if (r && nh == 2) {
                r->fill2 = head2;
                r->grad = GR_H;
            }
        }
        hh = lay_into(L, plain_inline(d, A.rest, A.nrest, ST_BOLD), d->base * CP(1.05f, 0.94f), 0xFFFFFFFFu, AL_LEFT, 1.4f, L->x, L->w - bw, hp,
                      &v, NULL) +
             2 * hp;
        if (hh < bh + hp) hh = bh + hp;
        if (v.n >= 2) {
            v.p[0].h = hh;
            v.p[1].y = hh / 2;
            v.p[1].h = hh / 2;
        }
        /* the badge: white glass on a coloured bar; teal on a dark card's own #1A222C bar */
        if (bw > 0)
            pill(d, &v, x0 + w0 - pad - bw, (hh - bh) / 2, bw, bh, A.v[DA_BADGE], A.n[DA_BADGE], bs, auto_head ? 0x5EEAD4FFu : 0xFFFFFFFFu,
                 auto_head ? 0x5EEAD41Fu : 0xFFFFFF33u, auto_head ? 0x5EEAD466u : 0);
        box_add(L, &v, hh, FB_KEEP_NEXT);
        apress_iv_free(&v);
        L->pending = CP(pad * 0.75f, d->base * 0.5f);
    } else if (A.nrest || bw > 0) {
        apress_inline t;
        memset(&t, 0, sizeof t);
        t.kind = IL_TEXT;
        t.style = ST_BOLD;
        t.s = A.rest;
        t.len = A.nrest;
        if (bw > 0) { /* the badge at the card's top right, on the title's first line */
            pill(d, &badge, x0 + w0 - pad - bw, -d->base * 0.4f - bh / 2, bw, bh, A.v[DA_BADGE], A.n[DA_BADGE], bs, th->accent,
                 (th->accent & 0xFFFFFF00u) | 0x26u, (th->accent & 0xFFFFFF00u) | 0x66u);
            L->w -= bw + d->base * 0.5f;
        }
        lay_inlines(L, &t, d->base * CP(1.12f, 1.0f), th->ink, ROLE_BODY, AL_LEFT, 1.45f, b->line, bw > 0 ? &badge : NULL, 0, FB_KEEP_NEXT, NULL,
                    0, NULL);
        L->w = w0 - 2 * pad;
        L->pending = d->base * 0.3f;
    }
    if (A.v[DA_ALIGN] && apress_word_index(" center centre ", A.v[DA_ALIGN], A.n[DA_ALIGN], 1) >= 0) L->align = AL_CENTER;
    if (th != keep) L->color = th->ink;
    if (d->compact) L->size = d->base * 0.91f, L->lead = 1.56f;
    L->in_dark_card = th != keep; /* its code: on the card itself, and under a title bar without a badge of its own */
    L->dark_card_headed = th != keep && nh > 0;
    lay_blocks(L, b->child);
    L->in_dark_card = dark0;
    L->dark_card_headed = headed0;
    L->size = size0;
    L->lead = lead0;
    L->x = x0;
    L->w = w0;
    L->align = align0;
    L->color = c0;
    d->th = keep;
    frame_end(L, f, py, d->base * CP(0.9f, 0.65f));
    apress_iv_free(&badge);
}

/* ::: banner bg=#a[,#b] kicker="..." kicker_color=#c goal_bar=#c header="...": a chapter's opening, dark and round; its # title a
 * real H1; header=: the chapter's running header (else the H1) */
APRESS_COLD static void banner(lctx *L, const apress_block *b) {
    apress_doc *d = L->d;
    float pad = d->base * CP(1.4f, 1.35f), py = CP(pad * 0.85f, d->base * 0.85f), x0 = L->x, w0 = L->w, size0 = L->size, lead0 = L->lead;
    uint32_t c0 = L->color, kc = 0x5EEAD4FFu, goal0 = L->goal_bar;
    int f, banner0 = L->banner;
    const char *header0 = L->banner_header;
    dargs A;
    div_args(b->text, b->len, &A);
    space_before(L, CP(d->base * 1.2f, 0)); /* compact: nothing above it, at the head of its page */
    f = frame_open(L, FR_CARD, L->x, L->w, 0x162436FFu, 0, 0, 10, CP(pad, py), 1);
    if (f >= 0) frame_colors(d, &d->frames[f], A.v[DA_BG], A.n[DA_BG], GR_D, NULL, 0);
    L->goal_bar = 0xF59E0BFFu;
    if (A.v[DA_GOAL]) apress_color(A.v[DA_GOAL], A.n[DA_GOAL], &L->goal_bar);
    if (A.v[DA_KICKERC]) apress_color(A.v[DA_KICKERC], A.n[DA_KICKERC], &kc);
    spacer(L, py, FB_KEEP_NEXT);
    L->x += pad;
    L->w -= 2 * pad;
    if (A.v[DA_KICKER]) {
        apress_ivec v;
        float ks = d->base * CP(0.8f, 0.83f);
        memset(&v, 0, sizeof v);
        apress_text(d, &v, L->x, CP(d->base * 0.95f, ks * 1.12f), A.v[DA_KICKER], A.n[DA_KICKER], ks, kc, ROLE_BODY, IF_BOLD);
        box_add(L, &v, CP(d->base * 1.3f, ks * 1.55f), FB_SPACER | FB_KEEP_NEXT); /* a spacer for the header: the chapter is the banner's H1 */
        apress_iv_free(&v);
    }
    L->color = 0xCBD5E1FFu;
    L->banner = 1;
    L->banner_header = A.v[DA_HEADER] && A.n[DA_HEADER] ? apress_strndup(&d->A, A.v[DA_HEADER], (size_t)A.n[DA_HEADER]) : NULL;
    if (d->compact) L->size = d->base * 0.95f, L->lead = 1.56f; /* its lead-in */
    lay_blocks(L, b->child);
    L->size = size0;
    L->lead = lead0;
    L->banner_header = header0;
    L->x = x0;
    L->w = w0;
    L->color = c0;
    L->banner = banner0;
    L->goal_bar = goal0;
    frame_end(L, f, py, d->base * CP(1.2f, 0.90f));
}

/* ::: goal: in a banner white at 9 % with the goal bar, its bold amber; elsewhere an accent box */
APRESS_COLD static void goal(lctx *L, const apress_block *b) {
    apress_doc *d = L->d;
    float pad = d->base * CP(0.8f, 0.85f), py = CP(pad * 0.7f, d->base * 0.45f), x0 = L->x, w0 = L->w, size0 = L->size, lead0 = L->lead;
    uint32_t bold0 = L->bold, a = d->th->accent;
    int f;
    space_before(L, d->base * CP(0.7f, 0.55f));
    f = frame_open(L, FR_CALLOUT, L->x, L->w, L->banner ? 0xFFFFFF17u : (a & 0xFFFFFF00u) | 0x14u, 0, L->banner ? L->goal_bar : a, 6, CP(pad, py), 1);
    spacer(L, py, FB_KEEP_NEXT);
    L->x += pad + 3;
    L->w -= 2 * pad + 3;
    if (L->banner) L->bold = 0xFCD34DFFu;
    if (d->compact) L->size = d->base * 0.87f, L->lead = 1.50f;
    lay_blocks(L, b->child);
    L->size = size0;
    L->lead = lead0;
    L->x = x0;
    L->w = w0;
    L->bold = bold0;
    frame_end(L, f, py, d->base * CP(0.7f, 0.55f));
}

APRESS_COLD static void quote(lctx *L, const apress_block *b) {
    apress_doc *d = L->d;
    float x0 = L->x, w0 = L->w;
    uint32_t c0 = L->color;
    int f;
    space_before(L, d->base * 0.7f);
    f = frame_open(L, FR_QUOTE, L->x, L->w, 0, 0, (d->th->accent & 0xFFFFFF00u) | 0x99u, 0, d->base * 0.3f, 0);
    L->x += d->base * 1.3f;
    L->w -= d->base * 1.3f;
    L->color = d->th->ink2;
    spacer(L, d->base * 0.15f, FB_KEEP_NEXT);
    lay_blocks(L, b->child);
    L->pending = 0;
    spacer(L, d->base * 0.15f, FB_NO_BREAK_BEFORE);
    frame_close(L, f);
    L->x = x0;
    L->w = w0;
    L->color = c0;
    L->pending = d->base * 0.7f;
}

APRESS_COLD static void list_block(lctx *L, const apress_block *b, int depth) {
    apress_doc *d = L->d;
    const apress_block *it;
    int num = b->ordered ? b->start : 0, any_task = 0;
    float ind = d->base * 1.7f, x0 = L->x, w0 = L->w;
    for (it = b->child; it; it = it->next)
        if (it->task >= 0) any_task = 1;
    if (b->ordered) {
        char t[24];
        int last = b->start;
        for (it = b->child; it; it = it->next) last++;
        snprintf(t, sizeof t, "%d.", last);
        ind = AP_MAX(ind, measure_z(d, t, d->base) + d->base * 0.7f);
    }
    if (any_task) ind = d->base * 1.9f;
    space_before(L, d->base * (depth ? 0.2f : CP(0.55f, 0.35f)));
    for (it = b->child; it; it = it->next) {
        apress_ivec marker;
        const apress_block *first = it->child;
        float fa, fd;
        memset(&marker, 0, sizeof marker);
        apress_font_extent(d, ROLE_BODY, d->base, &fa, &fd);
        if (it->task >= 0) {
            apress_pathb pb;
            float s = d->base * 0.86f;
            memset(&pb, 0, sizeof pb);
            apress_pb_rrect(&pb, x0 + d->base * 0.3f, -fa * 0.78f, s, s, 2);
            apress_pb_commit(d, &marker, &pb, it->task ? d->th->green : 0, it->task ? d->th->green : d->th->ink2, 0.9f, 0);
            if (it->task) {
                apress_pb_move(&pb, x0 + d->base * 0.3f + s * 0.22f, -fa * 0.78f + s * 0.52f);
                apress_pb_line(&pb, x0 + d->base * 0.3f + s * 0.43f, -fa * 0.78f + s * 0.74f);
                apress_pb_line(&pb, x0 + d->base * 0.3f + s * 0.8f, -fa * 0.78f + s * 0.26f);
                apress_pb_commit(d, &marker, &pb, 0, d->th->page, 1.4f, IF_ROUND);
            }
            apress_pb_free(&pb);
        } else if (b->ordered) {
            char t[24];
            int n = snprintf(t, sizeof t, "%d.", num);
            float tw = apress_measure(d, t, n, d->base, ROLE_BODY);
            apress_text(d, &marker, x0 + ind - tw - d->base * 0.45f, 0, t, n, d->base, d->th->accent, ROLE_BODY, 0);
        } else {
            apress_pathb pb;
            float r = d->base * (depth == 0 ? 0.17f : 0.15f), cx = x0 + ind * 0.45f, cy = -fa * 0.36f;
            memset(&pb, 0, sizeof pb);
            if (depth % 3 == 2) apress_pb_rrect(&pb, cx - r, cy - r, 2 * r, 2 * r, 0);
            else apress_pb_ellipse(&pb, cx, cy, r, r);
            apress_pb_commit(d, &marker, &pb, depth % 3 == 1 ? 0 : d->th->accent, depth % 3 == 1 ? d->th->accent : 0, 0.9f, 0);
            apress_pb_free(&pb);
        }
        L->x = x0 + ind;
        L->w = w0 - ind;
        if (first && first->kind == BK_PARA) { /* its text: strong_mark and the deeper bold of a paragraph too */
            uint32_t bold0 = L->bold;
            L->mark = d->strong_mark && !L->banner;
            L->bold = strong_ink(L);
            lay_inlines(L, first->in, L->size, L->color, ROLE_BODY, AL_JUSTIFY, L->lead, first->line, &marker, 0, 0, NULL, 0, NULL);
            L->mark = 0;
            L->bold = bold0;
            first = first->next;
        } else {
            /* an item that starts with another block: the marker alone on a line of its own height */
            apress_iv_shift(&marker, 0, 0, d->base * L->lead / 2 + fa / 2 - fd / 2);
            box_add(L, &marker, first ? 0.01f : d->base * L->lead, 0);
        }
        apress_iv_free(&marker);
        for (; first; first = first->next) {
            if (first->kind == BK_LIST) {
                L->pending = d->base * 0.15f;
                list_block(L, first, depth + 1);
            } else {
                L->pending = d->base * 0.3f;
                {
                    apress_block one = *first;
                    one.next = NULL;
                    lay_blocks(L, &one);
                }
            }
        }
        L->x = x0;
        L->w = w0;
        L->pending = d->base * 0.22f;
        num++;
    }
    L->pending = d->base * (depth ? 0.2f : CP(0.6f, 0.35f));
}

APRESS_COLD static void image_box(lctx *L, const apress_block *b, float maxw, apress_ivec *v, float *h) {
    apress_doc *d = L->d;
    int idx = apress_image_load(d, b->src, b->line);
    float w, hh;
    if (idx < 0) { /* a placeholder with the description */
        apress_item *r;
        w = AP_MIN(maxw, d->base * 18);
        hh = d->base * 5;
        r = apress_add_rect(v, L->x + (L->w - w) / 2, 0, w, hh, 6, d->th->card);
        if (r) {
            r->stroke = d->th->line;
            r->b = 0.6f;
        }
        if (b->alt) {
            float tw = measure_z(d, b->alt, d->base * 0.9f);
            text_z(d, v, L->x + (L->w - tw) / 2, hh / 2 + d->base * 0.3f, b->alt, d->base * 0.9f, d->th->ink2, IF_ITALIC);
        }
        *h = hh;
        return;
    }
    w = (float)d->images[idx].w * 0.5f; /* 144 dpi */
    hh = (float)d->images[idx].h * 0.5f;
    if (w > maxw) {
        hh *= maxw / w;
        w = maxw;
    }
    if (hh > d->ch * 0.7f) {
        w *= d->ch * 0.7f / hh;
        hh = d->ch * 0.7f;
    }
    {
        apress_item *it = apress_iv_add(v, IT_IMAGE);
        if (it) {
            it->x = L->x + (L->w - w) / 2;
            it->y = 0;
            it->w = w;
            it->h = hh;
            it->a = 6;
            it->u.img = idx;
        }
    }
    *h = hh;
}

/* a caption's own number: "图 1-1 ...", "图1 ...", "Figure 3.2 ...", "Fig. 3 ...": the length of the label (the word, its
 * number to the first space or wide character), else 0 */
APRESS_COLD static int fig_label(const char *t, int n) {
    int k = n >= 3 && !memcmp(t, "\xE5\x9B\xBE", 3) ? 3 : n >= 7 && !memcmp(t, "Figure ", 7) ? 7 : n >= 5 && !memcmp(t, "Fig. ", 5) ? 5 : 0;
    if (!k) return 0;
    while (k < n && t[k] == ' ') k++;
    if (k >= n || t[k] < '0' || t[k] > '9') return 0;
    while (k < n && t[k] != ' ' && !((unsigned char)t[k] & 0x80)) k++;
    return k < 40 ? k : 0;
}

APRESS_COLD static void caption(lctx *L, apress_ivec *v, float y, const char *text, int len, int number, float *h) {
    apress_doc *d = L->d;
    char lab[48];
    int fl = fig_label(text, len), n;
    float s, lw, tw, x, fa, fd;
    uint32_t ink = d->th->ink2, acc = d->th->accent;
    if (fl) { /* its own number: in the accent, no "图 N" before it */
        n = snprintf(lab, sizeof lab, "%.*s  ", fl, text);
        for (text += fl, len -= fl; len > 0 && *text == ' '; text++, len--) {}
    } else
        n = snprintf(lab, sizeof lab, d->lang && d->lang[0] == 'z' ? "%s %d  " : "%s %d.  ", apress_label(d, LB_FIGURE), number);
    s = d->base * CP(0.9f, 0.86f);
    if (L->node) { /* style sheets: figcaption's size and colour, its label's too when they give one */
        const css_node *fc = css_new(d, "figcaption", NULL, NULL, L->node, NULL, 1, 1);
        const css_style *cs = fc ? apress_css_style(d, (css_node *)fc, 0) : NULL;
        if (cs) s = cs->size, ink = cs->color, acc = cs->decl & CSSD_COLOR ? ink : acc;
    }
    lw = apress_measure(d, lab, n, s, ROLE_BODY), tw = apress_measure(d, text, len, s, ROLE_BODY);
    apress_font_extent(d, ROLE_BODY, s, &fa, &fd);
    if (lw + tw > L->w) { /* too long for a line: wrapped and centred, after its label */
        apress_inline *in = plain_inline(d, apress_strndup(&d->A, lab, (size_t)n), n, ST_BOLD);
        if (in) {
            in->color = acc;
            in->next = plain_inline(d, text, len, 0);
        }
        *h = lay_into(L, in, s, ink, AL_CENTER, 1.5f, L->x, L->w, y + s * 0.3f, v, NULL) + s * 0.4f;
        return;
    }
    x = L->x + (L->w - lw - tw) / 2;
    if (x < L->x) x = L->x;
    apress_text(d, v, x, y + s * 0.7f + fa, apress_strndup(&d->A, lab, (size_t)n), n, s, acc, ROLE_BODY, IF_BOLD);
    apress_text(d, v, x + lw, y + s * 0.7f + fa, text, len, s, ink, ROLE_BODY, 0);
    *h = s * 0.7f + fa + fd + s * 0.3f;
}

APRESS_COLD static void figure(lctx *L, const apress_block *b) {
    apress_doc *d = L->d;
    apress_ivec v;
    apress_box **bx;
    int n, flo, fhi, num = ++d->figures, fns[64], nfns = 0;
    float h = 0, ch = 0, pad = d->figure_frame ? d->base * CP(0.8f, 0.65f) : 0, x0 = L->x, w0 = L->w;
    char id[24];
    memset(&v, 0, sizeof v);
    space_before(L, d->base * CP(1.0f, 0.75f));
    if (pad > 0) apress_add_rect(&v, L->x, 0, L->w, 0, 8, d->th->card); /* figure_frame: a card around it (its height below) */
    L->x += pad;
    L->w -= 2 * pad;
    bx = lay_apart(L, b->child, NULL, L->x, L->w, 0, &n, &flo, &fhi);
    flatten_into(L, bx, n, flo, fhi, &v, &h, fns, &nfns, 0);
    free(bx);
    if (pad > 0) { /* the picture, a dashed rule, the caption */
        apress_item *ln;
        apress_iv_shift(&v, 1, 0, pad);
        h += pad * 1.5f;
        ln = apress_add_line(&v, L->x, h, L->x + L->w, h, 0.5f, d->th->line);
        if (ln) ln->b = ln->c = 2;
    }
    caption(L, &v, h, b->text ? b->text : "", b->text ? b->len : 0, num, &ch);
    L->x = x0;
    L->w = w0;
    if (pad > 0) {
        ch += pad * 0.3f;
        v.p[0].h = h + ch;
        v.p[0].stroke = d->th->line;
        v.p[0].b = 1;
    }
    {
        apress_box *box = box_add(L, &v, h + ch, 0);
        snprintf(id, sizeof id, "fig-%d", num);
        if (box) box->anchor = apress_strndup(&d->A, id, strlen(id));
        box_fns(d, box, fns, nfns);
    }
    apress_iv_free(&v);
    L->pending = d->base * CP(1.0f, 0.75f);
}

/* one row of columns: ncol (1 - 6) blocks from c on, side by side; stretch: their frames as tall as the tallest */
APRESS_COLD static void columns_row(lctx *L, const apress_block *first, int ncol, int line, int stretch) {
    apress_doc *d = L->d;
    const apress_block *c;
    int k, seq0 = L->heading_seq;
    float wsum = 0, gap = d->base * CP(1.4f, 0.95f), x, maxh = 0;
    apress_box **lists[6];
    int counts[6], flo[6], fhi[6];
    for (c = first, k = 0; c && k < ncol; c = c->next, k++) wsum += c->weight > 0 ? c->weight : 1; /* a ::: col's weight, 1 for the rest */
    ncol = k; /* the last row: those left */
    x = L->x;
    for (c = first, k = 0; c && k < ncol; c = c->next, k++) {
        float wk = (L->w - gap * (float)(ncol - 1)) * (c->weight > 0 ? c->weight : 1) / wsum;
        lists[k] = lay_apart(L, (c->kind == BK_DIV && c->sub == DV_COL) ? c->child : c, NULL, x, wk, !(c->kind == BK_DIV && c->sub == DV_COL),
                             &counts[k], &flo[k], &fhi[k]);
        x += wk + gap;
    }
    for (k = 0; k < ncol; k++) {
        int i;
        float y = 0;
        for (i = 0; i < counts[k]; i++) y += lists[k][i]->h + (i ? lists[k][i]->space : 0);
        if (y > maxh) maxh = y;
    }
    if (maxh > d->ch) {
        /* too tall for a page: the columns one after the other, at full width */
        apress_warn(d, line, "::: columns taller than a page: set one after the other");
        for (k = 0; k < ncol; k++) css_drop(L, lists[k], flo[k], fhi[k], NULL, NULL);
        L->heading_seq = seq0;
        for (c = first, k = 0; c && k < ncol; c = c->next, k++) {
            apress_block one = *c; /* this block alone: lay_blocks follows next */
            one.next = NULL;
            lay_blocks(L, (c->kind == BK_DIV && c->sub == DV_COL) ? c->child : &one);
        }
        return;
    }
    row_box(L, lists, counts, flo, fhi, NULL, ncol, maxh, stretch);
}

/* ::: columns: up to six side by side; more go on in rows of six (said), none lost. Framed children (cards,
 * callouts) are as tall as the row's tallest unless align=top */
APRESS_COLD static void columns(lctx *L, const apress_block *b) {
    apress_doc *d = L->d;
    const apress_block *c = b->child;
    int total = 0, per, k;
    dargs A;
    div_args(b->text, b->len, &A);
    for (; c; c = c->next) total++;
    if (total == 0) return;
    per = total > 6 ? 6 : total;
    if (total > 6) apress_warn(d, b->line, "::: columns has %d columns (at most 6 per row): wrapping onto next row", total);
    else if (total > 3) apress_warn(d, b->line, "::: columns with %d columns: more than 3 are narrow", total);
    space_before(L, d->base * CP(0.9f, 0.65f));
    for (c = b->child; c;) {
        columns_row(L, c, per, b->line, !A.v[DA_ALIGN] || apress_word_index(" top start ", A.v[DA_ALIGN], A.n[DA_ALIGN], 1) < 0);
        for (k = 0; c && k < per; k++) c = c->next;
        L->pending = d->base * CP(0.9f, 0.65f);
    }
}

APRESS_COLD static void math_block(lctx *L, const apress_block *b) {
    apress_doc *d = L->d;
    apress_mbox m;
    apress_ivec v;
    float size = d->base * 1.08f, x, tagw = 0, h, avail;
    char tag[64];
    int k, tl = 0, bad;
    memset(&v, 0, sizeof v);
    if (b->tag && b->tag[0]) tl = snprintf(tag, sizeof tag, "(%s)", b->tag);
    else if (!b->tag && d->src.meta.equation_numbers == 1) tl = snprintf(tag, sizeof tag, "(%d)", ++d->equations);
    if (tl > 0) tagw = apress_measure(d, tag, tl, d->base, ROLE_BODY) + d->base;
    avail = AP_MAX(L->w - 2 * tagw, L->w * 0.6f);
    bad = apress_math(d, b->text, b->len, size, 1, L->color, b->line, &m);
    if (m.w > avail) { /* the exact size that fits, down to half the type size; narrower still: the source wrapped */
        size = AP_MAX(size * avail / m.w, d->base * 0.5f);
        bad = apress_math(d, b->text, b->len, size, 1, L->color, b->line, &m);
        if (m.w > avail + 0.01f) {
            apress_warn(d, b->line, "math: expression wider than column: wrapped as text");
            space_before(L, d->base * CP(0.8f, 0.6f));
            lay_inlines(L, plain_inline(d, b->text, b->len, 0), L->size * 0.9f, L->color, ROLE_MONO, AL_CENTER, L->lead, b->line, NULL, 0, 0,
                        NULL, 0, NULL);
            L->pending = d->base * CP(0.8f, 0.6f);
            return;
        }
    }
    (void)bad;
    space_before(L, d->base * CP(0.8f, 0.6f));
    x = L->x + (L->w - m.w) / 2;
    for (k = 0; k < m.n; k++) {
        apress_item *it = apress_iv_add(&v, m.items[k].kind);
        if (it) *it = m.items[k];
    }
    apress_iv_shift(&v, 0, x, m.asc + d->base * 0.3f);
    if (tl > 0) apress_text(d, &v, L->x + L->w - tagw + d->base, m.asc + d->base * 0.3f, apress_strndup(&d->A, tag, (size_t)tl), tl, d->base,
                        d->th->ink2, ROLE_BODY, 0);
    h = m.asc + m.desc + d->base * 0.6f;
    box_add(L, &v, h, 0);
    apress_iv_free(&v);
    L->pending = d->base * CP(0.8f, 0.6f);
}

/* a contents line's page number until it is known: resolve() finds this very pointer */
static const char TOC_NUM[] = "0";

/* the first part of a chapter's title for its capsule: "第 1 章" of "第 1 章 · 期权", the words before " · ", "：",
 * ":", " - " or a dash, or a short title whole; *rest: where the rest starts. 0: no capsule */
APRESS_COLD static int toc_seg(const char *t, int *rest) {
    static const char SEP[] = "\xC2\xB7\0\xEF\xBC\x9A\0:\0 - \0\xE2\x80\x94";
    const char *s = SEP, *best = NULL, *p;
    int n = (int)strlen(t), cut = 0, k;
    for (k = 0; k < 5; k++, s += strlen(s) + 1)
        if ((p = strstr(t, s)) != NULL && p > t && (!best || p < best)) best = p, cut = (int)strlen(s);
    if (!best && !strncmp(t, "\xE7\xAC\xAC", 3) && (p = strstr(t, "\xE7\xAB\xA0")) != NULL && p - t < 24) best = p + 3; /* 第 N 章 */
    if (!best && n <= 12 && !strchr(t, ' ')) best = t + n;                                                  /* 前言, 附录 */
    if (!best) return 0;
    for (*rest = (int)(best - t) + cut; t[*rest] == ' '; (*rest)++) {}
    for (p = best; p > t && p[-1] == ' '; p--) {}
    return (int)(p - t);
}

/* toc_style: tag: a title's first word when it is a short CJK one before a space ("附录 清单", "后记 ..."): its length, else 0 */
APRESS_COLD static int tag_word(const char *t, int *rest) {
    int k = 0;
    while (t[k] && ((unsigned char)t[k] & 0x80) && k <= 12) k++;
    if (k < 3 || k > 12 || t[k] != ' ') return 0;
    for (*rest = k; t[*rest] == ' '; (*rest)++) {}
    return k;
}

/* the contents: one box per entry; page numbers are filled in after pagination. Every box of it marked FB_TOC: its pages'
 * running header is "Contents". toc_style: pill or tag: a rule under the title; a subtitle (::: toc's text or toc_subtitle:)
 * under it; tag, or density: compact: tighter lines, 35 - 42 entries on an A4 page */
APRESS_COLD static void toc_block(lctx *L, const char *sub, int nsub) {
    apress_doc *d = L->d;
    int i, pill_on = d->toc_pill || d->toc_tag, tight = d->compact || d->toc_tag;
    float size = d->base, fa, fd;
    if (L->in_columns) return;
    if (!nsub && d->src.meta.toc_subtitle) sub = d->src.meta.toc_subtitle, nsub = (int)strlen(sub);
    {
        apress_inline t;
        memset(&t, 0, sizeof t);
        t.kind = IL_TEXT;
        t.style = ST_BOLD;
        t.s = apress_label(d, LB_CONTENTS);
        t.len = (int)strlen(t.s);
        space_before(L, d->base);
        lay_inlines(L, &t, d->base * 1.85f, d->th->ink, ROLE_BODY, AL_LEFT, 1.4f, 0, NULL, 0, FB_KEEP_NEXT | FB_TOC, NULL, 0, NULL);
        if (pill_on) { /* a rule of 1.8 pt in the brand colour, the width of the text */
            apress_ivec v;
            memset(&v, 0, sizeof v);
            apress_add_rect(&v, L->x, 0, L->w, 1.8f, 0, d->th->primary);
            L->pending = d->base * 0.3f;
            box_add(L, &v, 1.8f, FB_KEEP_NEXT | FB_TOC);
            apress_iv_free(&v);
        }
        if (nsub > 0) {
            L->pending = d->base * 0.55f;
            lay_inlines(L, apress_parse_inline(d, sub, nsub), d->base * 0.88f, d->th->ink2, ROLE_BODY, AL_LEFT, 1.5f, 0, NULL, 0,
                        FB_KEEP_NEXT | FB_TOC, NULL, 0, NULL);
        }
        L->pending = d->base * (tight ? 0.7f : 0.9f);
    }
    apress_font_extent(d, ROLE_BODY, size, &fa, &fd);
    for (i = 0; i < d->ntoc; i++) {
        apress_toc_entry *e = &d->toc[i];
        apress_ivec v;
        float s = e->level == 1 ? size * 1.04f : size * (tight ? 0.86f : 0.96f), ind = (float)(e->level - 1) * size * 1.6f;
        float lh = tight ? (e->level == 1 ? size * 1.58f : s * 1.48f) : s * 1.9f;
        float numw = apress_measure(d, "000", 3, s, pill_on ? ROLE_MONO : ROLE_BODY), x = L->x + ind, tw, base = (lh - (fa + fd)) / 2 + fa, px = 0;
        const char *title = e->title;
        int len = (int)strlen(title), flags = e->level == 1 ? IF_BOLD : 0, rest = 0, sl;
        apress_box *b;
        memset(&v, 0, sizeof v);
        if (pill_on && e->level == 1 && ((sl = toc_seg(title, &rest)) > 0 || (d->toc_tag && (sl = tag_word(title, &rest)) > 0))) {
            /* toc_style: pill: "第 1 章" in an accent capsule; tag: in a label */
            float ps = s * 0.84f;
            int at = v.n;
            px = apress_measure(d, title, sl, ps, ROLE_BODY) + ps * 1.3f;
            pill(d, &v, x, base - s * 0.98f, px, s * 1.32f, title, sl, ps, d->th->accent, (d->th->accent & 0xFFFFFF00u) | (d->toc_tag ? 0x1Au : 0x26u),
                 d->toc_tag ? (d->th->accent & 0xFFFFFF00u) | 0x73u : 0);
            if (d->toc_tag && at < v.n) { /* tag: a label of 4 pt corners, a 0.6 pt border */
                v.p[at].a = 4;
                v.p[at].b = 0.6f;
            }
            px += s * 0.5f;
            x += px;
            title += rest;
            len -= rest;
        }
        tw = apress_measure(d, title, len, s, ROLE_BODY);
        if (tw > L->w - ind - px - numw - s * 2) { /* too long: cut with an ellipsis */
            size_t j = 0, keep = 0;
            uint32_t cp;
            float acc = 0, lim = L->w - ind - px - numw - s * 3;
            char *t;
            while (apress_utf8_next(title, (size_t)len, &j, &cp)) {
                acc += apress_advance(d, apress_font_for(d, cp, ROLE_BODY), cp, s);
                if (acc > lim) break;
                keep = j;
            }
            t = (char *)apress_alloc(&d->A, keep + 4);
            if (t) {
                memcpy(t, title, keep);
                memcpy(t + keep, "\xE2\x80\xA6", 3);
                apress_text(d, &v, x, base, t, (int)keep + 3, s, e->level == 1 ? d->th->ink : d->th->ink2, ROLE_BODY, flags);
            }
            tw = acc;
        } else
            apress_text(d, &v, x, base, title, len, s, e->level == 1 ? d->th->ink : d->th->ink2, ROLE_BODY, flags);
        {
            apress_item *lead = apress_iv_add(&v, IT_LINE), *pn, *lk;
            if (lead) {
                lead->x = x + tw + s * 0.6f;
                lead->y = lead->h = base - s * 0.12f;
                lead->w = L->x + L->w - numw - s * 0.4f;
                lead->a = s * 0.11f;
                lead->b = 0.01f;
                lead->c = s * 0.42f;
                lead->flags = IF_ROUND;
                lead->stroke = d->th->muted;
            }
            pn = apress_iv_add(&v, IT_TEXT);
            if (pn) {
                pn->x = L->x + L->w - numw;
                pn->y = base;
                pn->a = s;
                pn->fill = e->level == 1 ? d->th->ink : d->th->ink2;
                pn->font = (uint8_t)(pill_on ? apress_font_for(d, '0', ROLE_MONO) : 0); /* pill: bold monospaced numbers */
                pn->flags = (uint8_t)(pill_on ? IF_BOLD : flags);
                pn->u.text.s = TOC_NUM;
                pn->u.text.len = 1;
            }
            lk = apress_iv_add(&v, IT_LINK);
            if (lk) {
                char *h = (char *)apress_alloc(&d->A, strlen(e->id) + 2);
                if (h) {
                    h[0] = '#';
                    memcpy(h + 1, e->id, strlen(e->id) + 1);
                }
                lk->x = x - px;
                lk->y = 0;
                lk->w = L->x + L->w - lk->x;
                lk->h = lh;
                lk->u.href = h;
            }
        }
        if (e->level == 1 && i > 0) space_before(L, size * (tight ? 0.22f : 0.35f));
        b = box_add(L, &v, lh, FB_TOC);
        if (b) {
            b->toc = i;
            d->toc_box[i] = d->nboxes - 1;
        }
        apress_iv_free(&v);
    }
    L->page_before = 1;
}

/* a cover's keys: the classic ones, then those of a full-bleed cover (bg:) */
enum { CV_TITLE, CV_SUB, CV_AUTHOR, CV_DATE, CV_BADGE, CV_BG, CV_TOPLEFT, CV_BADGEC, CV_KICKER, CV_KICKERC, CV_HL, CV_PILLS, CV_FL, CV_FS,
       CV_FR, CV_FR2, CV_PILLR, CV_KSP, CV_N };

/* pill_radius: the corners of a cover's labels, 0 - 20 pt (-1: unset, round ends) */
APRESS_COLD static float cover_radius(const char **V) {
    float r = V[CV_PILLR] ? (float)atof(V[CV_PILLR]) : -1;
    return r < 0 || !(r == r) ? -1 : r > 20 ? 20 : r;
}

/* letters spaced out: every code point of the text items of v from n0 followed by sp (fallback runs moved along) */
APRESS_COLD static void letter_space(apress_doc *d, apress_ivec *v, int n0, float sp) {
    float shift = 0;
    int i, n, q;
    for (i = n0; i < v->n; i++) {
        apress_item *it = &v->p[i];
        size_t j = 0;
        uint32_t cp;
        float *ex;
        if (it->kind != IT_TEXT) continue;
        it->x += shift;
        for (n = 0; apress_utf8_next(it->u.text.s, (size_t)it->u.text.len, &j, &cp);) n++;
        if (!(ex = (float *)apress_alloc(&d->A, sizeof(float) * (size_t)(n + 1)))) return;
        for (q = 0; q < n; q++) ex[q] = (it->u.text.extra ? it->u.text.extra[q] : 0) + sp;
        it->u.text.extra = ex;
        shift += sp * (float)n;
    }
}

/* inline content in lines at (x, w), its first baseline at y; returns its last baseline */
APRESS_COLD static float lines_at(lctx *L, apress_ivec *v, const apress_inline *in, float size, uint32_t color, int align, float lead, float x,
                                  float w, float y) {
    int from = v->n, q;
    float first = 1e30f, last = y;
    lay_into(L, in, size, color, align, lead, x, w, 0, v, NULL);
    for (q = from; q < v->n; q++)
        if (v->p[q].kind == IT_TEXT && v->p[q].y < first) first = v->p[q].y;
    if (first > 1e29f) return y;
    apress_iv_shift(v, from, 0, y - first);
    for (q = from; q < v->n; q++)
        if (v->p[q].kind == IT_TEXT && v->p[q].y > last) last = v->p[q].y;
    return last;
}

/* a full-bleed cover's footer that does not fit side by side: the right column (footer_right, footer_right2) a third of the
 * width at most, wrapped in it; the left one (footer_left, footer_sub) wrapped in the room left of it, 16 pt apart: never
 * under each other. Raised by the lines it gained, never off the page; returns the y of its rule */
APRESS_COLD static float cover_footer(lctx *L, apress_ivec *v, const char **V, float x, float w, float fy, float k, float rw, uint32_t ink,
                                      uint32_t soft, uint32_t rule) {
    apress_doc *d = L->d;
    apress_ivec fv;
    float cw = AP_MIN(rw, w * 0.34f), lw = w - cw - 16 * k, low = fy + 18 * k, ref = fy + (V[CV_FS] || V[CV_FR2] ? 32 : 18) * k, up;
    int i, side;
    memset(&fv, 0, sizeof fv);
    apress_add_line(&fv, x, fy, x + w, fy, 0.5f, rule);
    for (side = 0; side < 2; side++) { /* left, then right: a first line on fy + 18, a second 14 below the last */
        float y = fy + 18 * k;
        for (i = 0; i < 2; i++) {
            const char *s = V[side ? (i ? CV_FR2 : CV_FR) : (i ? CV_FS : CV_FL)];
            float fs = (side ? (i ? 9 : 10) : (i ? 9 : 11)) * k;
            uint32_t c = i ? soft : ink;
            if (!s) continue;
            if (i && (V[side ? CV_FR : CV_FL])) y += 14 * k;
            else if (i) y = fy + 32 * k;
            if (side && apress_measure(d, s, (int)strlen(s), fs, ROLE_MONO) <= cw) /* a line of its own, at the right edge */
                apress_text(d, &fv, x + w - apress_measure(d, s, (int)strlen(s), fs, ROLE_MONO), y, s, (int)strlen(s), fs, c, ROLE_MONO, 0);
            else {
                L->into_role = side ? ROLE_MONO : ROLE_BODY;
                y = lines_at(L, &fv, plain_inline(d, s, (int)strlen(s), side || i ? 0 : ST_BOLD), fs, c, side ? AL_RIGHT : AL_LEFT, i ? 1.45f : 1.3f,
                             side ? x + w - cw : x, side ? cw : lw, y);
                L->into_role = ROLE_BODY;
            }
            if (y > low) low = y;
        }
    }
    up = low > ref ? low - ref : 0;
    apress_iv_shift(&fv, 0, 0, -up);
    for (i = 0; i < fv.n; i++) {
        apress_item *it = apress_iv_add(v, fv.p[i].kind);
        if (it) *it = fv.p[i];
    }
    apress_iv_free(&fv);
    return fy - up;
}

/* pills: "a | b | c" as glass capsules flowing in lines (pr >= 0: labels of pr pt corners); returns the bottom */
APRESS_COLD static float cover_pills(lctx *L, apress_ivec *v, const char *s, float x, float w, float top, float k, uint32_t ink, uint32_t hl,
                                     float pr) {
    apress_doc *d = L->d;
    float px = x, fs = 9.5f * k, h = fs * 2.2f, gap = 7 * k;
    while (*s) {
        const char *e = strchr(s, '|'), *t;
        if (!e) e = s + strlen(s);
        while (s < e && *s == ' ') s++;
        for (t = e; t > s && t[-1] == ' '; t--) {}
        if (t > s) {
            apress_inline *in = apress_parse_inline(d, s, (int)(t - s)), *q;
            float tw = inl_width(d, in, fs), pw = tw + fs * 1.8f;
            apress_item *r;
            for (q = in; q && hl; q = q->next)
                if (q->style & ST_BOLD) q->color = hl;
            if (px > x && px + pw > x + w) { /* the next line */
                px = x;
                top += h + gap;
            }
            r = apress_add_rect(v, px, top, pw, h, pr >= 0 ? AP_MIN(pr, h / 2) : h / 2, (ink & 0xFFFFFF00u) | 0x1Au);
            if (r) {
                r->stroke = (ink & 0xFFFFFF00u) | 0x3Du;
                r->b = 0.6f;
            }
            lay_into(L, in, fs, ink, AL_LEFT, 2.2f, px + fs * 0.9f, tw + fs, top, v, NULL);
            px += pw + gap;
        }
        s = *e ? e + 1 : e;
    }
    return top + h;
}

/* a full-bleed cover (bg:): the page in its colour or gradient; a top bar; kicker, title, subtitle and pills;
 * a picture (a ::: svg or an image in the cover) in a dark glass box; a footer */
APRESS_COLD static void cover_full(lctx *L, const char **V, const char *svg, int svgn, const char *svga, const char *img, const char *desc,
                                   int line) {
    apress_doc *d = L->d;
    apress_ivec v;
    apress_item *r;
    uint32_t c0 = d->th->primary, c1 = 0, ink, soft, rule, kc = 0xF59E0BFFu, bc = d->th->accent, hl = 0;
    float pw = d->pw, ph = d->ph, k = pw > ph ? ph / 635.3f : ph / 841.89f, x = d->ml, w = d->cw, y = d->mt * 0.9f, top, fy, lum, pr = cover_radius(V);
    int ng = apress_colors(V[CV_BG], (int)strlen(V[CV_BG]), &c0, &c1), i;
    memset(&v, 0, sizeof v);
    if (!ng) apress_warn(d, line, "cover: bg '%s' is not a colour", V[CV_BG]);
    r = apress_add_rect(&v, 0, 0, pw, ph, 0, c0);
    if (r && ng == 2) {
        r->fill2 = c1;
        r->grad = GR_D;
    }
    if (ng < 2) c1 = c0;
    /* light or dark: the words in contrast to the colours' mean */
    lum = 0.299f * (float)((c0 >> 24) + (c1 >> 24)) + 0.587f * (float)(((c0 >> 16) & 255) + ((c1 >> 16) & 255)) +
          0.114f * (float)(((c0 >> 8) & 255) + ((c1 >> 8) & 255));
    ink = lum > 300 ? 0x0F172AFFu : 0xFFFFFFFFu;
    soft = (ink & 0xFFFFFF00u) | 0xBFu;
    rule = (ink & 0xFFFFFF00u) | 0x33u;
    if (V[CV_KICKERC]) apress_color(V[CV_KICKERC], (int)strlen(V[CV_KICKERC]), &kc);
    if (V[CV_BADGEC]) apress_color(V[CV_BADGEC], (int)strlen(V[CV_BADGEC]), &bc);
    if (V[CV_HL]) apress_color(V[CV_HL], (int)strlen(V[CV_HL]), &hl);
    /* the top bar: a name on the left, a capsule on the right, a fine rule */
    if (V[CV_TOPLEFT]) text_z(d, &v, x, y, V[CV_TOPLEFT], 9.5f * k, soft, IF_BOLD);
    if (V[CV_BADGE]) {
        float bs = 8.5f * k, bw = measure_z(d, V[CV_BADGE], bs) + bs * 2;
        uint32_t lt = (((bc >> 24) + 255) / 2) << 24 | ((((bc >> 16) & 255) + 255) / 2) << 16 | ((((bc >> 8) & 255) + 255) / 2) << 8 | 255u;
        int at = v.n;
        pill(d, &v, x + w - bw, y - bs * 1.45f, bw, bs * 2.1f, V[CV_BADGE], (int)strlen(V[CV_BADGE]), bs, ink == 0xFFFFFFFFu ? lt : bc,
             (bc & 0xFFFFFF00u) | 0x2Eu, (bc & 0xFFFFFF00u) | 0x7Au);
        if (pr >= 0 && at < v.n) v.p[at].a = AP_MIN(pr, v.p[at].a);
    }
    apress_add_line(&v, x, y + 12 * k, x + w, y + 12 * k, 0.5f, rule);
    /* the words */
    top = y + 12 * k + ph * 0.075f;
    if (V[CV_KICKER]) {
        int n0 = v.n;
        text_z(d, &v, x, top + 10.5f * k, V[CV_KICKER], 10.5f * k, kc, IF_BOLD);
        if (V[CV_KSP]) { /* kicker_spacing: true (1.2 pt) or points, spaced out */
            float sp = apress_word_index(" true yes on ", V[CV_KSP], (int)strlen(V[CV_KSP]), 1) >= 0 ? 1.2f : (float)atof(V[CV_KSP]);
            if (sp > 0 && sp <= 10) letter_space(d, &v, n0, sp * k);
        }
        top += 22 * k;
    }
    if (V[CV_TITLE])
        top += lay_into(L, plain_inline(d, V[CV_TITLE], (int)strlen(V[CV_TITLE]), ST_BOLD), 34 * k, ink, AL_LEFT, 1.2f, x, w, top, &v, NULL) + 8 * k;
    if (V[CV_SUB] || desc) { /* the subtitle: inline Markdown, its bold in highlight_color */
        const char *s = V[CV_SUB] ? V[CV_SUB] : desc;
        apress_inline *in = apress_parse_inline(d, s, (int)strlen(s)), *q;
        for (q = in; q && hl; q = q->next)
            if (q->style & ST_BOLD) q->color = hl;
        top += lay_into(L, in, 13.5f * k, soft, AL_LEFT, 1.6f, x, w * 0.94f, top, &v, NULL) + 14 * k;
    }
    if (V[CV_PILLS]) top = cover_pills(L, &v, V[CV_PILLS], x, w, top, k, ink, hl, pr) + 10 * k;
    /* the footer: on one line each side when the left fits beside the right, 16 pt apart; else wrapped (cover_footer) */
    fy = ph - d->mb - 30 * k;
    {
        float rw = 0, room;
        for (i = 0; i < 2; i++)
            if (V[i ? CV_FR2 : CV_FR]) rw = AP_MAX(rw, apress_measure(d, V[i ? CV_FR2 : CV_FR], (int)strlen(V[i ? CV_FR2 : CV_FR]), (i ? 9 : 10) * k, ROLE_MONO));
        room = w - rw - 16 * k;
        if ((V[CV_FL] && measure_z(d, V[CV_FL], 11 * k) > room) ||
            (V[CV_FS] && measure_z(d, V[CV_FS], 9 * k) > room))
            fy = cover_footer(L, &v, V, x, w, fy, k, rw, ink, soft, rule);
        else {
            apress_add_line(&v, x, fy, x + w, fy, 0.5f, rule);
            if (V[CV_FL]) text_z(d, &v, x, fy + 18 * k, V[CV_FL], 11 * k, ink, IF_BOLD);
            if (V[CV_FS]) text_z(d, &v, x, fy + 32 * k, V[CV_FS], 9 * k, soft, 0);
            for (i = 0; i < 2; i++) {
                const char *s = V[i ? CV_FR2 : CV_FR];
                float fs = (i ? 9 : 10) * k;
                if (s) apress_text(d, &v, x + w - apress_measure(d, s, (int)strlen(s), fs, ROLE_MONO), fy + (i ? 32 : 18) * k, s, (int)strlen(s), fs,
                                   i ? soft : ink, ROLE_MONO, 0);
            }
        }
    }
    /* the picture: centred in a glass box between the words and the footer, never over the footer */
    if (svg || img) {
        apress_ivec pv;
        float pad = 14 * k, room = fy - 20 * k - top, iw = w - 2 * pad, h = 0, pw2 = iw;
        memset(&pv, 0, sizeof pv);
        if (svg) {
            apress_svg(d, svg, svgn, svga, iw, &pv, &h, line);
            if (h > room - 2 * pad && room > 4 * pad) { /* too tall: drawn again, narrower */
                pw2 = iw * (room - 2 * pad) / h;
                pv.n = 0;
                apress_svg(d, svg, svgn, svga, pw2, &pv, &h, line);
            }
        } else {
            int idx = apress_image_load(d, img, line);
            if (idx >= 0) {
                float s = AP_MIN(iw / (float)d->images[idx].w, (room - 2 * pad) / (float)d->images[idx].h);
                apress_item *it = apress_iv_add(&pv, IT_IMAGE);
                pw2 = (float)d->images[idx].w * s;
                h = (float)d->images[idx].h * s;
                if (it) {
                    it->w = pw2;
                    it->h = h;
                    it->a = 6;
                    it->u.img = idx;
                }
            }
        }
        if (h > 0 && h + 2 * pad <= room + 0.5f) {
            float by = top + (room - h - 2 * pad) / 2;
            r = apress_add_rect(&v, x, by, w, h + 2 * pad, 10 * k, 0x0F172A8Cu); /* rgba(15, 23, 42, 0.55) */
            if (r) {
                r->stroke = 0xFFFFFF26u;
                r->b = 0.6f;
            }
            apress_iv_shift(&pv, 0, x + pad + (iw - pw2) / 2, by + pad);
            for (i = 0; i < pv.n; i++) {
                apress_item *it = apress_iv_add(&v, pv.p[i].kind);
                if (it) *it = pv.p[i];
            }
        } else if (h > 0)
            apress_warn(d, line, "cover: no room for the picture between the title and the footer");
        apress_iv_free(&pv);
    }
    cover_page(L, &v, ph);
}

/* the cover: a page of its own */
APRESS_COLD static void cover(lctx *L, const apress_block *b) {
    apress_doc *d = L->d;
    const apress_theme *th = d->th;
    const apress_meta *m = &d->src.meta;
    const char *vals[CV_N], *svg = NULL, *svga = "", *img = NULL;
    char desc[2000];
    int dl = 0, i, svgn = 0;
    apress_ivec v, tv;
    float pw = d->pw, ph = d->ph, band = ph * (pw > ph ? 0.5f : 0.44f), k = pw > ph ? ph / 635.3f : ph / 841.89f, x = d->ml, w = d->cw, ty, th2;
    uint32_t ink = th->dark ? th->ink : 0xFFFFFFFFu;
    memset(&v, 0, sizeof v);
    memset(&tv, 0, sizeof tv);
    memset(vals, 0, sizeof vals);
    vals[0] = m->title, vals[1] = m->subtitle, vals[2] = m->author, vals[3] = m->date;
    /* "key: value" lines of the block, a ::: svg or an image (the picture); the other lines are the description */
    {
        const char *p = b->text, *e = b->text + b->len;
        while (p < e) {
            const char *q = p, *c, *t;
            int key;
            while (q < e && *q != '\n') q++;
            for (t = p; t < q && (*t == ' ' || *t == '\t'); t++) {}
            if (q - t > 3 && !memcmp(t, ":::", 3)) { /* ::: svg ...: its source, to its closing ::: */
                const char *a = t + 3, *z = q < e ? q + 1 : e, *ze = z;
                while (a < q && *a == ' ') a++;
                for (; z < e; z = ze + 1) {
                    const char *zs = z, *zt;
                    for (ze = z; ze < e && *ze != '\n'; ze++) {}
                    while (zs < ze && *zs == ' ') zs++;
                    for (zt = ze; zt > zs && (zt[-1] == ' ' || zt[-1] == '\r'); zt--) {}
                    if (zt - zs == 3 && !memcmp(zs, ":::", 3)) break;
                }
                if (z > e) z = e;
                if (q - a >= 3 && !memcmp(a, "svg", 3)) {
                    svg = q < e ? q + 1 : e;
                    svgn = (int)(z - svg);
                    svga = apress_strndup(&d->A, a + 3, (size_t)(q - a - 3));
                }
                p = z < e ? ze + 1 : e;
                continue;
            }
            if (q - t > 4 && t[0] == '!' && t[1] == '[' && (c = (const char *)memchr(t, '(', (size_t)(q - t))) != NULL) { /* ![alt](src) */
                const char *ce = (const char *)memchr(c, ')', (size_t)(q - c));
                if (ce) img = apress_strndup(&d->A, c + 1, (size_t)(ce - c - 1));
                p = q + 1;
                continue;
            }
            c = (const char *)memchr(p, ':', (size_t)(q - p));
            key = c ? apress_word_index(" title subtitle author date badge bg top_left badge_color kicker kicker_color highlight_color pills "
                                        "footer_left footer_sub footer_right footer_right2 pill_radius kicker_spacing ",
                                        p, (int)(c - p), 0)
                    : -1;
            if (key >= 0) {
                const char *val = c + 1;
                while (val < q && (*val == ' ' || *val == '\t')) val++;
                vals[key] = apress_strndup(&d->A, val, (size_t)(q - val));
            } else if (q > p && dl + (q - p) + 2 < (int)sizeof desc) {
                if (dl) desc[dl++] = ' ';
                memcpy(desc + dl, p, (size_t)(q - p));
                dl += (int)(q - p);
            }
            p = q + 1;
        }
    }
    if (vals[CV_BG]) {
        desc[dl] = 0;
        cover_full(L, vals, svg, svgn, svga, img, dl ? apress_strndup(&d->A, desc, (size_t)dl) : NULL, b->line);
        return;
    }
    apress_add_rect(&v, 0, 0, pw, band, 0, th->dark ? th->card : th->accent);
    if (th->dark) apress_add_rect(&v, 0, band - 4, pw, 4, 0, th->accent);
    apress_text(d, &v, x, d->mt + 12 * k, "ACUENS PRESS", 12, 9 * k, (ink & 0xFFFFFF00u) | 0xB0u, ROLE_BODY, IF_BOLD);
    /* the title rests on the band's lower part, above the subtitle; the badge above it */
    th2 = vals[0] ? lay_into(L, plain_inline(d, vals[0], (int)strlen(vals[0]), ST_BOLD), 30 * k, ink, AL_LEFT, 1.25f, x, w, 0, &tv, NULL) : 0;
    ty = AP_MAX(band - 56 * k - th2, d->mt + 30 * k);
    if (vals[1] && measure_z(d, vals[1], 14 * k) > w) { /* a long subtitle: lines that push the title up */
        apress_ivec sv;
        float sh;
        memset(&sv, 0, sizeof sv);
        sh = lay_into(L, plain_inline(d, vals[1], (int)strlen(vals[1]), 0), 14 * k, (ink & 0xFFFFFF00u) | 0xDDu, AL_LEFT, 1.4f, x, w,
                      band - 18 * k, &sv, NULL);
        apress_iv_shift(&sv, 0, 0, -sh);
        ty = AP_MAX(band - 18 * k - sh - 14 * k - th2, d->mt + 30 * k);
        for (i = 0; i < sv.n; i++) {
            apress_item *it = apress_iv_add(&tv, sv.p[i].kind);
            if (it) {
                *it = sv.p[i];
                apress_iv_shift(&tv, tv.n - 1, 0, -ty);
            }
        }
        apress_iv_free(&sv);
        vals[1] = NULL;
    }
    apress_iv_shift(&tv, 0, 0, ty);
    for (i = 0; i < tv.n; i++) {
        apress_item *it = apress_iv_add(&v, tv.p[i].kind);
        if (it) *it = tv.p[i];
    }
    apress_iv_free(&tv);
    if (vals[4] && vals[4][0]) {
        float bw = measure_z(d, vals[4], 9.5f * k) + 16 * k, pr = cover_radius(vals);
        apress_add_rect(&v, x, ty - 30 * k, bw, 19 * k, pr >= 0 ? AP_MIN(pr, 9.5f * k) : 9.5f * k, (ink & 0xFFFFFF00u) | 0x30u);
        text_z(d, &v, x + 8 * k, ty - 16.6f * k, vals[4], 9.5f * k, ink, IF_BOLD);
    }
    if (vals[1]) text_z(d, &v, x, band - 30 * k, vals[1], 14 * k, (ink & 0xFFFFFF00u) | 0xDDu, 0);
    if (dl > 0) lay_into(L, plain_inline(d, apress_strndup(&d->A, desc, (size_t)dl), dl, 0), 11.5f * k, th->ink2, AL_LEFT, 1.75f, x, w * 0.82f,
                         band + 40 * k, &v, NULL);
    apress_add_rect(&v, x, ph - d->mb - 64 * k, 36 * k, 2.4f * k, 0, th->accent);
    if (vals[2]) text_z(d, &v, x, ph - d->mb - 42 * k, vals[2], 12 * k, th->ink, IF_BOLD);
    if (vals[3]) text_z(d, &v, x, ph - d->mb - 24 * k, vals[3], 10 * k, th->ink2, 0);
    cover_page(L, &v, ph);
}

APRESS_COLD static void hr_block(lctx *L) {
    apress_doc *d = L->d;
    apress_ivec v;
    memset(&v, 0, sizeof v);
    space_before(L, d->base * 0.6f);
    apress_add_line(&v, L->x, d->base * 0.6f, L->x + L->w, d->base * 0.6f, 0.6f, d->th->line);
    box_add(L, &v, d->base * 1.2f, 0);
    apress_iv_free(&v);
    L->pending = d->base * 0.6f;
}

static void css_children(lctx *L, const apress_block *b, const struct css_node *parent);

/* blocks: a book with style sheets lays them out as CSS elements (a built-in container's under its element) */
APRESS_COLD static void lay_blocks(lctx *L, const apress_block *b) {
    if (L->d->css && L->node) {
        css_children(L, b, L->node);
        return;
    }
    lay_builtin(L, b);
}

APRESS_COLD static void lay_builtin(lctx *L, const apress_block *b) {
    apress_doc *d = L->d;
    if (++L->depth > 40) {
        L->depth--;
        return;
    }
    if (L->w < d->base * 2) L->w = d->base * 2; /* containers nested very deep: never a width below two ems */
    for (; b && !d->oom; b = b->next) {
        if (b->css_id && b->kind != BK_HEADING) anchor_box(L, b->css_id, 1); /* R7: #ch1, #front: anchors of their own */
        L->href = b->kind == BK_DIV ? b->href : NULL;  /* R7: the container's frame a link */
        switch (b->kind) {
        case BK_PARA: {
            uint32_t bold0 = L->bold;
            space_before(L, d->base * CP(0.55f, 0.40f));
            L->mark = d->strong_mark && !L->banner;
            L->bold = strong_ink(L);
            lay_inlines(L, b->in, L->size, L->color, ROLE_BODY, L->align, L->lead, b->line, NULL, 0, 0, NULL, 0, NULL);
            L->mark = 0;
            L->bold = bold0;
            L->pending = d->base * CP(0.55f, 0.40f);
            break;
        }
        case BK_HEADING:
            heading(L, b);
            break;
        case BK_LIST:
            list_block(L, b, 0);
            break;
        case BK_QUOTE:
            quote(L, b);
            break;
        case BK_CODE:
            code_block(L, b);
            break;
        case BK_TABLE:
            table_block(L, b, NULL, NULL);
            break;
        case BK_HR:
            hr_block(L);
            break;
        case BK_PAGEBREAK:
            L->page_before = 1;
            L->pending = 0;
            break;
        case BK_TOC:
            if (!L->in_columns) {
                L->page_before = 1;
                toc_block(L, b->text, b->len);
            }
            break;
        case BK_MATH:
            math_block(L, b);
            break;
        case BK_IMAGE: {
            apress_ivec v;
            float h;
            memset(&v, 0, sizeof v);
            space_before(L, d->base * CP(0.9f, 0.7f));
            image_box(L, b, L->w, &v, &h);
            box_add(L, &v, h, 0);
            apress_iv_free(&v);
            L->pending = d->base * CP(0.9f, 0.7f);
            break;
        }
        case BK_DIV:
            switch (b->sub) {
            case DV_NOTE: case DV_TIP: case DV_IMPORTANT: case DV_WARNING: case DV_CAUTION:
                callout(L, b);
                break;
            case DV_CARD: case DV_OTHER:
                card(L, b);
                break;
            case DV_COLUMNS:
                columns(L, b);
                break;
            case DV_BANNER:
                banner(L, b);
                break;
            case DV_GOAL:
                goal(L, b);
                break;
            case DV_COL:
                lay_blocks(L, b->child);
                break;
            case DV_DIV: { /* R7: ::: div, ::: section, ::: a without style sheets: their blocks (a frame of nothing for a link) */
                int f = b->href ? frame_open(L, FR_CSS, L->x, L->w, 0, 0, 0, 0, 0, 0) : -1;
                lay_blocks(L, b->child);
                frame_close(L, f);
                break;
            }
            case DV_FIGURE:
                figure(L, b);
                break;
            case DV_SVG: case DV_CHART: {
                apress_ivec v;
                float h = 0;
                memset(&v, 0, sizeof v);
                if (b->sub == DV_SVG && b->lang && !strncmp(b->lang, "full", 4) && !L->in_columns) { /* ::: svg fullbleed: a page of its own */
                    apress_svg(d, b->text, b->len, b->lang, d->pw, &v, &h, b->line);
                    apress_iv_shift(&v, 0, 0, (d->ph - h) / 2);
                    L->pending = 0;
                    L->page_before = 1;
                    box_add(L, &v, d->ph, FB_COVER | FB_PAGE_AFTER);
                    L->page_before = 1;
                    apress_iv_free(&v);
                    break;
                }
                space_before(L, d->base * CP(0.9f, 0.7f));
                if (b->sub == DV_SVG) apress_svg(d, b->text, b->len, b->lang, L->w, &v, &h, b->line);
                else apress_chart(d, b->text, b->len, L->w, &v, &h, b->line);
                apress_iv_shift(&v, 0, L->x, 0);
                if (h > 0) box_add(L, &v, h, 0);
                apress_iv_free(&v);
                L->pending = d->base * CP(0.9f, 0.7f);
                break;
            }
            case DV_COVER:
                if (L->in_columns) apress_warn(d, b->line, "::: cover inside another container is ignored");
                else cover(L, b);
                break;
            default:
                break;
            }
            break;
        default:
            break;
        }
        L->href = NULL;
    }
    L->depth--;
}

/* ---------------------------------------------------------------- the print CSS layer: the book as CSS boxes */

/* the HTML tag of a block */
APRESS_COLD static const char *css_tag(const apress_block *b) {
    static const char *const H[5] = {"h1", "h1", "h2", "h3", "h4"};
    switch (b->kind) {
    case BK_PARA: return b->lang ? b->lang : "p"; /* a flex item made of a span: "span" */
    case BK_HEADING: return H[b->level > 4 ? 4 : b->level];
    case BK_LIST: return b->ordered ? "ol" : "ul";
    case BK_ITEM: return "li";
    case BK_QUOTE: return "blockquote";
    case BK_CODE: return "pre";
    case BK_TABLE: return "table";
    case BK_HR: return "hr";
    case BK_IMAGE: return "img";
    case BK_TOC: return "nav";
    case BK_DIV:
        return b->sub == DV_DIV ? b->lang : b->sub == DV_FIGURE || b->sub == DV_CHART ? "figure" : b->sub == DV_SVG ? "svg"
               : b->sub <= DV_CAUTION ? "aside" : b->sub == DV_COVER || b->sub == DV_BANNER ? "header" : "div";
    default: return "div";
    }
}




/* the inline CSS of an inline in the block n: the elements it is in (a, strong, em, span, code) styled in turn */
APRESS_COLD static const cssinl *css_inline_of(apress_doc *d, const css_node *block, const apress_inline *in) {
    static const char *const TAGS[5] = {"a", "strong", "em", "span", "code"};
    const css_node *p = block;
    const css_style *s = block->st;
    cssinl *ci = (cssinl *)apress_alloc(&d->A, sizeof *ci);
    int k;
    if (!ci) return NULL;
    ci->span = block;
    for (k = 0; k < 5; k++) {
        int on = k == 0 ? (in->style & ST_LINK) != 0 : k == 1 ? (in->style & ST_STRONG) || (in->style & (ST_BOLD | ST_PILL | ST_SPAN)) == ST_BOLD : k == 2 ? (in->style & ST_ITALIC) != 0
                 : k == 3 ? (in->style & ST_SPAN) != 0 : in->kind == IL_CODE;
        css_node *n;
        if (!on || !(n = css_new(d, TAGS[k], k == 3 ? in->cls : k == 0 ? in->acls : NULL, k == 0 ? in->aid : NULL, p, NULL, 1, 1))) continue;
        s = apress_css_style(d, n, 0);
        p = n;
        if (k == 0) ci->noline = s->deco != 1;
        ci->span = k == 3 && in->span ? in->span : (const void *)in; /* a span's pieces share its box */
    }
    ci->s = s;
    css_edges(s, 0, ci->e);
    ci->deco = (s->bg & 255) || s->grad || s->bgimg || (s->bs[0] | s->bs[1] | s->bs[2] | s->bs[3]);
    if (p == block) ci->span = NULL;
    return ci;
}

/* a style's frame: its background, gradient, borders, corners; the corners kept above and below only where the box
 * starts and ends on the page (CSS's box-decoration-break: slice) */

APRESS_COLD static void css_frame_draw(apress_doc *d, apress_ivec *v, const apress_frame *fr, float x, float top, float bot, int starts, int ends) {
    const css_style *s = fr->cs;
    float w = fr->w, h = bot - top, r[4], bw[4];
    int i, one = 1, nsides = 0, k;
    uint32_t ring = 0;
    css_radii(s, w, h, r);
    for (i = 0; i < 4; i++) bw[i] = s->bs[i] ? s->bw[i] : 0;
    if (!starts) r[0] = r[1] = 0, bw[0] = 0;
    if (!ends) r[2] = r[3] = 0, bw[2] = 0;
    if (h <= 0 || w <= 0) return;
    if (s->pos == 1) top += css_dy(s), bot += css_dy(s);
    for (i = s->shadow ? s->shadow->n - 1 : -1; i >= 0; i--) /* R6: outer shadows under it, the first on top */
        if (!s->shadow->s[i].inset) {
            float q[4], sp = s->shadow->s[i].spread;
            for (k = 0; k < 4; k++) q[k] = AP_MAX(0, r[k] + sp);
            shadow(d, v, x + s->shadow->s[i].x - sp, top + s->shadow->s[i].y - sp, w + 2 * sp, h + 2 * sp, q, s->shadow->s[i].blur, s->shadow->s[i].color, 0, 0, 0, 0, 0);
        }
    if ((s->bg & 255) || s->grad || s->bgimg) css_ground(d, v, s, x, top, w, h, r); /* the ground: a colour, a gradient, an image, under the borders */
    for (i = s->shadow ? s->shadow->n - 1 : -1; i >= 0; i--) /* R6: inset shadows over the ground, inside the padding box */
        if (s->shadow->s[i].inset) {
            float q[4], ir[4], sp = s->shadow->s[i].spread, px = x + bw[3], py = top + bw[0], pw = w - bw[1] - bw[3], ph = h - bw[0] - bw[2];
            apress_item *c;
            apress_deco *g = (apress_deco *)apress_alloc(&d->A, sizeof *g);
            if (pw <= 0 || ph <= 0) continue;
            for (k = 0; k < 4; k++) ir[k] = AP_MAX(0, r[k] - AP_MAX(bw[k], bw[(k + 3) % 4])), q[k] = AP_MAX(0, ir[k] - sp);
            if ((c = apress_iv_add(v, IT_CLIP)) != NULL) {
                c->x = px, c->y = py, c->w = pw, c->h = ph;
                if (g) memcpy(g->r, ir, sizeof g->r), c->u.deco = g;
            }
            shadow(d, v, px + s->shadow->s[i].x + sp, py + s->shadow->s[i].y + sp, pw - 2 * sp, ph - 2 * sp, q, s->shadow->s[i].blur, s->shadow->s[i].color, 1,
                   px, py, pw, ph);
            apress_iv_add(v, IT_UNCLIP);
        }
    for (i = 0; i < 4; i++) { /* the colour of the ring: that of most solid sides */
        int c = 0;
        if (!(bw[i] > 0) || s->bs[i] != 1) continue;
        nsides++;
        for (k = 0; k < 4; k++) c += bw[k] > 0 && s->bs[k] == 1 && s->bc[k] == s->bc[i];
        if (c * 2 >= nsides || !ring) ring = s->bc[i];
    }
    for (i = 0; i < 4; i++) one &= !(bw[i] > 0 && s->bs[i] == 1) || s->bc[i] == ring; /* one colour: one ring, its widths its own */
    if (nsides) { /* the solid border: the box's outline less its inner outline (even-odd), its corners inside smaller by the widths */
        apress_pathb pb;
        float ir[4];
        memset(&pb, 0, sizeof pb);
        ir[0] = AP_MAX(0, r[0] - AP_MAX(bw[3], bw[0])), ir[1] = AP_MAX(0, r[1] - AP_MAX(bw[0], bw[1]));
        ir[2] = AP_MAX(0, r[2] - AP_MAX(bw[1], bw[2])), ir[3] = AP_MAX(0, r[3] - AP_MAX(bw[2], bw[3]));
        apress_pb_rrect4(&pb, x, top, w, h, r, 0);
        apress_pb_rrect4(&pb, x + (s->bs[3] == 1 ? bw[3] : 0), top + (s->bs[0] == 1 ? bw[0] : 0),
                         w - (s->bs[3] == 1 ? bw[3] : 0) - (s->bs[1] == 1 ? bw[1] : 0), h - (s->bs[0] == 1 ? bw[0] : 0) - (s->bs[2] == 1 ? bw[2] : 0), ir, 1);
        if (one) apress_pb_commit(d, v, &pb, ring, 0, 0, IF_EVENODD);
        else { /* R7: sides of their own colours: the ring a clip (even-odd), each side's miter polygon in it (CSS's) */
            apress_item *cl = apress_pb_commit(d, v, &pb, 0xFF, 0, 0, IF_EVENODD | IF_PATH);
            float wv[4], E[4][2], P[4][2];
            if (cl) cl->kind = IT_CLIP, cl->fill = 0, cl->x = x, cl->y = top, cl->w = w, cl->h = h;
            for (i = 0; i < 4; i++) wv[i] = bw[i] > 0 && s->bs[i] == 1 ? bw[i] : 0;
            for (i = 0; i < 4; i++) { /* the corners (top left, top right, bottom right, bottom left), each with its miter's end */
                float dx = wv[i == 0 || i == 3 ? 3 : 1], dy = wv[i < 2 ? 0 : 2], L = AP_MAX(r[i], AP_MAX(dx, dy)) * 2 + 4, t;
                float sx = wv[1] + wv[3] > 0 ? w * dx / (wv[1] + wv[3]) : 0, sy = wv[0] + wv[2] > 0 ? h * dy / (wv[0] + wv[2]) : 0;
                P[i][0] = i == 1 || i == 2 ? x + w : x, P[i][1] = i < 2 ? top : top + h;
                t = dx > 0 || dy > 0 ? L / apress_sqrtf(dx * dx + dy * dy) : 0; /* no farther than L, nor than where the sides share the box */
                if (dx > 0) t = AP_MIN(t, sx / dx);
                if (dy > 0) t = AP_MIN(t, sy / dy);
                E[i][0] = P[i][0] + (i == 1 || i == 2 ? -dx : dx) * t, E[i][1] = P[i][1] + (i < 2 ? dy : -dy) * t;
            }
            for (i = 0; i < 4; i++) /* side i: from corner i to corner i + 1 (the top from the top left), back along their miters */
                if (wv[i] > 0) {
                    int j = (i + 1) & 3;
                    apress_pb_move(&pb, P[i][0], P[i][1]);
                    apress_pb_line(&pb, P[j][0], P[j][1]);
                    apress_pb_line(&pb, E[j][0], E[j][1]);
                    apress_pb_line(&pb, E[i][0], E[i][1]);
                    apress_pb_close(&pb);
                    apress_pb_commit(d, v, &pb, s->bc[i], 0, 0, 0);
                }
            if (cl) apress_iv_add(v, IT_UNCLIP);
        }
        apress_pb_free(&pb);
    }
    for (i = 0; i < 4; i++) /* dashed and dotted sides: lines along them */
        if (bw[i] > 0 && s->bs[i] > 1) side_line(v, i, x, top, w, h, bw[i], s->bc[i], s->bs[i]);
}

/* the sibling blocks from b on as elements under parent */
APRESS_COLD static void css_children(lctx *L, const apress_block *b, const css_node *parent) {
    apress_doc *d = L->d;
    const apress_block *c;
    const css_node *prev = NULL;
    int count = 0, idx = 0;
    if (++L->depth > 40) {
        L->depth--;
        return;
    }
    for (c = b; c; c = c->next) count += c->kind != BK_PAGEBREAK && !(c->kind == BK_DIV && c->sub == DV_STYLE);
    for (c = b; c && !d->oom; c = c->next) {
        css_node *n;
        if (c->kind == BK_PAGEBREAK) {
            L->page_before = 1;
            L->pending = 0;
            continue;
        }
        if (c->kind == BK_DIV && c->sub == DV_STYLE) continue;
        n = css_new(d, css_tag(c), c->cls, c->css_id ? c->css_id : c->kind == BK_HEADING ? c->id : NULL, parent, prev, ++idx, count);
        if (!n) break;
        css_element(L, c, n);
        prev = n;
    }
    L->depth--;
}



/* the height of boxes laid out apart; the width their text spans, left to right (a flex item's when nothing sets it:
 * right-aligned or centred text measured as left) */
APRESS_COLD static float css_extent(apress_box **bx, int n, float *right) {
    float y = 0, left = 1e30f;
    int i, k;
    *right = 0;
    for (i = 0; i < n; i++) {
        y += bx[i]->h + (i ? bx[i]->space : 0);
        if (bx[i]->nat > 0) { /* R6: a line of text: from its start, its natural width (its pieces' inline paddings and borders in) */
            if (bx[i]->lx < left) left = bx[i]->lx;
            if (bx[i]->lx + bx[i]->nat > *right) *right = bx[i]->lx + bx[i]->nat;
            continue;
        }
        for (k = 0; k < bx[i]->nitems; k++) {
            const apress_item *it = &bx[i]->items[k];
            if (it->kind != IT_TEXT) continue;
            if (it->x < left) left = it->x;
            if (it->x + it->w > *right) *right = it->x + it->w;
        }
    }
    *right = *right > left ? *right - left : 0;
    return y;
}

/* the baseline of the first line of boxes laid out apart (flex's align-items: baseline) */
APRESS_COLD static float css_baseline(apress_box **bx, int n) {
    int i, k;
    float y = 0;
    for (i = 0; i < n; i++) {
        for (k = 0; k < bx[i]->nitems; k++)
            if (bx[i]->items[k].kind == IT_TEXT) return y + bx[i]->items[k].y;
        y += bx[i]->h + (i + 1 < n ? bx[i + 1]->space : 0);
    }
    return 0;
}


/* display: grid: the tracks of grid-template-columns (fr shares, lengths), the items row by row, each row one box, its
 * items as tall as its tallest (align-items: stretch); display: flex: one line of items (or several with flex-wrap),
 * their widths from flex / flex-basis / width or their text, then flex-grow / flex-shrink and justify-content, across by
 * align-items; flex-direction: column in a box of fixed height: the free height by justify-content */
APRESS_COLD static void css_flexgrid(lctx *L, const apress_block *first, css_node *parent, const css_style *s, float height) {
    apress_doc *d = L->d;
    const apress_block *c;
    int total = 0, i, grid = s->display == CD_GRID, T;
    float W = L->w, gapc = CSS_LEN(s->gapc, W), gapr = CSS_LEN(s->gapr, W);
    css_node *nodes[64];
    const apress_block *items[64];
    for (c = first; c && total < 64; c = c->next)
        if (c->kind != BK_PAGEBREAK && !(c->kind == BK_DIV && c->sub == DV_STYLE)) items[total++] = c;
    for (i = 0; i < total; i++) nodes[i] = css_new(d, css_tag(items[i]), items[i]->cls, items[i]->css_id, parent, i ? nodes[i - 1] : NULL, i + 1, total);
    if (!total) return;
    if (s->flexdir && !grid) { /* a column */
        apress_box **lists[64];
        int counts[64], flo[64], fhi[64];
        float hs[64], sum = 0, free_h, y, dy[64], r;
        for (i = 0; i < total; i++) {
            lists[i] = lay_apart(L, items[i], nodes[i], L->x, W, 1, &counts[i], &flo[i], &fhi[i]);
            hs[i] = css_extent(lists[i], counts[i], &r) + (i ? gapr : 0);
            sum += hs[i];
        }
        free_h = height > sum ? height - sum : 0;
        y = s->justify == 1 ? free_h : s->justify == 2 ? free_h / 2 : s->justify == 4 ? free_h / (float)total / 2 : 0;
        for (i = 0; i < total; i++) { /* hs: the item and the gap before it */
            dy[i] = y + (i ? gapr : 0);
            y += hs[i] + (s->justify == 3 && total > 1 ? free_h / (float)(total - 1) : s->justify == 4 ? free_h / (float)total : 0);
        }
        if (height > 0 && sum <= d->ch * 2) {
            row_box(L, lists, counts, flo, fhi, dy, total, height > sum ? height : sum, 0);
            return;
        }
        for (i = 0; i < total; i++) css_drop(L, lists[i], flo[i], fhi[i], items[i], nodes[i]); /* no fixed height: one after the other, as blocks */
        return;
    }
    T = grid ? (s->tracks ? s->tracks->n : 1) : total;
    for (i = 0; i < total;) { /* a row (grid) or a line (flex) */
        apress_box **lists[64];
        int counts[64], flo[64], fhi[64], n = 0, j;
        float w[64], base[64], dy[64], x, rowh = 0, used = 0, grow = 0, shrink = 0, bl[64], blmax = 0, r;
        const css_style *is[64];
        if (grid) { /* the tracks: lengths first, the fr shares of what is left */
            float fixed = 0, frs = 0;
            n = total - i < T ? total - i : T;
            for (j = 0; j < T; j++) {
                const css_tracks *tr = s->tracks;
                if (tr && !(tr->fr[j] > 0)) fixed += CSS_LEN(tr->len[j], W);
                else frs += tr ? tr->fr[j] : 1;
            }
            for (j = 0; j < n; j++) {
                const css_tracks *tr = s->tracks;
                w[j] = tr && !(tr->fr[j] > 0) ? CSS_LEN(tr->len[j], W) : (W - fixed - gapc * (float)(T - 1)) * (tr ? tr->fr[j] : 1) / (frs > 0 ? frs : 1);
                if (w[j] < d->base) w[j] = d->base;
            }
        } else { /* flex: the bases (a pass that leaves nothing behind), then grow or shrink */
            int seq0 = L->heading_seq, fig0 = d->figures, eq0 = d->equations;
            for (j = 0; i + j < total; j++) {
                const css_style *cs;
                lists[j] = lay_apart(L, items[i + j], nodes[i + j], 0, W, 1, &counts[j], &flo[j], &fhi[j]);
                float e[4];
                cs = nodes[i + j]->st ? nodes[i + j]->st : s;
                is[j] = cs;
                css_extent(lists[j], counts[j], &r);
                css_edges(cs, W, e);
                base[j] = cs->basis.set && !cs->basis.a ? CSS_LEN(cs->basis, W) : cs->w.set && !cs->w.a ? CSS_LEN(cs->w, W)
                          : r + e[1] + e[3] + CSS_LEN(cs->m[1], W) + CSS_LEN(cs->m[3], W) + 0.5f;
                css_drop(L, lists[j], flo[j], fhi[j], NULL, NULL);
                if (s->wrap && j > 0 && used + gapc + base[j] > W) break;
                used += base[j] + (j ? gapc : 0), grow += cs->grow, shrink += cs->shrink * base[j];
            }
            n = j;
            L->heading_seq = seq0, d->figures = fig0, d->equations = eq0;
            for (j = 0; j < n; j++) {
                float freew = W - used;
                w[j] = base[j];
                if (freew > 0 && grow > 0) w[j] += freew * is[j]->grow / grow;
                else if (freew < 0 && shrink > 0) w[j] += freew * is[j]->shrink * base[j] / shrink;
                if (w[j] < 1) w[j] = 1;
            }
        }
        { /* the free width: justify-content (flex) */
            float freew = 0, step = gapc;
            if (!grid) {
                float sum = 0;
                for (j = 0; j < n; j++) sum += w[j];
                freew = W - sum - gapc * (float)(n - 1);
                if (freew < 0) freew = 0;
            }
            x = L->x + (s->justify == 1 ? freew : s->justify == 2 ? freew / 2 : s->justify == 4 ? freew / (float)n / 2 : 0);
            if (s->justify == 3 && n > 1) step += freew / (float)(n - 1);
            if (s->justify == 4) step += freew / (float)n;
            for (j = 0; j < n; j++) {
                lists[j] = lay_apart(L, items[i + j], nodes[i + j], x, w[j], 1, &counts[j], &flo[j], &fhi[j]);
                dy[j] = css_extent(lists[j], counts[j], &r);
                bl[j] = css_baseline(lists[j], counts[j]);
                if (bl[j] > blmax) blmax = bl[j];
                if (dy[j] > rowh) rowh = dy[j];
                x += w[j] + step;
            }
        }
        for (j = 0; j < n; j++) { /* across: stretch (grid's and flex's default), start, end, center, baseline */
            const css_style *cs = nodes[i + j]->st ? nodes[i + j]->st : s;
            int al = cs->self ? cs->self - 1 : s->items;
            float h = dy[j];
            dy[j] = al == 2 ? rowh - h : al == 3 ? (rowh - h) / 2 : al == 4 ? blmax - bl[j] : 0;
        }
        if (s->items == 4) { /* baselines in line: the row as tall as its lowest item */
            for (j = 0; j < n; j++) {
                float r2;
                float hh = css_extent(lists[j], counts[j], &r2) + dy[j];
                if (hh > rowh) rowh = hh;
            }
        }
        if (rowh > d->ch) { /* taller than a page: the items one after the other */
            for (j = 0; j < n; j++) css_drop(L, lists[j], flo[j], fhi[j], items[i + j], nodes[i + j]);
        } else {
            if (i > 0) space_before(L, gapr);
            row_box(L, lists, counts, flo, fhi, dy, n, rowh, s->items == 0);
        }
        i += n;
    }
}

/* display: flex over text: its spans, and the text between them (blank text left out), as flex items: blocks of their own
 * (CSS blockifies them), a span's classes theirs */
APRESS_COLD static const apress_block *css_inline_items(apress_doc *d, const apress_inline *in, int line) {
    apress_block *head = NULL, *tail = NULL;
    while (in) {
        const void *sp = in->span;
        apress_inline *h = NULL, *t = NULL;
        apress_block *b;
        int blank = 1;
        const char *cls = in->cls;
        for (; in && in->span == sp; in = in->next) {
            apress_inline *c = (apress_inline *)apress_alloc(&d->A, sizeof *c);
            int q;
            if (!c) return head;
            *c = *in;
            c->next = NULL, c->style &= ~(ST_SPAN | (in->style & ST_SPAN && in->style & ST_PILL ? ST_PILL | ST_BOLD : 0)), c->cls = NULL, c->span = NULL; /* {.pill}: its class alone */
            for (q = 0; q < c->len && c->kind == IL_TEXT; q++) blank &= c->s[q] == ' ' || c->s[q] == '\n';
            blank &= c->kind == IL_TEXT;
            if (t) t->next = c;
            else h = c;
            t = c;
        }
        if ((blank && !sp) || !(b = (apress_block *)apress_alloc(&d->A, sizeof *b))) continue;
        b->kind = BK_PARA, b->line = line, b->in = h, b->lang = "span", b->cls = sp ? cls : NULL;
        if (tail) tail->next = b;
        else head = b;
        tail = b;
    }
    return head;
}

/* inline content in a style's font, size, colour, alignment and leading (mk: a list item's marker beside it) */
APRESS_COLD static void css_text(lctx *L, const apress_inline *in, const css_style *s, int line, apress_ivec *mk) {
    lay_inlines(L, in, s->size, s->color, css_role(s), s->align, css_lead(s), line, mk, 0, 0, NULL, 0, NULL);
}

/* ::: ... with classes, ::: div: a title line of a built-in kind kept as the first line */
APRESS_COLD static void css_title(lctx *L, const apress_block *b, css_node *n) {
    apress_doc *d = L->d;
    dargs A;
    if (b->kind != BK_DIV || b->sub == DV_DIV || !b->text || !b->len) return;
    div_args(b->text, b->len, &A);
    if (A.nrest > 0) {
        css_node *t = css_new(d, "p", NULL, NULL, n, NULL, 1, 1);
        if (!t) return;
        apress_css_style(d, t, 0);
        L->inode = t;
        css_text(L, plain_inline(d, A.rest, A.nrest, ST_BOLD), t->st, b->line, NULL);
    }
}

/* a list item: its marker (::marker: list-style-type, its colour and size) beside its first line, its blocks */
APRESS_COLD static void css_item(lctx *L, const apress_block *b, css_node *n, const css_style *s, int number) {
    apress_doc *d = L->d;
    const css_style *ms = apress_css_style(d, n, 1);
    apress_ivec mk;
    char num[24];
    const char *txt = NULL;
    int tl = 0;
    static const char *const BUL[4] = {"\xE2\x80\xA2", "\xE2\x97\xA6", "\xE2\x96\xAA", ""};
    memset(&mk, 0, sizeof mk);
    if (ms->content) txt = ms->content, tl = ms->contentl;
    else if (s->list >= 2 && s->list <= 4) txt = BUL[s->list - 2], tl = 3;
    else if (s->list >= 5) tl = snprintf(num, sizeof num, s->list == 6 ? "%02d." : s->list == 7 || s->list == 8 ? "%c." : "%d.",
                                         s->list == 7 ? 'a' + (number - 1) % 26 : s->list == 8 ? 'A' + (number - 1) % 26 : number), txt = num;
    if (tl > 0) {
        float mw = apress_measure(d, txt, tl, ms->size, css_role(ms));
        apress_text(d, &mk, L->x - mw - ms->size * 0.45f, 0, apress_strndup(&d->A, txt, (size_t)tl), tl, ms->size, ms->color, css_role(ms), ms->weight >= 600 ? IF_BOLD : 0);
    }
    L->inode = n;
    if (b->child && b->child->kind == BK_PARA) { /* the first paragraph: the item's own text */
        css_text(L, b->child->in, s, b->child->line, &mk);
        css_children(L, b->child->next, n);
    } else {
        css_text(L, NULL, s, b->line, &mk);
        css_children(L, b->child, n);
    }
    apress_iv_free(&mk);
}

/* a code block: its lines in the element's font, size and leading, the tokens in the colours the sheets give span.kw,
 * .fn, .str, .cm, .num, .punct inside it (else the theme's) */
APRESS_COLD static void css_pre(lctx *L, const apress_block *b, css_node *n, const css_style *s) {
    apress_doc *d = L->d;
    static const char *const CLS[7] = {NULL, " kw ", " str ", " cm ", " num ", " fn ", " punct "};
    const apress_theme *th = d->th;
    uint32_t colors[7];
    uint8_t flags[7];
    int k;
    for (k = 0; k < 7; k++) {
        css_node *t = k ? css_new(d, "span", CLS[k], NULL, n, NULL, 1, 1) : NULL;
        const css_style *ts = t ? apress_css_style(d, t, 0) : s;
        uint32_t def = k == TK_KEYWORD ? th->kw : k == TK_STRING ? th->str : k == TK_COMMENT ? th->com : k == TK_NUMBER ? th->num : k == TK_TYPE ? th->typ : s->color;
        colors[k] = !k || (ts->decl & CSSD_COLOR) ? ts->color : def;
        flags[k] = (uint8_t)((ts->weight >= 600 ? IF_BOLD : 0) | (ts->italic ? IF_ITALIC : 0));
    }
    L->code_colors = colors;
    L->code_flags = flags;
    L->code_size = s->size;
    L->code_lead = css_lead(s);
    L->code_role = css_role(s);
    code_block(L, b);
    L->code_colors = NULL;
}


/* R6: an element's horizontal padding and borders (none with box-sizing: border-box), and its margins (auto: 0) */
APRESS_COLD static float css_hx(const css_style *s, float cb, float *m) {
    int k;
    for (k = 0; k < 4; k++) m[k] = s->m[k].a ? 0 : CSS_LEN(s->m[k], cb);
    return s->bsz ? 0 : CSS_LEN(s->p[1], cb) + CSS_LEN(s->p[3], cb) + (s->bs[1] ? s->bw[1] : 0) + (s->bs[3] ? s->bw[3] : 0);
}

/* R6: the width an element takes laid out apart when nothing sets it: its content's (shrink to fit), at most max; the
 * pass leaves nothing behind */
APRESS_COLD static float css_fit(lctx *L, const apress_block *b, css_node *n, float max, float hx) {
    apress_doc *d = L->d;
    int cnt, flo, fhi, seq0 = L->heading_seq, fig0 = d->figures, eq0 = d->equations, nabs = d->nabs, cbi = L->cbf - 1;
    apress_abs *a0 = cbi >= 0 ? d->frames[cbi].abs : NULL; /* what it would put on its containing block: not kept */
    float r;
    apress_box **list = lay_apart(L, b, n, 0, max, 1, &cnt, &flo, &fhi);
    css_extent(list, cnt, &r);
    css_drop(L, list, flo, fhi, NULL, NULL);
    L->heading_seq = seq0, d->figures = fig0, d->equations = eq0, d->nabs = nabs;
    if (cbi >= 0) d->frames[cbi].abs = a0;
    return AP_MIN(r + hx + 0.5f, max);
}

/* R6: an element laid out apart at (x, w) as one list of items, its frames drawn; its height */
APRESS_COLD static float css_apart(lctx *L, const apress_block *b, css_node *n, float x, float w, apress_ivec *v, int *fns, int *nfns) {
    int cnt, flo, fhi;
    float h = 0;
    const apress_block *self0 = L->self;
    apress_box **list;
    L->self = b; /* laid out as a box of its own this time */
    list = lay_apart(L, b, n, x, w, 1, &cnt, &flo, &fhi);
    L->self = self0;
    flatten_into(L, list, cnt, flo, fhi, v, &h, fns, nfns, 0);
    free(list);
    return h;
}

/* R6: float: left | right. The element laid out apart at its width (width, else its content's, at most 0.85 of the room
 * beside the floats there), never broken, flush with that side of the column below the floats already there when no
 * room is left; the lines after it go beside it down to its bottom (its margins in) */
APRESS_COLD static void css_float(lctx *L, const apress_block *b, css_node *n, const css_style *s) {
    apress_doc *d = L->d;
    float m[4], hx, W, room, lft, rgt, h, x;
    int fns[64], nfns = 0, side = s->floatv;
    apress_ivec v;
    apress_box *bx;
    const apress_block *self0 = L->self;
    if (s->clear) clear_floats(L, s->clear);
    lft = float_room(L, 1, L->pending, NULL), rgt = float_room(L, 2, L->pending, NULL);
    if (L->w - lft - rgt < d->base * 6 || L->nfl >= 8) { /* no room beside those there: below them */
        clear_floats(L, 3);
        lft = rgt = 0;
    }
    room = L->w - lft - rgt;
    hx = css_hx(s, L->w, m);
    L->self = b;
    W = s->w.set && !s->w.a ? CSS_LEN(s->w, L->w) + hx : css_fit(L, b, n, room * 0.85f - m[1] - m[3], hx);
    L->self = self0;
    if (W > room - m[1] - m[3]) W = room - m[1] - m[3];
    if (W < d->base) W = d->base;
    x = side == 1 ? L->x + lft : L->x + L->w - rgt - (W + m[1] + m[3]);
    memset(&v, 0, sizeof v);
    h = css_apart(L, b, n, x, W + m[1] + m[3], &v, fns, &nfns);
    apress_iv_shift(&v, 0, 0, m[0]);
    bx = box_add(L, &v, 0, FB_KEEP_NEXT);
    box_fns(d, bx, fns, nfns);
    if (bx) bx->reach = m[0] + h;
    apress_iv_free(&v);
    L->fl[L->nfl].w = W + m[1] + m[3], L->fl[L->nfl].rem = m[0] + h + m[2], L->fl[L->nfl].side = side, L->fl[L->nfl].id = d->nabs++;
    L->nfl++;
}

/* R6: position: absolute. Out of the flow: laid out apart at its width (width; the containing block's less left and right;
 * else its content's), placed from the containing block's padding box (the nearest positioned element's frame, else the
 * page's content box) by left / right and top / bottom (bottom once its height is known), else where it would have been;
 * drawn over its containing block's ground under its content (z-index < 0) or over everything (z-index >= 0, in order) */
APRESS_COLD static void css_abs(lctx *L, const apress_block *b, css_node *n, const css_style *s) {
    apress_doc *d = L->d;
    apress_frame *cb = L->cbf ? &d->frames[L->cbf - 1] : NULL; /* (taken again after layout: the frames may move) */
    float bw[4] = {0, 0, 0, 0}, cbw, m[4], hx, W, h, sy = 0;
    int k, fns[64], nfns = 0, here = 0, lset = s->left.set && !s->left.a, rset = s->right.set && !s->right.a, cbi = L->cbf - 1;
    apress_ivec v;
    apress_abs *a;
    const apress_block *self0 = L->self;
    for (k = 0; cb && cb->cs && k < 4; k++) bw[k] = cb->cs->bs[k] ? cb->cs->bw[k] : 0;
    for (k = 0; cb && k < L->nframes; k++) here |= L->frames[k] == L->cbf - 1; /* its containing block laid out here: its flow known */
    cbw = cb ? cb->w - bw[1] - bw[3] : d->cw;
    hx = css_hx(s, cbw, m);
    L->self = b;
    if (s->w.set && !s->w.a) W = CSS_LEN(s->w, cbw) + hx;
    else if (lset && rset) W = cbw - CSS_LEN(s->left, cbw) - CSS_LEN(s->right, cbw) - m[1] - m[3];
    else W = css_fit(L, b, n, cbw - m[1] - m[3], hx);
    L->self = self0;
    if (W < d->base) W = d->base;
    memset(&v, 0, sizeof v);
    h = css_apart(L, b, n, 0, W + m[1] + m[3], &v, fns, &nfns);
    cb = cbi >= 0 ? &d->frames[cbi] : NULL;
    if (L->tr > 0) fade(v.p, v.n, 1 - L->tr); /* the opacity of the elements round it */
    if (!(a = (apress_abs *)apress_alloc(&d->A, sizeof *a)) || (v.n && !(a->items = (apress_item *)apress_alloc(&d->A, sizeof(apress_item) * (size_t)v.n)))) {
        apress_iv_free(&v);
        return;
    }
    if (v.n) memcpy(a->items, v.p, sizeof(apress_item) * (size_t)v.n);
    a->n = v.n, a->z = s->z, a->seq = d->nabs++;
    apress_iv_free(&v);
    if (here && cb->first >= 0) /* where it would have been: the height of its containing block so far */
        for (k = cb->first; k < box_count(L); k++) sy += box_at(L, k)->h + (k > cb->first ? box_at(L, k)->space : 0);
    a->x = lset ? bw[3] + CSS_LEN(s->left, cbw) : rset ? bw[3] + cbw - CSS_LEN(s->right, cbw) - (W + m[1] + m[3]) : here || !cb ? L->x - (cb ? cb->x : 0) : bw[3];
    if (s->top.set && !s->top.a) a->y = bw[0] + CSS_LEN(s->top, cb ? 0 : d->ch) + m[0], a->page = !cb;
    else if (s->bottom.set && !s->bottom.a) a->y = (cb ? 0 : d->ch) - CSS_LEN(s->bottom, cb ? 0 : d->ch) - m[2] - h, a->page = cb ? 2 : 1;
    else a->y = cb ? sy + L->pending + m[0] : m[0], a->page = 0;
    if (cb) a->next = cb->abs, cb->abs = a;
    else a->next = L->pabs, L->pabs = a;
    if (nfns) { /* its footnotes: called from the flow where it is */
        apress_box *bx = box_add(L, NULL, 0, FB_SPACER);
        box_fns(d, bx, fns, nfns);
    }
}

/* R6: the boxes of columns laid out apart (a column wide) shared out among N columns, band after band: a band balanced
 * (its columns of nearly one height, never after a heading) when it fits a page, else a page tall; each band one box of
 * the columns' items side by side, their frames cut where a column ends, column-rule between two that hold something */
APRESS_COLD static void mc_bands(lctx *L, apress_box **bx, int n, int flo, int fhi, int N, float cw, float gap, const css_style *s) {
    apress_doc *d = L->d;
    int *col = (int *)malloc(sizeof(int) * (size_t)(n + 1)), start = 0, i, j, f;
    float *pos = (float *)malloc(sizeof(float) * (size_t)(n + 1));
    if (!col || !pos) {
        free(col);
        free(pos);
        return;
    }
    while (start < n && !d->oom) {
        float total = 0, H, big = 0, bh = 0, colh[6];
        int end = start, iter, fns[64], nfns = 0, np = 0, pcap = 0, a0[6], a1[6];
        apress_ivec v;
        absplace *P = NULL;
        oclip *oc = (oclip *)malloc(sizeof(oclip) * (size_t)((fhi - flo) * N + 1));
        int stack[AP_MAX_NEST], ns = 0, noc = 0;
        if (!oc) break;
        for (i = start; i < n; i++) total += bx[i]->h + (i > start ? bx[i]->space : 0), big = AP_MAX(big, bx[i]->h);
        H = AP_MAX(total / (float)N, big);
        for (iter = 0; iter < 200; iter++) { /* the least height that holds them all in N columns (a page at most) */
            float y = 0, lim = AP_MIN(H, d->ch);
            int c = 0;
            for (i = start; i < n; i++) {
                float sp = y > 0 ? bx[i]->space : 0;
                int cut = i > start && !(bx[i]->flags & FB_NO_BREAK_BEFORE) && !(bx[i - 1]->flags & FB_KEEP_NEXT);
                if (y > 0 && y + sp + bx[i]->h > lim + 0.01f && cut) {
                    if (++c == N) break;
                    y = 0, sp = 0;
                }
                col[i] = c, pos[i] = y + sp, y += sp + bx[i]->h;
            }
            end = i;
            if (end == n || H >= d->ch) break;
            H += AP_MAX(0.5f, H * 0.02f);
        }
        if (end == start) end = start + 1, col[start] = 0, pos[start] = 0; /* never stall */
        memset(&v, 0, sizeof v);
        for (j = 0; j < N; j++) a0[j] = -1, a1[j] = -2, colh[j] = 0;
        for (i = start; i < end; i++) { /* R7: the columns' extents first: the frames go under the boxes' items */
            int c = col[i], k;
            apress_abs *a, *nx;
            if (a0[c] < 0) a0[c] = i;
            a1[c] = i;
            colh[c] = pos[i] + bx[i]->h;
            for (k = 0; k < bx[i]->nfns; k++) {
                int z;
                for (z = 0; z < nfns && fns[z] != bx[i]->fns[k]; z++) {}
                if (z == nfns && z < 64) fns[nfns++] = bx[i]->fns[k];
            }
            for (a = bx[i]->abs; a; a = nx) { /* elements on the page: to the band's box */
                nx = a->next;
                if (!a->page) a->y += pos[i];
                a->next = L->pabs, L->pabs = a;
            }
            bx[i]->abs = NULL;
            if (bx[i]->anchor || bx[i]->heading) { /* an anchor, a heading: a box of its own, kept with the band */
                apress_box *ab = box_add(L, NULL, 0, FB_KEEP_NEXT | FB_SPACER);
                if (ab) ab->anchor = bx[i]->anchor, ab->anchor_y = pos[i] + bx[i]->anchor_y, ab->heading = bx[i]->heading, ab->heading_text = bx[i]->heading_text;
            }
        }
        for (j = 0; j < N; j++) bh = AP_MAX(bh, colh[j]);
        for (f = flo; f < fhi; f++) { /* frames: the part of each in each column */
            apress_frame *fr = &d->frames[f];
            if (fr->kind < 0 || fr->first < 0 || fr->last < fr->first || fr->last >= n) continue;
            for (j = 0; j < N; j++) {
                int lo = AP_MAX(fr->first, a0[j]), hi = AP_MIN(fr->last, a1[j]);
                if (a0[j] < 0 || lo > hi) continue;
                clip_to(&v, stack, &ns, bx[lo]->frames, frame_rank(bx[lo], f), 8, j, oc, noc); /* R7: within those holding it there */
                frame_paint(d, &v, fr, L->x + (float)j * (cw + gap), pos[lo], pos[hi] + bx[hi]->h, lo == fr->first, hi == fr->last, &P, &np, &pcap);
                if (frame_clip(d, fr, L->x + (float)j * (cw + gap) + fr->x, pos[lo], pos[hi] + bx[hi]->h, lo == fr->first, hi == fr->last, &oc[noc].it))
                    oc[noc++].key = f * 8 + j;
            }
            if (fr->last < end) fr->kind = -1;
        }
        for (i = start; i < end; i++) { /* R7: then the items, over their frames' grounds (cards in columns keep their text) */
            int k, base;
            clip_to(&v, stack, &ns, bx[i]->frames, bx[i]->nframes, 8, col[i], oc, noc);
            base = v.n;
            for (k = 0; k < bx[i]->nitems; k++) {
                apress_item *it = apress_iv_add(&v, bx[i]->items[k].kind);
                if (it) *it = bx[i]->items[k];
            }
            apress_iv_shift(&v, base, L->x + (float)col[i] * (cw + gap), pos[i]);
        }
        clip_to(&v, stack, &ns, NULL, 0, 8, 0, oc, noc);
        free(oc);
        abs_over(d, &v, P, np);
        free(P);
        for (j = 1; s->crs && s->crw > 0 && j < N; j++) /* column-rule: in the middle of the gap, between two columns that hold something */
            if (a0[j - 1] >= 0 && a0[j] >= 0) {
                float gx = L->x + (float)j * (cw + gap) - gap / 2;
                apress_item *ln = apress_add_line(&v, gx, 0, gx, bh, s->crw, s->crc);
                if (ln && s->crs > 1) ln->b = s->crs == 2 ? s->crw * 3 : 0.01f, ln->c = s->crs == 2 ? s->crw * 2 : s->crw * 1.6f, ln->flags = s->crs == 3 ? IF_ROUND : 0;
            }
        box_fns(d, box_add(L, &v, bh, 0), fns, nfns);
        apress_iv_free(&v);
        start = end;
    }
    free(col);
    free(pos);
}

/* R6: multi-column layout: column-count and / or column-width give N columns (1 - 6) of (W - (N - 1) gap) / N, column-gap
 * (normal: 1em) between them; the content laid out a column wide and shared out by mc_bands; a child of column-span: all
 * across the columns, those before it ended above it */
APRESS_COLD static void css_multicol(lctx *L, const apress_block *b, css_node *n, const css_style *s) {
    apress_doc *d = L->d;
    float W = L->w, gap = s->gapc.set && !s->gapc.a ? CSS_LEN(s->gapc, W) : s->size, cw;
    int N = s->ncols, count = 0, idx = 0, open = 0, flo = 0, start0 = L->list_start;
    const apress_block *c;
    const css_node *prev = NULL;
    lctx C;
    if (s->colw.set && !s->colw.a) {
        float want = CSS_LEN(s->colw, W);
        int nw = want > 0 ? (int)((W + gap) / (want + gap)) : 1;
        nw = nw < 1 ? 1 : nw;
        N = N > 0 ? AP_MIN(N, nw) : nw;
    }
    N = N < 1 ? 1 : N > 6 ? 6 : N;
    cw = (W - gap * (float)(N - 1)) / (float)N;
    if (b->kind == BK_DIV) css_title(L, b, n);
    if (b->kind == BK_LIST) L->list_start = b->ordered && b->start ? b->start : 1;
    memset(&C, 0, sizeof C);
    for (c = b->kind == BK_PARA ? b : b->child; c; c = b->kind == BK_PARA ? NULL : c->next) count += c->kind != BK_PAGEBREAK && !(c->kind == BK_DIV && c->sub == DV_STYLE);
    for (c = b->kind == BK_PARA ? b : b->child; c && !d->oom; c = b->kind == BK_PARA ? NULL : c->next) {
        css_node *cn = NULL;
        const css_style *cs = NULL;
        if (c->kind == BK_PAGEBREAK || (c->kind == BK_DIV && c->sub == DV_STYLE)) continue;
        if (b->kind != BK_PARA) {
            if (!(cn = css_new(d, css_tag(c), c->cls, c->css_id ? c->css_id : c->kind == BK_HEADING ? c->id : NULL, n, prev, ++idx, count))) break;
            prev = cn;
            cs = apress_css_style(d, cn, 0);
        }
        if (cs && cs->span) { /* across all columns: those before it ended first */
            if (open) {
                L->heading_seq = C.heading_seq;
                mc_bands(L, C.out, C.nout, flo, d->nframes, N, cw, gap, s);
                free(C.out);
                open = 0;
            }
            css_element(L, c, cn);
            continue;
        }
        if (!open) { /* a list of boxes a column wide, as lay_apart's */
            C = *L;
            C.x = 0, C.w = cw, C.cout = 16, C.nout = 0, C.nframes = 0, C.pending = C.neg = 0, C.page_before = 0, C.in_columns = 1;
            C.tr = 0, C.nfl = 0, C.pabs = NULL;
            if (!(C.out = (apress_box **)malloc(sizeof(apress_box *) * 16))) return;
            flo = d->nframes;
            open = 1;
        }
        if (b->kind == BK_PARA) css_text(&C, css_pseudo(d, n, b->in), s, b->line, NULL);
        else css_element(&C, c, cn);
    }
    if (open) {
        L->heading_seq = C.heading_seq;
        if (C.pabs) box_add(&C, NULL, 0, FB_SPACER);
        mc_bands(L, C.out, C.nout, flo, d->nframes, N, cw, gap, s);
        free(C.out);
    }
    L->list_start = start0;
}

/* an element's box: margins (collapsing as space before the next), page breaks and named pages, the border and padding
 * round its content, its ground; the content by kind */
APRESS_COLD static void css_box(lctx *L, const apress_block *b, css_node *n, const css_style *s) {
    apress_doc *d = L->d;
    float cb = L->w, m[4], bw[4], p[4], W, x, x0 = L->x, w0 = L->w, size0 = L->size, lead0 = L->lead, hmin = 0, target, hx, tr0 = L->tr;
    uint32_t color0 = L->color;
    int align0 = L->align, i, f = -1, first_box, keep = s->binside, cbf0 = L->cbf, id0 = d->nabs, multi, bfc;
    const char *page0 = L->pname;
    css_node *inode0 = L->inode;
    /* R6: columns; a block formatting context of its own (beside floats, never under them; its own floats within it) */
    multi = (s->ncols > 1 || (s->colw.set && !s->colw.a)) && (b->kind == BK_DIV || b->kind == BK_QUOTE || b->kind == BK_LIST || b->kind == BK_PARA);
    bfc = s->overflow || s->display == CD_FLEX || s->display == CD_GRID || multi || b->kind == BK_TABLE || b->kind == BK_CODE || b->kind == BK_MATH ||
          (b->kind == BK_DIV && (b->sub == DV_SVG || b->sub == DV_CHART || b->sub == DV_FIGURE));
    if (s->clear) clear_floats(L, s->clear); /* R6: clear: below the floats of its side(s) */
    if (L->nfl && bfc) {
        float fl = float_room(L, 1, L->pending, NULL), fr = float_room(L, 2, L->pending, NULL);
        if (L->w - fl - fr >= d->base * 4) L->x += fl, L->w -= fl + fr, cb = L->w;
    }
    if (s->opacity < 1) L->tr = 1 - (1 - L->tr) * s->opacity; /* R6: opacity: the element and all it holds */
    for (i = 0; i < 4; i++) m[i] = s->m[i].a ? 0 : CSS_LEN(s->m[i], cb), bw[i] = s->bs[i] ? s->bw[i] : 0, p[i] = CSS_LEN(s->p[i], cb);
    if (s->page && (!L->pname || strcmp(s->page, L->pname))) { /* a named page: a page of its own, its own margins */
        float pm[4];
        L->page_before = 1;
        L->pname = s->page;
        if (!apress_css_page_margins(d, s->page, pm)) L->x = 0, L->w = cb = d->pw - pm[1] - pm[3];
        else L->x = 0, L->w = cb = d->cw;
        x0 = L->x;
    }
    if (s->bbefore) L->page_before = 1;
    hx = s->bsz ? 0 : p[1] + p[3] + bw[1] + bw[3]; /* content-box: the padding and the border besides */
    W = s->w.set && !s->w.a ? CSS_LEN(s->w, cb) + hx : cb - m[1] - m[3];
    if (s->maxw.set && !s->maxw.a && W > CSS_LEN(s->maxw, cb) + hx) W = CSS_LEN(s->maxw, cb) + hx;
    if (W < d->base) W = d->base;
    x = L->x + (s->m[1].a && s->m[3].a ? (cb - W) / 2 : s->m[3].a && s->w.set ? cb - W - m[1] : m[3]);
    if (s->pos == 1) x += s->left.set ? CSS_LEN(s->left, cb) : -CSS_LEN(s->right, cb); /* position: relative */
    target = s->h.set && !s->h.a ? CSS_LEN(s->h, 0) : 0;
    if (s->minh.set && CSS_LEN(s->minh, 0) > target) target = CSS_LEN(s->minh, 0);
    if (target > 0 && !s->bsz) target += p[0] + p[2] + bw[0] + bw[2];
    space_before(L, m[0]);
    if ((s->bg & 255) || s->grad || bw[0] + bw[1] + bw[2] + bw[3] > 0 || keep || s->shadow || s->bgimg || s->pos || b->href || s->overflow) {
        L->href = b->href;
        f = frame_open(L, FR_CSS, x, W, 0, 0, 0, 0, 0, keep);
        L->href = NULL;
        if (f >= 0) {
            d->frames[f].cs = s;
            if (s->pos) L->cbf = f + 1; /* R6: positioned: the containing block of position: absolute inside it */
        }
    }
    if (b->css_id && b->kind != BK_HEADING) anchor_box(L, b->css_id, 0); /* R7: its #id an anchor at its top */
    first_box = box_count(L);
    if (bw[0] + p[0] > 0) spacer(L, bw[0] + p[0], FB_KEEP_NEXT);
    L->x = x + bw[3] + p[3];
    L->w = W - bw[1] - bw[3] - p[1] - p[3];
    if (L->w < d->base) L->w = d->base;
    L->size = s->size, L->color = s->color, L->lead = css_lead(s), L->align = s->align;
    {
        L->inode = n;
        if (multi) css_multicol(L, b, n, s); /* R6: in columns */
        else if (b->kind == BK_PARA) css_text(L, css_pseudo(d, n, b->in), s, b->line, NULL);
        else if (b->kind == BK_HEADING) {
            int t = L->heading_seq < d->ntoc ? L->heading_seq : -1;
            const apress_toc_entry *te = NULL;
            if (t >= 0 && d->toc[t].id == b->id) te = &d->toc[t], L->heading_seq++;
            lay_inlines(L, css_pseudo(d, n, b->in), s->size, s->color, css_role(s), s->align, css_lead(s), b->line, NULL, 0, 0, b->id, b->level,
                        te ? te->title : heading_plain(d, b));
        } else if (b->kind == BK_LIST) {
            int start0 = L->list_start;
            L->list_start = b->ordered && b->start ? b->start : 1;
            css_children(L, b->child, n);
            L->list_start = start0;
        } else if (b->kind == BK_ITEM)
            css_item(L, b, n, s, L->list_start + n->index - 1);
        else if (b->kind == BK_CODE)
            css_pre(L, b, n, s);
        else if (b->kind == BK_TABLE)
            table_block(L, b, n, s);
        else if (b->kind == BK_MATH)
            math_block(L, b);
        else if (b->kind == BK_DIV && (b->sub == DV_SVG || b->sub == DV_CHART || b->sub == DV_FIGURE)) { /* drawn as ever, in the box */
            apress_block one = *b;
            const css_style *cs0 = d->svg_cs;
            one.next = NULL;
            d->svg_cs = s; /* a drawing's var(--x) and currentColor: its element's */
            lay_builtin(L, &one);
            d->svg_cs = cs0;
        }
        else if (b->kind == BK_DIV || b->kind == BK_QUOTE) {
            const apress_block *c = b->child;
            css_title(L, b, n);
            if (c && c->kind == BK_PARA && !c->next && !c->cls && b->kind == BK_DIV && strcmp(n->tag, "body")) {
                if (s->display == CD_FLEX && !s->flexdir) css_flexgrid(L, css_inline_items(d, c->in, c->line), n, s, 0); /* its spans: flex items */
                else if (!(c->in && !c->in->next && c->in->kind == IL_TEXT && c->in->len == 0)) /* a div of one paragraph: its text its own (HTML's <div>text</div>) */
                    css_text(L, css_pseudo(d, n, c->in), s, c->line, NULL);
            } else if (s->display == CD_FLEX || s->display == CD_GRID)
                css_flexgrid(L, c, n, s, target > 0 ? target - p[0] - p[2] - bw[0] - bw[2] : 0);
            else
                css_children(L, c, n);
        }
    }
    if (target > 0) { /* height, min-height: the box made as tall */
        float h = 0;
        int k;
        for (k = first_box; k < box_count(L); k++) h += box_at(L, k)->h + (k > first_box ? box_at(L, k)->space : 0);
        hmin = target - h - (box_count(L) > first_box ? L->pending : 0) - (bw[2] + p[2]); /* R6: the last child's bottom margin inside the height */
        if (hmin > 0.01f) spacer(L, hmin, FB_NO_BREAK_BEFORE);
    }
    if (bfc && L->nfl) { /* R6: its own floats inside it: it reaches below them */
        float rem = 0;
        int k;
        for (k = 0; k < L->nfl; k++)
            if (L->fl[k].id >= id0 && L->fl[k].rem > rem) rem = L->fl[k].rem;
        if (rem > 0.01f) spacer(L, rem, FB_NO_BREAK_BEFORE);
    }
    if (bw[2] + p[2] > 0) spacer(L, bw[2] + p[2], FB_NO_BREAK_BEFORE);
    if (s->pos == 1) { /* position: relative: its boxes painted lower (top) or higher (bottom); its ground in css_frame_draw */
        int k;
        for (k = first_box; k < box_count(L); k++) {
            apress_box *bx = box_at(L, k);
            apress_ivec iv;
            memset(&iv, 0, sizeof iv);
            iv.p = bx->items, iv.n = bx->nitems;
            apress_iv_shift(&iv, 0, 0, css_dy(s));
        }
    }
    if (box_count(L) > first_box) {
        apress_box *last = box_at(L, box_count(L) - 1);
        if (s->bafter == 1 || b->kind == BK_HEADING) last->flags |= FB_KEEP_NEXT;
    }
    frame_close(L, f);
    if (f >= 0) { /* R6: its position: absolute elements set from its bottom, now that its height is known */
        apress_abs *a;
        for (a = d->frames[f].abs; a; a = a->next)
            if (a->page == 2) a->y += d->frames[f].total - bw[2], a->page = 0;
    }
    L->x = x0, L->w = w0, L->size = size0, L->lead = lead0, L->color = color0, L->align = align0, L->inode = inode0, L->tr = tr0, L->cbf = cbf0;
    if (s->bafter == 2) L->page_before = 1;
    if (L->pname != page0) { /* back to the page before: a new page */
        L->pname = page0;
        L->page_before = 1;
        L->x = x0, L->w = w0;
    }
    space_before(L, m[2]);
}

/* an element: a built-in ::: kind without classes keeps its own look (its blocks styled); every other is a CSS box */
APRESS_COLD static void css_element(lctx *L, const apress_block *b, css_node *n) {
    apress_doc *d = L->d;
    const css_style *s = apress_css_style(d, n, 0);
    int builtin = b->kind == BK_TOC || b->kind == BK_IMAGE || (b->kind == BK_DIV && b->sub != DV_DIV && b->sub != DV_STYLE &&
                                                                (!b->cls || b->sub == DV_SVG || b->sub == DV_CHART || b->sub == DV_COVER || b->sub == DV_FIGURE));
    if (s->display == CD_NONE) return;
    if (b != L->self && b->kind != BK_TOC && !(b->kind == BK_DIV && b->sub == DV_COVER)) { /* R6: out of the flow */
        if (s->pos == 2) {
            css_abs(L, b, n, s);
            return;
        }
        if (s->floatv) {
            css_float(L, b, n, s);
            return;
        }
    }
    if (builtin) {
        apress_block one = *b;
        css_node *keep = L->node, *inode0 = L->inode;
        float size0 = L->size;
        uint32_t c0 = L->color;
        one.next = NULL;
        L->node = n;
        L->inode = NULL; /* its own titles in its own look */
        L->color = s->color;
        if (b->kind == BK_DIV && (b->sub == DV_SVG || b->sub == DV_CHART || b->sub == DV_FIGURE)) { /* in its box: margins and all */
            css_box(L, b, n, s);
        } else
            lay_builtin(L, &one);
        L->node = keep;
        L->inode = inode0;
        L->size = size0;
        L->color = c0;
        return;
    }
    css_box(L, b, n, s);
}

/* the whole book as CSS boxes: html, body, its blocks */
APRESS_COLD static void css_layout(lctx *L) {
    apress_doc *d = L->d;
    css_node *html = css_new(d, "html", NULL, NULL, NULL, NULL, 1, 1), *body;
    const css_style *hs, *bs;
    if (!html) return;
    hs = apress_css_style(d, html, 0);
    body = css_new(d, "body", NULL, NULL, html, NULL, 1, 1);
    if (!body) return;
    bs = apress_css_style(d, body, 0);
    if (hs->nosynth || bs->nosynth) d->nosynth = 1; /* font-synthesis: none on the root: no stroke of synthetic bold */
    L->size = bs->size, L->color = bs->color, L->lead = css_lead(bs), L->align = bs->align;
    L->node = body;
    {
        apress_block bb; /* the body: a block of all the book's */
        memset(&bb, 0, sizeof bb);
        bb.kind = BK_DIV, bb.sub = DV_DIV, bb.lang = "body", bb.child = d->src.blocks;
        css_box(L, &bb, body, bs);
    }
}

/* ---------------------------------------------------------------- the contents, before layout */

/* the contents' entries: the headings in order; over: the title of the first of them (a banner's toc_tag · toc_title) */
APRESS_COLD static void collect_headings(apress_doc *d, const apress_block *b, int *counters, int minlev, int depth, const char *over) {
    if (depth > 8) return;
    for (; b; b = b->next) {
        if (b->kind == BK_HEADING && b->level <= 3 && b->level - minlev + 1 <= d->toc_depth && !b->notoc) { /* {.notoc}: set, not listed */
            const char *plain = over ? over : heading_plain(d, b), *title = plain; /* whole: the contents and the outline keep it all */
            int lv = b->level - minlev + 1, k;
            apress_toc_entry *e;
            if (lv < 1) lv = 1;
            if (d->src.meta.number_headings == 1) {
                char num[64];
                int m = 0;
                size_t pl = strlen(plain);
                char *t;
                counters[lv - 1]++;
                for (k = lv; k < 4; k++) counters[k] = 0;
                for (k = 0; k < lv; k++) m += snprintf(num + m, sizeof num - (size_t)m, k ? ".%d" : "%d", counters[k]);
                if ((t = (char *)apress_alloc(&d->A, pl + (size_t)m + 2)) != NULL) {
                    memcpy(t, num, (size_t)m);
                    t[m] = ' ';
                    memcpy(t + m + 1, plain, pl + 1);
                    title = t;
                }
            }
            if (d->ntoc == d->ctoc) {
                int nc = d->ctoc ? d->ctoc * 2 : 32;
                apress_toc_entry *t = (apress_toc_entry *)realloc(d->toc, sizeof(apress_toc_entry) * (size_t)nc);
                int *tb = (int *)realloc(d->toc_box, sizeof(int) * (size_t)nc);
                if (t) d->toc = t;
                if (tb) d->toc_box = tb;
                if (!t || !tb) return;
                d->ctoc = nc;
            }
            e = &d->toc[d->ntoc];
            d->toc_box[d->ntoc] = -1;
            d->ntoc++;
            e->level = lv;
            e->title = title;
            e->id = b->id;
            e->page = 0;
            e->y = 0;
            over = NULL;
        }
        if (b->kind == BK_DIV && b->sub == DV_BANNER) { /* toc_tag="第 1 章" toc_title="期权的本质": its entry, the running header apart */
            dargs A;
            char t[512];
            int n;
            div_args(b->text, b->len, &A);
            if (A.v[DA_TOCTAG] || A.v[DA_TOCTITLE]) {
                const apress_block *h = b->child;
                while (h && h->kind != BK_HEADING) h = h->next;
                n = snprintf(t, sizeof t, "%.*s%s%s", A.n[DA_TOCTAG], A.v[DA_TOCTAG] ? A.v[DA_TOCTAG] : "", A.v[DA_TOCTAG] ? " \xC2\xB7 " : "",
                             A.v[DA_TOCTITLE] ? "" : (h ? heading_plain(d, h) : ""));
                if (A.v[DA_TOCTITLE] && n >= 0 && n < (int)sizeof t) n += snprintf(t + n, sizeof t - (size_t)n, "%.*s", A.n[DA_TOCTITLE], A.v[DA_TOCTITLE]);
                if (n > 0 && n < (int)sizeof t) {
                    collect_headings(d, b->child, counters, minlev, depth + 1, apress_strndup(&d->A, t, (size_t)n));
                    continue;
                }
            }
        }
        if (b->kind == BK_QUOTE || (b->kind == BK_DIV && b->sub != DV_COVER && b->sub != DV_SVG && b->sub != DV_CHART))
            collect_headings(d, b->child, counters, minlev, depth + 1, NULL);
    }
}

APRESS_COLD static int min_level(const apress_block *b, int depth) {
    int m = 9;
    if (depth > 8) return m;
    for (; b; b = b->next) {
        if (b->kind == BK_HEADING && b->level < m) m = b->level;
        if (b->kind == BK_QUOTE || b->kind == BK_DIV) {
            int c = min_level(b->child, depth + 1);
            if (c < m) m = c;
        }
    }
    return m;
}

/* ---------------------------------------------------------------- pagination */

APRESS_COLD static int page_new(apress_doc *d) {
    if (d->npages == d->cpages) {
        int nc = d->cpages ? d->cpages * 2 : 16;
        apress_page *p = (apress_page *)realloc(d->pages, sizeof(apress_page) * (size_t)nc);
        if (!p) {
            d->oom = 1;
            return -1;
        }
        d->pages = p;
        d->cpages = nc;
    }
    memset(&d->pages[d->npages], 0, sizeof(apress_page));
    return d->npages++;
}

typedef struct pl_vec {
    apress_place *p;
    int n, cap;
} pl_vec;

APRESS_COLD static void pl_add(pl_vec *v, apress_box *b, float x, float y) {
    if (v->n == v->cap) {
        int nc = v->cap ? v->cap * 2 : 64;
        apress_place *p = (apress_place *)realloc(v->p, sizeof(apress_place) * (size_t)nc);
        if (!p) return;
        v->p = p;
        v->cap = nc;
    }
    v->p[v->n].box = b;
    v->p[v->n].x = x;
    v->p[v->n].y = y;
    v->n++;
}

APRESS_COLD static int in_frame(const apress_box *b, int f) {
    int i;
    for (i = 0; i < b->nframes; i++)
        if (b->frames[i] == f) return 1;
    return 0;
}

/* the height of the footnotes of a box that are not on the page yet */
/* the room a box's footnotes take: those not on the page yet (on) nor on a page before (placed) */
APRESS_COLD static float notes_height(apress_doc *d, const apress_box *b, const int *on, int non, const int *placed, int any) {
    float h = 0;
    int i, k;
    for (i = 0; i < b->nfns; i++) {
        int n = b->fns[i], dup = 0;
        for (k = 0; k < non; k++)
            if (on[k] == n) dup = 1;
        for (k = 0; k < i; k++)
            if (b->fns[k] == n) dup = 1;
        if (!dup && n >= 1 && n <= d->nfnbox && !placed[n] && d->fnbox[n - 1]) h += d->fnbox[n - 1]->h;
    }
    if (h > 0 && !any) h += d->base * 1.2f; /* the separator */
    return h;
}

APRESS_COLD static void paginate(apress_doc *d) {
    int i = 0;
    float top = d->mt, limit = d->ph - d->mb;
    int *notes = (int *)malloc(sizeof(int) * (size_t)(d->nfnbox + 1)), nnotes;
    int *placed_notes = (int *)calloc((size_t)(d->nfnbox + 1), sizeof(int));
    int *pos_notes = NULL, pcap = 0; /* the count of notes after each placement of a page: one buffer for all */
    if (!notes || !placed_notes) {
        free(notes);
        free(placed_notes);
        d->oom = 1;
        return;
    }
    while (i < d->nboxes && !d->oom) {
        pl_vec pv;
        int pg, start = i, k, hard = 0;
        float y = top, notes_h = 0, pml = d->ml, pm[4];
        const char *pn = d->boxes[i]->pname; /* the page's name (CSS page:): its own margins */
        memset(&pv, 0, sizeof pv);
        pg = page_new(d);
        if (pg < 0) break;
        top = d->mt, limit = d->ph - d->mb;
        pm[0] = d->mt, pm[1] = d->mr, pm[2] = d->mb, pm[3] = d->ml; /* R6: the page's own margins: :first, :left, :right */
        if (d->css && !apress_css_page_margins_at(d, pn, pg, pm)) top = pm[0], limit = d->ph - pm[2], pml = pm[3];
        y = top;
        d->pages[pg].pname = pn;
        if (d->boxes[i]->flags & FB_COVER) {
            pl_add(&pv, d->boxes[i], 0, 0);
            d->pages[pg].cover = 1;
            d->pages[pg].pl = (apress_place *)apress_alloc(&d->A, sizeof(apress_place));
            if (d->pages[pg].pl) {
                d->pages[pg].pl[0] = pv.p[0];
                d->pages[pg].npl = 1;
            }
            free(pv.p);
            i++;
            continue;
        }
        nnotes = 0;
        /* a table continued: its header again */
        if (d->boxes[i]->repeat && i > 0 && d->boxes[i - 1] != d->boxes[i]->repeat) {
            pl_add(&pv, d->boxes[i]->repeat, 0, y);
            y += d->boxes[i]->repeat->h;
        }
        /* frames continued from the page before: their padding again */
        for (k = 0; k < d->boxes[i]->nframes; k++) {
            apress_frame *f = &d->frames[d->boxes[i]->frames[k]];
            if (f->kind >= 0 && f->first < i) y += f->pad;
        }
        while (i < d->nboxes) {
            apress_box *b = d->boxes[i];
            float sp = i == start ? 0 : b->space, need, nh, reserve = 0;
            if (((b->flags & FB_PAGE_BEFORE) || (b->pname != pn && (!b->pname || !pn || strcmp(b->pname, pn)))) && i > start) {
                hard = 1; /* a break asked for, or another named page */
                break;
            }
            if (b->flags & FB_COVER) {
                hard = 1;
                break;
            }
            /* a frame that fits on a page starts on a new one rather than split */
            if (i > start)
                for (k = 0; k < b->nframes; k++) {
                    apress_frame *f = &d->frames[b->frames[k]];
                    if (f->kind >= 0 && f->keep && f->first == i && y + sp + f->total > limit - notes_h && f->total <= limit - top) {
                        hard = 2;
                        break;
                    }
                }
            if (hard == 2) {
                hard = 0;
                break;
            }
            for (k = 0; k < b->nframes; k++) {
                apress_frame *f = &d->frames[b->frames[k]];
                if (f->kind >= 0 && f->last > i) reserve += f->pad * 0.5f;
            }
            nh = notes_height(d, b, notes, nnotes, placed_notes, nnotes > 0);
            need = sp + b->h;
            /* R6: a float reaches below its box; R7: a box of nothing (a height made up, padding) half a point over: kept (no blank page after a full-bleed one) */
            if (y + AP_MAX(need, sp + b->reach) + reserve > limit - notes_h - nh + ((b->flags & FB_SPACER) && !b->nitems ? 0.5f : 0.01f) && i > start) break;
            pl_add(&pv, b, 0, y + sp);
            if (pv.n > pcap) {
                int *np = (int *)realloc(pos_notes, sizeof(int) * (size_t)(pv.cap + 1));
                if (!np) {
                    d->oom = 1;
                    pv.n--;
                    break;
                }
                pos_notes = np;
                pcap = pv.cap + 1;
            }
            y += need;
            notes_h += nh;
            {
                int q, z;
                for (q = 0; q < b->nfns; q++) {
                    int dup = 0;
                    for (z = 0; z < nnotes; z++)
                        if (notes[z] == b->fns[q]) dup = 1;
                    if (!dup && b->fns[q] >= 1 && b->fns[q] <= d->nfnbox && !placed_notes[b->fns[q]]) notes[nnotes++] = b->fns[q];
                }
            }
            pos_notes[pv.n - 1] = nnotes;
            i++;
            if (b->flags & FB_PAGE_AFTER) {
                hard = 1;
                break;
            }
        }
        /* keep rules: move the break back over glued boxes (never emptying the page) */
        if (!hard && i < d->nboxes && i > start) {
            int j = i, first_placed = pv.n - (i - start);
            while (j > start + 1 && ((d->boxes[j]->flags & FB_NO_BREAK_BEFORE) || (d->boxes[j - 1]->flags & FB_KEEP_NEXT))) j--;
            if (j > start + 1 || (j == start + 1 && !((d->boxes[j]->flags & FB_NO_BREAK_BEFORE) || (d->boxes[j - 1]->flags & FB_KEEP_NEXT)))) {
                int drop = i - j;
                pv.n -= drop;
                i = j;
                nnotes = pv.n > first_placed ? pos_notes[pv.n - 1] : (pv.n > 0 && first_placed > 0 ? 0 : nnotes);
                if (pv.n <= first_placed) nnotes = 0;
            }
        }
        /* the footnotes of the page, at its bottom */
        {
            float fy = limit;
            int q;
            for (q = 0; q < nnotes; q++) fy -= d->fnbox[notes[q] - 1]->h;
            if (nnotes) {
                apress_item *sep = (apress_item *)apress_alloc(&d->A, sizeof(apress_item));
                if (sep) {
                    sep->kind = IT_LINE;
                    sep->x = d->ml;
                    sep->w = d->ml + d->cw * 0.3f;
                    sep->y = sep->h = fy - d->base * 0.6f;
                    sep->a = 0.5f;
                    sep->stroke = d->th->line;
                    d->pages[pg].over = sep;
                    d->pages[pg].nover = 1;
                }
            }
            for (q = 0; q < nnotes; q++) {
                pl_add(&pv, d->fnbox[notes[q] - 1], 0, fy);
                fy += d->fnbox[notes[q] - 1]->h;
                placed_notes[notes[q]] = 1;
            }
        }
        d->pages[pg].pl = (apress_place *)apress_alloc(&d->A, sizeof(apress_place) * (size_t)(pv.n ? pv.n : 1));
        if (d->pages[pg].pl) {
            int q;
            for (q = 0; q < pv.n; q++) {
                d->pages[pg].pl[q] = pv.p[q];
                d->pages[pg].pl[q].x = pv.p[q].box->flags & FB_COVER ? 0 : pml;
            }
            d->pages[pg].npl = pv.n;
        }
        free(pv.p);
        if (i == start) i++; /* never stall */
    }
    free(pos_notes);
    free(notes);
    free(placed_notes);
}

/* the @page margin boxes of page pg (top-left ... bottom-right): their text (counter(page), counter(pages)), font,
 * colour, padding, borders and vertical-align; the left and right boxes of a row share its width by their text's (CSS
 * Paged Media), a centre box sits in the middle. Without v: 1 when the sheets give the default page any box */
APRESS_COLD static int css_page_boxes(apress_doc *d, int pg, apress_ivec *v, int total) {
    const char *name = v ? d->pages[pg].pname : NULL;
    float pm[4], cw, mid;
    char text[256];
    int k, any = 0, has[6];
    css_style st;
    pm[0] = d->mt, pm[1] = d->mr, pm[2] = d->mb, pm[3] = d->ml;
    if (v) apress_css_page_margins_at(d, name, pg, pm); /* R6: the page's own (:left, :right) */
    cw = d->pw - pm[1] - pm[3];
    for (k = 0; k < 6; k++) any |= has[k] = apress_css_page_box(d, name, k, pg + 1, total, text, (int)sizeof text, &st);
    if (!v) return any;
    for (k = 0; k < 6; k++) {
        float fa, fd, y0, y1, base, w, x0, x1, pad[4];
        int col = k % 3, row = k / 3, i;
        if (!has[k] || !apress_css_page_box(d, name, k, pg + 1, total, text, (int)sizeof text, &st)) continue;
        css_edges(&st, 0, pad);
        w = apress_measure(d, text, (int)strlen(text), st.size, css_role(&st));
        mid = has[row * 3 + 1] ? 0 : 1; /* without a centre box the two sides meet halfway */
        x0 = col == 0 ? pm[3] : col == 1 ? pm[3] + (cw - w) / 2 - pad[3] : mid ? pm[3] + cw / 2 : d->pw - pm[1] - w - pad[1] - pad[3];
        x1 = col == 0 ? (mid ? pm[3] + cw / 2 : pm[3] + w + pad[1] + pad[3]) : col == 1 ? x0 + w + pad[1] + pad[3] : d->pw - pm[1];
        if (col == 0 && !has[row * 3 + 2] && mid) x1 = d->pw - pm[1]; /* alone in its row: the whole width */
        if (col == 2 && !has[row * 3] && mid) x0 = pm[3];
        y0 = row ? d->ph - pm[2] + CSS_LEN(st.m[0], 0) : CSS_LEN(st.m[0], 0);
        y1 = row ? d->ph - CSS_LEN(st.m[2], 0) : pm[0] - CSS_LEN(st.m[2], 0);
        apress_font_extent(d, css_role(&st), st.size, &fa, &fd);
        base = st.valign == 3 ? y1 - pad[2] - fd : st.valign == 1 ? y0 + pad[0] + fa : (y0 + y1 + fa - fd) / 2;
        for (i = 0; i < 4; i++) /* the borders round its text */
            if (st.bs[i] && st.bw[i] > 0) side_line(v, i, x0, base - fa - pad[0], x1 - x0, fa + fd + pad[0] + pad[2], st.bw[i], st.bc[i], st.bs[i]);
        if (text[0])
            apress_text(d, v, col == 2 ? x1 - pad[1] - w : x0 + pad[3], base, apress_strndup(&d->A, text, strlen(text)), (int)strlen(text), st.size, st.color,
                        css_role(&st), st.weight >= 600 ? IF_BOLD : 0);
    }
    return 1;
}

/* frames behind their boxes, page by page; the page colour; headers and footers */
APRESS_COLD static void decorate(apress_doc *d) {
    int pg, total = d->npages;
    const char *chapter = NULL;
    const apress_meta *m = &d->src.meta;
    /* R7: a sheet's @page makes the page its own: the built-in header and footer only when the frontmatter asks for them */
    int own = apress_css_has_page(d);
    const char *hdr = m->header ? m->header : own ? NULL : "{title}|{chapter}", *ftr = m->footer ? m->footer : own ? NULL : "{page} / {pages}";
    int *fl = NULL, fcap = 0; /* the frames of a page, in order */
    absplace *P = NULL; /* R6: positioned elements of z-index >= 0 of a page */
    int np = 0, pcap = 0;
    oclip *oc = NULL; /* R7: the overflow: hidden frames' clips of a page */
    int noc, occap = 0, stack[AP_MAX_NEST], ns;
    int boxes = d->css && css_page_boxes(d, 0, NULL, total); /* the sheets' @page margin boxes in place of the header and footer */
    for (pg = 0; pg < d->npages; pg++) {
        apress_page *p = &d->pages[pg];
        apress_ivec under, over;
        int f, q, nf = 0, z, j;
        float pml = d->ml, pm[4];
        memset(&under, 0, sizeof under);
        memset(&over, 0, sizeof over);
        pm[0] = d->mt, pm[1] = d->mr, pm[2] = d->mb, pm[3] = d->ml;
        if (d->css && !apress_css_page_margins_at(d, p->pname, pg, pm)) pml = pm[3]; /* R6: :left and :right too */
        if (d->th->paint_page) {
            apress_add_rect(&under, 0, 0, d->pw, d->ph, 0, d->th->page);
        }
        /* the chapter in effect at the top of the page: carried over, or the one it opens with,
         * or before any, the first heading of the page */
        for (q = 0; q < p->npl && !p->pl[q].box->heading && p->pl[q].box->flags & FB_SPACER; q++) {}
        if (q < p->npl && p->pl[q].box->heading == 1) chapter = p->pl[q].box->heading_text;
        for (q = 0; q < p->npl && !chapter; q++)
            if (p->pl[q].box->heading == 1 || p->pl[q].box->heading == 2) chapter = p->pl[q].box->heading_text;
        p->chapter = chapter;
        for (q = 0; q < p->npl; q++) /* a page of the contents: "Contents" ("目录"), never the chapter before it */
            if (p->pl[q].box->flags & FB_TOC) {
                p->chapter = apress_label(d, LB_CONTENTS);
                break;
            }
        for (q = 0; q < p->npl; q++) /* the chapter in effect at the end of the page */
            if (p->pl[q].box->heading == 1) chapter = p->pl[q].box->heading_text;
        /* frames: those the page's boxes are in (not all the book's), in the book's order */
        for (q = 0; q < p->npl; q++)
            for (z = 0; z < p->pl[q].box->nframes; z++) {
                f = p->pl[q].box->frames[z];
                for (j = nf; j > 0 && fl[j - 1] > f; j--) {}
                if (j > 0 && fl[j - 1] == f) continue;
                if (nf == fcap) {
                    int *nl = (int *)realloc(fl, sizeof(int) * (size_t)(fcap * 2 + 16));
                    if (!nl) {
                        d->oom = 1;
                        break;
                    }
                    fl = nl;
                    fcap = fcap * 2 + 16;
                }
                memmove(fl + j + 1, fl + j, sizeof(int) * (size_t)(nf - j));
                fl[j] = f;
                nf++;
            }
        if (nf + 1 > occap) {
            oclip *no = (oclip *)realloc(oc, sizeof(oclip) * (size_t)(nf + 1));
            if (!no) {
                d->oom = 1;
                break;
            }
            oc = no, occap = nf + 1;
        }
        noc = ns = 0;
        for (z = 0; z < nf; z++) {
            apress_frame *fr = &d->frames[f = fl[z]];
            float top = 1e30f, bot = -1e30f;
            int starts = 0, ends = 0, any = 0;
            apress_box *b0 = NULL;
            if (fr->kind < 0 || fr->first < 0) continue;
            for (q = 0; q < p->npl; q++) {
                apress_box *b = p->pl[q].box;
                if (!in_frame(b, f)) continue;
                if (!any) b0 = b;
                any = 1;
                if (p->pl[q].y < top) top = p->pl[q].y;
                if (p->pl[q].y + b->h > bot) bot = p->pl[q].y + b->h;
                if (b == d->boxes[fr->first]) starts = 1;
                if (fr->last >= 0 && b == d->boxes[fr->last]) ends = 1;
            }
            if (!any) continue;
            if (!starts) top -= fr->pad;
            if (!ends) bot += fr->pad * 0.5f;
            clip_to(&under, stack, &ns, b0->frames, frame_rank(b0, f), 1, 0, oc, noc); /* R7: within those holding it */
            frame_paint(d, &under, fr, pml, top, bot, starts, ends, &P, &np, &pcap);
            if (frame_clip(d, fr, pml + fr->x, top, bot, starts, ends, &oc[noc].it)) oc[noc++].key = f;
        }
        clip_to(&under, stack, &ns, NULL, 0, 1, 0, oc, noc);
        if (noc && (p->clips = (apress_item *)apress_alloc(&d->A, sizeof(apress_item) * (size_t)noc)) != NULL &&
            (p->clipk = (int *)apress_alloc(&d->A, sizeof(int) * (size_t)noc)) != NULL) { /* for walk_page: the boxes' items within them */
            for (q = 0; q < noc; q++) p->clips[q] = oc[q].it, p->clipk[q] = oc[q].key;
            p->nclips = noc;
        }
        { /* R6: positioned elements whose containing block is the page: from its content's top (or their box's), z-index < 0
           * under the boxes, the others with those of the frames over everything */
            float ptop = d->mt;
            apress_abs *a;
            if (d->css && !apress_css_page_margins_at(d, p->pname, pg, pm)) ptop = pm[0];
            for (q = 0; q < p->npl; q++)
                for (a = p->pl[q].box->abs; a; a = a->next) {
                    absplace pl;
                    pl.a = a, pl.ox = p->pl[q].x, pl.oy = a->page == 1 ? ptop : p->pl[q].y, pl.top = pl.bot = 0, pl.fr = NULL;
                    if (a->z < 0) abs_emit(d, &under, &pl);
                    else abs_push(&P, &np, &pcap, &pl);
                }
            abs_over(d, &over, P, np);
            np = 0;
        }
        /* header and footer */
        if (boxes) css_page_boxes(d, pg, &over, total);
        else if (!p->cover) {
            int part;
            float pcw = d->css ? d->pw - pm[1] - pm[3] : d->cw; /* R7: the page's own margins (:left, :right) */
            for (part = 0; part < 2; part++) {
                const char *tpl = part ? ftr : hdr;
                char buf[3][300];
                int nparts = 0, k, roomy;
                float lw;
                const char *s = tpl;
                if (!tpl || !tpl[0] || apress_word_index(" false none ", tpl, (int)strlen(tpl), 1) >= 0) continue;
                if (pm[part ? 2 : 0] < 18.0f) continue; /* R7: no room in the margin (a ticket's 6 mm, full bleed): none, never off the page */
                while (nparts < 3) {
                    const char *e = strchr(s, '|');
                    int n = 0;
                    if (!e) e = s + strlen(s);
                    while (s < e && n < 290) {
                        if (*s == '{') {
                            const char *c = strchr(s, '}');
                            if (c && c < e) {
                                char val[200];
                                const char *sv[5];
                                int key = apress_word_index(" title subtitle author date chapter page pages ", s + 1, (int)(c - s - 1), 0);
                                sv[0] = m->title, sv[1] = m->subtitle, sv[2] = m->author, sv[3] = m->date, sv[4] = p->chapter;
                                val[0] = 0;
                                if (key >= 5) snprintf(val, sizeof val, "%d", key == 5 ? pg + 1 : total);
                                else if (key >= 0 && sv[key]) snprintf(val, sizeof val, "%s", sv[key]);
                                for (k = 0; val[k] && n < 290; k++) buf[nparts][n++] = val[k];
                                s = c + 1;
                                continue;
                            }
                        }
                        buf[nparts][n++] = *s++;
                    }
                    buf[nparts][n] = 0;
                    nparts++;
                    if (!*e) break;
                    s = e + 1;
                }
                {
                    const char *mid = nparts == 3 ? buf[1] : "";
                    while (*mid == ' ') mid++;
                    roomy = nparts == 2 || (nparts == 3 && !*mid); /* left|right, left||right: the right part has the room the left leaves */
                    lw = 0;
                }
                for (k = 0; k < nparts; k++) {
                    char *t = buf[k];
                    int len, align;
                    float size = d->base * 0.78f, w, x, y, lim;
                    while (*t == ' ') t++;
                    len = (int)strlen(t);
                    while (len > 0 && t[len - 1] == ' ') len--;
                    if (!len) continue;
                    align = nparts == 1 ? 1 : nparts == 2 ? (k == 0 ? 0 : 2) : k;
                    w = apress_measure(d, t, len, size, ROLE_BODY);
                    lim = pcw * 0.48f;
                    if (align == 2 && roomy && pcw - lw - 18 > lim) lim = pcw - lw - 18; /* never into the left part, 18 pt apart */
                    if (w > (nparts == 1 ? pcw : lim)) { /* too long: cut */
                        while (len > 0 && w > lim) {
                            len--;
                            while (len > 0 && ((unsigned char)t[len] & 0xC0) == 0x80) len--;
                            w = apress_measure(d, t, len, size, ROLE_BODY);
                        }
                    }
                    if (align == 0) lw = w;
                    x = align == 0 ? pm[3] : align == 1 ? pm[3] + (pcw - w) / 2 : d->pw - pm[1] - w;
                    y = part ? d->ph - pm[2] * 0.48f : pm[0] * 0.56f;
                    apress_text(d, &over, x, y, apress_strndup(&d->A, t, (size_t)len), len, size, d->th->muted, ROLE_BODY, 0);
                }
                if (!part) {
                    float ly = pm[0] * 0.56f + d->base * 0.55f;
                    apress_add_line(&over, pm[3], ly, d->pw - pm[1], ly, 0.4f, d->th->line);
                }
            }
        }
        if (p->nover) { /* the footnote separator made by the paginator */
            apress_item *it = apress_iv_add(&over, IT_LINE);
            if (it) *it = p->over[0];
        }
        p->under = under.n ? (apress_item *)apress_alloc(&d->A, sizeof(apress_item) * (size_t)under.n) : NULL;
        if (p->under) memcpy(p->under, under.p, sizeof(apress_item) * (size_t)under.n);
        p->nunder = p->under ? under.n : 0;
        p->over = over.n ? (apress_item *)apress_alloc(&d->A, sizeof(apress_item) * (size_t)over.n) : NULL;
        if (p->over) memcpy(p->over, over.p, sizeof(apress_item) * (size_t)over.n);
        p->nover = p->over ? over.n : 0;
        if (under.oom || over.oom) d->oom = 1;
        apress_iv_free(&under);
        apress_iv_free(&over);
    }
    free(fl);
    free(P);
    free(oc);
}

/* the anchors' index: FNV-1a (apress_hash), open addressing in a power of two at most half full (the anchor's index + 1) */
APRESS_COLD const apress_anchor *apress_anchor_find(const apress_doc *d, const char *id) {
    unsigned m, i;
    if (!d->ahash || !id) return NULL;
    m = (unsigned)d->ahcap - 1;
    for (i = apress_hash(id) & m; d->ahash[i]; i = (i + 1) & m)
        if (!strcmp(d->anchors[d->ahash[i] - 1].id, id)) return &d->anchors[d->ahash[i] - 1];
    return NULL;
}

/* anchors and page numbers, once the pages are known: each a lookup in the index */
APRESS_COLD static void resolve(apress_doc *d) {
    int pg, q, i, na = 0;
    for (pg = 0; pg < d->npages; pg++)
        for (q = 0; q < d->pages[pg].npl; q++) na += d->pages[pg].pl[q].box->anchor != NULL;
    for (d->ahcap = 16; d->ahcap < na * 2 + 2; d->ahcap *= 2) {}
    d->ahash = (int *)calloc((size_t)d->ahcap, sizeof(int));
    if (!d->ahash) {
        d->oom = 1;
        return;
    }
    for (pg = 0; pg < d->npages; pg++)
        for (q = 0; q < d->pages[pg].npl; q++) {
            apress_box *b = d->pages[pg].pl[q].box;
            if (!b->anchor) continue;
            if (d->nanchors == d->canchors) {
                int nc = d->canchors ? d->canchors * 2 : 64;
                apress_anchor *a = (apress_anchor *)realloc(d->anchors, sizeof(apress_anchor) * (size_t)nc);
                if (!a) return;
                d->anchors = a;
                d->canchors = nc;
            }
            if (apress_anchor_find(d, b->anchor)) continue; /* the first one counts */
            {
                unsigned m = (unsigned)d->ahcap - 1, h;
                for (h = apress_hash(b->anchor) & m; d->ahash[h]; h = (h + 1) & m) {}
                d->anchors[d->nanchors].id = b->anchor;
                d->anchors[d->nanchors].page = pg;
                d->anchors[d->nanchors].y = d->pages[pg].pl[q].y + b->anchor_y;
                d->ahash[h] = ++d->nanchors;
            }
        }
    for (i = 0; i < d->ntoc; i++) {
        apress_toc_entry *e = &d->toc[i];
        const apress_anchor *a = apress_anchor_find(d, e->id);
        if (a) {
            e->page = a->page;
            e->y = a->y;
        }
        if (d->toc_box[i] >= 0 && d->toc_box[i] < d->nboxes) {
            apress_box *b = d->boxes[d->toc_box[i]];
            int k;
            for (k = b->nitems - 1; k >= 0; k--) { /* the placeholder, never a title's own "0" */
                apress_item *it = &b->items[k];
                if (it->kind == IT_TEXT && it->u.text.s == TOC_NUM) {
                    char num[16];
                    int n = snprintf(num, sizeof num, "%d", e->page + 1);
                    int role = it->font && it->font == apress_font_for(d, '0', ROLE_MONO) ? ROLE_MONO : ROLE_BODY;
                    float w = apress_measure(d, num, n, it->a, role), right = it->x + apress_measure(d, "000", 3, it->a, role);
                    it->u.text.s = apress_strndup(&d->A, num, (size_t)n);
                    it->u.text.len = n;
                    it->x = right - w;
                    if (k > 0 && b->items[k - 1].kind == IT_LINE) /* the leader ends before the number, never before it starts */
                        b->items[k - 1].w = AP_MAX(it->x - it->a * 0.4f, b->items[k - 1].x);
                    break;
                }
            }
        }
    }
}

/* links that go nowhere (said, and left out): the boxes', R7: the frames' and the page's (::: a href=#x) */
APRESS_COLD static void check_links(apress_doc *d) {
    int pg, q, k;
    for (pg = 0; pg < d->npages; pg++)
        for (q = -2; q < d->pages[pg].npl; q++) {
            apress_page *p = &d->pages[pg];
            apress_item *it = q == -2 ? p->under : q == -1 ? p->over : p->pl[q].box->items;
            int n = q == -2 ? p->nunder : q == -1 ? p->nover : p->pl[q].box->nitems;
            for (k = 0; k < n; k++) {
                const char *h = it[k].u.href;
                if (it[k].kind != IT_LINK || !h || h[0] != '#') continue;
                if (!apress_anchor_find(d, h + 1)) {
                    apress_warn(d, 0, "the link %s goes to no heading or anchor", h);
                    it[k].u.href = NULL;
                }
            }
        }
}

/* ---------------------------------------------------------------- page setup and fonts */

/* a length at *s: points when bare, or pt, px, mm, cm, in, the unit ending the word (11foo, 11mmx: not lengths);
 * *s moved past it and the spaces after it */
APRESS_COLD static int parse_len(const char **s, float *out) {
    static const float K[5] = {1, 0.75f, AP_MM, AP_MM * 10, 72};
    char *e;
    double v = strtod(*s, &e);
    int u;
    if (e == *s || !(v >= 0 && v < 100000)) return -1;
    while (*e == ' ') e++;
    u = e[0] && e[1] ? apress_word_index(" pt px mm cm in ", e, 2, 1) : -1;
    if (u >= 0) v *= K[u], e += 2;
    if (*e && *e != ' ' && *e != ',' && (u >= 0 || ((*e < '0' || *e > '9') && *e != '.'))) return -1;
    while (*e == ' ' || *e == ',') e++;
    *out = (float)v;
    *s = e;
    return 0;
}

/* the page, its margins (margin: one length; or two, three or four as in CSS: top, right, bottom, left, each exact) and
 * the type size (font_size:, 7 - 28 pt) */
APRESS_COLD static int page_setup(apress_doc *d, const char *page, const char *margin) {
    float m = 20 * AP_MM, mv[4];
    int nm = 0;
    const char *fs = d->src.meta.font_size;
    static const float SIZES[4][2] = {{595.28f, 841.89f}, {419.53f, 595.28f}, {612, 792}, {960, 540}};
    int k = page && page[0] ? apress_word_index(" a4 a5 letter 16:9 ", page, (int)strlen(page), 1) : 0;
    if (k >= 0) d->pw = SIZES[k][0], d->ph = SIZES[k][1];
    else {
        char *e;
        double w = strtod(page, &e), h;
        while (*e == ' ') e++;
        if (*e != 'x' && *e != 'X') return -1;
        h = strtod(e + 1, &e);
        while (*e == ' ') e++;
        if (!(w >= 50 && w <= 5000 && h >= 50 && h <= 5000)) return -1;
        if (!strncmp(e, "mm", 2)) w *= AP_MM, h *= AP_MM;
        else if (!strncmp(e, "in", 2)) w *= 72, h *= 72;
        else if (*e && strncmp(e, "pt", 2)) return -1;
        d->pw = (float)w;
        d->ph = (float)h;
    }
    if (d->pw > 14400 || d->ph > 14400) return -1;
    if (margin && margin[0]) {
        const char *s = margin;
        while (nm < 4 && !parse_len(&s, &mv[nm])) nm++;
        if (!nm) apress_warn(d, 0, "margin '%s' is not a length: 20mm used", margin);
        else if (nm > 1 && *s) apress_warn(d, 0, "margin '%s': one, two, three or four lengths are read", margin);
    }
    if (nm <= 1) { /* one length: the sides, top and bottom a little more (landscape: less) */
        if (nm) m = mv[0];
        if (m > d->pw / 3 || m > d->ph / 4) {
            m = AP_MIN(d->pw / 3, d->ph / 4);
            apress_warn(d, 0, "margin clamped to %.1f pt (at most a third of the width, a quarter of the height)", (double)m);
        }
        d->ml = d->mr = m;
        d->mt = d->mb = m * (d->pw > d->ph ? 0.9f : 1.08f);
    } else { /* as given: top right [bottom [left]] */
        if (nm < 3) mv[2] = mv[0];
        if (nm < 4) mv[3] = mv[1];
        d->mt = AP_MIN(mv[0], d->ph / 4);
        d->mr = AP_MIN(mv[1], d->pw / 3);
        d->mb = AP_MIN(mv[2], d->ph / 4);
        d->ml = AP_MIN(mv[3], d->pw / 3);
        if (d->mt < mv[0] || d->mr < mv[1] || d->mb < mv[2] || d->ml < mv[3])
            apress_warn(d, 0, "margin clamped to %.1f %.1f %.1f %.1f pt (sides at most a third of the width, top and bottom a quarter of the height)",
                        (double)d->mt, (double)d->mr, (double)d->mb, (double)d->ml);
    }
    d->cw = d->pw - d->ml - d->mr;
    d->ch = d->ph - d->mt - d->mb;
    d->base = d->pw > d->ph ? 15.5f : d->pw < 450 ? 9.5f : 10.5f;
    if (d->pw > d->ph && d->pw < 900) d->base = 13;
    if (fs && fs[0]) {
        const char *s = fs;
        float v;
        if (!parse_len(&s, &v) && !*s && v >= 7 && v <= 28) d->base = v;
        else apress_warn(d, 0, "font_size '%s' is not 7 - 28 pt: %.4g pt used", fs, (double)d->base);
    }
    return 0;
}

APRESS_COLD static int load_fonts(apress_doc *d, char *err, size_t errcap) {
    const apress_options *o = &d->opt;
    char path[512], full[1024];
    int face = 0;
    const char *meta_font = d->src.meta.font, *meta_mono = d->src.meta.mono;
    /* body */
    if (o->font_data) {
        if (font_open(d, &d->fonts[0], o->font_data, o->font_size, NULL, 0)) goto nobody;
    } else {
        const char *p = o->font_path;
        if (!p && meta_font) {
            if (meta_font[0] == '/' || meta_font[0] == '\\' || (meta_font[0] && meta_font[1] == ':')) p = meta_font;
            else {
                snprintf(full, sizeof full, "%s%s", d->base_dir ? d->base_dir : "", meta_font);
                p = full;
            }
        }
        if (p) {
            if (font_open(d, &d->fonts[0], NULL, 0, p, 0)) {
                snprintf(err, errcap, "cannot use the font %s (a TrueType .ttf or .ttc with glyf outlines is needed)", p);
                return -1;
            }
        } else if (o->no_system_fonts || apress_os_font(0, 0, path, sizeof path, &face) || font_open(d, &d->fonts[0], NULL, 0, path, face))
            goto nobody;
    }
    d->fonts[0].role = ROLE_BODY;
    d->fonts[0].info.role = "body";
    /* monospace */
    if (o->mono_data) {
        if (font_open(d, &d->fonts[1], o->mono_data, o->mono_size, NULL, 0)) {
            snprintf(err, errcap, "the monospace font given in memory is not a TrueType font");
            return -1;
        }
    } else {
        const char *p = o->mono_path;
        if (!p && meta_mono) {
            if (meta_mono[0] == '/' || meta_mono[0] == '\\' || (meta_mono[0] && meta_mono[1] == ':')) p = meta_mono;
            else {
                snprintf(full, sizeof full, "%s%s", d->base_dir ? d->base_dir : "", meta_mono);
                p = full;
            }
        }
        if (p) {
            if (font_open(d, &d->fonts[1], NULL, 0, p, 0)) {
                snprintf(err, errcap, "cannot use the monospace font %s", p);
                return -1;
            }
        } else if (o->no_system_fonts || apress_os_font(1, 0, path, sizeof path, &face) || font_open(d, &d->fonts[1], NULL, 0, path, face)) {
            /* the body font draws code too */
            d->fonts[1] = d->fonts[0];
            d->fonts[1].state = 9; /* a copy: never closed */
        }
    }
    d->fonts[1].role = ROLE_MONO;
    d->fonts[1].info.role = "mono";
    d->nfonts = 2;
    if (o->emoji_path || d->src.meta.emoji_font) emoji_ready(d); /* one given: opened now, said at once when unusable */
    return 0;
nobody:
    snprintf(err, errcap, "no font: install LXGW WenKai GB Screen or give one with --font FILE.ttf");
    return -1;
}

APRESS_COLD int apress_layout(apress_doc *d) {
    lctx L;
    const apress_meta *m = &d->src.meta;
    int counters[4] = {0, 0, 0, 0}, i, ml;
    memset(&L, 0, sizeof L);
    L.d = d;
    L.x = 0;
    L.w = d->cw;
    L.size = d->base;
    L.lead = 1.78f;
    L.color = d->th->ink;
    L.align = AL_JUSTIFY;
    if (m->line_height) { /* the body's leading, 1.1 - 2.6: a factor, or a length (18pt: 18 / the type size) */
        const char *s = m->line_height;
        size_t n = strlen(s);
        float v;
        int ok = !parse_len(&s, &v) && !*s;
        if (ok && n && ((s[-1] | 32) >= 'a' && (s[-1] | 32) <= 'z')) v /= d->base;
        if (ok && v >= 1.1f && v <= 2.6f) L.lead = v;
        else apress_warn(d, 0, "line_height '%s' is not 1.1 - 2.6: 1.78 used", m->line_height);
    }
    /* the contents first: titles and numbers of the headings */
    ml = min_level(d->src.blocks, 0);
    if (ml > 3) ml = 1;
    collect_headings(d, d->src.blocks, counters, ml, 0, NULL);
    /* footnotes as boxes of their own */
    if (d->src.nfns) {
        int maxn = 0;
        for (i = 0; i < d->src.nfns; i++)
            if (d->src.fns[i].number > maxn) maxn = d->src.fns[i].number;
        d->fnbox = (apress_box **)apress_alloc(&d->A, sizeof(apress_box *) * (size_t)(maxn + 1));
        d->nfnbox = d->fnbox ? maxn : 0;
        for (i = 0; i < d->src.nfns && d->fnbox; i++) {
            const apress_footnote *f = &d->src.fns[i];
            apress_ivec mk, v;
            char num[16], id[24];
            int n;
            float h;
            apress_box *bx;
            if (f->number <= 0) continue;
            memset(&mk, 0, sizeof mk);
            memset(&v, 0, sizeof v);
            n = snprintf(num, sizeof num, "%d", f->number);
            apress_text(d, &mk, 0, 0, apress_strndup(&d->A, num, (size_t)n), n, d->base * 0.78f, d->th->accent, ROLE_BODY, IF_BOLD);
            L.bold = strong_ink(&L);
            h = lay_into(&L, f->in, d->base * 0.8f, d->th->ink2, AL_LEFT, 1.55f, d->base * 1.4f, L.w - d->base * 1.4f, 0, &v, &mk);
            L.bold = 0;
            bx = (apress_box *)apress_alloc(&d->A, sizeof(apress_box));
            if (bx) {
                bx->h = h + d->base * 0.2f;
                bx->items = v.n ? (apress_item *)apress_alloc(&d->A, sizeof(apress_item) * (size_t)v.n) : NULL;
                if (bx->items) {
                    memcpy(bx->items, v.p, sizeof(apress_item) * (size_t)v.n);
                    bx->nitems = v.n;
                }
                snprintf(id, sizeof id, "fn-%d", f->number);
                bx->anchor = apress_strndup(&d->A, id, strlen(id));
                bx->toc = -1;
                d->fnbox[f->number - 1] = bx;
            }
            apress_iv_free(&v);
            apress_iv_free(&mk);
        }
    }
    /* toc: true puts the contents after the cover (or first) */
    {
        int has_toc = 0;
        const apress_block *b;
        for (b = d->src.blocks; b; b = b->next)
            if (b->kind == BK_TOC) has_toc = 1;
        if (m->toc == 1 && !has_toc && d->ntoc) {
            const apress_block *first = d->src.blocks;
            if (first && first->kind == BK_DIV && first->sub == DV_COVER) {
                {
                    apress_block one = *first;
                    one.next = NULL;
                    lay_blocks(&L, &one);
                }
                L.page_before = 1;
                toc_block(&L, NULL, 0);
                lay_blocks(&L, first->next);
            } else {
                toc_block(&L, NULL, 0);
                lay_blocks(&L, d->src.blocks);
            }
        } else if (d->css)
            css_layout(&L); /* the style sheets: html, body, the blocks as elements */
        else
            lay_blocks(&L, d->src.blocks);
    }
    if (d->oom || d->A.oom) return -1;
    if (L.pabs) box_add(&L, NULL, 0, FB_SPACER); /* R6: positioned elements after the last box: on a box of their own */
    if (d->nboxes == 0) { /* an empty book: one empty page */
        box_add(&L, NULL, 1, FB_SPACER);
    }
    paginate(d);
    resolve(d);
    decorate(d);
    check_links(d);
    return d->oom || d->A.oom ? -1 : 0;
}

/* ---------------------------------------------------------------- images */

APRESS_COLD int apress_image_load(apress_doc *d, const char *src, int line) { return apress_image_load_from(d, src, NULL, (size_t)64 << 20, line); }

APRESS_COLD int apress_image_load_from(apress_doc *d, const char *src, const char *dir, size_t max, int line) {
    char path[1024];
    uint8_t *data = NULL;
    size_t size = 0;
    int i, w = 0, h = 0, comps, adobe, rc;
    apress_image *im;
    if (!src || !src[0]) return -1;
    if (!strncmp(src, "http://", 7) || !strncmp(src, "https://", 8) || !strncmp(src, "data:", 5)) {
        apress_warn(d, line, "image %.60s: only local files are read", src);
        return -1;
    }
    if (src[0] == '/' || src[0] == '\\' || (src[0] && src[1] == ':')) snprintf(path, sizeof path, "%s", src);
    else snprintf(path, sizeof path, "%s%s", dir ? dir : d->base_dir ? d->base_dir : "", src);
    for (i = 0; i < d->nimages; i++) /* each file read once (the book's images by their own name, as ever) */
        if (!strcmp(d->images[i].path, dir ? path : src)) return d->images[i].rgba || d->images[i].jpeg ? i : -1;
    if (d->nimages == d->cimages) {
        int nc = d->cimages ? d->cimages * 2 : 8;
        apress_image *p = (apress_image *)realloc(d->images, sizeof(apress_image) * (size_t)nc);
        if (!p) return -1;
        d->images = p;
        d->cimages = nc;
    }
    im = &d->images[d->nimages++];
    memset(im, 0, sizeof *im);
    im->path = dir ? apress_strndup(&d->A, path, strlen(path)) : apress_strndup(&d->A, src, strlen(src));
    im->pdf_id = -1;
    if ((rc = apress_os_read(path, &data, &size, max)) != 0) {
        if (rc == -2) apress_warn(d, line, "image %s over %d MiB: not read", src, (int)(max >> 20));
        else apress_warn(d, line, "image %s cannot be read", src);
        return -1;
    }
    if (size >= 8 && !memcmp(data, "\x89PNG", 4)) {
        im->rgba = apress_png_decode(data, size, &w, &h, (size_t)16 << 20);
        free(data);
        if (!im->rgba) {
            apress_warn(d, line, "image %s: not a PNG this reader takes (8 or 16 bits, not interlaced, at most 16 M pixels)", src);
            return -1;
        }
    } else if (size >= 4 && !apress_jpeg_info(data, size, &w, &h, &comps, &adobe)) {
        im->jpeg = data;
        im->jpeg_size = size;
    } else {
        free(data);
        apress_warn(d, line, "image %s: neither PNG nor JPEG", src);
        return -1;
    }
    im->w = w;
    im->h = h;
    return d->nimages - 1;
}

/* ---------------------------------------------------------------- the API */

/* the frontmatter's design tokens over a copy of the theme (none: the theme as it is); the dark code colours
 * (code_theme: dark) and the dark card's (::: card dark=true) */
#define TOKEN(s, list) ((s) ? apress_word_index(list, s, (int)strlen(s), 1) : -1)
APRESS_COLD static void design_tokens(apress_doc *d) {
    static const uint32_t DARK[8] = {0x11161CFFu, 0x283340FFu, 0xE2E8F0FFu, 0x7DD3FCFFu, 0xFCD34DFFu, 0x8B9BAEFFu, 0xF4B982FFu, 0x5EEAD4FFu};
    const apress_meta *m = &d->src.meta;
    apress_theme *t = &d->theme_store, *c = &d->code_store, *k = &d->dark_store;
    const char *tok[7];
    uint32_t *slot[7];
    int i, ok[7];
    *t = *d->th;
    t->primary = 0;
    tok[0] = m->accent, tok[1] = m->page_bg, tok[2] = m->card_bg, tok[3] = m->ink, tok[4] = m->ink2, tok[5] = m->line, tok[6] = m->primary;
    slot[0] = &t->accent, slot[1] = &t->page, slot[2] = &t->card, slot[3] = &t->ink, slot[4] = &t->ink2, slot[5] = &t->line, slot[6] = &t->primary;
    for (i = 0; i < 7; i++)
        if (tok[i] && !(ok[i] = !apress_color(tok[i], (int)strlen(tok[i]), slot[i]))) apress_warn(d, 0, "frontmatter: '%s' is not a colour", tok[i]);
    if (!t->primary) t->primary = t->ink; /* the brand colour: the ink unless set */
    if (tok[0] && ok[0]) { /* the accent leads the links and the highlight */
        t->link = t->accent;
        t->hl = (t->accent & 0xFFFFFF00u) | (t->hl & 255u);
    }
    if (tok[1] && ok[1]) t->paint_page = t->page != 0xFFFFFFFFu; /* white: a clean page, not painted */
    *c = *t;
    c->code_bg = DARK[0], c->line = DARK[1], c->code_ink = DARK[2], c->kw = DARK[3], c->str = DARK[4], c->com = DARK[5], c->num = DARK[6];
    c->typ = DARK[7], c->ink2 = 0x94A3B8FFu;
    *k = *c;
    k->dark = 1, k->card = DARK[0], k->ink = DARK[2], k->accent = k->link = DARK[7], k->hl = 0x5EEAD446u, k->muted = DARK[5];
    k->primary = 0x1A222CFFu;
    { /* the styles' words: another word is said, and the default used */
        static const char *const EN[6] = {" light dark default ", " plain bar default ", " rule rules solid default ",
                                          " true yes on 1 false no off 0 ", " plain pill pills tag tags default ", " 1 2 3 "};
        const char *val[6], *name = "code_theme\0heading_style\0table_style\0figure_frame\0toc_style\0toc_depth";
        val[0] = m->code_theme, val[1] = m->heading_style, val[2] = m->table_style, val[3] = m->figure_frame, val[4] = m->toc_style;
        val[5] = m->toc_depth;
        for (i = 0; i < 6; name += strlen(name) + 1, i++)
            if (val[i] && TOKEN(val[i], EN[i]) < 0) apress_warn(d, 0, "frontmatter: %s: '%s' is not one of%s: the default used", name, val[i], EN[i]);
        if (m->strong_mark && TOKEN(m->strong_mark, EN[3]) < 0 && (m->strong_mark[0] != '#' || apress_color(m->strong_mark, (int)strlen(m->strong_mark), &d->mark_rgb)))
            apress_warn(d, 0, "frontmatter: strong_mark: '%s' is neither a boolean nor a colour", m->strong_mark);
    }
    d->code_dark = TOKEN(m->code_theme, " dark ") == 0;
    d->heading_bar = TOKEN(m->heading_style, " bar ") == 0;
    d->table_solid = TOKEN(m->table_style, " solid ") == 0;
    d->figure_frame = TOKEN(m->figure_frame, " true yes on 1 ") >= 0;
    d->toc_pill = TOKEN(m->toc_style, " pill pills ") >= 0;
    d->toc_tag = TOKEN(m->toc_style, " tag tags ") >= 0;
    /* strong_mark: true (the accent) or a colour of its own */
    d->strong_mark = TOKEN(m->strong_mark, " true yes on 1 ") >= 0 ||
                     (m->strong_mark && m->strong_mark[0] == '#' && !apress_color(m->strong_mark, (int)strlen(m->strong_mark), &d->mark_rgb));
    d->toc_depth = m->toc_depth && m->toc_depth[0] >= '1' && m->toc_depth[0] <= '3' ? m->toc_depth[0] - '0' : 3;
    /* R4: font_synthesis: none (no stroke of a synthetic bold); density: compact */
    d->nosynth = TOKEN(m->font_synthesis, " none ") == 0;
    if (m->font_synthesis && !d->nosynth && TOKEN(m->font_synthesis, " stroke ") < 0)
        apress_warn(d, 0, "font_synthesis: '%s' is not none or stroke: stroke used", m->font_synthesis);
    d->compact = TOKEN(m->density, " compact ") == 0;
    if (m->density && !d->compact && TOKEN(m->density, " default normal ") < 0)
        apress_warn(d, 0, "density: '%s' is not default or compact: default used", m->density);
    d->th = t;
}
#undef TOKEN

APRESS_COLD static apress_doc *open_doc(char *text, size_t len, const char *base_dir, const apress_options *opt, char *err, size_t errcap) {
    apress_doc *d = (apress_doc *)calloc(1, sizeof *d);
    double t0, t1, t2;
    char dummy[8];
    const char *theme, *page, *why;
    if (!err || !errcap) {
        err = dummy;
        errcap = sizeof dummy;
    }
    err[0] = 0;
    if (!d) {
        free(text);
        snprintf(err, errcap, "out of memory");
        return NULL;
    }
    if (opt) d->opt = *opt;
    d->text = text;
    d->text_len = len;
    d->base_dir = base_dir ? apress_strndup(&d->A, base_dir, strlen(base_dir)) : "";
    t0 = apress_os_now();
    why = "out of memory while parsing";
    if (apress_parse(d, text, len, &d->src)) goto fail;
    t1 = apress_os_now();
    d->parse_ms = (t1 - t0) * 1000.0;
    theme = d->opt.theme ? d->opt.theme : d->src.meta.theme;
    d->th = apress_theme_get(theme);
    if (!d->th) {
        apress_warn(d, 0, "theme '%s' is unknown: paper used", theme);
        d->th = apress_theme_get("paper");
    }
    design_tokens(d);
    page = d->opt.page ? d->opt.page : d->src.meta.page;
    if (page_setup(d, page, d->src.meta.margin)) {
        snprintf(err, errcap, "page '%s' is not A4, A5, Letter, 16:9 or W x H mm", page ? page : "");
        why = NULL;
        goto fail;
    }
    if (!apress_css_load(d)) { /* the style sheets: @page's size and margins over the frontmatter's */
        float pm[4];
        pm[0] = d->mt, pm[1] = d->mr, pm[2] = d->mb, pm[3] = d->ml;
        if (!apress_css_page_margins(d, NULL, pm)) {
            d->mt = AP_MIN(pm[0], d->ph / 3), d->mr = AP_MIN(pm[1], d->pw / 3), d->mb = AP_MIN(pm[2], d->ph / 3), d->ml = AP_MIN(pm[3], d->pw / 3);
            d->cw = d->pw - d->ml - d->mr;
            d->ch = d->ph - d->mt - d->mb;
        }
        { /* R6: @page :left / :right (a mirrored gutter): the text as wide as the narrowest of them, never into a margin */
            int k;
            for (k = 1; k <= 2; k++) {
                pm[0] = d->mt, pm[1] = d->mr, pm[2] = d->mb, pm[3] = d->ml;
                if (!apress_css_page_margins_at(d, NULL, k, pm)) {
                    d->cw = AP_MIN(d->cw, d->pw - AP_MIN(pm[1], d->pw / 3) - AP_MIN(pm[3], d->pw / 3));
                    d->ch = AP_MIN(d->ch, d->ph - AP_MIN(pm[0], d->ph / 3) - AP_MIN(pm[2], d->ph / 3));
                }
            }
        }
    }
    {
        const char *l = d->src.meta.lang;
        if (l && l[0]) d->lang = (l[0] == 'z' || l[0] == 'Z' || l[0] == 'j' || l[0] == 'J') ? "zh" : "en";
        else {
            /* the language of the title, else of the text */
            const char *s = d->src.meta.title ? d->src.meta.title : text;
            size_t i = 0, n = d->src.meta.title ? strlen(s) : (len < 4000 ? len : 4000);
            uint32_t cp;
            int cjk = 0, latin = 0;
            while (apress_utf8_next(s, n, &i, &cp)) {
                if (is_ideo(cp)) cjk++;
                else if ((cp | 32) >= 'a' && (cp | 32) <= 'z') latin++;
            }
            d->lang = cjk * 3 >= latin || cjk > 20 ? "zh" : "en";
        }
    }
    why = NULL;
    if (load_fonts(d, err, errcap)) goto fail;
    why = "out of memory while laying out";
    if (apress_layout(d)) goto fail;
    t2 = apress_os_now();
    d->layout_ms = (t2 - t1) * 1000.0;
    return d;
fail: /* err holds the reason, or why does */
    if (why) snprintf(err, errcap, "%s", why);
    apress_close(d);
    return NULL;
}

APRESS_COLD apress_doc *apress_open_memory(const char *md, size_t len, const apress_options *opt, char *err, size_t errcap) {
    char *text;
    if (!md && len) return NULL;
    if (len > ((size_t)256 << 20)) {
        if (err && errcap) snprintf(err, errcap, "the book is larger than 256 MB");
        return NULL;
    }
    text = (char *)malloc(len + 1);
    if (!text) {
        if (err && errcap) snprintf(err, errcap, "out of memory");
        return NULL;
    }
    if (len) memcpy(text, md, len);
    text[len] = 0;
    return open_doc(text, len, opt && opt->base_dir ? opt->base_dir : "", opt, err, errcap);
}

APRESS_COLD apress_doc *apress_open_file(const char *path, const apress_options *opt, char *err, size_t errcap) {
    uint8_t *data = NULL;
    size_t size = 0;
    char dir[1024];
    char *text;
    int rc;
    if (!path) return NULL;
    rc = apress_os_read(path, &data, &size, (size_t)256 << 20);
    if (rc) { /* missing or unreadable, or too large: said apart */
        if (err && errcap) {
            if (rc == -2) snprintf(err, errcap, "the book is larger than 256 MB");
            else snprintf(err, errcap, "cannot read %s", path);
        }
        return NULL;
    }
    text = (char *)realloc(data, size + 1);
    if (!text) {
        free(data);
        if (err && errcap) snprintf(err, errcap, "out of memory");
        return NULL;
    }
    text[size] = 0;
    if (opt && opt->base_dir) snprintf(dir, sizeof dir, "%s", opt->base_dir);
    else apress_os_dirname(path, dir, sizeof dir);
    return open_doc(text, size, dir, opt, err, errcap);
}

APRESS_COLD void apress_close(apress_doc *d) {
    int i;
    if (!d) return;
    apress_css_free(d);
    apress_render_tmp_free(d); /* R7 */
    for (i = 0; i < AP_MAX_FONTS; i++)
        if (d->fonts[i].state != 9) font_close(&d->fonts[i]);
    for (i = 0; i < d->nimages; i++) {
        free(d->images[i].rgba);
        free(d->images[i].jpeg);
    }
    free(d->images);
    free(d->boxes);
    free(d->frames);
    free(d->pages);
    free(d->toc);
    free(d->toc_box);
    free(d->anchors);
    free(d->ahash);
    free(d->warn);
    free(d->text);
    apress_arena_free(&d->A);
    free(d);
}

APRESS_COLD void apress_get_stats(const apress_doc *d, apress_stats *st) {
    memset(st, 0, sizeof *st);
    if (!d) return;
    st->pages = d->npages;
    st->page_w = d->pw;
    st->page_h = d->ph;
    st->blocks = d->src.nblocks;
    st->boxes = d->nboxes;
    st->words = d->words;
    st->parse_ms = d->parse_ms;
    st->layout_ms = d->layout_ms;
    st->title = d->src.meta.title ? d->src.meta.title : "";
    st->theme = d->th ? d->th->name : "paper";
}

APRESS_COLD int apress_page_count(const apress_doc *d) { return d ? d->npages : 0; }

APRESS_COLD void apress_page_size(const apress_doc *d, int page, float *w, float *h) {
    (void)page;
    if (w) *w = d ? d->pw : 0;
    if (h) *h = d ? d->ph : 0;
}

APRESS_COLD int apress_toc_count(const apress_doc *d) { return d ? d->ntoc : 0; }
APRESS_COLD const apress_toc_entry *apress_toc_get(const apress_doc *d, int i) { return d && i >= 0 && i < d->ntoc ? &d->toc[i] : NULL; }
APRESS_COLD int apress_warning_count(const apress_doc *d) { return d ? d->nwarn : 0; }
APRESS_COLD const char *apress_warning_get(const apress_doc *d, int i) { return d && i >= 0 && i < d->nwarn ? d->warn[i] : NULL; }

APRESS_COLD int apress_font_count(const apress_doc *d) {
    int i, n = 0;
    if (!d) return 0;
    for (i = 0; i < d->nfonts; i++)
        if (d->fonts[i].ttf && d->fonts[i].state != 9) n++;
    return n;
}

APRESS_COLD const apress_font_info *apress_font_get(const apress_doc *d, int idx) {
    int i, n = 0;
    if (!d) return NULL;
    for (i = 0; i < d->nfonts; i++)
        if (d->fonts[i].ttf && d->fonts[i].state != 9) {
            if (n == idx) return &d->fonts[i].info;
            n++;
        }
    return NULL;
}

APRESS_COLD int apress_find_font(int role, char *path, size_t cap) {
    int face = 0;
    return apress_os_font(role, 0, path, cap, &face);
}

const char *apress_version(void) { return APRESS_VERSION; }
void apress_free(void *p) { free(p); }
