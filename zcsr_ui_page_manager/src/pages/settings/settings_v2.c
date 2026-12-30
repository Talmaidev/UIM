/* settings_v2.c — document-driven settings row v2 implementation.
 *
 * See ui_settings_v2.h for the contract. This translation unit is compiled
 * directly into the consumers (test / golden) that instantiate the row; the
 * page-manager static source list is owned by the frozen CMake wiring.
 *
 * 见 ui_settings_v2.h 的契约。本实现由消费方（测试 / golden）直接编译进 TU；
 * page-manager 静态源清单归冻结的 CMake 接线管理。
 */
#include "../../../include/zcsr_ui_page_manager/ui_settings_v2.h"

#include "uim_input_scale.h"
#include "uim_format.h"
#include "uim_component_manager.h"
#include "uim_component_registry.h"
#include "uim_layout_document.h"

#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* Fallback display metadata when the layout document omits a piece. 文档缺省时的
 * 呈现元数据回落值（与 uim_input_scale 灵敏度范围一致）。 */
#define UIM_SETTINGS_V2_DEFAULT_STEP 0.05
#define UIM_SETTINGS_V2_DEFAULT_PRECISION 2
#define UIM_SETTINGS_V2_DEFAULT_VALUE 1.0
#define UIM_SETTINGS_V2_DRIVER_DPI 96.0f

/* ---- Internal helpers / 内部辅助 ---------------------------------------- */

static bool v2_meta_double(const uim_LayoutDocumentNode *node, const char *key,
                          double *out) {
    uint32_t i;
    if (!node || !out) return false;
    for (i = 0u; i < node->meta_count; ++i) {
        if (strcmp(node->meta[i].key, key) == 0) {
            char *end = NULL;
            double parsed = 0.0;
            errno = 0;
            parsed = strtod(node->meta[i].value, &end);
            if (end != node->meta[i].value + strlen(node->meta[i].value) ||
                isnan(parsed) || isinf(parsed)) return false;
            *out = parsed;
            return true;
        }
    }
    return false;
}

static bool v2_meta_int(const uim_LayoutDocumentNode *node, const char *key, int *out) {
    double value;
    if (!v2_meta_double(node, key, &value)) return false;
    if (value < 0.0 || value > 1e9) return false;
    *out = (int)value;
    return true;
}

/* Pull the row's presentation metadata straight from the document model.
 * The nodes are matched by stable id; a missing node or missing key keeps the
 * fallback. 从文档模型读取行呈现元数据；节点或键缺失时回落默认值。 */
static void v2_read_meta(const uim_LayoutDocument *doc, double *lo, double *hi,
                        double *step, int *precision) {
    size_t i, count;
    uim_LayoutDocumentNode match;
    bool found = false;
    *lo = uim_INPUT_SCALE_SENSITIVITY_MIN;
    *hi = uim_INPUT_SCALE_SENSITIVITY_MAX;
    *step = UIM_SETTINGS_V2_DEFAULT_STEP;
    *precision = UIM_SETTINGS_V2_DEFAULT_PRECISION;
    if (!doc) return;

    count = uim_layout_document_node_count(doc);
    for (i = 0u; i < count; ++i) {
        uim_LayoutDocumentNode node;
        if (uim_layout_document_get_node(doc, i, &node) != uim_OK) continue;
        if (strcmp(node.node_id, UIM_SETTINGS_V2_NODE_ROW) == 0 ||
            strcmp(node.node_id, UIM_SETTINGS_V2_NODE_NUMERIC) == 0) {
            match = node;
            found = true;
            break;
        }
    }
    if (!found) return;
    {
        double v;
        int p;
        if (v2_meta_double(&match, "min", &v)) *lo = v;
        if (v2_meta_double(&match, "max", &v)) *hi = v;
        if (v2_meta_double(&match, "step", &v)) *step = v;
        if (v2_meta_int(&match, "precision", &p)) *precision = p;
    }
}

/* Listener: the model owns the reentrancy guard. The other mirrors are
 * back-written directly; they never write back into the model here, so there
 * is no recursive dispatch. 模型持有重入守卫；其余控件镜像直接回写，此处不再
 * 反向写模型，避免递归派发。 */
static void v2_on_model_sync(void *user, const uim_ValueModelEvent *event) {
    uim_SettingsV2 *v2 = (uim_SettingsV2 *)user;
    if (!v2 || !event) return;
    (void)uim_numeric_field_set_value(&v2->numeric, event->value);
    (void)uim_slider_set_value(&v2->slider, (float)event->value);
    (void)uim_stepper_set_value(&v2->stepper, event->value);
    v2->slider.dragging = event->dragging;
}

/* ---- Lifecycle / 生命周期 ---------------------------------------------- */

uim_Result uim_settings_v2_init(uim_SettingsV2 *v2, const uim_LayoutDocument *doc,
                                const uim_SettingsV2Callbacks *callbacks) {
    double lo, hi, step;
    int precision;
    uim_Result rc;
    if (!v2) return uim_ERR_ARGUMENT;
    memset(v2, 0, sizeof(*v2));
    v2->doc = doc;
    if (callbacks) {
        v2->callbacks = *callbacks;
    } else {
        v2->callbacks.on_apply = NULL;
        v2->callbacks.action_exists = NULL;
        v2->callbacks.user = NULL;
    }

    v2_read_meta(doc, &lo, &hi, &step, &precision);
    if (!(lo < hi) || !(step > 0.0) || precision < 0) return uim_ERR_ARGUMENT;

    rc = uim_value_model_init(&v2->model, lo, hi, step, UIM_SETTINGS_V2_DEFAULT_VALUE,
                              UIM_SETTINGS_V2_DEFAULT_VALUE, precision);
    if (rc != uim_OK) return rc;

    rc = uim_numeric_field_init(&v2->numeric, uim_NUMERIC_FLOAT, lo, hi,
                                UIM_SETTINGS_V2_DEFAULT_VALUE, step);
    if (rc != uim_OK) return rc;
    rc = uim_slider_init(&v2->slider, (float)lo, (float)hi,
                         (float)UIM_SETTINGS_V2_DEFAULT_VALUE, (float)step);
    if (rc != uim_OK) return rc;
    rc = uim_stepper_init(&v2->stepper, lo, hi, UIM_SETTINGS_V2_DEFAULT_VALUE, step);
    if (rc != uim_OK) return rc;
    rc = uim_game_dpi_init(&v2->dpi, UIM_SETTINGS_V2_DRIVER_DPI);
    if (rc != uim_OK) return rc;

    rc = uim_value_model_add_listener(&v2->model, v2_on_model_sync, v2);
    if (rc != uim_OK) return rc;

    v2->initialized = true;
    return uim_OK;
}

void uim_settings_v2_destroy(uim_SettingsV2 *v2) {
    if (!v2) return;
    if (v2->initialized) {
        (void)uim_value_model_remove_listener(&v2->model, v2_on_model_sync, v2);
    }
    memset(v2, 0, sizeof(*v2));
}

/* ---- Widget entry points / 控件入口 ------------------------------------- */

