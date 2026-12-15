/*
 * apress_css.c - a print subset of W3C CSS, general purpose: style sheets read whole (comments, strings, @charset,
 * @media print / all / screen, @font-face, @page with its margin boxes), selectors (*, tag, .class, #id, compounds,
 * the four combinators, :root :first-child :last-child :only-child :nth-child() :nth-last-child() :not(), ::marker
 * ::before ::after), the cascade (!important, specificity, order), inheritance with inherit / initial / unset, custom
 * properties and var(), calc(), lengths, colours, linear-gradient(), and the properties of print books.
 *
 * It knows elements only as (tag, id, classes, place among siblings): no class name means anything to it, so that a
 * book and its style sheet renamed class by class come out the same to the byte. Layout reads the computed styles
 * (apress_flow.c); SVG asks for its classes' paint (apress_chart.c).
 */
#include "apress_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct css_var {
    const css_var *next;
    const char *name, *v;
    int nl, vl;
};

typedef struct css_decl {
    short prop;                /* index in PROPS; -2: a custom property (name) */
    uint8_t imp;
    const char *name, *v;
    int nl, vl;
    const char *dir;           /* R6: the folder of its sheet (its url()s) */
} css_decl;

typedef struct css_decls {
    css_decl *d;
    int n;
} css_decls;

typedef struct css_cmp {       /* a compound selector */
    const char *tag, *id, *cls[6];
    short tagl, idl, clsl[6];
    uint8_t ncls, npc, pc[4];
    short pa[4], pb[4];
    struct css_cmp *neg[4];
} css_cmp;
enum { PC_ROOT = 1, PC_FIRST, PC_LAST, PC_ONLY, PC_NTH, PC_NTHL, PC_NOT, PC_NEVER };

typedef struct css_rule {
    css_cmp *c;                /* left to right */
    uint8_t *comb;             /* before compound i: ' ' descendant, '>', '+', '~' */
    int n, pe;                 /* pe: 0, 1 ::marker, 2 ::before, 3 ::after */
    int author;                /* 0: the user agent's sheet, below every author rule */
    uint32_t spec, order;
    css_decls dl;
} css_rule;

typedef struct css_page {
    const char *name;
    int nl, sel;               /* sel: 0 every page, 1 :first, 2 :left, 3 :right */
    css_decls own, box[6];
} css_page;

typedef struct css_face {
    const char *family, *path;
    int fl, slot;              /* slot: -1 unusable */
    short wmin, wmax;          /* R7: font-weight (400; 700; a range: 100 900) */
    uint8_t italic, opened;    /* R7: font-style: italic or oblique; opened (its slot known: the body's 0 too) */
} css_face;

typedef struct css_sheet { /* 1.1: a sheet the book read (its text without comments, its folder), for the EPUB */
    struct css_sheet *next;
    const char *text, *dir;
    int len;
} css_sheet;

typedef struct apress_cssdb {
    css_rule *rules;
    int nrules, crules;
    css_page pages[48];
    int npages;
    css_face faces[32];
    int nfaces;
    css_style initial, root;
    const char *dir;           /* the folder of the sheet being read */
    int line, ua, authored;    /* ua: the user agent's sheet is being read; authored: rules of the book's sheets */
    const char *cur;           /* R6: the folder of the declaration being applied */
    css_sheet *sheets, **tail; /* 1.1: the book's sheets, in order */
} apress_cssdb;

/* the user agent's sheet: HTML's own looks, below every author rule (a book with style sheets comes out as a browser
 * prints its HTML); tags only. Its display is the layout's own: blocks as blocks, inline elements in their lines (it reads
 * none, flex, grid and inline-block) */
static const char UA_CSS[] =
    "h1,h2,h3,h4,strong,th{font-weight:bold}h1{font-size:2em;margin:.67em 0}h2{font-size:1.5em;margin:.83em 0}h3{font-size:1.17em}"
    "h3,p,ul,ol,pre{margin:1em 0}h4{margin:1.33em 0}ul,ol{padding-left:30pt}ol{list-style-type:decimal}ul ul{list-style-type:circle}"
    "blockquote,figure{margin:1em 30pt}pre,code{font-family:monospace}pre{white-space:pre}em{font-style:italic}"
    "a{color:#0000EE;text-decoration:underline}th{text-align:center}th,td{padding:1pt;vertical-align:middle}hr{border-top:1px solid #888;margin:.5em 0}";

/* the properties: those inherited first (to INHERITED), then the rest; then those accepted and left alone (SVG's
 * presentation among them: kept for the drawings' classes, apress_css_svg_prop) */
static const char PROPS[] =
    " color font-size line-height letter-spacing font-weight font-style text-align text-transform white-space list-style-type"
    " font-variant-numeric font-synthesis font-family list-style overflow-wrap word-wrap word-break visibility text-indent"
    " display overflow flex-direction flex-wrap justify-content align-items align-self break-before break-after break-inside"
    " page-break-before page-break-after page-break-inside vertical-align text-decoration table-layout box-sizing position top left right bottom"
    " width height min-width max-width min-height max-height margin margin-top margin-right margin-bottom margin-left padding padding-top"
    " padding-right padding-bottom padding-left gap row-gap column-gap flex flex-grow flex-shrink flex-basis opacity background"
    " background-color background-image border border-top border-right border-bottom border-left border-width border-style border-color"
    " border-radius border-top-left-radius border-top-right-radius border-bottom-right-radius border-bottom-left-radius page content"
    " grid-template-columns text-decoration-line"
    " box-shadow float clear column-count column-width columns column-rule column-rule-width column-rule-style column-rule-color"
    " column-span background-size background-position background-repeat z-index"
    " border-top-width border-right-width border-bottom-width border-left-width border-top-style border-right-style border-bottom-style"
    " border-left-style border-top-color border-right-color border-bottom-color border-left-color"
    " border-collapse print-color-adjust -webkit-print-color-adjust orphans widows list-style-position font-display"
    " fill stroke stroke-width stroke-dasharray stroke-linecap stroke-linejoin fill-opacity stroke-opacity"
    " stop-color stop-opacity text-anchor marker-start marker-end ";
enum {
    P_COLOR, P_SIZE, P_LEAD, P_LETTER, P_WEIGHT, P_STYLE, P_ALIGN, P_TRANSFORM, P_WS, P_LISTTYPE, P_NUMERIC, P_SYNTH, P_FAMILY, P_LIST,
    P_OWRAP, P_WWRAP, P_WBREAK, P_VIS, P_INDENT, INHERITED,
    P_DISPLAY = INHERITED, P_OVERFLOW, P_FLEXDIR, P_FLEXWRAP, P_JUSTIFY, P_ITEMS, P_SELF, P_BB, P_BA, P_BI, P_PBB, P_PBA, P_PBI, P_VALIGN,
    P_DECO, P_TLAYOUT, P_BOXSIZING, P_POSITION, P_TOP, P_LEFT, P_RIGHT, P_BOTTOM, P_W, P_H, P_MINW, P_MAXW, P_MINH, P_MAXH, P_MARGIN, P_MT, P_MR, P_MB,
    P_ML, P_PADDING, P_PT, P_PR, P_PB, P_PL, P_GAP, P_ROWGAP, P_COLGAP, P_FLEX, P_GROW, P_SHRINK, P_BASIS, P_OPACITY, P_BG, P_BGC,
    P_BGI, P_BORDER, P_BT, P_BR, P_BBOT, P_BL, P_BWIDTH, P_BSTYLE, P_BCOLOR, P_RADIUS, P_RTL, P_RTR, P_RBR, P_RBL, P_PAGE, P_CONTENT,
    P_GRIDCOLS, P_DECOLINE, P_SHADOW, P_FLOAT, P_CLEAR, P_COLCOUNT, P_COLWIDTH, P_COLUMNS, P_COLRULE, P_CRW, P_CRS, P_CRC, P_COLSPAN,
    P_BGSIZE, P_BGPOS, P_BGREP, P_Z, P_BTW, P_BRW, P_BBW, P_BLW, P_BTS, P_BRS, P_BBS, P_BLS, P_BTC, P_BRC, P_BBC, P_BLC, P_ACCEPTED
};

/* ---------------------------------------------------------------- small helpers */

