#ifndef UIM_LAYOUT_DOCUMENT_H
#define UIM_LAYOUT_DOCUMENT_H
/* UIM layout document: versioned, neutral layout model.
 *
 * The layout document is a versioned authoritative resource (plan C4 /
 * layout_document.md). It stores structure, layout geometry, anchor
 * constraints, style token references, visibility/order, Action bindings and
 * initial display metadata. Business/current setting values never live here
 * (DEC-SETTINGS-VALUES-SEPARATION). Action bindings are stored as strings;
 * the host registry resolves them to uim_ActionId at instantiation time
 * (DEC-ACTION-STRING-ID).
 *
 * 布局文档是带版本的权威资源（契约 C4 / layout_document.md）。只存结构、
 * 几何、锚点约束、样式令牌引用、可见性/顺序、Action 绑定与初始呈现元数据；
 * 业务当前值不进文档。Action 绑定存字符串，实例化时由宿主注册表解析为
 * uim_ActionId。
 *
 * The layout section lives inside the UIRJ (.uireproj) text file for now; a
 * physical file split is deferred (DEC-LAYOUT-UIRJ-SECTION).
 * 布局节当前内嵌在 UIRJ 文本文件中，物理拆分延后。
 */

#include "uim_component_manager.h"
#include "uim_types.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Current layout schema version. This explains how to interpret the layout
 * section; it is separate from the UIRJ container version and from the layout
 * revision. 当前布局 Schema 版本：解释布局节格式，与容器版本、布局修订号分开。 */
#define UIM_LAYOUT_SCHEMA_VERSION 1u

#define UIM_LAYOUT_ID_CAP 96u
#define UIM_LAYOUT_TYPE_CAP 48u
#define UIM_LAYOUT_TOKEN_CAP 64u
#define UIM_LAYOUT_META_KEY_CAP 32u
#define UIM_LAYOUT_META_VALUE_CAP 64u
#define UIM_LAYOUT_MESSAGE_CAP 192u
#define UIM_LAYOUT_SOURCE_CAP 32u
#define UIM_LAYOUT_MAX_META 8u
#define UIM_LAYOUT_MAX_PAGES 64u
#define UIM_LAYOUT_MAX_NODES 4096u
#define UIM_LAYOUT_MAX_GUIDES 32u

/* Authoring guide line persisted with the layout document (vertical = X, else Y). */
typedef struct uim_LayoutDocumentGuide {
    bool vertical;
    float position;
} uim_LayoutDocumentGuide;

/* Diagnostic codes. 诊断代码。 */
#define UIM_DIAG_LSYNTAX_TRUNCATED    1001u
#define UIM_DIAG_LSYNTAX_BAD_TOKEN     1002u
#define UIM_DIAG_LSYNTAX_BAD_NUMBER    1003u
#define UIM_DIAG_LSCHEMA_BAD_VERSION   2001u
#define UIM_DIAG_LSCHEMA_MISSING_FIELD 2002u
#define UIM_DIAG_LSCHEMA_BAD_TYPE      2003u
#define UIM_DIAG_LSEM_DUP_NODE         3001u
#define UIM_DIAG_LSEM_DANGLING_PARENT  3002u
#define UIM_DIAG_LSEM_PARENT_CYCLE     3003u
#define UIM_DIAG_LSEM_DANGLING_PAGE     3004u
#define UIM_DIAG_LSEM_ACTION_UNREGISTERED 3005u
#define UIM_DIAG_LSEM_BAD_RANGE         3006u
#define UIM_DIAG_LSEM_BAD_STEP          3007u
#define UIM_DIAG_LSEM_BAD_RECT          3008u
#define UIM_DIAG_LTARGET_COMPONENT_UNSUPPORTED 4001u
#define UIM_DIAG_LTARGET_RESOURCE_MISSING 4002u

/* ---- Validation layers / 校验层级 --------------------------------------- */
typedef enum uim_LayoutDiagLayer {
    UIM_LAYER_SYNTAX = 0, /* parse / encoding / truncation / bad token / 语法层 */
    UIM_LAYER_SCHEMA,     /* field type / version / unknown-field policy / 模式层 */
    UIM_LAYER_SEMANTIC,   /* identity, references, cycles, ranges, actions / 语义层 */
    UIM_LAYER_TARGET      /* host component/resource/feature support / 目标层 */
} uim_LayoutDiagLayer;

