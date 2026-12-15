/*
 * apress_parse.c - the Markdown+ book: an arena, lint messages, the YAML frontmatter, blocks
 * (headings with {#id}, paragraphs, nested lists with task boxes, quotes, fenced and indented
 * code, GFM tables, $$ math $$ with \tag, ::: containers nested to any depth, pagebreaks, the
 * {{toc}} placeholder, images, footnote definitions) and inlines (**bold**, *italic*,
 * ==highlight==, ~~strike~~, `code`, $math$, [links](#anchor), autolinks, [^footnotes], hard
 * breaks, backslash escapes), plus the token classes of code in seven languages.
 *
 * Never fails on malformed input: an unclosed fence, container or marker becomes text and a
 * lint message; nesting deeper than 32 containers or 16 inline levels is read as text.
 */
#include "apress_internal.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------------- arena */

struct apress_chunk {
    apress_chunk *next;
    size_t size, used;
    double align; /* the data that follows is 8-aligned */
};

APRESS_COLD void *apress_alloc(apress_arena *a, size_t n) {
    apress_chunk *c = a->head;
    void *p;
    if (n > ((size_t)-1) / 4) {
        a->oom = 1;
        return NULL;
    }
    n = (n + 7) & ~(size_t)7;
    if (!c || c->size - c->used < n) {
        size_t sz = n > 49152 ? n : 65536 - sizeof(apress_chunk);
        c = (apress_chunk *)malloc(sizeof(apress_chunk) + sz);
        if (!c) {
            a->oom = 1;
            return NULL;
        }
        c->size = sz;
        c->used = 0;
        if (n > 49152 && a->head) { /* a big block goes behind the current chunk */
            c->next = a->head->next;
            a->head->next = c;
        } else {
            c->next = a->head;
            a->head = c;
        }
        a->total += sz;
    }
    p = (char *)(c + 1) + c->used;
    c->used += n;
    memset(p, 0, n);
    return p;
}

APRESS_COLD char *apress_strndup(apress_arena *a, const char *s, size_t n) {
    char *d = (char *)apress_alloc(a, n + 1);
    if (!d) return NULL;
    if (n) memcpy(d, s, n);
    d[n] = 0;
    return d;
}

APRESS_COLD void apress_arena_free(apress_arena *a) {
    apress_chunk *c = a->head;
    while (c) {
        apress_chunk *n = c->next;
        free(c);
        c = n;
    }
    a->head = NULL;
    a->total = 0;
}

APRESS_COLD void apress_warn(apress_doc *d, int line, const char *fmt, ...) {
    char msg[300];
    int k = 0;
    va_list ap;
    if (d->nwarn >= 200) return;
    if (d->nwarn == 199) {
        line = 0;
        fmt = "more messages were dropped";
    }
    if (line > 0) k = snprintf(msg, sizeof msg, "line %d: ", line);
    va_start(ap, fmt);
    vsnprintf(msg + k, sizeof msg - (size_t)k, fmt, ap);
    va_end(ap);
    for (k = 0; k < d->nwarn; k++) /* said once: a second pass of the layout (math measured twice) repeats nothing */
        if (!strcmp(d->warn[k], msg)) return;
    if (d->nwarn == d->cwarn) {
        int nc = d->cwarn ? d->cwarn * 2 : 16;
        char **w = (char **)realloc(d->warn, (size_t)nc * sizeof(char *));
        if (!w) return;
        d->warn = w;
        d->cwarn = nc;
    }
    d->warn[d->nwarn] = apress_strndup(&d->A, msg, strlen(msg));
    if (d->warn[d->nwarn]) d->nwarn++;
}

/* ---------------------------------------------------------------- lines */

typedef struct pline {
    const char *s;
    int len;
} pline;

/* an index of the strings of an array, each the first member of an element of stride bytes: FNV-1a, open
 * addressing in a power of two at most half full, entries the element's index + 1 */
typedef struct sindex {
    int *tab, cap;
} sindex;

typedef struct pstate {
    apress_doc *d;
    apress_arena *A;
    apress_source *out;
    const char *text;
    const size_t *starts; /* the offset of every source line */
    int nstarts;
    const char **slugs;
    int nslugs, cslugs;
    sindex sx, fx;        /* the slugs' index, the footnotes' */
    int nfn, cfn;
    int depth;
} pstate;

APRESS_COLD static int line_no(const pstate *P, const char *s) {
    size_t off;
    int lo = 0, hi = P->nstarts - 1;
    if (!s || s < P->text || s > P->text + P->d->text_len) return 0;
    off = (size_t)(s - P->text);
    while (lo < hi) {
        int mid = (lo + hi + 1) / 2;
        if (P->starts[mid] <= off) lo = mid;
        else hi = mid - 1;
    }
    return lo + 1;
}

APRESS_COLD static int indent_of(pline l) {
    int c = 0, i;
    for (i = 0; i < l.len; i++) {
        if (l.s[i] == ' ') c++;
        else if (l.s[i] == '\t') c = (c / 4 + 1) * 4;
        else break;
    }
    return c;
}

APRESS_COLD static pline strip_cols(pline l, int cols) {
    int c = 0;
    while (l.len > 0 && c < cols && (l.s[0] == ' ' || l.s[0] == '\t')) {
        c = l.s[0] == '\t' ? (c / 4 + 1) * 4 : c + 1;
        l.s++;
        l.len--;
    }
    return l;
}

APRESS_COLD static pline trim(pline l) {
    while (l.len > 0 && (l.s[0] == ' ' || l.s[0] == '\t')) l.s++, l.len--;
    while (l.len > 0 && (l.s[l.len - 1] == ' ' || l.s[l.len - 1] == '\t')) l.len--;
    return l;
}

APRESS_COLD static int is_blank(pline l) { return trim(l).len == 0; }

APRESS_COLD static int starts(pline l, const char *p) {
    int n = (int)strlen(p);
    return l.len >= n && !memcmp(l.s, p, (size_t)n);
}

/* the index of s (n bytes) in a list of words between spaces, " a b c ", or -1; ci: s's ASCII
 * capitals match the list's small letters */
APRESS_COLD int apress_word_index(const char *list, const char *s, int n, int ci) {
    int i, k;
    for (i = 0;; i++) {
        const char *w = list + 1, *e = strchr(w, ' ');
        if (!e) return -1;
        for (k = 0; k < n && w + k < e; k++) {
            char x = s[k];
            if (ci && x >= 'A' && x <= 'Z') x = (char)(x + 32);
            if (x != w[k]) break;
        }
        if (k == n && w + k == e) return i;
        list = e;
    }
}

APRESS_COLD static int hexd(char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; }

APRESS_COLD int apress_color(const char *s, int n, uint32_t *out) {
    uint32_t v = 0;
    int i;
    while (n > 0 && (*s == ' ' || *s == '\t')) s++, n--;
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t')) n--;
    if (n == 4 || n == 7 || n == 9) {
        if (s[0] != '#') return -1;
        for (i = 1; i < n; i++) {
            int h = hexd(s[i]);
            if (h < 0) return -1;
            v = v << 4 | (uint32_t)h;
            if (n == 4) v = v << 4 | (uint32_t)h; /* #rgb: each digit twice */
        }
        *out = n == 9 ? v : v << 8 | 0xFFu;
        return 0;
    }
    if (n > 5 && (((s[0] | 32) == 'r' && (s[1] | 32) == 'g' && (s[2] | 32) == 'b') || ((s[0] | 32) == 'h' && (s[1] | 32) == 's' && (s[2] | 32) == 'l'))) {
        /* rgb(r, g, b), rgba(r, g, b, a), and (R6) hsl(), hsla(), CSS Color 4's rgb(r g b / a), hsl(h s l / a): parts by commas or
         * spaces, a channel or the alpha in per cent, the hue in deg, turn, rad or grad */
        double c[4] = {0, 0, 0, 1};
        const char *p = s + 3 + ((s[3] | 32) == 'a'), *e = s + n;
        int k = 0, hsl = (s[0] | 32) == 'h';
        if (p >= e || *p != '(' || e[-1] != ')') return -1;
        for (p++; k < 4 && p < e && *p != ')'; k++) {
            char *q;
            c[k] = strtod(p, &q);
            if (q == p) return -1;
            p = q;
            if (p < e && *p == '%') c[k] = k == 3 ? c[k] / 100 : hsl ? c[k] : c[k] * 2.55, p++;
            else if (hsl && k == 0 && e - p >= 3 && (p[0] | 32) == 'd' && (p[1] | 32) == 'e' && (p[2] | 32) == 'g') p += 3;
            else if (hsl && k == 0 && e - p >= 4 && !memcmp(p, "turn", 4)) c[0] *= 360, p += 4;
            else if (hsl && k == 0 && e - p >= 4 && !memcmp(p, "grad", 4)) c[0] *= 0.9, p += 4;
            else if (hsl && k == 0 && e - p >= 3 && !memcmp(p, "rad", 3)) c[0] *= 57.29577951308232, p += 3;
            while (p < e && (*p == ' ' || *p == ',' || *p == '/' || *p == '\t')) p++;
        }
        if (k < 3 || (p < e && *p != ')')) return -1;
        if (hsl) { /* W3C's HSL to sRGB */
            double h = c[0] / 360, sat = c[1] / 100, l = c[2] / 100, t2, t1, hh[3];
            sat = sat < 0 ? 0 : sat > 1 ? 1 : sat, l = l < 0 ? 0 : l > 1 ? 1 : l;
            h -= (double)(long)h;
            if (h < 0) h += 1;
            t2 = l <= 0.5 ? l * (sat + 1) : l + sat - l * sat, t1 = l * 2 - t2;
            hh[0] = h + 1.0 / 3, hh[1] = h, hh[2] = h - 1.0 / 3;
            for (i = 0; i < 3; i++) {
                double x = hh[i] < 0 ? hh[i] + 1 : hh[i] > 1 ? hh[i] - 1 : hh[i];
                c[i] = 255 * (x * 6 < 1 ? t1 + (t2 - t1) * x * 6 : x * 2 < 1 ? t2 : x * 3 < 2 ? t1 + (t2 - t1) * (2.0 / 3 - x) * 6 : t1);
            }
        }
        for (i = 0, v = 0; i < 4; i++) {
            double x = i < 3 ? c[i] : c[3] * 255.0;
            v = v << 8 | (uint32_t)(x < 0 ? 0 : x > 255 ? 255 : x + 0.5);
        }
        *out = v;
        return 0;
    }
    return -1;
}

