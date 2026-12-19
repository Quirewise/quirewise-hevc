/* Internal shared definitions for quirewise-hevc. Not installed. */
#ifndef QUIREWISE_HEVC_INTERNAL_H
#define QUIREWISE_HEVC_INTERNAL_H

#include <stddef.h>
#include <stdint.h>

#include "quirewise/hevc/hevc.h"

#define QWHEVC_MAX_SPS 8
#define QWHEVC_MAX_PPS 8
#define QWHEVC_MAX_VPS 4
#define QWHEVC_MAX_TB_LOG2 5
#define QWHEVC_MAX_TU_COEFFS 1024
#define QWHEVC_MAX_ENTRY_POINTS 256

/* ---------------- bitstream ---------------- */

typedef struct QwHevcBitReader {
    const uint8_t *data;
    size_t size;
    size_t bit_pos;
    int error;
    int eof;
} QwHevcBitReader;

typedef struct QwHevcBuf {
    uint8_t *data;
    size_t size;
    size_t cap;
    int error;
} QwHevcBuf;

typedef struct QwHevcBitWriter {
    QwHevcBuf *buf;
    uint32_t bit_buf;
    int bit_count;
    int error;
} QwHevcBitWriter;

void qwhevc_buf_init(QwHevcBuf *buf);
void qwhevc_buf_free(QwHevcBuf *buf);
int qwhevc_buf_push(QwHevcBuf *buf, uint8_t byte);
int qwhevc_buf_append(QwHevcBuf *buf, const void *data, size_t size);

void qwhevc_bw_init(QwHevcBitWriter *bw, QwHevcBuf *buf);
int qwhevc_bw_put(QwHevcBitWriter *bw, uint32_t value, unsigned bits);
int qwhevc_bw_put_ue(QwHevcBitWriter *bw, uint32_t value);
int qwhevc_bw_put_se(QwHevcBitWriter *bw, int32_t value);
int qwhevc_bw_put_trailing(QwHevcBitWriter *bw);

void qwhevc_reader_init(QwHevcBitReader *br, const uint8_t *data, size_t size);
uint32_t qwhevc_read_bits(QwHevcBitReader *br, unsigned n);
uint32_t qwhevc_read_ue(QwHevcBitReader *br);
int32_t qwhevc_read_se(QwHevcBitReader *br);
size_t qwhevc_bits_read(const QwHevcBitReader *br);
QwHevcStatus qwhevc_reader_status(const QwHevcBitReader *br);

/* NAL unit / RBSP helpers. */
typedef struct QwHevcNalUnit {
    const uint8_t *ebsp;
    size_t ebsp_size;
    unsigned nal_type;
    unsigned layer_id;
    unsigned temporal_id_plus1;
} QwHevcNalUnit;

/* Finds the next Annex-B NAL unit. Returns 1 on success, 0 at end of input,
 * -1 on malformed leading data. */
int qwhevc_annexb_next(const uint8_t **cursor, const uint8_t *end,
                       QwHevcNalUnit *nal);
/* Removes emulation prevention bytes. Returns RBSP size; sets *truncated when
 * a trailing 0x000003 prefix is incomplete or output capacity is too small. */
size_t qwhevc_nal_to_rbsp(const uint8_t *nal, size_t nal_size,
                          uint8_t *rbsp, size_t capacity, int *truncated);
/* Writes a start code, 2-byte NAL header and emulation-prevented RBSP. */
int qwhevc_write_nal(QwHevcBuf *out, unsigned nal_type,
                     const uint8_t *rbsp, size_t rbsp_size);

/* ---------------- parameter sets ---------------- */

typedef struct QwHevcVps {
    uint32_t vps_id;
    uint32_t max_layers;
    uint32_t max_sub_layers;
    uint32_t profile_space;
    uint32_t profile_idc;
    uint32_t tier_flag;
    uint32_t level_idc;
    int temporal_id_nesting;
} QwHevcVps;

typedef struct QwHevcPtl {
    uint32_t profile_space;
    uint32_t profile_idc;
    uint32_t tier_flag;
    uint32_t level_idc;
    int level_present;
} QwHevcPtl;

typedef struct QwHevcSps {
    uint32_t sps_id;
    uint32_t vps_id;
    uint32_t pic_width;
    uint32_t pic_height;
    uint32_t width;
    uint32_t height;
    uint32_t chroma_format_idc;
    uint32_t separate_colour_plane;
    uint32_t bit_depth_luma;
    uint32_t bit_depth_chroma;
    uint32_t log2_max_poc_lsb;
    uint32_t max_sub_layers;
    uint32_t profile_space;
    uint32_t profile_idc;
    uint32_t level_idc;
    int general_tier_flag;
    uint32_t conformance_window[4];
    int has_conformance_window;
    uint32_t log2_min_cb_size;
    uint32_t log2_ctb_size;
    uint32_t log2_min_tb_size;
    uint32_t log2_max_tb_size;
    uint32_t max_transform_hierarchy_depth_inter;
    uint32_t max_transform_hierarchy_depth_intra;
    int scaling_list_enabled;
    int amp_enabled;
    int sao_enabled;
    int pcm_enabled;
    uint32_t log2_min_ipcm_cb_size;
    uint32_t log2_max_ipcm_cb_size;
    int temporal_mvp_enabled;
    int strong_intra_smoothing_enabled;
    uint32_t num_short_term_ref_pic_sets;
} QwHevcSps;

