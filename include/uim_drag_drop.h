#ifndef UIM_DRAG_DROP_H
#define UIM_DRAG_DROP_H
/* uim_drag_drop.h — drag-and-drop atom on top of uim_drag.h.
 *
 * Header-only atom `zcsr_uim_atom_drag_drop` (depends on drag atom).
 * The caller owns hit-testing input, capture cursor and the target list;
 * this state machine tracks one drag gesture, snaps to the best enabled
 * target and reports a uim_DropResult. UIM never validates business rules
 * and never mutates caller data.
 *
 * Contract:
 * - move/end before begin (or while not pressed) -> uim_ERR_STATE,
 *   reason = UIM_DROP_NOT_ACTIVE.
 * - Below the drag threshold move keeps reason NOT_ACTIVE; end reports
 *   UIM_DROP_CLICK_NOT_DRAG (uim_ERR_STATE).
 * - Active drag without a hit target: end reports UIM_DROP_NO_TARGET
 *   (uim_ERR_NOT_FOUND, accepted=false); hit reports uim_OK accepted=true.
 * - cancel() marks the gesture cancelled; the following end() reports
 *   UIM_DROP_CANCELLED (uim_ERR_STATE).
 * - targets > UIM_DROP_MAX_TARGETS: move/end return uim_ERR_BUFFER and leave
 *   the stored result untouched.
 * - Hit test picks the enabled target containing the pointer with the
 *   highest z_order (first in list wins ties).
 * - SNAP_NONE: result rect is the ghost rect at pointer minus grab offset;
 *   SNAP_RECT: target.snap_rect when its width/height > 0 else target.rect;
 *   SNAP_POINT: target.snap_x/snap_y (rect anchored there with ghost size).
 * - insert_index (insert_axis != NONE && group_id != 0): number of other
 *   enabled targets in the same group whose midpoint along the axis is before
 *   the pointer or whose span along that axis contains the pointer; 0 when
 *   the group has only the hit target.
 */
#include "uim_drag.h"
#include "uim_layout.h"
#include "uim_types.h"

#include <math.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum uim_DropSnapMode {
    UIM_DROP_SNAP_NONE = 0, UIM_DROP_SNAP_RECT, UIM_DROP_SNAP_POINT
} uim_DropSnapMode;

typedef enum uim_DropInsertAxis {
    UIM_DROP_INSERT_NONE = 0, UIM_DROP_INSERT_X, UIM_DROP_INSERT_Y
} uim_DropInsertAxis;

typedef enum uim_DropReason {
    UIM_DROP_OK = 0, UIM_DROP_NO_TARGET, UIM_DROP_CLICK_NOT_DRAG,
    UIM_DROP_CANCELLED, UIM_DROP_NOT_ACTIVE
} uim_DropReason;

#define UIM_DROP_TARGET_ENABLED 1u
#define UIM_DROP_MAX_TARGETS 64u

typedef struct uim_DropTarget {
    uint32_t id;
    uim_Rect rect;
    int32_t  z_order;
    uint32_t flags;            /* bit0 = UIM_DROP_TARGET_ENABLED; other bits 0 */
    uint32_t group_id;         /* 0 = no group */
    uim_DropInsertAxis insert_axis;
    uim_DropSnapMode   snap_mode;
    uim_Rect snap_rect;
    float snap_x, snap_y;
    uint32_t user_data;
} uim_DropTarget;

typedef struct uim_DropResult {
    bool accepted;
    uint32_t target_id;
    uim_Rect snapped_rect;
    float snap_x, snap_y;
    uint32_t insert_index;
    uim_DropReason reason;
} uim_DropResult;

typedef struct uim_DragDrop {
    uim_DragState drag;
    uint32_t source_id;
    float ghost_w, ghost_h;
    float grab_dx, grab_dy;
    bool has_target;
    bool cancelled;
    uim_DropResult result;
} uim_DragDrop;

static inline void uim_drag_drop__clear_result(uim_DragDrop *d, uim_DropReason reason) {
    memset(&d->result, 0, sizeof(d->result));
    d->result.reason = reason;
    d->has_target = false;
}

static inline uim_Result uim_drag_drop_init(uim_DragDrop *d, float threshold) {
    uim_Result rc;
    if (!d) return uim_ERR_ARGUMENT;
    memset(d, 0, sizeof(*d));
    rc = uim_drag_init(&d->drag, threshold);
    if (rc != uim_OK) return rc;
    uim_drag_drop__clear_result(d, UIM_DROP_NOT_ACTIVE);
    return uim_OK;
}

