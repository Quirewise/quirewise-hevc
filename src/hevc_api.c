/* Public API glue for quirewise-hevc: versioning, probe, parse, decode,
 * RGB conversion, encode entry points and memory management. */
#include "hevc_internal.h"

#include <stdlib.h>
#include <string.h>

const char *qwhevc_version_string(void)
{
    return QWHEVC_VERSION_STRING;
}

uint32_t qwhevc_version_number(void)
{
    return ((uint32_t)QWHEVC_VERSION_MAJOR << 16) |
           ((uint32_t)QWHEVC_VERSION_MINOR << 8) |
           (uint32_t)QWHEVC_VERSION_PATCH;
}

uint32_t qwhevc_abi_version(void)
{
    return QWHEVC_ABI_VERSION;
}

const char *qwhevc_status_string(QwHevcStatus status)
{
    switch (status) {
    case QWHEVC_OK: return "ok";
    case QWHEVC_ERR_INVALID_ARGUMENT: return "invalid argument";
    case QWHEVC_ERR_INVALID_DATA: return "invalid data";
    case QWHEVC_ERR_TRUNCATED: return "truncated data";
    case QWHEVC_ERR_UNSUPPORTED: return "unsupported feature";
    case QWHEVC_ERR_RESOURCE: return "resource limit";
    case QWHEVC_ERR_INTERNAL: return "internal error";
    default: return "unknown status";
    }
}

/* ---------------- structures ---------------- */

void qwhevc_frame_init(QwHevcFrame *frame)
{
    if (frame) memset(frame, 0, sizeof(*frame));
}

void qwhevc_frame_free(QwHevcFrame *frame)
{
    if (!frame) return;
    free(frame->y);
    free(frame->cb);
    free(frame->cr);
    memset(frame, 0, sizeof(*frame));
}

void qwhevc_rgb_image_init(QwHevcRgbImage *image)
{
    if (image) memset(image, 0, sizeof(*image));
}

void qwhevc_rgb_image_free(QwHevcRgbImage *image)
{
    if (!image) return;
    free(image->pixels);
    memset(image, 0, sizeof(*image));
}

void qwhevc_stream_info_init(QwHevcStreamInfo *info)
{
    if (!info) return;
    memset(info, 0, sizeof(*info));
    info->first_nal_type = 0xFFFFFFFFu;
    info->first_slice_type = 0xFFFFFFFFu;
}

void qwhevc_encode_options_init(QwHevcEncodeOptions *options)
{
    if (!options) return;
    memset(options, 0, sizeof(*options));
    options->struct_size = (uint32_t)sizeof(*options);
    options->qp = QWHEVC_QP_DEFAULT;
}

void qwhevc_free(void *buffer)
{
    free(buffer);
}

/* ---------------- probe / parse ---------------- */

int qwhevc_probe(const uint8_t *data, size_t size)
{
    const uint8_t *cursor;
    const uint8_t *end;
    QwHevcNalUnit nal;
    int r;
    if (!data || size < 5) return 0;
    cursor = data;
    end = data + size;
    r = qwhevc_annexb_next(&cursor, end, &nal);
    if (r != 1) return 0;
    switch (nal.nal_type) {
    case 32: /* VPS */
    case 33: /* SPS */
    case 34: /* PPS */
    case 19: /* IDR_W_RADL */
    case 20: /* IDR_N_LP */
    case 21: /* CRA */
    case 16: case 17: case 18: /* BLA */
    case 0: case 1: /* TRAIL */
        return 1;
    default:
        return 0;
    }
}