APRESS_COLD int apress_colors(const char *s, int n, uint32_t *c0, uint32_t *c1) {
    int k = 0;
    *c1 = 0;
    if (apress_color(s, n, c0) == 0) return 1;
    while (k < n && s[k] != ',' && !(k > 1 && s[k] == ' ' && s[0] == '#')) k++;
    if (k < n && apress_color(s, k, c0) == 0 && apress_color(s + k + 1, n - k - 1, c1) == 0) return 2;
    return 0;
}

/* the colours of capsules: a name after @, or a colour */
APRESS_COLD static int pill_color(const char *s, int n, uint32_t *out) {
    static const uint32_t C[] = {0x0F766EFFu, 0xB91C1CFFu, 0xB45309FFu, 0x1D4ED8FFu, 0x1E3A5FFFu, 0x15803DFFu, 0x475569FFu, 0x7C3AEDFFu};
    int k = s[0] == '@' ? apress_word_index(" teal red amber blue navy green gray purple ", s + 1, n - 1, 1) : -1;
    if (k >= 0) *out = C[k];
    return k >= 0 || (s[0] == '#' && apress_color(s, n, out) == 0);
}

APRESS_COLD static int eq_ci(const char *a, int n, const char *b) {
    int i;
    if ((int)strlen(b) != n) return 0;
    for (i = 0; i < n; i++) {
        char x = a[i];
        if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
        if (x != b[i]) return 0;
    }
    return 1;
}

/* the braces of a [text]{...} capsule: pill (the accent, 0) or badge (slate), and a colour (@teal, #hex) after it */
APRESS_COLD static int span_pill(const char *s, int n, uint32_t *out) {
    int k = 0, w, kind;
    while (k < n && s[k] == ' ') k++;
    for (w = k; w < n && s[w] != ' '; w++) {}
    kind = apress_word_index(" pill .pill badge .badge ", s + k, w - k, 1);
    if (kind < 0) return 0;
    *out = kind >= 2 ? 0x475569FFu : 0;
    while (w < n && s[w] == ' ') w++;
    for (k = n; k > w && s[k - 1] == ' '; k--) {}
    return k == w || pill_color(s + w, k - w, out);
}

/* a heading's attribute word .notoc (or notoc) at the end of s: its length with the spaces before it, else 0 */
APRESS_COLD static int notoc_tail(const char *s, int n) {
    int k = n;
    while (k > 0 && s[k - 1] != ' ') k--;
    if (!eq_ci(s + k, n - k, ".notoc") && !eq_ci(s + k, n - k, "notoc")) return 0;
    while (k > 0 && s[k - 1] == ' ') k--;
    return n - k;
}

/* a fence: ``` or ~~~ (3+); *ch, *n its character and length, *info the rest */
APRESS_COLD static int is_fence(pline l, char *ch, int *n, pline *info) {
    pline t = trim(l);
    int k = 0;
    if (indent_of(l) > 3 || t.len < 3 || (t.s[0] != '`' && t.s[0] != '~')) return 0;
    while (k < t.len && t.s[k] == t.s[0]) k++;
    if (k < 3) return 0;
    if (ch) *ch = t.s[0];
    if (n) *n = k;
    if (info) {
        info->s = t.s + k;
        info->len = t.len - k;
        *info = trim(*info);
        if (t.s[0] == '`' && memchr(info->s, '`', (size_t)info->len)) return 0;
    }
    return 1;
}

APRESS_COLD static int is_closing_fence(pline l, char ch, int n) {
    pline t = trim(l);
    int k = 0;
    if (indent_of(l) > 3) return 0;
    while (k < t.len && t.s[k] == ch) k++;
    return k >= n && k == t.len;
}

/* ":::" with a name (opener: *name, *arg) or alone (closer, returns 2) */
APRESS_COLD static int is_div(pline l, pline *name, pline *arg) {
    pline t = trim(l);
    int k = 0;
    if (t.len < 3 || t.s[0] != ':') return 0;
    while (k < t.len && t.s[k] == ':') k++;
    if (k < 3) return 0;
    t.s += k;
    t.len -= k;
    t = trim(t);
    if (!t.len) return 2;
    if (name) {
        int j = 0;
        while (j < t.len && t.s[j] != ' ' && t.s[j] != '\t' && t.s[j] != '{') j++;
        name->s = t.s;
        name->len = j;
        if (arg) {
            arg->s = t.s + j;
            arg->len = t.len - j;
            *arg = trim(*arg);
        }
    }
    return 1;
}

APRESS_COLD static int is_hr(pline l) {
    pline t = trim(l);
    int i, n = 0;
    char c;
    if (indent_of(l) > 3 || t.len < 3) return 0;
    c = t.s[0];
    if (c != '-' && c != '*' && c != '_') return 0;
    for (i = 0; i < t.len; i++) {
        if (t.s[i] == c) n++;
        else if (t.s[i] != ' ' && t.s[i] != '\t') return 0;
    }
    return n >= 3;
}

APRESS_COLD static int is_pagebreak(pline l) {
    pline t = trim(l);
    return (t.len >= 13 && starts(t, "---") && eq_ci(t.s, t.len, "---pagebreak---")) || eq_ci(t.s, t.len, "\\pagebreak") ||
           eq_ci(t.s, t.len, "\\newpage") || eq_ci(t.s, t.len, "<!-- pagebreak -->");
}

/* a heading: its level (1 - 6), *rest the text */
APRESS_COLD static int is_heading(pline l, pline *rest) {
    pline t = trim(l);
    int n = 0;
    if (indent_of(l) > 3) return 0;
    while (n < t.len && t.s[n] == '#') n++;
    if (n < 1 || n > 6 || (n < t.len && t.s[n] != ' ' && t.s[n] != '\t')) return 0;
    rest->s = t.s + n;
    rest->len = t.len - n;
    *rest = trim(*rest);
    /* closing #s */
    {
        int e = rest->len;
        while (e > 0 && rest->s[e - 1] == '#') e--;
        if (e == 0 || rest->s[e - 1] == ' ') {
            rest->len = e;
            *rest = trim(*rest);
        }
    }
    return n;
}

/* a list marker: 1 bullet, 2 ordered; *content the column where the text starts */
APRESS_COLD static int list_marker(pline l, int *content, int *number, char *mark) {
    pline t = strip_cols(l, 3);
    int ind = indent_of(l), k = 0;
    if (ind > 12) return 0;
    t = strip_cols(l, ind);
    if (t.len >= 1 && (t.s[0] == '-' || t.s[0] == '*' || t.s[0] == '+')) {
        if (t.len == 1 || t.s[1] == ' ' || t.s[1] == '\t') {
            if (is_hr(l)) return 0;
            *content = ind + 2;
            if (mark) *mark = t.s[0];
            return 1;
        }
        return 0;
    }
    while (k < t.len && k < 9 && t.s[k] >= '0' && t.s[k] <= '9') k++;
    if (k >= 1 && k < t.len && (t.s[k] == '.' || t.s[k] == ')') && (k + 1 == t.len || t.s[k + 1] == ' ' || t.s[k + 1] == '\t')) {
        if (number) *number = atoi(t.s);
        *content = ind + k + 2;
        if (mark) *mark = t.s[k];
        return 2;
    }
    return 0;
}

APRESS_COLD static int is_table_delim(pline l) {
    pline t = trim(l);
    int i, dashes = 0, pipes = 0;
    if (!t.len) return 0;
    for (i = 0; i < t.len; i++) {
        char c = t.s[i];
        if (c == '-') dashes++;
        else if (c == '|') pipes++;
        else if (c != ':' && c != ' ' && c != '\t') return 0;
    }
    return dashes >= 1 && (pipes >= 1 || t.s[0] == ':');
}

APRESS_COLD static int is_fndef(pline l, pline *id, pline *rest) {
    pline t = trim(l);
    int i;
    if (indent_of(l) > 3 || t.len < 5 || t.s[0] != '[' || t.s[1] != '^') return 0;
    for (i = 2; i < t.len && t.s[i] != ']'; i++)
        if (t.s[i] == ' ' || t.s[i] == '[') return 0;
    if (i + 1 >= t.len || t.s[i + 1] != ':' || i == 2) return 0;
    id->s = t.s + 2;
    id->len = i - 2;
    rest->s = t.s + i + 2;
    rest->len = t.len - i - 2;
    *rest = trim(*rest);
    return 1;
}

/* ---------------------------------------------------------------- frontmatter */

APRESS_COLD static const char *fm_value(pstate *P, pline v) {
    v = trim(v);
    if (v.len >= 2 && ((v.s[0] == '"' && v.s[v.len - 1] == '"') || (v.s[0] == '\'' && v.s[v.len - 1] == '\''))) {
        v.s++;
        v.len -= 2;
    }
    return apress_strndup(P->A, v.s, (size_t)v.len);
}

/* a switch: 1 (true yes on 1), 0 (false no off 0), else a message and -1 (not set) */
APRESS_COLD static int fm_bool(pstate *P, int line, pline v) {
    int k;
    v = trim(v);
    k = apress_word_index(" true yes on 1 false no off 0 ", v.s, v.len, 1);
    if (k < 0) apress_warn(P->d, line, "frontmatter: '%.*s' is not a boolean", v.len > 40 ? 40 : v.len, v.s);
    return k < 0 ? -1 : k < 4;
}

APRESS_COLD static int frontmatter(pstate *P, pline *lines, int n) {
    apress_meta *m = &P->out->meta;
    int i;
    m->toc = m->number_headings = m->equation_numbers = -1;
    if (n < 2 || !eq_ci(trim(lines[0]).s, trim(lines[0]).len, "---")) return 0;
    for (i = 1; i < n; i++) {
        pline t = trim(lines[i]);
        if (eq_ci(t.s, t.len, "---") || eq_ci(t.s, t.len, "...")) return i + 1;
    }
    if (i == n) {
        apress_warn(P->d, 1, "the frontmatter is not closed by ---: read as text");
        return 0;
    }
    return 0;
}

/* the frontmatter's keys: 38 strings (12, then the design tokens of R3 and R4, the emoji font and style sheets of R5, the
 * publishing metadata of 1.1's EPUB), then three switches */
static const char FM_KEYS[] = " title subtitle author date page margin theme header footer font mono lang primary accent page_bg card_bg "
                              "ink ink2 line code_theme heading_style table_style figure_frame toc_depth toc_style strong_mark "
                              "font_synthesis font_size line_height density toc_subtitle emoji_font style identifier publisher rights description "
                              "cover_image toc number_headings equation_numbers ";
