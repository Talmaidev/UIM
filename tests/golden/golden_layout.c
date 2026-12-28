/* golden_layout.c — Layout Golden: settings v2 document layout snapshot.
 *
 * Decodes the settings v2 fixture, validates the Target/Semantic layer, then
 * mirrors the document nodes into a component manager and resolves the layout
 * at an explicit viewport. The anchor / constraint solve is checked against
 * the existing uim_page_resolve_layout path: the full-viewport panel tracks the
 * viewport, constrained-disabled children keep their local rects, repeated
 * solves are deterministic, and the formal document revision is never advanced
 * by validation, a preview solve, or an encode round-trip.
 *
 * Layout Golden：settings v2 文档布局快照。解码 fixture、校验 Target/Semantic 层，
 * 再把文档节点镜像进组件管理器并在显式视口下解算布局。锚点/约束解算走现有
 * uim_page_resolve_layout 路径：全视口面板跟随视口，禁用约束的子节点保留本地矩形；
 * 重复解算确定；校验、预览解算与编码往返都不推进正式文档 revision。
 */
#include "golden_helpers.h"

#include "uim_layout_document.h"
#include "uim_component_manager.h"
#include "uim_component_registry.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures;

#define CHECK(cond) do { \
    if (!(cond)) { printf("FAIL %d: %s\n", __LINE__, #cond); g_failures++; } \
} while (0)

typedef struct layout_snapshot {
    char key[64];
    uim_Rect rect;
} layout_snapshot;

static void check_rect(const layout_snapshot *snap, const char *key,
                       float x, float y, float w, float h) {
    if (!snap) { printf("FAIL rect missing: %s\n", key); g_failures++; return; }
    if (snap->rect.x != x || snap->rect.y != y ||
        snap->rect.width != w || snap->rect.height != h) {
        printf("FAIL rect %s:=(%.2f, %.2f, %.2f, %.2f) expected (%.2f, %.2f, %.2f, %.2f)\n",
               key, snap->rect.x, snap->rect.y, snap->rect.width, snap->rect.height,
               (double)x, (double)y, (double)w, (double)h);
        g_failures++;
    }
}

static bool g_action_exists(void *ctx, const char *action_binding) {
    (void)ctx;
    return strcmp(action_binding, "setting.video.dpi_multiplier") == 0;
}

static bool g_component_supported(void *ctx, const char *component_type) {
    static const char *supported[] = {
        "container", "label", "numeric_field", "slider", "stepper", "button"
    };
    size_t i;
    (void)ctx;
    for (i = 0u; i < sizeof(supported) / sizeof(supported[0]); ++i) {
        if (strcmp(component_type, supported[i]) == 0) return true;
    }
    return false;
}

static uim_ComponentId g_type_id(const char *type) {
    if (strcmp(type, "label") == 0) return uim_COMPONENT_LABEL;
    if (strcmp(type, "slider") == 0) return uim_COMPONENT_SLIDER;
    if (strcmp(type, "button") == 0) return uim_COMPONENT_BUTTON;
    if (strcmp(type, "container") == 0) return uim_COMPONENT_PANEL;
    return 0u;
}

static bool read_whole_file(const char *path, char **out, size_t *out_size) {
    FILE *f = fopen(path, "rb");
    long length;
    char *data;
    if (!f) return false;
    if (fseek(f, 0, SEEK_END) != 0 || (length = ftell(f)) < 0 ||
        fseek(f, 0, SEEK_SET) != 0) { fclose(f); return false; }
    data = (char *)malloc((size_t)length + 1u);
    if (!data) { fclose(f); return false; }
    if (length > 0 && fread(data, 1u, (size_t)length, f) != (size_t)length) {
        free(data); fclose(f); return false;
    }
    fclose(f);
    data[length] = '\0';
    *out = data;
    *out_size = (size_t)length;
    return true;
}

static bool resolve_fixture(char *out, size_t cap, const char *name) {
    const char *env = getenv("UIM_SETTINGS_V2_FIXTURE_DIR");
    const char *rel[] = {
        "tests/fixtures/settings_v2",
        "../tests/fixtures/settings_v2",
        "../../tests/fixtures/settings_v2",
        "../../../tests/fixtures/settings_v2",
        "../../../../tests/fixtures/settings_v2",
        NULL
    };
    size_t i;
    if (env && env[0] != '\0') {
        snprintf(out, cap, "%s/%s", env, name);
        if (fopen(out, "rb") != NULL) { fclose(fopen(out, "rb")); return true; }
    }
    for (i = 0u; rel[i] != NULL; ++i) {
        snprintf(out, cap, "%s/%s", rel[i], name);
        if (fopen(out, "rb") != NULL) { fclose(fopen(out, "rb")); return true; }
    }
    snprintf(out, cap, "C:/Users/user/Documents/GitHub/UIM/tests/fixtures/settings_v2/%s",
             name);
    return fopen(out, "rb") != NULL;
}

static uim_Result mirror_to_manager(const uim_LayoutDocument *doc,
                                   UIM_ComponentManager **out_manager) {
    UIM_ComponentManager *manager = NULL;
    UIM_ComponentManagerConfig cfg;
    uim_PageId page;
    size_t i;
    uim_Result rc;

    memset(&cfg, 0, sizeof(cfg));
    cfg.initial_page_capacity = 4u;
    cfg.initial_node_capacity = 16u;
    rc = uim_component_manager_create(&cfg, &manager);
    if (rc != uim_OK) return rc;

    rc = uim_page_create(manager, "settings", &page);
    if (rc != uim_OK) { uim_component_manager_destroy(manager); return rc; }

    for (i = 0u; i < uim_layout_document_node_count(doc); ++i) {
        uim_LayoutDocumentNode node;
        uim_NodeDesc desc;
        uim_NodeId parent_id = 0u;
        uim_NodeId node_id;
        if (uim_layout_document_get_node(doc, i, &node) != uim_OK) {
            uim_component_manager_destroy(manager);
            return uim_ERR_STATE;
        }
        if (node.parent_id[0] != '\0') {
            if (uim_node_find_stable_key(manager, page, node.parent_id,
                                         &parent_id) != uim_OK) {
                uim_component_manager_destroy(manager);
                return uim_ERR_NOT_FOUND;
            }
        }
        memset(&desc, 0, sizeof(desc));
        desc.stable_key = node.node_id;
        desc.page_id = page;
        desc.parent_id = parent_id;
        desc.component_id = g_type_id(node.component_type);
        desc.local_rect = node.local_rect;
        desc.layout = node.constraints;
        desc.visible = node.visible;
        desc.enabled = true;
        desc.z_order = node.z_order;
        desc.child_order = node.child_order;
        desc.space = uim_SPACE_2D;
        rc = uim_node_create(manager, &desc, &node_id);
        if (rc != uim_OK) {
            uim_component_manager_destroy(manager);
            return rc;
        }
    }
    *out_manager = manager;
    return uim_OK;
}

static uim_Result snapshot(const UIM_ComponentManager *manager, uim_PageId page,
                          layout_snapshot *out, size_t cap, size_t *out_count) {
    size_t i, count;
    uim_Result rc;
    memset(out, 0, cap * sizeof(out[0]));
    rc = uim_page_get_node_count(manager, page, &count);
    if (rc != uim_OK) return rc;
    if (count > cap) return uim_ERR_RANGE;
    for (i = 0u; i < count; ++i) {
        uim_NodeInfo info;
        rc = uim_page_get_node_at(manager, page, i, &info);
        if (rc != uim_OK) return rc;
        snprintf(out[i].key, sizeof(out[i].key), "%s", info.stable_key ? info.stable_key : "");
        out[i].rect = info.local_rect;
    }
    *out_count = count;
    return uim_OK;
}

static bool snapshots_equal(const layout_snapshot *a, size_t n,
                           const layout_snapshot *b, size_t m) {
    size_t i;
    if (n != m) return false;
    for (i = 0u; i < n; ++i) {
        if (strcmp(a[i].key, b[i].key) != 0) return false;
        if (a[i].rect.x != b[i].rect.x || a[i].rect.y != b[i].rect.y ||
            a[i].rect.width != b[i].rect.width || a[i].rect.height != b[i].rect.height)
            return false;
    }
    return true;
}

static const layout_snapshot *find_snapshot(const layout_snapshot *snap, size_t n,
                                           const char *key) {
    size_t i;
    for (i = 0u; i < n; ++i) {
        if (strcmp(snap[i].key, key) == 0) return &snap[i];
    }
    return NULL;
}

int golden_layout_run(void) {
    char path[1024];
    char *bytes = NULL;
    size_t bytes_size = 0u;
    uim_LayoutDocument *doc = NULL;
    uim_LayoutDiag diags[16];
    size_t diag_count = 0u;
    uim_LayoutReport report;
    uim_LayoutCallbacks cb;
    UIM_ComponentManager *manager = NULL;
    uim_PageId page;
    layout_snapshot snap_a[16], snap_b[16], snap_c[16];
    size_t count_a = 0u, count_b = 0u, count_c = 0u;
    const layout_snapshot *panel, *row;
    uim_Result rc;
    unsigned char *section = NULL;
    size_t section_size = 0u;
    uim_LayoutDocument *reloaded = NULL;

    if (!resolve_fixture(path, sizeof(path), "settings_v2.uirj") ||
        !read_whole_file(path, &bytes, &bytes_size)) {
        printf("SKIP settings v2 layout: fixture unreachable\n");
        return 0;
    }

    if (uim_layout_document_decode_uirj_text(
            (const unsigned char *)bytes, bytes_size, &doc,
            diags, 16u, &diag_count, &report) != uim_OK) {
        printf("FAIL settings v2 layout: fixture decode failed\n");
        free(bytes);
        return 1;
    }
    free(bytes);

    cb.action_exists = g_action_exists;
    cb.component_supported = g_component_supported;
    cb.ctx = NULL;
    CHECK(uim_layout_document_validate(doc, &cb, diags, 16u, &diag_count, &report)
          == uim_OK);
    CHECK(report.status == UIM_LAYOUT_NORMAL);
    CHECK(report.error_count == 0u);
    CHECK(uim_layout_document_layout_revision(doc) == 7u);

    rc = mirror_to_manager(doc, &manager);
    CHECK(rc == uim_OK);
    if (rc != uim_OK) {
        uim_layout_document_destroy(doc);
        return 1;
    }
    CHECK(uim_page_find(manager, "settings", &page) == uim_OK);

    /* Viewport 1200x680: solve twice, snapshots must match (determinism). */
    CHECK(uim_page_resolve_layout(manager, page, 1200.0f, 680.0f) == uim_OK);
    rc = snapshot(manager, page, snap_a, 16u, &count_a);
    CHECK(rc == uim_OK);
    if (rc != uim_OK) { g_failures++; goto done; }
    CHECK(uim_page_resolve_layout(manager, page, 1200.0f, 680.0f) == uim_OK);
    CHECK(snapshot(manager, page, snap_b, 16u, &count_b) == uim_OK);
    CHECK(snapshots_equal(snap_a, count_a, snap_b, count_b));

    panel = find_snapshot(snap_a, 16u, "settings.page");
    row = find_snapshot(snap_a, 16u, "video.dpi.sensitivity.row");
    CHECK(panel != NULL);
    CHECK(row != NULL);
    check_rect(panel, "settings.page", 0.0f, 0.0f, 1200.0f, 680.0f);
    check_rect(row, "video.dpi.sensitivity.row", 20.0f, 120.0f, 1160.0f, 32.0f);

    /* Different viewport: the anchored panel tracks it; the row keeps local rect. */
    CHECK(uim_page_resolve_layout(manager, page, 1000.0f, 600.0f) == uim_OK);
    CHECK(snapshot(manager, page, snap_c, 16u, &count_c) == uim_OK);
    panel = find_snapshot(snap_c, 16u, "settings.page");
    row = find_snapshot(snap_c, 16u, "video.dpi.sensitivity.row");
    CHECK(panel != NULL);
    CHECK(row != NULL);
    check_rect(panel, "settings.page", 0.0f, 0.0f, 1000.0f, 600.0f);
    check_rect(row, "video.dpi.sensitivity.row", 20.0f, 120.0f, 1160.0f, 32.0f);

    /* Validation / preview solve do not advance the formal revision. 校验与预览
     * 解算不推进正式 revision。 */
    CHECK(uim_layout_document_validate(doc, &cb, diags, 16u, &diag_count, &report)
          == uim_OK);
    CHECK(uim_layout_document_layout_revision(doc) == 7u);

    /* Encode round-trip preserves the revision. 编码往返保留 revision。 */
    CHECK(uim_layout_document_encode_section(doc, &section, &section_size) == uim_OK);
    if (section) {
        CHECK(uim_layout_document_decode_uirj_text(
                  section, section_size, &reloaded, diags, 16u, &diag_count,
                  &report) == uim_OK);
        if (reloaded) {
            CHECK(uim_layout_document_layout_revision(reloaded) == 7u);
            uim_layout_document_destroy(reloaded);
        }
        free(section);
    }

done:
    uim_component_manager_destroy(manager);
    uim_layout_document_destroy(doc);

    if (g_failures == 0) printf("settings v2 layout: PASS\n");
    return g_failures == 0 ? 0 : 1;
}
