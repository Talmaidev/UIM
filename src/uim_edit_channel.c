/* UIM edit channel: authoritative Sync, Patch Envelope, layout revision CAS,
 * gesture preview/cancel, Ack, command idempotency, authoring lock and the
 * shared encode/decode layer. Every entry point takes the session explicitly.
 * 编辑通道：权威 Sync、信封、Revision CAS、手势预览/取消、回执、幂等、锁与编解码。 */
#include "uim_runtime_session_internal.h"
#include "uim_document_internal.h"
#include "uim_edit_channel.h"
#include "uim_test_hooks.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

/* ---------- Small comparison helpers -------- */

static bool rect_equal(const uim_Rect *a, const uim_Rect *b) {
    return fabs(a->x - b->x) < 1e-9 && fabs(a->y - b->y) < 1e-9 &&
           fabs(a->width - b->width) < 1e-9 && fabs(a->height - b->height) < 1e-9;
}

static bool constraints_equal(const uim_LayoutConstraints *a, const uim_LayoutConstraints *b) {
    return a->enabled == b->enabled &&
           fabs(a->anchor_min_x - b->anchor_min_x) < 1e-9 &&
           fabs(a->anchor_min_y - b->anchor_min_y) < 1e-9 &&
           fabs(a->anchor_max_x - b->anchor_max_x) < 1e-9 &&
           fabs(a->anchor_max_y - b->anchor_max_y) < 1e-9 &&
           fabs(a->offset_left - b->offset_left) < 1e-9 &&
           fabs(a->offset_top - b->offset_top) < 1e-9 &&
           fabs(a->offset_right - b->offset_right) < 1e-9 &&
           fabs(a->offset_bottom - b->offset_bottom) < 1e-9;
}

/* ---------- Ack / receipt init -------- */

static void ack_init(uim_Ack *ack, uint64_t command_id, uint64_t gesture_id,
                     uint64_t session_id) {
    memset(ack, 0, sizeof(*ack));
    ack->command_id = command_id;
    ack->gesture_id = gesture_id;
    ack->session_id = session_id;
    ack->status = uim_ACK_REJECTED;
    ack->error_code = uim_EDIT_ERR_NONE;
}

static void receipt_init(uim_LockReceipt *receipt, const uim_LockRequest *request,
                         uint64_t session_id) {
    memset(receipt, 0, sizeof(*receipt));
    receipt->session_id = session_id;
    if (request != NULL) {
        internal_copy_str(receipt->document_id, sizeof(receipt->document_id), request->document_id);
        internal_copy_str(receipt->page_id, sizeof(receipt->page_id), request->page_id);
        receipt->op = request->op;
    }
    receipt->status = uim_LOCK_STATUS_DENIED;
    receipt->error_code = uim_EDIT_ERR_NONE;
}

static double instance_number(UIM_ComponentManager *mgr, uim_ComponentInstanceId inst,
                              uim_PropertyId id, double fallback) {
    uim_Value v;
    if (uim_component_instance_get_property(mgr, inst, id, &v) != uim_OK) return fallback;
    if (v.type == uim_VALUE_FLOAT64) return v.as.real;
    if (v.type == uim_VALUE_INT64) return (double)v.as.integer;
    return fallback;
}

/* Validate a SET_COMPONENT_PROPERTY op against the builtin descriptor of the
 * attached instance. Returns uim_OK, uim_ERR_NOT_FOUND (unknown instance or
 * property), uim_ERR_TYPE (read-only or type mismatch), or uim_ERR_RANGE
 * (numeric consistency: min<=max, step>0, value within [min,max], precision>=0). */
/* Per-node staged numeric state accumulated across the same batch in op order.
 * The first touch seeds from the live instance (or descriptor defaults for a
 * planned attach); later SETs read the already-staged min/max/step/value. */
typedef struct {
    char node_id[UIM_EDIT_ID_CAP];
    bool active;
    double min, max, step, value;
    bool has_value;
} StagedNum;

static StagedNum *staged_lookup(StagedNum *arr, size_t cap, const char *node_id) {
    size_t k;
    for (k = 0u; k < cap; ++k)
        if (arr[k].active && internal_str_eq(arr[k].node_id, node_id)) return &arr[k];
    return NULL;
}

static uim_Result staged_descriptor(UIM_RuntimeSession *session,
                                    const UIM_InstanceEntry *entry,
                                    uim_ComponentTypeId planned_type,
                                    const uim_ComponentTypeDesc **out_desc) {
    uim_ComponentInstanceInfo info;
    if (entry != NULL && entry->instance_id != uim_COMPONENT_INSTANCE_INVALID) {
        if (uim_component_instance_get(session->manager, entry->instance_id, &info) != uim_OK)
            return uim_ERR_NOT_FOUND;
        *out_desc = uim_component_registry_builtin_desc(info.type_id);
    } else {
        *out_desc = uim_component_registry_builtin_desc(planned_type);
    }
    if (*out_desc == NULL) return uim_ERR_NOT_FOUND;
    return uim_OK;
}

/* Unified property validation with same-batch staged-state derivation.
 * Returns uim_OK, uim_ERR_NOT_FOUND, uim_ERR_TYPE (read-only/type mismatch),
 * or uim_ERR_RANGE (numeric consistency). */
static uim_Result validate_staged_property(UIM_RuntimeSession *session,
                                            const UIM_InstanceEntry *entry,
                                            uim_ComponentTypeId planned_type,
                                            const uim_PatchOp *op,
                                            StagedNum *staged, size_t staged_cap) {
    const uim_ComponentTypeDesc *desc;
    const uim_ComponentPropertyDesc *p = NULL;
    size_t k;
    uim_Result rc;
    double num = 0.0, pm, px, ps, pv;

    rc = staged_descriptor(session, entry, planned_type, &desc);
    if (rc != uim_OK) return rc;
    for (k = 0u; k < desc->property_count; ++k) {
        if (desc->properties[k].property_id == op->property_id) { p = &desc->properties[k]; break; }
    }
    if (p == NULL) return uim_ERR_NOT_FOUND;
    if ((p->flags & uim_PROPERTY_FLAG_READ_ONLY) != 0u) return uim_ERR_TYPE;
    if (p->value_type != uim_VALUE_NONE && p->value_type != op->value.type) return uim_ERR_TYPE;

    if (op->property_id == uim_PROPERTY_PRECISION) {
        if (op->value.type != uim_VALUE_INT64 || op->value.as.integer < 0) return uim_ERR_RANGE;
        return uim_OK;
    }
    if (!(op->property_id == uim_PROPERTY_MIN || op->property_id == uim_PROPERTY_MAX ||
          op->property_id == uim_PROPERTY_STEP || op->property_id == uim_PROPERTY_VALUE))
        return uim_OK;

    StagedNum *s = staged_lookup(staged, staged_cap, op->node_id);
    if (s == NULL) {
        for (k = 0u; k < staged_cap; ++k) {
            if (!staged[k].active) { s = &staged[k]; break; }
        }
        if (s == NULL) return uim_ERR_RANGE;
        internal_copy_str(s->node_id, UIM_EDIT_ID_CAP, op->node_id);
        s->active = true; s->has_value = false;
        if (entry != NULL && entry->instance_id != uim_COMPONENT_INSTANCE_INVALID) {
            s->min = instance_number(session->manager, entry->instance_id, uim_PROPERTY_MIN, p->numeric_min);
            s->max = instance_number(session->manager, entry->instance_id, uim_PROPERTY_MAX, p->numeric_max);
            s->step = instance_number(session->manager, entry->instance_id, uim_PROPERTY_STEP, p->numeric_step);
            s->value = instance_number(session->manager, entry->instance_id, uim_PROPERTY_VALUE, 0.0);
            s->has_value = true;
        } else {
            s->min = p->numeric_min; s->max = p->numeric_max; s->step = p->numeric_step;
            s->value = (p->default_value.type == uim_VALUE_FLOAT64) ? p->default_value.as.real
                     : (p->default_value.type == uim_VALUE_INT64) ? (double)p->default_value.as.integer
                     : 0.0;
            s->has_value = true;
        }
    }
    pm = s->min; px = s->max; ps = s->step; pv = s->value;
    if (op->value.type == uim_VALUE_FLOAT64 || op->value.type == uim_VALUE_INT64) {
        num = op->value.type == uim_VALUE_FLOAT64 ? op->value.as.real
                                                 : (double)op->value.as.integer;
        switch (op->property_id) {
            case uim_PROPERTY_MIN: pm = num; break;
            case uim_PROPERTY_MAX: px = num; break;
            case uim_PROPERTY_STEP: ps = num; break;
            case uim_PROPERTY_VALUE: pv = num; break;
            default: break;
        }
    }
    if (pm > px) return uim_ERR_RANGE;
    if (!(ps > 0.0)) return uim_ERR_RANGE;
    if (pv < pm || pv > px) return uim_ERR_RANGE;

    s->min = pm; s->max = px; s->step = ps; s->value = pv; s->has_value = true;
    return uim_OK;
}
static size_t attach_idx_for_node(const uim_PatchEnvelope *env, const size_t idx[],
                                  size_t n, const char *node_id) {
    size_t k;
    for (k = 0u; k < n; ++k)
        if (internal_str_eq(env->operations[idx[k]].node_id, node_id)) return idx[k];
    return (size_t)-1;
}

/* Verify an explicit instance_id belongs to the node identified by node_id.
 * OK when it targets the entry's own live instance; NOT_FOUND when the entry
 * has no live instance; ERR_ARGUMENT when the instance belongs to a different
 * node. pending_attach means the target is the planned same-batch instance. */
static uim_Result check_instance_ownership(const UIM_InstanceEntry *entry,
                                           uim_ComponentInstanceId inst, bool pending_attach) {
    if (inst == uim_COMPONENT_INSTANCE_INVALID) return uim_OK;
    if (pending_attach) return uim_OK;
    if (entry == NULL || entry->instance_id == uim_COMPONENT_INSTANCE_INVALID)
        return uim_ERR_NOT_FOUND;
    if (entry->instance_id != inst) return uim_ERR_ARGUMENT;
    return uim_OK;
}

/* ---------- Dedup store / lookup -------- */

static UIM_DedupEntry *dedup_find(UIM_RuntimeSession *session, uint64_t command_id) {
    size_t i;
    for (i = 0u; i < UIM_EDIT_MAX_DEDUP; ++i) {
        if (session->dedup[i].occupied && session->dedup[i].command_id == command_id)
            return &session->dedup[i];
    }
    return NULL;
}

static void dedup_store(UIM_RuntimeSession *session, const uim_Ack *ack) {
    size_t i;
    int oldest_slot = -1;
    size_t evict_pos;

    /* Update an existing record if present. */
    for (i = 0u; i < UIM_EDIT_MAX_DEDUP; ++i) {
        if (session->dedup[i].occupied && session->dedup[i].command_id == ack->command_id) {
            session->dedup[i].stored_ack = *ack;
            return;
        }
    }

    /* Find a free slot; otherwise evict the oldest inserted record. */
    for (i = 0u; i < UIM_EDIT_MAX_DEDUP; ++i) {
        if (!session->dedup[i].occupied) { oldest_slot = (int)i; break; }
    }
    if (oldest_slot < 0) {
        oldest_slot = (int)session->dedup_evict[0];
        for (evict_pos = 1u; evict_pos < session->dedup_count; ++evict_pos)
            session->dedup_evict[evict_pos - 1u] = session->dedup_evict[evict_pos];
        session->dedup_count--;
    }

    session->dedup[oldest_slot].occupied = true;
    session->dedup[oldest_slot].command_id = ack->command_id;
    session->dedup[oldest_slot].stored_ack = *ack;
    session->dedup_evict[session->dedup_count++] = (uint32_t)oldest_slot;
}

/* ---------- Preview table -------- */

static UIM_PreviewEntry *preview_find(UIM_RuntimeSession *session, uint64_t gesture_id,
                                      const char *node_id) {
    size_t i;
    for (i = 0u; i < session->preview_count; ++i) {
        if (session->previews[i].active && session->previews[i].gesture_id == gesture_id &&
            internal_str_eq(session->previews[i].node_id, node_id))
            return &session->previews[i];
    }
    return NULL;
}

static uim_Result preview_upsert(UIM_RuntimeSession *session, uint64_t gesture_id,
                                 const uim_PatchOp *op) {
    UIM_PreviewEntry *entry = preview_find(session, gesture_id, op->node_id);
    if (entry == NULL) {
        if (session->preview_count >= UIM_EDIT_MAX_NODES) return uim_ERR_RANGE;
        entry = &session->previews[session->preview_count++];
        memset(entry, 0, sizeof(*entry));
        entry->active = true;
        internal_copy_str(entry->node_id, sizeof(entry->node_id), op->node_id);
    }
    entry->gesture_id = gesture_id;
    entry->rect = op->rect;
    entry->constraints = op->constraints;
    return uim_OK;
}

/* ---------- Constraint / target validation -------- */

static bool rect_finite(uim_Rect r) {
    return isfinite(r.x) && isfinite(r.y) && isfinite(r.width) && isfinite(r.height) &&
           r.width >= 0.0f && r.height >= 0.0f;
}

static bool constraints_valid(const uim_LayoutConstraints *c) {    if (c == NULL) return false;
    if (!c->enabled) return true;
    if (!isfinite(c->anchor_min_x) || !isfinite(c->anchor_min_y) ||
        !isfinite(c->anchor_max_x) || !isfinite(c->anchor_max_y)) return false;
    if (c->anchor_min_x < 0.0f || c->anchor_min_x > 1.0f ||
        c->anchor_min_y < 0.0f || c->anchor_min_y > 1.0f ||
        c->anchor_max_x < 0.0f || c->anchor_max_x > 1.0f ||
        c->anchor_max_y < 0.0f || c->anchor_max_y > 1.0f) return false;
    if (!isfinite(c->offset_left) || !isfinite(c->offset_top) ||
        !isfinite(c->offset_right) || !isfinite(c->offset_bottom)) return false;
    return true;
}

static UIM_InstanceEntry *instance_add(UIM_RuntimeSession *session, const char *node_id,
                                       const char *page_key, uim_ComponentTypeId component_id,
                                       uim_NodeId mgr_id) {
    UIM_InstanceEntry *entry;
    if (session->instance_count >= UIM_EDIT_MAX_NODES) return NULL;
    entry = &session->instances[session->instance_count++];
    memset(entry, 0, sizeof(*entry));
    internal_copy_str(entry->node_id, sizeof(entry->node_id), node_id);
    internal_copy_str(entry->page_id, sizeof(entry->page_id), page_key);
    (void)snprintf(entry->component_type, sizeof(entry->component_type), "0x%08x",
                   (unsigned)component_id);
    entry->node_id_mgr = mgr_id;
    entry->handle.generation = 1u;
    entry->handle.index = (uint32_t)(entry - session->instances);
    entry->bounds_generation = 1u;
    return entry;
}

static void instance_remove(UIM_RuntimeSession *session, const char *node_id) {
    size_t i, j;
    for (i = 0u; i < session->instance_count; ++i) {
        if (internal_str_eq(session->instances[i].node_id, node_id)) {
            for (j = i; j + 1u < session->instance_count; ++j)
                session->instances[j] = session->instances[j + 1u];
            session->instance_count--;
            return;
        }
    }
}

/* Collect the stable keys of the whole subtree rooted at `root` (read-only
 * manager walk). The root and every descendant are written into `keys`. */
static void collect_subtree_keys(UIM_ComponentManager *manager, uim_NodeId root,
                                 char keys[][UIM_EDIT_ID_CAP], size_t *count, size_t cap) {
    uim_NodeInfo info;
    size_t child_index = 0u;
    if (*count >= cap) return;
    if (uim_node_get(manager, root, &info) != uim_OK) return;
    if (info.stable_key != NULL) {
        internal_copy_str(keys[*count], UIM_EDIT_ID_CAP, info.stable_key);
        (*count)++;
    }
    while (*count < cap) {
        uim_NodeInfo child;
        if (uim_node_get_child(manager, root, child_index, &child) != uim_OK) break;
        collect_subtree_keys(manager, child.id, keys, count, cap);
        child_index++;
    }
}

/* Does `descendant_key` sit in the subtree rooted at `ancestor`? Read-only walk. */
static bool subtree_contains(UIM_ComponentManager *manager, uim_NodeId ancestor,
                            const char *descendant_key) {
    uim_NodeInfo info;
    size_t ci = 0u;
    if (uim_node_get(manager, ancestor, &info) != uim_OK) return false;
    if (internal_str_eq(info.stable_key, descendant_key)) return true;
    while (1) {
        uim_NodeInfo child;
        if (uim_node_get_child(manager, ancestor, ci, &child) != uim_OK) break;
        if (subtree_contains(manager, child.id, descendant_key)) return true;
        ci++;
    }
    return false;
}

/* Read authoritative geometry/state back from the manager into the table. */
static void sync_entry_from_manager(UIM_RuntimeSession *session, UIM_InstanceEntry *entry) {
    uim_NodeInfo info;
    if (session->manager == NULL) return;
    if (uim_node_get(session->manager, entry->node_id_mgr, &info) == uim_OK) {
        entry->rect = info.local_rect;
        entry->clip = info.local_rect;
        entry->constraints = info.layout;
        entry->visible = info.visible;
        entry->enabled = info.enabled;
        entry->locked = info.locked;
        entry->z_order = info.z_order;
        entry->child_order = info.child_order;
    }
}

/* Resolve every distinct page touched by the batch so anchored geometry clamps.
 * Any resolve failure is returned to the caller for a full rollback. On success
 * every session instance living on a touched page is synchronized from the
 * resolved manager state, including non-target anchored children. */
static uim_Result resolve_touched_pages(UIM_RuntimeSession *session,
                                        const uim_PageId *pages, size_t page_count) {
    size_t i, k;
    for (i = 0u; i < page_count; ++i) {
        uim_Result rc;
        if (pages[i] == uim_PAGE_INVALID) continue;
        if (session->manager == NULL) return uim_ERR_STATE;
        rc = uim_page_resolve_layout(session->manager, pages[i],
                                     session->viewport_width, session->viewport_height);
        if (rc != uim_OK) return rc;
    }
    if (page_count == 0u || session->manager == NULL) return uim_OK;
    for (i = 0u; i < session->instance_count; ++i) {
        UIM_InstanceEntry *e = &session->instances[i];
        uim_NodeInfo info;
        if (uim_node_get(session->manager, e->node_id_mgr, &info) != uim_OK) continue;
        for (k = 0u; k < page_count; ++k) {
            if (info.page_id == pages[k]) {
                sync_entry_from_manager(session, e);
                break;
            }
        }
    }
    return uim_OK;
}