typedef struct QwHevcPps {
    uint32_t pps_id;
    uint32_t sps_id;
    int dependent_slice_segments_enabled;
    int output_flag_present;
    uint32_t num_extra_slice_header_bits;
    int sign_data_hiding_enabled;
    int cabac_init_present;
    int init_qp;
    int constrained_intra_pred;
    int transform_skip_enabled;
    uint32_t log2_max_transform_skip_size;
    int cu_qp_delta_enabled;
    uint32_t diff_cu_qp_delta_depth;
    int cb_qp_offset;
    int cr_qp_offset;
    int slice_chroma_qp_offsets_present;
    int weighted_pred;
    int weighted_bipred;
    int transquant_bypass_enabled;
    int tiles_enabled;
    int entropy_coding_sync_enabled;
    uint32_t num_tile_columns;
    uint32_t num_tile_rows;
    int loop_filter_across_tiles_enabled;
    int loop_filter_across_slices_enabled;
    int deblocking_filter_control_present;
    int deblocking_filter_override_enabled;
    int deblocking_filter_disabled;
    int beta_offset_div2;
    int tc_offset_div2;
    int slice_cb_qp_offset;
    int slice_cr_qp_offset;
    uint32_t num_ref_idx_l0_default_active;
    uint32_t num_ref_idx_l1_default_active;
    int lists_modification_present;
    uint32_t log2_parallel_merge_level;
    int slice_segment_header_extension_present;
} QwHevcPps;

typedef struct QwHevcSliceHeader {
    int first_slice_segment_in_pic;
    int no_output_of_prior_pics;
    int dependent_slice_segment;
    uint32_t pps_id;
    uint32_t slice_type; /* 0 B, 1 P, 2 I */
    int sao_luma;
    int sao_chroma;
    int slice_qp_delta;
    int deblocking_filter_override;
    int deblocking_filter_disabled;
    int beta_offset_div2;
    int tc_offset_div2;
    int slice_cb_qp_offset;
    int slice_cr_qp_offset;
    int loop_filter_across_slices;
    uint32_t num_entry_point_offsets;
    uint32_t offset_len;
    uint32_t entry_offset[QWHEVC_MAX_ENTRY_POINTS];
    size_t header_bits;
} QwHevcSliceHeader;

QwHevcStatus qwhevc_parse_vps(const uint8_t *rbsp, size_t rbsp_size,
                              QwHevcVps *vps);
QwHevcStatus qwhevc_parse_sps(const uint8_t *rbsp, size_t rbsp_size,
                              QwHevcSps *sps);
QwHevcStatus qwhevc_parse_pps(const uint8_t *rbsp, size_t rbsp_size,
                              QwHevcPps *pps);
QwHevcStatus qwhevc_parse_slice_header(const uint8_t *rbsp, size_t rbsp_size,
                                       unsigned nal_type, const QwHevcSps *sps,
                                       const QwHevcPps *pps,
                                       QwHevcSliceHeader *sh);

/* Serialises headers used by the encoder. */
QwHevcStatus qwhevc_write_vps(QwHevcBuf *out, const QwHevcVps *vps);
QwHevcStatus qwhevc_write_sps(QwHevcBuf *out, const QwHevcSps *sps);
QwHevcStatus qwhevc_write_pps(QwHevcBuf *out, const QwHevcPps *pps);
/* Writes a byte-aligned slice segment header RBSP (without NAL header); the
 * caller appends the CABAC payload and writes the NAL unit. */
QwHevcStatus qwhevc_write_slice_header_rbsp(QwHevcBuf *rbsp, unsigned nal_type,
                                            const QwHevcSps *sps,
                                            const QwHevcPps *pps,
                                            const QwHevcSliceHeader *sh);
uint32_t qwhevc_pick_level(uint32_t width, uint32_t height);

/* ---------------- CABAC ---------------- */

typedef struct QwHevcCabac {
    const uint8_t *data;
    size_t size;
    size_t pos;
    uint32_t range;
    uint32_t value;
    int bits_needed;
    int error;
    int eof;
} QwHevcCabac;

