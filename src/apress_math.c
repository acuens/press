/*
 * apress_math.c - mathematics without libm, and TeX math set in boxes.
 *
 * The helpers: sqrt (a bit-level estimate and three Newton steps), sin and cos (reduction to
 * [-pi/2, pi/2] and an odd polynomial, error < 1e-7), atan2 (a minimax polynomial, error
 * < 1e-5), log and exp (exponent split and short series), floor and ceil, powers of ten and
 * number formatting with a fixed number of decimals. Deterministic: integer and float
 * operations only, the same on every compiler and system.
 *
 * TeX: a recursive-descent parser builds nodes (symbols with their TeX class, groups,
 * fractions, roots, scripts, big operators with limits, \left \right, matrices and cases,
 * accents, text, spaces), then a box model lays them out the way TeX does in spirit: four
 * styles (display, text, script, scriptscript), the math axis, fraction rules, script shifts,
 * limits above and below in display style, the inter-atom spacing table, delimiters stretched
 * to their contents. Big operators, radicals, stretched delimiters and accents are vector
 * paths, never glyphs that a font may lack; a few common operators are drawn as paths too when
 * no font on the system has them. Anything malformed (an unclosed brace, an unknown
 * environment, 100 nested fractions, a formula of 5000 atoms) is set as plain text with a
 * lint message: no recursion past 48 levels, no loop without progress.
 */
#include "apress_internal.h"

#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------------- helpers */

APRESS_COLD static uint32_t fbits(float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}

APRESS_COLD static float bitsf(uint32_t u) {
    float f;
    memcpy(&f, &u, 4);
    return f;
}

APRESS_COLD float apress_fabsf(float x) { return x < 0 ? -x : x; }

APRESS_COLD float apress_floorf(float x) {
    float t;
    if (!(x == x) || x >= 8388608.0f || x <= -8388608.0f) return x;
    t = (float)(int32_t)x;
    return t > x ? t - 1.0f : t;
}

APRESS_COLD float apress_ceilf(float x) { return -apress_floorf(-x); }

APRESS_COLD float apress_sqrtf(float x) {
    float y;
    int i;
    if (!(x > 0)) return 0;
    if (x >= 3.4e38f) return x;
    y = bitsf(0x1FBD1DF5u + (fbits(x) >> 1));
    for (i = 0; i < 3; i++) y = 0.5f * (y + x / y);
    return y;
}

APRESS_COLD float apress_sinf(float x) {
    float k, x2;
    if (!(x == x) || x > 1e6f || x < -1e6f) return 0;
    k = apress_floorf(x / (2 * AP_PI) + 0.5f);
    x -= k * 2 * AP_PI;
    if (x > AP_PI / 2) x = AP_PI - x;
    else if (x < -AP_PI / 2) x = -AP_PI - x;
    x2 = x * x;
    return x * (1 - x2 / 6 * (1 - x2 / 20 * (1 - x2 / 42 * (1 - x2 / 72 * (1 - x2 / 110)))));
}

APRESS_COLD float apress_cosf(float x) { return apress_sinf(x + AP_PI / 2); }

APRESS_COLD static float atan01(float z) {
    float z2 = z * z;
    return z * (0.99997726f + z2 * (-0.33262347f + z2 * (0.19354346f + z2 * (-0.11643287f + z2 * (0.05265332f + z2 * -0.01172120f)))));
}

APRESS_COLD float apress_atan2f(float y, float x) {
    float ax = apress_fabsf(x), ay = apress_fabsf(y), a;
    if (!(ax == ax) || !(ay == ay) || (ax == 0 && ay == 0)) return 0;
    a = ax >= ay ? atan01(ay / ax) : AP_PI / 2 - atan01(ax / ay);
    if (x < 0) a = AP_PI - a;
    return y < 0 ? -a : a;
}

APRESS_COLD float apress_logf(float x) {
    uint32_t u;
    int e;
    float m, t, t2;
    if (!(x > 0)) return -1e30f;
    if (x >= 3.4e38f) return 88.72f;
    u = fbits(x);
    if (((u >> 23) & 255) == 0) {
        x *= 8388608.0f;
        u = fbits(x);
        e = (int)((u >> 23) & 255) - 127 - 23;
    } else
        e = (int)((u >> 23) & 255) - 127;
    m = bitsf((u & 0x007FFFFFu) | 0x3F800000u);
    if (m > 1.41421356f) {
        m *= 0.5f;
        e++;
    }
    t = (m - 1) / (m + 1);
    t2 = t * t;
    return 2 * t * (1 + t2 * (1.0f / 3 + t2 * (1.0f / 5 + t2 * (1.0f / 7 + t2 / 9)))) + (float)e * 0.69314718f;
}

APRESS_COLD float apress_expf(float x) {
    float k, r, p;
    int ki;
    if (!(x == x)) return 0;
    if (x > 88.0f) return 3.4e38f;
    if (x < -87.0f) return 0;
    k = apress_floorf(x / 0.69314718f + 0.5f);
    ki = (int)k;
    r = x - k * 0.69314718f;
    p = 1 + r * (1 + r * (0.5f + r * (1.0f / 6 + r * (1.0f / 24 + r * (1.0f / 120 + r * (1.0f / 720 + r / 5040))))));
    return p * bitsf((uint32_t)(ki + 127) << 23);
}

APRESS_COLD double apress_pow10(int e) {
    double r = 1, b = 10;
    int n = e < 0 ? -e : e;
    if (n > 300) n = 300;
    while (n) {
        if (n & 1) r *= b;
        b *= b;
        n >>= 1;
    }
    return e < 0 ? 1.0 / r : r;
}

APRESS_COLD int apress_fmt_num(char *out, size_t cap, double v, int decimals) {
    char t[48];
    int n = 0, k, neg;
    double scale;
    long long q, ip, fp;
    if (cap == 0) return 0;
    if (decimals < 0) decimals = 0;
    if (decimals > 6) decimals = 6;
    if (!(v == v)) v = 0;
    if (v > 1e15) v = 1e15;
    if (v < -1e15) v = -1e15;
    scale = apress_pow10(decimals);
    neg = v < 0;
    q = (long long)((neg ? -v : v) * scale + 0.5);
    ip = q / (long long)scale;
    fp = q % (long long)scale;
    if (neg && q) t[n++] = '-';
    {
        char d[24];
        int nd = 0;
        do {
            d[nd++] = (char)('0' + ip % 10);
            ip /= 10;
        } while (ip);
        while (nd) t[n++] = d[--nd];
    }
    if (decimals && fp) {
        char d[8];
        for (k = decimals - 1; k >= 0; k--) {
            d[k] = (char)('0' + fp % 10);
            fp /= 10;
        }
        k = decimals;
        while (k > 0 && d[k - 1] == '0') k--;
        t[n++] = '.';
        memcpy(t + n, d, (size_t)k);
        n += k;
    }
    if ((size_t)n >= cap) n = (int)cap - 1;
    memcpy(out, t, (size_t)n);
    out[n] = 0;
    return n;
}

/* ---------------------------------------------------------------- nodes */

enum { M_ORD, M_OP, M_BIN, M_REL, M_OPEN, M_CLOSE, M_PUNCT, M_INNER };
enum {
    N_SYM, N_LIST, N_FRAC, N_SQRT, N_SCRIPT, N_BIGOP, N_FUNC, N_DELIM, N_MATRIX, N_TEXT, N_ACCENT, N_SPACE, N_STYLE
};
enum { MF_ITALIC = 1, MF_BOLD = 2, MF_UPRIGHT = 4 };
enum { BO_SUM, BO_PROD, BO_COPROD, BO_INT, BO_IINT, BO_IIINT, BO_OINT, BO_CUP, BO_CAP, BO_OPLUS, BO_OTIMES, BO_VEE, BO_WEDGE };
enum { AC_HAT, AC_BAR, AC_VEC, AC_TILDE, AC_DOT, AC_DDOT, AC_OVERLINE, AC_UNDERLINE, AC_WIDEHAT, AC_WIDETILDE };
enum { EV_MATRIX, EV_PMATRIX, EV_BMATRIX, EV_VMATRIX, EV_BBMATRIX, EV_VVMATRIX, EV_CASES, EV_ALIGNED };

typedef struct mnode mnode;
struct mnode {
    uint8_t type, cls, flags, limits; /* limits: 0 auto, 1 \limits, 2 \nolimits */
    uint32_t cp;
    const char *text;
    int tlen;
    mnode *a, *b, *c, *next;
    int rows, cols, kind;     /* matrix size; frac, accent, env or big operator kind; space in mu */
    mnode **cells;
    uint32_t l, r;            /* delimiters, 0: none, '.': none */
};

typedef struct mparse {
    apress_doc *d;
    const char *s;
    int len, pos, depth, nodes, err, line;
    const char *why;
    int style_flags;          /* \mathbf, \mathrm ... of the group being read */
} mparse;

typedef struct msym {
    uint16_t cp; /* the name: the same index in SYM_LIST */
    uint8_t cls, flags;
} msym;

static const char SYM_LIST[] =
    " alpha beta gamma delta epsilon varepsilon zeta eta theta vartheta iota kappa lambda mu nu xi "
    "omicron pi varpi rho varrho sigma varsigma tau upsilon phi varphi chi psi omega Gamma Delta Theta "
    "Lambda Xi Pi Sigma Upsilon Phi Psi Omega le leq ge geq ne neq approx equiv sim simeq cong propto ll "
    "gg in notin ni subset subseteq supset supseteq to rightarrow leftarrow gets Rightarrow Leftarrow "
    "Leftrightarrow leftrightarrow mapsto implies iff longrightarrow uparrow downarrow perp parallel mid "
    "nmid models vdash asymp prec succ coloneqq doteq pm mp times div cdot ast star circ bullet oplus "
    "ominus otimes odot cup cap wedge land vee lor setminus infty partial nabla forall exists nexists "
    "emptyset varnothing neg lnot angle triangle hbar ell Re Im aleph top bot prime degree ldots dots "
    "cdots vdots ddots therefore because dagger ddagger S surd colon percent % $ # & _ langle rangle "
    "lfloor rfloor lceil rceil { } lbrace rbrace vert | Vert lvert rvert lVert rVert ";
