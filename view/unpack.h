/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Unpacks a zlib stream (RFC 1950, 1951) of known size: libz is not among the libraries a mod may use. Nothing is read or written
 * outside the two buffers, whatever the stream says. test/boot_anim_test.c */
#ifndef OFDM_UNPACK_H
#define OFDM_UNPACK_H
#include <stdint.h>
#include <string.h>
#include <stddef.h>

#define UP_FAST 10
typedef struct {
    uint16_t fast[1 << UP_FAST];        /* symbol << 4 | length; 0: a longer code, or none */
    uint16_t count[16], sym[288];
} up_huff_t;
typedef struct { const uint8_t *in; size_t n, at; uint64_t bits; int have, over; } up_bits_t;

static inline void up_fill(up_bits_t *b) {
    while (b->have <= 56) {
        if (b->at < b->n) b->bits |= (uint64_t)b->in[b->at++] << b->have;
        else if (++b->over > 16) return;        /* past the end: noughts, and not for long */
        b->have += 8;
    }
}
static inline unsigned up_take(up_bits_t *b, int n) {   /* after up_fill */
    const unsigned v = (unsigned)(b->bits & ((1u << n) - 1u));
    b->bits >>= n; b->have -= n;
    return v;
}

/* 0, or -1: more codes than there is room for */
static inline int up_table(up_huff_t *h, const uint8_t *len, int n) {
    uint16_t at[16], code[16];
    memset(h, 0, sizeof *h);
    for (int i = 0; i < n; i++) h->count[len[i]]++;
    h->count[0] = 0;
    int left = 1, c = 0;
    at[0] = at[1] = 0;
    for (int l = 1; l < 16; l++) {
        left = 2 * left - h->count[l];
        if (left < 0) return -1;
        c = (c + h->count[l - 1]) << 1;
        code[l] = (uint16_t)c;
        if (l < 15) at[l + 1] = (uint16_t)(at[l] + h->count[l]);
    }
    for (int i = 0; i < n; i++) {
        const int l = len[i];
        if (!l) continue;
        h->sym[at[l]++] = (uint16_t)i;
        unsigned v = code[l]++, r = 0;
        if (l > UP_FAST) continue;
        for (int k = 0; k < l; k++) r |= (v >> k & 1u) << (l - 1 - k);
        for (; r < 1u << UP_FAST; r += 1u << l) h->fast[r] = (uint16_t)(i << 4 | l);
    }
    return 0;
}

static inline int up_symbol(up_bits_t *b, const up_huff_t *h) {     /* -1: no such code */
    const unsigned f = h->fast[b->bits & ((1u << UP_FAST) - 1u)];
    if (f) { b->bits >>= f & 15u; b->have -= (int)(f & 15u); return (int)(f >> 4); }
    int code = 0, first = 0, index = 0;
    for (int l = 1; l < 16; l++) {
        code |= (int)(b->bits >> (l - 1) & 1u);
        const int n = h->count[l];
        if (code - n < first) { b->bits >>= l; b->have -= l; return h->sym[index + (code - first)]; }
        index += n; first = (first + n) << 1; code <<= 1;
    }
    return -1;
}

/* 0: `out` is full to the last byte, and the stream ends there */
static inline int up_zlib(uint8_t *out, size_t size, const uint8_t *in, size_t n) {
    static const uint16_t LB[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
    static const uint8_t LX[29] = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
    static const uint16_t DB[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
    static const uint8_t DX[30] = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };
    static const uint8_t ORDER[19] = { 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 };
    if (n < 6 || (in[0] & 15) != 8 || (in[0] * 256u + in[1]) % 31u || (in[1] & 32)) return -1;
    up_bits_t b = { .in = in + 2, .n = n - 6 };         /* (the last four bytes are its checksum) */
    up_huff_t lit, dist;
    uint8_t len[320];
    size_t o = 0;
    for (int last = 0; !last;) {
        up_fill(&b);
        last = (int)up_take(&b, 1);
        const unsigned kind = up_take(&b, 2);
        if (b.over > 8 || kind == 3) return -1;
        if (kind == 0) {
            up_take(&b, b.have & 7);
            const unsigned l = up_take(&b, 16);
            up_fill(&b);
            if ((up_take(&b, 16) ^ l) != 0xffffu || l > size - o) return -1;
            for (unsigned i = 0; i < l; i++) { if (b.have < 8) up_fill(&b); if (b.over > 8) return -1; out[o++] = (uint8_t)up_take(&b, 8); }
            continue;
        }
        if (kind == 1) {
            memset(len, 8, 144); memset(len + 144, 9, 112); memset(len + 256, 7, 24); memset(len + 280, 8, 8);
            up_table(&lit, len, 288);
            memset(len, 5, 30);
            up_table(&dist, len, 30);
        } else {
            const int nl = (int)up_take(&b, 5) + 257, nd = (int)up_take(&b, 5) + 1, nc = (int)up_take(&b, 4) + 4;
            if (nl > 286 || nd > 30) return -1;
            memset(len, 0, 19);
            for (int i = 0; i < nc; i++) { up_fill(&b); len[ORDER[i]] = (uint8_t)up_take(&b, 3); }
            if (up_table(&dist, len, 19) < 0) return -1;
            for (int i = 0; i < nl + nd;) {
                up_fill(&b);
                const int s = up_symbol(&b, &dist);
                if (s < 0 || b.over > 8) return -1;
                if (s < 16) { len[i++] = (uint8_t)s; continue; }
                if (s == 16 && !i) return -1;
                const uint8_t v = s == 16 ? len[i - 1] : 0;
                int times = s == 16 ? 3 + (int)up_take(&b, 2) : s == 17 ? 3 + (int)up_take(&b, 3) : 11 + (int)up_take(&b, 7);
                if (i + times > nl + nd) return -1;
                while (times--) len[i++] = v;
            }
            if (up_table(&lit, len, nl) < 0 || up_table(&dist, len + nl, nd) < 0) return -1;
        }
        for (;;) {
            up_fill(&b);                                /* 57 bits or more: a length, a distance and what belongs to them take 48 */
            const int s = up_symbol(&b, &lit);
            if (s < 0 || b.over > 8) return -1;
            if (s < 256) { if (o >= size) return -1; out[o++] = (uint8_t)s; continue; }
            if (s == 256) break;
            if (s > 285) return -1;
            size_t l = LB[s - 257] + up_take(&b, LX[s - 257]);
            const int ds = up_symbol(&b, &dist);
            if (ds < 0 || ds > 29) return -1;
            const size_t d = DB[ds] + up_take(&b, DX[ds]);
            if (d > o || l > size - o) return -1;
            uint8_t *to = out + o;
            const uint8_t *from = to - d;
            o += l;
            if (d == 1) memset(to, *from, l);
            else if (d >= l) memcpy(to, from, l);
            else while (l--) *to++ = *from++;
        }
    }
    return o == size && b.over * 8 <= b.have ? 0 : -1;
}
#endif
