#ifndef UIM_EDIT_CHANNEL_H
#define UIM_EDIT_CHANNEL_H
/* UIM edit channel: authoritative Sync, Patch Envelope, Layout Revision CAS,
 * gesture preview/cancel, Ack, command idempotency, authoring lock and the
 * shared encode/decode layer (same-process calls use the same structs).
 * 编辑通道：权威 Sync、Patch 信封、Layout Revision CAS、手势预览/取消、回执、命令幂等、
 * authoring-lock 与同进程/序列化共用的编解码层。
 *
 * Contract anchors: edit_channel.md C3.0-C3.7, ownership.md C1,
 * layout_document.md C4. All functions take the session explicitly; there is
 * no file-level active session. 所有函数显式接收 session，不存在文件级活动 session。 */

#include "uim_component_manager.h"
#include "uim_types.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UIM_EDIT_PROTOCOL_VERSION 1u
#define UIM_EDIT_ID_CAP 96u
#define UIM_EDIT_TOKEN_CAP 64u
#define UIM_EDIT_DIAG_CAP 256u
#define UIM_EDIT_TYPE_CAP 32u
#define UIM_EDIT_MAX_NODES 512u
#define UIM_EDIT_MAX_BOUNDS 512u
/* Maximum formal operations carried in one patch envelope (single revision,
 * single history transaction). 单次信封内的形式操作上限（单 revision、单历史）。 */
#define UIM_EDIT_MAX_OPS 512u
/* Maximum number of pending envelopes flushed together at one frame boundary.
 * Separate from UIM_EDIT_MAX_OPS so a large envelope does not bloat the
 * per-frame queue (each envelope is a large value). 帧边界排队信封数上限，
 * 与单信封操作数解耦，避免大信封放大队列常驻内存。 */
#define UIM_EDIT_MAX_PENDING 32u
#define UIM_EDIT_MAX_SELECTION 16u
#define UIM_EDIT_MAX_DEDUP 128u
#define UIM_EDIT_CONFIG_CAP 256u

/* Runtime instance handle: index plus generation. A stale generation never
 * resolves to a newer object. 运行实例 handle：index + generation；旧 generation 不解析到新对象。 */
typedef struct uim_Handle { uint32_t index; uint32_t generation; } uim_Handle;

/* Session run mode. Play/Pause/Stop are transitions; Stop returns to Editing.
 * Session run_mode 三值；Play/Pause/Stop 只是模式切换，Stop 回到 Editing。 */
typedef enum uim_RunMode {
    uim_RUN_MODE_EDITING = 0,
    uim_RUN_MODE_PLAYING,
    uim_RUN_MODE_PAUSED
} uim_RunMode;

/* Sync reasons are diagnostic only; they never change Sync semantics. */
typedef enum uim_SyncReason {
    uim_SYNC_ATTACH = 0,
    uim_SYNC_CONFLICT,
    uim_SYNC_INVALID_TARGET,
    uim_SYNC_EXTERNAL_RELOAD,
    uim_SYNC_RESYNC
} uim_SyncReason;

typedef enum uim_AuthoringLockState {
    uim_AUTHORING_LOCK_NONE = 0,
    uim_AUTHORING_LOCK_HELD_BY_EDITOR,
    uim_AUTHORING_LOCK_HELD_BY_OTHER,
    uim_AUTHORING_LOCK_EXPIRED
} uim_AuthoringLockState;

/* Authoritative bounds snapshot with the three-version tuple
 * (layout_revision + handle generation + bounds_generation). */
typedef struct uim_BoundsRecord {
    uint64_t session_id;
    char document_id[UIM_EDIT_ID_CAP];
    uint64_t layout_revision;
    char node_id[UIM_EDIT_ID_CAP];
    char page_id[UIM_EDIT_ID_CAP];
    uim_Handle handle;
    uint32_t bounds_generation;
    uim_Rect rect;
    uim_Rect clip;
} uim_BoundsRecord;

typedef struct uim_NodeInstanceRecord {
    char node_id[UIM_EDIT_ID_CAP];
    char page_id[UIM_EDIT_ID_CAP];
    char component_type[UIM_EDIT_TYPE_CAP];
    uim_Handle handle;
} uim_NodeInstanceRecord;

typedef struct uim_SelectionSnapshot {
    uint64_t selection_revision;
    char page_id[UIM_EDIT_ID_CAP];
    size_t count;
    char node_ids[UIM_EDIT_MAX_SELECTION][UIM_EDIT_ID_CAP];
} uim_SelectionSnapshot;

/* ---------- C3.0 Sync (read-only authoritative snapshot) ---------- */

