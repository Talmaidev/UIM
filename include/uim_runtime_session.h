#ifndef UIM_RUNTIME_SESSION_H
#define UIM_RUNTIME_SESSION_H
/* UIM RuntimeSession: the single runtime state owner for one bound layout
 * document. One ComponentManager per session; page instances, layout revision,
 * authoritative bounds/selection, pending patches, authoring lock, command
 * dedup records and the run mode all live in the session instance. There is
 * no file-level active session: every entry point takes the session explicitly.
 * 运行期唯一状态所有者：每 Session 一个 ComponentManager；页面实例、布局修订、
 * 权威 bounds/selection、待提交 patch、authoring-lock、去重记录与 run_mode 都在实例里。
 * 不存在文件级活动 session，所有入口显式传 session。 */

#include "uim_component_manager.h"
#include "uim_edit_channel.h"
#include "uim_types.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct UIM_RuntimeSession UIM_RuntimeSession;

/* Page-container adapter table. The Host/Editor binds these to the real
 * zcsr_ui_page_manager; the Session only holds page instance lifecycle through
 * these hooks (no direct link from zcsr_uim_document to the page manager, to
 * avoid a link cycle). 适配表：Host 绑定到真实 page manager，Session 经此托管页面实例。 */
typedef struct uim_PageContainerHooks {
    void *user;
    /* Create a page instance for the stable page key; returns an opaque container
     * page id, or 0 on failure. */
    uint64_t (*create_page)(void *user, const char *page_key);
    bool (*destroy_page)(void *user, uint64_t container_page_id);
    bool (*find_page)(void *user, const char *page_key, uint64_t *out_container_page_id);
    bool (*set_page_visible)(void *user, uint64_t container_page_id, bool visible);
} uim_PageContainerHooks;

/* Non-owning handle held by the Editor / Player; becomes invalid once the
 * owning Host shuts the session down. 非拥有型 handle；Host shutdown 后失效。 */
typedef struct uim_SessionHandle {
    UIM_RuntimeSession *session;
    uint64_t session_id;
} uim_SessionHandle;

typedef struct uim_RuntimeSessionConfig {
    const char *document_id;          /* stable document id; required */
    uint64_t initial_layout_revision; /* persisted layout_revision; 0 for new/migrated */
    /* Optional pre-built manager (borrowed, not destroyed by the session).
     * NULL => the session creates and owns its own ComponentManager. */
    UIM_ComponentManager *manager;
    /* Optional page to instantiate eagerly at creation (uim_PAGE_INVALID = none). */
    uim_PageId initial_page;
    /* Optional page-container adapter table (may be NULL: no external pages). */
    const uim_PageContainerHooks *page_hooks;
} uim_RuntimeSessionConfig;

uim_Result uim_runtime_session_create(const uim_RuntimeSessionConfig *config,
                                      UIM_RuntimeSession **out_session);

/* Ordered shutdown: stop new commands -> cancel gestures -> resolve pending
 * patches -> release lock -> stop tick -> destroy page instances -> destroy
 * ComponentManager (when owned) -> release runtime resources -> clear queues.
 * Idempotent; the struct stays allocated until destroy(). 按因果顺序关闭，幂等。 */
uim_Result uim_runtime_session_shutdown(UIM_RuntimeSession *session);
void uim_runtime_session_destroy(UIM_RuntimeSession *session);
bool uim_runtime_session_is_shutdown(const UIM_RuntimeSession *session);

uint64_t uim_runtime_session_id(const UIM_RuntimeSession *session);
const char *uim_runtime_session_document_id(const UIM_RuntimeSession *session);
UIM_ComponentManager *uim_runtime_session_manager(UIM_RuntimeSession *session);

/* Non-owning handle helpers. */
uim_SessionHandle uim_runtime_session_handle(const UIM_RuntimeSession *session);
bool uim_session_handle_valid(const uim_SessionHandle *handle);

/* run_mode: Editing / Playing / Paused. Play/Pause/Stop only switch simulation
 * tick, input ownership and authoring-lock visibility; they never rebuild the
 * session or reset layout_revision / handle generation / bounds / selection /
 * dedup records. Stop returns to Editing. */
uim_Result uim_runtime_session_set_run_mode(UIM_RuntimeSession *session, uim_RunMode mode);
uim_RunMode uim_runtime_session_run_mode(const UIM_RuntimeSession *session);