static void fill_stream_info(const QwHevcParsedStream *parsed, QwHevcStatus st,
                             QwHevcStreamInfo *info)
{
    const QwHevcSps *sps = qwhevc_parsed_sps(parsed);
    const QwHevcPps *pps = qwhevc_parsed_pps(parsed);
    qwhevc_stream_info_init(info);
    info->first_nal_type = parsed->first_nal_type;
    info->first_slice_type = parsed->first_slice_type;
    info->nal_count = parsed->nal_count;
    info->vps_count = parsed->vps_count;
    info->sps_count = parsed->sps_count;
    info->pps_count = parsed->pps_count;
    info->slice_count = parsed->slice_count;
    info->has_vps = parsed->vps_count > 0;
    info->has_sps = sps != NULL;
    info->has_pps = pps != NULL;
    info->intra_only = parsed->first_slice_type == 2 && parsed->slice_count > 0 ? 1 : 0;
    if (sps) {
        info->width = sps->width;
        info->height = sps->height;
        info->coded_width = sps->pic_width;
        info->coded_height = sps->pic_height;
        info->conformance_window[0] = sps->conformance_window[0];
        info->conformance_window[1] = sps->conformance_window[1];
        info->conformance_window[2] = sps->conformance_window[2];
        info->conformance_window[3] = sps->conformance_window[3];
        info->bit_depth_luma = sps->bit_depth_luma;
        info->bit_depth_chroma = sps->bit_depth_chroma;
        info->chroma_format = sps->chroma_format_idc;
        info->profile_space = sps->profile_space;
        info->profile_idc = sps->profile_idc;
        info->tier_flag = (uint32_t)sps->general_tier_flag;
        info->level_idc = sps->level_idc;
        info->log2_ctb_size = sps->log2_ctb_size;
        info->sao_enabled = sps->sao_enabled;
    }
    if (pps) {
        info->deblocking_filter_disabled = pps->deblocking_filter_disabled;
        info->entropy_coding_sync_enabled = pps->entropy_coding_sync_enabled;
        info->tiles_enabled = pps->tiles_enabled;
    }
    if (parsed->slice_count > 0) {
        info->num_entry_point_offsets = parsed->sh.num_entry_point_offsets;
        if (parsed->sh.slice_type <= 2)
            info->first_slice_type = parsed->sh.slice_type;
        if (pps && pps->deblocking_filter_control_present)
            info->deblocking_filter_disabled = parsed->sh.deblocking_filter_disabled;
    }
    info->decode_supported = (st == QWHEVC_OK) ? 1 : 0;
}

QwHevcStatus qwhevc_parse_stream(const uint8_t *data, size_t size,
                                 QwHevcStreamInfo *info)
{
    QwHevcParsedStream parsed;
    QwHevcStatus st;
    if (!info) return QWHEVC_ERR_INVALID_ARGUMENT;
    if (!data) {
        qwhevc_stream_info_init(info);
        return QWHEVC_ERR_INVALID_ARGUMENT;
    }
    qwhevc_stream_info_init(info);
    st = qwhevc_parse_internal(data, size, &parsed);
    if (st == QWHEVC_OK) {
        const QwHevcSps *sps = qwhevc_parsed_sps(&parsed);
        if (sps && (sps->pic_width > QWHEVC_DEFAULT_MAX_DIMENSION ||
                    sps->pic_height > QWHEVC_DEFAULT_MAX_DIMENSION ||
                    (uint64_t)sps->pic_width * sps->pic_height >
                        QWHEVC_DEFAULT_MAX_PIXELS))
            st = QWHEVC_ERR_RESOURCE;
    }
    fill_stream_info(&parsed, st, info);
    qwhevc_parsed_free(&parsed);
    return st;
}

/* ---------------- decode ---------------- */

