/* HEVC 8-bit 4:2:0 intra encoder.
 *
 * Coding structure produced:
 *   - Main profile, level chosen from the coded picture size;
 *   - one VPS/SPS/PPS and one IDR_W_RADL slice (Annex-B);
 *   - 16x16 CTBs, every CTU split to 8x8 coding units (split flag coded for
 *     complete 16x16 CTBs; boundary CTBs are split implicitly);
 *   - 2Nx2N intra prediction, DM chroma mode, 8x8 luma DCT and 4x4 chroma
 *     DCT transform blocks;
 *   - deblocking and SAO disabled, QP constant for the whole picture.
 *
 * Reconstruction is closed-loop: the encoder predicts from and updates the
 * same reconstructed sample grids and runs the same dequantisation, inverse
 * transform and intra prediction functions as the decoder, so the decoded
 * picture reproduces the encoder's local reconstruction exactly.
 *
 * The entropy coder mirrors the syntax order and context selection of
 * hevc_decode.c / hevc_tables.c. */
#include "hevc_internal.h"

#include <stdlib.h>
#include <string.h>


typedef struct QwHevcEnc {
    QwHevcSps sps;
    QwHevcPps pps;
    int width, height;      /* display dimensions */
    int coded_w, coded_h;   /* coded dimensions (multiples of 8) */
    int cw, ch;             /* coded chroma dimensions */
    int qp;
    int slice_qp;
    int chroma_qp;
    int inf_luma;
    uint8_t *src_y, *src_cb, *src_cr;
    uint8_t *y, *cb, *cr;
    uint8_t *y_dec, *c_dec;
    int y_gw, y_gh, c_gw, c_gh;
    int ctb_depth_w, ctb_depth_h;
    uint8_t *ct_depth;
    int mode_stride, mode_h;
    uint8_t *intra_mode;
    QwHevcContexts ctx;
    QwHevcCabacEnc cab;
} QwHevcEnc;

static uint8_t clip8(int v)
{
    return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
}

static int chroma_qp_map(int qp)
{
    static const int tab8_22[13] = { 29, 30, 31, 32, 33, 33, 34, 34, 35, 35, 36, 36, 37 };
    if (qp < 30) return qp;
    if (qp >= 43) return qp - 6;
    return tab8_22[qp - 30];
}

static int ctb_get_depth(const QwHevcEnc *e, int x, int y)
{
    if (x < 0 || y < 0 || x >= e->coded_w || y >= e->coded_h) return -1;
    return e->ct_depth[(y >> 3) * e->ctb_depth_w + (x >> 3)];
}

static void ctb_set_depth(QwHevcEnc *e, int x, int y, int depth)
{
    int cy, cx;
    for (cy = y; cy < y + 8; cy += 8)
        for (cx = x; cx < x + 8; cx += 8)
            if (cx < e->coded_w && cy < e->coded_h)
                e->ct_depth[(cy >> 3) * e->ctb_depth_w + (cx >> 3)] = (uint8_t)depth;
}

static void enc_tu_bypass(QwHevcEnc *e, int value, int c_max)
{
    int i;
    for (i = 0; i < value; ++i) qwhevc_cabac_enc_bypass(&e->cab, 1);
    if (value < c_max) qwhevc_cabac_enc_bypass(&e->cab, 0);
}

/* Mirrors decode_last_sig_prefix() + the coordinate reconstruction in
 * hevc_decode.c: writes the truncated-unary prefix and, for coordinates
 * above 3, the fixed-length suffix. */
/* Writes the truncated-unary last significant coefficient prefix and
 * reports the fixed-length suffix (written after both prefixes, matching
 * H.265 syntax and the decoder's parse order). */
