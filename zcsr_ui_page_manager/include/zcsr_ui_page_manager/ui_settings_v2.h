#ifndef ZCSR_UI_SETTINGS_V2_H
#define ZCSR_UI_SETTINGS_V2_H
/* ui_settings_v2.h — document-driven settings row v2 (DPI sensitivity sample).
 *
 * This is the smallest trustworthy vertical slice of the settings page: one
 * value row whose numeric field, slider, stepper and reset button all share a
 * single canonical uim_ValueModel. The committed baseline lives only on the
 * model; the current business value never travels back into the layout
 * document (DEC-SETTINGS-VALUES-SEPARATION). The row is instantiated from a
 * uim_LayoutDocument built or decoded from a UIRJ layout section; it does not
 * depend on the runtime session, the editor or a GL context.
 *
 * 文档驱动设置行 v2（DPI 灵敏度样例）：数字框、滑块、步进、重置按钮共享同一个
 * 规范 uim_ValueModel；已提交基线只存在模型上；业务当前值永不回写布局文档。
 * 行由 uim_LayoutDocument（UIRJ 布局节解码或代码构建）实例化，不依赖 RuntimeSession、
 * 编辑器或 GL 上下文。
 */
#include "uim_value_model.h"
#include "uim_game_dpi.h"
#include "uim_numeric_field.h"
#include "uim_slider.h"
#include "uim_stepper.h"
#include "uim_layout_document.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Action ID bound to the DPI sensitivity row. 绑定 DPI 灵敏度行的 Action ID。 */
#define UIM_SETTINGS_V2_ACTION_DPI_MULTIPLIER "setting.video.dpi_multiplier"

/* Stable node ids carried by the layout fixture. fixture 布局文档中的稳定节点 ID。 */
#define UIM_SETTINGS_V2_NODE_PAGE "settings.page"
#define UIM_SETTINGS_V2_NODE_TABS "settings.tabs"
#define UIM_SETTINGS_V2_NODE_VIDEO_TAB "settings.video.tab"
#define UIM_SETTINGS_V2_NODE_ROW "video.dpi.sensitivity.row"
#define UIM_SETTINGS_V2_NODE_LABEL "video.dpi.sensitivity.label"
#define UIM_SETTINGS_V2_NODE_NUMERIC "video.dpi.sensitivity.numeric"
#define UIM_SETTINGS_V2_NODE_SLIDER "video.dpi.sensitivity.slider"
#define UIM_SETTINGS_V2_NODE_STEPPER "video.dpi.sensitivity.stepper"
#define UIM_SETTINGS_V2_NODE_RESET "video.dpi.sensitivity.reset"

/* Dynamic dropdown option caps. 动态下拉选项容量上限。 */
#define UIM_SETTINGS_V2_MAX_OPTIONS 64
#define UIM_SETTINGS_V2_OPTION_CAP 64

/* Optional host callbacks. 可选宿主回调。 */
typedef struct uim_SettingsV2Callbacks {
    /* Apply confirmed: the host persists the multiplier and records the source.
     * 应用确认：宿主持久化倍率并记录来源标签。 */
    void (*on_apply)(void *user, double multiplier, uim_ValueSource source);
    /* Action registry resolver used together with layout validation. NULL
     * defers the check to runtime. 布局校验用 Action 注册表回调；NULL 延后到运行期。 */
    bool (*action_exists)(void *user, const char *action_binding);
    void *user;
} uim_SettingsV2Callbacks;

/* Document-driven settings row v2. 文档驱动设置行 v2。
 * The struct is stack/heap allocatable; all resources are inline. */
typedef struct uim_SettingsV2 {
    const uim_LayoutDocument *doc;   /* borrowed for the instance lifetime / 借用 */
    uim_ValueModel model;            /* canonical double value / 规范 double 值 */
    uim_NumericField numeric;        /* numeric field mirror / 数字框镜像 */
    uim_Slider slider;               /* slider mirror (float) / 滑块镜像 */
    uim_Stepper stepper;             /* stepper mirror / 步进镜像 */
    uim_GameDpi dpi;                 /* owned game dpi facade / 自有 game dpi 外观 */
    uim_SettingsV2Callbacks callbacks;
    bool initialized;
} uim_SettingsV2;

