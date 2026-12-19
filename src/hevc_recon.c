/* HEVC reconstruction: intra prediction, residual add, deblocking filter and
 * sample adaptive offset (SAO).
 *
 * Migrated from the first-party HEVC decoder in quirewise-image (commit
 * 96f97aa, files hevc_recon.c / image_heic.c). The deblocking filter, SAO
 * application and the reconstruction pass are the same algorithms; the
 * transform and intra prediction paths now live in hevc_transform.c and
 * hevc_intra.c and are shared with the encoder.
 */
#include "hevc_internal.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
    uint16_t pos;
    int16_t val;
} QwReconCoeff;

typedef struct {
    int16_t x, y;
    uint8_t log2;
    uint8_t cidx;
    uint8_t qp;
    uint32_t coeff_off;
    uint16_t n;
} QwReconTu;

typedef struct {
    int16_t x, y;
    uint8_t log2;
    uint8_t part;
    uint8_t npb;
    uint8_t modes[4];
    uint8_t cmode;
    uint32_t tu_off;
    uint16_t ntu;
} QwReconCu;

struct QwHevcRecon {
    int w, h;
    QwReconCu *cus;
    size_t ncu, cap_cu;
    QwReconTu *tus;
    size_t ntu, cap_tu;
    QwReconCoeff *co;
    size_t nco, cap_co;
    int cur_cu;
    uint8_t *y;
    uint8_t *cb;
    uint8_t *cr;
    int cw, ch;
    uint8_t *cdec;
    int cup_off_cb, cup_off_cr;
    int db_cup_off_cb, db_cup_off_cr;
    uint8_t *dec;
    int dw, dh;
    int strong_smoothing;
    int deblocking_enabled;
};

static int grow(void **p, size_t *cap, size_t need, size_t elem)
{
    if (need <= *cap) return 1;
    {
        size_t ncap = *cap ? *cap * 2 : 256;
        void *np;
        while (ncap < need) ncap *= 2;
        np = realloc(*p, ncap * elem);
        if (!np) return 0;
        *p = np;
        *cap = ncap;
    }
    return 1;
}

void qwhevc_recon_set_flags(QwHevcRecon *r, int strong_smoothing)
{
    if (r) r->strong_smoothing = strong_smoothing;
}

void qwhevc_recon_set_chroma_qp(QwHevcRecon *r, int cb_off, int cr_off)
{
    if (r) {
        r->cup_off_cb = cb_off;
        r->cup_off_cr = cr_off;
    }
}

void qwhevc_recon_set_db_chroma_qp(QwHevcRecon *r, int cb_off, int cr_off)
{
    if (r) {
        r->db_cup_off_cb = cb_off;
        r->db_cup_off_cr = cr_off;
    }
}

void qwhevc_recon_set_deblocking(QwHevcRecon *r, int enabled)
{
    if (r) r->deblocking_enabled = enabled ? 1 : 0;
}

QwHevcRecon *qwhevc_recon_create(int width, int height)
{
    QwHevcRecon *r;
    if (width <= 0 || height <= 0) return NULL;
    r = (QwHevcRecon *)calloc(1, sizeof(*r));
    if (!r) return NULL;
    r->w = width;
    r->h = height;
    r->deblocking_enabled = 1;
    r->y = (uint8_t *)calloc((size_t)width * (size_t)height, 1);
    r->dw = (width + 3) / 4;
    r->dh = (height + 3) / 4;
    r->dec = (uint8_t *)calloc((size_t)r->dw * (size_t)r->dh, 1);
    r->cw = (width + 1) / 2;
    r->ch = (height + 1) / 2;
    r->cb = (uint8_t *)calloc((size_t)r->cw * (size_t)r->ch, 1);
    r->cr = (uint8_t *)calloc((size_t)r->cw * (size_t)r->ch, 1);
    r->cdec = (uint8_t *)calloc((size_t)((r->cw + 3) / 4) * (size_t)((r->ch + 3) / 4), 1);
    if (!r->y || !r->dec || !r->cb || !r->cr || !r->cdec) {
        free(r->y);
        free(r->dec);
        free(r->cb);
        free(r->cr);
        free(r->cdec);
        free(r);
        return NULL;
    }
    return r;
}