static void write_last_sig_prefix(QwHevcEnc *e, int coord, int log2,
                                  int c_idx, uint8_t *ctx_base,
                                  int *suffix, int *suffix_bits)
{
    int c_max = (log2 << 1) - 1;
    int ctx_offset;
    int ctx_shift;
    int bin_idx;
    int prefix;
    *suffix = 0;
    *suffix_bits = 0;
    if (c_idx == 0) {
        ctx_offset = 3 * (log2 - 2) + ((log2 - 1) >> 2);
        ctx_shift = (log2 + 1) >> 2;
    } else {
        ctx_offset = 15;
        ctx_shift = log2 - 2;
    }
    if (coord <= 3) {
        prefix = coord;
    } else {
        prefix = c_max;
        for (bin_idx = 4; bin_idx <= c_max; ++bin_idx) {
            int n = (bin_idx >> 1) - 1;
            int base = (2 + (bin_idx & 1)) << n;
            if (coord >= base && coord < base + (1 << n)) {
                prefix = bin_idx;
                *suffix = coord - base;
                *suffix_bits = n;
                break;
            }
        }
    }
    for (bin_idx = 0; bin_idx < c_max; ++bin_idx) {
        int bit = bin_idx < prefix ? 1 : 0;
        qwhevc_cabac_enc_bin(&e->cab, &ctx_base[ctx_offset + (bin_idx >> ctx_shift)], bit);
        if (!bit) break;
    }
}

static int floor_log2(int v)
{
    int r = 0;
    while (v > 1) {
        v >>= 1;
        r++;
    }
    return r;
}

/* Mirrors decode_abs_remaining() in hevc_decode.c. */
static void write_abs_remaining(QwHevcEnc *e, int rem, int rice)
{
    int i;
    if (rem < (4 << rice)) {
        int prefix = rem >> rice;
        int suffix = rem & ((1 << rice) - 1);
        for (i = 0; i < prefix; ++i) qwhevc_cabac_enc_bypass(&e->cab, 1);
        qwhevc_cabac_enc_bypass(&e->cab, 0);
        qwhevc_cabac_enc_fl_bypass(&e->cab, suffix, rice);
    } else {
        int q = rem >> rice;
        int prefix = 3 + floor_log2(q - 2);
        int n = prefix - 3 + rice;
        int base = (((1 << (prefix - 3)) + 2) << rice);
        int codeword = rem - base;
        for (i = 0; i < prefix; ++i) qwhevc_cabac_enc_bypass(&e->cab, 1);
        qwhevc_cabac_enc_bypass(&e->cab, 0);
        qwhevc_cabac_enc_fl_bypass(&e->cab, codeword, n);
    }
}

/* Encodes the residual syntax for one transform block. `levels` is indexed
 * y * n + x with n = 1 << log2. The decoder's syntax order and context
 * derivation are reproduced exactly. */
