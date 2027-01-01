/* test_page_image.c — UIPageView Image variant math, headless placeholder and
 * cache invalidation on property mutation. */
#include "uim_component_manager.h"
#include "uim_component_registry.h"
#include "uim_page_view.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL %d: %s\n", __LINE__, #cond); failures++; } } while (0)

static bool near(float a, float b) { return fabsf(a - b) <= 0.001f; }

static bool count_type(const zcsr_paint_buffer *b, int type, size_t *out) {
    size_t i, n = zcsr_paint_command_count(b), c = 0u;
    for (i = 0u; i < n; ++i) {
        zcsr_paint_command cmd;
        if (zcsr_paint_get_command(b, i, &cmd) == ZCSR_OK && (int)cmd.type == type) ++c;
    }
    *out = c;
    return c > 0u;
}

int main(void) {
    UIM_ComponentManager *m = NULL;
    UIM_ComponentManagerConfig cfg;
    uim_PageId page = uim_PAGE_INVALID;
    uim_NodeDesc d;
    uim_NodeId root = uim_NODE_INVALID, image = uim_NODE_INVALID;
    uim_ComponentInstanceId inst = uim_COMPONENT_INSTANCE_INVALID;
    UIPageView *view = NULL;
    zcsr_paint_buffer *buf = NULL;
    zcsr_paint_target target;
    ZCSR_Rect dst, uv;
    ZCSR_Rect target_rect = { 0.0f, 0.0f, 200.0f, 100.0f };
    size_t fills = 0u, strokes = 0u;

    setvbuf(stdout, NULL, _IONBF, 0);

    /* Variant 0: stretch — full target, full UV. */
    uipage_view_image_fit(0u, 100.0f, 100.0f, target_rect, &dst, &uv);
    CHECK(near(dst.x, 0.0f) && near(dst.y, 0.0f) && near(dst.width, 200.0f) && near(dst.height, 100.0f));
    CHECK(near(uv.x, 0.0f) && near(uv.y, 0.0f) && near(uv.width, 1.0f) && near(uv.height, 1.0f));

    /* Variant 1: contain — 100x100 inside 200x100 → 100x100 centered. */
    uipage_view_image_fit(1u, 100.0f, 100.0f, target_rect, &dst, &uv);
    CHECK(near(dst.x, 50.0f) && near(dst.y, 0.0f) && near(dst.width, 100.0f) && near(dst.height, 100.0f));
    CHECK(near(uv.x, 0.0f) && near(uv.y, 0.0f) && near(uv.width, 1.0f) && near(uv.height, 1.0f));

    /* Variant 2: cover — target rect, centered vertical crop (UV height 0.5). */
    uipage_view_image_fit(2u, 100.0f, 100.0f, target_rect, &dst, &uv);
    CHECK(near(dst.x, 0.0f) && near(dst.y, 0.0f) && near(dst.width, 200.0f) && near(dst.height, 100.0f));
    CHECK(near(uv.x, 0.0f) && near(uv.y, 0.25f) && near(uv.width, 1.0f) && near(uv.height, 0.5f));

    /* Unknown source size falls back to stretch for all variants. */
    uipage_view_image_fit(1u, 0.0f, 0.0f, target_rect, &dst, &uv);
    CHECK(near(dst.width, 200.0f) && near(dst.height, 100.0f));
    CHECK(near(uv.width, 1.0f) && near(uv.height, 1.0f));

    memset(&cfg, 0, sizeof(cfg));
    CHECK(uim_component_manager_create(&cfg, &m) == uim_OK);
    if (!m) return 1;
    CHECK(uim_page_create(m, "main", &page) == uim_OK);
    memset(&d, 0, sizeof(d));
    d.stable_key = "root"; d.page_id = page; d.component_id = uim_COMPONENT_PANEL;
    d.local_rect = (uim_Rect){ 0.0f, 0.0f, 320.0f, 240.0f };
    d.visible = true; d.enabled = true;
    CHECK(uim_node_create(m, &d, &root) == uim_OK);
    memset(&d, 0, sizeof(d));
    d.stable_key = "img"; d.page_id = page; d.parent_id = root;
    d.component_id = uim_COMPONENT_IMAGE;
    d.local_rect = (uim_Rect){ 10.0f, 20.0f, 200.0f, 100.0f };
    d.visible = true; d.enabled = true;
    CHECK(uim_node_create(m, &d, &image) == uim_OK);
    CHECK(uim_component_instance_attach(m, image, uim_COMPONENT_IMAGE, 1u, &inst) == uim_OK);
    CHECK(uim_component_instance_set_property(m, inst, uim_PROPERTY_ASSET,
          uim_value_string("missing.png", 11u)) == uim_OK);
    CHECK(uim_component_instance_set_property(m, inst, uim_PROPERTY_VARIANT,
          uim_value_int(0)) == uim_OK);

    view = uipage_view_create();
    CHECK(view != NULL);
    if (!view) return 1;
    /* Headless (no renderer): placeholder block = fill + stroke. */
    CHECK(uipage_view_build_paint(view, m, page, 0, 0, 320, 240, &buf, &target));
    CHECK(count_type(buf, ZCSR_PAINT_CMD_FILL_RECT, &fills) && fills >= 2u);
    CHECK(count_type(buf, ZCSR_PAINT_CMD_STROKE_RECT, &strokes) && strokes >= 1u);
    CHECK(uipage_view_build_count(view) == 1u);
    CHECK(uipage_view_build_paint(view, m, page, 0, 0, 320, 240, &buf, &target));
    CHECK(uipage_view_cache_hits(view) >= 1u);
    CHECK(uipage_view_build_count(view) == 1u);

    /* Property mutation (variant 0 → 1) invalidates the cache via doc hash. */
    CHECK(uim_component_instance_set_property(m, inst, uim_PROPERTY_VARIANT,
          uim_value_int(1)) == uim_OK);
    CHECK(uipage_view_build_paint(view, m, page, 0, 0, 320, 240, &buf, &target));
    CHECK(uipage_view_build_count(view) == 2u);
    CHECK(uim_component_instance_set_property(m, inst, uim_PROPERTY_VARIANT,
          uim_value_int(2)) == uim_OK);
    CHECK(uipage_view_build_paint(view, m, page, 0, 0, 320, 240, &buf, &target));
    CHECK(uipage_view_build_count(view) == 3u);

    uipage_view_destroy(view);
    uim_component_manager_destroy(m);
    if (failures == 0) {
        printf("OK: page image fit math, headless placeholder, cache invalidation\n");
        return 0;
    }
    printf("page_image: %d check(s) failed\n", failures);
    return 1;
}