void qwhevc_recon_destroy(QwHevcRecon *r)
{
    if (!r) return;
    free(r->cus);
    free(r->tus);
    free(r->co);
    free(r->cb);
    free(r->cr);
    free(r->cdec);
    free(r->y);
    free(r->dec);
    free(r);
}

void qwhevc_recon_cu(QwHevcRecon *r, int x, int y, int log2_size, int part_mode,
                     const int *luma_modes, int num_pb, int chroma_mode)
{
    QwReconCu *cu;
    if (!r) return;
    if (!grow((void **)&r->cus, &r->cap_cu, r->ncu + 1, sizeof(*r->cus))) return;
    cu = &r->cus[r->ncu];
    memset(cu, 0, sizeof(*cu));
    cu->x = (int16_t)x;
    cu->y = (int16_t)y;
    cu->log2 = (uint8_t)log2_size;
    cu->part = (uint8_t)part_mode;
    cu->npb = (uint8_t)num_pb;
    cu->cmode = (uint8_t)chroma_mode;
    cu->tu_off = (uint32_t)r->ntu;
    if (luma_modes) {
        int k;
        int cnt = num_pb <= 4 ? num_pb : 4;
        for (k = 0; k < cnt; ++k) cu->modes[k] = (uint8_t)luma_modes[k];
    }
    r->cur_cu = (int)r->ncu;
    r->ncu++;
}

void qwhevc_recon_tu(QwHevcRecon *r, int x0, int y0, int log2_size, int c_idx,
                     int qp, const int16_t *values, const uint16_t *positions,
                     int n)
{
    QwReconTu *tu;
    int i;
    if (!r || r->cur_cu < 0) return;
    if (!grow((void **)&r->tus, &r->cap_tu, r->ntu + 1, sizeof(*r->tus))) return;
    if (!grow((void **)&r->co, &r->cap_co, r->nco + (size_t)n, sizeof(*r->co))) return;
    tu = &r->tus[r->ntu];
    memset(tu, 0, sizeof(*tu));
    tu->x = (int16_t)x0;
    tu->y = (int16_t)y0;
    tu->log2 = (uint8_t)log2_size;
    tu->cidx = (uint8_t)c_idx;
    tu->qp = (uint8_t)(qp < 0 ? 0 : (qp > 51 ? 51 : qp));
    tu->coeff_off = (uint32_t)r->nco;
    tu->n = (uint16_t)n;
    for (i = 0; i < n; ++i) {
        r->co[r->nco].pos = positions[i];
        r->co[r->nco].val = values[(int)positions[i]];
        r->nco++;
    }
    r->tus[r->ntu] = *tu;
    r->ntu++;
    if (r->cur_cu >= 0 && (size_t)r->cur_cu < r->ncu) r->cus[r->cur_cu].ntu++;
}

/* ---------------- reconstruction ---------------- */

static void tu_residual(const QwReconTu *tu, const QwReconCoeff *co,
                        int log2_size, int16_t *out)
{
    int32_t coeff[32 * 32];
    int16_t values[QWHEVC_MAX_TU_COEFFS];
    uint16_t positions[QWHEVC_MAX_TU_COEFFS];
    int n = 1 << log2_size;
    int i, count = tu->n;
    if (count > QWHEVC_MAX_TU_COEFFS) count = QWHEVC_MAX_TU_COEFFS;
    for (i = 0; i < count; ++i) {
        values[i] = co[i].val;
        positions[i] = co[i].pos;
    }
    memset(coeff, 0, sizeof(int32_t) * (size_t)n * (size_t)n);
    qwhevc_dequant_block(values, positions, count, tu->qp, log2_size, coeff);
    qwhevc_idct_block(coeff, log2_size, (tu->cidx == 0 && log2_size == 2), out);
}

static const uint8_t qw_db_beta[52] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 6, 7, 8,
    9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 20, 22, 24, 26, 28, 30, 32, 34, 36,
    38, 40, 42, 44, 46, 48, 50, 52, 54, 56, 58, 60, 62, 64
};

static const uint8_t qw_db_tc[54] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1,
    1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4,
    5, 5, 6, 6, 7, 8, 9, 10, 11, 13, 14, 16, 18, 20, 22, 24
};

