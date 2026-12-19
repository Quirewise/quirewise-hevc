/* quirewise-hevc test suite.
 *
 * Usage: quirewise_hevc_tests <known|roundtrip|boundary|negative|api> [data-dir]
 * Built-in groups are independent: each can be run on its own through CTest.
 *
 * Fixtures in tests/data/known are independent inputs (HEIC/x265 origin);
 * their .yuv420p/.rgb24 references were produced by ffmpeg, not by this
 * library. Encoder snapshots (*.ffmpeg.yuv) are ffmpeg decodes of the stream
 * produced by this encoder, giving an independent expectation for encoder
 * output without requiring ffmpeg at test time. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/hevc/hevc.h"

static char g_data[1024];
static int g_checks;
static int g_failures;

/* Expected level chosen by the encoder for a coded picture size. */
static uint32_t expected_level(uint32_t w, uint32_t h)
{
    static const struct { uint32_t level, max_ps, max_w, max_h; } tab[] = {
        { 30, 36864, 176, 144 },   { 60, 122880, 352, 288 },
        { 63, 122880, 352, 288 },  { 90, 245760, 720, 576 },
        { 93, 552960, 1280, 720 }, { 120, 2228224, 2048, 1088 },
        { 123, 2228224, 2048, 1088 }, { 150, 8912896, 4096, 2160 },
        { 153, 8912896, 4096, 2160 }, { 156, 8912896, 4096, 2160 },
        { 180, 35651584, 8192, 4320 }, { 183, 35651584, 8192, 4320 },
        { 186, 35651584, 8192, 4320 },
    };
    size_t i;
    for (i = 0; i < sizeof(tab) / sizeof(tab[0]); ++i)
        if (w <= tab[i].max_w && h <= tab[i].max_h && (uint64_t)w * h <= tab[i].max_ps)
            return tab[i].level;
    return 186;
}

static uint8_t *read_file(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    long n;
    uint8_t *b;
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    n = ftell(f);
    if (n < 0) { fclose(f); return NULL; }
    if (fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    b = (uint8_t *)malloc((size_t)n + 1);
    if (!b) { fclose(f); return NULL; }
    if (fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); fclose(f); return NULL; }
    fclose(f);
    *size = (size_t)n;
    return b;
}

#define CHECK(cond, ...)                                                        \
    do {                                                                        \
        g_checks++;                                                             \
        if (!(cond)) {                                                          \
            g_failures++;                                                       \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                         \
            printf(__VA_ARGS__);                                                \
            printf("\n");                                                       \
        }                                                                       \
    } while (0)

static void fill_pattern(uint8_t *y, uint8_t *cb, uint8_t *cr, int w, int h)
{
    int x, yy;
    for (yy = 0; yy < h; ++yy)
        for (x = 0; x < w; ++x)
            y[(size_t)yy * w + x] = (uint8_t)((x * 7 + yy * 11 + ((x * x + yy * yy) >> 3)) & 255);
    for (yy = 0; yy < h / 2; ++yy)
        for (x = 0; x < w / 2; ++x) {
            cb[(size_t)yy * (w / 2) + x] = (uint8_t)((x * 5 + yy * 3 + 64) & 255);
            cr[(size_t)yy * (w / 2) + x] = (uint8_t)((x * 3 + yy * 7 + 128) & 255);
        }
}

/* Serialises a decoded frame to planar YUV420p (Y, Cb, Cr) with tight rows. */
static uint8_t *frame_to_yuv(const QwHevcFrame *f, size_t *out_size)
{
    size_t ysz, csz, total;
    uint8_t *buf;
    uint32_t y;
    if (!f || f->width == 0 || f->height == 0) return NULL;
    ysz = (size_t)f->width * f->height;
    csz = (size_t)(f->width / 2) * (f->height / 2);
    total = ysz + 2 * csz;
    buf = (uint8_t *)malloc(total);
    if (!buf) return NULL;
    for (y = 0; y < f->height; ++y)
        memcpy(buf + (size_t)y * f->width, f->y + (size_t)y * f->y_stride, f->width);
    for (y = 0; y < f->height / 2; ++y) {
        memcpy(buf + ysz + (size_t)y * (f->width / 2),
               f->cb + (size_t)y * f->cb_stride, f->width / 2);
        memcpy(buf + ysz + csz + (size_t)y * (f->width / 2),
               f->cr + (size_t)y * f->cr_stride, f->width / 2);
    }
    *out_size = total;
    return buf;
}

static double psnr_region(const uint8_t *a, const uint8_t *b, size_t n, int *maxdiff)
{
    double se = 0;
    size_t i;
    int md = 0;
    for (i = 0; i < n; ++i) {
        int d = (int)a[i] - (int)b[i];
        if (d < 0) d = -d;
        if (d > md) md = d;
        se += (double)d * (double)d;
    }
    if (maxdiff) *maxdiff = md;
    if (se == 0) return 99.0;
    return 10.0 * log10(255.0 * 255.0 / (se / (double)n));
}

/* ---------------- known independent samples ---------------- */

typedef struct KnownCase {
    const char *name;
    uint32_t w, h, cw, ch;
    uint32_t profile, level;
    int sao, wpp, entry, dbdis;
} KnownCase;

static const KnownCase k_known[] = {
    { "heic_32x24",          32, 24,  32,  24, 4, 30, 1, 0, 0, 0 },
    { "heic_128x96_wpp",     128, 96, 128, 96, 4, 30, 1, 1, 5, 0 },
    { "x265_16x16",          16, 16,  16,  16, 4, 30, 1, 0, 0, 1 },
    { "x265_32x24",          32, 24,  32,  24, 4, 30, 1, 0, 0, 1 },
    { "x265_34x18_crop",     34, 18,  40,  24, 4, 30, 1, 0, 0, 1 },
    { "x265_64x48",          64, 48,  64,  48, 4, 30, 1, 0, 0, 1 },
    { "x265_72x40",          72, 40,  72,  40, 4, 30, 1, 0, 0, 1 },
    { "x265_130x66_crop",   130, 66, 136,  72, 4, 30, 1, 0, 0, 1 },
};

