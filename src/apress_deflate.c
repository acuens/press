/*
 * apress_deflate.c - zlib / Deflate (RFC 1950 / 1951) both ways, CRC-32, Adler-32, PNG and
 * JPEG headers, and the byte buffers of the PDF writer. Pure C99, no zlib.
 *
 * The compressor: LZ77 over a 32 KB window with hash chains (lazy matching from level 4),
 * then per block of up to 16384 symbols the cheapest of a dynamic Huffman block (code lengths
 * limited to 15 / 7 bits), the fixed codes or stored bytes. The decompressor is a plain
 * canonical-code inflater used by the tests and to read PNG images; it checks every length,
 * distance and the Adler-32, and never writes more than it is allowed to.
 *
 * Part of the stand-alone PDF boundary: only apress_core.h and the C library.
 */
#include "apress_core.h"

#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------------- byte buffers */

APRESS_COLD int apress_buf_reserve(apress_buf *b, size_t extra) {
    size_t want, cap;
    uint8_t *p;
    if (b->err) return -1;
    if (extra <= b->cap - b->n) return 0;
    if (extra > ((size_t)-1) / 4 - b->n) {
        b->err = 1;
        return -1;
    }
    want = b->n + extra;
    cap = b->cap ? b->cap : 256;
    while (cap < want) cap += cap / 2 + 256;
    p = (uint8_t *)realloc(b->p, cap);
    if (!p) {
        b->err = 1;
        return -1;
    }
    b->p = p;
    b->cap = cap;
    return 0;
}

APRESS_COLD void apress_buf_put(apress_buf *b, const void *data, size_t n) {
    if (!n || apress_buf_reserve(b, n)) return;
    memcpy(b->p + b->n, data, n);
    b->n += n;
}

APRESS_COLD void apress_buf_byte(apress_buf *b, int c) {
    if (b->n < b->cap && !b->err) {
        b->p[b->n++] = (uint8_t)c;
        return;
    }
    if (apress_buf_reserve(b, 1)) return;
    b->p[b->n++] = (uint8_t)c;
}

APRESS_COLD void apress_buf_str(apress_buf *b, const char *s) { apress_buf_put(b, s, strlen(s)); }

APRESS_COLD void apress_buf_u16(apress_buf *b, unsigned v) {
    uint8_t t[2];
    t[0] = (uint8_t)(v >> 8);
    t[1] = (uint8_t)v;
    apress_buf_put(b, t, 2);
}

APRESS_COLD void apress_buf_u32(apress_buf *b, uint32_t v) {
    uint8_t t[4];
    t[0] = (uint8_t)(v >> 24);
    t[1] = (uint8_t)(v >> 16);
    t[2] = (uint8_t)(v >> 8);
    t[3] = (uint8_t)v;
    apress_buf_put(b, t, 4);
}

APRESS_COLD void apress_buf_free(apress_buf *b) {
    free(b->p);
    b->p = NULL;
    b->n = b->cap = 0;
    b->err = 0;
}

/* ---------------------------------------------------------------- checksums */

/* CRC-32 (ISO 3309, PNG), four bits at a time from a constant table: no table to build */
static const uint32_t crc_nibble[16] = {
    0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu, 0x76DC4190u, 0x6B6B51F4u, 0x4DB26158u, 0x5005713Cu,
    0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu, 0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu};

APRESS_COLD uint32_t apress_crc32(uint32_t crc, const uint8_t *p, size_t n) {
    size_t i;
    crc = ~crc;
    for (i = 0; i < n; i++) {
        crc ^= p[i];
        crc = (crc >> 4) ^ crc_nibble[crc & 15];
        crc = (crc >> 4) ^ crc_nibble[crc & 15];
    }
    return ~crc;
}

APRESS_COLD uint32_t apress_adler32(uint32_t adler, const uint8_t *p, size_t n) {
    uint32_t a = adler & 0xFFFF, b = adler >> 16;
    while (n > 0) {
        size_t k = n < 5552 ? n : 5552;
        n -= k;
        while (k--) {
            a += *p++;
            b += a;
        }
        a %= 65521u;
        b %= 65521u;
    }
    return (b << 16) | a;
}

/* ---------------------------------------------------------------- Deflate tables */

