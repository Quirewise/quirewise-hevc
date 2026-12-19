/* Bit/byte stream helpers, Annex-B NAL scanning and RBSP conversion. */
#include "hevc_internal.h"

#include <stdlib.h>
#include <string.h>

/* ---------------- growable byte buffer ---------------- */

void qwhevc_buf_init(QwHevcBuf *buf)
{
    if (!buf) return;
    buf->data = NULL;
    buf->size = 0;
    buf->cap = 0;
    buf->error = 0;
}

void qwhevc_buf_free(QwHevcBuf *buf)
{
    if (!buf) return;
    free(buf->data);
    buf->data = NULL;
    buf->size = 0;
    buf->cap = 0;
    buf->error = 0;
}

static int qwhevc_buf_reserve(QwHevcBuf *buf, size_t extra)
{
    size_t need;
    size_t cap;
    uint8_t *data;
    if (!buf || buf->error) return 0;
    if (extra > (size_t)-1 - buf->size) {
        buf->error = 1;
        return 0;
    }
    need = buf->size + extra;
    if (need <= buf->cap) return 1;
    cap = buf->cap ? buf->cap : 64;
    while (cap < need) {
        if (cap > ((size_t)-1) / 2) {
            cap = need;
            break;
        }
        cap *= 2;
    }
    data = (uint8_t *)realloc(buf->data, cap);
    if (!data) {
        buf->error = 1;
        return 0;
    }
    buf->data = data;
    buf->cap = cap;
    return 1;
}

int qwhevc_buf_push(QwHevcBuf *buf, uint8_t byte)
{
    if (!qwhevc_buf_reserve(buf, 1)) return 0;
    buf->data[buf->size++] = byte;
    return 1;
}

int qwhevc_buf_append(QwHevcBuf *buf, const void *data, size_t size)
{
    if (!buf || buf->error) return 0;
    if (size == 0) return 1;
    if (!data) {
        buf->error = 1;
        return 0;
    }
    if (!qwhevc_buf_reserve(buf, size)) return 0;
    memcpy(buf->data + buf->size, data, size);
    buf->size += size;
    return 1;
}

/* ---------------- bit writer ---------------- */

void qwhevc_bw_init(QwHevcBitWriter *bw, QwHevcBuf *buf)
{
    if (!bw) return;
    bw->buf = buf;
    bw->bit_buf = 0;
    bw->bit_count = 0;
    bw->error = 0;
}

int qwhevc_bw_put(QwHevcBitWriter *bw, uint32_t value, unsigned bits)
{
    unsigned i;
    if (!bw || !bw->buf || bw->error) return 0;
    if (bits > 32) {
        bw->error = 1;
        return 0;
    }
    for (i = 0; i < bits; ++i) {
        unsigned shift = bits - 1 - i;
        uint32_t bit = (value >> shift) & 1u;
        bw->bit_buf = (bw->bit_buf << 1) | bit;
        bw->bit_count++;
        if (bw->bit_count == 8) {
            if (!qwhevc_buf_push(bw->buf, (uint8_t)bw->bit_buf)) {
                bw->error = 1;
                return 0;
            }
            bw->bit_buf = 0;
            bw->bit_count = 0;
        }
    }
    return 1;
}

int qwhevc_bw_put_ue(QwHevcBitWriter *bw, uint32_t value)
{
    unsigned bits = 0;
    uint32_t v = value + 1u;
    if (!bw || bw->error) return 0;
    while ((v >> bits) > 1u) bits++;
    if (!qwhevc_bw_put(bw, 0, bits)) return 0;
    return qwhevc_bw_put(bw, v, bits + 1);
}

int qwhevc_bw_put_se(QwHevcBitWriter *bw, int32_t value)
{
    uint32_t v;
    if (value <= 0) v = (uint32_t)(-value) * 2u;
    else v = (uint32_t)value * 2u - 1u;
    return qwhevc_bw_put_ue(bw, v);
}

static int qwhevc_bw_align_zero(QwHevcBitWriter *bw)
{
    if (!bw || bw->error) return 0;
    if (bw->bit_count > 0) {
        unsigned pad = 8u - (unsigned)bw->bit_count;
        if (!qwhevc_bw_put(bw, 0, pad)) return 0;
    }
    return 1;
}

int qwhevc_bw_put_trailing(QwHevcBitWriter *bw)
{
    if (!bw || bw->error) return 0;
    if (!qwhevc_bw_put(bw, 1, 1)) return 0;
    return qwhevc_bw_align_zero(bw);
}

/* ---------------- bit reader ---------------- */

void qwhevc_reader_init(QwHevcBitReader *br, const uint8_t *data, size_t size)
{
    if (!br) return;
    memset(br, 0, sizeof(*br));
    br->data = data;
    br->size = data ? size : 0;
}

uint32_t qwhevc_read_bits(QwHevcBitReader *br, unsigned n)
{
    uint32_t value = 0;
    unsigned left;
    if (!br || br->error) return 0;
    if (n == 0) return 0;
    if (n > 32) {
        br->error = 1;
        return 0;
    }
    left = n;
    while (left-- > 0) {
        size_t byte;
        unsigned bit;
        if (br->bit_pos >= br->size * 8) {
            br->error = 1;
            br->eof = 1;
            return value << (left + 1);
        }
        byte = br->bit_pos >> 3;
        bit = 7u - (unsigned)(br->bit_pos & 7u);
        value = (value << 1) | ((br->data[byte] >> bit) & 1u);
        br->bit_pos++;
    }
    return value;
}