static QwHevcStatus validate_decode_options(const QwHevcDecodeOptions *options,
                                            uint32_t *max_dim, uint32_t *max_pix)
{
    *max_dim = QWHEVC_DEFAULT_MAX_DIMENSION;
    *max_pix = QWHEVC_DEFAULT_MAX_PIXELS;
    if (!options) return QWHEVC_OK;
    if (options->struct_size != (uint32_t)sizeof(*options))
        return QWHEVC_ERR_INVALID_ARGUMENT;
    if (options->max_dimension != 0) {
        if (options->max_dimension > 16384u) return QWHEVC_ERR_INVALID_ARGUMENT;
        *max_dim = options->max_dimension;
    }
    if (options->max_pixels != 0) {
        if (options->max_pixels > 268435456u) return QWHEVC_ERR_INVALID_ARGUMENT;
        *max_pix = options->max_pixels;
    }
    if (options->color_matrix != (int32_t)QWHEVC_COLOR_MATRIX_BT601)
        return QWHEVC_ERR_INVALID_ARGUMENT;
    return QWHEVC_OK;
}

QwHevcStatus qwhevc_decode(const uint8_t *data, size_t size,
                           const QwHevcDecodeOptions *options,
                           QwHevcFrame *frame)
{
    QwHevcParsedStream parsed;
    QwHevcStatus st;
    uint32_t max_dim = 0, max_pix = 0;
    if (!frame) return QWHEVC_ERR_INVALID_ARGUMENT;
    qwhevc_frame_init(frame);
    if (!data) return QWHEVC_ERR_INVALID_ARGUMENT;
    st = validate_decode_options(options, &max_dim, &max_pix);
    if (st != QWHEVC_OK) return st;
    if (size == 0) return QWHEVC_ERR_TRUNCATED;
    st = qwhevc_parse_internal(data, size, &parsed);
    if (st != QWHEVC_OK) {
        qwhevc_parsed_free(&parsed);
        return st;
    }
    st = qwhevc_decode_parsed(&parsed, max_dim, max_pix, frame);
    qwhevc_parsed_free(&parsed);
    if (st != QWHEVC_OK) qwhevc_frame_init(frame);
    return st;
}

/* ---------------- RGB conversion ---------------- */

QwHevcStatus qwhevc_frame_to_rgb24(const QwHevcFrame *frame,
                                   QwHevcColorMatrix matrix,
                                   QwHevcRgbImage *image)
{
    uint32_t w, h, cw, x, y;
    uint8_t *rgb;
    const uint8_t *yp, *cbp, *crp;
    uint32_t ys, cs;
    if (!image) return QWHEVC_ERR_INVALID_ARGUMENT;
    qwhevc_rgb_image_init(image);
    if (!frame) return QWHEVC_ERR_INVALID_ARGUMENT;
    if (matrix != QWHEVC_COLOR_MATRIX_BT601) return QWHEVC_ERR_UNSUPPORTED;
    if (!frame->y || !frame->cb || !frame->cr) return QWHEVC_ERR_INVALID_ARGUMENT;
    if (frame->bit_depth != 8 || frame->chroma_format != QWHEVC_CHROMA_420)
        return QWHEVC_ERR_UNSUPPORTED;
    w = frame->width;
    h = frame->height;
    if (w == 0 || h == 0 || (w & 1u) != 0 || (h & 1u) != 0)
        return QWHEVC_ERR_INVALID_ARGUMENT;
    if (frame->y_stride < w || frame->cb_stride < w / 2 ||
        frame->cr_stride < w / 2)
        return QWHEVC_ERR_INVALID_ARGUMENT;
    if ((uint64_t)w * h * 3 > (uint64_t)(size_t)-1)
        return QWHEVC_ERR_RESOURCE;
    rgb = (uint8_t *)malloc((size_t)w * (size_t)h * 3);
    if (!rgb) return QWHEVC_ERR_RESOURCE;
    yp = frame->y;
    cbp = frame->cb;
    crp = frame->cr;
    ys = frame->y_stride;
    cs = frame->cb_stride;
    cw = w / 2;
    (void)cw;
    {
        const int cy = 76310;
        const int crv = 104593;
        const int cbu = 132193;
        const int cgu = -25673;
        const int cgv = -53281;
        for (y = 0; y < h; ++y) {
            for (x = 0; x < w; ++x) {
                int yy = (int)yp[(size_t)y * ys + x] - 16;
                int uu = (int)cbp[(size_t)(y / 2) * cs + (x / 2)] - 128;
                int vv = (int)crp[(size_t)(y / 2) * cs + (x / 2)] - 128;
                int yl = (cy * yy) >> 16;
                int r = yl + ((crv * vv) >> 16);
                int g = yl + ((cgu * uu) >> 16) + ((cgv * vv) >> 16);
                int b = yl + ((cbu * uu) >> 16);
                uint8_t *d = rgb + ((size_t)y * w + x) * 3;
                d[0] = (uint8_t)(r < 0 ? 0 : (r > 255 ? 255 : r));
                d[1] = (uint8_t)(g < 0 ? 0 : (g > 255 ? 255 : g));
                d[2] = (uint8_t)(b < 0 ? 0 : (b > 255 ? 255 : b));
            }
        }
    }
    image->width = w;
    image->height = h;
    image->stride = w * 3;
    image->pixels = rgb;
    return QWHEVC_OK;
}