#define FM_STRINGS 38
static const unsigned short FM_OFF[41] = {
    offsetof(apress_meta, title),       offsetof(apress_meta, subtitle),      offsetof(apress_meta, author),
    offsetof(apress_meta, date),        offsetof(apress_meta, page),          offsetof(apress_meta, margin),
    offsetof(apress_meta, theme),       offsetof(apress_meta, header),        offsetof(apress_meta, footer),
    offsetof(apress_meta, font),        offsetof(apress_meta, mono),          offsetof(apress_meta, lang),
    offsetof(apress_meta, primary),     offsetof(apress_meta, accent),        offsetof(apress_meta, page_bg),
    offsetof(apress_meta, card_bg),     offsetof(apress_meta, ink),           offsetof(apress_meta, ink2),
    offsetof(apress_meta, line),        offsetof(apress_meta, code_theme),    offsetof(apress_meta, heading_style),
    offsetof(apress_meta, table_style), offsetof(apress_meta, figure_frame),  offsetof(apress_meta, toc_depth),
    offsetof(apress_meta, toc_style),   offsetof(apress_meta, strong_mark),   offsetof(apress_meta, font_synthesis),
    offsetof(apress_meta, font_size),   offsetof(apress_meta, line_height),   offsetof(apress_meta, density),
    offsetof(apress_meta, toc_subtitle), offsetof(apress_meta, emoji_font), offsetof(apress_meta, style), offsetof(apress_meta, identifier),
    offsetof(apress_meta, publisher),   offsetof(apress_meta, rights),        offsetof(apress_meta, description),
    offsetof(apress_meta, cover_image), offsetof(apress_meta, toc),
    offsetof(apress_meta, number_headings), offsetof(apress_meta, equation_numbers)};

APRESS_COLD static void frontmatter_keys(pstate *P, pline *lines, int end) {
    apress_meta *m = &P->out->meta;
    int i, k;
    for (i = 1; i < end - 1; i++) {
        pline t = trim(lines[i]), key, val;
        const char *c;
        if (!t.len || t.s[0] == '#') continue;
        c = (const char *)memchr(t.s, ':', (size_t)t.len);
        if (!c) {
            apress_warn(P->d, i + 1, "frontmatter: no key: value");
            continue;
        }
        key.s = t.s;
        key.len = (int)(c - t.s);
        key = trim(key);
        val.s = c + 1;
        val.len = (int)(t.s + t.len - (c + 1));
        k = apress_word_index(FM_KEYS, key.s, key.len, 1);
        if (k < 0) apress_warn(P->d, i + 1, "frontmatter: unknown key '%.*s'", key.len > 40 ? 40 : key.len, key.s);
        else if (k < FM_STRINGS) *(const char **)((char *)m + FM_OFF[k]) = fm_value(P, val);
        else *(int *)((char *)m + FM_OFF[k]) = fm_bool(P, i + 1, val);
    }
}

/* ---------------------------------------------------------------- inlines */

APRESS_COLD static apress_inline *new_inline(pstate *P, int kind, int style, const char *s, int len) {
    apress_inline *in = (apress_inline *)apress_alloc(P->A, sizeof *in);
    if (!in) return NULL;
    in->kind = kind;
    in->style = style;
    in->s = s;
    in->len = len;
    return in;
}

typedef struct ilist {
    apress_inline *head, *tail;
} ilist;

APRESS_COLD static void il_add(ilist *l, apress_inline *in) {
    if (!in) return;
    if (l->tail) l->tail->next = in;
    else l->head = in;
    l->tail = in;
    while (l->tail->next) l->tail = l->tail->next;
}

APRESS_COLD static int is_punct(char c) { return (c >= 33 && c <= 47) || (c >= 58 && c <= 64) || (c >= 91 && c <= 96) || (c >= 123 && c <= 126); }
APRESS_COLD static int is_space(char c) { return c == ' ' || c == '\t' || c == '\n'; }
APRESS_COLD static int is_alnum(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }

/* the end of a code span opened by k backticks at s[i]; -1 when unclosed */
APRESS_COLD static int code_end(const char *s, int len, int i, int k) {
    int j = i + k;
    while (j < len) {
        if (s[j] == '`') {
            int m = 0;
            while (j + m < len && s[j + m] == '`') m++;
            if (m == k) return j;
            j += m;
        } else
            j++;
    }
    return -1;
}

APRESS_COLD static int math_end(const char *s, int len, int i) {
    int j;
    if (i + 1 >= len || is_space(s[i + 1]) || s[i + 1] == '$') return -1;
    for (j = i + 1; j < len; j++) {
        if (s[j] == '\\') {
            j++;
            continue;
        }
        if (s[j] == '\n' && j + 1 < len && s[j + 1] == '\n') return -1;
        if (s[j] == '$') {
            if (is_space(s[j - 1])) return -1;
            if (j + 1 < len && s[j + 1] >= '0' && s[j + 1] <= '9') return -1;
            return j;
        }
    }
    return -1;
}

/* the closing delimiter of mark (length mk) opened at i: skips code spans, math and escapes */
APRESS_COLD static int find_close(const char *s, int len, int i, const char *mark, int mk) {
    int j = i + mk;
    if (j >= len || is_space(s[j])) return -1;
    while (j + mk <= len) {
        char c = s[j];
        if (c == '\\') {
            j += 2;
            continue;
        }
        if (c == '`') {
            int k = 0, e;
            while (j + k < len && s[j + k] == '`') k++;
            e = code_end(s, len, j, k);
            j = e < 0 ? j + k : e + k;
            continue;
        }
        if (c == '$') {
            int e = math_end(s, len, j);
            if (e > 0) {
                j = e + 1;
                continue;
            }
        }
        if (!memcmp(s + j, mark, (size_t)mk) && j > i + mk && !is_space(s[j - 1])) {
            if (mk == 1 && (mark[0] == '*' || mark[0] == '_')) {
                /* a single * is not half of ** */
                if (j + 1 < len && s[j + 1] == mark[0]) {
                    j += 2;
                    continue;
                }
                if (mark[0] == '_' && j + 1 < len && is_alnum(s[j + 1])) {
                    j++;
                    continue;
                }
            }
            return j;
        }
        j++;
    }
    return -1;
}

static apress_inline *parse_inlines(pstate *P, const char *s, int len, int style, const char *href, int depth);
static int take_attrs(pstate *P, const char *s, int n, const char **cls, const char **id, char **rest);

APRESS_COLD static void add_text(pstate *P, ilist *l, const char *s, int len, int style, const char *href) {
    apress_inline *in;
    if (len <= 0) return;
    in = new_inline(P, IL_TEXT, style, s, len);
    if (in) in->href = href;
    il_add(l, in);
}

/* a link destination: [text](dest "title") -> dest; returns the index after ')' or -1 */
APRESS_COLD static int link_dest(const char *s, int len, int i, int *ds, int *dl) {
    int j = i, depth = 0;
    if (j >= len || s[j] != '(') return -1;
    j++;
    while (j < len && s[j] == ' ') j++;
    *ds = j;
    if (j < len && s[j] == '<') {
        int e = j + 1;
        while (e < len && s[e] != '>' && s[e] != '\n') e++;
        if (e >= len || s[e] != '>') return -1;
        *ds = j + 1;
        *dl = e - j - 1;
        j = e + 1;
    } else {
        while (j < len && !is_space(s[j])) {
            if (s[j] == '(') depth++;
            else if (s[j] == ')') {
                if (!depth) break;
                depth--;
            }
            j++;
        }
        *dl = j - *ds;
    }
    while (j < len && s[j] == ' ') j++;
    if (j < len && (s[j] == '"' || s[j] == '\'')) { /* a title: ignored */
        char q = s[j++];
        while (j < len && s[j] != q) j++;
        if (j >= len) return -1;
        j++;
        while (j < len && s[j] == ' ') j++;
    }
    if (j >= len || s[j] != ')') return -1;
    return j + 1;
}

/* the matching ']' of a link text opened at i; -1 */
APRESS_COLD static int bracket_end(const char *s, int len, int i) {
    int j, depth = 0;
    for (j = i; j < len; j++) {
        if (s[j] == '\\') {
            j++;
            continue;
        }
        if (s[j] == '`') {
            int k = 0, e;
            while (j + k < len && s[j + k] == '`') k++;
            e = code_end(s, len, j, k);
            if (e > 0) j = e + k - 1;
            continue;
        }
        if (s[j] == '[') depth++;
        else if (s[j] == ']') {
            if (--depth == 0) return j;
        }
    }
    return -1;
}

/* FNV-1a of n bytes, and of a C string */
APRESS_COLD static unsigned hash_n(const char *s, int n) {
    unsigned h = 2166136261u;
    while (n-- > 0) h = (h ^ (unsigned char)*s++) * 16777619u;
    return h;
}

APRESS_COLD unsigned apress_hash(const char *s) { return hash_n(s, (int)strlen(s)); }

#define SKEY(base, stride, k) (*(const char *const *)(const void *)((const char *)(base) + (stride) * (size_t)(k)))

/* the element whose string is s (n bytes): its index, or -1. One lookup */
APRESS_COLD static int sx_find(const sindex *x, const void *base, size_t stride, const char *s, int n) {
    unsigned m = (unsigned)x->cap - 1, i;
    for (i = x->cap ? hash_n(s, n) & m : 0; x->cap && x->tab[i]; i = (i + 1) & m) {
        const char *k = SKEY(base, stride, x->tab[i] - 1);
        if ((int)strlen(k) == n && !memcmp(k, s, (size_t)n)) return x->tab[i] - 1;
    }
    return -1;
}

/* the last of count elements into the index; built again twice as large when half full (out of memory: the
 * index stays as it was and is never full) */
APRESS_COLD static void sx_add(sindex *x, const void *base, size_t stride, int count) {
    int k = count - 1;
    unsigned m, i;
    if (count * 2 > x->cap) {
        int nc = x->cap ? x->cap * 2 : 64, *t = (int *)calloc((size_t)nc, sizeof(int));
        if (!t) return;
        free(x->tab);
        x->tab = t;
        x->cap = nc;
        k = 0;
    }
    for (m = (unsigned)x->cap - 1; k < count; k++) {
        const char *s = SKEY(base, stride, k);
        for (i = hash_n(s, (int)strlen(s)) & m; x->tab[i]; i = (i + 1) & m) {}
        x->tab[i] = k + 1;
    }
}

APRESS_COLD static int fn_ref(pstate *P, const char *id, int len) {
    apress_source *o = P->out;
    int i = sx_find(&P->fx, o->fns, sizeof(apress_footnote), id, len);
    if (i < 0) return 0;
    if (!o->fns[i].number) o->fns[i].number = ++P->nfn;
    return o->fns[i].number;
}

