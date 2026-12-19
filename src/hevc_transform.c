/* HEVC transform, inverse transform, quantisation and dequantisation.
 *
 * The inverse path matches the reconstructed reference implementation
 * migrated from quirewise-image: scaled integer basis, dequantisation with
 * the standard 8-bit level scale {40,45,51,57,64,72}, two-stage IDCT with
 * shifts 7 and 12 (8-bit), DST for 4x4 luma intra transform blocks.
 *
 * The forward path computes the same scaled 2D DCT in the inverse basis
 * domain (B * residual * B^T) and divides by the dequantisation gain, so a
 * level produced by qwhevc_quantize_coeff() reconstructs through
 * qwhevc_dequant_level() with the standard step size (about 2^((QP-4)/6)).
 */
#include "hevc_internal.h"

#include <string.h>

static const int32_t qw_level_scale[6] = { 40, 45, 51, 57, 64, 72 };

int qwhevc_dequant_level(int level, int qp, int log2_size)
{
    int per = qp / 6;
    int rem = qp % 6;
    /* Matches the migrated reference dequantisation: right_shift =
     * 6 - (transform_shift + qp/6) with transform_shift = 15 - 8 - log2. */
    int right_shift = log2_size - 1 - per;
    int64_t v = (int64_t)level * qw_level_scale[rem];
    if (right_shift > 0) {
        v = (v + ((int64_t)1 << (right_shift - 1))) >> right_shift;
    } else if (right_shift < 0) {
        v <<= -right_shift;
    }
    if (v < -32768) v = -32768;
    if (v > 32767) v = 32767;
    return (int)v;
}

void qwhevc_dequant_block(const int16_t *values, const uint16_t *positions,
                          int n, int qp, int log2_size, int32_t *coeff)
{
    int i;
    int count = 1 << (2 * log2_size);
    memset(coeff, 0, sizeof(int32_t) * (size_t)count);
    for (i = 0; i < n; ++i) {
        if (positions[i] < (uint16_t)count)
            coeff[positions[i]] = qwhevc_dequant_level(values[i], qp, log2_size);
    }
}

/* ---------------- inverse transform ---------------- */

static void idct_1d(const int32_t *src, int32_t *dst, int n, int use_dst)
{
    int k, i;
    int32_t out[32];
    const int8_t (*basis)[32] = qwhevc_idct32();
    for (k = 0; k < n; ++k) {
        int64_t sum = 0;
        for (i = 0; i < n; ++i) {
            int coef;
            if (use_dst) coef = (int)qwhevc_dst4()[i][k];
            else coef = (int)basis[i * (32 / n)][k];
            sum += (int64_t)coef * src[i];
        }
        out[k] = (int32_t)sum;
    }
    for (k = 0; k < n; ++k) dst[k] = out[k];
}

void qwhevc_idct_block(const int32_t *coeff, int log2_size, int use_dst,
                       int16_t *res)
{
    int n = 1 << log2_size;
    int32_t tmp[32 * 32];
    int32_t buf[32];
    int x, y, k;
    if (log2_size < 1 || log2_size > 5) {
        memset(res, 0, sizeof(int16_t) * (size_t)(n * n));
        return;
    }
    for (x = 0; x < n; ++x) {
        for (k = 0; k < n; ++k) buf[k] = coeff[k * n + x];
        idct_1d(buf, buf, n, use_dst);
        for (k = 0; k < n; ++k) tmp[k * n + x] = (buf[k] + 64) >> 7;
    }
    for (y = 0; y < n; ++y) {
        for (k = 0; k < n; ++k) buf[k] = tmp[y * n + k];
        idct_1d(buf, buf, n, use_dst);
        for (k = 0; k < n; ++k) {
            int32_t v = (buf[k] + 2048) >> 12;
            if (v < -32768) v = -32768;
            if (v > 32767) v = 32767;
            res[y * n + k] = (int16_t)v;
        }
    }
}

/* ---------------- forward transform ---------------- */

void qwhevc_forward_transform(const int16_t *residual, int log2_size,
                              int64_t *out)
{
    int n = 1 << log2_size;
    int64_t tmp[32 * 32];
    const int8_t (*basis)[32] = qwhevc_idct32();
    int k, x, y, l;
    for (k = 0; k < n; ++k) {
        const int8_t *row = basis[k * (32 / n)];
        for (x = 0; x < n; ++x) {
            int64_t sum = 0;
            for (y = 0; y < n; ++y)
                sum += (int64_t)row[y] * residual[y * n + x];
            tmp[k * n + x] = sum;
        }
    }
    for (k = 0; k < n; ++k) {
        for (l = 0; l < n; ++l) {
            const int8_t *row = basis[l * (32 / n)];
            int64_t sum = 0;
            for (x = 0; x < n; ++x)
                sum += tmp[k * n + x] * (int64_t)row[x];
            out[k * n + l] = sum;
        }
    }
}

int qwhevc_quantize_coeff(int64_t scaled, int log2_size, int qp)
{
    int per = qp / 6;
    int rem = qp % 6;
    int n = 1 << log2_size;
    int64_t denom = 4096LL * n * qw_level_scale[rem];
    int64_t num = scaled;
    int64_t level;
    if (qp < 0) qp = 0;
    if (qp > 51) qp = 51;
    per = qp / 6;
    rem = qp % 6;
    if (per <= 6) num <<= (6 - per);
    else denom <<= (per - 6);
    if (num >= 0) level = (num + denom / 2) / denom;
    else level = -((-num + denom / 2) / denom);
    if (level < -32767) level = -32767;
    if (level > 32767) level = 32767;
    return (int)level;
}
