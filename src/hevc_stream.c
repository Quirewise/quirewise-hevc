/* Annex-B stream parsing for quirewise-hevc: collects VPS/SPS/PPS and the
 * first slice, validates the supported subset and provides parameter-set
 * lookup helpers for the decoder and public API. */
#include "hevc_internal.h"

#include <stdlib.h>
#include <string.h>

void qwhevc_parsed_free(QwHevcParsedStream *parsed)
{
    if (!parsed) return;
    free(parsed->owned_slice_rbsp);
    memset(parsed, 0, sizeof(*parsed));
}

const QwHevcSps *qwhevc_parsed_sps(const QwHevcParsedStream *parsed)
{
    if (!parsed || parsed->active_sps >= QWHEVC_MAX_SPS) return NULL;
    if (!(parsed->sps_present_mask & (1u << parsed->active_sps))) return NULL;
    return &parsed->sps[parsed->active_sps];
}

const QwHevcPps *qwhevc_parsed_pps(const QwHevcParsedStream *parsed)
{
    if (!parsed || parsed->active_pps >= QWHEVC_MAX_PPS) return NULL;
    if (!(parsed->pps_present_mask & (1u << parsed->active_pps))) return NULL;
    return &parsed->pps[parsed->active_pps];
}

/* Reads just enough of a slice header to obtain slice_pic_parameter_set_id. */
static int peek_slice_pps(const uint8_t *rbsp, size_t size, unsigned nal_type,
                          uint32_t *pps_id)
{
    QwHevcBitReader br;
    qwhevc_reader_init(&br, rbsp, size);
    (void)qwhevc_read_bits(&br, 1);
    if (nal_type >= 16 && nal_type <= 23) (void)qwhevc_read_bits(&br, 1);
    *pps_id = qwhevc_read_ue(&br);
    return !br.error;
}

static QwHevcStatus validate_common(const QwHevcParsedStream *p)
{
    const QwHevcSps *sps = qwhevc_parsed_sps(p);
    const QwHevcPps *pps = qwhevc_parsed_pps(p);
    if (!sps || !pps) return QWHEVC_ERR_INVALID_DATA;
    if (!(p->vps_present_mask & (1u << sps->vps_id))) {
        /* VPS is optional for decoding when absent, but a VPS referenced by
         * the SPS must be present. */
        if (p->vps_count > 0) return QWHEVC_ERR_INVALID_DATA;
    }
    if (sps->bit_depth_luma != 8 || sps->bit_depth_chroma != 8)
        return QWHEVC_ERR_UNSUPPORTED;
    if (sps->chroma_format_idc != 1) return QWHEVC_ERR_UNSUPPORTED;
    if (sps->log2_min_cb_size != 3) return QWHEVC_ERR_UNSUPPORTED;
    if (sps->log2_ctb_size < 4 || sps->log2_ctb_size > 6)
        return QWHEVC_ERR_UNSUPPORTED;
    if (sps->log2_min_tb_size < 2 || sps->log2_min_tb_size > 3)
        return QWHEVC_ERR_UNSUPPORTED;
    if (sps->log2_max_tb_size < sps->log2_min_tb_size ||
        sps->log2_max_tb_size > QWHEVC_MAX_TB_LOG2)
        return QWHEVC_ERR_UNSUPPORTED;
    if (sps->max_transform_hierarchy_depth_intra > 4)
        return QWHEVC_ERR_UNSUPPORTED;
    if (sps->pcm_enabled) return QWHEVC_ERR_UNSUPPORTED;
    if (sps->scaling_list_enabled) return QWHEVC_ERR_UNSUPPORTED;
    if (pps->tiles_enabled) return QWHEVC_ERR_UNSUPPORTED;
    if (pps->dependent_slice_segments_enabled) return QWHEVC_ERR_UNSUPPORTED;
    if (pps->constrained_intra_pred) return QWHEVC_ERR_UNSUPPORTED;
    if (pps->transform_skip_enabled) return QWHEVC_ERR_UNSUPPORTED;
    if (pps->transquant_bypass_enabled) return QWHEVC_ERR_UNSUPPORTED;
    if (pps->weighted_pred || pps->weighted_bipred)
        return QWHEVC_ERR_UNSUPPORTED;
    if (pps->cabac_init_present) return QWHEVC_ERR_UNSUPPORTED;
    if (sps->amp_enabled) return QWHEVC_ERR_UNSUPPORTED;
    if (sps->pic_width == 0 || sps->pic_height == 0) return QWHEVC_ERR_INVALID_DATA;
    if ((sps->pic_width & 7u) != 0 || (sps->pic_height & 7u) != 0)
        return QWHEVC_ERR_UNSUPPORTED;
    if (sps->pic_width > 16384u || sps->pic_height > 16384u)
        return QWHEVC_ERR_RESOURCE;
    if ((uint64_t)sps->pic_width * sps->pic_height > (256u * 1024u * 1024u))
        return QWHEVC_ERR_RESOURCE;
    if (sps->width == 0 || sps->height == 0 ||
        sps->width > sps->pic_width || sps->height > sps->pic_height)
        return QWHEVC_ERR_INVALID_DATA;
    return QWHEVC_OK;
}