APRESS_COLD static apress_inline *parse_inlines(pstate *P, const char *s, int len, int style, const char *href, int depth) {
    ilist l = {NULL, NULL};
    int i = 0, start = 0;
    if (depth > 16) {
        add_text(P, &l, s, len, style, href);
        return l.head;
    }
#define FLUSH()                                                    \
    do {                                                           \
        add_text(P, &l, s + start, i - start, style, href);        \
    } while (0)
    while (i < len) {
        char c = s[i];
        if (c == '\\' && i + 1 < len) {
            if (s[i + 1] == '\n') { /* a hard break */
                FLUSH();
                il_add(&l, new_inline(P, IL_BREAK, style, NULL, 0));
                i += 2;
                start = i;
                continue;
            }
            if (is_punct(s[i + 1])) {
                FLUSH();
                start = i + 1;
                i += 2;
                continue;
            }
        }
        if (c == '\n' && i >= 2 && s[i - 1] == ' ' && s[i - 2] == ' ') {
            int e = i;
            while (e > start && s[e - 1] == ' ') e--;
            add_text(P, &l, s + start, e - start, style, href);
            il_add(&l, new_inline(P, IL_BREAK, style, NULL, 0));
            i++;
            start = i;
            continue;
        }
        if (c == '`') {
            int k = 0, e;
            while (i + k < len && s[i + k] == '`') k++;
            e = code_end(s, len, i, k);
            if (e > 0) {
                const char *cs = s + i + k;
                int cl = e - i - k;
                apress_inline *in;
                FLUSH();
                if (cl >= 2 && cs[0] == ' ' && cs[cl - 1] == ' ') cs++, cl -= 2;
                in = new_inline(P, IL_CODE, style, cs, cl);
                if (in) in->href = href;
                il_add(&l, in);
                i = e + k;
                start = i;
                continue;
            }
            i += k;
            continue;
        }
        if (c == '$') {
            int e = math_end(s, len, i);
            if (e > 0) {
                apress_inline *in;
                FLUSH();
                in = new_inline(P, IL_MATH, style, s + i + 1, e - i - 1);
                if (in) in->href = href;
                il_add(&l, in);
                i = e + 1;
                start = i;
                continue;
            }
        }
        if (c == '[' && i + 1 < len && s[i + 1] == '^') {
            int e = i + 2;
            while (e < len && s[e] != ']' && !is_space(s[e]) && s[e] != '[') e++;
            if (e < len && s[e] == ']' && e > i + 2) {
                int num = fn_ref(P, s + i + 2, e - i - 2);
                if (num) {
                    apress_inline *in;
                    FLUSH();
                    in = new_inline(P, IL_FNREF, style, s + i + 2, e - i - 2);
                    if (in) in->fn = num;
                    il_add(&l, in);
                    i = e + 1;
                    start = i;
                    continue;
                }
                apress_warn(P->d, line_no(P, s + i), "footnote [^%.*s] is not defined", e - i - 2 > 40 ? 40 : e - i - 2, s + i + 2);
            }
        }
        if ((c == '[' || (c == '!' && i + 1 < len && s[i + 1] == '[')) && !href) {
            int b = c == '!' ? i + 1 : i, e = bracket_end(s, len, b), ds, dl, after;
            if (e > 0 && (after = link_dest(s, len, e + 1, &ds, &dl)) > 0) {
                FLUSH();
                if (c == '!') { /* an image inside text: its description */
                    add_text(P, &l, s + b + 1, e - b - 1, style | ST_ITALIC, NULL);
                    apress_warn(P->d, line_no(P, s + i), "an image inside a paragraph is shown as its description");
                } else {
                    const char *h = apress_strndup(P->A, s + ds, (size_t)dl), *cls = NULL, *id = NULL;
                    apress_inline *in = parse_inlines(P, s + b + 1, e - b - 1, style | ST_LINK, h ? h : "", depth + 1), *x;
                    int z = after;
                    char *rest;
                    while (z < len && after < len && s[after] == '{' && s[z] != '}' && s[z] != '\n') z++;
                    if (z > after && z < len && s[z] == '}' && take_attrs(P, s + after + 1, z - after - 1, &cls, &id, &rest) == 0) {
                        uint32_t pc = 0; /* R7: [text](href){.a #id}: the link's (the a element's) own classes and id */
                        int pill = span_pill(s + after + 1, z - after - 1, &pc);
                        for (x = in; x; x = x->next) {
                            x->acls = cls, x->aid = id;
                            if (pill) x->style |= ST_PILL | ST_BOLD, x->color = pc; /* without style sheets R4's capsule, as [text]{.pill} */
                        }
                        after = z + 1;
                    }
                    il_add(&l, in);
                }
                i = after;
                start = i;
                continue;
            }
            if (c == '[' && e > i + 1 && e + 2 < len && s[e + 1] == '{') { /* [text]{pill} or [text]{badge}, a colour after it */
                int z = e + 2, add = 0;
                uint32_t pc = 0;
                const char *cls = NULL, *id = NULL;
                char *rest = NULL;
                while (z < len && s[z] != '}' && s[z] != '\n') z++;
                if (z < len && s[z] == '}') {
                    const char *a = s + e + 2;
                    int an = z - e - 2;
                    if (span_pill(a, an, &pc)) { /* R4's capsule; {.pill} and {.badge} also a span of that class, for a book's style sheets */
                        add = ST_PILL | ST_BOLD;
                        if (a[0] == '.' && take_attrs(P, a, an, &cls, &id, &rest) >= 0 && cls) add |= ST_SPAN;
                    } else if ((an > 1 && a[0] == '#' && !apress_color(a, an, &pc)) || (an > 7 && !memcmp(a, "color=", 6) && !apress_color(a + 6, an - 6, &pc)))
                        add = ST_COLOR; /* [text]{#B91C1C}, [text]{color=#B91C1C}: its colour, nothing else */
                    else if (take_attrs(P, a, an, &cls, &id, &rest) == 0)
                        add = ST_SPAN; /* [text]{.a .b}: a span of those classes */
                }
                if (add) {
                    apress_inline *in, *x;
                    FLUSH();
                    in = parse_inlines(P, s + i + 1, e - i - 1, style | add, href, depth + 1);
                    for (x = in; x; x = x->next) {
                        if (add != ST_SPAN) x->color = pc;
                        if ((add & ST_SPAN) && !x->cls) x->cls = cls, x->span = in; /* the innermost span's classes; one span for its pieces */
                    }
                    il_add(&l, in);
                    i = z + 1;
                    start = i;
                    continue;
                }
            }
        }
        if (c == '<' && !href && (len - i > 8) && (!memcmp(s + i + 1, "http://", 7) || !memcmp(s + i + 1, "https://", 8))) {
            int e = i + 1;
            while (e < len && s[e] != '>' && !is_space(s[e])) e++;
            if (e < len && s[e] == '>') {
                const char *h = apress_strndup(P->A, s + i + 1, (size_t)(e - i - 1));
                FLUSH();
                add_text(P, &l, s + i + 1, e - i - 1, style | ST_LINK, h ? h : "");
                i = e + 1;
                start = i;
                continue;
            }
        }
        if (c == '*' || c == '_' || c == '=' || c == '~') {
            int mk = (i + 1 < len && s[i + 1] == c) ? 2 : 1, e, add = 0;
            char mark[2];
            mark[0] = mark[1] = c;
            if ((c == '=' || c == '~') && mk == 1) {
                i++;
                continue;
            }
            if (c == '_' && i > 0 && is_alnum(s[i - 1])) {
                i += mk;
                continue;
            }
            e = find_close(s, len, i, mark, mk);
            if (e < 0 && mk == 2 && (c == '*' || c == '_')) { /* *** or a lone ** that opens a single * */
                mk = 1;
                e = find_close(s, len, i, mark, 1);
            }
            if (e > 0) {
                int b0 = i + mk;
                uint32_t pill = 0;
                add = c == '=' ? ST_HL : c == '~' ? ST_STRIKE : mk == 2 ? ST_BOLD | ST_STRONG : ST_ITALIC; /* R6: ST_STRONG: the book's own bold */
                if (c == '=' && (s[b0] == '@' || s[b0] == '#')) { /* a capsule: ==@teal:Call== or ==#0F766E:Call== */
                    int q = b0;
                    while (q < e && s[q] != ':') q++;
                    if (q < e && pill_color(s + b0, q - b0, &pill)) add = ST_PILL | ST_BOLD, b0 = q + 1;
                }
                FLUSH();
                {
                    apress_inline *in = parse_inlines(P, s + b0, e - b0, style | add, href, depth + 1), *x;
                    for (x = in; x && pill; x = x->next) x->color = pill;
                    il_add(&l, in);
                }
                i = e + mk;
                start = i;
                continue;
            }
            i += mk;
            continue;
        }
        i++;
    }
    FLUSH();
#undef FLUSH
    return l.head;
}

APRESS_COLD apress_inline *apress_parse_inline(apress_doc *d, const char *s, int len) {
    pstate P;
    apress_source none; /* no footnotes: [^x] here is text */
    memset(&P, 0, sizeof P);
    memset(&none, 0, sizeof none);
    P.d = d;
    P.A = &d->A;
    P.out = &none;
    P.text = d->text;
    return parse_inlines(&P, s, len, 0, NULL, 0);
}

/* the plain text of inlines (for slugs and outlines) */
APRESS_COLD static int plain_text(const apress_inline *in, char *out, int cap) {
    int n = 0;
    for (; in; in = in->next) {
        int k;
        if (in->kind != IL_TEXT && in->kind != IL_CODE && in->kind != IL_MATH) continue;
        for (k = 0; k < in->len && n + 1 < cap; k++) {
            char c = in->s[k] == '\n' ? ' ' : in->s[k];
            out[n++] = c;
        }
    }
    out[n] = 0;
    return n;
}

