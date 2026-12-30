/* UIM RuntimeSession: single runtime state owner for one bound document.
 * 运行期唯一状态所有者：每个 Session 一个 ComponentManager，实例表、权威
 * bounds/selection、authoring-lock、去重记录与 run_mode 全部存放在实例里。 */
#include "uim_runtime_session_internal.h"
#include "uim_component_manager.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- Shared internal helpers -------- */

uim_Result internal_copy_str(char *dst, size_t cap, const char *src) {
    size_t n;
    if (dst == NULL || cap == 0u) return uim_ERR_ARGUMENT;
    if (src == NULL) { dst[0] = '\0'; return uim_OK; }
    n = strlen(src);
    if (n >= cap) n = cap - 1u;
    memcpy(dst, src, n);
    dst[n] = '\0';
    return uim_OK;
}

bool internal_str_eq(const char *a, const char *b) {
    if (a == NULL || b == NULL) return false;
    return strcmp(a, b) == 0;
}

bool internal_lock_valid(const UIM_RuntimeSession *session) {
    if (session == NULL) return false;
    if (!session->lock_held || session->lock_token[0] == '\0') return false;
    if (session->now_ms > session->lock_expires_at_ms) return false;
    return true;
}

void internal_release_lock(UIM_RuntimeSession *session) {
    if (session == NULL) return;
    session->lock_held = false;
    session->lock_token[0] = '\0';
    session->lock_page_id[0] = '\0';
    session->lock_expires_at_ms = 0u;
}

void internal_cancel_all_gestures(UIM_RuntimeSession *session) {
    if (session == NULL) return;
    session->gesture_active = false;
    session->active_gesture = 0u;
    session->preview_count = 0u;
    memset(session->previews, 0, sizeof(session->previews));
    session->pointer_captured = false;
    session->pointer_capture_gesture = 0u;
}

const UIM_InstanceEntry *internal_instance_find(const UIM_RuntimeSession *session,
                                                 const char *node_id) {
    size_t i;
    if (session == NULL || node_id == NULL) return NULL;
    for (i = 0u; i < session->instance_count; ++i) {
        if (internal_str_eq(session->instances[i].node_id, node_id)) return &session->instances[i];
    }
    return NULL;
}

UIM_InstanceEntry *internal_instance_find_mut(UIM_RuntimeSession *session,
                                              const char *node_id) {
    return (UIM_InstanceEntry *)(const void *)internal_instance_find(session, node_id);
}

void internal_fill_bounds_record(const UIM_RuntimeSession *session,
                                const UIM_InstanceEntry *entry,
                                uim_BoundsRecord *out_record) {
    if (session == NULL || entry == NULL || out_record == NULL) return;
    memset(out_record, 0, sizeof(*out_record));
    out_record->session_id = session->session_id;
    internal_copy_str(out_record->document_id, sizeof(out_record->document_id), session->document_id);
    out_record->layout_revision = session->layout_revision;
    internal_copy_str(out_record->node_id, sizeof(out_record->node_id), entry->node_id);
    internal_copy_str(out_record->page_id, sizeof(out_record->page_id), entry->page_id);
    out_record->handle = entry->handle;
    out_record->bounds_generation = entry->bounds_generation;
    out_record->rect = entry->rect;
    out_record->clip = entry->clip;
}

/* ---------- Playback snapshot free (owned copies) -------- */

static void session_value_free(uim_Value *value) {
    if (value == NULL) return;
    if (value->type == uim_VALUE_STRING) free((void *)value->as.string.data);
    memset(value, 0, sizeof(*value));
}

void internal_session_clear_snapshots(UIM_RuntimeSession *session) {
    size_t i, j;
    if (session == NULL || session->snapshots == NULL) return;
    for (i = 0u; i < session->snapshot_count; ++i) {
        PageNodeSnapshot *snap = &session->snapshots[i];
        free(snap->component_config);
        snap->component_config = NULL;
        for (j = 0u; j < snap->component_count; ++j) {
            size_t k;
            for (k = 0u; k < snap->components[j].property_count; ++k)
                session_value_free(&snap->components[j].properties[k].value);
            free(snap->components[j].properties);
        }
        free(snap->components);
        snap->components = NULL;
    }
    free(session->snapshots);
    session->snapshots = NULL;
    session->snapshot_count = 0u;
}

