/* test_menu.c — document/atom + Paint chain menu contract.
 *
 * Headless (no GL context): the menu state machine (navigation, disabled skip,
 * confirm, cancel, selection) is exercised against the real component manager
 * tree, and the shared UIPageView translator builds a neutral Paint buffer.
 * Covers navigation, disabled-item skip, confirm, cancel, selected-highlight
 * state, Paint command composition and DPI target scale.
 *
 * 无头（无 GL 上下文）：菜单状态机在真实组件管理器树上验证；共享 UIPageView
 * 翻译器构建中立 Paint 缓冲。覆盖导航、禁用跳过、确认、取消、选中高亮、Paint
 * 命令组成与 DPI 目标比例。
 */
#include "zcsr_ui_page_manager/ui_menu.h"

#include "uim_page_view.h"
#include "uim_component_manager.h"
#include "zcsr/ui_paint.h"

#include <stdio.h>
#include <string.h>
#include <math.h>

#define CHECK(cond) do { if (!(cond)) { printf("FAIL: %s (line %d)\n", #cond, __LINE__); failures++; } } while (0)

static int failures = 0;

/* Items: 0 Start(enabled), 1 Options(disabled), 2 Quit(enabled). */
static zcsr_menu_item items[] = {
    { "Start",   10, false },
    { "Options", 20, true  },
    { "Quit",    30, false },
};

static zcsr_menu_config make_config(void) {
    zcsr_menu_config cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.title = "MAIN MENU";
    cfg.items = items;
    cfg.item_count = 3;
    cfg.x = 100;
    cfg.y = 100;
    cfg.item_height = 36;
    cfg.text_scale = 2.0f;
    return cfg;
}

static void test_state_machine(void) {
    unsigned char buf[512];
    zcsr_menu_config cfg = make_config();
    zcsr_menu* m = zcsr_menu_create(buf, sizeof(buf), &cfg);
    CHECK(m != NULL);
    if (!m) return;

    /* First enabled item is selected (index 0; index 1 is disabled). */
    CHECK(zcsr_menu_get_selected_index(m) == 0);
    CHECK(zcsr_menu_get_selected_id(m) == 10);

    /* Down skips the disabled Options item -> Quit (index 2). */
    CHECK(zcsr_menu_handle_key(m, ZCSR_KEY_ARROW_DOWN, ZCSR_KEY_DOWN) == -1);
    CHECK(zcsr_menu_get_selected_index(m) == 2);
    CHECK(zcsr_menu_get_selected_id(m) == 30);

    /* Down wraps from Quit back to Start (skips disabled). */
    CHECK(zcsr_menu_handle_key(m, ZCSR_KEY_ARROW_DOWN, ZCSR_KEY_DOWN) == -1);
    CHECK(zcsr_menu_get_selected_index(m) == 0);

    /* Up wraps to Quit (index 2). */
    CHECK(zcsr_menu_handle_key(m, ZCSR_KEY_ARROW_UP, ZCSR_KEY_DOWN) == -1);
    CHECK(zcsr_menu_get_selected_index(m) == 2);

    /* W/S mirror Up/Down. */
    CHECK(zcsr_menu_handle_key(m, ZCSR_KEY_S, ZCSR_KEY_DOWN) == -1);
    CHECK(zcsr_menu_get_selected_index(m) == 0);
    CHECK(zcsr_menu_handle_key(m, ZCSR_KEY_W, ZCSR_KEY_DOWN) == -1);
    CHECK(zcsr_menu_get_selected_index(m) == 2);

    /* Confirm returns the selected enabled item id. */
    CHECK(zcsr_menu_handle_key(m, ZCSR_KEY_ENTER, ZCSR_KEY_DOWN) == 30);

    /* Manual selection of a disabled index is ignored. */
    zcsr_menu_set_selected(m, 1);
    CHECK(zcsr_menu_get_selected_index(m) == 2);

    /* Reset returns to the first enabled item. */
    zcsr_menu_reset(m);
    CHECK(zcsr_menu_get_selected_index(m) == 0);

    /* ESC cancels. */
    CHECK(zcsr_menu_handle_key(m, ZCSR_KEY_ESCAPE, ZCSR_KEY_DOWN) == -2);

    /* Confirm on a disabled item (if ever selected) returns -1. */
    zcsr_menu_destroy(m);
}

