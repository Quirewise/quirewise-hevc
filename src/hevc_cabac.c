/* HEVC CABAC arithmetic decoder and encoder (ITU-T H.265 clause 9.3).
 *
 * The state transition and LPS range tables are the constants of H.265
 * Tables 9-44/9-45/9-46. The decoder follows the standard 9-bit range /
 * 16-bit value engine. The encoder is an independent implementation of the
 * same arithmetic model using a 48-bit interval with E1/E2/E3 scaling
 * (Witten-Neal-Cleary style); it is not derived from any external coder.
 */
#include "hevc_internal.h"

#include <string.h>


static const uint8_t qwhevc_lps[64][4] = {
    { 128, 176, 208, 240}, { 128, 167, 197, 227}, { 128, 158, 187, 216},
    { 123, 150, 178, 205}, { 116, 142, 169, 195}, { 111, 135, 160, 185},
    { 105, 128, 152, 175}, { 100, 122, 144, 166}, {  95, 116, 137, 158},
    {  90, 110, 130, 150}, {  85, 104, 123, 142}, {  81,  99, 117, 135},
    {  77,  94, 111, 128}, {  73,  89, 105, 122}, {  69,  85, 100, 116},
    {  66,  80,  95, 110}, {  62,  76,  90, 104}, {  59,  72,  86,  99},
    {  56,  69,  81,  94}, {  53,  65,  77,  89}, {  51,  62,  73,  85},
    {  48,  59,  69,  80}, {  46,  56,  66,  76}, {  43,  53,  63,  72},
    {  41,  50,  59,  69}, {  39,  48,  56,  65}, {  37,  45,  54,  62},
    {  35,  43,  51,  59}, {  33,  41,  48,  56}, {  32,  39,  46,  53},
    {  30,  37,  43,  50}, {  29,  35,  41,  48}, {  27,  33,  39,  45},
    {  26,  31,  37,  43}, {  24,  30,  35,  41}, {  23,  28,  33,  39},
    {  22,  27,  32,  37}, {  21,  26,  30,  35}, {  20,  24,  29,  33},
    {  19,  23,  27,  31}, {  18,  22,  26,  30}, {  17,  21,  25,  28},
    {  16,  20,  23,  27}, {  15,  19,  22,  25}, {  14,  18,  21,  24},
    {  14,  17,  20,  23}, {  13,  16,  19,  22}, {  12,  15,  18,  21},
    {  12,  14,  17,  20}, {  11,  14,  16,  19}, {  11,  13,  15,  18},
    {  10,  12,  15,  17}, {  10,  12,  14,  16}, {   9,  11,  13,  15},
    {   9,  11,  12,  14}, {   8,  10,  12,  14}, {   8,   9,  11,  13},
    {   7,   9,  11,  12}, {   7,   9,  10,  12}, {   7,   8,  10,  11},
    {   6,   8,   9,  11}, {   6,   7,   9,  10}, {   6,   7,   8,   9},
    {   2,   2,   2,   2}
};
static const uint8_t qwhevc_next_mps[64] = {
    1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16,
    17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32,
    33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48,
    49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 62, 63
};
static const uint8_t qwhevc_next_lps[64] = {
    0, 0, 1, 2, 2, 4, 4, 5, 6, 7, 8, 9, 9, 11, 11, 12,
    13, 13, 15, 15, 16, 16, 18, 18, 19, 19, 21, 21, 22, 22, 23, 24,
    24, 25, 26, 26, 27, 27, 28, 29, 29, 30, 30, 30, 31, 32, 32, 33,
    33, 33, 34, 34, 35, 35, 35, 36, 36, 36, 37, 37, 37, 38, 38, 63
};

/* ---------------- decoder ---------------- */

void qwhevc_cabac_init(QwHevcCabac *c, const uint8_t *data, size_t size)
{
    memset(c, 0, sizeof(*c));
    c->data = data;
    c->size = data ? size : 0;
    c->range = 510;
    c->bits_needed = 8;
    if (c->pos < c->size) {
        c->value = (uint32_t)c->data[c->pos++] << 8;
        c->bits_needed -= 8;
    } else {
        c->error = 1;
        c->eof = 1;
    }
    if (c->pos < c->size) {
        c->value |= c->data[c->pos++];
        c->bits_needed -= 8;
    } else {
        c->error = 1;
        c->eof = 1;
    }
}

static int clip3(int lo, int hi, int v)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

void qwhevc_cabac_init_ctx(uint8_t *ctx, int init_value, int slice_qp)
{
    int slope_idx = init_value >> 4;
    int inter_idx = init_value & 0xF;
    int m = slope_idx * 5 - 45;
    int n = (inter_idx << 3) - 16;
    int pre = clip3(1, 126, ((m * clip3(0, 51, slice_qp)) >> 4) + n);
    int mps = pre > 63;
    int state = mps ? pre - 64 : 63 - pre;
    if (state > 62) state = 62;
    *ctx = (uint8_t)((state << 1) | mps);
}