typedef enum uim_LayoutSeverity {
    UIM_DIAG_WARNING = 0,
    UIM_DIAG_ERROR
} uim_LayoutSeverity;

/* Fallback classification (plan: Resource / Format / Feature / Content).
 * 降级分类：资源 / 格式 / 特性 / 内容。 */
typedef enum uim_LayoutFallback {
    UIM_FALLBACK_NONE = 0,
    UIM_FALLBACK_RESOURCE,
    UIM_FALLBACK_FORMAT,
    UIM_FALLBACK_FEATURE,
    UIM_FALLBACK_CONTENT
} uim_LayoutFallback;

/* Overall document status. Structural corruption / security errors must be
 * FAILED and must not be masked by a fallback. 整体状态：结构损坏必须 FAILED，
 * 不得用降级掩盖。 */
typedef enum uim_LayoutStatus {
    UIM_LAYOUT_NORMAL = 0,
    UIM_LAYOUT_DEGRADED,
    UIM_LAYOUT_FAILED
} uim_LayoutStatus;

/* Structured diagnostic. 结构化诊断。 */
typedef struct uim_LayoutDiag {
    uim_LayoutDiagLayer layer;
    uim_LayoutSeverity severity;
    uint32_t code;
    char path[UIM_LAYOUT_ID_CAP];     /* logical path, e.g. "layout/node/0" / 逻辑路径 */
    char node_id[UIM_LAYOUT_ID_CAP];   /* related stable node id, "" if none / 相关稳定节点 ID */
    char message[UIM_LAYOUT_MESSAGE_CAP];
    char source[UIM_LAYOUT_SOURCE_CAP];/* producer: uirj / settings_layout / validate / target */
    bool recoverable;                  /* false: document cannot be used as-is / 不可恢复 */
    int32_t line;                     /* 1-based source line, 0 if unknown / 原文件行号 */
} uim_LayoutDiag;

/* Initial display metadata entry: a presentation declaration (min/max/step/
 * precision/...), never the current setting value. 呈现元数据条目：只声明范围/
 * 步进/精度等，不是当前业务值。 */
typedef struct uim_LayoutMetaEntry {
    char key[UIM_LAYOUT_META_KEY_CAP];
    char value[UIM_LAYOUT_META_VALUE_CAP];
} uim_LayoutMetaEntry;

/* Neutral layout node record (minimum sufficient fields).
 * 中性布局节点记录（最小充分字段）。 */
typedef struct uim_LayoutDocumentNode {
    char node_id[UIM_LAYOUT_ID_CAP];           /* stable logical id, stable across reorder / 稳定逻辑 ID */
    char page_id[UIM_LAYOUT_ID_CAP];           /* owning page stable id / 所属页面稳定 ID */
    char parent_id[UIM_LAYOUT_ID_CAP];         /* parent stable id, "" = root / 父节点 ID，空为根 */
    char component_type[UIM_LAYOUT_TYPE_CAP];  /* label/button/slider/numeric_field/stepper/dropdown/toggle/separator/container/... */
    uim_Rect local_rect;                       /* geometry fallback; anchors are the constraint authority / 几何兜底，锚点约束为准 */
    uim_LayoutConstraints constraints;          /* anchor + LTRB offsets, sole Inspector carrier / 锚点约束唯一载体 */
    char style_tokens[UIM_LAYOUT_TOKEN_CAP];   /* space-separated style token references / 样式令牌引用，空格分隔 */
    bool visible;
    int32_t z_order;
    uint32_t child_order;
    char action_binding[UIM_LAYOUT_ID_CAP];    /* Action id string, "" = none / Action ID 字符串，空为无 */
    uim_LayoutMetaEntry meta[UIM_LAYOUT_MAX_META];
    uint32_t meta_count;
    bool locked;                                /* authoring lock; persisted as optional `locked 1` / 编辑锁定 */
} uim_LayoutDocumentNode;

/* Optional host resolvers supplied by the runtime. A NULL callback means the
 * corresponding check is deferred to runtime and is not reported here.
 * 可选宿主回调：NULL 表示该检查延后到运行期，本层不报诊断。 */