static const msym SYMS[] = {
    {0x3B1, M_ORD, 0}, {0x3B2, M_ORD, 0}, {0x3B3, M_ORD, 0}, {0x3B4, M_ORD, 0}, {0x3B5, M_ORD, 0}, {0x3B5, M_ORD, 0},
    {0x3B6, M_ORD, 0}, {0x3B7, M_ORD, 0}, {0x3B8, M_ORD, 0}, {0x3D1, M_ORD, 0}, {0x3B9, M_ORD, 0}, {0x3BA, M_ORD, 0},
    {0x3BB, M_ORD, 0}, {0x3BC, M_ORD, 0}, {0x3BD, M_ORD, 0}, {0x3BE, M_ORD, 0}, {0x3BF, M_ORD, 0}, {0x3C0, M_ORD, 0},
    {0x3D6, M_ORD, 0}, {0x3C1, M_ORD, 0}, {0x3F1, M_ORD, 0}, {0x3C3, M_ORD, 0}, {0x3C2, M_ORD, 0}, {0x3C4, M_ORD, 0},
    {0x3C5, M_ORD, 0}, {0x3C6, M_ORD, 0}, {0x3C6, M_ORD, 0}, {0x3C7, M_ORD, 0}, {0x3C8, M_ORD, 0}, {0x3C9, M_ORD, 0},
    {0x393, M_ORD, MF_UPRIGHT}, {0x394, M_ORD, MF_UPRIGHT}, {0x398, M_ORD, MF_UPRIGHT}, {0x39B, M_ORD, MF_UPRIGHT},
    {0x39E, M_ORD, MF_UPRIGHT}, {0x3A0, M_ORD, MF_UPRIGHT}, {0x3A3, M_ORD, MF_UPRIGHT}, {0x3A5, M_ORD, MF_UPRIGHT},
    {0x3A6, M_ORD, MF_UPRIGHT}, {0x3A8, M_ORD, MF_UPRIGHT}, {0x3A9, M_ORD, MF_UPRIGHT}, {0x2264, M_REL, MF_UPRIGHT},
    {0x2264, M_REL, MF_UPRIGHT}, {0x2265, M_REL, MF_UPRIGHT}, {0x2265, M_REL, MF_UPRIGHT}, {0x2260, M_REL, MF_UPRIGHT},
    {0x2260, M_REL, MF_UPRIGHT}, {0x2248, M_REL, MF_UPRIGHT}, {0x2261, M_REL, MF_UPRIGHT}, {0x223C, M_REL, MF_UPRIGHT},
    {0x2243, M_REL, MF_UPRIGHT}, {0x2245, M_REL, MF_UPRIGHT}, {0x221D, M_REL, MF_UPRIGHT}, {0x226A, M_REL, MF_UPRIGHT},
    {0x226B, M_REL, MF_UPRIGHT}, {0x2208, M_REL, MF_UPRIGHT}, {0x2209, M_REL, MF_UPRIGHT}, {0x220B, M_REL, MF_UPRIGHT},
    {0x2282, M_REL, MF_UPRIGHT}, {0x2286, M_REL, MF_UPRIGHT}, {0x2283, M_REL, MF_UPRIGHT}, {0x2287, M_REL, MF_UPRIGHT},
    {0x2192, M_REL, MF_UPRIGHT}, {0x2192, M_REL, MF_UPRIGHT}, {0x2190, M_REL, MF_UPRIGHT}, {0x2190, M_REL, MF_UPRIGHT},
    {0x21D2, M_REL, MF_UPRIGHT}, {0x21D0, M_REL, MF_UPRIGHT}, {0x21D4, M_REL, MF_UPRIGHT}, {0x2194, M_REL, MF_UPRIGHT},
    {0x21A6, M_REL, MF_UPRIGHT}, {0x21D2, M_REL, MF_UPRIGHT}, {0x21D4, M_REL, MF_UPRIGHT}, {0x2192, M_REL, MF_UPRIGHT},
    {0x2191, M_REL, MF_UPRIGHT}, {0x2193, M_REL, MF_UPRIGHT}, {0x22A5, M_REL, MF_UPRIGHT}, {0x2225, M_REL, MF_UPRIGHT},
    {0x2223, M_REL, MF_UPRIGHT}, {0x2224, M_REL, MF_UPRIGHT}, {0x22A8, M_REL, MF_UPRIGHT}, {0x22A2, M_REL, MF_UPRIGHT},
    {0x224D, M_REL, MF_UPRIGHT}, {0x227A, M_REL, MF_UPRIGHT}, {0x227B, M_REL, MF_UPRIGHT}, {0x2254, M_REL, MF_UPRIGHT},
    {0x2250, M_REL, MF_UPRIGHT}, {0xB1, M_BIN, MF_UPRIGHT}, {0x2213, M_BIN, MF_UPRIGHT}, {0xD7, M_BIN, MF_UPRIGHT},
    {0xF7, M_BIN, MF_UPRIGHT}, {0x22C5, M_BIN, MF_UPRIGHT}, {0x2217, M_BIN, MF_UPRIGHT}, {0x22C6, M_BIN, MF_UPRIGHT},
    {0x2218, M_BIN, MF_UPRIGHT}, {0x2219, M_BIN, MF_UPRIGHT}, {0x2295, M_BIN, MF_UPRIGHT}, {0x2296, M_BIN, MF_UPRIGHT},
    {0x2297, M_BIN, MF_UPRIGHT}, {0x2299, M_BIN, MF_UPRIGHT}, {0x222A, M_BIN, MF_UPRIGHT}, {0x2229, M_BIN, MF_UPRIGHT},
    {0x2227, M_BIN, MF_UPRIGHT}, {0x2227, M_BIN, MF_UPRIGHT}, {0x2228, M_BIN, MF_UPRIGHT}, {0x2228, M_BIN, MF_UPRIGHT},
    {0x2216, M_BIN, MF_UPRIGHT}, {0x221E, M_ORD, MF_UPRIGHT}, {0x2202, M_ORD, 0}, {0x2207, M_ORD, MF_UPRIGHT},
    {0x2200, M_ORD, MF_UPRIGHT}, {0x2203, M_ORD, MF_UPRIGHT}, {0x2204, M_ORD, MF_UPRIGHT}, {0x2205, M_ORD, MF_UPRIGHT},
    {0x2205, M_ORD, MF_UPRIGHT}, {0xAC, M_ORD, MF_UPRIGHT}, {0xAC, M_ORD, MF_UPRIGHT}, {0x2220, M_ORD, MF_UPRIGHT},
    {0x25B3, M_ORD, MF_UPRIGHT}, {0x210F, M_ORD, 0}, {0x2113, M_ORD, 0}, {0x211C, M_ORD, MF_UPRIGHT},
    {0x2111, M_ORD, MF_UPRIGHT}, {0x2135, M_ORD, MF_UPRIGHT}, {0x22A4, M_ORD, MF_UPRIGHT}, {0x22A5, M_ORD, MF_UPRIGHT},
    {0x2032, M_ORD, MF_UPRIGHT}, {0xB0, M_ORD, MF_UPRIGHT}, {0x2026, M_INNER, MF_UPRIGHT}, {0x2026, M_INNER, MF_UPRIGHT},
    {0x22EF, M_INNER, MF_UPRIGHT}, {0x22EE, M_ORD, MF_UPRIGHT}, {0x22F1, M_INNER, MF_UPRIGHT}, {0x2234, M_REL, MF_UPRIGHT},
    {0x2235, M_REL, MF_UPRIGHT}, {0x2020, M_ORD, MF_UPRIGHT}, {0x2021, M_ORD, MF_UPRIGHT}, {0xA7, M_ORD, MF_UPRIGHT},
    {0x221A, M_ORD, MF_UPRIGHT}, {0x3A, M_PUNCT, MF_UPRIGHT}, {0x25, M_ORD, MF_UPRIGHT}, {0x25, M_ORD, MF_UPRIGHT},
    {0x24, M_ORD, MF_UPRIGHT}, {0x23, M_ORD, MF_UPRIGHT}, {0x26, M_ORD, MF_UPRIGHT}, {0x5F, M_ORD, MF_UPRIGHT},
    {0x27E8, M_OPEN, MF_UPRIGHT}, {0x27E9, M_CLOSE, MF_UPRIGHT}, {0x230A, M_OPEN, MF_UPRIGHT}, {0x230B, M_CLOSE, MF_UPRIGHT},
    {0x2308, M_OPEN, MF_UPRIGHT}, {0x2309, M_CLOSE, MF_UPRIGHT}, {0x7B, M_OPEN, MF_UPRIGHT}, {0x7D, M_CLOSE, MF_UPRIGHT},
    {0x7B, M_OPEN, MF_UPRIGHT}, {0x7D, M_CLOSE, MF_UPRIGHT}, {0x7C, M_ORD, MF_UPRIGHT}, {0x2016, M_ORD, MF_UPRIGHT},
    {0x2016, M_ORD, MF_UPRIGHT}, {0x7C, M_OPEN, MF_UPRIGHT}, {0x7C, M_CLOSE, MF_UPRIGHT}, {0x2016, M_OPEN, MF_UPRIGHT},
    {0x2016, M_CLOSE, MF_UPRIGHT}};
static const char BIGOPS[] = " sum prod coprod int iint iiint oint bigcup bigcap bigoplus bigotimes bigvee bigwedge ";
static const uint16_t BIGOP_CP[] = {0x2211, 0x220F, 0x2210, 0x222B, 0x222C, 0x222D, 0x222E, 0x22C3, 0x22C2, 0x2A01, 0x2A02, 0x22C1, 0x22C0};
static const char FUNCS[] = " sin cos tan cot sec csc arcsin arccos arctan sinh cosh tanh coth log ln lg exp det dim ker deg gcd arg hom Pr "
                            "lim liminf limsup max min sup inf argmax argmin ";
#define FUNC_LIMITS 25 /* from "lim" on: limits under in display style */
/* the commands parse_command reads itself, in groups that it tells apart by index */
static const char CMDS[] = " frac dfrac tfrac cfrac binom sqrt left right big Big bigg Bigg bigl bigr Bigl Bigr biggl biggr Biggl Biggr "
                           "begin end text textrm mbox operatorname textbf textit mathbf boldsymbol mathrm mathit mathsf mathtt bm "
                           "mathbb mathcal mathscr mathfrak hat bar vec tilde dot ddot overline underline widehat widetilde "
                           "displaystyle textstyle scriptstyle limits nolimits nonumber notag label tag ";