/* ---------- Lifecycle -------- */

uim_Result uim_runtime_session_create(const uim_RuntimeSessionConfig *config,
                                      UIM_RuntimeSession **out_session) {
    UIM_RuntimeSession *session = NULL;
    UIM_ComponentManagerConfig manager_config = {0};
    uim_Result result;

    if (config == NULL || config->document_id == NULL || out_session == NULL)
        return uim_ERR_ARGUMENT;

    session = (UIM_RuntimeSession *)calloc(1, sizeof(*session));
    if (session == NULL) return uim_ERR_NOMEM;

    session->session_id = (uint64_t)(uintptr_t)session;
    internal_copy_str(session->document_id, sizeof(session->document_id), config->document_id);
    session->owns_manager = (config->manager == NULL);
    session->run_mode = uim_RUN_MODE_EDITING;
    session->layout_revision = config->initial_layout_revision;
    session->now_ms = 0u;
    session->lock_ttl_ms = UIM_INTERNAL_LOCK_DEFAULT_TTL_MS;
    session->viewport_width = 800.0f;
    session->viewport_height = 600.0f;
    if (config->page_hooks != NULL) session->hooks = *config->page_hooks;

    if (config->manager != NULL) {
        session->manager = config->manager;
    } else {
        result = uim_component_manager_create(&manager_config, &session->manager);
        if (result != uim_OK) { free(session); return result; }
    }

    if (config->initial_page != uim_PAGE_INVALID) {
        result = uim_runtime_session_instantiate_page(session, config->initial_page);
        if (result != uim_OK) {
            if (session->owns_manager) uim_component_manager_destroy(session->manager);
            free(session);
            return result;
        }
        /* instantiate_page never writes active_page; the initial page is the
         * explicit active page of a freshly created session. */
        session->active_page = config->initial_page;
    }

    *out_session = session;
    return uim_OK;
}

uim_Result uim_runtime_session_shutdown(UIM_RuntimeSession *session) {
    size_t i;
    if (session == NULL) return uim_ERR_ARGUMENT;
    if (session->shutdown) return uim_OK; /* idempotent / 幂等 */

    /* 1. Stop accepting new commands. */
    session->shutdown = true;

    /* 2. Cancel active gestures (drop preview and capture state). */
    internal_cancel_all_gestures(session);

    /* 3. Resolve pending patches: cancel queued commands (no history written). */
    session->pending_count = 0u;
    memset(session->pending, 0, sizeof(session->pending));
    memset(session->pending_acks, 0, sizeof(session->pending_acks));
    session->dedup_count = 0u;
    memset(session->dedup, 0, sizeof(session->dedup));
    memset(session->dedup_evict, 0, sizeof(session->dedup_evict));

    /* 4. Release the authoring lock. */
    internal_release_lock(session);

    /* 5. Stop the runtime tick and restore the playback snapshot. */
    internal_session_clear_snapshots(session);
    session->active = false;
    session->active_page = uim_PAGE_INVALID;
    session->goto_request = 0;

    /* 6. Destroy external page instances through the container hooks. */
    if (session->hooks.destroy_page != NULL) {
        for (i = 0u; i < session->container_page_count; ++i) {
            if (session->container_pages[i] != 0u)
                (void)session->hooks.destroy_page(session->hooks.user, session->container_pages[i]);
        }
    }
    session->container_page_count = 0u;

    /* 7. Destroy the owned ComponentManager. */
    if (session->owns_manager && session->manager != NULL) {
        uim_component_manager_destroy(session->manager);
        session->manager = NULL;
    }

    /* 8. Release retired Host resources unconditionally: the session is going
     *    away, so fence gating no longer applies. Each retired resource is
     *    dispatched to the release callback exactly once; with no callback the
     *    references are simply dropped. The shutdown guard above ensures a
     *    second shutdown does not call the callback again. */
    for (i = 0u; i < session->retired_count; ++i) {
        if (session->retire_release_fn != NULL)
            session->retire_release_fn(session->retired[i], session->retire_release_user);
    }
    session->retired_count = 0u;
    memset(session->retired, 0, sizeof(session->retired));
    memset(session->retire_expire, 0, sizeof(session->retire_expire));

    /* 9. Clear callbacks / delayed queues / temporary snapshots. */
    session->action_count = 0u;
    memset(session->actions, 0, sizeof(session->actions));
    memset(&session->selection, 0, sizeof(session->selection));
    return uim_OK;
}