static int qw_db_clip3(int lo, int hi, int v)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static int qw_db_chroma_qp(int qp)
{
    static const int tab[22] = { 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39,
                                 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50 };
    if (qp < 30) return qp;
    if (qp < 52) return tab[qp - 30];
    return qp - 6;
}

static void qw_db_luma_edge(uint8_t *plane, int stride, int x, int y,
                            int vertical, int qp_p, int qp_q)
{
    int qP_L = (qp_p + qp_q + 1) >> 1;
    int beta = qw_db_beta[qw_db_clip3(0, 51, qP_L)];
    int tc = qw_db_tc[qw_db_clip3(0, 53, qP_L + 2)];
    int k, i;
    int p[4][4], q[4][4];
    int dp0, dp3, dq0, dq3, dp, dq, d;
    int dE, dEp, dEq;
    uint8_t *ptr = plane + (size_t)y * (size_t)stride + x;
    if (beta == 0) return;
    for (k = 0; k < 4; ++k) {
        for (i = 0; i < 4; ++i) {
            if (vertical) {
                q[k][i] = ptr[i + (ptrdiff_t)k * stride];
                p[k][i] = ptr[-i - 1 + (ptrdiff_t)k * stride];
            } else {
                q[k][i] = ptr[k + (ptrdiff_t)i * stride];
                p[k][i] = ptr[k - (ptrdiff_t)(i + 1) * stride];
            }
        }
    }
    dp0 = abs(p[0][2] - 2 * p[0][1] + p[0][0]);
    dp3 = abs(p[3][2] - 2 * p[3][1] + p[3][0]);
    dq0 = abs(q[0][2] - 2 * q[0][1] + q[0][0]);
    dq3 = abs(q[3][2] - 2 * q[3][1] + q[3][0]);
    dp = dp0 + dp3;
    dq = dq0 + dq3;
    d = dp0 + dq0 + dp3 + dq3;
    if (d >= beta) return;
    {
        int dSam0 = (2 * (dp0 + dq0) < (beta >> 2) &&
                     abs(p[0][3] - p[0][0]) + abs(q[0][0] - q[0][3]) <
                         (beta >> 3) &&
                     abs(p[0][0] - q[0][0]) < ((5 * tc + 1) >> 1));
        int dSam3 = (2 * (dp3 + dq3) < (beta >> 2) &&
                     abs(p[3][3] - p[3][0]) + abs(q[3][0] - q[3][3]) <
                         (beta >> 3) &&
                     abs(p[3][0] - q[3][0]) < ((5 * tc + 1) >> 1));
        dE = (dSam0 && dSam3) ? 2 : 1;
    }
    dEp = (dp < ((beta + (beta >> 1)) >> 3)) ? 1 : 0;
    dEq = (dq < ((beta + (beta >> 1)) >> 3)) ? 1 : 0;
    for (k = 0; k < 4; ++k) {
        int p0 = p[k][0], p1 = p[k][1], p2 = p[k][2], p3 = p[k][3];
        int q0 = q[k][0], q1 = q[k][1], q2 = q[k][2], q3 = q[k][3];
        if (dE == 2) {
            int np0 = qw_db_clip3(p0 - 2 * tc, p0 + 2 * tc,
                                  (p2 + 2 * p1 + 2 * p0 + 2 * q0 + q1 + 4) >> 3);
            int np1 = qw_db_clip3(p1 - 2 * tc, p1 + 2 * tc,
                                  (p2 + p1 + p0 + q0 + 2) >> 2);
            int np2 = qw_db_clip3(p2 - 2 * tc, p2 + 2 * tc,
                                  (2 * p3 + 3 * p2 + p1 + p0 + q0 + 4) >> 3);
            int nq0 = qw_db_clip3(q0 - 2 * tc, q0 + 2 * tc,
                                  (p1 + 2 * p0 + 2 * q0 + 2 * q1 + q2 + 4) >> 3);
            int nq1 = qw_db_clip3(q1 - 2 * tc, q1 + 2 * tc,
                                  (p0 + q0 + q1 + q2 + 2) >> 2);
            int nq2 = qw_db_clip3(q2 - 2 * tc, q2 + 2 * tc,
                                  (p0 + q0 + q1 + 3 * q2 + 2 * q3 + 4) >> 3);
            if (vertical) {
                ptr[-1 + (ptrdiff_t)k * stride] = (uint8_t)np0;
                ptr[-2 + (ptrdiff_t)k * stride] = (uint8_t)np1;
                ptr[-3 + (ptrdiff_t)k * stride] = (uint8_t)np2;
                ptr[0 + (ptrdiff_t)k * stride] = (uint8_t)nq0;
                ptr[1 + (ptrdiff_t)k * stride] = (uint8_t)nq1;
                ptr[2 + (ptrdiff_t)k * stride] = (uint8_t)nq2;
            } else {
                ptr[k - 1 * stride] = (uint8_t)np0;
                ptr[k - 2 * stride] = (uint8_t)np1;
                ptr[k - 3 * stride] = (uint8_t)np2;
                ptr[k + 0 * stride] = (uint8_t)nq0;
                ptr[k + 1 * stride] = (uint8_t)nq1;
                ptr[k + 2 * stride] = (uint8_t)nq2;
            }
        } else {
            int delta = (9 * (q0 - p0) - 3 * (q1 - p1) + 8) >> 4;
            if (abs(delta) < tc * 10) {
                delta = qw_db_clip3(-tc, tc, delta);
                if (vertical) {
                    ptr[-1 + (ptrdiff_t)k * stride] = (uint8_t)(p0 + delta);
                    ptr[0 + (ptrdiff_t)k * stride] = (uint8_t)(q0 - delta);
                } else {
                    ptr[k - 1 * stride] = (uint8_t)(p0 + delta);
                    ptr[k + 0 * stride] = (uint8_t)(q0 - delta);
                }
                if (dEp) {
                    int dp2 = qw_db_clip3(-(tc >> 1), tc >> 1,
                                          (((p2 + p0 + 1) >> 1) - p1 + delta) >> 1);
                    if (vertical)
                        ptr[-2 + (ptrdiff_t)k * stride] = (uint8_t)(p1 + dp2);
                    else
                        ptr[k - 2 * stride] = (uint8_t)(p1 + dp2);
                }
                if (dEq) {
                    int dq2 = qw_db_clip3(-(tc >> 1), tc >> 1,
                                          (((q2 + q0 + 1) >> 1) - q1 - delta) >> 1);
                    if (vertical)
                        ptr[1 + (ptrdiff_t)k * stride] = (uint8_t)(q1 + dq2);
                    else
                        ptr[k + 1 * stride] = (uint8_t)(q1 + dq2);
                }
            }
        }
    }
}