APRESS_COLD static const char *make_slug(pstate *P, const char *text, int len) {
    char buf[200];
    int n = 0, i, dash = 0, k;
    for (i = 0; i < len && n < 180; i++) {
        unsigned char c = (unsigned char)text[i];
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c >= 0x80) {
            buf[n++] = (char)c;
            dash = 0;
        } else if (c >= 'A' && c <= 'Z') {
            buf[n++] = (char)(c + 32);
            dash = 0;
        } else if (c == '_' || c == '.') {
            buf[n++] = (char)c;
            dash = 0;
        } else if (!dash && n > 0) {
            buf[n++] = '-';
            dash = 1;
        }
    }
    while (n > 0 && buf[n - 1] == '-') n--;
    /* never cut inside a UTF-8 sequence */
    while (n > 0 && ((unsigned char)buf[n - 1] & 0xC0) == 0x80) {
        int b = n - 1;
        while (b > 0 && ((unsigned char)buf[b] & 0xC0) == 0x80) b--;
        {
            unsigned char lead = (unsigned char)buf[b];
            int need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
            if (n - b == need) break;
            n = b;
        }
    }
    if (!n) memcpy(buf, "section", (size_t)(n = 7));
    buf[n] = 0;
    for (k = 1; k < 1000; k++) {
        char cand[220];
        int dup = 0;
        if (k == 1) memcpy(cand, buf, (size_t)n + 1);
        else snprintf(cand, sizeof cand, "%s-%d", buf, k);
        dup = sx_find(&P->sx, P->slugs, sizeof(char *), cand, (int)strlen(cand)) >= 0;
        if (!dup) {
            const char *s = apress_strndup(P->A, cand, strlen(cand));
            if (P->nslugs == P->cslugs) {
                int nc = P->cslugs ? P->cslugs * 2 : 32;
                const char **ns = (const char **)realloc((void *)P->slugs, (size_t)nc * sizeof(char *));
                if (!ns) return s;
                P->slugs = ns;
                P->cslugs = nc;
            }
            P->slugs[P->nslugs++] = s;
            sx_add(&P->sx, P->slugs, sizeof(char *), P->nslugs);
            return s;
        }
    }
    return "section";
}

APRESS_COLD static const char *join_lines(pstate *P, pline *lines, int n, int *out_len) {
    size_t total = 0;
    int i;
    char *buf, *o;
    for (i = 0; i < n; i++) total += (size_t)lines[i].len + 1;
    buf = (char *)apress_alloc(P->A, total + 1);
    if (!buf) {
        *out_len = 0;
        return "";
    }
    o = buf;
    for (i = 0; i < n; i++) {
        memcpy(o, lines[i].s, (size_t)lines[i].len);
        o += lines[i].len;
        if (i + 1 < n) *o++ = '\n';
    }
    *o = 0;
    *out_len = (int)(o - buf);
    return buf;
}

/* ---------------------------------------------------------------- blocks */

static apress_block *parse_blocks(pstate *P, pline *lines, int n);

APRESS_COLD static apress_block *new_block(pstate *P, int kind, const char *at) {
    apress_block *b = (apress_block *)apress_alloc(P->A, sizeof *b);
    if (!b) return NULL;
    b->kind = kind;
    b->line = line_no(P, at);
    b->task = -1;
    P->out->nblocks++;
    return b;
}

/* lines that may start a block and so end a paragraph */
APRESS_COLD static int interrupts(pline l) {
    pline a, b;
    char ch;
    int n, c, num = 0;
    if (is_blank(l)) return 1;
    if (is_fence(l, &ch, &n, &a) || is_div(l, &a, &b) || is_hr(l) || is_pagebreak(l) || is_heading(l, &a)) return 1;
    if (starts(trim(l), "$$") || trim(l).s[0] == '>') return 1;
    if (is_fndef(l, &a, &b)) return 1;
    c = list_marker(l, &n, &num, &ch);
    if (c == 1 && trim(l).len > 1) return 1;
    if (c == 2 && num == 1) return 1;
    return 0;
}

APRESS_COLD static apress_block *paragraph(pstate *P, pline *lines, int n) {
    int len, i;
    const char *txt;
    apress_block *b;
    pline *tl;
    if (n == 1) {
        pline t = trim(lines[0]);
        if (t.len > 4 && t.s[0] == '!' && t.s[1] == '[') {
            int e = bracket_end(t.s, t.len, 1), ds, dl, after;
            if (e > 0 && (after = link_dest(t.s, t.len, e + 1, &ds, &dl)) == t.len) {
                b = new_block(P, BK_IMAGE, t.s);
                if (b) {
                    b->alt = apress_strndup(P->A, t.s + 2, (size_t)(e - 2));
                    b->src = apress_strndup(P->A, t.s + ds, (size_t)dl);
                }
                return b;
            }
        }
    }
    tl = (pline *)malloc((size_t)n * sizeof(pline));
    if (!tl) return NULL;
    for (i = 0; i < n; i++) {
        tl[i] = lines[i];
        while (tl[i].len > 0 && (tl[i].s[0] == ' ' || tl[i].s[0] == '\t')) tl[i].s++, tl[i].len--;
        /* trailing spaces stay: two of them make a hard break */
    }
    txt = join_lines(P, tl, n, &len);
    free(tl);
    b = new_block(P, BK_PARA, lines[0].s);
    if (b) b->in = parse_inlines(P, txt, len, 0, NULL, 0);
    return b;
}

APRESS_COLD static int div_kind(pline name) {
    /* the kinds in their order, then four other names; ::: .a .b (or #id): a div */
    static const unsigned char ALIAS[5] = {DV_DIV, DV_NOTE, DV_CAUTION, DV_COL, DV_DIV};
    int i = apress_word_index(" note tip important warning caution card columns col figure svg chart cover banner goal toc style div section info danger column a ",
                              name.s, name.len, 1);
    if (name.len > 1 && (name.s[0] == '.' || name.s[0] == '#')) return DV_DIV;
    return i < 0 ? DV_OTHER : i < DV_OTHER ? i : ALIAS[i - DV_OTHER];
}

/* R7: #id: a letter or _ first (#ch1, #front, #appendix), not a colour (#abc, #a1b2c3, #a1b2c3d4: hex digits alone) */
APRESS_COLD static int id_word(const char *s, int n) {
    int k, hex = n == 4 || n == 7 || n == 9;
    if (!((s[1] | 32) >= 'a' && (s[1] | 32) <= 'z') && s[1] != '_') return 0;
    for (k = 1; hex && k < n; k++) hex = (s[k] >= '0' && s[k] <= '9') || ((s[k] | 32) >= 'a' && (s[k] | 32) <= 'f');
    return !hex;
}

/* R7: href=target or href="target" among a div's words: taken out of them (never its title) */
APRESS_COLD static const char *take_href(pstate *P, char *r, int *rl) {
    char *h = r, *v, *e;
    const char *out;
    while ((h = strstr(h, "href=")) != NULL && h > r && h[-1] != ' ') h += 5;
    if (!h) return NULL;
    v = h + 5;
    e = *v == '"' ? strchr(v + 1, '"') : strchr(v, ' ');
    if (!e) e = v + strlen(v);
    out = apress_strndup(P->A, v + (*v == '"'), (size_t)(e - v - (*v == '"')));
    e += *e == '"';
    while (*e == ' ') e++;
    memmove(h, e, strlen(e) + 1);
    *rl = (int)strlen(r);
    while (*rl > 0 && r[*rl - 1] == ' ') r[--*rl] = 0;
    return out;
}

/* the words .class and #id of an argument taken out of it (the rest kept, a title): the classes as " a b " in *cls,
 * the id in *id; key=value words are left as they are */
APRESS_COLD static int take_attrs(pstate *P, const char *s, int n, const char **cls, const char **id, char **rest) {
    char *r = (char *)apress_alloc(P->A, (size_t)n + 2), *c = (char *)apress_alloc(P->A, (size_t)n + 3);
    int i = 0, rn = 0, cn = 0, found = 0;
    if (!r || !c) return 0;
    c[cn++] = ' ';
    while (i < n) {
        int j = i, q = 0;
        while (j < n && (s[j] != ' ' || q)) { /* a word ("..." whole) */
            if (s[j] == '"') q = !q;
            j++;
        }
        if (j - i > 1 && (s[i] == '.' || (s[i] == '#' && id_word(s + i, j - i))) && !memchr(s + i, '=', (size_t)(j - i))) {
            if (s[i] == '.') memcpy(c + cn, s + i + 1, (size_t)(j - i - 1)), cn += j - i - 1, c[cn++] = ' ';
            else *id = apress_strndup(P->A, s + i + 1, (size_t)(j - i - 1));
            found = 1;
        } else if (j > i) {
            if (rn) r[rn++] = ' ';
            memcpy(r + rn, s + i, (size_t)(j - i)), rn += j - i;
        }
        i = j;
        while (i < n && s[i] == ' ') i++;
    }
    r[rn] = 0, c[cn] = 0;
    if (cn > 1) *cls = c;
    *rest = r;
    return found ? rn : -1;
}

/* a line {.a .b #id widths=...} before a block: its attributes kept for that block */
APRESS_COLD static int attr_line(pstate *P, pline t, const char **cls, const char **id, const char **widths) {
    const char *s = t.s + 1;
    int n = t.len - 2, k;
    char *rest;
    if (t.len < 3 || t.s[0] != '{' || t.s[t.len - 1] != '}') return 0;
    for (k = 0; k < n; k++)
        if (s[k] == '{' || s[k] == '}') return 0;
    if (n >= 7 && !memcmp(s, "widths=", 7)) { /* widths=18,22,30,30 alone */
        *widths = apress_strndup(P->A, s + 7, (size_t)(n - 7));
        return 1;
    }
    if (take_attrs(P, s, n, cls, id, &rest) < 0) return 0;
    while (*rest) { /* what is left: widths= only */
        if (!strncmp(rest, "widths=", 7)) {
            const char *e = strchr(rest, ' ');
            *widths = apress_strndup(P->A, rest + 7, e ? (size_t)(e - rest - 7) : strlen(rest + 7));
            rest = e ? (char *)e + 1 : rest + strlen(rest);
        } else
            return 0;
    }
    return 1;
}

#define AP_MAX_COLS 256
/* the cells of a table row: how many it has; at most cap are kept, the last of them running to the row's end (its
 * pipes kept: no text lost). A pipe inside code or escaped stays in its cell. */
APRESS_COLD static int row_cells(pline t, pline *cells, int cap) {
    int k = 0, n = 0;
    t = trim(t);
    if (t.len && t.s[0] == '|') k = 1;
    while (k < t.len) {
        int s0 = k;
        while (k < t.len && t.s[k] != '|') {
            if (t.s[k] == '\\' && k + 1 < t.len) k++;
            else if (t.s[k] == '`') {
                int m = 0, e;
                while (k + m < t.len && t.s[k + m] == '`') m++;
                e = code_end(t.s, t.len, k, m);
                k = e > 0 ? e + m - 1 : k + m - 1;
            }
            k++;
        }
        if (n < cap) cells[n].s = t.s + s0, cells[n].len = k - s0;
        else cells[cap - 1].len = (int)(t.s + k - cells[cap - 1].s);
        n++;
        k++;
    }
    return n;
}

