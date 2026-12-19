/* HEVC VPS / SPS / PPS / slice segment header parsing (H.265 clause 7.3.2).
 *
 * Migrated from quirewise-image hevc_decoder.c (commit 96f97aa), with:
 *   - VPS parsing added,
 *   - structural validation and distinct truncation/malformed/unsupported
 *     status returns,
 *   - deblocking override flag handled as specified (only present when
 *     pps_deblocking_filter_override_enabled_flag is 1),
 *   - table/trailing checks for the slice header alignment bits.
 */
#include "hevc_internal.h"

#include <string.h>

static void parse_ptl(QwHevcBitReader *br, unsigned max_sub_layers_minus1,
                      QwHevcPtl *ptl)
{
    unsigned i;
    uint32_t present[8] = { 0 };
    ptl->profile_space = qwhevc_read_bits(br, 2);
    ptl->tier_flag = (int)qwhevc_read_bits(br, 1);
    ptl->profile_idc = qwhevc_read_bits(br, 5);
    (void)qwhevc_read_bits(br, 32); /* profile compatibility flags */
    (void)qwhevc_read_bits(br, 4);  /* source/constraint flags */
    (void)qwhevc_read_bits(br, 32);
    (void)qwhevc_read_bits(br, 11);
    (void)qwhevc_read_bits(br, 1);
    ptl->level_idc = qwhevc_read_bits(br, 8);
    if (max_sub_layers_minus1 > 0) {
        for (i = 0; i < max_sub_layers_minus1 && i < 8; ++i) {
            present[i] = qwhevc_read_bits(br, 1);
            present[i] |= qwhevc_read_bits(br, 1) << 1;
        }
        for (i = max_sub_layers_minus1; i < 8; ++i)
            (void)qwhevc_read_bits(br, 2);
        for (i = 0; i < max_sub_layers_minus1; ++i) {
            if (present[i] & 1u) {
                (void)qwhevc_read_bits(br, 2 + 1 + 5);
                (void)qwhevc_read_bits(br, 32);
                (void)qwhevc_read_bits(br, 4);
                (void)qwhevc_read_bits(br, 32);
                (void)qwhevc_read_bits(br, 11);
                (void)qwhevc_read_bits(br, 1);
            }
            if (present[i] & 2u) (void)qwhevc_read_bits(br, 8);
        }
    }
}

QwHevcStatus qwhevc_parse_vps(const uint8_t *rbsp, size_t rbsp_size,
                              QwHevcVps *vps)
{
    QwHevcBitReader br;
    QwHevcPtl ptl;
    uint32_t max_layers_minus1, max_sub_layers_minus1;
    uint32_t num_layer_sets;
    uint32_t max_layer_id;
    uint32_t i, j;
    if (!rbsp || !vps) return QWHEVC_ERR_INVALID_ARGUMENT;
    memset(vps, 0, sizeof(*vps));
    memset(&ptl, 0, sizeof(ptl));
    qwhevc_reader_init(&br, rbsp, rbsp_size);
    vps->vps_id = qwhevc_read_bits(&br, 4);
    (void)qwhevc_read_bits(&br, 1); /* base_layer_internal_flag */
    (void)qwhevc_read_bits(&br, 1); /* base_layer_available_flag */
    max_layers_minus1 = qwhevc_read_bits(&br, 6);
    max_sub_layers_minus1 = qwhevc_read_bits(&br, 3);
    vps->temporal_id_nesting = (int)qwhevc_read_bits(&br, 1);
    if (qwhevc_read_bits(&br, 16) != 0xffffu) return QWHEVC_ERR_INVALID_DATA;
    parse_ptl(&br, max_sub_layers_minus1, &ptl);
    vps->profile_space = ptl.profile_space;
    vps->profile_idc = ptl.profile_idc;
    vps->tier_flag = (uint32_t)ptl.tier_flag;
    vps->level_idc = ptl.level_idc;
    vps->max_layers = max_layers_minus1 + 1;
    vps->max_sub_layers = max_sub_layers_minus1 + 1;
    {
        uint32_t info_present = qwhevc_read_bits(&br, 1);
        uint32_t start = info_present ? 0 : max_sub_layers_minus1;
        if (max_sub_layers_minus1 > 7) return QWHEVC_ERR_INVALID_DATA;
        for (i = start; i <= max_sub_layers_minus1; ++i) {
            (void)qwhevc_read_ue(&br);
            (void)qwhevc_read_ue(&br);
            (void)qwhevc_read_ue(&br);
        }
    }
    max_layer_id = qwhevc_read_bits(&br, 6);
    num_layer_sets = qwhevc_read_ue(&br);
    if (num_layer_sets > 1024) return QWHEVC_ERR_INVALID_DATA;
    for (i = 1; i <= num_layer_sets; ++i)
        for (j = 0; j <= max_layer_id && j < 64; ++j)
            (void)qwhevc_read_bits(&br, 1);
    if (qwhevc_read_bits(&br, 1)) /* vps_timing_info_present_flag */
        return QWHEVC_ERR_UNSUPPORTED;
    if (qwhevc_read_bits(&br, 1)) /* vps_extension_flag */
        return QWHEVC_ERR_UNSUPPORTED;
    if (br.error) return qwhevc_reader_status(&br);
    if (max_layers_minus1 != 0) return QWHEVC_ERR_UNSUPPORTED;
    return QWHEVC_OK;
}

