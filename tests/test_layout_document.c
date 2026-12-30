/* Contract test for the UIM layout document module.
 * 布局文档模块契约测试：模型、校验、UIRJ 节往返、未知字段透传、写盘事务、
 * 旧 settings_layout.txt 迁移、Fallback 分类。 */
#include "uim_project.h"
#include "uim_component_registry.h"
#include "uim_layout_document.h"
#include "uim_component_manager.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEST_DIAG_CAP 32u

static int g_failures = 0;

#define CHECK(cond, code) do { \
    if (!(cond)) { fprintf(stderr, "FAIL %d (line %d)\n", (code), __LINE__); ++g_failures; } \
} while (0)

static bool g_action_exists = true;
static bool g_component_supported = true;
static bool g_resource_available = true;

static bool cb_action_exists(void *ctx, const char *action) {
    (void)ctx; (void)action; return g_action_exists;
}
static bool cb_component_supported(void *ctx, const char *type) {
    (void)ctx; (void)type; return g_component_supported;
}
static bool cb_resource_available(void *ctx, const char *res) {
    (void)ctx; (void)res; return g_resource_available;
}

static uim_LayoutCallbacks callbacks(void) {
    uim_LayoutCallbacks cb;
    cb.action_exists = cb_action_exists;
    cb.component_supported = cb_component_supported;
    cb.resource_available = cb_resource_available;
    cb.ctx = NULL;
    return cb;
}

static void layout_node_clear_local(uim_LayoutDocumentNode *node) {
    size_t i;
    memset(node, 0, sizeof(*node));
    for (i = 0u; i < UIM_LAYOUT_MAX_META; ++i) {
        node->meta[i].key[0] = '\0';
        node->meta[i].value[0] = '\0';
    }
}

static void set_local(char *dst, size_t cap, const char *src) {
    snprintf(dst, cap, "%s", src ? src : "");
}

static uim_LayoutDocumentNode sample_node(const char *node_id, const char *parent,
                                  const char *type, const char *action) {
    uim_LayoutDocumentNode node;
    layout_node_clear_local(&node);
    set_local(node.node_id, sizeof(node.node_id), node_id);
    set_local(node.page_id, sizeof(node.page_id), "settings");
    set_local(node.parent_id, sizeof(node.parent_id), parent);
    set_local(node.component_type, sizeof(node.component_type), type);
    set_local(node.style_tokens, sizeof(node.style_tokens), "row");
    set_local(node.action_binding, sizeof(node.action_binding), action);
    node.local_rect = (uim_Rect){ 20.0f, 60.0f, 260.0f, 32.0f };
    node.visible = true;
    node.z_order = 0;
    node.child_order = 0u;
    node.meta[0] = (uim_LayoutMetaEntry){ "min", "0.05" };
    node.meta[1] = (uim_LayoutMetaEntry){ "max", "2.0" };
    node.meta[2] = (uim_LayoutMetaEntry){ "step", "0.05" };
    node.meta_count = 3u;
    return node;
}