/* =====================================================================
 * C3.0 Sync (read-only authoritative snapshot)
 * ===================================================================== */

uim_Result uim_edit_sync(struct UIM_RuntimeSession *session,
                         const uim_SyncRequest *request,
                         uim_SyncResponse *out_response) {
    size_t i;
    uim_AuthoringLockState lock_state = uim_AUTHORING_LOCK_NONE;

    if (session == NULL || out_response == NULL) return uim_ERR_ARGUMENT;
    memset(out_response, 0, sizeof(*out_response));

    out_response->sync_request_id = request != NULL ? request->sync_request_id : 0u;
    out_response->session_id = session->session_id;
    internal_copy_str(out_response->document_id, sizeof(out_response->document_id),
                      session->document_id);
    out_response->layout_revision = session->layout_revision;

    for (i = 0u; i < session->instance_count; ++i) {
        const UIM_InstanceEntry *entry = &session->instances[i];
        uim_NodeInstanceRecord *record = &out_response->nodes[out_response->node_count];
        internal_copy_str(record->node_id, sizeof(record->node_id), entry->node_id);
        internal_copy_str(record->page_id, sizeof(record->page_id), entry->page_id);
        internal_copy_str(record->component_type, sizeof(record->component_type),
                          entry->component_type);
        record->handle = entry->handle;
        out_response->node_count++;
    }

    for (i = 0u; i < session->instance_count; ++i) {
        internal_fill_bounds_record(session, &session->instances[i],
                                    &out_response->bounds[out_response->bounds_count]);
        out_response->bounds_count++;
    }

    out_response->selection = session->selection;

    if (internal_lock_valid(session)) {
        lock_state = uim_AUTHORING_LOCK_HELD_BY_EDITOR;
        internal_copy_str(out_response->authoring_lock_token,
                          sizeof(out_response->authoring_lock_token), session->lock_token);
    } else if (session->lock_held) {
        lock_state = uim_AUTHORING_LOCK_EXPIRED;
    }
    out_response->authoring_lock = lock_state;
    out_response->run_mode = session->run_mode;
    return uim_OK;
}

/* =====================================================================
 * Authoring lock
 * ===================================================================== */

uim_Result uim_edit_lock(struct UIM_RuntimeSession *session,
                         const uim_LockRequest *request,
                         uim_LockReceipt *out_receipt) {
    uim_Result result = uim_OK;

    if (session == NULL || request == NULL || out_receipt == NULL) return uim_ERR_ARGUMENT;
    receipt_init(out_receipt, request, session->session_id);
    out_receipt->layout_revision = session->layout_revision;

    if (session->shutdown) {
        out_receipt->status = uim_LOCK_STATUS_DENIED;
        out_receipt->error_code = uim_EDIT_ERR_LOCK_DENIED;
        internal_copy_str(out_receipt->diagnostic, sizeof(out_receipt->diagnostic),
                          "session shut down");
        return uim_ERR_STATE;
    }

    if (request->session_id != session->session_id ||
        !internal_str_eq(request->document_id, session->document_id)) {
        out_receipt->status = uim_LOCK_STATUS_DENIED;
        out_receipt->error_code = uim_EDIT_ERR_PROTOCOL;
        internal_copy_str(out_receipt->diagnostic, sizeof(out_receipt->diagnostic),
                          "session/document mismatch");
        return uim_OK;
    }

    if (request->has_expected_layout_revision &&
        request->expected_layout_revision != session->layout_revision) {
        out_receipt->status = uim_LOCK_STATUS_CONFLICT;
        out_receipt->error_code = uim_EDIT_ERR_REVISION_CONFLICT;
        return uim_OK;
    }

    switch (request->op) {
        case uim_LOCK_OP_ACQUIRE: {
            if (internal_lock_valid(session)) {
                if (!internal_str_eq(request->authoring_lock_token, session->lock_token)) {
                    out_receipt->status = uim_LOCK_STATUS_DENIED;
                    out_receipt->error_code = uim_EDIT_ERR_LOCK_DENIED;
                    internal_copy_str(out_receipt->diagnostic, sizeof(out_receipt->diagnostic),
                                      "lock already held");
                    return uim_OK;
                }
                /* Same token re-acquire: refresh the TTL. */
                session->lock_expires_at_ms = session->now_ms + session->lock_ttl_ms;
                out_receipt->status = uim_LOCK_STATUS_GRANTED;
                internal_copy_str(out_receipt->authoring_lock_token,
                                  sizeof(out_receipt->authoring_lock_token), session->lock_token);
                out_receipt->expires_at_ms = session->lock_expires_at_ms;
                return uim_OK;
            }
            session->lock_counter++;
            session->lock_held = true;
            session->lock_expires_at_ms = session->now_ms + session->lock_ttl_ms;
            (void)snprintf(session->lock_token, sizeof(session->lock_token), "lock-%llu",
                           (unsigned long long)session->lock_counter);
            internal_copy_str(session->lock_page_id, sizeof(session->lock_page_id),
                              request->page_id);
            out_receipt->status = uim_LOCK_STATUS_GRANTED;
            internal_copy_str(out_receipt->authoring_lock_token,
                              sizeof(out_receipt->authoring_lock_token), session->lock_token);
            out_receipt->expires_at_ms = session->lock_expires_at_ms;
            break;
        }
        case uim_LOCK_OP_RENEW: {
            if (!session->lock_held) {
                out_receipt->status = uim_LOCK_STATUS_EXPIRED;
                out_receipt->error_code = uim_EDIT_ERR_LOCK_EXPIRED;
                return uim_OK;
            }
            if (!internal_lock_valid(session)) {
                out_receipt->status = uim_LOCK_STATUS_EXPIRED;
                out_receipt->error_code = uim_EDIT_ERR_LOCK_EXPIRED;
                return uim_OK;
            }
            if (!internal_str_eq(request->authoring_lock_token, session->lock_token)) {
                out_receipt->status = uim_LOCK_STATUS_DENIED;
                out_receipt->error_code = uim_EDIT_ERR_LOCK_DENIED;
                return uim_OK;
            }
            session->lock_expires_at_ms = session->now_ms + session->lock_ttl_ms;
            out_receipt->status = uim_LOCK_STATUS_GRANTED;
            internal_copy_str(out_receipt->authoring_lock_token,
                              sizeof(out_receipt->authoring_lock_token), session->lock_token);
            out_receipt->expires_at_ms = session->lock_expires_at_ms;
            break;
        }
        case uim_LOCK_OP_RELEASE: {
            if (!session->lock_held) {
                out_receipt->status = uim_LOCK_STATUS_EXPIRED;
                out_receipt->error_code = uim_EDIT_ERR_LOCK_EXPIRED;
                return uim_OK;
            }
            if (!internal_str_eq(request->authoring_lock_token, session->lock_token)) {
                out_receipt->status = uim_LOCK_STATUS_DENIED;
                out_receipt->error_code = uim_EDIT_ERR_LOCK_DENIED;
                return uim_OK;
            }
            if (!internal_lock_valid(session)) {
                session->lock_held = false;
                session->lock_token[0] = '\0';
                out_receipt->status = uim_LOCK_STATUS_EXPIRED;
                out_receipt->error_code = uim_EDIT_ERR_LOCK_EXPIRED;
                return uim_OK;
            }
            session->lock_held = false;
            session->lock_token[0] = '\0';
            session->lock_page_id[0] = '\0';
            session->lock_expires_at_ms = 0u;
            out_receipt->status = uim_LOCK_STATUS_RELEASED;
            break;
        }
        default:
            out_receipt->error_code = uim_EDIT_ERR_VALIDATION_FAILED;
            return uim_OK;
    }
    return result;
}

void uim_edit_set_now_ms(struct UIM_RuntimeSession *session, uint64_t now_ms) {
    if (session != NULL) session->now_ms = now_ms;
}

uint64_t uim_edit_now_ms(const struct UIM_RuntimeSession *session) {
    return session == NULL ? 0u : session->now_ms;
}

void uim_edit_set_lock_ttl_ms(struct UIM_RuntimeSession *session, uint64_t ttl_ms) {
    if (session != NULL) session->lock_ttl_ms = ttl_ms == 0u ? UIM_INTERNAL_LOCK_DEFAULT_TTL_MS : ttl_ms;
}

/* =====================================================================
 * C3.1-C3.5 Patch envelope application
 * ===================================================================== */

/* =====================================================================
 * C3.1-C3.6 Patch envelope application (single envelope or frame batch)
 * ===================================================================== */

/* Semantic comparison for echoed component property values. */
static bool value_equal_semantic(uim_Value a, uim_Value b) {
    if (a.type != b.type) return false;
    switch (a.type) {
        case uim_VALUE_NONE: return true;
        case uim_VALUE_BOOL: return a.as.boolean == b.as.boolean;
        case uim_VALUE_INT64: return a.as.integer == b.as.integer;
        case uim_VALUE_FLOAT64: return a.as.real == b.as.real;
        case uim_VALUE_STRING:
            if (a.as.string.size != b.as.string.size) return false;
            if (a.as.string.size == 0u) return true;
            if (a.as.string.data == NULL || b.as.string.data == NULL) return false;
            return memcmp(a.as.string.data, b.as.string.data, a.as.string.size) == 0;
        default: return false;
    }
}

static bool node_str_equal(const char *a, const char *b) {
    if (a == NULL) a = "";
    if (b == NULL) b = "";
    return strcmp(a, b) == 0;
}

/* Node bookkeeping for one envelope batch: alias view for in-batch renames
 * (SET_STABLE_KEY), in-batch adds (ADD_NODE) and in-batch removals. */
typedef struct BatchNode {
    UIM_InstanceEntry *entry;      /* session entry; NULL for an in-batch ADD_NODE */
    size_t add_op;                 /* ADD_NODE op index, or (size_t)-1 */
    char key[UIM_EDIT_ID_CAP];     /* current effective stable key */
    char page_key[UIM_EDIT_ID_CAP];
    uim_PageId page;               /* resolved page id (in-batch adds) */
    bool alive;
    bool has_parent_override;      /* ADD/REPARENT set the parent inside this batch */
    int parent_bn;                 /* batch index of the parent, -1 = none */
} BatchNode;

typedef struct PreviewPair {
    uint64_t gesture_id;
    char node_id[UIM_EDIT_ID_CAP];
} PreviewPair;

static bool removed_key_has(const char keys[][UIM_EDIT_ID_CAP], size_t count, const char *key) {
    size_t i;
    for (i = 0u; i < count; ++i)
        if (internal_str_eq(keys[i], key)) return true;
    return false;
}

/* Current page key of a session entry (manager page id -> key). */
static void entry_page_key(UIM_RuntimeSession *session, const UIM_InstanceEntry *entry,
                           char *out, size_t cap) {
    uim_NodeInfo info;
    const char *key = NULL;
    if (session->manager != NULL &&
        uim_node_get(session->manager, entry->node_id_mgr, &info) == uim_OK &&
        uim_page_get_key(session->manager, info.page_id, &key) == uim_OK && key != NULL) {
        internal_copy_str(out, cap, key);
        return;
    }
    internal_copy_str(out, cap, entry->page_id);
}

static void entry_page_id(UIM_RuntimeSession *session, const UIM_InstanceEntry *entry,
                          uim_PageId *out) {
    uim_NodeInfo info;
    *out = uim_PAGE_INVALID;
    if (session->manager != NULL &&
        uim_node_get(session->manager, entry->node_id_mgr, &info) == uim_OK)
        *out = info.page_id;
}

static uim_PageId batch_node_page(UIM_RuntimeSession *session, const BatchNode *b) {
    uim_PageId p = uim_PAGE_INVALID;
    if (b == NULL || !b->alive) return uim_PAGE_INVALID;
    if (b->entry != NULL) { entry_page_id(session, b->entry, &p); return p; }
    return b->page;
}

/* Look up a stable key in the batch-forward view. New session entries touched
 * for the first time are interned into the table. Returns -1 when the key does
 * not resolve (absent, removed in batch, or renamed away earlier in batch). */
static int batch_lookup(BatchNode *bn, size_t *pcount, size_t cap,
                        const char removed[][UIM_EDIT_ID_CAP], size_t removed_count,
                        UIM_RuntimeSession *session, const char *key) {
    size_t i;
    if (key == NULL || key[0] == '\0') return -1;
    if (removed_key_has(removed, removed_count, key)) return -1;
    for (i = 0u; i < *pcount; ++i)
        if (bn[i].alive && internal_str_eq(bn[i].key, key)) return (int)i;
    if (session->manager == NULL) return -1;
    {
        UIM_InstanceEntry *e = internal_instance_find_mut(session, key);
        if (e != NULL) {
            for (i = 0u; i < *pcount; ++i)
                if (bn[i].entry == e) return -1; /* renamed in batch: the old key is gone */
            if (*pcount >= cap) return -1;
            memset(&bn[*pcount], 0, sizeof(bn[*pcount]));
            bn[*pcount].entry = e;
            bn[*pcount].add_op = (size_t)-1;
            internal_copy_str(bn[*pcount].key, UIM_EDIT_ID_CAP, e->node_id);
            entry_page_key(session, e, bn[*pcount].page_key, UIM_EDIT_ID_CAP);
            bn[*pcount].page = uim_PAGE_INVALID;
            bn[*pcount].alive = true;
            bn[*pcount].has_parent_override = false;
            bn[*pcount].parent_bn = -1;
            (*pcount)++;
            return (int)(*pcount - 1u);
        }
    }
    return -1;
}

static int batch_find_by_entry(const BatchNode *bn, size_t count, const UIM_InstanceEntry *e) {
    size_t i;
    for (i = 0u; i < count; ++i)
        if (bn[i].entry != NULL && bn[i].entry == e) return (int)i;
    return -1;
}

/* Would making `parent_bn` the parent of `target_bn` create a cycle? Walks the
 * parent chain through the batch-forward view (in-batch adds / reparents /
 * renames) and the manager tree of untracked ancestors. */
static bool batch_would_cycle(UIM_ComponentManager *mgr, const BatchNode *bn, size_t bn_count,
                              int target_bn, int parent_bn) {
    int cur_bn = parent_bn;
    uim_NodeId cur_mgr = uim_NODE_INVALID;
    int steps = 0;
    while (steps++ < 8192) {
        if (cur_bn >= 0) {
            const BatchNode *b = &bn[cur_bn];
            if (cur_bn == target_bn) return true;
            if (!b->alive) return false;
            if (b->has_parent_override) {
                cur_bn = b->parent_bn;
                cur_mgr = uim_NODE_INVALID;
                continue;
            }
            if (b->entry == NULL) return false;
            {
                uim_NodeInfo info;
                size_t k;
                if (mgr == NULL || uim_node_get(mgr, b->entry->node_id_mgr, &info) != uim_OK)
                    return true;
                if (info.parent_id == uim_NODE_INVALID || info.parent_id == 0u) return false;
                cur_mgr = info.parent_id;
                cur_bn = -1;
                for (k = 0u; k < bn_count; ++k)
                    if (bn[k].alive && bn[k].entry != NULL &&
                        bn[k].entry->node_id_mgr == cur_mgr) { cur_bn = (int)k; break; }
            }
        } else {
            uim_NodeInfo info;
            size_t k;
            if (cur_mgr == uim_NODE_INVALID || cur_mgr == 0u) return false;
            if (bn[target_bn].entry != NULL && bn[target_bn].entry->node_id_mgr == cur_mgr)
                return true;
            for (k = 0u; k < bn_count; ++k)
                if (bn[k].alive && bn[k].entry != NULL &&
                    bn[k].entry->node_id_mgr == cur_mgr) { cur_bn = (int)k; break; }
            if (cur_bn >= 0) continue;
            if (mgr == NULL || uim_node_get(mgr, cur_mgr, &info) != uim_OK) return true;
            if (info.parent_id == uim_NODE_INVALID || info.parent_id == 0u) return false;
            cur_mgr = info.parent_id;
        }
    }
    return true;
}

static bool preview_pair_listed(const PreviewPair *arr, size_t count, uint64_t gesture_id,
                                const char *node_id) {
    size_t i;
    for (i = 0u; i < count; ++i)
        if (arr[i].gesture_id == gesture_id && internal_str_eq(arr[i].node_id, node_id))
            return true;
    return false;
}

static void touch_page(uim_PageId page, uim_PageId *arr, size_t *count) {
    size_t k;
    if (page == uim_PAGE_INVALID) return;
    for (k = 0u; k < *count; ++k) if (arr[k] == page) return;
    if (*count < UIM_EDIT_MAX_OPS) arr[(*count)++] = page;
}

static UIM_InstanceEntry *inst_find_by_mgr(UIM_RuntimeSession *session, uim_NodeId mgr) {
    size_t i;
    for (i = 0u; i < session->instance_count; ++i)
        if (session->instances[i].node_id_mgr == mgr) return &session->instances[i];
    return NULL;
}

static bool node_mgr_seen(const uim_NodeId *seen, size_t count, uim_NodeId id) {
    size_t i;
    for (i = 0u; i < count; ++i) if (seen[i] == id) return true;
    return false;
}

static void preview_remove_gesture(UIM_RuntimeSession *session, uint64_t gesture_id) {
    size_t i = 0u, w = 0u;
    while (i < session->preview_count) {
        if (session->previews[i].gesture_id == gesture_id) { i++; continue; }
        if (w != i) session->previews[w] = session->previews[i];
        w++; i++;
    }
    for (i = w; i < session->preview_count; ++i)
        memset(&session->previews[i], 0, sizeof(session->previews[i]));
    session->preview_count = w;
}

static void preview_remove_node(UIM_RuntimeSession *session, const char *node_id) {
    size_t i = 0u, w = 0u;
    while (i < session->preview_count) {
        if (internal_str_eq(session->previews[i].node_id, node_id)) { i++; continue; }
        if (w != i) session->previews[w] = session->previews[i];
        w++; i++;
    }
    for (i = w; i < session->preview_count; ++i)
        memset(&session->previews[i], 0, sizeof(session->previews[i]));
    session->preview_count = w;
}

static bool preview_has_gesture(const UIM_RuntimeSession *session, uint64_t gesture_id) {
    size_t i;
    for (i = 0u; i < session->preview_count; ++i)
        if (session->previews[i].gesture_id == gesture_id) return true;
    return false;
}