/* Initialize the row from the layout document. The document supplies range /
 * step / precision display metadata through the row node; when a piece of
 * metadata is missing the DPI constants from uim_input_scale are used as the
 * fallback. The current business value is not read from or written to the
 * document. 从布局文档初始化行；范围/步进/精度取自行节点 meta，缺失时回落
 * uim_input_scale 常量；当前业务值不读自、也不写回文档。 */
uim_Result uim_settings_v2_init(uim_SettingsV2 *v2, const uim_LayoutDocument *doc,
                                const uim_SettingsV2Callbacks *callbacks);

/* Tear down the row. Releases the model listener; owned dpi is inline. 销毁行。 */
void uim_settings_v2_destroy(uim_SettingsV2 *v2);

/* Numeric field: Enter / blur commits the full edited text. Mid-edit fragments
 * ("-", "0.", ".", "") and junk are rejected with uim_ERR_TYPE without
 * touching the model or firing listeners; an out-of-range number is clamped
 * and reported uim_ERR_RANGE but still lands. 数字框回车/失焦提交整段文本；
 * 编辑中片段与非法文本拒绝（ERR_TYPE），模型不动、不触发回调；越界值钳制（ERR_RANGE）。 */
uim_Result uim_settings_v2_numeric_commit(uim_SettingsV2 *v2, const char *text, size_t bytes);

/* Stepper nudge by delta steps (negative = down); clamped at the edges. 步进
 * 增减 delta 步，边缘钳制。 */
uim_Result uim_settings_v2_stepper_step(uim_SettingsV2 *v2, int delta);

/* Slider bridge (float). begin/end drag track the model drag state without
 * stealing focus. 滑块桥接；拖拽状态不抢焦点。 */
uim_Result uim_settings_v2_slider_begin_drag(uim_SettingsV2 *v2);
uim_Result uim_settings_v2_slider_set(uim_SettingsV2 *v2, float value);
uim_Result uim_settings_v2_slider_end_drag(uim_SettingsV2 *v2);

/* Reset button: restore the factory default. 重置按钮：恢复默认值。 */
uim_Result uim_settings_v2_reset(uim_SettingsV2 *v2);

/* Apply: write the pending value into the owned game dpi, commit the model
 * (APPLY source) and invoke on_apply. 应用：写入自有 game dpi，提交模型（APPLY
 * 来源），再触发 on_apply。 */
uim_Result uim_settings_v2_apply(uim_SettingsV2 *v2);

/* Cancel: discard pending changes, restore the committed baseline. 取消：丢弃暂存，
 * 回到已提交基线。 */
uim_Result uim_settings_v2_cancel(uim_SettingsV2 *v2);

/* Queries. 查询接口。 */
uim_Result uim_settings_v2_get_value(const uim_SettingsV2 *v2, double *out);
uim_Result uim_settings_v2_get_range(const uim_SettingsV2 *v2, double *out_min,
                                     double *out_max, double *out_step, int *out_precision);
uim_ValueSource uim_settings_v2_get_source(const uim_SettingsV2 *v2);
bool uim_settings_v2_is_dirty(const uim_SettingsV2 *v2);
float uim_settings_v2_slider_value(const uim_SettingsV2 *v2);
uim_Result uim_settings_v2_get_numeric_text(const uim_SettingsV2 *v2, char *out, size_t cap);
const uim_GameDpi *uim_settings_v2_game_dpi(const uim_SettingsV2 *v2);

/* ====================================================================== */
/* Full document-driven settings page v2 (all retained tabs / rows).       */
/* 完整文档驱动设置页 v2（覆盖保留的标签页与行）。                         */

#include "uim_toggle.h"
#include "uim_dropdown.h"

struct UIM_ComponentManager;
struct UIPageView;
struct zcsr_gl_renderer;
struct zcsr_paint_buffer;
struct zcsr_paint_target;