APRESS_COLD static apress_block *table(pstate *P, pline *lines, int n, int *used) {
    apress_block *b;
    int ncols = 0, rows = 0, r, i, nd;
    pline *cells = (pline *)malloc(sizeof(pline) * AP_MAX_COLS);
    if (!cells) return NULL;
    /* the delimiter row: the columns and their alignment; a row with more cells widens the table (said, never lost) */
    nd = row_cells(lines[1], cells, AP_MAX_COLS);
    if (nd > 0 && !trim(cells[(nd > AP_MAX_COLS ? AP_MAX_COLS : nd) - 1]).len) nd--; /* "|---|" ends with a pipe */
    for (rows = 2; rows < n; rows++) {
        pline t = trim(lines[rows]);
        if (!t.len || !memchr(t.s, '|', (size_t)t.len)) break;
    }
    ncols = nd;
    for (i = 0; i < rows; i++) {
        int c = i == 1 ? nd : row_cells(lines[i], cells, AP_MAX_COLS);
        if (c > nd) apress_warn(P->d, line_no(P, lines[i].s), "table row has %d cells, header defines %d", c, nd);
        if (c > AP_MAX_COLS) apress_warn(P->d, line_no(P, lines[i].s), "table row has %d cells, at most %d: the rest kept in the last", c, AP_MAX_COLS);
        if (c > ncols) ncols = c > AP_MAX_COLS ? AP_MAX_COLS : c;
    }
    if (nd < 1 || ncols < 1) {
        free(cells);
        return NULL;
    }
    *used = rows;
    b = new_block(P, BK_TABLE, lines[0].s);
    if (b) {
        b->ncols = ncols;
        b->nrows = rows - 1;
        b->align = (int *)apress_alloc(P->A, sizeof(int) * (size_t)ncols);
        b->cells = (apress_inline **)apress_alloc(P->A, sizeof(apress_inline *) * (size_t)ncols * (size_t)b->nrows);
    }
    if (!b || !b->align || !b->cells) {
        free(cells);
        return NULL;
    }
    row_cells(lines[1], cells, AP_MAX_COLS);
    for (i = 0; i < nd && i < ncols; i++) {
        pline c = trim(cells[i]);
        int left = c.len && c.s[0] == ':', right = c.len && c.s[c.len - 1] == ':';
        b->align[i] = left && right ? 1 : right ? 2 : 0; /* the columns past the header's: left */
    }
    for (r = 0, i = 0; i < rows; i++) {
        int col, nc;
        if (i == 1) continue;
        nc = row_cells(lines[i], cells, ncols);
        for (col = 0; col < nc && col < ncols; col++) {
            pline cell = trim(cells[col]);
            if (memchr(cell.s, '\\', (size_t)cell.len)) { /* GFM: \| in a cell, code spans included, is a pipe */
                char *u = apress_strndup(P->A, cell.s, (size_t)cell.len);
                int q, o = 0;
                for (q = 0; u && q < cell.len; q++) {
                    if (cell.s[q] == '\\' && q + 1 < cell.len && cell.s[q + 1] == '|') q++;
                    u[o++] = cell.s[q];
                }
                if (u) cell.s = u, cell.len = o;
            }
            b->cells[r * ncols + col] = parse_inlines(P, cell.s, cell.len, 0, NULL, 0);
        }
        r++;
    }
    free(cells);
    return b;
}

/* blocks (one, or a chain) appended to a list */
APRESS_COLD static void add_blocks(apress_block **head, apress_block **tail, apress_block *b);

/* the same, an {...} line's attributes given to the first of them */
APRESS_COLD static void add_attrs(apress_block **head, apress_block **tail, apress_block *b, const char **cls, const char **id, const char **w) {
    if (b && (*cls || *id || *w)) {
        if (*cls) b->cls = *cls;
        if (*id) b->css_id = *id;
        if (*w) b->widths = *w;
        *cls = *id = *w = NULL;
    }
    add_blocks(head, tail, b);
}

APRESS_COLD static void add_blocks(apress_block **head, apress_block **tail, apress_block *b) {
    if (!b) return;
    if (*tail) (*tail)->next = b;
    else *head = b;
    for (*tail = b; (*tail)->next;) *tail = (*tail)->next;
}