typedef struct uim_SyncRequest {
    uint32_t sync_request_id;
    uint64_t session_id;
    char document_id[UIM_EDIT_ID_CAP];
    uim_SyncReason reason;
    bool has_known_layout_revision;
    uint64_t known_layout_revision;
} uim_SyncRequest;

typedef struct uim_SyncResponse {
    uint32_t sync_request_id;
    uint64_t session_id;
    char document_id[UIM_EDIT_ID_CAP];
    uint64_t layout_revision;
    size_t node_count;
    uim_NodeInstanceRecord nodes[UIM_EDIT_MAX_NODES];
    size_t bounds_count;
    uim_BoundsRecord bounds[UIM_EDIT_MAX_BOUNDS];
    uim_SelectionSnapshot selection;
    uim_AuthoringLockState authoring_lock;
    char authoring_lock_token[UIM_EDIT_TOKEN_CAP];
    uim_RunMode run_mode;
} uim_SyncResponse;

/* ---------- C3.1 Patch Envelope ---------- */

typedef enum uim_PatchOpType {
    uim_PATCH_OP_SET_CONSTRAINT = 1,
    uim_PATCH_OP_SET_STYLE_TOKEN,
    uim_PATCH_OP_SET_VISIBILITY,
    uim_PATCH_OP_REORDER,
    uim_PATCH_OP_REBIND_ACTION,
    /* Gesture-only temporary override: never writes the document/history and
     * never advances the formal layout revision. */
    uim_PATCH_OP_GESTURE_PREVIEW_OVERRIDE,
    /* Structural authoring ops (Editor hierarchy add / remove / drag-reparent). */
    uim_PATCH_OP_ADD_NODE,
    uim_PATCH_OP_REMOVE_NODE,
    uim_PATCH_OP_REPARENT,
    /* Formal geometry / component instance / key / page lifecycle ops. */
    uim_PATCH_OP_SET_RECT = 10,
    uim_PATCH_OP_ATTACH_COMPONENT,
    uim_PATCH_OP_DETACH_COMPONENT,
    uim_PATCH_OP_SET_COMPONENT_PROPERTY,
    uim_PATCH_OP_SET_STABLE_KEY,
    uim_PATCH_OP_ADD_PAGE,
    uim_PATCH_OP_REMOVE_PAGE,
    /* Remove the instance override for one property; query falls back to the
     * builtin default. Idempotent. Targets instance_id or node_id + type. */
    uim_PATCH_OP_CLEAR_COMPONENT_PROPERTY = 17,
    /* Persistent node lock flag: forbids structural/geometry/property edits. */
    uim_PATCH_OP_SET_LOCKED = 18,
    /* Page display name: node_id = stable page key, page_name = new display name. */
    uim_PATCH_OP_SET_PAGE_NAME = 19
} uim_PatchOpType;

typedef struct uim_PatchOp {
    uim_PatchOpType op;
    char node_id[UIM_EDIT_ID_CAP];   /* stable node id, never an array index */
    uim_Handle handle;               /* target handle generation from latest Sync/Ack */
    uim_LayoutConstraints constraints;
    uim_Rect rect;
    char style_token[UIM_EDIT_ID_CAP];
    bool visible;
    bool enabled;
    int32_t z_order;
    uint32_t child_order;
    char action_binding[UIM_EDIT_ID_CAP];
    /* Structural ops: ADD_NODE target page / component; REMOVE/REPARENT parent. */
    char parent_id[UIM_EDIT_ID_CAP];
    char new_page_id[UIM_EDIT_ID_CAP];
    uim_ComponentTypeId component_id;
    char component_type[UIM_EDIT_TYPE_CAP];
    /* Tail (ABI: appended after the existing fields; default-initialized).
     * component-instance / property ops carry the instance + property identity
     * and a deep-copied value; stable-key and page ops carry their strings. */
    uim_ComponentInstanceId instance_id;
    uim_PropertyId property_id;
    uim_Value value;
    char value_text[UIM_EDIT_ID_CAP];
    char stable_key[UIM_EDIT_ID_CAP];
    char page_name[UIM_EDIT_ID_CAP];
    /* Tail (ABI: appended after the existing fields; default-initialized).
     * ADD_NODE carries the full node data needed for duplicate/undo: action id,
     * binding id and the inline component-config blob (deep copied by the
     * manager). component_config_size 0 means no config blob. */
    uim_ActionId action_id;
    uim_BindingId binding_id;
    uint32_t component_config_size;
    uint8_t component_config[UIM_EDIT_CONFIG_CAP];
    bool locked;
} uim_PatchOp;

