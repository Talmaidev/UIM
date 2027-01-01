/* test_page_scroll.c — UIPageView scroll table + z-order traversal contract. */
#include "uim_component_manager.h"
#include "uim_component_registry.h"
#include "uim_page_view.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL %d: %s\n", __LINE__, #cond); failures++; } } while (0)

static uim_ComponentInstanceId node(UIM_ComponentManager *m, uim_PageId page,
                                    uim_NodeId parent, const char *key, uint32_t type,
                                    uim_Rect r, int z, uim_NodeId *out) {
    uim_NodeDesc d;
    uim_NodeId n = uim_NODE_INVALID;
    uim_ComponentInstanceId inst = uim_COMPONENT_INSTANCE_INVALID;
    memset(&d, 0, sizeof(d));
    d.stable_key = key;
    d.page_id = page;
    d.parent_id = parent;
    d.component_id = type;
    d.local_rect = r;
    d.visible = true;
    d.enabled = true;
    d.z_order = z;
    CHECK(uim_node_create(m, &d, &n) == uim_OK);
    CHECK(uim_component_instance_attach(m, n, type, 1u, &inst) == uim_OK);
    if (out) *out = n;
    return inst;
}

static bool find_clip_rect(const zcsr_paint_buffer *b, float x, float y, ZCSR_Rect *out) {
    size_t i, n = zcsr_paint_command_count(b);
    for (i = 0u; i < n; ++i) {
        zcsr_paint_command c;
        if (zcsr_paint_get_command(b, i, &c) != ZCSR_OK) return false;
        if (c.type == ZCSR_PAINT_CMD_CLIP_PUSH &&
            fabsf(c.rect.x - x) < 0.01f && fabsf(c.rect.y - y) < 0.01f) {
            if (out) *out = c.rect;
            return true;
        }
    }
    return false;
}

static bool find_fill_at(const zcsr_paint_buffer *b, float x, float y,
                         ZCSR_Rect *out_rect, size_t *out_index) {
    size_t i, n = zcsr_paint_command_count(b);
    for (i = 0u; i < n; ++i) {
        zcsr_paint_command c;
        if (zcsr_paint_get_command(b, i, &c) != ZCSR_OK) continue;
        if (c.type == ZCSR_PAINT_CMD_FILL_RECT &&
            fabsf(c.rect.x - x) < 0.01f && fabsf(c.rect.y - y) < 0.01f) {
            if (out_rect) *out_rect = c.rect;
            if (out_index) *out_index = i;
            return true;
        }
    }
    return false;
}

