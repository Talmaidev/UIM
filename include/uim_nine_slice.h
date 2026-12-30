#ifndef UIM_NINE_SLICE_H
#define UIM_NINE_SLICE_H
/* uim_nine_slice.h — nine-slice source/destination grid math.
 * Pure geometry shared by texture rendering and tests. Border insets are in
 * source pixels and must sum to less than the source size on each axis.
 */
#include "uim_types.h"

#include <math.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct uim_NineSlice {
    uim_Rect src[9];
    uim_Rect dst[9];
    bool valid;
} uim_NineSlice;

static inline uim_Result uim_nine_slice_build(float src_w, float src_h,
                                              float border_l, float border_r,
                                              float border_t, float border_b,
                                              uim_Rect dst, uim_NineSlice *out) {
    float sx[4], sy[4], dx[4], dy[4];
    int r, c;
    if (!out || !isfinite(src_w) || !isfinite(src_h) || !isfinite(border_l) ||
        !isfinite(border_r) || !isfinite(border_t) || !isfinite(border_b) ||
        !isfinite(dst.x) || !isfinite(dst.y) || !isfinite(dst.width) ||
        !isfinite(dst.height))
        return uim_ERR_ARGUMENT;
    if (src_w <= 0.0f || src_h <= 0.0f || dst.width <= 0.0f || dst.height <= 0.0f ||
        border_l < 0.0f || border_r < 0.0f || border_t < 0.0f || border_b < 0.0f ||
        border_l + border_r >= src_w || border_t + border_b >= src_h)
        return uim_ERR_ARGUMENT;
    out->valid = false;
    sx[0] = 0.0f; sx[1] = border_l; sx[2] = src_w - border_r; sx[3] = src_w;
    sy[0] = 0.0f; sy[1] = border_t; sy[2] = src_h - border_b; sy[3] = src_h;
    dx[0] = dst.x; dx[1] = dst.x + border_l; dx[2] = dst.x + dst.width - border_r;
    dx[3] = dst.x + dst.width;
    dy[0] = dst.y; dy[1] = dst.y + border_t; dy[2] = dst.y + dst.height - border_b;
    dy[3] = dst.y + dst.height;
    /* If the destination is narrower than the two borders, scale both edges
     * so pieces never overlap or invert. */
    if (dst.width < border_l + border_r) {
        float k = dst.width / (border_l + border_r);
        dx[1] = dst.x + border_l * k;
        dx[2] = dst.x + dst.width - border_r * k;
    }
    if (dst.height < border_t + border_b) {
        float k = dst.height / (border_t + border_b);
        dy[1] = dst.y + border_t * k;
        dy[2] = dst.y + dst.height - border_b * k;
    }
    for (r = 0; r < 3; ++r) {
        for (c = 0; c < 3; ++c) {
            int i = r * 3 + c;
            out->src[i].x = sx[c];
            out->src[i].y = sy[r];
            out->src[i].width = sx[c + 1] - sx[c];
            out->src[i].height = sy[r + 1] - sy[r];
            out->dst[i].x = dx[c];
            out->dst[i].y = dy[r];
            out->dst[i].width = dx[c + 1] - dx[c];
            out->dst[i].height = dy[r + 1] - dy[r];
        }
    }
    out->valid = true;
    return uim_OK;
}

#ifdef __cplusplus
}
#endif
#endif /* UIM_NINE_SLICE_H */