static bool read_file(const char *path, char **out, size_t *out_size) {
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

static bool path_exists(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

#ifndef UIM_LAYOUT_FIXTURE_DIR
#define UIM_LAYOUT_FIXTURE_DIR ""
#endif

/* Resolve a fixture: compile macro -> env var -> relative working-directory
 * candidates. No machine-specific absolute fallback. 编译宏 → 环境变量 → 相对
 * 候选；不含本机绝对路径兜底。 */
static bool resolve_fixture(char *out, size_t cap, const char *name) {
    const char *env = getenv("UIM_LAYOUT_FIXTURE_DIR");
    const char *rel[] = {
        "tests/fixtures/layout_document",
        "../tests/fixtures/layout_document",
        "../../tests/fixtures/layout_document",
        "../../../tests/fixtures/layout_document",
        NULL
    };
    size_t i;
    if (UIM_LAYOUT_FIXTURE_DIR[0] != '\0') {
        snprintf(out, cap, "%s/%s", UIM_LAYOUT_FIXTURE_DIR, name);
        if (path_exists(out)) return true;
    }
    if (env && env[0] != '\0') {
        snprintf(out, cap, "%s/%s", env, name);
        if (path_exists(out)) return true;
    }
    for (i = 0u; rel[i] != NULL; ++i) {
        snprintf(out, cap, "%s/%s", rel[i], name);
        if (path_exists(out)) return true;
    }
    return false;
}

/* ---- Basic model / 基础模型 -------------------------------------------- */
static int test_basic_model(void) {
    uim_LayoutDocument *doc = uim_layout_document_create();
    uim_LayoutDocumentNode node;
    size_t idx = 0u;
    uim_LayoutCallbacks cb = callbacks();

    CHECK(doc != NULL, 101);
    if (!doc) return 1;
    CHECK(uim_layout_document_schema_version(doc) == UIM_LAYOUT_SCHEMA_VERSION, 102);
    CHECK(uim_layout_document_layout_revision(doc) == 0u, 103);
    CHECK(uim_layout_document_document_id(doc)[0] == '\0', 104);
    CHECK(uim_layout_document_node_count(doc) == 0u, 105);
    CHECK(uim_layout_document_page_count(doc) == 0u, 106);

    CHECK(uim_layout_document_set_layout_revision(doc, 42u) == uim_OK, 107);
    CHECK(uim_layout_document_layout_revision(doc) == 42u, 108);
    CHECK(uim_layout_document_set_document_id(doc, "demo-doc") == uim_OK, 109);
    CHECK(strcmp(uim_layout_document_document_id(doc), "demo-doc") == 0, 110);
    CHECK(uim_layout_document_add_page(doc, "settings") == uim_OK, 111);
    CHECK(uim_layout_document_add_page(doc, "settings") == uim_ERR_EXISTS, 112);

    node = sample_node("video.dpi.sensitivity", "", "slider", "setting.video.dpi_multiplier");
    CHECK(uim_layout_document_add_node(doc, &node, &idx) == uim_OK, 113);
    CHECK(idx == 0u, 114);
    CHECK(uim_layout_document_node_count(doc) == 1u, 115);
    CHECK(uim_layout_document_find_node(doc, "video.dpi.sensitivity", &idx) == uim_OK, 116);
    {
        uim_LayoutDocumentNode back;
        CHECK(uim_layout_document_get_node(doc, 0u, &back) == uim_OK, 117);
        CHECK(strcmp(back.component_type, "slider") == 0, 118);
        CHECK(back.meta_count == 3u, 119);
        CHECK(strcmp(back.meta[2].key, "step") == 0, 120);
    }
    node.parent_id[0] = '\0';
    CHECK(uim_layout_document_update_node(doc, "video.dpi.sensitivity", &node) == uim_OK, 121);
    CHECK(uim_layout_document_remove_node(doc, "video.dpi.sensitivity") == uim_OK, 122);
    CHECK(uim_layout_document_node_count(doc) == 0u, 123);
    CHECK(uim_layout_document_remove_node(doc, "nope") == uim_ERR_NOT_FOUND, 124);

    {
        uim_LayoutDiag diags[TEST_DIAG_CAP];
        size_t diag_count = 0u;
        uim_LayoutReport report;
        CHECK(uim_layout_document_validate(doc, &cb, diags, TEST_DIAG_CAP, &diag_count, &report) == uim_OK, 125);
        CHECK(report.status == UIM_LAYOUT_NORMAL, 126);
        CHECK(report.error_count == 0u && report.warning_count == 0u, 127);
    }

    uim_layout_document_destroy(doc);
    return 0;
}

/* ---- Legacy text read-time migration / 旧档读时迁移 --------------------- */
static const char LEGACY_TEXT[] =
    "UIRJ 3\n"
    "name \"demo\"\n"
    "entry \"settings\"\n"
    "page 1 \"settings\"\n"
    "node \"root\" \"\" 1 10 20 300 200 0 0 0 0 0 0 1 1 1 1 1 0 0 0 0 0 1 1 0 0 0 - 0\n";

static int test_legacy_read_migration(void) {
    uim_LayoutDocument *doc = NULL;
    uim_LayoutDiag diags[TEST_DIAG_CAP];
    size_t diag_count = 0u;
    uim_LayoutReport report;
    unsigned char *section = NULL;
    size_t section_size = 0u;

    CHECK(uim_layout_document_decode_uirj_text((const unsigned char *)LEGACY_TEXT,
                                              strlen(LEGACY_TEXT), &doc, diags, TEST_DIAG_CAP,
                                              &diag_count, &report) == uim_OK, 201);
    CHECK(doc != NULL, 202);
    if (!doc) return 1;
    /* Legacy file without a layout section migrates in memory: revision 0, empty nodes.
     * 旧档无布局节：内存迁移，revision 0，节点为空。 */
    CHECK(uim_layout_document_layout_revision(doc) == 0u, 203);
    CHECK(uim_layout_document_node_count(doc) == 0u, 204);
    CHECK(uim_layout_document_document_id(doc)[0] == '\0', 205);
    CHECK(report.status == UIM_LAYOUT_NORMAL, 206);

    CHECK(uim_layout_document_encode_section(doc, &section, &section_size) == uim_OK, 207);
    CHECK(section != NULL && section_size > 0u, 208);
    free(section);
    uim_layout_document_destroy(doc);
    return 0;
}

/* ---- Section round-trip over file / 文件往返 ---------------------------- */
static int test_file_roundtrip(void) {
    const char *path = "uim_layout_roundtrip.tmp";
    uim_LayoutDocument *doc = NULL;
    uim_LayoutDocument *loaded = NULL;
    uim_LayoutCallbacks cb = callbacks();
    uim_LayoutDocumentNode node;
    uim_LayoutDiag diags[TEST_DIAG_CAP];
    size_t diag_count = 0u;
    uim_LayoutReport report;
    size_t idx;

    doc = uim_layout_document_create();
    CHECK(doc != NULL, 301);
    uim_layout_document_set_layout_revision(doc, 42u);
    uim_layout_document_set_document_id(doc, "demo-doc");
    uim_layout_document_add_page(doc, "settings");
    CHECK(uim_layout_document_set_page_name(doc, "settings", "Settings Display") == uim_OK, 3001);
    {
        uim_LayoutDocumentGuide guides[2];
        guides[0].vertical = true; guides[0].position = 120.5f;
        guides[1].vertical = false; guides[1].position = -40.25f;
        CHECK(uim_layout_document_set_guides(doc, guides, 2u) == uim_OK, 3011);
    }
    node = sample_node("video.dpi.sensitivity", "", "slider", "setting.video.dpi_multiplier");
    node.locked = true;
    CHECK(uim_layout_document_add_node(doc, &node, &idx) == uim_OK, 302);

    CHECK(uim_layout_document_save_to_uirj_file(doc, path, &cb, diags, TEST_DIAG_CAP,
                                                &diag_count, &report) == uim_OK, 303);
    CHECK(report.status == UIM_LAYOUT_NORMAL, 304);
    uim_layout_document_destroy(doc);

    CHECK(uim_layout_document_load_from_uirj_file(path, &loaded, diags, TEST_DIAG_CAP,
                                                  &diag_count, &report) == uim_OK, 305);
    CHECK(loaded != NULL, 306);
    if (!loaded) return 1;
    CHECK(uim_layout_document_layout_revision(loaded) == 42u, 307);
    CHECK(strcmp(uim_layout_document_document_id(loaded), "demo-doc") == 0, 308);
    CHECK(uim_layout_document_page_count(loaded) == 1u, 309);
    CHECK(strcmp(uim_layout_document_get_page_name(loaded, "settings"), "Settings Display") == 0, 3091);
    CHECK(uim_layout_document_node_count(loaded) == 1u, 310);
    CHECK(uim_layout_document_guide_count(loaded) == 2u, 3101);
    {
        uim_LayoutDocumentGuide gb;
        CHECK(uim_layout_document_get_guide(loaded, 0u, &gb) == uim_OK, 3102);
        CHECK(gb.vertical && gb.position == 120.5f, 3103);
        CHECK(uim_layout_document_get_guide(loaded, 1u, &gb) == uim_OK, 3104);
        CHECK(!gb.vertical && gb.position == -40.25f, 3105);
    }
    {
        uim_LayoutDocumentNode back;
        CHECK(uim_layout_document_get_node(loaded, 0u, &back) == uim_OK, 311);
        CHECK(strcmp(back.node_id, "video.dpi.sensitivity") == 0, 312);
        CHECK(strcmp(back.component_type, "slider") == 0, 313);
        CHECK(strcmp(back.action_binding, "setting.video.dpi_multiplier") == 0, 314);
        CHECK(back.locked, 3141);
        CHECK(back.meta_count == 3u, 315);
        CHECK(strcmp(back.meta[0].value, "0.05") == 0, 316);
    }
    uim_layout_document_destroy(loaded);
    remove(path);
    remove("uim_layout_roundtrip.tmp.bak");
    remove("uim_layout_roundtrip.tmp.journal");
    return 0;
}

/* ---- Unknown field passthrough / 未知字段透传 ---------------------------- */
static const char UNKNOWN_TEXT[] =
    "UIRJ 3\n"
    "name \"passthrough\"\n"
    "legacy_unknown_body \"retain me\"\n"
    "layout begin\n"
    "layout schema 1\n"
    "layout revision 3\n"
    "layout document_id \"passthrough-doc\"\n"
    "layout page \"settings\"\n"
    "layout unknown_layout_field \"keep-me\"\n"
    "lnode \"video.refresh_rate\" \"settings\" \"\" \"dropdown\" \"row video\" visible 1 z 0 child 0 action \"setting.video.refresh_rate\" rect 20 60 260 32 anchors 0 0 0 1 1 0 0 0 0 meta \"options=30;60;120\"\n"
    "layout unknown_tail \"also keep\"\n"
    "layout end\n";

static int test_unknown_passthrough(void) {
    const char *path = "uim_layout_passthrough.tmp";
    uim_LayoutDocument *doc = NULL;
    uim_LayoutDiag diags[TEST_DIAG_CAP];
    size_t diag_count = 0u;
    uim_LayoutReport report;
    uim_LayoutCallbacks cb = callbacks();
    char *serialized = NULL;
    size_t serialized_size = 0u;

    CHECK(uim_layout_document_decode_uirj_text((const unsigned char *)UNKNOWN_TEXT,
                                                strlen(UNKNOWN_TEXT), &doc, diags, TEST_DIAG_CAP,
                                                &diag_count, &report) == uim_OK, 401);
    CHECK(doc != NULL, 402);
    if (!doc) return 1;
    CHECK(uim_layout_document_node_count(doc) == 1u, 403);

    CHECK(uim_layout_document_save_to_uirj_file(doc, path, &cb, diags, TEST_DIAG_CAP,
                                                &diag_count, &report) == uim_OK, 404);
    uim_layout_document_destroy(doc);

    CHECK(read_file(path, &serialized, &serialized_size), 405);
    CHECK(serialized != NULL, 406);
    /* Unknown body line and unknown section lines both survive the round trip.
     * 未知主体行与未知布局行均在写回后保留。 */
    CHECK(strstr(serialized, "legacy_unknown_body") != NULL, 407);
    CHECK(strstr(serialized, "retain me") != NULL, 408);
    CHECK(strstr(serialized, "unknown_layout_field") != NULL, 409);
    CHECK(strstr(serialized, "unknown_tail") != NULL, 410);
    CHECK(strstr(serialized, "also keep") != NULL, 411);
    free(serialized);
    remove(path);
    remove("uim_layout_passthrough.tmp.bak");
    remove("uim_layout_passthrough.tmp.journal");
    return 0;
}

/* ---- Validation matrix / 校验矩阵 -------------------------------------- */
static int validate_count(uim_LayoutDocument *doc, const uim_LayoutCallbacks *cb,
                           uim_LayoutDiag *diags, uim_LayoutReport *report) {
    size_t count = 0u;
    return uim_layout_document_validate(doc, cb, diags, TEST_DIAG_CAP, &count, report) == uim_OK
               ? (int)count : -1;
}

static bool diag_has(const uim_LayoutDiag *diags, size_t count, uint32_t code) {
    size_t i;
    for (i = 0u; i < count; ++i) if (diags[i].code == code) return true;
    return false;
}

static int test_validation_matrix(void) {
    uim_LayoutDocument *doc;
    uim_LayoutDiag diags[TEST_DIAG_CAP];
    uim_LayoutReport report;
    uim_LayoutCallbacks cb = callbacks();
    uim_LayoutDocumentNode node;
    int count;

    /* Duplicate node id (detected at decode/parse). 重复稳定节点 ID。 */
    {
        static const char DUP_TEXT[] =
            "UIRJ 3\n"
            "layout begin\n"
            "layout schema 1\nlayout revision 0\nlayout document_id \"d\"\nlayout page \"settings\"\n"
            "lnode \"dup.one\" \"settings\" \"\" \"slider\" \"\" visible 1 z 0 child 0 action \"\" rect 0 0 100 20 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
            "lnode \"dup.one\" \"settings\" \"\" \"slider\" \"\" visible 1 z 0 child 0 action \"\" rect 0 0 100 20 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
            "layout end\n";
    uim_LayoutDocument *dup = NULL;
    size_t dup_count = 0u;
    CHECK(uim_layout_document_decode_uirj_text((const unsigned char *)DUP_TEXT, strlen(DUP_TEXT),
                                              &dup, diags, TEST_DIAG_CAP, &dup_count, &report) == uim_OK, 501);
    CHECK(dup != NULL, 502);
    CHECK(report.status == UIM_LAYOUT_FAILED, 503);
    CHECK(report.error_count >= 1u, 504);
    CHECK(diag_has(diags, dup_count, UIM_DIAG_LSEM_DUP_NODE), 505);
    uim_layout_document_destroy(dup);
    }

    /* Dangling parent. */
    doc = uim_layout_document_create();
    uim_layout_document_add_page(doc, "settings");
    node = sample_node("orphan.child", "missing.parent", "slider", "");
    uim_layout_document_add_node(doc, &node, NULL);
    count = validate_count(doc, &cb, diags, &report);
    CHECK(report.status == UIM_LAYOUT_FAILED, 505);
    CHECK(diag_has(diags, (size_t)count, UIM_DIAG_LSEM_DANGLING_PARENT), 506);
    uim_layout_document_destroy(doc);

    /* Dangling page. */
    doc = uim_layout_document_create();
    uim_layout_document_add_page(doc, "settings");
    node = sample_node("wrong.page", "", "slider", "");
    set_local(node.page_id, sizeof(node.page_id), "other.page");
    uim_layout_document_add_node(doc, &node, NULL);
    count = validate_count(doc, &cb, diags, &report);
    CHECK(report.status == UIM_LAYOUT_FAILED, 507);
    CHECK(diag_has(diags, (size_t)count, UIM_DIAG_LSEM_DANGLING_PAGE), 508);
    uim_layout_document_destroy(doc);

    /* Cycle. */
    doc = uim_layout_document_create();
    uim_layout_document_add_page(doc, "settings");
    node = sample_node("cycle.a", "cycle.b", "slider", "");
    uim_layout_document_add_node(doc, &node, NULL);
    node = sample_node("cycle.b", "cycle.a", "slider", "");
    uim_layout_document_add_node(doc, &node, NULL);
    count = validate_count(doc, &cb, diags, &report);
    CHECK(report.status == UIM_LAYOUT_FAILED, 509);
    CHECK(diag_has(diags, (size_t)count, UIM_DIAG_LSEM_PARENT_CYCLE), 510);
    uim_layout_document_destroy(doc);

    /* Bad range. */
    doc = uim_layout_document_create();
    uim_layout_document_add_page(doc, "settings");
    node = sample_node("bad.range", "", "slider", "");
    node.meta[0] = (uim_LayoutMetaEntry){ "min", "2" };
    node.meta[1] = (uim_LayoutMetaEntry){ "max", "1" };
    node.meta_count = 2u;
    uim_layout_document_add_node(doc, &node, NULL);
    count = validate_count(doc, &cb, diags, &report);
    CHECK(diag_has(diags, (size_t)count, UIM_DIAG_LSEM_BAD_RANGE), 511);
    uim_layout_document_destroy(doc);

    /* Bad step. */
    doc = uim_layout_document_create();
    uim_layout_document_add_page(doc, "settings");
    node = sample_node("bad.step", "", "slider", "");
    node.meta[0] = (uim_LayoutMetaEntry){ "step", "0" };
    node.meta_count = 1u;
    uim_layout_document_add_node(doc, &node, NULL);
    count = validate_count(doc, &cb, diags, &report);
    CHECK(diag_has(diags, (size_t)count, UIM_DIAG_LSEM_BAD_STEP), 512);
    uim_layout_document_destroy(doc);

    /* Action unregistered -> Semantic ERROR; registered -> OK. */
    doc = uim_layout_document_create();
    uim_layout_document_add_page(doc, "settings");
    uim_layout_document_set_document_id(doc, "action-doc");
    node = sample_node("action.node", "", "slider", "setting.video.dpi_multiplier");
    uim_layout_document_add_node(doc, &node, NULL);
    g_action_exists = false;
    count = validate_count(doc, &cb, diags, &report);
    CHECK(report.status == UIM_LAYOUT_FAILED, 513);
    CHECK(diag_has(diags, (size_t)count, UIM_DIAG_LSEM_ACTION_UNREGISTERED), 514);
    g_action_exists = true;
    count = validate_count(doc, &cb, diags, &report);
    CHECK(report.status == UIM_LAYOUT_NORMAL, 515);
    uim_layout_document_destroy(doc);

    /* Target: unsupported component type. */
    doc = uim_layout_document_create();
    uim_layout_document_add_page(doc, "settings");
    node = sample_node("weird.type", "", "quantum_widget", "");
    uim_layout_document_add_node(doc, &node, NULL);
    g_component_supported = false;
    count = validate_count(doc, &cb, diags, &report);
    CHECK(report.status == UIM_LAYOUT_FAILED, 516);
    CHECK(diag_has(diags, (size_t)count, UIM_DIAG_LTARGET_COMPONENT_UNSUPPORTED), 517);
    g_component_supported = true;
    uim_layout_document_destroy(doc);

    return 0;
}

/* ---- Write transaction: failed validation keeps the original / 事务失败不覆盖 --- */
static int test_transaction_guard(void) {
    const char *path = "uim_layout_transaction.tmp";
    const char *original = "UIRJ 3\nname \"original\"\nentry \"settings\"\n";
    FILE *f = fopen(path, "wb");
    uim_LayoutDocument *doc = uim_layout_document_create();
    uim_LayoutDiag diags[TEST_DIAG_CAP];
    uim_LayoutReport report;
    uim_LayoutCallbacks cb = callbacks();
    uim_LayoutDocumentNode node;
    char *back = NULL;
    size_t back_size = 0u;
    char tmp_path[1024];

    if (!f) return 1;
    fwrite(original, 1, strlen(original), f);
    fclose(f);

    uim_layout_document_add_page(doc, "settings");
    node = sample_node("orphan.child", "missing.parent", "slider", "");
    uim_layout_document_add_node(doc, &node, NULL);

    CHECK(uim_layout_document_save_to_uirj_file(doc, path, &cb, diags, TEST_DIAG_CAP,
                                                NULL, &report) == uim_ERR_STATE, 601);
    CHECK(report.status == UIM_LAYOUT_FAILED, 602);
    CHECK(read_file(path, &back, &back_size), 603);
    CHECK(back != NULL && strcmp(back, original) == 0, 604);
    free(back);
    uim_layout_document_destroy(doc);

    /* .tmp must be cleaned up after a failed write. 失败后不留临时文件。 */
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);
    CHECK(!path_exists(tmp_path), 605);
    remove(path);
    remove("uim_layout_transaction.tmp.bak");
    remove("uim_layout_transaction.tmp.journal");
    return 0;
}

/* ---- Legacy settings_layout.txt migration / 旧覆盖文件迁移 ---------------- */
static const char SETTINGS_TEXT[] =
    "tab 0 10 20 200 32\n"
    "item 0 0 20 60 260 32\n"
    "item 0 1 20 100 260 32\n"
    "btn 0 300 600 120 32\n"
    "btn 1 430 600 120 32\n"
    "itemcolor 0 0 0.250 0.500 0.750\n"
    "btncolor 2 0.100 0.200 0.300\n"
    "frobnicate 9 9\n"
    "item 0 abc 1 1 1 1\n";

static int test_settings_migration(void) {
    uim_LayoutDocument *doc = uim_layout_document_create();
    uim_LayoutDiag diags[TEST_DIAG_CAP];
    size_t diag_count = 0u;
    uim_LayoutReport report;
    uim_LayoutDocumentNode node;
    size_t idx;

    CHECK(doc != NULL, 701);
    CHECK(uim_layout_document_migrate_settings_layout(SETTINGS_TEXT, strlen(SETTINGS_TEXT),
                                                      doc, diags, TEST_DIAG_CAP, &diag_count,
                                                      &report) == uim_OK, 702);
    CHECK(uim_layout_document_node_count(doc) == 5u, 703);
    CHECK(uim_layout_document_find_node(doc, "settings.tab.0", &idx) == uim_OK, 704);
    CHECK(uim_layout_document_find_node(doc, "settings.item.0.0", &idx) == uim_OK, 705);
    CHECK(uim_layout_document_find_node(doc, "settings.item.0.1", &idx) == uim_OK, 706);
    CHECK(uim_layout_document_find_node(doc, "settings.btn.0", &idx) == uim_OK, 707);
    CHECK(uim_layout_document_find_node(doc, "settings.btn.1", &idx) == uim_OK, 708);

    CHECK(uim_layout_document_find_node(doc, "settings.item.0.0", &idx) == uim_OK, 710);
    CHECK(uim_layout_document_get_node(doc, idx, &node) == uim_OK, 711);
    CHECK(strcmp(node.component_type, "container") == 0, 712);
    CHECK(node.meta_count == 3u, 713);
    CHECK(strcmp(node.meta[0].key, "legacy_color_r") == 0, 714);

    /* Dropped lines produce WARNING diagnostics carrying the original line number.
     * 丢弃条目输出带原行号的 WARNING。 */
    CHECK(report.warning_count >= 2u, 715);
    {
        bool warned_line = false;
        size_t i;
        for (i = 0u; i < diag_count; ++i) {
            if (diags[i].severity == UIM_DIAG_WARNING && diags[i].line == 8) warned_line = true;
        }
        CHECK(warned_line, 716);
    }
    uim_layout_document_destroy(doc);
    return 0;
}

/* ---- Syntax / Schema layer diagnostics / 语法与模式层诊断 ----------------- */
static int test_syntax_schema_diagnostics(void) {
    /* Unsupported schema version -> Schema ERROR. 版本不支持 → 模式层错误。 */
    {
        static const char T[] =
            "UIRJ 3\nlayout begin\nlayout schema 9\nlayout revision 0\n"
            "layout document_id \"s\"\nlayout page \"p\"\nlayout end\n";
        uim_LayoutDocument *doc = NULL;
        uim_LayoutDiag d[TEST_DIAG_CAP];
        uim_LayoutReport r;
        size_t n = 0u;
        CHECK(uim_layout_document_decode_uirj_text((const unsigned char *)T, strlen(T),
                &doc, d, TEST_DIAG_CAP, &n, &r) == uim_OK, 801);
        CHECK(doc != NULL, 802);
        CHECK(diag_has(d, n, UIM_DIAG_LSCHEMA_BAD_VERSION), 803);
        uim_layout_document_destroy(doc);
    }
    /* Malformed revision number -> Schema ERROR. 修订号非法 → 模式层错误。 */
    {
        static const char T[] =
            "UIRJ 3\nlayout begin\nlayout schema 1\nlayout revision abc\n"
            "layout document_id \"s\"\nlayout page \"p\"\nlayout end\n";
        uim_LayoutDocument *doc = NULL;
        uim_LayoutDiag d[TEST_DIAG_CAP];
        uim_LayoutReport r;
        size_t n = 0u;
        CHECK(uim_layout_document_decode_uirj_text((const unsigned char *)T, strlen(T),
                &doc, d, TEST_DIAG_CAP, &n, &r) == uim_OK, 804);
        CHECK(doc != NULL, 805);
        CHECK(diag_has(d, n, UIM_DIAG_LSCHEMA_BAD_TYPE), 806);
        uim_layout_document_destroy(doc);
    }
    /* Truncated node token line -> Syntax ERROR. 截断节点行 → 语法层错误。 */
    {
        static const char T[] =
            "UIRJ 3\nlayout begin\nlayout schema 1\nlayout revision 0\n"
            "layout document_id \"s\"\nlayout page \"p\"\n"
            "lnode \"x\" \"p\" \"\" \"slider\" \"\"\nlayout end\n";
        uim_LayoutDocument *doc = NULL;
        uim_LayoutDiag d[TEST_DIAG_CAP];
        uim_LayoutReport r;
        size_t n = 0u;
        CHECK(uim_layout_document_decode_uirj_text((const unsigned char *)T, strlen(T),
                &doc, d, TEST_DIAG_CAP, &n, &r) == uim_OK, 807);
        CHECK(doc != NULL, 808);
        CHECK(diag_has(d, n, UIM_DIAG_LSYNTAX_BAD_TOKEN), 809);
        uim_layout_document_destroy(doc);
    }
    return 0;
}

/* ---- Resource fallback / 资源缺失降级 ---------------------------------- */
static int test_resource_fallback(void) {
    uim_LayoutDocument *doc = uim_layout_document_create();
    uim_LayoutDiag d[TEST_DIAG_CAP];
    uim_LayoutReport r;
    size_t n = 0u;
    uim_LayoutDocumentNode node;
    uim_LayoutCallbacks cb = callbacks();
    CHECK(doc != NULL, 820);
    uim_layout_document_set_document_id(doc, "res-doc");
    uim_layout_document_add_page(doc, "settings");
    node = sample_node("res.node", "", "image", "");
    node.meta[0] = (uim_LayoutMetaEntry){ "resource_ref", "texture/logo.png" };
    node.meta_count = 1u;
    uim_layout_document_add_node(doc, &node, NULL);

    g_resource_available = false;
    CHECK(uim_layout_document_validate(doc, &cb, d, TEST_DIAG_CAP, &n, &r) == uim_OK, 821);
    CHECK(r.status == UIM_LAYOUT_FAILED, 822);
    CHECK(diag_has(d, n, UIM_DIAG_LTARGET_RESOURCE_MISSING), 823);
    CHECK(r.fallback == UIM_FALLBACK_RESOURCE, 824);
    g_resource_available = true;

    CHECK(uim_layout_document_validate(doc, &cb, d, TEST_DIAG_CAP, &n, &r) == uim_OK, 825);
    CHECK(r.status == UIM_LAYOUT_NORMAL, 826);
    uim_layout_document_destroy(doc);
    return 0;
}

/* ---- Unified in-memory project round-trip / 统一内存往返 ----------------- */
static int test_unified_project_io(void) {
    UIM_ComponentManagerConfig config = { 0 };
    UIM_ComponentManager *mgr = NULL, *mgr2 = NULL;
    uim_PageId page = uim_PAGE_INVALID;
    uim_NodeId n1 = uim_NODE_INVALID;
    uim_LayoutDocument *layout = NULL, *layout2 = NULL;
    unsigned char *data = NULL;
    size_t size = 0u;
    uim_LayoutDiag d[TEST_DIAG_CAP];
    uim_LayoutReport r;
    size_t n = 0u;
    uim_LayoutCallbacks cb = callbacks();
    uim_PageId out_page = uim_PAGE_INVALID;
    uim_NodeId out_root = uim_NODE_INVALID;
    char out_name[64] = { 0 };
    uim_Result res;

    res = uim_component_manager_create(&config, &mgr);
    CHECK(res == uim_OK, 901);
    res = uim_page_create(mgr, "settings", &page);
    CHECK(res == uim_OK, 902);
    {
        uim_NodeDesc desc = { 0 };
        desc.stable_key = "panel.a";
        desc.page_id = page;
        desc.component_id = uim_COMPONENT_LABEL;
        desc.local_rect = (uim_Rect){ 0.0f, 0.0f, 200.0f, 40.0f };
        desc.visible = true;
        desc.enabled = true;
        desc.style_token = "row.video";
        desc.action_binding = "setting.video.dpi_multiplier";
        res = uim_node_create(mgr, &desc, &n1);
        CHECK(res == uim_OK, 903);
    }

    /* Register a property and bind it to the node; the binding association must
     * survive the project text round-trip (the runtime handle is re-linked after
     * restore). */
    {
        uim_BindingDesc bd = {0};
        uim_BindingId bid = 0u;
        CHECK(uim_property_register(mgr, uim_PROPERTY_VALUE, uim_value_float(50.0)) == uim_OK, 930);
        bd.node_id = n1;
        bd.property_id = uim_PROPERTY_VALUE;
        bd.value_type = uim_VALUE_FLOAT64;
        bd.direction = uim_BIND_READ_WRITE;
        bd.initial_sync = uim_SYNC_INITIAL_ONLY;
        bd.state = uim_BINDING_ACTIVE;
        CHECK(uim_binding_create(mgr, &bd, &bid) == uim_OK, 931);
        CHECK(bid != 0u, 932);
    }

    layout = uim_layout_document_create();
    uim_layout_document_set_layout_revision(layout, 42u);
    uim_layout_document_set_document_id(layout, "unified-doc");
    uim_layout_document_add_page(layout, "settings");
    {
        uim_LayoutDocumentNode ln = sample_node("panel.a", "", "label", "");
        uim_layout_document_add_node(layout, &ln, NULL);
    }

    res = uir_project_serialize_ex(mgr, &page, 1u, "unified", layout, &data, &size);
    CHECK(res == uim_OK, 904);
    CHECK(data != NULL && size > 0u, 905);

    res = uir_project_deserialize_ex(data, size, &mgr2, &out_page, &out_root,
        out_name, sizeof(out_name), &layout2, &cb, d, TEST_DIAG_CAP, &n, &r);
    CHECK(res == uim_OK, 906);
    CHECK(mgr2 != NULL, 907);
    CHECK(layout2 != NULL, 908);
    /* Round-trip must stay clean: NORMAL with zero diagnostics. Body node lines
     * must not leak into the layout decoder. 往返必须 0 诊断、NORMAL；主体节点行
     * 不得进入 layout decoder。 */
    CHECK(r.status == UIM_LAYOUT_NORMAL, 922);
    CHECK(n == 0u, 923);
    CHECK(uim_layout_document_layout_revision(layout2) == 42u, 909);
    CHECK(strcmp(uim_layout_document_document_id(layout2), "unified-doc") == 0, 910);
    CHECK(uim_layout_document_node_count(layout2) == 1u, 911);
    {
        uim_LayoutDocumentNode back;
        CHECK(uim_layout_document_get_node(layout2, 0u, &back) == uim_OK, 912);
        CHECK(strcmp(back.node_id, "panel.a") == 0, 913);
    }
    /* Persisted node string fields survive the project round-trip.
     * 节点持久化字符串字段经项目序列化/反序列化往返一致。 */
    {
        uim_NodeId n2 = uim_NODE_INVALID;
        uim_NodeInfo info;
        const char *tok = NULL, *act = NULL;
        CHECK(uim_node_find_stable_key(mgr2, out_page, "panel.a", &n2) == uim_OK, 914);
        CHECK(uim_node_get(mgr2, n2, &info) == uim_OK, 915);
        CHECK(strcmp(info.style_token, "row.video") == 0, 916);
        CHECK(strcmp(info.action_binding, "setting.video.dpi_multiplier") == 0, 917);
        CHECK(uim_node_get_style_token(mgr2, n2, &tok) == uim_OK, 918);
        CHECK(strcmp(tok, "row.video") == 0, 919);
        CHECK(uim_node_get_action_binding(mgr2, n2, &act) == uim_OK, 920);
        CHECK(strcmp(act, "setting.video.dpi_multiplier") == 0, 921);
        /* Restored node is linked to a binding whose definition survived. */
        CHECK(info.binding_id != 0u, 922);
        {
            uim_BindingDesc bd2 = {0};
            CHECK(uim_binding_get(mgr2, info.binding_id, &bd2) == uim_OK, 923);
            CHECK(bd2.property_id == uim_PROPERTY_VALUE, 924);
        }
    }

    free(data);
    uim_layout_document_destroy(layout2);
    uim_layout_document_destroy(layout);
    uim_component_manager_destroy(mgr2);
    uim_component_manager_destroy(mgr);
    return 0;
}

/* ---- Unified file write round-trip / 统一文件往返 ------------------------ */
static int test_unified_file_roundtrip(void) {
    const char *path = "uim_layout_unified.tmp";
    UIM_ComponentManagerConfig config = { 0 };
    UIM_ComponentManager *mgr = NULL, *mgr2 = NULL;
    uim_PageId page = uim_PAGE_INVALID;
    uim_NodeId n1 = uim_NODE_INVALID;
    uim_LayoutDocument *layout = NULL, *layout2 = NULL;
    uim_LayoutDiag d[TEST_DIAG_CAP];
    uim_LayoutReport r;
    size_t n = 0u;
    uim_LayoutCallbacks cb = callbacks();
    uim_PageId out_page = uim_PAGE_INVALID;
    uim_NodeId out_root = uim_NODE_INVALID;
    char root_path[128] = { 0 };
    char out_name[64] = { 0 };
    uim_Result res;

    res = uim_component_manager_create(&config, &mgr);
    CHECK(res == uim_OK, 930);
    res = uim_page_create(mgr, "settings", &page);
    CHECK(res == uim_OK, 931);
    {
        uim_NodeDesc desc = { 0 };
        desc.stable_key = "panel.a";
        desc.page_id = page;
        desc.component_id = uim_COMPONENT_LABEL;
        desc.local_rect = (uim_Rect){ 0.0f, 0.0f, 200.0f, 40.0f };
        desc.visible = true;
        desc.enabled = true;
        res = uim_node_create(mgr, &desc, &n1);
        CHECK(res == uim_OK, 932);
    }

    layout = uim_layout_document_create();
    uim_layout_document_set_layout_revision(layout, 7u);
    uim_layout_document_set_document_id(layout, "unified-file");
    uim_layout_document_add_page(layout, "settings");
    {
        uim_LayoutDocumentNode ln = sample_node("panel.a", "", "label", "");
        uim_layout_document_add_node(layout, &ln, NULL);
    }

    res = uir_project_save_ex(mgr, &page, 1u, path, layout, &cb, d, TEST_DIAG_CAP, &n, &r);
    CHECK(res == uim_OK, 933);
    CHECK(r.status == UIM_LAYOUT_NORMAL, 934);

    res = uir_project_load_ex(path, &mgr2, &out_page, &out_root, root_path,
        sizeof(root_path), out_name, sizeof(out_name), &layout2, &cb, d, TEST_DIAG_CAP, &n, &r);
    CHECK(res == uim_OK, 935);
    CHECK(layout2 != NULL, 936);
    CHECK(uim_layout_document_layout_revision(layout2) == 7u, 937);
    CHECK(strcmp(uim_layout_document_document_id(layout2), "unified-file") == 0, 938);
    CHECK(uim_layout_document_node_count(layout2) == 1u, 939);

    uim_layout_document_destroy(layout2);
    uim_layout_document_destroy(layout);
    uim_component_manager_destroy(mgr2);
    uim_component_manager_destroy(mgr);
    remove(path);
    remove("uim_layout_unified.tmp.bak");
    remove("uim_layout_unified.tmp.journal");
    return 0;
}

/* ---- Single-file container save/load round-trip / 单文件容器往返 ------------ */
static const unsigned char CONTAINER_SCENE[] = {
    0x01u, 0x02u, 0x03u, 0x73u, 0x63u, 0x65u, 0x6eu, 0x65u
};

static int test_container_roundtrip(void) {
    const char *path = "uim_layout_container.tmp";
    UIM_ComponentManagerConfig config = { 0 };
    UIM_ComponentManager *mgr = NULL, *mgr2 = NULL;
    uim_PageId page = uim_PAGE_INVALID;
    uim_NodeId n1 = uim_NODE_INVALID;
    uim_LayoutDocument *layout = NULL, *layout2 = NULL;
    uim_LayoutDiag d[TEST_DIAG_CAP];
    uim_LayoutReport r;
    size_t n = 0u;
    uim_LayoutCallbacks cb = callbacks();
    uim_PageId out_page = uim_PAGE_INVALID;
    uim_NodeId out_root = uim_NODE_INVALID;
    char root_path[128] = { 0 };
    char out_name[64] = { 0 };
    unsigned char *scene_back = NULL;
    size_t scene_back_size = 0u;
    uim_Result res;

    res = uim_component_manager_create(&config, &mgr);
    CHECK(res == uim_OK, 1001);
    res = uim_page_create(mgr, "settings", &page);
    CHECK(res == uim_OK, 1002);
    {
        uim_NodeDesc desc = { 0 };
        desc.stable_key = "panel.a";
        desc.page_id = page;
        desc.component_id = uim_COMPONENT_LABEL;
        desc.local_rect = (uim_Rect){ 0.0f, 0.0f, 200.0f, 40.0f };
        desc.visible = true;
        desc.enabled = true;
        desc.style_token = "row.container";
        desc.action_binding = "setting.video.refresh_rate";
        res = uim_node_create(mgr, &desc, &n1);
        CHECK(res == uim_OK, 1003);
    }

    layout = uim_layout_document_create();
    uim_layout_document_set_layout_revision(layout, 11u);
    uim_layout_document_set_document_id(layout, "container-doc");
    uim_layout_document_add_page(layout, "settings");
    {
        uim_LayoutDocumentNode ln = sample_node("panel.a", "", "label", "");
        uim_layout_document_add_node(layout, &ln, NULL);
    }

    res = uir_project_save_container_ex(mgr, &page, 1u, path, layout,
        CONTAINER_SCENE, sizeof(CONTAINER_SCENE), &cb, d, TEST_DIAG_CAP, &n, &r);
    CHECK(res == uim_OK, 1004);
    CHECK(r.status == UIM_LAYOUT_NORMAL, 1005);
    CHECK(n == 0u, 1006);

    /* Opaque scene bytes survive the container round-trip. 不透明 scene 段往返一致。 */
    res = uir_project_read_scene_bytes(path, &scene_back, &scene_back_size);
    CHECK(res == uim_OK, 1007);
    CHECK(scene_back_size == sizeof(CONTAINER_SCENE), 1008);
    CHECK(scene_back != NULL &&
          memcmp(scene_back, CONTAINER_SCENE, scene_back_size) == 0, 1009);
    free(scene_back);

    /* A second save over an existing file exercises the backup path. 二次保存
     * 覆盖既有文件，触发 .bak 备份。 */
    res = uir_project_save_container_ex(mgr, &page, 1u, path, layout,
        CONTAINER_SCENE, sizeof(CONTAINER_SCENE), &cb, d, TEST_DIAG_CAP, &n, &r);
    CHECK(res == uim_OK, 1022);

    res = uir_project_load_ex(path, &mgr2, &out_page, &out_root, root_path,
        sizeof(root_path), out_name, sizeof(out_name), &layout2, &cb, d, TEST_DIAG_CAP, &n, &r);
    CHECK(res == uim_OK, 1010);
    CHECK(layout2 != NULL, 1011);
    CHECK(r.status == UIM_LAYOUT_NORMAL, 1012);
    CHECK(n == 0u, 1013);
    CHECK(uim_layout_document_layout_revision(layout2) == 11u, 1014);
    CHECK(strcmp(uim_layout_document_document_id(layout2), "container-doc") == 0, 1015);
    CHECK(uim_layout_document_node_count(layout2) == 1u, 1016);
    {
        uim_NodeId n2 = uim_NODE_INVALID;
        uim_NodeInfo info;
        CHECK(uim_node_find_stable_key(mgr2, out_page, "panel.a", &n2) == uim_OK, 1017);
        CHECK(uim_node_get(mgr2, n2, &info) == uim_OK, 1018);
        CHECK(strcmp(info.style_token, "row.container") == 0, 1019);
        CHECK(strcmp(info.action_binding, "setting.video.refresh_rate") == 0, 1020);
    }

    /* Backup file is produced by the write transaction. 写事务生成 .bak。 */
    CHECK(path_exists("uim_layout_container.tmp.bak"), 1021);

    uim_layout_document_destroy(layout2);
    uim_layout_document_destroy(layout);
    uim_component_manager_destroy(mgr2);
    uim_component_manager_destroy(mgr);
    remove(path);
    remove("uim_layout_container.tmp.bak");
    remove("uim_layout_container.tmp.journal");
    return 0;
}

/* ---- Container save guard: FAILED layout keeps the original / 容器保存保护 ---- */
static int test_container_save_guard(void) {
    const char *path = "uim_layout_container_guard.tmp";
    const char *original = "UIRJ 3\nname \"original\"\nentry \"settings\"\n";
    FILE *f = fopen(path, "wb");
    UIM_ComponentManagerConfig config = { 0 };
    UIM_ComponentManager *mgr = NULL;
    uim_PageId page = uim_PAGE_INVALID;
    uim_LayoutDocument *layout = NULL;
    uim_LayoutDiag d[TEST_DIAG_CAP];
    uim_LayoutReport r;
    size_t n = 0u;
    uim_LayoutCallbacks cb = callbacks();
    char *back = NULL;
    size_t back_size = 0u;
    uim_Result res;

    if (!f) return 1;
    fwrite(original, 1, strlen(original), f);
    fclose(f);

    res = uim_component_manager_create(&config, &mgr);
    CHECK(res == uim_OK, 1031);
    res = uim_page_create(mgr, "settings", &page);
    CHECK(res == uim_OK, 1032);

    /* Dangling parent -> FAILED validation. 悬空父节点 → 校验 FAILED。 */
    layout = uim_layout_document_create();
    uim_layout_document_add_page(layout, "settings");
    {
        uim_LayoutDocumentNode ln = sample_node("orphan.child", "missing.parent", "slider", "");
        uim_layout_document_add_node(layout, &ln, NULL);
    }

    res = uir_project_save_container_ex(mgr, &page, 1u, path, layout,
        NULL, 0u, &cb, d, TEST_DIAG_CAP, &n, &r);
    CHECK(res == uim_ERR_STATE, 1033);
    CHECK(r.status == UIM_LAYOUT_FAILED, 1034);

    CHECK(read_file(path, &back, &back_size), 1035);
    CHECK(back != NULL && back_size == strlen(original) &&
          memcmp(back, original, back_size) == 0, 1036);
    free(back);

    uim_layout_document_destroy(layout);
    uim_component_manager_destroy(mgr);
    remove(path);
    remove("uim_layout_container_guard.tmp.bak");
    remove("uim_layout_container_guard.tmp.journal");
    return 0;
}

/* ---- Unified save guard: FAILED layout keeps the original file / 统一保存保护 --- */
static int test_unified_save_guard(void) {
    const char *path = "uim_layout_unified_guard.tmp";
    const char *original = "UIRJ 3\nname \"original\"\nentry \"settings\"\n";
    FILE *f = fopen(path, "wb");
    UIM_ComponentManagerConfig config = { 0 };
    UIM_ComponentManager *mgr = NULL;
    uim_PageId page = uim_PAGE_INVALID;
    uim_LayoutDocument *layout = NULL;
    uim_LayoutDiag d[TEST_DIAG_CAP];
    uim_LayoutReport r;
    size_t n = 0u;
    uim_LayoutCallbacks cb = callbacks();
    char *back = NULL;
    size_t back_size = 0u;
    uim_Result res;
    char tmp_path[1024];

    if (!f) return 1;
    fwrite(original, 1, strlen(original), f);
    fclose(f);

    res = uim_component_manager_create(&config, &mgr);
    CHECK(res == uim_OK, 950);
    res = uim_page_create(mgr, "settings", &page);
    CHECK(res == uim_OK, 951);

    layout = uim_layout_document_create();
    uim_layout_document_add_page(layout, "settings");
    {
        uim_LayoutDocumentNode ln = sample_node("orphan.child", "missing.parent", "slider", "");
        uim_layout_document_add_node(layout, &ln, NULL);
    }

    res = uir_project_save_ex(mgr, &page, 1u, path, layout, &cb, d, TEST_DIAG_CAP, &n, &r);
    CHECK(res == uim_ERR_STATE, 952);
    CHECK(r.status == UIM_LAYOUT_FAILED, 953);
    CHECK(read_file(path, &back, &back_size), 954);
    CHECK(back != NULL && strcmp(back, original) == 0, 955);
    free(back);

    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);
    CHECK(!path_exists(tmp_path), 956);

    uim_layout_document_destroy(layout);
    uim_component_manager_destroy(mgr);
    remove(path);
    remove("uim_layout_unified_guard.tmp.bak");
    remove("uim_layout_unified_guard.tmp.journal");
    return 0;
}

