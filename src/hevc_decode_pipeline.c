/* HEVC picture decode pipeline: slice data -> reconstructed planes -> SAO ->
 * conformance crop -> output frame.
 *
 * The CTU loop and WPP entry-point handling mirror the first-party decoder
 * that was migrated from quirewise-image (image_heic.c heic_decode_slice).
 */
#include "hevc_internal.h"

#include <stdlib.h>
#include <string.h>

static QwHevcStatus decode_slice(const QwHevcParsedStream *p,
                                 const QwHevcSps *sps, const QwHevcPps *pps,
                                 const QwHevcSliceHeader *sh,
                                 QwHevcRecon **out_recon,
                                 QwHevcDecoder *out_dec)
{
    QwHevcDecoder dec;
    QwHevcContexts snap;
    int have_snap = 0;
    int ctbs_x, ctbs_y, row;
    int slice_qp = pps->init_qp + sh->slice_qp_delta;
    QwHevcRecon *recon;
    memset(&dec, 0, sizeof(dec));
    memset(&snap, 0, sizeof(snap));
    recon = qwhevc_recon_create((int)sps->pic_width, (int)sps->pic_height);
    if (!recon) return QWHEVC_ERR_RESOURCE;
    qwhevc_decoder_init(&dec, sps, pps, p->slice_body, p->slice_body_size, 2,
                        slice_qp, sh->sao_luma, sh->sao_chroma);
    dec.recon = recon;
    if (dec.cab.error || !dec.ct_depth || !dec.intra_mode || !dec.chroma_mode) {
        qwhevc_decoder_free(&dec);
        qwhevc_recon_destroy(recon);
        return dec.cab.eof ? QWHEVC_ERR_TRUNCATED : QWHEVC_ERR_RESOURCE;
    }
    qwhevc_recon_set_flags(recon, (int)sps->strong_intra_smoothing_enabled);
    qwhevc_recon_set_chroma_qp(recon,
                               (int)pps->cb_qp_offset + (int)sh->slice_cb_qp_offset,
                               (int)pps->cr_qp_offset + (int)sh->slice_cr_qp_offset);
    qwhevc_recon_set_db_chroma_qp(recon, (int)pps->cb_qp_offset,
                                  (int)pps->cr_qp_offset);
    qwhevc_recon_set_deblocking(recon, !sh->deblocking_filter_disabled);
    ctbs_x = ((int)sps->pic_width + (1 << sps->log2_ctb_size) - 1) >> sps->log2_ctb_size;
    ctbs_y = ((int)sps->pic_height + (1 << sps->log2_ctb_size) - 1) >> sps->log2_ctb_size;
    if (sh->num_entry_point_offsets == 0) {
        qwhevc_decoder_start_substream(&dec, p->slice_body, p->slice_body_size, NULL);
        for (row = 0; row < ctbs_y && !dec.cab.error; ++row) {
            int cx;
            for (cx = 0; cx < ctbs_x; ++cx) {
                if (!qwhevc_decode_ctu(&dec, cx, row)) break;
            }
        }
    } else {
        size_t total = 0;
        int i;
        for (i = 0; i < (int)sh->num_entry_point_offsets; ++i)
            total += sh->entry_offset[i];
        if (total > p->slice_body_size) {
            qwhevc_decoder_free(&dec);
            qwhevc_recon_destroy(recon);
            return QWHEVC_ERR_TRUNCATED;
        }
        for (row = 0; row < ctbs_y && !dec.cab.error; ++row) {
            size_t off = 0;
            size_t len;
            int cx, j;
            for (j = 0; j < row; ++j) off += sh->entry_offset[j];
            len = row < (int)sh->num_entry_point_offsets
                      ? sh->entry_offset[row]
                      : p->slice_body_size - off;
            if (off >= p->slice_body_size || off + len > p->slice_body_size ||
                len == 0) {
                qwhevc_decoder_free(&dec);
                qwhevc_recon_destroy(recon);
                return QWHEVC_ERR_TRUNCATED;
            }
            qwhevc_decoder_start_substream(&dec, p->slice_body + off, len,
                                           (row > 0 && have_snap) ? &snap : NULL);
            for (cx = 0; cx < ctbs_x; ++cx) {
                if (!qwhevc_decode_ctu(&dec, cx, row)) break;
                if (cx == 1 && row + 1 < ctbs_y) {
                    snap = dec.ctx;
                    have_snap = 1;
                }
            }
        }
    }
    if (dec.cab.error) {
        QwHevcStatus st = dec.cab.eof ? QWHEVC_ERR_TRUNCATED : QWHEVC_ERR_INVALID_DATA;
        qwhevc_decoder_free(&dec);
        qwhevc_recon_destroy(recon);
        return st;
    }
    if (!qwhevc_recon_finish(recon)) {
        qwhevc_decoder_free(&dec);
        qwhevc_recon_destroy(recon);
        return QWHEVC_ERR_INTERNAL;
    }
    if (sps->sao_enabled) qwhevc_sao_apply(sps, &dec);
    *out_recon = recon;
    *out_dec = dec;
    return QWHEVC_OK;
}