static void encode_residual(QwHevcEnc *e, const int *levels, int log2,
                            int c_idx, int mode)
{
    int n = 1 << log2;
    int sb_log2 = log2 - 2;
    int nsb = 1 << sb_log2;
    int scan_idx = qwhevc_intra_scan_idx(log2, c_idx, mode);
    int8_t sb_pos[64][2];
    int8_t sub_pos[16][2];
    int order_x[QWHEVC_MAX_TU_COEFFS];
    int order_y[QWHEVC_MAX_TU_COEFFS];
    int last_index = -1;
    int idx = 0;
    int sbi, p;
    int last_sb, last_ps;
    int last_x, last_y;
    int coded_x, coded_y;
    uint8_t csbf_neighbors[8][8];
    int c1 = 1;

    qwhevc_scan_order(sb_log2, scan_idx, sb_pos);
    qwhevc_scan_order(2, scan_idx, sub_pos);
    for (sbi = 0; sbi < nsb * nsb; ++sbi) {
        int sx = sb_pos[sbi][0];
        int sy = sb_pos[sbi][1];
        for (p = 0; p < 16; ++p) {
            int x = sx * 4 + sub_pos[p][0];
            int y = sy * 4 + sub_pos[p][1];
            order_x[idx] = x;
            order_y[idx] = y;
            if (levels[y * n + x] != 0) last_index = idx;
            idx++;
        }
    }
    if (last_index < 0) return;
    last_sb = last_index >> 4;
    last_ps = last_index & 15;
    last_x = order_x[last_index];
    last_y = order_y[last_index];
    if (scan_idx == 2) {
        coded_x = last_y;
        coded_y = last_x;
    } else {
        coded_x = last_x;
        coded_y = last_y;
    }
    {
        int sx_suffix = 0, sy_suffix = 0;
        int sx_bits = 0, sy_bits = 0;
        write_last_sig_prefix(e, coded_x, log2, c_idx, e->ctx.last_sig_x,
                              &sx_suffix, &sx_bits);
        write_last_sig_prefix(e, coded_y, log2, c_idx, e->ctx.last_sig_y,
                              &sy_suffix, &sy_bits);
        if (sx_bits > 0) qwhevc_cabac_enc_fl_bypass(&e->cab, sx_suffix, sx_bits);
        if (sy_bits > 0) qwhevc_cabac_enc_fl_bypass(&e->cab, sy_suffix, sy_bits);
    }
    memset(csbf_neighbors, 0, sizeof(csbf_neighbors));
    for (sbi = last_sb; sbi >= 0; --sbi) {
        int sx = sb_pos[sbi][0];
        int sy = sb_pos[sbi][1];
        int xb = sx << 2;
        int yb = sy << 2;
        int coded = 1;
        int infer;
        const uint8_t *sig_map;
        int n_coeff = 0;
        int absv[QWHEVC_MAX_TU_COEFFS];
        int negv[QWHEVC_MAX_TU_COEFFS];
        int p_max;

        if (sbi < last_sb && sbi > 0) {
            int csbf_ctx = ((csbf_neighbors[sx][sy] & 1) |
                            (csbf_neighbors[sx][sy] >> 1));
            int any = 0;
            if (c_idx) csbf_ctx += 2;
            for (p = 0; p < 16; ++p) {
                int x = xb + sub_pos[p][0];
                int y = yb + sub_pos[p][1];
                if (levels[y * n + x] != 0) any = 1;
            }
            coded = any;
            qwhevc_cabac_enc_bin(&e->cab, &e->ctx.csbf[csbf_ctx], coded);
        }
        if (coded) {
            if (sx > 0) csbf_neighbors[sx - 1][sy] |= 1;
            if (sy > 0) csbf_neighbors[sx][sy - 1] |= 2;
        }
        if (!coded) continue;
        sig_map = qwhevc_sig_ctx(log2, c_idx, scan_idx, csbf_neighbors[sx][sy]);
        infer = (sbi > 0 && sbi < last_sb) ? 1 : 0;
        p_max = (sbi == last_sb) ? last_ps : 15;
        for (p = p_max; p >= 0; --p) {
            int x = xb + sub_pos[p][0];
            int y = yb + sub_pos[p][1];
            int lv = levels[y * n + x];
            int implicit = (sbi == last_sb && p == last_ps);
            if (implicit) {
                absv[n_coeff] = lv < 0 ? -lv : lv;
                negv[n_coeff] = lv < 0;
                n_coeff++;
                continue;
            }
            if (p == 0 && infer) {
                absv[n_coeff] = lv < 0 ? -lv : lv;
                negv[n_coeff] = lv < 0;
                n_coeff++;
                continue;
            }
            {
                int sig = lv != 0;
                int ctx = sig_map[x + (y << log2)];
                qwhevc_cabac_enc_bin(&e->cab, &e->ctx.sig_coeff[ctx], sig);
                if (sig) {
                    absv[n_coeff] = lv < 0 ? -lv : lv;
                    negv[n_coeff] = lv < 0;
                    n_coeff++;
                    if (p != 0) infer = 0;
                }
            }
        }
        if (n_coeff > 0) {
            int ctx_set = (sbi == 0 || c_idx > 0) ? 0 : 2;
            int g1c = 1;
            int last_flag = 0;
            int new_last = -1;
            int n_g1 = n_coeff < 8 ? n_coeff : 8;
            int c;
            if (c1 == 0) ctx_set++;
            c1 = 1;
            for (c = 0; c < n_g1; ++c) {
                int gi;
                int bit;
                if (c == 0) g1c = 1;
                else if (g1c > 0) {
                    if (last_flag == 1) g1c = 0;
                    else g1c++;
                }
                if (g1c > 3) g1c = 3;
                gi = ctx_set * 4 + g1c + (c_idx ? 16 : 0);
                bit = absv[c] > 1;
                qwhevc_cabac_enc_bin(&e->cab, &e->ctx.greater1[gi], bit);
                if (bit) {
                    c1 = 0;
                    if (new_last == -1) new_last = c;
                }
                last_flag = bit;
            }
            if (new_last != -1) {
                int gi = ctx_set + (c_idx ? 4 : 0);
                int bit = absv[new_last] > 2;
                qwhevc_cabac_enc_bin(&e->cab, &e->ctx.greater2[gi], bit);
            }
            for (c = 0; c < n_coeff; ++c)
                qwhevc_cabac_enc_bypass(&e->cab, negv[c]);
            {
                int rice = 0;
                for (c = 0; c < n_coeff; ++c) {
                    int a = absv[c];
                    int base = 1;
                    int hmax = 1;
                    if (c < n_g1) {
                        if (c == new_last) {
                            int g2 = a > 2;
                            base = 2 + g2;
                            hmax = g2 ? 1 : 0;
                        } else if (a > 1) {
                            base = 2;
                            hmax = 1;
                        } else {
                            base = 1;
                            hmax = 0;
                        }
                    }
                    if (hmax) {
                        int rem = a - base;
                        write_abs_remaining(e, rem, rice);
                        if (a > (3 << rice) && rice < 4) rice++;
                    }
                }
            }
        }
    }
}

