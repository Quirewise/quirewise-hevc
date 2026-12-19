/* HEVC VPS / SPS / PPS / slice header serialisation for the encoder.
 *
 * The encoder emits Main-compatible 8-bit 4:2:0 intra streams: one VPS, one
 * SPS, one PPS and one IDR_W_RADL slice per picture, 16x16 CTBs, 8x8 minimum
 * coding blocks, 8x8 luma / 4x4 chroma transform blocks, deblocking disabled
 * and SAO disabled. */
#include "hevc_internal.h"

#include <string.h>

typedef struct QwHevcLevelLimit {
    uint32_t level_idc;
    uint32_t max_luma_ps;
    uint32_t max_width;
    uint32_t max_height;
} QwHevcLevelLimit;

static const QwHevcLevelLimit qw_levels[] = {
    { 30,   36864,  176,  144 },
    { 60,  122880,  352,  288 },
    { 63,  122880,  352,  288 },
    { 90,  245760,  720,  576 },
    { 93,  552960, 1280,  720 },
    { 120, 2228224, 2048, 1088 },
    { 123, 2228224, 2048, 1088 },
    { 150, 8912896, 4096, 2160 },
    { 153, 8912896, 4096, 2160 },
    { 156, 8912896, 4096, 2160 },
    { 180, 35651584, 8192, 4320 },
    { 183, 35651584, 8192, 4320 },
    { 186, 35651584, 8192, 4320 }
};

uint32_t qwhevc_pick_level(uint32_t width, uint32_t height)
{
    size_t i;
    uint64_t pixels = (uint64_t)width * (uint64_t)height;
    for (i = 0; i < sizeof(qw_levels) / sizeof(qw_levels[0]); ++i) {
        if (width <= qw_levels[i].max_width &&
            height <= qw_levels[i].max_height &&
            pixels <= qw_levels[i].max_luma_ps)
            return qw_levels[i].level_idc;
    }
    return 186;
}

static void write_ptl_main(QwHevcBitWriter *bw, uint32_t level_idc)
{
    qwhevc_bw_put(bw, 0, 2);          /* general_profile_space */
    qwhevc_bw_put(bw, 0, 1);          /* general_tier_flag */
    qwhevc_bw_put(bw, 1, 5);          /* general_profile_idc = Main */
    qwhevc_bw_put(bw, 0x40000000u, 32); /* compatibility: Main only */
    qwhevc_bw_put(bw, 1, 1);          /* progressive_source */
    qwhevc_bw_put(bw, 0, 1);          /* interlaced_source */
    qwhevc_bw_put(bw, 1, 1);          /* non_packed_constraint */
    qwhevc_bw_put(bw, 1, 1);          /* frame_only_constraint */
    qwhevc_bw_put(bw, 0, 32);         /* reserved_zero_43bits (hi) */
    qwhevc_bw_put(bw, 0, 11);         /* reserved_zero_43bits (lo) */
    qwhevc_bw_put(bw, 0, 1);          /* general_inbld_flag */
    qwhevc_bw_put(bw, level_idc, 8);
}

