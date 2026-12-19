/* Quirewise HEVC - standalone HEVC (H.265) 8-bit intra frame codec.
 *
 * Public C11 API. The library is self-contained: it has no third-party
 * runtime dependencies and never depends on Quirewise Image, HEIF, PDF, the
 * SDK or the CLI.
 *
 * Scope of this release (0.1.0):
 *   - decode: HEVC Main-compatible 8-bit 4:2:0 intra pictures in Annex-B
 *     byte streams (IDR_W_RADL / IDR_N_LP, one slice per picture, WPP entry
 *     points supported, SAO and deblocking supported);
 *   - encode: 8-bit 4:2:0 intra pictures, one IDR slice per picture, written
 *     as an Annex-B byte stream (VPS + SPS + PPS + IDR slice);
 *   - parse:  VPS / SPS / PPS / slice headers and stream structure for the
 *     supported subset.
 *
 * Unsupported HEVC features (10/12-bit, 4:2:2, 4:4:4, inter slices, tiles,
 * multiple slices, dependent slice segments, SCC/range extensions, ...) are
 * rejected with QWHEVC_ERR_UNSUPPORTED by the parse/decode entry points.
 *
 * Memory ownership:
 *   - every buffer returned by this library is allocated by the library and
 *     must be released with the matching free function;
 *   - qwhevc_decode() / qwhevc_decode_rgb24() / qwhevc_frame_to_rgb24()
 *     only write their output structure after clearing it; a failed call
 *     leaves an empty (zeroed) output structure that still must be passed to
 *     the matching free function (which accepts empty structures);
 *   - qwhevc_encode_yuv420() / qwhevc_encode_rgb24() return a newly allocated
 *     buffer that must be released with qwhevc_free().
 */
#ifndef QUIREWISE_HEVC_HEVC_H
#define QUIREWISE_HEVC_HEVC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define QWHEVC_VERSION_MAJOR 0
#define QWHEVC_VERSION_MINOR 1
#define QWHEVC_VERSION_PATCH 0
#define QWHEVC_VERSION_STRING "0.1.0"
#define QWHEVC_ABI_VERSION 1u

#if defined(_WIN32) && !defined(QWHEVC_STATIC)
#  if defined(QWHEVC_BUILDING_DLL)
#    define QWHEVC_API __declspec(dllexport)
#  else
#    define QWHEVC_API __declspec(dllimport)
#  endif
#elif defined(QWHEVC_BUILDING_DLL) && (defined(__GNUC__) || defined(__clang__))
#  define QWHEVC_API __attribute__((visibility("default")))
#else
#  define QWHEVC_API
#endif

/* Default resource limits used when the corresponding option is 0. */
#define QWHEVC_DEFAULT_MAX_DIMENSION 8192u
#define QWHEVC_DEFAULT_MAX_PIXELS (64u * 1024u * 1024u)

/* Encoder QP range; the default is 26. */
#define QWHEVC_QP_MIN 0
#define QWHEVC_QP_MAX 51
#define QWHEVC_QP_DEFAULT 26

/* Status codes. Zero is success; negative values are errors. The values are
 * part of the ABI. */
typedef enum QwHevcStatus {
    QWHEVC_OK = 0,
    /* A caller-supplied pointer, size, option value or option struct size is
     * invalid. */
    QWHEVC_ERR_INVALID_ARGUMENT = -1,
    /* The bitstream is structurally malformed (bad parameter set, bad
     * syntax, invalid NAL layout, missing required parameter set, ...). */
    QWHEVC_ERR_INVALID_DATA = -2,
    /* The bitstream ends before the required data is complete. */
    QWHEVC_ERR_TRUNCATED = -3,
    /* The stream is well formed but uses a feature outside the supported
     * subset (bit depth, chroma format, inter slice, tiles, ...). */
    QWHEVC_ERR_UNSUPPORTED = -4,
    /* A resource limit was exceeded or an allocation failed. */
    QWHEVC_ERR_RESOURCE = -5,
    /* An internal invariant failed; this indicates a library defect. */
    QWHEVC_ERR_INTERNAL = -6
} QwHevcStatus;

/* Chroma formats as signalled by HEVC chroma_format_idc. */
typedef enum QwHevcChromaFormat {
    QWHEVC_CHROMA_MONO = 0,
    QWHEVC_CHROMA_420 = 1,
    QWHEVC_CHROMA_422 = 2,
    QWHEVC_CHROMA_444 = 3
} QwHevcChromaFormat;

/* YCbCr -> RGB conversion matrix. Only the limited-range BT.601 matrix used
 * by the migrated reference implementation is supported. */
typedef enum QwHevcColorMatrix {
    QWHEVC_COLOR_MATRIX_BT601 = 0
} QwHevcColorMatrix;