/* ---------------- prediction / mode decision ---------------- */

static const int qw_try_modes[] = { 0, 1, 10, 26, 18, 6, 14, 22, 30 };

static int predict_luma_best(QwHevcEnc *e, int x, int y, const int cand[3])
{
    int best_mode = 0;
    int best_cost = 0x7fffffff;
    size_t i;
    (void)cand;
    for (i = 0; i < sizeof(qw_try_modes) / sizeof(qw_try_modes[0]); ++i) {
        int m = qw_try_modes[i];
        int yy, xx;
        int cost = 0;
        qwhevc_intra_predict(e->y, e->coded_w, e->coded_w, e->coded_h, x, y, 8,
                             m, e->y_dec, e->y_gw, e->y_gh, e->inf_luma, 1);
        for (yy = 0; yy < 8; ++yy)
            for (xx = 0; xx < 8; ++xx) {
                int pred = e->y[(y + yy) * e->coded_w + x + xx];
                int src = e->src_y[(y + yy) * e->coded_w + x + xx];
                cost += pred > src ? pred - src : src - pred;
            }
        if (cost < best_cost) {
            best_cost = cost;
            best_mode = m;
        }
    }
    qwhevc_intra_predict(e->y, e->coded_w, e->coded_w, e->coded_h, x, y, 8,
                         best_mode, e->y_dec, e->y_gw, e->y_gh, e->inf_luma, 1);
    return best_mode;
}

static void mark_grid(uint8_t *grid, int gw, int gh, int x, int y, int size)
{
    qwhevc_mark_cells(grid, gw, gh, x, y, size);
}

static void store_mode(QwHevcEnc *e, int x, int y, int mode)
{
    int yy, xx;
    for (yy = y; yy < y + 8; yy += 4)
        for (xx = x; xx < x + 8; xx += 4)
            e->intra_mode[(yy >> 2) * e->mode_stride + (xx >> 2)] = (uint8_t)mode;
}

/* ---------------- coding unit ---------------- */

