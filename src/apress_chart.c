/*
 * apress_chart.c - vector graphics written as text: declarative charts and an SVG subset.
 *
 * ::: chart
 *   type: line | area | bar | scatter
 *   title / xlabel / ylabel: text        zero_line: true      legend: true      labels: true
 *   height: 220 (points)                 ymin: / ymax: numbers the axis reaches at least
 *   x: 70, 80, 90 ...                    (numbers, or category names)
 *   series "Long Call" #A84C12: -8, -8, ...
 * :::
 * Ticks are "nice" (1, 2, 2.5 or 5 times a power of ten), the grid is dashed, the zero line
 * stands out, the legend sits at the top; every mark is a path, every label real text.
 *
 * ::: svg viewbox=W H
 *   <path d="M ... Z" fill="#A84C12" stroke="ink" stroke-width="2"/> <rect> <circle> <ellipse>
 *   <line> <polyline> <polygon> <text x y font-size text-anchor>...</text>
 * :::
 * Path data: M L H V C S Q T A Z, absolute and relative, compact numbers; arcs become cubic
 * Beziers (at most 90 degrees each), quadratics become cubics: curves stay curves in the PDF.
 * Colours: #rgb, #rrggbb, a few names, and the theme's own (ink, ink2, muted, line, card,
 * page, accent, green, red); an unset fill is the theme's ink. Malformed input ends the element
 * where it breaks, with a lint message; at most 4000 elements and 100000 path points.
 */
#include "apress_internal.h"

#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------------- shared */