uint32_t qwhevc_read_ue(QwHevcBitReader *br)
{
    unsigned zeros = 0;
    uint32_t value;
    if (!br || br->error) return 0;
    while (!br->error && qwhevc_read_bits(br, 1) == 0) {
        zeros++;
        if (zeros > 31) {
            br->error = 1;
            return 0;
        }
    }
    if (br->error) return 0;
    if (zeros == 0) return 0;
    value = qwhevc_read_bits(br, zeros);
    return (((uint32_t)1 << zeros) - 1u) + value;
}

int32_t qwhevc_read_se(QwHevcBitReader *br)
{
    uint32_t v = qwhevc_read_ue(br);
    if (v & 1u) return (int32_t)((v + 1u) >> 1);
    return -(int32_t)(v >> 1);
}

size_t qwhevc_bits_read(const QwHevcBitReader *br)
{
    return br ? br->bit_pos : 0;
}

QwHevcStatus qwhevc_reader_status(const QwHevcBitReader *br)
{
    if (!br || !br->error) return QWHEVC_OK;
    return br->eof ? QWHEVC_ERR_TRUNCATED : QWHEVC_ERR_INVALID_DATA;
}

/* ---------------- Annex-B / RBSP ---------------- */

static const uint8_t *find_start_code(const uint8_t *p, const uint8_t *end)
{
    while (p + 3 <= end) {
        if (p[0] == 0 && p[1] == 0 && p[2] == 1) return p;
        p++;
    }
    return NULL;
}

int qwhevc_annexb_next(const uint8_t **cursor, const uint8_t *end,
                       QwHevcNalUnit *nal)
{
    const uint8_t *p;
    const uint8_t *sc;
    const uint8_t *start;
    const uint8_t *next;
    const uint8_t *nal_end;
    const uint8_t *t;
    unsigned b0;
    unsigned b1;
    int saw_garbage = 0;

    if (!cursor || !*cursor || !end || !nal) return 0;
    p = *cursor;
    if (p > end) return 0;
    if (p == end) return 0;
    sc = find_start_code(p, end);
    if (!sc) {
        /* Only trailing zeros are acceptable. */
        for (t = p; t < end; ++t)
            if (*t != 0) saw_garbage = 1;
        *cursor = end;
        return saw_garbage ? -1 : 0;
    }
    for (t = p; t < sc; ++t)
        if (*t != 0) return -1;
    start = sc + 3;
    next = find_start_code(start, end);
    nal_end = next ? next : end;
    while (nal_end > start && nal_end[-1] == 0) nal_end--;
    *cursor = next ? next : end;
    if (nal_end - start < 2) return -1;
    b0 = start[0];
    b1 = start[1];
    if (b0 & 0x80u) return -1; /* forbidden_zero_bit */
    if ((b1 & 7u) == 0) return -1; /* nuh_temporal_id_plus1 */
    nal->ebsp = start;
    nal->ebsp_size = (size_t)(nal_end - start);
    nal->nal_type = (b0 >> 1) & 0x3fu;
    nal->layer_id = ((b0 & 1u) << 5) | (b1 >> 3);
    nal->temporal_id_plus1 = b1 & 7u;
    return 1;
}

size_t qwhevc_nal_to_rbsp(const uint8_t *nal, size_t nal_size,
                          uint8_t *rbsp, size_t capacity, int *truncated)
{
    size_t i;
    size_t out = 0;
    if (truncated) *truncated = 0;
    if (!nal || !rbsp) return 0;
    for (i = 0; i < nal_size; ++i) {
        if (i + 2 < nal_size && nal[i] == 0 && nal[i + 1] == 0 &&
            nal[i + 2] == 3) {
            if (out + 2 > capacity) {
                if (truncated) *truncated = 1;
                return out;
            }
            rbsp[out++] = 0;
            rbsp[out++] = 0;
            i += 2;
        } else {
            if (out + 1 > capacity) {
                if (truncated) *truncated = 1;
                return out;
            }
            rbsp[out++] = nal[i];
        }
    }
    return out;
}

int qwhevc_write_nal(QwHevcBuf *out, unsigned nal_type,
                     const uint8_t *rbsp, size_t rbsp_size)
{
    size_t i;
    unsigned zeros = 0;
    uint8_t header[2];
    if (!out || out->error) return 0;
    if (nal_type > 63u) return 0;
    header[0] = (uint8_t)((nal_type & 0x3fu) << 1);
    header[1] = 0x01; /* nuh_layer_id = 0, nuh_temporal_id_plus1 = 1 */
    if (!qwhevc_buf_append(out, "\x00\x00\x00\x01", 4)) return 0;
    if (!qwhevc_buf_append(out, header, 2)) return 0;
    for (i = 0; i < rbsp_size; ++i) {
        uint8_t byte = rbsp[i];
        if (zeros >= 2 && byte <= 3) {
            if (!qwhevc_buf_push(out, 3)) return 0;
            zeros = 0;
        }
        if (!qwhevc_buf_push(out, byte)) return 0;
        if (byte == 0) zeros++;
        else zeros = 0;
    }
    return 1;
}