static void encode_cu(QwHevcEnc *e, int x, int y)
{
    int cand[3];
    int best_mode;
    int16_t res[64];
    int64_t tmp[64];
    int levels_y[64];
    int levels_cb[16];
    int levels_cr[16];
    int cbf_luma = 0, cbf_cb = 0, cbf_cr = 0;
    int yy, xx, i;
    int32_t coeff[64];
    int16_t r2[64];
    int luma_mpm = -1;
    int rem = 0;

    /* Candidate list uses the same neighbour rules as the decoder. */
    {
        QwHevcDecoder md;
        memset(&md, 0, sizeof(md));
        md.sps = &e->sps;
        md.mode_stride = e->mode_stride;
        md.intra_mode = e->intra_mode;
        qwhevc_luma_candidates(&md, x, y, cand);
    }
    best_mode = predict_luma_best(e, x, y, cand);
    store_mode(e, x, y, best_mode);

    /* Luma residual: 8x8 transform. */
    for (yy = 0; yy < 8; ++yy)
        for (xx = 0; xx < 8; ++xx)
            res[yy * 8 + xx] = (int16_t)((int)e->src_y[(y + yy) * e->coded_w + x + xx] -
                                         (int)e->y[(y + yy) * e->coded_w + x + xx]);
    qwhevc_forward_transform(res, 3, tmp);
    for (i = 0; i < 64; ++i) {
        levels_y[i] = qwhevc_quantize_coeff(tmp[i], 3, e->slice_qp);
        if (levels_y[i] != 0) cbf_luma = 1;
    }
    if (cbf_luma) {
        memset(coeff, 0, sizeof(coeff));
        for (i = 0; i < 64; ++i)
            if (levels_y[i] != 0)
                coeff[i] = qwhevc_dequant_level(levels_y[i], e->slice_qp, 3);
        qwhevc_idct_block(coeff, 3, 0, r2);
        for (yy = 0; yy < 8; ++yy)
            for (xx = 0; xx < 8; ++xx) {
                int idx = (y + yy) * e->coded_w + x + xx;
                e->y[idx] = clip8((int)e->y[idx] + (int)r2[yy * 8 + xx]);
            }
    }
    mark_grid(e->y_dec, e->y_gw, e->y_gh, x, y, 8);

    /* Chroma: 4x4 transform blocks, DM mode. */
    {
        int pxx = x / 2;
        int pyy = y / 2;
        int cw = e->cw;
        /* Cb */
        qwhevc_intra_predict(e->cb, cw, cw, e->ch, pxx, pyy, 4, best_mode,
                             e->c_dec, e->c_gw, e->c_gh, e->inf_luma, 0);
        for (yy = 0; yy < 4; ++yy)
            for (xx = 0; xx < 4; ++xx)
                res[yy * 4 + xx] = (int16_t)((int)e->src_cb[(pyy + yy) * cw + pxx + xx] -
                                             (int)e->cb[(pyy + yy) * cw + pxx + xx]);
        qwhevc_forward_transform(res, 2, tmp);
        for (i = 0; i < 16; ++i) {
            levels_cb[i] = qwhevc_quantize_coeff(tmp[i], 2, e->chroma_qp);
            if (levels_cb[i] != 0) cbf_cb = 1;
        }
        if (cbf_cb) {
            memset(coeff, 0, sizeof(coeff));
            for (i = 0; i < 16; ++i)
                if (levels_cb[i] != 0)
                    coeff[i] = qwhevc_dequant_level(levels_cb[i], e->chroma_qp, 2);
            qwhevc_idct_block(coeff, 2, 0, r2);
            for (yy = 0; yy < 4; ++yy)
                for (xx = 0; xx < 4; ++xx) {
                    int idx = (pyy + yy) * cw + pxx + xx;
                    e->cb[idx] = clip8((int)e->cb[idx] + (int)r2[yy * 4 + xx]);
                }
        }
        mark_grid(e->c_dec, e->c_gw, e->c_gh, pxx, pyy, 4);
        /* Cr */
        qwhevc_intra_predict(e->cr, cw, cw, e->ch, pxx, pyy, 4, best_mode,
                             e->c_dec, e->c_gw, e->c_gh, e->inf_luma, 0);
        for (yy = 0; yy < 4; ++yy)
            for (xx = 0; xx < 4; ++xx)
                res[yy * 4 + xx] = (int16_t)((int)e->src_cr[(pyy + yy) * cw + pxx + xx] -
                                             (int)e->cr[(pyy + yy) * cw + pxx + xx]);
        qwhevc_forward_transform(res, 2, tmp);
        for (i = 0; i < 16; ++i) {
            levels_cr[i] = qwhevc_quantize_coeff(tmp[i], 2, e->chroma_qp);
            if (levels_cr[i] != 0) cbf_cr = 1;
        }
        if (cbf_cr) {
            memset(coeff, 0, sizeof(coeff));
            for (i = 0; i < 16; ++i)
                if (levels_cr[i] != 0)
                    coeff[i] = qwhevc_dequant_level(levels_cr[i], e->chroma_qp, 2);
            qwhevc_idct_block(coeff, 2, 0, r2);
            for (yy = 0; yy < 4; ++yy)
                for (xx = 0; xx < 4; ++xx) {
                    int idx = (pyy + yy) * cw + pxx + xx;
                    e->cr[idx] = clip8((int)e->cr[idx] + (int)r2[yy * 4 + xx]);
                }
        }
        mark_grid(e->c_dec, e->c_gw, e->c_gh, pxx, pyy, 4);
    }

    /* Mode syntax. */
    qwhevc_cabac_enc_bin(&e->cab, &e->ctx.part_mode, 1); /* 2Nx2N */
    for (i = 0; i < 3; ++i) {
        if (best_mode == cand[i]) {
            luma_mpm = i;
            break;
        }
    }
    if (luma_mpm >= 0) {
        qwhevc_cabac_enc_bin(&e->cab, &e->ctx.prev_intra, 1);
        enc_tu_bypass(e, luma_mpm, 2);
    } else {
        rem = qwhevc_mode_to_rem(best_mode, cand);
        qwhevc_cabac_enc_bin(&e->cab, &e->ctx.prev_intra, 0);
        qwhevc_cabac_enc_fl_bypass(&e->cab, rem, 5);
    }
    qwhevc_cabac_enc_bin(&e->cab, &e->ctx.intra_chroma, 0); /* DM */

    /* Transform tree: cbf_cb, cbf_cr, cbf_luma. */
    qwhevc_cabac_enc_bin(&e->cab, &e->ctx.cbf_chroma[0], cbf_cb);
    qwhevc_cabac_enc_bin(&e->cab, &e->ctx.cbf_chroma[0], cbf_cr);
    qwhevc_cabac_enc_bin(&e->cab, &e->ctx.cbf_luma[1], cbf_luma);
    if (cbf_luma) encode_residual(e, levels_y, 3, 0, best_mode);
    if (cbf_cb) encode_residual(e, levels_cb, 2, 1, best_mode);
    if (cbf_cr) encode_residual(e, levels_cr, 2, 2, best_mode);
}