static const uint16_t LEN_BASE[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                      31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const uint8_t LEN_EXTRA[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const uint16_t DIST_BASE[30] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                                       193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const uint8_t DIST_EXTRA[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
static const uint8_t CL_ORDER[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

/* ---------------------------------------------------------------- compressor */

#define WSIZE 32768u
#define WMASK (WSIZE - 1u)
#define HBITS 15
#define HSIZE (1u << HBITS)
#define MINM 3
#define MAXM 258
#define ZSYMS 16384
#define LIT_N 286
#define DIST_N 30

typedef struct zenc {
    const uint8_t *src;
    size_t n;
    uint32_t *head;          /* last position + 1 of each 3-byte hash, 0: none */
    uint32_t *prev;          /* previous position + 1 with the same hash, by position & WMASK */
    uint16_t *sym;           /* literal (< 256) or 256 + length code index... see emit */
    uint16_t *sdist;         /* 0: literal; else the distance */
    uint16_t *slen;          /* match length */
    int nsym;
    size_t block_start, done; /* input of the block being collected, input consumed */
    uint8_t len_code[MAXM + 1];
    uint8_t dist_lo[512];    /* code of distances 1..512 (index d - 1) */
    uint8_t dist_hi[256];    /* code of (d - 1) >> 7 for d > 512 */
    apress_buf *out;
    uint64_t bits;
    int nbits;
    uint8_t *w;              /* write cursor inside out (room reserved per block) */
} zenc;

APRESS_COLD static void z_bits(zenc *z, uint32_t v, int n) {
    z->bits |= (uint64_t)v << z->nbits;
    z->nbits += n;
    while (z->nbits >= 8) {
        *z->w++ = (uint8_t)z->bits;
        z->bits >>= 8;
        z->nbits -= 8;
    }
}

APRESS_COLD static int dist_code(const zenc *z, unsigned d) { return d <= 512 ? z->dist_lo[d - 1] : z->dist_hi[(d - 1) >> 7]; }

/* Code lengths of a Huffman code over freq[0..n), at most maxbits long (the in-place algorithm
 * of Moffat and Katajainen, then the Kraft sum brought back within maxbits). At least two
 * symbols always get a code, so that every decoder takes the table. */
APRESS_COLD static void huff_lengths(const uint32_t *freq_in, int n, int maxbits, uint8_t *len) {
    uint32_t freq[LIT_N];
    int sym[LIT_N], m = 0, i, j, cnt[33];
    uint32_t a[LIT_N], total;
    memcpy(freq, freq_in, sizeof(uint32_t) * (size_t)n);
    memset(len, 0, (size_t)n);
    for (i = 0; i < n; i++)
        if (freq[i]) m++;
    for (i = 0; m < 2 && i < n; i++)
        if (!freq[i]) {
            freq[i] = 1;
            m++;
        }
    m = 0;
    for (i = 0; i < n; i++)
        if (freq[i]) sym[m++] = i;
    /* stable insertion sort by frequency, ascending */
    for (i = 1; i < m; i++) {
        int s = sym[i];
        j = i - 1;
        while (j >= 0 && freq[sym[j]] > freq[s]) {
            sym[j + 1] = sym[j];
            j--;
        }
        sym[j + 1] = s;
    }
    memset(a, 0, sizeof a);
    for (i = 0; i < m; i++) a[i] = freq[sym[i]];
    {
        int root, leaf, next, avbl, used, dpth;
        a[0] += a[1];
        root = 0;
        leaf = 2;
        for (next = 1; next < m - 1; next++) {
            if (leaf >= m || a[root] < a[leaf]) {
                a[next] = a[root];
                a[root++] = (uint32_t)next;
            } else
                a[next] = a[leaf++];
            if (leaf >= m || (root < next && a[root] < a[leaf])) {
                a[next] += a[root];
                a[root++] = (uint32_t)next;
            } else
                a[next] += a[leaf++];
        }
        a[m - 2] = 0;
        for (next = m - 3; next >= 0; next--) a[next] = a[a[next]] + 1;
        avbl = 1;
        used = dpth = 0;
        root = m - 2;
        next = m - 1;
        while (avbl > 0) {
            while (root >= 0 && (int)a[root] == dpth) {
                used++;
                root--;
            }
            while (avbl > used) {
                a[next--] = (uint32_t)dpth;
                avbl--;
            }
            avbl = 2 * used;
            dpth++;
            used = 0;
        }
    }
    memset(cnt, 0, sizeof cnt);
    for (i = 0; i < m; i++) cnt[a[i] > 32 ? 32 : a[i]]++;
    for (i = maxbits + 1; i <= 32; i++) {
        cnt[maxbits] += cnt[i];
        cnt[i] = 0;
    }
    total = 0;
    for (i = maxbits; i > 0; i--) total += (uint32_t)cnt[i] << (maxbits - i);
    while (total != (1u << maxbits)) {
        cnt[maxbits]--;
        for (i = maxbits - 1; i > 0; i--)
            if (cnt[i]) {
                cnt[i]--;
                cnt[i + 1] += 2;
                break;
            }
        total--;
    }
    j = m;
    for (i = 1; i <= maxbits; i++) {
        int k;
        for (k = cnt[i]; k > 0; k--) len[sym[--j]] = (uint8_t)i;
    }
}

/* canonical codes, bit-reversed for the LSB-first bit stream */
APRESS_COLD static void huff_codes(const uint8_t *len, int n, uint16_t *code) {
    int cnt[16], next[16], i, c = 0;
    memset(cnt, 0, sizeof cnt);
    for (i = 0; i < n; i++) cnt[len[i]]++;
    cnt[0] = 0;
    for (i = 1; i < 16; i++) {
        c = (c + cnt[i - 1]) << 1;
        next[i] = c;
    }
    for (i = 0; i < n; i++) {
        int l = len[i], v, r = 0, k;
        if (!l) {
            code[i] = 0;
            continue;
        }
        v = next[l]++;
        for (k = 0; k < l; k++) r |= ((v >> k) & 1) << (l - 1 - k);
        code[i] = (uint16_t)r;
    }
}

/* the run-length coded code lengths of a dynamic header: (symbol << 8) | extra bits value */
APRESS_COLD static int rle_lengths(const uint8_t *lens, int n, uint16_t *out, uint32_t *freq) {
    int i = 0, m = 0;
    while (i < n) {
        int l = lens[i], run = 1;
        while (i + run < n && lens[i + run] == l) run++;
        if (l == 0) {
            int r = run;
            while (r >= 11) {
                int k = r > 138 ? 138 : r;
                out[m++] = (uint16_t)((18 << 8) | (k - 11));
                freq[18]++;
                r -= k;
            }
            if (r >= 3) {
                out[m++] = (uint16_t)((17 << 8) | (r - 3));
                freq[17]++;
                r = 0;
            }
            while (r-- > 0) {
                out[m++] = 0;
                freq[0]++;
            }
        } else {
            int r = run - 1;
            out[m++] = (uint16_t)(l << 8);
            freq[l]++;
            while (r >= 3) {
                int k = r > 6 ? 6 : r;
                out[m++] = (uint16_t)((16 << 8) | (k - 3));
                freq[16]++;
                r -= k;
            }
            while (r-- > 0) {
                out[m++] = (uint16_t)(l << 8);
                freq[l]++;
            }
        }
        i += run;
    }
    return m;
}

APRESS_COLD static void z_symbols(zenc *z, const uint16_t *lcode, const uint8_t *llen, const uint16_t *dcode, const uint8_t *dlen) {
    int i;
    for (i = 0; i < z->nsym; i++) {
        unsigned d = z->sdist[i];
        if (!d) {
            unsigned c = z->sym[i];
            z_bits(z, lcode[c], llen[c]);
        } else {
            unsigned l = z->slen[i];
            int lc = z->len_code[l], dc = dist_code(z, d);
            z_bits(z, lcode[257 + lc], llen[257 + lc]);
            if (LEN_EXTRA[lc]) z_bits(z, l - LEN_BASE[lc], LEN_EXTRA[lc]);
            z_bits(z, dcode[dc], dlen[dc]);
            if (DIST_EXTRA[dc]) z_bits(z, d - DIST_BASE[dc], DIST_EXTRA[dc]);
        }
    }
    z_bits(z, lcode[256], llen[256]);
}

/* writes the collected symbols as one block: dynamic, fixed or stored, whichever is smallest */
APRESS_COLD static int z_block(zenc *z, int final) {
    uint32_t lf[LIT_N], df[DIST_N], cf[19];
    uint8_t ll[LIT_N], dl[DIST_N], cl[19], fl[288], fd[DIST_N], all[LIT_N + DIST_N];
    uint16_t lc[LIT_N], dc[DIST_N], cc[19], rle[LIT_N + DIST_N];
    uint64_t dyn, fix, sto, extra = 0;
    int i, hlit, hdist, hclen, nrle;
    size_t raw = z->done - z->block_start, room;
    memset(lf, 0, sizeof lf);
    memset(df, 0, sizeof df);
    memset(cf, 0, sizeof cf);
    for (i = 0; i < z->nsym; i++) {
        unsigned d = z->sdist[i];
        if (!d)
            lf[z->sym[i]]++;
        else {
            int c = z->len_code[z->slen[i]], e = dist_code(z, d);
            lf[257 + c]++;
            df[e]++;
            extra += (uint64_t)LEN_EXTRA[c] + DIST_EXTRA[e];
        }
    }
    lf[256] = 1;
    huff_lengths(lf, LIT_N, 15, ll);
    huff_lengths(df, DIST_N, 15, dl);
    for (hlit = LIT_N; hlit > 257 && !ll[hlit - 1]; hlit--) {}
    for (hdist = DIST_N; hdist > 1 && !dl[hdist - 1]; hdist--) {}
    memcpy(all, ll, (size_t)hlit);
    memcpy(all + hlit, dl, (size_t)hdist);
    nrle = rle_lengths(all, hlit + hdist, rle, cf);
    huff_lengths(cf, 19, 7, cl);
    for (hclen = 19; hclen > 4 && !cl[CL_ORDER[hclen - 1]]; hclen--) {}
    /* sizes in bits */
    dyn = 3 + 5 + 5 + 4 + 3u * (uint64_t)hclen + extra;
    for (i = 0; i < nrle; i++) {
        int s = rle[i] >> 8;
        dyn += cl[s] + (s == 16 ? 2 : s == 17 ? 3 : s == 18 ? 7 : 0);
    }
    for (i = 0; i < LIT_N; i++) dyn += (uint64_t)lf[i] * ll[i];
    for (i = 0; i < DIST_N; i++) dyn += (uint64_t)df[i] * dl[i];
    for (i = 0; i < 288; i++) fl[i] = (uint8_t)(i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8);
    for (i = 0; i < DIST_N; i++) fd[i] = 5;
    fix = 3 + extra;
    for (i = 0; i < LIT_N; i++) fix += (uint64_t)lf[i] * fl[i];
    for (i = 0; i < DIST_N; i++) fix += (uint64_t)df[i] * 5u;
    sto = ((uint64_t)raw + 5u * (raw / 65535u + 1u)) * 8u + 8u;
    room = (size_t)((dyn < fix ? fix : dyn) / 8u) + raw + 5u * (raw / 65535u + 1u) + 64u;
    if (apress_buf_reserve(z->out, room)) return -1;
    z->w = z->out->p + z->out->n;
    if (raw > 0 && ((sto <= dyn && sto <= fix) || z->nsym == 0)) { /* level 0 collects no symbols */
        size_t p = z->block_start;
        do {
            size_t k = z->done - p > 65535u ? 65535u : z->done - p;
            int last = final && p + k == z->done;
            z_bits(z, (uint32_t)last, 1);
            z_bits(z, 0, 2);
            if (z->nbits) z_bits(z, 0, 8 - z->nbits);
            z_bits(z, (uint32_t)k & 0xFFFF, 16);
            z_bits(z, (uint32_t)~k & 0xFFFF, 16);
            memcpy(z->w, z->src + p, k);
            z->w += k;
            p += k;
        } while (p < z->done);
    } else if (fix <= dyn) {
        uint16_t flc[288], fdc[DIST_N];
        huff_codes(fl, 288, flc);
        huff_codes(fd, DIST_N, fdc);
        z_bits(z, (uint32_t)final, 1);
        z_bits(z, 1, 2);
        z_symbols(z, flc, fl, fdc, fd);
    } else {
        huff_codes(ll, LIT_N, lc);
        huff_codes(dl, DIST_N, dc);
        huff_codes(cl, 19, cc);
        z_bits(z, (uint32_t)final, 1);
        z_bits(z, 2, 2);
        z_bits(z, (uint32_t)(hlit - 257), 5);
        z_bits(z, (uint32_t)(hdist - 1), 5);
        z_bits(z, (uint32_t)(hclen - 4), 4);
        for (i = 0; i < hclen; i++) z_bits(z, cl[CL_ORDER[i]], 3);
        for (i = 0; i < nrle; i++) {
            int s = rle[i] >> 8, e = rle[i] & 0xFF;
            z_bits(z, cc[s], cl[s]);
            if (s == 16) z_bits(z, (uint32_t)e, 2);
            else if (s == 17) z_bits(z, (uint32_t)e, 3);
            else if (s == 18) z_bits(z, (uint32_t)e, 7);
        }
        z_symbols(z, lc, ll, dc, dl);
    }
    if (final && z->nbits) z_bits(z, 0, 8 - z->nbits);
    z->out->n = (size_t)(z->w - z->out->p);
    z->nsym = 0;
    z->block_start = z->done;
    return 0;
}

APRESS_COLD static int z_lit(zenc *z, unsigned c) {
    z->sym[z->nsym] = (uint16_t)c;
    z->sdist[z->nsym] = 0;
    z->nsym++;
    z->done++;
    return z->nsym >= ZSYMS ? z_block(z, 0) : 0;
}

APRESS_COLD static int z_match(zenc *z, unsigned len, unsigned dist) {
    z->sym[z->nsym] = 0;
    z->slen[z->nsym] = (uint16_t)len;
    z->sdist[z->nsym] = (uint16_t)dist;
    z->nsym++;
    z->done += len;
    return z->nsym >= ZSYMS ? z_block(z, 0) : 0;
}

#define HASH3(p) ((((uint32_t)(p)[0] << 10) ^ ((uint32_t)(p)[1] << 5) ^ (uint32_t)(p)[2]) & (HSIZE - 1u))

APRESS_COLD static void z_insert(zenc *z, size_t pos) {
    uint32_t h = HASH3(z->src + pos);
    z->prev[pos & WMASK] = z->head[h];
    z->head[h] = (uint32_t)pos + 1u;
}

/* the longest match for pos, starting from chain entry c (a position + 1) */
APRESS_COLD static unsigned z_longest(const zenc *z, size_t pos, uint32_t c, int chain, unsigned nice, unsigned *dist) {
    const uint8_t *s = z->src, *p = s + pos;
    unsigned best = 0, lim = z->n - pos > MAXM ? MAXM : (unsigned)(z->n - pos);
    size_t lowest = pos > WSIZE ? pos - WSIZE : 0;
    uint32_t last = (uint32_t)pos + 1u;
    if (nice > lim) nice = lim;
    while (c && chain-- > 0) {
        size_t cand = (size_t)c - 1u;
        const uint8_t *q;
        unsigned l;
        if (c >= last || cand < lowest) break; /* stale or out of the window */
        last = c;
        q = s + cand;
        if (q[best] == p[best] && q[0] == p[0] && q[1] == p[1]) {
            l = 2;
            while (l < lim && q[l] == p[l]) l++;
            if (l > best) {
                best = l;
                *dist = (unsigned)(pos - cand);
                if (l >= nice) break;
            }
        }
        c = z->prev[cand & WMASK];
    }
    return best >= MINM ? best : 0;
}

APRESS_COLD int apress_zlib_compress(const uint8_t *src, size_t n, int level, apress_buf *out) {
    zenc *z;
    size_t pos = 0;
    int i, rc = 0, chain, lazy;
    unsigned nice;
    uint32_t adler;
    uint8_t hdr[2];
    if (level < 0) level = APRESS_ZLIB_DEFAULT;
    if (level > 9) level = 9;
    if (n > 0x7FFFFFF0u) {
        out->err = 1;
        return -1;
    }
    hdr[0] = 0x78;
    hdr[1] = (uint8_t)(level == 0 ? 0x01 : level >= 9 ? 0xDA : level >= 6 ? 0x9C : 0x5E);
    apress_buf_put(out, hdr, 2);
    z = (zenc *)calloc(1, sizeof *z);
    if (!z) {
        out->err = 1;
        return -1;
    }
    z->src = src;
    z->n = n;
    z->out = out;
    z->head = (uint32_t *)calloc(HSIZE, sizeof(uint32_t));
    z->prev = (uint32_t *)calloc(WSIZE, sizeof(uint32_t));
    z->sym = (uint16_t *)malloc(ZSYMS * sizeof(uint16_t));
    z->sdist = (uint16_t *)malloc(ZSYMS * sizeof(uint16_t));
    z->slen = (uint16_t *)malloc(ZSYMS * sizeof(uint16_t));
    if (!z->head || !z->prev || !z->sym || !z->sdist || !z->slen) {
        rc = -1;
        goto done;
    }
    for (i = 0; i < 29; i++) {
        int l, top = i == 28 ? 258 : LEN_BASE[i] + (1 << LEN_EXTRA[i]) - 1;
        if (i == 27) top = 257;
        for (l = LEN_BASE[i]; l <= top && l <= MAXM; l++) z->len_code[l] = (uint8_t)i;
    }
    for (i = 0; i < 30; i++) {
        unsigned d, top = DIST_BASE[i] + (1u << DIST_EXTRA[i]) - 1u;
        for (d = DIST_BASE[i]; d <= top; d++) {
            if (d <= 512) z->dist_lo[d - 1] = (uint8_t)i;
            else z->dist_hi[(d - 1) >> 7] = (uint8_t)i;
        }
    }
    chain = level >= 9 ? 1024 : level >= 6 ? 48 : level >= 4 ? 16 : 6;
    nice = level >= 9 ? 258u : level >= 6 ? 128u : 32u;
    lazy = level >= 4 ? (level >= 9 ? 258 : 24) : 0;
    if (level == 0) {
        z->done = n;
        rc = z_block(z, 1); /* stored: the cheapest when nothing is matched */
        goto done;
    }
    if (!lazy) {
        while (pos < n && !rc) {
            unsigned len = 0, dist = 0;
            if (pos + MINM <= n) {
                uint32_t h = HASH3(src + pos), c = z->head[h];
                z->prev[pos & WMASK] = c;
                z->head[h] = (uint32_t)pos + 1u;
                if (c) len = z_longest(z, pos, c, chain, nice, &dist);
            }
            if (len) {
                size_t q, end = pos + len;
                rc = z_match(z, len, dist);
                if (len <= 16)
                    for (q = pos + 1; q < end && q + MINM <= n; q++) z_insert(z, q);
                pos = end;
            } else {
                rc = z_lit(z, src[pos]);
                pos++;
            }
        }
    } else {
        unsigned prev_len = 0, prev_dist = 0;
        int have = 0;
        while (pos < n && !rc) {
            unsigned len = 0, dist = 0;
            if (pos + MINM <= n) {
                uint32_t h = HASH3(src + pos), c = z->head[h];
                z->prev[pos & WMASK] = c;
                z->head[h] = (uint32_t)pos + 1u;
                if (c && (!have || prev_len < (unsigned)lazy)) len = z_longest(z, pos, c, chain, nice, &dist);
            }
            if (have && prev_len >= MINM && len <= prev_len) {
                size_t q, end = pos - 1 + prev_len;
                rc = z_match(z, prev_len, prev_dist);
                for (q = pos + 1; q < end && q + MINM <= n; q++) z_insert(z, q);
                pos = end;
                have = 0;
                prev_len = 0;
            } else {
                if (have) rc = z_lit(z, src[pos - 1]);
                have = 1;
                prev_len = len;
                prev_dist = dist;
                pos++;
            }
        }
        if (have && !rc) rc = z_lit(z, src[n - 1]);
    }
    if (!rc) rc = z_block(z, 1);
done:
    free(z->head);
    free(z->prev);
    free(z->sym);
    free(z->sdist);
    free(z->slen);
    free(z);
    if (rc) {
        out->err = 1;
        return -1;
    }
    adler = apress_adler32(1, src, n);
    apress_buf_u32(out, adler);
    return out->err ? -1 : 0;
}

/* ---------------------------------------------------------------- decompressor */

typedef struct zdec {
    const uint8_t *in;
    size_t n, pos;
    uint32_t bits;
    int nbits;
    apress_buf *out;
    size_t start, max_out;
    int bad;
} zdec;

typedef struct huff {
    short count[16];
    short symbol[288];
} huff;

APRESS_COLD static int d_bits(zdec *d, int need) {
    uint32_t v = d->bits;
    while (d->nbits < need) {
        if (d->pos >= d->n) {
            d->bad = 1;
            return 0;
        }
        v |= (uint32_t)d->in[d->pos++] << d->nbits;
        d->nbits += 8;
    }
    d->bits = v >> need;
    d->nbits -= need;
    return (int)(v & ((1u << need) - 1u));
}

APRESS_COLD static int d_decode(zdec *d, const huff *h) {
    int code = 0, first = 0, index = 0, len;
    for (len = 1; len < 16; len++) {
        int count;
        code |= d_bits(d, 1);
        if (d->bad) return -1;
        count = h->count[len];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    d->bad = 1;
    return -1;
}

/* builds a canonical decoding table; < 0: over-subscribed, > 0: incomplete, 0: complete */
APRESS_COLD static int d_construct(huff *h, const short *len, int n) {
    int i, left = 1;
    short offs[16];
    memset(h->count, 0, sizeof h->count);
    for (i = 0; i < n; i++) h->count[len[i]]++;
    if (h->count[0] == n) return 0;
    for (i = 1; i < 16; i++) {
        left <<= 1;
        left -= h->count[i];
        if (left < 0) return left;
    }
    offs[1] = 0;
    for (i = 1; i < 15; i++) offs[i + 1] = (short)(offs[i] + h->count[i]);
    for (i = 0; i < n; i++)
        if (len[i]) h->symbol[offs[len[i]]++] = (short)i;
    return left;
}

APRESS_COLD static int d_codes(zdec *d, const huff *lh, const huff *dh) {
    for (;;) {
        int sym = d_decode(d, lh);
        if (sym < 0) return -1;
        if (sym < 256) {
            if (d->out->n - d->start >= d->max_out) return -1;
            apress_buf_byte(d->out, sym);
            if (d->out->err) return -1;
        } else if (sym == 256) {
            return 0;
        } else {
            int len, dist, ds;
            size_t k;
            sym -= 257;
            if (sym >= 29) return -1;
            len = LEN_BASE[sym] + d_bits(d, LEN_EXTRA[sym]);
            ds = d_decode(d, dh);
            if (ds < 0 || ds >= 30) return -1;
            dist = DIST_BASE[ds] + d_bits(d, DIST_EXTRA[ds]);
            if (d->bad) return -1;
            if ((size_t)dist > d->out->n - d->start) return -1;
            if ((size_t)len > d->max_out - (d->out->n - d->start)) return -1;
            if (apress_buf_reserve(d->out, (size_t)len)) return -1;
            for (k = 0; k < (size_t)len; k++) {
                d->out->p[d->out->n] = d->out->p[d->out->n - (size_t)dist];
                d->out->n++;
            }
        }
    }
}

APRESS_COLD int apress_inflate(const uint8_t *src, size_t n, apress_buf *out, size_t max_out, size_t *used) {
    zdec d;
    int last;
    memset(&d, 0, sizeof d);
    d.in = src;
    d.n = n;
    d.out = out;
    d.start = out->n;
    d.max_out = max_out;
    do {
        int type;
        last = d_bits(&d, 1);
        type = d_bits(&d, 2);
        if (d.bad) return -1;
        if (type == 0) {
            size_t len, nlen;
            d.bits = 0;
            d.nbits = 0;
            if (d.n - d.pos < 4) return -1;
            len = (size_t)d.in[d.pos] | (size_t)d.in[d.pos + 1] << 8;
            nlen = (size_t)d.in[d.pos + 2] | (size_t)d.in[d.pos + 3] << 8;
            d.pos += 4;
            if (len != (~nlen & 0xFFFFu) || len > d.n - d.pos) return -1;
            if (len > max_out - (out->n - d.start)) return -1;
            apress_buf_put(out, d.in + d.pos, len);
            if (out->err) return -1;
            d.pos += len;
        } else if (type == 1) {
            huff lh, dh;
            short l[288];
            int i;
            for (i = 0; i < 288; i++) l[i] = (short)(i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8);
            d_construct(&lh, l, 288);
            for (i = 0; i < 30; i++) l[i] = 5;
            d_construct(&dh, l, 30);
            if (d_codes(&d, &lh, &dh)) return -1;
        } else if (type == 2) {
            huff lh, dh, ch;
            short l[320];
            int nlen, ndist, ncode, i, idx, err;
            nlen = d_bits(&d, 5) + 257;
            ndist = d_bits(&d, 5) + 1;
            ncode = d_bits(&d, 4) + 4;
            if (d.bad || nlen > 286 || ndist > 30) return -1;
            memset(l, 0, sizeof l);
            for (i = 0; i < ncode; i++) l[CL_ORDER[i]] = (short)d_bits(&d, 3);
            if (d.bad || d_construct(&ch, l, 19) != 0) return -1;
            idx = 0;
            while (idx < nlen + ndist) {
                int sym = d_decode(&d, &ch), rep, val = 0;
                if (sym < 0) return -1;
                if (sym < 16) {
                    l[idx++] = (short)sym;
                    continue;
                }
                if (sym == 16) {
                    if (idx == 0) return -1;
                    val = l[idx - 1];
                    rep = 3 + d_bits(&d, 2);
                } else if (sym == 17)
                    rep = 3 + d_bits(&d, 3);
                else
                    rep = 11 + d_bits(&d, 7);
                if (d.bad || idx + rep > nlen + ndist) return -1;
                while (rep--) l[idx++] = (short)val;
            }
            if (l[256] == 0) return -1;
            err = d_construct(&lh, l, nlen);
            if (err < 0 || (err > 0 && nlen - lh.count[0] != 1)) return -1;
            err = d_construct(&dh, l + nlen, ndist);
            if (err < 0 || (err > 0 && ndist - dh.count[0] != 1)) return -1;
            if (d_codes(&d, &lh, &dh)) return -1;
        } else {
            return -1;
        }
        if (d.bad) return -1;
    } while (!last);
    if (used) *used = d.pos;
    return 0;
}

APRESS_COLD int apress_zlib_decompress(const uint8_t *src, size_t n, apress_buf *out, size_t max_out) {
    size_t used = 0, start = out->n;
    uint32_t want;
    if (n < 6 || (src[0] & 0x0F) != 8 || (src[0] >> 4) > 7 || ((src[0] << 8) | src[1]) % 31 != 0 || (src[1] & 0x20)) return -1;
    if (apress_inflate(src + 2, n - 2, out, max_out, &used)) return -1;
    if (n - 2 - used < 4) return -1;
    want = (uint32_t)src[2 + used] << 24 | (uint32_t)src[3 + used] << 16 | (uint32_t)src[4 + used] << 8 | src[5 + used];
    return apress_adler32(1, out->n > start ? out->p + start : src, out->n - start) == want ? 0 : -1; /* p is NULL when empty */
}

/* ---------------------------------------------------------------- PNG */

APRESS_COLD static void png_chunk(apress_buf *out, const char *type, const uint8_t *data, size_t n) {
    uint32_t crc;
    apress_buf_u32(out, (uint32_t)n);
    apress_buf_put(out, type, 4);
    apress_buf_put(out, data, n);
    crc = apress_crc32(0, (const uint8_t *)type, 4);
    crc = apress_crc32(crc, data, n);
    apress_buf_u32(out, crc);
}

APRESS_COLD static int paeth(int a, int b, int c) {
    int p = a + b - c, pa = p > a ? p - a : a - p, pb = p > b ? p - b : b - p, pc = p > c ? p - c : c - p;
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

APRESS_COLD int apress_png_encode(const uint8_t *rgba, int w, int h, int stride, int alpha, apress_buf *out) {
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    uint8_t ihdr[13], *raw, *cur, *prev, *best;
    size_t rowb, x;
    int y, ch = alpha ? 4 : 3, f;
    apress_buf z;
    if (!rgba || w <= 0 || h <= 0 || w > 65535 || h > 65535 || stride < w * 4) return -1;
    rowb = (size_t)w * (size_t)ch;
    raw = (uint8_t *)malloc((rowb + 1) * (size_t)h + rowb * 3);
    if (!raw) return -1;
    cur = raw + (rowb + 1) * (size_t)h;
    prev = cur + rowb;
    best = prev + rowb;
    memset(prev, 0, rowb);
    for (y = 0; y < h; y++) {
        const uint8_t *src = rgba + (size_t)y * (size_t)stride;
        uint8_t *dst = raw + (size_t)y * (rowb + 1);
        unsigned long bestsum = (unsigned long)-1;
        int bestf = 0;
        for (x = 0; x < (size_t)w; x++) {
            cur[x * ch] = src[x * 4];
            cur[x * ch + 1] = src[x * 4 + 1];
            cur[x * ch + 2] = src[x * 4 + 2];
            if (alpha) cur[x * ch + 3] = src[x * 4 + 3];
        }
        for (f = 0; f < 5; f++) {
            unsigned long sum = 0;
            uint8_t *o = f == 0 ? best : dst + 1;
            for (x = 0; x < rowb; x++) {
                int a = x >= (size_t)ch ? cur[x - ch] : 0, b = prev[x], c = x >= (size_t)ch ? prev[x - ch] : 0, v;
                switch (f) {
                case 0: v = cur[x]; break;
                case 1: v = cur[x] - a; break;
                case 2: v = cur[x] - b; break;
                case 3: v = cur[x] - ((a + b) >> 1); break;
                default: v = cur[x] - paeth(a, b, c); break;
                }
                o[x] = (uint8_t)v;
                sum += (uint8_t)v < 128 ? (uint8_t)v : 256u - (uint8_t)v;
            }
            if (sum < bestsum) {
                bestsum = sum;
                bestf = f;
                if (f) memcpy(best, o, rowb);
            }
        }
        dst[0] = (uint8_t)bestf;
        memcpy(dst + 1, best, rowb);
        memcpy(prev, cur, rowb);
    }
    memset(&z, 0, sizeof z);
    if (apress_zlib_compress(raw, (rowb + 1) * (size_t)h, APRESS_ZLIB_DEFAULT, &z)) {
        free(raw);
        apress_buf_free(&z);
        return -1;
    }
    free(raw);
    apress_buf_put(out, sig, 8);
    ihdr[0] = (uint8_t)(w >> 24);
    ihdr[1] = (uint8_t)(w >> 16);
    ihdr[2] = (uint8_t)(w >> 8);
    ihdr[3] = (uint8_t)w;
    ihdr[4] = (uint8_t)(h >> 24);
    ihdr[5] = (uint8_t)(h >> 16);
    ihdr[6] = (uint8_t)(h >> 8);
    ihdr[7] = (uint8_t)h;
    ihdr[8] = 8;
    ihdr[9] = (uint8_t)(alpha ? 6 : 2);
    ihdr[10] = ihdr[11] = ihdr[12] = 0;
    png_chunk(out, "IHDR", ihdr, 13);
    png_chunk(out, "IDAT", z.p, z.n);
    png_chunk(out, "IEND", NULL, 0);
    apress_buf_free(&z);
    return out->err ? -1 : 0;
}

APRESS_COLD static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

APRESS_COLD uint8_t *apress_png_decode(const uint8_t *data, size_t n, int *pw, int *ph, size_t max_pixels) {
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    uint32_t w = 0, h = 0;
    int depth = 0, ctype = -1, ch, have_ihdr = 0, ntrns = 0, npal = 0, y, x;
    uint8_t pal[256 * 3], trns[256];
    size_t p = 8, rowb, bpp, need;
    apress_buf idat, raw;
    uint8_t *rgba = NULL, *prev;
    if (!data || n < 8 || memcmp(data, sig, 8)) return NULL;
    memset(&idat, 0, sizeof idat);
    memset(&raw, 0, sizeof raw);
    memset(trns, 255, sizeof trns);
    while (p + 12 <= n) {
        uint32_t len = rd32(data + p);
        const uint8_t *type = data + p + 4, *body = data + p + 8;
        if (len > n - p - 12) goto fail;
        if (!memcmp(type, "IHDR", 4)) {
            if (len != 13) goto fail;
            w = rd32(body);
            h = rd32(body + 4);
            depth = body[8];
            ctype = body[9];
            if (body[10] || body[11] || body[12]) goto fail; /* compression, filter, no interlace */
            have_ihdr = 1;
        } else if (!memcmp(type, "PLTE", 4)) {
            if (len % 3 || len > 768) goto fail;
            npal = (int)(len / 3);
            memcpy(pal, body, len);
        } else if (!memcmp(type, "tRNS", 4)) {
            if (len <= 256) {
                ntrns = (int)len;
                memcpy(trns, body, len);
            }
        } else if (!memcmp(type, "IDAT", 4)) {
            apress_buf_put(&idat, body, len);
        } else if (!memcmp(type, "IEND", 4)) {
            break;
        }
        p += 12 + (size_t)len;
    }
    if (!have_ihdr || !w || !h || w > 32768 || h > 32768 || (size_t)w * h > max_pixels || idat.err) goto fail;
    switch (ctype) {
    case 0: ch = 1; break;
    case 2: ch = 3; break;
    case 3: ch = 1; break;
    case 4: ch = 2; break;
    case 6: ch = 4; break;
    default: goto fail;
    }
    if (!(depth == 1 || depth == 2 || depth == 4 || depth == 8 || depth == 16)) goto fail;
    if ((ctype == 2 || ctype == 4 || ctype == 6) && depth < 8) goto fail;
    if (ctype == 3 && (depth > 8 || npal == 0)) goto fail;
    rowb = ((size_t)w * (size_t)ch * (size_t)depth + 7) / 8;
    bpp = ((size_t)ch * (size_t)depth + 7) / 8;
    need = (rowb + 1) * h;
    if (apress_zlib_decompress(idat.p, idat.n, &raw, need) || raw.n != need) goto fail;
    rgba = (uint8_t *)malloc((size_t)w * h * 4 + rowb);
    if (!rgba) goto fail;
    prev = rgba + (size_t)w * h * 4;
    memset(prev, 0, rowb);
    for (y = 0; y < (int)h; y++) {
        uint8_t *line = raw.p + (size_t)y * (rowb + 1), *cur = line + 1, f = line[0];
        size_t i;
        for (i = 0; i < rowb; i++) {
            int a = i >= bpp ? cur[i - bpp] : 0, b = prev[i], c = i >= bpp ? prev[i - bpp] : 0;
            switch (f) {
            case 0: break;
            case 1: cur[i] = (uint8_t)(cur[i] + a); break;
            case 2: cur[i] = (uint8_t)(cur[i] + b); break;
            case 3: cur[i] = (uint8_t)(cur[i] + ((a + b) >> 1)); break;
            case 4: cur[i] = (uint8_t)(cur[i] + paeth(a, b, c)); break;
            default: goto fail;
            }
        }
        memcpy(prev, cur, rowb);
        for (x = 0; x < (int)w; x++) {
            uint8_t *o = rgba + ((size_t)y * w + (size_t)x) * 4;
            unsigned v[4] = {0, 0, 0, 255};
            int k;
            for (k = 0; k < ch; k++) {
                size_t bit = ((size_t)x * (size_t)ch + (size_t)k) * (size_t)depth;
                unsigned s;
                if (depth == 16) s = cur[bit / 8];
                else if (depth == 8) s = cur[bit / 8];
                else {
                    s = (cur[bit / 8] >> (8 - depth - (int)(bit % 8))) & ((1u << depth) - 1u);
                    if (ctype != 3) s = s * 255u / ((1u << depth) - 1u);
                }
                v[k] = s;
            }
            if (ctype == 3) {
                unsigned idx = v[0];
                if ((int)idx >= npal) idx = 0;
                o[0] = pal[idx * 3];
                o[1] = pal[idx * 3 + 1];
                o[2] = pal[idx * 3 + 2];
                o[3] = (int)idx < ntrns ? trns[idx] : 255;
            } else if (ch <= 2) {
                o[0] = o[1] = o[2] = (uint8_t)v[0];
                o[3] = (uint8_t)(ch == 2 ? v[1] : 255);
                if (ch == 1 && ntrns >= 2 && depth == 8 && v[0] == trns[1]) o[3] = 0;
            } else {
                o[0] = (uint8_t)v[0];
                o[1] = (uint8_t)v[1];
                o[2] = (uint8_t)v[2];
                o[3] = (uint8_t)(ch == 4 ? v[3] : 255);
            }
        }
    }
    apress_buf_free(&idat);
    apress_buf_free(&raw);
    *pw = (int)w;
    *ph = (int)h;
    return rgba;
fail:
    free(rgba);
    apress_buf_free(&idat);
    apress_buf_free(&raw);
    return NULL;
}

/* ---------------------------------------------------------------- JPEG */

APRESS_COLD int apress_jpeg_info(const uint8_t *data, size_t n, int *w, int *h, int *comps, int *adobe) {
    size_t p = 2;
    *adobe = 0;
    if (!data || n < 4 || data[0] != 0xFF || data[1] != 0xD8) return -1;
    while (p + 4 <= n) {
        int m;
        size_t len;
        if (data[p] != 0xFF) return -1;
        while (p < n && data[p] == 0xFF) p++;
        if (p >= n) return -1;
        m = data[p++];
        if (m == 0xD8 || (m >= 0xD0 && m <= 0xD7) || m == 0x01) continue;
        if (m == 0xD9 || m == 0xDA) return -1; /* the image before its frame header */
        if (p + 2 > n) return -1;
        len = (size_t)data[p] << 8 | data[p + 1];
        if (len < 2 || len > n - p) return -1;
        if (m == 0xEE && len >= 7 && !memcmp(data + p + 2, "Adobe", 5)) *adobe = 1;
        if (m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) {
            if (len < 8 || data[p + 2] != 8) return -1;
            *h = data[p + 3] << 8 | data[p + 4];
            *w = data[p + 5] << 8 | data[p + 6];
            *comps = data[p + 7];
            if (*w <= 0 || *h <= 0 || !(*comps == 1 || *comps == 3 || *comps == 4)) return -1;
            return 0;
        }
        p += len;
    }
    return -1;
}

#undef HASH3
