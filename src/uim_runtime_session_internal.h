#ifndef UIM_RUNTIME_SESSION_INTERNAL_H
#define UIM_RUNTIME_SESSION_INTERNAL_H
/* UIM RuntimeSession internal layout.
 * The concrete struct lives here so the session, component runtime and edit
 * channel share one state owner. Everything mutable belongs to the session
 * instance; there are intentionally no file-level mutable statics (constants
 * only). 具体结构体仅放在本内部头：session、component runtime、edit channel
 * 共享同一状态所有者。所有可变状态都在 session 实例内；不允许文件级可变静态。 */

#include "uim_runtime_session.h"
#include "uim_component_registry.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UIM_ACTION_REGISTRY_CAP 64u
#define UIM_INTERNAL_LOCK_DEFAULT_TTL_MS 30000u

/* ---------- Playback snapshot state (migrated from legacy runtime) -------- */

typedef struct RuntimePropSnapshot {
    uim_PropertyId id;
    uim_Value value; /* deep-owned copy */
} RuntimePropSnapshot;

typedef struct RuntimeComponentSnapshot {
    uim_ComponentInstanceInfo info;
    size_t property_count;
    RuntimePropSnapshot *properties;
} RuntimeComponentSnapshot;

typedef struct PageNodeSnapshot {
    uim_NodeId id;
    uim_NodeId parent_id;
    uim_Rect rect;
    uim_LayoutConstraints layout;
    bool visible;
    bool enabled;
    bool locked;
    int32_t z_order;
    uim_ActionId action_id;
    uint32_t child_order;
    uim_Space space;
    uim_Transform3 transform;
    void *component_config;
    size_t component_config_size;
    size_t component_count;
    RuntimeComponentSnapshot *components;
} PageNodeSnapshot;

/* ---------- Instance / preview / dedup / action registry entries -------- */

typedef struct UIM_InstanceEntry {
    char node_id[UIM_EDIT_ID_CAP];        /* stable document node id (stable_key) */
    char page_id[UIM_EDIT_ID_CAP];         /* stable page key */
    char component_type[UIM_EDIT_TYPE_CAP];
    uim_NodeId node_id_mgr;               /* manager-local node id */
    uim_Handle handle;
    uim_Rect rect;
    uim_Rect clip;
    uim_LayoutConstraints constraints;
    char style_token[UIM_EDIT_ID_CAP];
    bool visible;
    bool enabled;
    bool locked;
    int32_t z_order;
    uint32_t child_order;
    char action_binding[UIM_EDIT_ID_CAP];
    uint32_t bounds_generation;
    uim_ComponentInstanceId instance_id;
    /* Last property write echoed back into the Ack canonical entry. */
    uim_PropertyId last_property_id;
    uim_Value last_value;
    char last_value_text[UIM_EDIT_ID_CAP];
} UIM_InstanceEntry;

/* Gesture-only temporary override: never advances the formal revision. */
typedef struct UIM_PreviewEntry {
    bool active;
    uint64_t gesture_id;
    char node_id[UIM_EDIT_ID_CAP];
    uim_Rect rect;
    uim_LayoutConstraints constraints;
} UIM_PreviewEntry;

typedef struct UIM_DedupEntry {
    bool occupied;
    uint64_t command_id;
    uim_Ack stored_ack;
} UIM_DedupEntry;

typedef struct UIM_ActionEntry {
    char action_id[UIM_EDIT_ID_CAP];
    uim_ActionHandlerFn handler;
    void *user;
} UIM_ActionEntry;

struct UIM_RuntimeSession {
    uint64_t session_id;
    char document_id[UIM_EDIT_ID_CAP];

    bool owns_manager;
    UIM_ComponentManager *manager;

    uim_RunMode run_mode;
    bool paused;
    bool shutdown;

    /* Playback snapshot state migrated from the legacy file-level runtime. */
    PageNodeSnapshot *snapshots;
    size_t snapshot_count;
    bool active;
    uim_PageId active_page;
    int goto_request;

    /* Layout revision and the authoritative node instance table. */
    uint64_t layout_revision;
    UIM_InstanceEntry instances[UIM_EDIT_MAX_NODES];
    size_t instance_count;

    /* Authoritative selection. */
    uim_SelectionSnapshot selection;