QwHevcStatus qwhevc_decode_parsed(const QwHevcParsedStream *p,
                                  uint32_t max_dimension, uint32_t max_pixels,
                                  QwHevcFrame *frame)
{
    const QwHevcSps *sps;
    const QwHevcPps *pps;
    const QwHevcSliceHeader *sh;
    QwHevcRecon *recon = NULL;
    QwHevcDecoder dec;
    QwHevcStatus st;
    uint32_t w, h, cw, ch;
    uint32_t crop_x, crop_y;
    uint8_t *y = NULL, *cb = NULL, *cr = NULL;
    uint32_t sub_w = 2, sub_h = 2;
    int row;
    if (!p || !frame) return QWHEVC_ERR_INVALID_ARGUMENT;
    memset(&dec, 0, sizeof(dec));
    memset(frame, 0, sizeof(*frame));
    if (max_dimension == 0) max_dimension = QWHEVC_DEFAULT_MAX_DIMENSION;
    if (max_pixels == 0) max_pixels = QWHEVC_DEFAULT_MAX_PIXELS;
    sps = qwhevc_parsed_sps(p);
    pps = qwhevc_parsed_pps(p);
    if (!sps || !pps) return QWHEVC_ERR_INVALID_DATA;
    sh = &p->sh;
    if (sps->pic_width > max_dimension || sps->pic_height > max_dimension ||
        (uint64_t)sps->pic_width * sps->pic_height > max_pixels)
        return QWHEVC_ERR_RESOURCE;
    st = qwhevc_validate_supported(p);
    if (st != QWHEVC_OK) return st;
    st = decode_slice(p, sps, pps, sh, &recon, &dec);
    if (st != QWHEVC_OK) return st;
    w = sps->width;
    h = sps->height;
    cw = w / 2;
    ch = h / 2;
    crop_x = sps->has_conformance_window ? sps->conformance_window[0] * sub_w : 0;
    crop_y = sps->has_conformance_window ? sps->conformance_window[2] * sub_h : 0;
    if ((w & 1u) != 0 || (h & 1u) != 0 || crop_x + w > sps->pic_width ||
        crop_y + h > sps->pic_height) {
        qwhevc_recon_destroy(recon);
        qwhevc_decoder_free(&dec);
        return QWHEVC_ERR_INTERNAL;
    }
    y = (uint8_t *)malloc((size_t)w * (size_t)h);
    cb = (uint8_t *)malloc((size_t)cw * (size_t)ch);
    cr = (uint8_t *)malloc((size_t)cw * (size_t)ch);
    if (!y || !cb || !cr) {
        free(y);
        free(cb);
        free(cr);
        qwhevc_recon_destroy(recon);
        qwhevc_decoder_free(&dec);
        return QWHEVC_ERR_RESOURCE;
    }
    {
        const uint8_t *sy = qwhevc_recon_plane(recon, 0);
        const uint8_t *scb = qwhevc_recon_plane(recon, 1);
        const uint8_t *scr = qwhevc_recon_plane(recon, 2);
        uint32_t y_stride = (uint32_t)qwhevc_recon_width(recon, 0);
        uint32_t c_stride = (uint32_t)qwhevc_recon_width(recon, 1);
        uint32_t c_crop_x = sps->has_conformance_window ? sps->conformance_window[0] : 0;
        uint32_t c_crop_y = sps->has_conformance_window ? sps->conformance_window[2] : 0;
        for (row = 0; row < (int)h; ++row)
            memcpy(y + (size_t)row * w, sy + (size_t)(crop_y + (uint32_t)row) * y_stride + crop_x, w);
        for (row = 0; row < (int)ch; ++row) {
            memcpy(cb + (size_t)row * cw,
                   scb + (size_t)(c_crop_y + (uint32_t)row) * c_stride + c_crop_x, cw);
            memcpy(cr + (size_t)row * cw,
                   scr + (size_t)(c_crop_y + (uint32_t)row) * c_stride + c_crop_x, cw);
        }
    }
    qwhevc_recon_destroy(recon);
    qwhevc_decoder_free(&dec);
    frame->width = w;
    frame->height = h;
    frame->bit_depth = 8;
    frame->chroma_format = QWHEVC_CHROMA_420;
    frame->y_stride = w;
    frame->cb_stride = cw;
    frame->cr_stride = cw;
    frame->y = y;
    frame->cb = cb;
    frame->cr = cr;
    return QWHEVC_OK;
}