static void test_paint_commands(void) {
    unsigned char buf[512];
    zcsr_menu_config cfg = make_config();
    zcsr_menu* m = zcsr_menu_create(buf, sizeof(buf), &cfg);
    UIPageView* view = uipage_view_create();
    zcsr_paint_buffer* out = NULL;
    zcsr_paint_target target;
    size_t n_fill = 0u, n_text = 0u, i, cmd_count;
    zcsr_paint_command cmd;

    CHECK(m != NULL);
    CHECK(view != NULL);
    if (!m || !view) { zcsr_menu_destroy(m); uipage_view_destroy(view); return; }

    CHECK(uipage_view_set_dpi_scale(view, 1.0f) == true);
    CHECK(zcsr_menu_build_paint(m, view, 0, 0, 800, 600, &out, &target));
    CHECK(out != NULL);
    CHECK(target.dpi_scale > 0.99f && target.dpi_scale < 1.01f);
    CHECK(zcsr_paint_command_count(out) > 0u);

    /* Only the selected item's highlight panel emits a fill rect; title + 3
     * labels emit TextRuns. 仅选中项高亮面板出 fill rect；标题 + 3 标签出 TextRun。 */
    cmd_count = zcsr_paint_command_count(out);
    for (i = 0u; i < cmd_count; ++i) {
        CHECK(zcsr_paint_get_command(out, i, &cmd) == ZCSR_OK);
        switch (cmd.type) {
            case ZCSR_PAINT_CMD_FILL_RECT: ++n_fill; break;
            case ZCSR_PAINT_CMD_TEXT:      ++n_text; break;
            default: break;
        }
    }
    CHECK(n_fill == 1u);
    CHECK(n_text >= 4u);

    /* Move selection to Quit (index 2); rebuild: still exactly one highlight
     * fill rect. 切换到 Quit 后重建：仍只有一个高亮 fill rect。 */
    CHECK(zcsr_menu_handle_key(m, ZCSR_KEY_ARROW_DOWN, ZCSR_KEY_DOWN) == -1);
    CHECK(zcsr_menu_get_selected_index(m) == 2);
    CHECK(zcsr_menu_build_paint(m, view, 0, 0, 800, 600, &out, &target));
    n_fill = 0u;
    cmd_count = zcsr_paint_command_count(out);
    for (i = 0u; i < cmd_count; ++i) {
        CHECK(zcsr_paint_get_command(out, i, &cmd) == ZCSR_OK);
        if (cmd.type == ZCSR_PAINT_CMD_FILL_RECT) ++n_fill;
    }
    CHECK(n_fill == 1u);

    /* DPI 125%: the view target carries the runtime-supplied scale. */
    zcsr_menu_set_dpi_scale(m, 1.25f);
    CHECK(zcsr_menu_build_paint(m, view, 0, 0, 800, 600, &out, &target));
    CHECK(target.dpi_scale > 1.24f && target.dpi_scale < 1.26f);

    /* DPI 150% tier. */
    zcsr_menu_set_dpi_scale(m, 1.5f);
    CHECK(zcsr_menu_build_paint(m, view, 0, 0, 800, 600, &out, &target));
    CHECK(target.dpi_scale > 1.49f && target.dpi_scale < 1.51f);

    zcsr_menu_destroy(m);
    uipage_view_destroy(view);
}

int main(void) {
    test_state_machine();
    test_paint_commands();
    if (failures == 0) printf("menu: PASS\n");
    return failures == 0 ? 0 : 1;
}
