/* test_page_theme.c — UIPageView theme binding contract:
 * default colors come from the view's uim_Theme, set_theme swaps roles and
 * invalidates the build cache, and authored color properties still win. */
#include "uim_component_manager.h"
#include "uim_page_view.h"
#include "uim_theme.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL %d: %s\n", __LINE__, #cond); failures++; } } while (0)

static bool find_first_fill(const zcsr_paint_buffer *buf, ZCSR_Color *out) {
    size_t i, n = buf ? zcsr_paint_command_count(buf) : 0u;
    for (i = 0u; i < n; ++i) {
        zcsr_paint_command cmd;
        if (zcsr_paint_get_command(buf, i, &cmd) != ZCSR_OK) return false;
        if (cmd.type == ZCSR_PAINT_CMD_FILL_RECT) {
            *out = cmd.color;
            return true;
        }
    }
    return false;
}

static bool color_near(ZCSR_Color a, ZCSR_Color b, float eps) {
    return fabsf(a.r - b.r) <= eps && fabsf(a.g - b.g) <= eps &&
           fabsf(a.b - b.b) <= eps && fabsf(a.a - b.a) <= eps;
}

int main(void) {
    UIM_ComponentManager *m = NULL;
    UIM_ComponentManagerConfig cfg;
    uim_PageId page = uim_PAGE_INVALID;
    uim_NodeDesc desc;
    uim_NodeId node = uim_NODE_INVALID;
    UIPageView *view = NULL;
    zcsr_paint_buffer *buf = NULL;
    zcsr_paint_target target;
    uim_Theme light;
    ZCSR_Color fill;

    memset(&cfg, 0, sizeof(cfg));
    CHECK(uim_component_manager_create(&cfg, &m) == uim_OK);
    CHECK(m != NULL);
    if (!m) return 1;
    CHECK(uim_page_create(m, "main", &page) == uim_OK);
    memset(&desc, 0, sizeof(desc));
    desc.stable_key = "root";
    desc.page_id = page;
    desc.local_rect.width = 320.0f;
    desc.local_rect.height = 240.0f;
    desc.visible = true;
    desc.enabled = true;
    CHECK(uim_node_create(m, &desc, &node) == uim_OK);

    view = uipage_view_create();
    CHECK(view != NULL);
    if (!view) return 2;
    CHECK(uipage_view_set_dpi_scale(view, 1.0f));
    CHECK(uipage_view_theme(view) != NULL);
    CHECK(uipage_view_theme(view)->mode == uim_THEME_DARK);
    CHECK(!uipage_view_set_theme(NULL, &light));
    CHECK(uipage_view_theme(NULL) == NULL);

    /* Default view theme is Dark: root panel has no color property, so the
     * fill resolves to the Dark SURFACE role (pure black). */
    CHECK(uipage_view_build_paint(view, m, page, 0, 0, 320, 240, &buf, &target));
    CHECK(find_first_fill(buf, &fill));
    CHECK(color_near(fill, (ZCSR_Color){0.0f, 0.0f, 0.0f, 1.0f}, 0.01f));
    {
        uint32_t b0 = uipage_view_build_count(view);
        /* Same key: cache hit, no rebuild. */
        CHECK(uipage_view_build_paint(view, m, page, 0, 0, 320, 240, &buf, &target));
        CHECK(uipage_view_build_count(view) == b0);
        CHECK(uipage_view_cache_hits(view) >= 1u);
    }

    /* Swap to the Light preset: cache invalidates, fill becomes Light SURFACE. */
    CHECK(uim_theme_init(&light, uim_THEME_LIGHT, 1.0f, 16.0f) == uim_OK);
    CHECK(uipage_view_set_theme(view, &light));
    CHECK(uipage_view_theme(view)->mode == uim_THEME_LIGHT);
    CHECK(uipage_view_build_paint(view, m, page, 0, 0, 320, 240, &buf, &target));
    CHECK(find_first_fill(buf, &fill));
    CHECK(color_near(fill, (ZCSR_Color){1.0f, 1.0f, 1.0f, 1.0f}, 0.01f));
    CHECK(uipage_view_build_count(view) == 2u);

    /* NULL resets to the default Dark preset and invalidates again. */
    CHECK(uipage_view_set_theme(view, NULL));
    CHECK(uipage_view_theme(view)->mode == uim_THEME_DARK);
    CHECK(uipage_view_build_paint(view, m, page, 0, 0, 320, 240, &buf, &target));
    CHECK(find_first_fill(buf, &fill));
    CHECK(color_near(fill, (ZCSR_Color){0.0f, 0.0f, 0.0f, 1.0f}, 0.01f));
    CHECK(uipage_view_build_count(view) == 3u);

    uipage_view_destroy(view);
    uim_component_manager_destroy(m);
    if (failures == 0) {
        printf("OK: page view theme binding (role defaults, cache invalidation)\n");
        return 0;
    }
    printf("page_theme: %d check(s) failed\n", failures);
    return 1;
}
