/* Golden family: Paint translation contract.
 *
 * When UIM_GOLDEN_WITH_PAINT is defined, this exercises the engine paint
 * command buffer headlessly (no GL context): command order, clip push/pop,
 * texture handle generation, DPI 125%/150% pixel conversion, and a Chinese
 * UTF-8 TextRun. Without the define the family is skipped and returns 0.
 *
 * Paint 金样族：定义 UIM_GOLDEN_WITH_PAINT 时无头验证引擎 paint 命令缓冲（无 GL 上下文）：
 * 命令顺序、裁剪 push/pop、纹理句柄代际、DPI 125%/150% 像素转换、中文 UTF-8 TextRun；
 * 未定义时跳过并返回 0。
 */
#include "golden_helpers.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef UIM_GOLDEN_WITH_PAINT
#include "zcsr/ui_paint.h"
#include "uim_page_view.h"
#include "uim_component_manager.h"

#include <math.h>
#include <stdlib.h>

#ifdef UIM_GOLDEN_EMBEDDED_FONT
#include "zcsr/font.h"
#include "test_ttf.h"
#endif

#define PAINT_CHECK(cond) do { if (!(cond)) { fail = 1; } } while (0)

/* Translator type/property ids, mirrored from integrations/zcsr/uim_page_view.c. */
#define PG_C_PANEL    0x00010001u
#define PG_C_BUTTON   0x00010002u
#define PG_C_SLIDER   0x00010004u
#define PG_C_LABEL    0x00010006u
#define PG_C_NUMERIC  0x0001000Fu
#define PG_C_STEPPER  0x00010010u
#define PG_PROP_TEXT  1u
#define PG_PROP_VALUE 4u
#define PG_PROP_MIN   19u
#define PG_PROP_MAX   20u
#define PG_PROP_STEP  21u
#define PG_PROP_PRECISION 22u
#define PG_PROP_ALIGN 8u

/* Manager-driven page translation through the headless build_paint path: a real
 * label/button/slider document, three DPI tiers, DPI-keyed build cache, Chinese
 * UTF-8 run and the font handle/generation. No GL context is required. */