void uim_runtime_session_destroy(UIM_RuntimeSession *session) {
    if (session == NULL) return;
    internal_session_clear_snapshots(session);
    if (session->owns_manager && session->manager != NULL)
        uim_component_manager_destroy(session->manager);
    free(session->apply_scratch);
    free(session);
}

bool uim_runtime_session_is_shutdown(const UIM_RuntimeSession *session) {
    return session == NULL || session->shutdown;
}

uint64_t uim_runtime_session_id(const UIM_RuntimeSession *session) {
    return session == NULL ? 0u : session->session_id;
}

const char *uim_runtime_session_document_id(const UIM_RuntimeSession *session) {
    return session == NULL ? "" : session->document_id;
}

UIM_ComponentManager *uim_runtime_session_manager(UIM_RuntimeSession *session) {
    return session == NULL ? NULL : session->manager;
}

uim_SessionHandle uim_runtime_session_handle(const UIM_RuntimeSession *session) {
    uim_SessionHandle handle;
    handle.session = (UIM_RuntimeSession *)session;
    handle.session_id = session == NULL ? 0u : session->session_id;
    return handle;
}

bool uim_session_handle_valid(const uim_SessionHandle *handle) {
    if (handle == NULL || handle->session == NULL) return false;
    if (handle->session_id != handle->session->session_id) return false;
    return !uim_runtime_session_is_shutdown(handle->session);
}

uim_Result uim_runtime_session_set_run_mode(UIM_RuntimeSession *session, uim_RunMode mode) {
    if (session == NULL) return uim_ERR_ARGUMENT;
    if (session->shutdown) return uim_ERR_STATE;
    if (mode < uim_RUN_MODE_EDITING || mode > uim_RUN_MODE_PAUSED) return uim_ERR_ARGUMENT;
    session->run_mode = mode;
    return uim_OK;
}

uim_RunMode uim_runtime_session_run_mode(const UIM_RuntimeSession *session) {
    return session == NULL ? uim_RUN_MODE_EDITING : session->run_mode;
}

uint64_t uim_runtime_session_layout_revision(const UIM_RuntimeSession *session) {
    return session == NULL ? 0u : session->layout_revision;
}

uim_PageId uim_runtime_session_active_page(const UIM_RuntimeSession *session) {
    return session == NULL ? uim_PAGE_INVALID : session->active_page;
}

uim_Result uim_runtime_session_set_active_page(UIM_RuntimeSession *session, uim_PageId page) {
    if (session == NULL) return uim_ERR_ARGUMENT;
    if (session->shutdown) return uim_ERR_STATE;
    session->active_page = page;
    return uim_OK;
}

/* ---------- Instance table -------- */

static const char *session_page_key(UIM_RuntimeSession *session, uim_PageId page,
                                    char *fallback, size_t cap) {
    const char *key = NULL;
    if (session->manager != NULL &&
        uim_page_get_key(session->manager, page, &key) == uim_OK && key != NULL)
        return key;
    (void)snprintf(fallback, cap, "page-%llu", (unsigned long long)page);
    return fallback;
}