APRESS_COLD static int ws(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

APRESS_COLD static void trim(const char **s, int *n) {
    while (*n > 0 && ws(**s)) (*s)++, (*n)--;
    while (*n > 0 && ws((*s)[*n - 1])) (*n)--;
}

/* the end of a quoted string (after its closing quote) or of a bracket pair, strings and nesting heeded */
APRESS_COLD static const char *skip_group(const char *p, const char *e) {
    char open = *p, close = open == '(' ? ')' : open == '[' ? ']' : open == '{' ? '}' : open;
    int depth = 0;
    for (; p < e; p++) {
        if (*p == '\\' && p + 1 < e) {
            p++;
            continue;
        }
        if ((*p == '"' || *p == '\'') && open != '"' && open != '\'') {
            p = skip_group(p, e) - 1;
            continue;
        }
        if (*p == open && (open != close || depth == 0)) depth++;
        else if (*p == close && --depth == 0) return p + 1;
        if (open == close && depth == 0) return p + 1;
    }
    return e;
}

/* the next piece of s up to sep at the top level (outside strings and brackets) */
APRESS_COLD static const char *until(const char *p, const char *e, char sep) {
    while (p < e && *p != sep) {
        if (*p == '"' || *p == '\'' || *p == '(' || *p == '[' || *p == '{') p = skip_group(p, e);
        else p++;
    }
    return p;
}

APRESS_COLD static int is_ident(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || (unsigned char)c >= 0x80; }

#define WORD(list, s, n) apress_word_index(list, s, n, 1)

/* ---------------------------------------------------------------- reading a sheet */

static void parse_rules(apress_doc *d, const char *p, const char *e, int pages_ok);

/* declarations "name: value [!important]; ..." into the arena */
APRESS_COLD static css_decls parse_decls(apress_doc *d, const char *p, const char *e, int page) {
    css_decls out = {NULL, 0};
    const char *q;
    int cap = 0;
    for (q = p; q < e; q = until(q, e, ';') + 1) cap++;
    if (!cap || !(out.d = (css_decl *)apress_alloc(&d->A, sizeof(css_decl) * (size_t)cap))) return out;
    while (p < e) {
        const char *end = until(p, e, ';'), *colon = until(p, end, ':'), *n = p, *v = colon + 1;
        int nl = (int)(colon - p), vl = (int)(end - v);
        css_decl *x = &out.d[out.n];
        p = end + 1;
        trim(&n, &nl);
        if (colon >= end || !nl) {
            if (nl) apress_warn(d, d->css->line, "css: '%.*s' is not a declaration", nl > 30 ? 30 : nl, n);
            continue;
        }
        trim(&v, &vl);
        if (vl >= 10 && !memcmp(v + vl - 10, "!important", 10)) {
            x->imp = 1;
            vl -= 10;
            while (vl > 0 && ws(v[vl - 1])) vl--;
        }
        x->name = n, x->nl = nl, x->v = v, x->vl = vl, x->dir = d->css->dir;
        if (nl > 2 && n[0] == '-' && n[1] == '-') x->prop = -2;
        else if ((x->prop = (short)WORD(PROPS, n, nl)) < 0) {
            if (page && WORD(" size marks bleed src font-stretch unicode-range ", n, nl) >= 0) x->prop = -3; /* @page and @font-face's own */
            else {
                apress_warn(d, 0, "css: property '%.*s' is not supported", nl > 30 ? 30 : nl, n);
                continue;
            }
        }
        out.n++;
    }
    return out;
}

/* a number at *s (strtod's); R7: none read, *s as it was */
APRESS_COLD static int num(const char **s, const char *e, float *out) {
    char buf[40];
    int n = 0;
    char *end;
    const char *at = *s;
    while (*s < e && n < 38 && (((**s >= '0' && **s <= '9') || **s == '.' || ((**s == '-' || **s == '+') && n == 0)) ||
                                ((**s == 'e' || **s == 'E') && n > 0 && *s + 1 < e && (*s)[1] >= '0' && (*s)[1] <= '9')))
        buf[n++] = *(*s)++;
    buf[n] = 0;
    if (!n || (n == 1 && (buf[0] == '-' || buf[0] == '+' || buf[0] == '.'))) return *s = at, -1;
    *out = (float)strtod(buf, &end);
    if (*out == *out && *out < 1e7f && *out > -1e7f) return 0;
    *s = at;
    return -1;
}

/* an+b of :nth-child(): even, odd, N, An+B */
APRESS_COLD static void nth(const char *s, int n, short *a, short *b) {
    float f;
    const char *e = s + n, *q;
    *a = 0, *b = 0;
    trim(&s, &n);
    e = s + n;
    if (WORD(" even ", s, n) == 0) *a = 2;
    else if (WORD(" odd ", s, n) == 0) *a = 2, *b = 1;
    else {
        q = memchr(s, 'n', (size_t)n) ? (const char *)memchr(s, 'n', (size_t)n) : NULL;
        if (q) {
            const char *t = s;
            *a = q == s ? 1 : (q == s + 1 && *s == '-') ? -1 : (q == s + 1 && *s == '+') ? 1 : !num(&t, q, &f) ? (short)f : 0;
            s = q + 1;
            while (s < e && ws(*s)) s++;
            if (s < e && (*s == '+' || *s == '-')) {
                int neg = *s == '-';
                s++;
                while (s < e && ws(*s)) s++;
                if (!num(&s, e, &f)) *b = (short)(neg ? -f : f);
            }
        } else if (!num(&s, e, &f))
            *b = (short)f;
    }
}

/* a compound selector between s and e: 0, or -1 when it cannot be read (*pe: a pseudo-element) */
APRESS_COLD static int compound(apress_doc *d, const char *s, const char *e, css_cmp *c, int *pe, uint32_t *spec) {
    memset(c, 0, sizeof *c);
    if (s < e && *s == '*') s++;
    else if (s < e && is_ident(*s)) {
        c->tag = s;
        while (s < e && is_ident(*s)) s++;
        c->tagl = (short)(s - c->tag);
        *spec += 1;
    }
    while (s < e) {
        const char *n;
        if (*s == '.' || *s == '#') {
            int dot = *s == '.';
            n = ++s;
            while (s < e && is_ident(*s)) s++;
            if (s == n) return -1;
            if (dot && c->ncls < 6) c->cls[c->ncls] = n, c->clsl[c->ncls++] = (short)(s - n);
            else if (!dot) c->id = n, c->idl = (short)(s - n);
            *spec += dot ? 256 : 65536;
        } else if (*s == ':') {
            int el = s + 1 < e && s[1] == ':', k;
            n = s += 1 + el;
            while (s < e && is_ident(*s)) s++;
            k = WORD(" marker before after ", n, (int)(s - n));
            if (k >= 0 && (el || k > 0)) { /* ::marker, ::before, ::after (and CSS 2's :before, :after) */
                *pe = k + 1;
                *spec += 1;
                continue;
            }
            if (el || c->npc >= 4) return -1;
            k = WORD(" root first-child last-child only-child nth-child nth-last-child not hover active focus visited link focus-within target ", n,
                     (int)(s - n));
            if (k < 0) return -1;
            c->pc[c->npc] = (uint8_t)(k > 6 ? PC_NEVER : k + 1);
            *spec += 256;
            if (s < e && *s == '(') {
                const char *g = skip_group(s, e), *a = s + 1;
                if (k == 6) { /* :not(simple): its specificity counts */
                    int pe2 = 0;
                    c->neg[c->npc] = (css_cmp *)apress_alloc(&d->A, sizeof(css_cmp));
                    *spec -= 256;
                    if (!c->neg[c->npc] || compound(d, a, g - 1, c->neg[c->npc], &pe2, spec) || pe2) return -1;
                } else
                    nth(a, (int)(g - 1 - a), &c->pa[c->npc], &c->pb[c->npc]);
                s = g;
            } else if (k == 4 || k == 5 || k == 6)
                return -1;
            c->npc++;
        } else
            return -1;
    }
    return 0;
}

/* a selector list "S1, S2" before a block of declarations: a rule for each selector */
APRESS_COLD static void add_rules(apress_doc *d, const char *s, const char *e, css_decls dl) {
    apress_cssdb *db = d->css;
    while (s < e) {
        const char *end = until(s, e, ','), *p = s;
        css_cmp c[8];
        uint8_t comb[8];
        int n = 0, pe = 0, bad = 0;
        uint32_t spec = 0;
        s = end + 1;
        while (p < end && !bad) {
            const char *q;
            uint8_t cb = ' ';
            while (p < end && (ws(*p) || *p == '>' || *p == '+' || *p == '~')) {
                if (!ws(*p)) cb = (uint8_t)*p;
                p++;
            }
            if (p >= end) break;
            for (q = p; q < end && !ws(*q) && *q != '>' && *q != '+' && *q != '~'; q = *q == '(' ? skip_group(q, end) : q + 1) {}
            if (n == 8 || pe || compound(d, p, q, &c[n], &pe, &spec)) bad = 1;
            comb[n++] = cb;
            p = q;
        }
        if (bad || !n) {
            const char *t = end;
            int tl;
            while (t > s - 1 && t > end - 60 && t[-1] != ',' && t[-1] != '}') t--;
            tl = (int)(end - t);
            trim(&t, &tl);
            apress_warn(d, db->line, "css: selector '%.*s' not supported: its rule left out", tl > 40 ? 40 : tl, t);
            continue;
        }
        if (db->nrules == db->crules) {
            int nc = db->crules ? db->crules * 2 : 64;
            css_rule *r = (css_rule *)realloc(db->rules, sizeof(css_rule) * (size_t)nc);
            if (!r) return;
            db->rules = r;
            db->crules = nc;
        }
        {
            css_rule *r = &db->rules[db->nrules];
            r->c = (css_cmp *)apress_alloc(&d->A, sizeof(css_cmp) * (size_t)n);
            r->comb = (uint8_t *)apress_alloc(&d->A, (size_t)n);
            if (!r->c || !r->comb) return;
            memcpy(r->c, c, sizeof(css_cmp) * (size_t)n);
            memcpy(r->comb, comb, (size_t)n);
            r->n = n, r->pe = pe, r->spec = spec, r->order = (uint32_t)db->nrules, r->dl = dl, r->author = !db->ua;
            db->nrules++;
            db->authored += !db->ua;
        }
    }
}

/* @page [name][:first] { declarations; @top-left { ... } ... } */
APRESS_COLD static void page_rule(apress_doc *d, const char *pre, const char *pe, const char *p, const char *e) {
    apress_cssdb *db = d->css;
    css_page *pg;
    const char *n = pre, *colon;
    int nl = (int)(pe - pre), sel = 0;
    trim(&n, &nl);
    colon = (const char *)memchr(n, ':', (size_t)nl);
    if (colon) { /* :first, :left (even pages), :right (odd ones, the first among them); :blank never */
        if ((sel = WORD(" first left right ", colon + 1, (int)(n + nl - colon - 1)) + 1) <= 0) return;
        nl = (int)(colon - n);
    }
    trim(&n, &nl);
    if (db->npages >= 48) return;
    pg = &db->pages[db->npages++];
    memset(pg, 0, sizeof *pg);
    pg->name = n, pg->nl = nl, pg->sel = sel;
    while (p < e) { /* the declarations, then the margin boxes nested in them */
        const char *at = p;
        while (at < e && *at != '@') at = (*at == '"' || *at == '\'' || *at == '(') ? skip_group(at, e) : at + 1;
        if (at > p) {
            css_decls dl = parse_decls(d, p, at, 1);
            if (dl.n) pg->own = dl;
        }
        if (at >= e) break;
        {
            const char *br = until(at, e, '{'), *g = br < e ? skip_group(br, e) : e, *nm = at + 1;
            int k, ml = (int)(br - nm);
            trim(&nm, &ml);
            k = WORD(" top-left top-center top-right bottom-left bottom-center bottom-right ", nm, ml);
            if (k >= 0 && br < e) pg->box[k] = parse_decls(d, br + 1, g - 1, 1);
            else apress_warn(d, db->line, "css: @%.*s in @page is not supported", ml > 20 ? 20 : ml, nm);
            p = g;
        }
    }
}

/* a path as it is when absolute, else after dir (the sheet's folder, the book's); its length */
APRESS_COLD static int css_path(char *out, size_t cap, const char *dir, const char *p, int n) {
    if (*p == '/' || *p == '\\' || (n > 1 && p[1] == ':')) dir = "";
    return snprintf(out, cap, "%s%.*s", dir ? dir : "", n, p);
}

static int hex_digit(char c);

/* @font-face { font-family: ...; src: ...; font-weight: ...; font-style: ... }: the family, its first local file among
 * src's (url('...'), url("..."), url(...), format() aside; local(), http(s): and data: passed over; file:///C:/x and
 * file:///home/x, %20 decoded; relative to the sheet), its weight (400, bold, 600, a range 100 900) and style (R7) */
APRESS_COLD static void font_face(apress_doc *d, css_decls dl) {
    apress_cssdb *db = d->css;
    const char *fam = NULL, *src = NULL, *wv = "400", *e;
    int fl = 0, sl = 0, wl = 3, it = 0, i, w[2] = {400, 400}, nw = 0;
    for (i = 0; i < dl.n; i++) {
        const css_decl *x = &dl.d[i];
        if (x->prop == P_FAMILY) fam = x->v, fl = x->vl;
        else if (x->prop == P_WEIGHT) wv = x->v, wl = x->vl;
        else if (x->prop == P_STYLE) it = x->vl >= 6 && (!memcmp(x->v, "italic", 6) || (x->vl >= 7 && !memcmp(x->v, "oblique", 7)));
        else if (x->prop == -3 && x->nl == 3 && !memcmp(x->name, "src", 3)) src = x->v, sl = x->vl;
    }
    if (!fam || !src || fl < 1) return;
    if (db->nfaces >= 32) { /* never silently */
        apress_warn(d, db->line, "css: @font-face '%.*s' left out: 32 faces at most", fl > 40 ? 40 : fl, fam);
        return;
    }
    if (fl >= 2 && (*fam == '"' || *fam == '\'')) fam++, fl -= 2;
    for (e = wv + wl; wv < e && nw < 2; wv = until(wv, e, ' ') + 1) { /* normal, bold, a number; two: a range */
        const char *t = wv;
        float f;
        int k = WORD(" normal bold ", wv, (int)(until(wv, e, ' ') - wv));
        if (k >= 0) w[nw++] = k ? 700 : 400;
        else if (!num(&t, e, &f) && f >= 1 && f <= 1000) w[nw++] = (int)f;
    }
    if (nw == 1) w[1] = w[0];
    for (e = src + sl; src < e; src = until(src, e, ',') + 1) { /* the sources in order: the first local file */
        const char *a = src, *b;
        char path[1024], raw[1024];
        int n = 0;
        while (a < e && ws(*a)) a++;
        if (e - a < 5 || memcmp(a, "url(", 4)) continue; /* local(), format() alone */
        b = until(a + 4, e, ')');
        a += 4;
        while (a < b && ws(*a)) a++;
        if (a < b && (*a == '"' || *a == '\'')) { /* quoted: to its closing quote */
            const char *q = (const char *)memchr(a + 1, *a, (size_t)(b - a - 1));
            if (!q) continue;
            b = q, a++;
        }
        while (b > a && ws(b[-1])) b--;
        if (b - a > 7 && !memcmp(a, "file://", 7)) { /* file:///C:/x, file:///home/x, file://localhost/home/x */
            a += 7;
            if (b - a > 9 && !memcmp(a, "localhost", 9)) a += 9;
            if (b - a > 3 && a[0] == '/' && a[2] == ':') a++;
        }
        if (b - a < 1 || (b - a > 5 && (!memcmp(a, "http:", 5) || !memcmp(a, "https", 5) || !memcmp(a, "data:", 5)))) continue;
        for (; a < b && n < (int)sizeof raw - 1; a++) { /* %20 and the like */
            int hi = a + 2 < b && *a == '%' ? hex_digit(a[1]) : -1, lo = hi >= 0 ? hex_digit(a[2]) : -1;
            if (lo >= 0) raw[n++] = (char)(hi * 16 + lo), a += 2;
            else raw[n++] = *a;
        }
        n = css_path(path, sizeof path, db->dir, raw, n);
        if (n > 0 && n < (int)sizeof path) {
            css_face *f = &db->faces[db->nfaces++];
            f->family = fam, f->fl = fl, f->path = apress_strndup(&d->A, path, (size_t)n), f->slot = 0, f->opened = 0;
            f->wmin = (short)(w[0] < w[1] ? w[0] : w[1]), f->wmax = (short)(w[0] < w[1] ? w[1] : w[0]), f->italic = (uint8_t)it;
        }
        return;
    }
}

APRESS_COLD int apress_css_has_page(const apress_doc *d) { return d->css && d->css->npages > 0; }

/* the rules between p and e; pages_ok: @page and @font-face allowed (the top level and @media) */
APRESS_COLD static void parse_rules(apress_doc *d, const char *p, const char *e, int pages_ok) {
    apress_cssdb *db = d->css;
    while (p < e) {
        const char *br, *g;
        while (p < e && ws(*p)) p++;
        if (p >= e) break;
        if (*p == '}' || *p == ';') {
            p++;
            continue;
        }
        if (*p == '@') {
            const char *n = p + 1, *ne = n;
            int k;
            while (ne < e && is_ident(*ne)) ne++;
            k = WORD(" media font-face page charset import namespace ", n, (int)(ne - n));
            br = until(ne, e, '{');
            if (k >= 3 && k <= 5) { /* @charset, @import, @namespace: a statement to its ';' */
                const char *sc = until(ne, e, ';');
                if (k == 4) apress_warn(d, db->line, "css: @import not read: list each sheet in style: or --style");
                p = sc + 1;
                continue;
            }
            g = br < e ? skip_group(br, e) : e;
            if (k == 0) { /* @media: print and all (and none) are read, screen alone is not */
                const char *m;
                int screen = 0, print = 0;
                for (m = ne; m < br; m++) {
                    screen |= br - m >= 6 && !memcmp(m, "screen", 6);
                    print |= (br - m >= 5 && !memcmp(m, "print", 5)) || (br - m >= 3 && !memcmp(m, "all", 3));
                }
                if (print || !screen) parse_rules(d, br + 1, g - 1, pages_ok);
            } else if (k == 1 && pages_ok)
                font_face(d, parse_decls(d, br + 1, g - 1, 1));
            else if (k == 2 && pages_ok)
                page_rule(d, ne, br, br + 1, g - 1);
            else
                apress_warn(d, db->line, "css: @%.*s is not supported", (int)(ne - n) > 20 ? 20 : (int)(ne - n), n);
            p = g;
            continue;
        }
        br = until(p, e, '{');
        if (br >= e) {
            apress_warn(d, db->line, "css: a rule without { ... }: left out");
            break;
        }
        g = skip_group(br, e);
        add_rules(d, p, br, parse_decls(d, br + 1, g - 1, 0));
        p = g;
    }
}

/* a sheet's text: comments out (strings kept), then its rules */
APRESS_COLD static void read_sheet(apress_doc *d, const char *s, size_t n, const char *dir, int line) {
    char *t = (char *)apress_alloc(&d->A, n + 1);
    size_t i, k = 0;
    if (!t) return;
    if (n >= 3 && !memcmp(s, "\xEF\xBB\xBF", 3)) s += 3, n -= 3;
    for (i = 0; i < n; i++) {
        if (s[i] == '/' && i + 1 < n && s[i + 1] == '*') {
            for (i += 2; i + 1 < n && !(s[i] == '*' && s[i + 1] == '/'); i++)
                if (s[i] == '\n') t[k++] = '\n';
            i++;
            t[k++] = ' ';
            continue;
        }
        if (s[i] == '"' || s[i] == '\'') {
            char q = s[i];
            t[k++] = s[i++];
            while (i < n && s[i] != q && s[i] != '\n') {
                if (s[i] == '\\' && i + 1 < n) t[k++] = s[i++];
                t[k++] = s[i++];
            }
            if (i < n) t[k++] = s[i];
            continue;
        }
        t[k++] = s[i];
    }
    t[k] = 0;
    d->css->dir = dir;
    d->css->line = line;
    if (!d->css->ua) { /* 1.1: kept for the EPUB's author.css */
        css_sheet *sh = (css_sheet *)apress_alloc(&d->A, sizeof *sh);
        if (sh) {
            sh->text = t, sh->len = (int)k, sh->dir = dir;
            if (!d->css->tail) d->css->tail = &d->css->sheets;
            *d->css->tail = sh;
            d->css->tail = &sh->next;
        }
    }
    parse_rules(d, t, t + k, 1);
}

/* the ::: style blocks of the book, in order */
APRESS_COLD static void style_blocks(apress_doc *d, const apress_block *b, int depth) {
    for (; b && depth < 40; b = b->next) {
        if (b->kind == BK_DIV && b->sub == DV_STYLE && b->text) read_sheet(d, b->text, (size_t)b->len, d->base_dir, b->line);
        if (b->child) style_blocks(d, b->child, depth + 1);
    }
}

/* a sheet's file: at most 4 MiB; its folder for its relative paths */
APRESS_COLD static void sheet_file(apress_doc *d, const char *p, int n) {
    char path[1024], dir[1024];
    uint8_t *data = NULL;
    size_t size = 0;
    int rc;
    css_path(path, sizeof path, d->base_dir, p, n);
    rc = apress_os_read(path, &data, &size, (size_t)4 << 20);
    if (rc) {
        apress_warn(d, 0, rc == -2 ? "style sheet %s over 4 MiB: not read" : "style sheet %s cannot be read", path);
        return;
    }
    apress_os_dirname(path, dir, sizeof dir);
    read_sheet(d, (const char *)data, size, apress_strndup(&d->A, dir, strlen(dir)), 0);
    free(data);
}

APRESS_COLD static int has_style(const apress_block *b, int depth) {
    for (; b && depth < 40; b = b->next)
        if ((b->kind == BK_DIV && b->sub == DV_STYLE) || (b->child && has_style(b->child, depth + 1))) return 1;
    return 0;
}

APRESS_COLD int apress_css_load(apress_doc *d) {
    const char *s = d->src.meta.style;
    int i;
    if (!(s && s[0]) && !d->opt.nstyles && !has_style(d->src.blocks, 0)) return -1;
    if (!(d->css = (apress_cssdb *)calloc(1, sizeof(apress_cssdb)))) return -1;
    d->css->ua = 1;
    read_sheet(d, UA_CSS, sizeof UA_CSS - 1, "", 0);
    d->css->ua = 0;
    while (s && *s) { /* style: a.css, b.css */
        const char *e;
        while (*s == ' ' || *s == ',') s++;
        for (e = s; *e && *e != ','; e++) {}
        {
            const char *t = s;
            int n = (int)(e - s);
            trim(&t, &n);
            if (n) sheet_file(d, t, n);
        }
        s = e;
    }
    for (i = 0; i < d->opt.nstyles && d->opt.style_paths; i++)
        if (d->opt.style_paths[i]) sheet_file(d, d->opt.style_paths[i], (int)strlen(d->opt.style_paths[i]));
    style_blocks(d, d->src.blocks, 0);
    if (!d->css->authored && !d->css->npages && !d->css->nfaces) { /* nothing read: the book as without */
        apress_css_free(d);
        return -1;
    }
    return 0;
}

APRESS_COLD int apress_css_sheet(const apress_doc *d, int i, const char **text, int *len, const char **dir) {
    const css_sheet *s = d->css ? d->css->sheets : NULL;
    while (s && i-- > 0) s = s->next;
    if (!s) return -1;
    *text = s->text, *len = s->len, *dir = s->dir;
    return 0;
}

APRESS_COLD int apress_css_face_at(const apress_doc *d, int i, const char **family, int *fl, int *slot, int *wmin, int *wmax, int *italic) {
    const css_face *f;
    if (!d->css || i < 0 || i >= d->css->nfaces) return -1;
    f = &d->css->faces[i];
    *family = f->family, *fl = f->fl, *slot = f->opened ? f->slot : -1, *wmin = f->wmin, *wmax = f->wmax, *italic = f->italic;
    return 0;
}

APRESS_COLD void apress_css_free(apress_doc *d) {
    if (!d->css) return;
    free(d->css->rules);
    free(d->css);
    d->css = NULL;
}

/* ---------------------------------------------------------------- values */

/* var(--x) and var(--x, fallback) of a value, expanded (8 deep) into out; its length */
APRESS_COLD static int expand(const css_var *vars, const char *v, int vl, char *out, int cap, int depth) {
    int n = 0;
    const char *e = v + vl;
    while (v < e && n < cap - 1) {
        if (e - v > 4 && !memcmp(v, "var(", 4) && depth < 8) {
            const char *g = skip_group(v + 3, e), *nm = v + 4, *comma = until(nm, g - 1, ',');
            int nl = (int)(comma - nm);
            const css_var *x;
            trim(&nm, &nl);
            for (x = vars; x && !(x->nl == nl && !memcmp(x->name, nm, (size_t)nl)); x = x->next) {}
            if (x) n += expand(vars, x->v, x->vl, out + n, cap - n, depth + 1);
            else if (comma < g - 1) n += expand(vars, comma + 1, (int)(g - 2 - comma), out + n, cap - n, depth + 1);
            v = g;
            continue;
        }
        out[n++] = *v++;
    }
    out[n] = 0;
    return n;
}

static const char COLORS[] = " black silver gray grey white maroon red purple fuchsia green lime olive yellow navy blue teal aqua orange ";
static const uint32_t COLOR_RGB[] = {0x000000, 0xC0C0C0, 0x808080, 0x808080, 0xFFFFFF, 0x800000, 0xFF0000, 0x800080, 0xFF00FF,
                                     0x008000, 0x00FF00, 0x808000, 0xFFFF00, 0x000080, 0x0000FF, 0x008080, 0x00FFFF, 0xFFA500};

/* a colour: #hex, rgb(), rgba(), a name, transparent, currentColor (cur); *ok 0 when none of them */
APRESS_COLD static uint32_t color_of(const char *s, int n, uint32_t cur, int *ok) {
    uint32_t c = 0;
    int k;
    trim(&s, &n);
    *ok = 1;
    if (!apress_color(s, n, &c)) return c;
    if (WORD(" transparent none ", s, n) >= 0) return 0;
    if (WORD(" currentcolor ", s, n) == 0) return cur;
    if ((k = WORD(COLORS, s, n)) >= 0) return COLOR_RGB[k] << 8 | 255u;
    *ok = 0;
    return 0;
}

APRESS_COLD uint32_t apress_css_color(apress_doc *d, const char *s, int n, int *ok) {
    (void)d;
    return color_of(s, n, 0, ok);
}

/* calc(): a sum of products of lengths, per cents and numbers: pt + pct; 0 when it can be read */
APRESS_COLD static int calc(const char **s, const char *e, float em, float rem, float *pt, float *pct);

/* a length at *s: 0, auto, a number with a unit (pt px mm cm in em rem %), calc(); 0 when read */
APRESS_COLD static int length_of(const char **s, const char *e, float em, float rem, css_len *out);
APRESS_COLD static int length(const char **s, const char *e, float em, float rem, css_len *out) {
    css_len keep = *out; /* a value that cannot be read leaves *out as it was, R7: and *s (border: 1e9pt read a colour past its end) */
    const char *at = *s;
    if (!length_of(s, e, em, rem, out)) return 0;
    *out = keep, *s = at;
    return -1;
}

APRESS_COLD static int length_of(const char **s, const char *e, float em, float rem, css_len *out) {
    static const float K[5] = {1, 0.75f, AP_MM, AP_MM * 10, 72};
    float f;
    int u;
    memset(out, 0, sizeof *out);
    while (*s < e && ws(**s)) (*s)++;
    if (e - *s >= 4 && !memcmp(*s, "auto", 4)) {
        *s += 4;
        out->set = out->a = 1;
        return 0;
    }
    if (e - *s > 5 && !memcmp(*s, "calc(", 5)) {
        const char *g = skip_group(*s + 4, e), *in = *s + 5;
        if (calc(&in, g - 1, em, rem, &out->pt, &out->pct)) return -1;
        *s = g;
        out->set = 1;
        return 0;
    }
    if (num(s, e, &f)) return -1;
    out->set = 1;
    if (*s < e && **s == '%') {
        (*s)++;
        out->pct = f;
        return 0;
    }
    if (*s + 1 < e && (u = WORD(" pt px mm cm in ", *s, 2)) >= 0 && (*s + 2 >= e || !is_ident((*s)[2]))) f *= K[u], *s += 2;
    else if (*s + 2 < e && !memcmp(*s, "rem", 3)) f *= rem, *s += 3;
    else if (*s + 1 < e && !memcmp(*s, "em", 2)) f *= em, *s += 2;
    else if (*s + 1 < e && !memcmp(*s, "ex", 2)) f *= em / 2, *s += 2;
    else if (*s < e && is_ident(**s)) return -1;
    out->pt = f;
    return 0;
}

APRESS_COLD static int calc_term(const char **s, const char *e, float em, float rem, float *pt, float *pct) {
    css_len l;
    float a = 0, b = 0;
    while (*s < e && ws(**s)) (*s)++;
    if (*s < e && **s == '(') {
        const char *g = skip_group(*s, e), *in = *s + 1;
        if (calc(&in, g - 1, em, rem, &a, &b)) return -1;
        *s = g;
    } else {
        if (length(s, e, em, rem, &l) || l.a) return -1;
        a = l.pt, b = l.pct;
    }
    for (;;) { /* * number, / number */
        float f;
        char op;
        while (*s < e && ws(**s)) (*s)++;
        if (*s >= e || (**s != '*' && **s != '/')) break;
        op = *(*s)++;
        while (*s < e && ws(**s)) (*s)++;
        if (num(s, e, &f) || (op == '/' && f == 0)) return -1;
        if (op == '*') a *= f, b *= f;
        else a /= f, b /= f;
    }
    *pt = a, *pct = b;
    return 0;
}

APRESS_COLD static int calc(const char **s, const char *e, float em, float rem, float *pt, float *pct) {
    float a, b;
    int sign = 1;
    *pt = *pct = 0;
    for (;;) {
        if (calc_term(s, e, em, rem, &a, &b)) return -1;
        *pt += sign * a, *pct += sign * b;
        while (*s < e && ws(**s)) (*s)++;
        if (*s >= e) return 0;
        if (**s != '+' && **s != '-') return -1;
        sign = *(*s)++ == '-' ? -1 : 1;
    }
}

/* a position (at ... of radial-gradient(), background-position): one or two of left center right top bottom, lengths,
 * per cents (an unset axis: the centre); 0 when read */
APRESS_COLD static int position(const char *t, const char *e, float em, float rem, css_len *x, css_len *y) {
    int n = 0, k, swap = 0;
    css_len v[2];
    memset(v, 0, sizeof v);
    while (t < e && n < 2) {
        const char *w;
        while (t < e && ws(*t)) t++;
        if (t >= e) break;
        for (w = t; w < e && !ws(*w); w++) {}
        if ((k = WORD(" left center right top bottom ", t, (int)(w - t))) >= 0) {
            v[n].set = 1, v[n].pct = k == 0 || k == 3 ? 0 : k == 2 || k == 4 ? 100 : 50;
            if (k >= 3) swap |= 1 << n; /* a vertical word */
            t = w;
        } else if (length(&t, w, em, rem, &v[n]) || v[n].a) return -1;
        n++;
    }
    if (!n) return -1;
    if (n == 1) v[1].set = 1, v[1].pct = 50;
    if (swap & 1) { /* a vertical word first: x and y the other way */
        css_len s = v[0];
        v[0] = v[1], v[1] = s;
    }
    *x = v[0], *y = v[1];
    return 0;
}

/* a linear-gradient(...) or (R6) radial-gradient(...) into the arena; NULL when it cannot be read */
APRESS_COLD static const css_grad *gradient(apress_doc *d, const char *v, int vl, uint32_t cur) {
    const char *e = v + vl, *p;
    css_grad *g;
    int i, first = 1, radial = vl > 16 && !memcmp(v, "radial-gradient(", 16);
    if (vl < 17 || (memcmp(v, "linear-gradient(", 16) && !radial) || !(g = (css_grad *)apress_alloc(&d->A, sizeof *g))) return NULL;
    g->angle = 180;
    g->radial = radial;
    g->cx.set = g->cy.set = 1, g->cx.pct = g->cy.pct = 50;
    p = v + 16;
    e = skip_group(v + 15, e) - 1;
    while (p < e) {
        const char *end = until(p, e, ','), *q = p;
        int n = (int)(end - p);
        trim(&q, &n);
        p = end + 1;
        if (first && radial) { /* [circle | ellipse] [a size: a keyword, or one or two lengths] [at a position] */
            const char *t = q, *qe = q + n;
            int ok, nl = 0;
            css_len l;
            color_of(q, (int)(until(q, qe, ' ') - q), cur, &ok);
            first = 0;
            if (!ok) {
                while (t < qe) {
                    const char *w;
                    int k;
                    while (t < qe && ws(*t)) t++;
                    for (w = t; w < qe && !ws(*w); w++) {}
                    if (w == t) break;
                    if ((k = WORD(" ellipse circle farthest-corner closest-side closest-corner farthest-side at ", t, (int)(w - t))) == 6) {
                        if (position(w, qe, 0, 0, &g->cx, &g->cy)) return NULL;
                        break;
                    }
                    if (k == 0 || k == 1) g->circle = k;
                    else if (k > 1) g->size = k - 2;
                    else if (!length(&t, w, 0, 0, &l) && !l.a && nl < 2) {
                        if (nl++) g->ry = l;
                        else g->rx = g->ry = l, g->size = 4;
                        continue;
                    } else
                        return NULL;
                    t = w;
                }
                if (nl == 1 && !g->circle && memcmp(q, "ellipse", 7)) g->circle = 1; /* one radius: a circle */
                continue;
            }
        }
        if (first && n > 3 && !memcmp(q, "to ", 3)) { /* to right, to top left ... */
            const char *w;
            int b = 0, top, right;
            for (w = q + 3; w < q + n; w = until(w, q + n, ' ') + 1) b |= 1 << (WORD(" top right bottom left ", w, (int)(until(w, q + n, ' ') - w)) + 1);
            top = b & 2, right = b & 4;
            if ((b & 10) && (b & 20)) g->corner = top ? (right ? 1 : 4) : (right ? 2 : 3);
            else g->angle = top ? 0 : right ? 90 : (b & 8) ? 180 : 270;
            first = 0;
            continue;
        }
        if (first) {
            const char *t = q;
            float f;
            if (!num(&t, q + n, &f) && t + 3 <= q + n && !memcmp(t, "deg", 3)) {
                g->angle = f;
                first = 0;
                continue;
            }

        }
        first = 0;
        if (g->n < 8) { /* a stop: a colour (its functions whole), and a position maybe */
            const char *t = until(q, q + n, ' ');
            int ok;
            css_len l;
            g->col[g->n] = color_of(q, (int)(t - q), cur, &ok);
            if (!ok) return NULL;
            g->pos[g->n] = t < q + n && !length(&t, q + n, 0, 0, &l) ? l.pct : -1;
            g->post[g->n] = g->pos[g->n] >= 0 ? l.pt : 0; /* R6: a stop placed by a length */
            g->n++;
        }
    }
    if (g->n < 1) return NULL;
    if (g->pos[0] < 0) g->pos[0] = 0;
    if (g->pos[g->n - 1] < 0) g->pos[g->n - 1] = 100;
    for (i = 1; i < g->n; i++) /* stops without a place: spread between their neighbours (CSS) */
        if (g->pos[i] < 0) {
            int j = i;
            while (g->pos[j] < 0) j++;
            for (; i < j; i++) g->pos[i] = g->pos[i - 1] + (g->pos[j] - g->pos[i - 1]) / (float)(j - i + 1);
        }
    return g;
}

APRESS_COLD void apress_css_grad_axis(const css_grad *g, float w, float h, apress_deco *o) {
    float a = g->angle, s, c, l;
    int i;
    if (g->radial) { /* R6: the unit circle under the ellipse's radii, at its centre (CSS Images 3's sizes) */
        float cx = CSS_LEN(g->cx, w), cy = CSS_LEN(g->cy, h), dx0 = apress_fabsf(cx), dx1 = apress_fabsf(w - cx), dy0 = apress_fabsf(cy),
              dy1 = apress_fabsf(h - cy), sx = g->size == 1 || g->size == 2 ? AP_MIN(dx0, dx1) : AP_MAX(dx0, dx1),
              sy = g->size == 1 || g->size == 2 ? AP_MIN(dy0, dy1) : AP_MAX(dy0, dy1), rx, ry;
        if (g->size == 4) rx = CSS_LEN(g->rx, w), ry = g->circle ? rx : CSS_LEN(g->ry, h);
        else if (g->circle) rx = ry = g->size == 1 ? AP_MIN(sx, sy) : g->size == 3 ? AP_MAX(sx, sy) : apress_sqrtf(sx * sx + sy * sy);
        else if (g->size == 0 || g->size == 2) rx = sx * 1.41421356f, ry = sy * 1.41421356f; /* the corner on the ellipse of that shape */
        else rx = sx, ry = sy;
        rx = rx < 0.01f ? 0.01f : rx, ry = ry < 0.01f ? 0.01f : ry;
        o->radial = 1;
        o->rc[0] = o->rc[1] = o->rc[2] = o->rc[3] = o->rc[4] = 0, o->rc[5] = 1;
        o->m[0] = rx, o->m[1] = o->m[2] = 0, o->m[3] = ry, o->m[4] = cx, o->m[5] = cy;
        o->nstops = g->n;
        for (i = 0; i < g->n; i++) o->stops[i].offset = g->pos[i] / 100 + g->post[i] / rx, o->stops[i].rgba = g->col[i];
        return;
    }
    if (g->corner) { /* to a corner: the line square to the other diagonal */
        float t = apress_atan2f(h, w) * 180 / AP_PI;
        a = g->corner == 1 ? t : g->corner == 2 ? 180 - t : g->corner == 3 ? 180 + t : 360 - t;
    }
    a *= AP_PI / 180;
    s = apress_sinf(a), c = apress_cosf(a);
    l = apress_fabsf(w * s) + apress_fabsf(h * c); /* the W3C length of the gradient line */
    o->gx0 = w / 2 - s * l / 2, o->gy0 = h / 2 + c * l / 2;
    o->gx1 = w / 2 + s * l / 2, o->gy1 = h / 2 - c * l / 2;
    o->nstops = g->n;
    for (i = 0; i < g->n; i++) o->stops[i].offset = g->pos[i] / 100 + (l > 0 ? g->post[i] / l : 0), o->stops[i].rgba = g->col[i];
}

/* ---------------------------------------------------------------- matching */

APRESS_COLD static int has_word(const char *list, const char *s, int n) {
    const char *p = list;
    if (!list) return 0;
    while ((p = strstr(p, " ")) != NULL && p[1]) {
        p++;
        if (!strncmp(p, s, (size_t)n) && p[n] == ' ') return 1;
    }
    return 0;
}

APRESS_COLD static int nth_ok(int a, int b, int i) { return a ? (i - b) % a == 0 && (i - b) / a >= 0 : i == b; }

APRESS_COLD static int match_cmp(const css_cmp *c, const css_node *n) {
    int i;
    if (c->tagl && (!n->tag || (int)strlen(n->tag) != c->tagl || memcmp(n->tag, c->tag, (size_t)c->tagl))) return 0;
    if (c->idl && (!n->id || (int)strlen(n->id) != c->idl || memcmp(n->id, c->id, (size_t)c->idl))) return 0;
    for (i = 0; i < c->ncls; i++)
        if (!has_word(n->cls, c->cls[i], c->clsl[i])) return 0;
    for (i = 0; i < c->npc; i++) {
        int k = c->pc[i], ok;
        ok = k == PC_ROOT ? !n->parent : k == PC_FIRST ? n->index == 1 : k == PC_LAST ? n->index == n->count : k == PC_ONLY ? n->count == 1
             : k == PC_NTH ? nth_ok(c->pa[i], c->pb[i], n->index) : k == PC_NTHL ? nth_ok(c->pa[i], c->pb[i], n->count - n->index + 1)
             : k == PC_NOT ? c->neg[i] && !match_cmp(c->neg[i], n) : 0;
        if (!ok) return 0;
    }
    return 1;
}

/* compounds 0..k of r against n (k: n's own), right to left, trying every ancestor or sibling a combinator allows */
APRESS_COLD static int match(const css_rule *r, int k, const css_node *n) {
    const css_node *m;
    if (!n || !match_cmp(&r->c[k], n)) return 0;
    if (k == 0) return 1;
    switch (r->comb[k]) {
    case '>': return match(r, k - 1, n->parent);
    case '+': return match(r, k - 1, n->prev);
    case '~':
        for (m = n->prev; m; m = m->prev)
            if (match(r, k - 1, m)) return 1;
        return 0;
    default:
        for (m = n->parent; m; m = m->parent)
            if (match(r, k - 1, m)) return 1;
        return 0;
    }
}

/* ---------------------------------------------------------------- the cascade */

/* R7: the face of family n for weight w and style it, as CSS Fonts 4 matches: its style first (italic or oblique for
 * italic, else normal), then a weight within the face's range; else from 400 to 500 the heavier up to 500, then the
 * lighter, then the heavier; below 400 the lighter first; above 500 the heavier first (the nearest each time; the last
 * rule of equals). -1: none (or none that opens) */
APRESS_COLD static int face_match(const apress_cssdb *db, const char *n, int nl, int w, int it) {
    int i, pass, best = -1, bk = 0x7FFFFFFF;
    for (pass = 0; pass < 2 && best < 0; pass++)
        for (i = 0; i < db->nfaces; i++) {
            const css_face *f = &db->faces[i];
            int k, lo = f->wmin, hi = f->wmax, mid = w >= 400 && w <= 500;
            if (f->slot < 0 || (f->italic != it) != pass || f->fl != nl) continue;
            for (k = 0; k < nl && ((unsigned char)(f->family[k] | 32) == (unsigned char)(n[k] | 32)); k++) {}
            if (k < nl) continue;
            k = w >= lo && w <= hi ? 0 : lo > w ? (mid ? (lo <= 500 ? 1000 : 3000) : w < 400 ? 2000 : 1000) + lo - w : (mid || w > 500 ? 2000 : 1000) + w - hi;
            if (k <= bk) bk = k, best = i;
        }
    return best;
}

/* R7: the fonts of a style: font-family's first face matched for its weight and style (opened when first used, said once
 * when it cannot be), a second face for what the first lacks, monospace or the body's after them; a role (0, 1, or a
 * combination of them: AP_COMBO0 + k) */
APRESS_COLD static int resolve_face(apress_doc *d, const css_style *s) {
    apress_cssdb *db = d->css;
    const char *v = s->fam.s, *e = v ? v + s->fam.n : NULL;
    int slot[2] = {0, -1}, nat[2] = {0, 0}, ns = 0, mono = 0, k;
    while (v && v < e && ns < 2) {
        const char *end = until(v, e, ','), *n = v;
        int nl = (int)(end - v), i;
        v = end + 1;
        trim(&n, &nl);
        if (nl >= 2 && (*n == '"' || *n == '\'')) n++, nl -= 2;
        if (WORD(" monospace ui-monospace ", n, nl) >= 0 || WORD(" sans-serif serif system-ui cursive fantasy ui-sans-serif ui-serif ", n, nl) >= 0) {
            mono = WORD(" monospace ui-monospace ", n, nl) >= 0;
            if (!ns) slot[ns++] = mono;
            break;
        }
        while ((i = face_match(db, n, nl, s->weight, s->italic)) >= 0) { /* a face that does not open: the family's next best */
            css_face *f = &db->faces[i];
            if (!f->opened && (f->opened = 1, f->slot = apress_font_face(d, f->path, AP_FACE0 + i)) < 0)
                apress_warn(d, 0, "cannot load @font-face '%.*s': %s", f->fl, f->family, f->path);
            if (f->slot < 0) continue;
            if (!ns) mono = strstr(f->path, "Mono") || strstr(f->path, "mono");
            slot[ns] = f->slot, nat[ns++] = (s->weight >= 600 && f->wmax >= 600 ? IF_BOLD : 0) | (s->italic && f->italic ? IF_ITALIC : 0);
            break;
        }
    }
    if (ns == 1 && slot[0] <= 1 && !nat[0]) return slot[0]; /* the body's or monospace: as ever */
    if (!ns) return 0;
    for (k = 0; k < d->ncombo; k++) {
        const apress_combo *c = &d->combo[k];
        if (c->prim == slot[0] && c->fb == slot[1] && c->nat == nat[0] && c->fbnat == nat[1] && c->mono == mono) return AP_COMBO0 + k;
    }
    if (k >= AP_MAX_COMBO) return slot[0];
    d->combo[k].prim = (signed char)slot[0], d->combo[k].fb = (signed char)slot[1], d->combo[k].nat = (uint8_t)nat[0];
    d->combo[k].fbnat = (uint8_t)nat[1], d->combo[k].mono = (uint8_t)mono;
    d->ncombo++;
    return AP_COMBO0 + k;
}

/* a border side: width, style, colour in any order */

/* border styles: their style for the layout (BSTYLE1[k + 1], k the place in the list or -1): 0 none, 1 solid (groove,
 * ridge, inset, outset and double too), 2 dashed, 3 dotted */
static const char BSTYLES[] = " none hidden solid dashed dotted double groove ridge inset outset ";
static const char BSTYLE1[] = "\0\0\0\1\2\3\1\1\1\1\1";
APRESS_COLD static void border(const char *v, int vl, float em, uint32_t cur, float *w, uint8_t *s, uint32_t *c) {
    const char *e = v + vl;
    *w = 2.25f, *s = 0, *c = cur; /* medium: 3 px */
    while (v < e) {
        const char *t = v, *ve, *u;
        int k, ok, n;
        css_len l;
        while (t < e && ws(*t)) t++;
        for (ve = t; ve < e && !ws(*ve); ve = *ve == '(' ? skip_group(ve, e) : ve + 1) {}
        n = (int)(ve - t);
        v = ve;
        if (!n) continue;
        if ((k = WORD(BSTYLES, t, n)) >= 0) *s = (uint8_t)BSTYLE1[k + 1];
        else if ((k = WORD(" thin medium thick ", t, n)) >= 0) *w = k == 0 ? 0.75f : k == 1 ? 2.25f : 3.75f;
        else if ((u = t, !length(&u, ve, em, em, &l)) && u == ve) *w = l.pt; /* R7: read apart (5%. left t past the word's start) */
        else {
            uint32_t col = color_of(t, n, cur, &ok);
            if (ok) *c = col;
        }
    }
    if (!*s) *w = 0;
}

/* one to four values in the CSS order (top right bottom left): n read */
APRESS_COLD static int four(const char *v, int vl, float em, float rem, css_len *out) {
    const char *e = v + vl;
    int n = 0;
    while (n < 4 && v < e && !length(&v, e, em, rem, &out[n])) n++;
    if (!n) return 0;
    if (n < 2) out[1] = out[0];
    if (n < 3) out[2] = out[0];
    if (n < 4) out[3] = out[1];
    return n;
}

/* a declaration's value into the style (v expanded); pass 0: font-size alone, pass 1: the rest */
/* how each property is read (PR[prop]): a keyword (a byte from the word's place in KW[arg].list, mapped by .map), a
 * length, four lengths, four in points, a number (arg: kept to 0 - 1), points; H_HAND: by hand below. off and size: its
 * fields, which inherit and initial copy */
enum { H_HAND, H_KW, H_LEN, H_LEN4, H_PT4, H_NUM, H_PT };
typedef struct prule {
    uint8_t how, arg, size;
    unsigned short off;
} prule;
#define R(how, arg, a, b) \
    {how, arg, (uint8_t)(offsetof(css_style, b) + sizeof(((css_style *)0)->b) - offsetof(css_style, a)), (unsigned short)offsetof(css_style, a)}
#define R1(how, arg, a) R(how, arg, a, a)
static const prule PR[P_ACCEPTED] = {
    [P_COLOR] = R1(H_HAND, 0, color), [P_SIZE] = R1(H_HAND, 0, size), [P_LEAD] = R(H_HAND, 0, lead, lead_pt), [P_LETTER] = R1(H_PT, 0, letter),
    [P_WEIGHT] = R1(H_HAND, 0, weight), [P_STYLE] = R1(H_KW, 0, italic), [P_ALIGN] = R1(H_KW, 1, align), [P_TRANSFORM] = R1(H_KW, 2, transform),
    [P_WS] = R1(H_KW, 3, nowrap), [P_LISTTYPE] = R1(H_HAND, 0, list), [P_NUMERIC] = R1(H_KW, 4, tabular), [P_SYNTH] = R1(H_KW, 5, nosynth),
    [P_FAMILY] = R1(H_HAND, 0, fam), [P_LIST] = R1(H_HAND, 0, list), [P_DISPLAY] = R1(H_KW, 6, display), [P_OVERFLOW] = R1(H_KW, 7, overflow),
    [P_FLEXDIR] = R1(H_KW, 8, flexdir), [P_FLEXWRAP] = R1(H_KW, 9, wrap), [P_JUSTIFY] = R1(H_KW, 10, justify), [P_ITEMS] = R1(H_KW, 11, items),
    [P_SELF] = R1(H_KW, 12, self), [P_BB] = R1(H_KW, 13, bbefore), [P_BA] = R1(H_KW, 14, bafter), [P_BI] = R1(H_KW, 15, binside),
    [P_PBB] = R1(H_KW, 13, bbefore), [P_PBA] = R1(H_KW, 14, bafter), [P_PBI] = R1(H_KW, 15, binside), [P_VALIGN] = R1(H_KW, 16, valign),
    [P_DECO] = R1(H_HAND, 0, deco), [P_TLAYOUT] = R1(H_KW, 17, fixed), [P_BOXSIZING] = R1(H_KW, 18, bsz), [P_POSITION] = R1(H_KW, 19, pos),
    [P_TOP] = R1(H_LEN, 0, top), [P_LEFT] = R1(H_LEN, 0, left), [P_RIGHT] = R1(H_LEN, 0, right), [P_BOTTOM] = R1(H_LEN, 0, bottom), [P_W] = R1(H_LEN, 0, w), [P_H] = R1(H_LEN, 0, h), [P_MINW] = R1(H_LEN, 0, minw),
    [P_MAXW] = R1(H_LEN, 0, maxw), [P_MINH] = R1(H_LEN, 0, minh), [P_MAXH] = R1(H_LEN, 0, maxh), [P_MARGIN] = R1(H_LEN4, 0, m),
    [P_MT] = R1(H_LEN, 0, m[0]), [P_MR] = R1(H_LEN, 0, m[1]), [P_MB] = R1(H_LEN, 0, m[2]), [P_ML] = R1(H_LEN, 0, m[3]),
    [P_PADDING] = R1(H_LEN4, 0, p), [P_PT] = R1(H_LEN, 0, p[0]), [P_PR] = R1(H_LEN, 0, p[1]), [P_PB] = R1(H_LEN, 0, p[2]),
    [P_PL] = R1(H_LEN, 0, p[3]), [P_GAP] = R(H_HAND, 0, gapr, gapc), [P_ROWGAP] = R1(H_LEN, 0, gapr), [P_COLGAP] = R1(H_LEN, 0, gapc),
    [P_FLEX] = R(H_HAND, 0, grow, shrink), [P_GROW] = R1(H_NUM, 0, grow), [P_SHRINK] = R1(H_NUM, 0, shrink), [P_BASIS] = R1(H_LEN, 0, basis),
    [P_OPACITY] = R1(H_NUM, 1, opacity), [P_BG] = R(H_HAND, 0, bg, grad), [P_BGC] = R(H_HAND, 0, bg, grad), [P_BGI] = R(H_HAND, 0, bg, grad),
    [P_BORDER] = R(H_HAND, 0, bs, bc), [P_BT] = R(H_HAND, 0, bs, bc), [P_BR] = R(H_HAND, 0, bs, bc), [P_BBOT] = R(H_HAND, 0, bs, bc),
    [P_BL] = R(H_HAND, 0, bs, bc), [P_BWIDTH] = R1(H_PT4, 0, bw), [P_BSTYLE] = R1(H_HAND, 0, bs), [P_BCOLOR] = R1(H_HAND, 0, bc),
    [P_BTW] = R1(H_HAND, 0, bw[0]), [P_BRW] = R1(H_HAND, 0, bw[1]), [P_BBW] = R1(H_HAND, 0, bw[2]), [P_BLW] = R1(H_HAND, 0, bw[3]),
    [P_BTS] = R1(H_HAND, 0, bs[0]), [P_BRS] = R1(H_HAND, 0, bs[1]), [P_BBS] = R1(H_HAND, 0, bs[2]), [P_BLS] = R1(H_HAND, 0, bs[3]),
    [P_BTC] = R1(H_HAND, 0, bc[0]), [P_BRC] = R1(H_HAND, 0, bc[1]), [P_BBC] = R1(H_HAND, 0, bc[2]), [P_BLC] = R1(H_HAND, 0, bc[3]),
    [P_RADIUS] = R1(H_PT4, 0, r), [P_RTL] = R1(H_PT, 0, r[0]), [P_RTR] = R1(H_PT, 0, r[1]), [P_RBR] = R1(H_PT, 0, r[2]),
    [P_RBL] = R1(H_PT, 0, r[3]), [P_PAGE] = R1(H_HAND, 0, page), [P_CONTENT] = R(H_HAND, 0, content, contentl),
    [P_GRIDCOLS] = R1(H_HAND, 0, tracks), [P_DECOLINE] = R1(H_HAND, 0, deco), [P_INDENT] = R1(H_LEN, 0, indent),
    [P_SHADOW] = R1(H_HAND, 0, shadow), [P_FLOAT] = R1(H_KW, 20, floatv), [P_CLEAR] = R1(H_KW, 21, clear), [P_COLCOUNT] = R1(H_HAND, 0, ncols),
    [P_COLWIDTH] = R1(H_LEN, 0, colw), [P_COLUMNS] = R(H_HAND, 0, ncols, colw), [P_COLRULE] = R(H_HAND, 0, crw, crc), [P_CRW] = R1(H_HAND, 0, crw),
    [P_CRS] = R1(H_HAND, 0, crs), [P_CRC] = R1(H_HAND, 0, crc), [P_COLSPAN] = R1(H_KW, 22, span), [P_BGSIZE] = R(H_HAND, 0, bgsz, bgh),
    [P_BGPOS] = R(H_HAND, 0, bgx, bgy), [P_BGREP] = R1(H_KW, 23, bgrep), [P_Z] = R1(H_HAND, 0, z)};
#undef R
#undef R1
static const struct {
    const char *list, *map; /* map: the byte for each word (none: its place) */
} KW[24] = {{" normal italic oblique ", "\0\1\1"},
            {" left start justify center right end ", "\0\0\1\2\3\3"}, /* AL_LEFT, AL_JUSTIFY, AL_CENTER, AL_RIGHT */
            {" none uppercase lowercase capitalize ", NULL},
            {" normal nowrap pre pre-wrap pre-line break-spaces ", NULL},
            {" normal tabular-nums ", NULL},
            {" weight style none ", "\0\0\1"},
            {" block inline inline-block flex grid table table-header-group none list-item inline-flex table-row-group table-row table-cell contents ",
             "\0\1\2\3\4\5\6\7\10\3\0\0\0\0"},
            {" visible hidden clip scroll auto ", "\0\1\1\0\0"},
            {" row column row-reverse column-reverse ", "\0\1\0\1"},
            {" nowrap wrap wrap-reverse ", "\0\1\1"},
            {" flex-start start left normal flex-end end right center space-between space-around space-evenly stretch ", "\0\0\0\0\1\1\1\2\3\4\4\0"},
            {" stretch normal flex-start start flex-end end center baseline ", "\0\0\1\1\2\2\3\4"},
            {" auto stretch normal flex-start start flex-end end center baseline ", "\0\1\1\2\2\3\3\4\5"},
            {" auto avoid page always left right recto verso ", "\0\0\1\1\1\1\1\1"},
            {" auto avoid avoid-page page always left right ", "\0\1\1\2\2\2\2"},
            {" auto avoid avoid-page ", "\0\1\1"},
            {" baseline top middle bottom ", NULL},
            {" auto fixed ", NULL},
            {" content-box border-box ", NULL},
            {" static relative absolute fixed sticky ", "\0\1\2\2\0"}, /* 2 (R6): absolute, fixed as it on its page */
            {" none left right inline-start inline-end ", "\0\1\2\1\2"},
            {" none left right both inline-start inline-end ", "\0\1\2\3\1\2"},
            {" none all ", NULL},
            {" repeat no-repeat repeat-x repeat-y space round ", "\0\1\2\3\0\0"}};

APRESS_COLD static int hex_digit(char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; }

/* content: its strings joined (escapes read), counter(page) and counter(pages) as numbers (page 0: left out) */
APRESS_COLD static int content_text(const char *t, const char *e, char *out, int cap, int page, int pages) {
    int o = 0;
    while (t < e && o < cap - 12) {
        if (*t == '"' || *t == '\'') {
            const char *g = skip_group(t, e) - 1; /* its closing quote */
            for (t++; t < g && o < cap - 12; t++) {
                if (*t == '\\' && t + 1 < g) { /* an escape: up to six hex digits (a space after them dropped), else the character */
                    uint32_t cp = 0;
                    int k = 0, v;
                    while (k < 6 && t + 1 < g && (v = hex_digit(t[1])) >= 0) cp = cp * 16 + (uint32_t)v, t++, k++;
                    if (k) {
                        o += apress_utf8_put(cp && cp < 0x110000 ? cp : 0xFFFD, out + o);
                        t += t + 1 < g && t[1] == ' ';
                        continue;
                    }
                    t++;
                }
                out[o++] = *t;
            }
            t = g + 1;
        } else if (e - t > 8 && !memcmp(t, "counter(", 8)) {
            const char *g = skip_group(t + 7, e);
            if (page > 0) o += snprintf(out + o, (size_t)(cap - o), "%d", g - t > 13 && !memcmp(t + 8, "pages", 5) ? pages : page);
            t = g;
        } else
            t++;
    }
    out[o] = 0;
    return o;
}

/* grid-template-columns' tracks: lengths, fr, auto, repeat(n, ...) */
APRESS_COLD static void tracks(const char *t, const char *e, css_tracks *tr, float em, float rem) {
    while (t < e && tr->n < 12) {
        float f;
        const char *w;
        while (t < e && ws(*t)) t++;
        w = t;
        if (t >= e) break;
        if (e - t > 7 && !memcmp(t, "repeat(", 7)) {
            const char *g = skip_group(t + 6, e), *in = t + 7;
            int times = !num(&in, g, &f) && f < 13 ? (int)f : 0, n0 = -1;
            in = until(in, g - 1, ',') + 1;
            while (times-- > 0 && tr->n < 12 && tr->n != n0) n0 = tr->n, tracks(in, g - 1, tr, em, rem);
            t = g;
        } else if (!num(&w, e, &f) && w + 2 <= e && !memcmp(w, "fr", 2))
            tr->fr[tr->n++] = f, t = w + 2;
        else if (!length(&t, e, em, rem, &tr->len[tr->n]))
            tr->n++;
        else if (WORD(" auto ", t, (int)(until(t, e, ' ') - t)) == 0)
            tr->fr[tr->n++] = 1, t = until(t, e, ' ');
        else
            break;
    }
}

/* R6: background-image: url(...): a local file under its sheet's folder (file:/// too), at most 32 MiB; http, https and
 * data: are not read (said once) */
APRESS_COLD static void bg_image(apress_doc *d, css_style *s, const char *u, const char *e) {
    const char *a = u + 4, *b = skip_group(u + 3, e) - 1;
    char path[1024];
    int i;
    while (a < b && (ws(*a) || *a == '"' || *a == '\'')) a++;
    while (b > a && (ws(b[-1]) || b[-1] == '"' || b[-1] == '\'')) b--;
    if (b - a > 9 && !memcmp(a, "file:///", 8)) a += 8 - (a[9] != ':' ? 1 : 0);
    if (b <= a || b - a >= (int)sizeof path) return;
    memcpy(path, a, (size_t)(b - a));
    path[b - a] = 0;
    i = apress_image_load_from(d, path, d->css->cur ? d->css->cur : "", (size_t)32 << 20, 0);
    s->bgimg = i >= 0 ? i + 1 : 0;
}

/* R6: the rest of a background shorthand after its image: position [/ size], repetition, colour */
APRESS_COLD static void bg_words(css_style *s, const char *t, const char *e, float em, float rem) {
    const char *ps = NULL, *pe = NULL;
    int k, ok, size = 0;
    while (t < e) {
        const char *w;
        uint32_t c;
        while (t < e && ws(*t)) t++;
        for (w = t; w < e && !ws(*w) && *w != '/'; w = *w == '(' ? skip_group(w, e) : w + 1) {}
        if (t < e && *t == '/') {
            size = 1, t++;
            continue;
        }
        if (w == t) break;
        if ((k = WORD(" repeat no-repeat repeat-x repeat-y space round ", t, (int)(w - t))) >= 0) s->bgrep = (uint8_t)(k == 1 ? 1 : k == 2 ? 2 : k == 3 ? 3 : 0);
        else if (size && (k = WORD(" auto cover contain ", t, (int)(w - t))) >= 0) s->bgsz = (uint8_t)k;
        else if (size) {
            const char *q = t;
            if (!length(&q, w, em, rem, s->bgsz == 3 ? &s->bgh : &s->bgw)) s->bgsz = 3;
        } else if (c = color_of(t, (int)(w - t), s->color, &ok), ok)
            s->bg = c;
        else {
            if (!ps) ps = t;
            pe = w;
        }
        t = w;
    }
    if (ps) position(ps, pe, em, rem, &s->bgx, &s->bgy);
}

APRESS_COLD static void apply(apress_doc *d, css_style *s, const css_style *par, int prop, const char *v, int vl) {
    float em = s->size, rem = d->css->root.size ? d->css->root.size : d->base, f;
    int k, ok, i;
    css_len l, q[4];
    const char *t = v, *e = v + vl;
    uint32_t c;
    const prule *pr;
    char *fp;
    memset(&l, 0, sizeof l); /* R6: flex: 1 reads it (its basis) when no length follows: never left undefined */
    if (prop >= P_ACCEPTED) return; /* read and kept, not drawn (SVG's classes take them): no rule of PR[] */
    pr = &PR[prop], fp = (char *)s + pr->off;
    if (pr->how == H_KW) {
        if ((k = WORD(KW[pr->arg].list, v, vl)) >= 0) *fp = (char)(KW[pr->arg].map ? KW[pr->arg].map[k] : k);
        if (prop == P_ALIGN) s->decl |= CSSD_ALIGN;
        return;
    }
    if (pr->how) {
        if (WORD(" none normal max-content min-content fit-content content ", v, vl) >= 0) memset(fp, 0, pr->size);
        else if (pr->how == H_NUM) {
            if (!num(&t, e, &f)) *(float *)(void *)fp = pr->arg ? (f < 0 ? 0 : f > 1 ? 1 : f) : f;
        } else if (pr->how == H_LEN4 || pr->how == H_PT4) {
            if (four(v, vl, em, rem, q)) {
                for (i = 0; i < 4; i++)
                    if (pr->how == H_LEN4) ((css_len *)(void *)fp)[i] = q[i];
                    else ((float *)(void *)fp)[i] = prop == P_RADIUS && q[i].pct > 0 && q[i].pt == 0 ? -q[i].pct : q[i].pt; /* R7: 50 %: kept negative */
            }
        } else if (!length(&t, e, em, rem, &l)) {
            if (pr->how == H_LEN) *(css_len *)(void *)fp = l;
            else *(float *)(void *)fp = prop >= P_RTL && prop <= P_RBL && l.pct > 0 && l.pt == 0 ? -l.pct : l.pt;
        }
        return;
    }
    switch (prop) {
    case P_COLOR:
        c = color_of(v, vl, par->color, &ok);
        if (ok) s->color = c, s->decl |= CSSD_COLOR;
        break;
    case P_SIZE: {
        static const float KS[9] = {0.6f, 0.75f, 0.89f, 1, 1.2f, 1.5f, 2, 0.83f, 1.2f};
        k = WORD(" xx-small x-small small medium large x-large xx-large smaller larger ", v, vl);
        if (k >= 0) s->size = (k < 7 ? d->base : par->size) * KS[k];
        else if (!length(&t, e, par->size, rem, &l) && !l.a) s->size = l.pt + l.pct * par->size / 100;
        s->size = s->size < 1 ? 1 : s->size > 400 ? 400 : s->size;
        break;
    }
    case P_LEAD:
        if (WORD(" normal ", v, vl) == 0) s->lead = 1.2f, s->lead_pt = 0;
        else if (!num(&t, e, &f) && t == e) s->lead = f, s->lead_pt = 0;
        else if ((t = v) != NULL && !length(&t, e, em, rem, &l)) s->lead = (l.pt + l.pct * em / 100) / (em > 0 ? em : 1), s->lead_pt = 0;
        break;
    case P_WEIGHT:
        if ((k = WORD(" normal bold bolder lighter ", v, vl)) >= 0) s->weight = (short)(k == 1 || (k == 2 && par->weight < 600) ? 700 : k == 2 ? 900 : 400);
        else if (!num(&t, e, &f)) s->weight = (short)f;
        break;
    case P_LISTTYPE: case P_LIST:
        for (; t < e; t = until(t, e, ' ') + 1)
            if ((k = WORD(" none disc circle square decimal decimal-leading-zero lower-alpha upper-alpha lower-roman upper-roman ", t,
                          (int)(until(t, e, ' ') - t))) >= 0) {
                s->list = (uint8_t)(k + 1);
                break;
            }
        break;
    case P_FAMILY: /* R7: as written; its face once the weight and style are known (resolve_face) */
        s->fam.s = apress_strndup(&d->A, v, (size_t)vl), s->fam.n = s->fam.s ? vl : 0;
        break;
    case P_DECO: case P_DECOLINE:
        s->deco = (uint8_t)(strstr(v, "line-through") && strstr(v, "line-through") < e ? 2 : strstr(v, "underline") && strstr(v, "underline") < e);
        break;
    case P_GAP:
        if (!length(&t, e, em, rem, &s->gapr)) {
            s->gapc = s->gapr;
            length(&t, e, em, rem, &s->gapc);
        }
        break;
    case P_FLEX: /* none, auto, a number [number] [basis] */
        if ((k = WORD(" none auto initial ", v, vl)) >= 0) s->grow = k == 1 ? 1 : 0, s->shrink = k == 0 ? 0 : 1;
        else if (!num(&t, e, &s->grow)) {
            s->shrink = 1;
            memset(&s->basis, 0, sizeof s->basis);
            s->basis.set = 1;
            if (num(&t, e, &s->shrink)) s->shrink = 1;
            length(&t, e, em, rem, &l);
            if (l.set) s->basis = l;
        }
        break;
    case P_BG: case P_BGC: case P_BGI: {
        const char *g = prop != P_BGC ? strstr(v, "linear-gradient(") : NULL, *gr = prop != P_BGC ? strstr(v, "radial-gradient(") : NULL,
                   *u = prop != P_BGC ? strstr(v, "url(") : NULL;
        if (WORD(" none ", v, vl) == 0) {
            if (prop != P_BGC) s->grad = NULL, s->bgimg = 0;
            if (prop == P_BG) s->bg = 0;
            break;
        }
        if (gr && (!g || gr < g)) g = gr; /* R6: a radial gradient too */
        if (g && g < e && vl > 16) {
            s->grad = gradient(d, g, (int)(e - g), s->color);
            if (prop == P_BG) s->bg = 0, s->bgimg = 0;
        } else if (u && u < e) { /* R6: an image, then (the shorthand) its place, size, repetition and colour */
            bg_image(d, s, u, e);
            if (prop == P_BG) {
                s->grad = NULL, s->bg = 0;
                bg_words(s, skip_group(u + 3, e), e, em, rem);
            }
        } else if (prop != P_BGI)
            for (; t < e; t = until(t, e, ' ') + 1) { /* the shorthand: its colour among the other words */
                c = color_of(t, (int)(until(t, e, ' ') - t), s->color, &ok);
                if (ok) {
                    s->bg = c;
                    if (prop == P_BG) s->grad = NULL, s->bgimg = 0;
                    break;
                }
            }
        break;
    }
    case P_BGSIZE: /* cover, contain, auto, one or two lengths */
        if ((k = WORD(" auto cover contain ", v, vl)) >= 0) s->bgsz = (uint8_t)k;
        else {
            memset(&s->bgw, 0, sizeof s->bgw * 2);
            if (!length(&t, e, em, rem, &s->bgw)) s->bgsz = 3, length(&t, e, em, rem, &s->bgh);
        }
        break;
    case P_BGPOS: position(v, e, em, rem, &s->bgx, &s->bgy); break;
    case P_SHADOW: { /* none, or up to four: [inset] x y [blur [spread]] [colour], the colour currentColor unless given */
        css_shadow *sh = WORD(" none ", v, vl) ? (css_shadow *)apress_alloc(&d->A, sizeof *sh) : NULL;
        while (sh && t < e && sh->n < 4) {
            const char *end = until(t, e, ','), *w;
            float L[4] = {0, 0, 0, 0};
            int nl = 0, bad = 0, inset = 0;
            uint32_t col = s->color;
            while (t < end) {
                const char *q;
                while (t < end && ws(*t)) t++;
                for (w = t; w < end && !ws(*w); w = *w == '(' ? skip_group(w, end) : w + 1) {}
                if (w == t) break;
                q = t;
                if (WORD(" inset ", t, (int)(w - t)) == 0) inset = 1;
                else if (!length(&q, w, em, rem, &l) && !l.a && q == w) {
                    if (nl < 4) L[nl++] = l.pt;
                } else {
                    c = color_of(t, (int)(w - t), s->color, &ok);
                    if (ok) col = c;
                    else bad = 1;
                }
                t = w;
            }
            if (nl >= 2 && !bad) {
                sh->s[sh->n].x = L[0], sh->s[sh->n].y = L[1], sh->s[sh->n].blur = L[2] > 0 ? L[2] : 0, sh->s[sh->n].spread = L[3];
                sh->s[sh->n].color = col, sh->s[sh->n].inset = inset, sh->n++;
            }
            t = end + 1;
        }
        s->shadow = sh && sh->n ? sh : NULL;
        break;
    }
    case P_COLCOUNT: case P_COLUMNS: /* column-count: auto or 1 - 6; columns: a count and / or a width */
        for (; t < e; t = until(t, e, ' ') + 1) {
            const char *w = until(t, e, ' '), *q = t;
            while (t < w && ws(*t)) t++;
            if (WORD(" auto ", t, (int)(w - t)) == 0) {
                if (prop == P_COLCOUNT) s->ncols = 0;
                continue;
            }
            q = t;
            if (!num(&q, w, &f) && q == w) s->ncols = f < 1 ? 1 : f > 6 ? 6 : (int)f;
            else if (prop == P_COLUMNS && (q = t, !length(&q, w, em, rem, &l))) s->colw = l;
        }
        break;
    case P_COLRULE: border(v, vl, em, s->color, &s->crw, &s->crs, &s->crc); break;
    case P_CRW:
        if ((k = WORD(" thin medium thick ", v, vl)) >= 0) s->crw = k == 0 ? 0.75f : k == 1 ? 2.25f : 3.75f;
        else if (!length(&t, e, em, rem, &l)) s->crw = l.pt;
        break;
    case P_CRS: s->crs = (uint8_t)BSTYLE1[WORD(BSTYLES, v, vl) + 1]; break;
    case P_CRC:
        c = color_of(v, vl, s->color, &ok);
        if (ok) s->crc = c;
        break;
    case P_Z: s->z = (short)(!num(&t, e, &f) ? (f < -30000 ? -30000 : f > 30000 ? 30000 : f) : 0); break;
    case P_BORDER: case P_BT: case P_BR: case P_BBOT: case P_BL: {
        uint8_t st;
        border(v, vl, em, s->color, &f, &st, &c);
        for (i = 0; i < 4; i++)
            if (prop == P_BORDER || i == prop - P_BT) s->bw[i] = f, s->bs[i] = st, s->bc[i] = c;
        break;
    }
    case P_BSTYLE: case P_BCOLOR: {
        uint32_t cs[4];
        int n = 0;
        while (t < e && n < 4) {
            const char *we;
            while (t < e && ws(*t)) t++;
            for (we = t; we < e && !ws(*we); we = *we == '(' ? skip_group(we, e) : we + 1) {}
            if (we == t) break;
            if (prop == P_BSTYLE) cs[n++] = (uint8_t)BSTYLE1[WORD(BSTYLES, t, (int)(we - t)) + 1];
            else cs[n++] = color_of(t, (int)(we - t), s->color, &ok);
            t = we;
        }
        for (i = n; i < 4 && n; i++) cs[i] = cs[i == 3 ? 1 : 0];
        for (i = 0; i < 4 && n; i++)
            if (prop == P_BSTYLE) s->bs[i] = (uint8_t)cs[i];
            else s->bc[i] = cs[i];
        break;
    }
    case P_BTW: case P_BRW: case P_BBW: case P_BLW: /* R7: a side's width, style or colour of its own (over border:) */
        if ((k = WORD(" thin medium thick ", v, vl)) >= 0) s->bw[prop - P_BTW] = k == 0 ? 0.75f : k == 1 ? 2.25f : 3.75f;
        else if (!length(&t, e, em, rem, &l) && !l.a) s->bw[prop - P_BTW] = l.pt < 0 ? 0 : l.pt;
        break;
    case P_BTS: case P_BRS: case P_BBS: case P_BLS:
        if ((k = WORD(BSTYLES, v, vl)) >= 0) s->bs[prop - P_BTS] = (uint8_t)BSTYLE1[k + 1];
        break;
    case P_BTC: case P_BRC: case P_BBC: case P_BLC:
        c = color_of(v, vl, s->color, &ok);
        if (ok) s->bc[prop - P_BTC] = c;
        break;
    case P_PAGE: s->page = WORD(" auto ", v, vl) == 0 ? NULL : apress_strndup(&d->A, v, (size_t)vl); break;
    case P_CONTENT: { /* strings joined; none, normal: nothing */
        char buf[256];
        int n = content_text(v, e, buf, (int)sizeof buf, 0, 0);
        s->content = n || WORD(" none normal ", v, vl) < 0 ? apress_strndup(&d->A, buf, (size_t)n) : NULL;
        s->contentl = n;
        break;
    }
    case P_GRIDCOLS: {
        css_tracks *tr = (css_tracks *)apress_alloc(&d->A, sizeof *tr);
        if (tr) tracks(v, e, tr, em, rem);
        s->tracks = tr && tr->n ? tr : NULL;
        break;
    }
    default: break;
    }
}

/* inherit, initial, unset, revert: a property's own fields copied from the parent or from the initial style */
APRESS_COLD static int keyword(apress_doc *d, css_style *s, const css_style *par, int prop, const char *v, int vl) {
    int k = WORD(" inherit initial unset revert ", v, vl);
    const css_style *src = k == 0 || (k >= 2 && prop < INHERITED) ? par : &d->css->initial;
    if (k < 0) return 0;
    if (prop < P_ACCEPTED) memcpy((char *)s + PR[prop].off, (const char *)src + PR[prop].off, PR[prop].size);
    return 1;
}

typedef struct hit {
    uint32_t imp, spec, order; /* imp: !important, then the author's over the user agent's */
    const css_decl *d;
} hit;

APRESS_COLD static void init_styles(apress_doc *d) {
    apress_cssdb *db = d->css;
    css_style *s = &db->initial;
    if (s->size) return;
    s->size = d->base;
    s->lead = 1.2f;
    s->color = d->th->ink;
    s->weight = 400;
    s->face = 0;
    s->opacity = 1;
    s->shrink = 1;
    s->list = 2; /* disc */
    db->root = *s;
}

APRESS_COLD const css_style *apress_css_root(apress_doc *d) {
    init_styles(d);
    return &d->css->root;
}

/* the computed style of n (or of its pseudo-element), in the arena */
APRESS_COLD const css_style *apress_css_style(apress_doc *d, css_node *n, int pseudo) {
    apress_cssdb *db = d->css;
    const css_style *par;
    css_style *s;
    hit h[256];
    int nh = 0, i, j, pass;
    if (!db) return NULL;
    init_styles(d);
    par = pseudo ? (n->st ? n->st : &db->root) : n->parent && n->parent->st ? n->parent->st : &db->root;
    if (!(s = (css_style *)apress_alloc(&d->A, sizeof *s))) return par;
    memcpy(s, par, offsetof(css_style, display)); /* the inherited properties */
    memcpy((char *)s + offsetof(css_style, display), (const char *)&db->initial + offsetof(css_style, display),
           sizeof *s - offsetof(css_style, display));
    s->decl = 0;
    for (i = 0; i < db->nrules; i++) {
        const css_rule *r = &db->rules[i];
        if (r->pe != pseudo || !match(r, r->n - 1, n)) continue;
        for (j = 0; j < r->dl.n && nh < 256; j++) {
            hit x;
            x.imp = (uint32_t)r->dl.d[j].imp * 2 + (uint32_t)r->author, x.spec = r->spec, x.order = r->order * 64 + (uint32_t)j, x.d = &r->dl.d[j];
            h[nh++] = x;
        }
    }
    /* sorted by importance, specificity, order (stable: an insertion sort of a few) */
    for (i = 1; i < nh; i++) {
        hit x = h[i];
        for (j = i - 1; j >= 0 && (h[j].imp > x.imp || (h[j].imp == x.imp && (h[j].spec > x.spec || (h[j].spec == x.spec && h[j].order > x.order))));
             j--)
            h[j + 1] = h[j];
        h[j + 1] = x;
    }
    for (i = 0; i < nh; i++) /* custom properties first: inherited, in force for the rest */
        if (h[i].d->prop == -2) {
            css_var *x = (css_var *)apress_alloc(&d->A, sizeof *x);
            if (x) x->next = s->vars, x->name = h[i].d->name, x->nl = h[i].d->nl, x->v = h[i].d->v, x->vl = h[i].d->vl, s->vars = x;
        }
    for (pass = 0; pass < 2; pass++)
        for (i = 0; i < nh; i++) {
            const css_decl *x = h[i].d;
            char buf[1024];
            int n2;
            if (x->prop < 0 || (x->prop == P_SIZE) != (pass == 0)) continue;
            n2 = expand(s->vars, x->v, x->vl, buf, (int)sizeof buf, 0);
            db->cur = x->dir; /* R6: its url()s under its sheet's folder */
            if (!keyword(d, s, par, x->prop, buf, n2)) apply(d, s, par, x->prop, buf, n2);
        }
    s->face = (signed char)resolve_face(d, s); /* R7: font-family, font-weight, font-style together */
    if (!pseudo) n->st = s;
    if (!n->parent && !pseudo) db->root = *s; /* :root: the rem and the variables of SVG */
    return s;
}

/* ---------------------------------------------------------------- pages */

/* the declarations of the page named name that apply, default @page first: its own, or its margin box's */
/* the declarations of page (0-based; -1: any page) in the cascade's order: the default page, its :left or :right, its
 * :first, then the same of the named page */
APRESS_COLD static int page_decls(apress_cssdb *db, const char *name, int page, int box, const css_decls **out, int cap) {
    int i, n = 0, pass;
    for (pass = 0; pass < 6; pass++) {
        int want = pass % 3 == 0 ? 0 : page < 0 ? -1 : pass % 3 == 1 ? (page & 1 ? 2 : 3) : page == 0 ? 1 : -1;
        for (i = 0; i < db->npages && n < cap; i++) {
            const css_page *p = &db->pages[i];
            if (p->sel != want || (p->nl > 0) != (pass >= 3) ||
                (pass >= 3 && (!name || (int)strlen(name) != p->nl || memcmp(p->name, name, (size_t)p->nl))))
                continue;
            out[n++] = box < 0 ? &p->own : &p->box[box];
        }
    }
    return n;
}

APRESS_COLD int apress_css_page_margins(apress_doc *d, const char *name, float *m) { return apress_css_page_margins_at(d, name, -1, m); }

/* R6: the margins of page page (0-based; -1: any, and its size read too): its :first, :left or :right rules over the rest
 * (a mirrored gutter: @page :left { margin-left: 15mm } @page :right { margin-left: 20mm }) */
APRESS_COLD int apress_css_page_margins_at(apress_doc *d, const char *name, int page, float *m) {
    apress_cssdb *db = d->css;
    const css_decls *dl[8];
    int n, i, j, any = 0;
    if (!db) return -1;
    n = page_decls(db, name, page, -1, dl, 8);
    for (i = 0; i < n; i++)
        for (j = 0; j < dl[i]->n; j++) {
            const css_decl *x = &dl[i]->d[j];
            css_len q[4];
            int k, side = x->prop >= P_MT && x->prop <= P_ML ? x->prop - P_MT : -1;
            if (x->prop == P_MARGIN && four(x->v, x->vl, d->base, d->base, q))
                for (k = 0; k < 4; k++) m[k] = q[k].pt, any = 1;
            else if (side >= 0 && four(x->v, x->vl, d->base, d->base, q)) m[side] = q[0].pt, any = 1;
            else if (x->prop == -3 && x->nl == 4 && !memcmp(x->name, "size", 4) && page < 0) { /* size: A4 [portrait | landscape], or W H */
                const char *t = x->v, *e = x->v + x->vl;
                css_len a, b;
                if (!length(&t, e, d->base, d->base, &a) && !a.a) {
                    if (length(&t, e, d->base, d->base, &b)) b = a;
                    d->pw = a.pt, d->ph = b.pt;
                } else {
                    static const float SZ[4][2] = {{595.28f, 841.89f}, {419.53f, 595.28f}, {612, 792}, {612, 1008}};
                    int k2 = -1, w;
                    for (w = 0; t < e && k2 < 0; t = until(t, e, ' ') + 1) k2 = WORD(" a4 a5 letter legal ", t, (int)(until(t, e, ' ') - t));
                    if (k2 >= 0) d->pw = SZ[k2][0], d->ph = SZ[k2][1];
                    w = strstr(x->v, "landscape") && strstr(x->v, "landscape") < e;
                    if (w && d->pw < d->ph) {
                        float f = d->pw;
                        d->pw = d->ph, d->ph = f;
                    }
                }
                any = 1;
            }
        }
    return any ? 0 : -1;
}

APRESS_COLD int apress_css_page_box(apress_doc *d, const char *name, int box, int page, int pages, char *text, int cap, css_style *st) {
    apress_cssdb *db = d->css;
    const css_decls *dl[8];
    int n, i, j, has = 0;
    if (!db || cap < 2) return 0;
    init_styles(d);
    *st = db->root;
    st->decl = 0;
    memset(&st->display, 0, sizeof *st - offsetof(css_style, display));
    st->opacity = 1;
    text[0] = 0;
    n = page_decls(db, name, page - 1, box, dl, 8);
    for (i = 0; i < n; i++)
        for (j = 0; j < dl[i]->n; j++) {
            const css_decl *x = &dl[i]->d[j];
            char buf[512];
            int bl = expand(db->root.vars, x->v, x->vl, buf, (int)sizeof buf, 0);
            if (x->prop == P_CONTENT) { /* strings, counter(page), counter(pages); none: no box */
                has = WORD(" none normal ", buf, bl) < 0;
                content_text(buf, buf + bl, text, cap, page, pages);
            } else if (x->prop >= 0 && !keyword(d, st, &db->root, x->prop, buf, bl))
                apply(d, st, &db->root, x->prop, buf, bl);
        }
    st->face = (signed char)resolve_face(d, st); /* R7 */
    return has;
}

/* ---------------------------------------------------------------- SVG */

APRESS_COLD int apress_css_svg_prop(apress_doc *d, const char *s, const char *e, const char *name, const char **v, int *vl) {
    apress_cssdb *db = d->css;
    const char *cv, *nm = s;
    int cl, i, j, best = -1;
    uint32_t bs = 0;
    css_node n;
    char cls[256], tag[24];
    if (!db || !db->nrules) return 0;
    { /* the element: its tag (before s), its classes and id */
        const char *t = s;
        int k = 0;
        while (t > s - 24 && t[-1] != '<') t--;
        for (nm = t; nm < s && k < 23 && is_ident(*nm); nm++) tag[k++] = *nm;
        tag[k] = 0;
    }
    memset(&n, 0, sizeof n);
    n.tag = tag, n.index = n.count = 1;
    cls[0] = 0;
    for (cv = s, cl = 0; cv < e; cv++) /* class="a b" */
        if (e - cv > 7 && !memcmp(cv, "class=", 6) && (cv == s || ws(cv[-1])) && (cv[6] == '"' || cv[6] == '\'')) {
            const char *q = cv + 7, *qe = q;
            while (qe < e && *qe != cv[6]) qe++;
            cl = snprintf(cls, sizeof cls, " %.*s ", (int)(qe - q), q);
            break;
        }
    if (!cl) return 0;
    for (i = 0; i < cl; i++)
        if (ws(cls[i])) cls[i] = ' ';
    n.cls = cls;
    for (i = 0; i < db->nrules; i++) { /* the last rule of the highest specificity that gives the property */
        const css_rule *r = &db->rules[i];
        if (r->pe || r->spec < bs || !match_cmp(&r->c[r->n - 1], &n)) continue;
        for (j = 0; j < r->dl.n; j++) {
            const css_decl *x = &r->dl.d[j];
            if (x->nl == (int)strlen(name) && !memcmp(x->name, name, (size_t)x->nl)) best = i * 64 + j, bs = r->spec;
        }
    }
    if (best < 0) return 0;
    *v = db->rules[best / 64].dl.d[best % 64].v;
    *vl = db->rules[best / 64].dl.d[best % 64].vl;
    return 1;
}

APRESS_COLD void apress_css_expand(apress_doc *d, const char **v, int *vl) {
    char buf[1024];
    int n;
    if (!d->css || *vl < 5 || !strstr(*v, "var(") || strstr(*v, "var(") >= *v + *vl) return;
    n = expand((d->svg_cs ? d->svg_cs : &d->css->root)->vars, *v, *vl, buf, (int)sizeof buf, 0); /* the svg element's variables */
    *v = apress_strndup(&d->A, buf, (size_t)n);
    *vl = *v ? n : 0;
}

/* currentColor of a drawing: the colour its svg element inherits (or :root's) */
APRESS_COLD void apress_css_svg_root(apress_doc *d, uint32_t *color) {
    if (d->svg_cs) *color = d->svg_cs->color;
    else if (d->css && d->css->root.decl & CSSD_COLOR) *color = d->css->root.color;
}