    /* Authoring lock (page-scoped; empty page_id = document level). */
    bool lock_held;
    char lock_token[UIM_EDIT_TOKEN_CAP];
    char lock_page_id[UIM_EDIT_ID_CAP];
    uint64_t lock_expires_at_ms;
    uint64_t lock_counter;

    /* Deterministic clock and lock TTL. */
    uint64_t now_ms;
    uint64_t lock_ttl_ms;

    /* Command idempotency records (original ack, including failures). */
    UIM_DedupEntry dedup[UIM_EDIT_MAX_DEDUP];
    size_t dedup_evict[UIM_EDIT_MAX_DEDUP]; /* insertion order, oldest first */
    size_t dedup_count;

    /* Active gesture preview overrides. */
    UIM_PreviewEntry previews[UIM_EDIT_MAX_NODES];
    size_t preview_count;

    /* Runtime-side action registry: string action id -> handler. */
    UIM_ActionEntry actions[UIM_ACTION_REGISTRY_CAP];
    size_t action_count;

    /* Page-container adapter hooks and the container page ids created by them. */
    uim_PageContainerHooks hooks;
    uint64_t container_pages[UIM_EDIT_MAX_NODES];
    size_t container_page_count;

    /* Layout viewport used to resolve anchored nodes. */
    float viewport_width;
    float viewport_height;

    /* Input arbitration state. */
    bool editor_owns_input;
    bool pointer_captured;
    uint64_t pointer_capture_gesture;

    /* Active gesture transaction. */
    bool gesture_active;
    uint64_t active_gesture;
    uint64_t gesture_baseline_revision;

    /* Pending patch queue flushed atomically at the frame boundary. */
    uim_PatchEnvelope pending[UIM_EDIT_MAX_PENDING];
    uim_Ack pending_acks[UIM_EDIT_MAX_PENDING];
    size_t pending_count;

    /* Hot reload transaction state. */
    bool reload_requested;
    void *retired[32u];
    uint64_t retire_expire[32u]; /* fence value at which each retired resource may be released;
                                   0 means "no fence gate" (released on the next drain). */
    size_t retired_count;
    uint32_t fence_counter;

    /* Host fence query: returns the most recent completed GPU fence. NULL means
     * drain without a fence gate (legacy immediate release). */
    uint64_t (*fence_query)(void *user);
    void *fence_query_user;

    /* Retire-release callback dispatched once per retired resource at drain. */
    uim_RetireReleaseFn retire_release_fn;
    void *retire_release_user;

    /* Authoritative root node for the currently bound document (rebind target). */
    uim_NodeId root_node;
    /* Editor-owned scratch block for one full-capacity patch envelope (heap). */
    void *apply_scratch;
};

/* ---------- Shared internal helpers -------- */

/* Bounded string copy; NULL src yields an empty string. */
uim_Result internal_copy_str(char *dst, size_t cap, const char *src);
bool internal_str_eq(const char *a, const char *b);

/* Authoring lock is valid only while held and not past expiry. */
bool internal_lock_valid(const UIM_RuntimeSession *session);

/* Drop the authoring lock without touching gestures. */
void internal_release_lock(UIM_RuntimeSession *session);

/* Drop every active gesture: previews, gesture state and pointer capture.
 * Writes no history and does not advance the layout revision. */
void internal_cancel_all_gestures(UIM_RuntimeSession *session);

const UIM_InstanceEntry *internal_instance_find(const UIM_RuntimeSession *session,
                                                 const char *node_id);
UIM_InstanceEntry *internal_instance_find_mut(UIM_RuntimeSession *session,
                                               const char *node_id);

/* Drop every playback snapshot and its owned copies. */
void internal_session_clear_snapshots(UIM_RuntimeSession *session);

/* Internal (non-public) reload helpers. */
uim_Result internal_reload_retire(UIM_RuntimeSession *session, void *resource);
uim_Result internal_rebind_document(UIM_RuntimeSession *session,
                                     UIM_ComponentManager *new_manager,
                                     uim_PageId new_page, uim_NodeId new_root);

/* Fill a bounds record from an instance entry (session/document/revision/handle). */
void internal_fill_bounds_record(const UIM_RuntimeSession *session,
                                 const UIM_InstanceEntry *entry,
                                 uim_BoundsRecord *out_record);

#ifdef __cplusplus
}
#endif
#endif /* UIM_RUNTIME_SESSION_INTERNAL_H */