uim_Result uim_settings_v2_numeric_commit(uim_SettingsV2 *v2, const char *text,
                                         size_t bytes) {
    if (!v2 || !v2->initialized) return uim_ERR_ARGUMENT;
    /* parse_text rejects mid-edit fragments and junk before touching the model;
     * the listener back-writes the mirrors on success. parse_text 先拒绝编辑中片段
     * 与非法文本；成功后由监听回写镜像。 */
    return uim_value_model_parse_text(&v2->model, text, bytes, NULL);
}

uim_Result uim_settings_v2_stepper_step(uim_SettingsV2 *v2, int delta) {
    uim_Result rc;
    if (!v2 || !v2->initialized) return uim_ERR_ARGUMENT;
    if (delta == 0) return uim_OK;
    rc = uim_stepper_step(&v2->stepper, delta);
    /* The stepper mirror already clamped; push the mirrored value to the model.
     * 步进镜像已钳制；把镜像值送入模型。 */
    (void)rc;
    return uim_value_model_set_value(&v2->model, v2->stepper.value,
                                     uim_VALUE_SOURCE_USER);
}

uim_Result uim_settings_v2_slider_begin_drag(uim_SettingsV2 *v2) {
    if (!v2 || !v2->initialized) return uim_ERR_ARGUMENT;
    return uim_value_model_begin_drag(&v2->model);
}

uim_Result uim_settings_v2_slider_set(uim_SettingsV2 *v2, float value) {
    if (!v2 || !v2->initialized) return uim_ERR_ARGUMENT;
    return uim_value_model_set_slider_float(&v2->model, value, uim_VALUE_SOURCE_USER);
}

uim_Result uim_settings_v2_slider_end_drag(uim_SettingsV2 *v2) {
    if (!v2 || !v2->initialized) return uim_ERR_ARGUMENT;
    return uim_value_model_end_drag(&v2->model);
}

uim_Result uim_settings_v2_reset(uim_SettingsV2 *v2) {
    if (!v2 || !v2->initialized) return uim_ERR_ARGUMENT;
    return uim_value_model_reset(&v2->model);
}

uim_Result uim_settings_v2_apply(uim_SettingsV2 *v2) {
    double pending;
    uim_Result drc, rc;
    if (!v2 || !v2->initialized) return uim_ERR_ARGUMENT;
    if (uim_value_model_get_value(&v2->model, &pending) != uim_OK)
        return uim_ERR_STATE;

    /* Write the pending multiplier into the owned game dpi facade. 把暂存倍率
     * 写入自有 game dpi 外观。 */
    drc = uim_game_dpi_set_multiplier(&v2->dpi, (float)pending);
    /* Commit the model baseline; the APPLY source tag records this stage. 提交模型
     * 基线，APPLY 来源标签记录该阶段。 */
    rc = uim_value_model_commit(&v2->model);
    if (v2->callbacks.on_apply) {
        v2->callbacks.on_apply(v2->callbacks.user, pending, uim_VALUE_SOURCE_APPLY);
    }
    return drc != uim_OK ? drc : rc;
}

uim_Result uim_settings_v2_cancel(uim_SettingsV2 *v2) {
    if (!v2 || !v2->initialized) return uim_ERR_ARGUMENT;
    return uim_value_model_cancel(&v2->model);
}

/* ---- Queries / 查询 ----------------------------------------------------- */

uim_Result uim_settings_v2_get_value(const uim_SettingsV2 *v2, double *out) {
    if (!v2 || !v2->initialized || !out) return uim_ERR_ARGUMENT;
    return uim_value_model_get_value(&v2->model, out);
}

uim_Result uim_settings_v2_get_range(const uim_SettingsV2 *v2, double *out_min,
                                     double *out_max, double *out_step, int *out_precision) {
    if (!v2 || !v2->initialized) return uim_ERR_ARGUMENT;
    return uim_value_model_get_range(&v2->model, out_min, out_max, out_step,
                                     out_precision);
}

uim_ValueSource uim_settings_v2_get_source(const uim_SettingsV2 *v2) {
    if (!v2 || !v2->initialized) return uim_VALUE_SOURCE_PROGRAM;
    return uim_value_model_get_source(&v2->model);
}

bool uim_settings_v2_is_dirty(const uim_SettingsV2 *v2) {
    if (!v2 || !v2->initialized) return false;
    return uim_value_model_is_dirty(&v2->model);
}

float uim_settings_v2_slider_value(const uim_SettingsV2 *v2) {
    float out = 0.0f;
    if (!v2 || !v2->initialized) return 0.0f;
    (void)uim_value_model_get_slider_float(&v2->model, &out);
    return out;
}

uim_Result uim_settings_v2_get_numeric_text(const uim_SettingsV2 *v2, char *out,
                                           size_t cap) {
    double value;
    double lo, hi, step;
    int precision;
    if (!v2 || !v2->initialized || !out) return uim_ERR_ARGUMENT;
    if (uim_value_model_get_value(&v2->model, &value) != uim_OK) return uim_ERR_STATE;
    if (uim_value_model_get_range(&v2->model, &lo, &hi, &step, &precision) != uim_OK)
        return uim_ERR_STATE;
    return uim_format_fixed(value, (unsigned)precision, false, out, cap);
}

const uim_GameDpi *uim_settings_v2_game_dpi(const uim_SettingsV2 *v2) {
    if (!v2 || !v2->initialized) return NULL;
    return &v2->dpi;
}
/* ====================================================================== */
/* Full document-driven settings page v2. 完整文档驱动设置页 v2。          */

/* ---- Built-in document / 内置布局文档 ---------------------------------- */
/* The built-in UIRJ carries structure, stable node ids, Action bindings and
 * presentation metadata. Business/current values never appear here
 * (DEC-SETTINGS-VALUES-SEPARATION). Runtime/player load it without an external
 * file. 内置 UIRJ 承载结构、稳定节点 ID、Action 绑定与呈现元数据；业务当前值
 * 不出现（DEC-SETTINGS-VALUES-SEPARATION）；runtime/player 无需外部文件即可加载。 */