void qwhevc_cabac_init(QwHevcCabac *c, const uint8_t *data, size_t size);
void qwhevc_cabac_init_ctx(uint8_t *ctx, int init_value, int slice_qp);
int qwhevc_cabac_bin(QwHevcCabac *c, uint8_t *ctx);
int qwhevc_cabac_bypass(QwHevcCabac *c);
int qwhevc_cabac_term(QwHevcCabac *c);
int qwhevc_cabac_fl_bypass(QwHevcCabac *c, int n);

typedef struct QwHevcCabacEnc {
    QwHevcBuf *out;
    uint64_t low;
    uint64_t high;
    uint32_t range;
    uint32_t bit_buf;
    int bit_count;
    int pending;
    int error;
} QwHevcCabacEnc;

void qwhevc_cabac_enc_init(QwHevcCabacEnc *e, QwHevcBuf *out);
void qwhevc_cabac_enc_bin(QwHevcCabacEnc *e, uint8_t *ctx, int bin);
void qwhevc_cabac_enc_bypass(QwHevcCabacEnc *e, int bin);
void qwhevc_cabac_enc_term(QwHevcCabacEnc *e, int bin);
void qwhevc_cabac_enc_fl_bypass(QwHevcCabacEnc *e, int value, int n);
QwHevcStatus qwhevc_cabac_enc_finish(QwHevcCabacEnc *e);

/* ---------------- contexts ---------------- */

typedef struct QwHevcContexts {
    uint8_t split_cu[3];
    uint8_t sao_merge;
    uint8_t sao_type;
    uint8_t part_mode;
    uint8_t prev_intra;
    uint8_t intra_chroma;
    uint8_t cu_qp_delta_abs[2];
    uint8_t transquant_bypass;
    uint8_t transform_skip[2];
    uint8_t cbf_luma[2];
    uint8_t cbf_chroma[4];
    uint8_t split_tx[3];
    uint8_t rqt_root_cbf;
    uint8_t last_sig_x[18];
    uint8_t last_sig_y[18];
    uint8_t csbf[4];
    uint8_t sig_coeff[44];
    uint8_t greater1[24];
    uint8_t greater2[6];
} QwHevcContexts;

void qwhevc_contexts_init(QwHevcContexts *ctx, int slice_type, int slice_qp);

/* ---------------- tables / scans ---------------- */

const int8_t (*qwhevc_idct32(void))[32];
const int8_t (*qwhevc_dst4(void))[4];
const int (*qwhevc_angle_table(void))[33]; /* [0][mode-2] */
const int *qwhevc_inv_angle_table(void);
int qwhevc_intra_scan_idx(int log2_size, int c_idx, int mode);
void qwhevc_scan_order(int sb_log2, int scan_idx, int8_t (*pos)[2]);
int qwhevc_scan_index(int sb_log2, int scan_idx, int x, int y);
const uint8_t *qwhevc_sig_ctx(int log2_size, int c_idx, int scan_idx, int prev);

/* ---------------- transform / prediction / recon ---------------- */

void qwhevc_dequant_block(const int16_t *values, const uint16_t *positions,
                          int n, int qp, int log2_size, int32_t *coeff);
void qwhevc_idct_block(const int32_t *coeff, int log2_size, int use_dst,
                       int16_t *res);
/* Forward orthonormal DCT-II expressed in the scaled domain of the inverse
 * transform: out = B * residual * B^T, where B is the scaled inverse
 * transform basis. Quantisation divides out the B scaling. */
void qwhevc_forward_transform(const int16_t *residual, int log2_size,
                              int64_t *out);
int qwhevc_quantize_coeff(int64_t scaled, int log2_size, int qp);
int qwhevc_dequant_level(int level, int qp, int log2_size);

void qwhevc_intra_predict(uint8_t *plane, int stride, int w, int h, int x, int y,
                          int n, int mode, const uint8_t *grid, int gw, int gh,
                          int strong_smoothing, int is_luma);
void qwhevc_mark_cells(uint8_t *grid, int gw, int gh, int x, int y, int size);

/* ---------------- decoder / reconstruction engine ---------------- */

typedef struct QwHevcRecon QwHevcRecon;

QwHevcRecon *qwhevc_recon_create(int width, int height);
void qwhevc_recon_set_flags(QwHevcRecon *r, int strong_smoothing);
void qwhevc_recon_set_chroma_qp(QwHevcRecon *r, int cb_off, int cr_off);
void qwhevc_recon_set_db_chroma_qp(QwHevcRecon *r, int cb_off, int cr_off);
void qwhevc_recon_set_deblocking(QwHevcRecon *r, int enabled);
void qwhevc_recon_destroy(QwHevcRecon *r);
void qwhevc_recon_cu(QwHevcRecon *r, int x, int y, int log2_size, int part_mode,
                     const int *luma_modes, int num_pb, int chroma_mode);