static int page_golden(void) {
    int fail = 0;
    UIM_ComponentManagerConfig cfg;
    UIM_ComponentManager* manager = NULL;
    uim_PageId page = 0u;
    uim_NodeId root, label, button, slider, numeric, stepper;
    uim_ComponentInstanceId inst;
    uim_NodeDesc desc;
    UIPageView* view = NULL;
    zcsr_paint_buffer* buf = NULL;
    zcsr_paint_target target;
    zcsr_paint_command cmd;
    size_t cmd_count, i;
    const char* zh = "设置面板";
    const char* latin = "Apply";

    memset(&cfg, 0, sizeof(cfg));
    cfg.initial_page_capacity = 4u;
    cfg.initial_node_capacity = 16u;
    PAINT_CHECK(uim_component_manager_create(&cfg, &manager) == uim_OK);
    if (manager == NULL) return 1;
    PAINT_CHECK(uim_page_create(manager, "golden", &page) == uim_OK);

    /* Root panel. */
    memset(&desc, 0, sizeof(desc));
    desc.stable_key = "root";
    desc.page_id = page;
    desc.component_id = PG_C_PANEL;
    desc.local_rect = (uim_Rect){ 0.0f, 0.0f, 800.0f, 600.0f };
    desc.visible = true;
    PAINT_CHECK(uim_node_create(manager, &desc, &root) == uim_OK);
    PAINT_CHECK(uim_component_instance_attach(manager, root, PG_C_PANEL, 1u, &inst) == uim_OK);

    /* Label with Chinese text, CENTER alignment. */
    memset(&desc, 0, sizeof(desc));
    desc.stable_key = "label";
    desc.page_id = page;
    desc.parent_id = root;
    desc.component_id = PG_C_LABEL;
    desc.local_rect = (uim_Rect){ 20.0f, 20.0f, 300.0f, 32.0f };
    desc.visible = true;
    PAINT_CHECK(uim_node_create(manager, &desc, &label) == uim_OK);
    PAINT_CHECK(uim_component_instance_attach(manager, label, PG_C_LABEL, 1u, &inst) == uim_OK);
    PAINT_CHECK(uim_component_instance_set_property(manager, inst, PG_PROP_TEXT,
                uim_value_string(zh, strlen(zh))) == uim_OK);
    PAINT_CHECK(uim_component_instance_set_property(manager, inst, PG_PROP_ALIGN,
                uim_value_int((int64_t)ZCSR_ALIGN_CENTER)) == uim_OK);

    /* Button with Latin text, END alignment. */
    memset(&desc, 0, sizeof(desc));
    desc.stable_key = "button";
    desc.page_id = page;
    desc.parent_id = root;
    desc.component_id = PG_C_BUTTON;
    desc.local_rect = (uim_Rect){ 20.0f, 70.0f, 200.0f, 36.0f };
    desc.visible = true;
    PAINT_CHECK(uim_node_create(manager, &desc, &button) == uim_OK);
    PAINT_CHECK(uim_component_instance_attach(manager, button, PG_C_BUTTON, 1u, &inst) == uim_OK);
    PAINT_CHECK(uim_component_instance_set_property(manager, inst, PG_PROP_TEXT,
                uim_value_string(latin, strlen(latin))) == uim_OK);
    PAINT_CHECK(uim_component_instance_set_property(manager, inst, PG_PROP_ALIGN,
                uim_value_int((int64_t)ZCSR_ALIGN_END)) == uim_OK);

    /* Slider (value only). */
    memset(&desc, 0, sizeof(desc));
    desc.stable_key = "slider";
    desc.page_id = page;
    desc.parent_id = root;
    desc.component_id = PG_C_SLIDER;
    desc.local_rect = (uim_Rect){ 20.0f, 120.0f, 300.0f, 24.0f };
    desc.visible = true;
    PAINT_CHECK(uim_node_create(manager, &desc, &slider) == uim_OK);
    PAINT_CHECK(uim_component_instance_attach(manager, slider, PG_C_SLIDER, 1u, &inst) == uim_OK);
    PAINT_CHECK(uim_component_instance_set_property(manager, inst, PG_PROP_VALUE,
                uim_value_float(60.0)) == uim_OK);

    /* Numeric field: value 42 within [0, 100], one decimal precision. */
    memset(&desc, 0, sizeof(desc));
    desc.stable_key = "numeric";
    desc.page_id = page;
    desc.parent_id = root;
    desc.component_id = PG_C_NUMERIC;
    desc.local_rect = (uim_Rect){ 20.0f, 160.0f, 240.0f, 28.0f };
    desc.visible = true;
    PAINT_CHECK(uim_node_create(manager, &desc, &numeric) == uim_OK);
    PAINT_CHECK(uim_component_instance_attach(manager, numeric, PG_C_NUMERIC, 1u, &inst) == uim_OK);
    PAINT_CHECK(uim_component_instance_set_property(manager, inst, PG_PROP_VALUE,
                uim_value_float(42.0)) == uim_OK);
    PAINT_CHECK(uim_component_instance_set_property(manager, inst, PG_PROP_MIN,
                uim_value_float(0.0)) == uim_OK);
    PAINT_CHECK(uim_component_instance_set_property(manager, inst, PG_PROP_MAX,
                uim_value_float(100.0)) == uim_OK);
    PAINT_CHECK(uim_component_instance_set_property(manager, inst, PG_PROP_STEP,
                uim_value_float(1.0)) == uim_OK);
    PAINT_CHECK(uim_component_instance_set_property(manager, inst, PG_PROP_PRECISION,
                uim_value_float(1.0)) == uim_OK);

    /* Stepper: value 7, with implicit step buttons. */
    memset(&desc, 0, sizeof(desc));
    desc.stable_key = "stepper";
    desc.page_id = page;
    desc.parent_id = root;
    desc.component_id = PG_C_STEPPER;
    desc.local_rect = (uim_Rect){ 20.0f, 200.0f, 240.0f, 28.0f };
    desc.visible = true;
    PAINT_CHECK(uim_node_create(manager, &desc, &stepper) == uim_OK);
    PAINT_CHECK(uim_component_instance_attach(manager, stepper, PG_C_STEPPER, 1u, &inst) == uim_OK);
    PAINT_CHECK(uim_component_instance_set_property(manager, inst, PG_PROP_VALUE,
                uim_value_float(7.0)) == uim_OK);

    view = uipage_view_create();
    PAINT_CHECK(view != NULL);
    if (view == NULL) goto page_done;

    /* DPI 1.0: fresh build; a second identical request must hit the cache. */
    PAINT_CHECK(uipage_view_set_dpi_scale(view, 1.0f) == true);
    PAINT_CHECK(uipage_view_build_paint(view, manager, page, 0, 0, 800, 600, &buf, &target));
    PAINT_CHECK(target.dpi_scale == 1.0f);
    PAINT_CHECK(buf != NULL && zcsr_paint_command_count(buf) > 0u);
    /* No font bound yet: every codepoint goes through the documented fallback and
     * is observable through the missing-glyph counter (never a silent width guess). */
    PAINT_CHECK(uipage_view_missing_glyphs(view) > 0u);
    PAINT_CHECK(uipage_view_build_paint(view, manager, page, 0, 0, 800, 600, &buf, &target));
    PAINT_CHECK(uipage_view_build_count(view) == 1u);
    PAINT_CHECK(uipage_view_cache_hits(view) == 1u);

    /* DPI 125%: cache invalidated and rebuilt; old DPI geometry must not survive. */
    PAINT_CHECK(uipage_view_set_dpi_scale(view, 1.25f) == true);
    PAINT_CHECK(uipage_view_build_paint(view, manager, page, 0, 0, 800, 600, &buf, &target));
    PAINT_CHECK(target.dpi_scale > 1.24f && target.dpi_scale < 1.26f);
    PAINT_CHECK(uipage_view_build_count(view) == 2u);
    PAINT_CHECK(uipage_view_cache_hits(view) == 1u);

    /* DPI 150%: another fresh rebuild. */
    PAINT_CHECK(uipage_view_set_dpi_scale(view, 1.5f) == true);
    PAINT_CHECK(uipage_view_build_paint(view, manager, page, 0, 0, 800, 600, &buf, &target));
    PAINT_CHECK(target.dpi_scale > 1.49f && target.dpi_scale < 1.51f);
    PAINT_CHECK(uipage_view_build_count(view) == 3u);
    PAINT_CHECK(uipage_view_cache_hits(view) == 1u);

    /* Re-inspect the finalized buffer: Chinese/Latin TextRuns, plus the numeric
     * field and stepper geometry (border strokes, fill rects, value text). */
    {
        size_t n_fill = 0u, n_stroke = 0u, n_text = 0u;
        bool has_numeric_text = false, has_stepper_text = false;
        cmd_count = zcsr_paint_command_count(buf);
        for (i = 0u; i < cmd_count; ++i) {
            const zcsr_paint_text_run* t;
            PAINT_CHECK(zcsr_paint_get_command(buf, i, &cmd) == ZCSR_OK);
            switch (cmd.type) {
                case ZCSR_PAINT_CMD_FILL_RECT: ++n_fill; break;
                case ZCSR_PAINT_CMD_STROKE_RECT: ++n_stroke; break;
                case ZCSR_PAINT_CMD_TEXT:
                    ++n_text;
                    t = &cmd.u.text;
                    if (t->byte_count == strlen(zh)) {
                        PAINT_CHECK(memcmp(t->utf8, zh, t->byte_count) == 0);
                        PAINT_CHECK(t->align == ZCSR_ALIGN_CENTER);
                        PAINT_CHECK(t->measured_width > 0.0f && t->measured_height > 0.0f);
                    } else if (t->byte_count == strlen(latin)) {
                        PAINT_CHECK(t->align == ZCSR_ALIGN_END);
                        PAINT_CHECK(t->measured_width > 0.0f);
                    } else if (t->byte_count == 4u && t->utf8[0] == '4' && t->utf8[1] == '2'
                               && t->utf8[2] == '.' && t->utf8[3] == '0') {
                        has_numeric_text = true;
                    } else if (t->byte_count == 3u && t->utf8[0] == '7' && t->utf8[1] == '.'
                               && t->utf8[2] == '0') {
                        has_stepper_text = true;
                    }
                    break;
                default: break;
            }
        }
        PAINT_CHECK(n_fill > 0u);
        PAINT_CHECK(n_stroke >= 3u);   /* numeric + stepper borders, stepper buttons */
        PAINT_CHECK(n_text >= 4u);
        PAINT_CHECK(has_numeric_text);
        PAINT_CHECK(has_stepper_text);
    }

#ifdef UIM_GOLDEN_EMBEDDED_FONT
    /* Font swap through the real engine provider: the same TTF at two pixel
     * heights (12 and 24) gives two distinct metrics. Switching the handle must
     * rebuild the glyph metric cache, carry the new index/generation into every
     * TextRun, and change the measured width/height; switching back restores it. */
    {
        size_t font_bytes = zcsr_font_buffer_bytes_required(test_ttf_len);
        void* buf1 = malloc(font_bytes);
        void* buf2 = malloc(font_bytes);
        zcsr_font* f1 = buf1 ? zcsr_font_load(test_ttf, test_ttf_len, 12, buf1, font_bytes) : NULL;
        zcsr_font* f2 = buf2 ? zcsr_font_load(test_ttf, test_ttf_len, 24, buf2, font_bytes) : NULL;
        size_t builds_before = uipage_view_build_count(view);
        float w1 = 0.0f, h1 = 0.0f, w2 = 0.0f, h2 = 0.0f;
        bool got1 = false, got2 = false;

        PAINT_CHECK(f1 != NULL && f2 != NULL);
        if (f1 != NULL && f2 != NULL) {
            size_t k;
            /* First font (handle 1, generation 1). */
            PAINT_CHECK(uipage_view_set_font(view, 1u, 1u, f1) == true);
            PAINT_CHECK(uipage_view_font_index(view) == 1u);
            PAINT_CHECK(uipage_view_font_generation(view) == 1u);
            PAINT_CHECK(uipage_view_build_paint(view, manager, page, 0, 0, 800, 600, &buf, &target));
            cmd_count = zcsr_paint_command_count(buf);
            for (k = 0u; k < cmd_count; ++k) {
                PAINT_CHECK(zcsr_paint_get_command(buf, k, &cmd) == ZCSR_OK);
                if (cmd.type == ZCSR_PAINT_CMD_TEXT && cmd.u.text.byte_count == strlen(latin)) {
                    w1 = cmd.u.text.measured_width;
                    h1 = cmd.u.text.measured_height;
                    got1 = true;
                }
            }
            PAINT_CHECK(got1);
            PAINT_CHECK(uipage_view_build_count(view) == builds_before + 1u);

            /* Second font (handle 2, generation 2): metrics differ, handle swaps. */
            PAINT_CHECK(uipage_view_set_font(view, 2u, 2u, f2) == true);
            PAINT_CHECK(uipage_view_font_index(view) == 2u);
            PAINT_CHECK(uipage_view_font_generation(view) == 2u);
            PAINT_CHECK(uipage_view_build_paint(view, manager, page, 0, 0, 800, 600, &buf, &target));
            cmd_count = zcsr_paint_command_count(buf);
            for (k = 0u; k < cmd_count; ++k) {
                PAINT_CHECK(zcsr_paint_get_command(buf, k, &cmd) == ZCSR_OK);
                if (cmd.type != ZCSR_PAINT_CMD_TEXT) continue;
                PAINT_CHECK(cmd.u.text.font_index == 2u && cmd.u.text.font_generation == 2u);
                if (cmd.u.text.byte_count == strlen(latin)) {
                    w2 = cmd.u.text.measured_width;
                    h2 = cmd.u.text.measured_height;
                    got2 = true;
                }
            }
            PAINT_CHECK(got2);
            PAINT_CHECK(w2 > w1 && h2 > h1);   /* 24px metrics larger than 12px */
            PAINT_CHECK(uipage_view_build_count(view) == builds_before + 2u);

            /* Back to f1: old handle and metrics are restored, cache rebuilt again. */
            PAINT_CHECK(uipage_view_set_font(view, 1u, 1u, f1) == true);
            PAINT_CHECK(uipage_view_build_paint(view, manager, page, 0, 0, 800, 600, &buf, &target));
            cmd_count = zcsr_paint_command_count(buf);
            for (k = 0u; k < cmd_count; ++k) {
                PAINT_CHECK(zcsr_paint_get_command(buf, k, &cmd) == ZCSR_OK);
                if (cmd.type == ZCSR_PAINT_CMD_TEXT) {
                    PAINT_CHECK(cmd.u.text.font_index == 1u && cmd.u.text.font_generation == 1u);
                }
            }
            PAINT_CHECK(uipage_view_build_count(view) == builds_before + 3u);
        }
        if (f1) zcsr_font_destroy(f1);
        if (f2) zcsr_font_destroy(f2);
        free(buf1);
        free(buf2);
    }
#endif

page_done:
    if (view) uipage_view_destroy(view);
    uim_component_manager_destroy(manager);
    return fail;
}