typedef struct uim_PatchEnvelope {
    uint32_t protocol_version;
    uint64_t session_id;
    char document_id[UIM_EDIT_ID_CAP];
    uint64_t base_revision;          /* CAS precondition */
    uint64_t command_id;             /* idempotency key */
    uint64_t gesture_id;             /* 0 = non-gesture command */
    char authoring_lock_token[UIM_EDIT_TOKEN_CAP];
    size_t operation_count;
    uim_PatchOp operations[UIM_EDIT_MAX_OPS];
} uim_PatchEnvelope;

/* ---------- C3.4 Ack ---------- */

typedef enum uim_AckStatus {
    uim_ACK_ACCEPTED = 0,
    uim_ACK_REJECTED,
    uim_ACK_CONFLICT
} uim_AckStatus;

typedef enum uim_EditErrorCode {
    uim_EDIT_ERR_NONE = 0,
    uim_EDIT_ERR_REVISION_CONFLICT,
    uim_EDIT_ERR_LOCK_DENIED,
    uim_EDIT_ERR_LOCK_EXPIRED,
    uim_EDIT_ERR_VALIDATION_FAILED,
    uim_EDIT_ERR_INVALID_TARGET,
    uim_EDIT_ERR_TRANSIENT,
    uim_EDIT_ERR_UNKNOWN,
    uim_EDIT_ERR_PROTOCOL
} uim_EditErrorCode;

/* Runtime canonical values for one node: the Editor reconciles against these
 * instead of assuming the requested value was the result. */
typedef struct uim_CanonicalNode {
    char node_id[UIM_EDIT_ID_CAP];
    uim_Handle handle;
    uim_Rect rect;
    bool visible;
    bool enabled;
    int32_t z_order;
    uint32_t child_order;
    uim_LayoutConstraints constraints;
    char style_token[UIM_EDIT_ID_CAP];
    char action_binding[UIM_EDIT_ID_CAP];
    /* Tail: component instance identity and the echoed property value (deep
     * copy for strings). Editor reads instance_id to locate the attached
     * component instance; property_id/value echo the last property write. */
    uim_ComponentInstanceId instance_id;
    uim_PropertyId property_id;
    uim_Value value;
    char value_text[UIM_EDIT_ID_CAP];
} uim_CanonicalNode;

typedef struct uim_Ack {
    uint64_t command_id;
    uint64_t gesture_id;
    uint64_t session_id;
    uim_AckStatus status;
    bool preview;            /* true: gesture preview ack; no formal revision/history */
    bool noop;               /* accepted without effective change; revision unchanged */
    bool dedup;              /* duplicate command_id: original result was replayed */
    uint64_t accepted_revision;
    size_t canonical_count;
    uim_CanonicalNode canonical[UIM_EDIT_MAX_OPS];
    size_t bounds_count;
    uim_BoundsRecord bounds[UIM_EDIT_MAX_BOUNDS];
    uim_SelectionSnapshot selection;
    uim_EditErrorCode error_code;
    char diagnostic[UIM_EDIT_DIAG_CAP];
    /* Tail: page lifecycle ops report the created page id here. */
    uim_PageId created_page;
} uim_Ack;

/* ---------- Authoring lock ---------- */

typedef enum uim_LockOp {
    uim_LOCK_OP_ACQUIRE = 1,
    uim_LOCK_OP_RENEW,
    uim_LOCK_OP_RELEASE
} uim_LockOp;

typedef enum uim_LockStatus {
    uim_LOCK_STATUS_GRANTED = 0,
    uim_LOCK_STATUS_DENIED,
    uim_LOCK_STATUS_EXPIRED,
    uim_LOCK_STATUS_RELEASED,
    uim_LOCK_STATUS_CONFLICT
} uim_LockStatus;

typedef struct uim_LockRequest {
    uint64_t session_id;
    char document_id[UIM_EDIT_ID_CAP];
    char page_id[UIM_EDIT_ID_CAP];
    uim_LockOp op;
    char authoring_lock_token[UIM_EDIT_TOKEN_CAP];
    bool has_expected_layout_revision;
    uint64_t expected_layout_revision;
} uim_LockRequest;

typedef struct uim_LockReceipt {
    uint64_t session_id;
    char document_id[UIM_EDIT_ID_CAP];
    char page_id[UIM_EDIT_ID_CAP];
    uim_LockOp op;
    uim_LockStatus status;
    char authoring_lock_token[UIM_EDIT_TOKEN_CAP];
    uint64_t expires_at_ms;
    uint64_t layout_revision;
    uim_EditErrorCode error_code;
    char diagnostic[UIM_EDIT_DIAG_CAP];
} uim_LockReceipt;

