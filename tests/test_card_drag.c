/* test_card_drag.c — card board template wired to uim_drag_drop targets. */
#include "uim_component_manager.h"
#include "uim_drag_drop.h"
#include "uim_templates.h"

#include <stdio.h>
#include <string.h>

static int fails = 0;
#define CK(label, cond) do { if (!(cond)) { printf("FAIL: %s\n", label); fails++; } } while (0)

int main(void) {
    UIM_ComponentManager *m = NULL;
    UIM_ComponentManagerConfig cfg;
    uim_PageId entry = uim_PAGE_INVALID;
    uim_DropTarget targets[9];
    size_t count = 0u;
    uim_DragDrop d;
    cfg.initial_node_capacity = 512u;
    cfg.initial_page_capacity = 16u;
    if (uim_component_manager_create(&cfg, &m) != uim_OK) return 1;
    CK("build card", uim_template_build_card(m, uim_TEMPLATE_LANG_EN, uim_THEME_DARK, &entry) == uim_OK);
    CK("targets collected", uim_template_card_drag_targets(m, entry, targets, 9u, &count) == uim_OK && count == 9u);
    CK("slot 1 rect matches template", targets[0].id == 1u && targets[0].group_id == 1u &&
       targets[0].snap_mode == UIM_DROP_SNAP_RECT && targets[0].rect.x == 360.0f && targets[0].rect.y == 250.0f);
    CK("hand card 1 target", targets[4].id == 11u && targets[4].snap_mode == UIM_DROP_SNAP_NONE);
    CK("buffer too small rejected", uim_template_card_drag_targets(m, entry, targets, 8u, &count) == uim_ERR_BUFFER);
    CK("drag init", uim_drag_drop_init(&d, 4.0f) == uim_OK);
    /* Drag hand card 5 (board.card.5 at x=822..928, y=500..650) onto slot 1 (360..484, 250..390). */
    CK("begin drag", uim_drag_drop_begin(&d, 15u, 860.0f, 560.0f, 106.0f, 150.0f, 0.0f, 0.0f) == uim_OK);
    CK("move drag", uim_drag_drop_move(&d, 400.0f, 300.0f, targets, 9u) == uim_OK);
    CK("slot hit + snap rect", d.result.accepted && d.result.target_id == 1u &&
       d.result.snapped_rect.x == 360.0f && d.result.snapped_rect.y == 250.0f);
    CK("end accepts", uim_drag_drop_end(&d, 400.0f, 300.0f, targets, 9u) == uim_OK && d.result.target_id == 1u);
    /* Drop on hand card region hits the topmost card target (z_order 1 > slots 0). */
    CK("begin 2", uim_drag_drop_begin(&d, 11u, 400.0f, 300.0f, 106.0f, 150.0f, 0.0f, 0.0f) == uim_OK);
    CK("move 2", uim_drag_drop_move(&d, 400.0f, 560.0f, targets, 9u) == uim_OK);
    CK("card 1 hit", d.result.accepted && d.result.target_id == 11u);
    CK("cancel 2", uim_drag_drop_cancel(&d) == uim_OK);
    (void)uim_drag_drop_end(&d, 0.0f, 0.0f, NULL, 0u);
    uim_component_manager_destroy(m);
    printf("card_drag: %s (%d failures)\n", fails == 0 ? "PASS" : "FAIL", fails);
    return fails == 0 ? 0 : 1;
}