/* Optional decode configuration. Pass NULL to use all defaults. When not
 * NULL, struct_size must equal sizeof(QwHevcDecodeOptions). Fields left zero
 * select the defaults noted below. */
typedef struct QwHevcDecodeOptions {
    uint32_t struct_size;
    /* Maximum accepted coded/display dimension in luma samples.
     * 0 selects QWHEVC_DEFAULT_MAX_DIMENSION. */
    uint32_t max_dimension;
    /* Maximum accepted display luma samples (width * height).
     * 0 selects QWHEVC_DEFAULT_MAX_PIXELS. */
    uint32_t max_pixels;
    /* QwHevcColorMatrix value used by qwhevc_decode_rgb24().
     * 0 (QWHEVC_COLOR_MATRIX_BT601) is the only supported value. */
    int32_t color_matrix;
    uint32_t reserved[4];
} QwHevcDecodeOptions;

/* Optional encode configuration. Pass NULL to use all defaults. When not
 * NULL, struct_size must equal sizeof(QwHevcEncodeOptions). */
typedef struct QwHevcEncodeOptions {
    uint32_t struct_size;
    /* Quantisation parameter in [QWHEVC_QP_MIN, QWHEVC_QP_MAX]. */
    int32_t qp;
    uint32_t reserved[4];
} QwHevcEncodeOptions;

/* Decoded frame in planar 8-bit 4:2:0 layout. Width/height are the display
 * (conformance-cropped) dimensions. The three planes are tightly packed rows
 * with the recorded strides; chroma planes are ceil(width/2) x
 * ceil(height/2) for 4:2:0 (currently display dimensions are always even, so
 * chroma dimensions are width/2 x height/2). */
typedef struct QwHevcFrame {
    uint32_t width;
    uint32_t height;
    uint32_t bit_depth;      /* always 8 in this release */
    uint32_t chroma_format;  /* QwHevcChromaFormat, always QWHEVC_CHROMA_420 */
    uint32_t y_stride;
    uint32_t cb_stride;
    uint32_t cr_stride;
    uint8_t *y;
    uint8_t *cb;
    uint8_t *cr;
} QwHevcFrame;

/* Decoded image converted to packed 8-bit RGB (3 bytes per pixel, no
 * padding; stride == width * 3). */
typedef struct QwHevcRgbImage {
    uint32_t width;
    uint32_t height;
    uint32_t stride;
    uint8_t *pixels;
} QwHevcRgbImage;

/* Caller-owned planar 8-bit 4:2:0 input frame for qwhevc_encode_yuv420().
 * Width and height must be even and within the encoder's limits. Strides are
 * in bytes and must be at least the plane width. */
typedef struct QwHevcImage {
    uint32_t width;
    uint32_t height;
    const uint8_t *y;
    const uint8_t *cb;
    const uint8_t *cr;
    size_t y_stride;
    size_t cb_stride;
    size_t cr_stride;
} QwHevcImage;

/* Caller-owned packed RGB24 input for qwhevc_encode_rgb24(). Stride is in
 * bytes and must be at least width * 3. */
typedef struct QwHevcRgbView {
    uint32_t width;
    uint32_t height;
    const uint8_t *pixels;
    size_t stride;
} QwHevcRgbView;

/* Parsed stream summary filled by qwhevc_parse_stream(). All fields are
 * informational; use the function status to decide whether the stream is
 * decodable. When parsing fails, fields discovered before the failure are
 * still populated (the struct is always initialised). */
typedef struct QwHevcStreamInfo {
    uint32_t width;               /* display width (conformance cropped) */
    uint32_t height;              /* display height (conformance cropped) */
    uint32_t coded_width;         /* pic_width_in_luma_samples */
    uint32_t coded_height;        /* pic_height_in_luma_samples */
    uint32_t conformance_window[4]; /* left, right, top, bottom offsets */
    uint32_t bit_depth_luma;      /* 8 for supported streams */
    uint32_t bit_depth_chroma;
    uint32_t chroma_format;       /* QwHevcChromaFormat */
    uint32_t profile_space;
    uint32_t profile_idc;
    uint32_t tier_flag;
    uint32_t level_idc;
    uint32_t log2_ctb_size;       /* 4..6 */
    uint32_t nal_count;           /* total NAL units found */
    uint32_t vps_count;
    uint32_t sps_count;
    uint32_t pps_count;
    uint32_t slice_count;         /* VCL NAL units (slice segments) */
    uint32_t first_slice_type;    /* 0 = B, 1 = P, 2 = I; 0xFFFFFFFF when none */
    uint32_t first_nal_type;      /* first NAL unit type; 0xFFFFFFFF when none */
    uint32_t num_entry_point_offsets; /* first slice; WPP row offsets */
    int has_vps;
    int has_sps;
    int has_pps;
    int intra_only;               /* 1 when every VCL NAL is an I slice */
    int sao_enabled;
    int deblocking_filter_disabled;
    int entropy_coding_sync_enabled;
    int tiles_enabled;
    int decode_supported;         /* 1 when qwhevc_decode() accepts the stream */
} QwHevcStreamInfo;

