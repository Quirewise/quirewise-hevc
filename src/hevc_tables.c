/* Constant tables and derived scan/context tables for HEVC.
 *
 * Contents:
 *   - inverse transform basis (H.265 inverse transform matrices; see
 *     hevc_idct_matrix.h),
 *   - 4x4 DST basis (H.265 inverse transform for 4x4 luma intra),
 *   - intra prediction angle tables (H.265 Table 8-5 / 8-6),
 *   - scan order tables and the significance-map context derivation
 *     (H.265 clause 9.3.3.1 / Table 9-41),
 *   - the intra mode dependent scan selection.
 *
 * Scan tables are generated at first use from the scan definitions rather
 * than stored as literal generated tables. */
#include "hevc_internal.h"

#include "hevc_idct_matrix.h"

#include <string.h>

static const int8_t qw_dst4[4][4] = {
    { 29, 55, 74, 84 },
    { 74, 74, 0, -74 },
    { 84, -29, -74, 55 },
    { 55, -84, 74, -29 }
};

static const int qw_angle[33] = {
    32, 26, 21, 17, 13, 9, 5, 2, 0, -2, -5, -9, -13, -17, -21, -26, -32,
    -26, -21, -17, -13, -9, -5, -2, 0, 2, 5, 9, 13, 17, 21, 26, 32
};

static const int qw_inv_angle[15] = {
    -4096, -1638, -910, -630, -482, -390, -315, -256,
    -315, -390, -482, -630, -910, -1638, -4096
};

static const uint8_t qw_sig_ctx_4x4[16] = {
    0, 1, 4, 5,
    2, 3, 4, 5,
    6, 6, 8, 8,
    7, 7, 8, 99
};

static int8_t qw_sbscan[4][3][64][2];
static uint8_t qw_sigctx[4][2][2][4][1024];
static int qw_tables_built;

static void build_scan_rect(int n, int scan_idx, int8_t (*pos)[2])
{
    int i = 0, x, y;
    if (n == 1) {
        pos[0][0] = 0;
        pos[0][1] = 0;
        return;
    }
    if (scan_idx == 1) {
        for (y = 0; y < n; ++y)
            for (x = 0; x < n; ++x) {
                pos[i][0] = (int8_t)x;
                pos[i][1] = (int8_t)y;
                i++;
            }
    } else if (scan_idx == 2) {
        for (x = 0; x < n; ++x)
            for (y = 0; y < n; ++y) {
                pos[i][0] = (int8_t)x;
                pos[i][1] = (int8_t)y;
                i++;
            }
    } else {
        x = 0;
        y = 0;
        do {
            while (y >= 0) {
                if (x < n && y < n) {
                    pos[i][0] = (int8_t)x;
                    pos[i][1] = (int8_t)y;
                    i++;
                }
                y--;
                x++;
            }
            y = x;
            x = 0;
        } while (i < n * n);
    }
}

static void build_tables(void)
{
    int log2_size, c, sc, prev, y, x;
    if (qw_tables_built) return;
    for (log2_size = 0; log2_size <= 3; ++log2_size)
        for (sc = 0; sc < 3; ++sc)
            build_scan_rect(1 << log2_size, sc, qw_sbscan[log2_size][sc]);
    for (log2_size = 2; log2_size <= 5; ++log2_size) {
        for (c = 0; c < 2; ++c) {
            for (sc = 0; sc < 2; ++sc) {
                for (prev = 0; prev < 4; ++prev) {
                    int w = 1 << log2_size;
                    int sbw = w >> 2;
                    for (y = 0; y < w; ++y) {
                        for (x = 0; x < w; ++x) {
                            int sig;
                            if (sbw == 1) {
                                sig = qw_sig_ctx_4x4[(y << 2) + x];
                            } else if (x + y == 0) {
                                sig = 0;
                            } else {
                                int xs = x >> 2;
                                int ys = y >> 2;
                                int xp = x & 3;
                                int yp = y & 3;
                                switch (prev) {
                                case 0:
                                    sig = (xp + yp >= 3) ? 0 : (xp + yp > 0) ? 1 : 2;
                                    break;
                                case 1:
                                    sig = (yp == 0) ? 2 : (yp == 1) ? 1 : 0;
                                    break;
                                case 2:
                                    sig = (xp == 0) ? 2 : (xp == 1) ? 1 : 0;
                                    break;
                                default:
                                    sig = 2;
                                    break;
                                }
                                if (c == 0) {
                                    if (xs + ys > 0) sig += 3;
                                    if (sbw == 2) sig += (sc == 0) ? 9 : 15;
                                    else sig += 21;
                                } else {
                                    if (sbw == 2) sig += 9;
                                    else sig += 12;
                                }
                            }
                            qw_sigctx[log2_size - 2][c][sc][prev]
                                     [x + (y << log2_size)] = (uint8_t)((c ? 27 : 0) + sig);
                        }
                    }
                }
            }
        }
    }
    qw_tables_built = 1;
}

const int8_t (*qwhevc_idct32(void))[32] { return (const int8_t (*)[32])qw_idct32; }
const int8_t (*qwhevc_dst4(void))[4] { return (const int8_t (*)[4])qw_dst4; }
const int (*qwhevc_angle_table(void))[33] { return (const int (*)[33])&qw_angle; }
const int *qwhevc_inv_angle_table(void) { return qw_inv_angle; }

int qwhevc_intra_scan_idx(int log2_size, int c_idx, int mode)
{
    if (log2_size == 2 || (log2_size == 3 && c_idx == 0)) {
        if (mode >= 6 && mode <= 14) return 2;
        if (mode >= 22 && mode <= 30) return 1;
    }
    return 0;
}

void qwhevc_scan_order(int sb_log2, int scan_idx, int8_t (*pos)[2])
{
    build_tables();
    memcpy(pos, qw_sbscan[sb_log2][scan_idx], sizeof(int8_t) * 2 * (size_t)(1 << (2 * sb_log2)));
}

int qwhevc_scan_index(int sb_log2, int scan_idx, int x, int y)
{
    int i;
    int n = 1 << sb_log2;
    build_tables();
    if (sb_log2 == 0) return 0;
    for (i = 0; i < n * n; ++i)
        if (qw_sbscan[sb_log2][scan_idx][i][0] == x &&
            qw_sbscan[sb_log2][scan_idx][i][1] == y)
            return i;
    return 0;
}

const uint8_t *qwhevc_sig_ctx(int log2_size, int c_idx, int scan_idx, int prev)
{
    build_tables();
    return qw_sigctx[log2_size - 2][c_idx ? 1 : 0][scan_idx ? 1 : 0][prev];
}