static const char v2_settings_default_doc[] =
    "UIRJ 3\n"
    "name \"settings-v2\"\n"
    "entry \"settings\"\n"
    "global 7 \"settings-v2.key\" none\n"
    "page 1 \"settings\"\n"
    "layout begin\n"
    "layout schema 1\n"
    "layout revision 1\n"
    "layout document_id \"settings-v2-doc\"\n"
    "layout page \"settings\"\n"
    "lnode \"settings.page\" \"settings\" \"\" \"container\" \"settings page\" visible 1 z 0 child 0 action \"\" rect 0 0 1200 680 anchors 1 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"settings.tabs\" \"settings\" \"settings.page\" \"container\" \"tab bar\" visible 1 z 0 child 0 action \"\" rect 0 0 1200 40 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"settings.tab.video\" \"settings\" \"settings.tabs\" \"label\" \"Video\" visible 1 z 0 child 0 action \"\" rect 0 0 120 40 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"settings.tab.graphics\" \"settings\" \"settings.tabs\" \"label\" \"Graphics\" visible 1 z 0 child 1 action \"\" rect 120 0 120 40 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"settings.tab.audio\" \"settings\" \"settings.tabs\" \"label\" \"Audio\" visible 1 z 0 child 2 action \"\" rect 240 0 120 40 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"settings.tab.interface\" \"settings\" \"settings.tabs\" \"label\" \"Interface\" visible 1 z 0 child 3 action \"\" rect 360 0 140 40 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"video.display.row\" \"settings\" \"settings.page\" \"container\" \"Display row\" visible 1 z 1 child 0 action \"setting.video.display\" rect 20 80 852 32 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"video.display.label\" \"settings\" \"video.display.row\" \"label\" \"Display\" visible 1 z 0 child 0 action \"\" rect 20 0 300 32 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"video.display.control\" \"settings\" \"video.display.row\" \"dropdown\" \"Display control\" visible 1 z 0 child 1 action \"setting.video.display\" rect 360 0 500 32 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"video.mode.row\" \"settings\" \"settings.page\" \"container\" \"Display Mode row\" visible 1 z 1 child 1 action \"setting.video.mode\" rect 20 112 852 32 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"video.mode.label\" \"settings\" \"video.mode.row\" \"label\" \"Display Mode\" visible 1 z 0 child 0 action \"\" rect 20 0 300 32 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"video.mode.control\" \"settings\" \"video.mode.row\" \"dropdown\" \"Display Mode control\" visible 1 z 0 child 1 action \"setting.video.mode\" rect 360 0 500 32 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"video.resolution.row\" \"settings\" \"settings.page\" \"container\" \"Resolution row\" visible 1 z 1 child 2 action \"setting.video.resolution\" rect 20 144 852 32 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"video.resolution.label\" \"settings\" \"video.resolution.row\" \"label\" \"Resolution\" visible 1 z 0 child 0 action \"\" rect 20 0 300 32 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"video.resolution.control\" \"settings\" \"video.resolution.row\" \"dropdown\" \"Resolution control\" visible 1 z 0 child 1 action \"setting.video.resolution\" rect 360 0 500 32 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"video.refresh.row\" \"settings\" \"settings.page\" \"container\" \"Refresh Rate row\" visible 1 z 1 child 3 action \"setting.video.refresh\" rect 20 176 852 32 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"video.refresh.label\" \"settings\" \"video.refresh.row\" \"label\" \"Refresh Rate\" visible 1 z 0 child 0 action \"\" rect 20 0 300 32 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"video.refresh.control\" \"settings\" \"video.refresh.row\" \"dropdown\" \"Refresh Rate control\" visible 1 z 0 child 1 action \"setting.video.refresh\" rect 360 0 500 32 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"video.vsync.row\" \"settings\" \"settings.page\" \"container\" \"V-Sync row\" visible 1 z 1 child 4 action \"setting.video.vsync\" rect 20 208 852 32 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"video.vsync.label\" \"settings\" \"video.vsync.row\" \"label\" \"V-Sync\" visible 1 z 0 child 0 action \"\" rect 20 0 300 32 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"video.vsync.control\" \"settings\" \"video.vsync.row\" \"toggle\" \"V-Sync control\" visible 1 z 0 child 1 action \"setting.video.vsync\" rect 360 0 120 32 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"video.dpi_multiplier.row\" \"settings\" \"settings.page\" \"container\" \"DPI Sensitivity row\" visible 1 z 1 child 5 action \"setting.video.dpi_multiplier\" rect 20 240 852 32 anchors 0 0 0 1 1 0 0 0 0 meta \"min=0.05;max=20;step=0.05;precision=2\"\n"
    "lnode \"video.dpi_multiplier.label\" \"settings\" \"video.dpi_multiplier.row\" \"label\" \"Mouse Sensitivity\" visible 1 z 0 child 0 action \"\" rect 20 0 300 32 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"video.dpi_multiplier.numeric\" \"settings\" \"video.dpi_multiplier.row\" \"numeric_field\" \"DPI numeric\" visible 1 z 0 child 1 action \"setting.video.dpi_multiplier\" rect 360 0 120 32 anchors 0 0 0 1 1 0 0 0 0 meta \"min=0.05;max=20;step=0.05;precision=2\"\n"
    "lnode \"video.dpi_multiplier.slider\" \"settings\" \"video.dpi_multiplier.row\" \"slider\" \"DPI slider\" visible 1 z 0 child 2 action \"setting.video.dpi_multiplier\" rect 500 0 240 32 anchors 0 0 0 1 1 0 0 0 0 meta \"min=0.05;max=20;step=0.05;precision=2\"\n"
    "lnode \"video.dpi_multiplier.stepper\" \"settings\" \"video.dpi_multiplier.row\" \"stepper\" \"DPI stepper\" visible 1 z 0 child 3 action \"setting.video.dpi_multiplier\" rect 760 0 92 32 anchors 0 0 0 1 1 0 0 0 0 meta \"min=0.05;max=20;step=0.05;precision=2\"\n"
    "lnode \"graphics.texture.row\" \"settings\" \"settings.page\" \"container\" \"Texture Quality row\" visible 1 z 1 child 6 action \"setting.graphics.texture\" rect 20 272 852 32 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"graphics.texture.label\" \"settings\" \"graphics.texture.row\" \"label\" \"Texture Quality\" visible 1 z 0 child 0 action \"\" rect 20 0 300 32 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"graphics.texture.control\" \"settings\" \"graphics.texture.row\" \"dropdown\" \"Texture Quality control\" visible 1 z 0 child 1 action \"setting.graphics.texture\" rect 360 0 500 32 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"audio.master.row\" \"settings\" \"settings.page\" \"container\" \"Master Volume row\" visible 1 z 1 child 7 action \"setting.audio.master_volume\" rect 20 304 852 32 anchors 0 0 0 1 1 0 0 0 0 meta \"min=0;max=100;step=1\"\n"
    "lnode \"audio.master.label\" \"settings\" \"audio.master.row\" \"label\" \"Master Volume\" visible 1 z 0 child 0 action \"\" rect 20 0 300 32 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"audio.master.control\" \"settings\" \"audio.master.row\" \"slider\" \"Master Volume control\" visible 1 z 0 child 1 action \"setting.audio.master_volume\" rect 360 0 500 32 anchors 0 0 0 1 1 0 0 0 0 meta \"min=0;max=100;step=1\"\n"
    "lnode \"audio.music.row\" \"settings\" \"settings.page\" \"container\" \"Music Volume row\" visible 1 z 1 child 8 action \"setting.audio.music_volume\" rect 20 336 852 32 anchors 0 0 0 1 1 0 0 0 0 meta \"min=0;max=100;step=1\"\n"
    "lnode \"audio.music.label\" \"settings\" \"audio.music.row\" \"label\" \"Music Volume\" visible 1 z 0 child 0 action \"\" rect 20 0 300 32 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"audio.music.control\" \"settings\" \"audio.music.row\" \"slider\" \"Music Volume control\" visible 1 z 0 child 1 action \"setting.audio.music_volume\" rect 360 0 500 32 anchors 0 0 0 1 1 0 0 0 0 meta \"min=0;max=100;step=1\"\n"
    "lnode \"audio.sfx.row\" \"settings\" \"settings.page\" \"container\" \"SFX Volume row\" visible 1 z 1 child 9 action \"setting.audio.sfx_volume\" rect 20 368 852 32 anchors 0 0 0 1 1 0 0 0 0 meta \"min=0;max=100;step=1\"\n"
    "lnode \"audio.sfx.label\" \"settings\" \"audio.sfx.row\" \"label\" \"SFX Volume\" visible 1 z 0 child 0 action \"\" rect 20 0 300 32 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"audio.sfx.control\" \"settings\" \"audio.sfx.row\" \"slider\" \"SFX Volume control\" visible 1 z 0 child 1 action \"setting.audio.sfx_volume\" rect 360 0 500 32 anchors 0 0 0 1 1 0 0 0 0 meta \"min=0;max=100;step=1\"\n"
    "lnode \"audio.voice.row\" \"settings\" \"settings.page\" \"container\" \"Voice Volume row\" visible 1 z 1 child 10 action \"setting.audio.voice_volume\" rect 20 400 852 32 anchors 0 0 0 1 1 0 0 0 0 meta \"min=0;max=100;step=1\"\n"
    "lnode \"audio.voice.label\" \"settings\" \"audio.voice.row\" \"label\" \"Voice Volume\" visible 1 z 0 child 0 action \"\" rect 20 0 300 32 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"audio.voice.control\" \"settings\" \"audio.voice.row\" \"slider\" \"Voice Volume control\" visible 1 z 0 child 1 action \"setting.audio.voice_volume\" rect 360 0 500 32 anchors 0 0 0 1 1 0 0 0 0 meta \"min=0;max=100;step=1\"\n"
    "lnode \"audio.output.row\" \"settings\" \"settings.page\" \"container\" \"Output Device row\" visible 1 z 1 child 11 action \"setting.audio.output_device\" rect 20 432 852 32 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"audio.output.label\" \"settings\" \"audio.output.row\" \"label\" \"Output Device\" visible 1 z 0 child 0 action \"\" rect 20 0 300 32 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"audio.output.control\" \"settings\" \"audio.output.row\" \"dropdown\" \"Output Device control\" visible 1 z 0 child 1 action \"setting.audio.output_device\" rect 360 0 500 32 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"interface.opacity.row\" \"settings\" \"settings.page\" \"container\" \"Settings Opacity row\" visible 1 z 1 child 12 action \"setting.interface.opacity\" rect 20 464 852 32 anchors 0 0 0 1 1 0 0 0 0 meta \"min=30;max=100;step=5\"\n"
    "lnode \"interface.opacity.label\" \"settings\" \"interface.opacity.row\" \"label\" \"Settings Opacity\" visible 1 z 0 child 0 action \"\" rect 20 0 300 32 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"interface.opacity.control\" \"settings\" \"interface.opacity.row\" \"slider\" \"Settings Opacity control\" visible 1 z 0 child 1 action \"setting.interface.opacity\" rect 360 0 500 32 anchors 0 0 0 1 1 0 0 0 0 meta \"min=30;max=100;step=5\"\n"
    "lnode \"interface.dim.row\" \"settings\" \"settings.page\" \"container\" \"Background Dim row\" visible 1 z 1 child 13 action \"setting.interface.background_dim\" rect 20 496 852 32 anchors 0 0 0 1 1 0 0 0 0 meta \"min=0;max=90;step=1\"\n"
    "lnode \"interface.dim.label\" \"settings\" \"interface.dim.row\" \"label\" \"Background Dim\" visible 1 z 0 child 0 action \"\" rect 20 0 300 32 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"interface.dim.control\" \"settings\" \"interface.dim.row\" \"slider\" \"Background Dim control\" visible 1 z 0 child 1 action \"setting.interface.background_dim\" rect 360 0 500 32 anchors 0 0 0 1 1 0 0 0 0 meta \"min=0;max=90;step=1\"\n"
    "lnode \"settings.button.reset\" \"settings\" \"settings.page\" \"button\" \"Reset\" visible 1 z 2 child 0 action \"\" rect 36 650 140 36 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"settings.button.cancel\" \"settings\" \"settings.page\" \"button\" \"Cancel\" visible 1 z 2 child 1 action \"\" rect 912 650 140 36 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "lnode \"settings.button.apply\" \"settings\" \"settings.page\" \"button\" \"Apply\" visible 1 z 2 child 2 action \"\" rect 1064 650 140 36 anchors 0 0 0 1 1 0 0 0 0 meta \"\"\n"
    "layout end\n";