int main(void) {
    UIM_ComponentManager *m = NULL;
    UIM_ComponentManagerConfig cfg;
    uim_PageId page = uim_PAGE_INVALID;
    uim_NodeId root = uim_NODE_INVALID, scroll = uim_NODE_INVALID;
    UIPageView *view = NULL;
    zcsr_paint_buffer *buf = NULL;
    zcsr_paint_target target;
    ZCSR_Rect clip, r1, r2;
    size_t i_low = 0u, i_high = 0u;

    setvbuf(stdout, NULL, _IONBF, 0);
    memset(&cfg, 0, sizeof(cfg));
    CHECK(uim_component_manager_create(&cfg, &m) == uim_OK);
    if (!m) return 1;
    CHECK(uim_page_create(m, "main", &page) == uim_OK);
    node(m, page, uim_NODE_INVALID, "root", uim_COMPONENT_PANEL,
         (uim_Rect){0.0f, 0.0f, 400.0f, 300.0f}, 0, &root);
    node(m, page, root, "scroll.main", uim_COMPONENT_SCROLL_VIEW,
         (uim_Rect){10.0f, 20.0f, 200.0f, 100.0f}, 0, &scroll);
    /* Insert high z first to prove traversal is z-sorted, not doc order. */
    node(m, page, scroll, "child.high", uim_COMPONENT_PANEL,
         (uim_Rect){0.0f, 60.0f, 50.0f, 30.0f}, 9, NULL);
    node(m, page, scroll, "child.low", uim_COMPONENT_PANEL,
         (uim_Rect){0.0f, 60.0f, 100.0f, 30.0f}, 1, NULL);
    node(m, page, scroll, "child.top", uim_COMPONENT_PANEL,
         (uim_Rect){0.0f, 0.0f, 100.0f, 20.0f}, 5, NULL);

    view = uipage_view_create();
    CHECK(view != NULL);
    if (!view) return 1;
    CHECK(uipage_view_set_dpi_scale(view, 1.0f));
    CHECK(uipage_view_build_paint(view, m, page, 0, 0, 400, 300, &buf, &target));

    /* Clip is the scroll view's own rect and does not move with scroll offset. */
    CHECK(find_clip_rect(buf, 10.0f, 20.0f, &clip));
    CHECK(fabsf(clip.width - 200.0f) < 0.01f && fabsf(clip.height - 100.0f) < 0.01f);
    /* z order: child.low (z=1) fills before child.high (z=9) at same origin.
     * Page-view rects are page-space local rects (templates author absolute
     * coordinates), so the children paint at (0,60) without parent offset. */
    CHECK(find_fill_at(buf, 0.0f, 60.0f, &r1, &i_low));
    /* find high by width 50 at same point (last matching fill). */
    {
        size_t i, n = zcsr_paint_command_count(buf);
        bool found_high = false;
        for (i = 0u; i < n; ++i) {
            zcsr_paint_command c;
            if (zcsr_paint_get_command(buf, i, &c) != ZCSR_OK) continue;
            if (c.type == ZCSR_PAINT_CMD_FILL_RECT &&
                fabsf(c.rect.x - 0.0f) < 0.01f && fabsf(c.rect.y - 60.0f) < 0.01f &&
                fabsf(c.rect.width - 50.0f) < 0.01f) {
                i_high = i;
                r2 = c.rect;
                found_high = true;
            }
        }
        CHECK(found_high);
        CHECK(i_low < i_high);
        CHECK(fabsf(r1.width - 100.0f) < 0.01f && fabsf(r2.width - 50.0f) < 0.01f);
    }

    /* Cache hit without changes; set_scroll invalidates and shifts subtree. */
    CHECK(uipage_view_build_paint(view, m, page, 0, 0, 400, 300, &buf, &target));
    CHECK(uipage_view_build_count(view) == 1u);
    CHECK(uipage_view_cache_hits(view) == 1u);
    CHECK(uipage_view_set_scroll(view, "scroll.main", 0.0f, 25.0f) == uim_OK);
    CHECK(uipage_view_build_paint(view, m, page, 0, 0, 400, 300, &buf, &target));
    CHECK(uipage_view_build_count(view) == 2u);
    /* child.low y: 60 - 25 = 35 (subtree translated, scroll node/clip stay). */
    CHECK(find_fill_at(buf, 0.0f, 35.0f, &r1, NULL));
    CHECK(fabsf(r1.width - 100.0f) < 0.01f);
    /* clip still at 10,20. */
    CHECK(find_clip_rect(buf, 10.0f, 20.0f, &clip));
    CHECK(fabsf(clip.height - 100.0f) < 0.01f);

    /* clear_scroll invalidates again and restores original child position. */
    CHECK(uipage_view_clear_scroll(view) == uim_OK);
    CHECK(uipage_view_build_paint(view, m, page, 0, 0, 400, 300, &buf, &target));
    CHECK(uipage_view_build_count(view) == 3u);
    CHECK(find_fill_at(buf, 0.0f, 60.0f, &r1, NULL));

    /* Geometry mutation inside the document invalidates the cache too. */
    {
        uim_NodeId low = uim_NODE_INVALID;
        CHECK(uim_node_find_stable_key(m, page, "child.low", &low) == uim_OK);
        CHECK(uim_node_set_rect(m, low, (uim_Rect){0.0f, 65.0f, 100.0f, 30.0f}) == uim_OK);
        CHECK(uipage_view_build_paint(view, m, page, 0, 0, 400, 300, &buf, &target));
        CHECK(uipage_view_build_count(view) == 4u);
        CHECK(find_fill_at(buf, 0.0f, 65.0f, &r1, NULL));
    }

    uipage_view_destroy(view);
    uim_component_manager_destroy(m);
    if (failures == 0) {
        printf("OK: page scroll table, z-order traversal, cache invalidation\n");
        return 0;
    }
    printf("page_scroll: %d check(s) failed\n", failures);
    return 1;
}