static void run_known(void)
{
    size_t i;
    for (i = 0; i < sizeof(k_known) / sizeof(k_known[0]); ++i) {
        const KnownCase *kc = &k_known[i];
        char path[1200];
        size_t hevc_size = 0, ref_size = 0, rgb_size = 0;
        uint8_t *hevc, *ref_yuv, *ref_rgb;
        QwHevcStreamInfo info;
        QwHevcStatus st;
        QwHevcFrame frame;
        QwHevcRgbImage rgb;
        uint8_t *own_yuv;
        size_t own_size = 0;

        snprintf(path, sizeof(path), "%s/known/%s.hevc", g_data, kc->name);
        hevc = read_file(path, &hevc_size);
        CHECK(hevc != NULL && hevc_size > 0, "%s: read hevc", kc->name);
        if (!hevc) continue;
        snprintf(path, sizeof(path), "%s/known/%s.yuv420p", g_data, kc->name);
        ref_yuv = read_file(path, &ref_size);
        CHECK(ref_yuv != NULL, "%s: read yuv reference", kc->name);
        snprintf(path, sizeof(path), "%s/known/%s.rgb24", g_data, kc->name);
        ref_rgb = read_file(path, &rgb_size);
        CHECK(ref_rgb != NULL, "%s: read rgb reference", kc->name);
        if (!ref_yuv || !ref_rgb) { free(hevc); free(ref_yuv); free(ref_rgb); continue; }

        CHECK(qwhevc_probe(hevc, hevc_size) == 1, "%s: probe", kc->name);
        qwhevc_stream_info_init(&info);
        st = qwhevc_parse_stream(hevc, hevc_size, &info);
        CHECK(st == QWHEVC_OK, "%s: parse status %d", kc->name, (int)st);
        CHECK(info.decode_supported == 1, "%s: decode_supported", kc->name);
        CHECK(info.width == kc->w && info.height == kc->h,
              "%s: display dims %ux%u", kc->name, info.width, info.height);
        CHECK(info.coded_width == kc->cw && info.coded_height == kc->ch,
              "%s: coded dims %ux%u", kc->name, info.coded_width, info.coded_height);
        CHECK(info.bit_depth_luma == 8 && info.bit_depth_chroma == 8,
              "%s: bit depth", kc->name);
        CHECK(info.chroma_format == QWHEVC_CHROMA_420, "%s: chroma format", kc->name);
        CHECK(info.profile_idc == kc->profile && info.level_idc == kc->level,
              "%s: profile/level %u/%u", kc->name, info.profile_idc, info.level_idc);
        CHECK(info.nal_count >= 4, "%s: nal count %u", kc->name, info.nal_count);
        CHECK(info.vps_count == 1 && info.sps_count == 1 && info.pps_count == 1,
              "%s: parameter set counts", kc->name);
        CHECK(info.slice_count == 1 && info.intra_only == 1, "%s: slice counts", kc->name);
        CHECK(info.first_slice_type == 2, "%s: slice type %u", kc->name, info.first_slice_type);
        CHECK(info.sao_enabled == kc->sao, "%s: sao flag", kc->name);
        CHECK(info.entropy_coding_sync_enabled == kc->wpp, "%s: wpp flag", kc->name);
        CHECK(info.num_entry_point_offsets == (uint32_t)kc->entry,
              "%s: entry points %u", kc->name, info.num_entry_point_offsets);
        CHECK(info.deblocking_filter_disabled == kc->dbdis,
              "%s: deblocking disabled %d", kc->name, info.deblocking_filter_disabled);

        qwhevc_frame_init(&frame);
        st = qwhevc_decode(hevc, hevc_size, NULL, &frame);
        CHECK(st == QWHEVC_OK, "%s: decode status %d", kc->name, (int)st);
        if (st == QWHEVC_OK) {
            size_t ysz = (size_t)kc->w * kc->h;
            size_t csz = (size_t)(kc->w / 2) * (kc->h / 2);
            CHECK(frame.width == kc->w && frame.height == kc->h,
                  "%s: frame dims", kc->name);
            CHECK(frame.bit_depth == 8 && frame.chroma_format == QWHEVC_CHROMA_420,
                  "%s: frame format", kc->name);
            CHECK(frame.y_stride == kc->w && frame.cb_stride == kc->w / 2 &&
                  frame.cr_stride == kc->w / 2, "%s: frame strides", kc->name);
            own_yuv = frame_to_yuv(&frame, &own_size);
            CHECK(own_yuv != NULL && own_size == ref_size,
                  "%s: yuv size %zu vs %zu", kc->name, own_size, ref_size);
            if (own_yuv && own_size == ref_size) {
                int md = 0;
                double p = psnr_region(own_yuv, ref_yuv, ref_size, &md);
                CHECK(memcmp(own_yuv, ref_yuv, ref_size) == 0,
                      "%s: YUV mismatch (maxdiff %d psnr %.2f)", kc->name, md, p);
                (void)ysz; (void)csz;
            }
            free(own_yuv);
            qwhevc_rgb_image_init(&rgb);
            st = qwhevc_frame_to_rgb24(&frame, QWHEVC_COLOR_MATRIX_BT601, &rgb);
            CHECK(st == QWHEVC_OK, "%s: rgb convert %d", kc->name, (int)st);
            if (st == QWHEVC_OK) {
                CHECK(rgb.width == kc->w && rgb.height == kc->h &&
                      rgb.stride == kc->w * 3, "%s: rgb dims/stride", kc->name);
                CHECK((size_t)rgb.width * rgb.height * 3 == rgb_size,
                      "%s: rgb size", kc->name);
                if ((size_t)rgb.width * rgb.height * 3 == rgb_size)
                    CHECK(memcmp(rgb.pixels, ref_rgb, rgb_size) == 0,
                          "%s: RGB reference mismatch", kc->name);
            }
            qwhevc_rgb_image_free(&rgb);
        }
        qwhevc_frame_free(&frame);
        qwhevc_rgb_image_init(&rgb);
        st = qwhevc_decode_rgb24(hevc, hevc_size, NULL, &rgb);
        CHECK(st == QWHEVC_OK, "%s: decode_rgb24 %d", kc->name, (int)st);
        if (st == QWHEVC_OK) {
            CHECK((size_t)rgb.width * rgb.height * 3 == rgb_size &&
                  memcmp(rgb.pixels, ref_rgb, rgb_size) == 0,
                  "%s: decode_rgb24 reference mismatch", kc->name);
        }
        qwhevc_rgb_image_free(&rgb);
        free(hevc);
        free(ref_yuv);
        free(ref_rgb);
    }
}

/* ---------------- encoder round-trip ---------------- */

static int count_nal_types(const uint8_t *data, size_t size, int counts[3])
{
    size_t i = 0;
    counts[0] = counts[1] = counts[2] = 0;
    while (i + 3 <= size) {
        if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1) {
            size_t start = i + 3;
            if (start + 1 < size) {
                unsigned type = (unsigned)((data[start] >> 1) & 0x3f);
                if (type == 32) counts[0]++;
                else if (type == 33) counts[1]++;
                else if (type == 34) counts[2]++;
            }
            i = start;
        } else {
            i++;
        }
    }
    return 0;
}

