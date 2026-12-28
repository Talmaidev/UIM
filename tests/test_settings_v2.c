/* settings_v2 contract: document-driven DPI sensitivity row.
 *
 * Covers: the four controls share one canonical value model and sync without
 * recursion; mid-edit fragments and invalid text never write the model; legal
 * text lands with USER source; stepper/slider clamp at the edges; reset restores
 * the default; apply writes the owned game dpi with the APPLY source; the
 * document loads and validates (Target/Semantic, registered action); and the
 * current business value is never written back into the layout section.
 *
 * settings_v2 契约：文档驱动 DPI 灵敏度行。覆盖：四控件共享同一模型且无递归同步；
 * 编辑中片段/非法文本不写模型；合法文本 USER 来源落地；步进/滑块边缘钳制；重置回默认；
 * apply 写入 game dpi 并打 APPLY 来源；文档加载并通过 Target/Semantic 校验；
 * 当前业务值不回写布局节。
 */
#include "zcsr_ui_page_manager/ui_settings_v2.h"
#include "uim_layout_document.h"
#include "uim_page_view.h"
#include "uim_input_scale.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(cond) do { \
    if (!(cond)) { printf("FAIL %d: %s\n", __LINE__, #cond); failures++; } \
} while (0)

#define CHECK_NEAR(actual, expected, eps) do { \
    double a_ = (double)(actual), e_ = (double)(expected); \
    if (fabs(a_ - e_) > (double)(eps)) { \
        printf("FAIL %d: %s = %.9f, expected %.9f\n", __LINE__, #actual, a_, e_); \
        failures++; \
    } \
} while (0)

/* ---- Callbacks: action registry + component support + apply sink --------- */

typedef struct apply_sink {
    int calls;
    double last_multiplier;
    uim_ValueSource last_source;
} apply_sink;

static void test_on_apply(void *user, double multiplier, uim_ValueSource source) {
    apply_sink *sink = (apply_sink *)user;
    sink->calls++;
    sink->last_multiplier = multiplier;
    sink->last_source = source;
}

static bool test_action_exists(void *user, const char *action_binding) {
    (void)user;
    return strcmp(action_binding, UIM_SETTINGS_V2_ACTION_DPI_MULTIPLIER) == 0;
}

static bool test_component_supported(void *user, const char *component_type) {
    static const char *supported[] = {
        "container", "label", "numeric_field", "slider", "stepper", "button"
    };
    size_t i;
    (void)user;
    for (i = 0u; i < sizeof(supported) / sizeof(supported[0]); ++i) {
        if (strcmp(component_type, supported[i]) == 0) return true;
    }
    return false;
}

/* ---- Code-built document (mirrors tests/fixtures/settings_v2) ------------ */

static uim_LayoutDocumentNode v2_desc(const char *node_id, const char *parent,
                                     const char *type, const char *action,
                                     float x, float y, float w, float h,
                                     const char *meta) {
    uim_LayoutDocumentNode n;
    memset(&n, 0, sizeof(n));
    snprintf(n.node_id, sizeof(n.node_id), "%s", node_id);
    snprintf(n.page_id, sizeof(n.page_id), "settings");
    snprintf(n.parent_id, sizeof(n.parent_id), "%s", parent ? parent : "");
    snprintf(n.component_type, sizeof(n.component_type), "%s", type);
    snprintf(n.action_binding, sizeof(n.action_binding), "%s", action ? action : "");
    n.local_rect = (uim_Rect){ x, y, w, h };
    n.visible = true;
    n.z_order = 0;
    n.child_order = 0u;
    if (meta) {
        char buf[UIM_LAYOUT_TOKEN_CAP];
        char *p = (char *)meta;
        char *semi;
        snprintf(buf, sizeof(buf), "%s", meta);
        p = buf;
        while (*p && n.meta_count < UIM_LAYOUT_MAX_META) {
            char entry[UIM_LAYOUT_TOKEN_CAP];
            char *eq;
            semi = strchr(p, ';');
            size_t len = semi ? (size_t)(semi - p) : strlen(p);
            memcpy(entry, p, len);
            entry[len] = '\0';
            eq = strchr(entry, '=');
            if (eq) {
                *eq = '\0';
                snprintf(n.meta[n.meta_count].key, sizeof(n.meta[n.meta_count].key),
                         "%s", entry);
                snprintf(n.meta[n.meta_count].value, sizeof(n.meta[n.meta_count].value),
                         "%s", eq + 1);
                ++n.meta_count;
            }
            if (!semi) break;
            p = semi + 1;
        }
    }
    return n;
}

static uim_Result v2_add(uim_LayoutDocument *doc, const uim_LayoutDocumentNode *desc) {
    return uim_layout_document_add_node(doc, desc, NULL);
}

static uim_LayoutDocument *build_code_document(void);

/* ---- Full page v2: document-driven multi-tab / multi-row state machine ---- */

#define UIM_TEST_PAGE_ACTIONS 16

typedef struct page_apply_record {
    char action[64];
    double value;
    uim_ValueSource source;
} page_apply_record;

typedef struct page_sink {
    int calls;
    page_apply_record records[UIM_TEST_PAGE_ACTIONS];
} page_sink;

static bool page_action_exists(void *user, const char *action_binding) {
    (void)user;
    return strncmp(action_binding, "setting.", 8) == 0;
}

static void page_on_apply(void *user, const char *action, double value,
                          uim_ValueSource source) {
    page_sink *sink = (page_sink *)user;
    if (sink->calls < UIM_TEST_PAGE_ACTIONS) {
        snprintf(sink->records[sink->calls].action,
                 sizeof(sink->records[sink->calls].action), "%s", action);
        sink->records[sink->calls].value = value;
        sink->records[sink->calls].source = source;
    }
    sink->calls++;
}

static void test_full_page(void) {
    uim_SettingsPageCallbacks cb = { page_on_apply, page_action_exists, NULL };
    uim_SettingsPageV2 page;
    page_sink sink;
    UIPageView *view;
    zcsr_paint_buffer *buffer = NULL;
    zcsr_paint_target target;
    uim_SettingsPageRect rect;
    int r, mode_idx;
    bool vsync;
    double music, master;

    memset(&sink, 0, sizeof(sink));
    cb.user = &sink;

    /* Instantiate from the built-in document; manager nodes carry the authoritative
     * geometry. 从内置文档实例化；管理器节点持有权威几何。 */
    CHECK(uim_settings_page_v2_init(&page, &cb) == uim_OK);
    CHECK(uim_settings_page_v2_tab_count(&page) == 4);
    CHECK(uim_settings_page_v2_row_count(&page, 0) == 6);
    CHECK(uim_settings_page_v2_row_count(&page, 1) == 1);
    CHECK(uim_settings_page_v2_row_count(&page, 2) == 5);
    CHECK(uim_settings_page_v2_row_count(&page, 3) == 2);
    CHECK(uim_settings_page_v2_node_count(&page) == 53);

    /* Stable ids in document order. 按文档顺序校验稳定 ID。 */
    CHECK(uim_settings_page_v2_find_row(&page, "video.display") == 0);
    CHECK(uim_settings_page_v2_find_row(&page, "graphics.texture") == 6);
    CHECK(uim_settings_page_v2_find_row(&page, "audio.output") == 11);
    CHECK(uim_settings_page_v2_find_row(&page, "interface.dim") == 13);
    CHECK(uim_settings_page_v2_find_row(&page, "nope") == -1);

    /* Document-authoritative row geometry. 文档权威行几何。 */
    CHECK(uim_settings_page_v2_node_rect(&page, "video.mode.row", &rect));
    CHECK(rect.w == 852 && rect.h == 32);

    /* Headless Paint chain build: whole page translated into paint commands with
     * the host DPI. 无头 Paint 链构建：整页翻译进命令缓冲并带宿主 DPI。 */
    view = uipage_view_create();
    CHECK(view != NULL);
    uim_settings_page_v2_set_dpi_scale(&page, 1.25f);
    CHECK(uim_settings_page_v2_build_paint(&page, view, 0, 0, 1200, 680,
                                          &buffer, &target));
    CHECK(buffer != NULL);
    CHECK_NEAR(target.dpi_scale, 1.25, 1e-9);
    CHECK(target.target_width_px == 1200 && target.target_height_px == 680);
    /* Every document node was instantiated in the manager; the translator
     * emitted at least one paint command per visible row/control. 文档节点全部
     * 实例化；翻译器为可见行/控件产出 paint 命令。 */
    CHECK(uim_settings_page_v2_node_count(&page) == 53);
    CHECK(zcsr_paint_command_count(buffer) > 0u);
    uipage_view_destroy(view);

    /* Dropdown / toggle / slider staged edit. 下拉/开关/滑块暂存编辑。 */
    r = uim_settings_page_v2_find_row(&page, "video.mode");
    CHECK(uim_settings_page_v2_select(&page, r, 1) == uim_OK);
    CHECK(uim_settings_page_v2_get_dropdown(&page, r, &mode_idx) == uim_OK);
    CHECK(mode_idx == 1);
    r = uim_settings_page_v2_find_row(&page, "video.vsync");
    CHECK(uim_settings_page_v2_toggle(&page, r) == uim_OK);
    CHECK(uim_settings_page_v2_get_toggle(&page, r, &vsync) == uim_OK);
    CHECK(vsync == false);
    r = uim_settings_page_v2_find_row(&page, "audio.music");
    CHECK(uim_settings_page_v2_step(&page, r, 10) == uim_OK);
    CHECK(uim_settings_page_v2_get_slider(&page, r, &music) == uim_OK);
    CHECK_NEAR(music, 70.0, 1e-9);

    /* Cancel restores the committed baseline. 取消回到已提交基线。 */
    CHECK(uim_settings_page_v2_cancel(&page) == uim_OK);
    CHECK(uim_settings_page_v2_is_dirty(&page) == false);

    /* Mutate music, apply dispatches only the changed row with APPLY source. */
    r = uim_settings_page_v2_find_row(&page, "audio.music");
    CHECK(uim_settings_page_v2_set_slider(&page, r, 70.0) == uim_OK);
    CHECK(uim_settings_page_v2_apply(&page) == uim_OK);
    CHECK(uim_settings_page_v2_is_dirty(&page) == false);
    CHECK(sink.calls == 1);
    CHECK(strcmp(sink.records[0].action, "setting.audio.music_volume") == 0);
    CHECK_NEAR(sink.records[0].value, 70.0, 1e-9);
    CHECK(sink.records[0].source == uim_VALUE_SOURCE_APPLY);

    /* Reset back to defaults, marked dirty. 重置回默认并置脏。 */
    CHECK(uim_settings_page_v2_reset(&page) == uim_OK);
    CHECK(uim_settings_page_v2_is_dirty(&page) == true);

    /* Pointer: Apply button hit returns 1; hit rect from document node.
     * 指针命中 Apply 按钮返回 1；命中区来自文档节点。 */
    CHECK(uim_settings_page_v2_pointer(&page, 1134.0f, 668.0f,
                                        UIM_SETTINGS_POINTER_DOWN, 0) == 1);

    /* Pointer: tab label hit switches to Audio; slider drag sets value from track.
     * 指针命中标签切到 Audio；滑块拖拽按轨道位置取值。 */
    CHECK(uim_settings_page_v2_pointer(&page, 300.0f, 20.0f,
                                        UIM_SETTINGS_POINTER_DOWN, 0) == 0);
    CHECK(uim_settings_page_v2_active_tab(&page) == 2);
    r = uim_settings_page_v2_find_row(&page, "audio.master");
    CHECK(uim_settings_page_v2_pointer(&page, 610.0f, 320.0f,
                                        UIM_SETTINGS_POINTER_DOWN, 0) == 0);
    CHECK(uim_settings_page_v2_pointer(&page, 360.0f, 320.0f,
                                        UIM_SETTINGS_POINTER_MOVE, 0) == 0);
    CHECK(uim_settings_page_v2_get_slider(&page, r, &master) == uim_OK);
    CHECK_NEAR(master, 0.0, 1e-9);
    CHECK(uim_settings_page_v2_pointer(&page, 360.0f, 320.0f,
                                        UIM_SETTINGS_POINTER_UP, 0) == 0);

    /* Keyboard navigation. 键盘导航。 */
    CHECK(uim_settings_page_v2_switch_tab(&page, 0) == uim_OK);
    CHECK(uim_settings_page_v2_handle_key(&page, UIM_SETTINGS_KEY_TAB) == 0);
    CHECK(uim_settings_page_v2_active_tab(&page) == 1);
    /* Graphics 标签只有 1 行，DOWN 在末行钳制，焦点保持 0。 */
    CHECK(uim_settings_page_v2_handle_key(&page, UIM_SETTINGS_KEY_DOWN) == 0);
    CHECK(uim_settings_page_v2_focus_row(&page) == 0);
    CHECK(uim_settings_page_v2_handle_key(&page, UIM_SETTINGS_KEY_TAB) == 0);
    CHECK(uim_settings_page_v2_active_tab(&page) == 2);
    CHECK(uim_settings_page_v2_handle_key(&page, UIM_SETTINGS_KEY_DOWN) == 0);
    CHECK(uim_settings_page_v2_focus_row(&page) == 1);
    CHECK(uim_settings_page_v2_handle_key(&page, UIM_SETTINGS_KEY_ESCAPE) == -1);

    uim_settings_page_v2_destroy(&page);
}

/* Dynamic dropdown options: host supplies the real audio output devices after
 * the page is built; labels are copied into page-owned storage. 动态下拉选项：
 * 页面构建后由宿主提供真实音频输出设备；标签拷贝进页面自有存储。 */
static void test_dynamic_dropdown_options(void) {
    uim_SettingsPageCallbacks cb = { page_on_apply, page_action_exists, NULL };
    uim_SettingsPageV2 page;
    page_sink sink;
    int r, count, idx, i;
    char src[3][UIM_SETTINGS_V2_OPTION_CAP];
    const char *src_opts[3];

    memset(&sink, 0, sizeof(sink));
    cb.user = &sink;
    CHECK(uim_settings_page_v2_init(&page, &cb) == uim_OK);

    /* Default static options on Display Mode. 静态默认选项。 */
    r = uim_settings_page_v2_find_row(&page, "video.mode");
    CHECK(uim_settings_page_v2_dropdown_option_count(&page, r, &count) == uim_OK);
    CHECK(count == 3);
    CHECK(strcmp(uim_settings_page_v2_dropdown_option(&page, r, 0), "Windowed") == 0);
    CHECK(strcmp(uim_settings_page_v2_dropdown_option(&page, r, 1), "Borderless") == 0);
    CHECK(uim_settings_page_v2_dropdown_option(&page, r, 2) != NULL);

    /* Custom three options on Output Device; source buffer stays mutable. 自定义三项，源 buffer 可变。 */
    r = uim_settings_page_v2_find_row(&page, "audio.output");
    CHECK(uim_settings_page_v2_dropdown_option_count(&page, r, &count) == uim_OK);
    CHECK(count == 2);
    snprintf(src[0], sizeof(src[0]), "Speakers");
    snprintf(src[1], sizeof(src[1]), "Headphones");
    snprintf(src[2], sizeof(src[2]), "HDMI Output");
    for (i = 0; i < 3; ++i) src_opts[i] = src[i];
    CHECK(uim_settings_page_v2_set_dropdown_options(&page, r, src_opts, 3) == uim_OK);
    CHECK(uim_settings_page_v2_dropdown_option_count(&page, r, &count) == uim_OK);
    CHECK(count == 3);
    CHECK(strcmp(uim_settings_page_v2_dropdown_option(&page, r, 0), "Speakers") == 0);
    CHECK(strcmp(uim_settings_page_v2_dropdown_option(&page, r, 1), "Headphones") == 0);
    CHECK(strcmp(uim_settings_page_v2_dropdown_option(&page, r, 2), "HDMI Output") == 0);

    /* Source buffer overwritten after the copy; owned labels survive. 源 buffer 改写后自有拷贝仍正确。 */
    memset(src[0], 'x', sizeof(src[0]) - 1);
    CHECK(strcmp(uim_settings_page_v2_dropdown_option(&page, r, 0), "Speakers") == 0);

    /* Selection kept at 0; pick custom item 2, apply dispatches the new index. 选中保持 0；选第 3 项后 apply 回调索引 2。 */
    CHECK(uim_settings_page_v2_get_dropdown(&page, r, &idx) == uim_OK);
    CHECK(idx == 0);
    CHECK(uim_settings_page_v2_select(&page, r, 2) == uim_OK);
    CHECK(uim_settings_page_v2_apply(&page) == uim_OK);
    CHECK(sink.calls == 1);
    CHECK(strcmp(sink.records[0].action, "setting.audio.output_device") == 0);
    CHECK((int)sink.records[0].value == 2);

    /* Clamp: selected 2 on Display Mode, then shrink to two options -> clamp 0. 钳位：先选 2，缩到 2 项后钳到 0。 */
    r = uim_settings_page_v2_find_row(&page, "video.mode");
    CHECK(uim_settings_page_v2_select(&page, r, 2) == uim_OK);
    {
        const char *shrunk[2] = { "A", "B" };
        CHECK(uim_settings_page_v2_set_dropdown_options(&page, r, shrunk, 2) == uim_OK);
        CHECK(uim_settings_page_v2_get_dropdown(&page, r, &idx) == uim_OK);
        CHECK(idx == 0);
        CHECK(uim_settings_page_v2_dropdown_option_count(&page, r, &count) == uim_OK);
        CHECK(count == 2);
        CHECK(strcmp(uim_settings_page_v2_dropdown_option(&page, r, 1), "B") == 0);
    }

    /* Large device list: Default + 32 endpoints = 33, then up to the 64-option cap.
     * 大设备列表：Default + 32 端点 = 33，再到 64 项上限。 */
    r = uim_settings_page_v2_find_row(&page, "audio.output");
    {
        const char *big[65];
        char big_names[65][UIM_SETTINGS_V2_OPTION_CAP];
        int k;
        for (k = 0; k < 65; ++k) {
            snprintf(big_names[k], sizeof(big_names[k]), "device-%d", k);
            big[k] = big_names[k];
        }
        /* 33 options: Default + 32 endpoints. */
        CHECK(uim_settings_page_v2_set_dropdown_options(&page, r, big, 33) == uim_OK);
        CHECK(uim_settings_page_v2_dropdown_option_count(&page, r, &count) == uim_OK);
        CHECK(count == 33);
        CHECK(strcmp(uim_settings_page_v2_dropdown_option(&page, r, 32), "device-32") == 0);
        CHECK(uim_settings_page_v2_select(&page, r, 32) == uim_OK);
        CHECK(uim_settings_page_v2_get_dropdown(&page, r, &idx) == uim_OK);
        CHECK(idx == 32);
        CHECK(uim_settings_page_v2_apply(&page) == uim_OK);
        CHECK(sink.calls == 2);
        CHECK((int)sink.records[1].value == 32);

        /* 64 options, at the cap. 64 项，达到上限。 */
        CHECK(uim_settings_page_v2_set_dropdown_options(&page, r, big, 64) == uim_OK);
        CHECK(uim_settings_page_v2_dropdown_option_count(&page, r, &count) == uim_OK);
        CHECK(count == 64);
        CHECK(strcmp(uim_settings_page_v2_dropdown_option(&page, r, 63), "device-63") == 0);

        /* 65 options exceed the cap -> ARGUMENT, state unchanged (still 64).
         * 65 项超上限 -> ARGUMENT，状态不变（仍 64）。 */
        CHECK(uim_settings_page_v2_set_dropdown_options(&page, r, big, 65)
              == uim_ERR_ARGUMENT);
        CHECK(uim_settings_page_v2_dropdown_option_count(&page, r, &count) == uim_OK);
        CHECK(count == 64);
    }

    /* Invalid params leave state untouched. 非法参数不改状态。 */
    {
        const char *bad[2] = { "X", "Y" };
        int before;
        char longlabel[UIM_SETTINGS_V2_OPTION_CAP + 2];
        const char *longopt[1] = { longlabel };
        CHECK(uim_settings_page_v2_get_dropdown(&page, r, &idx) == uim_OK);
        before = idx;
        CHECK(uim_settings_page_v2_set_dropdown_options(&page, r, NULL, 2) == uim_ERR_ARGUMENT);
        CHECK(uim_settings_page_v2_set_dropdown_options(&page, r, bad, 0) == uim_ERR_ARGUMENT);
        CHECK(uim_settings_page_v2_set_dropdown_options(&page, r, bad,
                                                      UIM_SETTINGS_V2_MAX_OPTIONS + 1)
              == uim_ERR_ARGUMENT);
        /* non-dropdown slider row (DPI sensitivity) */
        CHECK(uim_settings_page_v2_set_dropdown_options(&page, 5, bad, 2) == uim_ERR_ARGUMENT);
        /* out-of-range row index */
        CHECK(uim_settings_page_v2_set_dropdown_options(&page, 99, bad, 2) == uim_ERR_ARGUMENT);
        /* label longer than the option cap */
        memset(longlabel, 'z', sizeof(longlabel) - 1);
        longlabel[sizeof(longlabel) - 1] = '\0';
        CHECK(uim_settings_page_v2_set_dropdown_options(&page, r, longopt, 1) == uim_ERR_ARGUMENT);
        CHECK(uim_settings_page_v2_get_dropdown(&page, r, &idx) == uim_OK);
        CHECK(idx == before);
    }

    uim_settings_page_v2_destroy(&page);
}
static uim_LayoutDocument *build_code_document(void) {
    uim_LayoutDocument *doc = uim_layout_document_create();
    uim_LayoutDocumentNode n;
    if (!doc) return NULL;
    if (uim_layout_document_set_document_id(doc, "settings-v2-doc") != uim_OK) goto fail;
    if (uim_layout_document_add_page(doc, "settings") != uim_OK) goto fail;
    if (uim_layout_document_set_layout_revision(doc, 7u) != uim_OK) goto fail;

    n = v2_desc(UIM_SETTINGS_V2_NODE_PAGE, "", "container", NULL, 0, 0, 1200, 680, NULL);
    if (v2_add(doc, &n) != uim_OK) goto fail;
    n = v2_desc(UIM_SETTINGS_V2_NODE_TABS, UIM_SETTINGS_V2_NODE_PAGE, "container", NULL,
                0, 0, 1200, 40, NULL);
    if (v2_add(doc, &n) != uim_OK) goto fail;
    n = v2_desc(UIM_SETTINGS_V2_NODE_VIDEO_TAB, UIM_SETTINGS_V2_NODE_TABS, "label", NULL,
                0, 0, 160, 40, NULL);
    if (v2_add(doc, &n) != uim_OK) goto fail;
    n = v2_desc(UIM_SETTINGS_V2_NODE_ROW, UIM_SETTINGS_V2_NODE_PAGE, "container",
                UIM_SETTINGS_V2_ACTION_DPI_MULTIPLIER, 20, 120, 1160, 32,
                "min=0.05;max=20;step=0.05;precision=2");
    if (v2_add(doc, &n) != uim_OK) goto fail;
    n = v2_desc(UIM_SETTINGS_V2_NODE_LABEL, UIM_SETTINGS_V2_NODE_ROW, "label", NULL,
                20, 0, 300, 32, NULL);
    if (v2_add(doc, &n) != uim_OK) goto fail;
    n = v2_desc(UIM_SETTINGS_V2_NODE_NUMERIC, UIM_SETTINGS_V2_NODE_ROW, "numeric_field",
                UIM_SETTINGS_V2_ACTION_DPI_MULTIPLIER, 340, 0, 120, 32,
                "min=0.05;max=20;step=0.05;precision=2");
    if (v2_add(doc, &n) != uim_OK) goto fail;
    n = v2_desc(UIM_SETTINGS_V2_NODE_SLIDER, UIM_SETTINGS_V2_NODE_ROW, "slider",
                UIM_SETTINGS_V2_ACTION_DPI_MULTIPLIER, 480, 0, 320, 32,
                "min=0.05;max=20;step=0.05;precision=2");
    if (v2_add(doc, &n) != uim_OK) goto fail;
    n = v2_desc(UIM_SETTINGS_V2_NODE_STEPPER, UIM_SETTINGS_V2_NODE_ROW, "stepper",
                UIM_SETTINGS_V2_ACTION_DPI_MULTIPLIER, 820, 0, 120, 32,
                "min=0.05;max=20;step=0.05;precision=2");
    if (v2_add(doc, &n) != uim_OK) goto fail;
    n = v2_desc(UIM_SETTINGS_V2_NODE_RESET, UIM_SETTINGS_V2_NODE_ROW, "button",
                UIM_SETTINGS_V2_ACTION_DPI_MULTIPLIER, 960, 0, 120, 32, NULL);
    if (v2_add(doc, &n) != uim_OK) goto fail;
    return doc;
fail:
    uim_layout_document_destroy(doc);
    return NULL;
}

/* ---- Fixture file loader (skipped when the file is unreachable) --------- */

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

static bool path_exists(const char *path) {
    FILE *f = fopen(path, "rb");
    if (f) fclose(f);
    return f != NULL;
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
        if (path_exists(out)) return true;
    }
    for (i = 0u; rel[i] != NULL; ++i) {
        snprintf(out, cap, "%s/%s", rel[i], name);
        if (path_exists(out)) return true;
    }
    snprintf(out, cap, "C:/Users/user/Documents/GitHub/UIM/tests/fixtures/settings_v2/%s",
             name);
    return path_exists(out);
}