APRESS_COLD static int is_ws(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

APRESS_COLD static const char *skip_ws(const char *s, const char *e) {
    while (s < e && is_ws(*s)) s++;
    return s;
}

/* the index of a word (ASCII capitals folded) in " a b c ", or -1 */
#define word_in(list, s, n) apress_word_index(list, s, n, 1)

/* colour names: the theme's colours they stand for (255: none) */
static const char COLOR_NAMES[] = " none transparent ink currentcolor black ink2 muted line gray grey card page white accent orange green red blue ";
static const unsigned char COLOR_OFF[] = {
    255, 255, offsetof(apress_theme, ink), offsetof(apress_theme, ink), offsetof(apress_theme, ink), offsetof(apress_theme, ink2),
    offsetof(apress_theme, ink2), offsetof(apress_theme, line), offsetof(apress_theme, line), offsetof(apress_theme, line),
    offsetof(apress_theme, card), offsetof(apress_theme, page), offsetof(apress_theme, page), offsetof(apress_theme, accent),
    offsetof(apress_theme, accent), offsetof(apress_theme, green), offsetof(apress_theme, red), offsetof(apress_theme, note)};

/* a colour: 0xRRGGBBAA; *ok 0 when not one; "none" gives alpha 0 */
APRESS_COLD static uint32_t parse_color(const apress_doc *d, const char *s, int n, int *ok) {
    const apress_theme *t = d->th;
    int k;
    uint32_t c;
    *ok = 1;
    while (n > 0 && is_ws(*s)) s++, n--;
    while (n > 0 && is_ws(s[n - 1])) n--;
    if (apress_color(s, n, &c) == 0) return c; /* #rgb, #rrggbb, #rrggbbaa, rgb(), rgba() */
    k = word_in(COLOR_NAMES, s, n);
    if (k >= 0) return COLOR_OFF[k] == 255 ? 0 : *(const uint32_t *)((const char *)t + COLOR_OFF[k]);
    *ok = 0;
    return t->ink;
}

APRESS_COLD uint32_t apress_svg_color(const apress_doc *d, const char *s, int n, int *ok) { return parse_color(d, s, n, ok); }

APRESS_COLD static uint32_t with_alpha(uint32_t c, float a) {
    float al = (float)(c & 255) * (a < 0 ? 0 : a > 1 ? 1 : a);
    return (c & 0xFFFFFF00u) | (uint32_t)(al + 0.5f);
}

/* ---------------------------------------------------------------- charts */

#define MAX_SERIES 8
#define MAX_POINTS 512

typedef struct series {
    const char *name;
    int nlen;
    uint32_t color;
    float v[MAX_POINTS];
    int n;
} series;

typedef struct chart {
    int type;                 /* 0 line, 1 area, 2 bar, 3 scatter */
    const char *lab[3];         /* title, xlabel, ylabel */
    int labn[3];
    int zero, legend, labels, have_ylim[2];
    float height, ylim[2];       /* ymin, ymax */
    float xv[MAX_POINTS];
    const char *xs[MAX_POINTS];
    int xsl[MAX_POINTS];
    int nx, numeric_x;
    series s[MAX_SERIES];
    int ns;
} chart;

/* the values of a comma-separated list; returns how many */
APRESS_COLD static int parse_values(const char *s, const char *e, float *out, int cap, const char **names, int *nlens, int *all_numeric) {
    int n = 0;
    *all_numeric = 1;
    while (s < e && n < cap) {
        const char *p = skip_ws(s, e), *q = p, *t;
        char buf[64];
        char *end;
        double v;
        int k;
        while (q < e && *q != ',') q++;
        t = q;
        while (t > p && is_ws(t[-1])) t--;
        k = (int)(t - p);
        if (names) {
            names[n] = p;
            nlens[n] = k;
        }
        if (k > 0 && k < 63) {
            memcpy(buf, p, (size_t)k);
            buf[k] = 0;
            v = strtod(buf, &end);
            if (end != buf + k || !(v == v) || v > 1e12 || v < -1e12) {
                *all_numeric = 0;
                v = 0;
            }
        } else {
            *all_numeric = 0;
            v = 0;
        }
        out[n++] = (float)v;
        s = q + 1;
    }
    return n;
}

/* nice ticks over [lo, hi]: the step and the number of decimals of its labels */
APRESS_COLD static float nice_step(float lo, float hi, int target, int *decimals) {
    float range = hi - lo, rough, norm, step;
    double mag = 1;
    int e = 0;
    if (!(range > 0)) range = 1;
    rough = range / (float)(target > 1 ? target : 1);
    while (rough >= 10.0f * (float)mag && e < 30) {
        mag *= 10;
        e++;
    }
    while (rough < (float)mag && e > -30) {
        mag /= 10;
        e--;
    }
    norm = rough / (float)mag;
    step = (float)mag * (norm < 1.5f ? 1.0f : norm < 2.25f ? 2.0f : norm < 3.5f ? 2.5f : norm < 7.5f ? 5.0f : 10.0f);
    *decimals = e < 0 ? -e : 0;
    if (norm >= 2.25f && norm < 3.5f && *decimals < 6) (*decimals)++;
    if (step >= (float)mag * 10.0f && *decimals > 0) (*decimals)--;
    return step;
}

APRESS_COLD static const char *strip_comment(const char *s, const char *e) {
    const char *p;
    for (p = s; p + 1 < e; p++)
        if (is_ws(*p) && p[1] == '#') return p;
    return e;
}

APRESS_COLD int apress_chart(apress_doc *d, const char *src, int len, float width, apress_ivec *v, float *out_h, int line) {
    const apress_theme *th = d->th;
    chart *c = (chart *)calloc(1, sizeof *c);
    const char *s = src, *end = src + len;
    float fs = d->base * 0.82f, H, top = 0, left, right, bottom, ylo, yhi, step, x0, x1, y0, y1, asc, desc;
    int i, k, dec, ok, lineno = line;
    char num[40];
    apress_pathb pb;
    uint32_t palette[6];
    if (!c) return -1;
    memset(&pb, 0, sizeof pb);
    c->legend = 1;
    palette[0] = th->accent;
    palette[1] = th->green;
    palette[2] = th->red;
    palette[3] = th->note;
    palette[4] = th->ink2;
    palette[5] = th->warning;
    /* ---- the declaration */
    while (s < end) {
        const char *e = s, *colon, *ve;
        while (e < end && *e != '\n') e++;
        lineno++;
        {
            const char *p = skip_ws(s, e), *q = e;
            while (q > p && is_ws(q[-1])) q--;
            if (p == q || *p == '#') {
                s = e + 1;
                continue;
            }
            if (q - p > 7 && !memcmp(p, "series", 6) && is_ws(p[6])) {
                series *se;
                const char *nm = skip_ws(p + 6, q), *ne;
                if (c->ns >= MAX_SERIES) {
                    apress_warn(d, lineno, "chart: at most %d series", MAX_SERIES);
                    s = e + 1;
                    continue;
                }
                se = &c->s[c->ns];
                if (nm < q && *nm == '"') {
                    ne = nm + 1;
                    while (ne < q && *ne != '"') ne++;
                    se->name = nm + 1;
                    se->nlen = (int)(ne - nm - 1);
                    nm = ne < q ? ne + 1 : ne;
                } else {
                    ne = nm;
                    while (ne < q && *ne != ':' && *ne != '#' && !is_ws(*ne)) ne++;
                    se->name = nm;
                    se->nlen = (int)(ne - nm);
                    nm = ne;
                }
                nm = skip_ws(nm, q);
                se->color = palette[c->ns % 6];
                if (nm < q && *nm == '#') {
                    const char *ce = nm;
                    while (ce < q && *ce != ':' && !is_ws(*ce)) ce++;
                    se->color = parse_color(d, nm, (int)(ce - nm), &ok);
                    if (!ok) apress_warn(d, lineno, "chart: a series colour is not #rgb or #rrggbb");
                    nm = skip_ws(ce, q);
                }
                if (nm >= q || *nm != ':') {
                    apress_warn(d, lineno, "chart: a series needs ': values'");
                    s = e + 1;
                    continue;
                }
                se->n = parse_values(nm + 1, strip_comment(nm + 1, q), se->v, MAX_POINTS, NULL, NULL, &ok);
                if (!ok) apress_warn(d, lineno, "chart: a value of series %.*s is not a number", se->nlen > 30 ? 30 : se->nlen, se->name);
                c->ns++;
                s = e + 1;
                continue;
            }
            colon = (const char *)memchr(p, ':', (size_t)(q - p));
            if (!colon) {
                apress_warn(d, lineno, "chart: '%.*s' is not 'key: value'", (int)(q - p) > 30 ? 30 : (int)(q - p), p);
                s = e + 1;
                continue;
            }
            {
                const char *ks = p, *ke = colon, *vs = skip_ws(colon + 1, q);
                int key, n, yes;
                while (ke > ks && is_ws(ke[-1])) ke--;
                /* titles and labels may hold '#', the rest may end with a comment */
                key = word_in(" title xlabel ylabel type zero_line legend labels height ymin ymax x ", ks, (int)(ke - ks));
                ve = key >= 0 && key < 3 ? q : strip_comment(vs, q);
                while (ve > vs && is_ws(ve[-1])) ve--;
                n = (int)(ve - vs);
                yes = word_in(" true yes ", vs, n) >= 0;
                switch (key) {
                case 0: case 1: case 2:
                    c->lab[key] = vs;
                    c->labn[key] = n;
                    break;
                case 3:
                    c->type = word_in(" line area bar scatter ", vs, n);
                    if (c->type < 0) {
                        apress_warn(d, lineno, "chart: unknown type '%.*s', drawn as a line chart", n > 20 ? 20 : n, vs);
                        c->type = 0;
                    }
                    break;
                case 4: c->zero = yes; break;
                case 5: c->legend = word_in(" false no none ", vs, n) < 0; break;
                case 6: c->labels = yes; break;
                case 7: case 8: case 9: { /* height, ymin, ymax: finite numbers within 1e12 */
                    float f;
                    if (parse_values(vs, ve, &f, 1, NULL, NULL, &yes) != 1 || !yes)
                        apress_warn(d, lineno, "chart: '%.*s' is not a number", n > 20 ? 20 : n, vs);
                    else if (key == 7) c->height = f;
                    else c->ylim[key - 8] = f, c->have_ylim[key - 8] = 1;
                    break;
                }
                case 10: c->nx = parse_values(vs, ve, c->xv, MAX_POINTS, c->xs, c->xsl, &c->numeric_x); break;
                default: apress_warn(d, lineno, "chart: unknown key '%.*s'", (int)(ke - ks) > 20 ? 20 : (int)(ke - ks), ks);
                }
            }
        }
        s = e + 1;
    }
    if (c->nx == 0) { /* no x: 1, 2, 3 ... (labelled with their numbers, bars too) */
        int n = 0;
        for (i = 0; i < c->ns; i++) n = AP_MAX(n, c->s[i].n);
        for (i = 0; i < n; i++) c->xv[i] = (float)(i + 1);
        c->nx = n;
        c->numeric_x = 1;
    }
    for (i = k = 0; i < c->ns; i++) {
        if (c->s[i].n != c->nx) {
            apress_warn(d, line, "chart: series %.*s has %d values for %d x values", c->s[i].nlen > 30 ? 30 : c->s[i].nlen, c->s[i].name,
                    c->s[i].n, c->nx);
            if (c->s[i].n > c->nx) c->s[i].n = c->nx;
        }
        k += c->s[i].n;
    }
    if (!k) { /* nothing to draw */
        apress_warn(d, line, c->ns ? "chart: no values" : "chart: no series");
        free(c);
        *out_h = 0;
        return -1;
    }
    if (c->type == 2) c->numeric_x = 0;
    /* ---- the frame */
    H = c->height > 40 ? (c->height > 800 ? 800 : c->height) : width * 0.52f;
    if (H > 300) H = 300;
    if (H < 140) H = 140;
    apress_font_extent(d, ROLE_BODY, fs, &asc, &desc);
    if (c->labn[0]) {
        apress_text(d, v, 0, asc * 1.15f, c->lab[0], c->labn[0], fs * 1.12f, th->ink, ROLE_BODY, IF_BOLD);
        top += fs * 1.12f * 1.5f;
    }
    if (c->legend && c->ns > 0) {
        float lx = 0;
        for (i = 0; i < c->ns; i++) {
            float w = apress_measure(d, c->s[i].name, c->s[i].nlen, fs * 0.92f, ROLE_BODY);
            apress_item *r;
            if (lx > 0 && lx + fs * 1.8f + w > width) { /* the legend wraps */
                lx = 0;
                top += fs * 1.35f;
            }
            r = apress_iv_add(v, IT_RECT);
            if (r) {
                r->x = lx;
                r->y = top + fs * 0.2f;
                r->w = fs * 1.4f;
                r->h = fs * 0.55f;
                r->a = fs * 0.2f;
                r->fill = c->s[i].color;
            }
            apress_text(d, v, lx + fs * 1.8f, top + fs * 0.75f, c->s[i].name, c->s[i].nlen, fs * 0.92f, th->ink2, ROLE_BODY, 0);
            lx += fs * 1.8f + w + fs * 1.4f;
        }
        top += fs * 1.6f;
    }
    if (c->labn[2]) {
        apress_text(d, v, 0, top + asc * 0.95f, c->lab[2], c->labn[2], fs * 0.9f, th->ink2, ROLE_BODY, 0);
        top += fs * 1.5f;
    }
    /* y range and ticks */
    ylo = 1e30f;
    yhi = -1e30f;
    for (i = 0; i < c->ns; i++)
        for (k = 0; k < c->s[i].n; k++) {
            ylo = AP_MIN(ylo, c->s[i].v[k]);
            yhi = AP_MAX(yhi, c->s[i].v[k]);
        }
    if (c->type == 2 || c->type == 1 || c->zero) {
        ylo = AP_MIN(ylo, 0);
        yhi = AP_MAX(yhi, 0);
    }
    if (c->have_ylim[0] && c->ylim[0] < ylo) ylo = c->ylim[0]; /* ymin, ymax: the axis reaches them, the data stays whole */
    if (c->have_ylim[1] && c->ylim[1] > yhi) yhi = c->ylim[1];
    if (!(yhi > ylo)) { /* one value: a range around it, wide enough for floats near 1e12 */
        float m = apress_fabsf(ylo) * 0.5f + 1;
        yhi = ylo + m;
        ylo -= m;
    }
    step = nice_step(ylo, yhi, 5, &dec);
    ylo = apress_floorf(ylo / step + 1e-4f) * step;
    yhi = apress_ceilf(yhi / step - 1e-4f) * step;
    if (!(yhi > ylo)) yhi = ylo + step;
    left = 0;
    for (k = 0; k <= 40; k++) {
        float yv = ylo + step * (float)k;
        if (yv > yhi + step * 0.01f) break;
        apress_fmt_num(num, sizeof num, yv, dec);
        left = AP_MAX(left, apress_measure(d, num, (int)strlen(num), fs * 0.85f, ROLE_BODY));
    }
    left += fs * 0.7f;
    right = width - fs * 0.6f;
    bottom = H - fs * 1.9f - (c->labn[1] ? fs * 1.5f : 0);
    x0 = left;
    x1 = right;
    y0 = bottom;
    y1 = top + fs * 0.4f;
    if (x1 - x0 < 40 || y0 - y1 < 30) {
        apress_warn(d, line, "chart: too small to draw");
        free(c);
        *out_h = H;
        return -1;
    }
#define YP(val) (y0 - ((val) - ylo) / (yhi - ylo) * (y0 - y1))
    /* grid and y labels */
    for (k = 0; k <= 40; k++) {
        float yv = ylo + step * (float)k, py;
        apress_item *g;
        if (yv > yhi + step * 0.01f) break;
        py = YP(yv);
        g = apress_iv_add(v, IT_LINE);
        if (g) {
            g->x = x0;
            g->y = py;
            g->w = x1;
            g->h = py;
            g->a = 0.5f;
            g->b = k == 0 ? 0 : 2.5f;
            g->c = 2.0f;
            g->stroke = k == 0 ? th->ink2 : th->line;
        }
        apress_fmt_num(num, sizeof num, yv, dec);
        apress_text(d, v, x0 - fs * 0.5f - apress_measure(d, num, (int)strlen(num), fs * 0.85f, ROLE_BODY), py + fs * 0.3f, num,
                (int)strlen(num), fs * 0.85f, th->ink2, ROLE_BODY, 0);
    }
    if (c->zero && ylo < 0 && yhi > 0) {
        apress_item *g = apress_iv_add(v, IT_LINE);
        if (g) {
            g->x = x0;
            g->y = YP(0);
            g->w = x1;
            g->h = YP(0);
            g->a = 1.1f;
            g->stroke = th->ink;
        }
    }
    /* x positions and labels */
    {
        float xmin = 1e30f, xmax = -1e30f, px[MAX_POINTS];
        int nx = c->nx;
        if (c->numeric_x) {
            for (i = 0; i < nx; i++) {
                xmin = AP_MIN(xmin, c->xv[i]);
                xmax = AP_MAX(xmax, c->xv[i]);
            }
            if (!(xmax > xmin)) xmax = xmin + apress_fabsf(xmin) + 1;
            for (i = 0; i < nx; i++) px[i] = x0 + fs * 0.6f + (c->xv[i] - xmin) / (xmax - xmin) * (x1 - x0 - fs * 1.2f);
        } else {
            float slot = (x1 - x0) / (float)(nx > 0 ? nx : 1);
            for (i = 0; i < nx; i++) px[i] = x0 + slot * ((float)i + 0.5f);
        }
        { /* the labels: measured first (to keep every n-th when crowded), then drawn */
            int every = 1, pass;
            float maxw = 0;
            for (pass = 0; pass < 2; pass++) {
                for (i = 0; i < nx; i += every) {
                    const char *t = c->xs[i];
                    int l = c->xsl[i];
                    float w;
                    if (c->numeric_x || !t) t = num, l = apress_fmt_num(num, sizeof num, c->xv[i], 2);
                    w = apress_measure(d, t, l, fs * 0.85f, ROLE_BODY);
                    if (pass) apress_text(d, v, px[i] - w / 2, y0 + fs * 1.25f, t, l, fs * 0.85f, th->ink2, ROLE_BODY, 0);
                    else if (w > maxw) maxw = w;
                }
                while (!pass && nx / every > 1 && (maxw + fs * 0.6f) * (float)(nx / every) > (x1 - x0)) every++;
            }
        }
        if (c->labn[1]) {
            float w = apress_measure(d, c->lab[1], c->labn[1], fs * 0.9f, ROLE_BODY);
            apress_text(d, v, (x0 + x1) / 2 - w / 2, y0 + fs * 2.75f, c->lab[1], c->labn[1], fs * 0.9f, th->ink2, ROLE_BODY, 0);
        }
        /* the marks */
        for (i = 0; i < c->ns; i++) {
            series *se = &c->s[i];
            int n = se->n;
            if (c->type == 2) {
                float slot = (x1 - x0) / (float)(nx > 0 ? nx : 1), bw = slot * 0.72f / (float)c->ns, base = YP(AP_MAX(ylo, AP_MIN(0, yhi)));
                for (k = 0; k < n; k++) {
                    float bx = px[k] - slot * 0.36f + bw * (float)i, by = YP(se->v[k]);
                    apress_item *r = apress_iv_add(v, IT_RECT);
                    if (r) {
                        r->x = bx + bw * 0.08f;
                        r->w = bw * 0.84f;
                        r->y = AP_MIN(by, base);
                        r->h = apress_fabsf(base - by);
                        r->a = AP_MIN(bw * 0.15f, 2.5f);
                        r->fill = se->color;
                    }
                }
            } else {
                if (c->type == 1 && n > 1) {
                    float base = YP(AP_MAX(ylo, AP_MIN(0, yhi)));
                    apress_pb_move(&pb, px[0], base);
                    for (k = 0; k < n; k++) apress_pb_line(&pb, px[k], YP(se->v[k]));
                    apress_pb_line(&pb, px[n - 1], base);
                    apress_pb_close(&pb);
                    apress_pb_commit(d, v, &pb, with_alpha(se->color, 0.18f), 0, 0, 0);
                }
                if (c->type != 3 && n > 1) {
                    apress_pb_move(&pb, px[0], YP(se->v[0]));
                    for (k = 1; k < n; k++) apress_pb_line(&pb, px[k], YP(se->v[k]));
                    apress_pb_commit(d, v, &pb, 0, se->color, 1.7f, IF_ROUND);
                }
                for (k = 0; k < n; k++) {
                    float r = c->type == 3 ? 3.0f : 2.2f;
                    apress_pb_ellipse(&pb, px[k], YP(se->v[k]), r, r);
                    apress_pb_commit(d, v, &pb, c->type == 3 ? with_alpha(se->color, 0.85f) : th->page, se->color, 1.2f, 0);
                }
            }
            if (c->labels)
                for (k = 0; k < n; k++) {
                    float w;
                    int l = apress_fmt_num(num, sizeof num, se->v[k], dec + 1);
                    w = apress_measure(d, num, l, fs * 0.78f, ROLE_BODY);
                    apress_text(d, v, px[k] - w / 2 + (c->type == 2 ? ((float)i - (float)(c->ns - 1) / 2) * (x1 - x0) / (float)nx * 0.72f / (float)c->ns : 0),
                            YP(se->v[k]) - (se->v[k] >= 0 ? fs * 0.45f : -fs * 1.0f), num, l, fs * 0.78f, th->ink2, ROLE_BODY, 0);
                }
        }
    }
#undef YP
    apress_pb_free(&pb);
    free(c);
    *out_h = H;
    return 0;
}

/* ---------------------------------------------------------------- SVG */

/* the state an element inherits: its transform to points (a b c d e f: x' = a x + c y + e, y' = b x + d y + f) and
 * its presentation properties */
typedef struct svgst {
    float m[6];
    uint32_t fill, stroke, color; /* colours (alpha 0: none); color: currentColor */
    int fgrad, sgrad;             /* url(#id): a gradient's index, -1 none */
    float sw, op, fop, sop, fsz, don, doff;
    int round, anchor, bold, mono, preserve, hide; /* hide: inside <defs>, nothing drawn */
} svgst;

typedef struct svgmark { /* a <marker>: its box, its reference point, and the elements inside it, drawn again at each vertex */
    const char *id, *body, *be, *ts, *te;
    int idl, user, orient;        /* orient: 0 a fixed angle, 1 auto, 2 auto-start-reverse */
    float vb[4], mw, mh, rx, ry, angle;
} svgmark;

typedef struct svggrad { /* a <linearGradient>, or (R6) a <radialGradient>: its circles (fx fy fr) to (cx cy r) */
    const char *id;
    int idl, user, n, radial;
    float x1, y1, x2, y2;
    float rc[6];
    apress_pdf_stop st[8];
} svggrad;

typedef struct svgctx {
    apress_doc *d;
    apress_ivec *v;
    apress_pathb pb;
    int line, elements, depth;
    long points;
    const char *err;
    svgst *st;                    /* the state of the element being drawn */
    svgmark mk[32];
    int nmk;
    svggrad gr[32];
    int ngr;
} svgctx;

/* a number of path data or of a list; NULL when there is none */
APRESS_COLD static const char *svg_num(const char *p, const char *e, float *out) {
    char buf[64];
    int n = 0, dot = 0, exp = 0;
    char *end;
    while (p < e && (is_ws(*p) || *p == ',')) p++;
    if (p >= e) return NULL;
    if (*p == '+' || *p == '-') buf[n++] = *p++;
    while (p < e && n < 62) {
        char c = *p;
        if (c >= '0' && c <= '9') buf[n++] = c;
        else if (c == '.' && !dot && !exp) {
            dot = 1;
            buf[n++] = c;
        } else if ((c == 'e' || c == 'E') && !exp && n > 0 && p + 1 < e &&
                   ((p[1] >= '0' && p[1] <= '9') || p[1] == '-' || p[1] == '+')) {
            exp = 1;
            buf[n++] = c;
            p++;
            buf[n++] = *p;
        } else
            break;
        p++;
    }
    buf[n] = 0;
    if (n == 0 || (n == 1 && (buf[0] == '-' || buf[0] == '+' || buf[0] == '.'))) return NULL;
    *out = (float)strtod(buf, &end);
    if (!(*out == *out) || *out > 1e7f || *out < -1e7f) return NULL;
    return p;
}

/* up to max numbers of a list (a view box): how many */
APRESS_COLD static int svg_nums(const char *p, const char *e, float *f, int max) {
    int n = 0;
    while (n < max && (p = svg_num(p, e, &f[n])) != NULL) n++;
    return n;
}

/* an attribute that says userSpaceOnUse */
APRESS_COLD static int user_space(const char *s, const char *e, const char *name);

/* a point of the element's coordinates in points */
#define TX(c, x, y) ((c)->st->m[0] * (x) + (c)->st->m[2] * (y) + (c)->st->m[4])
#define TY(c, x, y) ((c)->st->m[1] * (x) + (c)->st->m[3] * (y) + (c)->st->m[5])

/* the points of the path from n0 on (built in the element's coordinates) taken through the element's transform */
APRESS_COLD static void svg_xform(svgctx *c, int n0) {
    int k;
    for (k = n0; k < c->pb.npts; k += 2) {
        float x = c->pb.pts[k], y = c->pb.pts[k + 1];
        c->pb.pts[k] = TX(c, x, y), c->pb.pts[k + 1] = TY(c, x, y);
    }
}

/* the element's scale: a length of its coordinates in points */
APRESS_COLD static float m_scale(const float *m) { return apress_sqrtf(apress_fabsf(m[0] * m[3] - m[1] * m[2])); }

/* an elliptical arc as cubic Beziers (SVG 1.1 F.6.5) */
APRESS_COLD static void svg_arc(svgctx *c, float x1, float y1, float rx, float ry, float rot, int large, int sweep, float x2, float y2) {
    float cs = apress_cosf(rot * AP_PI / 180), sn = apress_sinf(rot * AP_PI / 180), dx = (x1 - x2) / 2, dy = (y1 - y2) / 2;
    float xp = cs * dx + sn * dy, yp = -sn * dx + cs * dy, lam, num, den, co, cxp, cyp, cx, cy, th1, dth;
    int segs, k;
    rx = apress_fabsf(rx);
    ry = apress_fabsf(ry);
    if (rx < 1e-6f || ry < 1e-6f) {
        apress_pb_line(&c->pb, x2, y2);
        return;
    }
    lam = (xp * xp) / (rx * rx) + (yp * yp) / (ry * ry);
    if (lam > 1) {
        float r = apress_sqrtf(lam);
        rx *= r;
        ry *= r;
    }
    num = rx * rx * ry * ry - rx * rx * yp * yp - ry * ry * xp * xp;
    den = rx * rx * yp * yp + ry * ry * xp * xp;
    co = den > 0 && num > 0 ? apress_sqrtf(num / den) : 0;
    if (large == sweep) co = -co;
    cxp = co * rx * yp / ry;
    cyp = -co * ry * xp / rx;
    cx = cs * cxp - sn * cyp + (x1 + x2) / 2;
    cy = sn * cxp + cs * cyp + (y1 + y2) / 2;
    th1 = apress_atan2f((yp - cyp) / ry, (xp - cxp) / rx);
    dth = apress_atan2f((-yp - cyp) / ry, (-xp - cxp) / rx) - th1;
    if (sweep && dth < 0) dth += 2 * AP_PI;
    else if (!sweep && dth > 0) dth -= 2 * AP_PI;
    segs = (int)apress_ceilf(apress_fabsf(dth) / (AP_PI / 2) - 1e-4f);
    if (segs < 1) segs = 1;
    if (segs > 8) segs = 8;
    for (k = 0; k < segs; k++) {
        float a0 = th1 + dth * (float)k / (float)segs, a1 = th1 + dth * (float)(k + 1) / (float)segs, h = a1 - a0;
        float t = 4.0f / 3.0f * (apress_sinf(h / 4) / apress_cosf(h / 4));
        float c0 = apress_cosf(a0), s0 = apress_sinf(a0), c1 = apress_cosf(a1), s1 = apress_sinf(a1);
        float p1x = c0 - t * s0, p1y = s0 + t * c0, p2x = c1 + t * s1, p2y = s1 - t * c1;
#define EX(ux, uy) (cx + cs * rx * (ux) - sn * ry * (uy))
#define EY(ux, uy) (cy + sn * rx * (ux) + cs * ry * (uy))
        apress_pb_cubic(&c->pb, EX(p1x, p1y), EY(p1x, p1y), EX(p2x, p2y), EY(p2x, p2y), EX(c1, s1), EY(c1, s1));
#undef EX
#undef EY
    }
}

APRESS_COLD static int svg_path(svgctx *c, const char *p, const char *e) {
    float cx = 0, cy = 0, sx = 0, sy = 0, lcx = 0, lcy = 0, a[7];
    char cmd = 0, last = 0;
    int any = 0;
    while (p < e) {
        int rel, need, k;
        const char *q;
        while (p < e && (is_ws(*p) || *p == ',')) p++;
        if (p >= e) break;
        if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z')) {
            cmd = *p++;
            if (!strchr("MmLlHhVvCcSsQqTtAaZz", cmd)) {
                c->err = "an unknown path command";
                return -1;
            }
        } else if (!cmd) {
            c->err = "path data must start with M";
            return -1;
        }
        if (cmd == 'Z' || cmd == 'z') {
            apress_pb_close(&c->pb);
            cx = sx;
            cy = sy;
            last = 'Z';
            cmd = 0;
            continue;
        }
        rel = cmd >= 'a';
        switch (cmd | 32) {
        case 'm': case 'l': case 't': need = 2; break;
        case 'h': case 'v': need = 1; break;
        case 'c': need = 6; break;
        case 's': case 'q': need = 4; break;
        default: need = 7; break;
        }
        q = p;
        for (k = 0; k < need; k++) {
            if ((cmd | 32) == 'a' && (k == 3 || k == 4)) { /* flags: one digit, maybe without a separator */
                while (q < e && (is_ws(*q) || *q == ',')) q++;
                if (q >= e || (*q != '0' && *q != '1')) {
                    c->err = "a bad arc flag";
                    return -1;
                }
                a[k] = (float)(*q - '0');
                q++;
                continue;
            }
            q = svg_num(q, e, &a[k]);
            if (!q) {
                if (k == 0 && any) return 0; /* trailing separators */
                c->err = "a missing number in path data";
                return -1;
            }
        }
        p = q;
        any = 1;
        if (++c->points > 100000) {
            c->err = "too many path points";
            return -1;
        }
        switch (cmd | 32) {
        case 'm':
            if (rel) a[0] += cx, a[1] += cy;
            cx = sx = a[0];
            cy = sy = a[1];
            apress_pb_move(&c->pb, cx, cy);
            cmd = rel ? 'l' : 'L'; /* further pairs are lines */
            last = 'M';
            continue;
        case 'l':
            if (rel) a[0] += cx, a[1] += cy;
            cx = a[0], cy = a[1];
            apress_pb_line(&c->pb, cx, cy);
            break;
        case 'h':
            cx = rel ? cx + a[0] : a[0];
            apress_pb_line(&c->pb, cx, cy);
            break;
        case 'v':
            cy = rel ? cy + a[0] : a[0];
            apress_pb_line(&c->pb, cx, cy);
            break;
        case 'c':
            if (rel)
                for (k = 0; k < 6; k += 2) a[k] += cx, a[k + 1] += cy;
            apress_pb_cubic(&c->pb, a[0], a[1], a[2], a[3], a[4], a[5]);
            lcx = a[2], lcy = a[3], cx = a[4], cy = a[5];
            break;
        case 's': {
            float r1x = (last == 'C' || last == 'S') ? 2 * cx - lcx : cx, r1y = (last == 'C' || last == 'S') ? 2 * cy - lcy : cy;
            if (rel)
                for (k = 0; k < 4; k += 2) a[k] += cx, a[k + 1] += cy;
            apress_pb_cubic(&c->pb, r1x, r1y, a[0], a[1], a[2], a[3]);
            lcx = a[0], lcy = a[1], cx = a[2], cy = a[3];
            break;
        }
        case 'q': case 't': {
            float qx, qy, ex, ey;
            if ((cmd | 32) == 'q') {
                if (rel)
                    for (k = 0; k < 4; k += 2) a[k] += cx, a[k + 1] += cy;
                qx = a[0], qy = a[1], ex = a[2], ey = a[3];
            } else {
                if (rel) a[0] += cx, a[1] += cy;
                qx = (last == 'Q' || last == 'T') ? 2 * cx - lcx : cx;
                qy = (last == 'Q' || last == 'T') ? 2 * cy - lcy : cy;
                ex = a[0], ey = a[1];
            }
            apress_pb_cubic(&c->pb, cx + 2.0f / 3 * (qx - cx), cy + 2.0f / 3 * (qy - cy), ex + 2.0f / 3 * (qx - ex), ey + 2.0f / 3 * (qy - ey), ex, ey);
            lcx = qx, lcy = qy, cx = ex, cy = ey;
            break;
        }
        default: /* arc */
            if (rel) a[5] += cx, a[6] += cy;
            svg_arc(c, cx, cy, a[0], a[1], a[2], a[3] != 0, a[4] != 0, a[5], a[6]);
            cx = a[5], cy = a[6];
            break;
        }
        last = (char)(cmd & ~32);
    }
    return 0;
}