QwHevcStatus qwhevc_write_vps(QwHevcBuf *out, const QwHevcVps *vps)
{
    QwHevcBuf rbsp;
    QwHevcBitWriter bw;
    if (!out || !vps) return QWHEVC_ERR_INVALID_ARGUMENT;
    qwhevc_buf_init(&rbsp);
    qwhevc_bw_init(&bw, &rbsp);
    qwhevc_bw_put(&bw, 0, 4);  /* vps_video_parameter_set_id */
    qwhevc_bw_put(&bw, 1, 1);  /* base_layer_internal_flag */
    qwhevc_bw_put(&bw, 1, 1);  /* base_layer_available_flag */
    qwhevc_bw_put(&bw, 0, 6);  /* vps_max_layers_minus1 */
    qwhevc_bw_put(&bw, 0, 3);  /* vps_max_sub_layers_minus1 */
    qwhevc_bw_put(&bw, 1, 1);  /* vps_temporal_id_nesting_flag */
    qwhevc_bw_put(&bw, 0xffffu, 16);
    write_ptl_main(&bw, vps->level_idc);
    qwhevc_bw_put(&bw, 0, 1);  /* vps_sub_layer_ordering_info_present */
    qwhevc_bw_put_ue(&bw, 2);  /* vps_max_dec_pic_buffering_minus1 */
    qwhevc_bw_put_ue(&bw, 0);  /* vps_max_num_reorder_pics */
    qwhevc_bw_put_ue(&bw, 0);  /* vps_max_latency_increase_plus1 */
    qwhevc_bw_put(&bw, 0, 6);  /* vps_max_layer_id */
    qwhevc_bw_put_ue(&bw, 0);  /* vps_num_layer_sets_minus1 */
    qwhevc_bw_put(&bw, 0, 1);  /* vps_timing_info_present_flag */
    qwhevc_bw_put(&bw, 0, 1);  /* vps_extension_flag */
    qwhevc_bw_put_trailing(&bw);
    if (bw.error || rbsp.error || !qwhevc_write_nal(out, 32, rbsp.data, rbsp.size)) {
        qwhevc_buf_free(&rbsp);
        return QWHEVC_ERR_RESOURCE;
    }
    qwhevc_buf_free(&rbsp);
    return QWHEVC_OK;
}

QwHevcStatus qwhevc_write_sps(QwHevcBuf *out, const QwHevcSps *sps)
{
    QwHevcBuf rbsp;
    QwHevcBitWriter bw;
    uint32_t right = 0, bottom = 0;
    if (!out || !sps) return QWHEVC_ERR_INVALID_ARGUMENT;
    if (sps->chroma_format_idc != 1) return QWHEVC_ERR_UNSUPPORTED;
    if (sps->pic_width < sps->width || sps->pic_height < sps->height)
        return QWHEVC_ERR_INVALID_ARGUMENT;
    if ((sps->pic_width - sps->width) % 2 != 0 ||
        (sps->pic_height - sps->height) % 2 != 0)
        return QWHEVC_ERR_INVALID_ARGUMENT;
    right = (sps->pic_width - sps->width) / 2;
    bottom = (sps->pic_height - sps->height) / 2;
    qwhevc_buf_init(&rbsp);
    qwhevc_bw_init(&bw, &rbsp);
    qwhevc_bw_put(&bw, 0, 4);  /* sps_video_parameter_set_id */
    qwhevc_bw_put(&bw, 0, 3);  /* sps_max_sub_layers_minus1 */
    qwhevc_bw_put(&bw, 1, 1);  /* sps_temporal_id_nesting_flag */
    write_ptl_main(&bw, sps->level_idc);
    qwhevc_bw_put_ue(&bw, 0);  /* sps_seq_parameter_set_id */
    qwhevc_bw_put_ue(&bw, 1);  /* chroma_format_idc = 4:2:0 */
    qwhevc_bw_put_ue(&bw, sps->pic_width);
    qwhevc_bw_put_ue(&bw, sps->pic_height);
    if (right || bottom) {
        qwhevc_bw_put(&bw, 1, 1);  /* conformance_window_flag */
        qwhevc_bw_put_ue(&bw, 0);  /* conf_win_left_offset */
        qwhevc_bw_put_ue(&bw, right);  /* conf_win_right_offset */
        qwhevc_bw_put_ue(&bw, 0);  /* conf_win_top_offset */
        qwhevc_bw_put_ue(&bw, bottom); /* conf_win_bottom_offset */
    } else {
        qwhevc_bw_put(&bw, 0, 1);  /* conformance_window_flag */
    }
    qwhevc_bw_put_ue(&bw, 0);  /* bit_depth_luma_minus8 */
    qwhevc_bw_put_ue(&bw, 0);  /* bit_depth_chroma_minus8 */
    qwhevc_bw_put_ue(&bw, 0);  /* log2_max_pic_order_cnt_lsb_minus4 */
    qwhevc_bw_put(&bw, 0, 1);  /* sps_sub_layer_ordering_info_present */
    qwhevc_bw_put_ue(&bw, 2);  /* sps_max_dec_pic_buffering_minus1 */
    qwhevc_bw_put_ue(&bw, 0);  /* sps_max_num_reorder_pics */
    qwhevc_bw_put_ue(&bw, 0);  /* sps_max_latency_increase_plus1 */
    qwhevc_bw_put_ue(&bw, 0);  /* log2_min_luma_coding_block_size_minus3 */
    qwhevc_bw_put_ue(&bw, 1);  /* log2_diff_max_min_luma_coding_block_size (4) */
    qwhevc_bw_put_ue(&bw, 0);  /* log2_min_luma_transform_block_size_minus2 */
    qwhevc_bw_put_ue(&bw, 1);  /* log2_diff_max_min_luma_transform_block_size (3) */
    qwhevc_bw_put_ue(&bw, 0);  /* max_transform_hierarchy_depth_inter */
    qwhevc_bw_put_ue(&bw, 0);  /* max_transform_hierarchy_depth_intra */
    qwhevc_bw_put(&bw, 0, 1);  /* scaling_list_enabled_flag */
    qwhevc_bw_put(&bw, 0, 1);  /* amp_enabled_flag */
    qwhevc_bw_put(&bw, 0, 1);  /* sample_adaptive_offset_enabled_flag */
    qwhevc_bw_put(&bw, 0, 1);  /* pcm_enabled_flag */
    qwhevc_bw_put_ue(&bw, 0);  /* num_short_term_ref_pic_sets */
    qwhevc_bw_put(&bw, 0, 1);  /* long_term_ref_pics_present_flag */
    qwhevc_bw_put(&bw, 0, 1);  /* sps_temporal_mvp_enabled_flag */
    qwhevc_bw_put(&bw, 1, 1);  /* strong_intra_smoothing_enabled_flag */
    qwhevc_bw_put(&bw, 0, 1);  /* vui_parameters_present_flag */
    qwhevc_bw_put(&bw, 0, 1);  /* sps_extension_present_flag */
    qwhevc_bw_put_trailing(&bw);
    if (bw.error || rbsp.error || !qwhevc_write_nal(out, 33, rbsp.data, rbsp.size)) {
        qwhevc_buf_free(&rbsp);
        return QWHEVC_ERR_RESOURCE;
    }
    qwhevc_buf_free(&rbsp);
    return QWHEVC_OK;
}