typedef struct uim_LayoutCallbacks {
    /* Return true when the action string is registered by the host.
     * Action 字符串是否已在宿主注册表注册。 */
    bool (*action_exists)(void *ctx, const char *action_binding);
    /* Return true when the component type is supported by the target.
     * 目标环境是否支持该组件类型。 */
    bool (*component_supported)(void *ctx, const char *component_type);
    /* Return true when the referenced resource (font/texture/asset ref carried
     * in the node's `resource_ref` meta entry) is available.
     * 资源引用（字体/纹理/资产引用，存于节点 resource_ref 元数据）是否可用。 */
    bool (*resource_available)(void *ctx, const char *resource_ref);
    void *ctx;
} uim_LayoutCallbacks;

/* Aggregated validation report. 聚合校验报告。 */
typedef struct uim_LayoutReport {
    uim_LayoutStatus status;
    uim_LayoutFallback fallback;
    size_t error_count;
    size_t warning_count;
} uim_LayoutReport;

typedef struct uim_LayoutDocument uim_LayoutDocument;

/* ---- Model lifecycle / 模型生命周期 ------------------------------------ */

/* Create an empty document: schema 1, layout_revision 0, empty id/pages/nodes.
 * 创建空文档：schema 1、revision 0、空 ID/页面/节点。 */
uim_LayoutDocument *uim_layout_document_create(void);
void uim_layout_document_destroy(uim_LayoutDocument *doc);

/* ---- Document header / 文档头 ----------------------------------------- */
uint32_t uim_layout_document_schema_version(const uim_LayoutDocument *doc);
uint64_t uim_layout_document_layout_revision(const uim_LayoutDocument *doc);
/* Set the persisted layout revision. It is a CAS authority owned by the
 * runtime; the document only stores the snapshot. 设置持久化布局修订号。 */
uim_Result uim_layout_document_set_layout_revision(uim_LayoutDocument *doc, uint64_t revision);
const char *uim_layout_document_document_id(const uim_LayoutDocument *doc);
uim_Result uim_layout_document_set_document_id(uim_LayoutDocument *doc, const char *document_id);

/* ---- Pages / 页面 ------------------------------------------------------ */
size_t uim_layout_document_page_count(const uim_LayoutDocument *doc);
uim_Result uim_layout_document_add_page(uim_LayoutDocument *doc, const char *page_id);
/* Add/update a page with a persistent display name (defaults to page_id; the
 * stable page_id used by nodes and identity references never changes). */
uim_Result uim_layout_document_add_page_named(uim_LayoutDocument *doc, const char *page_id,
                                              const char *page_name);
uim_Result uim_layout_document_set_page_name(uim_LayoutDocument *doc, const char *page_id,
                                             const char *page_name);
const char *uim_layout_document_get_page_name(const uim_LayoutDocument *doc, const char *page_id);
uim_Result uim_layout_document_find_page(const uim_LayoutDocument *doc, const char *page_id,
                                         size_t *out_index);

/* ---- Nodes / 节点 ------------------------------------------------------ */
size_t uim_layout_document_node_count(const uim_LayoutDocument *doc);
uim_Result uim_layout_document_add_node(uim_LayoutDocument *doc, const uim_LayoutDocumentNode *desc,
                                        size_t *out_index);
/* Replace an existing node matched by node_id. 按 node_id 替换既有节点。 */
uim_Result uim_layout_document_update_node(uim_LayoutDocument *doc, const char *node_id,
                                           const uim_LayoutDocumentNode *desc);
uim_Result uim_layout_document_remove_node(uim_LayoutDocument *doc, const char *node_id);
uim_Result uim_layout_document_find_node(const uim_LayoutDocument *doc, const char *node_id,
                                         size_t *out_index);
uim_Result uim_layout_document_get_node(const uim_LayoutDocument *doc, size_t index,
                                        uim_LayoutDocumentNode *out_node);

/* ---- Guides / 辅助线 ---------------------------------------------------- */
size_t uim_layout_document_guide_count(const uim_LayoutDocument *doc);
uim_Result uim_layout_document_get_guide(const uim_LayoutDocument *doc, size_t index,
                                         uim_LayoutDocumentGuide *out_guide);