QwHevcStatus qwhevc_validate_supported(const QwHevcParsedStream *p)
{
    QwHevcStatus st;
    const QwHevcSps *sps;
    const QwHevcPps *pps;
    const QwHevcSliceHeader *sh;
    int ctbs_y;
    int slice_qp;
    if (!p) return QWHEVC_ERR_INVALID_ARGUMENT;
    st = validate_common(p);
    if (st != QWHEVC_OK) return st;
    sps = qwhevc_parsed_sps(p);
    pps = qwhevc_parsed_pps(p);
    sh = &p->sh;
    if (p->slice_count != 1 || p->slice_body == NULL)
        return QWHEVC_ERR_UNSUPPORTED;
    if (p->slice_nal_type != 19 && p->slice_nal_type != 20)
        return QWHEVC_ERR_UNSUPPORTED;
    if (sh->slice_type != 2) return QWHEVC_ERR_UNSUPPORTED;
    if (!sh->first_slice_segment_in_pic || sh->dependent_slice_segment)
        return QWHEVC_ERR_UNSUPPORTED;
    if (sps->chroma_format_idc == 3) return QWHEVC_ERR_UNSUPPORTED;
    slice_qp = pps->init_qp + sh->slice_qp_delta;
    if (slice_qp < 0 || slice_qp > 51) return QWHEVC_ERR_INVALID_DATA;
    ctbs_y = (int)((sps->pic_height + (1u << sps->log2_ctb_size) - 1) >>
                   sps->log2_ctb_size);
    if (pps->entropy_coding_sync_enabled) {
        if (sh->num_entry_point_offsets != (uint32_t)(ctbs_y - 1))
            return QWHEVC_ERR_UNSUPPORTED;
    } else if (sh->num_entry_point_offsets != 0) {
        return QWHEVC_ERR_UNSUPPORTED;
    }
    if (sh->num_entry_point_offsets >= QWHEVC_MAX_ENTRY_POINTS)
        return QWHEVC_ERR_UNSUPPORTED;
    if (pps->slice_segment_header_extension_present) return QWHEVC_ERR_UNSUPPORTED;
    return QWHEVC_OK;
}

