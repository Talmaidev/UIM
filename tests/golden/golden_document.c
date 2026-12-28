/* Document Golden: parse / schema / legacy migration equivalence / unknown
 * field policy / structured diagnostics snapshot, driven by fixtures under
 * tests/fixtures/layout_document.
 * Document 金测：解析、Schema、旧版迁移等价、未知字段策略、非法输入结构化
 * 诊断快照，驱动 fixtures/layout_document。 */
#include "golden_helpers.h"
#include "uim_layout_document.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef UIM_LAYOUT_FIXTURE_DIR
#define UIM_LAYOUT_FIXTURE_DIR ""
#endif

#define GOLDEN_DIAG_CAP 32u

static int g_failures = 0;

#define CHECK(cond, code) do { \
    if (!(cond)) { fprintf(stderr, "golden FAIL %d (line %d)\n", (code), __LINE__); ++g_failures; } \
} while (0)

static bool file_text_exists(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

static bool try_dir(char *out, size_t cap, const char *dir, const char *name) {
    snprintf(out, cap, "%s/%s", dir, name);
    return file_text_exists(out);
}

static bool resolve_fixture(char *out, size_t cap, const char *name) {
    const char *env = getenv("UIM_LAYOUT_FIXTURE_DIR");
    const char *rel[] = {
        "tests/fixtures/layout_document",
        "../tests/fixtures/layout_document",
        "../../tests/fixtures/layout_document",
        "../../../tests/fixtures/layout_document",
        "../../../../tests/fixtures/layout_document",
        NULL
    };
    size_t i;
    /* Compile-time directory (provided by the build system) first, then the
     * environment override, then relative working-directory candidates. No
     * machine-specific absolute path fallback. 编译宏目录优先，其次环境变量，
     * 再次相对工作目录候选；不含本机绝对路径兜底。 */
    if (UIM_LAYOUT_FIXTURE_DIR[0] != '\0') {
        if (try_dir(out, cap, UIM_LAYOUT_FIXTURE_DIR, name)) return true;
    }
    if (env && env[0] != '\0') {
        if (try_dir(out, cap, env, name)) return true;
    }
    for (i = 0u; rel[i] != NULL; ++i) {
        if (try_dir(out, cap, rel[i], name)) return true;
    }
    return false;
}

static bool read_fixture(const char *name, char **out, size_t *out_size) {
    char path[1024];
    FILE *f;
    long length;
    char *data;
    if (!resolve_fixture(path, sizeof(path), name)) return false;
    f = fopen(path, "rb");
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

static bool diag_has(const uim_LayoutDiag *diags, size_t count, uint32_t code) {
    size_t i;
    for (i = 0u; i < count; ++i) if (diags[i].code == code) return true;
    return false;
}

static int golden_legacy_migration(void) {
    char *text = NULL;
    size_t size = 0u;
    uim_LayoutDocument *doc = NULL;
    uim_LayoutDiag diags[GOLDEN_DIAG_CAP];
    size_t count = 0u;
    uim_LayoutReport report;

    if (!read_fixture("legacy_uirj.txt", &text, &size)) return 2;
    CHECK(uim_layout_document_decode_uirj_text((const unsigned char *)text, size, &doc,
                                                diags, GOLDEN_DIAG_CAP, &count, &report) == uim_OK, 101);
    CHECK(doc != NULL, 102);
    if (!doc) { free(text); return 1; }
    /* Legacy file: revision 0, empty layout nodes, no failure. 旧档：revision 0、空节点。 */
    CHECK(uim_layout_document_layout_revision(doc) == 0u, 103);
    CHECK(uim_layout_document_node_count(doc) == 0u, 104);
    CHECK(report.status == UIM_LAYOUT_NORMAL, 105);
    uim_layout_document_destroy(doc);
    free(text);
    return 0;
}

static int golden_roundtrip_document(void) {
    char *text = NULL;
    size_t size = 0u;
    uim_LayoutDocument *doc = NULL;
    uim_LayoutDiag diags[GOLDEN_DIAG_CAP];
    size_t count = 0u;
    uim_LayoutReport report;
    unsigned char *section = NULL;
    size_t section_size = 0u;
    uim_LayoutDocumentNode node;
    size_t idx;

    if (!read_fixture("document_roundtrip.uirj", &text, &size)) return 2;
    CHECK(uim_layout_document_decode_uirj_text((const unsigned char *)text, size, &doc,
                                                diags, GOLDEN_DIAG_CAP, &count, &report) == uim_OK, 201);
    CHECK(doc != NULL, 202);
    if (!doc) { free(text); return 1; }
    CHECK(uim_layout_document_layout_revision(doc) == 42u, 203);
    CHECK(strcmp(uim_layout_document_document_id(doc), "demo-doc") == 0, 204);
    CHECK(uim_layout_document_page_count(doc) == 1u, 205);
    CHECK(uim_layout_document_node_count(doc) == 2u, 206);

    CHECK(uim_layout_document_find_node(doc, "video.dpi.sensitivity", &idx) == uim_OK, 207);
    CHECK(uim_layout_document_get_node(doc, idx, &node) == uim_OK, 208);
    CHECK(strcmp(node.action_binding, "setting.video.dpi_multiplier") == 0, 209);
    CHECK(node.meta_count >= 3u, 210);
    {
        bool precision = false;
        uint32_t i;
        for (i = 0u; i < node.meta_count; ++i) {
            if (strcmp(node.meta[i].key, "precision") == 0 && strcmp(node.meta[i].value, "2") == 0) {
                precision = true;
            }
        }
        CHECK(precision, 211);
    }

    CHECK(uim_layout_document_encode_section(doc, &section, &section_size) == uim_OK, 212);
    CHECK(section != NULL, 213);
    /* Unknown section field survives re-encoding. 未知布局字段保留。 */
    CHECK(strstr((const char *)section, "unknown_setting") != NULL, 214);
    CHECK(strstr((const char *)section, "keep-me") != NULL, 215);
    free(section);
    uim_layout_document_destroy(doc);
    free(text);
    return 0;
}

static int golden_unknown_passthrough(void) {
    const char *path = "golden_passthrough.tmp";
    char *text = NULL;
    size_t size = 0u;
    uim_LayoutDocument *doc = NULL;
    uim_LayoutDiag diags[GOLDEN_DIAG_CAP];
    size_t count = 0u;
    uim_LayoutReport report;
    uim_LayoutCallbacks cb;
    char *serialized = NULL;
    size_t serialized_size = 0u;
    FILE *f;

    if (!read_fixture("unknown_fields.uirj", &text, &size)) return 2;
    memset(&cb, 0, sizeof(cb));
    CHECK(uim_layout_document_decode_uirj_text((const unsigned char *)text, size, &doc,
                                                diags, GOLDEN_DIAG_CAP, &count, &report) == uim_OK, 301);
    CHECK(doc != NULL, 302);
    if (!doc) { free(text); return 1; }
    CHECK(uim_layout_document_node_count(doc) == 1u, 303);

    CHECK(uim_layout_document_save_to_uirj_file(doc, path, &cb, diags, GOLDEN_DIAG_CAP,
                                                &count, &report) == uim_OK, 304);
    uim_layout_document_destroy(doc);
    free(text);

    f = fopen(path, "rb");
    if (!f) { CHECK(false, 305); return 1; }
    fseek(f, 0, SEEK_END);
    long length = ftell(f);
    fseek(f, 0, SEEK_SET);
    serialized = (char *)malloc((size_t)length + 1u);
    if (length > 0) fread(serialized, 1u, (size_t)length, f);
    fclose(f);
    serialized[length] = '\0';
    serialized_size = (size_t)length;

    CHECK(strstr(serialized, "legacy_unknown_body") != NULL, 306);
    CHECK(strstr(serialized, "retain me") != NULL, 307);
    CHECK(strstr(serialized, "unknown_layout_field") != NULL, 308);
    CHECK(strstr(serialized, "unknown_tail") != NULL, 309);
    CHECK(strstr(serialized, "also keep") != NULL, 310);
    free(serialized);
    remove(path);
    remove("golden_passthrough.tmp.bak");
    remove("golden_passthrough.tmp.journal");
    (void)serialized_size;
    return 0;
}

static int golden_illegal_diagnostics(void) {
    char *text = NULL;
    size_t size = 0u;
    uim_LayoutDocument *doc = NULL;
    uim_LayoutDiag decode_diags[GOLDEN_DIAG_CAP];
    uim_LayoutDiag valid_diags[GOLDEN_DIAG_CAP];
    size_t decode_count = 0u;
    size_t valid_count = 0u;
    uim_LayoutReport report;
    uim_LayoutCallbacks cb;

    if (!read_fixture("illegal_document.uirj", &text, &size)) return 2;
    memset(&cb, 0, sizeof(cb));
    CHECK(uim_layout_document_decode_uirj_text((const unsigned char *)text, size, &doc,
                                                decode_diags, GOLDEN_DIAG_CAP, &decode_count,
                                                &report) == uim_OK, 401);
    CHECK(doc != NULL, 402);
    if (!doc) { free(text); return 1; }
    CHECK(uim_layout_document_validate(doc, &cb, valid_diags, GOLDEN_DIAG_CAP,
                                       &valid_count, &report) == uim_OK, 403);
    CHECK(report.status == UIM_LAYOUT_FAILED, 404);
    CHECK(report.error_count >= 1u, 405);

    /* Combine decode + validate diagnostics for the snapshot check. */
    CHECK(diag_has(decode_diags, decode_count, UIM_DIAG_LSEM_DUP_NODE), 406);
    CHECK(diag_has(valid_diags, valid_count, UIM_DIAG_LSEM_DANGLING_PARENT), 407);
    CHECK(diag_has(valid_diags, valid_count, UIM_DIAG_LSEM_DANGLING_PAGE), 408);
    CHECK(diag_has(valid_diags, valid_count, UIM_DIAG_LSEM_PARENT_CYCLE), 409);
    CHECK(diag_has(valid_diags, valid_count, UIM_DIAG_LSEM_BAD_RANGE), 410);
    CHECK(diag_has(valid_diags, valid_count, UIM_DIAG_LSEM_BAD_STEP), 411);

    uim_layout_document_destroy(doc);
    free(text);
    return 0;
}

static int golden_settings_migration(void) {
    char *text = NULL;
    size_t size = 0u;
    uim_LayoutDocument *doc = uim_layout_document_create();
    uim_LayoutDiag diags[GOLDEN_DIAG_CAP];
    size_t count = 0u;
    uim_LayoutReport report;
    uim_LayoutDocumentNode node;
    size_t idx;
    size_t i;
    bool warned_8 = false;
    bool warned_9 = false;

    if (!doc) return 1;
    if (!read_fixture("settings_layout.txt", &text, &size)) {
        uim_layout_document_destroy(doc);
        return 2;
    }
    CHECK(uim_layout_document_migrate_settings_layout(text, size, doc, diags, GOLDEN_DIAG_CAP,
                                                      &count, &report) == uim_OK, 501);
    CHECK(uim_layout_document_node_count(doc) == 5u, 502);
    CHECK(uim_layout_document_find_node(doc, "settings.item.0.0", &idx) == uim_OK, 503);
    CHECK(uim_layout_document_get_node(doc, idx, &node) == uim_OK, 504);
    CHECK(strcmp(node.component_type, "container") == 0, 505);
    CHECK(node.meta_count == 3u, 506);

    CHECK(report.warning_count >= 2u, 507);
    for (i = 0u; i < count; ++i) {
        if (diags[i].severity != UIM_DIAG_WARNING) continue;
        if (diags[i].line == 8) warned_8 = true;
        if (diags[i].line == 9) warned_9 = true;
    }
    CHECK(warned_8, 508);
    CHECK(warned_9, 509);

    uim_layout_document_destroy(doc);
    free(text);
    return 0;
}

int golden_document_run(void) {
    int legacy = golden_legacy_migration();
    int roundtrip = golden_roundtrip_document();
    int unknown = golden_unknown_passthrough();
    int illegal = golden_illegal_diagnostics();
    int settings = golden_settings_migration();

    if (legacy == 2 || roundtrip == 2 || unknown == 2 || illegal == 2 || settings == 2) {
        printf("golden document: SKIP (fixtures unavailable)\n");
        return 0;
    }
    if (g_failures != 0) return 1;
    printf("golden document: PASS\n");
    return 0;
}