static void fill_canonical(const UIM_RuntimeSession *session, const UIM_InstanceEntry *entry,
                           const uim_Rect *preview_rect, uim_CanonicalNode *out) {
    memset(out, 0, sizeof(*out));
    internal_copy_str(out->node_id, sizeof(out->node_id), entry->node_id);
    out->handle = entry->handle;
    out->rect = preview_rect != NULL ? *preview_rect : entry->rect;
    out->visible = entry->visible;
    out->enabled = entry->enabled;
    out->z_order = entry->z_order;
    out->child_order = entry->child_order;
    out->constraints = entry->constraints;
    internal_copy_str(out->style_token, sizeof(out->style_token), entry->style_token);
    internal_copy_str(out->action_binding, sizeof(out->action_binding), entry->action_binding);
    out->instance_id = entry->instance_id;
    out->property_id = entry->last_property_id;
    out->value = entry->last_value;
    if (entry->last_value.type == uim_VALUE_STRING) {
        internal_copy_str(out->value_text, sizeof(out->value_text), entry->last_value_text);
        out->value.as.string.data = out->value_text;
    }
}

static bool declared_node_has(const uim_PatchEnvelope *env, const size_t idx[],
                             size_t n, const char *node_id) {
    size_t k;
    for (k = 0u; k < n; ++k)
        if (internal_str_eq(env->operations[idx[k]].node_id, node_id)) return true;
    return false;
}

static bool declared_page_has(const uim_PatchEnvelope *env, const size_t idx[],
                             size_t n, const char *page_name) {
    size_t k;
    for (k = 0u; k < n; ++k)
        if (internal_str_eq(env->operations[idx[k]].page_name, page_name)) return true;
    return false;
}

/* Resolve a page key, honoring pages created earlier in the same batch. */
static bool resolve_batch_page(UIM_RuntimeSession *session,
                               const uim_PatchEnvelope *env,
                               const size_t declared_page_idx[], size_t dpc,
                               const uim_PageId batch_page_id[], const char *key,
                               uim_PageId *out) {
    size_t k;
    if (key == NULL || key[0] == '\0') { *out = session->active_page; return true; }
    for (k = 0u; k < dpc; ++k)
        if (internal_str_eq(env->operations[declared_page_idx[k]].page_name, key)) {
            *out = batch_page_id[k]; return true;
        }
    if (session->manager == NULL) return false;
    return uim_page_find(session->manager, key, out) == uim_OK;
}

static void selection_remove_node(UIM_RuntimeSession *session, const char *node_id) {
    size_t i, j;
    for (i = 0u; i < session->selection.count; ++i) {
        if (internal_str_eq(session->selection.node_ids[i], node_id)) {
            for (j = i; j + 1u < session->selection.count; ++j)
                internal_copy_str(session->selection.node_ids[j], sizeof(session->selection.node_ids[j]),
                                  session->selection.node_ids[j + 1u]);
            session->selection.count--;
            session->selection.selection_revision++;
            return;
        }
    }
}

/* Restore manager mutated collections and authoritative session fields from the
 * batch snapshot. The restore is an allocation-free ownership takeover
 * (uim_manager_restore_take): it frees the manager's current collections and
 * moves the snapshot arrays in place, so it cannot fail with NOMEM even while
 * the test allocation-failure injection is still armed. The manager pointer
 * stays valid and the snapshot is consumed. */
static uim_Result rollback_batch(UIM_RuntimeSession *session, UIM_ManagerSnapshot **msnap,
                           const UIM_InstanceEntry *inst_snap, size_t inst_count_snap,
                           const uim_SelectionSnapshot *sel_snap, uim_PageId active_page_snap,
                           uint64_t rev_snap,
                           const UIM_PreviewEntry *previews_snap, size_t preview_count_snap) {
    size_t kk;
    if (uim_manager_restore_take(session->manager, msnap) != uim_OK) return uim_ERR_STATE;
    session->instance_count = inst_count_snap;
    for (kk = 0u; kk < inst_count_snap; ++kk) session->instances[kk] = inst_snap[kk];
    session->selection = *sel_snap;
    session->active_page = active_page_snap;
    session->layout_revision = rev_snap;
    session->preview_count = preview_count_snap;
    memcpy(session->previews, previews_snap, sizeof(session->previews));
    return uim_OK;
}

typedef struct ApplyScratch {
    uim_Ack ack;
    bool op_has_node[UIM_EDIT_MAX_OPS];
    uim_NodeId op_node[UIM_EDIT_MAX_OPS];
    BatchNode bnodes[UIM_EDIT_MAX_NODES * 2u];
    size_t declared_page_idx[UIM_EDIT_MAX_OPS];
    uim_PageId batch_page_id[UIM_EDIT_MAX_OPS];
    size_t attach_idx[UIM_EDIT_MAX_OPS];
    char removed_keys[UIM_EDIT_MAX_NODES][UIM_EDIT_ID_CAP];
    char removed_pages[UIM_EDIT_MAX_NODES][UIM_EDIT_ID_CAP];
    StagedNum staged[UIM_EDIT_MAX_NODES];
    uim_PageId touched_pages[UIM_EDIT_MAX_OPS];
    PreviewPair preview_new[UIM_EDIT_MAX_NODES];
    UIM_InstanceEntry inst_snap[UIM_EDIT_MAX_NODES];
    UIM_PreviewEntry previews_snap[UIM_EDIT_MAX_NODES];
} ApplyScratch;

/* Shared envelope application.
 *  record_dedup : store/replay dedup records (standalone path).
 *  validate_only: validate every op and stop before any mutation.
 *  defer_commit : frame-batch mode; never advances layout_revision and never
 *                 stores dedup records (the frame transaction finalizes).
 *  out_changed  : optional, whether formal state actually changed.
 *  The large working arrays live in a per-session heap scratch block so a
 *  full-capacity document does not overflow the caller's stack. */