QwHevcStatus qwhevc_parse_internal(const uint8_t *data, size_t size,
                                   QwHevcParsedStream *parsed)
{
    const uint8_t *cursor;
    const uint8_t *end;
    QwHevcNalUnit nal;
    int r;
    QwHevcStatus result = QWHEVC_OK;
    int saw_vcl = 0;
    if (!parsed) return QWHEVC_ERR_INVALID_ARGUMENT;
    memset(parsed, 0, sizeof(*parsed));
    parsed->first_nal_type = 0xFFFFFFFFu;
    parsed->first_slice_type = 0xFFFFFFFFu;
    if (!data) return QWHEVC_ERR_INVALID_ARGUMENT;
    if (size == 0) return QWHEVC_ERR_TRUNCATED;
    cursor = data;
    end = data + size;
    while ((r = qwhevc_annexb_next(&cursor, end, &nal)) == 1) {
        uint8_t *rbsp;
        size_t rbsp_size;
        int truncated = 0;
        unsigned type = nal.nal_type;
        parsed->nal_count++;
        if (parsed->first_nal_type == 0xFFFFFFFFu) parsed->first_nal_type = type;
        if (nal.layer_id != 0 || nal.temporal_id_plus1 != 1) {
            result = QWHEVC_ERR_UNSUPPORTED;
            break;
        }
        if (type == 35 || type == 36 || type == 37 || type == 38 ||
            type == 39 || type == 40 || type == 41 || type == 42)
            continue; /* AUD / EOS / EOB / FD / SEI / reserved non-VCL */
        if (type != 32 && type != 33 && type != 34 && type > 31) {
            result = QWHEVC_ERR_UNSUPPORTED;
            break;
        }
        rbsp = (uint8_t *)malloc(nal.ebsp_size + 1);
        if (!rbsp) {
            result = QWHEVC_ERR_RESOURCE;
            break;
        }
        rbsp_size = qwhevc_nal_to_rbsp(nal.ebsp, nal.ebsp_size, rbsp,
                                       nal.ebsp_size + 1, &truncated);
        if (truncated) {
            free(rbsp);
            result = QWHEVC_ERR_RESOURCE;
            break;
        }
        if (type == 32 || type == 33 || type == 34) {
            if (rbsp_size <= 2) {
                free(rbsp);
                result = QWHEVC_ERR_TRUNCATED;
                break;
            }
            if (type == 32) {
                QwHevcVps vps;
                QwHevcStatus st = qwhevc_parse_vps(rbsp + 2, rbsp_size - 2, &vps);
                if (st != QWHEVC_OK) {
                    free(rbsp);
                    result = st;
                    break;
                }
                if (vps.vps_id >= QWHEVC_MAX_VPS) {
                    free(rbsp);
                    result = QWHEVC_ERR_INVALID_DATA;
                    break;
                }
                parsed->vps[vps.vps_id] = vps;
                parsed->vps_present_mask |= 1u << vps.vps_id;
                parsed->vps_count++;
            } else if (type == 33) {
                QwHevcSps sps;
                QwHevcStatus st = qwhevc_parse_sps(rbsp + 2, rbsp_size - 2, &sps);
                if (st != QWHEVC_OK) {
                    free(rbsp);
                    result = st;
                    break;
                }
                if (sps.sps_id >= QWHEVC_MAX_SPS) {
                    free(rbsp);
                    result = QWHEVC_ERR_INVALID_DATA;
                    break;
                }
                parsed->sps[sps.sps_id] = sps;
                parsed->sps_present_mask |= 1u << sps.sps_id;
                parsed->sps_count++;
            } else {
                QwHevcPps pps;
                QwHevcStatus st = qwhevc_parse_pps(rbsp + 2, rbsp_size - 2, &pps);
                if (st != QWHEVC_OK) {
                    free(rbsp);
                    result = st;
                    break;
                }
                if (pps.pps_id >= QWHEVC_MAX_PPS) {
                    free(rbsp);
                    result = QWHEVC_ERR_INVALID_DATA;
                    break;
                }
                parsed->pps[pps.pps_id] = pps;
                parsed->pps_present_mask |= 1u << pps.pps_id;
                parsed->pps_count++;
            }
            free(rbsp);
            continue;
        }
        /* VCL NAL unit. */
        parsed->slice_count++;
        parsed->slice_nal_type = type;
        if (parsed->slice_count > 1) {
            free(rbsp);
            result = QWHEVC_ERR_UNSUPPORTED;
            break;
        }
        if (rbsp_size <= 2) {
            free(rbsp);
            result = QWHEVC_ERR_TRUNCATED;
            break;
        }
        {
            uint32_t pps_id = 0;
            const QwHevcPps *pps = NULL;
            const QwHevcSps *sps = NULL;
            QwHevcSliceHeader sh;
            QwHevcStatus st;
            memset(&sh, 0, sizeof(sh));
            if (!peek_slice_pps(rbsp + 2, rbsp_size >= 2 ? rbsp_size - 2 : 0,
                                type, &pps_id)) {
                free(rbsp);
                result = QWHEVC_ERR_TRUNCATED;
                break;
            }
            if (pps_id < QWHEVC_MAX_PPS &&
                (parsed->pps_present_mask & (1u << pps_id))) {
                pps = &parsed->pps[pps_id];
                if (pps->sps_id < QWHEVC_MAX_SPS &&
                    (parsed->sps_present_mask & (1u << pps->sps_id)))
                    sps = &parsed->sps[pps->sps_id];
            }
            if (!pps || !sps) {
                free(rbsp);
                /* Without the referenced parameter sets an I slice is
                 * malformed; other slice types are simply unsupported. */
                result = (type == 19 || type == 20) ? QWHEVC_ERR_INVALID_DATA
                                                    : QWHEVC_ERR_UNSUPPORTED;
                break;
            }
            st = qwhevc_parse_slice_header(rbsp + 2, rbsp_size - 2, type, sps,
                                           pps, &sh);
            if (st != QWHEVC_OK) {
                if (sh.slice_type <= 2)
                    parsed->first_slice_type = sh.slice_type;
                if (st == QWHEVC_ERR_UNSUPPORTED) {
                    /* Remember the PPS/SPS so callers can inspect metadata. */
                    parsed->active_pps = pps_id;
                    parsed->active_sps = pps->sps_id;
                    parsed->sh = sh;
                }
                free(rbsp);
                result = st;
                break;
            }
            {
                size_t header_bytes = 2 + sh.header_bits / 8;
                if (header_bytes > rbsp_size) {
                    free(rbsp);
                    result = QWHEVC_ERR_TRUNCATED;
                    break;
                }
                parsed->owned_slice_rbsp = rbsp;
                parsed->slice_rbsp = rbsp;
                parsed->slice_rbsp_size = rbsp_size;
                parsed->slice_header_bytes = header_bytes;
                parsed->slice_body = rbsp + header_bytes;
                parsed->slice_body_size = rbsp_size - header_bytes;
                parsed->sh = sh;
                parsed->active_pps = pps_id;
                parsed->active_sps = pps->sps_id;
                parsed->first_slice_type = sh.slice_type;
                if (parsed->slice_body_size == 0) {
                    result = QWHEVC_ERR_TRUNCATED;
                    break;
                }
            }
            saw_vcl = 1;
        }
    }
    if (result == QWHEVC_OK && r < 0) result = QWHEVC_ERR_INVALID_DATA;
    if (result == QWHEVC_OK) {
        if (!saw_vcl) {
            result = QWHEVC_ERR_INVALID_DATA;
        } else {
            const QwHevcSps *sps = qwhevc_parsed_sps(parsed);
            const QwHevcPps *pps = qwhevc_parsed_pps(parsed);
            if (!sps || !pps) {
                result = QWHEVC_ERR_INVALID_DATA;
            } else {
                result = qwhevc_validate_supported(parsed);
            }
        }
    }
    return result;
}