static void qw_db_chroma_edge(uint8_t *plane, int stride, int x, int y,
                              int vertical, int qp_p, int qp_q, int qp_off)
{
    int qP_i = qw_db_clip3(0, 51, ((qp_p + qp_q + 1) >> 1) + qp_off);
    int qp_c = qw_db_chroma_qp(qP_i);
    int tc = qw_db_tc[qw_db_clip3(0, 53, qp_c + 2)];
    int k;
    uint8_t *ptr = plane + (size_t)y * (size_t)stride + x;
    if (tc == 0) return;
    for (k = 0; k < 4; ++k) {
        int p0, p1, q0, q1, delta;
        if (vertical) {
            q0 = ptr[0 + (ptrdiff_t)k * stride];
            q1 = ptr[1 + (ptrdiff_t)k * stride];
            p0 = ptr[-1 + (ptrdiff_t)k * stride];
            p1 = ptr[-2 + (ptrdiff_t)k * stride];
        } else {
            q0 = ptr[k + 0 * stride];
            q1 = ptr[k + 1 * stride];
            p0 = ptr[k - 1 * stride];
            p1 = ptr[k - 2 * stride];
        }
        delta = qw_db_clip3(-tc, tc, ((((q0 - p0) * 4) + p1 - q1 + 4) >> 3));
        if (vertical) {
            ptr[-1 + (ptrdiff_t)k * stride] = (uint8_t)(p0 + delta);
            ptr[0 + (ptrdiff_t)k * stride] = (uint8_t)(q0 - delta);
        } else {
            ptr[k - 1 * stride] = (uint8_t)(p0 + delta);
            ptr[k + 0 * stride] = (uint8_t)(q0 - delta);
        }
    }
}