static inline uim_Result uim_drag_drop_set_axis_lock(uim_DragDrop *d, bool on) {
    if (!d) return uim_ERR_ARGUMENT;
    return uim_drag_set_axis_lock(&d->drag, on);
}

static inline uim_Result uim_drag_drop_begin(uim_DragDrop *d, uint32_t source_id,
                                             float x, float y, float ghost_w, float ghost_h,
                                             float grab_dx, float grab_dy) {
    uim_Result rc;
    if (!d || !isfinite(x) || !isfinite(y) || !isfinite(ghost_w) || !isfinite(ghost_h) ||
        !isfinite(grab_dx) || !isfinite(grab_dy)) return uim_ERR_ARGUMENT;
    if (ghost_w < 0.0f || ghost_h < 0.0f) return uim_ERR_ARGUMENT;
    rc = uim_drag_begin(&d->drag, source_id, x, y);
    if (rc != uim_OK) return rc;
    d->source_id = source_id;
    d->ghost_w = ghost_w;
    d->ghost_h = ghost_h;
    d->grab_dx = grab_dx;
    d->grab_dy = grab_dy;
    d->cancelled = false;
    uim_drag_drop__clear_result(d, UIM_DROP_NOT_ACTIVE);
    return uim_OK;
}

static inline void uim_drag_drop__snap(const uim_DragDrop *d, const uim_DropTarget *t,
                                       float x, float y, uim_DropResult *r) {
    if (!t) {
        r->snap_x = x - d->grab_dx;
        r->snap_y = y - d->grab_dy;
        r->snapped_rect.x = r->snap_x;
        r->snapped_rect.y = r->snap_y;
        r->snapped_rect.width = d->ghost_w;
        r->snapped_rect.height = d->ghost_h;
        return;
    }
    if (t->snap_mode == UIM_DROP_SNAP_RECT) {
        if (t->snap_rect.width > 0.0f && t->snap_rect.height > 0.0f) r->snapped_rect = t->snap_rect;
        else r->snapped_rect = t->rect;
        r->snap_x = r->snapped_rect.x;
        r->snap_y = r->snapped_rect.y;
    } else if (t->snap_mode == UIM_DROP_SNAP_POINT) {
        r->snap_x = t->snap_x;
        r->snap_y = t->snap_y;
        r->snapped_rect.x = t->snap_x;
        r->snapped_rect.y = t->snap_y;
        r->snapped_rect.width = d->ghost_w;
        r->snapped_rect.height = d->ghost_h;
    } else {
        r->snap_x = x - d->grab_dx;
        r->snap_y = y - d->grab_dy;
        r->snapped_rect.x = r->snap_x;
        r->snapped_rect.y = r->snap_y;
        r->snapped_rect.width = d->ghost_w;
        r->snapped_rect.height = d->ghost_h;
    }
}

static inline const uim_DropTarget *uim_drag_drop__hit(const uim_DropTarget *targets,
                                                       size_t count, float x, float y) {
    const uim_DropTarget *best = NULL;
    size_t i;
    if (!targets) return NULL;
    for (i = 0u; i < count; i++) {
        const uim_DropTarget *t = &targets[i];
        if ((t->flags & UIM_DROP_TARGET_ENABLED) == 0u) continue;
        if (x < t->rect.x || y < t->rect.y ||
            x > t->rect.x + t->rect.width || y > t->rect.y + t->rect.height) continue;
        if (!best || t->z_order > best->z_order) best = t;
    }
    return best;
}

static inline uint32_t uim_drag_drop__insert_index(const uim_DropTarget *targets, size_t count,
                                                   const uim_DropTarget *hit, float x, float y) {
    uint32_t n = 0u;
    size_t i;
    if (!hit || hit->insert_axis == UIM_DROP_INSERT_NONE || hit->group_id == 0u ||
        !targets) return 0u;
    for (i = 0u; i < count; i++) {
        const uim_DropTarget *t = &targets[i];
        float p, lo, hi, mid;
        if (t == hit || t->id == hit->id) continue;
        if ((t->flags & UIM_DROP_TARGET_ENABLED) == 0u) continue;
        if (t->group_id != hit->group_id) continue;
        if (hit->insert_axis == UIM_DROP_INSERT_X) {
            p = x; lo = t->rect.x; hi = t->rect.x + t->rect.width;
        } else {
            p = y; lo = t->rect.y; hi = t->rect.y + t->rect.height;
        }
        mid = (lo + hi) * 0.5f;
        if (p > mid || (p >= lo && p <= hi)) n++;
    }
    return n;
}