/* ---- library identity ---- */

QWHEVC_API const char *qwhevc_version_string(void);
/* (major << 16) | (minor << 8) | patch */
QWHEVC_API uint32_t qwhevc_version_number(void);
QWHEVC_API uint32_t qwhevc_abi_version(void);
QWHEVC_API const char *qwhevc_status_string(QwHevcStatus status);

/* ---- stream inspection ---- */

/* Returns 1 when the buffer looks like an Annex-B HEVC byte stream (a valid
 * start code followed by a plausible NAL unit header), 0 otherwise. This is
 * a cheap syntactic probe and does not validate the parameter sets. */
QWHEVC_API int qwhevc_probe(const uint8_t *data, size_t size);

/* Initialise a QwHevcStreamInfo to empty defaults. */
QWHEVC_API void qwhevc_stream_info_init(QwHevcStreamInfo *info);

/* Parse and validate the parameter sets and the first picture of an Annex-B
 * stream without reconstructing pixels. Supported streams return QWHEVC_OK
 * with decode_supported == 1. Streams that are structurally valid but use
 * features outside the supported subset return QWHEVC_ERR_UNSUPPORTED with
 * the fields discovered so far populated and decode_supported == 0. Malformed
 * or truncated input returns QWHEVC_ERR_INVALID_DATA / QWHEVC_ERR_TRUNCATED /
 * QWHEVC_ERR_RESOURCE. */
QWHEVC_API QwHevcStatus qwhevc_parse_stream(const uint8_t *data, size_t size,
                                            QwHevcStreamInfo *info);

/* ---- decode ---- */

/* Initialise/free frame structures. Both accept NULL. Freeing an already
 * freed or zeroed structure is safe once the structure has been re-initialised
 * or zeroed; callers must not free the same live structure twice. */
QWHEVC_API void qwhevc_frame_init(QwHevcFrame *frame);
QWHEVC_API void qwhevc_frame_free(QwHevcFrame *frame);
QWHEVC_API void qwhevc_rgb_image_init(QwHevcRgbImage *image);
QWHEVC_API void qwhevc_rgb_image_free(QwHevcRgbImage *image);

/* Decode the first (and only) picture of an Annex-B HEVC stream to 8-bit
 * 4:2:0 planar YCbCr. On failure the frame is left empty and *frame's fields
 * are zeroed. */
QWHEVC_API QwHevcStatus qwhevc_decode(const uint8_t *data, size_t size,
                                      const QwHevcDecodeOptions *options,
                                      QwHevcFrame *frame);

/* Decode and convert to packed RGB24 using the configured colour matrix
 * (limited-range BT.601 only). */
QWHEVC_API QwHevcStatus qwhevc_decode_rgb24(const uint8_t *data, size_t size,
                                            const QwHevcDecodeOptions *options,
                                            QwHevcRgbImage *image);

/* Convert an already decoded frame to packed RGB24. */
QWHEVC_API QwHevcStatus qwhevc_frame_to_rgb24(const QwHevcFrame *frame,
                                              QwHevcColorMatrix matrix,
                                              QwHevcRgbImage *image);

/* ---- encode ---- */

/* Fill an encode options structure with defaults (QP = 26). */
QWHEVC_API void qwhevc_encode_options_init(QwHevcEncodeOptions *options);

/* Encode a single 8-bit 4:2:0 intra frame to an Annex-B HEVC byte stream
 * (VPS, SPS, PPS and one IDR_W_RADL slice; no HEIF container). Input
 * dimensions must be even, at least 8x8 and within the default resource
 * limits. On success *out_data receives a library-allocated buffer (release
 * with qwhevc_free()) and *out_size its byte length. On failure *out_data is
 * NULL and *out_size is 0. */
QWHEVC_API QwHevcStatus qwhevc_encode_yuv420(const QwHevcImage *image,
                                             const QwHevcEncodeOptions *options,
                                             uint8_t **out_data,
                                             size_t *out_size);

/* Convert packed RGB24 to limited-range BT.601 4:2:0 and encode as above. */
QWHEVC_API QwHevcStatus qwhevc_encode_rgb24(const QwHevcRgbView *image,
                                            const QwHevcEncodeOptions *options,
                                            uint8_t **out_data,
                                            size_t *out_size);

/* Release a buffer returned by qwhevc_encode_*(). Accepts NULL. */
QWHEVC_API void qwhevc_free(void *buffer);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_HEVC_HEVC_H */