APRESS_COLD static int name_is(const char *s, int n, const char *w) { return (int)strlen(w) == n && !memcmp(s, w, (size_t)n); }

APRESS_COLD static mnode *mk(mparse *p, int type) {
    mnode *n;
    if (++p->nodes > 6000) {
        p->err = 1;
        p->why = "the formula is too long";
        return NULL;
    }
    n = (mnode *)apress_alloc(&p->d->A, sizeof *n);
    if (!n) {
        p->err = 1;
        p->why = "out of memory";
        return NULL;
    }
    n->type = (uint8_t)type;
    return n;
}

APRESS_COLD static void skip_sp(mparse *p) {
    while (p->pos < p->len && (p->s[p->pos] == ' ' || p->s[p->pos] == '\t' || p->s[p->pos] == '\n' || p->s[p->pos] == '\r')) p->pos++;
}

/* the command name after a backslash at p->pos: letters, or one other character */
APRESS_COLD static int cmd_name(mparse *p, const char **name) {
    int st = p->pos + 1, e = st;
    if (st >= p->len) return 0;
    if ((p->s[st] >= 'a' && p->s[st] <= 'z') || (p->s[st] >= 'A' && p->s[st] <= 'Z')) {
        while (e < p->len && ((p->s[e] >= 'a' && p->s[e] <= 'z') || (p->s[e] >= 'A' && p->s[e] <= 'Z'))) e++;
    } else
        e = st + 1;
    *name = p->s + st;
    return e - st;
}

static mnode *parse_list(mparse *p, int stop);
static mnode *parse_base(mparse *p);
static mnode *parse_atom(mparse *p);

enum { STOP_BRACE = 1, STOP_RIGHT = 2, STOP_CELL = 4, STOP_BRACKET = 8 };

/* a required argument: {...} or a single token */
APRESS_COLD static mnode *parse_arg(mparse *p) {
    mnode *n;
    skip_sp(p);
    if (p->pos >= p->len) {
        p->err = 1;
        p->why = "an argument is missing";
        return NULL;
    }
    if (p->s[p->pos] == '{') {
        p->pos++;
        n = parse_list(p, STOP_BRACE);
        if (p->err) return NULL;
        if (p->pos >= p->len || p->s[p->pos] != '}') {
            p->err = 1;
            p->why = "a { is not closed";
            return NULL;
        }
        p->pos++;
        return n;
    }
    if (p->s[p->pos] == '}' || p->s[p->pos] == '^' || p->s[p->pos] == '_' || p->s[p->pos] == '&') {
        p->err = 1;
        p->why = "an argument is missing";
        return NULL;
    }
    /* one token, without scripts of its own: _0^\infty is a subscript 0 and a superscript */
    if (++p->depth > 48) {
        p->err = 1;
        p->why = "nested too deeply";
        return NULL;
    }
    n = parse_base(p);
    p->depth--;
    return n;
}

/* the raw text of {...} (for \text, \operatorname, \begin) */
APRESS_COLD static int raw_arg(mparse *p, const char **s, int *len) {
    int depth = 1, st;
    skip_sp(p);
    if (p->pos >= p->len || p->s[p->pos] != '{') {
        p->err = 1;
        p->why = "{ expected";
        return -1;
    }
    st = ++p->pos;
    while (p->pos < p->len && depth) {
        if (p->s[p->pos] == '\\') p->pos++;
        else if (p->s[p->pos] == '{') depth++;
        else if (p->s[p->pos] == '}') depth--;
        p->pos++;
    }
    if (depth) {
        p->err = 1;
        p->why = "a { is not closed";
        return -1;
    }
    *s = p->s + st;
    *len = p->pos - 1 - st;
    return 0;
}

/* a delimiter after \left, \right, \big...: its code point, '.' for none */
APRESS_COLD static uint32_t parse_delim(mparse *p) {
    const char *nm;
    int k, i;
    skip_sp(p);
    if (p->pos >= p->len) {
        p->err = 1;
        p->why = "a delimiter is missing";
        return 0;
    }
    if (p->s[p->pos] != '\\') {
        char c = p->s[p->pos++];
        if (c == '(' || c == ')' || c == '[' || c == ']' || c == '|' || c == '.' || c == '/' || c == '<' || c == '>')
            return c == '<' ? 0x27E8 : c == '>' ? 0x27E9 : (uint32_t)c;
        p->err = 1;
        p->why = "not a delimiter";
        return 0;
    }
    k = cmd_name(p, &nm);
    p->pos += 1 + k;
    i = apress_word_index(SYM_LIST, nm, k, 0);
    if (i >= 0 && (SYMS[i].cls == M_OPEN || SYMS[i].cls == M_CLOSE || SYMS[i].cp == '|' || SYMS[i].cp == 0x2016)) return SYMS[i].cp;
    p->err = 1;
    p->why = "not a delimiter";
    return 0;
}

APRESS_COLD static mnode *sym(mparse *p, uint32_t cp, int cls, int flags) {
    mnode *n = mk(p, N_SYM);
    if (!n) return NULL;
    n->cp = cp;
    n->cls = (uint8_t)cls;
    n->flags = (uint8_t)(flags | p->style_flags);
    if (p->style_flags & MF_UPRIGHT) n->flags &= (uint8_t)~MF_ITALIC;
    return n;
}

/* double-struck and script capitals for \mathbb and \mathcal: the letters Unicode has in its Letterlike
 * Symbols block are holes of the Mathematical Alphanumeric block (C H N P Q R Z; B E F H I L M R) */
APRESS_COLD static uint32_t letter_map(uint32_t c, int bb) {
    static const uint16_t special[2][26] = {{0, 0x212C, 0, 0, 0x2130, 0x2131, 0, 0x210B, 0x2110, 0, 0, 0x2112, 0x2133, 0, 0, 0, 0, 0x211B},
                                            {0, 0, 0x2102, 0, 0, 0, 0, 0x210D, 0, 0, 0, 0, 0, 0x2115, 0, 0x2119, 0x211A, 0x211D, 0, 0, 0,
                                             0, 0, 0, 0, 0x2124}};
    if (c >= 'A' && c <= 'Z') {
        uint32_t sp = special[bb != 0][c - 'A'];
        return sp ? sp : (bb ? 0x1D538 : 0x1D49C) + (c - 'A');
    }
    return c;
}

APRESS_COLD static mnode *parse_env(mparse *p) {
    const char *nm, *en;
    int nl, el, kind, rows = 0, cols = 0, cap = 0, r, c;
    mnode *n, **cells = NULL;
    if (raw_arg(p, &nm, &nl)) return NULL;
    kind = apress_word_index(" matrix smallmatrix pmatrix bmatrix vmatrix Bmatrix Vmatrix cases array aligned align align* gathered split ", nm,
                             nl, 0);
    if (kind < 0) {
        p->err = 1;
        p->why = "an unknown environment";
        return NULL;
    }
    {
        static const unsigned char EV[] = {EV_MATRIX, EV_MATRIX, EV_PMATRIX, EV_BMATRIX, EV_VMATRIX, EV_BBMATRIX, EV_VVMATRIX, EV_CASES};
        int array = kind == 8;
        kind = kind < 8 ? EV[kind] : EV_ALIGNED;
        if (array) { /* {array}{ccl}: the column spec is skipped */
            const char *spec;
            int sl;
            if (raw_arg(p, &spec, &sl)) return NULL;
        }
    }
    /* cells: rows split by \\, columns by & */
    r = c = 0;
    for (;;) {
        mnode *cell = parse_list(p, STOP_CELL | STOP_BRACE);
        if (p->err) return NULL;
        if (r * 64 + c >= cap) {
            int nc = cap ? cap * 2 : 128;
            mnode **ncells = (mnode **)apress_alloc(&p->d->A, sizeof(mnode *) * (size_t)nc);
            if (!ncells) {
                p->err = 1;
                p->why = "out of memory";
                return NULL;
            }
            if (cap) memcpy(ncells, cells, sizeof(mnode *) * (size_t)cap);
            cells = ncells;
            cap = nc;
        }
        if (c < 64) cells[r * 64 + c] = cell;
        if (c + 1 > cols) cols = c + 1;
        if (p->pos >= p->len) {
            p->err = 1;
            p->why = "\\begin without \\end";
            return NULL;
        }
        if (p->s[p->pos] == '&') {
            p->pos++;
            c++;
            if (c >= 64) {
                p->err = 1;
                p->why = "too many columns";
                return NULL;
            }
            continue;
        }
        if (p->s[p->pos] == '\\' && p->pos + 1 < p->len && p->s[p->pos + 1] == '\\') {
            p->pos += 2;
            r++;
            c = 0;
            if (r >= 200) {
                p->err = 1;
                p->why = "too many rows";
                return NULL;
            }
            continue;
        }
        if (p->s[p->pos] == '\\') { /* \end */
            const char *cn;
            int k = cmd_name(p, &cn);
            if (name_is(cn, k, "end")) {
                p->pos += 1 + k;
                if (raw_arg(p, &en, &el)) return NULL;
                if (el != nl || memcmp(en, nm, (size_t)nl)) {
                    p->err = 1;
                    p->why = "\\end does not match \\begin";
                    return NULL;
                }
                rows = r + 1;
                break;
            }
        }
        p->err = 1;
        p->why = "\\begin without \\end";
        return NULL;
    }
    /* a trailing \\ leaves an empty last row */
    if (rows > 1) {
        int empty = 1;
        for (c = 0; c < cols; c++)
            if ((rows - 1) * 64 + c < cap && cells[(rows - 1) * 64 + c] && cells[(rows - 1) * 64 + c]->a) empty = 0;
        if (empty) rows--;
    }
    n = mk(p, N_MATRIX);
    if (!n) return NULL;
    n->kind = kind;
    n->rows = rows;
    n->cols = cols;
    n->cells = (mnode **)apress_alloc(&p->d->A, sizeof(mnode *) * (size_t)(rows * cols));
    if (!n->cells) {
        p->err = 1;
        return NULL;
    }
    for (r = 0; r < rows; r++)
        for (c = 0; c < cols; c++) n->cells[r * cols + c] = r * 64 + c < cap ? cells[r * 64 + c] : NULL;
    return n;
}