QwHevcStatus qwhevc_decode_rgb24(const uint8_t *data, size_t size,
                                 const QwHevcDecodeOptions *options,
                                 QwHevcRgbImage *image)
{
    QwHevcFrame frame;
    QwHevcStatus st;
    QwHevcColorMatrix matrix = QWHEVC_COLOR_MATRIX_BT601;
    if (!image) return QWHEVC_ERR_INVALID_ARGUMENT;
    qwhevc_rgb_image_init(image);
    if (options) {
        if (options->struct_size != (uint32_t)sizeof(*options))
            return QWHEVC_ERR_INVALID_ARGUMENT;
        if (options->color_matrix != (int32_t)QWHEVC_COLOR_MATRIX_BT601)
            return QWHEVC_ERR_INVALID_ARGUMENT;
        matrix = (QwHevcColorMatrix)options->color_matrix;
    }
    qwhevc_frame_init(&frame);
    st = qwhevc_decode(data, size, options, &frame);
    if (st != QWHEVC_OK) return st;
    st = qwhevc_frame_to_rgb24(&frame, matrix, image);
    qwhevc_frame_free(&frame);
    return st;
}

/* ---------------- encode ---------------- */

static QwHevcStatus validate_encode_options(const QwHevcEncodeOptions *options,
                                            int *qp)
{
    *qp = QWHEVC_QP_DEFAULT;
    if (!options) return QWHEVC_OK;
    if (options->struct_size != (uint32_t)sizeof(*options))
        return QWHEVC_ERR_INVALID_ARGUMENT;
    if (options->qp < QWHEVC_QP_MIN || options->qp > QWHEVC_QP_MAX)
        return QWHEVC_ERR_INVALID_ARGUMENT;
    *qp = options->qp;
    return QWHEVC_OK;
}

QWHEVC_API QwHevcStatus qwhevc_encode_yuv420(const QwHevcImage *image,
                                             const QwHevcEncodeOptions *options,
                                             uint8_t **out_data,
                                             size_t *out_size)
{
    int qp = 0;
    QwHevcStatus st;
    QwHevcBuf buf;
    if (!out_data || !out_size) return QWHEVC_ERR_INVALID_ARGUMENT;
    *out_data = NULL;
    *out_size = 0;
    if (!image) return QWHEVC_ERR_INVALID_ARGUMENT;
    st = validate_encode_options(options, &qp);
    if (st != QWHEVC_OK) return st;
    qwhevc_buf_init(&buf);
    st = qwhevc_encode_internal(image, qp, &buf);
    if (st != QWHEVC_OK) {
        qwhevc_buf_free(&buf);
        return st;
    }
    if (buf.size == 0 || buf.error) {
        qwhevc_buf_free(&buf);
        return QWHEVC_ERR_INTERNAL;
    }
    *out_data = buf.data;
    *out_size = buf.size;
    return QWHEVC_OK;
}