/* Row control kinds aligned to the old settings panel. 行控件类型（对齐旧面板）。 */
typedef enum {
    UIM_SETTINGS_ROW_SLIDER,
    UIM_SETTINGS_ROW_DROPDOWN,
    UIM_SETTINGS_ROW_TOGGLE,
    UIM_SETTINGS_ROW_SEPARATOR
} uim_SettingsRowKind;

/* Static row descriptor mirrored by the module from its built-in layout
 * document. The document is authoritative for the tree / stable node ids /
 * Action bindings / bounds; this table carries the atom defaults and option list
 * the document meta declares. 模块内自建的行描述镜像；布局文档是树/稳定 ID/
 * Action 绑定/几何的权威来源，本表承载文档元数据声明的原子默认值与选项。 */
typedef struct uim_SettingsRowDesc {
    const char *id;          /* stable node id / 稳定节点 ID */
    const char *action;      /* action string, NULL for separator / 分隔线为空 */
    const char *label;
    uim_SettingsRowKind kind;
    const char **options;     /* dropdown options / 下拉选项 */
    int option_count;
    double min, max, step, default_value;
    bool default_toggle;
} uim_SettingsRowDesc;

typedef struct uim_SettingsTabDesc {
    const char *name;
    const uim_SettingsRowDesc *rows;
    int count;
} uim_SettingsTabDesc;

/* Page apply callback. The host routes `action_id` to the real audio_mix /
 * platform / surface API; the page only carries the value and source tag.
 * 页面应用回调：宿主把 action_id 接到真实 audio_mix/platform/surface API；
 * 页面只携带值与来源标签。 */
typedef struct uim_SettingsPageCallbacks {
    void (*on_apply)(void *user, const char *action_id, double value,
                     uim_ValueSource source);
    bool (*action_exists)(void *user, const char *action_binding);
    void *user;
} uim_SettingsPageCallbacks;

/* One live row. The slider value rides on a uim_Stepper; the dropdown and
 * toggle own their atoms. 行实例：滑块值挂在 uim_Stepper 上，下拉/开关各自持有原子。 */
typedef struct uim_SettingsPageRow {
    const uim_SettingsRowDesc *desc;
    uim_Stepper stepper;
    uim_Dropdown dropdown;
    uim_Toggle toggle;
    double committed;        /* committed slider value / 已提交滑块值 */
    int committed_index;     /* committed dropdown index / 已提交下拉项 */
    bool committed_toggle;   /* committed toggle state / 已提交开关态 */
    /* Owned copied dropdown labels; NULL when desc->options is authoritative.
     * 自有拷贝的下拉标签；为 NULL 时以 desc->options 为准。 */
    char **owned_options;
    int owned_count;
} uim_SettingsPageRow;

/* Neutral key codes handed to the state machine. The host maps zcsr_keycode to
 * these; the page does not depend on the engine input header. 页面中性按键码；
 * 宿主把 zcsr_keycode 映射到本枚举，页面不依赖引擎输入头。 */
typedef enum {
    UIM_SETTINGS_KEY_UP = 0,
    UIM_SETTINGS_KEY_DOWN,
    UIM_SETTINGS_KEY_LEFT,
    UIM_SETTINGS_KEY_RIGHT,
    UIM_SETTINGS_KEY_ENTER,
    UIM_SETTINGS_KEY_ESCAPE,
    UIM_SETTINGS_KEY_TAB
} uim_SettingsPageKey;

/* Pointer action handed to the page. 指针动作。 */
typedef enum {
    UIM_SETTINGS_POINTER_DOWN = 0,
    UIM_SETTINGS_POINTER_MOVE,
    UIM_SETTINGS_POINTER_UP
} uim_SettingsPointerAction;

/* Viewport rectangle handed to the page; geometry authority stays with the
 * layout document / page view. 视口矩形；几何权威仍在布局文档/页面视图。 */
typedef struct uim_SettingsPageRect {
    int x, y, w, h;
} uim_SettingsPageRect;

/* Full settings page. Owns the component manager and layout document decoded
 * from the built-in UIRJ; node bounds are the document-authoritative geometry.
 * 完整设置页：持有从内置 UIRJ 解码的组件管理器与布局文档；节点 bounds 是
 * 文档权威几何。 */