static void encode_quadtree(QwHevcEnc *e, int x, int y, int log2_size, int depth)
{
    if (log2_size > 3) {
        int cond_l = 0, cond_a = 0;
        int split_ctx;
        if (x + 16 <= e->coded_w && y + 16 <= e->coded_h) {
            if (x > 0 && ctb_get_depth(e, x - 1, y) > depth) cond_l = 1;
            if (y > 0 && ctb_get_depth(e, x, y - 1) > depth) cond_a = 1;
            split_ctx = cond_l + cond_a;
            qwhevc_cabac_enc_bin(&e->cab, &e->ctx.split_cu[split_ctx], 1);
        }
        encode_quadtree(e, x, y, log2_size - 1, depth + 1);
        if (x + 8 < e->coded_w) encode_quadtree(e, x + 8, y, log2_size - 1, depth + 1);
        if (y + 8 < e->coded_h) encode_quadtree(e, x, y + 8, log2_size - 1, depth + 1);
        if (x + 8 < e->coded_w && y + 8 < e->coded_h)
            encode_quadtree(e, x + 8, y + 8, log2_size - 1, depth + 1);
    } else {
        ctb_set_depth(e, x, y, depth);
        encode_cu(e, x, y);
    }
}

/* ---------------- picture preparation ---------------- */

static int prepare_source(QwHevcEnc *e, const QwHevcImage *image)
{
    int y, x;
    int dw = e->width, dh = e->height;
    int dcw = dw / 2, dch = dh / 2;
    e->src_y = (uint8_t *)malloc((size_t)e->coded_w * (size_t)e->coded_h);
    e->src_cb = (uint8_t *)malloc((size_t)e->cw * (size_t)e->ch);
    e->src_cr = (uint8_t *)malloc((size_t)e->cw * (size_t)e->ch);
    if (!e->src_y || !e->src_cb || !e->src_cr) return 0;
    for (y = 0; y < e->coded_h; ++y) {
        int sy = y < dh ? y : dh - 1;
        for (x = 0; x < e->coded_w; ++x) {
            int sx = x < dw ? x : dw - 1;
            e->src_y[(size_t)y * e->coded_w + x] =
                image->y[(size_t)sy * image->y_stride + (size_t)sx];
        }
    }
    for (y = 0; y < e->ch; ++y) {
        int sy = y < dch ? y : dch - 1;
        for (x = 0; x < e->cw; ++x) {
            int sx = x < dcw ? x : dcw - 1;
            e->src_cb[(size_t)y * e->cw + x] =
                image->cb[(size_t)sy * image->cb_stride + (size_t)sx];
            e->src_cr[(size_t)y * e->cw + x] =
                image->cr[(size_t)sy * image->cr_stride + (size_t)sx];
        }
    }
    return 1;
}