QWHEVC_API QwHevcStatus qwhevc_encode_rgb24(const QwHevcRgbView *image,
                                            const QwHevcEncodeOptions *options,
                                            uint8_t **out_data,
                                            size_t *out_size)
{
    int qp = 0;
    QwHevcStatus st;
    QwHevcImage yuv;
    uint32_t w, h, cw, ch, x, y;
    uint8_t *yp = NULL, *cbp = NULL, *crp = NULL;
    if (!out_data || !out_size) return QWHEVC_ERR_INVALID_ARGUMENT;
    *out_data = NULL;
    *out_size = 0;
    if (!image || !image->pixels) return QWHEVC_ERR_INVALID_ARGUMENT;
    st = validate_encode_options(options, &qp);
    if (st != QWHEVC_OK) return st;
    w = image->width;
    h = image->height;
    if (w == 0 || h == 0 || (w & 1u) != 0 || (h & 1u) != 0 || w < 8 || h < 8)
        return QWHEVC_ERR_INVALID_ARGUMENT;
    if (image->stride < (size_t)w * 3) return QWHEVC_ERR_INVALID_ARGUMENT;
    cw = w / 2;
    ch = h / 2;
    yp = (uint8_t *)malloc((size_t)w * (size_t)h);
    cbp = (uint8_t *)malloc((size_t)cw * (size_t)ch);
    crp = (uint8_t *)malloc((size_t)cw * (size_t)ch);
    if (!yp || !cbp || !crp) {
        free(yp);
        free(cbp);
        free(crp);
        return QWHEVC_ERR_RESOURCE;
    }
    for (y = 0; y < h; ++y) {
        const uint8_t *row = image->pixels + (size_t)y * image->stride;
        for (x = 0; x < w; ++x) {
            int r = row[x * 3 + 0], g = row[x * 3 + 1], b = row[x * 3 + 2];
            int v = ((66 * r + 129 * g + 25 * b + 128) >> 8) + 16;
            yp[(size_t)y * w + x] = (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
        }
    }
    for (y = 0; y < ch; ++y) {
        for (x = 0; x < cw; ++x) {
            int sr = 0, sg = 0, sb = 0;
            int dy, dx;
            for (dy = 0; dy < 2; ++dy) {
                const uint8_t *row = image->pixels + (size_t)(y * 2 + dy) * image->stride;
                for (dx = 0; dx < 2; ++dx) {
                    int xx = (int)(x * 2 + dx);
                    sr += row[xx * 3 + 0];
                    sg += row[xx * 3 + 1];
                    sb += row[xx * 3 + 2];
                }
            }
            sr = (sr + 2) >> 2;
            sg = (sg + 2) >> 2;
            sb = (sb + 2) >> 2;
            {
                int u = ((-38 * sr - 74 * sg + 112 * sb + 128) >> 8) + 128;
                int v = ((112 * sr - 94 * sg - 18 * sb + 128) >> 8) + 128;
                cbp[(size_t)y * cw + x] = (uint8_t)(u < 0 ? 0 : (u > 255 ? 255 : u));
                crp[(size_t)y * cw + x] = (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
            }
        }
    }
    memset(&yuv, 0, sizeof(yuv));
    yuv.width = w;
    yuv.height = h;
    yuv.y = yp;
    yuv.cb = cbp;
    yuv.cr = crp;
    yuv.y_stride = w;
    yuv.cb_stride = cw;
    yuv.cr_stride = cw;
    {
        QwHevcBuf buf;
        qwhevc_buf_init(&buf);
        st = qwhevc_encode_internal(&yuv, qp, &buf);
        free(yp);
        free(cbp);
        free(crp);
        if (st != QWHEVC_OK) {
            qwhevc_buf_free(&buf);
            return st;
        }
        *out_data = buf.data;
        *out_size = buf.size;
    }
    return QWHEVC_OK;
}
