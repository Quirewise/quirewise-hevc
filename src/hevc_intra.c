/* HEVC intra prediction (H.265 clause 8.4.4), shared by decoder and encoder.
 *
 * The prediction runs on reconstructed sample planes; availability of the
 * top/left reference samples is tracked by the per-4x4 "decoded" grids
 * maintained by the caller. */
#include "hevc_internal.h"

#include <string.h>

static int clip_pixel(int v)
{
    return v < 0 ? 0 : (v > 255 ? 255 : v);
}

void qwhevc_mark_cells(uint8_t *grid, int gw, int gh, int x, int y, int size)
{
    int yy, xx;
    for (yy = y; yy < y + size; yy += 4)
        for (xx = x; xx < x + size; xx += 4) {
            int cx = xx >> 2, cy = yy >> 2;
            if (cx < gw && cy < gh) grid[cy * gw + cx] = 1;
        }
}

static int qwhevc_cell_decoded(const uint8_t *grid, int gw, int gh, int x, int y)
{
    if (x < 0 || y < 0) return 0;
    if ((x >> 2) >= gw || (y >> 2) >= gh) return 0;
    return grid[(y >> 2) * gw + (x >> 2)] != 0;
}

void qwhevc_intra_predict(uint8_t *pic, int stride, int w, int h, int x, int y,
                          int n, int mode, const uint8_t *grid, int gw, int gh,
                          int strong_smoothing, int is_luma)
{
    int border_mem[257];
    int avail_mem[257];
    int *border = border_mem + 128;
    int *avail = avail_mem + 128;
    int i, yy, xx;
    int avail_a = y > 0 && qwhevc_cell_decoded(grid, gw, gh, x, y - 1);
    int avail_l = x > 0 && qwhevc_cell_decoded(grid, gw, gh, x - 1, y);
    int first_value = -1;
    int n_avail = 0;
    int log2n = (n == 4) ? 2 : (n == 8 ? 3 : (n == 16 ? 4 : 5));
    int bd = 8;
    const int *angle_tab = qwhevc_angle_table()[0];
    const int *inv_angle = qwhevc_inv_angle_table();

    if (n != 4 && n != 8 && n != 16 && n != 32) return;
    for (i = -2 * n; i <= 2 * n; ++i) {
        border[i] = 0;
        avail[i] = 0;
    }
    if (avail_l) {
        for (i = 2 * n; i >= 1; --i) {
            if (y + i - 1 >= h) continue;
            if (!qwhevc_cell_decoded(grid, gw, gh, x - 1, y + i - 1)) continue;
            border[-i] = pic[(y + i - 1) * stride + x - 1];
            avail[-i] = 1;
            n_avail++;
            if (first_value < 0) first_value = border[-i];
        }
    }
    if (avail_a && avail_l) {
        border[0] = pic[(y - 1) * stride + x - 1];
        avail[0] = 1;
        n_avail++;
        if (first_value < 0) first_value = border[0];
    }
    if (avail_a) {
        for (i = 1; i <= 2 * n; ++i) {
            if (x + i - 1 >= w) continue;
            if (!qwhevc_cell_decoded(grid, gw, gh, x + i - 1, y - 1)) continue;
            border[i] = pic[(y - 1) * stride + x + i - 1];
            avail[i] = 1;
            n_avail++;
            if (first_value < 0) first_value = border[i];
        }
    }
    if (n_avail == 0) {
        for (i = -2 * n; i <= 2 * n; ++i) border[i] = 1 << (bd - 1);
    } else {
        if (!avail[-2 * n]) border[-2 * n] = first_value;
        for (i = -2 * n + 1; i <= 2 * n; ++i)
            if (!avail[i]) border[i] = border[i - 1];
    }

    if (mode != 1 && n != 4) {
        int min_dist = (mode > 26 ? mode - 26 : 26 - mode);
        int d2 = (mode > 10 ? mode - 10 : 10 - mode);
        int filter = 0;
        if (d2 < min_dist) min_dist = d2;
        if (n == 8) filter = min_dist > 7;
        else if (n == 16) filter = min_dist > 1;
        else if (n == 32) filter = min_dist > 0;
        if (filter && is_luma) {
            int pf_mem[257];
            int *pf = pf_mem + 128;
            int bi = 0;
            if (strong_smoothing && n == 32) {
                int dd1 = border[0] + border[64] - 2 * border[32];
                int dd2 = border[0] + border[-64] - 2 * border[-32];
                if (dd1 < 0) dd1 = -dd1;
                if (dd2 < 0) dd2 = -dd2;
                if (dd1 < (1 << (bd - 5)) && dd2 < (1 << (bd - 5))) bi = 1;
            }
            if (bi) {
                pf[-64] = border[-64];
                pf[64] = border[64];
                pf[0] = border[0];
                for (i = 1; i <= 63; ++i) {
                    pf[-i] = border[0] + ((i * (border[-64] - border[0]) + 32) >> 6);
                    pf[i] = border[0] + ((i * (border[64] - border[0]) + 32) >> 6);
                }
            } else {
                pf[-2 * n] = border[-2 * n];
                pf[2 * n] = border[2 * n];
                for (i = -(2 * n - 1); i <= 2 * n - 1; ++i)
                    pf[i] = (border[i + 1] + 2 * border[i] + border[i - 1] + 2) >> 2;
            }
            for (i = -2 * n; i <= 2 * n; ++i) border[i] = pf[i];
        }
    }

    if (mode == 0) { /* planar */
        for (yy = 0; yy < n; ++yy)
            for (xx = 0; xx < n; ++xx) {
                int v = (n - 1 - xx) * border[-1 - yy] + (xx + 1) * border[n + 1] +
                        (n - 1 - yy) * border[xx + 1] + (yy + 1) * border[-1 - n];
                v = (v + n) >> (log2n + 1);
                pic[(y + yy) * stride + x + xx] = (uint8_t)clip_pixel(v);
            }
    } else if (mode == 1) { /* DC */
        int sum = 0;
        int v;
        for (i = 0; i < n; ++i) sum += border[i + 1] + border[-1 - i];
        sum += n;
        v = sum >> (log2n + 1);
        if (is_luma && n < 32) {
            pic[y * stride + x] = (uint8_t)clip_pixel((border[-1] + 2 * v + border[1] + 2) >> 2);
            for (xx = 1; xx < n; ++xx)
                pic[y * stride + x + xx] = (uint8_t)clip_pixel((border[xx + 1] + 3 * v + 2) >> 2);
            for (yy = 1; yy < n; ++yy)
                pic[(y + yy) * stride + x] = (uint8_t)clip_pixel((border[-yy - 1] + 3 * v + 2) >> 2);
            for (yy = 1; yy < n; ++yy)
                for (xx = 1; xx < n; ++xx)
                    pic[(y + yy) * stride + x + xx] = (uint8_t)v;
        } else {
            for (yy = 0; yy < n; ++yy)
                for (xx = 0; xx < n; ++xx)
                    pic[(y + yy) * stride + x + xx] = (uint8_t)v;
        }
    } else { /* angular */
        int angle = angle_tab[mode - 2];
        int ref_mem[257];
        int *ref = ref_mem + 128;
        int inv;
        if (mode >= 18) {
            for (i = 0; i <= n; ++i) ref[i] = border[i];
            if (angle < 0) {
                inv = inv_angle[mode - 11];
                if (((n * angle) >> 5) < -1)
                    for (i = (n * angle) >> 5; i <= -1; ++i)
                        ref[i] = border[-((i * inv + 128) >> 8)];
            } else {
                for (i = n + 1; i <= 2 * n; ++i) ref[i] = border[i];
            }
            for (yy = 0; yy < n; ++yy)
                for (xx = 0; xx < n; ++xx) {
                    int i_idx = ((yy + 1) * angle) >> 5;
                    int i_fact = ((yy + 1) * angle) & 31;
                    int v;
                    if (i_fact)
                        v = ((32 - i_fact) * ref[xx + i_idx + 1] +
                             i_fact * ref[xx + i_idx + 2] + 16) >> 5;
                    else
                        v = ref[xx + i_idx + 1];
                    pic[(y + yy) * stride + x + xx] = (uint8_t)clip_pixel(v);
                }
            if (is_luma && mode == 26 && n < 32) {
                for (yy = 0; yy < n; ++yy) {
                    int v = border[1] + ((border[-1 - yy] - border[0]) >> 1);
                    pic[(y + yy) * stride + x] = (uint8_t)clip_pixel(v);
                }
            }
        } else {
            for (i = 0; i <= n; ++i) ref[i] = border[-i];
            if (angle < 0) {
                inv = inv_angle[mode - 11];
                if (((n * angle) >> 5) < -1)
                    for (i = (n * angle) >> 5; i <= -1; ++i)
                        ref[i] = border[((i * inv + 128) >> 8)];
            } else {
                for (i = n + 1; i <= 2 * n; ++i) ref[i] = border[-i];
            }
            for (yy = 0; yy < n; ++yy)
                for (xx = 0; xx < n; ++xx) {
                    int i_idx = ((xx + 1) * angle) >> 5;
                    int i_fact = ((xx + 1) * angle) & 31;
                    int v;
                    if (i_fact)
                        v = ((32 - i_fact) * ref[yy + i_idx + 1] +
                             i_fact * ref[yy + i_idx + 2] + 16) >> 5;
                    else
                        v = ref[yy + i_idx + 1];
                    pic[(y + yy) * stride + x + xx] = (uint8_t)clip_pixel(v);
                }
            if (is_luma && mode == 10 && n < 32) {
                for (xx = 0; xx < n; ++xx) {
                    int v = border[-1] + ((border[1 + xx] - border[0]) >> 1);
                    pic[y * stride + x + xx] = (uint8_t)clip_pixel(v);
                }
            }
        }
    }
}