QwHevcStatus qwhevc_parse_sps(const uint8_t *rbsp, size_t rbsp_size,
                              QwHevcSps *sps)
{
    QwHevcBitReader br;
    QwHevcPtl ptl;
    uint32_t max_sub_layers_minus1;
    uint32_t chroma;
    uint32_t width;
    uint32_t height;
    if (!rbsp || !sps) return QWHEVC_ERR_INVALID_ARGUMENT;
    memset(sps, 0, sizeof(*sps));
    memset(&ptl, 0, sizeof(ptl));
    qwhevc_reader_init(&br, rbsp, rbsp_size);
    sps->vps_id = qwhevc_read_bits(&br, 4);
    max_sub_layers_minus1 = qwhevc_read_bits(&br, 3);
    sps->max_sub_layers = max_sub_layers_minus1 + 1;
    (void)qwhevc_read_bits(&br, 1); /* temporal_id_nesting */
    if (max_sub_layers_minus1 > 6) return QWHEVC_ERR_UNSUPPORTED;
    parse_ptl(&br, max_sub_layers_minus1, &ptl);
    sps->profile_space = ptl.profile_space;
    sps->profile_idc = ptl.profile_idc;
    sps->general_tier_flag = ptl.tier_flag;
    sps->level_idc = ptl.level_idc;
    sps->sps_id = qwhevc_read_ue(&br);
    chroma = qwhevc_read_ue(&br);
    if (chroma > 3) return QWHEVC_ERR_INVALID_DATA;
    if (chroma == 3)
        sps->separate_colour_plane = qwhevc_read_bits(&br, 1);
    sps->chroma_format_idc = chroma;
    width = qwhevc_read_ue(&br);
    height = qwhevc_read_ue(&br);
    if (width == 0 || height == 0 || width > 65536 || height > 65536)
        return QWHEVC_ERR_INVALID_DATA;
    if (qwhevc_read_bits(&br, 1)) {
        sps->has_conformance_window = 1;
        sps->conformance_window[0] = qwhevc_read_ue(&br);
        sps->conformance_window[1] = qwhevc_read_ue(&br);
        sps->conformance_window[2] = qwhevc_read_ue(&br);
        sps->conformance_window[3] = qwhevc_read_ue(&br);
    }
    sps->bit_depth_luma = qwhevc_read_ue(&br) + 8;
    sps->bit_depth_chroma = qwhevc_read_ue(&br) + 8;
    if (sps->bit_depth_luma > 16 || sps->bit_depth_chroma > 16)
        return QWHEVC_ERR_UNSUPPORTED;
    sps->log2_max_poc_lsb = qwhevc_read_ue(&br) + 4;
    if (sps->log2_max_poc_lsb < 4 || sps->log2_max_poc_lsb > 16)
        return QWHEVC_ERR_INVALID_DATA;
    {
        uint32_t order_info_present = qwhevc_read_bits(&br, 1);
        uint32_t i;
        for (i = order_info_present ? 0 : max_sub_layers_minus1;
             i <= max_sub_layers_minus1 && i < 8; ++i) {
            (void)qwhevc_read_ue(&br);
            (void)qwhevc_read_ue(&br);
            (void)qwhevc_read_ue(&br);
        }
    }
    sps->log2_min_cb_size = qwhevc_read_ue(&br) + 3;
    sps->log2_ctb_size = sps->log2_min_cb_size + qwhevc_read_ue(&br);
    sps->log2_min_tb_size = qwhevc_read_ue(&br) + 2;
    sps->log2_max_tb_size = sps->log2_min_tb_size + qwhevc_read_ue(&br);
    if (sps->log2_ctb_size > 6 || sps->log2_max_tb_size > 5)
        return QWHEVC_ERR_UNSUPPORTED;
    sps->max_transform_hierarchy_depth_inter = qwhevc_read_ue(&br);
    sps->max_transform_hierarchy_depth_intra = qwhevc_read_ue(&br);
    sps->scaling_list_enabled = (int)qwhevc_read_bits(&br, 1);
    if (sps->scaling_list_enabled) {
        if (qwhevc_read_bits(&br, 1)) return QWHEVC_ERR_UNSUPPORTED;
    }
    sps->amp_enabled = (int)qwhevc_read_bits(&br, 1);
    sps->sao_enabled = (int)qwhevc_read_bits(&br, 1);
    sps->pcm_enabled = (int)qwhevc_read_bits(&br, 1);
    if (sps->pcm_enabled) {
        (void)qwhevc_read_bits(&br, 4);
        (void)qwhevc_read_bits(&br, 4);
        sps->log2_min_ipcm_cb_size = qwhevc_read_ue(&br) + 3;
        sps->log2_max_ipcm_cb_size = qwhevc_read_ue(&br) + 3;
        (void)qwhevc_read_bits(&br, 1);
    }
    {
        uint32_t num_sets = qwhevc_read_ue(&br);
        uint32_t i;
        if (num_sets > 64) return QWHEVC_ERR_INVALID_DATA;
        sps->num_short_term_ref_pic_sets = num_sets;
        for (i = 0; i < num_sets; ++i) {
            int inter = 0;
            if (i != 0) inter = (int)qwhevc_read_bits(&br, 1);
            if (inter) return QWHEVC_ERR_UNSUPPORTED;
            {
                uint32_t neg = qwhevc_read_ue(&br);
                uint32_t pos = qwhevc_read_ue(&br);
                uint32_t k;
                if (neg > 16 || pos > 16) return QWHEVC_ERR_INVALID_DATA;
                for (k = 0; k < neg; ++k) {
                    (void)qwhevc_read_ue(&br);
                    (void)qwhevc_read_bits(&br, 1);
                }
                for (k = 0; k < pos; ++k) {
                    (void)qwhevc_read_ue(&br);
                    (void)qwhevc_read_bits(&br, 1);
                }
            }
        }
    }
    if (qwhevc_read_bits(&br, 1)) { /* long_term_ref_pics_present */
        uint32_t num = qwhevc_read_ue(&br);
        uint32_t i;
        if (num > 32) return QWHEVC_ERR_INVALID_DATA;
        for (i = 0; i < num; ++i) {
            (void)qwhevc_read_bits(&br, sps->log2_max_poc_lsb);
            (void)qwhevc_read_bits(&br, 1);
        }
    }
    sps->temporal_mvp_enabled = (int)qwhevc_read_bits(&br, 1);
    sps->strong_intra_smoothing_enabled = (int)qwhevc_read_bits(&br, 1);
    if (br.error) return qwhevc_reader_status(&br);
    {
        uint32_t sub_width = (chroma == 1 || chroma == 2) ? 2u : 1u;
        uint32_t sub_height = (chroma == 1) ? 2u : 1u;
        uint64_t crop_x = sps->has_conformance_window
                              ? (uint64_t)(sps->conformance_window[0] +
                                           sps->conformance_window[1]) * sub_width
                              : 0;
        uint64_t crop_y = sps->has_conformance_window
                              ? (uint64_t)(sps->conformance_window[2] +
                                           sps->conformance_window[3]) * sub_height
                              : 0;
        if (crop_x >= width || crop_y >= height) return QWHEVC_ERR_INVALID_DATA;
        sps->pic_width = width;
        sps->pic_height = height;
        sps->width = (uint32_t)(width - crop_x);
        sps->height = (uint32_t)(height - crop_y);
    }
    /* vui_parameters_present_flag: VUI is not interpreted by this decoder;
     * stop here (the fields needed for reconstruction have been read). */
    (void)qwhevc_read_bits(&br, 1);
    if (br.error) return qwhevc_reader_status(&br);
    return QWHEVC_OK;
}