int main(void) {
    uim_LayoutCallbacks cb;
    uim_LayoutDiag diags[16];
    size_t diag_count = 0u;
    uim_LayoutReport report;
    uim_SettingsV2 v2;
    apply_sink sink = { 0, 0.0, uim_VALUE_SOURCE_PROGRAM };
    uim_SettingsV2Callbacks callbacks;
    double value = 0.0, lo = 0.0, hi = 0.0, step = 0.0;
    int precision = -1;
    char text[64];
    const uim_GameDpi *dpi;
    uim_LayoutDocument *doc = build_code_document();

    CHECK(doc != NULL);
    if (!doc) return failures;

    callbacks.on_apply = test_on_apply;
    callbacks.action_exists = test_action_exists;
    callbacks.user = &sink;

    /* --- Document loads and validates (Target + Semantic, registered action). */
    cb.action_exists = test_action_exists;
    cb.component_supported = test_component_supported;
    cb.ctx = NULL;
    CHECK(uim_layout_document_validate(doc, &cb, diags, 16u, &diag_count, &report)
          == uim_OK);
    CHECK(report.status == UIM_LAYOUT_NORMAL);
    CHECK(report.error_count == 0u);
    CHECK(uim_layout_document_layout_revision(doc) == 7u);

    /* --- Init: baseline 1.0, PROGRAM source, clean, no business value read. */
    CHECK(uim_settings_v2_init(&v2, doc, &callbacks) == uim_OK);
    CHECK(uim_settings_v2_get_value(&v2, &value) == uim_OK);
    CHECK_NEAR(value, 1.0, 1e-12);
    CHECK(uim_settings_v2_get_source(&v2) == uim_VALUE_SOURCE_PROGRAM);
    CHECK(uim_settings_v2_is_dirty(&v2) == false);
    CHECK(uim_settings_v2_get_range(&v2, &lo, &hi, &step, &precision) == uim_OK);
    CHECK_NEAR(lo, uim_INPUT_SCALE_SENSITIVITY_MIN, 1e-9);
    CHECK_NEAR(hi, uim_INPUT_SCALE_SENSITIVITY_MAX, 1e-12);
    CHECK_NEAR(step, 0.05, 1e-12);
    CHECK(precision == 2);
    dpi = uim_settings_v2_game_dpi(&v2);
    CHECK(dpi != NULL);
    CHECK_NEAR(dpi->multiplier, 1.0f, 1e-6f);

    /* --- Numeric commit: legal text lands with USER source, mirrors sync. --- */
    CHECK(uim_settings_v2_numeric_commit(&v2, "1.25", 4u) == uim_OK);
    CHECK(uim_settings_v2_get_value(&v2, &value) == uim_OK);
    CHECK_NEAR(value, 1.25, 1e-12);
    CHECK(uim_settings_v2_get_source(&v2) == uim_VALUE_SOURCE_USER);
    CHECK_NEAR(uim_settings_v2_slider_value(&v2), 1.25f, 1e-6f);
    CHECK_NEAR(v2.stepper.value, 1.25, 1e-12);
    CHECK_NEAR(v2.numeric.value, 1.25, 1e-12);
    CHECK(uim_settings_v2_get_numeric_text(&v2, text, sizeof(text)) == uim_OK);
    CHECK(strcmp(text, "1.25") == 0);

    /* --- Stepper: one step, all mirrors follow without recursion. ---------- */
    CHECK(uim_settings_v2_stepper_step(&v2, 1) == uim_OK);
    CHECK(uim_settings_v2_get_value(&v2, &value) == uim_OK);
    CHECK_NEAR(value, 1.30, 1e-12);
    CHECK_NEAR(v2.numeric.value, 1.30, 1e-12);
    CHECK_NEAR(v2.stepper.value, 1.30, 1e-12);
    CHECK_NEAR(uim_settings_v2_slider_value(&v2), 1.30f, 1e-6f);

    /* --- Slider: float bridge writes the canonical model. ------------------ */
    CHECK(uim_settings_v2_slider_set(&v2, 1.5f) == uim_OK);
    CHECK(uim_settings_v2_get_value(&v2, &value) == uim_OK);
    CHECK_NEAR(value, 1.5, 1e-12);
    CHECK_NEAR(v2.numeric.value, 1.5, 1e-12);
    CHECK_NEAR(v2.stepper.value, 1.5, 1e-12);

    /* --- Mid-edit fragments and junk: rejected, model untouched, no callback. */
    CHECK(uim_settings_v2_numeric_commit(&v2, "-", 1u) == uim_ERR_TYPE);
    CHECK(uim_settings_v2_numeric_commit(&v2, "0.", 2u) == uim_ERR_TYPE);
    CHECK(uim_settings_v2_numeric_commit(&v2, ".", 1u) == uim_ERR_TYPE);
    CHECK(uim_settings_v2_numeric_commit(&v2, "", 0u) == uim_ERR_TYPE);
    CHECK(uim_settings_v2_numeric_commit(&v2, "abc", 3u) == uim_ERR_TYPE);
    CHECK(uim_settings_v2_numeric_commit(&v2, "1.5x", 4u) == uim_ERR_TYPE);
    CHECK(uim_settings_v2_get_value(&v2, &value) == uim_OK);
    CHECK_NEAR(value, 1.5, 1e-12);
    CHECK(uim_settings_v2_get_source(&v2) == uim_VALUE_SOURCE_USER);

    /* --- Out of range: clamped to the upper bound, still reported. -------- */
    CHECK(uim_settings_v2_numeric_commit(&v2, "30", 2u) == uim_ERR_RANGE);
    CHECK(uim_settings_v2_get_value(&v2, &value) == uim_OK);
    CHECK_NEAR(value, 20.0, 1e-12);

    /* --- Edge clamp: stepper down to the minimum, slider past max clamps. -- */
    CHECK(uim_settings_v2_stepper_step(&v2, -400) == uim_OK);
    CHECK(uim_settings_v2_get_value(&v2, &value) == uim_OK);
    CHECK_NEAR(value, uim_INPUT_SCALE_SENSITIVITY_MIN, 1e-9);
    CHECK(uim_settings_v2_slider_set(&v2, 50000.0f) == uim_ERR_RANGE);
    CHECK_NEAR(uim_settings_v2_slider_value(&v2), 20.0f, 1e-6f);
    CHECK(uim_settings_v2_get_value(&v2, &value) == uim_OK);
    CHECK_NEAR(value, 20.0, 1e-12);

    /* --- Reset: restore the factory default, RESET source. --------------- */
    CHECK(uim_settings_v2_reset(&v2) == uim_OK);
    CHECK(uim_settings_v2_get_value(&v2, &value) == uim_OK);
    CHECK_NEAR(value, 1.0, 1e-12);
    CHECK(uim_settings_v2_get_source(&v2) == uim_VALUE_SOURCE_RESET);
    CHECK_NEAR(v2.numeric.value, 1.0, 1e-12);
    CHECK_NEAR(v2.stepper.value, 1.0, 1e-12);
    CHECK_NEAR(uim_settings_v2_slider_value(&v2), 1.0f, 1e-6f);
    CHECK(uim_settings_v2_is_dirty(&v2) == false);

    /* --- Apply: pending value lands in the owned game dpi, APPLY source. ---- */
    CHECK(uim_settings_v2_numeric_commit(&v2, "1.4", 3u) == uim_OK);
    CHECK(uim_settings_v2_is_dirty(&v2) == true);
    CHECK(uim_settings_v2_apply(&v2) == uim_OK);
    dpi = uim_settings_v2_game_dpi(&v2);
    CHECK(dpi != NULL);
    CHECK_NEAR(dpi->multiplier, 1.4f, 1e-6f);
    CHECK(uim_settings_v2_get_source(&v2) == uim_VALUE_SOURCE_APPLY);
    CHECK(uim_settings_v2_is_dirty(&v2) == false);
    CHECK(sink.calls == 1);
    CHECK_NEAR(sink.last_multiplier, 1.4, 1e-12);
    CHECK(sink.last_source == uim_VALUE_SOURCE_APPLY);

    /* --- Cancel: pending 1.6 discarded back to the committed 1.4. --------- */
    CHECK(uim_settings_v2_numeric_commit(&v2, "1.6", 3u) == uim_OK);
    CHECK(uim_settings_v2_is_dirty(&v2) == true);
    CHECK(uim_settings_v2_cancel(&v2) == uim_OK);
    CHECK(uim_settings_v2_get_value(&v2, &value) == uim_OK);
    CHECK_NEAR(value, 1.4, 1e-12);

    /* --- Unregistered action: Semantic ERROR on the other side. ------------ */
    {
        uim_LayoutDocument *bad = uim_layout_document_create();
        if (bad) {
            uim_LayoutDocumentNode bad_node;
            uim_LayoutDiag bad_diags[8];
            size_t bad_count = 0u;
            uim_LayoutReport bad_report;
            if (uim_layout_document_add_page(bad, "settings") == uim_OK) {
                bad_node = v2_desc("x.unknown", "", "slider", "setting.unknown",
                                   0, 0, 100, 32, "min=0;max=1;step=0.1");
                (void)v2_add(bad, &bad_node);
                CHECK(uim_layout_document_validate(bad, &cb, bad_diags, 8u,
                                                   &bad_count, &bad_report) == uim_OK);
                CHECK(bad_report.status == UIM_LAYOUT_FAILED);
            }
            uim_layout_document_destroy(bad);
        }
    }

    /* --- The layout section never carries the current business value. ------ */
    {
        unsigned char *section = NULL;
        size_t section_size = 0u;
        bool has_value_key = false;
        size_t i;
        CHECK(uim_layout_document_encode_section(doc, &section, &section_size) == uim_OK);
        if (section) {
            /* The pending multiplier 1.4 / applied 1.4 must not appear in the
             * serialized section; the document keeps meta only. 暂存/应用的倍率
             * 不出现在序列化节中；文档只保留元数据。 */
            CHECK(strstr((const char *)section, "1.4") == NULL);
            CHECK(strstr((const char *)section, "1.6") == NULL);
            free(section);
        }
        for (i = 0u; i < uim_layout_document_node_count(doc); ++i) {
            uim_LayoutDocumentNode node;
            size_t k;
            if (uim_layout_document_get_node(doc, i, &node) != uim_OK) continue;
            for (k = 0u; k < node.meta_count; ++k) {
                if (strcmp(node.meta[k].key, "value") == 0 ||
                    strcmp(node.meta[k].key, "current") == 0 ||
                    strcmp(node.meta[k].key, "multiplier") == 0) {
                    has_value_key = true;
                }
            }
        }
        CHECK(has_value_key == false);
    }

    /* --- Fixture file: decode when reachable; otherwise the code-built doc
     * already exercises the same model. fixture 可达时解码；否则代码构建文档已等价覆盖。 */
    {
        char path[1024];
        char *bytes = NULL;
        size_t bytes_size = 0u;
        if (resolve_fixture(path, sizeof(path), "settings_v2.uirj") &&
            read_whole_file(path, &bytes, &bytes_size)) {
            uim_LayoutDocument *fixture = NULL;
            uim_LayoutDiag f_diags[16];
            size_t f_count = 0u;
            uim_LayoutReport f_report;
            CHECK(uim_layout_document_decode_uirj_text(
                      (const unsigned char *)bytes, bytes_size, &fixture,
                      f_diags, 16u, &f_count, &f_report) == uim_OK);
            CHECK(fixture != NULL);
            if (fixture) {
                CHECK(uim_layout_document_layout_revision(fixture) == 7u);
                CHECK(uim_layout_document_node_count(fixture) == 9u);
                CHECK(uim_layout_document_validate(fixture, &cb, f_diags, 16u,
                                                   &f_count, &f_report) == uim_OK);
                CHECK(f_report.error_count == 0u);
                uim_layout_document_destroy(fixture);
            }
            free(bytes);
        }
    }

    test_full_page();
    test_dynamic_dropdown_options();

    uim_settings_v2_destroy(&v2);
    uim_layout_document_destroy(doc);

    if (failures == 0) printf("UIM settings v2 contract: ALL PASS\n");
    else printf("%d failures\n", failures);
    return failures;
}