/* two names alike in ASCII case (R6: an HTML serializer writes viewbox, refx, markerwidth) */
APRESS_COLD static int same_name(const char *a, const char *b, int n) {
    int k;
    for (k = 0; k < n; k++)
        if ((a[k] >= 'A' && a[k] <= 'Z' ? a[k] + 32 : a[k]) != (b[k] >= 'A' && b[k] <= 'Z' ? b[k] + 32 : b[k])) return 0;
    return 1;
}

/* attributes of a tag: name="value" pairs between s and e, the names in any case (their values as they are) */
APRESS_COLD static int svg_attr(const char *s, const char *e, const char *name, const char **v, int *vl) {
    int nl = (int)strlen(name);
    const char *p = s;
    while (p < e) {
        const char *ns, *ne;
        char q;
        p = skip_ws(p, e);
        ns = p;
        while (p < e && *p != '=' && !is_ws(*p) && *p != '>' && *p != '/') p++;
        ne = p;
        p = skip_ws(p, e);
        if (p >= e || *p != '=') {
            if (p < e) p++;
            continue;
        }
        p = skip_ws(p + 1, e);
        if (p >= e || (*p != '"' && *p != '\'')) return 0;
        q = *p++;
        {
            const char *vs = p;
            while (p < e && *p != q) p++;
            if (ne - ns == nl && same_name(ns, name, nl)) {
                *v = vs;
                *vl = (int)(p - vs);
                return 1;
            }
        }
        if (p < e) p++;
    }
    return 0;
}