APRESS_COLD static mnode *parse_command(mparse *p) {
    const char *nm;
    int k = cmd_name(p, &nm), i;
    mnode *n;
    if (!k) {
        p->err = 1;
        p->why = "a lone backslash";
        return NULL;
    }
    p->pos += 1 + k;
    if (k == 1 && nm[0] == ' ') { /* "\ ": a space of 6 mu */
        n = mk(p, N_SPACE);
        if (n) n->kind = 6;
        return n;
    }
    i = apress_word_index(CMDS, nm, k, 0);
    if (i >= 0 && i < 5) { /* frac dfrac tfrac cfrac binom */
        n = mk(p, N_FRAC);
        if (!n) return NULL;
        n->kind = i == 3 ? 1 : i == 4 ? 3 : i; /* frac 0, dfrac and cfrac 1, tfrac 2, binom 3 */
        n->a = parse_arg(p);
        if (p->err) return NULL;
        n->b = parse_arg(p);
        return p->err ? NULL : n;
    }
    if (i == 5) { /* sqrt */
        n = mk(p, N_SQRT);
        if (!n) return NULL;
        skip_sp(p);
        if (p->pos < p->len && p->s[p->pos] == '[') {
            p->pos++;
            n->b = parse_list(p, STOP_BRACKET);
            if (p->err) return NULL;
            if (p->pos >= p->len || p->s[p->pos] != ']') {
                p->err = 1;
                p->why = "a [ is not closed";
                return NULL;
            }
            p->pos++;
        }
        n->a = parse_arg(p);
        return p->err ? NULL : n;
    }
    if (i == 6) { /* left */
        n = mk(p, N_DELIM);
        if (!n) return NULL;
        n->l = parse_delim(p);
        if (p->err) return NULL;
        n->a = parse_list(p, STOP_RIGHT);
        if (p->err) return NULL;
        if (p->pos >= p->len) {
            p->err = 1;
            p->why = "\\left without \\right";
            return NULL;
        }
        p->pos += 6; /* \right */
        n->r = parse_delim(p);
        return p->err ? NULL : n;
    }
    if (i == 7 || i == 21) { /* right, end */
        p->err = 1;
        p->why = i == 7 ? "\\right without \\left" : "\\end without \\begin";
        return NULL;
    }
    if (i >= 8 && i < 20) { /* big Big bigg Bigg, with l or r */
        uint32_t cp = parse_delim(p);
        if (p->err) return NULL;
        n = mk(p, N_DELIM);
        if (!n) return NULL;
        n->l = cp;
        n->r = '.';
        i -= 8; /* big Big bigg Bigg, then bigl bigr Bigl Bigr biggl biggr Biggl Biggr */
        n->kind = i < 4 ? i + 1 : (i - 4) / 2 + 1; /* fixed sizes */
        n->cls = (uint8_t)(i < 4 ? M_ORD : i & 1 ? M_CLOSE : M_OPEN);
        return n;
    }
    if (i == 20) return parse_env(p);
    if (i >= 22 && i < 28) { /* text textrm mbox operatorname textbf textit */
        n = mk(p, i == 25 ? N_FUNC : N_TEXT);
        if (!n) return NULL;
        if (raw_arg(p, &n->text, &n->tlen)) return NULL;
        if (memchr(n->text, '\\', (size_t)n->tlen)) { /* \text{P\&L}: \& \% \_ \$ \# \{ \} are their characters */
            char *u = (char *)apress_alloc(&p->d->A, (size_t)n->tlen);
            int q, o = 0;
            for (q = 0; u && q < n->tlen; q++) {
                if (n->text[q] == '\\' && q + 1 < n->tlen && strchr("&%_$#{}", n->text[q + 1])) q++;
                u[o++] = n->text[q];
            }
            if (u) n->text = u, n->tlen = o;
        }
        n->cls = (uint8_t)(n->type == N_FUNC ? M_OP : M_ORD);
        n->flags = (uint8_t)(i == 26 ? MF_BOLD : i == 27 ? MF_ITALIC : 0); /* textbf, textit */
        return n;
    }
    if (i >= 28 && i < 35) { /* mathbf boldsymbol mathrm mathit mathsf mathtt bm */
        /* the flags each one sets (low nibble) and clears (high nibble); \boldsymbol keeps italic */
        static const uint8_t STYLE[7] = {MF_BOLD, MF_BOLD | MF_UPRIGHT << 4, MF_UPRIGHT | MF_ITALIC << 4, MF_ITALIC | MF_UPRIGHT << 4,
                                         MF_UPRIGHT | MF_ITALIC << 4, MF_UPRIGHT | MF_ITALIC << 4, MF_BOLD};
        int saved = p->style_flags;
        p->style_flags = (saved | (STYLE[i - 28] & 15)) & ~(STYLE[i - 28] >> 4);
        n = parse_arg(p);
        p->style_flags = saved;
        return n;
    }
    if (i >= 35 && i < 39) { /* mathbb mathcal mathscr mathfrak */
        const char *t;
        int tl, j;
        mnode *list, *tail = NULL;
        if (raw_arg(p, &t, &tl)) return NULL;
        list = mk(p, N_LIST);
        if (!list) return NULL;
        for (j = 0; j < tl; j++) {
            mnode *s;
            if (t[j] == ' ') continue;
            s = sym(p, letter_map((uint8_t)t[j], i == 35), M_ORD, MF_UPRIGHT); /* 35: mathbb */
            if (!s) return NULL;
            if (tail) tail->next = s;
            else list->a = s;
            tail = s;
        }
        return list;
    }
    if (i >= 39 && i < 49) { /* hat bar vec tilde dot ddot overline underline widehat widetilde */
        n = mk(p, N_ACCENT);
        if (!n) return NULL;
        n->kind = i - 39;
        n->a = parse_arg(p);
        return p->err ? NULL : n;
    }
    if (i >= 49 && i < 52) { /* displaystyle textstyle scriptstyle */
        n = mk(p, N_STYLE);
        if (n) n->kind = i - 49;
        return n;
    }
    if (i >= 52) { /* limits nolimits nonumber notag, label tag and their argument: nothing */
        if (i >= 56) {
            const char *t;
            int tl;
            if (raw_arg(p, &t, &tl)) return NULL;
        }
        n = mk(p, N_SPACE);
        if (n) n->kind = 0;
        return n;
    }
    i = apress_word_index(BIGOPS, nm, k, 0);
    if (i >= 0) {
        n = mk(p, N_BIGOP);
        if (!n) return NULL;
        n->kind = i;
        n->cp = BIGOP_CP[i];
        n->cls = M_OP;
        return n;
    }
    i = apress_word_index(FUNCS, nm, k, 0);
    if (i >= 0) {
        n = mk(p, N_FUNC);
        if (!n) return NULL;
        n->text = nm;
        n->tlen = k;
        n->cls = M_OP;
        n->kind = i >= FUNC_LIMITS; /* takes limits in display style */
        return n;
    }
    i = apress_word_index(" , : > ; ! quad qquad thinspace enspace ", nm, k, 0);
    if (i >= 0) { /* spaces, in mu */
        static const signed char mu[] = {3, 4, 4, 5, -3, 18, 36, 3, 9};
        n = mk(p, N_SPACE);
        if (n) n->kind = mu[i];
        return n;
    }
    i = apress_word_index(SYM_LIST, nm, k, 0);
    if (i >= 0) return sym(p, SYMS[i].cp, SYMS[i].cls, SYMS[i].flags | (SYMS[i].flags ? 0 : MF_ITALIC));
    /* unknown: its name in upright letters, and a message (\& \% \_ \$ \#: the character, quietly) */
    if (k > 1 || !strchr("&%_$#", nm[0])) apress_warn(p->d, p->line, "math: unknown command \\%.*s, set as its name", k > 30 ? 30 : k, nm);
    n = mk(p, N_TEXT);
    if (!n) return NULL;
    n->text = nm;
    n->tlen = k;
    n->cls = M_ORD;
    return n;
}