static uim_Result apply_envelope(UIM_RuntimeSession *session, const uim_PatchEnvelope *envelope,
                                uim_Ack *out_ack, bool record_dedup, bool validate_only,
                                bool defer_commit, bool *out_changed) {
    ApplyScratch *S;
    size_t i;
    bool any_changed = false;
    size_t formal_count = 0u;
    size_t bnode_count = 0u;
    size_t declared_page_count = 0u;
    size_t attach_node_count = 0u;
    size_t planned_add_count = 0u;
    size_t removed_count = 0u;
    size_t removed_page_count = 0u;
    size_t touched_page_count = 0u;
    size_t preview_new_count = 0u;
    UIM_ManagerSnapshot *msnap = NULL;
    size_t inst_count_snap = 0u;
    uim_SelectionSnapshot sel_snap;
    uim_PageId active_page_snap = uim_PAGE_INVALID;
    uint64_t rev_snap = 0u;
    size_t preview_count_snap = 0u;

    if (session == NULL || envelope == NULL || out_ack == NULL) return uim_ERR_ARGUMENT;
    S = (ApplyScratch *)session->apply_scratch;
    if (S == NULL) {
        S = (ApplyScratch *)calloc(1u, sizeof(*S));
        if (S == NULL) return uim_ERR_NOMEM;
        session->apply_scratch = S;
    }
#define ack (S->ack)
#define op_has_node (S->op_has_node)
#define op_node (S->op_node)
#define bnodes (S->bnodes)
#define declared_page_idx (S->declared_page_idx)
#define batch_page_id (S->batch_page_id)
#define attach_idx (S->attach_idx)
#define removed_keys (S->removed_keys)
#define removed_pages (S->removed_pages)
#define staged (S->staged)
#define touched_pages (S->touched_pages)
#define preview_new (S->preview_new)
#define inst_snap (S->inst_snap)
#define previews_snap (S->previews_snap)
    memset(op_has_node, 0, sizeof(op_has_node));
    memset(op_node, 0, sizeof(op_node));
    memset(staged, 0, sizeof(staged));
    ack_init(&ack, envelope->command_id, envelope->gesture_id, session->session_id);
    if (out_changed != NULL) *out_changed = false;

#define ACK_REJECT_NOW(code_, text_) \
    do { \
        ack.status = uim_ACK_REJECTED; \
        ack.error_code = (code_); \
        internal_copy_str(ack.diagnostic, sizeof(ack.diagnostic), (text_)); \
        if (record_dedup) dedup_store(session, &ack); \
        *out_ack = ack; \
        return uim_OK; \
    } while (0)
#define ACK_ROLLBACK_REJECT(code_, text_) \
    do { \
        ack.status = uim_ACK_REJECTED; \
        ack.error_code = (code_); \
        internal_copy_str(ack.diagnostic, sizeof(ack.diagnostic), (text_)); \
        if (rollback_batch(session, &msnap, inst_snap, inst_count_snap, &sel_snap, \
                           active_page_snap, rev_snap, previews_snap, preview_count_snap) != uim_OK) \
            ack.error_code = uim_EDIT_ERR_TRANSIENT; \
        if (record_dedup) dedup_store(session, &ack); \
        *out_ack = ack; \
        return uim_OK; \
    } while (0)

    if (session->shutdown) {
        ack.error_code = uim_EDIT_ERR_LOCK_DENIED;
        internal_copy_str(ack.diagnostic, sizeof(ack.diagnostic), "session shut down");
        *out_ack = ack;
        return uim_ERR_STATE;
    }

    /* Protocol / identity validation. */
    if (envelope->protocol_version != UIM_EDIT_PROTOCOL_VERSION ||
        envelope->session_id != session->session_id ||
        !internal_str_eq(envelope->document_id, session->document_id)) {
        ack.error_code = uim_EDIT_ERR_PROTOCOL;
        internal_copy_str(ack.diagnostic, sizeof(ack.diagnostic), "protocol/session/document mismatch");
        *out_ack = ack;
        return uim_OK;
    }
    if (envelope->operation_count > UIM_EDIT_MAX_OPS || envelope->operation_count == 0u) {
        ack.error_code = uim_EDIT_ERR_VALIDATION_FAILED;
        internal_copy_str(ack.diagnostic, sizeof(ack.diagnostic), "operation_count invalid");
        *out_ack = ack;
        return uim_OK;
    }

    /* Idempotency: replay the stored original result without re-executing. */
    if (record_dedup) {
        UIM_DedupEntry *stored = dedup_find(session, envelope->command_id);
        if (stored != NULL) {
            ack = stored->stored_ack;
            ack.dedup = true;
            *out_ack = ack;
            return uim_OK;
        }
    }

    /* Authoring lock check. */
    if (!internal_lock_valid(session)) {
        ack.error_code = envelope->authoring_lock_token[0] == '\0'
                             ? uim_EDIT_ERR_LOCK_DENIED : uim_EDIT_ERR_LOCK_EXPIRED;
        internal_copy_str(ack.diagnostic, sizeof(ack.diagnostic), "no valid authoring lock");
        if (record_dedup) dedup_store(session, &ack);
        *out_ack = ack;
        return uim_OK;
    }
    if (!internal_str_eq(envelope->authoring_lock_token, session->lock_token)) {
        ack.error_code = uim_EDIT_ERR_LOCK_EXPIRED;
        internal_copy_str(ack.diagnostic, sizeof(ack.diagnostic), "stale authoring lock token");
        if (record_dedup) dedup_store(session, &ack);
        *out_ack = ack;
        return uim_OK;
    }

    /* CAS on layout revision. */
    if (envelope->base_revision != session->layout_revision) {
        ack.status = uim_ACK_CONFLICT;
        ack.accepted_revision = session->layout_revision;
        ack.error_code = uim_EDIT_ERR_REVISION_CONFLICT;
        internal_copy_str(ack.diagnostic, sizeof(ack.diagnostic), "base revision conflict");
        if (record_dedup) dedup_store(session, &ack);
        *out_ack = ack;
        return uim_OK;
    }

    /* ---------- Pass 1: validate every op against the batch-forward view. ----
     * Nothing mutates here. Every later op sees earlier REMOVE_NODE (whole
     * subtree) / REMOVE_PAGE removals, earlier SET_STABLE_KEY renames and
     * earlier ADD_NODE declarations. */
    for (i = 0u; i < envelope->operation_count; ++i) {
        const uim_PatchOp *op = &envelope->operations[i];
        int tbn = -1;
        UIM_InstanceEntry *entry = NULL;
        bool pending_attach = declared_node_has(envelope, attach_idx, attach_node_count,
                                                op->node_id);

        if (op->op < uim_PATCH_OP_SET_CONSTRAINT || op->op > uim_PATCH_OP_SET_PAGE_NAME)
            ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED, "unknown op type");

        switch (op->op) {
            case uim_PATCH_OP_SET_PAGE_NAME: {
                uim_PageId pg = uim_PAGE_INVALID;
                if (op->node_id[0] == '\0')
                    ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED,
                                   "set page name: empty page key");
                if (strlen(op->page_name) >= UIM_PAGE_NAME_CAP)
                    ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED,
                                   "set page name: name too long");
                if (removed_key_has(removed_pages, removed_page_count, op->node_id))
                    ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED,
                                   "set page name: page removed in batch");
                if (session->manager == NULL ||
                    uim_page_find(session->manager, op->node_id, &pg) != uim_OK ||
                    pg == uim_PAGE_INVALID)
                    ACK_REJECT_NOW(uim_EDIT_ERR_INVALID_TARGET,
                                   "set page name: page not found");
                break;
            }
            case uim_PATCH_OP_ADD_PAGE: {
                uim_PageId existing = uim_PAGE_INVALID;
                if (op->page_name[0] == '\0')
                    ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED, "add page: empty page name");
                if (declared_page_has(envelope, declared_page_idx, declared_page_count,
                                      op->page_name))
                    ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED,
                                   "add page: duplicate page name in batch");
                if (session->manager != NULL &&
                    uim_page_find(session->manager, op->page_name, &existing) == uim_OK)
                    ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED,
                                   "add page: page already exists");
                declared_page_idx[declared_page_count] = i;
                batch_page_id[declared_page_count] = uim_PAGE_INVALID;
                declared_page_count++;
                break;
            }
            case uim_PATCH_OP_REMOVE_PAGE: {
                uim_PageId rp = uim_PAGE_INVALID;
                size_t page_count = 0u, n = 0u, k;
                if (op->node_id[0] == '\0')
                    ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED, "remove page: empty page id");
                if (uim_page_find(session->manager, op->node_id, &rp) != uim_OK ||
                    rp == uim_PAGE_INVALID)
                    ACK_REJECT_NOW(uim_EDIT_ERR_INVALID_TARGET, "remove page: page not found");
                if (rp == session->active_page)
                    ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED,
                                   "remove page: active page protected");
                if (session->manager != NULL &&
                    uim_page_count(session->manager, &page_count) == uim_OK &&
                    page_count <= 1u)
                    ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED,
                                   "remove page: last page protected");
                if (removed_key_has(removed_pages, removed_page_count, op->node_id))
                    ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED,
                                   "remove page: duplicate in batch");
                /* Record every node of the page as removed for later ops. */
                if (uim_page_get_node_count(session->manager, rp, &n) == uim_OK) {
                    for (k = 0u; k < n; ++k) {
                        uim_NodeInfo info;
                        if (uim_page_get_node_at(session->manager, rp, k, &info) == uim_OK &&
                            info.stable_key != NULL &&
                            !removed_key_has(removed_keys, removed_count, info.stable_key)) {
                            if (removed_count >= UIM_EDIT_MAX_NODES)
                                ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED,
                                               "remove page: too many removed nodes in batch");
                            internal_copy_str(removed_keys[removed_count], UIM_EDIT_ID_CAP,
                                              info.stable_key);
                            removed_count++;
                        }
                    }
                }
                for (k = 0u; k < bnode_count; ++k)
                    if (bnodes[k].alive && internal_str_eq(bnodes[k].page_key, op->node_id))
                        bnodes[k].alive = false;
                internal_copy_str(removed_pages[removed_page_count], UIM_EDIT_ID_CAP, op->node_id);
                removed_page_count++;
                break;
            }
            case uim_PATCH_OP_SET_RECT:
            case uim_PATCH_OP_SET_CONSTRAINT:
            case uim_PATCH_OP_SET_STYLE_TOKEN:
            case uim_PATCH_OP_SET_VISIBILITY:
            case uim_PATCH_OP_SET_LOCKED:
            case uim_PATCH_OP_REORDER:
            case uim_PATCH_OP_REBIND_ACTION:
            case uim_PATCH_OP_GESTURE_PREVIEW_OVERRIDE: {
                tbn = batch_lookup(bnodes, &bnode_count, UIM_EDIT_MAX_NODES * 2u,
                                   removed_keys, removed_count, session, op->node_id);
                entry = tbn >= 0 ? bnodes[tbn].entry : NULL;
                if (tbn < 0 || entry == NULL ||
                    entry->handle.generation != op->handle.generation)
                    ACK_REJECT_NOW(uim_EDIT_ERR_INVALID_TARGET,
                                   "target node/generation not found");
                if (op->op == uim_PATCH_OP_SET_CONSTRAINT && !constraints_valid(&op->constraints))
                    ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED, "invalid constraints");
                if (op->op == uim_PATCH_OP_SET_RECT && !rect_finite(op->rect))
                    ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED,
                                   "set rect: invalid geometry");
                if (op->op == uim_PATCH_OP_SET_STYLE_TOKEN &&
                    strlen(op->style_token) > UIM_NODE_STRING_CAP)
                    ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED, "style token too long");
                if (op->op == uim_PATCH_OP_REBIND_ACTION &&
                    strlen(op->action_binding) > UIM_NODE_STRING_CAP)
                    ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED, "action binding too long");
                if (op->op == uim_PATCH_OP_GESTURE_PREVIEW_OVERRIDE) {
                    if (!rect_finite(op->rect) || !constraints_valid(&op->constraints))
                        ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED,
                                       "preview: invalid geometry");
                    if (preview_find(session, envelope->gesture_id, op->node_id) == NULL &&
                        !preview_pair_listed(preview_new, preview_new_count,
                                             envelope->gesture_id, op->node_id)) {
                        if (session->preview_count + preview_new_count >= UIM_EDIT_MAX_NODES)
                            ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED,
                                           "preview table full");
                        preview_new[preview_new_count].gesture_id = envelope->gesture_id;
                        internal_copy_str(preview_new[preview_new_count].node_id,
                                          UIM_EDIT_ID_CAP, op->node_id);
                        preview_new_count++;
                    }
                }
                break;
            }
            case uim_PATCH_OP_ADD_NODE: {
                uim_PageId page = uim_PAGE_INVALID;
                int pbn = -1;
                bool batch_decl_page;
                const char *pk = NULL;
                if (op->node_id[0] == '\0' ||
                    removed_key_has(removed_keys, removed_count, op->node_id) ||
                    batch_lookup(bnodes, &bnode_count, UIM_EDIT_MAX_NODES * 2u,
                                 removed_keys, removed_count, session, op->node_id) >= 0)
                    ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED,
                                   "add node: empty/duplicate id");
                if (op->new_page_id[0] != '\0' &&
                    removed_key_has(removed_pages, removed_page_count, op->new_page_id))
                    ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED,
                                   "add node: page removed in this batch");
                batch_decl_page = declared_page_has(envelope, declared_page_idx,
                                                    declared_page_count, op->new_page_id);
                if (!resolve_batch_page(session, envelope, declared_page_idx, declared_page_count,
                                        batch_page_id, op->new_page_id, &page) ||
                    (!batch_decl_page && page == uim_PAGE_INVALID))
                    ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED, "add node: page not found");
                if (!constraints_valid(&op->constraints))
                    ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED,
                                   "add node: invalid constraints");
                if (op->component_id != 0u &&
                    uim_component_registry_builtin_desc(op->component_id) == NULL)
                    ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED,
                                   "add node: component type not registered");
                if (op->parent_id[0] != '\0') {
                    if (internal_str_eq(op->parent_id, op->node_id))
                        ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED,
                                       "add node: self parent");
                    if (removed_key_has(removed_keys, removed_count, op->parent_id))
                        ACK_REJECT_NOW(uim_EDIT_ERR_INVALID_TARGET,
                                       "add node: parent removed in this batch");
                    pbn = batch_lookup(bnodes, &bnode_count, UIM_EDIT_MAX_NODES * 2u,
                                       removed_keys, removed_count, session, op->parent_id);
                    if (pbn < 0)
                        ACK_REJECT_NOW(uim_EDIT_ERR_INVALID_TARGET,
                                       "add node: parent not found");
                    if (batch_node_page(session, &bnodes[pbn]) != page)
                        ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED,
                                       "add node: parent on another page");
                }
                if (session->instance_count + planned_add_count + 1u > UIM_EDIT_MAX_NODES)
                    ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED,
                                   "add node: instance table capacity reached");
                if (strlen(op->style_token) > UIM_NODE_STRING_CAP ||
                    strlen(op->action_binding) > UIM_NODE_STRING_CAP)
                    ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED,
                                   "add node: string field too long");
                if (bnode_count >= UIM_EDIT_MAX_NODES * 2u)
                    ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED,
                                   "add node: batch node capacity reached");
                planned_add_count++;
                {
                    BatchNode *b = &bnodes[bnode_count];
                    memset(b, 0, sizeof(*b));
                    b->entry = NULL;
                    b->add_op = i;
                    internal_copy_str(b->key, sizeof(b->key), op->node_id);
                    if (uim_page_get_key(session->manager, page, &pk) == uim_OK && pk != NULL)
                        internal_copy_str(b->page_key, sizeof(b->page_key), pk);
                    else
                        internal_copy_str(b->page_key, sizeof(b->page_key),
                                          op->new_page_id[0] != '\0' ? op->new_page_id : "");
                    b->page = page;
                    b->alive = true;
                    b->has_parent_override = true;
                    b->parent_bn = pbn;
                    bnode_count++;
                }
                break;
            }
            case uim_PATCH_OP_REMOVE_NODE: {
                uim_NodeInfo info;
                size_t k;
                tbn = batch_lookup(bnodes, &bnode_count, UIM_EDIT_MAX_NODES * 2u,
                                   removed_keys, removed_count, session, op->node_id);
                if (tbn < 0 || bnodes[tbn].entry == NULL ||
                    bnodes[tbn].entry->handle.generation != op->handle.generation)
                    ACK_REJECT_NOW(uim_EDIT_ERR_INVALID_TARGET,
                                   "target node/generation not found");
                entry = bnodes[tbn].entry;
                if (removed_key_has(removed_keys, removed_count, entry->node_id))
                    ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED,
                                   "remove node: already removed by earlier batch remove");
                if (uim_node_get(session->manager, entry->node_id_mgr, &info) == uim_OK &&
                    info.stable_key != NULL) {
                    if (removed_count >= UIM_EDIT_MAX_NODES)
                        ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED,
                                       "remove node: removed key capacity reached");
                    collect_subtree_keys(session->manager, entry->node_id_mgr,
                                         removed_keys, &removed_count, UIM_EDIT_MAX_NODES);
                }
                for (k = 0u; k < bnode_count; ++k)
                    if (bnodes[k].alive &&
                        removed_key_has(removed_keys, removed_count, bnodes[k].key))
                        bnodes[k].alive = false;
                break;
            }
            case uim_PATCH_OP_REPARENT: {
                int pbn = -1;
                tbn = batch_lookup(bnodes, &bnode_count, UIM_EDIT_MAX_NODES * 2u,
                                   removed_keys, removed_count, session, op->node_id);
                if (tbn < 0 || bnodes[tbn].entry == NULL ||
                    bnodes[tbn].entry->handle.generation != op->handle.generation)
                    ACK_REJECT_NOW(uim_EDIT_ERR_INVALID_TARGET,
                                   "target node/generation not found");
                if (op->parent_id[0] != '\0') {
                    uim_PageId tpage = uim_PAGE_INVALID, ppage = uim_PAGE_INVALID;
                    if (internal_str_eq(op->parent_id, op->node_id))
                        ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED, "reparent: self parent");
                    if (removed_key_has(removed_keys, removed_count, op->parent_id))
                        ACK_REJECT_NOW(uim_EDIT_ERR_INVALID_TARGET,
                                       "reparent: parent removed in this batch");
                    pbn = batch_lookup(bnodes, &bnode_count, UIM_EDIT_MAX_NODES * 2u,
                                       removed_keys, removed_count, session, op->parent_id);
                    if (pbn < 0)
                        ACK_REJECT_NOW(uim_EDIT_ERR_INVALID_TARGET,
                                       "reparent: parent node not found");
                    entry_page_id(session, bnodes[tbn].entry, &tpage);
                    ppage = batch_node_page(session, &bnodes[pbn]);
                    if (tpage != ppage)
                        ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED,
                                       "reparent: parent on another page");
                    if (batch_would_cycle(session->manager, bnodes, bnode_count, tbn, pbn))
                        ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED, "reparent: cycle");
                }
                bnodes[tbn].has_parent_override = true;
                bnodes[tbn].parent_bn = op->parent_id[0] != '\0' ? pbn : -1;
                break;
            }
            case uim_PATCH_OP_SET_STABLE_KEY: {
                size_t k;
                tbn = batch_lookup(bnodes, &bnode_count, UIM_EDIT_MAX_NODES * 2u,
                                   removed_keys, removed_count, session, op->node_id);
                if (tbn < 0 || bnodes[tbn].entry == NULL ||
                    bnodes[tbn].entry->handle.generation != op->handle.generation)
                    ACK_REJECT_NOW(uim_EDIT_ERR_INVALID_TARGET,
                                   "target node/generation not found");
                entry = bnodes[tbn].entry;
                if (op->stable_key[0] == '\0')
                    ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED,
                                   "set stable key: empty key");
                /* Document-level uniqueness: stable keys are unique across the
                 * whole document (instances/Sync/handle resolve by node_id).
                 * Keys released by nodes removed in this batch are free. */
                for (k = 0u; k < session->instance_count; ++k) {
                    const UIM_InstanceEntry *e = &session->instances[k];
                    if (e == entry) continue;
                    if (removed_key_has(removed_keys, removed_count, e->node_id)) continue;
                    if (batch_find_by_entry(bnodes, bnode_count, e) >= 0) continue;
                    if (internal_str_eq(e->node_id, op->stable_key))
                        ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED,
                                       "stable key already used in the document");
                }
                for (k = 0u; k < bnode_count; ++k) {
                    if (!bnodes[k].alive || k == (size_t)tbn) continue;
                    if (internal_str_eq(bnodes[k].key, op->stable_key))
                        ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED,
                                       "stable key already claimed in this batch");
                }
                internal_copy_str(bnodes[tbn].key, sizeof(bnodes[tbn].key), op->stable_key);
                break;
            }
            case uim_PATCH_OP_ATTACH_COMPONENT: {
                const uim_ComponentTypeDesc *desc =
                    uim_component_registry_builtin_desc(op->component_id);
                if (desc == NULL)
                    ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED,
                                   "attach: component type not registered");
                tbn = batch_lookup(bnodes, &bnode_count, UIM_EDIT_MAX_NODES * 2u,
                                   removed_keys, removed_count, session, op->node_id);
                if (tbn < 0)
                    ACK_REJECT_NOW(uim_EDIT_ERR_INVALID_TARGET,
                                   "attach: target node not found");
                attach_idx[attach_node_count] = i;
                attach_node_count++;
                break;
            }
            case uim_PATCH_OP_DETACH_COMPONENT: {
                uim_Result own;
                tbn = batch_lookup(bnodes, &bnode_count, UIM_EDIT_MAX_NODES * 2u,
                                   removed_keys, removed_count, session, op->node_id);
                if (tbn < 0)
                    ACK_REJECT_NOW(uim_EDIT_ERR_INVALID_TARGET,
                                   "detach: target node not found");
                entry = bnodes[tbn].entry;
                own = check_instance_ownership(entry, op->instance_id, false);
                if (own != uim_OK)
                    ACK_REJECT_NOW(uim_EDIT_ERR_INVALID_TARGET,
                                   "detach: instance does not belong to node");
                break;
            }
            case uim_PATCH_OP_SET_COMPONENT_PROPERTY: {
                uim_Result pr;
                uim_Result own;
                uim_ComponentTypeId planned_type;
                size_t ai;
                tbn = batch_lookup(bnodes, &bnode_count, UIM_EDIT_MAX_NODES * 2u,
                                   removed_keys, removed_count, session, op->node_id);
                entry = tbn >= 0 ? bnodes[tbn].entry : NULL;
                if (op->property_id == 0u || tbn < 0)
                    ACK_REJECT_NOW(uim_EDIT_ERR_INVALID_TARGET,
                                   "set property: unknown target node");
                own = check_instance_ownership(entry, op->instance_id, pending_attach);
                if (own != uim_OK)
                    ACK_REJECT_NOW(uim_EDIT_ERR_INVALID_TARGET,
                                   "set property: instance does not belong to node");
                if (pending_attach) {
                    ai = attach_idx_for_node(envelope, attach_idx, attach_node_count, op->node_id);
                    planned_type = ai != (size_t)-1 ? envelope->operations[ai].component_id : 0u;
                    pr = validate_staged_property(session, NULL, planned_type, op,
                                                  staged, UIM_EDIT_MAX_NODES);
                } else {
                    pr = validate_staged_property(session, entry, 0u, op,
                                                  staged, UIM_EDIT_MAX_NODES);
                }
                if (pr != uim_OK)
                    ACK_REJECT_NOW(pr == uim_ERR_NOT_FOUND ? uim_EDIT_ERR_INVALID_TARGET
                                                           : uim_EDIT_ERR_VALIDATION_FAILED,
                                   "set property: unknown instance/property, type mismatch, or out of range");
                break;
            }
            case uim_PATCH_OP_CLEAR_COMPONENT_PROPERTY: {
                uim_Result own;
                tbn = batch_lookup(bnodes, &bnode_count, UIM_EDIT_MAX_NODES * 2u,
                                   removed_keys, removed_count, session, op->node_id);
                entry = tbn >= 0 ? bnodes[tbn].entry : NULL;
                if (op->property_id == 0u || tbn < 0)
                    ACK_REJECT_NOW(uim_EDIT_ERR_INVALID_TARGET,
                                   "clear property: unknown target node");
                own = check_instance_ownership(entry, op->instance_id, pending_attach);
                if (own != uim_OK)
                    ACK_REJECT_NOW(uim_EDIT_ERR_INVALID_TARGET,
                                   "clear property: instance does not belong to node");
                break;
            }
            default:
                ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED, "unknown op type");
        }
        if (op->op != uim_PATCH_OP_GESTURE_PREVIEW_OVERRIDE) formal_count++;
    }

    if (validate_only) {
        ack.status = uim_ACK_ACCEPTED;
        ack.accepted_revision = session->layout_revision;
        *out_ack = ack;
        return uim_OK;
    }

    /* ---------- Gesture-only envelope: preview geometry, no formal revision. ---- */
    if (formal_count == 0u) {
        uim_NodeId seen[UIM_EDIT_MAX_NODES];
        size_t seen_count = 0u;
        preview_count_snap = session->preview_count;
        memcpy(previews_snap, session->previews, sizeof(previews_snap));
        ack.preview = true;
        for (i = 0u; i < envelope->operation_count; ++i) {
            const uim_PatchOp *op = &envelope->operations[i];
            UIM_InstanceEntry *entry = internal_instance_find_mut(session, op->node_id);
            uim_Result pr = preview_upsert(session, envelope->gesture_id, op);
            if (pr != uim_OK) {
                session->preview_count = preview_count_snap;
                memcpy(session->previews, previews_snap, sizeof(previews_snap));
                ACK_REJECT_NOW(uim_EDIT_ERR_VALIDATION_FAILED, "preview table full");
            }
            if (entry == NULL) continue;
            if (node_mgr_seen(seen, seen_count, entry->node_id_mgr)) continue;
            if (seen_count >= UIM_EDIT_MAX_NODES) continue;
            seen[seen_count++] = entry->node_id_mgr;
            if (ack.canonical_count < UIM_EDIT_MAX_OPS) {
                fill_canonical(session, entry, &op->rect, &ack.canonical[ack.canonical_count]);
                ack.canonical_count++;
            }
            if (ack.bounds_count < UIM_EDIT_MAX_BOUNDS) {
                internal_fill_bounds_record(session, entry, &ack.bounds[ack.bounds_count]);
                ack.bounds[ack.bounds_count].rect = op->rect;
                ack.bounds_count++;
            }
        }
        ack.status = uim_ACK_ACCEPTED;
        ack.accepted_revision = session->layout_revision;
        ack.selection = session->selection;
        *out_ack = ack;
        return uim_OK;
    }

    /* ---------- Snapshot: manager collections + authoritative session state. ----
     * Captured before the first Pass2 write so any post-mutation failure can
     * restore everything (instances, selection, active page, revision, preview
     * table) field by field. */
    inst_count_snap = session->instance_count;
    for (i = 0u; i < inst_count_snap; ++i) inst_snap[i] = session->instances[i];
    sel_snap = session->selection;
    active_page_snap = session->active_page;
    rev_snap = session->layout_revision;
    preview_count_snap = session->preview_count;
    memcpy(previews_snap, session->previews, sizeof(previews_snap));
    if (uim_manager_snapshot(session->manager, &msnap) != uim_OK) {
        ack.status = uim_ACK_REJECTED;
        ack.error_code = uim_EDIT_ERR_TRANSIENT;
        internal_copy_str(ack.diagnostic, sizeof(ack.diagnostic), "snapshot allocation failed");
        *out_ack = ack;
        return uim_OK;
    }

    /* ---------- Pass 2: apply each op, re-resolving every target fresh. --------
     * Pre-cached entry pointers are never trusted across structural changes:
     * every op resolves its target from the current session/table state. Each
     * successful branch records explicitly whether it actually changed state. */
    for (i = 0u; i < envelope->operation_count; ++i) {
        const uim_PatchOp *op = &envelope->operations[i];
        bool changed_i = false;
        UIM_InstanceEntry *entry = internal_instance_find_mut(session, op->node_id);
        uim_NodeId mgr = entry != NULL ? entry->node_id_mgr : uim_NODE_INVALID;

        switch (op->op) {
            case uim_PATCH_OP_SET_CONSTRAINT: {
                uim_NodeInfo bi, ai;
                if (entry == NULL)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_INVALID_TARGET,
                                        "set constraint: target missing");
                if (uim_node_get(session->manager, mgr, &bi) != uim_OK)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_INVALID_TARGET,
                                        "set constraint: target missing");
                if (uim_node_set_layout_constraints(session->manager, mgr,
                                                    op->constraints) != uim_OK)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_VALIDATION_FAILED,
                                        "set constraint: manager rejected write");
                if (uim_node_get(session->manager, mgr, &ai) != uim_OK)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_INVALID_TARGET,
                                        "set constraint: target missing");
                entry->constraints = ai.layout;
                changed_i = !constraints_equal(&bi.layout, &ai.layout);
                touch_page(ai.page_id, touched_pages, &touched_page_count);
                break;
            }
            case uim_PATCH_OP_SET_STYLE_TOKEN: {
                uim_NodeInfo ai;
                char before_token[UIM_NODE_STRING_CAP + 1u];
                if (entry == NULL)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_INVALID_TARGET,
                                        "set style token: target missing");
                if (uim_node_get(session->manager, mgr, &ai) != uim_OK)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_INVALID_TARGET,
                                        "set style token: target missing");
                /* The borrowed string view dies with the setter call: copy it. */
                internal_copy_str(before_token, sizeof(before_token),
                                  ai.style_token != NULL ? ai.style_token : "");
                if (uim_node_set_style_token(session->manager, mgr, op->style_token) != uim_OK)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_VALIDATION_FAILED,
                                        "set style token: manager rejected write");
                if (uim_node_get(session->manager, mgr, &ai) != uim_OK)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_INVALID_TARGET,
                                        "set style token: target missing");
                changed_i = !node_str_equal(before_token, ai.style_token);
                internal_copy_str(entry->style_token, sizeof(entry->style_token),
                                  ai.style_token != NULL ? ai.style_token : "");
                break;
            }
            case uim_PATCH_OP_SET_VISIBILITY: {
                uim_NodeInfo bi, ai;
                if (entry == NULL || uim_node_get(session->manager, mgr, &bi) != uim_OK)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_INVALID_TARGET,
                                        "set visibility: target missing");
                if (uim_node_set_visible(session->manager, mgr, op->visible) != uim_OK ||
                    uim_node_set_enabled(session->manager, mgr, op->enabled) != uim_OK)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_VALIDATION_FAILED,
                                        "set visibility: manager rejected write");
                if (uim_node_get(session->manager, mgr, &ai) != uim_OK)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_INVALID_TARGET,
                                        "set visibility: target missing");
                changed_i = bi.visible != ai.visible || bi.enabled != ai.enabled;
                entry->visible = ai.visible;
                entry->enabled = ai.enabled;
                break;
            }
            case uim_PATCH_OP_SET_LOCKED: {
                uim_NodeInfo bi, ai;
                if (entry == NULL || uim_node_get(session->manager, mgr, &bi) != uim_OK)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_INVALID_TARGET,
                                        "set locked: target missing");
                if (uim_node_set_locked(session->manager, mgr, op->locked) != uim_OK ||
                    uim_node_get(session->manager, mgr, &ai) != uim_OK)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_VALIDATION_FAILED,
                                        "set locked: manager rejected write");
                changed_i = bi.locked != ai.locked;
                entry->locked = ai.locked;
                break;
            }
            case uim_PATCH_OP_REORDER: {
                uim_NodeInfo bi, ai;
                if (entry == NULL || uim_node_get(session->manager, mgr, &bi) != uim_OK)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_INVALID_TARGET, "reorder: target missing");
                if (uim_node_set_z_order(session->manager, mgr, op->z_order) != uim_OK ||
                    uim_node_set_child_order(session->manager, mgr, op->child_order) != uim_OK)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_VALIDATION_FAILED,
                                        "reorder: manager rejected write");
                if (uim_node_get(session->manager, mgr, &ai) != uim_OK)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_INVALID_TARGET, "reorder: target missing");
                changed_i = bi.z_order != ai.z_order || bi.child_order != ai.child_order;
                entry->z_order = ai.z_order;
                entry->child_order = ai.child_order;
                break;
            }
            case uim_PATCH_OP_REBIND_ACTION: {
                uim_NodeInfo ai;
                char before_binding[UIM_NODE_STRING_CAP + 1u];
                if (entry == NULL)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_INVALID_TARGET,
                                        "rebind action: target missing");
                if (uim_node_get(session->manager, mgr, &ai) != uim_OK)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_INVALID_TARGET,
                                        "rebind action: target missing");
                /* The borrowed string view dies with the setter call: copy it. */
                internal_copy_str(before_binding, sizeof(before_binding),
                                  ai.action_binding != NULL ? ai.action_binding : "");
                if (uim_node_set_action_binding(session->manager, mgr,
                                                op->action_binding) != uim_OK)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_VALIDATION_FAILED,
                                        "rebind action: manager rejected write");
                if (uim_node_get(session->manager, mgr, &ai) != uim_OK)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_INVALID_TARGET,
                                        "rebind action: target missing");
                changed_i = !node_str_equal(before_binding, ai.action_binding);
                internal_copy_str(entry->action_binding, sizeof(entry->action_binding),
                                  ai.action_binding != NULL ? ai.action_binding : "");
                break;
            }
            case uim_PATCH_OP_ADD_NODE: {
                uim_PageId page = uim_PAGE_INVALID;
                uim_NodeDesc desc;
                uim_NodeId new_id = uim_NODE_INVALID;
                uim_Result nr;
                const char *pk = NULL;
                bool batch_decl_page = declared_page_has(envelope, declared_page_idx,
                                                        declared_page_count, op->new_page_id);
                if (!resolve_batch_page(session, envelope, declared_page_idx, declared_page_count,
                                        batch_page_id, op->new_page_id, &page) ||
                    (!batch_decl_page && page == uim_PAGE_INVALID))
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_VALIDATION_FAILED,
                                        "add node: page not found in apply");
                memset(&desc, 0, sizeof(desc));
                desc.stable_key = op->node_id;
                desc.page_id = page;
                desc.component_id = op->component_id;
                desc.local_rect = op->rect;
                desc.layout = op->constraints;
                desc.action_id = op->action_id;
                desc.component_config = op->component_config_size != 0u
                    ? op->component_config : NULL;
                desc.component_config_size = op->component_config_size;
                desc.style_token = op->style_token[0] != '\0' ? op->style_token : NULL;
                desc.action_binding = op->action_binding[0] != '\0' ? op->action_binding : NULL;
                desc.binding_id = op->binding_id;
                desc.visible = op->visible;
                desc.enabled = op->enabled;
                desc.z_order = op->z_order;
                desc.child_order = op->child_order;
                desc.locked = op->locked;
                if (op->parent_id[0] != '\0') {
                    UIM_InstanceEntry *parent =
                        internal_instance_find_mut(session, op->parent_id);
                    if (parent == NULL)
                        ACK_ROLLBACK_REJECT(uim_EDIT_ERR_INVALID_TARGET,
                                            "add node: parent missing in apply");
                    desc.parent_id = parent->node_id_mgr;
                }
                nr = uim_node_create(session->manager, &desc, &new_id);
                if (nr != uim_OK)
                    ACK_ROLLBACK_REJECT(nr == uim_ERR_NOMEM ? uim_EDIT_ERR_TRANSIENT
                                                            : uim_EDIT_ERR_VALIDATION_FAILED,
                                        "add node: node create failed");
                if (op->component_config_size != 0u) {
                    if (uim_node_set_component_config(session->manager, new_id,
                                                      op->component_config,
                                                      op->component_config_size) != uim_OK)
                        ACK_ROLLBACK_REJECT(uim_EDIT_ERR_TRANSIENT,
                                            "add node: component config failed");
                }
                if (uim_page_get_key(session->manager, page, &pk) != uim_OK || pk == NULL)
                    pk = op->new_page_id;
                entry = instance_add(session, op->node_id, pk == NULL ? "" : pk,
                                     op->component_id, new_id);
                if (entry == NULL)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_VALIDATION_FAILED,
                                        "add node: instance table full");
                entry->visible = op->visible;
                entry->enabled = op->enabled;
                entry->locked = op->locked;
                entry->z_order = op->z_order;
                entry->child_order = op->child_order;
                entry->rect = op->rect;
                entry->clip = op->rect;
                entry->constraints = op->constraints;
                internal_copy_str(entry->style_token, sizeof(entry->style_token),
                                  op->style_token);
                internal_copy_str(entry->action_binding, sizeof(entry->action_binding),
                                  op->action_binding);
                changed_i = true;
                touch_page(page, touched_pages, &touched_page_count);
                break;
            }
            case uim_PATCH_OP_REMOVE_NODE: {
                char subtree[UIM_EDIT_MAX_NODES][UIM_EDIT_ID_CAP];
                size_t subtree_count = 0u, k;
                if (entry == NULL)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_INVALID_TARGET,
                                        "remove node: target missing");
                collect_subtree_keys(session->manager, mgr, subtree, &subtree_count,
                                     UIM_EDIT_MAX_NODES);
                if (uim_node_destroy(session->manager, mgr) != uim_OK)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_INVALID_TARGET, "remove node: destroy failed");
                for (k = 0u; k < subtree_count; ++k) {
                    selection_remove_node(session, subtree[k]);
                    preview_remove_node(session, subtree[k]);
                    instance_remove(session, subtree[k]);
                }
                entry = NULL;
                changed_i = true;
                break;
            }
            case uim_PATCH_OP_REPARENT: {
                uim_NodeInfo bi, ai;
                uim_NodeId parent_id = uim_NODE_INVALID;
                if (entry == NULL || uim_node_get(session->manager, mgr, &bi) != uim_OK)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_INVALID_TARGET,
                                        "reparent: target missing");
                if (op->parent_id[0] != '\0') {
                    UIM_InstanceEntry *parent =
                        internal_instance_find_mut(session, op->parent_id);
                    if (parent == NULL)
                        ACK_ROLLBACK_REJECT(uim_EDIT_ERR_INVALID_TARGET,
                                            "reparent: parent missing in apply");
                    parent_id = parent->node_id_mgr;
                }
                if (uim_node_set_parent(session->manager, mgr, parent_id) != uim_OK)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_VALIDATION_FAILED,
                                        "reparent: set parent failed");
                if (uim_node_get(session->manager, mgr, &ai) != uim_OK)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_INVALID_TARGET,
                                        "reparent: target missing");
                changed_i = bi.parent_id != ai.parent_id;
                touch_page(ai.page_id, touched_pages, &touched_page_count);
                break;
            }
            case uim_PATCH_OP_SET_RECT: {
                uim_NodeInfo bi, ai;
                if (entry == NULL || uim_node_get(session->manager, mgr, &bi) != uim_OK)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_INVALID_TARGET, "set rect: target missing");
                if (uim_node_set_rect(session->manager, mgr, op->rect) != uim_OK)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_VALIDATION_FAILED,
                                        "set rect: manager rejected write");
                if (uim_node_get(session->manager, mgr, &ai) != uim_OK)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_INVALID_TARGET, "set rect: target missing");
                entry->rect = ai.local_rect;
                entry->clip = ai.local_rect;
                changed_i = !rect_equal(&bi.local_rect, &ai.local_rect);
                touch_page(ai.page_id, touched_pages, &touched_page_count);
                break;
            }
            case uim_PATCH_OP_ATTACH_COMPONENT: {
                uim_ComponentInstanceId inst = uim_COMPONENT_INSTANCE_INVALID;
                if (entry == NULL)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_INVALID_TARGET,
                                        "attach: target missing");
                if (uim_component_instance_attach(session->manager, mgr, op->component_id, 1u,
                                                  &inst) != uim_OK)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_VALIDATION_FAILED,
                                        "attach component failed");
                entry->instance_id = inst;
                (void)snprintf(entry->component_type, sizeof(entry->component_type),
                               "0x%08x", (unsigned)op->component_id);
                entry->last_property_id = 0u;
                entry->last_value = (uim_Value){0};
                entry->last_value_text[0] = '\0';
                changed_i = true;
                break;
            }
            case uim_PATCH_OP_DETACH_COMPONENT: {
                uim_ComponentInstanceId inst = op->instance_id;
                size_t n = 0u, k;
                if (entry == NULL)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_INVALID_TARGET,
                                        "detach: target missing");
                if (inst == uim_COMPONENT_INSTANCE_INVALID) {
                    if (uim_node_component_count(session->manager, mgr, &n) != uim_OK)
                        ACK_ROLLBACK_REJECT(uim_EDIT_ERR_INVALID_TARGET,
                                            "detach: target missing");
                    for (k = 0u; k < n; ++k) {
                        uim_ComponentInstanceInfo info;
                        if (uim_node_component_get_at(session->manager, mgr, k, &info) == uim_OK &&
                            info.type_id == op->component_id) {
                            inst = info.instance_id;
                            break;
                        }
                    }
                }
                if (inst != uim_COMPONENT_INSTANCE_INVALID) {
                    uim_Result dr = uim_component_instance_detach(session->manager, inst);
                    if (dr == uim_OK) {
                        changed_i = true;
                    } else if (dr != uim_ERR_NOT_FOUND) {
                        ACK_ROLLBACK_REJECT(uim_EDIT_ERR_VALIDATION_FAILED,
                                            "detach component failed");
                    }
                }
                if (changed_i && entry->instance_id == inst) {
                    entry->instance_id = uim_COMPONENT_INSTANCE_INVALID;
                    entry->last_property_id = 0u;
                    entry->last_value = (uim_Value){0};
                    entry->last_value_text[0] = '\0';
                }
                break;
            }
            case uim_PATCH_OP_SET_COMPONENT_PROPERTY: {
                uim_Value val = op->value;
                uim_Value before_val;
                bool had_before = false;
                uim_Result pr;
                uim_ComponentInstanceId inst = op->instance_id;
                if (entry == NULL)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_INVALID_TARGET,
                                        "set property: target missing");
                if (inst == uim_COMPONENT_INSTANCE_INVALID) inst = entry->instance_id;
                if (val.type == uim_VALUE_STRING) {
                    val.as.string.data = op->value_text;
                    val.as.string.size = strlen(op->value_text);
                }
                had_before = uim_component_instance_get_property(session->manager, inst,
                                                                 op->property_id,
                                                                 &before_val) == uim_OK;
                pr = uim_component_instance_set_property(session->manager, inst,
                                                         op->property_id, val);
                if (pr != uim_OK)
                    ACK_ROLLBACK_REJECT(pr == uim_ERR_NOMEM ? uim_EDIT_ERR_TRANSIENT
                                                            : uim_EDIT_ERR_VALIDATION_FAILED,
                                        "set property: manager rejected write");
                changed_i = !(had_before && value_equal_semantic(before_val, val));
                entry->last_property_id = op->property_id;
                entry->last_value = val;
                if (val.type == uim_VALUE_STRING) {
                    internal_copy_str(entry->last_value_text, sizeof(entry->last_value_text),
                                      op->value_text);
                    entry->last_value.as.string.data = entry->last_value_text;
                }
                break;
            }
            case uim_PATCH_OP_CLEAR_COMPONENT_PROPERTY: {
                uim_ComponentInstanceId inst = op->instance_id;
                uim_Result pr;
                if (entry == NULL)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_INVALID_TARGET,
                                        "clear property: target missing");
                if (inst == uim_COMPONENT_INSTANCE_INVALID) inst = entry->instance_id;
                pr = uim_component_instance_clear_property(session->manager, inst,
                                                           op->property_id);
                if (pr == uim_OK) {
                    changed_i = true;
                } else if (pr == uim_ERR_NOT_FOUND) {
                    changed_i = false; /* nothing to clear: true no-op */
                } else {
                    ACK_ROLLBACK_REJECT(pr == uim_ERR_NOMEM ? uim_EDIT_ERR_TRANSIENT
                                                            : uim_EDIT_ERR_VALIDATION_FAILED,
                                        "clear property: manager rejected");
                }
                if (changed_i) {
                    entry->last_property_id = 0u;
                    entry->last_value = (uim_Value){0};
                    entry->last_value_text[0] = '\0';
                }
                break;
            }
            case uim_PATCH_OP_SET_STABLE_KEY: {
                if (entry == NULL)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_INVALID_TARGET,
                                        "set stable key: target missing");
                changed_i = !internal_str_eq(entry->node_id, op->stable_key);
                if (changed_i) {
                    uim_Result sr = uim_node_set_stable_key(session->manager, mgr, op->stable_key);
                    if (sr != uim_OK)
                        ACK_ROLLBACK_REJECT(sr == uim_ERR_NOMEM ? uim_EDIT_ERR_TRANSIENT
                                                                : uim_EDIT_ERR_VALIDATION_FAILED,
                                            "set stable key: duplicate or invalid key");
                    internal_copy_str(entry->node_id, sizeof(entry->node_id), op->stable_key);
                }
                break;
            }
            case uim_PATCH_OP_SET_PAGE_NAME: {
                uim_PageId pg = uim_PAGE_INVALID;
                const char *before = NULL, *after = NULL;
                char before_copy[UIM_PAGE_NAME_CAP];
                before_copy[0] = '\0';
                if (uim_page_find(session->manager, op->node_id, &pg) != uim_OK ||
                    pg == uim_PAGE_INVALID)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_INVALID_TARGET,
                                        "set page name: page not found");
                if (uim_page_get_name(session->manager, pg, &before) == uim_OK && before)
                    internal_copy_str(before_copy, sizeof(before_copy), before);
                if (uim_page_set_name(session->manager, pg, op->page_name) != uim_OK ||
                    uim_page_get_name(session->manager, pg, &after) != uim_OK || after == NULL)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_VALIDATION_FAILED,
                                        "set page name: manager rejected write");
                changed_i = !node_str_equal(before_copy, after);
                break;
            }
            case uim_PATCH_OP_ADD_PAGE: {
                uim_PageId page = uim_PAGE_INVALID;
                size_t k;
                if (uim_page_create(session->manager, op->page_name, &page) != uim_OK)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_VALIDATION_FAILED, "add page failed");
                for (k = 0u; k < declared_page_count; ++k)
                    if (internal_str_eq(envelope->operations[declared_page_idx[k]].page_name,
                                        op->page_name))
                        batch_page_id[k] = page;
                ack.created_page = page;
                changed_i = true;
                break;
            }
            case uim_PATCH_OP_REMOVE_PAGE: {
                size_t page_count = 0u, n = 0u, k, j;
                uim_PageId page = uim_PAGE_INVALID;
                char keys[UIM_EDIT_MAX_NODES][UIM_EDIT_ID_CAP];
                size_t key_count = 0u;
                uim_NodeId ids[UIM_EDIT_MAX_NODES];
                size_t id_count = 0u;
                if (uim_page_count(session->manager, &page_count) != uim_OK ||
                    page_count <= 1u)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_VALIDATION_FAILED,
                                        "last page protected");
                if (uim_page_find(session->manager, op->node_id, &page) != uim_OK ||
                    page == uim_PAGE_INVALID)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_INVALID_TARGET,
                                        "remove page: page not found");
                if (uim_page_get_node_count(session->manager, page, &n) == uim_OK) {
                    for (k = 0u; k < n; ++k) {
                        uim_NodeInfo info;
                        if (uim_page_get_node_at(session->manager, page, k, &info) != uim_OK)
                            continue;
                        if (info.stable_key != NULL && key_count < UIM_EDIT_MAX_NODES)
                            internal_copy_str(keys[key_count++], UIM_EDIT_ID_CAP,
                                              info.stable_key);
                        if (id_count < UIM_EDIT_MAX_NODES) ids[id_count++] = info.id;
                    }
                }
                if (uim_page_destroy(session->manager, page) != uim_OK)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_INVALID_TARGET,
                                        "remove page: destroy failed");
                for (k = 0u; k < key_count; ++k) {
                    selection_remove_node(session, keys[k]);
                    preview_remove_node(session, keys[k]);
                }
                j = 0u;
                while (j < session->instance_count) {
                    bool on_page = false;
                    for (k = 0u; k < id_count; ++k)
                        if (session->instances[j].node_id_mgr == ids[k]) { on_page = true; break; }
                    if (!on_page && internal_str_eq(session->instances[j].page_id, op->node_id))
                        on_page = true;
                    if (on_page) {
                        session->instance_count--;
                        session->instances[j] = session->instances[session->instance_count];
                        memset(&session->instances[session->instance_count], 0,
                               sizeof(session->instances[session->instance_count]));
                        continue;
                    }
                    j++;
                }
                changed_i = true;
                break;
            }
            case uim_PATCH_OP_GESTURE_PREVIEW_OVERRIDE: {
                uim_Result pr = preview_upsert(session, envelope->gesture_id, op);
                if (pr != uim_OK)
                    ACK_ROLLBACK_REJECT(uim_EDIT_ERR_VALIDATION_FAILED, "preview table full");
                changed_i = false; /* temporary preview override: not a formal change */
                break;
            }
            default:
                break;
        }

        if (op->op == uim_PATCH_OP_REMOVE_NODE || op->op == uim_PATCH_OP_REMOVE_PAGE) {
            op_has_node[i] = false;
        } else if (entry != NULL) {
            op_node[i] = entry->node_id_mgr;
            op_has_node[i] = true;
        }
        if (changed_i) any_changed = true;
    }

    /* Anchored layout resolution for every touched page; failure rolls back. */
    {
        uim_Result rr = resolve_touched_pages(session, touched_pages, touched_page_count);
        if (rr != uim_OK)
            ACK_ROLLBACK_REJECT(rr == uim_ERR_NOMEM ? uim_EDIT_ERR_TRANSIENT
                                                    : uim_EDIT_ERR_VALIDATION_FAILED,
                                "layout resolve failed");
    }

    /* Bounds generation: exactly one bump per node whose geometry (rect, clip
     * or constraints) actually changed in this envelope, never a second bump
     * for the same node. */
    for (i = 0u; i < session->instance_count; ++i) {
        UIM_InstanceEntry *e = &session->instances[i];
        const UIM_InstanceEntry *old = NULL;
        size_t k;
        for (k = 0u; k < inst_count_snap; ++k) {
            if (inst_snap[k].node_id_mgr == e->node_id_mgr &&
                inst_snap[k].handle.generation == e->handle.generation) {
                old = &inst_snap[k];
                break;
            }
        }
        if (old == NULL) continue; /* new node keeps its initial generation */
        {
            bool geom_changed = !rect_equal(&old->rect, &e->rect) ||
                                !rect_equal(&old->clip, &e->clip) ||
                                !constraints_equal(&old->constraints, &e->constraints);
            e->bounds_generation = old->bounds_generation + (geom_changed ? 1u : 0u);
        }
    }

    if (!any_changed) {
        /* No-op accepted without a revision bump. Canonical values are emitted
         * once per unique target node. */
        uim_NodeId seen[UIM_EDIT_MAX_NODES];
        size_t seen_count = 0u;
        ack.status = uim_ACK_ACCEPTED;
        ack.noop = true;
        ack.accepted_revision = session->layout_revision;
        for (i = 0u; i < envelope->operation_count; ++i) {
            UIM_InstanceEntry *e;
            if (!op_has_node[i]) continue;
            if (node_mgr_seen(seen, seen_count, op_node[i])) continue;
            e = inst_find_by_mgr(session, op_node[i]);
            if (e == NULL) continue;
            if (seen_count < UIM_EDIT_MAX_NODES) seen[seen_count++] = op_node[i];
            if (ack.canonical_count < UIM_EDIT_MAX_OPS) {
                fill_canonical(session, e, NULL, &ack.canonical[ack.canonical_count]);
                ack.canonical_count++;
            }
        }
        ack.selection = session->selection;
        uim_manager_snapshot_free(msnap);
        msnap = NULL;
        if (out_changed != NULL) *out_changed = false;
        *out_ack = ack;
        return uim_OK;
    }

    /* Effective change: single revision advance (deferred in frame-batch mode),
     * canonical/bounds emitted once per unique target node with the hard
     * UIM_EDIT_MAX_BOUNDS capacity bound. */
    if (!defer_commit) session->layout_revision++;
    {
        uim_NodeId seen[UIM_EDIT_MAX_NODES];
        size_t seen_count = 0u;
        for (i = 0u; i < envelope->operation_count; ++i) {
            UIM_InstanceEntry *e;
            if (!op_has_node[i]) continue;
            if (node_mgr_seen(seen, seen_count, op_node[i])) continue;
            e = inst_find_by_mgr(session, op_node[i]);
            if (e == NULL) continue;
            if (seen_count < UIM_EDIT_MAX_NODES) seen[seen_count++] = op_node[i];
            if (ack.canonical_count < UIM_EDIT_MAX_OPS) {
                fill_canonical(session, e, NULL, &ack.canonical[ack.canonical_count]);
                ack.canonical_count++;
            }
            if (ack.bounds_count < UIM_EDIT_MAX_BOUNDS) {
                internal_fill_bounds_record(session, e, &ack.bounds[ack.bounds_count]);
                ack.bounds_count++;
            }
        }
    }
    ack.status = uim_ACK_ACCEPTED;
    ack.accepted_revision = session->layout_revision;
    ack.selection = session->selection;
    if (record_dedup) dedup_store(session, &ack);
    uim_manager_snapshot_free(msnap);
    msnap = NULL;
    if (out_changed != NULL) *out_changed = true;
    *out_ack = ack;
    return uim_OK;