/* ---- Legacy fixture read migration / 旧档 fixture 读时迁移 ---------------- */
static int test_legacy_fixture(void) {
    char path[1024];
    char *text = NULL;
    size_t size = 0u;
    uim_LayoutDocument *doc = NULL;
    uim_LayoutDiag d[TEST_DIAG_CAP];
    uim_LayoutReport r;
    size_t n = 0u;
    if (!resolve_fixture(path, sizeof(path), "legacy_uirj.txt")) return 0; /* fixtures not installed */
    CHECK(read_file(path, &text, &size), 850);
    if (!text) return 1;
    CHECK(uim_layout_document_decode_uirj_text((const unsigned char *)text, size,
            &doc, d, TEST_DIAG_CAP, &n, &r) == uim_OK, 851);
    CHECK(doc != NULL, 852);
    CHECK(uim_layout_document_layout_revision(doc) == 0u, 853);
    CHECK(uim_layout_document_node_count(doc) == 0u, 854);
    free(text);
    uim_layout_document_destroy(doc);
    return 0;
}

/* ---- Persisted node string fields: API semantics / 节点字符串字段 API 语义 ----- */
static int test_node_string_api(void) {
    UIM_ComponentManagerConfig config = { 0 };
    UIM_ComponentManager *mgr = NULL;
    uim_PageId page = uim_PAGE_INVALID;
    uim_NodeId n = uim_NODE_INVALID;
    uim_Result res;
    const char *tok = NULL, *act = NULL;
    char big[UIM_NODE_STRING_CAP + 2u];

    res = uim_component_manager_create(&config, &mgr);
    CHECK(res == uim_OK, 960);
    if (!mgr) return 1;
    res = uim_page_create(mgr, "settings", &page);
    CHECK(res == uim_OK, 961);
    {
        uim_NodeDesc desc = { 0 };
        desc.stable_key = "panel.a";
        desc.page_id = page;
        desc.component_id = uim_COMPONENT_LABEL;
        desc.local_rect = (uim_Rect){ 0.0f, 0.0f, 200.0f, 40.0f };
        desc.visible = true;
        desc.enabled = true;
        res = uim_node_create(mgr, &desc, &n);
        CHECK(res == uim_OK, 962);
    }

    /* Setter/getter round-trip. 写入后读取一致。 */
    CHECK(uim_node_set_style_token(mgr, n, "row.video") == uim_OK, 963);
    CHECK(uim_node_set_action_binding(mgr, n, "setting.video.dpi_multiplier") == uim_OK, 964);
    CHECK(uim_node_get_style_token(mgr, n, &tok) == uim_OK && strcmp(tok, "row.video") == 0, 965);
    CHECK(uim_node_get_action_binding(mgr, n, &act) == uim_OK &&
          strcmp(act, "setting.video.dpi_multiplier") == 0, 966);

    /* Overflow -> ARGUMENT, stored value unchanged. 超长返回 ARGUMENT，原值保留。 */
    memset(big, 'x', sizeof(big) - 1u);
    big[sizeof(big) - 1u] = '\0';
    CHECK(uim_node_set_style_token(mgr, n, big) == uim_ERR_ARGUMENT, 967);
    CHECK(uim_node_set_action_binding(mgr, n, big) == uim_ERR_ARGUMENT, 968);
    CHECK(uim_node_get_style_token(mgr, n, &tok) == uim_OK && strcmp(tok, "row.video") == 0, 969);

    /* Empty / NULL clears the field. 空串/NULL 清除字段。 */
    CHECK(uim_node_set_style_token(mgr, n, "") == uim_OK, 970);
    CHECK(uim_node_set_action_binding(mgr, n, NULL) == uim_OK, 971);
    CHECK(uim_node_get_style_token(mgr, n, &tok) == uim_OK && tok[0] == '\0', 972);
    CHECK(uim_node_get_action_binding(mgr, n, &act) == uim_OK && act[0] == '\0', 973);

    /* Invalid node id -> ARGUMENT. 非法节点 ID 拒绝。 */
    CHECK(uim_node_set_style_token(mgr, uim_NODE_INVALID, "x") == uim_ERR_ARGUMENT, 974);
    CHECK(uim_node_get_style_token(mgr, uim_NODE_INVALID, &tok) == uim_ERR_ARGUMENT, 975);

    uim_component_manager_destroy(mgr);
    return 0;
}