typedef struct uim_SettingsPageV2 {
    const uim_SettingsTabDesc *tabs;
    int tab_count;
    uim_SettingsPageRow *rows;
    int row_count;
    int active_tab;
    int focus_row;            /* focused row index inside the active tab / 激活标签内聚焦行 */
    int drag_row;             /* global row being dragged, -1 otherwise / 正在拖拽的全局行，-1 无 */
    uim_SettingsPageRect viewport;
    float dpi_scale;
    bool dirty;
    uim_GameDpi dpi;
    uim_SettingsPageCallbacks callbacks;
    /* Document-owned runtime state. 文档侧运行态。 */
    struct UIM_ComponentManager *manager;
    const struct uim_LayoutDocument *doc;
    uim_PageId page;
} uim_SettingsPageV2;

/* Built-in default settings page UIRJ text (layout section + page). Runtime /
 * player can load this without any external file. Business values never appear.
 * 内置默认设置页 UIRJ 文本；runtime/player 无需外部文件即可加载；业务值不出现。 */
const char *uim_settings_page_v2_default_document(void);

/* Initialize the page from the built-in layout document. The document's per-row
 * action bindings are checked through action_exists when the callback is supplied;
 * business values are never stored in the document.
 * 从内置布局文档初始化页面；Action 绑定经 action_exists 校验；业务值不进文档。 */
uim_Result uim_settings_page_v2_init(uim_SettingsPageV2 *page,
                                      const uim_SettingsPageCallbacks *callbacks);
void uim_settings_page_v2_destroy(uim_SettingsPageV2 *page);

/* Number of nodes the built-in document instantiated in the manager. 内置文档
 * 实例化到管理器的节点数。 */
size_t uim_settings_page_v2_node_count(const uim_SettingsPageV2 *page);
/* Resolve a node handle by stable id; returns false when absent. 按稳定 ID 解析节点。 */
bool uim_settings_page_v2_node_rect(const uim_SettingsPageV2 *page, const char *id,
                                    uim_SettingsPageRect *out_rect);

/* Navigation / queries. 导航与查询。 */
int uim_settings_page_v2_tab_count(const uim_SettingsPageV2 *page);
const char *uim_settings_page_v2_tab_name(const uim_SettingsPageV2 *page, int tab);
int uim_settings_page_v2_row_count(const uim_SettingsPageV2 *page, int tab);
int uim_settings_page_v2_active_tab(const uim_SettingsPageV2 *page);
uim_Result uim_settings_page_v2_switch_tab(uim_SettingsPageV2 *page, int tab);

/* Viewport and DPI scale. The page stores the host-supplied bounds/scale for the
 * layout document and page view; it does not recompute node geometry itself.
 * 视口与 DPI 缩放；页面保存宿主传入的边界/缩放供布局文档与页面视图使用，
 * 自身不重算节点几何。 */
void uim_settings_page_v2_set_bounds(uim_SettingsPageV2 *page, int x, int y, int w, int h);
void uim_settings_page_v2_get_bounds(const uim_SettingsPageV2 *page, uim_SettingsPageRect *out);
void uim_settings_page_v2_set_dpi_scale(uim_SettingsPageV2 *page, float scale);
float uim_settings_page_v2_dpi_scale(const uim_SettingsPageV2 *page);

/* Focus: selected row index inside the active tab. 聚焦：激活标签内的行序号。 */
int uim_settings_page_v2_focus_row(const uim_SettingsPageV2 *page);

/* Keyboard navigation / editing. Returns 0 = ordinary navigation/editing,
 * 1 = apply triggered, -1 = cancel triggered (mirrors the old panel semantics).
 * 键盘导航/编辑。返回 0=普通导航/编辑，1=触发应用，-1=触发取消（对齐旧面板语义）。 */
int uim_settings_page_v2_handle_key(uim_SettingsPageV2 *page, uim_SettingsPageKey key);