APRESS_COLD static apress_block *parse_blocks(pstate *P, pline *lines, int n) {
    apress_block *head = NULL, *tail = NULL, *b;
    const char *pcls = NULL, *pid = NULL, *pwidths = NULL; /* the attributes of an {...} line for the next block */
    int i = 0;
    if (++P->depth > 32) {
        P->depth--;
        if (n > 0) apress_warn(P->d, line_no(P, lines[0].s), "containers nested deeper than 32: read as text");
        return n > 0 ? paragraph(P, lines, n) : NULL;
    }
#define ADD(blk) add_attrs(&head, &tail, (blk), &pcls, &pid, &pwidths)
    while (i < n) {
        pline l = lines[i], t = trim(lines[i]), a, c;
        char ch;
        int k, level, kind, num = 1;
        if (!t.len) {
            i++;
            continue;
        }
        /* {.a .b #id widths=...}: the next block's attributes */
        if (attr_line(P, t, &pcls, &pid, &pwidths)) {
            i++;
            continue;
        }
        /* fenced code */
        if (is_fence(l, &ch, &k, &a)) {
            int j = i + 1, ind = indent_of(l), len;
            pline *cl;
            const char *txt;
            while (j < n && !is_closing_fence(lines[j], ch, k)) j++;
            if (j >= n) apress_warn(P->d, line_no(P, l.s), "a code fence is not closed");
            cl = (pline *)malloc(sizeof(pline) * (size_t)(j - i > 0 ? j - i : 1));
            if (!cl) break;
            for (k = i + 1; k < j; k++) cl[k - i - 1] = strip_cols(lines[k], ind);
            txt = join_lines(P, cl, j - i - 1, &len);
            free(cl);
            b = new_block(P, BK_CODE, l.s);
            if (b) {
                int w = 0;
                b->text = txt;
                b->len = len;
                while (w < a.len && a.s[w] != ' ' && a.s[w] != '{') w++;
                b->lang = apress_strndup(P->A, a.s, (size_t)w);
            }
            ADD(b);
            i = j + 1;
            continue;
        }
        /* indented code */
        if (indent_of(l) >= 4) {
            int j = i, len, e;
            pline *cl;
            const char *txt;
            while (j < n && (indent_of(lines[j]) >= 4 || is_blank(lines[j]))) j++;
            e = j;
            while (e > i && is_blank(lines[e - 1])) e--;
            cl = (pline *)malloc(sizeof(pline) * (size_t)(e - i));
            if (!cl) break;
            for (k = i; k < e; k++) cl[k - i] = strip_cols(lines[k], 4);
            txt = join_lines(P, cl, e - i, &len);
            free(cl);
            b = new_block(P, BK_CODE, l.s);
            if (b) {
                b->text = txt;
                b->len = len;
                b->lang = "";
            }
            ADD(b);
            i = j;
            continue;
        }
        /* display math */
        if (starts(t, "$$")) {
            int j = i, len, one = t.len >= 4 && t.s[t.len - 1] == '$' && t.s[t.len - 2] == '$';
            pline *ml;
            const char *txt;
            if (!one) {
                j = i + 1;
                while (j < n) {
                    pline u = trim(lines[j]);
                    if (u.len >= 2 && u.s[u.len - 1] == '$' && u.s[u.len - 2] == '$') break;
                    j++;
                }
                if (j >= n) {
                    apress_warn(P->d, line_no(P, l.s), "$$ is not closed: read as text");
                    ADD(paragraph(P, lines + i, 1));
                    i++;
                    continue;
                }
            }
            ml = (pline *)malloc(sizeof(pline) * (size_t)(j - i + 1));
            if (!ml) break;
            for (k = i; k <= j; k++) ml[k - i] = trim(lines[k]);
            ml[0].s += 2;
            ml[0].len -= 2;
            ml[j - i].len -= 2;
            if (ml[j - i].len < 0) ml[j - i].len = 0;
            txt = join_lines(P, ml, j - i + 1, &len);
            free(ml);
            b = new_block(P, BK_MATH, l.s);
            if (b) {
                /* \tag{...} comes out of the formula */
                const char *tg = strstr(txt, "\\tag{");
                b->text = txt;
                b->len = len;
                if (tg) {
                    const char *e = strchr(tg + 5, '}');
                    if (e) {
                        char *m = (char *)txt;
                        b->tag = apress_strndup(P->A, tg + 5, (size_t)(e - tg - 5));
                        memset(m + (tg - txt), ' ', (size_t)(e - tg + 1));
                    }
                }
                if (strstr(txt, "\\notag") || strstr(txt, "\\nonumber")) {
                    char *m = (char *)txt, *q;
                    b->tag = "";
                    while ((q = strstr(m, "\\notag")) != NULL) memset(q, ' ', 6);
                    while ((q = strstr(m, "\\nonumber")) != NULL) memset(q, ' ', 9);
                }
            }
            ADD(b);
            i = j + 1;
            continue;
        }
        /* ::: containers */
        if ((kind = is_div(l, &a, &c)) != 0) {
            int j, depth = 1, dk, raw, wrap;
            if (kind == 2) {
                apress_warn(P->d, line_no(P, l.s), "a ::: without a container to close");
                i++;
                continue;
            }
            dk = div_kind(a);
            if (dk == DV_DIV && (a.s[0] == '.' || a.s[0] == '#')) c.s = a.s, c.len = (int)(t.s + t.len - a.s); /* ::: .a .b: all of it */
            if (dk == DV_TOC) { /* the contents here: "::: toc [subtitle]", alone or closed by the next line */
                b = new_block(P, BK_TOC, l.s);
                if (b && c.len) {
                    b->text = apress_strndup(P->A, c.s, (size_t)c.len);
                    b->len = c.len;
                }
                ADD(b);
                for (j = i + 1; j < n && is_blank(lines[j]); j++) {}
                i = j < n && is_div(lines[j], &a, &c) == 2 ? j + 1 : i + 1;
                continue;
            }
            raw = dk == DV_SVG || dk == DV_CHART || dk == DV_COVER || dk == DV_STYLE; /* a cover's text is read by the cover, ::: svg included */
            for (j = i + 1; j < n; j++) {
                char fch;
                int fk;
                pline fi, nm, ar;
                int dkind;
                if (!raw && is_fence(lines[j], &fch, &fk, &fi)) {
                    j++;
                    while (j < n && !is_closing_fence(lines[j], fch, fk)) j++;
                    if (j >= n) break; /* an unclosed fence runs to the end: so does the container */
                    continue;
                }
                dkind = is_div(lines[j], &nm, &ar);
                if (dkind == 2 && --depth == 0) break;
                if (dkind == 1 && (!raw || dk == DV_COVER)) depth++;
            }
            if (j > n) j = n;
            if (j >= n) apress_warn(P->d, line_no(P, l.s), "::: %.*s is not closed", a.len > 20 ? 20 : a.len, a.s);
            wrap = dk == DV_OTHER && a.len == 5 && !memcmp(a.s, "table", 5); /* ::: table .a #id: no box, its table's classes and id */
            b = new_block(P, BK_DIV, l.s);
            if (b) {
                char *rest;
                int rl;
                b->sub = dk;
                b->text = apress_strndup(P->A, c.s, (size_t)c.len);
                b->len = c.len;
                if (dk != DV_STYLE && (rl = take_attrs(P, c.s, c.len, &b->cls, &b->css_id, &rest)) >= 0) b->text = rest, b->len = rl;
                if (!raw && dk != DV_STYLE && (b->href = take_href(P, rest = (char *)apress_strndup(P->A, b->text, (size_t)b->len), &rl)) != NULL)
                    b->text = rest, b->len = rl; /* R7: ::: a href=#ch1, ::: div href=https://...: the whole block a link */
                if (dk == DV_DIV) b->lang = a.len == 7 && !memcmp(a.s, "section", 7) ? "section" : a.len == 1 && a.s[0] == 'a' ? "a" : "div";
                if (dk == DV_OTHER && !wrap)
                    apress_warn(P->d, b->line, "unknown container '::: %.*s': drawn as a card", a.len > 20 ? 20 : a.len, a.s);
                if (dk == DV_COL) { /* a weight: positive and finite, else 1 */
                    float w = c.len ? (float)atof(c.s) : 1.0f;
                    b->weight = w > 0 && w < 1e6f ? w : 1.0f;
                }
                if (raw) {
                    int len;
                    const char *txt = join_lines(P, lines + i + 1, j - i - 1, &len);
                    b->lang = b->text; /* the argument */
                    b->text = txt;
                    b->len = len;
                } else
                    b->child = parse_blocks(P, lines + i + 1, j - i - 1);
                if (wrap) pcls = b->cls, pid = b->css_id, b = b->child;
            }
            ADD(b);
            i = j + 1;
            continue;
        }
        if (is_pagebreak(l)) {
            ADD(new_block(P, BK_PAGEBREAK, l.s));
            i++;
            continue;
        }
        if ((level = is_heading(l, &a)) != 0) {
            pline txt = a;
            const char *id = NULL, *hcls = NULL;
            int g, notoc = 0;
            /* {#custom-id}, {.notoc} (or {notoc}) and classes {.a}: apart, "{#id} {.notoc}", or together, "{#id .notoc .a}" */
            for (g = 0; g < 3 && txt.len > 3 && txt.s[txt.len - 1] == '}'; g++) {
                int k2 = txt.len - 2, n, t;
                const char *s, *hid = NULL;
                char *rest;
                while (k2 > 0 && txt.s[k2] != '{') k2--;
                if (txt.s[k2] != '{') break;
                s = txt.s + k2 + 1;
                n = txt.len - k2 - 2;
                t = notoc_tail(s, n);
                if (t && t == n) notoc = 1;
                else if (s[0] == '#' && n - t > 1 && !memchr(s, ' ', (size_t)(n - t))) {
                    id = apress_strndup(P->A, s + 1, (size_t)(n - t - 1));
                    notoc |= t > 0;
                } else if (take_attrs(P, s, n, &hcls, &hid, &rest) == 0 || (!strcmp(rest, "notoc") && (notoc = 1))) {
                    if (hid) id = hid;
                    if (hcls && strstr(hcls, " notoc ")) notoc = 1;
                } else
                    break;
                txt.len = k2;
                txt = trim(txt);
            }
            b = new_block(P, BK_HEADING, l.s);
            if (b) {
                char plain[400];
                b->cls = hcls;
                b->notoc = notoc;
                b->level = level > 4 ? 4 : level;
                b->in = parse_inlines(P, apress_strndup(P->A, txt.s, (size_t)txt.len), txt.len, 0, NULL, 0);
                if (id) {
                    if (sx_find(&P->sx, P->slugs, sizeof(char *), id, (int)strlen(id)) >= 0)
                        apress_warn(P->d, b->line, "the anchor #%s is used twice", id);
                    b->id = make_slug(P, id, (int)strlen(id)); /* the id itself when free, else id-2 ... */
                } else
                    b->id = make_slug(P, plain, plain_text(b->in, plain, (int)sizeof plain));
            }
            ADD(b);
            i++;
            continue;
        }
        if (is_hr(l)) {
            ADD(new_block(P, BK_HR, l.s));
            i++;
            continue;
        }
        if (apress_word_index(" {{toc}} [toc] [[toc]] ", t.s, t.len, 1) >= 0) {
            ADD(new_block(P, BK_TOC, l.s));
            i++;
            continue;
        }
        if (is_fndef(l, &a, &c)) { /* read by the first pass */
            i++;
            while (i < n && !is_blank(lines[i]) && indent_of(lines[i]) >= 2) i++;
            continue;
        }
        /* quotes */
        if (t.s[0] == '>') {
            int j = i, m;
            pline *ql;
            while (j < n) {
                pline u = trim(lines[j]);
                if (u.len && u.s[0] == '>') j++;
                else if (u.len && j > i && !interrupts(lines[j])) j++; /* lazy continuation */
                else break;
            }
            ql = (pline *)malloc(sizeof(pline) * (size_t)(j - i));
            if (!ql) break;
            for (m = i; m < j; m++) {
                pline u = trim(lines[m]);
                if (u.len && u.s[0] == '>') {
                    u.s++;
                    u.len--;
                    if (u.len && u.s[0] == ' ') u.s++, u.len--;
                }
                ql[m - i] = u;
            }
            b = new_block(P, BK_QUOTE, l.s);
            if (b) b->child = parse_blocks(P, ql, j - i);
            free(ql);
            ADD(b);
            i = j;
            continue;
        }
        /* lists */
        {
            int content, type = list_marker(l, &content, &num, &ch);
            if (type) {
                apress_block *list = new_block(P, BK_LIST, l.s), *itail = NULL;
                int ind0 = indent_of(l);
                char mark0 = ch;
                if (list) {
                    list->ordered = type == 2;
                    list->start = num;
                }
                while (i < n) {
                    int cnt, tp = list_marker(lines[i], &cnt, &num, &ch), j, m;
                    pline *il;
                    apress_block *item;
                    if (!tp || tp != type || indent_of(lines[i]) < ind0 || indent_of(lines[i]) > ind0 + 3 || ch != mark0) break;
                    j = i + 1;
                    while (j < n) {
                        if (is_blank(lines[j])) {
                            int q = j;
                            while (q < n && is_blank(lines[q])) q++;
                            if (q < n && indent_of(lines[q]) >= cnt) {
                                j = q;
                                continue;
                            }
                            break;
                        }
                        if (indent_of(lines[j]) >= cnt) {
                            j++;
                            continue;
                        }
                        if (list_marker(lines[j], &k, &level, &ch) || interrupts(lines[j])) break;
                        j++; /* lazy continuation of the item's paragraph */
                    }
                    il = (pline *)malloc(sizeof(pline) * (size_t)(j - i));
                    if (!il) break;
                    { /* the first line without its marker */
                        pline z = trim(lines[i]);
                        int q = 0;
                        while (q < z.len && z.s[q] != ' ' && z.s[q] != '\t') q++;
                        il[0].s = z.s + q;
                        il[0].len = z.len - q;
                        il[0] = trim(il[0]);
                    }
                    for (m = i + 1; m < j; m++) il[m - i] = strip_cols(lines[m], cnt);
                    item = new_block(P, BK_ITEM, lines[i].s);
                    if (item) {
                        pline f = il[0];
                        if (f.len >= 3 && f.s[0] == '[' && f.s[2] == ']' && (f.s[1] == ' ' || f.s[1] == 'x' || f.s[1] == 'X') &&
                            (f.len == 3 || f.s[3] == ' ')) {
                            item->task = f.s[1] != ' ';
                            il[0].s += 3;
                            il[0].len -= 3;
                            il[0] = trim(il[0]);
                        }
                        item->start = num;
                        item->child = parse_blocks(P, il, j - i);
                        if (itail) itail->next = item;
                        else if (list) list->child = item;
                        itail = item;
                    }
                    free(il);
                    i = j;
                    while (i < n && is_blank(lines[i])) {
                        int q = i;
                        while (q < n && is_blank(lines[q])) q++;
                        if (q < n && list_marker(lines[q], &k, &level, &ch) == type && indent_of(lines[q]) >= ind0) i = q;
                        else break;
                    }
                }
                ADD(list);
                continue;
            }
        }
        /* tables */
        if (i + 1 < n && memchr(t.s, '|', (size_t)t.len) && is_table_delim(lines[i + 1])) {
            int used = 0;
            b = table(P, lines + i, n - i, &used);
            if (b && used > 0) {
                ADD(b);
                i += used;
                continue;
            }
        }
        /* a paragraph */
        {
            int j = i + 1;
            while (j < n && !interrupts(lines[j]) &&
                   !(j + 1 < n && memchr(lines[j].s, '|', (size_t)lines[j].len) && is_table_delim(lines[j + 1])))
                j++;
            ADD(paragraph(P, lines + i, j - i));
            i = j;
        }
    }
#undef ADD
    P->depth--;
    return head;
}

/* footnote definitions, read before the blocks so that references know them */
APRESS_COLD static void collect_footnotes(pstate *P, pline *lines, int n) {
    int i, fence = 0, fk = 0;
    char fch = 0;
    for (i = 0; i < n; i++) {
        pline id, rest, info;
        char ch;
        int k;
        if (fence) {
            if (is_closing_fence(lines[i], fch, fk)) fence = 0;
            continue;
        }
        if (is_fence(lines[i], &ch, &k, &info)) {
            fence = 1;
            fch = ch;
            fk = k;
            continue;
        }
        if (is_fndef(lines[i], &id, &rest)) {
            apress_source *o = P->out;
            int j = i + 1, len, q;
            pline *fl;
            const char *txt;
            while (j < n && !is_blank(lines[j]) && indent_of(lines[j]) >= 2) j++;
            if (sx_find(&P->fx, o->fns, sizeof(apress_footnote), id.s, id.len) >= 0) {
                apress_warn(P->d, line_no(P, lines[i].s), "footnote [^%.*s] is defined twice", id.len > 40 ? 40 : id.len, id.s);
                continue;
            }
            if (o->nfns == P->cfn) {
                int nc = P->cfn ? P->cfn * 2 : 16;
                apress_footnote *nf = (apress_footnote *)apress_alloc(P->A, sizeof(apress_footnote) * (size_t)nc);
                if (!nf) return;
                if (o->nfns) memcpy(nf, o->fns, sizeof(apress_footnote) * (size_t)o->nfns);
                o->fns = nf;
                P->cfn = nc;
            }
            fl = (pline *)malloc(sizeof(pline) * (size_t)(j - i));
            if (!fl) return;
            fl[0] = rest;
            for (q = i + 1; q < j; q++) fl[q - i] = trim(lines[q]);
            txt = join_lines(P, fl, j - i, &len);
            free(fl);
            memset(&o->fns[o->nfns], 0, sizeof(apress_footnote));
            o->fns[o->nfns].id = apress_strndup(P->A, id.s, (size_t)id.len);
            o->fns[o->nfns].line = line_no(P, lines[i].s);
            /* the raw text travels in 'in' until the numbers are known, then it is parsed */
            o->fns[o->nfns].in = new_inline(P, IL_TEXT, 0, txt, len);
            o->nfns++;
            sx_add(&P->fx, o->fns, sizeof(apress_footnote), o->nfns);
            i = j - 1;
        }
    }
}

