/* test_drag_drop.c — uim_drag_drop.h contract (§12.3). */
#include "uim_drag_drop.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond) do { \
    g_checks++; \
    if (!(cond)) { \
        g_failures++; \
        printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

static uim_Rect rect(float x, float y, float w, float h) {
    uim_Rect r;
    r.x = x; r.y = y; r.width = w; r.height = h;
    return r;
}

static uim_DropTarget target(uint32_t id, float x, float y, float w, float h,
                             int32_t z, uint32_t flags, uint32_t group,
                             uim_DropInsertAxis axis, uim_DropSnapMode snap) {
    uim_DropTarget t;
    memset(&t, 0, sizeof(t));
    t.id = id;
    t.rect = rect(x, y, w, h);
    t.z_order = z;
    t.flags = flags;
    t.group_id = group;
    t.insert_axis = axis;
    t.snap_mode = snap;
    return t;
}

static void test_lifecycle(void) {
    uim_DragDrop d;
    uim_DropTarget targets[3];
    uim_Result rc;
    CHECK(uim_drag_drop_init(NULL, 4.0f) == uim_ERR_ARGUMENT);
    CHECK(uim_drag_drop_init(&d, 4.0f) == uim_OK);
    CHECK(d.result.reason == UIM_DROP_NOT_ACTIVE);
    /* move before begin */
    rc = uim_drag_drop_move(&d, 1.0f, 1.0f, NULL, 0);
    CHECK(rc == uim_ERR_STATE);
    CHECK(d.result.reason == UIM_DROP_NOT_ACTIVE);
    /* end before begin */
    rc = uim_drag_drop_end(&d, 1.0f, 1.0f, NULL, 0);
    CHECK(rc == uim_ERR_STATE);
    CHECK(d.result.reason == UIM_DROP_NOT_ACTIVE);
    /* begin, move below threshold -> click, end -> CLICK_NOT_DRAG */
    CHECK(uim_drag_drop_begin(&d, 7u, 10.0f, 10.0f, 40.0f, 20.0f, 2.0f, 3.0f) == uim_OK);
    rc = uim_drag_drop_move(&d, 12.0f, 11.0f, NULL, 0);
    CHECK(rc == uim_OK);
    CHECK(d.result.reason == UIM_DROP_NOT_ACTIVE);
    CHECK(!d.result.accepted);
    rc = uim_drag_drop_end(&d, 12.0f, 11.0f, NULL, 0);
    CHECK(rc == uim_ERR_STATE);
    CHECK(d.result.reason == UIM_DROP_CLICK_NOT_DRAG);
    /* end again without begin -> NOT_ACTIVE */
    rc = uim_drag_drop_end(&d, 12.0f, 11.0f, NULL, 0);
    CHECK(rc == uim_ERR_STATE);
    CHECK(d.result.reason == UIM_DROP_NOT_ACTIVE);
    /* cancel after active drag, then end -> CANCELLED */
    CHECK(uim_drag_drop_begin(&d, 7u, 10.0f, 10.0f, 40.0f, 20.0f, 0.0f, 0.0f) == uim_OK);
    CHECK(uim_drag_drop_move(&d, 60.0f, 60.0f, NULL, 0) == uim_OK);
    CHECK(d.drag.active);
    CHECK(uim_drag_drop_cancel(&d) == uim_OK);
    CHECK(d.result.reason == UIM_DROP_CANCELLED);
    rc = uim_drag_drop_end(&d, 60.0f, 60.0f, NULL, 0);
    CHECK(rc == uim_ERR_STATE);
    CHECK(d.result.reason == UIM_DROP_CANCELLED);
    /* set_axis_lock forwards */
    CHECK(uim_drag_drop_set_axis_lock(&d, true) == uim_OK);
    CHECK(d.drag.axis_lock);
    (void)targets;
}

static void test_hit_and_snap(void) {
    uim_DragDrop d;
    uim_DropTarget targets[3];
    uim_Result rc;
    CHECK(uim_drag_drop_init(&d, 4.0f) == uim_OK);
    targets[0] = target(1u, 100.0f, 100.0f, 80.0f, 40.0f, 0, UIM_DROP_TARGET_ENABLED, 0u,
                        UIM_DROP_INSERT_NONE, UIM_DROP_SNAP_RECT);
    targets[0].snap_rect = rect(100.0f, 110.0f, 80.0f, 44.0f);
    targets[1] = target(2u, 110.0f, 100.0f, 80.0f, 40.0f, 5, UIM_DROP_TARGET_ENABLED, 0u,
                        UIM_DROP_INSERT_NONE, UIM_DROP_SNAP_NONE);
    targets[2] = target(3u, 0.0f, 0.0f, 10.0f, 10.0f, 9, 0u /* disabled */, 0u,
                        UIM_DROP_INSERT_NONE, UIM_DROP_SNAP_POINT);
    /* hit overlaps: higher z_order target 2 wins; SNAP_NONE uses ghost+grab */
    CHECK(uim_drag_drop_begin(&d, 9u, 120.0f, 120.0f, 30.0f, 15.0f, 5.0f, 4.0f) == uim_OK);
    CHECK(uim_drag_drop_move(&d, 130.0f, 120.0f, targets, 3u) == uim_OK);
    CHECK(d.result.accepted);
    CHECK(d.result.target_id == 2u);
    CHECK(d.result.reason == UIM_DROP_OK);
    CHECK(fabsf(d.result.snap_x - 125.0f) < 0.01f);
    CHECK(fabsf(d.result.snap_y - 116.0f) < 0.01f);
    CHECK(fabsf(d.result.snapped_rect.width - 30.0f) < 0.01f);
    CHECK(fabsf(d.result.snapped_rect.height - 15.0f) < 0.01f);
    rc = uim_drag_drop_end(&d, 130.0f, 120.0f, targets, 3u);
    CHECK(rc == uim_OK);
    CHECK(d.result.accepted && d.result.target_id == 2u);
    /* disabled target 3 not hit */
    CHECK(uim_drag_drop_begin(&d, 9u, 2.0f, 2.0f, 10.0f, 10.0f, 0.0f, 0.0f) == uim_OK);
    rc = uim_drag_drop_end(&d, 30.0f, 30.0f, targets, 3u);
    CHECK(rc == uim_ERR_NOT_FOUND);
    CHECK(d.result.reason == UIM_DROP_NO_TARGET);
    CHECK(!d.result.accepted);
    /* only target 1 active -> SNAP_RECT prefers snap_rect */
    CHECK(uim_drag_drop_begin(&d, 9u, 105.0f, 105.0f, 20.0f, 20.0f, 0.0f, 0.0f) == uim_OK);
    CHECK(uim_drag_drop_move(&d, 120.0f, 105.0f, &targets[0], 1u) == uim_OK);
    CHECK(d.result.target_id == 1u);
    CHECK(fabsf(d.result.snapped_rect.y - 110.0f) < 0.01f);
    CHECK(fabsf(d.result.snapped_rect.height - 44.0f) < 0.01f);
    CHECK(fabsf(d.result.snap_x - 100.0f) < 0.01f);
    CHECK(fabsf(d.result.snap_y - 110.0f) < 0.01f);
    CHECK(uim_drag_drop_cancel(&d) == uim_OK);
    (void)uim_drag_drop_end(&d, 0.0f, 0.0f, NULL, 0u);
    /* SNAP_POINT */
    targets[0].snap_mode = UIM_DROP_SNAP_POINT;
    targets[0].snap_x = 33.0f;
    targets[0].snap_y = 44.0f;
    CHECK(uim_drag_drop_begin(&d, 9u, 105.0f, 105.0f, 20.0f, 20.0f, 0.0f, 0.0f) == uim_OK);
    rc = uim_drag_drop_end(&d, 150.0f, 130.0f, &targets[0], 1u);
    CHECK(rc == uim_OK);
    CHECK(fabsf(d.result.snap_x - 33.0f) < 0.01f);
    CHECK(fabsf(d.result.snap_y - 44.0f) < 0.01f);
}

static void test_insert_axis_and_limits(void) {
    uim_DragDrop d;
    uim_DropTarget targets[4];
    uim_DropTarget many[UIM_DROP_MAX_TARGETS + 1u];
    size_t i;
    CHECK(uim_drag_drop_init(&d, 2.0f) == uim_OK);
    /* group 7 horizontal list: three 50-wide slots at x=0,50,100 */
    for (i = 0u; i < 3u; i++) {
        targets[i] = target((uint32_t)(10 + i), (float)i * 50.0f, 0.0f, 50.0f, 30.0f,
                            0, UIM_DROP_TARGET_ENABLED, 7u, UIM_DROP_INSERT_X,
                            UIM_DROP_SNAP_NONE);
    }
    /* drop on last slot near pointer 140: first two are before pointer */
    CHECK(uim_drag_drop_begin(&d, 1u, 130.0f, 15.0f, 20.0f, 20.0f, 0.0f, 0.0f) == uim_OK);
    CHECK(uim_drag_drop_move(&d, 140.0f, 15.0f, targets, 3u) == uim_OK);
    CHECK(d.result.target_id == 12u);
    CHECK(d.result.insert_index == 2u);
    CHECK(uim_drag_drop_cancel(&d) == uim_OK);
    (void)uim_drag_drop_end(&d, 0.0f, 0.0f, NULL, 0u);
    /* single target -> 0 */
    CHECK(uim_drag_drop_begin(&d, 1u, 55.0f, 15.0f, 20.0f, 20.0f, 0.0f, 0.0f) == uim_OK);
    CHECK(uim_drag_drop_move(&d, 60.0f, 15.0f, &targets[1], 1u) == uim_OK);
    CHECK(d.result.insert_index == 0u);
    CHECK(uim_drag_drop_cancel(&d) == uim_OK);
    (void)uim_drag_drop_end(&d, 0.0f, 0.0f, NULL, 0u);
    /* different group stays 0 */
    {
        uim_DropTarget other = targets[0];
        other.group_id = 8u;
        CHECK(uim_drag_drop_begin(&d, 1u, 130.0f, 15.0f, 20.0f, 20.0f, 0.0f, 0.0f) == uim_OK);
        CHECK(uim_drag_drop_move(&d, 140.0f, 15.0f, &other, 1u) == uim_OK);
        CHECK(d.result.insert_index == 0u);
        CHECK(uim_drag_drop_cancel(&d) == uim_OK);
        (void)uim_drag_drop_end(&d, 0.0f, 0.0f, NULL, 0u);
    }
    /* > 64 targets -> BUFFER, result untouched */
    memset(many, 0, sizeof(many));
    for (i = 0u; i < UIM_DROP_MAX_TARGETS + 1u; i++) {
        many[i] = target((uint32_t)(i + 1u), 0.0f, 0.0f, 1.0f, 1.0f, 0,
                         UIM_DROP_TARGET_ENABLED, 0u, UIM_DROP_INSERT_NONE, UIM_DROP_SNAP_NONE);
    }
    CHECK(uim_drag_drop_begin(&d, 1u, 5.0f, 5.0f, 10.0f, 10.0f, 0.0f, 0.0f) == uim_OK);
    CHECK(uim_drag_drop_move(&d, 30.0f, 30.0f, many, UIM_DROP_MAX_TARGETS + 1u) == uim_ERR_BUFFER);
    CHECK(d.result.reason == UIM_DROP_NOT_ACTIVE);
    CHECK(uim_drag_drop_end(&d, 30.0f, 30.0f, many, UIM_DROP_MAX_TARGETS + 1u) == uim_ERR_BUFFER);
    CHECK(uim_drag_drop_cancel(&d) == uim_OK);
    (void)uim_drag_drop_end(&d, 0.0f, 0.0f, NULL, 0u);
}

int main(void) {
    test_lifecycle();
    test_hit_and_snap();
    test_insert_axis_and_limits();
    printf("drag_drop: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
