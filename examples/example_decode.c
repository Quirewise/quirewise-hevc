/* Direct-call example for quirewise-hevc.
 *
 * It only includes the public header and uses the library without any
 * Quirewise Image / HEIF / PDF / SDK / CLI component.
 *
 * Usage:
 *   quirewise_hevc_example                 # encode/decode a synthetic frame
 *   quirewise_hevc_example input.hevc      # parse + decode an Annex-B stream
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/hevc/hevc.h"

static int demo_roundtrip(void)
{
    const uint32_t w = 64, h = 48;
    size_t ysz = (size_t)w * h, csz = (size_t)(w / 2) * (h / 2);
    uint8_t *y = (uint8_t *)malloc(ysz);
    uint8_t *cb = (uint8_t *)malloc(csz);
    uint8_t *cr = (uint8_t *)malloc(csz);
    QwHevcImage img;
    QwHevcEncodeOptions opt;
    uint8_t *stream = NULL;
    size_t stream_size = 0;
    QwHevcStreamInfo info;
    QwHevcFrame frame;
    QwHevcStatus st;
    uint32_t x, yy;
    if (!y || !cb || !cr) { free(y); free(cb); free(cr); return 1; }
    for (yy = 0; yy < h; ++yy)
        for (x = 0; x < w; ++x)
            y[(size_t)yy * w + x] = (uint8_t)((x * 4 + yy * 6 + ((x ^ yy) & 31)) & 255);
    for (yy = 0; yy < h / 2; ++yy)
        for (x = 0; x < w / 2; ++x) {
            cb[(size_t)yy * (w / 2) + x] = (uint8_t)((x * 3 + yy * 5 + 80) & 255);
            cr[(size_t)yy * (w / 2) + x] = (uint8_t)((x * 7 + yy * 2 + 120) & 255);
        }
    memset(&img, 0, sizeof(img));
    img.width = w;
    img.height = h;
    img.y = y; img.cb = cb; img.cr = cr;
    img.y_stride = w; img.cb_stride = w / 2; img.cr_stride = w / 2;
    qwhevc_encode_options_init(&opt);
    opt.qp = 26;
    st = qwhevc_encode_yuv420(&img, &opt, &stream, &stream_size);
    if (st != QWHEVC_OK) {
        fprintf(stderr, "encode failed: %s (%d)\n", qwhevc_status_string(st), (int)st);
        return 1;
    }
    printf("encoded %ux%u, %zu bytes, qp=%d\n", w, h, stream_size, opt.qp);
    qwhevc_stream_info_init(&info);
    st = qwhevc_parse_stream(stream, stream_size, &info);
    if (st == QWHEVC_OK)
        printf("parsed: %ux%u (coded %ux%u), profile=%u level=%u, %u NAL, %u slice, intra=%d\n",
               info.width, info.height, info.coded_width, info.coded_height,
               info.profile_idc, info.level_idc, info.nal_count, info.slice_count,
               info.intra_only);
    qwhevc_frame_init(&frame);
    st = qwhevc_decode(stream, stream_size, NULL, &frame);
    if (st != QWHEVC_OK) {
        fprintf(stderr, "decode failed: %s (%d)\n", qwhevc_status_string(st), (int)st);
        qwhevc_free(stream);
        return 1;
    }
    {
        double se = 0;
        size_t i;
        for (i = 0; i < ysz; ++i) {
            int d = (int)frame.y[i] - (int)y[i];
            se += (double)d * (double)d;
        }
        printf("decoded %ux%u, luma MSE %.2f\n", frame.width, frame.height, se / (double)ysz);
    }
    qwhevc_frame_free(&frame);
    qwhevc_free(stream);
    free(y); free(cb); free(cr);
    return 0;
}

static int demo_decode_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    long n;
    uint8_t *data;
    QwHevcFrame frame;
    QwHevcStatus st;
    QwHevcStreamInfo info;
    if (!f) { fprintf(stderr, "cannot open %s\n", path); return 1; }
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    data = (uint8_t *)malloc((size_t)n + 1);
    if (!data) { fclose(f); return 1; }
    if (fread(data, 1, (size_t)n, f) != (size_t)n) { free(data); fclose(f); return 1; }
    fclose(f);
    qwhevc_stream_info_init(&info);
    st = qwhevc_parse_stream(data, (size_t)n, &info);
    printf("parse: %s (%d), %ux%u coded %ux%u, bit depth %u, chroma %u\n",
           qwhevc_status_string(st), (int)st, info.width, info.height,
           info.coded_width, info.coded_height, info.bit_depth_luma, info.chroma_format);
    qwhevc_frame_init(&frame);
    st = qwhevc_decode(data, (size_t)n, NULL, &frame);
    printf("decode: %s (%d)", qwhevc_status_string(st), (int)st);
    if (st == QWHEVC_OK)
        printf(" -> %ux%u YUV420\n", frame.width, frame.height);
    else
        printf("\n");
    qwhevc_frame_free(&frame);
    free(data);
    return st == QWHEVC_OK ? 0 : 1;
}

int main(int argc, char **argv)
{
    printf("quirewise-hevc %s (ABI %u)\n", qwhevc_version_string(), qwhevc_abi_version());
    if (argc > 1) return demo_decode_file(argv[1]);
    return demo_roundtrip();
}