uint64_t uim_runtime_session_layout_revision(const UIM_RuntimeSession *session);

/* Instantiate every editable page node of `page` with a handle{index,generation}.
 * Node identity is the document stable node id (uim_NodeInfo.stable_key).
 * Re-instantiating a page bumps the generation of recreated nodes. */
uim_Result uim_runtime_session_instantiate_page(UIM_RuntimeSession *session, uim_PageId page);

/* Current active page (uim_PAGE_INVALID when none). */
uim_PageId uim_runtime_session_active_page(const UIM_RuntimeSession *session);
/* Explicitly set the active page (no instantiation, no revision change). */
uim_Result uim_runtime_session_set_active_page(UIM_RuntimeSession *session, uim_PageId page);

uim_Result uim_runtime_session_find_handle(const UIM_RuntimeSession *session,
                                           const char *node_id, uim_Handle *out_handle);

/* Authoritative bounds snapshot for one node (session/document/revision/handle/
 * bounds_generation/rect/clip). */
uim_Result uim_runtime_session_bounds(const UIM_RuntimeSession *session,
                                      const char *node_id, uim_BoundsRecord *out_record);

/* Authoritative selection; bumps selection_revision on change. */
uim_Result uim_runtime_session_set_selection(UIM_RuntimeSession *session, uim_PageId page,
                                             const uim_NodeId *nodes, size_t count);
uim_Result uim_runtime_session_get_selection(const UIM_RuntimeSession *session,
                                             uim_SelectionSnapshot *out_snapshot);

/* Runtime registry base: the runtime/game side registers string Action IDs and
 * resolves document bindings against it (unregistered => Semantic ERROR). */
typedef bool (*uim_ActionHandlerFn)(void *user, const char *action_id, uim_Value value);
uim_Result uim_runtime_session_register_action(UIM_RuntimeSession *session,
                                               const char *action_id, uim_ActionHandlerFn handler,
                                               void *user);
bool uim_runtime_session_has_action(const UIM_RuntimeSession *session, const char *action_id);
uim_Result uim_runtime_session_dispatch_action(UIM_RuntimeSession *session,
                                               const char *action_id, uim_Value value);

/* Current Action binding string stored for a node (from document/patch). */
uim_Result uim_runtime_session_node_action_binding(const UIM_RuntimeSession *session,
                                                   const char *node_id, char *out, size_t cap);

/* Input arbitration helper: a page carrying a live (non-expired) authoring lock
 * receives no pointer/keyboard input, while simulation and rendering continue. */
bool uim_runtime_session_page_accepts_input(const UIM_RuntimeSession *session, uim_PageId page);

/* ---------- Input arbitration (DEC-INPUT-ARBITRATION) ---------- */

/* Host/Editor sets whether the Editor UI consumed the current input. When true,
 * Runtime must not forward this input to game pages. */
void uim_runtime_session_set_editor_owns_input(UIM_RuntimeSession *session, bool owns);
/* Runtime may forward input to an unlocked page only when the Editor did not
 * consume it. */
bool uim_runtime_session_input_allowed(const UIM_RuntimeSession *session, uim_PageId page);

/* Pointer capture ownership: Runtime/Editor captures the pointer for a gesture. */
uim_Result uim_runtime_session_capture_pointer(UIM_RuntimeSession *session, uint64_t gesture_id);
uim_Result uim_runtime_session_release_pointer(UIM_RuntimeSession *session);
bool uim_runtime_session_has_pointer_capture(const UIM_RuntimeSession *session,
                                             uint64_t *out_gesture_id);

/* ---------- Frame-boundary batch (C3.2 / C3.6) ---------- */

/* Enqueue a patch for the next frame boundary; does not apply now. */
uim_Result uim_runtime_session_submit_patch(UIM_RuntimeSession *session,
                                             const uim_PatchEnvelope *envelope, uim_Ack *out_ack);