QwHevcStatus qwhevc_encode_internal(const QwHevcImage *image, int qp,
                                    QwHevcBuf *out)
{
    QwHevcEnc e;
    QwHevcStatus st = QWHEVC_OK;
    int ctbs_x, ctbs_y, row, col;
    QwHevcBuf rbsp;
    uint32_t level;
    QwHevcSliceHeader sh;
    QwHevcBuf slice_rbsp;
    int ok = 0;
    if (!image || !out) return QWHEVC_ERR_INVALID_ARGUMENT;
    memset(&e, 0, sizeof(e));
    if (image->width == 0 || image->height == 0) return QWHEVC_ERR_INVALID_ARGUMENT;
    if ((image->width & 1u) != 0 || (image->height & 1u) != 0)
        return QWHEVC_ERR_INVALID_ARGUMENT;
    if (image->width < 8 || image->height < 8)
        return QWHEVC_ERR_INVALID_ARGUMENT;
    if (!image->y || !image->cb || !image->cr) return QWHEVC_ERR_INVALID_ARGUMENT;
    if (image->y_stride < image->width ||
        image->cb_stride < image->width / 2 ||
        image->cr_stride < image->width / 2)
        return QWHEVC_ERR_INVALID_ARGUMENT;
    if (image->width > 8192 || image->height > 4320)
        return QWHEVC_ERR_RESOURCE;
    e.width = (int)image->width;
    e.height = (int)image->height;
    e.coded_w = (e.width + 7) & ~7;
    e.coded_h = (e.height + 7) & ~7;
    if (e.coded_w > 8192 || e.coded_h > 4320 ||
        (uint64_t)e.coded_w * e.coded_h > 35651584ull)
        return QWHEVC_ERR_RESOURCE;
    e.cw = e.coded_w / 2;
    e.ch = e.coded_h / 2;
    e.qp = qp;
    e.slice_qp = qp;
    e.chroma_qp = chroma_qp_map(qp);
    e.inf_luma = 1;
    memset(&e.sps, 0, sizeof(e.sps));
    memset(&e.pps, 0, sizeof(e.pps));
    e.sps.sps_id = 0;
    e.sps.vps_id = 0;
    e.sps.pic_width = (uint32_t)e.coded_w;
    e.sps.pic_height = (uint32_t)e.coded_h;
    e.sps.width = (uint32_t)e.width;
    e.sps.height = (uint32_t)e.height;
    e.sps.chroma_format_idc = 1;
    e.sps.bit_depth_luma = 8;
    e.sps.bit_depth_chroma = 8;
    e.sps.log2_min_cb_size = 3;
    e.sps.log2_ctb_size = 4;
    e.sps.log2_min_tb_size = 2;
    e.sps.log2_max_tb_size = 3;
    e.sps.max_transform_hierarchy_depth_inter = 0;
    e.sps.max_transform_hierarchy_depth_intra = 0;
    e.sps.strong_intra_smoothing_enabled = 1;
    e.sps.log2_max_poc_lsb = 4;
    e.sps.profile_idc = 1;
    e.sps.level_idc = qwhevc_pick_level((uint32_t)e.coded_w, (uint32_t)e.coded_h);
    e.sps.has_conformance_window = (e.coded_w != e.width || e.coded_h != e.height);
    e.pps.pps_id = 0;
    e.pps.sps_id = 0;
    e.pps.init_qp = 26;
    e.pps.deblocking_filter_control_present = 1;
    e.pps.deblocking_filter_override_enabled = 1;
    e.pps.deblocking_filter_disabled = 1;

    e.y_gw = (e.coded_w + 3) / 4;
    e.y_gh = (e.coded_h + 3) / 4;
    e.c_gw = (e.cw + 3) / 4;
    e.c_gh = (e.ch + 3) / 4;
    e.ctb_depth_w = e.coded_w / 8;
    e.ctb_depth_h = e.coded_h / 8;
    e.mode_stride = (e.coded_w + 3) / 4;
    e.mode_h = (e.coded_h + 3) / 4;
    e.y = (uint8_t *)calloc((size_t)e.coded_w * (size_t)e.coded_h, 1);
    e.cb = (uint8_t *)calloc((size_t)e.cw * (size_t)e.ch, 1);
    e.cr = (uint8_t *)calloc((size_t)e.cw * (size_t)e.ch, 1);
    e.y_dec = (uint8_t *)calloc((size_t)e.y_gw * (size_t)e.y_gh, 1);
    e.c_dec = (uint8_t *)calloc((size_t)e.c_gw * (size_t)e.c_gh, 1);
    e.ct_depth = (uint8_t *)calloc((size_t)e.ctb_depth_w * (size_t)e.ctb_depth_h, 1);
    e.intra_mode = (uint8_t *)calloc((size_t)e.mode_stride * (size_t)e.mode_h, 1);
    if (!e.y || !e.cb || !e.cr || !e.y_dec || !e.c_dec || !e.ct_depth || !e.intra_mode ||
        !prepare_source(&e, image)) {
        st = QWHEVC_ERR_RESOURCE;
        goto cleanup;
    }

    /* Parameter sets. */
    {
        QwHevcVps vps;
        memset(&vps, 0, sizeof(vps));
        vps.vps_id = 0;
        vps.level_idc = e.sps.level_idc;
        vps.profile_idc = 1;
        if (qwhevc_write_vps(out, &vps) != QWHEVC_OK ||
            qwhevc_write_sps(out, &e.sps) != QWHEVC_OK ||
            qwhevc_write_pps(out, &e.pps) != QWHEVC_OK) {
            st = QWHEVC_ERR_RESOURCE;
            goto cleanup;
        }
    }

    /* Slice header + CABAC payload. */
    memset(&sh, 0, sizeof(sh));
    sh.first_slice_segment_in_pic = 1;
    sh.pps_id = 0;
    sh.slice_type = 2;
    sh.slice_qp_delta = e.qp - 26;
    sh.deblocking_filter_disabled = 1;
    qwhevc_buf_init(&rbsp);
    qwhevc_buf_init(&slice_rbsp);
    qwhevc_contexts_init(&e.ctx, 2, e.slice_qp);
    qwhevc_cabac_enc_init(&e.cab, &rbsp);
    ctbs_x = (e.coded_w + 15) / 16;
    ctbs_y = (e.coded_h + 15) / 16;
    for (row = 0; row < ctbs_y; ++row) {
        for (col = 0; col < ctbs_x; ++col) {
            int last = (row == ctbs_y - 1 && col == ctbs_x - 1);
            encode_quadtree(&e, col * 16, row * 16, 4, 0);
            qwhevc_cabac_enc_term(&e.cab, last ? 1 : 0);
        }
    }
    if (e.cab.error || rbsp.error) {
        st = QWHEVC_ERR_INTERNAL;
        goto slice_cleanup;
    }
    st = qwhevc_cabac_enc_finish(&e.cab);
    if (st != QWHEVC_OK) goto slice_cleanup;
    if (rbsp.error) {
        st = QWHEVC_ERR_RESOURCE;
        goto slice_cleanup;
    }
    st = qwhevc_write_slice_header_rbsp(&slice_rbsp, 19, &e.sps, &e.pps, &sh);
    if (st != QWHEVC_OK) goto slice_cleanup;
    if (!qwhevc_buf_append(&slice_rbsp, rbsp.data, rbsp.size)) {
        st = QWHEVC_ERR_RESOURCE;
        goto slice_cleanup;
    }
    if (!qwhevc_write_nal(out, 19, slice_rbsp.data, slice_rbsp.size)) {
        st = QWHEVC_ERR_RESOURCE;
        goto slice_cleanup;
    }
    ok = 1;
    (void)level;
slice_cleanup:
    qwhevc_buf_free(&rbsp);
    qwhevc_buf_free(&slice_rbsp);
cleanup:
    free(e.src_y);
    free(e.src_cb);
    free(e.src_cr);
    free(e.y);
    free(e.cb);
    free(e.cr);
    free(e.y_dec);
    free(e.c_dec);
    free(e.ct_depth);
    free(e.intra_mode);
    if (!ok) return st == QWHEVC_OK ? QWHEVC_ERR_INTERNAL : st;
    return QWHEVC_OK;
}