APRESS_COLD int apress_parse(apress_doc *d, const char *src, size_t len, apress_source *out) {
    pstate P;
    pline *lines;
    size_t *st;
    int n = 0, cap = 1, i, body;
    size_t p;
    memset(&P, 0, sizeof P);
    memset(out, 0, sizeof *out);
    P.d = d;
    P.A = &d->A;
    P.out = out;
    P.text = src;
    for (p = 0; p < len; p++)
        if (src[p] == '\n') cap++;
    lines = (pline *)malloc(sizeof(pline) * (size_t)cap);
    st = (size_t *)malloc(sizeof(size_t) * (size_t)cap);
    if (!lines || !st) {
        free(lines);
        free(st);
        return -1;
    }
    p = 0;
    if (len >= 3 && (unsigned char)src[0] == 0xEF && (unsigned char)src[1] == 0xBB && (unsigned char)src[2] == 0xBF) p = 3;
    while (p <= len && n < cap) {
        size_t e = p;
        while (e < len && src[e] != '\n') e++;
        st[n] = p;
        lines[n].s = src + p;
        lines[n].len = (int)(e - p);
        if (lines[n].len > 0 && lines[n].s[lines[n].len - 1] == '\r') lines[n].len--;
        n++;
        if (e >= len) break;
        p = e + 1;
    }
    P.starts = st;
    P.nstarts = n;
    body = frontmatter(&P, lines, n);
    if (body) frontmatter_keys(&P, lines, body);
    else out->meta.toc = out->meta.number_headings = out->meta.equation_numbers = -1;
    collect_footnotes(&P, lines + body, n - body);
    out->blocks = parse_blocks(&P, lines + body, n - body);
    /* the footnotes' own text, now that their numbers are known */
    for (i = 0; i < out->nfns; i++) {
        apress_footnote *f = &out->fns[i];
        if (f->in) f->in = parse_inlines(&P, f->in->s, f->in->len, 0, NULL, 1);
        if (!f->number) apress_warn(d, f->line, "footnote [^%s] is never referenced", f->id);
    }
    free(lines);
    free(st);
    free((void *)P.slugs);
    free(P.sx.tab);
    free(P.fx.tab);
    return d->A.oom ? -1 : 0;
}

/* ---------------------------------------------------------------- code tokens */

/* keywords and types of each language, between spaces */
static const char KW_C[] = " auto break case const continue default do else enum extern for goto if inline register restrict return sizeof static struct switch typedef union volatile while ";
static const char TY_C[] = " char double float int long short signed unsigned void _Bool bool size_t uint8_t uint16_t uint32_t uint64_t int8_t int16_t int32_t int64_t FILE NULL true false ";
static const char KW_PY[] = " and as assert async await break class continue def del elif else except finally for from global if import in is lambda nonlocal not or pass raise return try while with yield ";
static const char TY_PY[] = " None True False self print len range int float str list dict set tuple ";
static const char KW_SH[] = " if then else elif fi for while until do done case esac in function return exit export local set unset source shift ";
static const char TY_SH[] = " echo cd printf read test true false ";
static const char KW_SQL[] = " select from where insert into values update set delete create table index join left right inner outer on group by order having limit as and or not primary key distinct union all case when then else end is in like between with desc asc drop alter references default ";
static const char TY_SQL[] = " null integer int text real varchar boolean date timestamp count sum avg min max true false ";
static const char KW_JS[] = " break case catch class const continue debugger default delete do else export extends finally for function if import in instanceof let new return super switch this throw try typeof var void while with yield async await of from ";
static const char TY_JS[] = " null undefined true false console Math JSON Promise Array Object String Number ";
static const char KW_RS[] = " as async await break const continue crate dyn else enum extern fn for if impl in let loop match mod move mut pub ref return static struct super trait type unsafe use where while ";
static const char TY_RS[] = " self Self true false i8 i16 i32 i64 u8 u16 u32 u64 f32 f64 usize isize bool str String Vec Option Result Some None Ok Err ";
static const char KW_JSON[] = " ";
static const char TY_JSON[] = " true false null ";

enum { LG_NONE, LG_C, LG_PY, LG_SH, LG_SQL, LG_JS, LG_RS, LG_JSON };

APRESS_COLD static int lang_of(const char *l) {
    static const unsigned char LG[] = {LG_C,  LG_C,  LG_C,  LG_C,  LG_C,  LG_PY,  LG_PY, LG_SH, LG_SH, LG_SH,
                                       LG_SH, LG_SH, LG_SQL, LG_JS, LG_JS, LG_JS, LG_JS, LG_RS, LG_RS, LG_JSON};
    int i = l ? apress_word_index(" c h c99 cpp c++ python py bash sh shell zsh console sql js javascript ts typescript rust rs json ", l,
                                  (int)strlen(l), 1)
              : -1;
    return i < 0 ? LG_NONE : LG[i];
}

#define in_list(list, s, n, ci) (apress_word_index(list, s, n, ci) >= 0)

APRESS_COLD void apress_code_tokens(const char *lang, const char *s, int len, int *state, uint8_t *cls) {
    int lg = lang_of(lang), i = 0;
    const char *kw = KW_C, *ty = TY_C;
    int hash_comment = lg == LG_PY || lg == LG_SH, slash_comment = lg == LG_C || lg == LG_JS || lg == LG_RS;
    int dash_comment = lg == LG_SQL;
    memset(cls, TK_PLAIN, (size_t)(len > 0 ? len : 0));
    if (lg == LG_NONE) return;
    switch (lg) {
    case LG_PY: kw = KW_PY, ty = TY_PY; break;
    case LG_SH: kw = KW_SH, ty = TY_SH; break;
    case LG_SQL: kw = KW_SQL, ty = TY_SQL; break;
    case LG_JS: kw = KW_JS, ty = TY_JS; break;
    case LG_RS: kw = KW_RS, ty = TY_RS; break;
    case LG_JSON: kw = KW_JSON, ty = TY_JSON; break;
    default: break;
    }
    while (i < len) {
        char c = s[i];
        if (*state == 1) { /* inside a block comment */
            cls[i] = TK_COMMENT;
            if (c == '*' && i + 1 < len && s[i + 1] == '/') {
                cls[i + 1] = TK_COMMENT;
                i += 2;
                *state = 0;
                continue;
            }
            i++;
            continue;
        }
        if (*state == 2 || *state == 3) { /* inside a Python triple-quoted string */
            char q = *state == 2 ? '"' : '\'';
            cls[i] = TK_STRING;
            if (c == q && i + 2 < len && s[i + 1] == q && s[i + 2] == q) {
                cls[i + 1] = cls[i + 2] = TK_STRING;
                i += 3;
                *state = 0;
                continue;
            }
            i++;
            continue;
        }
        if (slash_comment && c == '/' && i + 1 < len && s[i + 1] == '/') {
            memset(cls + i, TK_COMMENT, (size_t)(len - i));
            return;
        }
        if (slash_comment && c == '/' && i + 1 < len && s[i + 1] == '*') {
            *state = 1;
            cls[i] = cls[i + 1] = TK_COMMENT;
            i += 2;
            continue;
        }
        if ((hash_comment && c == '#' && (lg != LG_SH || i == 0 || s[i - 1] == ' ' || s[i - 1] == '\t')) ||
            (dash_comment && c == '-' && i + 1 < len && s[i + 1] == '-')) {
            memset(cls + i, TK_COMMENT, (size_t)(len - i));
            return;
        }
        if (lg == LG_C && c == '#') { /* a preprocessor line */
            int j = i;
            while (j < len && (s[j] == '#' || (s[j] >= 'a' && s[j] <= 'z'))) cls[j++] = TK_KEYWORD;
            i = j;
            continue;
        }
        if (lg == LG_PY && (c == '"' || c == '\'') && i + 2 < len && s[i + 1] == c && s[i + 2] == c) {
            *state = c == '"' ? 2 : 3;
            cls[i] = cls[i + 1] = cls[i + 2] = TK_STRING;
            i += 3;
            continue;
        }
        if (c == '"' || c == '\'' || (c == '`' && lg == LG_JS)) {
            int j = i + 1;
            if (c == '\'' && lg == LG_RS && j + 1 < len && s[j + 1] != '\'' && s[j] != '\\') { /* a lifetime */
                cls[i] = TK_TYPE;
                i++;
                continue;
            }
            while (j < len && s[j] != c) {
                if (s[j] == '\\') j++;
                j++;
            }
            if (j < len) j++;
            if (j > len) j = len;
            memset(cls + i, TK_STRING, (size_t)(j - i));
            i = j;
            continue;
        }
        if ((c >= '0' && c <= '9') && (i == 0 || !(is_alnum(s[i - 1]) || s[i - 1] == '_'))) {
            int j = i;
            while (j < len && (is_alnum(s[j]) || s[j] == '.' || s[j] == '_')) j++;
            memset(cls + i, TK_NUMBER, (size_t)(j - i));
            i = j;
            continue;
        }
        if (is_alnum(c) || c == '_' || c == '$') {
            int j = i;
            while (j < len && (is_alnum(s[j]) || s[j] == '_' || s[j] == '$')) j++;
            if (in_list(kw, s + i, j - i, lg == LG_SQL)) memset(cls + i, TK_KEYWORD, (size_t)(j - i));
            else if (in_list(ty, s + i, j - i, lg == LG_SQL)) memset(cls + i, TK_TYPE, (size_t)(j - i));
            else if (lg == LG_JSON && j < len && s[j] == '"') memset(cls + i, TK_PLAIN, (size_t)(j - i));
            i = j;
            continue;
        }
        if (is_punct(c)) cls[i] = TK_PUNCT;
        i++;
    }
}