QwHevcStatus qwhevc_parse_pps(const uint8_t *rbsp, size_t rbsp_size,
                              QwHevcPps *pps)
{
    QwHevcBitReader br;
    if (!rbsp || !pps) return QWHEVC_ERR_INVALID_ARGUMENT;
    memset(pps, 0, sizeof(*pps));
    qwhevc_reader_init(&br, rbsp, rbsp_size);
    pps->pps_id = qwhevc_read_ue(&br);
    pps->sps_id = qwhevc_read_ue(&br);
    pps->dependent_slice_segments_enabled = (int)qwhevc_read_bits(&br, 1);
    pps->output_flag_present = (int)qwhevc_read_bits(&br, 1);
    pps->num_extra_slice_header_bits = qwhevc_read_bits(&br, 3);
    pps->sign_data_hiding_enabled = (int)qwhevc_read_bits(&br, 1);
    pps->cabac_init_present = (int)qwhevc_read_bits(&br, 1);
    pps->num_ref_idx_l0_default_active = qwhevc_read_ue(&br) + 1;
    pps->num_ref_idx_l1_default_active = qwhevc_read_ue(&br) + 1;
    pps->init_qp = 26 + qwhevc_read_se(&br);
    pps->constrained_intra_pred = (int)qwhevc_read_bits(&br, 1);
    pps->transform_skip_enabled = (int)qwhevc_read_bits(&br, 1);
    if (pps->transform_skip_enabled)
        pps->log2_max_transform_skip_size = qwhevc_read_ue(&br) + 2;
    pps->cu_qp_delta_enabled = (int)qwhevc_read_bits(&br, 1);
    if (pps->cu_qp_delta_enabled)
        pps->diff_cu_qp_delta_depth = qwhevc_read_ue(&br);
    pps->cb_qp_offset = (int)qwhevc_read_se(&br);
    pps->cr_qp_offset = (int)qwhevc_read_se(&br);
    pps->slice_chroma_qp_offsets_present = (int)qwhevc_read_bits(&br, 1);
    pps->weighted_pred = (int)qwhevc_read_bits(&br, 1);
    pps->weighted_bipred = (int)qwhevc_read_bits(&br, 1);
    pps->transquant_bypass_enabled = (int)qwhevc_read_bits(&br, 1);
    pps->tiles_enabled = (int)qwhevc_read_bits(&br, 1);
    pps->entropy_coding_sync_enabled = (int)qwhevc_read_bits(&br, 1);
    pps->num_tile_columns = 1;
    pps->num_tile_rows = 1;
    if (pps->tiles_enabled) {
        uint32_t cols = qwhevc_read_ue(&br) + 1;
        uint32_t rows = qwhevc_read_ue(&br) + 1;
        int uniform = (int)qwhevc_read_bits(&br, 1);
        pps->num_tile_columns = cols;
        pps->num_tile_rows = rows;
        if (cols > 64 || rows > 64) return QWHEVC_ERR_INVALID_DATA;
        if (!uniform) {
            uint32_t k;
            for (k = 0; k + 1 < cols; ++k) (void)qwhevc_read_ue(&br);
            for (k = 0; k + 1 < rows; ++k) (void)qwhevc_read_ue(&br);
        }
        pps->loop_filter_across_tiles_enabled = (int)qwhevc_read_bits(&br, 1);
    } else {
        pps->loop_filter_across_tiles_enabled = 1;
    }
    pps->loop_filter_across_slices_enabled = (int)qwhevc_read_bits(&br, 1);
    pps->deblocking_filter_control_present = (int)qwhevc_read_bits(&br, 1);
    if (pps->deblocking_filter_control_present) {
        pps->deblocking_filter_override_enabled = (int)qwhevc_read_bits(&br, 1);
        pps->deblocking_filter_disabled = (int)qwhevc_read_bits(&br, 1);
        if (!pps->deblocking_filter_disabled) {
            pps->beta_offset_div2 = (int)qwhevc_read_se(&br);
            pps->tc_offset_div2 = (int)qwhevc_read_se(&br);
        }
    }
    if (qwhevc_read_bits(&br, 1)) /* pps_scaling_list_data_present */
        return QWHEVC_ERR_UNSUPPORTED;
    pps->lists_modification_present = (int)qwhevc_read_bits(&br, 1);
    pps->log2_parallel_merge_level = qwhevc_read_ue(&br) + 2;
    pps->slice_segment_header_extension_present = (int)qwhevc_read_bits(&br, 1);
    if (qwhevc_read_bits(&br, 1)) /* pps_extension_present */
        return QWHEVC_ERR_UNSUPPORTED;
    if (br.error) return qwhevc_reader_status(&br);
    return QWHEVC_OK;
}