static void check_encoder_output(const char *tag, const uint8_t *hevc, size_t hevc_size,
                                 const uint8_t *src_yuv, size_t src_size,
                                 uint32_t w, uint32_t h, const char *ref_name,
                                 double min_psnr)
{
    QwHevcStreamInfo info;
    QwHevcStatus st;
    QwHevcFrame frame;
    size_t ref_size = 0, own_size = 0;
    uint8_t *ref = NULL, *own = NULL;
    int nals[3];
    char path[1200];

    CHECK(qwhevc_probe(hevc, hevc_size) == 1, "%s: probe", tag);
    st = qwhevc_parse_stream(hevc, hevc_size, &info);
    CHECK(st == QWHEVC_OK, "%s: parse %d", tag, (int)st);
    CHECK(info.width == w && info.height == h, "%s: dims %ux%u", tag, info.width, info.height);
    CHECK(info.coded_width == ((w + 7) & ~7u) && info.coded_height == ((h + 7) & ~7u),
          "%s: coded dims %ux%u", tag, info.coded_width, info.coded_height);
    CHECK(info.bit_depth_luma == 8 && info.chroma_format == QWHEVC_CHROMA_420,
          "%s: format", tag);
    CHECK(info.profile_idc == 1, "%s: Main profile %u", tag, info.profile_idc);
    CHECK(info.level_idc == expected_level(((w + 7) & ~7u), ((h + 7) & ~7u)),
          "%s: level %u", tag, info.level_idc);
    CHECK(info.vps_count == 1 && info.sps_count == 1 && info.pps_count == 1,
          "%s: parameter sets", tag);
    CHECK(info.slice_count == 1 && info.intra_only == 1 && info.first_slice_type == 2,
          "%s: slice type/count", tag);
    CHECK(info.sao_enabled == 0 && info.deblocking_filter_disabled == 1 &&
          info.entropy_coding_sync_enabled == 0 && info.tiles_enabled == 0,
          "%s: encoder tool flags", tag);
    CHECK(info.decode_supported == 1, "%s: supported", tag);
    count_nal_types(hevc, hevc_size, nals);
    CHECK(nals[0] == 1 && nals[1] == 1 && nals[2] == 1, "%s: NAL types", tag);

    qwhevc_frame_init(&frame);
    st = qwhevc_decode(hevc, hevc_size, NULL, &frame);
    CHECK(st == QWHEVC_OK, "%s: decode %d", tag, (int)st);
    if (st != QWHEVC_OK) return;
    CHECK(frame.width == w && frame.height == h, "%s: frame dims", tag);
    own = frame_to_yuv(&frame, &own_size);
    CHECK(own != NULL && own_size == src_size, "%s: yuv size", tag);
    if (own && own_size == src_size) {
        int md = 0;
        double p = psnr_region(own, src_yuv, (size_t)w * h, &md);
        CHECK(p >= min_psnr, "%s: luma psnr %.2f < %.2f", tag, p, min_psnr);
        {
            int cmd = 0;
            double cp = psnr_region(own + (size_t)w * h, src_yuv + (size_t)w * h,
                                    src_size - (size_t)w * h, &cmd);
            CHECK(cp >= min_psnr - 8.0, "%s: chroma psnr %.2f", tag, cp);
        }
    }
    if (ref_name && ref_name[0]) {
        snprintf(path, sizeof(path), "%s/known/%s", g_data, ref_name);
        ref = read_file(path, &ref_size);
        CHECK(ref != NULL, "%s: read reference %s", tag, ref_name);
        if (ref && own && ref_size == own_size)
            CHECK(memcmp(ref, own, ref_size) == 0,
                  "%s: decoded output differs from independent ffmpeg reference", tag);
    }
    free(ref);
    free(own);
    qwhevc_frame_free(&frame);
}

static void run_roundtrip(void)
{
    /* Encoder snapshots: input -> encode -> decode equals ffmpeg's decode. */
    static const struct { const char *name; uint32_t w, h; } snaps[] = {
        { "enc_32x24_q26", 32, 24 },
        { "enc_72x40_q26", 72, 40 },
    };
    size_t i;
    for (i = 0; i < sizeof(snaps) / sizeof(snaps[0]); ++i) {
        char path[1200];
        size_t src_size = 0, out_size = 0, out2_size = 0;
        uint8_t *src, *out = NULL, *out2 = NULL;
        QwHevcImage img;
        QwHevcEncodeOptions opt;
        QwHevcStatus st;
        snprintf(path, sizeof(path), "%s/known/%s.src.yuv", g_data, snaps[i].name);
        src = read_file(path, &src_size);
        CHECK(src != NULL, "%s: read source", snaps[i].name);
        if (!src) continue;
        memset(&img, 0, sizeof(img));
        img.width = snaps[i].w;
        img.height = snaps[i].h;
        img.y = src;
        img.cb = src + (size_t)img.width * img.height;
        img.cr = img.cb + (size_t)(img.width / 2) * (img.height / 2);
        img.y_stride = img.width;
        img.cb_stride = img.width / 2;
        img.cr_stride = img.width / 2;
        qwhevc_encode_options_init(&opt);
        CHECK(opt.qp == 26 && opt.struct_size == sizeof(opt), "encode options init");
        st = qwhevc_encode_yuv420(&img, &opt, &out, &out_size);
        CHECK(st == QWHEVC_OK && out && out_size > 0, "%s: encode %d", snaps[i].name, (int)st);
        st = qwhevc_encode_yuv420(&img, &opt, &out2, &out2_size);
        CHECK(st == QWHEVC_OK && out2 && out2_size == out_size &&
              memcmp(out, out2, out_size) == 0, "%s: deterministic encode", snaps[i].name);
        {
            char refname[128];
            snprintf(refname, sizeof(refname), "%s.ffmpeg.yuv", snaps[i].name);
            check_encoder_output(snaps[i].name, out, out_size, src, src_size,
                                 snaps[i].w, snaps[i].h, refname, 34.0);
        }
        qwhevc_free(out);
        qwhevc_free(out2);
        free(src);
    }

    /* Encode/decode across sizes and QPs with registered quality bounds. */
    {
        static const struct { uint32_t w, h; } sizes[] = {
            { 8, 8 }, { 16, 16 }, { 18, 10 }, { 24, 16 }, { 32, 24 }, { 34, 18 },
            { 64, 48 }, { 72, 40 }, { 128, 96 }, { 130, 66 }, { 66, 130 },
        };
        static const int qps[] = { 10, 26, 40 };
        static const double min_psnr[3] = { 48.0, 34.0, 22.0 };
        static const int max_diff[3] = { 8, 24, 90 };
        size_t si, qi;
        for (si = 0; si < sizeof(sizes) / sizeof(sizes[0]); ++si) {
            for (qi = 0; qi < sizeof(qps) / sizeof(qps[0]); ++qi) {
                uint32_t w = sizes[si].w, h = sizes[si].h;
                size_t ysz = (size_t)w * h;
                size_t csz = (size_t)(w / 2) * (h / 2);
                uint8_t *y = (uint8_t *)malloc(ysz);
                uint8_t *cb = (uint8_t *)malloc(csz);
                uint8_t *cr = (uint8_t *)malloc(csz);
                uint8_t *ref = (uint8_t *)malloc(ysz + 2 * csz);
                uint8_t *own = NULL;
                size_t own_size = 0, out_size = 0;
                uint8_t *out = NULL;
                QwHevcImage img;
                QwHevcEncodeOptions opt;
                QwHevcFrame frame;
                QwHevcStatus st;
                char tag[64];
                CHECK(y && cb && cr && ref, "alloc pattern");
                if (!y || !cb || !cr || !ref) {
                    free(y); free(cb); free(cr); free(ref);
                    continue;
                }
                fill_pattern(y, cb, cr, (int)w, (int)h);
                memcpy(ref, y, ysz);
                memcpy(ref + ysz, cb, csz);
                memcpy(ref + ysz + csz, cr, csz);
                memset(&img, 0, sizeof(img));
                img.width = w; img.height = h;
                img.y = y; img.cb = cb; img.cr = cr;
                img.y_stride = w; img.cb_stride = w / 2; img.cr_stride = w / 2;
                qwhevc_encode_options_init(&opt);
                opt.qp = qps[qi];
                st = qwhevc_encode_yuv420(&img, &opt, &out, &out_size);
                snprintf(tag, sizeof(tag), "rt_%ux%u_q%d", w, h, qps[qi]);
                CHECK(st == QWHEVC_OK && out && out_size > 0, "%s: encode %d", tag, (int)st);
                if (st == QWHEVC_OK) {
                    QwHevcStreamInfo info;
                    qwhevc_stream_info_init(&info);
                    st = qwhevc_parse_stream(out, out_size, &info);
                    CHECK(st == QWHEVC_OK, "%s: parse %d", tag, (int)st);
                    if (st == QWHEVC_OK) {
                        CHECK(info.width == w && info.height == h &&
                              info.coded_width == ((w + 7) & ~7u) &&
                              info.coded_height == ((h + 7) & ~7u),
                              "%s: dims %ux%u coded %ux%u", tag, info.width, info.height,
                              info.coded_width, info.coded_height);
                        CHECK(info.level_idc == expected_level(((w + 7) & ~7u), ((h + 7) & ~7u)),
                              "%s: level %u", tag, info.level_idc);
                    }
                    qwhevc_frame_init(&frame);
                    st = qwhevc_decode(out, out_size, NULL, &frame);
                    CHECK(st == QWHEVC_OK, "%s: decode %d", tag, (int)st);
                    if (st == QWHEVC_OK) {
                        own = frame_to_yuv(&frame, &own_size);
                        CHECK(own && own_size == ysz + 2 * csz, "%s: yuv size", tag);
                        if (own && own_size == ysz + 2 * csz) {
                            int md = 0;
                            double p = psnr_region(own, ref, ysz, &md);
                            int cmd = 0;
                            double cp = psnr_region(own + ysz, ref + ysz, 2 * csz, &cmd);
                            CHECK(p >= min_psnr[qi], "%s: luma psnr %.2f < %.2f",
                                  tag, p, min_psnr[qi]);
                            CHECK(cp >= min_psnr[qi] - 8.0, "%s: chroma psnr %.2f", tag, cp);
                            CHECK(md <= max_diff[qi], "%s: luma maxdiff %d", tag, md);
                        }
                        free(own);
                    }
                    qwhevc_frame_free(&frame);
                    qwhevc_free(out);
                }
                free(y); free(cb); free(cr); free(ref);
            }
        }
    }

    /* RGB encode path: encode_rgb24 -> decode_rgb24 round trip. */
    {
        static const struct { uint32_t w, h; } sizes[] = { { 16, 16 }, { 32, 24 }, { 72, 40 } };
        size_t si;
        for (si = 0; si < sizeof(sizes) / sizeof(sizes[0]); ++si) {
            uint32_t w = sizes[si].w, h = sizes[si].h, x, y;
            size_t n = (size_t)w * h * 3;
            uint8_t *src = (uint8_t *)malloc(n);
            uint8_t *out = NULL;
            size_t out_size = 0;
            QwHevcRgbView view;
            QwHevcEncodeOptions opt;
            QwHevcRgbImage img;
            QwHevcStatus st;
            char tag[64];
            CHECK(src != NULL, "rgb alloc");
            if (!src) continue;
            for (y = 0; y < h; ++y)
                for (x = 0; x < w; ++x) {
                    uint8_t *p = src + ((size_t)y * w + x) * 3;
                    p[0] = (uint8_t)(x * 2 + y * 2 + 20);
                    p[1] = (uint8_t)(x + y * 2 + 40);
                    p[2] = (uint8_t)(x + y + 100);
                }
            memset(&view, 0, sizeof(view));
            view.width = w; view.height = h; view.pixels = src; view.stride = (size_t)w * 3;
            qwhevc_encode_options_init(&opt);
            opt.qp = 26;
            st = qwhevc_encode_rgb24(&view, &opt, &out, &out_size);
            snprintf(tag, sizeof(tag), "rgb_%ux%u", w, h);
            CHECK(st == QWHEVC_OK && out && out_size > 0, "%s: encode %d", tag, (int)st);
            if (st == QWHEVC_OK) {
                qwhevc_rgb_image_init(&img);
                st = qwhevc_decode_rgb24(out, out_size, NULL, &img);
                CHECK(st == QWHEVC_OK, "%s: decode_rgb24 %d", tag, (int)st);
                if (st == QWHEVC_OK) {
                    int md = 0;
                    double p = psnr_region(src, img.pixels, n, &md);
                    CHECK(p >= 32.0, "%s: rgb psnr %.2f", tag, p);
                    CHECK(md <= 24, "%s: rgb maxdiff %d", tag, md);
                }
                qwhevc_rgb_image_free(&img);
                qwhevc_free(out);
            }
            free(src);
        }
    }
}

