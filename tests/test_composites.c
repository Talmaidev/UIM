/* Composite / new atom contracts: virtual grid, motion queue, rich text,
 * nine-slice, external theme mapping, and composite state ownership. */
#include "uim_composites.h"
#include "uim_motion_queue.h"
#include "uim_nine_slice.h"
#include "uim_rich_text.h"
#include "uim_theme_external.h"
#include "uim_virtual_grid.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL %d: %s\n", __LINE__, #cond); failures++; } } while (0)
#define NEAR(a, b) (fabsf((float)(a) - (float)(b)) < 0.001f)

int main(void) {
    /* Virtual grid */
    {
        uim_VirtualGrid g;
        size_t first = 0, last = 0, idx = 0;
        float ox = 0.0f, oy = 0.0f;
        uim_Rect r;
        CHECK(uim_virtual_grid_init(&g, 100u, 100.0f, 120.0f, 10.0f, 10.0f,
                                    450.0f, 260.0f, 0u) == uim_OK);
        CHECK(uim_virtual_grid_columns(&g) == 4u);
        CHECK(uim_virtual_grid_rows(&g) == 25u);
        CHECK(uim_virtual_grid_row_range(&g, &first, &last) == uim_OK);
        CHECK(first == 0u && last == 2u);
        CHECK(uim_virtual_grid_item_rect(&g, 5u, 0.0f, 0.0f, &r) == uim_OK);
        CHECK(NEAR(r.x, 110.0f) && NEAR(r.y, 130.0f));
        CHECK(uim_virtual_grid_index_at(&g, 115.0f, 135.0f, &idx) == uim_OK && idx == 5u);
        CHECK(uim_virtual_grid_index_at(&g, 105.0f, 10.0f, &idx) == uim_ERR_NOT_FOUND);
        CHECK(uim_virtual_grid_scroll_to(&g, 99u, 1.0f, &ox, &oy) == uim_OK);
        CHECK(oy > 0.0f);
        CHECK(uim_virtual_grid_row_range(&g, &first, &last) == uim_OK);
        CHECK(first > 0u && last == 25u);
        CHECK(uim_virtual_grid_set_offset(&g, -5.0f, 0.0f) == uim_ERR_RANGE);
        CHECK(g.offset_x == 0.0f);
    }

    /* Motion queue sequence + timeline crossing */
    {
        uim_MotionQueue q;
        bool done = false;
        CHECK(uim_motion_queue_init(&q) == uim_OK);
        CHECK(uim_motion_queue_add(&q, 0.0f, 1.0f, 0.0f, 10.0f, 0, uim_EASE_LINEAR) == uim_OK);
        CHECK(uim_motion_queue_add(&q, 0.5f, 0.5f, 10.0f, 20.0f, 1, uim_EASE_LINEAR) == uim_OK);
        CHECK(!uim_motion_queue_finished(&q));
        CHECK(uim_motion_queue_tick(&q, 0.5f, &done) == uim_OK);
        CHECK(NEAR(uim_motion_queue_value(&q, 0), 5.0f));
        CHECK(!uim_motion_queue_finished(&q));
        CHECK(uim_motion_queue_tick(&q, 0.25f, &done) == uim_OK);
        CHECK(NEAR(uim_motion_queue_value(&q, 0), 7.5f));
        CHECK(uim_motion_queue_tick(&q, 1.0f, &done) == uim_OK);
        CHECK(!uim_motion_queue_finished(&q));
        CHECK(NEAR(uim_motion_queue_value(&q, 0), 10.0f));
        CHECK(NEAR(uim_motion_queue_value(&q, 1), 15.0f));
        CHECK(uim_motion_queue_tick(&q, 0.25f, &done) == uim_OK);
        CHECK(NEAR(uim_motion_queue_value(&q, 1), 20.0f) && done);
        CHECK(uim_motion_queue_finished(&q));
        CHECK(uim_motion_queue_add(&q, -1.0f, 0.0f, 0.0f, 1.0f, 0, uim_EASE_LINEAR) == uim_ERR_ARGUMENT);
    }

    /* Rich text parser */
    {
        char plain[128];
        size_t plen = 0, sc = 0;
        uim_TextSpan spans[16];
        uim_Color base = uim_color_hex(0xFFFFFFu, 1.0f);
        uim_Color hi = uim_color_hex(0xFFD166u, 1.0f);
        const char *src = "Deal {c=#FFD166}2{/c} {b}damage{/b} now";
        CHECK(uim_rich_parse(src, strlen(src), base, plain, sizeof(plain), &plen,
                             spans, 16u, &sc) == uim_OK);
        CHECK(strcmp(plain, "Deal 2 damage now") == 0);
        CHECK(plen == strlen(plain));
        CHECK(sc == 5u);
        CHECK(spans[0].start == 0u && spans[0].end == 5u);
        CHECK(spans[1].start == 5u && spans[1].end == 6u);
        CHECK(NEAR(spans[1].color.r, 1.0f) && NEAR(spans[1].color.g, 0.8196f));
        CHECK(spans[2].start == 6u && spans[2].end == 7u && !spans[2].bold);
        CHECK(spans[3].bold && spans[3].start == 7u && spans[3].end == 13u);
        CHECK(spans[4].start == 13u && spans[4].end == 17u);
        CHECK(uim_rich_highlight_keyword(plain, plen, "damage", 6u, hi,
                                         spans, 16u, &sc) == uim_OK);
        CHECK(sc == 5u && spans[3].bold && NEAR(spans[3].color.r, 1.0f) && NEAR(spans[3].color.g, 0.8196f));
        CHECK(uim_rich_parse("abc", 3u, base, plain, 3u, &plen, spans, 16u, &sc) == uim_ERR_BUFFER);
    }

    /* Nine-slice geometry */
    {
        uim_NineSlice ns;
        uim_Rect dst = { 10.0f, 20.0f, 200.0f, 100.0f };
        CHECK(uim_nine_slice_build(64.0f, 64.0f, 12.0f, 12.0f, 12.0f, 12.0f, dst, &ns) == uim_OK);
        CHECK(ns.valid && NEAR(ns.src[0].width, 12.0f) && NEAR(ns.src[1].width, 40.0f));
        CHECK(NEAR(ns.dst[0].width, 12.0f) && NEAR(ns.dst[8].x, 198.0f));
        CHECK(NEAR(ns.dst[4].width, 176.0f) && NEAR(ns.dst[4].height, 76.0f));
        CHECK(uim_nine_slice_build(16.0f, 16.0f, 10.0f, 10.0f, 2.0f, 2.0f, dst, &ns) == uim_ERR_ARGUMENT);
        dst.width = 10.0f;
        CHECK(uim_nine_slice_build(64.0f, 64.0f, 12.0f, 12.0f, 12.0f, 12.0f, dst, &ns) == uim_OK);
        CHECK(NEAR(ns.dst[0].width + ns.dst[1].width + ns.dst[2].width, 10.0f));
    }

    /* External theme mapping + line parser */
    {
        uim_Theme t;
        uim_ThemeColor role;
        CHECK(uim_theme_init(&t, uim_THEME_DARK, 1.5f, 16.0f) == uim_OK);
        CHECK(uim_theme_external_map_key(uim_EXT_THEME_VSCODE, "editor.background", &role) == uim_OK);
        CHECK(role == uim_THEME_SURFACE);
        CHECK(uim_theme_external_map_key(uim_EXT_THEME_VSCODE, "editor.tokenComment", &role) == uim_ERR_NOT_FOUND);
        CHECK(uim_theme_external_apply_line(&t, "  button.background = \"#112233\" ", uim_EXT_THEME_VSCODE) == uim_OK);
        CHECK(NEAR(t.colors[uim_THEME_ACCENT].r, 0x11 / 255.0f));
        CHECK(uim_theme_external_apply_line(&t, "UnknownKey=#112233", uim_EXT_THEME_VSCODE) == uim_ERR_NOT_FOUND);
        CHECK(uim_theme_external_apply_line(&t, "EnvironmentBackground=#F7F7F7", uim_EXT_THEME_VS2026) == uim_OK);
    }

    /* Composite state: segmented, cooldown, progress, confirm, toast, badge */
    {
        uim_Tabs tabs;
        uim_Rect rects[3] = { {0,0,100,30}, {100,0,100,30}, {200,0,100,30} };
        size_t changed = 0;
        bool value = false;
        CHECK(uim_segmented_init(&tabs, 3u, 0u) == uim_OK);
        CHECK(uim_segmented_click(&tabs, rects, 3u, 250.0f, 10.0f, &changed, &value) == uim_OK);
        CHECK(changed == 1u && value && tabs.active == 2u);
        CHECK(uim_segmented_click(&tabs, rects, 3u, 250.0f, 10.0f, &changed, &value) == uim_OK);
        CHECK(changed == 0u && !value);

        uim_Cooldown cd;
        CHECK(uim_cooldown_init(&cd, 4.0f) == uim_OK && uim_cooldown_ready(&cd));
        CHECK(uim_cooldown_start(&cd, 3.0f) == uim_OK && !uim_cooldown_ready(&cd));
        CHECK(NEAR(uim_cooldown_fraction(&cd), 0.75f));
        CHECK(uim_cooldown_advance(&cd, 1.0f) == uim_OK && NEAR(uim_cooldown_fraction(&cd), 0.5f));
        CHECK(uim_cooldown_advance(&cd, 5.0f) == uim_OK && uim_cooldown_ready(&cd));

        uim_BarProgress bp;
        CHECK(uim_bar_progress_init(&bp, 0.0f, 100.0f, false) == uim_OK);
        CHECK(uim_progress_set_value(&bp.progress, 40.0f) == uim_OK);
        CHECK(NEAR(uim_progress_fraction(&bp.progress), 0.4f));

        uim_ConfirmHost ch;
        uint32_t restore = 0u;
        CHECK(uim_confirm_init(&ch) == uim_OK);
        CHECK(!uim_confirm_blocks_background(&ch));
        CHECK(uim_confirm_open(&ch, 7u, true, 42u) == uim_OK);
        CHECK(uim_confirm_blocks_background(&ch));
        CHECK(uim_confirm_open(&ch, 7u, true, 42u) == uim_ERR_EXISTS);
        CHECK(uim_confirm_resolve(&ch, uim_DIALOG_RESULT_ACCEPTED) == uim_OK);
        CHECK(ch.has_result && ch.result == uim_DIALOG_RESULT_ACCEPTED);
        CHECK(!uim_confirm_blocks_background(&ch));
        CHECK(uim_dialog_focus_to_restore(&ch.stack, &restore) == uim_OK && restore == 42u);

        uim_ToastHost th;
        uim_Badge badge;
        uim_Banner banner;
        CHECK(uim_toast_host_init(&th) == uim_OK);
        CHECK(uim_toast_push(&th.queue, 1u, 2.0f, 1) == uim_OK);
        CHECK(uim_toast_tick(&th.queue, 0.5f) == uim_OK && th.queue.count == 1u);
        CHECK(uim_toast_dismiss(&th.queue, 1u) == uim_OK && th.queue.count == 0u);
        CHECK(uim_badge_set(&badge, 120, false, 99) == uim_OK);
        CHECK(strcmp(badge.text, "99+") == 0 && badge.visible);
        CHECK(uim_badge_set(&badge, 0, true, 99) == uim_OK && badge.visible && badge.text[0] == '\0');
        CHECK(uim_banner_show(&banner, 1, 0.5f) == uim_OK && banner.visible);
        CHECK(uim_banner_tick(&banner, 0.6f) == uim_OK && !banner.visible);

        {
            uim_CompositeTable table;
            uim_CompositeSlot *slot;
            uim_composite_table_init(&table);
            slot = uim_composite_ensure(&table, 0xCAFEu);
            CHECK(slot != NULL);
            CHECK(uim_cooldown_init(&slot->cooldown, 2.0f) == uim_OK);
            CHECK(uim_cooldown_start(&slot->cooldown, 2.0f) == uim_OK);
            CHECK(uim_composite_release(&table, 0xCAFEu) == uim_OK);
            CHECK(uim_composite_find(&table, 0xCAFEu) == NULL);
            CHECK(uim_composite_ensure(&table, 1u) != NULL);
            CHECK(uim_composite_ensure(&table, 0u) == NULL);
        }

        {
            uim_WidgetStateInput in;
            memset(&in, 0, sizeof(in));
            in.hovered = true;
            CHECK(uim_widget_visual_state(&in) == uim_WIDGET_HOVER);
            in.locked = true;
            CHECK(uim_widget_visual_state(&in) == uim_WIDGET_LOCKED);
            CHECK(uim_widget_fill_role(uim_WIDGET_SELECTED) == uim_THEME_SELECTED);
        }
    }

    if (failures == 0) {
        printf("OK: uim composites / virtual grid / motion queue / rich text / nine-slice / ext theme\n");
        return 0;
    }
    printf("%d failure(s)\n", failures);
    return 1;
}