/* a presentation property of the element between s and e: its style="name: value" first (CSS wins over an attribute),
 * then the style sheets' rules for its class, then the attribute; var(--x) expanded; 0 when none */
APRESS_COLD static int svg_prop(svgctx *c, const char *s, const char *e, const char *name, const char **v, int *vl) {
    const char *sv;
    int sl, nl = (int)strlen(name), found = 0;
    if (svg_attr(s, e, "style", &sv, &sl)) { /* name: value; name: value */
        const char *p = sv, *pe = sv + sl;
        while (p < pe && !found) {
            const char *k = skip_ws(p, pe), *colon = k, *ve;
            while (colon < pe && *colon != ':' && *colon != ';') colon++;
            for (ve = colon; ve < pe && *ve != ';'; ve++) {}
            if (colon < pe && *colon == ':') {
                const char *ke = colon;
                while (ke > k && is_ws(ke[-1])) ke--;
                if (ke - k == nl && same_name(k, name, nl)) {
                    *v = skip_ws(colon + 1, ve);
                    *vl = (int)(ve - *v);
                    while (*vl > 0 && is_ws((*v)[*vl - 1])) (*vl)--;
                    found = 1;
                }
            }
            p = ve + 1;
        }
    }
    if (!found) found = apress_css_svg_prop(c->d, s, e, name, v, vl);
    if (!found) found = svg_attr(s, e, name, v, vl);
    if (found) apress_css_expand(c->d, v, vl);
    return found;
}