const char *uim_settings_page_v2_default_document(void) {
    return v2_settings_default_doc;
}

/* ---- Module descriptor mirror / 模块内描述镜像 --------------------------- */

static const char *v2_display_opts[] = { "Display 1" };
static const char *v2_mode_opts[] = { "Windowed", "Borderless", "Fullscreen" };
static const char *v2_res_opts[] = { "1280x720", "1600x900", "1920x1080",
                                     "2560x1440", "3840x2160" };
static const char *v2_refresh_opts[] = { "60Hz", "75Hz", "120Hz", "144Hz",
                                         "165Hz", "240Hz" };
static const char *v2_tex_opts[] = { "Low", "Medium", "High", "Ultra" };
static const char *v2_out_opts[] = { "Default", "Default Device" };

static const uim_SettingsRowDesc v2_video_rows[] = {
    { "video.display", "setting.video.display", "Display",
      UIM_SETTINGS_ROW_DROPDOWN, v2_display_opts, 1, 0.0, 0.0, 0.0, 0.0, false },
    { "video.mode", "setting.video.mode", "Display Mode",
      UIM_SETTINGS_ROW_DROPDOWN, v2_mode_opts, 3, 0.0, 0.0, 0.0, 0.0, false },
    { "video.resolution", "setting.video.resolution", "Resolution",
      UIM_SETTINGS_ROW_DROPDOWN, v2_res_opts, 5, 0.0, 0.0, 0.0, 0.0, false },
    { "video.refresh", "setting.video.refresh", "Refresh Rate",
      UIM_SETTINGS_ROW_DROPDOWN, v2_refresh_opts, 6, 0.0, 0.0, 0.0, 0.0, false },
    { "video.vsync", "setting.video.vsync", "V-Sync",
      UIM_SETTINGS_ROW_TOGGLE, NULL, 0, 0.0, 0.0, 0.0, 0.0, true },
    { "video.dpi_multiplier", "setting.video.dpi_multiplier", "Mouse Sensitivity",
      UIM_SETTINGS_ROW_SLIDER, NULL, 0, 0.05, 20.0, 0.05, 1.0, false },
};
static const uim_SettingsRowDesc v2_graphics_rows[] = {
    { "graphics.texture", "setting.graphics.texture", "Texture Quality",
      UIM_SETTINGS_ROW_DROPDOWN, v2_tex_opts, 4, 0.0, 0.0, 0.0, 2.0, false },
};
static const uim_SettingsRowDesc v2_audio_rows[] = {
    { "audio.master", "setting.audio.master_volume", "Master Volume",
      UIM_SETTINGS_ROW_SLIDER, NULL, 0, 0.0, 100.0, 1.0, 80.0, false },
    { "audio.music", "setting.audio.music_volume", "Music Volume",
      UIM_SETTINGS_ROW_SLIDER, NULL, 0, 0.0, 100.0, 1.0, 60.0, false },
    { "audio.sfx", "setting.audio.sfx_volume", "SFX Volume",
      UIM_SETTINGS_ROW_SLIDER, NULL, 0, 0.0, 100.0, 1.0, 90.0, false },
    { "audio.voice", "setting.audio.voice_volume", "Voice Volume",
      UIM_SETTINGS_ROW_SLIDER, NULL, 0, 0.0, 100.0, 1.0, 100.0, false },
    { "audio.output", "setting.audio.output_device", "Output Device",
      UIM_SETTINGS_ROW_DROPDOWN, v2_out_opts, 2, 0.0, 0.0, 0.0, 0.0, false },
};
static const uim_SettingsRowDesc v2_interface_rows[] = {
    { "interface.opacity", "setting.interface.opacity", "Settings Opacity",
      UIM_SETTINGS_ROW_SLIDER, NULL, 0, 30.0, 100.0, 5.0, 100.0, false },
    { "interface.dim", "setting.interface.background_dim", "Background Dim",
      UIM_SETTINGS_ROW_SLIDER, NULL, 0, 0.0, 90.0, 1.0, 62.0, false },
};
static const uim_SettingsTabDesc v2_tabs[] = {
    { "Video", v2_video_rows, 6 },
    { "Graphics", v2_graphics_rows, 1 },
    { "Audio", v2_audio_rows, 5 },
    { "Interface", v2_interface_rows, 2 },
    { NULL, NULL, 0 },
};