uim_Result uim_runtime_session_instantiate_page(UIM_RuntimeSession *session, uim_PageId page) {
    size_t count = 0u;
    size_t i;
    size_t new_needed = 0u;
    char fallback[48];
    const char *page_key;

    if (session == NULL) return uim_ERR_ARGUMENT;
    if (session->shutdown) return uim_ERR_STATE;
    if (session->manager == NULL) return uim_ERR_STATE;
    if (page == uim_PAGE_INVALID) return uim_ERR_ARGUMENT;

    page_key = session_page_key(session, page, fallback, sizeof(fallback));

    if (uim_page_get_node_count(session->manager, page, &count) != uim_OK)
        return uim_ERR_NOT_FOUND;

    /* Capacity pre-check: only nodes without an entry need a new row, so a
     * full table fails before any partial insertion. Re-instantiating an
     * already instantiated page is idempotent: existing entries keep their
     * handle generation and bounds generation. active_page is NOT written
     * here; callers set it explicitly via uim_runtime_session_set_active_page. */
    for (i = 0u; i < count; ++i) {
        uim_NodeInfo info;
        if (uim_page_get_node_at(session->manager, page, i, &info) != uim_OK) continue;
        if (info.stable_key == NULL) continue;
        if (internal_instance_find_mut(session, info.stable_key) == NULL) new_needed++;
    }
    if (session->instance_count + new_needed > UIM_EDIT_MAX_NODES) return uim_ERR_RANGE;

    for (i = 0u; i < count; ++i) {
        uim_NodeInfo info;
        UIM_InstanceEntry *entry;
        if (uim_page_get_node_at(session->manager, page, i, &info) != uim_OK) continue;
        if (info.stable_key == NULL) continue;

        entry = internal_instance_find_mut(session, info.stable_key);
        if (entry == NULL) {
            entry = &session->instances[session->instance_count++];
            memset(entry, 0, sizeof(*entry));
            internal_copy_str(entry->node_id, sizeof(entry->node_id), info.stable_key);
            entry->handle.generation = 1u;
            entry->bounds_generation = 1u;
            entry->node_id_mgr = info.id;
        } else {
            /* Existing entries are refreshed from the manager only: generations
             * (handle / bounds) stay untouched for an idempotent re-instantiate.
             * Only when the manager node behind this stable key is a *different*
             * node (destroyed and recreated) does the generation bump so stale
             * references cannot resolve to the new instance. */
            if (entry->node_id_mgr != info.id) {
                entry->handle.generation++;
                entry->bounds_generation++;
                entry->node_id_mgr = info.id;
            }
        }
        internal_copy_str(entry->page_id, sizeof(entry->page_id), page_key);
        (void)snprintf(entry->component_type, sizeof(entry->component_type), "0x%08x",
                       (unsigned)info.component_id);
        entry->handle.index = (uint32_t)(entry - session->instances);
        entry->rect = info.local_rect;
        entry->clip = info.local_rect;
        entry->constraints = info.layout;
        entry->visible = info.visible;
        entry->enabled = info.enabled;
        entry->locked = info.locked;
        entry->z_order = info.z_order;
        entry->child_order = info.child_order;
    }

    /* Bind the external page-container instance through the adapter hooks. A
     * host page reused through find_page is tracked as well, and the same
     * container id is never tracked twice. */
    if (session->hooks.create_page != NULL || session->hooks.find_page != NULL) {
        uint64_t cid = 0u;
        bool exists = false;
        size_t k;
        if (session->hooks.find_page != NULL)
            exists = session->hooks.find_page(session->hooks.user, page_key, &cid);
        if (!exists && session->hooks.create_page != NULL) {
            cid = session->hooks.create_page(session->hooks.user, page_key);
            exists = cid != 0u;
        }
        if (exists && cid != 0u) {
            bool tracked = false;
            for (k = 0u; k < session->container_page_count; ++k)
                if (session->container_pages[k] == cid) { tracked = true; break; }
            if (!tracked && session->container_page_count < UIM_EDIT_MAX_NODES)
                session->container_pages[session->container_page_count++] = cid;
        }
    }
    return uim_OK;
}