uim_Result uim_layout_document_set_guides(uim_LayoutDocument *doc,
                                          const uim_LayoutDocumentGuide *guides, size_t count);

/* Retained unknown body lines (lines outside the layout section that the body
 * schema does not recognize), kept verbatim for the unified project round-trip.
 * 节外未知行原文保留，供统一项目加载/保存往返不丢数据。 */
size_t uim_layout_document_retained_body_count(const uim_LayoutDocument *doc);
const char *uim_layout_document_retained_body(const uim_LayoutDocument *doc, size_t index);

/* ---- Validation / 校验 -------------------------------------------------- */
/* Run the four layers (Syntax/Schema/Semantic/Target) over the model.
 * Diagnostics are written into `diags` (capacity `diag_cap`); `*diag_count`
 * receives the number written. Extra diagnostics are dropped (and the report
 * still counts severity). `report` may be NULL. 四层校验；诊断写入调用方缓冲，
 * 超出容量的诊断丢弃，报告仍统计严重度。 */
uim_Result uim_layout_document_validate(const uim_LayoutDocument *doc,
                                        const uim_LayoutCallbacks *callbacks,
                                        uim_LayoutDiag *diags, size_t diag_cap,
                                        size_t *out_diag_count, uim_LayoutReport *report);

/* ---- UIRJ section codec / 布局节编解码 ------------------------------- */
/* Encode the document (plus retained unknown passthrough lines) as UIRJ
 * layout-section text. Serialize 布局节为文本。 */
uim_Result uim_layout_document_encode_section(const uim_LayoutDocument *doc,
                                              unsigned char **out_data, size_t *out_size);
/* Decode a whole UIRJ text buffer: body passthrough is retained verbatim and
 * the layout section is parsed. Legacy buffers without a section load with
 * revision 0 and an empty node list (read-time migration, no source change).
 * 解析整份 UIRJ 文本：主体原样透传，布局节解析；无节旧档按 revision 0
 * 读时迁移。 */
uim_Result uim_layout_document_decode_uirj_text(const unsigned char *data, size_t size,
                                                uim_LayoutDocument **out_doc,
                                                uim_LayoutDiag *diags, size_t diag_cap,
                                                size_t *out_diag_count, uim_LayoutReport *report);

/* ---- File IO / 写盘事务 ------------------------------------------------ */
/* Read-only load: memory migration only, the source file is never written.
 * 只读加载：仅内存迁移，不写源文件。 */
uim_Result uim_layout_document_load_from_uirj_file(const char *path, uim_LayoutDocument **out_doc,
                                                  uim_LayoutDiag *diags, size_t diag_cap,
                                                  size_t *out_diag_count, uim_LayoutReport *report);

/* Write-time transaction: validate -> serialize to temp -> backup (.bak) ->
 * atomic replace -> migration journal. Validation failure keeps the original
 * file untouched. 写盘事务：校验 → 临时文件 → 备份 .bak → 原子替换 → 迁移
 * 日志；校验失败不覆盖原文件。 */
uim_Result uim_layout_document_save_to_uirj_file(const uim_LayoutDocument *doc, const char *path,
                                                 const uim_LayoutCallbacks *callbacks,
                                                 uim_LayoutDiag *diags, size_t diag_cap,
                                                 size_t *out_diag_count, uim_LayoutReport *report);

/* ---- Legacy settings_layout.txt migration / 旧覆盖文件迁移 -------------- */
/* Parse the five legacy line kinds (tab/item/btn/itemcolor/btncolor) and map
 * them to stable layout nodes. Unmappable entries are dropped with a WARNING
 * diagnostic carrying the original line number and reason (never silently
 * swallowed). 迁移五种旧行格式为稳定节点；无法映射条目丢弃并输出带行号的
 * WARNING 诊断。 */
uim_Result uim_layout_document_migrate_settings_layout(const char *text, size_t size,
                                                        uim_LayoutDocument *doc,
                                                        uim_LayoutDiag *diags, size_t diag_cap,
                                                        size_t *out_diag_count,
                                                        uim_LayoutReport *report);

#ifdef __cplusplus
}
#endif

#endif /* UIM_LAYOUT_DOCUMENT_H */