#undef ACK_REJECT_NOW
#undef ACK_ROLLBACK_REJECT
#undef ack
#undef op_has_node
#undef op_node
#undef bnodes
#undef declared_page_idx
#undef batch_page_id
#undef attach_idx
#undef removed_keys
#undef removed_pages
#undef staged
#undef touched_pages
#undef preview_new
#undef inst_snap
#undef previews_snap
}

uim_Result uim_edit_apply_patch(struct UIM_RuntimeSession *session,
                               const uim_PatchEnvelope *envelope, uim_Ack *out_ack) {
    return apply_envelope(session, envelope, out_ack, true, false, false, NULL);
}


uim_Result uim_edit_query_command(const struct UIM_RuntimeSession *session,
                                  uint64_t command_id, uim_Ack *out_ack) {
    const UIM_DedupEntry *stored;
    if (session == NULL || out_ack == NULL) return uim_ERR_ARGUMENT;
    stored = dedup_find((UIM_RuntimeSession *)session, command_id);
    if (stored == NULL) return uim_ERR_NOT_FOUND;
    *out_ack = stored->stored_ack;
    return uim_OK;
}

uim_Result uim_edit_cancel_gesture(struct UIM_RuntimeSession *session, uint64_t gesture_id) {
    bool had_preview;
    bool was_active;
    if (session == NULL) return uim_ERR_ARGUMENT;
    was_active = session->gesture_active && session->active_gesture == gesture_id;
    had_preview = preview_has_gesture(session, gesture_id);
    /* Drop every preview of this gesture and reclaim the table slots. */
    preview_remove_gesture(session, gesture_id);
    if (!had_preview && !was_active) return uim_ERR_NOT_FOUND;
    if (was_active) {
        session->gesture_active = false;
        session->active_gesture = 0u;
        session->pointer_captured = false;
        session->pointer_capture_gesture = 0u;
    }
    return uim_OK;
}

