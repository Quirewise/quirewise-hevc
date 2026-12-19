/* Minimal C11 consumer of the installed quirewise-hevc package.
 *
 * Uses only the installed public header and library. It encodes a synthetic
 * 32x24 frame, parses the produced Annex-B stream, decodes it and checks the
 * reconstruction quality, colour conversion and memory release. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/hevc/hevc.h"

#ifndef QWHEVC_CONSUMER_MODE
#define QWHEVC_CONSUMER_MODE "unknown"
#endif

static int fail(const char *what, QwHevcStatus st)
{
    fprintf(stderr, "consumer FAIL: %s: %s (%d)\n", what, qwhevc_status_string(st), (int)st);
    return 1;
}

int main(void)
{
    const uint32_t w = 32, h = 24;
    size_t ysz = (size_t)w * h, csz = (size_t)(w / 2) * (h / 2);
    uint8_t *y = (uint8_t *)malloc(ysz);
    uint8_t *cb = (uint8_t *)malloc(csz);
    uint8_t *cr = (uint8_t *)malloc(csz);
    QwHevcImage img;
    QwHevcEncodeOptions eopt;
    QwHevcStreamInfo info;
    QwHevcFrame frame;
    QwHevcRgbImage rgb;
    uint8_t *stream = NULL;
    size_t stream_size = 0;
    QwHevcStatus st;
    uint32_t x, yy;
    double se = 0;

    if (!y || !cb || !cr) return 1;
    for (yy = 0; yy < h; ++yy)
        for (x = 0; x < w; ++x)
            y[(size_t)yy * w + x] = (uint8_t)((x * 6 + yy * 9 + ((x * yy) & 31)) & 255);
    for (yy = 0; yy < h / 2; ++yy)
        for (x = 0; x < w / 2; ++x) {
            cb[(size_t)yy * (w / 2) + x] = (uint8_t)((x * 5 + yy * 3 + 64) & 255);
            cr[(size_t)yy * (w / 2) + x] = (uint8_t)((x * 3 + yy * 7 + 128) & 255);
        }

    if (strcmp(qwhevc_version_string(), QWHEVC_VERSION_STRING) != 0 ||
        qwhevc_abi_version() != QWHEVC_ABI_VERSION) {
        fprintf(stderr, "consumer FAIL: version/ABI mismatch\n");
        return 1;
    }

    memset(&img, 0, sizeof(img));
    img.width = w;
    img.height = h;
    img.y = y;
    img.cb = cb;
    img.cr = cr;
    img.y_stride = w;
    img.cb_stride = w / 2;
    img.cr_stride = w / 2;

    qwhevc_encode_options_init(&eopt);
    eopt.qp = QWHEVC_QP_DEFAULT;
    st = qwhevc_encode_yuv420(&img, &eopt, &stream, &stream_size);
    if (st != QWHEVC_OK || !stream || stream_size == 0) return fail("encode", st);

    qwhevc_stream_info_init(&info);
    st = qwhevc_parse_stream(stream, stream_size, &info);
    if (st != QWHEVC_OK) return fail("parse", st);
    if (info.width != w || info.height != h || info.bit_depth_luma != 8 ||
        info.chroma_format != QWHEVC_CHROMA_420 || !info.decode_supported) {
        fprintf(stderr, "consumer FAIL: unexpected stream info\n");
        return 1;
    }

    qwhevc_frame_init(&frame);
    st = qwhevc_decode(stream, stream_size, NULL, &frame);
    if (st != QWHEVC_OK) return fail("decode", st);
    if (frame.width != w || frame.height != h) {
        fprintf(stderr, "consumer FAIL: unexpected frame size\n");
        return 1;
    }
    for (yy = 0; yy < h; ++yy)
        for (x = 0; x < w; ++x) {
            int d = (int)frame.y[(size_t)yy * frame.y_stride + x] - (int)y[(size_t)yy * w + x];
            se += (double)d * (double)d;
        }
    if (se / (double)ysz > 30.0 * 30.0) {
        fprintf(stderr, "consumer FAIL: reconstruction MSE %.1f too high\n", se / (double)ysz);
        return 1;
    }

    qwhevc_rgb_image_init(&rgb);
    st = qwhevc_decode_rgb24(stream, stream_size, NULL, &rgb);
    if (st != QWHEVC_OK) return fail("decode_rgb24", st);
    if (rgb.width != w || rgb.height != h || rgb.stride != w * 3 || !rgb.pixels) {
        fprintf(stderr, "consumer FAIL: unexpected RGB output\n");
        return 1;
    }

    qwhevc_rgb_image_free(&rgb);
    qwhevc_frame_free(&frame);
    qwhevc_free(stream);
    free(y);
    free(cb);
    free(cr);
    printf("consumer ok (%s): quirewise-hevc %s, %zu-byte stream, luma MSE %.2f\n",
           QWHEVC_CONSUMER_MODE, qwhevc_version_string(), stream_size, se / (double)ysz);
    return 0;
}