static void cabac_refill(QwHevcCabac *c)
{
    c->bits_needed++;
    if (c->bits_needed == 0) {
        c->bits_needed = -8;
        if (c->pos < c->size) {
            c->value |= c->data[c->pos++];
        } else {
            c->error = 1;
            c->eof = 1;
        }
    }
}

int qwhevc_cabac_bin(QwHevcCabac *c, uint8_t *ctx)
{
    uint32_t state;
    uint32_t mps;
    uint32_t lps;
    uint32_t scaled;
    int bit;
    if (!c || !ctx) return 0;
    state = (uint32_t)(*ctx >> 1);
    mps = (uint32_t)(*ctx & 1u);
    if (!c->data || c->size == 0 || state > 63) {
        c->error = 1;
        return 0;
    }
    lps = qwhevc_lps[state][(c->range >> 6) & 3u];
    c->range -= lps;
    scaled = c->range << 7;
    if (c->value < scaled) {
        bit = (int)mps;
        *ctx = (uint8_t)((qwhevc_next_mps[state] << 1) | mps);
        if (scaled < (256u << 7)) {
            c->range = scaled >> 6;
            c->value <<= 1;
            cabac_refill(c);
        }
    } else {
        unsigned k = 0;
        c->value -= scaled;
        bit = (int)(mps ^ 1u);
        if (state == 0) mps ^= 1u;
        *ctx = (uint8_t)((qwhevc_next_lps[state] << 1) | mps);
        while ((lps << k) < 256) ++k;
        c->range = lps << k;
        c->value <<= k;
        c->bits_needed += (int)k;
        if (c->bits_needed >= 0) {
            if (c->pos < c->size) {
                c->value |= (uint32_t)c->data[c->pos++] << c->bits_needed;
            } else {
                c->error = 1;
                c->eof = 1;
            }
            c->bits_needed -= 8;
        }
    }
    return bit;
}

int qwhevc_cabac_bypass(QwHevcCabac *c)
{
    uint32_t scaled;
    if (!c) return 0;
    c->value <<= 1;
    cabac_refill(c);
    scaled = c->range << 7;
    if (c->value >= scaled) {
        c->value -= scaled;
        return 1;
    }
    return 0;
}

int qwhevc_cabac_term(QwHevcCabac *c)
{
    uint32_t scaled;
    if (!c) return 0;
    c->range -= 2;
    scaled = c->range << 7;
    if (c->value >= scaled) {
        return 1;
    }
    if (scaled < (256u << 7)) {
        c->range = scaled >> 6;
        c->value *= 2;
        cabac_refill(c);
    }
    return 0;
}

/* Fixed-length bypass: equivalent to n equiprobable bypass bins, decoded one
 * bit at a time so the value register is always refilled correctly. */
int qwhevc_cabac_fl_bypass(QwHevcCabac *c, int n)
{
    int v = 0;
    int i;
    if (!c || n < 0 || n > 32) {
        if (c) c->error = 1;
        return 0;
    }
    for (i = 0; i < n; ++i) v = (v << 1) | qwhevc_cabac_bypass(c);
    return v;
}

/* ---------------- encoder ---------------- */

#define QWHEVC_ENC_BITS 48
#define QWHEVC_ENC_HALF (1ULL << (QWHEVC_ENC_BITS - 1))
#define QWHEVC_ENC_Q (1ULL << (QWHEVC_ENC_BITS - 2))
#define QWHEVC_ENC_3Q (3ULL * QWHEVC_ENC_Q)

static void enc_put_bit(QwHevcCabacEnc *e, unsigned bit)
{
    if (e->error) return;
    e->bit_buf = (e->bit_buf << 1) | (bit & 1u);
    e->bit_count++;
    if (e->bit_count == 8) {
        if (!qwhevc_buf_push(e->out, (uint8_t)e->bit_buf)) e->error = 1;
        e->bit_buf = 0;
        e->bit_count = 0;
    }
}

static void enc_emit_with_pending(QwHevcCabacEnc *e, unsigned bit)
{
    int i;
    enc_put_bit(e, bit);
    for (i = 0; i < e->pending; ++i) enc_put_bit(e, bit ^ 1u);
    e->pending = 0;
}

static void enc_renorm(QwHevcCabacEnc *e)
{
    for (;;) {
        if (e->high < QWHEVC_ENC_HALF) {
            enc_emit_with_pending(e, 0);
            e->low = e->low << 1;
            e->high = (e->high << 1) | 1u;
        } else if (e->low >= QWHEVC_ENC_HALF) {
            enc_emit_with_pending(e, 1);
            e->low = (e->low - QWHEVC_ENC_HALF) << 1;
            e->high = ((e->high - QWHEVC_ENC_HALF) << 1) | 1u;
        } else if (e->low >= QWHEVC_ENC_Q && e->high < QWHEVC_ENC_3Q) {
            e->pending++;
            e->low = (e->low - QWHEVC_ENC_Q) << 1;
            e->high = ((e->high - QWHEVC_ENC_Q) << 1) | 1u;
        } else {
            break;
        }
        if (e->low > e->high) {
            e->error = 1;
            break;
        }
    }
}