/* ---------- Gesture transaction / cancel triggers -------- */

static void cancel_all_gestures(UIM_RuntimeSession *session) {
    internal_cancel_all_gestures(session);
}

uim_Result uim_edit_gesture_begin(struct UIM_RuntimeSession *session, uint64_t gesture_id,
                                  uint64_t base_revision, const char *lock_token,
                                  uim_Ack *out_ack) {
    uim_Ack ack;
    if (session == NULL || out_ack == NULL) return uim_ERR_ARGUMENT;
    ack_init(&ack, 0u, gesture_id, session->session_id);
    if (session->shutdown) { *out_ack = ack; return uim_ERR_STATE; }
    if (!internal_lock_valid(session) || !internal_str_eq(lock_token, session->lock_token)) {
        ack.error_code = uim_EDIT_ERR_LOCK_EXPIRED;
        internal_copy_str(ack.diagnostic, sizeof(ack.diagnostic), "begin: lock invalid");
        *out_ack = ack; return uim_OK;
    }
    /* An active gesture must be committed or cancelled before a new one starts;
     * refuse explicitly instead of silently replacing it. */
    if (session->gesture_active) {
        ack.status = uim_ACK_REJECTED;
        ack.error_code = uim_EDIT_ERR_VALIDATION_FAILED;
        internal_copy_str(ack.diagnostic, sizeof(ack.diagnostic),
                          "begin: another gesture is already active");
        *out_ack = ack; return uim_OK;
    }
    if (base_revision != session->layout_revision) {
        ack.status = uim_ACK_CONFLICT;
        ack.accepted_revision = session->layout_revision;
        ack.error_code = uim_EDIT_ERR_REVISION_CONFLICT;
        internal_copy_str(ack.diagnostic, sizeof(ack.diagnostic), "begin: base revision conflict");
        *out_ack = ack; return uim_OK;
    }
    session->gesture_active = true;
    session->active_gesture = gesture_id;
    session->gesture_baseline_revision = session->layout_revision;
    ack.status = uim_ACK_ACCEPTED;
    ack.accepted_revision = session->layout_revision;
    *out_ack = ack;
    return uim_OK;
}

uim_Result uim_edit_gesture_commit(struct UIM_RuntimeSession *session, uint64_t gesture_id,
                                    const uim_PatchEnvelope *formal, uim_Ack *out_ack) {
    uim_Result r;
    if (session == NULL || formal == NULL || out_ack == NULL) return uim_ERR_ARGUMENT;
    if (session->shutdown) return uim_ERR_STATE;
    if (!session->gesture_active || session->active_gesture != gesture_id) {
        ack_init(out_ack, formal->command_id, gesture_id, session->session_id);
        out_ack->status = uim_ACK_REJECTED;
        out_ack->error_code = uim_EDIT_ERR_INVALID_TARGET;
        internal_copy_str(out_ack->diagnostic, sizeof(out_ack->diagnostic), "no active gesture");
        return uim_OK;
    }
    r = apply_envelope(session, formal, out_ack, true, false, false, NULL);
    if (r == uim_OK && out_ack->status == uim_ACK_ACCEPTED) {
        session->gesture_active = false;
        session->active_gesture = 0u;
        /* Commit ends the gesture: its temporary previews are dropped and the
         * table slots are reclaimed. */
        preview_remove_gesture(session, gesture_id);
    }
    return r;
}

uim_Result uim_edit_gesture_cancel_all(struct UIM_RuntimeSession *session, const char *reason) {
    if (session == NULL) return uim_ERR_ARGUMENT;
    (void)reason;
    cancel_all_gestures(session);
    return uim_OK;
}

uim_Result uim_edit_on_focus_lost(struct UIM_RuntimeSession *session) {
    if (session == NULL) return uim_ERR_ARGUMENT;
    cancel_all_gestures(session);
    return uim_OK;
}

uim_Result uim_edit_on_pointer_capture_lost(struct UIM_RuntimeSession *session) {
    if (session == NULL) return uim_ERR_ARGUMENT;
    cancel_all_gestures(session);
    return uim_OK;
}

/* ---------- Late-回执 reconciliation -------- */

bool uim_edit_bounds_is_current(const struct UIM_RuntimeSession *session,
                                const uim_BoundsRecord *bounds) {
    const UIM_RuntimeSession *s = session;
    const UIM_InstanceEntry *entry;
    if (s == NULL || bounds == NULL) return false;
    if (bounds->session_id != s->session_id) return false;
    if (!internal_str_eq(bounds->document_id, s->document_id)) return false;
    if (bounds->layout_revision != s->layout_revision) return false;
    entry = internal_instance_find(s, bounds->node_id);
    if (entry == NULL) return false;
    if (entry->handle.generation != bounds->handle.generation) return false;
    if (entry->bounds_generation != bounds->bounds_generation) return false;
    return true;
}

bool uim_edit_selection_is_current(const struct UIM_RuntimeSession *session,
                                   const uim_SelectionSnapshot *selection) {
    const UIM_RuntimeSession *s = session;
    if (s == NULL || selection == NULL) return false;
    if (selection->selection_revision != s->selection.selection_revision) return false;
    if (!internal_str_eq(selection->page_id, s->selection.page_id)) return false;
    return true;
}

/* ---------- Frame-boundary pending batch -------- */

uim_Result uim_runtime_session_submit_patch(UIM_RuntimeSession *session,
                                            const uim_PatchEnvelope *envelope, uim_Ack *out_ack) {
    if (session == NULL || envelope == NULL || out_ack == NULL) return uim_ERR_ARGUMENT;
    if (session->shutdown) return uim_ERR_STATE;
    if (session->pending_count >= UIM_EDIT_MAX_PENDING) return uim_ERR_NOMEM;
    session->pending[session->pending_count] = *envelope;
    ack_init(out_ack, envelope->command_id, envelope->gesture_id, session->session_id);
    out_ack->status = uim_ACK_ACCEPTED;
    out_ack->accepted_revision = session->layout_revision;
    session->pending_count++;
    return uim_OK;
}

/* Frame transaction snapshot (heap-held: the Ack payloads stay on the caller
 * stack, this only carries the authoritative state the frame may mutate). */
typedef struct FrameBatchSnapshot {
    UIM_InstanceEntry inst[UIM_EDIT_MAX_NODES];
    size_t inst_count;
    uim_SelectionSnapshot sel;
    uim_PageId active_page;
    uint64_t rev;
    UIM_PreviewEntry previews[UIM_EDIT_MAX_NODES];
    size_t preview_count;
    UIM_ManagerSnapshot *msnap;
} FrameBatchSnapshot;

uim_Result uim_runtime_session_flush_pending(UIM_RuntimeSession *session,
                                             uim_Ack *out_acks, size_t ack_cap,
                                             size_t *out_count) {
    size_t i, n, written = 0u;
    bool any_changed = false;
    bool failed = false;
    size_t fail_index = (size_t)-1;
    bool replay_stored[UIM_EDIT_MAX_PENDING]; /* replay of a command committed before this frame */
    bool processed[UIM_EDIT_MAX_PENDING];
    /* Duplicate command_id inside this frame: index of the first occurrence, or
     * (size_t)-1. Its Ack is derived only after the frame outcome is known: it
     * commits or rolls back together with the frame. */
    size_t dup_of[UIM_EDIT_MAX_PENDING];
    FrameBatchSnapshot *fs = NULL;
    uim_Ack *scratch = NULL;

    if (session == NULL || out_acks == NULL || out_count == NULL || ack_cap == 0u)
        return uim_ERR_ARGUMENT;
    if (session->shutdown) return uim_ERR_STATE;
    *out_count = 0u;
    n = session->pending_count;
    if (n == 0u) return uim_OK;
    if (n > UIM_EDIT_MAX_PENDING) n = UIM_EDIT_MAX_PENDING;
    memset(replay_stored, 0, sizeof(replay_stored));
    memset(processed, 0, sizeof(processed));
    for (i = 0u; i < UIM_EDIT_MAX_PENDING; ++i) dup_of[i] = (size_t)-1;
    if (ack_cap < n) {
        scratch = (uim_Ack *)malloc(sizeof(*scratch));
        if (scratch == NULL) return uim_ERR_NOMEM;
    }
    fs = (FrameBatchSnapshot *)calloc(1u, sizeof(*fs));
    if (fs == NULL) { free(scratch); return uim_ERR_NOMEM; }

    /* Frame snapshot: manager collections + every authoritative session state
     * the frame may mutate (instances, selection, active page, revision,
     * preview table). */
    fs->inst_count = session->instance_count;
    memcpy(fs->inst, session->instances, fs->inst_count * sizeof(fs->inst[0]));
    fs->sel = session->selection;
    fs->active_page = session->active_page;
    fs->rev = session->layout_revision;
    fs->preview_count = session->preview_count;
    memcpy(fs->previews, session->previews, sizeof(fs->previews));
    if (uim_manager_snapshot(session->manager, &fs->msnap) != uim_OK) {
        /* Cannot snapshot -> the whole frame is rejected, zero state change. */
        for (i = 0u; i < n; ++i) {
            uim_Ack *dst = (i < ack_cap) ? &out_acks[i] : scratch;
            ack_init(dst, session->pending[i].command_id, session->pending[i].gesture_id,
                     session->session_id);
            dst->status = uim_ACK_REJECTED;
            dst->error_code = uim_EDIT_ERR_TRANSIENT;
            internal_copy_str(dst->diagnostic, sizeof(dst->diagnostic),
                              "frame snapshot allocation failed");
            dst->accepted_revision = session->layout_revision;
            if (i < ack_cap) written++;
        }
        free(fs);
        free(scratch);
        *out_count = written;
        session->pending_count = 0u;
        memset(session->pending, 0, sizeof(session->pending));
        return uim_OK;
    }

    /* Apply every pending envelope sequentially on one snapshot as a single
     * transaction: each envelope still validates its own protocol/session/
     * document/lock/base_revision against the frame-start revision and all op
     * and preview capacities. The revision advances only once after the whole
     * frame succeeds; dedup records are written only then. */
    for (i = 0u; i < n; ++i) {
        UIM_DedupEntry *stored;
        uim_Ack *dst = (i < ack_cap) ? &out_acks[i] : scratch;
        bool changed = false;
        uim_Result r;
        size_t k;

        /* (1) Command committed BEFORE this frame: replay its stored Ack; it
         * stays valid regardless of this frame's outcome. */
        stored = dedup_find(session, session->pending[i].command_id);
        if (stored != NULL) {
            *dst = stored->stored_ack;
            dst->dedup = true;
            replay_stored[i] = true;
            continue;
        }
        /* (2) Duplicate command_id inside this frame: never execute twice; the
         * duplicate's Ack is derived after the frame outcome is known. */
        for (k = 0u; k < i; ++k) {
            if (processed[k] && dup_of[k] == (size_t)-1 &&
                session->pending[k].command_id == session->pending[i].command_id) {
                dup_of[i] = k;
                break;
            }
        }
        if (dup_of[i] != (size_t)-1) continue;

        r = apply_envelope(session, &session->pending[i], dst, false, false, true, &changed);
        processed[i] = true;
        if (r != uim_OK) {
            ack_init(dst, session->pending[i].command_id, session->pending[i].gesture_id,
                     session->session_id);
            dst->status = uim_ACK_REJECTED;
            dst->error_code = uim_EDIT_ERR_TRANSIENT;
            internal_copy_str(dst->diagnostic, sizeof(dst->diagnostic),
                              "frame batch internal error");
        }
        if (dst->status != uim_ACK_ACCEPTED) { failed = true; fail_index = i; break; }
        if (changed) any_changed = true;
    }

    if (failed) {
        /* Full rollback by ownership takeover: the frame snapshot's arrays are
         * moved straight into the manager (zero allocation, cannot fail with
         * NOMEM, the failure injection stays armed), then every authoritative
         * session field is restored. The failing envelope keeps its own failure
         * Ack; stores replayed from before the frame stay; every other member
         * (including in-frame duplicates) reports a rejected, rolled-back
         * batch. No dedup record from this frame survives. */
        if (uim_manager_restore_take(session->manager, &fs->msnap) != uim_OK) {
            /* Unreachable with the snapshot taken above. */
            free(fs);
            free(scratch);
            *out_count = 0u;
            return uim_ERR_STATE;
        }
        session->instance_count = fs->inst_count;
        memcpy(session->instances, fs->inst, fs->inst_count * sizeof(fs->inst[0]));
        session->selection = fs->sel;
        session->active_page = fs->active_page;
        session->layout_revision = fs->rev;
        session->preview_count = fs->preview_count;
        memcpy(session->previews, fs->previews, sizeof(fs->previews));
        for (i = 0u; i < n && i < ack_cap; ++i) {
            if (!replay_stored[i] && i != fail_index) {
                ack_init(&out_acks[i], session->pending[i].command_id,
                         session->pending[i].gesture_id, session->session_id);
                out_acks[i].status = uim_ACK_REJECTED;
                out_acks[i].error_code = uim_EDIT_ERR_TRANSIENT;
                internal_copy_str(out_acks[i].diagnostic, sizeof(out_acks[i].diagnostic),
                                  "frame batch rolled back: another envelope failed");
                out_acks[i].accepted_revision = session->layout_revision;
            }
            written++;
        }
        free(fs);
        free(scratch);
        *out_count = written;
        session->pending_count = 0u;
        memset(session->pending, 0, sizeof(session->pending));
        return uim_OK;
    }

    /* Whole frame accepted: one revision advance. Finalize the executed
     * commands first (final accepted_revision, bounds revision, selection,
     * dedup record), then let in-frame duplicate copies mirror the final Ack
     * of their first occurrence (dedup=true, identical revisions). */
    if (any_changed) session->layout_revision = fs->rev + 1u;
    uim_manager_snapshot_free(fs->msnap);
    fs->msnap = NULL;
    for (i = 0u; i < n; ++i) {
        uim_Ack *dst = (i < ack_cap) ? &out_acks[i] : scratch;
        size_t b;
        if (replay_stored[i] || dup_of[i] != (size_t)-1) continue;
        dst->accepted_revision = session->layout_revision;
        for (b = 0u; b < dst->bounds_count; ++b)
            dst->bounds[b].layout_revision = session->layout_revision;
        dst->selection = session->selection;
        dedup_store(session, dst);
    }
    for (i = 0u; i < n; ++i) {
        if (!replay_stored[i] && dup_of[i] != (size_t)-1 && i < ack_cap &&
            dup_of[i] < ack_cap) {
            out_acks[i] = out_acks[dup_of[i]];
            out_acks[i].dedup = true;
        }
        if (i < ack_cap) written++;
    }
    free(fs);
    free(scratch);
    *out_count = written;
    session->pending_count = 0u;
    memset(session->pending, 0, sizeof(session->pending));
    return uim_OK;
}