QwHevcStatus qwhevc_parse_slice_header(const uint8_t *rbsp, size_t rbsp_size,
                                       unsigned nal_type, const QwHevcSps *sps,
                                       const QwHevcPps *pps,
                                       QwHevcSliceHeader *sh)
{
    QwHevcBitReader br;
    if (!rbsp || !sps || !pps || !sh) return QWHEVC_ERR_INVALID_ARGUMENT;
    memset(sh, 0, sizeof(*sh));
    qwhevc_reader_init(&br, rbsp, rbsp_size);
    sh->first_slice_segment_in_pic = (int)qwhevc_read_bits(&br, 1);
    if (nal_type >= 16 && nal_type <= 23)
        sh->no_output_of_prior_pics = (int)qwhevc_read_bits(&br, 1);
    sh->pps_id = qwhevc_read_ue(&br);
    if (!sh->first_slice_segment_in_pic) {
        if (br.error) return qwhevc_reader_status(&br);
        return QWHEVC_ERR_UNSUPPORTED;
    }
    if (pps->dependent_slice_segments_enabled)
        sh->dependent_slice_segment = (int)qwhevc_read_bits(&br, 1);
    if (sh->dependent_slice_segment) return QWHEVC_ERR_UNSUPPORTED;
    {
        uint32_t i;
        for (i = 0; i < pps->num_extra_slice_header_bits; ++i)
            (void)qwhevc_read_bits(&br, 1);
    }
    sh->slice_type = qwhevc_read_ue(&br);
    if (sh->slice_type > 2) return QWHEVC_ERR_INVALID_DATA;
    if (br.error) return qwhevc_reader_status(&br);
    if (sh->slice_type != 2) return QWHEVC_ERR_UNSUPPORTED;
    if (pps->output_flag_present) (void)qwhevc_read_bits(&br, 1);
    {
        uint32_t chroma_array_type =
            (sps->chroma_format_idc == 3 && sps->separate_colour_plane)
                ? 0u : sps->chroma_format_idc;
        if (sps->separate_colour_plane)
            (void)qwhevc_read_bits(&br, 2); /* colour_plane_id */
        if (nal_type != 19 && nal_type != 20) return QWHEVC_ERR_UNSUPPORTED;
        if (sps->sao_enabled) {
            sh->sao_luma = (int)qwhevc_read_bits(&br, 1);
            if (chroma_array_type != 0)
                sh->sao_chroma = (int)qwhevc_read_bits(&br, 1);
        }
        sh->slice_qp_delta = (int)qwhevc_read_se(&br);
        if (pps->slice_chroma_qp_offsets_present && chroma_array_type != 0) {
            sh->slice_cb_qp_offset = (int)qwhevc_read_se(&br);
            sh->slice_cr_qp_offset = (int)qwhevc_read_se(&br);
        }
    }
    if (pps->deblocking_filter_control_present) {
        int override = 0;
        if (pps->deblocking_filter_override_enabled)
            override = (int)qwhevc_read_bits(&br, 1);
        sh->deblocking_filter_override = override;
        if (override) {
            sh->deblocking_filter_disabled = (int)qwhevc_read_bits(&br, 1);
            if (!sh->deblocking_filter_disabled) {
                sh->beta_offset_div2 = (int)qwhevc_read_se(&br);
                sh->tc_offset_div2 = (int)qwhevc_read_se(&br);
            }
        } else {
            sh->deblocking_filter_disabled = pps->deblocking_filter_disabled;
            sh->beta_offset_div2 = pps->beta_offset_div2;
            sh->tc_offset_div2 = pps->tc_offset_div2;
        }
    } else {
        sh->deblocking_filter_disabled = 0;
    }
    if (pps->loop_filter_across_slices_enabled &&
        (sh->sao_luma || sh->sao_chroma || !sh->deblocking_filter_disabled))
        sh->loop_filter_across_slices = (int)qwhevc_read_bits(&br, 1);
    if (pps->tiles_enabled || pps->entropy_coding_sync_enabled) {
        uint32_t num = qwhevc_read_ue(&br);
        if (num > QWHEVC_MAX_ENTRY_POINTS) return QWHEVC_ERR_UNSUPPORTED;
        sh->num_entry_point_offsets = num;
        if (num > 0) {
            uint32_t offset_len = qwhevc_read_ue(&br) + 1;
            uint32_t i;
            if (offset_len > 32) return QWHEVC_ERR_INVALID_DATA;
            sh->offset_len = offset_len;
            for (i = 0; i < num; ++i)
                sh->entry_offset[i] = qwhevc_read_bits(&br, offset_len) + 1;
        }
    }
    if (pps->slice_segment_header_extension_present) {
        uint32_t len = qwhevc_read_ue(&br);
        uint32_t i;
        if (len > 256) return QWHEVC_ERR_INVALID_DATA;
        for (i = 0; i < len; ++i) (void)qwhevc_read_bits(&br, 1);
    }
    if (br.error) return qwhevc_reader_status(&br);
    /* byte_alignment(): alignment_bit_equal_to_one then zero bits. */
    if (qwhevc_read_bits(&br, 1) != 1) return QWHEVC_ERR_INVALID_DATA;
    while (br.bit_pos % 8 != 0) {
        if (qwhevc_read_bits(&br, 1) != 0) return QWHEVC_ERR_INVALID_DATA;
    }
    if (br.error) return qwhevc_reader_status(&br);
    sh->header_bits = qwhevc_bits_read(&br);
    return QWHEVC_OK;
}
