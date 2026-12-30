#ifndef UIM_VIRTUAL_GRID_H
#define UIM_VIRTUAL_GRID_H
/* uim_virtual_grid.h — fixed-cell virtual grid atom.
 *
 * Backs inventory / card collection / bag grids without allocating per-cell
 * nodes. The caller owns this plain value; only columns/rows intersecting the
 * viewport (plus overscan) are returned. All coordinates are viewport-local.
 * Invalid inputs return uim_ERR_ARGUMENT without mutating state.
 */
#include "uim_types.h"

#include <math.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct uim_VirtualGrid {
    size_t count;
    float cell_w;
    float cell_h;
    float gap_x;
    float gap_y;
    float viewport_w;
    float viewport_h;
    float offset_x;
    float offset_y;
    size_t overscan;
    size_t columns;      /* 0 = compute from viewport_w; otherwise fixed >= 1 */
} uim_VirtualGrid;

static inline size_t uim_virtual_grid_columns(const uim_VirtualGrid *g) {
    size_t cols;
    float usable;
    if (!g) return 0u;
    if (g->columns > 0u) return g->columns;
    usable = g->viewport_w + g->gap_x;
    if (g->cell_w + g->gap_x <= 0.0f || usable <= 0.0f) return 1u;
    cols = (size_t)floorf(usable / (g->cell_w + g->gap_x));
    return cols > 0u ? cols : 1u;
}

static inline size_t uim_virtual_grid_rows(const uim_VirtualGrid *g) {
    size_t cols;
    if (!g) return 0u;
    cols = uim_virtual_grid_columns(g);
    return cols == 0u ? 0u : (g->count + cols - 1u) / cols;
}

static inline float uim_virtual_grid_content_w(const uim_VirtualGrid *g) {
    size_t cols;
    if (!g) return 0.0f;
    cols = uim_virtual_grid_columns(g);
    if (cols == 0u) return 0.0f;
    return (float)cols * g->cell_w + (float)(cols - 1u) * g->gap_x;
}

static inline float uim_virtual_grid_content_h(const uim_VirtualGrid *g) {
    size_t rows;
    if (!g) return 0.0f;
    rows = uim_virtual_grid_rows(g);
    if (rows == 0u) return 0.0f;
    return (float)rows * g->cell_h + (float)(rows - 1u) * g->gap_y;
}

static inline float uim_virtual_grid_max_x(const uim_VirtualGrid *g) {
    float m;
    if (!g) return 0.0f;
    m = uim_virtual_grid_content_w(g) - g->viewport_w;
    return m > 0.0f ? m : 0.0f;
}

static inline float uim_virtual_grid_max_y(const uim_VirtualGrid *g) {
    float m;
    if (!g) return 0.0f;
    m = uim_virtual_grid_content_h(g) - g->viewport_h;
    return m > 0.0f ? m : 0.0f;
}

static inline uim_Result uim_virtual_grid_init(uim_VirtualGrid *g, size_t count,
                                               float cell_w, float cell_h,
                                               float gap_x, float gap_y,
                                               float viewport_w, float viewport_h,
                                               size_t overscan) {
    if (!g || !isfinite(cell_w) || !isfinite(cell_h) || !isfinite(gap_x) ||
        !isfinite(gap_y) || !isfinite(viewport_w) || !isfinite(viewport_h) ||
        cell_w <= 0.0f || cell_h <= 0.0f || gap_x < 0.0f || gap_y < 0.0f ||
        viewport_w < 0.0f || viewport_h < 0.0f)
        return uim_ERR_ARGUMENT;
    g->count = count;
    g->cell_w = cell_w;
    g->cell_h = cell_h;
    g->gap_x = gap_x;
    g->gap_y = gap_y;
    g->viewport_w = viewport_w;
    g->viewport_h = viewport_h;
    g->offset_x = 0.0f;
    g->offset_y = 0.0f;
    g->overscan = overscan;
    g->columns = 0u;
    return uim_OK;
}

static inline uim_Result uim_virtual_grid_set_columns(uim_VirtualGrid *g, size_t columns) {
    if (!g) return uim_ERR_ARGUMENT;
    g->columns = columns;
    return uim_OK;
}

static inline uim_Result uim_virtual_grid_set_offset(uim_VirtualGrid *g,
                                                     float offset_x, float offset_y) {
    bool clamped = false;
    if (!g || !isfinite(offset_x) || !isfinite(offset_y)) return uim_ERR_ARGUMENT;
    if (offset_x < 0.0f) { offset_x = 0.0f; clamped = true; }
    if (offset_x > uim_virtual_grid_max_x(g)) {
        offset_x = uim_virtual_grid_max_x(g); clamped = true;
    }
    if (offset_y < 0.0f) { offset_y = 0.0f; clamped = true; }
    if (offset_y > uim_virtual_grid_max_y(g)) {
        offset_y = uim_virtual_grid_max_y(g); clamped = true;
    }
    g->offset_x = offset_x;
    g->offset_y = offset_y;
    return clamped ? uim_ERR_RANGE : uim_OK;
}