/* ---------------- boundary / limits ---------------- */

static void run_boundary(void)
{
    /* Smallest valid dimensions, even non-multiple-of-8 dimensions. */
    static const struct { uint32_t w, h; } sizes[] = { { 8, 8 }, { 10, 10 }, { 18, 10 }, { 130, 66 }, { 66, 130 }, { 256, 64 } };
    size_t i;
    for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        uint32_t w = sizes[i].w, h = sizes[i].h, cw = w / 2, ch = h / 2;
        uint8_t *y = (uint8_t *)malloc((size_t)w * h);
        uint8_t *cb = (uint8_t *)malloc((size_t)cw * ch);
        uint8_t *cr = (uint8_t *)malloc((size_t)cw * ch);
        uint8_t *out = NULL;
        size_t out_size = 0;
        QwHevcImage img;
        QwHevcFrame frame;
        QwHevcStatus st;
        char tag[64];
        CHECK(y && cb && cr, "boundary alloc");
        if (!y || !cb || !cr) { free(y); free(cb); free(cr); continue; }
        fill_pattern(y, cb, cr, (int)w, (int)h);
        memset(&img, 0, sizeof(img));
        img.width = w; img.height = h;
        img.y = y; img.cb = cb; img.cr = cr;
        img.y_stride = w; img.cb_stride = cw; img.cr_stride = cw;
        st = qwhevc_encode_yuv420(&img, NULL, &out, &out_size);
        snprintf(tag, sizeof(tag), "boundary_%ux%u", w, h);
        CHECK(st == QWHEVC_OK, "%s: encode %d", tag, (int)st);
        if (st == QWHEVC_OK) {
            qwhevc_frame_init(&frame);
            st = qwhevc_decode(out, out_size, NULL, &frame);
            CHECK(st == QWHEVC_OK, "%s: decode %d", tag, (int)st);
            if (st == QWHEVC_OK) {
                CHECK(frame.width == w && frame.height == h, "%s: dims %ux%u", tag,
                      frame.width, frame.height);
                CHECK(frame.cb_stride == cw && frame.cr_stride == cw,
                      "%s: chroma strides", tag);
            }
            qwhevc_frame_free(&frame);
            qwhevc_free(out);
        }
        free(y); free(cb); free(cr);
    }

    /* Decode option limits: smaller limits reject, larger limits accept. */
    {
        size_t n = 0, out_size = 0;
        uint8_t *hevc, *out = NULL;
        char path[1200];
        QwHevcDecodeOptions opt;
        QwHevcFrame frame;
        QwHevcStatus st;
        snprintf(path, sizeof(path), "%s/known/x265_130x66_crop.hevc", g_data);
        hevc = read_file(path, &n);
        CHECK(hevc != NULL, "boundary: read 130x66");
        if (hevc) {
            memset(&opt, 0, sizeof(opt));
            opt.struct_size = sizeof(opt);
            opt.max_dimension = 128;
            qwhevc_frame_init(&frame);
            st = qwhevc_decode(hevc, n, &opt, &frame);
            CHECK(st == QWHEVC_ERR_RESOURCE, "boundary: max_dimension rejection %d", (int)st);
            CHECK(frame.y == NULL && frame.width == 0, "boundary: failed decode frame empty");
            qwhevc_frame_free(&frame);

            memset(&opt, 0, sizeof(opt));
            opt.struct_size = sizeof(opt);
            opt.max_pixels = 1000;
            st = qwhevc_decode(hevc, n, &opt, &frame);
            CHECK(st == QWHEVC_ERR_RESOURCE, "boundary: max_pixels rejection %d", (int)st);
            qwhevc_frame_free(&frame);

            memset(&opt, 0, sizeof(opt));
            opt.struct_size = sizeof(opt);
            opt.max_dimension = 256;
            opt.max_pixels = 64 * 1024 * 1024;
            st = qwhevc_decode(hevc, n, &opt, &frame);
            CHECK(st == QWHEVC_OK, "boundary: explicit limits accept %d", (int)st);
            qwhevc_frame_free(&frame);
            free(hevc);
        }
        /* Encode size validation. */
        {
            uint8_t y[256], cb[64], cr[64];
            QwHevcImage img;
            QwHevcEncodeOptions eopt;
            QwHevcStatus es;
            memset(y, 128, sizeof(y));
            memset(cb, 128, sizeof(cb));
            memset(cr, 128, sizeof(cr));
            memset(&img, 0, sizeof(img));
            img.width = 17; img.height = 16;
            img.y = y; img.cb = cb; img.cr = cr;
            img.y_stride = 17; img.cb_stride = 8; img.cr_stride = 8;
            es = qwhevc_encode_yuv420(&img, NULL, &out, &out_size);
            CHECK(es == QWHEVC_ERR_INVALID_ARGUMENT, "boundary: odd width rejected %d", (int)es);
            CHECK(out == NULL && out_size == 0, "boundary: failed encode outputs cleared");
            img.width = 4; img.height = 4; img.y_stride = 4; img.cb_stride = 2; img.cr_stride = 2;
            es = qwhevc_encode_yuv420(&img, NULL, &out, &out_size);
            CHECK(es == QWHEVC_ERR_INVALID_ARGUMENT, "boundary: tiny width rejected %d", (int)es);
            img.width = 8194; img.height = 8; img.y_stride = 8194; img.cb_stride = 4097; img.cr_stride = 4097;
            es = qwhevc_encode_yuv420(&img, NULL, &out, &out_size);
            CHECK(es == QWHEVC_ERR_RESOURCE, "boundary: oversized frame rejected %d", (int)es);
            img.width = 32; img.height = 24; img.y_stride = 32; img.cb_stride = 16; img.cr_stride = 16;
            qwhevc_encode_options_init(&eopt);
            eopt.qp = 52;
            es = qwhevc_encode_yuv420(&img, &eopt, &out, &out_size);
            CHECK(es == QWHEVC_ERR_INVALID_ARGUMENT, "boundary: qp 52 rejected %d", (int)es);
            eopt.qp = -1;
            es = qwhevc_encode_yuv420(&img, &eopt, &out, &out_size);
            CHECK(es == QWHEVC_ERR_INVALID_ARGUMENT, "boundary: qp -1 rejected %d", (int)es);
        }
    }
}