/* ---------- Hot reload transaction: prepare / publish / retire -------- */

uim_Result uim_runtime_session_reload_commit(UIM_RuntimeSession *session,
                                             uint64_t expected_revision,
                                             UIM_ComponentManager *new_manager,
                                             uim_PageId new_page, uim_NodeId new_root,
                                             uim_Ack *out_ack) {
    uim_Result rc;
    if (session == NULL || out_ack == NULL) return uim_ERR_ARGUMENT;
    ack_init(out_ack, 0u, 0u, session->session_id);
    if (session->shutdown) return uim_ERR_STATE;

    /* CAS on layout revision: a conflict leaves every field untouched. */
    if (expected_revision != session->layout_revision) {
        out_ack->status = uim_ACK_CONFLICT;
        out_ack->accepted_revision = session->layout_revision;
        out_ack->error_code = uim_EDIT_ERR_REVISION_CONFLICT;
        internal_copy_str(out_ack->diagnostic, sizeof(out_ack->diagnostic),
                          "reload: revision conflict");
        return uim_OK;
    }

    /* Pre-flight, external container staging, the authoritative swap and the
     * single revision advance are atomic inside internal_rebind_document. On
     * any failure it rolls back only a container page it just created and leaves
     * manager/page/handles/lock/revision/reload_requested/container_pages/retired
     * untouched. */
    rc = internal_rebind_document(session, new_manager, new_page, new_root);
    if (rc != uim_OK) {
        out_ack->status = uim_ACK_REJECTED;
        out_ack->error_code = (rc == uim_ERR_RANGE)
            ? uim_EDIT_ERR_VALIDATION_FAILED
            : (rc == uim_ERR_NOMEM ? uim_EDIT_ERR_TRANSIENT : uim_EDIT_ERR_INVALID_TARGET);
        internal_copy_str(out_ack->diagnostic, sizeof(out_ack->diagnostic),
                          "reload: rebind failed");
        return uim_OK;
    }

    cancel_all_gestures(session);
    session->reload_requested = true;
    out_ack->status = uim_ACK_ACCEPTED;
    out_ack->accepted_revision = session->layout_revision;
    return uim_OK;
}

uim_Result internal_reload_retire(UIM_RuntimeSession *session, void *resource) {
    uint64_t expire = 0u;
    if (session == NULL) return uim_ERR_ARGUMENT;
    if (resource == NULL) return uim_OK;
    if (session->retired_count >= 32u) return uim_ERR_NOMEM;
    /* With a fence source, the resource expires on the fence that completes
     * after this submission; without one, expire stays 0 (unguarded drain). */
    if (session->fence_query != NULL)
        expire = session->fence_query(session->fence_query_user) + 1u;
    session->retired[session->retired_count] = resource;
    session->retire_expire[session->retired_count] = expire;
    session->retired_count++;
    return uim_OK;
}

uim_Result uim_runtime_session_reload_set_retire_release(UIM_RuntimeSession *session,
                                                         uim_RetireReleaseFn fn, void *user) {
    if (session == NULL) return uim_ERR_ARGUMENT;
    session->retire_release_fn = fn;
    session->retire_release_user = user;
    return uim_OK;
}

uim_Result uim_runtime_session_reload_set_fence_source(UIM_RuntimeSession *session,
                                                        uint64_t (*fence_query)(void *user),
                                                        void *user) {
    if (session == NULL) return uim_ERR_ARGUMENT;
    session->fence_query = fence_query;
    session->fence_query_user = user;
    return uim_OK;
}

uim_Result uim_runtime_session_reload_drain_fence(UIM_RuntimeSession *session) {
    size_t i, w = 0u;
    uint64_t current = 0u;
    bool gated;
    if (session == NULL) return uim_ERR_ARGUMENT;
    gated = (session->fence_query != NULL);
    if (gated) current = session->fence_query(session->fence_query_user);
    /* Entries whose expire fence has been reached are released and dequeued;
     * entries still ahead of the fence stay queued. Each entry is released at
     * most once; a second drain with an empty queue calls no callback. */
    for (i = 0u; i < session->retired_count; ++i) {
        if (!gated || current >= session->retire_expire[i]) {
            if (session->retire_release_fn != NULL)
                session->retire_release_fn(session->retired[i], session->retire_release_user);
        } else {
            session->retired[w] = session->retired[i];
            session->retire_expire[w] = session->retire_expire[i];
            w++;
        }
    }
    for (i = w; i < session->retired_count; ++i) {
        session->retired[i] = NULL;
        session->retire_expire[i] = 0u;
    }
    session->retired_count = w;
    session->fence_counter++;
    return uim_OK;
}

bool uim_runtime_session_external_reload_requested(const UIM_RuntimeSession *session) {
    return session != NULL && session->reload_requested;
}

bool uim_runtime_session_consume_external_reload(UIM_RuntimeSession *session) {
    bool old;
    if (session == NULL) return false;
    old = session->reload_requested;
    session->reload_requested = false;
    return old;
}

/* =====================================================================
 * Shared codec: deterministic little-endian, magic + version + length.
 * ===================================================================== */

#define UIM_CODEC_MAGIC 0x314D4955u /* "UIM1" */
#define UIM_CODEC_VERSION 1u

typedef struct {
    unsigned char *buf;
    size_t len;
    size_t cap;
} CodecWriter;

static void w_free(CodecWriter *w) {
    free(w->buf);
    w->buf = NULL;
    w->len = w->cap = 0u;
}

static uim_Result w_ensure(CodecWriter *w, size_t extra) {
    size_t need = w->len + extra;
    if (need <= w->cap) return uim_OK;
    {
        size_t cap = w->cap == 0u ? 64u : w->cap;
        unsigned char *grown;
        while (cap < need) cap *= 2u;
        grown = (unsigned char *)realloc(w->buf, cap);
        if (grown == NULL) return uim_ERR_NOMEM;
        w->buf = grown;
        w->cap = cap;
    }
    return uim_OK;
}

static uim_Result w_bytes(CodecWriter *w, const void *data, size_t size) {
    uim_Result r = w_ensure(w, size);
    if (r != uim_OK) return r;
    memcpy(w->buf + w->len, data, size);
    w->len += size;
    return uim_OK;
}

static uim_Result w_u32(CodecWriter *w, uint32_t v) {
    unsigned char b[4];
    b[0] = (unsigned char)(v & 0xffu);
    b[1] = (unsigned char)((v >> 8) & 0xffu);
    b[2] = (unsigned char)((v >> 16) & 0xffu);
    b[3] = (unsigned char)((v >> 24) & 0xffu);
    return w_bytes(w, b, 4u);
}

static uim_Result w_u64(CodecWriter *w, uint64_t v) {
    unsigned char b[8];
    size_t k;
    for (k = 0u; k < 8u; ++k) b[k] = (unsigned char)((v >> (8u * k)) & 0xffu);
    return w_bytes(w, b, 8u);
}

static uim_Result w_f32(CodecWriter *w, float v) {
    uint32_t bits;
    memcpy(&bits, &v, sizeof(bits));
    return w_u32(w, bits);
}

static uim_Result w_f64(CodecWriter *w, double v) {
    uint64_t bits;
    memcpy(&bits, &v, sizeof(bits));
    return w_u64(w, bits);
}

static uim_Result w_i64(CodecWriter *w, int64_t v) {
    return w_u64(w, (uint64_t)v);
}

static uim_Result w_i32(CodecWriter *w, int32_t v) {
    return w_u32(w, (uint32_t)v);
}

static uim_Result w_bool(CodecWriter *w, bool v) {
    unsigned char b = v ? 1u : 0u;
    return w_bytes(w, &b, 1u);
}

static uim_Result w_str(CodecWriter *w, const char *s, size_t cap) {
    size_t n = s == NULL ? 0u : strlen(s);
    if (n >= cap) n = cap - 1u;
    {
        unsigned char len[2];
        len[0] = (unsigned char)(n & 0xffu);
        len[1] = (unsigned char)((n >> 8) & 0xffu);
        uim_Result r = w_bytes(w, len, 2u);
        if (r != uim_OK) return r;
    }
    return w_bytes(w, s == NULL ? "" : s, n);
}

static uim_Result w_constraints(CodecWriter *w, const uim_LayoutConstraints *c) {
    uim_Result r = w_bool(w, c->enabled);
    if (r != uim_OK) return r;
    r = w_f32(w, c->anchor_min_x); if (r != uim_OK) return r;
    r = w_f32(w, c->anchor_min_y); if (r != uim_OK) return r;
    r = w_f32(w, c->anchor_max_x); if (r != uim_OK) return r;
    r = w_f32(w, c->anchor_max_y); if (r != uim_OK) return r;
    r = w_f32(w, c->offset_left); if (r != uim_OK) return r;
    r = w_f32(w, c->offset_top); if (r != uim_OK) return r;
    r = w_f32(w, c->offset_right); if (r != uim_OK) return r;
    r = w_f32(w, c->offset_bottom); if (r != uim_OK) return r;
    return uim_OK;
}

typedef struct {
    const unsigned char *data;
    size_t size;
    size_t pos;
} CodecReader;

static bool rd_ok(CodecReader *r, size_t bytes) {
    return r->pos + bytes <= r->size;
}

static bool rd_u32(CodecReader *r, uint32_t *out) {
    unsigned char b[4];
    if (!rd_ok(r, 4u)) return false;
    memcpy(b, r->data + r->pos, 4u);
    r->pos += 4u;
    *out = (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) |
           ((uint32_t)b[3] << 24);
    return true;
}

static bool rd_u64(CodecReader *r, uint64_t *out) {
    uint32_t lo, hi;
    if (!rd_u32(r, &lo) || !rd_u32(r, &hi)) return false;
    *out = (uint64_t)lo | ((uint64_t)hi << 32);
    return true;
}

static bool rd_bytes(CodecReader *r, void *out, size_t bytes) {
    if (!rd_ok(r, bytes)) return false;
    memcpy(out, r->data + r->pos, bytes);
    r->pos += bytes;
    return true;
}

static bool rd_f32(CodecReader *r, float *out) {
    uint32_t bits;
    if (!rd_u32(r, &bits)) return false;
    memcpy(out, &bits, sizeof(*out));
    return true;
}

static bool rd_f64(CodecReader *r, double *out) {
    uint64_t bits;
    if (!rd_u64(r, &bits)) return false;
    memcpy(out, &bits, sizeof(*out));
    return true;
}

static bool rd_i64(CodecReader *r, int64_t *out) {
    uint64_t v;
    if (!rd_u64(r, &v)) return false;
    *out = (int64_t)v;
    return true;
}

static bool rd_i32(CodecReader *r, int32_t *out) {
    uint32_t v;
    if (!rd_u32(r, &v)) return false;
    *out = (int32_t)v;
    return true;
}

static bool rd_bool(CodecReader *r, bool *out) {
    unsigned char b;
    if (!rd_ok(r, 1u)) return false;
    b = r->data[r->pos++];
    *out = b != 0u;
    return true;
}

static bool rd_str(CodecReader *r, char *out, size_t cap) {
    unsigned char len[2];
    size_t n;
    if (!rd_ok(r, 2u)) return false;
    memcpy(len, r->data + r->pos, 2u);
    r->pos += 2u;
    n = (size_t)len[0] | ((size_t)len[1] << 8);
    if (n >= cap) n = cap - 1u;
    if (!rd_ok(r, n)) return false;
    memcpy(out, r->data + r->pos, n);
    r->pos += n;
    out[n] = '\0';
    return true;
}

static bool rd_constraints(CodecReader *r, uim_LayoutConstraints *c) {
    if (!rd_bool(r, &c->enabled)) return false;
    if (!rd_f32(r, &c->anchor_min_x) || !rd_f32(r, &c->anchor_min_y) ||
        !rd_f32(r, &c->anchor_max_x) || !rd_f32(r, &c->anchor_max_y) ||
        !rd_f32(r, &c->offset_left) || !rd_f32(r, &c->offset_top) ||
        !rd_f32(r, &c->offset_right) || !rd_f32(r, &c->offset_bottom)) return false;
    return true;
}

/* ---------- Envelope codec -------- */

static uim_Result encode_envelope_payload(CodecWriter *w, const uim_PatchEnvelope *env) {
    size_t i;
    uim_Result r;
    r = w_u32(w, env->protocol_version); if (r != uim_OK) return r;
    r = w_u64(w, env->session_id); if (r != uim_OK) return r;
    r = w_str(w, env->document_id, sizeof(env->document_id)); if (r != uim_OK) return r;
    r = w_u64(w, env->base_revision); if (r != uim_OK) return r;
    r = w_u64(w, env->command_id); if (r != uim_OK) return r;
    r = w_u64(w, env->gesture_id); if (r != uim_OK) return r;
    r = w_str(w, env->authoring_lock_token, sizeof(env->authoring_lock_token)); if (r != uim_OK) return r;
    r = w_u32(w, (uint32_t)env->operation_count); if (r != uim_OK) return r;
    for (i = 0u; i < env->operation_count; ++i) {
        const uim_PatchOp *op = &env->operations[i];
        r = w_u32(w, (uint32_t)op->op); if (r != uim_OK) return r;
        r = w_str(w, op->node_id, sizeof(op->node_id)); if (r != uim_OK) return r;
        r = w_u32(w, op->handle.index); if (r != uim_OK) return r;
        r = w_u32(w, op->handle.generation); if (r != uim_OK) return r;
        r = w_constraints(w, &op->constraints); if (r != uim_OK) return r;
        r = w_f32(w, op->rect.x); if (r != uim_OK) return r;
        r = w_f32(w, op->rect.y); if (r != uim_OK) return r;
        r = w_f32(w, op->rect.width); if (r != uim_OK) return r;
        r = w_f32(w, op->rect.height); if (r != uim_OK) return r;
        r = w_str(w, op->style_token, sizeof(op->style_token)); if (r != uim_OK) return r;
        r = w_bool(w, op->visible); if (r != uim_OK) return r;
        r = w_bool(w, op->enabled); if (r != uim_OK) return r;
        r = w_bool(w, op->locked); if (r != uim_OK) return r;
        r = w_i32(w, op->z_order); if (r != uim_OK) return r;
        r = w_u32(w, op->child_order); if (r != uim_OK) return r;
        r = w_str(w, op->action_binding, sizeof(op->action_binding)); if (r != uim_OK) return r;
        r = w_str(w, op->parent_id, sizeof(op->parent_id)); if (r != uim_OK) return r;
        r = w_str(w, op->new_page_id, sizeof(op->new_page_id)); if (r != uim_OK) return r;
        r = w_u32(w, op->component_id); if (r != uim_OK) return r;
        r = w_str(w, op->component_type, sizeof(op->component_type)); if (r != uim_OK) return r;
        r = w_u64(w, op->instance_id); if (r != uim_OK) return r;
        r = w_u32(w, op->property_id); if (r != uim_OK) return r;
        r = w_u32(w, (uint32_t)op->value.type); if (r != uim_OK) return r;
        r = w_f64(w, op->value.as.real); if (r != uim_OK) return r;
        r = w_i64(w, op->value.as.integer); if (r != uim_OK) return r;
        r = w_bool(w, op->value.as.boolean); if (r != uim_OK) return r;
        r = w_str(w, op->value_text, sizeof(op->value_text)); if (r != uim_OK) return r;
        r = w_str(w, op->stable_key, sizeof(op->stable_key)); if (r != uim_OK) return r;
        r = w_str(w, op->page_name, sizeof(op->page_name)); if (r != uim_OK) return r;
        r = w_u32(w, op->action_id); if (r != uim_OK) return r;
        r = w_u64(w, op->binding_id); if (r != uim_OK) return r;
        {
            uint32_t cfg_size = op->component_config_size;
            if (cfg_size > UIM_EDIT_CONFIG_CAP) cfg_size = UIM_EDIT_CONFIG_CAP;
            r = w_u32(w, cfg_size); if (r != uim_OK) return r;
            if (cfg_size != 0u) {
                r = w_bytes(w, op->component_config, cfg_size);
                if (r != uim_OK) return r;
            }
        }
    }
    return uim_OK;
}