/* Pointer hit-test and editing against the document-authoritative node bounds.
 * x/y are in client viewport coordinates. Returns 0 when handled, 1 for an
 * Apply/Cancel/Reset button activation, -1 when missed.
 * 指针命中与编辑，命中区来自文档权威节点 bounds；x/y 为视口客户坐标。
 * 命中普通行返回 0，命中按钮返回 1，未命中返回 -1。 */
int uim_settings_page_v2_pointer(uim_SettingsPageV2 *page, float x, float y,
                                  uim_SettingsPointerAction action, int button);

/* Per-frame update seam. 每帧更新接缝。 */
void uim_settings_page_v2_update(uim_SettingsPageV2 *page);

/* Render through the Paint chain. `view` is the caller-owned UIPageView; the
 * page feeds its manager + page id to uipage_view_render. Headless build returns
 * the translator's buffer + target through the same path as uipage_view_build_paint.
 * 经 Paint 链渲染：view 为调用方持有的 UIPageView，页面把 manager+page 交给
 * uipage_view_render；无头构建复用 uipage_view_build_paint 路径。 */
bool uim_settings_page_v2_render(uim_SettingsPageV2 *page, struct UIPageView *view,
                                 struct zcsr_gl_renderer *renderer,
                                 int x, int y, int w, int h);
bool uim_settings_page_v2_build_paint(uim_SettingsPageV2 *page, struct UIPageView *view,
                                     int x, int y, int w, int h,
                                     struct zcsr_paint_buffer **out_buffer,
                                     struct zcsr_paint_target *out_target);

/* Find a row index by stable id; returns -1 when absent. 按稳定 ID 查行。 */
int uim_settings_page_v2_find_row(const uim_SettingsPageV2 *page, const char *id);

/* Row reads. 行读取。 */
uim_Result uim_settings_page_v2_get_slider(const uim_SettingsPageV2 *page, int row,
                                           double *out);
uim_Result uim_settings_page_v2_get_dropdown(const uim_SettingsPageV2 *page, int row,
                                             int *out_index);
uim_Result uim_settings_page_v2_get_toggle(const uim_SettingsPageV2 *page, int row,
                                            bool *out_on);

/* Dropdown option list. 下拉选项列表。 */
uim_Result uim_settings_page_v2_dropdown_option_count(const uim_SettingsPageV2 *page,
                                                     int row, int *out_count);
const char *uim_settings_page_v2_dropdown_option(const uim_SettingsPageV2 *page,
                                                int row, int index);

/* Row writes (pending stage). 行写入（暂存阶段）。 */
uim_Result uim_settings_page_v2_set_slider(uim_SettingsPageV2 *page, int row, double value);
uim_Result uim_settings_page_v2_step(uim_SettingsPageV2 *page, int row, int delta);
uim_Result uim_settings_page_v2_select(uim_SettingsPageV2 *page, int row, int index);
uim_Result uim_settings_page_v2_toggle(uim_SettingsPageV2 *page, int row);

/* Replace the dropdown row's option list with an owned copy. Labels are copied
 * into page-owned storage (cap UIM_SETTINGS_V2_MAX_OPTIONS / UIM_SETTINGS_V2_OPTION_CAP),
 * so the source buffer may be freed or mutated afterwards. The current selection
 * is kept; if it falls outside the new range it is clamped to 0. count <= 0 or a
 * non-dropdown row is rejected without touching state.
 * 替换下拉行选项列表（页面自有拷贝）；源 buffer 之后可释放/改写。选中保持，越界钳到 0；
 * count<=0 或非下拉行非法，不改状态。 */
uim_Result uim_settings_page_v2_set_dropdown_options(uim_SettingsPageV2 *page, int row,
                                                    const char *const *options,
                                                    int count);

/* Staged-edit semantics. 分阶段编辑语义。 */
uim_Result uim_settings_page_v2_apply(uim_SettingsPageV2 *page);
uim_Result uim_settings_page_v2_cancel(uim_SettingsPageV2 *page);
uim_Result uim_settings_page_v2_reset(uim_SettingsPageV2 *page);
bool uim_settings_page_v2_is_dirty(const uim_SettingsPageV2 *page);

#ifdef __cplusplus
}
#endif
#endif /* ZCSR_UI_SETTINGS_V2_H */