/* ---------------- negatives ---------------- */

typedef struct NegCase {
    const char *file;
    QwHevcStatus parse_status;
    QwHevcStatus decode_status;
    int probe;
    int check_info;
    uint32_t width, height, bit_depth, chroma, slice_count, first_slice_type;
} NegCase;

static const NegCase k_neg[] = {
    { "corrupt_vps_reserved.hevc", QWHEVC_ERR_INVALID_DATA, QWHEVC_ERR_INVALID_DATA, -1, 0, 0, 0, 0, 0, 0, 0xFFFFFFFFu },
    { "corrupt_sps.hevc", QWHEVC_ERR_INVALID_DATA, QWHEVC_ERR_INVALID_DATA, -1, 0, 0, 0, 0, 0, 0, 0xFFFFFFFFu },
    { "invalid_pps_id.hevc", QWHEVC_ERR_INVALID_DATA, QWHEVC_ERR_INVALID_DATA, -1, 0, 0, 0, 0, 0, 0, 0xFFFFFFFFu },
    { "corrupt_pps.hevc", QWHEVC_ERR_TRUNCATED, QWHEVC_ERR_TRUNCATED, -1, 0, 0, 0, 0, 0, 0, 0xFFFFFFFFu },
    { "truncated_sps.hevc", QWHEVC_ERR_TRUNCATED, QWHEVC_ERR_TRUNCATED, -1, 0, 0, 0, 0, 0, 0, 0xFFFFFFFFu },
    { "truncated_slice.hevc", QWHEVC_OK, QWHEVC_ERR_TRUNCATED, 1, 1, 32, 24, 8, 1, 1, 2 },
    { "bad_slice_header.hevc", QWHEVC_ERR_INVALID_DATA, QWHEVC_ERR_INVALID_DATA, -1, 0, 0, 0, 0, 0, 0, 0xFFFFFFFFu },
    { "missing_pps.hevc", QWHEVC_ERR_INVALID_DATA, QWHEVC_ERR_INVALID_DATA, -1, 0, 0, 0, 0, 0, 0, 0xFFFFFFFFu },
    { "missing_sps.hevc", QWHEVC_ERR_INVALID_DATA, QWHEVC_ERR_INVALID_DATA, -1, 0, 0, 0, 0, 0, 0, 0xFFFFFFFFu },
    { "bad_nal_header.hevc", QWHEVC_ERR_INVALID_DATA, QWHEVC_ERR_INVALID_DATA, -1, 0, 0, 0, 0, 0, 0, 0xFFFFFFFFu },
    { "garbage.bin", QWHEVC_ERR_INVALID_DATA, QWHEVC_ERR_INVALID_DATA, 0, 0, 0, 0, 0, 0, 0, 0xFFFFFFFFu },
    { "empty.bin", QWHEVC_ERR_TRUNCATED, QWHEVC_ERR_TRUNCATED, 0, 0, 0, 0, 0, 0, 0, 0xFFFFFFFFu },
    { "container_heic.bin", QWHEVC_ERR_INVALID_DATA, QWHEVC_ERR_INVALID_DATA, 0, 0, 0, 0, 0, 0, 0, 0xFFFFFFFFu },
    { "unsupported_10bit.hevc", QWHEVC_ERR_UNSUPPORTED, QWHEVC_ERR_UNSUPPORTED, 1, 1, 32, 24, 10, 1, 1, 2 },
    { "unsupported_444.hevc", QWHEVC_ERR_UNSUPPORTED, QWHEVC_ERR_UNSUPPORTED, 1, 1, 32, 24, 8, 3, 1, 2 },
    { "unsupported_10bit_main.hevc", QWHEVC_ERR_UNSUPPORTED, QWHEVC_ERR_UNSUPPORTED, 1, 1, 32, 24, 10, 1, 1, 2 },
    { "unsupported_12bit.hevc", QWHEVC_ERR_UNSUPPORTED, QWHEVC_ERR_UNSUPPORTED, 1, 1, 32, 24, 12, 1, 1, 2 },
    { "unsupported_422.hevc", QWHEVC_ERR_UNSUPPORTED, QWHEVC_ERR_UNSUPPORTED, 1, 1, 32, 24, 8, 2, 1, 2 },
    { "unsupported_444_main.hevc", QWHEVC_ERR_UNSUPPORTED, QWHEVC_ERR_UNSUPPORTED, 1, 1, 32, 24, 8, 3, 1, 2 },
    { "unsupported_444_wpp.hevc", QWHEVC_ERR_UNSUPPORTED, QWHEVC_ERR_UNSUPPORTED, 1, 1, 256, 256, 8, 3, 1, 2 },
    { "unsupported_monochrome.hevc", QWHEVC_ERR_UNSUPPORTED, QWHEVC_ERR_UNSUPPORTED, 1, 1, 32, 24, 8, 0, 1, 2 },
    { "unsupported_p_slice.hevc", QWHEVC_ERR_UNSUPPORTED, QWHEVC_ERR_UNSUPPORTED, 1, 1, 32, 24, 8, 1, 1, 1 },
    { "unsupported_two_pictures.hevc", QWHEVC_ERR_UNSUPPORTED, QWHEVC_ERR_UNSUPPORTED, 1, 1, 32, 24, 8, 1, 2, 2 },
};