static void qw_db_apply(QwHevcRecon *r)
{
    int gw = (r->w + 7) >> 3;
    int gh = (r->h + 7) >> 3;
    uint8_t *qp8;
    uint8_t *ev;
    uint8_t *eh;
    size_t i;
    int gx, gy;
    if (r->w <= 0 || r->h <= 0) return;
    qp8 = (uint8_t *)calloc((size_t)gw * (size_t)gh, 1);
    ev = (uint8_t *)calloc((size_t)gw * (size_t)gh, 1);
    eh = (uint8_t *)calloc((size_t)gw * (size_t)gh, 1);
    if (!qp8 || !ev || !eh) {
        free(qp8);
        free(ev);
        free(eh);
        return;
    }
    for (i = 0; i < r->ntu; ++i) {
        QwReconTu *tu = &r->tus[i];
        int size, x0, y0, x1, y1, cx, cy;
        if (tu->cidx != 0) continue;
        size = 1 << tu->log2;
        x0 = tu->x;
        y0 = tu->y;
        x1 = x0 + size;
        y1 = y0 + size;
        for (cy = y0 >> 3; cy <= (y1 - 1) >> 3; ++cy)
            for (cx = x0 >> 3; cx <= (x1 - 1) >> 3; ++cx)
                if (cx < gw && cy < gh) qp8[cy * gw + cx] = tu->qp;
        {
            int xg = x0 >> 3, yg0 = y0 >> 3, yg1 = (y1 - 1) >> 3;
            int yg = y0 >> 3, xg1 = (x1 - 1) >> 3;
            if (x0 > 0 && (x0 & 7) == 0)
                for (cy = yg0; cy <= yg1; ++cy)
                    if (xg < gw && cy < gh) ev[cy * gw + xg] = 1;
            if (y0 > 0 && (y0 & 7) == 0)
                for (cx = xg; cx <= xg1; ++cx)
                    if (cx < gw && yg < gh) eh[yg * gw + cx] = 1;
        }
    }
    for (gy = 0; gy < gh; ++gy) {
        for (gx = 1; gx < gw; ++gx) {
            int sub;
            if (!ev[gy * gw + gx]) continue;
            if (gx * 8 >= r->w) continue;
            for (sub = 0; sub < 8; sub += 4) {
                int yy = gy * 8 + sub;
                if (yy >= r->h) break;
                qw_db_luma_edge(r->y, r->w, gx * 8, yy, 1,
                                qp8[gy * gw + gx - 1], qp8[gy * gw + gx]);
            }
        }
    }
    for (gy = 1; gy < gh; ++gy) {
        for (gx = 0; gx < gw; ++gx) {
            int sub;
            if (!eh[gy * gw + gx]) continue;
            if (gy * 8 >= r->h) continue;
            for (sub = 0; sub < 8; sub += 4) {
                int xx = gx * 8 + sub;
                if (xx >= r->w) break;
                qw_db_luma_edge(r->y, r->w, xx, gy * 8, 0,
                                qp8[(gy - 1) * gw + gx], qp8[gy * gw + gx]);
            }
        }
    }
    {
        int cgw = (r->cw + 3) >> 2;
        int cgh = (r->ch + 3) >> 2;
        for (gy = 0; gy < cgh; ++gy) {
            for (gx = 2; gx < cgw; gx += 2) {
                int lx = gx * 8, ly = gy * 8;
                if ((lx >> 3) >= gw || (ly >> 3) >= gh) continue;
                if (!ev[(ly >> 3) * gw + (lx >> 3)]) continue;
                {
                    int qpp = qp8[(ly >> 3) * gw + (lx >> 3) - 1];
                    int qpq = qp8[(ly >> 3) * gw + (lx >> 3)];
                    qw_db_chroma_edge(r->cb, r->cw, gx * 4, gy * 4, 1, qpp, qpq,
                                      r->db_cup_off_cb);
                    qw_db_chroma_edge(r->cr, r->cw, gx * 4, gy * 4, 1, qpp, qpq,
                                      r->db_cup_off_cr);
                }
            }
        }
        for (gy = 2; gy < cgh; gy += 2) {
            for (gx = 0; gx < cgw; ++gx) {
                int lx = gx * 8, ly = gy * 8;
                if ((lx >> 3) >= gw || (ly >> 3) >= gh) continue;
                if (!eh[(ly >> 3) * gw + (lx >> 3)]) continue;
                {
                    int qpp = qp8[((ly >> 3) - 1) * gw + (lx >> 3)];
                    int qpq = qp8[(ly >> 3) * gw + (lx >> 3)];
                    qw_db_chroma_edge(r->cb, r->cw, gx * 4, gy * 4, 0, qpp, qpq,
                                      r->db_cup_off_cb);
                    qw_db_chroma_edge(r->cr, r->cw, gx * 4, gy * 4, 0, qpp, qpq,
                                      r->db_cup_off_cr);
                }
            }
        }
    }
    free(qp8);
    free(ev);
    free(eh);
}