/* Half-open row range [first_row, last_row) for the current viewport. */
static inline uim_Result uim_virtual_grid_row_range(const uim_VirtualGrid *g,
                                                     size_t *first_row,
                                                     size_t *last_row) {
    size_t rows, f, last;
    float pitch, end;
    if (!g || !first_row || !last_row) return uim_ERR_ARGUMENT;
    rows = uim_virtual_grid_rows(g);
    if (rows == 0u || g->viewport_h <= 0.0f) {
        *first_row = 0u; *last_row = 0u; return uim_OK;
    }
    pitch = g->cell_h + g->gap_y;
    if (pitch <= 0.0f) return uim_ERR_ARGUMENT;
    f = (size_t)floorf(g->offset_y / pitch);
    if (f > rows) f = rows;
    end = g->offset_y + g->viewport_h;
    last = (size_t)ceilf(end / pitch);
    if (last > rows) last = rows;
    if (last < f) last = f;
    if (g->overscan > 0u) {
        f = f > g->overscan ? f - g->overscan : 0u;
        if (last + g->overscan > rows || last + g->overscan < last) last = rows;
        else last += g->overscan;
    }
    *first_row = f;
    *last_row = last;
    return uim_OK;
}

/* Item rect for an index (may be outside the viewport). */
static inline uim_Result uim_virtual_grid_item_rect(const uim_VirtualGrid *g, size_t index,
                                                    float origin_x, float origin_y,
                                                    uim_Rect *out) {
    size_t cols, row, col;
    if (!g || !out || !isfinite(origin_x) || !isfinite(origin_y))
        return uim_ERR_ARGUMENT;
    if (index >= g->count) return uim_ERR_NOT_FOUND;
    cols = uim_virtual_grid_columns(g);
    if (cols == 0u) return uim_ERR_STATE;
    row = index / cols;
    col = index % cols;
    out->x = origin_x + (float)col * (g->cell_w + g->gap_x) - g->offset_x;
    out->y = origin_y + (float)row * (g->cell_h + g->gap_y) - g->offset_y;
    out->width = g->cell_w;
    out->height = g->cell_h;
    return uim_OK;
}

/* Index at a viewport point; returns uim_ERR_NOT_FOUND for gaps/outside. */
static inline uim_Result uim_virtual_grid_index_at(const uim_VirtualGrid *g,
                                                   float x, float y, size_t *out_index) {
    size_t cols, row, col, idx;
    float px, py, pitch_x, pitch_y;
    if (!g || !out_index || !isfinite(x) || !isfinite(y)) return uim_ERR_ARGUMENT;
    if (x < 0.0f || y < 0.0f || x >= g->viewport_w || y >= g->viewport_h)
        return uim_ERR_NOT_FOUND;
    px = x + g->offset_x;
    py = y + g->offset_y;
    pitch_x = g->cell_w + g->gap_x;
    pitch_y = g->cell_h + g->gap_y;
    if (pitch_x <= 0.0f || pitch_y <= 0.0f) return uim_ERR_ARGUMENT;
    col = (size_t)floorf(px / pitch_x);
    row = (size_t)floorf(py / pitch_y);
    if (px - (float)col * pitch_x >= g->cell_w) return uim_ERR_NOT_FOUND;
    if (py - (float)row * pitch_y >= g->cell_h) return uim_ERR_NOT_FOUND;
    cols = uim_virtual_grid_columns(g);
    if (cols == 0u || col >= cols) return uim_ERR_NOT_FOUND;
    idx = row * cols + col;
    if (idx >= g->count) return uim_ERR_NOT_FOUND;
    *out_index = idx;
    return uim_OK;
}

/* Minimal scroll so `index` becomes visible. align 0=start, 0.5=center, 1=end. */
static inline uim_Result uim_virtual_grid_scroll_to(uim_VirtualGrid *g, size_t index,
                                                    float align, float *out_x, float *out_y) {
    size_t cols, row, col;
    float pitch_x, pitch_y, tx, ty, nx, ny;
    if (!g || !isfinite(align)) return uim_ERR_ARGUMENT;
    if (align < 0.0f) align = 0.0f;
    if (align > 1.0f) align = 1.0f;
    if (index >= g->count) return uim_ERR_NOT_FOUND;
    cols = uim_virtual_grid_columns(g);
    if (cols == 0u) return uim_ERR_STATE;
    row = index / cols;
    col = index % cols;
    pitch_x = g->cell_w + g->gap_x;
    pitch_y = g->cell_h + g->gap_y;
    tx = (float)col * pitch_x + g->cell_w * 0.5f - g->viewport_w * 0.5f;
    ty = (float)row * pitch_y + g->cell_h * 0.5f - g->viewport_h * 0.5f;
    if (align <= 0.0f) { tx = (float)col * pitch_x; ty = (float)row * pitch_y; }
    else if (align >= 1.0f) {
        tx = (float)col * pitch_x + g->cell_w - g->viewport_w;
        ty = (float)row * pitch_y + g->cell_h - g->viewport_h;
    }
    nx = tx < 0.0f ? 0.0f : (tx > uim_virtual_grid_max_x(g) ? uim_virtual_grid_max_x(g) : tx);
    ny = ty < 0.0f ? 0.0f : (ty > uim_virtual_grid_max_y(g) ? uim_virtual_grid_max_y(g) : ty);
    g->offset_x = nx;
    g->offset_y = ny;
    if (out_x) *out_x = nx;
    if (out_y) *out_y = ny;
    return uim_OK;
}

#ifdef __cplusplus
}
#endif
#endif /* UIM_VIRTUAL_GRID_H */