#define V2_PAGE_ROW_CAP 16u

static uim_ComponentId v2_type_id(const char *type) {
    if (strcmp(type, "container") == 0) return uim_COMPONENT_PANEL;
    if (strcmp(type, "label") == 0) return uim_COMPONENT_LABEL;
    if (strcmp(type, "slider") == 0) return uim_COMPONENT_SLIDER;
    if (strcmp(type, "dropdown") == 0) return uim_COMPONENT_DROPDOWN;
    if (strcmp(type, "toggle") == 0) return uim_COMPONENT_TOGGLE;
    if (strcmp(type, "button") == 0) return uim_COMPONENT_BUTTON;
    if (strcmp(type, "separator") == 0) return uim_COMPONENT_SEPARATOR;
    if (strcmp(type, "numeric_field") == 0) return uim_COMPONENT_NUMERIC_FIELD;
    if (strcmp(type, "stepper") == 0) return uim_COMPONENT_STEPPER;
    return 0u;
}

/* Decode the built-in document, mirror its nodes into a manager and resolve the
 * layout. Geometry/hit-testing stay on the manager's document-authoritative
 * rects. 解码内置文档，把节点镜像进管理器并解算布局；几何/命中走管理器的文档
 * 权威矩形。 */
static uim_Result v2_page_build_manager(uim_SettingsPageV2 *page) {
    uim_LayoutDocument *doc = NULL;
    uim_LayoutDiag diags[16];
    size_t diag_count = 0u;
    uim_LayoutReport report;
    UIM_ComponentManagerConfig cfg;
    UIM_ComponentManager *manager = NULL;
    uim_PageId page_id = uim_PAGE_INVALID;
    size_t i;
    uim_Result rc;

    rc = uim_layout_document_decode_uirj_text(
        (const unsigned char *)v2_settings_default_doc,
        strlen(v2_settings_default_doc), &doc, diags, 16u, &diag_count, &report);
    if (rc != uim_OK) return rc;
    page->doc = doc;

    memset(&cfg, 0, sizeof(cfg));
    cfg.initial_page_capacity = 4u;
    cfg.initial_node_capacity = 32u;
    rc = uim_component_manager_create(&cfg, &manager);
    if (rc != uim_OK) goto fail_doc;

    rc = uim_page_create(manager, "settings", &page_id);
    if (rc != uim_OK) goto fail_manager;
    page->page = page_id;

    for (i = 0u; i < uim_layout_document_node_count(doc); ++i) {
        uim_LayoutDocumentNode node;
        uim_NodeDesc desc;
        uim_NodeId parent_id = 0u;
        uim_NodeId node_id;
        if (uim_layout_document_get_node(doc, i, &node) != uim_OK) {
            rc = uim_ERR_STATE; goto fail_manager;
        }
        if (node.parent_id[0] != '\0') {
            if (uim_node_find_stable_key(manager, page_id, node.parent_id,
                                         &parent_id) != uim_OK) {
                rc = uim_ERR_NOT_FOUND; goto fail_manager;
            }
        }
        memset(&desc, 0, sizeof(desc));
        desc.stable_key = node.node_id;
        desc.page_id = page_id;
        desc.parent_id = parent_id;
        desc.component_id = v2_type_id(node.component_type);
        desc.local_rect = node.local_rect;
        desc.layout = node.constraints;
        desc.visible = node.visible;
        desc.enabled = true;
        desc.z_order = node.z_order;
        desc.child_order = node.child_order;
        desc.space = uim_SPACE_2D;
        rc = uim_node_create(manager, &desc, &node_id);
        if (rc != uim_OK) goto fail_manager;
    }

    rc = uim_page_resolve_layout(manager, page_id, 1200.0f, 680.0f);
    if (rc != uim_OK) goto fail_manager;

    page->manager = manager;
    return uim_OK;

fail_manager:
    uim_component_manager_destroy(manager);
fail_doc:
    uim_layout_document_destroy((uim_LayoutDocument *)page->doc);
    page->doc = NULL;
    return rc;
}

static int v2_page_row_offset(const uim_SettingsPageV2 *page, int tab) {
    int off = 0, t;
    if (!page || tab < 0 || !page->tabs) return -1;
    for (t = 0; t < tab; ++t) off += page->tabs[t].count;
    return off;
}

/* Effective dropdown options: owned copy overrides the static descriptor table.
 * 有效下拉选项：自有拷贝覆盖静态描述表。 */
static const char **v2_row_effective_options(const uim_SettingsPageRow *row, int *out_count) {
    if (!row || !out_count) return NULL;
    if (row->owned_options) {
        *out_count = row->owned_count;
        return (const char **)row->owned_options;
    }
    if (!row->desc) { *out_count = 0; return NULL; }
    *out_count = row->desc->option_count;
    return (const char **)row->desc->options;
}

static void v2_row_free_owned_options(uim_SettingsPageRow *row) {
    int i;
    if (!row || !row->owned_options) return;
    for (i = 0; i < row->owned_count; ++i) free(row->owned_options[i]);
    free(row->owned_options);
    row->owned_options = NULL;
    row->owned_count = 0;
}