uim_Result internal_rebind_document(UIM_RuntimeSession *session,
                                     UIM_ComponentManager *new_manager,
                                     uim_PageId new_page, uim_NodeId new_root) {
    UIM_ComponentManager *old_manager;
    size_t i, page_count = 0u, node_count = 0u;
    bool page_seen = false;
    uim_NodeInfo root_info;
    const char *new_key = NULL;
    const char *fallback = "page";
    uint64_t staged_cid = 0u;
    bool staged_created = false;
    UIM_InstanceEntry new_inst[UIM_EDIT_MAX_NODES];
    size_t new_count = 0u;
    bool will_retire;

    if (session == NULL) return uim_ERR_ARGUMENT;
    if (session->shutdown) return uim_ERR_STATE;
    if (new_manager == NULL || new_page == uim_PAGE_INVALID) return uim_ERR_ARGUMENT;

    /* ---- Pre-flight: pure reads against the new manager, no session mutation. ---- */
    if (uim_page_count(new_manager, &page_count) != uim_OK) return uim_ERR_NOT_FOUND;
    for (i = 0u; i < page_count; ++i) {
        uim_PageId pid = uim_PAGE_INVALID;
        if (uim_page_get_at(new_manager, i, &pid) == uim_OK && pid == new_page) {
            page_seen = true; break;
        }
    }
    if (!page_seen) return uim_ERR_NOT_FOUND;
    /* The root must exist AND belong to the new page. */
    if (new_root != uim_NODE_INVALID) {
        if (uim_node_get(new_manager, new_root, &root_info) != uim_OK)
            return uim_ERR_NOT_FOUND;
        if (root_info.page_id != new_page) return uim_ERR_RANGE;
    }
    /* Retire queue capacity: retiring the old manager needs one free slot. */
    old_manager = session->manager;
    will_retire = (old_manager != NULL && old_manager != new_manager);
    if (will_retire && session->retired_count >= 32u) return uim_ERR_NOMEM;

    /* Stage the external container page up front. A session with no page hooks
     * owns no external container page, so this step is skipped. When the host
     * already has a matching page (find_page hits) it is reused and must never
     * be destroyed on a later failure; only a page created here via create_page
     * (staged_created) is destroyed on rollback. */
    if (session->hooks.find_page != NULL || session->hooks.create_page != NULL) {
        if (uim_page_get_key(new_manager, new_page, &new_key) != uim_OK || new_key == NULL)
            new_key = fallback;
        if (session->hooks.find_page != NULL) {
            if (!session->hooks.find_page(session->hooks.user, new_key, &staged_cid))
                staged_cid = 0u;
        }
        if (staged_cid == 0u && session->hooks.create_page != NULL) {
            staged_cid = session->hooks.create_page(session->hooks.user, new_key);
            staged_created = staged_cid != 0u;
        }
        if (staged_cid == 0u) return uim_ERR_NOT_FOUND;
    }

    /* Build the new authoritative instance table BEFORE the swap so the whole
     * commit that follows is infallible. */
    if (uim_page_get_node_count(new_manager, new_page, &node_count) != uim_OK) {
        if (staged_created && session->hooks.destroy_page != NULL)
            (void)session->hooks.destroy_page(session->hooks.user, staged_cid);
        return uim_ERR_NOT_FOUND;
    }
    if (node_count > UIM_EDIT_MAX_NODES) {
        if (staged_created && session->hooks.destroy_page != NULL)
            (void)session->hooks.destroy_page(session->hooks.user, staged_cid);
        return uim_ERR_RANGE;
    }
    memset(new_inst, 0, sizeof(new_inst));
    for (i = 0u; i < node_count; ++i) {
        uim_NodeInfo info;
        UIM_InstanceEntry *entry;
        if (uim_page_get_node_at(new_manager, new_page, i, &info) != uim_OK) continue;
        if (info.stable_key == NULL) continue;
        if (new_count >= UIM_EDIT_MAX_NODES) {
            if (staged_created && session->hooks.destroy_page != NULL)
                (void)session->hooks.destroy_page(session->hooks.user, staged_cid);
            return uim_ERR_RANGE;
        }
        entry = &new_inst[new_count];
        internal_copy_str(entry->node_id, sizeof(entry->node_id), info.stable_key);
        entry->node_id_mgr = info.id;
        entry->handle.generation = 1u;
        entry->bounds_generation = 1u;
        entry->handle.index = (uint32_t)new_count;
        new_count++;
        if (new_key != NULL) {
            internal_copy_str(entry->page_id, sizeof(entry->page_id), new_key);
        } else {
            const char *pk = NULL;
            if (uim_page_get_key(new_manager, new_page, &pk) == uim_OK && pk != NULL)
                internal_copy_str(entry->page_id, sizeof(entry->page_id), pk);
        }
        (void)snprintf(entry->component_type, sizeof(entry->component_type), "0x%08x",
                       (unsigned)info.component_id);
        entry->rect = info.local_rect;
        entry->clip = info.local_rect;
        entry->constraints = info.layout;
        entry->visible = info.visible;
        entry->enabled = info.enabled;
        entry->locked = info.locked;
        entry->z_order = info.z_order;
        entry->child_order = info.child_order;
    }

    /* ---- Commit: no fallible step remains; swap the authoritative state. ---- */
    /* 1. Release the old external page instances through the container hooks,
     *    but never the host page that was reused as the new target page. */
    if (session->hooks.destroy_page != NULL) {
        for (i = 0u; i < session->container_page_count; ++i) {
            uint64_t cid = session->container_pages[i];
            if (cid == 0u) continue;
            if (staged_cid != 0u && cid == staged_cid) continue;
            (void)session->hooks.destroy_page(session->hooks.user, cid);
        }
    }
    /* 2. Container tracking: exactly the host page bound to the new document. */
    session->container_page_count = 0u;
    memset(session->container_pages, 0, sizeof(session->container_pages));
    if (staged_cid != 0u)
        session->container_pages[session->container_page_count++] = staged_cid;

    /* 3. Drop gestures, pending patches, dedup records, lock, selection and the
     *    old instance table. No history is written. */
    internal_cancel_all_gestures(session);
    session->pending_count = 0u;
    memset(session->pending, 0, sizeof(session->pending));
    memset(session->pending_acks, 0, sizeof(session->pending_acks));
    session->dedup_count = 0u;
    memset(session->dedup, 0, sizeof(session->dedup));
    memset(session->dedup_evict, 0, sizeof(session->dedup_evict));
    internal_release_lock(session);
    memset(&session->selection, 0, sizeof(session->selection));

    /* 4. Install the prebuilt instance table and the new manager. */
    memset(session->instances, 0, sizeof(session->instances));
    if (new_count != 0u)
        memcpy(session->instances, new_inst, new_count * sizeof(new_inst[0]));
    session->instance_count = new_count;
    session->manager = new_manager;
    session->root_node = new_root;
    session->active_page = new_page;

    /* 5. Retire the old manager into the fence queue (capacity pre-checked, so
     *    this cannot fail). The retire callback releases the old one. */
    if (will_retire) {
        uim_Result rr = internal_reload_retire(session, old_manager);
        if (rr == uim_OK) session->owns_manager = false;
    }

    /* 6. The single reload revision advance lives at the swap point. */
    session->layout_revision++;
    return uim_OK;
}