QwHevcStatus qwhevc_write_pps(QwHevcBuf *out, const QwHevcPps *pps)
{
    QwHevcBuf rbsp;
    QwHevcBitWriter bw;
    if (!out || !pps) return QWHEVC_ERR_INVALID_ARGUMENT;
    qwhevc_buf_init(&rbsp);
    qwhevc_bw_init(&bw, &rbsp);
    qwhevc_bw_put_ue(&bw, 0);  /* pps_pic_parameter_set_id */
    qwhevc_bw_put_ue(&bw, 0);  /* pps_seq_parameter_set_id */
    qwhevc_bw_put(&bw, 0, 1);  /* dependent_slice_segments_enabled */
    qwhevc_bw_put(&bw, 0, 1);  /* output_flag_present */
    qwhevc_bw_put(&bw, 0, 3);  /* num_extra_slice_header_bits */
    qwhevc_bw_put(&bw, 0, 1);  /* sign_data_hiding_enabled */
    qwhevc_bw_put(&bw, 0, 1);  /* cabac_init_present */
    qwhevc_bw_put_ue(&bw, 0);  /* num_ref_idx_l0_default_active_minus1 */
    qwhevc_bw_put_ue(&bw, 0);  /* num_ref_idx_l1_default_active_minus1 */
    qwhevc_bw_put_se(&bw, 0);  /* init_qp_minus26 */
    qwhevc_bw_put(&bw, 0, 1);  /* constrained_intra_pred_flag */
    qwhevc_bw_put(&bw, 0, 1);  /* transform_skip_enabled_flag */
    qwhevc_bw_put(&bw, 0, 1);  /* cu_qp_delta_enabled_flag */
    qwhevc_bw_put_se(&bw, 0);  /* pps_cb_qp_offset */
    qwhevc_bw_put_se(&bw, 0);  /* pps_cr_qp_offset */
    qwhevc_bw_put(&bw, 0, 1);  /* pps_slice_chroma_qp_offsets_present */
    qwhevc_bw_put(&bw, 0, 1);  /* weighted_pred_flag */
    qwhevc_bw_put(&bw, 0, 1);  /* weighted_bipred_flag */
    qwhevc_bw_put(&bw, 0, 1);  /* transquant_bypass_enabled_flag */
    qwhevc_bw_put(&bw, 0, 1);  /* tiles_enabled_flag */
    qwhevc_bw_put(&bw, 0, 1);  /* entropy_coding_sync_enabled_flag */
    qwhevc_bw_put(&bw, 0, 1);  /* pps_loop_filter_across_slices_enabled */
    qwhevc_bw_put(&bw, 1, 1);  /* deblocking_filter_control_present_flag */
    qwhevc_bw_put(&bw, 1, 1);  /* deblocking_filter_override_enabled_flag */
    qwhevc_bw_put(&bw, 1, 1);  /* pps_deblocking_filter_disabled_flag */
    qwhevc_bw_put(&bw, 0, 1);  /* pps_scaling_list_data_present_flag */
    qwhevc_bw_put(&bw, 0, 1);  /* lists_modification_present_flag */
    qwhevc_bw_put_ue(&bw, 0);  /* log2_parallel_merge_level_minus2 */
    qwhevc_bw_put(&bw, 0, 1);  /* slice_segment_header_extension_present */
    qwhevc_bw_put(&bw, 0, 1);  /* pps_extension_present_flag */
    qwhevc_bw_put_trailing(&bw);
    if (bw.error || rbsp.error || !qwhevc_write_nal(out, 34, rbsp.data, rbsp.size)) {
        qwhevc_buf_free(&rbsp);
        return QWHEVC_ERR_RESOURCE;
    }
    qwhevc_buf_free(&rbsp);
    return QWHEVC_OK;
}