uim_Result uim_settings_page_v2_init(uim_SettingsPageV2 *page,
                                      const uim_SettingsPageCallbacks *callbacks) {
    uim_Result rc;
    int t, r;
    if (!page) return uim_ERR_ARGUMENT;
    memset(page, 0, sizeof(*page));
    page->tabs = v2_tabs;
    page->dpi_scale = 1.0f;
    if (callbacks) page->callbacks = *callbacks;

    rc = v2_page_build_manager(page);
    if (rc != uim_OK) return rc;

    /* Count rows from the module descriptor mirror. 按模块描述镜像统计行数。 */
    for (t = 0; v2_tabs[t].name != NULL; ++t) page->row_count += v2_tabs[t].count;
    if (page->row_count <= 0 || page->row_count > (int)V2_PAGE_ROW_CAP) {
        rc = uim_ERR_ARGUMENT; goto fail_manager;
    }
    page->rows = (uim_SettingsPageRow *)calloc((size_t)page->row_count,
                                                sizeof(uim_SettingsPageRow));
    if (!page->rows) { rc = uim_ERR_NOMEM; goto fail_manager; }

    for (t = 0; v2_tabs[t].name != NULL; ++t) {
        int base = v2_page_row_offset(page, t);
        for (r = 0; r < v2_tabs[t].count; ++r) {
            const uim_SettingsRowDesc *d = &v2_tabs[t].rows[r];
            uim_SettingsPageRow *row = &page->rows[base + r];
            uim_Result row_rc = uim_OK;
            memset(row, 0, sizeof(*row));
            row->desc = d;
            if (d->kind == UIM_SETTINGS_ROW_SLIDER) {
                row_rc = uim_stepper_init(&row->stepper, d->min, d->max,
                                          d->default_value,
                                          d->step > 0.0 ? d->step : 1.0);
                row->committed = d->default_value;
            } else if (d->kind == UIM_SETTINGS_ROW_DROPDOWN) {
                row_rc = uim_dropdown_init(&row->dropdown, (size_t)d->option_count,
                                           (size_t)d->default_value);
                row->committed_index = (int)d->default_value;
            } else if (d->kind == UIM_SETTINGS_ROW_TOGGLE) {
                row_rc = uim_toggle_init(&row->toggle, d->default_toggle);
                row->committed_toggle = d->default_toggle;
            }
            if (row_rc != uim_OK) { rc = row_rc; goto fail_rows; }
            if (d->action && page->callbacks.action_exists) {
                if (!page->callbacks.action_exists(page->callbacks.user, d->action)) {
                    rc = uim_ERR_NOT_FOUND; goto fail_rows;
                }
            }
        }
    }
    page->tab_count = t;
    page->active_tab = 0;
    page->focus_row = 0;
    page->drag_row = -1;
    (void)uim_game_dpi_init(&page->dpi, UIM_SETTINGS_V2_DRIVER_DPI);
    return uim_OK;

fail_rows:
    free(page->rows);
fail_manager:
    if (page->manager) {
        uim_component_manager_destroy(page->manager);
        page->manager = NULL;
    }
    if (page->doc) {
        uim_layout_document_destroy((uim_LayoutDocument *)page->doc);
        page->doc = NULL;
    }
    memset(page, 0, sizeof(*page));
    return rc;
}

void uim_settings_page_v2_destroy(uim_SettingsPageV2 *page) {
    int r;
    if (!page) return;
    if (page->rows) {
        for (r = 0; r < page->row_count; ++r)
            v2_row_free_owned_options(&page->rows[r]);
    }
    free(page->rows);
    if (page->manager) uim_component_manager_destroy(page->manager);
    if (page->doc) uim_layout_document_destroy((uim_LayoutDocument *)page->doc);
    memset(page, 0, sizeof(*page));
}

size_t uim_settings_page_v2_node_count(const uim_SettingsPageV2 *page) {
    size_t count = 0u;
    if (!page || !page->manager) return 0u;
    (void)uim_page_get_node_count(page->manager, page->page, &count);
    return count;
}

/* Resolved global rect: the manager stores per-node local_rect; accumulate the
 * ancestor chain offsets to reach viewport coordinates. 解析后的全局矩形：管理器
 * 存节点 local_rect，沿祖先链累加偏移得到视口坐标。 */
static bool v2_node_rect(const uim_SettingsPageV2 *page, const char *key,
                         uim_Rect *out) {
    uim_NodeId node_id;
    uim_NodeInfo info;
    if (!page || !page->manager || !key || !out) return false;
    if (uim_node_find_stable_key(page->manager, page->page, key, &node_id) != uim_OK)
        return false;
    if (uim_node_get(page->manager, node_id, &info) != uim_OK) return false;
    *out = info.local_rect;
    while (info.parent_id != 0u) {
        uim_NodeInfo parent;
        if (uim_node_get(page->manager, info.parent_id, &parent) != uim_OK) break;
        out->x += parent.local_rect.x;
        out->y += parent.local_rect.y;
        info = parent;
    }
    return true;
}

bool uim_settings_page_v2_node_rect(const uim_SettingsPageV2 *page, const char *id,
                                     uim_SettingsPageRect *out_rect) {
    uim_Rect r;
    if (!out_rect) return false;
    if (!v2_node_rect(page, id, &r)) return false;
    out_rect->x = (int)r.x;
    out_rect->y = (int)r.y;
    out_rect->w = (int)r.width;
    out_rect->h = (int)r.height;
    return true;
}

int uim_settings_page_v2_tab_count(const uim_SettingsPageV2 *page) {
    return page ? page->tab_count : 0;
}

const char *uim_settings_page_v2_tab_name(const uim_SettingsPageV2 *page, int tab) {
    if (!page || tab < 0 || tab >= page->tab_count) return NULL;
    return page->tabs[tab].name;
}

int uim_settings_page_v2_row_count(const uim_SettingsPageV2 *page, int tab) {
    int base = v2_page_row_offset(page, tab);
    if (!page || base < 0) return 0;
    return page->tabs[tab].count;
}

int uim_settings_page_v2_active_tab(const uim_SettingsPageV2 *page) {
    return page ? page->active_tab : -1;
}

uim_Result uim_settings_page_v2_switch_tab(uim_SettingsPageV2 *page, int tab) {
    if (!page || tab < 0 || tab >= page->tab_count) return uim_ERR_ARGUMENT;
    page->active_tab = tab;
    page->focus_row = 0;
    page->drag_row = -1;
    return uim_OK;
}

void uim_settings_page_v2_set_bounds(uim_SettingsPageV2 *page, int x, int y, int w, int h) {
    if (!page) return;
    page->viewport.x = x;
    page->viewport.y = y;
    page->viewport.w = w;
    page->viewport.h = h;
}

void uim_settings_page_v2_get_bounds(const uim_SettingsPageV2 *page, uim_SettingsPageRect *out) {
    if (!page || !out) return;
    *out = page->viewport;
}

void uim_settings_page_v2_set_dpi_scale(uim_SettingsPageV2 *page, float scale) {
    if (!page) return;
    page->dpi_scale = scale > 0.0f ? scale : 1.0f;
}

float uim_settings_page_v2_dpi_scale(const uim_SettingsPageV2 *page) {
    return page ? page->dpi_scale : 1.0f;
}

int uim_settings_page_v2_focus_row(const uim_SettingsPageV2 *page) {
    return page ? page->focus_row : -1;
}

static int v2_page_active_row(const uim_SettingsPageV2 *page, int local) {
    int base = v2_page_row_offset(page, page->active_tab);
    if (base < 0 || local < 0 || local >= page->tabs[page->active_tab].count) return -1;
    return base + local;
}