static inline void uim_drag_drop__evaluate(const uim_DragDrop *d, float x, float y,
                                           const uim_DropTarget *targets, size_t count,
                                           uim_DropResult *out) {
    const uim_DropTarget *hit = uim_drag_drop__hit(targets, count, x, y);
    memset(out, 0, sizeof(*out));
    if (!hit) {
        out->reason = UIM_DROP_NO_TARGET;
        out->accepted = false;
        uim_drag_drop__snap(d, NULL, x, y, out);
        return;
    }
    out->accepted = true;
    out->target_id = hit->id;
    out->reason = UIM_DROP_OK;
    uim_drag_drop__snap(d, hit, x, y, out);
    out->insert_index = uim_drag_drop__insert_index(targets, count, hit, x, y);
}

static inline uim_Result uim_drag_drop_move(uim_DragDrop *d, float x, float y,
                                            const uim_DropTarget *targets, size_t target_count) {
    uim_Result rc;
    if (!d || !isfinite(x) || !isfinite(y)) return uim_ERR_ARGUMENT;
    if (target_count > 0u && !targets) return uim_ERR_ARGUMENT;
    if (!d->drag.pressed) {
        uim_drag_drop__clear_result(d, UIM_DROP_NOT_ACTIVE);
        return uim_ERR_STATE;
    }
    if (target_count > UIM_DROP_MAX_TARGETS) return uim_ERR_BUFFER;
    rc = uim_drag_move(&d->drag, x, y);
    if (rc != uim_OK) return rc;
    if (!d->drag.active) {
        uim_drag_drop__clear_result(d, UIM_DROP_NOT_ACTIVE);
        return uim_OK;
    }
    uim_drag_drop__evaluate(d, x, y, targets, target_count, &d->result);
    d->has_target = d->result.accepted;
    return uim_OK;
}

static inline uim_Result uim_drag_drop_end(uim_DragDrop *d, float x, float y,
                                           const uim_DropTarget *targets, size_t target_count) {
    uim_Result rc;
    float dx = 0.0f, dy = 0.0f;
    if (!d || !isfinite(x) || !isfinite(y)) return uim_ERR_ARGUMENT;
    if (target_count > 0u && !targets) return uim_ERR_ARGUMENT;
    if (d->cancelled && !d->drag.pressed) {
        d->cancelled = false;
        uim_drag_drop__clear_result(d, UIM_DROP_CANCELLED);
        return uim_ERR_STATE;
    }
    if (!d->drag.pressed) {
        uim_drag_drop__clear_result(d, UIM_DROP_NOT_ACTIVE);
        return uim_ERR_STATE;
    }
    if (target_count > UIM_DROP_MAX_TARGETS) return uim_ERR_BUFFER;
    if (!d->drag.active) {
        /* End without a prior crossing move: treat as a drag when the final
         * pointer travelled at least the threshold, otherwise a plain click. */
        float ddx = x - d->drag.start_x;
        float ddy = y - d->drag.start_y;
        if (hypotf(ddx, ddy) < d->drag.threshold) {
            (void)uim_drag_end(&d->drag, x, y, &dx, &dy);
            uim_drag_drop__clear_result(d, UIM_DROP_CLICK_NOT_DRAG);
            return uim_ERR_STATE;
        }
    }
    {
        uim_DropResult r;
        uim_drag_drop__evaluate(d, x, y, targets, target_count, &r);
        (void)uim_drag_end(&d->drag, x, y, &dx, &dy);
        d->result = r;
        d->has_target = r.accepted;
        return r.accepted ? uim_OK : uim_ERR_NOT_FOUND;
    }
}

static inline uim_Result uim_drag_drop_cancel(uim_DragDrop *d) {
    if (!d) return uim_ERR_ARGUMENT;
    d->cancelled = d->drag.pressed || d->drag.active;
    uim_drag_cancel(&d->drag);
    uim_drag_drop__clear_result(d, UIM_DROP_CANCELLED);
    return uim_OK;
}

#ifdef __cplusplus
}
#endif
#endif /* UIM_DRAG_DROP_H */