/* ---- Legacy 34-token document: new fields default empty / 旧档字段缺省为空 --- */
static const char LEGACY_NODE_TEXT[] =
    "UIRJ 3\n"
    "name \"legacy\"\n"
    "entry \"settings\"\n"
    "page 1 \"settings\"\n"
    "node \"root\" \"\" 1 10 20 300 200 0 0 0 0 0 0 1 1 1 1 0 0 0 1 1 0 0 0 0 1 1 0 0 0 - 0\n";

static int test_legacy_node_strings_empty(void) {
    UIM_ComponentManager *mgr = NULL;
    uim_PageId out_page = uim_PAGE_INVALID;
    uim_NodeId out_root = uim_NODE_INVALID;
    char out_name[64] = { 0 };
    uim_NodeId n = uim_NODE_INVALID;
    uim_NodeInfo info;
    uim_LayoutDiag d[TEST_DIAG_CAP];
    uim_LayoutReport r;
    size_t ncount = 0u;
    uim_Result res;

    res = uir_project_deserialize_ex((const unsigned char *)LEGACY_NODE_TEXT,
                                     strlen(LEGACY_NODE_TEXT), &mgr, &out_page, &out_root,
                                     out_name, sizeof(out_name), NULL, NULL,
                                     d, TEST_DIAG_CAP, &ncount, &r);
    CHECK(res == uim_OK, 980);
    CHECK(mgr != NULL, 981);
    if (!mgr) return 1;
    CHECK(uim_node_find_stable_key(mgr, out_page, "root", &n) == uim_OK, 982);
    CHECK(uim_node_get(mgr, n, &info) == uim_OK, 983);
    CHECK(info.style_token[0] == '\0', 984);
    CHECK(info.action_binding[0] == '\0', 985);

    uim_component_manager_destroy(mgr);
    return 0;
}

int main(void) {
    if (test_basic_model() != 0) return 1;
    if (test_legacy_read_migration() != 0) return 1;
    if (test_file_roundtrip() != 0) return 1;
    if (test_unknown_passthrough() != 0) return 1;
    if (test_validation_matrix() != 0) return 1;
    if (test_transaction_guard() != 0) return 1;
    if (test_settings_migration() != 0) return 1;
    if (test_syntax_schema_diagnostics() != 0) return 1;
    if (test_resource_fallback() != 0) return 1;
    if (test_unified_project_io() != 0) return 1;
    if (test_unified_file_roundtrip() != 0) return 1;
    if (test_unified_save_guard() != 0) return 1;
    if (test_container_roundtrip() != 0) return 1;
    if (test_container_save_guard() != 0) return 1;
    if (test_node_string_api() != 0) return 1;
    if (test_legacy_node_strings_empty() != 0) return 1;
    if (test_legacy_fixture() != 0) return 1;
    printf("uim_layout_document_contract: PASS\n");
    return g_failures ? 1 : 0;
}