APRESS_COLD static float prop_num(svgctx *c, const char *s, const char *e, const char *name, float def) {
    const char *v;
    int vl;
    float f;
    if (svg_prop(c, s, e, name, &v, &vl) && svg_num(v, v + vl, &f)) return f;
    return def;
}

APRESS_COLD static float attr_num(const char *s, const char *e, const char *name, float def) {
    const char *v;
    int vl;
    float f;
    if (svg_attr(s, e, name, &v, &vl) && svg_num(v, v + vl, &f)) return f;
    return def;
}

APRESS_COLD static int user_space(const char *s, const char *e, const char *name) {
    const char *v;
    int vl;
    return svg_attr(s, e, name, &v, &vl) && vl == 14 && !memcmp(v, "userSpaceOnUse", 14);
}

/* a length that may be a percentage of ref (a gradient's coordinates) */
APRESS_COLD static float attr_pct(const char *s, const char *e, const char *name, float def, float ref) {
    const char *v, *q;
    int vl;
    float f;
    if (!svg_attr(s, e, name, &v, &vl) || !(q = svg_num(v, v + vl, &f))) return def;
    return q < v + vl && *q == '%' ? f / 100 * ref : f;
}

/* the index of the gradient a "url(#id)" names, -1 (said once) when it names none */
APRESS_COLD static int url_ref(svgctx *c, const char *v, int vl, int grads) {
    int k;
    while (vl > 0 && is_ws(*v)) v++, vl--;
    if (vl >= 4 && !memcmp(v, "url(", 4)) v += 4, vl -= 4;
    while (vl > 0 && (is_ws(*v) || *v == '\'' || *v == '"')) v++, vl--;
    if (vl > 0 && *v == '#') v++, vl--;
    for (k = 0; k < vl && v[k] != ')' && v[k] != '\'' && v[k] != '"' && !is_ws(v[k]); k++) {}
    vl = k;
    for (k = 0; grads && k < c->ngr; k++)
        if (c->gr[k].idl == vl && !memcmp(c->gr[k].id, v, (size_t)vl)) return k;
    for (k = 0; !grads && k < c->nmk; k++)
        if (c->mk[k].idl == vl && !memcmp(c->mk[k].id, v, (size_t)vl)) return k;
    apress_warn(c->d, c->line, "svg: url(#%.*s) names no %s", vl > 30 ? 30 : vl, v, grads ? "gradient" : "marker");
    return -1;
}

/* a colour: CSS's (names, #hex, rgb(), rgba(), transparent, currentColor), else the book's (theme names) */
APRESS_COLD static uint32_t svg_color(svgctx *c, const char *v, int vl, int *ok) {
    uint32_t k = apress_css_color(c->d, v, vl, ok);
    return *ok ? k : parse_color(c->d, v, vl, ok);
}

/* a paint: a colour, none, currentColor, inherit, or url(#gradient) */
APRESS_COLD static void svg_paintv(svgctx *c, const char *v, int vl, uint32_t *col, int *grad) {
    int ok;
    while (vl > 0 && is_ws(*v)) v++, vl--;
    if (vl >= 4 && !memcmp(v, "url(", 4)) {
        *grad = url_ref(c, v, vl, 1);
        *col = *grad >= 0 ? c->gr[*grad].st[0].rgba : 0;
        return;
    }
    if (word_in(" inherit ", v, vl) == 0) return;
    *grad = -1;
    if (word_in(" currentcolor ", v, vl) == 0) {
        *col = c->st->color;
        return;
    }
    *col = svg_color(c, v, vl, &ok);
    if (!ok) apress_warn(c->d, c->line, "svg: colour '%.*s' unknown, ink used", vl > 20 ? 20 : vl, v);
}

/* a transform list applied to m: translate, scale, rotate (about a point), matrix, one after the other */
APRESS_COLD static void svg_transform(svgctx *c, float *m, const char *v, const char *e) {
    while (v < e) {
        float a[6], t[6], r[6];
        int n = 0, k, ol;
        const char *o, *q;
        v = skip_ws(v, e);
        o = v;
        while (v < e && *v != '(' && !is_ws(*v)) v++;
        if (v == o) break;
        ol = (int)(v - o);
        k = word_in(" translate scale rotate matrix ", o, ol);
        while (v < e && *v != '(') v++;
        if (v >= e) break;
        for (q = v + 1; n < 6 && (q = svg_num(q, e, &a[n])) != NULL; n++) v = q;
        while (v < e && *v != ')') v++;
        if (v < e) v++;
        while (v < e && (is_ws(*v) || *v == ',')) v++;
        if (k < 0 || n == 0) {
            apress_warn(c->d, c->line, "svg: transform %.*s is not supported: left out", ol > 20 ? 20 : ol, o);
            continue;
        }
        t[0] = 1, t[1] = 0, t[2] = 0, t[3] = 1, t[4] = 0, t[5] = 0;
        if (k == 0) t[4] = a[0], t[5] = n > 1 ? a[1] : 0;
        else if (k == 1) t[0] = a[0], t[3] = n > 1 ? a[1] : a[0];
        else if (k == 2) {
            float co = apress_cosf(a[0] * AP_PI / 180), si = apress_sinf(a[0] * AP_PI / 180), cx = n >= 3 ? a[1] : 0, cy = n >= 3 ? a[2] : 0;
            t[0] = co, t[1] = si, t[2] = -si, t[3] = co;
            t[4] = cx - co * cx + si * cy, t[5] = cy - si * cx - co * cy;
        } else if (n == 6)
            memcpy(t, a, sizeof t);
        r[0] = m[0] * t[0] + m[2] * t[1], r[1] = m[1] * t[0] + m[3] * t[1];
        r[2] = m[0] * t[2] + m[2] * t[3], r[3] = m[1] * t[2] + m[3] * t[3];
        r[4] = m[0] * t[4] + m[2] * t[5] + m[4], r[5] = m[1] * t[4] + m[3] * t[5] + m[5];
        memcpy(m, r, sizeof r);
    }
}