uim_Result uim_edit_envelope_encode(const uim_PatchEnvelope *envelope,
                                   unsigned char **out_data, size_t *out_size) {
    CodecWriter w = {0};
    unsigned char *frame;
    uim_Result r;
    uint32_t header[3];
    size_t total;
    if (envelope == NULL || out_data == NULL || out_size == NULL) return uim_ERR_ARGUMENT;

    r = encode_envelope_payload(&w, envelope);
    if (r != uim_OK) { w_free(&w); return r; }

    header[0] = UIM_CODEC_MAGIC;
    header[1] = UIM_CODEC_VERSION;
    header[2] = (uint32_t)w.len;
    total = 12u + w.len;
    frame = (unsigned char *)malloc(total);
    if (frame == NULL) { w_free(&w); return uim_ERR_NOMEM; }
    memcpy(frame, header, 12u);
    memcpy(frame + 12u, w.buf, w.len);
    w_free(&w);
    *out_data = frame;
    *out_size = total;
    return uim_OK;
}

uim_Result uim_edit_envelope_decode(const unsigned char *data, size_t size,
                                    uim_PatchEnvelope *out_envelope) {
    CodecReader r;
    uint32_t magic, version, payload_len;
    size_t i;
    if (data == NULL || out_envelope == NULL) return uim_ERR_ARGUMENT;
    memset(out_envelope, 0, sizeof(*out_envelope));
    r.data = data; r.size = size; r.pos = 0u;

    if (!rd_u32(&r, &magic) || !rd_u32(&r, &version) || !rd_u32(&r, &payload_len))
        return uim_ERR_ARGUMENT;
    if (magic != UIM_CODEC_MAGIC || version != UIM_CODEC_VERSION) return uim_ERR_ARGUMENT;
    if ((size_t)payload_len > size - 12u) return uim_ERR_ARGUMENT;

    if (!rd_u32(&r, &out_envelope->protocol_version)) return uim_ERR_ARGUMENT;
    if (!rd_u64(&r, &out_envelope->session_id)) return uim_ERR_ARGUMENT;
    if (!rd_str(&r, out_envelope->document_id, sizeof(out_envelope->document_id))) return uim_ERR_ARGUMENT;
    if (!rd_u64(&r, &out_envelope->base_revision)) return uim_ERR_ARGUMENT;
    if (!rd_u64(&r, &out_envelope->command_id)) return uim_ERR_ARGUMENT;
    if (!rd_u64(&r, &out_envelope->gesture_id)) return uim_ERR_ARGUMENT;
    if (!rd_str(&r, out_envelope->authoring_lock_token, sizeof(out_envelope->authoring_lock_token))) return uim_ERR_ARGUMENT;
    {
        uint32_t count;
        if (!rd_u32(&r, &count)) return uim_ERR_ARGUMENT;
        if (count > UIM_EDIT_MAX_OPS) return uim_ERR_ARGUMENT;
        out_envelope->operation_count = count;
    }
    for (i = 0u; i < out_envelope->operation_count; ++i) {
        uim_PatchOp *op = &out_envelope->operations[i];
        uint32_t op_type;
        if (!rd_u32(&r, &op_type)) return uim_ERR_ARGUMENT;
        op->op = (uim_PatchOpType)op_type;
        if (!rd_str(&r, op->node_id, sizeof(op->node_id))) return uim_ERR_ARGUMENT;
        if (!rd_u32(&r, &op->handle.index)) return uim_ERR_ARGUMENT;
        if (!rd_u32(&r, &op->handle.generation)) return uim_ERR_ARGUMENT;
        if (!rd_constraints(&r, &op->constraints)) return uim_ERR_ARGUMENT;
        if (!rd_f32(&r, &op->rect.x) || !rd_f32(&r, &op->rect.y) ||
            !rd_f32(&r, &op->rect.width) || !rd_f32(&r, &op->rect.height)) return uim_ERR_ARGUMENT;
        if (!rd_str(&r, op->style_token, sizeof(op->style_token))) return uim_ERR_ARGUMENT;
        if (!rd_bool(&r, &op->visible) || !rd_bool(&r, &op->enabled) ||
            !rd_bool(&r, &op->locked)) return uim_ERR_ARGUMENT;
        if (!rd_i32(&r, &op->z_order)) return uim_ERR_ARGUMENT;
        if (!rd_u32(&r, &op->child_order)) return uim_ERR_ARGUMENT;
        if (!rd_str(&r, op->action_binding, sizeof(op->action_binding))) return uim_ERR_ARGUMENT;
        if (!rd_str(&r, op->parent_id, sizeof(op->parent_id))) return uim_ERR_ARGUMENT;
        if (!rd_str(&r, op->new_page_id, sizeof(op->new_page_id))) return uim_ERR_ARGUMENT;
        if (!rd_u32(&r, &op->component_id)) return uim_ERR_ARGUMENT;
        if (!rd_str(&r, op->component_type, sizeof(op->component_type))) return uim_ERR_ARGUMENT;
        {
            uint32_t vt;
            if (!rd_u64(&r, &op->instance_id)) return uim_ERR_ARGUMENT;
            if (!rd_u32(&r, &op->property_id)) return uim_ERR_ARGUMENT;
            if (!rd_u32(&r, &vt)) return uim_ERR_ARGUMENT;
            op->value.type = (uim_ValueType)vt;
            if (!rd_f64(&r, &op->value.as.real)) return uim_ERR_ARGUMENT;
            if (!rd_i64(&r, &op->value.as.integer)) return uim_ERR_ARGUMENT;
            if (!rd_bool(&r, &op->value.as.boolean)) return uim_ERR_ARGUMENT;
            if (!rd_str(&r, op->value_text, sizeof(op->value_text))) return uim_ERR_ARGUMENT;
            if (op->value.type == uim_VALUE_STRING) {
                op->value.as.string.data = op->value_text;
                op->value.as.string.size = strlen(op->value_text);
            }
            if (!rd_str(&r, op->stable_key, sizeof(op->stable_key))) return uim_ERR_ARGUMENT;
            if (!rd_str(&r, op->page_name, sizeof(op->page_name))) return uim_ERR_ARGUMENT;
            if (!rd_u32(&r, &op->action_id)) return uim_ERR_ARGUMENT;
            if (!rd_u64(&r, &op->binding_id)) return uim_ERR_ARGUMENT;
            {
                uint32_t cfg_size;
                if (!rd_u32(&r, &cfg_size)) return uim_ERR_ARGUMENT;
                if (cfg_size > UIM_EDIT_CONFIG_CAP) return uim_ERR_ARGUMENT;
                op->component_config_size = cfg_size;
                if (cfg_size != 0u) {
                    if (!rd_bytes(&r, op->component_config, cfg_size)) return uim_ERR_ARGUMENT;
                }
            }
        }
    }
    return uim_OK;
}

/* ---------- Ack codec -------- */

static uim_Result encode_ack_payload(CodecWriter *w, const uim_Ack *ack) {
    size_t i;
    uim_Result r;
    r = w_u64(w, ack->command_id); if (r != uim_OK) return r;
    r = w_u64(w, ack->gesture_id); if (r != uim_OK) return r;
    r = w_u64(w, ack->session_id); if (r != uim_OK) return r;
    r = w_u32(w, (uint32_t)ack->status); if (r != uim_OK) return r;
    r = w_bool(w, ack->preview); if (r != uim_OK) return r;
    r = w_bool(w, ack->noop); if (r != uim_OK) return r;
    r = w_bool(w, ack->dedup); if (r != uim_OK) return r;
    r = w_u64(w, ack->accepted_revision); if (r != uim_OK) return r;
    r = w_u32(w, (uint32_t)ack->canonical_count); if (r != uim_OK) return r;
    for (i = 0u; i < ack->canonical_count; ++i) {
        const uim_CanonicalNode *c = &ack->canonical[i];
        r = w_str(w, c->node_id, sizeof(c->node_id)); if (r != uim_OK) return r;
        r = w_u32(w, c->handle.index); if (r != uim_OK) return r;
        r = w_u32(w, c->handle.generation); if (r != uim_OK) return r;
        r = w_f32(w, c->rect.x); if (r != uim_OK) return r;
        r = w_f32(w, c->rect.y); if (r != uim_OK) return r;
        r = w_f32(w, c->rect.width); if (r != uim_OK) return r;
        r = w_f32(w, c->rect.height); if (r != uim_OK) return r;
        r = w_bool(w, c->visible); if (r != uim_OK) return r;
        r = w_bool(w, c->enabled); if (r != uim_OK) return r;
        r = w_i32(w, c->z_order); if (r != uim_OK) return r;
        r = w_u32(w, c->child_order); if (r != uim_OK) return r;
        r = w_constraints(w, &c->constraints); if (r != uim_OK) return r;
        r = w_str(w, c->style_token, sizeof(c->style_token)); if (r != uim_OK) return r;
        r = w_str(w, c->action_binding, sizeof(c->action_binding)); if (r != uim_OK) return r;
        r = w_u64(w, c->instance_id); if (r != uim_OK) return r;
    }
    r = w_u32(w, (uint32_t)ack->bounds_count); if (r != uim_OK) return r;
    for (i = 0u; i < ack->bounds_count; ++i) {
        const uim_BoundsRecord *b = &ack->bounds[i];
        r = w_u64(w, b->session_id); if (r != uim_OK) return r;
        r = w_str(w, b->document_id, sizeof(b->document_id)); if (r != uim_OK) return r;
        r = w_u64(w, b->layout_revision); if (r != uim_OK) return r;
        r = w_str(w, b->node_id, sizeof(b->node_id)); if (r != uim_OK) return r;
        r = w_str(w, b->page_id, sizeof(b->page_id)); if (r != uim_OK) return r;
        r = w_u32(w, b->handle.index); if (r != uim_OK) return r;
        r = w_u32(w, b->handle.generation); if (r != uim_OK) return r;
        r = w_u32(w, b->bounds_generation); if (r != uim_OK) return r;
        r = w_f32(w, b->rect.x); if (r != uim_OK) return r;
        r = w_f32(w, b->rect.y); if (r != uim_OK) return r;
        r = w_f32(w, b->rect.width); if (r != uim_OK) return r;
        r = w_f32(w, b->rect.height); if (r != uim_OK) return r;
        r = w_f32(w, b->clip.x); if (r != uim_OK) return r;
        r = w_f32(w, b->clip.y); if (r != uim_OK) return r;
        r = w_f32(w, b->clip.width); if (r != uim_OK) return r;
        r = w_f32(w, b->clip.height); if (r != uim_OK) return r;
    }
    r = w_u64(w, ack->selection.selection_revision); if (r != uim_OK) return r;
    r = w_str(w, ack->selection.page_id, sizeof(ack->selection.page_id)); if (r != uim_OK) return r;
    r = w_u32(w, (uint32_t)ack->selection.count); if (r != uim_OK) return r;
    for (i = 0u; i < ack->selection.count; ++i) {
        r = w_str(w, ack->selection.node_ids[i], sizeof(ack->selection.node_ids[i]));
        if (r != uim_OK) return r;
    }
    r = w_u32(w, (uint32_t)ack->error_code); if (r != uim_OK) return r;
    r = w_str(w, ack->diagnostic, sizeof(ack->diagnostic)); if (r != uim_OK) return r;
    r = w_u32(w, ack->created_page); if (r != uim_OK) return r;
    return uim_OK;
}

uim_Result uim_edit_ack_encode(const uim_Ack *ack, unsigned char **out_data, size_t *out_size) {
    CodecWriter w = {0};
    unsigned char *frame;
    uim_Result r;
    uint32_t header[3];
    size_t total;
    if (ack == NULL || out_data == NULL || out_size == NULL) return uim_ERR_ARGUMENT;

    r = encode_ack_payload(&w, ack);
    if (r != uim_OK) { w_free(&w); return r; }

    header[0] = UIM_CODEC_MAGIC;
    header[1] = UIM_CODEC_VERSION;
    header[2] = (uint32_t)w.len;
    total = 12u + w.len;
    frame = (unsigned char *)malloc(total);
    if (frame == NULL) { w_free(&w); return uim_ERR_NOMEM; }
    memcpy(frame, header, 12u);
    memcpy(frame + 12u, w.buf, w.len);
    w_free(&w);
    *out_data = frame;
    *out_size = total;
    return uim_OK;
}

uim_Result uim_edit_ack_decode(const unsigned char *data, size_t size, uim_Ack *out_ack) {
    CodecReader r;
    uint32_t magic, version, payload_len;
    size_t i;
    if (data == NULL || out_ack == NULL) return uim_ERR_ARGUMENT;
    memset(out_ack, 0, sizeof(*out_ack));
    r.data = data; r.size = size; r.pos = 0u;

    if (!rd_u32(&r, &magic) || !rd_u32(&r, &version) || !rd_u32(&r, &payload_len))
        return uim_ERR_ARGUMENT;
    if (magic != UIM_CODEC_MAGIC || version != UIM_CODEC_VERSION) return uim_ERR_ARGUMENT;
    if ((size_t)payload_len > size - 12u) return uim_ERR_ARGUMENT;

    if (!rd_u64(&r, &out_ack->command_id)) return uim_ERR_ARGUMENT;
    if (!rd_u64(&r, &out_ack->gesture_id)) return uim_ERR_ARGUMENT;
    if (!rd_u64(&r, &out_ack->session_id)) return uim_ERR_ARGUMENT;
    {
        uint32_t status;
        if (!rd_u32(&r, &status)) return uim_ERR_ARGUMENT;
        out_ack->status = (uim_AckStatus)status;
    }
    if (!rd_bool(&r, &out_ack->preview) || !rd_bool(&r, &out_ack->noop) ||
        !rd_bool(&r, &out_ack->dedup)) return uim_ERR_ARGUMENT;
    if (!rd_u64(&r, &out_ack->accepted_revision)) return uim_ERR_ARGUMENT;
    {
        uint32_t count;
        if (!rd_u32(&r, &count)) return uim_ERR_ARGUMENT;
        if (count > UIM_EDIT_MAX_OPS) return uim_ERR_ARGUMENT;
        out_ack->canonical_count = count;
    }
    for (i = 0u; i < out_ack->canonical_count; ++i) {
        uim_CanonicalNode *c = &out_ack->canonical[i];
        if (!rd_str(&r, c->node_id, sizeof(c->node_id))) return uim_ERR_ARGUMENT;
        if (!rd_u32(&r, &c->handle.index)) return uim_ERR_ARGUMENT;
        if (!rd_u32(&r, &c->handle.generation)) return uim_ERR_ARGUMENT;
        if (!rd_f32(&r, &c->rect.x) || !rd_f32(&r, &c->rect.y) ||
            !rd_f32(&r, &c->rect.width) || !rd_f32(&r, &c->rect.height)) return uim_ERR_ARGUMENT;
        if (!rd_bool(&r, &c->visible) || !rd_bool(&r, &c->enabled)) return uim_ERR_ARGUMENT;
        if (!rd_i32(&r, &c->z_order)) return uim_ERR_ARGUMENT;
        if (!rd_u32(&r, &c->child_order)) return uim_ERR_ARGUMENT;
        if (!rd_constraints(&r, &c->constraints)) return uim_ERR_ARGUMENT;
        if (!rd_str(&r, c->style_token, sizeof(c->style_token))) return uim_ERR_ARGUMENT;
        if (!rd_str(&r, c->action_binding, sizeof(c->action_binding))) return uim_ERR_ARGUMENT;
        if (!rd_u64(&r, &c->instance_id)) return uim_ERR_ARGUMENT;
    }
    {
        uint32_t count;
        if (!rd_u32(&r, &count)) return uim_ERR_ARGUMENT;
        if (count > UIM_EDIT_MAX_BOUNDS) return uim_ERR_ARGUMENT;
        out_ack->bounds_count = count;
    }
    for (i = 0u; i < out_ack->bounds_count; ++i) {
        uim_BoundsRecord *b = &out_ack->bounds[i];
        if (!rd_u64(&r, &b->session_id)) return uim_ERR_ARGUMENT;
        if (!rd_str(&r, b->document_id, sizeof(b->document_id))) return uim_ERR_ARGUMENT;
        if (!rd_u64(&r, &b->layout_revision)) return uim_ERR_ARGUMENT;
        if (!rd_str(&r, b->node_id, sizeof(b->node_id))) return uim_ERR_ARGUMENT;
        if (!rd_str(&r, b->page_id, sizeof(b->page_id))) return uim_ERR_ARGUMENT;
        if (!rd_u32(&r, &b->handle.index)) return uim_ERR_ARGUMENT;
        if (!rd_u32(&r, &b->handle.generation)) return uim_ERR_ARGUMENT;
        if (!rd_u32(&r, &b->bounds_generation)) return uim_ERR_ARGUMENT;
        if (!rd_f32(&r, &b->rect.x) || !rd_f32(&r, &b->rect.y) ||
            !rd_f32(&r, &b->rect.width) || !rd_f32(&r, &b->rect.height)) return uim_ERR_ARGUMENT;
        if (!rd_f32(&r, &b->clip.x) || !rd_f32(&r, &b->clip.y) ||
            !rd_f32(&r, &b->clip.width) || !rd_f32(&r, &b->clip.height)) return uim_ERR_ARGUMENT;
    }
    if (!rd_u64(&r, &out_ack->selection.selection_revision)) return uim_ERR_ARGUMENT;
    if (!rd_str(&r, out_ack->selection.page_id, sizeof(out_ack->selection.page_id))) return uim_ERR_ARGUMENT;
    {
        uint32_t count;
        if (!rd_u32(&r, &count)) return uim_ERR_ARGUMENT;
        if (count > UIM_EDIT_MAX_SELECTION) return uim_ERR_ARGUMENT;
        out_ack->selection.count = count;
    }
    for (i = 0u; i < out_ack->selection.count; ++i) {
        if (!rd_str(&r, out_ack->selection.node_ids[i], sizeof(out_ack->selection.node_ids[i])))
            return uim_ERR_ARGUMENT;
    }
    {
        uint32_t err;
        if (!rd_u32(&r, &err)) return uim_ERR_ARGUMENT;
        out_ack->error_code = (uim_EditErrorCode)err;
    }
    if (!rd_str(&r, out_ack->diagnostic, sizeof(out_ack->diagnostic))) return uim_ERR_ARGUMENT;
    {
        uint32_t cp;
        if (!rd_u32(&r, &cp)) return uim_ERR_ARGUMENT;
        out_ack->created_page = (uim_PageId)cp;
    }
    return uim_OK;
}

void uim_edit_bytes_free(unsigned char *data) {
    free(data);
}