QwHevcStatus qwhevc_write_slice_header_rbsp(QwHevcBuf *rbsp, unsigned nal_type,
                                            const QwHevcSps *sps,
                                            const QwHevcPps *pps,
                                            const QwHevcSliceHeader *sh)
{
    QwHevcBitWriter bw;
    if (!rbsp || !sps || !pps || !sh) return QWHEVC_ERR_INVALID_ARGUMENT;
    if (nal_type != 19) return QWHEVC_ERR_UNSUPPORTED;
    qwhevc_bw_init(&bw, rbsp);
    qwhevc_bw_put(&bw, 1, 1);              /* first_slice_segment_in_pic_flag */
    qwhevc_bw_put(&bw, 0, 1);              /* no_output_of_prior_pics_flag */
    qwhevc_bw_put_ue(&bw, 0);              /* slice_pic_parameter_set_id */
    qwhevc_bw_put_ue(&bw, 2);              /* slice_type = I */
    /* (sps_sao_enabled_flag is 0, so no SAO flags; IDR: no POC/RPS.) */
    qwhevc_bw_put_se(&bw, sh->slice_qp_delta);
    /* pps_slice_chroma_qp_offsets_present_flag = 0 */
    /* pps_deblocking_filter_control_present_flag = 1,
     * pps_deblocking_filter_override_enabled_flag = 1: override flag = 0 so
     * the PPS default (disabled) applies. */
    qwhevc_bw_put(&bw, 0, 1);
    /* pps_loop_filter_across_slices_enabled_flag = 0 */
    /* tiles / entropy_coding_sync disabled */
    /* slice_segment_header_extension_present_flag = 0 */
    /* byte_alignment() */
    qwhevc_bw_put(&bw, 1, 1);
    while (bw.bit_count != 0) qwhevc_bw_put(&bw, 0, 1);
    if (bw.error || rbsp->error) return QWHEVC_ERR_RESOURCE;
    return QWHEVC_OK;
}