/* the element's own presentation over what it inherits (and its transform) */
APRESS_COLD static void svg_style(svgctx *c, svgst *st, const char *s, const char *e) {
    const char *v;
    int vl;
    float f;
    if (svg_prop(c, s, e, "color", &v, &vl)) {
        int ok;
        uint32_t k = svg_color(c, v, vl, &ok);
        if (ok) st->color = k;
    }
    c->st = st;
    if (svg_prop(c, s, e, "fill", &v, &vl)) svg_paintv(c, v, vl, &st->fill, &st->fgrad);
    if (svg_prop(c, s, e, "stroke", &v, &vl)) svg_paintv(c, v, vl, &st->stroke, &st->sgrad);
    {
        static const char *const NP[4] = {"fill-opacity", "stroke-opacity", "stroke-width", "font-size"};
        float *fp[4];
        int k;
        fp[0] = &st->fop, fp[1] = &st->sop, fp[2] = &st->sw, fp[3] = &st->fsz;
        st->op *= prop_num(c, s, e, "opacity", 1);
        for (k = 0; k < 4; k++) *fp[k] = prop_num(c, s, e, NP[k], *fp[k]);
    }
    if (svg_prop(c, s, e, "stroke-dasharray", &v, &vl)) {
        const char *q = svg_num(v, v + vl, &f);
        st->don = q && f > 0 ? f : 0;
        st->doff = q && svg_num(q, v + vl, &f) && f > 0 ? f : st->don;
    }
    if (svg_prop(c, s, e, "stroke-linecap", &v, &vl)) st->round = word_in(" round ", v, vl) == 0;
    if (svg_prop(c, s, e, "stroke-linejoin", &v, &vl) && word_in(" round ", v, vl) == 0) st->round = 1;
    if (svg_prop(c, s, e, "text-anchor", &v, &vl)) st->anchor = word_in(" start middle end ", v, vl) < 0 ? 0 : word_in(" start middle end ", v, vl);
    if (svg_prop(c, s, e, "font-weight", &v, &vl)) st->bold = word_in(" bold bolder ", v, vl) >= 0 || (vl == 3 && v[0] >= '6');
    if (svg_prop(c, s, e, "font-family", &v, &vl)) { /* a monospaced family: "...mono..." in any case */
        int k;
        st->mono = 0;
        for (k = 0; k + 4 <= vl; k++)
            if ((v[k] | 32) == 'm' && (v[k + 1] | 32) == 'o' && (v[k + 2] | 32) == 'n' && (v[k + 3] | 32) == 'o') st->mono = 1;
    }
    if (svg_attr(s, e, "xml:space", &v, &vl)) st->preserve = word_in(" preserve ", v, vl) == 0;
    if (svg_attr(s, e, "transform", &v, &vl)) svg_transform(c, st->m, v, v + vl);
}

/* the text of an element: tags dropped, XML's entities decoded, runs of white space one space and none at the ends
 * (unless xml:space="preserve"); a copy in the arena */
APRESS_COLD static char *xml_text(apress_doc *d, const char *s, int n, int preserve, int *out) {
    char *o = (char *)apress_alloc(&d->A, (size_t)n + 1);
    int i = 0, k = 0;
    *out = 0;
    if (!o) return NULL;
    while (i < n) {
        if (s[i] == '<') {
            while (i < n && s[i] != '>') i++;
            i++;
            continue;
        }
        if (!preserve && is_ws(s[i])) {
            while (i < n && is_ws(s[i])) i++;
            if (k > 0 && i < n) o[k++] = ' ';
            continue;
        }
        if (s[i] == '&') {
            int j = i + 1, en;
            unsigned long cp = 0;
            while (j < n && j - i < 10 && s[j] != ';') j++;
            if (j < n && s[j] == ';') {
                en = word_in(" lt gt amp quot apos nbsp ", s + i + 1, j - i - 1);
                if (en >= 0) cp = en < 5 ? (unsigned char)"<>&\"'"[en] : 0xA0;
                else if (s[i + 1] == '#') cp = (s[i + 2] | 32) == 'x' ? strtoul(s + i + 3, NULL, 16) : strtoul(s + i + 2, NULL, 10);
                if (cp > 0 && cp < 0x110000) { /* never longer than the entity */
                    k += apress_utf8_put((uint32_t)cp, o + k);
                    i = j + 1;
                    continue;
                }
            }
        }
        o[k++] = s[i++];
    }
    while (!preserve && k > 0 && o[k - 1] == ' ') k--;
    o[k] = 0;
    *out = k;
    return o;
}

/* the end of an element that opened at te ("<name ...>" ... "</name>"), nested ones of the same name counted */
APRESS_COLD static const char *close_of(const char *te, const char *e, const char *name, int nl) {
    const char *p = te + 1;
    int depth = 1;
    if (te[-1] == '/') return te + 1;
    while (p < e) {
        if (*p == '<') {
            int close = p + 1 < e && p[1] == '/';
            const char *n = p + 1 + close;
            if (n + nl <= e && same_name(n, name, nl) && (n + nl == e || is_ws(n[nl]) || n[nl] == '>' || n[nl] == '/')) {
                const char *gt = n;
                while (gt < e && *gt != '>') gt++;
                if (close && --depth == 0) return gt < e ? gt + 1 : e;
                if (!close && gt > n && gt[-1] != '/') depth++;
            }
        }
        p++;
    }
    return e;
}

static void svg_elements(svgctx *c, const char *p, const char *e, const svgst *parent);

/* a <marker>, a <linearGradient> or (R6, marker 2) a <radialGradient> kept for url(#id); returns the end of the definition */
APRESS_COLD static const char *svg_def(svgctx *c, int marker, const char *ne, const char *te, const char *e) {
    const char *end = close_of(te, e, marker == 1 ? "marker" : marker ? "radialGradient" : "linearGradient", marker == 1 ? 6 : 14), *v;
    int vl;
    if (marker == 1 && c->nmk < 32) {
        svgmark *k = &c->mk[c->nmk];
        memset(k, 0, sizeof *k);
        if (!svg_attr(ne, te, "id", &k->id, &k->idl)) return end;
        k->ts = ne, k->te = te;
        k->body = te + 1, k->be = end;
        while (k->be > k->body && k->be[-1] != '<') k->be--;
        if (k->be > k->body) k->be--;
        k->mw = attr_num(ne, te, "markerWidth", 3), k->mh = attr_num(ne, te, "markerHeight", 3);
        k->rx = attr_num(ne, te, "refX", 0), k->ry = attr_num(ne, te, "refY", 0);
        k->user = user_space(ne, te, "markerUnits");
        if (svg_attr(ne, te, "orient", &v, &vl)) {
            k->orient = word_in(" auto auto-start-reverse ", v, vl) + 1;
            if (!k->orient && svg_num(v, v + vl, &k->angle)) k->angle *= AP_PI / 180;
        }
        if (svg_attr(ne, te, "viewBox", &v, &vl) && (svg_nums(v, v + vl, k->vb, 4) < 4 || k->vb[2] <= 0 || k->vb[3] <= 0)) k->vb[2] = k->vb[3] = 0;
        c->nmk++;
    } else if (marker != 1 && c->ngr < 32) {
        svggrad *g = &c->gr[c->ngr];
        const char *p;
        memset(g, 0, sizeof *g);
        if (!svg_attr(ne, te, "id", &g->id, &g->idl)) return end;
        g->user = user_space(ne, te, "gradientUnits");
        g->x1 = attr_pct(ne, te, "x1", 0, 1), g->y1 = attr_pct(ne, te, "y1", 0, 1);
        g->x2 = attr_pct(ne, te, "x2", g->user ? 0 : 1, 1), g->y2 = attr_pct(ne, te, "y2", 0, 1);
        if ((g->radial = marker == 2) != 0) { /* cx cy r (50 % 50 % 50 %), the focus fx fy fr (the centre, 0) */
            g->rc[3] = attr_pct(ne, te, "cx", 0.5f, 1), g->rc[4] = attr_pct(ne, te, "cy", 0.5f, 1), g->rc[5] = attr_pct(ne, te, "r", 0.5f, 1);
            g->rc[0] = attr_pct(ne, te, "fx", g->rc[3], 1), g->rc[1] = attr_pct(ne, te, "fy", g->rc[4], 1), g->rc[2] = attr_pct(ne, te, "fr", 0, 1);
            if (g->rc[2] < 0) g->rc[2] = 0;
            if (g->rc[5] < 0) g->rc[5] = 0;
        }
        for (p = te; p < end && g->n < 8; p++) { /* its stops: offset, stop-color, stop-opacity (attributes or style) */
            const char *se;
            svgst tmp;
            if (memcmp(p, "<stop", 5)) continue;
            for (se = p; se < end && *se != '>'; se++) {}
            memset(&tmp, 0, sizeof tmp);
            tmp.color = c->st ? c->st->color : c->d->th->ink;
            c->st = &tmp;
            g->st[g->n].offset = AP_MIN(1, attr_pct(p + 5, se, "offset", 0, 1));
            g->st[g->n].rgba = 0x000000FFu;
            if (svg_prop(c, p + 5, se, "stop-color", &v, &vl)) {
                int gg = -1;
                svg_paintv(c, v, vl, &g->st[g->n].rgba, &gg);
            }
            g->st[g->n].rgba = with_alpha(g->st[g->n].rgba, prop_num(c, p + 5, se, "stop-opacity", 1));
            g->n++;
            p = se;
        }
        if (!g->n) g->st[0].rgba = 0, g->n = 1;
        c->ngr++;
    }
    return end;
}