uim_Result uim_runtime_session_find_handle(const UIM_RuntimeSession *session,
                                           const char *node_id, uim_Handle *out_handle) {
    const UIM_InstanceEntry *entry;
    if (session == NULL || node_id == NULL || out_handle == NULL) return uim_ERR_ARGUMENT;
    entry = internal_instance_find(session, node_id);
    if (entry == NULL) return uim_ERR_NOT_FOUND;
    *out_handle = entry->handle;
    return uim_OK;
}

uim_Result uim_runtime_session_bounds(const UIM_RuntimeSession *session,
                                      const char *node_id, uim_BoundsRecord *out_record) {
    const UIM_InstanceEntry *entry;
    if (session == NULL || node_id == NULL || out_record == NULL) return uim_ERR_ARGUMENT;
    entry = internal_instance_find(session, node_id);
    if (entry == NULL) return uim_ERR_NOT_FOUND;
    internal_fill_bounds_record(session, entry, out_record);
    return uim_OK;
}

/* ---------- Selection -------- */

uim_Result uim_runtime_session_set_selection(UIM_RuntimeSession *session, uim_PageId page,
                                              const uim_NodeId *nodes, size_t count) {
    uim_SelectionSnapshot snapshot;
    char fallback[48];
    const char *page_key;
    size_t i;
    bool changed;

    if (session == NULL) return uim_ERR_ARGUMENT;
    if (session->shutdown) return uim_ERR_STATE;
    if (count > UIM_EDIT_MAX_SELECTION) return uim_ERR_RANGE;

    memset(&snapshot, 0, sizeof(snapshot));
    page_key = session_page_key(session, page, fallback, sizeof(fallback));
    internal_copy_str(snapshot.page_id, sizeof(snapshot.page_id), page_key);

    for (i = 0u; i < count; ++i) {
        uim_NodeInfo info;
        if (nodes[i] == uim_NODE_INVALID) continue;
        if (session->manager != NULL &&
            uim_node_get(session->manager, nodes[i], &info) == uim_OK &&
            info.stable_key != NULL) {
            internal_copy_str(snapshot.node_ids[snapshot.count],
                              sizeof(snapshot.node_ids[snapshot.count]), info.stable_key);
            snapshot.count++;
        }
    }

    changed = (session->selection.count != snapshot.count) ||
              !internal_str_eq(session->selection.page_id, snapshot.page_id);
    if (!changed) {
        for (i = 0u; i < snapshot.count; ++i) {
            if (!internal_str_eq(session->selection.node_ids[i], snapshot.node_ids[i])) {
                changed = true;
                break;
            }
        }
    }

    session->selection = snapshot;
    if (changed) session->selection.selection_revision++;
    return uim_OK;
}