int uim_settings_page_v2_handle_key(uim_SettingsPageV2 *page, uim_SettingsPageKey key) {
    int local, count, global;
    if (!page || page->tab_count <= 0) return 0;
    count = page->tabs[page->active_tab].count;
    local = page->focus_row;
    switch (key) {
        case UIM_SETTINGS_KEY_TAB:
            page->active_tab = (page->active_tab + 1) % page->tab_count;
            page->focus_row = 0;
            return 0;
        case UIM_SETTINGS_KEY_UP:
            if (local > 0) --local;
            page->focus_row = local;
            return 0;
        case UIM_SETTINGS_KEY_DOWN:
            if (local < count - 1) ++local;
            page->focus_row = local;
            return 0;
        case UIM_SETTINGS_KEY_ESCAPE:
            return -1;
        case UIM_SETTINGS_KEY_LEFT:
        case UIM_SETTINGS_KEY_RIGHT:
            global = v2_page_active_row(page, local);
            if (global < 0) return 0;
            {
                const uim_SettingsRowDesc *d = page->rows[global].desc;
                int dir = (key == UIM_SETTINGS_KEY_LEFT) ? -1 : 1;
                if (d->kind == UIM_SETTINGS_ROW_SLIDER) {
                    (void)uim_settings_page_v2_step(page, global, dir);
                } else if (d->kind == UIM_SETTINGS_ROW_DROPDOWN) {
                    int idx;
                    (void)uim_settings_page_v2_get_dropdown(page, global, &idx);
                    (void)uim_settings_page_v2_select(page, global, idx + dir);
                }
            }
            return 0;
        case UIM_SETTINGS_KEY_ENTER:
            global = v2_page_active_row(page, local);
            if (global < 0) return 0;
            if (page->rows[global].desc->kind == UIM_SETTINGS_ROW_TOGGLE)
                (void)uim_settings_page_v2_toggle(page, global);
            return 0;
    }
    return 0;
}

void uim_settings_page_v2_update(uim_SettingsPageV2 *page) {
    /* Per-frame state seam; rendering/headless build go through the Paint chain.
     * 每帧状态接缝；渲染/无头构建经 Paint 链。 */
    (void)page;
}

static bool v2_point_in(const uim_Rect *r, float x, float y) {
    return x >= r->x && x <= r->x + r->width &&
           y >= r->y && y <= r->y + r->height;
}

/* Slider value from the pointer x over the control track. 按指针在控件轨道上的
 * x 位置换算滑块值，钳制到描述范围。 */
static void v2_slider_from_x(uim_SettingsPageV2 *page, int global, float x) {
    const uim_SettingsRowDesc *d = page->rows[global].desc;
    uim_Rect rr;
    char key[128];
    double frac, value;
    snprintf(key, sizeof(key), "%s.control", d->id);
    if (!v2_node_rect(page, key, &rr)) {
        snprintf(key, sizeof(key), "%s.row", d->id);
        if (!v2_node_rect(page, key, &rr)) return;
    }
    if (rr.width <= 0.0f) return;
    frac = (x - rr.x) / (double)rr.width;
    if (frac < 0.0) frac = 0.0;
    if (frac > 1.0) frac = 1.0;
    value = d->min + (d->max - d->min) * frac;
    (void)uim_settings_page_v2_set_slider(page, global, value);
}

int uim_settings_page_v2_pointer(uim_SettingsPageV2 *page, float x, float y,
                                  uim_SettingsPointerAction action, int button) {
    const char *buttons[] = { "settings.button.apply", "settings.button.cancel",
                              "settings.button.reset" };
    const char *tabs[] = { "settings.tab.video", "settings.tab.graphics",
                           "settings.tab.audio", "settings.tab.interface" };
    int b;
    if (!page || !page->manager) return -1;
    (void)button;

    /* Drag continuation: MOVE updates the focused slider, UP ends the drag.
     * 拖拽续接：MOVE 更新聚焦滑块，UP 结束拖拽。 */
    if (action == UIM_SETTINGS_POINTER_MOVE) {
        if (page->drag_row >= 0)
            v2_slider_from_x(page, page->drag_row, x);
        return 0;
    }
    if (action == UIM_SETTINGS_POINTER_UP) {
        page->drag_row = -1;
        return 0;
    }
    if (action != UIM_SETTINGS_POINTER_DOWN) return 0;

    /* Tab labels: hit rects come from document nodes. 标签节点：命中区来自文档节点。 */
    for (b = 0; b < 4; ++b) {
        uim_Rect r;
        if (v2_node_rect(page, tabs[b], &r) && v2_point_in(&r, x, y)) {
            (void)uim_settings_page_v2_switch_tab(page, b);
            return 0;
        }
    }

    /* Action buttons; hit rects come from document nodes. 动作按钮，命中区来自文档节点。 */
    for (b = 0; b < 3; ++b) {
        uim_Rect r;
        if (v2_node_rect(page, buttons[b], &r) && v2_point_in(&r, x, y)) {
            if (strcmp(buttons[b], "settings.button.apply") == 0)
                (void)uim_settings_page_v2_apply(page);
            else if (strcmp(buttons[b], "settings.button.cancel") == 0)
                (void)uim_settings_page_v2_cancel(page);
            else
                (void)uim_settings_page_v2_reset(page);
            return 1;
        }
    }

    /* Active-tab rows. 激活标签行。 */
    {
        int base = v2_page_row_offset(page, page->active_tab);
        int r, count = page->tabs[page->active_tab].count;
        for (r = 0; r < count; ++r) {
            int global = base + r;
            const uim_SettingsRowDesc *d = page->rows[global].desc;
            char key[128];
            uim_Rect rr;
            snprintf(key, sizeof(key), "%s.control", d->id);
            if (!v2_node_rect(page, key, &rr)) {
                snprintf(key, sizeof(key), "%s.row", d->id);
                if (!v2_node_rect(page, key, &rr)) continue;
            }
            if (v2_point_in(&rr, x, y)) {
                page->focus_row = r;
                if (d->kind == UIM_SETTINGS_ROW_TOGGLE) {
                    (void)uim_settings_page_v2_toggle(page, global);
                } else if (d->kind == UIM_SETTINGS_ROW_DROPDOWN) {
                    (void)uim_settings_page_v2_step(page, global, 1);
                } else {
                    page->drag_row = global;
                    v2_slider_from_x(page, global, x);
                }
                return 0;
            }
        }
    }
    return -1;
}

int uim_settings_page_v2_find_row(const uim_SettingsPageV2 *page, const char *id) {
    int r;
    if (!page || !id) return -1;
    for (r = 0; r < page->row_count; ++r) {
        if (page->rows[r].desc && strcmp(page->rows[r].desc->id, id) == 0) return r;
    }
    return -1;
}

uim_Result uim_settings_page_v2_get_slider(const uim_SettingsPageV2 *page, int row,
                                           double *out) {
    if (!page || row < 0 || row >= page->row_count || !out) return uim_ERR_ARGUMENT;
    *out = page->rows[row].stepper.value;
    return uim_OK;
}

uim_Result uim_settings_page_v2_get_dropdown(const uim_SettingsPageV2 *page, int row,
                                             int *out_index) {
    if (!page || row < 0 || row >= page->row_count || !out_index) return uim_ERR_ARGUMENT;
    *out_index = (int)page->rows[row].dropdown.selected;
    return uim_OK;
}

uim_Result uim_settings_page_v2_dropdown_option_count(const uim_SettingsPageV2 *page,
                                                     int row, int *out_count) {
    int count;
    if (!page || row < 0 || row >= page->row_count || !out_count) return uim_ERR_ARGUMENT;
    (void)v2_row_effective_options(&page->rows[row], &count);
    *out_count = count;
    return uim_OK;
}