static void run_negative(void)
{
    size_t i;
    for (i = 0; i < sizeof(k_neg) / sizeof(k_neg[0]); ++i) {
        const NegCase *nc = &k_neg[i];
        char path[1200];
        size_t n = 0;
        uint8_t *data;
        QwHevcStreamInfo info;
        QwHevcFrame frame;
        QwHevcStatus st;
        snprintf(path, sizeof(path), "%s/negative/%s", g_data, nc->file);
        data = read_file(path, &n);
        CHECK(data != NULL, "%s: read", nc->file);
        if (!data) continue;
        if (nc->probe >= 0)
            CHECK(qwhevc_probe(data, n) == nc->probe, "%s: probe", nc->file);
        qwhevc_stream_info_init(&info);
        st = qwhevc_parse_stream(data, n, &info);
        CHECK(st == nc->parse_status, "%s: parse status %d (expected %d)",
              nc->file, (int)st, (int)nc->parse_status);
        if (nc->check_info) {
            CHECK(info.width == nc->width && info.height == nc->height,
                  "%s: info dims %ux%u", nc->file, info.width, info.height);
            CHECK(info.bit_depth_luma == nc->bit_depth, "%s: info bit depth %u",
                  nc->file, info.bit_depth_luma);
            CHECK(info.chroma_format == nc->chroma, "%s: info chroma %u",
                  nc->file, info.chroma_format);
            CHECK(info.slice_count == nc->slice_count, "%s: info slice count %u",
                  nc->file, info.slice_count);
            CHECK(info.first_slice_type == nc->first_slice_type,
                  "%s: info slice type %u", nc->file, info.first_slice_type);
            CHECK(info.decode_supported == (nc->parse_status == QWHEVC_OK ? 1 : 0),
                  "%s: decode_supported", nc->file);
        }
        qwhevc_frame_init(&frame);
        st = qwhevc_decode(data, n, NULL, &frame);
        CHECK(st == nc->decode_status, "%s: decode status %d (expected %d)",
              nc->file, (int)st, (int)nc->decode_status);
        CHECK(frame.y == NULL && frame.cb == NULL && frame.cr == NULL &&
              frame.width == 0 && frame.height == 0,
              "%s: output frame cleared on failure", nc->file);
        qwhevc_frame_free(&frame);
        free(data);
    }

    /* API misuse and contract checks. */
    {
        uint8_t byte = 0;
        QwHevcStreamInfo info;
        QwHevcFrame frame;
        QwHevcRgbImage rgb;
        QwHevcImage img;
        uint8_t *out = (uint8_t *)&byte;
        size_t out_size = 99;
        QwHevcStatus st;

        CHECK(qwhevc_probe(NULL, 0) == 0, "negative: probe null");
        CHECK(qwhevc_probe(NULL, 10) == 0, "negative: probe null with size");
        CHECK(qwhevc_probe(&byte, 0) == 0, "negative: probe empty");
        CHECK(qwhevc_probe(&byte, 1) == 0, "negative: probe short");

        qwhevc_stream_info_init(&info);
        st = qwhevc_parse_stream(NULL, 10, &info);
        CHECK(st == QWHEVC_ERR_INVALID_ARGUMENT, "negative: parse null data %d", (int)st);
        st = qwhevc_parse_stream(&byte, 1, NULL);
        CHECK(st == QWHEVC_ERR_INVALID_ARGUMENT, "negative: parse null info %d", (int)st);

        st = qwhevc_decode(NULL, 10, NULL, &frame);
        CHECK(st == QWHEVC_ERR_INVALID_ARGUMENT, "negative: decode null data %d", (int)st);
        st = qwhevc_decode(&byte, 1, NULL, NULL);
        CHECK(st == QWHEVC_ERR_INVALID_ARGUMENT, "negative: decode null frame %d", (int)st);
        st = qwhevc_decode(&byte, 0, NULL, &frame);
        CHECK(st == QWHEVC_ERR_TRUNCATED, "negative: decode empty %d", (int)st);

        memset(&img, 0, sizeof(img));
        st = qwhevc_encode_yuv420(&img, NULL, &out, &out_size);
        CHECK(st == QWHEVC_ERR_INVALID_ARGUMENT, "negative: encode zero image %d", (int)st);
        CHECK(out == NULL && out_size == 0, "negative: encode output cleared");

        st = qwhevc_encode_yuv420(&img, NULL, NULL, &out_size);
        CHECK(st == QWHEVC_ERR_INVALID_ARGUMENT, "negative: encode null out ptr %d", (int)st);
        st = qwhevc_encode_yuv420(&img, NULL, &out, NULL);
        CHECK(st == QWHEVC_ERR_INVALID_ARGUMENT, "negative: encode null size ptr %d", (int)st);

        qwhevc_frame_free(NULL);
        qwhevc_rgb_image_free(NULL);
        qwhevc_free(NULL);
        qwhevc_frame_init(NULL);
        qwhevc_rgb_image_init(NULL);
        qwhevc_stream_info_init(NULL);
        qwhevc_encode_options_init(NULL);

        /* RGB conversion contract checks. */
        qwhevc_frame_init(&frame);
        st = qwhevc_frame_to_rgb24(&frame, QWHEVC_COLOR_MATRIX_BT601, &rgb);
        CHECK(st == QWHEVC_ERR_INVALID_ARGUMENT, "negative: rgb from empty frame %d", (int)st);
        frame.width = 3; frame.height = 2;
        frame.bit_depth = 8; frame.chroma_format = QWHEVC_CHROMA_420;
        frame.y = (uint8_t *)&byte; frame.cb = (uint8_t *)&byte; frame.cr = (uint8_t *)&byte;
        frame.y_stride = 3; frame.cb_stride = 2; frame.cr_stride = 2;
        st = qwhevc_frame_to_rgb24(&frame, QWHEVC_COLOR_MATRIX_BT601, &rgb);
        CHECK(st == QWHEVC_ERR_INVALID_ARGUMENT, "negative: rgb odd width %d", (int)st);
        frame.width = 4; frame.height = 2;
        frame.y_stride = 2;
        st = qwhevc_frame_to_rgb24(&frame, QWHEVC_COLOR_MATRIX_BT601, &rgb);
        CHECK(st == QWHEVC_ERR_INVALID_ARGUMENT, "negative: rgb small stride %d", (int)st);
        frame.y_stride = 4; frame.cb_stride = 2; frame.cr_stride = 2;
        frame.chroma_format = QWHEVC_CHROMA_444;
        st = qwhevc_frame_to_rgb24(&frame, QWHEVC_COLOR_MATRIX_BT601, &rgb);
        CHECK(st == QWHEVC_ERR_UNSUPPORTED, "negative: rgb 4:4:4 %d", (int)st);
        frame.chroma_format = QWHEVC_CHROMA_420;
        st = qwhevc_frame_to_rgb24(&frame, (QwHevcColorMatrix)7, &rgb);
        CHECK(st == QWHEVC_ERR_UNSUPPORTED, "negative: rgb bad matrix %d", (int)st);
        CHECK(rgb.pixels == NULL, "negative: failed rgb output empty");
    }
}