uim_Result uim_runtime_session_get_selection(const UIM_RuntimeSession *session,
                                             uim_SelectionSnapshot *out_snapshot) {
    if (session == NULL || out_snapshot == NULL) return uim_ERR_ARGUMENT;
    *out_snapshot = session->selection;
    return uim_OK;
}

/* ---------- Action registry -------- */

uim_Result uim_runtime_session_register_action(UIM_RuntimeSession *session,
                                               const char *action_id,
                                               uim_ActionHandlerFn handler, void *user) {
    size_t i;
    if (session == NULL || action_id == NULL || action_id[0] == '\0' || handler == NULL)
        return uim_ERR_ARGUMENT;

    for (i = 0u; i < session->action_count; ++i) {
        if (internal_str_eq(session->actions[i].action_id, action_id)) {
            session->actions[i].handler = handler;
            session->actions[i].user = user;
            return uim_OK;
        }
    }
    if (session->action_count >= UIM_ACTION_REGISTRY_CAP) return uim_ERR_EXISTS;

    internal_copy_str(session->actions[session->action_count].action_id,
                      sizeof(session->actions[session->action_count].action_id), action_id);
    session->actions[session->action_count].handler = handler;
    session->actions[session->action_count].user = user;
    session->action_count++;
    return uim_OK;
}

bool uim_runtime_session_has_action(const UIM_RuntimeSession *session, const char *action_id) {
    size_t i;
    if (session == NULL || action_id == NULL) return false;
    for (i = 0u; i < session->action_count; ++i) {
        if (internal_str_eq(session->actions[i].action_id, action_id)) return true;
    }
    return false;
}

uim_Result uim_runtime_session_dispatch_action(UIM_RuntimeSession *session,
                                                const char *action_id, uim_Value value) {
    size_t i;
    if (session == NULL || action_id == NULL) return uim_ERR_ARGUMENT;
    for (i = 0u; i < session->action_count; ++i) {
        if (internal_str_eq(session->actions[i].action_id, action_id)) {
            if (session->actions[i].handler != NULL)
                (void)session->actions[i].handler(session->actions[i].user, action_id, value);
            return uim_OK;
        }
    }
    return uim_ERR_NOT_FOUND;
}

uim_Result uim_runtime_session_node_action_binding(const UIM_RuntimeSession *session,
                                                   const char *node_id, char *out, size_t cap) {
    const UIM_InstanceEntry *entry;
    if (session == NULL || node_id == NULL || out == NULL || cap == 0u) return uim_ERR_ARGUMENT;
    entry = internal_instance_find(session, node_id);
    if (entry == NULL) return uim_ERR_NOT_FOUND;
    return internal_copy_str(out, cap, entry->action_binding);
}

/* ---------- Input arbitration -------- */

