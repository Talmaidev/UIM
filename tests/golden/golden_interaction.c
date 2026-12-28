/* golden_interaction.c — Interaction Golden: DPI sensitivity row baseline.
 *
 * The four controls on the DPI row share one canonical value model. The script
 * drives the real value-model / game-dpi APIs (no mock in the middle): numeric
 * commit -> stepper -> slider -> reset -> apply, asserting the final model value
 * and the game dpi multiplier / APPLY source tag at each step.
 *
 * Interaction Golden：DPI 灵敏度行基线。四控件共享同一规范值模型；脚本驱动真实
 * 值模型 / game dpi API（中间不打 mock）：数字框提交 -> 步进 -> 滑块 -> 重置 -> 应用，
 * 逐步断言模型终值与 game dpi 倍率 / APPLY 来源标签。
 */
#include "golden_helpers.h"

#include "zcsr_ui_page_manager/ui_settings_v2.h"
#include "uim_layout_document.h"
#include "uim_value_model.h"
#include "uim_game_dpi.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures;

#define CHECK(cond) do { \
    if (!(cond)) { printf("FAIL %d: %s\n", __LINE__, #cond); g_failures++; } \
} while (0)

#define CHECK_NEAR(actual, expected, eps) do { \
    double a_ = (double)(actual), e_ = (double)(expected); \
    if (fabs(a_ - e_) > (double)(eps)) { \
        printf("FAIL %d: %s = %.9f, expected %.9f\n", __LINE__, #actual, a_, e_); \
        g_failures++; \
    } \
} while (0)

typedef struct interaction_sink {
    int calls;
    double last_multiplier;
    uim_ValueSource last_source;
} interaction_sink;

static void g_on_apply(void *user, double multiplier, uim_ValueSource source) {
    interaction_sink *sink = (interaction_sink *)user;
    sink->calls++;
    sink->last_multiplier = multiplier;
    sink->last_source = source;
}

static bool g_action_exists(void *ctx, const char *action_binding) {
    (void)ctx;
    return strcmp(action_binding, UIM_SETTINGS_V2_ACTION_DPI_MULTIPLIER) == 0;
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

/* ---- Whole-page interaction golden: multi-tab staged-edit state machine ---- */

#define G_PAGE_ACTIONS 8

typedef struct g_page_record {
    char action[64];
    double value;
    uim_ValueSource source;
} g_page_record;

typedef struct g_page_sink {
    int calls;
    g_page_record records[G_PAGE_ACTIONS];
} g_page_sink;

/* Built-in document rows referenced by stable id (see settings_v2.c mirror).
 * 整页内置文档行，按稳定 ID 引用。 */

static bool g_page_action_exists(void *user, const char *binding) {
    (void)user;
    return strncmp(binding, "setting.", 8) == 0;
}

static void g_page_on_apply(void *user, const char *action, double value,
                            uim_ValueSource source) {
    g_page_sink *sink = (g_page_sink *)user;
    if (sink->calls < G_PAGE_ACTIONS) {
        snprintf(sink->records[sink->calls].action,
                 sizeof(sink->records[sink->calls].action), "%s", action);
        sink->records[sink->calls].value = value;
        sink->records[sink->calls].source = source;
    }
    sink->calls++;
}

static int g_page_interaction(void) {
    uim_SettingsPageCallbacks cb = { g_page_on_apply, g_page_action_exists, NULL };
    uim_SettingsPageV2 page;
    g_page_sink sink;
    int mode_row, vsync_row, master_row, r;
    int mode_idx;
    bool vsync;
    double master;

    memset(&sink, 0, sizeof(sink));
    cb.user = &sink;

    if (uim_settings_page_v2_init(&page, &cb) != uim_OK) {
        printf("FAIL settings v2 page: init\n");
        return 1;
    }
    CHECK(uim_settings_page_v2_tab_count(&page) == 4);

    mode_row = uim_settings_page_v2_find_row(&page, "video.mode");
    vsync_row = uim_settings_page_v2_find_row(&page, "video.vsync");
    master_row = uim_settings_page_v2_find_row(&page, "audio.master");
    CHECK(mode_row == 1);
    CHECK(vsync_row == 4);
    CHECK(master_row == 7);

    /* Mutate dropdown + toggle + slider; cancel restores committed baseline. */
    CHECK(uim_settings_page_v2_select(&page, mode_row, 1) == uim_OK);
    CHECK(uim_settings_page_v2_toggle(&page, vsync_row) == uim_OK);
    CHECK(uim_settings_page_v2_set_slider(&page, master_row, 70.0) == uim_OK);
    CHECK(uim_settings_page_v2_is_dirty(&page) == true);

    CHECK(uim_settings_page_v2_cancel(&page) == uim_OK);
    CHECK(uim_settings_page_v2_get_dropdown(&page, mode_row, &mode_idx) == uim_OK);
    CHECK(mode_idx == 0);
    CHECK(uim_settings_page_v2_get_toggle(&page, vsync_row, &vsync) == uim_OK);
    CHECK(vsync == true);
    CHECK(uim_settings_page_v2_get_slider(&page, master_row, &master) == uim_OK);
    CHECK_NEAR(master, 80.0, 1e-12);
    CHECK(uim_settings_page_v2_is_dirty(&page) == false);

    /* Mutate only the master slider, apply dispatches the single changed row. */
    CHECK(uim_settings_page_v2_set_slider(&page, master_row, 70.0) == uim_OK);
    CHECK(uim_settings_page_v2_apply(&page) == uim_OK);
    CHECK(sink.calls == 1);
    CHECK(strcmp(sink.records[0].action, "setting.audio.master_volume") == 0);
    CHECK_NEAR(sink.records[0].value, 70.0, 1e-12);
    CHECK(sink.records[0].source == uim_VALUE_SOURCE_APPLY);

    /* Keyboard: TAB twice to Audio, LEFT edits the focused slider 70 -> 69. */
    CHECK(uim_settings_page_v2_handle_key(&page, UIM_SETTINGS_KEY_TAB) == 0);
    CHECK(uim_settings_page_v2_active_tab(&page) == 1);
    CHECK(uim_settings_page_v2_handle_key(&page, UIM_SETTINGS_KEY_TAB) == 0);
    CHECK(uim_settings_page_v2_active_tab(&page) == 2);
    CHECK(uim_settings_page_v2_handle_key(&page, UIM_SETTINGS_KEY_LEFT) == 0);
    CHECK(uim_settings_page_v2_get_slider(&page, master_row, &master) == uim_OK);
    CHECK_NEAR(master, 69.0, 1e-12);

    uim_settings_page_v2_destroy(&page);
    return g_failures == 0 ? 0 : 1;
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

int golden_interaction_run(void) {
    char path[1024];
    char *bytes = NULL;
    size_t bytes_size = 0u;
    uim_LayoutDocument *doc = NULL;
    uim_LayoutDiag diags[16];
    size_t diag_count = 0u;
    uim_LayoutReport report;
    uim_LayoutCallbacks cb;
    uim_SettingsV2 v2;
    uim_SettingsV2Callbacks v2_cb;
    interaction_sink sink = { 0, 0.0, uim_VALUE_SOURCE_PROGRAM };
    double value = 0.0;
    const uim_GameDpi *dpi;

    if (!resolve_fixture(path, sizeof(path), "settings_v2.uirj") ||
        !read_whole_file(path, &bytes, &bytes_size)) {
        printf("SKIP settings v2 interaction: fixture unreachable\n");
        return 0;
    }

    if (uim_layout_document_decode_uirj_text(
            (const unsigned char *)bytes, bytes_size, &doc,
            diags, 16u, &diag_count, &report) != uim_OK) {
        printf("FAIL settings v2 interaction: fixture decode failed\n");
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

    v2_cb.on_apply = g_on_apply;
    v2_cb.action_exists = g_action_exists;
    v2_cb.user = &sink;
    CHECK(uim_settings_v2_init(&v2, doc, &v2_cb) == uim_OK);

    /* 1. Numeric commit: 2.0, mirrors follow. 数字框提交 2.0，镜像同步。 */
    CHECK(uim_settings_v2_numeric_commit(&v2, "2.0", 3u) == uim_OK);
    CHECK(uim_settings_v2_get_value(&v2, &value) == uim_OK);
    CHECK_NEAR(value, 2.0, 1e-12);
    CHECK_NEAR(v2.numeric.value, 2.0, 1e-12);
    CHECK_NEAR(v2.stepper.value, 2.0, 1e-12);
    CHECK_NEAR(uim_settings_v2_slider_value(&v2), 2.0f, 1e-6f);

    /* 2. Stepper up one step: 2.05. 步进 +1 步到 2.05。 */
    CHECK(uim_settings_v2_stepper_step(&v2, 1) == uim_OK);
    CHECK(uim_settings_v2_get_value(&v2, &value) == uim_OK);
    CHECK_NEAR(value, 2.05, 1e-12);
    CHECK_NEAR(v2.numeric.value, 2.05, 1e-12);
    CHECK_NEAR(v2.stepper.value, 2.05, 1e-12);
    CHECK_NEAR(uim_settings_v2_slider_value(&v2), 2.05f, 1e-6f);

    /* 3. Slider: 3.0. 滑块桥接 3.0。 */
    CHECK(uim_settings_v2_slider_set(&v2, 3.0f) == uim_OK);
    CHECK(uim_settings_v2_get_value(&v2, &value) == uim_OK);
    CHECK_NEAR(value, 3.0, 1e-12);
    CHECK_NEAR(v2.numeric.value, 3.0, 1e-12);
    CHECK_NEAR(v2.stepper.value, 3.0, 1e-12);

    /* 4. Reset: back to factory 1.0. 重置回默认 1.0。 */
    CHECK(uim_settings_v2_reset(&v2) == uim_OK);
    CHECK(uim_settings_v2_get_value(&v2, &value) == uim_OK);
    CHECK_NEAR(value, 1.0, 1e-12);
    CHECK(uim_settings_v2_get_source(&v2) == uim_VALUE_SOURCE_RESET);

    /* 5. Numeric 1.25 then apply: game dpi carries 1.25 with APPLY source. */
    CHECK(uim_settings_v2_numeric_commit(&v2, "1.25", 4u) == uim_OK);
    CHECK(uim_settings_v2_apply(&v2) == uim_OK);
    dpi = uim_settings_v2_game_dpi(&v2);
    CHECK(dpi != NULL);
    CHECK_NEAR(dpi->multiplier, 1.25f, 1e-6f);
    CHECK(uim_settings_v2_get_source(&v2) == uim_VALUE_SOURCE_APPLY);
    CHECK(uim_settings_v2_get_value(&v2, &value) == uim_OK);
    CHECK_NEAR(value, 1.25, 1e-12);
    CHECK(sink.calls == 1);
    CHECK_NEAR(sink.last_multiplier, 1.25, 1e-12);
    CHECK(sink.last_source == uim_VALUE_SOURCE_APPLY);

    uim_settings_v2_destroy(&v2);
    uim_layout_document_destroy(doc);

    g_page_interaction();

    if (g_failures == 0) printf("settings v2 interaction: PASS\n");
    return g_failures == 0 ? 0 : 1;
}