/* ---------------- API surface ---------------- */

static void run_api(void)
{
    QwHevcEncodeOptions eopt;
    QwHevcDecodeOptions dopt;
    QwHevcFrame frame;
    QwHevcRgbImage rgb;
    QwHevcStreamInfo info;

    CHECK(strcmp(qwhevc_version_string(), QWHEVC_VERSION_STRING) == 0, "version string");
    CHECK(strcmp(qwhevc_version_string(), "0.1.0") == 0, "version value");
    CHECK(qwhevc_version_number() ==
              ((uint32_t)QWHEVC_VERSION_MAJOR << 16 | (uint32_t)QWHEVC_VERSION_MINOR << 8 |
               (uint32_t)QWHEVC_VERSION_PATCH), "version number");
    CHECK(qwhevc_version_number() == 0x000100u, "version number value");
    CHECK(qwhevc_abi_version() == 1u, "abi version");
    CHECK(strcmp(qwhevc_abi_version() == QWHEVC_ABI_VERSION ? "1" : "0", "1") == 0,
          "abi define matches");
    CHECK(qwhevc_status_string(QWHEVC_OK) != NULL, "status ok string");
    CHECK(qwhevc_status_string(QWHEVC_ERR_INVALID_ARGUMENT) != NULL, "status arg string");
    CHECK(qwhevc_status_string(QWHEVC_ERR_INVALID_DATA) != NULL, "status data string");
    CHECK(qwhevc_status_string(QWHEVC_ERR_TRUNCATED) != NULL, "status trunc string");
    CHECK(qwhevc_status_string(QWHEVC_ERR_UNSUPPORTED) != NULL, "status unsupported string");
    CHECK(qwhevc_status_string(QWHEVC_ERR_RESOURCE) != NULL, "status resource string");
    CHECK(qwhevc_status_string(QWHEVC_ERR_INTERNAL) != NULL, "status internal string");
    CHECK(qwhevc_status_string((QwHevcStatus)12345) != NULL, "status unknown string");

    memset(&eopt, 0xAA, sizeof(eopt));
    qwhevc_encode_options_init(&eopt);
    CHECK(eopt.struct_size == sizeof(eopt), "encode options struct_size");
    CHECK(eopt.qp == QWHEVC_QP_DEFAULT, "encode options default qp");

    memset(&info, 0xAA, sizeof(info));
    qwhevc_stream_info_init(&info);
    CHECK(info.first_nal_type == 0xFFFFFFFFu && info.first_slice_type == 0xFFFFFFFFu,
          "stream info init sentinels");
    CHECK(info.decode_supported == 0 && info.width == 0, "stream info init zero");

    qwhevc_frame_init(&frame);
    CHECK(frame.y == NULL && frame.width == 0, "frame init");
    frame.y = (uint8_t *)malloc(16);
    frame.width = 4;
    qwhevc_frame_free(&frame);
    CHECK(frame.y == NULL && frame.width == 0, "frame free clears");
    qwhevc_frame_free(&frame); /* second free is safe on zeroed struct */
    qwhevc_rgb_image_init(&rgb);
    rgb.pixels = (uint8_t *)malloc(16);
    rgb.width = 2;
    qwhevc_rgb_image_free(&rgb);
    CHECK(rgb.pixels == NULL && rgb.width == 0, "rgb free clears");
    qwhevc_rgb_image_free(&rgb);

    /* Decode options validation. */
    memset(&dopt, 0, sizeof(dopt));
    dopt.struct_size = (uint32_t)sizeof(dopt) + 4;
    {
        size_t n = 0;
        uint8_t *hevc;
        char path[1200];
        snprintf(path, sizeof(path), "%s/known/heic_32x24.hevc", g_data);
        hevc = read_file(path, &n);
        CHECK(hevc != NULL, "api: read heic fixture");
        if (hevc) {
            QwHevcStatus st;
            qwhevc_frame_init(&frame);
            st = qwhevc_decode(hevc, n, &dopt, &frame);
            CHECK(st == QWHEVC_ERR_INVALID_ARGUMENT, "api: bad decode struct_size %d", (int)st);
            memset(&dopt, 0, sizeof(dopt));
            dopt.struct_size = (uint32_t)sizeof(dopt);
            dopt.color_matrix = 1;
            st = qwhevc_decode(hevc, n, &dopt, &frame);
            CHECK(st == QWHEVC_ERR_INVALID_ARGUMENT, "api: bad color matrix %d", (int)st);
            memset(&dopt, 0, sizeof(dopt));
            dopt.struct_size = (uint32_t)sizeof(dopt);
            dopt.max_dimension = 20000;
            st = qwhevc_decode(hevc, n, &dopt, &frame);
            CHECK(st == QWHEVC_ERR_INVALID_ARGUMENT, "api: too large max_dimension %d", (int)st);
            memset(&dopt, 0, sizeof(dopt));
            dopt.struct_size = (uint32_t)sizeof(dopt);
            dopt.max_pixels = 0xFFFFFFFFu;
            st = qwhevc_decode(hevc, n, &dopt, &frame);
            CHECK(st == QWHEVC_ERR_INVALID_ARGUMENT, "api: too large max_pixels %d", (int)st);
            memset(&dopt, 0, sizeof(dopt));
            dopt.struct_size = (uint32_t)sizeof(dopt);
            dopt.max_dimension = 64;
            dopt.max_pixels = 4096;
            st = qwhevc_decode(hevc, n, &dopt, &frame);
            CHECK(st == QWHEVC_OK, "api: valid options decode %d", (int)st);
            qwhevc_frame_free(&frame);
            free(hevc);
        }
    }

    /* Manual BT.601 conversion: neutral grey and simple chroma cases. */
    {
        uint8_t y[4] = { 16, 235, 126, 81 };
        uint8_t cb[2] = { 128, 128 };
        uint8_t cr[2] = { 128, 128 };
        QwHevcFrame f;
        QwHevcRgbImage out;
        QwHevcStatus st;
        memset(&f, 0, sizeof(f));
        f.width = 2;
        f.height = 2;
        f.bit_depth = 8;
        f.chroma_format = QWHEVC_CHROMA_420;
        f.y = y;
        f.cb = cb;
        f.cr = cr;
        f.y_stride = 2;
        f.cb_stride = 1;
        f.cr_stride = 1;
        qwhevc_rgb_image_init(&out);
        st = qwhevc_frame_to_rgb24(&f, QWHEVC_COLOR_MATRIX_BT601, &out);
        CHECK(st == QWHEVC_OK, "api: manual rgb st %d", (int)st);
        if (st == QWHEVC_OK) {
            CHECK(out.width == 2 && out.height == 2 && out.stride == 6, "api: manual rgb dims");
            /* Y=16 -> 0, Y=235 -> 219*76310>>16 = 255; Y=126 -> 110*76310>>16 = 128 */
            CHECK(out.pixels[0] == 0 && out.pixels[1] == 0 && out.pixels[2] == 0,
                  "api: manual rgb black (%u,%u,%u)", out.pixels[0], out.pixels[1], out.pixels[2]);
            CHECK(out.pixels[3] == 255 && out.pixels[4] == 255 && out.pixels[5] == 255,
                  "api: manual rgb white (%u,%u,%u)", out.pixels[3], out.pixels[4], out.pixels[5]);
            CHECK(out.pixels[6] == 128 && out.pixels[7] == 128 && out.pixels[8] == 128,
                  "api: manual rgb grey (%u,%u,%u)", out.pixels[6], out.pixels[7], out.pixels[8]);
            qwhevc_rgb_image_free(&out);
        }
    }

    /* Encode with padded source strides. */
    {
        uint32_t w = 32, h = 24;
        uint8_t *ys = (uint8_t *)malloc((size_t)(w + 8) * h);
        uint8_t *cbs = (uint8_t *)malloc((size_t)(w / 2 + 4) * (h / 2));
        uint8_t *crs = (uint8_t *)malloc((size_t)(w / 2 + 4) * (h / 2));
        uint8_t *yt = (uint8_t *)malloc((size_t)w * h);
        uint8_t *cbt = (uint8_t *)malloc((size_t)(w / 2) * (h / 2));
        uint8_t *crt = (uint8_t *)malloc((size_t)(w / 2) * (h / 2));
        QwHevcImage img;
        uint8_t *out = NULL, *out_tight = NULL;
        size_t out_size = 0, out_tight_size = 0;
        QwHevcStatus st;
        CHECK(ys && cbs && crs && yt && cbt && crt, "api: padded alloc");
        if (ys && cbs && crs && yt && cbt && crt) {
            uint32_t x, yy;
            fill_pattern(yt, cbt, crt, (int)w, (int)h);
            for (yy = 0; yy < h; ++yy)
                for (x = 0; x < w + 8; ++x)
                    ys[(size_t)yy * (w + 8) + x] = x < w ? yt[(size_t)yy * w + x] : 0xEE;
            for (yy = 0; yy < h / 2; ++yy)
                for (x = 0; x < w / 2 + 4; ++x) {
                    cbs[(size_t)yy * (w / 2 + 4) + x] = x < w / 2 ? cbt[(size_t)yy * (w / 2) + x] : 0xDD;
                    crs[(size_t)yy * (w / 2 + 4) + x] = x < w / 2 ? crt[(size_t)yy * (w / 2) + x] : 0xCC;
                }
            memset(&img, 0, sizeof(img));
            img.width = w; img.height = h;
            img.y = ys; img.cb = cbs; img.cr = crs;
            img.y_stride = w + 8; img.cb_stride = w / 2 + 4; img.cr_stride = w / 2 + 4;
            st = qwhevc_encode_yuv420(&img, NULL, &out, &out_size);
            CHECK(st == QWHEVC_OK, "api: padded encode %d", (int)st);
            img.y = yt; img.cb = cbt; img.cr = crt;
            img.y_stride = w; img.cb_stride = w / 2; img.cr_stride = w / 2;
            st = qwhevc_encode_yuv420(&img, NULL, &out_tight, &out_tight_size);
            CHECK(st == QWHEVC_OK, "api: tight encode %d", (int)st);
            CHECK(out_size == out_tight_size && out && out_tight &&
                  memcmp(out, out_tight, out_size) == 0,
                  "api: padded stride must not change encoded stream");
            qwhevc_free(out);
            qwhevc_free(out_tight);
        }
        free(ys); free(cbs); free(crs); free(yt); free(cbt); free(crt);
    }

    /* Encode RGB input validation. */
    {
        uint8_t rgb_in[64 * 3];
        QwHevcRgbView view;
        uint8_t *out = NULL;
        size_t out_size = 0;
        QwHevcStatus st;
        memset(rgb_in, 128, sizeof(rgb_in));
        memset(&view, 0, sizeof(view));
        view.width = 8; view.height = 8; view.pixels = rgb_in; view.stride = 8 * 3;
        st = qwhevc_encode_rgb24(&view, NULL, &out, &out_size);
        CHECK(st == QWHEVC_OK, "api: rgb 8x8 accepted %d", (int)st);
        if (st == QWHEVC_OK) qwhevc_free(out);
        out = NULL; out_size = 0;
        view.width = 6; view.height = 6; view.stride = 6 * 3;
        st = qwhevc_encode_rgb24(&view, NULL, &out, &out_size);
        CHECK(st == QWHEVC_ERR_INVALID_ARGUMENT, "api: rgb 6x6 rejected %d", (int)st);
        CHECK(out == NULL && out_size == 0, "api: rgb rejected outputs cleared");
        view.width = 9; view.height = 8; view.stride = 9 * 3;
        st = qwhevc_encode_rgb24(&view, NULL, &out, &out_size);
        CHECK(st == QWHEVC_ERR_INVALID_ARGUMENT, "api: rgb odd width rejected %d", (int)st);
        view.width = 8; view.height = 8; view.stride = 20;
        st = qwhevc_encode_rgb24(&view, NULL, &out, &out_size);
        CHECK(st == QWHEVC_ERR_INVALID_ARGUMENT, "api: rgb small stride rejected %d", (int)st);
        view.width = 8; view.height = 8; view.pixels = NULL; view.stride = 24;
        st = qwhevc_encode_rgb24(&view, NULL, &out, &out_size);
        CHECK(st == QWHEVC_ERR_INVALID_ARGUMENT, "api: rgb null pixels rejected %d", (int)st);
    }
}

static int run_group(const char *name)
{
    if (strcmp(name, "known") == 0) run_known();
    else if (strcmp(name, "roundtrip") == 0) run_roundtrip();
    else if (strcmp(name, "boundary") == 0) run_boundary();
    else if (strcmp(name, "negative") == 0) run_negative();
    else if (strcmp(name, "api") == 0) run_api();
    else {
        fprintf(stderr, "unknown test group '%s'\n", name);
        return 2;
    }
    printf("%s: %d checks, %d failures\n", name, g_checks, g_failures);
    return g_failures ? 1 : 0;
}

int main(int argc, char **argv)
{
    const char *group = argc > 1 ? argv[1] : "known";
    if (argc > 2) snprintf(g_data, sizeof(g_data), "%s", argv[2]);
    else snprintf(g_data, sizeof(g_data), "%s",
#ifdef QWHEVC_TEST_DATA_DIR
                  QWHEVC_TEST_DATA_DIR
#else
                  "tests/data"
#endif
    );
    return run_group(group);
}