void qwhevc_recon_tu(QwHevcRecon *r, int x0, int y0, int log2_size, int c_idx,
                     int qp, const int16_t *values, const uint16_t *positions,
                     int n);
int qwhevc_recon_finish(QwHevcRecon *r);
const uint8_t *qwhevc_recon_plane(const QwHevcRecon *r, int component);
int qwhevc_recon_width(const QwHevcRecon *r, int component);

/* Decoder syntax state (migrated from Image HEVC decoder). */
typedef struct QwHevcSaoInfo {
    uint32_t type_idx[3];
    int offset[3][4];
    int band_position[3];
    int eo_class[3];
    int merge_left;
    int merge_up;
} QwHevcSaoInfo;

typedef struct QwHevcDecoder {
    const QwHevcSps *sps;
    const QwHevcPps *pps;
    QwHevcCabac cab;
    QwHevcContexts ctx;
    int slice_type;
    int slice_qp;
    int cu_qp;
    int last_qpy;
    int qg_x, qg_y;
    int cur_cu_log2;
    int qg_pred;
    uint8_t *qp_grid;
    int qp_stride;
    uint8_t *qpy_cu;
    int qpy_stride;
    int sao_luma;
    int sao_chroma;
    uint8_t *ct_depth;
    int depth_stride;
    uint8_t *intra_mode;
    QwHevcSaoInfo *sao_map;
    int sao_stride;
    uint8_t *chroma_mode;
    int mode_stride;
    int coeffs[32 * 32];
    int num_coeffs;
    int cu_qp_delta_coded;
    int end_of_slice;
    QwHevcRecon *recon;
} QwHevcDecoder;

void qwhevc_decoder_init(QwHevcDecoder *dec, const QwHevcSps *sps,
                         const QwHevcPps *pps, const uint8_t *cabac_data,
                         size_t cabac_size, int slice_type, int slice_qp,
                         int sao_luma, int sao_chroma);
void qwhevc_decoder_free(QwHevcDecoder *dec);
int qwhevc_decode_ctu(QwHevcDecoder *dec, int ctb_x, int ctb_y);
void qwhevc_decoder_start_substream(QwHevcDecoder *dec, const uint8_t *data,
                                    size_t size, const QwHevcContexts *ctx_in);
void qwhevc_sao_apply(const QwHevcSps *sps, const QwHevcDecoder *dec);

/* Encoder-facing helpers that mirror decoder CU prediction selection. */
void qwhevc_luma_candidates(const QwHevcDecoder *dec, int x, int y, int cand[3]);
int qwhevc_mode_to_rem(int mode, const int cand[3]);

/* ---------------- parsed stream container ---------------- */

typedef struct QwHevcParsedStream {
    QwHevcVps vps[QWHEVC_MAX_VPS];
    uint32_t vps_count;
    uint32_t vps_present_mask;
    QwHevcSps sps[QWHEVC_MAX_SPS];
    uint32_t sps_count;
    uint32_t sps_present_mask;
    QwHevcPps pps[QWHEVC_MAX_PPS];
    uint32_t pps_count;
    uint32_t pps_present_mask;
    uint32_t active_sps;
    uint32_t active_pps;
    QwHevcSliceHeader sh;
    const uint8_t *slice_rbsp;
    size_t slice_rbsp_size;
    size_t slice_header_bytes;
    const uint8_t *slice_body;
    size_t slice_body_size;
    uint8_t *owned_slice_rbsp;
    uint32_t nal_count;
    uint32_t slice_count;
    uint32_t first_nal_type;
    uint32_t first_slice_type;
    uint32_t slice_nal_type;
    uint32_t num_entry_point_offsets;
    int saw_vui;
    int saw_extension;
} QwHevcParsedStream;

/* Parses the whole stream structurally. Returns OK when a supported stream
 * can be decoded; UNSUPPORTED when the stream is well formed but outside the
 * supported subset; INVALID/TRUNCATED/RESOURCE for bad input. `parsed` is
 * always initialised and partially filled when possible. */
QwHevcStatus qwhevc_parse_internal(const uint8_t *data, size_t size,
                                   QwHevcParsedStream *parsed);
QwHevcStatus qwhevc_validate_supported(const QwHevcParsedStream *parsed);
QwHevcStatus qwhevc_decode_parsed(const QwHevcParsedStream *parsed,
                                  uint32_t max_dimension, uint32_t max_pixels,
                                  QwHevcFrame *frame);
QwHevcStatus qwhevc_encode_internal(const QwHevcImage *image, int qp,
                                    QwHevcBuf *out);
void qwhevc_parsed_free(QwHevcParsedStream *parsed);
const QwHevcSps *qwhevc_parsed_sps(const QwHevcParsedStream *parsed);
const QwHevcPps *qwhevc_parsed_pps(const QwHevcParsedStream *parsed);

#endif