/* the path built so far drawn in the state's paint: its dashes, its gradient (url(#id)), its markers (marker-start,
 * marker-end) as their own elements at its ends */
APRESS_COLD static void svg_commit(svgctx *c, const char *s, const char *e, int filled) {
    svgst *st = c->st;
    const char *v;
    int vl, np = c->pb.npts, k, nops = c->pb.nops;
    float sx = 0, sy = 0, ux = 0, uy = 0, ex = 0, ey = 0, vx = 0, vy = 0, sw = st->sw * m_scale(st->m);
    uint32_t fill = filled ? with_alpha(st->fill, st->op * st->fop) : 0, stroke = with_alpha(st->stroke, st->op * st->sop);
    apress_item *it;
    svg_xform(c, 0); /* the path through the element's transform */
    if (np >= 4) { /* the ends and the directions there (the nearest other point) */
        sx = c->pb.pts[0], sy = c->pb.pts[1], ex = c->pb.pts[np - 2], ey = c->pb.pts[np - 1];
        for (k = 2; k < np && ux == 0 && uy == 0; k += 2) ux = c->pb.pts[k] - sx, uy = c->pb.pts[k + 1] - sy;
        for (k = np - 4; k >= 0 && vx == 0 && vy == 0; k -= 2) vx = ex - c->pb.pts[k], vy = ey - c->pb.pts[k + 1];
    }
    if (!np || !nops) return;
    if (filled && st->fgrad >= 0 && (fill & 255)) { /* a gradient: a native shading in the path (the stroke apart) */
        const svggrad *g = &c->gr[st->fgrad];
        apress_deco *dc = (apress_deco *)apress_alloc(&c->d->A, sizeof *dc);
        float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
        for (k = 0; k < np; k += 2) {
            x0 = AP_MIN(x0, c->pb.pts[k]), x1 = AP_MAX(x1, c->pb.pts[k]);
            y0 = AP_MIN(y0, c->pb.pts[k + 1]), y1 = AP_MAX(y1, c->pb.pts[k + 1]);
        }
        if (dc && g->radial) { /* R6: the circles in the user space (the element's transform) or the box's (a unit square onto it) */
            memcpy(dc->rc, g->rc, sizeof dc->rc);
            dc->radial = 1;
            if (g->user) memcpy(dc->m, st->m, sizeof dc->m);
            else dc->m[0] = x1 - x0, dc->m[1] = dc->m[2] = 0, dc->m[3] = y1 - y0, dc->m[4] = x0, dc->m[5] = y0;
        }
        if (dc) {
            if (g->radial) {
            } else if (g->user) dc->gx0 = TX(c, g->x1, g->y1), dc->gy0 = TY(c, g->x1, g->y1), dc->gx1 = TX(c, g->x2, g->y2), dc->gy1 = TY(c, g->x2, g->y2);
            else dc->gx0 = x0 + g->x1 * (x1 - x0), dc->gy0 = y0 + g->y1 * (y1 - y0), dc->gx1 = x0 + g->x2 * (x1 - x0), dc->gy1 = y0 + g->y2 * (y1 - y0);
            dc->nstops = g->n;
            for (k = 0; k < g->n; k++) dc->stops[k] = g->st[k], dc->stops[k].rgba = with_alpha(g->st[k].rgba, st->op * st->fop);
        }
        it = apress_pb_commit(c->d, c->v, &c->pb, fill, stroke, sw, st->round ? IF_ROUND : 0);
        if (it) it->u.path.deco = dc;
    } else
        it = apress_pb_commit(c->d, c->v, &c->pb, fill, stroke, sw, st->round ? IF_ROUND : 0);
    if (it && st->don > 0) it->b = st->don * m_scale(st->m), it->c = st->doff * m_scale(st->m);
    for (k = 0; k < 2; k++) { /* marker-start at the first point, marker-end at the last */
        float px = k ? ex : sx, py = k ? ey : sy, dx = k ? vx : ux, dy = k ? vy : uy, a, u, ms;
        int mi;
        svgst ms_st;
        const svgmark *m;
        if (!svg_prop(c, s, e, k ? "marker-end" : "marker-start", &v, &vl) || word_in(" none ", v, vl) == 0 || c->depth > 2) continue;
        if ((mi = url_ref(c, v, vl, 0)) < 0) continue;
        m = &c->mk[mi];
        a = m->orient ? apress_atan2f(dy, dx) + (m->orient == 2 && !k ? AP_PI : 0) : m->angle + apress_atan2f(st->m[1], st->m[0]);
        u = m->vb[2] > 0 ? AP_MIN(m->mw / m->vb[2], m->mh / m->vb[3]) : 1; /* the view box into the marker's box, uniformly */
        ms = (m->user ? m_scale(st->m) : sw) * u;
        memset(&ms_st, 0, sizeof ms_st); /* the marker's own state: its attributes, not the path's */
        ms_st.fill = c->d->th->ink, ms_st.fgrad = ms_st.sgrad = -1, ms_st.color = st->color;
        ms_st.sw = 1, ms_st.op = ms_st.fop = ms_st.sop = 1, ms_st.fsz = 12;
        ms_st.m[0] = ms * apress_cosf(a), ms_st.m[1] = ms * apress_sinf(a), ms_st.m[2] = -ms_st.m[1], ms_st.m[3] = ms_st.m[0];
        ms_st.m[4] = px - (ms_st.m[0] * m->rx + ms_st.m[2] * m->ry), ms_st.m[5] = py - (ms_st.m[1] * m->rx + ms_st.m[3] * m->ry);
        c->depth++;
        {
            svgst *keep = c->st;
            const float m0[6] = {ms_st.m[0], ms_st.m[1], ms_st.m[2], ms_st.m[3], ms_st.m[4], ms_st.m[5]};
            svg_style(c, &ms_st, m->ts, m->te); /* fill, stroke ... of <marker>; its transform is not its own */
            memcpy(ms_st.m, m0, sizeof m0);
            svg_elements(c, m->body, m->be, &ms_st);
            c->st = keep;
        }
        c->depth--;
    }
}

/* the elements between p and e, each in the state it inherits from parent: <g> (and <svg>) nest, <defs>, <marker> and
 * <linearGradient> define, the shapes and <text> draw */