bool uim_runtime_session_page_accepts_input(const UIM_RuntimeSession *session, uim_PageId page) {
    const char *page_key = NULL;
    char fallback[48];
    if (session == NULL) return false;
    if (!internal_lock_valid(session)) return true; /* unlocked page receives input */

    if (session->manager != NULL) (void)uim_page_get_key(session->manager, page, &page_key);
    if (page_key == NULL) {
        (void)snprintf(fallback, sizeof(fallback), "page-%llu", (unsigned long long)page);
        page_key = fallback;
    }

    /* Document-level lock (empty page_id) covers every page. */
    if (session->lock_page_id[0] == '\0') return false;
    return !internal_str_eq(session->lock_page_id, page_key);
}

uim_Result uim_runtime_session_set_viewport(UIM_RuntimeSession *session, float width, float height) {
    if (session == NULL) return uim_ERR_ARGUMENT;
    if (session->shutdown) return uim_ERR_STATE;
    if (!(width > 0.0f) || !(height > 0.0f)) return uim_ERR_ARGUMENT;
    session->viewport_width = width;
    session->viewport_height = height;
    return uim_OK;
}

uim_Result uim_runtime_session_advance_time(UIM_RuntimeSession *session, uint64_t now_ms) {
    if (session == NULL) return uim_ERR_ARGUMENT;
    if (session->shutdown) return uim_ERR_STATE;
    session->now_ms = now_ms;
    /* Lock expired: release it and cancel every active gesture automatically. */
    if (session->lock_held && session->now_ms > session->lock_expires_at_ms) {
        internal_release_lock(session);
        internal_cancel_all_gestures(session);
    }
    return uim_OK;
}

uim_Result uim_runtime_session_destroy_page(UIM_RuntimeSession *session, const char *page_key) {
    size_t i;
    uint64_t cid = 0u;
    if (session == NULL || page_key == NULL || page_key[0] == '\0') return uim_ERR_ARGUMENT;
    if (session->shutdown) return uim_ERR_STATE;

    /* Destroy the external page instance through the container hooks. */
    if (session->hooks.find_page != NULL && session->hooks.destroy_page != NULL) {
        if (session->hooks.find_page(session->hooks.user, page_key, &cid) && cid != 0u) {
            (void)session->hooks.destroy_page(session->hooks.user, cid);
            for (i = 0u; i < session->container_page_count; ++i) {
                if (session->container_pages[i] == cid) {
                    session->container_pages[i] =
                        session->container_pages[session->container_page_count - 1u];
                    session->container_page_count--;
                    break;
                }
            }
        }
    }

    /* Drop instance entries that belonged to the destroyed page. */
    i = 0u;
    while (i < session->instance_count) {
        if (internal_str_eq(session->instances[i].page_id, page_key)) {
            session->instance_count--;
            session->instances[i] = session->instances[session->instance_count];
            memset(&session->instances[session->instance_count], 0,
                   sizeof(session->instances[session->instance_count]));
            continue;
        }
        i++;
    }

    /* Cancel every gesture bound to the destroyed page. */
    internal_cancel_all_gestures(session);
    return uim_OK;
}

void uim_runtime_session_set_editor_owns_input(UIM_RuntimeSession *session, bool owns) {
    if (session != NULL) session->editor_owns_input = owns;
}

bool uim_runtime_session_input_allowed(const UIM_RuntimeSession *session, uim_PageId page) {
    if (session == NULL || session->editor_owns_input) return false;
    return uim_runtime_session_page_accepts_input(session, page);
}

uim_Result uim_runtime_session_capture_pointer(UIM_RuntimeSession *session, uint64_t gesture_id) {
    if (session == NULL) return uim_ERR_ARGUMENT;
    if (session->shutdown) return uim_ERR_STATE;
    session->pointer_captured = true;
    session->pointer_capture_gesture = gesture_id;
    return uim_OK;
}

uim_Result uim_runtime_session_release_pointer(UIM_RuntimeSession *session) {
    if (session == NULL) return uim_ERR_ARGUMENT;
    session->pointer_captured = false;
    session->pointer_capture_gesture = 0u;
    return uim_OK;
}

bool uim_runtime_session_has_pointer_capture(const UIM_RuntimeSession *session,
                                             uint64_t *out_gesture_id) {
    if (session == NULL) return false;
    if (out_gesture_id != NULL) *out_gesture_id = session->pointer_capture_gesture;
    return session->pointer_captured;
}