APRESS_COLD static mnode *parse_base(mparse *p) {
    uint32_t cp;
    size_t i;
    char c;
    skip_sp(p);
    if (p->pos >= p->len) return NULL;
    c = p->s[p->pos];
    if (c == '{') {
        mnode *g;
        p->pos++;
        g = parse_list(p, STOP_BRACE);
        if (p->err) return NULL;
        if (p->pos >= p->len || p->s[p->pos] != '}') {
            p->err = 1;
            p->why = "a { is not closed";
            return NULL;
        }
        p->pos++;
        return g;
    }
    if (c == '\\') return parse_command(p);
    if (c == '}') {
        p->err = 1;
        p->why = "a } without {";
        return NULL;
    }
    i = (size_t)p->pos;
    apress_utf8_next(p->s, (size_t)p->len, &i, &cp);
    p->pos = (int)i;
    if ((cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z')) return sym(p, cp, M_ORD, MF_ITALIC);
    if (cp >= '0' && cp <= '9') return sym(p, cp, M_ORD, MF_UPRIGHT);
    switch (cp) {
    case '+': return sym(p, '+', M_BIN, MF_UPRIGHT);
    case '-': return sym(p, 0x2212, M_BIN, MF_UPRIGHT);
    case '*': return sym(p, 0x2217, M_BIN, MF_UPRIGHT);
    case '=': case '<': case '>': return sym(p, cp, M_REL, MF_UPRIGHT);
    case ':': return sym(p, ':', M_REL, MF_UPRIGHT);
    case ',': case ';': return sym(p, cp, M_PUNCT, MF_UPRIGHT);
    case '(': case '[': return sym(p, cp, M_OPEN, MF_UPRIGHT);
    case ')': case ']': return sym(p, cp, M_CLOSE, MF_UPRIGHT);
    case '!': return sym(p, '!', M_CLOSE, MF_UPRIGHT);
    case '\'': return sym(p, 0x2032, M_ORD, MF_UPRIGHT);
    case '~': {
        mnode *n = mk(p, N_SPACE);
        if (n) n->kind = 6;
        return n;
    }
    default: break;
    }
    return sym(p, cp, M_ORD, MF_UPRIGHT);
}

APRESS_COLD static mnode *parse_atom(mparse *p) {
    mnode *base, *s;
    if (++p->depth > 48) {
        p->err = 1;
        p->why = "nested too deeply";
        return NULL;
    }
    base = parse_base(p);
    if (p->err || !base) {
        p->depth--;
        return base;
    }
    skip_sp(p);
    if (base->type == N_BIGOP || base->type == N_FUNC) {
        /* \limits and \nolimits */
        for (;;) {
            const char *nm;
            int k;
            skip_sp(p);
            if (p->pos >= p->len || p->s[p->pos] != '\\') break;
            k = cmd_name(p, &nm);
            if (name_is(nm, k, "limits")) base->limits = 1;
            else if (name_is(nm, k, "nolimits")) base->limits = 2;
            else break;
            p->pos += 1 + k;
        }
    }
    s = NULL;
    while (p->pos < p->len && (p->s[p->pos] == '^' || p->s[p->pos] == '_' || p->s[p->pos] == '\'')) {
        char c = p->s[p->pos++];
        mnode *arg;
        if (!s) {
            s = mk(p, N_SCRIPT);
            if (!s) break;
            s->a = base;
        }
        if (c == '\'') { /* primes: superscript U+2032 */
            mnode *pr = sym(p, 0x2032, M_ORD, MF_UPRIGHT), *lst;
            if (!pr) break;
            if (!s->b) {
                lst = mk(p, N_LIST);
                if (!lst) break;
                lst->a = pr;
                s->b = lst;
            } else if (s->b->type == N_LIST) {
                mnode *t = s->b->a;
                if (!t) s->b->a = pr;
                else {
                    while (t->next) t = t->next;
                    t->next = pr;
                }
            }
            skip_sp(p);
            continue;
        }
        arg = parse_arg(p);
        if (p->err) break;
        if (c == '^') {
            if (s->b && !(s->b->type == N_LIST && s->b->a && s->b->a->cp == 0x2032)) {
                p->err = 1;
                p->why = "a double superscript";
                break;
            }
            if (s->b) { /* x'^2: the primes then the superscript */
                mnode *t = s->b->a;
                while (t->next) t = t->next;
                t->next = arg;
            } else
                s->b = arg;
        } else {
            if (s->c) {
                p->err = 1;
                p->why = "a double subscript";
                break;
            }
            s->c = arg;
        }
        skip_sp(p);
    }
    p->depth--;
    return p->err ? NULL : s ? s : base;
}

APRESS_COLD static mnode *parse_list(mparse *p, int stop) {
    mnode *list = mk(p, N_LIST), *tail = NULL;
    if (!list) return NULL;
    if (++p->depth > 48) {
        p->err = 1;
        p->why = "nested too deeply";
        return NULL;
    }
    for (;;) {
        mnode *a;
        int before;
        skip_sp(p);
        if (p->pos >= p->len) break;
        if (p->s[p->pos] == '}' && (stop & STOP_BRACE)) break;
        if (p->s[p->pos] == ']' && (stop & STOP_BRACKET)) break;
        if (p->s[p->pos] == '&') {
            if (stop & STOP_CELL) break;
            p->pos++; /* an alignment mark outside an environment: ignored */
            continue;
        }
        if (p->s[p->pos] == '\\' && p->pos + 1 < p->len) {
            const char *nm;
            int k = cmd_name(p, &nm);
            if ((stop & STOP_RIGHT) && name_is(nm, k, "right")) break;
            if ((stop & STOP_CELL) && (name_is(nm, k, "\\") || name_is(nm, k, "end"))) break;
            if (name_is(nm, k, "\\") && !(stop & STOP_CELL)) {
                p->pos += 2; /* a line break outside an environment: a wide space */
                a = mk(p, N_SPACE);
                if (a) a->kind = 18;
                goto add;
            }
        }
        if (p->s[p->pos] == '^' || p->s[p->pos] == '_') { /* a script without a base: on an empty group */
            mnode *e = mk(p, N_LIST), *s;
            if (!e) break;
            s = mk(p, N_SCRIPT);
            if (!s) break;
            s->a = e;
            if (p->s[p->pos++] == '^') s->b = parse_arg(p);
            else s->c = parse_arg(p);
            a = s;
            goto add;
        }
        before = p->pos;
        a = parse_atom(p);
        if (p->err) break;
        if (p->pos == before) { /* no progress: never loop */
            p->err = 1;
            p->why = "unexpected input";
            break;
        }
    add:
        if (!a || p->err) {
            if (p->err) break;
            continue;
        }
        if (tail) tail->next = a;
        else list->a = a;
        tail = a;
    }
    p->depth--;
    return p->err ? NULL : list;
}

/* ---------------------------------------------------------------- layout */

typedef struct mbox {
    float w, asc, desc, ic; /* ic: italic correction */
    int i0, i1;             /* its items in the vector */
    int cls;
} mbox;

typedef struct mctx {
    apress_doc *d;
    apress_ivec v;
    apress_pathb pb;
    float base;
    uint32_t color;
    int line, depth;
    float axis_em, rule_em;
} mctx;

static const float STYLE_SCALE[4] = {1.0f, 1.0f, 0.72f, 0.56f};
APRESS_COLD static float sz(const mctx *m, int style) { return m->base * STYLE_SCALE[style < 0 ? 0 : style > 3 ? 3 : style]; }
APRESS_COLD static int sup_style(int s) { return s <= 1 ? 2 : 3; }
APRESS_COLD static int frac_style(int s) { return s == 0 ? 1 : s == 1 ? 2 : 3; }

APRESS_COLD static mbox empty_box(mctx *m) {
    mbox b;
    memset(&b, 0, sizeof b);
    b.i0 = b.i1 = m->v.n;
    return b;
}

/* moves the items [i0, i1) only */
APRESS_COLD static void shift_range(mctx *m, int i0, int i1, float dx, float dy) { apress_iv_move(&m->v, i0, i1, dx, dy); }

APRESS_COLD static void rule(mctx *m, float x, float y, float w, float h) {
    apress_item *it = apress_iv_add(&m->v, IT_RECT);
    if (!it) return;
    it->x = x;
    it->y = y;
    it->w = w;
    it->h = h;
    it->fill = m->color;
}

/* a stroked vector path from the builder */
APRESS_COLD static void stroke_path(mctx *m, float sw) {
    apress_pb_commit(m->d, &m->v, &m->pb, 0, m->color, sw, IF_ROUND);
}

/* a glyph: its box from the font's outline bounds */
APRESS_COLD static mbox glyph(mctx *m, uint32_t cp, int style, int flags) {
    mbox b = empty_box(m);
    char u[4];
    int n = apress_utf8_put(cp, u), font;
    float s = sz(m, style), asc = 0, desc = 0;
    font = apress_font_for(m->d, cp, ROLE_BODY);
    b.w = apress_text(m->d, &m->v, 0, 0, u, n, s, m->color, ROLE_BODY,
                  ((flags & MF_ITALIC) && !(flags & MF_UPRIGHT) ? IF_ITALIC : 0) | ((flags & MF_BOLD) ? IF_BOLD : 0));
    if (!apress_glyph_extent(m->d, font, cp, s, &asc, &desc)) {
        asc = 0.7f * s;
        desc = 0;
    }
    b.asc = asc;
    b.desc = desc;
    if ((flags & MF_ITALIC) && !(flags & MF_UPRIGHT)) b.ic = asc * 0.21f * 0.6f;
    b.i1 = m->v.n;
    return b;
}

/* vector shapes: coordinates in percent of a box; 'M' 'L' x y, 'C' x1 y1 x2 y2 x y, 'E' cx cy rx ry */
static const signed char SH_PLUS[] = {'M', 15, 50, 'L', 85, 50, 'M', 50, 20, 'L', 50, 80, 0};
static const signed char SH_MINUS[] = {'M', 15, 50, 'L', 85, 50, 0};
static const signed char SH_PM[] = {'M', 15, 32, 'L', 85, 32, 'M', 50, 2, 'L', 50, 62, 'M', 15, 86, 'L', 85, 86, 0};
static const signed char SH_MP[] = {'M', 15, 14, 'L', 85, 14, 'M', 15, 68, 'L', 85, 68, 'M', 50, 38, 'L', 50, 98, 0};
static const signed char SH_TIMES[] = {'M', 22, 28, 'L', 78, 72, 'M', 22, 72, 'L', 78, 28, 0};
static const signed char SH_EQ[] = {'M', 15, 38, 'L', 85, 38, 'M', 15, 62, 'L', 85, 62, 0};
static const signed char SH_NE[] = {'M', 15, 38, 'L', 85, 38, 'M', 15, 62, 'L', 85, 62, 'M', 69, 18, 'L', 31, 82, 0};
static const signed char SH_LT[] = {'M', 85, 25, 'L', 15, 50, 'L', 85, 75, 0};
static const signed char SH_LE[] = {'M', 85, 17, 'L', 15, 42, 'L', 85, 67, 'M', 15, 84, 'L', 85, 84, 0};
static const signed char SH_TO[] = {'M', 6, 50, 'L', 94, 50, 'M', 68, 30, 'L', 94, 50, 'L', 68, 70, 0};
static const signed char SH_LR[] = {'M', 6, 50, 'L', 94, 50, 'M', 68, 30, 'L', 94, 50, 'L', 68, 70, 'M', 32, 30, 'L', 6, 50, 'L', 32, 70, 0};
static const signed char SH_IMP[] = {'M', 6, 41, 'L', 80, 41, 'M', 6, 59, 'L', 80, 59, 'M', 68, 30, 'L', 94, 50, 'L', 68, 70, 0};
static const signed char SH_IFF[] = {'M', 26, 41, 'L', 74, 41, 'M', 26, 59, 'L', 74, 59, 'M', 68, 30, 'L', 94, 50,
                                     'L', 68, 70, 'M', 32, 30, 'L', 6, 50, 'L', 32, 70, 0};
static const signed char SH_CIRC[] = {'E', 50, 50, 24, 14, 0};
static const signed char SH_DOT[] = {'E', 50, 50, 15, 6, 0};
static const signed char SH_INF[] = {'M', 50, 50, 'C', 65, 28, 92, 28, 92, 50, 'C', 92, 72, 65, 72, 50, 50,
                                     'C', 35, 28, 8, 28, 8, 50, 'C', 8, 72, 35, 72, 50, 50, 0};
/* delimiters, in a box as high as what they enclose */
static const signed char SH_PAREN[] = {'M', 82, 0, 'C', 18, 18, 18, 82, 82, 100, 0};
static const signed char SH_BRACK[] = {'M', 80, 0, 'L', 30, 0, 'L', 30, 100, 'L', 80, 100, 0};
static const signed char SH_FLOOR[] = {'M', 30, 0, 'L', 30, 100, 'L', 80, 100, 0};
static const signed char SH_CEIL[] = {'M', 80, 0, 'L', 30, 0, 'L', 30, 100, 0};
static const signed char SH_BRACE[] = {'M', 85, 0, 'C', 50, 0, 50, 6, 50, 16, 'L', 50, 38, 'C', 50, 46, 50, 50, 15, 50,
                                       'C', 50, 50, 50, 54, 50, 62, 'L', 50, 84, 'C', 50, 94, 50, 100, 85, 100, 0};
static const signed char SH_VERT[] = {'M', 50, 0, 'L', 50, 100, 0};
static const signed char SH_VVERT[] = {'M', 30, 0, 'L', 30, 100, 'M', 70, 0, 'L', 70, 100, 0};
static const signed char SH_ANGLE[] = {'M', 80, 0, 'L', 20, 50, 'L', 80, 100, 0};
static const signed char SH_SLASH[] = {'M', 90, 0, 'L', 10, 100, 0};
/* big operators */
static const signed char SH_SUM[] = {'M', 100, 16, 'L', 96, 0, 'L', 0, 0, 'L', 52, 50, 'L', 0, 100, 'L', 96, 100, 'L', 100, 84, 0};
static const signed char SH_PROD[] = {'M', 0, 0, 'L', 100, 0, 'M', 20, 0, 'L', 20, 100, 'M', 80, 0, 'L', 80, 100,
                                      'M', 6, 100, 'L', 34, 100, 'M', 66, 100, 'L', 94, 100, 0};
static const signed char SH_COPROD[] = {'M', 0, 100, 'L', 100, 100, 'M', 20, 100, 'L', 20, 0, 'M', 80, 100, 'L', 80, 0,
                                        'M', 6, 0, 'L', 34, 0, 'M', 66, 0, 'L', 94, 0, 0};
static const signed char SH_INT[] = {'M', 95, 7, 'C', 85, -1, 62, 0, 56, 20, 'L', 44, 80, 'C', 38, 100, 15, 101, 5, 93, 0};
static const signed char SH_OVAL[] = {'E', 50, 50, 38, 12, 0};
static const signed char SH_CUP[] = {'M', 8, 0, 'L', 8, 60, 'C', 8, 105, 92, 105, 92, 60, 'L', 92, 0, 0};
static const signed char SH_CAP[] = {'M', 8, 100, 'L', 8, 40, 'C', 8, -5, 92, -5, 92, 40, 'L', 92, 100, 0};
static const signed char SH_VEE[] = {'M', 5, 0, 'L', 50, 100, 'L', 95, 0, 0};
static const signed char SH_WEDGE[] = {'M', 5, 100, 'L', 50, 0, 'L', 95, 100, 0};
static const signed char SH_OPLUS[] = {'E', 50, 50, 46, 46, 'M', 4, 50, 'L', 96, 50, 'M', 50, 4, 'L', 50, 96, 0};
static const signed char SH_OTIMES[] = {'E', 50, 50, 46, 46, 'M', 18, 18, 'L', 82, 82, 'M', 18, 82, 'L', 82, 18, 0};
/* accents, in a box above the base */
static const signed char SH_HAT[] = {'M', 0, 100, 'L', 50, 0, 'L', 100, 100, 0};
static const signed char SH_TILDE[] = {'M', 0, 78, 'C', 25, 0, 50, 100, 75, 33, 'C', 85, 0, 100, 11, 100, 0, 0};
static const signed char SH_VEC[] = {'M', 0, 50, 'L', 100, 50, 'M', 70, 0, 'L', 100, 50, 'L', 70, 100, 0};

/* adds shape sh, fitted to the box (x, y, w, h), mirrored left-right when flip */
APRESS_COLD static void shape(mctx *m, const signed char *sh, float x, float y, float w, float h, int flip) {
    while (*sh) {
        int op = *sh++, n = op == 'C' ? 6 : op == 'E' ? 4 : 2, k;
        float p[6];
        for (k = 0; k < n; k++) {
            float v = (float)sh[k] / 100.0f;
            p[k] = op == 'E' && k >= 2 ? v * (k == 2 ? w : h) : (k & 1) ? y + v * h : x + (flip ? 1 - v : v) * w;
        }
        sh += n;
        if (op == 'M') apress_pb_move(&m->pb, p[0], p[1]);
        else if (op == 'L') apress_pb_line(&m->pb, p[0], p[1]);
        else if (op == 'C') apress_pb_cubic(&m->pb, p[0], p[1], p[2], p[3], p[4], p[5]);
        else apress_pb_ellipse(&m->pb, p[0], p[1], p[2], p[3]);
    }
}

typedef struct vsym {
    uint16_t cp;
    uint8_t w, flags; /* width in hundredths of an em; 1: mirrored, 2: filled */
    const signed char *sh;
} vsym;

static const vsym VSYMS[] = {{'+', 78, 0, SH_PLUS},      {0x2212, 78, 0, SH_MINUS}, {0xB1, 78, 0, SH_PM},     {0x2213, 78, 0, SH_MP},
                             {0xD7, 78, 0, SH_TIMES},    {'=', 78, 0, SH_EQ},       {0x2260, 78, 0, SH_NE},   {'<', 78, 0, SH_LT},
                             {'>', 78, 1, SH_LT},        {0x2264, 78, 0, SH_LE},    {0x2265, 78, 1, SH_LE},   {0x2192, 100, 0, SH_TO},
                             {0x2190, 100, 1, SH_TO},    {0x2194, 100, 0, SH_LR},   {0x21D2, 100, 0, SH_IMP}, {0x21D4, 100, 0, SH_IFF},
                             {0x2218, 60, 0, SH_CIRC},   {0x22C5, 40, 2, SH_DOT},   {0xB7, 40, 2, SH_DOT},    {0x221E, 100, 0, SH_INF}};

/* the symbols drawn as paths when no font has them: an em high, centred on the axis */
APRESS_COLD static int vector_symbol(mctx *m, uint32_t cp, int style, mbox *out) {
    float s = sz(m, style), a = m->axis_em * s;
    unsigned i;
    for (i = 0; i < sizeof VSYMS / sizeof VSYMS[0]; i++)
        if (VSYMS[i].cp == cp) {
            mbox b = empty_box(m);
            b.w = (float)VSYMS[i].w * s / 100.0f;
            shape(m, VSYMS[i].sh, 0, -a - 0.5f * s, b.w, s, VSYMS[i].flags & 1);
            if (VSYMS[i].flags & 2) apress_pb_commit(m->d, &m->v, &m->pb, m->color, 0, 0, 0);
            else stroke_path(m, 0.055f * s);
            b.asc = a + 0.35f * s;
            b.desc = 0.05f * s;
            b.i1 = m->v.n;
            *out = b;
            return 1;
        }
    return 0;
}

APRESS_COLD static mbox symbol(mctx *m, uint32_t cp, int style, int flags) {
    mbox b;
    int f = apress_font_for(m->d, cp, ROLE_BODY);
    if (!apress_font_has(m->d, f, cp)) {
        if (cp == 0x22C5 && apress_font_has(m->d, apress_font_for(m->d, 0xB7, ROLE_BODY), 0xB7)) cp = 0xB7;
        else if (cp == 0x2212 && apress_font_has(m->d, apress_font_for(m->d, '-', ROLE_BODY), '-')) cp = '-';
        else if (vector_symbol(m, cp, style, &b))
            return b;
    }
    return glyph(m, cp, style, flags);
}

APRESS_COLD static mbox text_run(mctx *m, const char *s, int len, int style, int flags) {
    mbox b = empty_box(m);
    float size = sz(m, style), asc, desc;
    b.w = apress_text(m->d, &m->v, 0, 0, s, len, size, m->color, ROLE_BODY,
                  ((flags & MF_ITALIC) ? IF_ITALIC : 0) | ((flags & MF_BOLD) ? IF_BOLD : 0));
    apress_font_extent(m->d, ROLE_BODY, size, &asc, &desc);
    b.asc = asc * 0.82f;
    b.desc = desc * 0.7f;
    b.i1 = m->v.n;
    return b;
}

static mbox lay(mctx *m, const mnode *n, int style);

/* a vector delimiter from top to bot, from x = 0; returns its width */
APRESS_COLD static float delimiter(mctx *m, uint32_t cp, float top, float bot, int style) {
    float s = sz(m, style), h = bot - top, k = h / s > 4 ? 4 : h / s, w = (0.34f + 0.04f * k) * s;
    const signed char *sh = SH_VERT;
    int flip = 0;
    if (cp == '.' || cp == 0) return 0.12f * s;
    switch (cp) {
    case ')': flip = 1; /* fall through */
    case '(': sh = SH_PAREN; break;
    case ']': flip = 1; /* fall through */
    case '[': sh = SH_BRACK; break;
    case 0x230B: flip = 1; /* fall through */
    case 0x230A: sh = SH_FLOOR; break;
    case 0x2309: flip = 1; /* fall through */
    case 0x2308: sh = SH_CEIL; break;
    case '}': flip = 1; /* fall through */
    case '{': sh = SH_BRACE, w *= 1.1f; break;
    case 0x27E9: flip = 1; /* fall through */
    case 0x27E8: sh = SH_ANGLE; break;
    case 0x2016: sh = SH_VVERT, w = 0.45f * s; break;
    case '/': sh = SH_SLASH; break;
    default: w = 0.3f * s; break;
    }
    shape(m, sh, 0, top, w, h, flip);
    stroke_path(m, (0.055f + 0.008f * k) * s);
    return w;
}

/* the big operators as paths: height h from y = top; returns the width */
APRESS_COLD static float bigop_path(mctx *m, int kind, float top, float h, float s) {
    static const signed char *const SH[13] = {SH_SUM, SH_PROD, SH_COPROD, SH_INT, SH_INT, SH_INT, SH_INT, SH_CUP, SH_CAP, SH_OPLUS,
                                               SH_OTIMES, SH_VEE, SH_WEDGE};
    static const uint8_t RATIO[13] = {78, 82, 82, 42, 42, 42, 42, 72, 72, 90, 90, 72, 72};
    float w = h * (float)RATIO[kind] / 100.0f, step = 0.22f * h;
    int k, n = kind == BO_IINT ? 2 : kind == BO_IIINT ? 3 : 1;
    for (k = 0; k < n; k++) shape(m, SH[kind], step * (float)k, top, w, h, 0);
    stroke_path(m, 0.072f * s);
    if (kind == BO_OINT) {
        shape(m, SH_OVAL, 0, top, w, h, 0);
        stroke_path(m, 0.052f * s);
    }
    return w + step * (float)(n - 1);
}

/* the inter-atom space in mu between classes a and b (TeX's table, without the cramped cases) */
APRESS_COLD static int atom_space(int a, int b, int style) {
    static const signed char T[8][8] = {
        /*          ORD OP BIN REL OPEN CLOSE PUNCT INNER */
        /* ORD */ {0, 1, 2, 3, 0, 0, 0, 1},
        /* OP  */ {1, 1, 0, 3, 0, 0, 0, 1},
        /* BIN */ {2, 2, 0, 0, 2, 0, 0, 2},
        /* REL */ {3, 3, 0, 0, 3, 0, 0, 3},
        /* OPEN*/ {0, 0, 0, 0, 0, 0, 0, 0},
        /* CLOSE*/ {0, 1, 2, 3, 0, 0, 0, 1},
        /* PUNCT*/ {1, 1, 0, 1, 1, 1, 1, 1},
        /* INNER*/ {1, 1, 2, 3, 1, 0, 1, 1}};
    int k = T[a][b];
    if (style >= 2 && k >= 2) return 0; /* medium and thick spaces vanish in scripts */
    return k == 1 ? 3 : k == 2 ? 4 : k == 3 ? 5 : 0;
}

APRESS_COLD static mbox lay_list(mctx *m, const mnode *first, int style) {
    mbox b = empty_box(m);
    const mnode *n;
    int prev = -1, st = style;
    float x = 0;
    for (n = first; n; n = n->next) {
        mbox c;
        int cls;
        if (n->type == N_STYLE) {
            st = n->kind == 0 ? 0 : n->kind == 1 ? (style <= 1 ? 1 : style) : 2;
            continue;
        }
        if (n->type == N_SPACE) {
            x += (float)n->kind / 18.0f * sz(m, st);
            continue;
        }
        cls = n->type == N_SYM ? n->cls : n->type == N_BIGOP || n->type == N_FUNC ? M_OP : n->type == N_DELIM ? (n->kind ? n->cls : M_INNER)
              : n->type == N_FRAC ? M_INNER : n->type == N_SCRIPT && n->a ? (n->a->type == N_SYM ? n->a->cls : n->a->type == N_BIGOP || n->a->type == N_FUNC ? M_OP : M_ORD) : M_ORD;
        /* a binary operator with nothing to bind becomes ordinary */
        if (cls == M_BIN && (prev < 0 || prev == M_BIN || prev == M_OP || prev == M_REL || prev == M_OPEN || prev == M_PUNCT)) cls = M_ORD;
        if (cls == M_BIN && (!n->next || (n->next->type == N_SYM && (n->next->cls == M_REL || n->next->cls == M_CLOSE || n->next->cls == M_PUNCT))))
            cls = M_ORD;
        if (prev >= 0) x += (float)atom_space(prev, cls, st) / 18.0f * sz(m, st);
        c = lay(m, n, st);
        shift_range(m, c.i0, c.i1, x, 0);
        x += c.w;
        if (c.asc > b.asc) b.asc = c.asc;
        if (c.desc > b.desc) b.desc = c.desc;
        b.ic = c.ic;
        prev = cls;
    }
    b.w = x;
    b.i1 = m->v.n;
    return b;
}

APRESS_COLD static mbox lay(mctx *m, const mnode *n, int style) {
    mbox b = empty_box(m);
    float s = sz(m, style), a = m->axis_em * s, t = m->rule_em * s;
    if (!n || ++m->depth > 64) {
        if (n) m->depth--;
        return b;
    }
    if (t < 0.35f) t = 0.35f;
    switch (n->type) {
    case N_SYM:
        b = symbol(m, n->cp, style, n->flags);
        break;
    case N_LIST:
        b = lay_list(m, n->a, style);
        break;
    case N_TEXT:
        b = text_run(m, n->text, n->tlen, style, n->flags);
        break;
    case N_FUNC: case N_BIGOP: {
        if (n->type == N_FUNC) b = text_run(m, n->text, n->tlen, style, 0);
        else {
            float h = style == 0 ? (n->kind >= BO_INT && n->kind <= BO_OINT ? 2.1f : 1.45f) * s : (n->kind >= BO_INT && n->kind <= BO_OINT ? 1.35f : 1.05f) * s;
            float top = -a - h / 2;
            b.w = bigop_path(m, n->kind, top, h, s) + 0.06f * s;
            b.asc = a + h / 2;
            b.desc = h / 2 - a;
            if (b.desc < 0) b.desc = 0;
            b.i1 = m->v.n;
            if (n->kind >= BO_INT && n->kind <= BO_OINT) b.ic = 0.22f * h;
        }
        break;
    }
    case N_SCRIPT: {
        const mnode *base = n->a;
        int lim = 0, ss = sup_style(style);
        mbox bb, sp, sb;
        if (base && (base->type == N_BIGOP || base->type == N_FUNC))
            lim = base->limits == 1 || (base->limits == 0 && style == 0 && (base->type == N_FUNC ? base->kind : (base->kind < BO_INT || base->kind > BO_OINT)));
        bb = lay(m, base, style);
        sp = n->b ? lay(m, n->b, ss) : empty_box(m);
        sb = n->c ? lay(m, n->c, ss) : empty_box(m);
        if (lim) {
            float w = AP_MAX(bb.w, AP_MAX(sp.w, sb.w)), gap = 0.12f * s;
            shift_range(m, bb.i0, bb.i1, (w - bb.w) / 2, 0);
            if (n->b) shift_range(m, sp.i0, sp.i1, (w - sp.w) / 2, -bb.asc - gap - sp.desc);
            if (n->c) shift_range(m, sb.i0, sb.i1, (w - sb.w) / 2, bb.desc + gap + sb.asc);
            b.w = w;
            b.asc = bb.asc + (n->b ? gap + sp.desc + sp.asc : 0);
            b.desc = bb.desc + (n->c ? gap + sb.asc + sb.desc : 0);
        } else {
            float ss_size = sz(m, ss), up = AP_MAX(0.42f * s, bb.asc - 0.32f * ss_size), dn = AP_MAX(0.2f * s, bb.desc + 0.12f * ss_size);
            float xs = bb.w + 0.04f * s;
            if (style == 0) up = AP_MAX(up, 0.5f * s);
            if (n->b && n->c) {
                float gap = (up - sp.desc) - (sb.asc - dn);
                if (gap < 4 * t) {
                    float more = (4 * t - gap) / 2;
                    up += more;
                    dn += more;
                }
            }
            if (n->b) shift_range(m, sp.i0, sp.i1, xs + bb.ic, -up);
            if (n->c) shift_range(m, sb.i0, sb.i1, xs, dn);
            b.w = xs + AP_MAX(n->b ? sp.w + bb.ic : 0, n->c ? sb.w : 0) + 0.03f * s;
            b.asc = AP_MAX(bb.asc, n->b ? up + sp.asc : 0);
            b.desc = AP_MAX(bb.desc, n->c ? dn + sb.desc : 0);
        }
        b.i0 = bb.i0;
        b.i1 = m->v.n;
        break;
    }
    case N_FRAC: {
        int fs = n->kind == 1 ? (style <= 1 ? 1 : style) : n->kind == 2 ? 2 : frac_style(style);
        mbox nu = lay(m, n->a, fs), de = lay(m, n->b, fs);
        float gap = style == 0 ? 2.5f * t : t * 1.2f, pad = 0.1f * s, w = AP_MAX(nu.w, de.w) + 2 * pad;
        float yn = -a - t / 2 - gap - nu.desc, yd = -a + t / 2 + gap + de.asc;
        if (style == 0 || n->kind == 1) {
            yn = AP_MIN(yn, -0.68f * s);
            yd = AP_MAX(yd, 0.6f * s);
        }
        if (n->kind == 3) { /* \binom: no rule, in parentheses */
            float lw, top, bot;
            int il, ir;
            shift_range(m, nu.i0, nu.i1, (w - nu.w) / 2, yn);
            shift_range(m, de.i0, de.i1, (w - de.w) / 2, yd);
            top = yn - nu.asc - 0.05f * s;
            bot = yd + de.desc + 0.05f * s;
            il = m->v.n;
            lw = delimiter(m, '(', top, bot, style);
            shift_range(m, nu.i0, il, lw, 0);
            ir = m->v.n;
            delimiter(m, ')', top, bot, style);
            shift_range(m, ir, m->v.n, lw + w, 0);
            b.w = w + 2 * lw;
            b.asc = -top;
            b.desc = bot;
            b.i0 = nu.i0;
            b.i1 = m->v.n;
            break;
        }
        shift_range(m, nu.i0, nu.i1, (w - nu.w) / 2, yn);
        shift_range(m, de.i0, de.i1, (w - de.w) / 2, yd);
        rule(m, 0.04f * s, -a - t / 2, w - 0.08f * s, t);
        b.w = w;
        b.asc = -(yn - nu.asc);
        b.desc = yd + de.desc;
        b.i0 = nu.i0;
        b.i1 = m->v.n;
        break;
    }
    case N_SQRT: {
        mbox body = lay(m, n->a, style), idx;
        float clear = (style == 0 ? 0.2f : 0.12f) * s, top = -(body.asc + clear + t), bot = body.desc + 0.05f * s;
        float h = bot - top, rw = (0.5f + 0.05f * (h / s > 3 ? 3 : h / s)) * s, ix = 0;
        int i0 = body.i0;
        memset(&idx, 0, sizeof idx);
        if (n->b) { /* the index sits on the radical's left arm */
            idx = lay(m, n->b, 3);
            ix = AP_MAX(0, idx.w - 0.5f * rw);
            shift_range(m, idx.i0, idx.i1, ix + 0.5f * rw - idx.w, top + 0.55f * h - idx.desc);
        }
        shift_range(m, body.i0, body.i1, ix + rw + 0.08f * s, 0);
        apress_pb_move(&m->pb, ix + 0.02f * rw, top + 0.58f * h);
        apress_pb_line(&m->pb, ix + 0.2f * rw, top + 0.5f * h);
        apress_pb_line(&m->pb, ix + 0.48f * rw, bot);
        apress_pb_line(&m->pb, ix + rw, top + t / 2);
        apress_pb_line(&m->pb, ix + rw + 0.08f * s + body.w + 0.06f * s, top + t / 2);
        stroke_path(m, t * 1.1f);
        b.w = ix + rw + 0.08f * s + body.w + 0.1f * s;
        b.asc = -top + t;
        b.desc = bot;
        if (n->b) b.asc = AP_MAX(b.asc, -(top + 0.55f * h - idx.desc - idx.asc));
        b.i0 = i0;
        b.i1 = m->v.n;
        break;
    }
    case N_DELIM: {
        if (n->kind) { /* \big( ... a fixed size */
            float h = (1.2f + 0.45f * (float)n->kind) * s;
            int i0 = m->v.n;
            b.w = delimiter(m, n->l, -a - h / 2, -a + h / 2, style);
            b.asc = a + h / 2;
            b.desc = h / 2 - a;
            b.i0 = i0;
            b.i1 = m->v.n;
            break;
        } else {
            mbox body = lay(m, n->a, style);
            float half = AP_MAX(body.asc - a, body.desc + a) + 0.1f * s, top, bot, lw, rw;
            int i1;
            if (half < 0.6f * s) half = 0.6f * s;
            top = -a - half;
            bot = -a + half;
            i1 = m->v.n;
            lw = delimiter(m, n->l, top, bot, style);
            shift_range(m, body.i0, i1, lw + 0.04f * s, 0);
            i1 = m->v.n;
            rw = delimiter(m, n->r, top, bot, style);
            shift_range(m, i1, m->v.n, lw + 0.08f * s + body.w, 0);
            b.w = lw + body.w + 0.08f * s + rw;
            b.asc = -top;
            b.desc = bot;
            b.i0 = body.i0;
            b.i1 = m->v.n;
        }
        break;
    }
    case N_MATRIX: {
        int r, c, rows = n->rows, cols = n->cols, cs = style == 0 ? 1 : style;
        float colw[64], rasc[200], rdesc[200], x, y, total, gapx = (n->kind == EV_CASES ? 1.0f : n->kind == EV_ALIGNED ? 0.3f : 0.9f) * s;
        float rowgap = 0.32f * s, top, bot, lw = 0, rw = 0;
        mbox *cb;
        int i0 = m->v.n, i1;
        uint32_t ld = 0, rd = 0;
        if (rows < 1 || cols < 1 || rows > 200 || cols > 64) break;
        cb = (mbox *)malloc(sizeof(mbox) * (size_t)(rows * cols));
        if (!cb) break;
        memset(colw, 0, sizeof colw);
        for (r = 0; r < rows; r++) {
            rasc[r] = 0.7f * s;
            rdesc[r] = 0.25f * s;
            for (c = 0; c < cols; c++) {
                cb[r * cols + c] = lay(m, n->cells[r * cols + c], cs);
                colw[c] = AP_MAX(colw[c], cb[r * cols + c].w);
                rasc[r] = AP_MAX(rasc[r], cb[r * cols + c].asc);
                rdesc[r] = AP_MAX(rdesc[r], cb[r * cols + c].desc);
            }
        }
        total = 0;
        for (r = 0; r < rows; r++) total += rasc[r] + rdesc[r] + (r ? rowgap : 0);
        y = -a - total / 2;
        for (r = 0; r < rows; r++) {
            y += (r ? rowgap : 0) + rasc[r];
            x = 0;
            for (c = 0; c < cols; c++) {
                mbox *e = &cb[r * cols + c];
                float dx = n->kind == EV_CASES || (n->kind == EV_ALIGNED && c % 2 == 1) ? 0
                           : n->kind == EV_ALIGNED ? colw[c] - e->w
                                                   : (colw[c] - e->w) / 2;
                shift_range(m, e->i0, e->i1, x + dx, y);
                x += colw[c] + (c + 1 < cols ? gapx : 0);
            }
            y += rdesc[r];
        }
        free(cb);
        top = -a - total / 2 - 0.08f * s;
        bot = -a + total / 2 + 0.08f * s;
        switch (n->kind) {
        case EV_PMATRIX: ld = '(', rd = ')'; break;
        case EV_BMATRIX: ld = '[', rd = ']'; break;
        case EV_VMATRIX: ld = rd = '|'; break;
        case EV_BBMATRIX: ld = '{', rd = '}'; break;
        case EV_VVMATRIX: ld = rd = 0x2016; break;
        case EV_CASES: ld = '{'; break;
        default: break;
        }
        i1 = m->v.n;
        if (ld) {
            lw = delimiter(m, ld, top, bot, style) + 0.1f * s;
            shift_range(m, i0, i1, lw, 0);
        }
        if (rd) {
            int k = m->v.n;
            rw = delimiter(m, rd, top, bot, style) + 0.1f * s;
            shift_range(m, k, m->v.n, lw + x + 0.1f * s, 0);
        }
        b.w = lw + x + rw;
        b.asc = -top;
        b.desc = bot;
        b.i0 = i0;
        b.i1 = m->v.n;
        break;
    }
    case N_ACCENT: {
        mbox body = lay(m, n->a, style);
        float top = -body.asc - 0.08f * s, cx = body.w / 2 + body.ic * 0.5f, hw = AP_MIN(body.w / 2, 0.3f * s), lw = t * 1.0f;
        if (hw < 0.18f * s) hw = 0.18f * s;
        if (n->kind == AC_UNDERLINE) {
            rule(m, 0, body.desc + 0.08f * s, body.w, t);
            b = body;
            b.desc = body.desc + 0.08f * s + t;
            b.i1 = m->v.n;
            m->depth--;
            return b;
        }
        if (n->kind >= AC_WIDEHAT) hw = AP_MAX(0.24f * s, body.w * 0.48f); /* a wide accent spans its body */
        if (n->kind == AC_HAT || n->kind == AC_TILDE || n->kind == AC_VEC || n->kind >= AC_WIDEHAT) {
            float ah = (n->kind == AC_VEC ? 0.2f : 0.18f) * s;
            shape(m, n->kind == AC_HAT || n->kind == AC_WIDEHAT ? SH_HAT : n->kind == AC_VEC ? SH_VEC : SH_TILDE, cx - hw, top - ah, 2 * hw,
                  ah, 0);
            stroke_path(m, lw);
            top -= ah;
        } else if (n->kind == AC_DOT || n->kind == AC_DDOT) {
            if (n->kind == AC_DOT) apress_pb_ellipse(&m->pb, cx, top - 0.06f * s, 0.055f * s, 0.055f * s);
            else {
                apress_pb_ellipse(&m->pb, cx - 0.12f * s, top - 0.06f * s, 0.05f * s, 0.05f * s);
                apress_pb_ellipse(&m->pb, cx + 0.12f * s, top - 0.06f * s, 0.05f * s, 0.05f * s);
            }
            apress_pb_commit(m->d, &m->v, &m->pb, m->color, 0, 0, 0);
            top -= 0.12f * s;
        } else { /* bar and overline */
            if (n->kind == AC_OVERLINE) rule(m, 0, top - t, body.w, t);
            else rule(m, cx - hw, top - t, 2 * hw, t);
            top -= t;
        }
        b = body;
        b.asc = -top;
        b.i1 = m->v.n;
        break;
    }
    default:
        break;
    }
    m->depth--;
    return b;
}

/* ---------------------------------------------------------------- entry */

APRESS_COLD static void finish(mctx *m, mbox b, apress_mbox *out) {
    out->w = b.w;
    out->asc = b.asc;
    out->desc = b.desc;
    out->n = m->v.n;
    out->items = NULL;
    if (m->v.n) {
        out->items = (apress_item *)apress_alloc(&m->d->A, sizeof(apress_item) * (size_t)m->v.n);
        if (out->items) memcpy(out->items, m->v.p, sizeof(apress_item) * (size_t)m->v.n);
        else out->n = 0;
    }
    apress_iv_free(&m->v);
    apress_pb_free(&m->pb);
}

APRESS_COLD int apress_math(apress_doc *d, const char *tex, int len, float size, int display, uint32_t color, int line, apress_mbox *out) {
    mparse p;
    mctx m;
    mnode *root;
    mbox b;
    memset(&p, 0, sizeof p);
    memset(&m, 0, sizeof m);
    memset(out, 0, sizeof *out);
    p.d = d;
    p.s = tex;
    p.len = len;
    p.line = line;
    m.d = d;
    m.base = size;
    m.color = color;
    m.line = line;
    m.axis_em = 0.26f;
    m.rule_em = 0.05f;
    root = parse_list(&p, 0);
    if (!p.err && p.pos < p.len) {
        p.err = 1;
        p.why = p.s[p.pos] == '}' ? "a } without {" : "unexpected input";
    }
    if (!p.err && root) {
        b = lay(&m, root, display ? 0 : 1);
        if (!m.v.oom && !m.pb.oom) {
            finish(&m, b, out);
            return 0;
        }
        apress_iv_free(&m.v);
        apress_pb_free(&m.pb);
        memset(&m.v, 0, sizeof m.v);
        p.why = "out of memory";
    }
    /* not valid TeX: the source as text */
    apress_warn(d, line, "math: %s: $%.*s$ set as text", p.why ? p.why : "malformed", len > 40 ? 40 : len, tex);
    {
        float asc, desc;
        mbox t = empty_box(&m);
        int k, clean = 1;
        for (k = 0; k < len; k++)
            if (tex[k] == '\n' || tex[k] == '\r' || tex[k] == '\t') clean = 0;
        if (clean) t.w = apress_text(d, &m.v, 0, 0, tex, len, size * 0.92f, color, ROLE_MONO, 0);
        else {
            char *c = apress_strndup(&d->A, tex, (size_t)len);
            if (c) {
                for (k = 0; k < len; k++)
                    if (c[k] == '\n' || c[k] == '\r' || c[k] == '\t') c[k] = ' ';
                t.w = apress_text(d, &m.v, 0, 0, c, len, size * 0.92f, color, ROLE_MONO, 0);
            }
        }
        apress_font_extent(d, ROLE_MONO, size * 0.92f, &asc, &desc);
        t.asc = asc;
        t.desc = desc;
        t.i1 = m.v.n;
        finish(&m, t, out);
    }
    return -1;
}