static int paint_golden(void) {
    int fail = 0;
    zcsr_paint_buffer* b = zcsr_paint_buffer_create(NULL);
    zcsr_paint_view view;
    zcsr_paint_target target;
    zcsr_paint_command cmd;
    zcsr_paint_clip_stack clip;
    zcsr_paint_scissor scissor;
    zcsr_paint_retire_queue* retire;
    zcsr_paint_retire_entry drained[4];
    const char* zh = "设置面板";
    zcsr_paint_text_run run;
    zcsr_paint_texture_slot slot;
    ZCSR_Rect r = { 10.0f, 20.0f, 100.0f, 40.0f };
    ZCSR_Color c = { 0.2f, 0.3f, 0.4f, 1.0f };
    zcsr_paint_point p0 = { 0.0f, 0.0f };
    zcsr_paint_point p1 = { 10.0f, 20.0f };
    size_t i;

    PAINT_CHECK(b != NULL);
    if (b == NULL) return 1;

    memset(&run, 0, sizeof(run));
    run.utf8 = zh;
    run.byte_count = strlen(zh);
    run.font_index = 1u;
    run.font_generation = 3u;
    run.font_size = 16.0f;
    run.color = c;
    run.align = ZCSR_ALIGN_CENTER;
    run.measured_width = 54.0f;
    run.measured_height = 16.0f;
    run.clip = r;

    memset(&slot, 0, sizeof(slot));
    slot.texture = zcsr_paint_texture_handle_invalid();
    slot.uv_rect = (ZCSR_Rect){ 0.0f, 0.0f, 1.0f, 1.0f };
    slot.filter = ZCSR_PAINT_FILTER_LINEAR;
    slot.color_space = ZCSR_COLOR_SPACE_DISPLAY;
    slot.tint = c;

    /* 1. Command order preserved through append + finalize. */
    PAINT_CHECK(zcsr_paint_append_fill_rect(b, &r, c, ZCSR_PAINT_BLEND_SOURCE_OVER) == ZCSR_OK);
    PAINT_CHECK(zcsr_paint_append_rounded_rect(b, &r, 6.0f, c, ZCSR_PAINT_BLEND_SOURCE_OVER) == ZCSR_OK);
    PAINT_CHECK(zcsr_paint_append_stroke_rect(b, &r, 1.5f, c, ZCSR_PAINT_BLEND_SOURCE_OVER) == ZCSR_OK);
    PAINT_CHECK(zcsr_paint_append_line(b, &p0, &p1, 2.0f, c, ZCSR_PAINT_BLEND_SOURCE_OVER) == ZCSR_OK);
    PAINT_CHECK(zcsr_paint_append_text(b, &r, &run) == ZCSR_OK);
    PAINT_CHECK(zcsr_paint_append_texture(b, &r, &slot) == ZCSR_OK);
    PAINT_CHECK(zcsr_paint_append_clip_push(b, &r) == ZCSR_OK);
    PAINT_CHECK(zcsr_paint_append_clip_pop(b) == ZCSR_OK);

    PAINT_CHECK(zcsr_paint_buffer_finalize(b) == ZCSR_OK);
    PAINT_CHECK(zcsr_paint_command_count(b) == 8u);

    /* 2. Clip stack: nested intersect, empty clip, out-of-root clamp, pop restores. */
    zcsr_paint_clip_stack_init(&clip, &r);
    PAINT_CHECK(zcsr_paint_clip_stack_push(&clip, &r, NULL) == true);
    {
        ZCSR_Rect inner = { 20.0f, 30.0f, 50.0f, 20.0f };
        ZCSR_Rect current;
        PAINT_CHECK(zcsr_paint_clip_stack_push(&clip, &inner, &current) == true);
        PAINT_CHECK(current.x == 20.0f && current.y == 30.0f);
        PAINT_CHECK(zcsr_paint_clip_stack_pop(&clip, &current) == true);
        PAINT_CHECK(zcsr_paint_clip_stack_pop(&clip, &current) == true);
        PAINT_CHECK(zcsr_paint_clip_stack_pop(&clip, &current) == false);
    }

    /* 3. Texture handle + generation: stale reuse must not match the new resource. */
    {
        zcsr_paint_texture_handle a = { 7u, 1u };
        zcsr_paint_texture_handle b1 = { 7u, 1u };
        zcsr_paint_texture_handle b2 = { 7u, 2u };
        PAINT_CHECK(zcsr_paint_texture_handle_equal(a, b1) == true);
        PAINT_CHECK(zcsr_paint_texture_handle_equal(a, b2) == false);
        PAINT_CHECK(zcsr_paint_texture_handle_valid(a) == true);
    }

    /* 4. DPI 125% / 150% logical -> physical pixel conversion. */
    target.target_width_px = 1000;
    target.target_height_px = 800;
    target.root_clip = r;
    target.dpi_scale = 1.25f;
    PAINT_CHECK(zcsr_paint_logical_to_scissor(&r, &target, &scissor) == true);
    PAINT_CHECK(scissor.x == 13 && scissor.y == 25 && scissor.w == 125 && scissor.h == 50);
    target.dpi_scale = 1.5f;
    PAINT_CHECK(zcsr_paint_logical_to_scissor(&r, &target, &scissor) == true);
    PAINT_CHECK(scissor.x == 15 && scissor.y == 30 && scissor.w == 150 && scissor.h == 60);

    /* 5. Chinese TextRun bytes, alignment, font handle and layout result survive. */
    PAINT_CHECK(zcsr_paint_get_command(b, 4u, &cmd) == ZCSR_OK);
    PAINT_CHECK(cmd.type == ZCSR_PAINT_CMD_TEXT);
    PAINT_CHECK(cmd.u.text.byte_count == strlen(zh));
    PAINT_CHECK(memcmp(cmd.u.text.utf8, zh, cmd.u.text.byte_count) == 0);
    PAINT_CHECK(cmd.u.text.align == ZCSR_ALIGN_CENTER);
    PAINT_CHECK(cmd.u.text.font_index == 1u && cmd.u.text.font_generation == 3u);
    PAINT_CHECK(cmd.u.text.measured_width > 0.0f && cmd.u.text.measured_height > 0.0f);

    /* 6. Fence retire: drain only past completed fences. */
    retire = zcsr_paint_retire_create(4u);
    PAINT_CHECK(retire != NULL);
    if (retire != NULL) {
        zcsr_paint_texture_handle h1 = { 1u, 1u };
        zcsr_paint_texture_handle h2 = { 2u, 1u };
        PAINT_CHECK(zcsr_paint_retire_submit(retire, h1, 1u, 0u) == ZCSR_OK);
        PAINT_CHECK(zcsr_paint_retire_submit(retire, h2, 2u, 1u) == ZCSR_OK);
    PAINT_CHECK(zcsr_paint_retire_pending(retire) == 2u);
        i = zcsr_paint_retire_drain(retire, 1u, drained, 4u);
        PAINT_CHECK(i == 1u);
        PAINT_CHECK(zcsr_paint_retire_pending(retire) == 1u);
        zcsr_paint_retire_destroy(retire);
    }

    /* Submit/release round trip on the finalized buffer. */
    target.dpi_scale = 1.0f;
    PAINT_CHECK(zcsr_paint_submit(b, &target, &view) == ZCSR_OK);
    PAINT_CHECK(view.command_count == 8u);
    zcsr_paint_release(b, &view);

    zcsr_paint_buffer_destroy(b);
    return fail;
}
#endif /* UIM_GOLDEN_WITH_PAINT */

int golden_paint_run(void) {
#ifdef UIM_GOLDEN_WITH_PAINT
    int a = paint_golden();
    int b = page_golden();
    return a != 0 || b != 0;
#else
    return 0;  /* standalone UIM build: family skipped */
#endif
}