/* Frame boundary: the whole pending set is ONE transaction. Every envelope
 * validates protocol/session/document/authoring-lock and base_revision against
 * the frame-start layout revision plus all op/preview capacities, and is
 * applied sequentially on one manager+session snapshot; after the whole frame
 * succeeds the revision advances once and every Ack carries the same
 * accepted_revision (bounds/selection synchronized), then the dedup records
 * are written. If ANY envelope fails, manager/instances/previews/selection/
 * dedup/revision are all rolled back (no partial commit, no partial dedup):
 * the failing command keeps its own failure Ack and the other commands report
 * REJECTED with TRANSIENT. acks/out_count are caller-provided; out_count is
 * the Ack count written. 帧边界整批事务：任一信封失败则整帧回滚，零部分提交。 */
uim_Result uim_runtime_session_flush_pending(UIM_RuntimeSession *session,
                                              uim_Ack *out_acks, size_t ack_cap,
                                              size_t *out_count);

/* ---------- Layout viewport ( drives anchor resolve ) ---------- */

uim_Result uim_runtime_session_set_viewport(UIM_RuntimeSession *session, float width, float height);

/* Advance the deterministic session clock. When the current authoring lock has
 * already expired, the lock is released and every active gesture is cancelled
 * automatically (no revision, no history). */
uim_Result uim_runtime_session_advance_time(UIM_RuntimeSession *session, uint64_t now_ms);

/* Destroy the external page instance bound to `page_key` through the container
 * hooks, drop its instance entries, and cancel every active gesture bound to
 * that page (no revision, no history). */
uim_Result uim_runtime_session_destroy_page(UIM_RuntimeSession *session, const char *page_key);

/* ---------- Hot reload transaction (C3.7): single atomic commit ---------- */

/* Single atomic reload transaction. expected_revision != layout_revision ->
 * returns uim_OK with ACK_CONFLICT (accepted_revision = current), zero change.
 * shutdown -> uim_ERR_STATE, zero change. Any validation/staging failure ->
 * returns uim_OK with ACK_REJECTED, zero change of manager/page/handles/lock/
 * revision/reload_requested/container_pages/retired. Success -> ACK_ACCEPTED,
 * accepted_revision == old+1, layout_revision exactly +1, reload_requested=true,
 * old manager retired (fence-gated), instances/container tracking rebuilt.
 * `new_manager` is borrowed and owned by the caller. */
uim_Result uim_runtime_session_reload_commit(UIM_RuntimeSession *session,
                                             uint64_t expected_revision,
                                             UIM_ComponentManager *new_manager,
                                             uim_PageId new_page, uim_NodeId new_root,
                                             uim_Ack *out_ack);

/* Drain the GPU fence and release all queued retired resources. */
uim_Result uim_runtime_session_reload_drain_fence(UIM_RuntimeSession *session);

/* Callback invoked by reload_drain_fence for each retired opaque resource once
 * its fence has drained. The callback owns the resource release; the session
 * never frees it directly. May be NULL to disable the callback (queued
 * resources are only counted). */
typedef void (*uim_RetireReleaseFn)(void *resource, void *user);
/* Register the retire-release callback and its opaque user pointer. Pass NULL
 * fn to detach. Subsequent drain_fence calls dispatch through this callback. */
uim_Result uim_runtime_session_reload_set_retire_release(UIM_RuntimeSession *session,
                                                         uim_RetireReleaseFn fn, void *user);

/* Register the host GPU fence query. Returns the most recently completed fence
 * value; retired resources are released only once the drain fence reaches the
 * resource's expire fence. Pass NULL fn to detach: subsequent drains release
 * without a fence gate (legacy immediate behavior). 注册 host GPU fence 查询；
 * 退役资源在 drain fence 达到其到期值后才释放；fn=NULL 回到无门控即时释放。 */
uim_Result uim_runtime_session_reload_set_fence_source(UIM_RuntimeSession *session,
                                                       uint64_t (*fence_query)(void *user),
                                                       void *user);

/* External reload was requested while the session is busy; Editor re-Syncs.
 * Peek (non-consuming): returns the current flag without clearing it. */
bool uim_runtime_session_external_reload_requested(const UIM_RuntimeSession *session);
/* Consume the external-reload request: returns the old reload_requested value
 * and clears it. NULL session returns false. Peek after a true consume reads
 * false; consuming again returns false. 读取并清零 reload_requested，返回旧值。 */
bool uim_runtime_session_consume_external_reload(UIM_RuntimeSession *session);

#ifdef __cplusplus
}
#endif
#endif /* UIM_RUNTIME_SESSION_H */