int qwhevc_recon_finish(QwHevcRecon *r)
{
    size_t ci;
    if (!r) return 0;
    for (ci = 0; ci < r->ncu; ++ci) {
        QwReconCu *cu = &r->cus[ci];
        int size = 1 << cu->log2;
        int pbs = size / 2;
        size_t t;
        for (t = 0; t < cu->ntu; ++t) {
            QwReconTu *tu = &r->tus[cu->tu_off + t];
            QwReconTu tucopy = *tu;
            int mode = 0;
            int ts = 1 << tu->log2;
            int16_t res[32 * 32];
            int yy, xx;
            uint8_t *plane;
            int stride, pxx, pyy, scale;
            uint8_t *grid;
            int gw, gh;
            if (tu->cidx == 0) {
                plane = r->y;
                stride = r->w;
                scale = 1;
                grid = r->dec;
                gw = r->dw;
                gh = r->dh;
            } else {
                int off = tu->cidx == 1 ? r->cup_off_cb : r->cup_off_cr;
                int qpi = tu->qp + off;
                int qpc;
                static const int tab8_22[13] = { 29, 30, 31, 32, 33, 33, 34, 34, 35, 35, 36, 36, 37 };
                if (qpi < -12) qpi = -12;
                if (qpi > 57) qpi = 57;
                if (qpi < 30) qpc = qpi;
                else if (qpi >= 43) qpc = qpi - 6;
                else qpc = tab8_22[qpi - 30];
                if (qpc < 0) qpc = 0;
                tucopy.qp = (uint8_t)qpc;
                plane = tu->cidx == 1 ? r->cb : r->cr;
                stride = r->cw;
                scale = 2;
                grid = r->cdec;
                gw = (r->cw + 3) / 4;
                gh = (r->ch + 3) / 4;
                mode = cu->cmode;
            }
            if (tu->cidx == 0) {
                if (cu->part == 0) {
                    mode = cu->modes[0];
                } else {
                    int ix = (tu->x - cu->x) / (pbs ? pbs : 1);
                    int iy = (tu->y - cu->y) / (pbs ? pbs : 1);
                    int pb = ix + iy * 2;
                    if (pb < 0) pb = 0;
                    if (pb > 3) pb = 3;
                    mode = cu->modes[pb];
                }
            }
            pxx = tu->x / scale;
            pyy = tu->y / scale;
            qwhevc_intra_predict(plane, stride, stride,
                                 (tu->cidx == 0 ? r->h : r->ch), pxx, pyy, ts,
                                 mode, grid, gw, gh, r->strong_smoothing,
                                 tu->cidx == 0);
            tu_residual(&tucopy, &r->co[tu->coeff_off], tu->log2, res);
            for (yy = 0; yy < ts; ++yy)
                for (xx = 0; xx < ts; ++xx) {
                    int qx = pxx + xx, qy = pyy + yy;
                    int v = plane[qy * stride + qx] + res[yy * ts + xx];
                    plane[qy * stride + qx] = (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
                }
            qwhevc_mark_cells(grid, gw, gh, pxx, pyy, ts);
        }
    }
    if (r->deblocking_enabled) qw_db_apply(r);
    return 1;
}

const uint8_t *qwhevc_recon_plane(const QwHevcRecon *r, int component)
{
    if (!r) return NULL;
    return component == 0 ? r->y : component == 1 ? r->cb : component == 2 ? r->cr : NULL;
}

int qwhevc_recon_width(const QwHevcRecon *r, int component)
{
    if (!r) return 0;
    return component == 0 ? r->w : (component == 1 || component == 2) ? r->cw : 0;
}

static int qwhevc_recon_height(const QwHevcRecon *r, int component)
{
    if (!r) return 0;
    return component == 0 ? r->h : (component == 1 || component == 2) ? r->ch : 0;
}

/* ---------------- SAO ---------------- */

static int sao_sign(int v)
{
    return (v > 0) - (v < 0);
}

void qwhevc_sao_apply(const QwHevcSps *sps, const QwHevcDecoder *dec)
{
    int ctb = 1 << (int)sps->log2_ctb_size;
    int ctx = ((int)sps->pic_width + ctb - 1) / ctb;
    int cty = ((int)sps->pic_height + ctb - 1) / ctb;
    int bit_depth = (int)sps->bit_depth_luma;
    int bandShift = bit_depth - 5;
    int c;
    if (!dec->sao_map || dec->sao_stride <= 0 || !dec->recon) return;
    for (c = 0; c < 3; ++c) {
        uint8_t *in = c == 0 ? dec->recon->y : c == 1 ? dec->recon->cb : dec->recon->cr;
        int cw = qwhevc_recon_width(dec->recon, c);
        int ch = qwhevc_recon_height(dec->recon, c);
        int subx = c ? (int)(sps->chroma_format_idc == 1) : 0;
        int suby = c ? (int)(sps->chroma_format_idc == 1) : 0;
        uint8_t *out;
        int cx, cy;
        if (!in || cw <= 0 || ch <= 0) continue;
        out = (uint8_t *)malloc((size_t)cw * (size_t)ch);
        if (!out) continue;
        memcpy(out, in, (size_t)cw * (size_t)ch);
        for (cy = 0; cy < cty; ++cy) {
            for (cx = 0; cx < ctx; ++cx) {
                const QwHevcSaoInfo *sao = &dec->sao_map[(size_t)cy * dec->sao_stride + cx];
                int type = (int)sao->type_idx[c];
                int x0, y0, x1, y1, x, y;
                if (type == 0) continue;
                x0 = (cx * ctb) >> subx;
                y0 = (cy * ctb) >> suby;
                x1 = ((cx + 1) * ctb) >> subx;
                y1 = ((cy + 1) * ctb) >> suby;
                if (x0 < 0) x0 = 0;
                if (y0 < 0) y0 = 0;
                if (x1 > cw) x1 = cw;
                if (y1 > ch) y1 = ch;
                if (type == 1) {
                    int band = (int)sao->band_position[c];
                    for (y = y0; y < y1; ++y)
                        for (x = x0; x < x1; ++x) {
                            int v = in[(size_t)y * cw + x];
                            int b = v >> bandShift;
                            int d = (b - band) & 31;
                            if (d < 4) {
                                int nv = v + sao->offset[c][d];
                                out[(size_t)y * cw + x] = (uint8_t)(nv < 0 ? 0 : (nv > 255 ? 255 : nv));
                            }
                        }
                } else {
                    static const int dx1[4] = { -1, 0, -1, 1 };
                    static const int dy1[4] = { 0, -1, -1, -1 };
                    static const int dx2[4] = { 1, 0, 1, -1 };
                    static const int dy2[4] = { 0, 1, 1, 1 };
                    int cls = sao->eo_class[c] & 3;
                    int offs[4];
                    int k;
                    for (k = 0; k < 4; ++k) offs[k] = sao->offset[c][k];
                    for (y = y0; y < y1; ++y)
                        for (x = x0; x < x1; ++x) {
                            int sx1 = x + dx1[cls], sy1 = y + dy1[cls];
                            int sx2 = x + dx2[cls], sy2 = y + dy2[cls];
                            int v, idx, nv;
                            if (sx1 < 0 || sy1 < 0 || sx1 >= cw || sy1 >= ch) continue;
                            if (sx2 < 0 || sy2 < 0 || sx2 >= cw || sy2 >= ch) continue;
                            v = in[(size_t)y * cw + x];
                            idx = sao_sign(v - in[(size_t)sy1 * cw + sx1]) +
                                  sao_sign(v - in[(size_t)sy2 * cw + sx2]);
                            if (idx == 0) continue;
                            nv = v + (idx > 0 ? offs[idx + 1] : offs[idx + 2]);
                            out[(size_t)y * cw + x] = (uint8_t)(nv < 0 ? 0 : (nv > 255 ? 255 : nv));
                        }
                }
            }
        }
        memcpy(in, out, (size_t)cw * (size_t)ch);
        free(out);
    }
}