void qwhevc_cabac_enc_init(QwHevcCabacEnc *e, QwHevcBuf *out)
{
    memset(e, 0, sizeof(*e));
    e->out = out;
    e->low = 0;
    e->high = (510ULL << (QWHEVC_ENC_BITS - 9)) - 1ULL;
    e->range = 510;
    e->pending = 0;
    e->bit_buf = 0;
    e->bit_count = 0;
    e->error = 0;
}

void qwhevc_cabac_enc_bin(QwHevcCabacEnc *e, uint8_t *ctx, int bin)
{
    uint32_t state;
    uint32_t mps;
    uint32_t lps;
    uint32_t rmps;
    uint64_t width;
    uint64_t prod;
    uint64_t split;
    if (!e || !ctx || e->error) return;
    state = (uint32_t)(*ctx >> 1);
    mps = (uint32_t)(*ctx & 1u);
    if (state > 63) {
        e->error = 1;
        return;
    }
    lps = qwhevc_lps[state][(e->range >> 6) & 3u];
    rmps = e->range - lps;
    width = e->high - e->low + 1u;
    prod = width * (uint64_t)rmps;
    split = e->low + prod / e->range;
    if ((bin ? 1 : 0) == (int)mps) {
        if (split == 0) {
            e->error = 1;
            return;
        }
        e->high = split - 1u;
        e->range = rmps;
        *ctx = (uint8_t)((qwhevc_next_mps[state] << 1) | mps);
    } else {
        uint64_t rem = prod % e->range;
        e->low = split + (rem ? 1u : 0u);
        e->range = lps;
        if (state == 0) mps ^= 1u;
        *ctx = (uint8_t)((qwhevc_next_lps[state] << 1) | mps);
    }
    while (e->range < 256) e->range <<= 1;
    enc_renorm(e);
}

void qwhevc_cabac_enc_bypass(QwHevcCabacEnc *e, int bin)
{
    uint64_t width;
    uint64_t half;
    if (!e || e->error) return;
    width = e->high - e->low + 1u;
    half = width >> 1;
    if ((width & 1u) == 0) {
        if (bin) e->low += half;
        else e->high = e->low + half - 1u;
    } else {
        if (bin) e->low += half + 1u;
        else e->high = e->low + half;
    }
    enc_renorm(e);
}

void qwhevc_cabac_enc_term(QwHevcCabacEnc *e, int bin)
{
    uint32_t rnew;
    uint64_t width;
    uint64_t prod;
    uint64_t split;
    uint64_t rem;
    if (!e || e->error || e->range <= 2) {
        if (e) e->error = 1;
        return;
    }
    rnew = e->range - 2;
    width = e->high - e->low + 1u;
    prod = width * (uint64_t)rnew;
    split = e->low + prod / e->range;
    rem = prod % e->range;
    if (bin) {
        e->low = split + (rem ? 1u : 0u);
        e->range = rnew;
    } else {
        if (split == 0) {
            e->error = 1;
            return;
        }
        e->high = split - 1u;
        e->range = rnew;
        if (e->range < 256) e->range <<= 1;
    }
    enc_renorm(e);
}

void qwhevc_cabac_enc_fl_bypass(QwHevcCabacEnc *e, int value, int n)
{
    int i;
    if (!e || n < 0 || n > 32) {
        if (e) e->error = 1;
        return;
    }
    for (i = n - 1; i >= 0; --i) qwhevc_cabac_enc_bypass(e, (value >> i) & 1);
}

QwHevcStatus qwhevc_cabac_enc_finish(QwHevcCabacEnc *e)
{
    if (!e) return QWHEVC_ERR_INVALID_ARGUMENT;
    if (e->error) return QWHEVC_ERR_INTERNAL;
    /* WNC-style termination: one final bit (plus pending complement bits)
     * selects a point inside the current interval; the remaining low bits
     * are zero. */
    e->pending++;
    if (e->low < QWHEVC_ENC_Q) enc_emit_with_pending(e, 0);
    else enc_emit_with_pending(e, 1);
    /* Flush the partial byte with zero bits and append the RBSP stop bit in
     * the byte that follows. */
    while (e->bit_count != 0 && e->bit_count < 8) enc_put_bit(e, 0);
    enc_put_bit(e, 1);
    while (e->bit_count != 0 && e->bit_count < 8) enc_put_bit(e, 0);
    if (e->error) return QWHEVC_ERR_RESOURCE;
    return QWHEVC_OK;
}