const char *uim_settings_page_v2_dropdown_option(const uim_SettingsPageV2 *page,
                                                int row, int index) {
    int count;
    const char **opts;
    if (!page || row < 0 || row >= page->row_count) return NULL;
    opts = v2_row_effective_options(&page->rows[row], &count);
    if (!opts || index < 0 || index >= count) return NULL;
    return opts[index];
}

uim_Result uim_settings_page_v2_get_toggle(const uim_SettingsPageV2 *page, int row,
                                            bool *out_on) {
    if (!page || row < 0 || row >= page->row_count || !out_on) return uim_ERR_ARGUMENT;
    *out_on = page->rows[row].toggle.on;
    return uim_OK;
}

uim_Result uim_settings_page_v2_set_slider(uim_SettingsPageV2 *page, int row, double value) {
    uim_Result rc;
    if (!page || row < 0 || row >= page->row_count) return uim_ERR_ARGUMENT;
    rc = uim_stepper_set_value(&page->rows[row].stepper, value);
    if (page->rows[row].stepper.value != page->rows[row].committed) page->dirty = true;
    return rc;
}

uim_Result uim_settings_page_v2_step(uim_SettingsPageV2 *page, int row, int delta) {
    uim_Result rc;
    if (!page || row < 0 || row >= page->row_count) return uim_ERR_ARGUMENT;
    rc = uim_stepper_step(&page->rows[row].stepper, delta);
    if (page->rows[row].stepper.value != page->rows[row].committed) page->dirty = true;
    return rc;
}

uim_Result uim_settings_page_v2_select(uim_SettingsPageV2 *page, int row, int index) {
    uim_Result rc;
    if (!page || row < 0 || row >= page->row_count) return uim_ERR_ARGUMENT;
    rc = uim_dropdown_select(&page->rows[row].dropdown, (size_t)index);
    if ((int)page->rows[row].dropdown.selected != page->rows[row].committed_index)
        page->dirty = true;
    return rc;
}

uim_Result uim_settings_page_v2_set_dropdown_options(uim_SettingsPageV2 *page, int row,
                                                    const char *const *options,
                                                    int count) {
    uim_SettingsPageRow *r;
    char **copy = NULL;
    int i, new_sel;
    if (!page || row < 0 || row >= page->row_count) return uim_ERR_ARGUMENT;
    r = &page->rows[row];
    if (!r->desc || r->desc->kind != UIM_SETTINGS_ROW_DROPDOWN) return uim_ERR_ARGUMENT;
    if (!options || count <= 0 || count > UIM_SETTINGS_V2_MAX_OPTIONS)
        return uim_ERR_ARGUMENT;
    for (i = 0; i < count; ++i) {
        if (!options[i] || strlen(options[i]) >= (size_t)UIM_SETTINGS_V2_OPTION_CAP)
            return uim_ERR_ARGUMENT;
    }

    copy = (char **)calloc((size_t)count, sizeof(char *));
    if (!copy) return uim_ERR_NOMEM;
    for (i = 0; i < count; ++i) {
        copy[i] = (char *)malloc(UIM_SETTINGS_V2_OPTION_CAP);
        if (!copy[i]) {
            int k;
            for (k = 0; k < i; ++k) free(copy[k]);
            free(copy);
            return uim_ERR_NOMEM;
        }
        snprintf(copy[i], (size_t)UIM_SETTINGS_V2_OPTION_CAP, "%s", options[i]);
    }

    v2_row_free_owned_options(r);
    r->owned_options = copy;
    r->owned_count = count;

    new_sel = (int)r->dropdown.selected;
    if (new_sel >= count) new_sel = 0;
    (void)uim_dropdown_set_count(&r->dropdown, (size_t)count, (size_t)new_sel);
    r->committed_index = new_sel;
    return uim_OK;
}

uim_Result uim_settings_page_v2_toggle(uim_SettingsPageV2 *page, int row) {
    if (!page || row < 0 || row >= page->row_count) return uim_ERR_ARGUMENT;
    (void)uim_toggle_flip(&page->rows[row].toggle);
    if (page->rows[row].toggle.on != page->rows[row].committed_toggle) page->dirty = true;
    return uim_OK;
}

uim_Result uim_settings_page_v2_apply(uim_SettingsPageV2 *page) {
    int r;
    if (!page) return uim_ERR_ARGUMENT;
    for (r = 0; r < page->row_count; ++r) {
        uim_SettingsPageRow *row = &page->rows[r];
        const uim_SettingsRowDesc *d = row->desc;
        double value = 0.0;
        bool changed = false;
        if (d->kind == UIM_SETTINGS_ROW_SLIDER) {
            value = row->stepper.value;
            changed = value != row->committed;
        } else if (d->kind == UIM_SETTINGS_ROW_DROPDOWN) {
            value = (double)row->dropdown.selected;
            changed = (int)row->dropdown.selected != row->committed_index;
        } else if (d->kind == UIM_SETTINGS_ROW_TOGGLE) {
            value = row->toggle.on ? 1.0 : 0.0;
            changed = row->toggle.on != row->committed_toggle;
        } else {
            continue;
        }
        if (changed && d->action && page->callbacks.on_apply) {
            page->callbacks.on_apply(page->callbacks.user, d->action, value,
                                     uim_VALUE_SOURCE_APPLY);
        }
        row->committed = row->stepper.value;
        row->committed_index = (int)row->dropdown.selected;
        row->committed_toggle = row->toggle.on;
    }
    page->dirty = false;
    return uim_OK;
}

uim_Result uim_settings_page_v2_cancel(uim_SettingsPageV2 *page) {
    int r;
    if (!page) return uim_ERR_ARGUMENT;
    for (r = 0; r < page->row_count; ++r) {
        uim_SettingsPageRow *row = &page->rows[r];
        const uim_SettingsRowDesc *d = row->desc;
        if (d->kind == UIM_SETTINGS_ROW_SLIDER) {
            (void)uim_stepper_set_value(&row->stepper, row->committed);
        } else if (d->kind == UIM_SETTINGS_ROW_DROPDOWN) {
            (void)uim_dropdown_select(&row->dropdown, (size_t)row->committed_index);
        } else if (d->kind == UIM_SETTINGS_ROW_TOGGLE) {
            (void)uim_toggle_set(&row->toggle, row->committed_toggle);
        }
    }
    page->dirty = false;
    return uim_OK;
}

uim_Result uim_settings_page_v2_reset(uim_SettingsPageV2 *page) {
    int r;
    if (!page) return uim_ERR_ARGUMENT;
    for (r = 0; r < page->row_count; ++r) {
        uim_SettingsPageRow *row = &page->rows[r];
        const uim_SettingsRowDesc *d = row->desc;
        if (d->kind == UIM_SETTINGS_ROW_SLIDER) {
            (void)uim_stepper_set_value(&row->stepper, d->default_value);
        } else if (d->kind == UIM_SETTINGS_ROW_DROPDOWN) {
            (void)uim_dropdown_select(&row->dropdown, (size_t)d->default_value);
        } else if (d->kind == UIM_SETTINGS_ROW_TOGGLE) {
            (void)uim_toggle_set(&row->toggle, d->default_toggle);
        }
    }
    page->dirty = true;
    return uim_OK;
}

bool uim_settings_page_v2_is_dirty(const uim_SettingsPageV2 *page) {
    return page ? page->dirty : false;
}
