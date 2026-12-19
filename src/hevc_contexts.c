/* HEVC context model initialisation (ITU-T H.265 clause 9.3.2.2, Tables
 * 9-5 .. 9-38). The tables below are the standard initialisation values for
 * I/P/B slices; they are part of the H.265 specification, not copied from
 * another implementation. */
#include "hevc_internal.h"

static const int split_cu_init[3][3] = {
    { 139, 141, 157 },
    { 107, 139, 126 },
    { 107, 139, 126 },
};
static const int part_mode_init[9] = { 184, 154, 139, 154, 154, 154, 139, 154, 154 };
static const int prev_intra_init[3] = { 184, 154, 183 };
static const int intra_chroma_init[3] = { 63, 152, 152 };
static const int sao_merge_init[3] = { 153, 153, 153 };
static const int sao_type_init[3] = { 200, 185, 160 };
static const int transquant_init[3] = { 154, 154, 154 };
static const int cbf_luma_init[4] = { 111, 141, 153, 111 };
static const int cbf_chroma_init[12] = { 94, 138, 182, 154, 149, 107, 167, 154, 149, 92, 167, 154 };
static const int split_tx_init[9] = { 153, 138, 138, 124, 138, 94, 224, 167, 122 };
static const int cu_qp_delta_init[2] = { 154, 154 };
static const int transform_skip_init[2] = { 139, 139 };
static const int rqt_root_init[1] = { 79 };
static const int last_sig_init[3][18] = {
    { 110, 110, 124, 125, 140, 153, 125, 127, 140, 109, 111, 143, 127, 111, 79, 108, 123, 63 },
    { 125, 110, 94, 110, 95, 79, 125, 111, 110, 78, 110, 111, 111, 95, 94, 108, 123, 108 },
    { 125, 110, 124, 110, 95, 94, 125, 111, 111, 79, 125, 126, 111, 111, 79, 108, 123, 93 },
};
static const int csbf_init[12] = { 91, 171, 134, 141, 121, 140, 61, 154, 121, 140, 61, 154 };
static const int sig_coeff_init[3][42] = {
    { 111, 111, 125, 110, 110, 94, 124, 108, 124, 107, 125, 141, 179, 153, 125, 107, 125, 141, 179, 153, 125, 107, 125, 141, 179, 153, 125, 140, 139, 182, 182, 152, 136, 152, 136, 153, 136, 139, 111, 136, 139, 111 },
    { 155, 154, 139, 153, 139, 123, 123, 63, 153, 166, 183, 140, 136, 153, 154, 166, 183, 140, 136, 153, 154, 166, 183, 140, 136, 153, 154, 170, 153, 123, 123, 107, 121, 107, 121, 167, 151, 183, 140, 151, 183, 140 },
    { 170, 154, 139, 153, 139, 123, 123, 63, 124, 166, 183, 140, 136, 153, 154, 166, 183, 140, 136, 153, 154, 166, 183, 140, 136, 153, 154, 170, 153, 138, 138, 122, 121, 122, 121, 167, 151, 183, 140, 151, 183, 140 },
};
static const int greater1_init[3][24] = {
    { 140, 92, 137, 138, 140, 152, 138, 139, 153, 74, 149, 92, 139, 107, 122, 152, 140, 179, 166, 182, 140, 227, 122, 197 },
    { 154, 196, 196, 167, 154, 152, 167, 182, 182, 134, 149, 136, 153, 121, 136, 137, 169, 194, 166, 167, 154, 167, 137, 182 },
    { 154, 196, 167, 167, 154, 152, 167, 182, 182, 134, 149, 136, 153, 121, 136, 122, 169, 208, 166, 167, 154, 152, 167, 182 },
};
static const int greater2_init[3][6] = {
    { 138, 153, 136, 167, 152, 152 },
    { 107, 167, 91, 122, 107, 167 },
    { 107, 167, 91, 107, 107, 167 },
};

void qwhevc_contexts_init(QwHevcContexts *ctx, int slice_type, int slice_qp)
{
    int t = slice_type == 2 ? 0 : (slice_type == 1 ? 1 : 2);
    int i;
    for (i = 0; i < 3; ++i)
        qwhevc_cabac_init_ctx(&ctx->split_cu[i], split_cu_init[t][i], slice_qp);
    qwhevc_cabac_init_ctx(&ctx->sao_merge, sao_merge_init[t], slice_qp);
    qwhevc_cabac_init_ctx(&ctx->sao_type, sao_type_init[t], slice_qp);
    qwhevc_cabac_init_ctx(&ctx->part_mode, part_mode_init[t * 3], slice_qp);
    qwhevc_cabac_init_ctx(&ctx->prev_intra, prev_intra_init[t], slice_qp);
    qwhevc_cabac_init_ctx(&ctx->intra_chroma, intra_chroma_init[t], slice_qp);
    qwhevc_cabac_init_ctx(&ctx->transquant_bypass, transquant_init[t], slice_qp);
    for (i = 0; i < 2; ++i) {
        qwhevc_cabac_init_ctx(&ctx->cu_qp_delta_abs[i], cu_qp_delta_init[i], slice_qp);
        qwhevc_cabac_init_ctx(&ctx->transform_skip[i], transform_skip_init[i], slice_qp);
        qwhevc_cabac_init_ctx(&ctx->cbf_luma[i], cbf_luma_init[(t == 0 ? 0 : 2) + i], slice_qp);
    }
    for (i = 0; i < 4; ++i)
        qwhevc_cabac_init_ctx(&ctx->cbf_chroma[i], cbf_chroma_init[t * 4 + i], slice_qp);
    for (i = 0; i < 3; ++i)
        qwhevc_cabac_init_ctx(&ctx->split_tx[i], split_tx_init[t * 3 + i], slice_qp);
    qwhevc_cabac_init_ctx(&ctx->rqt_root_cbf, rqt_root_init[0], slice_qp);
    for (i = 0; i < 18; ++i) {
        qwhevc_cabac_init_ctx(&ctx->last_sig_x[i], last_sig_init[t][i], slice_qp);
        qwhevc_cabac_init_ctx(&ctx->last_sig_y[i], last_sig_init[t][i], slice_qp);
    }
    for (i = 0; i < 4; ++i)
        qwhevc_cabac_init_ctx(&ctx->csbf[i], csbf_init[t * 4 + i], slice_qp);
    for (i = 0; i < 42; ++i)
        qwhevc_cabac_init_ctx(&ctx->sig_coeff[i], sig_coeff_init[t][i], slice_qp);
    qwhevc_cabac_init_ctx(&ctx->sig_coeff[42], sig_coeff_init[t][0], slice_qp);
    qwhevc_cabac_init_ctx(&ctx->sig_coeff[43], sig_coeff_init[t][0], slice_qp);
    for (i = 0; i < 24; ++i)
        qwhevc_cabac_init_ctx(&ctx->greater1[i], greater1_init[t][i], slice_qp);
    for (i = 0; i < 6; ++i)
        qwhevc_cabac_init_ctx(&ctx->greater2[i], greater2_init[t][i], slice_qp);
}