APRESS_COLD static void svg_elements(svgctx *c, const char *p, const char *e, const svgst *parent) {
    apress_doc *d = c->d;
    svgst stack[17], *keep = c->st; /* c->st points into this frame while it runs: put back before it returns */
    int sp = 0;
    stack[0] = *parent;
    while (p < e) {
        const char *ts, *te, *ne;
        svgst st;
        int el;
        while (p < e && *p != '<') p++;
        if (p >= e) break;
        ts = p + 1;
        if (ts < e && *ts == '/') { /* a closing tag: </g> or </svg> ends a state */
            ne = ts + 1;
            while (ne < e && !is_ws(*ne) && *ne != '>') ne++;
            if (sp > 0 && word_in(" g svg a defs ", ts + 1, (int)(ne - ts - 1)) >= 0) sp--;
            while (p < e && *p != '>') p++;
            p++;
            continue;
        }
        if (ts < e && (*ts == '!' || *ts == '?')) {
            if (ts + 3 < e && !memcmp(ts, "!--", 3)) { /* a comment, whatever it holds */
                const char *q = ts + 3;
                while (q + 3 <= e && memcmp(q, "-->", 3)) q++;
                p = q + 3 <= e ? q + 3 : e;
                continue;
            }
            while (p < e && *p != '>') p++;
            p++;
            continue;
        }
        ne = ts;
        while (ne < e && !is_ws(*ne) && *ne != '>' && *ne != '/') ne++;
        te = ne;
        while (te < e && *te != '>') {
            if (*te == '"' || *te == '\'') {
                char q = *te++;
                while (te < e && *te != q) te++;
            }
            if (te < e) te++;
        }
        if (te >= e) {
            apress_warn(d, c->line, "svg: a tag is not closed");
            break;
        }
        if (++c->elements > 4000) {
            apress_warn(d, c->line, "svg: over 4000 elements: the rest dropped");
            break;
        }
        c->err = NULL;
        el = word_in(" path rect circle ellipse line polyline polygon text svg g defs marker lineargradient style title desc metadata a radialgradient ", ts,
                     (int)(ne - ts));
        if (el == 11 || el == 12 || el == 18) { /* definitions, wherever they are */
            p = svg_def(c, el == 11 ? 1 : el == 18 ? 2 : 0, ne, te, e);
            continue;
        }
        if (el >= 13 && el <= 16) { /* nothing to draw: <style> is read with the style sheets */
            p = close_of(te, e, ts, (int)(ne - ts));
            continue;
        }
        st = stack[sp];
        svg_style(c, &st, ne, te);
        st.hide |= el == 10;
        if (el == 8 || el == 9 || el == 10 || el == 17) { /* <g>, <svg>, <defs>, <a>: a state for what is inside */
            if (te[-1] != '/') {
                if (sp < 16) stack[++sp] = st;
                else apress_warn(d, c->line, "svg: groups nested deeper than 16: flattened");
            }
            p = te + 1;
            continue;
        }
        c->st = &st;
        if (st.hide) /* in <defs>: drawn only where used */
            el = el == 7 ? -2 : -3;
        if (el == 0) {
            const char *dv;
            int dl;
            if (svg_attr(ne, te, "d", &dv, &dl)) {
                if (svg_path(c, dv, dv + dl) < 0) apress_warn(d, c->line, "svg: %s: the path ends there", c->err);
                svg_commit(c, ne, te, 1);
            }
        } else if (el == 1) {
            float x = attr_num(ne, te, "x", 0), y = attr_num(ne, te, "y", 0), w = attr_num(ne, te, "width", 0), h = attr_num(ne, te, "height", 0);
            float rx = attr_num(ne, te, "rx", -1), ry = attr_num(ne, te, "ry", -1);
            if (rx < 0) rx = ry < 0 ? 0 : ry;
            if (ry < 0) ry = rx;
            if (w > 0 && h > 0) {
                float r4[4];
                r4[0] = r4[1] = r4[2] = r4[3] = rx < ry ? rx : ry; /* elliptic corners: their smaller radius */
                apress_pb_rrect4(&c->pb, x, y, w, h, r4, 0);
                svg_commit(c, ne, te, 1);
            }
        } else if (el == 2 || el == 3) {
            float cx = attr_num(ne, te, "cx", 0), cy = attr_num(ne, te, "cy", 0), r = attr_num(ne, te, "r", 0);
            float rx = attr_num(ne, te, "rx", r), ry = attr_num(ne, te, "ry", r);
            if (rx > 0 && ry > 0) {
                apress_pb_ellipse(&c->pb, cx, cy, rx, ry);
                svg_commit(c, ne, te, 1);
            }
        } else if (el == 4) {
            const char *sv;
            int sl;
            if (!(st.stroke & 255) && st.sgrad < 0 && !svg_prop(c, ne, te, "stroke", &sv, &sl)) st.stroke = d->th->ink; /* a line is seen */
            apress_pb_move(&c->pb, attr_num(ne, te, "x1", 0), attr_num(ne, te, "y1", 0));
            apress_pb_line(&c->pb, attr_num(ne, te, "x2", 0), attr_num(ne, te, "y2", 0));
            svg_commit(c, ne, te, 0);
        } else if (el == 5 || el == 6) {
            const char *pv, *q;
            int pl, first = 1;
            float x, y;
            if (svg_attr(ne, te, "points", &pv, &pl)) {
                q = pv;
                while ((q = svg_num(q, pv + pl, &x)) != NULL && (q = svg_num(q, pv + pl, &y)) != NULL) {
                    if (first) apress_pb_move(&c->pb, x, y);
                    else apress_pb_line(&c->pb, x, y);
                    first = 0;
                    if (++c->points > 100000) break;
                }
                if (el == 6) apress_pb_close(&c->pb);
                svg_commit(c, ne, te, el == 6 || svg_prop(c, ne, te, "fill", &pv, &pl));
            }
        } else if (el == 7) { /* text: its origin and its turn from the transform, its size by the transform's scale */
            const char *body = te + 1, *end = close_of(te, e, "text", 4), *be = end;
            int n0 = c->v->n, k, tn;
            float x = attr_num(ne, te, "x", 0), y = attr_num(ne, te, "y", 0), sc = m_scale(st.m), fsz = st.fsz * sc, w, ang, co, si, X, Y;
            uint32_t fill = with_alpha(st.fill, st.op * st.fop);
            char *txt;
            if (te[-1] != '/')
                while (be > body && be[-1] != '<') be--;
            if (be > body && te[-1] != '/') be--;
            if (te[-1] == '/') be = body;
            if (fsz < 1) fsz = 1;
            if (fsz > 200) fsz = 200;
            ang = apress_atan2f(st.m[1], st.m[0]);
            co = apress_cosf(ang), si = apress_sinf(ang);
            txt = xml_text(d, body, (int)(be - body), st.preserve, &tn);
            w = apress_measure(d, txt, tn, fsz, st.mono ? ROLE_MONO : ROLE_BODY);
            w = (float)st.anchor * w / 2; /* text-anchor: start, middle, end */
            X = TX(c, x, y) - w * co;
            Y = TY(c, x, y) - w * si;
            apress_text(d, c->v, X, Y, txt, tn, fsz, fill, st.mono ? ROLE_MONO : ROLE_BODY, st.bold ? IF_BOLD : 0);
            for (k = n0; (ang > 1e-4f || ang < -1e-4f) && k < c->v->n; k++) { /* each run along the turned baseline */
                float o = c->v->p[k].x - X;
                c->v->p[k].x = X + o * co;
                c->v->p[k].y = Y + o * si;
                c->v->p[k].b = ang;
            }
            p = end;
            continue;
        } else if (el == -2) { /* a <text> in <defs> */
            p = close_of(te, e, "text", 4);
            continue;
        } else if (el == -1) {
            apress_warn(d, c->line, "svg: <%.*s> is not drawn", (int)(ne - ts) > 20 ? 20 : (int)(ne - ts), ts);
        }
        p = te + 1;
    }
    c->st = keep;
}

APRESS_COLD int apress_svg(apress_doc *d, const char *src, int len, const char *arg, float width, apress_ivec *v, float *out_h, int line) {
    svgctx sc, *c = &sc;
    svgst root;
    apress_item *clip;
    const char *e = src + len;
    float vbw = 0, vbh = 0, vbx = 0, vby = 0, maxh = d->ch * 0.8f, s, sy;
    int full = arg && !strncmp(arg, "full", 4); /* fullbleed: the view box onto the whole page */
    memset(c, 0, sizeof *c);
    c->d = d;
    c->v = v;
    c->line = line;
    /* the view box: "viewbox=W H", "W H", or <svg viewBox="x y W H"> */
    if (arg && *arg) {
        const char *a = arg, *ae = arg + strlen(arg), *eq = strchr(arg, '=');
        float f[4];
        int n = svg_nums(eq ? eq + 1 : a, ae, f, 4);
        if (n == 2) vbw = f[0], vbh = f[1];
        else if (n == 4) vbx = f[0], vby = f[1], vbw = f[2], vbh = f[3];
    }
    {
        const char *t = src;
        while (t + 4 < e && memcmp(t, "<svg", 4)) t++;
        if (t + 4 < e) {
            const char *te = t;
            const char *vv;
            int vl;
            while (te < e && *te != '>') te++;
            float f[4];
            if (svg_attr(t + 4, te, "viewBox", &vv, &vl)) {
                if (svg_nums(vv, vv + vl, f, 4) == 4) vbx = f[0], vby = f[1], vbw = f[2], vbh = f[3];
            } else if (vbw <= 0) {
                vbw = attr_num(t + 4, te, "width", 0);
                vbh = attr_num(t + 4, te, "height", 0);
            }
        }
    }
    if (!(vbw > 0 && vbh > 0)) {
        apress_warn(d, line, "svg: no view box (::: svg viewbox=W H): 400 x 200 assumed");
        vbw = 400;
        vbh = 200;
    }
    s = width / vbw;
    if (!full && vbh * s > maxh) s = maxh / vbh;
    sy = full ? d->ph / vbh : s;
    memset(&root, 0, sizeof root);
    root.m[0] = s, root.m[3] = sy, root.m[4] = (width - vbw * s) / 2 - vbx * s, root.m[5] = -vby * sy;
    root.fill = d->th->ink, root.color = d->th->ink, root.fgrad = root.sgrad = -1;
    root.sw = 1, root.op = root.fop = root.sop = 1, root.fsz = 12;
    apress_css_svg_root(d, &root.color);
    /* the view box clips what is drawn (SVG's overflow: hidden) */
    if ((clip = apress_iv_add(v, IT_CLIP)) != NULL) clip->x = root.m[4] + vbx * s, clip->y = root.m[5] + vby * sy, clip->w = vbw * s, clip->h = vbh * sy;
    svg_elements(c, src, e, &root);
    apress_iv_add(v, IT_UNCLIP);
    apress_pb_free(&c->pb);
    *out_h = vbh * sy;
    return 0;
}

#undef TX
#undef TY