/* Forward declaration; the concrete struct lives in uim_runtime_session.h. */
struct UIM_RuntimeSession;

/* C3.0: read-only authoritative snapshot. Never changes layout_revision,
 * never writes history or dedup records. 只读，不改 revision、不写历史/去重记录。 */
uim_Result uim_edit_sync(struct UIM_RuntimeSession *session,
                         const uim_SyncRequest *request,
                         uim_SyncResponse *out_response);

/* Authoring lock acquire / renew / release. Runtime owns and checks the lock. */
uim_Result uim_edit_lock(struct UIM_RuntimeSession *session,
                         const uim_LockRequest *request,
                         uim_LockReceipt *out_receipt);

/* C3.1-C3.5: validate and atomically apply one patch envelope at the frame
 * boundary; always fills out_ack (accepted / rejected / conflict). Returns
 * uim_OK when the envelope was processed (inspect ack->status), or an error
 * result only for invalid arguments / allocation failure. */
uim_Result uim_edit_apply_patch(struct UIM_RuntimeSession *session,
                                const uim_PatchEnvelope *envelope,
                                uim_Ack *out_ack);

/* C3.5: look up the stored result of a command_id (timeout/unknown-result
 * query). Returns uim_ERR_NOT_FOUND when the command is unknown. */
uim_Result uim_edit_query_command(const struct UIM_RuntimeSession *session,
                                  uint64_t command_id, uim_Ack *out_ack);

/* C3.3: cancel one gesture transaction: drops preview state, writes no history
 * and does not change the revision. Returns uim_ERR_NOT_FOUND if no active
 * gesture with that id exists. */
uim_Result uim_edit_cancel_gesture(struct UIM_RuntimeSession *session,
                                   uint64_t gesture_id);

/* C3.3: Begin a gesture transaction: validate lock + base revision, record the
 * baseline revision. The gesture_id is supplied by the Editor/Host. */
uim_Result uim_edit_gesture_begin(struct UIM_RuntimeSession *session, uint64_t gesture_id,
                                  uint64_t base_revision, const char *lock_token,
                                  uim_Ack *out_ack);

/* C3.3: Commit the formal envelope of an active gesture. Validates and applies
 * atomically; produces one new revision and one committable result. */
uim_Result uim_edit_gesture_commit(struct UIM_RuntimeSession *session, uint64_t gesture_id,
                                    const uim_PatchEnvelope *formal, uim_Ack *out_ack);

/* C3.3: Cancel every active gesture (drop preview, no history, no revision). */
uim_Result uim_edit_gesture_cancel_all(struct UIM_RuntimeSession *session, const char *reason);

/* Cancel-trigger events: window lost focus, pointer capture lost. Both drop the
 * active gesture preview and restore input ownership. */
uim_Result uim_edit_on_focus_lost(struct UIM_RuntimeSession *session);
uim_Result uim_edit_on_pointer_capture_lost(struct UIM_RuntimeSession *session);

/* C3.4: late-回执 reconciliation. Returns true only when the bounds/selection
 * record still matches the authoritative session state (revision/generation). */
bool uim_edit_bounds_is_current(const struct UIM_RuntimeSession *session,
                                const uim_BoundsRecord *bounds);
bool uim_edit_selection_is_current(const struct UIM_RuntimeSession *session,
                                    const uim_SelectionSnapshot *selection);

/* Deterministic clock (milliseconds) for authoring-lock expiry. */
void uim_edit_set_now_ms(struct UIM_RuntimeSession *session, uint64_t now_ms);
uint64_t uim_edit_now_ms(const struct UIM_RuntimeSession *session);
/* Lock time-to-live in milliseconds (default 30000 when non-zero is not set). */
void uim_edit_set_lock_ttl_ms(struct UIM_RuntimeSession *session, uint64_t ttl_ms);

/* Shared codec: same-process calls and future IPC use the same structs. */
uim_Result uim_edit_envelope_encode(const uim_PatchEnvelope *envelope,
                                    unsigned char **out_data, size_t *out_size);
uim_Result uim_edit_envelope_decode(const unsigned char *data, size_t size,
                                    uim_PatchEnvelope *out_envelope);
uim_Result uim_edit_ack_encode(const uim_Ack *ack,
                               unsigned char **out_data, size_t *out_size);
uim_Result uim_edit_ack_decode(const unsigned char *data, size_t size,
                               uim_Ack *out_ack);
void uim_edit_bytes_free(unsigned char *data);

#ifdef __cplusplus
}
#endif
#endif /* UIM_EDIT_CHANNEL_H */