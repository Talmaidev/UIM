/* Edit channel contract: Sync read-only, CAS, idempotency, no-op, failure
 * keeps old state, gesture preview/cancel, authoring lock lifecycle and the
 * deterministic codec round-trip. 编辑通道契约：只读 Sync、CAS、幂等、no-op、
 * 失败保旧、手势预览/取消、锁生命周期与编解码往返。 */
#include "uim_runtime_session.h"
#include "uim_edit_channel.h"
#include "uim_component_manager.h"
#include "uim_component_registry.h"
#include "uim_component_runtime.h"
#include "../src/uim_runtime_session_internal.h"
#include "../src/uim_document_internal.h"
#include "../src/uim_test_hooks.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

/* Test-only descriptor with a read-only numeric property, installed through the
 * registry test-injection slot to cover the READ_ONLY reject branch. */
static const uim_ComponentPropertyDesc k_test_ro_props[] = {
    { sizeof(uim_ComponentPropertyDesc), uim_PROPERTY_VALUE, uim_VALUE_FLOAT64,
      uim_PROPERTY_FLAG_READ_ONLY, uim_INSPECTOR_READ_ONLY, "value", "Value",
      { uim_VALUE_FLOAT64, { .real = 50.0 } }, 0.0, 100.0, 1.0, 0u }
};
static const uim_ComponentTypeDesc k_test_ro_desc = {
    sizeof(uim_ComponentTypeDesc), 0x000100FFu, 1u, 0u, "test.ro", "Test RO", "Test",
    k_test_ro_props, 1u
};

#define CHECK(cond) do { \
    if (!(cond)) { printf("FAIL %d: %s\n", __LINE__, #cond); failures++; } \
} while (0)

static uim_Result setup_document(UIM_ComponentManager **out_mgr, UIM_RuntimeSession **out_session,
                                 uim_PageId *out_page, const char *doc_id, uint64_t revision) {
    UIM_ComponentManagerConfig config = {0};
    UIM_ComponentManager *mgr = NULL;
    uim_RuntimeSessionConfig cfg = {0};
    uim_PageId page = uim_PAGE_INVALID;
    uim_NodeDesc desc = {0};
    uim_NodeId n1 = uim_NODE_INVALID, n2 = uim_NODE_INVALID;
    uim_Result r;

    r = uim_component_manager_create(&config, &mgr);
    if (r != uim_OK) return r;
    r = uim_page_create(mgr, "main", &page);
    if (r != uim_OK) goto fail;

    desc.stable_key = "panel.a";
    desc.page_id = page;
    desc.component_id = uim_COMPONENT_LABEL;
    desc.local_rect = (uim_Rect){0.0f, 0.0f, 100.0f, 100.0f};
    desc.visible = true;
    desc.enabled = true;
    r = uim_node_create(mgr, &desc, &n1);
    if (r != uim_OK) goto fail;

    desc.stable_key = "panel.b";
    desc.local_rect = (uim_Rect){200.0f, 0.0f, 100.0f, 100.0f};
    r = uim_node_create(mgr, &desc, &n2);
    if (r != uim_OK) goto fail;

    cfg.document_id = doc_id;
    cfg.initial_layout_revision = revision;
    cfg.manager = mgr;
    cfg.initial_page = page;
    r = uim_runtime_session_create(&cfg, out_session);
    if (r != uim_OK) goto fail;

    *out_mgr = mgr;
    *out_page = page;
    return uim_OK;
fail:
    uim_component_manager_destroy(mgr);
    return r;
}

static const uim_NodeInstanceRecord *find_node(const uim_SyncResponse *resp, const char *id) {
    size_t i;
    for (i = 0u; i < resp->node_count; ++i) {
        if (strcmp(resp->nodes[i].node_id, id) == 0) return &resp->nodes[i];
    }
    return NULL;
}

static uim_Result acquire_lock(UIM_RuntimeSession *session, const char *doc,
                               const char *page, char *token_out, size_t cap) {
    uim_LockRequest req = {0};
    uim_LockReceipt rcpt = {0};
    uim_Result r;
    req.session_id = uim_runtime_session_id(session);
    snprintf(req.document_id, sizeof(req.document_id), "%s", doc);
    snprintf(req.page_id, sizeof(req.page_id), "%s", page);
    req.op = uim_LOCK_OP_ACQUIRE;
    r = uim_edit_lock(session, &req, &rcpt);
    if (r == uim_OK && rcpt.status == uim_LOCK_STATUS_GRANTED)
        snprintf(token_out, cap, "%s", rcpt.authoring_lock_token);
    return r;
}

static void fill_env(uim_PatchEnvelope *env, uint64_t session_id, const char *doc,
                     uint64_t base, uint64_t cmd, uint64_t gesture,
                     const char *token, size_t op_count) {
    memset(env, 0, sizeof(*env));
    env->protocol_version = UIM_EDIT_PROTOCOL_VERSION;
    env->session_id = session_id;
    snprintf(env->document_id, sizeof(env->document_id), "%s", doc);
    env->base_revision = base;
    env->command_id = cmd;
    env->gesture_id = gesture;
    snprintf(env->authoring_lock_token, sizeof(env->authoring_lock_token), "%s",
             token ? token : "");
    env->operation_count = op_count;
}

static void fill_visibility_op(uim_PatchOp *op, const char *node, uim_Handle h,
                              bool visible, bool enabled) {
    memset(op, 0, sizeof(*op));
    op->op = uim_PATCH_OP_SET_VISIBILITY;
    snprintf(op->node_id, sizeof(op->node_id), "%s", node);
    op->handle = h;
    op->visible = visible;
    op->enabled = enabled;
#undef env
#undef ack
#undef sync
}

static void t_rev7_g1_changes(uim_PatchEnvelope *penv, uim_Ack *pack, uim_SyncResponse *psync) {
#define env (*penv)
#define ack (*pack)
#define sync (*psync)
    /* =====================================================================
     * Review closure 1: per-op revision/no-op semantics, Ack dedup, bounds_gen
     * ===================================================================== */
    {
        UIM_ComponentManager *mA = NULL;
        UIM_RuntimeSession *sA = NULL;
        uim_PageId pA = uim_PAGE_INVALID;
        char tokA[UIM_EDIT_TOKEN_CAP] = {0};
        uint64_t sidA, revA, cmdA = 9000u;
        uim_Handle ha, hb;
        uim_BoundsRecord b_before, b_after;
        uim_ComponentInstanceId instA = uim_COMPONENT_INSTANCE_INVALID;
        uim_ComponentInstanceId instB = uim_COMPONENT_INSTANCE_INVALID;
        uint32_t bg_a;

        CHECK(setup_document(&mA, &sA, &pA, "doc-rev7-g1", 0u) == uim_OK);
        sidA = uim_runtime_session_id(sA);
        CHECK(acquire_lock(sA, "doc-rev7-g1", "main", tokA, sizeof(tokA)) == uim_OK);
        CHECK(uim_edit_sync(sA, NULL, &sync) == uim_OK);
        ha = find_node(&sync, "panel.a")->handle;

        /* SET_RECT: one real change -> accepted, noop=false, revision +1,
         * canonical/bounds once, bounds_generation +1. */
        revA = uim_runtime_session_layout_revision(sA);
        CHECK(uim_runtime_session_bounds(sA, "panel.a", &b_before) == uim_OK);
        fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_SET_RECT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = ha;
        env.operations[0].rect = (uim_Rect){10.0f, 10.0f, 120.0f, 50.0f};
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && !ack.noop);
        CHECK(ack.accepted_revision == revA + 1u);
        CHECK(uim_runtime_session_layout_revision(sA) == revA + 1u);
        CHECK(ack.canonical_count == 1u && ack.bounds_count == 1u);
        CHECK(uim_runtime_session_bounds(sA, "panel.a", &b_after) == uim_OK);
        CHECK(b_after.bounds_generation == b_before.bounds_generation + 1u);
        bg_a = b_after.bounds_generation;

        /* Same-value SET_RECT again: true no-op, no revision, no bounds. */
        revA = uim_runtime_session_layout_revision(sA);
        fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_SET_RECT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = ha;
        env.operations[0].rect = (uim_Rect){10.0f, 10.0f, 120.0f, 50.0f};
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && ack.noop);
        CHECK(uim_runtime_session_layout_revision(sA) == revA);
        CHECK(ack.canonical_count == 1u && ack.bounds_count == 0u);
        CHECK(uim_runtime_session_bounds(sA, "panel.a", &b_after) == uim_OK);
        CHECK(b_after.bounds_generation == bg_a);

        /* SET_CONSTRAINT: change then same-value no-op. */
        revA = uim_runtime_session_layout_revision(sA);
        fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_SET_CONSTRAINT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = ha;
        env.operations[0].constraints.enabled = true;
        env.operations[0].constraints.anchor_max_x = 1.0f;
        env.operations[0].constraints.anchor_max_y = 1.0f;
        env.operations[0].constraints.offset_left = 5.0f;
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && !ack.noop);
        CHECK(ack.accepted_revision == revA + 1u);
        CHECK(uim_runtime_session_layout_revision(sA) == revA + 1u);
        revA = uim_runtime_session_layout_revision(sA);
        {
            uim_PatchOp keep_op = env.operations[0];
            fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 1u);
            env.operations[0] = keep_op;
        }
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && ack.noop);
        CHECK(uim_runtime_session_layout_revision(sA) == revA);
        /* Disable the constraints again (real change) so later geometry tests
         * are not overridden by anchored resolution; refresh the current
         * bounds generation baseline afterwards. */
        revA = uim_runtime_session_layout_revision(sA);
        fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_SET_CONSTRAINT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = ha;
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && !ack.noop);
        CHECK(ack.accepted_revision == revA + 1u);
        CHECK(uim_runtime_session_bounds(sA, "panel.a", &b_after) == uim_OK);
        bg_a = b_after.bounds_generation;

        /* SET_STYLE_TOKEN then same-value no-op. */
        revA = uim_runtime_session_layout_revision(sA);
        fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_SET_STYLE_TOKEN;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = ha;
        snprintf(env.operations[0].style_token, sizeof(env.operations[0].style_token), "%s", "tok.a");
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && !ack.noop);
        CHECK(ack.accepted_revision == revA + 1u);
        revA = uim_runtime_session_layout_revision(sA);
        {
            uim_PatchOp keep_op = env.operations[0];
            fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 1u);
            env.operations[0] = keep_op;
        }
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && ack.noop);
        CHECK(uim_runtime_session_layout_revision(sA) == revA);

        /* SET_VISIBILITY: change then no-op; visibility is not geometry so the
         * bounds generation must not move. */
        revA = uim_runtime_session_layout_revision(sA);
        fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_SET_VISIBILITY;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = ha;
        env.operations[0].visible = false;
        env.operations[0].enabled = true;
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && !ack.noop);
        CHECK(ack.accepted_revision == revA + 1u);
        CHECK(uim_runtime_session_bounds(sA, "panel.a", &b_after) == uim_OK);
        CHECK(b_after.bounds_generation == bg_a);
        revA = uim_runtime_session_layout_revision(sA);
        {
            uim_PatchOp keep_op = env.operations[0];
            fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 1u);
            env.operations[0] = keep_op;
        }
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && ack.noop);
        CHECK(uim_runtime_session_layout_revision(sA) == revA);

        /* REORDER then same-value no-op. */
        revA = uim_runtime_session_layout_revision(sA);
        fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_REORDER;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = ha;
        env.operations[0].z_order = 3;
        env.operations[0].child_order = 2u;
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && !ack.noop);
        CHECK(ack.accepted_revision == revA + 1u);
        revA = uim_runtime_session_layout_revision(sA);
        {
            uim_PatchOp keep_op = env.operations[0];
            fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 1u);
            env.operations[0] = keep_op;
        }
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && ack.noop);
        CHECK(uim_runtime_session_layout_revision(sA) == revA);

        /* REBIND_ACTION then same-value no-op. */
        revA = uim_runtime_session_layout_revision(sA);
        fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_REBIND_ACTION;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = ha;
        snprintf(env.operations[0].action_binding, sizeof(env.operations[0].action_binding), "%s", "act.a");
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && !ack.noop);
        CHECK(ack.accepted_revision == revA + 1u);
        revA = uim_runtime_session_layout_revision(sA);
        {
            uim_PatchOp keep_op = env.operations[0];
            fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 1u);
            env.operations[0] = keep_op;
        }
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && ack.noop);
        CHECK(uim_runtime_session_layout_revision(sA) == revA);

        /* ATTACH_COMPONENT: change. SET property: change then same-value no-op.
         * CLEAR property: change then nothing-to-clear no-op. */
        revA = uim_runtime_session_layout_revision(sA);
        fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_ATTACH_COMPONENT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = ha;
        env.operations[0].component_id = uim_COMPONENT_NUMERIC_FIELD;
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && !ack.noop);
        CHECK(ack.accepted_revision == revA + 1u);
        instA = ack.canonical[0].instance_id;
        CHECK(instA != uim_COMPONENT_INSTANCE_INVALID);

        revA = uim_runtime_session_layout_revision(sA);
        fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_SET_COMPONENT_PROPERTY;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = ha;
        env.operations[0].instance_id = instA;
        env.operations[0].property_id = uim_PROPERTY_VALUE;
        env.operations[0].value = uim_value_float(55.0);
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && !ack.noop);
        CHECK(ack.accepted_revision == revA + 1u);
        revA = uim_runtime_session_layout_revision(sA);
        {
            uim_PatchOp keep_op = env.operations[0];
            fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 1u);
            env.operations[0] = keep_op;
        }
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && ack.noop);
        CHECK(uim_runtime_session_layout_revision(sA) == revA);

        revA = uim_runtime_session_layout_revision(sA);
        fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_CLEAR_COMPONENT_PROPERTY;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = ha;
        env.operations[0].instance_id = instA;
        env.operations[0].property_id = uim_PROPERTY_VALUE;
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && !ack.noop);
        CHECK(ack.accepted_revision == revA + 1u);
        revA = uim_runtime_session_layout_revision(sA);
        {
            uim_PatchOp keep_op = env.operations[0];
            fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 1u);
            env.operations[0] = keep_op;
        }
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && ack.noop);
        CHECK(uim_runtime_session_layout_revision(sA) == revA);

        /* SET_STABLE_KEY: real rename changes state; same key is a no-op. */
        revA = uim_runtime_session_layout_revision(sA);
        fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_SET_STABLE_KEY;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = ha;
        snprintf(env.operations[0].stable_key, sizeof(env.operations[0].stable_key), "%s", "panel.a2");
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && !ack.noop);
        CHECK(ack.accepted_revision == revA + 1u);
        revA = uim_runtime_session_layout_revision(sA);
        fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_SET_STABLE_KEY;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a2");
        env.operations[0].handle = ha;
        snprintf(env.operations[0].stable_key, sizeof(env.operations[0].stable_key), "%s", "panel.a2");
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && ack.noop);
        CHECK(uim_runtime_session_layout_revision(sA) == revA);
        /* Rename back to panel.a so later assertions use the original key. */
        revA = uim_runtime_session_layout_revision(sA);
        fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_SET_STABLE_KEY;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a2");
        env.operations[0].handle = ha;
        snprintf(env.operations[0].stable_key, sizeof(env.operations[0].stable_key), "%s", "panel.a");
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && !ack.noop);
        CHECK(ack.accepted_revision == revA + 1u);

        /* REPARENT: real parent change then same-parent no-op. */
        hb = find_node(&sync, "panel.b")->handle;
        CHECK(uim_edit_sync(sA, NULL, &sync) == uim_OK);
        hb = find_node(&sync, "panel.b")->handle;
        revA = uim_runtime_session_layout_revision(sA);
        fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_REPARENT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.b");
        env.operations[0].handle = hb;
        snprintf(env.operations[0].parent_id, sizeof(env.operations[0].parent_id), "%s", "panel.a");
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && !ack.noop);
        CHECK(ack.accepted_revision == revA + 1u);
        revA = uim_runtime_session_layout_revision(sA);
        {
            uim_PatchOp keep_op = env.operations[0];
            fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 1u);
            env.operations[0] = keep_op;
        }
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && ack.noop);
        CHECK(uim_runtime_session_layout_revision(sA) == revA);

        /* ADD_NODE then REMOVE_NODE: both real changes. */
        revA = uim_runtime_session_layout_revision(sA);
        fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_ADD_NODE;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "n.x");
        env.operations[0].component_id = uim_COMPONENT_LABEL;
        env.operations[0].rect = (uim_Rect){300.0f, 50.0f, 60.0f, 40.0f};
        env.operations[0].visible = true;
        env.operations[0].enabled = true;
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && !ack.noop);
        CHECK(ack.accepted_revision == revA + 1u);
        CHECK(uim_edit_sync(sA, NULL, &sync) == uim_OK);
        CHECK(find_node(&sync, "n.x") != NULL);
        revA = uim_runtime_session_layout_revision(sA);
        fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_REMOVE_NODE;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "n.x");
        env.operations[0].handle = find_node(&sync, "n.x")->handle;
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && !ack.noop);
        CHECK(ack.accepted_revision == revA + 1u);

        /* ADD_PAGE then REMOVE_PAGE: both real changes. */
        revA = uim_runtime_session_layout_revision(sA);
        fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_ADD_PAGE;
        snprintf(env.operations[0].page_name, sizeof(env.operations[0].page_name), "%s", "p2");
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && !ack.noop);
        CHECK(ack.accepted_revision == revA + 1u);
        CHECK(ack.created_page != uim_PAGE_INVALID);
        revA = uim_runtime_session_layout_revision(sA);
        fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_REMOVE_PAGE;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "p2");
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && !ack.noop);
        CHECK(ack.accepted_revision == revA + 1u);

        /* DETACH_COMPONENT on panel.b: attach then detach (change), then a
         * second detach with nothing to detach (true no-op). */
        revA = uim_runtime_session_layout_revision(sA);
        fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_ATTACH_COMPONENT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.b");
        env.operations[0].handle = hb;
        env.operations[0].component_id = uim_COMPONENT_LABEL;
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && !ack.noop);
        CHECK(ack.accepted_revision == revA + 1u);
        instB = ack.canonical[0].instance_id;
        CHECK(instB != uim_COMPONENT_INSTANCE_INVALID);
        revA = uim_runtime_session_layout_revision(sA);
        fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_DETACH_COMPONENT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.b");
        env.operations[0].handle = hb;
        env.operations[0].instance_id = instB;
        env.operations[0].component_id = uim_COMPONENT_LABEL;
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && !ack.noop);
        CHECK(ack.accepted_revision == revA + 1u);
        revA = uim_runtime_session_layout_revision(sA);
        fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_DETACH_COMPONENT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.b");
        env.operations[0].handle = hb;
        env.operations[0].component_id = uim_COMPONENT_LABEL;
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && ack.noop);
        CHECK(uim_runtime_session_layout_revision(sA) == revA);

        /* Ack dedup: two ops on the same node -> one canonical, one bounds;
         * bounds_generation bumps exactly once. */
        revA = uim_runtime_session_layout_revision(sA);
        CHECK(uim_runtime_session_bounds(sA, "panel.a", &b_before) == uim_OK);
        fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 2u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_SET_RECT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = ha;
        env.operations[0].rect = (uim_Rect){11.0f, 11.0f, 121.0f, 51.0f};
        memset(&env.operations[1], 0, sizeof(env.operations[1]));
        env.operations[1].op = uim_PATCH_OP_SET_RECT;
        snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "panel.a");
        env.operations[1].handle = ha;
        env.operations[1].rect = (uim_Rect){12.0f, 12.0f, 122.0f, 52.0f};
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && !ack.noop);
        CHECK(ack.canonical_count == 1u && ack.bounds_count == 1u);
        CHECK(ack.canonical[0].rect.width == 122.0f);
        CHECK(uim_runtime_session_bounds(sA, "panel.a", &b_after) == uim_OK);
        CHECK(b_after.bounds_generation == b_before.bounds_generation + 1u);
        bg_a = b_after.bounds_generation;

        /* 130+ repeated-target ops: no Ack overflow; bounds_count stays <=
         * unique target nodes (1 here), bounds_generation still bumps once. */
        revA = uim_runtime_session_layout_revision(sA);
        fill_env(&env, sidA, "doc-rev7-g1", revA, cmdA++, 0u, tokA, 130u);
        {
            size_t k;
            for (k = 0u; k < 130u; ++k) {
                memset(&env.operations[k], 0, sizeof(env.operations[k]));
                env.operations[k].op = uim_PATCH_OP_SET_RECT;
                snprintf(env.operations[k].node_id, sizeof(env.operations[k].node_id),
                         "%s", "panel.a");
                env.operations[k].handle = ha;
                env.operations[k].rect = (uim_Rect){13.0f, 13.0f, 123.0f + (float)k, 53.0f};
            }
        }
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && !ack.noop);
        CHECK(ack.accepted_revision == revA + 1u);
        CHECK(ack.canonical_count == 1u);
        CHECK(ack.bounds_count == 1u);
        CHECK(uim_runtime_session_bounds(sA, "panel.a", &b_after) == uim_OK);
        CHECK(b_after.bounds_generation == bg_a + 1u);

        CHECK(uim_runtime_session_shutdown(sA) == uim_OK);
        uim_runtime_session_destroy(sA);
        uim_component_manager_destroy(mA);
    }
#undef env
#undef ack
#undef sync
}

static void t_rev7_g2_frame(uim_PatchEnvelope *penv, uim_Ack *pack, uim_SyncResponse *psync) {
#define env (*penv)
#define ack (*pack)
#define sync (*psync)
    /* =====================================================================
     * Review closure 2: frame-boundary atomic flush
     * ===================================================================== */
    {
        UIM_ComponentManager *mB = NULL;
        UIM_RuntimeSession *sB = NULL;
        uim_PageId pB = uim_PAGE_INVALID;
        char tokB[UIM_EDIT_TOKEN_CAP] = {0};
        uint64_t sidB, revB, cmdB = 9100u;
        uim_Handle haB, hbB;
        uim_Ack batch[2];
        uim_BoundsRecord bbB;

        CHECK(setup_document(&mB, &sB, &pB, "doc-rev7-g2", 0u) == uim_OK);
        sidB = uim_runtime_session_id(sB);
        CHECK(acquire_lock(sB, "doc-rev7-g2", "main", tokB, sizeof(tokB)) == uim_OK);
        CHECK(uim_edit_sync(sB, NULL, &sync) == uim_OK);
        haB = find_node(&sync, "panel.a")->handle;
        hbB = find_node(&sync, "panel.b")->handle;

        /* (a) Two real pending changes with the same base_revision -> both
         * accepted, one shared revision advance base+1. */
        revB = uim_runtime_session_layout_revision(sB);
        fill_env(&env, sidB, "doc-rev7-g2", revB, cmdB++, 0u, tokB, 1u);
        fill_visibility_op(&env.operations[0], "panel.a", haB, false, true);
        CHECK(uim_runtime_session_submit_patch(sB, &env, &ack) == uim_OK);
        fill_env(&env, sidB, "doc-rev7-g2", revB, cmdB++, 0u, tokB, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_REORDER;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.b");
        env.operations[0].handle = hbB;
        env.operations[0].z_order = 7;
        env.operations[0].child_order = 3u;
        CHECK(uim_runtime_session_submit_patch(sB, &env, &ack) == uim_OK);
        {
            size_t cnt = 0u;
            CHECK(uim_runtime_session_flush_pending(sB, batch, 2u, &cnt) == uim_OK);
            CHECK(cnt == 2u);
            CHECK(batch[0].status == uim_ACK_ACCEPTED && batch[1].status == uim_ACK_ACCEPTED);
            CHECK(!batch[0].noop && !batch[1].noop);
            CHECK(batch[0].accepted_revision == revB + 1u);
            CHECK(batch[1].accepted_revision == revB + 1u);
            CHECK(uim_runtime_session_layout_revision(sB) == revB + 1u);
        }
        CHECK(uim_edit_sync(sB, NULL, &sync) == uim_OK);
        CHECK(find_node(&sync, "panel.a") != NULL);
        CHECK(uim_runtime_session_bounds(sB, "panel.b", &bbB) == uim_OK);

        /* (b) Second envelope fails validation -> first does not land. */
        revB = uim_runtime_session_layout_revision(sB);
        fill_env(&env, sidB, "doc-rev7-g2", revB, cmdB++, 0u, tokB, 1u);
        fill_visibility_op(&env.operations[0], "panel.a", haB, true, true);
        CHECK(uim_runtime_session_submit_patch(sB, &env, &ack) == uim_OK);
        fill_env(&env, sidB, "doc-rev7-g2", revB, cmdB++, 0u, tokB, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_SET_RECT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "no.such.node");
        env.operations[0].handle = (uim_Handle){0u, 0u};
        env.operations[0].rect = (uim_Rect){1.0f, 1.0f, 5.0f, 5.0f};
        CHECK(uim_runtime_session_submit_patch(sB, &env, &ack) == uim_OK);
        {
            size_t cnt = 0u;
            CHECK(uim_runtime_session_flush_pending(sB, batch, 2u, &cnt) == uim_OK);
            CHECK(cnt == 2u);
            CHECK(batch[0].status == uim_ACK_REJECTED);
            CHECK(batch[1].status == uim_ACK_REJECTED);
            CHECK(uim_runtime_session_layout_revision(sB) == revB);
        }
        CHECK(uim_edit_sync(sB, NULL, &sync) == uim_OK);
        CHECK(find_node(&sync, "panel.a") != NULL);
        CHECK(uim_runtime_session_bounds(sB, "panel.a", &bbB) == uim_OK);
        {
            size_t k2;
            int seen_a = 0;
            for (k2 = 0u; k2 < sB->instance_count; ++k2)
                if (strcmp(sB->instances[k2].node_id, "panel.a") == 0) {
                    seen_a = 1;
                    CHECK(!sB->instances[k2].visible); /* the rejected change did not land */
                }
            CHECK(seen_a);
        }

        /* (c) Second envelope CAS conflict -> whole frame rolled back. */
        revB = uim_runtime_session_layout_revision(sB);
        fill_env(&env, sidB, "doc-rev7-g2", revB, cmdB++, 0u, tokB, 1u);
        fill_visibility_op(&env.operations[0], "panel.a", haB, true, true);
        CHECK(uim_runtime_session_submit_patch(sB, &env, &ack) == uim_OK);
        fill_env(&env, sidB, "doc-rev7-g2", revB + 1u, cmdB++, 0u, tokB, 1u);
        fill_visibility_op(&env.operations[0], "panel.b", hbB, false, true);
        CHECK(uim_runtime_session_submit_patch(sB, &env, &ack) == uim_OK);
        {
            size_t cnt = 0u;
            CHECK(uim_runtime_session_flush_pending(sB, batch, 2u, &cnt) == uim_OK);
            CHECK(cnt == 2u);
            CHECK(batch[0].status == uim_ACK_REJECTED);
            CHECK(batch[1].status == uim_ACK_CONFLICT);
            CHECK(uim_runtime_session_layout_revision(sB) == revB);
        }

        CHECK(uim_runtime_session_shutdown(sB) == uim_OK);
        uim_runtime_session_destroy(sB);
        uim_component_manager_destroy(mB);
    }
#undef env
#undef ack
#undef sync
}

static void t_rev7_g2_preview_full(uim_PatchEnvelope *penv, uim_Ack *pack, uim_SyncResponse *psync) {
#define env (*penv)
#define ack (*pack)
#define sync (*psync)
    /* Frame flush; preview-table-full second envelope rolls the frame back. */
    {
        UIM_ComponentManager *mB2 = NULL;
        UIM_RuntimeSession *sB2 = NULL;
        uim_PageId pB2 = uim_PAGE_INVALID;
        char tokB2[UIM_EDIT_TOKEN_CAP] = {0};
        uint64_t sidB2, revB2, cmdB2 = 9200u;
        uim_Handle haB2;
        uim_Ack batch[2];

        CHECK(setup_document(&mB2, &sB2, &pB2, "doc-rev7-g2b", 0u) == uim_OK);
        sidB2 = uim_runtime_session_id(sB2);
        CHECK(acquire_lock(sB2, "doc-rev7-g2b", "main", tokB2, sizeof(tokB2)) == uim_OK);
        CHECK(uim_edit_sync(sB2, NULL, &sync) == uim_OK);
        haB2 = find_node(&sync, "panel.a")->handle;
        revB2 = uim_runtime_session_layout_revision(sB2);
        /* Fill the preview table with distinct (gesture,node) pairs. */
        {
            uint64_t g;
            for (g = 1u; g <= (uint64_t)UIM_EDIT_MAX_NODES; ++g) {
                fill_env(&env, sidB2, "doc-rev7-g2b", revB2, cmdB2++, g, tokB2, 1u);
                memset(&env.operations[0], 0, sizeof(env.operations[0]));
                env.operations[0].op = uim_PATCH_OP_GESTURE_PREVIEW_OVERRIDE;
                snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
                env.operations[0].handle = haB2;
                env.operations[0].rect = (uim_Rect){0.0f, 0.0f, 10.0f, 10.0f};
                CHECK(uim_edit_apply_patch(sB2, &env, &ack) == uim_OK);
                CHECK(ack.status == uim_ACK_ACCEPTED && ack.preview);
            }
            CHECK(sB2->preview_count == UIM_EDIT_MAX_NODES);
        }
        /* Frame: [real visibility change, preview-only for a new gesture]. The
         * preview capacity rejects the second envelope -> first must not land. */
        revB2 = uim_runtime_session_layout_revision(sB2);
        fill_env(&env, sidB2, "doc-rev7-g2b", revB2, cmdB2++, 0u, tokB2, 1u);
        fill_visibility_op(&env.operations[0], "panel.a", haB2, false, true);
        CHECK(uim_runtime_session_submit_patch(sB2, &env, &ack) == uim_OK);
        fill_env(&env, sidB2, "doc-rev7-g2b", revB2, cmdB2++, 999u, tokB2, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_GESTURE_PREVIEW_OVERRIDE;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = haB2;
        env.operations[0].rect = (uim_Rect){1.0f, 1.0f, 20.0f, 20.0f};
        CHECK(uim_runtime_session_submit_patch(sB2, &env, &ack) == uim_OK);
        {
            size_t cnt = 0u;
            CHECK(uim_runtime_session_flush_pending(sB2, batch, 2u, &cnt) == uim_OK);
            CHECK(cnt == 2u);
            CHECK(batch[0].status == uim_ACK_REJECTED);
            CHECK(batch[1].status == uim_ACK_REJECTED);
            CHECK(uim_runtime_session_layout_revision(sB2) == revB2);
            CHECK(sB2->preview_count == UIM_EDIT_MAX_NODES);
        }
        CHECK(uim_runtime_session_shutdown(sB2) == uim_OK);
        uim_runtime_session_destroy(sB2);
        uim_component_manager_destroy(mB2);
    }
#undef env
#undef ack
#undef sync
}

static void t_rev7_g2_nomem(uim_PatchEnvelope *penv, uim_Ack *pack, uim_SyncResponse *psync) {
#define env (*penv)
#define ack (*pack)
#define sync (*psync)
    /* Frame flush NOMEM sweep: if any envelope fails, the whole frame stays
     * old (no partial apply, no partial dedup); otherwise it commits once. */
    {
        int fail_t;
        int rejected_frames = 0, accepted_frames = 0;
        for (fail_t = 0; fail_t <= 120; ++fail_t) {
            UIM_ComponentManager *mN = NULL;
            UIM_RuntimeSession *sN = NULL;
            uim_PageId pN = uim_PAGE_INVALID;
            char tokN[UIM_EDIT_TOKEN_CAP] = {0};
            uint64_t sidN, revN;
            uim_Ack nb[2];
            size_t cnt = 0u;

            CHECK(setup_document(&mN, &sN, &pN, "doc-rev7-g2n", 0u) == uim_OK);
            sidN = uim_runtime_session_id(sN);
            CHECK(acquire_lock(sN, "doc-rev7-g2n", "main", tokN, sizeof(tokN)) == uim_OK);
            CHECK(uim_edit_sync(sN, NULL, &sync) == uim_OK);
            revN = uim_runtime_session_layout_revision(sN);
            fill_env(&env, sidN, "doc-rev7-g2n", revN, 9300u + (uint64_t)fail_t, 0u, tokN, 1u);
            fill_visibility_op(&env.operations[0], "panel.a",
                               find_node(&sync, "panel.a")->handle, false, true);
            CHECK(uim_runtime_session_submit_patch(sN, &env, &ack) == uim_OK);
            fill_env(&env, sidN, "doc-rev7-g2n", revN, 9500u + (uint64_t)fail_t, 0u, tokN, 1u);
            memset(&env.operations[0], 0, sizeof(env.operations[0]));
            env.operations[0].op = uim_PATCH_OP_ADD_NODE;
            snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "atom.f");
            env.operations[0].component_id = uim_COMPONENT_LABEL;
            env.operations[0].rect = (uim_Rect){10.0f, 20.0f, 30.0f, 40.0f};
            env.operations[0].visible = true;
            env.operations[0].enabled = true;
            CHECK(uim_runtime_session_submit_patch(sN, &env, &ack) == uim_OK);

            /* Injection stays armed through the whole flush: when any envelope
             * fails, the frame rollback runs with the failure injection still
             * active and is an allocation-free snapshot takeover (no suspend
             * hook exists), so the rollback always completes with zero drift. */
            uim_test_alloc_fail_after(fail_t);
            CHECK(uim_runtime_session_flush_pending(sN, nb, 2u, &cnt) == uim_OK);
            uim_test_alloc_fail_after(-1);

            CHECK(cnt == 2u);
            if (nb[0].status == uim_ACK_ACCEPTED) {
                accepted_frames++;
                CHECK(nb[1].status == uim_ACK_ACCEPTED);
                CHECK(nb[0].accepted_revision == revN + 1u);
                CHECK(nb[1].accepted_revision == revN + 1u);
                CHECK(uim_runtime_session_layout_revision(sN) == revN + 1u);
                CHECK(uim_edit_sync(sN, NULL, &sync) == uim_OK);
                CHECK(find_node(&sync, "atom.f") != NULL);
            } else {
                rejected_frames++;
                CHECK(nb[1].status == uim_ACK_REJECTED);
                CHECK(uim_runtime_session_layout_revision(sN) == revN);
                CHECK(uim_edit_sync(sN, NULL, &sync) == uim_OK);
                CHECK(find_node(&sync, "atom.f") == NULL);
                CHECK(find_node(&sync, "panel.a") != NULL);
                /* No dedup record survived the rolled-back frame. */
                {
                    uim_Ack q;
                    CHECK(uim_edit_query_command(sN, 9300u + (uint64_t)fail_t, &q) == uim_ERR_NOT_FOUND);
                }
            }
            CHECK(uim_runtime_session_shutdown(sN) == uim_OK);
            uim_runtime_session_destroy(sN);
            uim_component_manager_destroy(mN);
        }
        CHECK(rejected_frames > 0);
        CHECK(accepted_frames > 0);
    }
#undef env
#undef ack
#undef sync
}

static void t_rev7_g3_structure(uim_PatchEnvelope *penv, uim_Ack *pack, uim_SyncResponse *psync) {
#define env (*penv)
#define ack (*pack)
#define sync (*psync)
    /* =====================================================================
     * Review closure 3: Pass1/Pass2 structural batch constraints
     * ===================================================================== */
    {
        UIM_ComponentManager *mC = NULL;
        UIM_RuntimeSession *sC = NULL;
        uim_PageId pC = uim_PAGE_INVALID, pSide = uim_PAGE_INVALID;
        uim_NodeId side_node = uim_NODE_INVALID;
        uim_NodeId naC = uim_NODE_INVALID, nbC = uim_NODE_INVALID;
        char tokC[UIM_EDIT_TOKEN_CAP] = {0};
        uint64_t sidC, revC, cmdC = 9600u;
        uim_Handle haC, hbC, hsC, hoC;
        uim_BoundsRecord bA_before, bA_after;

        CHECK(setup_document(&mC, &sC, &pC, "doc-rev7-g3", 0u) == uim_OK);
        CHECK(uim_page_create(mC, "side", &pSide) == uim_OK);
        {
            uim_NodeDesc d = {0};
            d.stable_key = "side.n";
            d.page_id = pSide;
            d.component_id = uim_COMPONENT_LABEL;
            d.local_rect = (uim_Rect){0.0f, 0.0f, 40.0f, 40.0f};
            d.visible = true;
            d.enabled = true;
            CHECK(uim_node_create(mC, &d, &side_node) == uim_OK);
        }
        sidC = uim_runtime_session_id(sC);
        CHECK(acquire_lock(sC, "doc-rev7-g3", "main", tokC, sizeof(tokC)) == uim_OK);
        CHECK(uim_runtime_session_instantiate_page(sC, pSide) == uim_OK);
        CHECK(uim_edit_sync(sC, NULL, &sync) == uim_OK);
        haC = find_node(&sync, "panel.a")->handle;
        hbC = find_node(&sync, "panel.b")->handle;

        /* Attach NUMERIC_FIELD to panel.a so the SET_PROPERTY variant has a
         * live instance to target. */
        revC = uim_runtime_session_layout_revision(sC);
        fill_env(&env, sidC, "doc-rev7-g3", revC, cmdC++, 0u, tokC, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_ATTACH_COMPONENT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = haC;
        env.operations[0].component_id = uim_COMPONENT_NUMERIC_FIELD;
        CHECK(uim_edit_apply_patch(sC, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);

        /* (a) [REMOVE_NODE panel.a, <op on panel.a>] must reject and leave the
         * surviving nodes untouched for every follow-up op kind. */
        {
            uim_Handle dummy;
            int variant;
            CHECK(uim_edit_sync(sC, NULL, &sync) == uim_OK);
            CHECK(uim_runtime_session_bounds(sC, "panel.a", &bA_before) == uim_OK);
            for (variant = 0; variant < 5; ++variant) {
                revC = uim_runtime_session_layout_revision(sC);
                fill_env(&env, sidC, "doc-rev7-g3", revC, cmdC++, 0u, tokC, 2u);
                memset(&env.operations[0], 0, sizeof(env.operations[0]));
                env.operations[0].op = uim_PATCH_OP_REMOVE_NODE;
                snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
                env.operations[0].handle = haC;
                memset(&env.operations[1], 0, sizeof(env.operations[1]));
                if (variant == 0) {
                    env.operations[1].op = uim_PATCH_OP_SET_RECT;
                    snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "panel.a");
                    env.operations[1].handle = haC;
                    env.operations[1].rect = (uim_Rect){1.0f, 2.0f, 3.0f, 4.0f};
                } else if (variant == 1) {
                    env.operations[1].op = uim_PATCH_OP_REPARENT;
                    snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "panel.a");
                    env.operations[1].handle = haC;
                    snprintf(env.operations[1].parent_id, sizeof(env.operations[1].parent_id), "%s", "panel.b");
                } else if (variant == 2) {
                    env.operations[1].op = uim_PATCH_OP_SET_COMPONENT_PROPERTY;
                    snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "panel.a");
                    env.operations[1].handle = haC;
                    env.operations[1].property_id = uim_PROPERTY_VALUE;
                    env.operations[1].value = uim_value_float(20.0);
                } else if (variant == 3) {
                    env.operations[1].op = uim_PATCH_OP_REMOVE_NODE;
                    snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "panel.a");
                    env.operations[1].handle = haC;
                } else {
                    /* Live sibling reparented under the removed node. */
                    env.operations[1].op = uim_PATCH_OP_REPARENT;
                    snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "panel.b");
                    env.operations[1].handle = hbC;
                    snprintf(env.operations[1].parent_id, sizeof(env.operations[1].parent_id), "%s", "panel.a");
                }
                dummy = haC; (void)dummy;
                CHECK(uim_edit_apply_patch(sC, &env, &ack) == uim_OK);
                CHECK(ack.status == uim_ACK_REJECTED);
                CHECK(uim_runtime_session_layout_revision(sC) == revC);
                CHECK(uim_edit_sync(sC, NULL, &sync) == uim_OK);
                CHECK(find_node(&sync, "panel.a") != NULL);
                CHECK(find_node(&sync, "panel.b") != NULL);
                CHECK(uim_runtime_session_bounds(sC, "panel.a", &bA_after) == uim_OK);
                CHECK(bA_after.rect.width == bA_before.rect.width);
                CHECK(bA_after.bounds_generation == bA_before.bounds_generation);
            }
        }

        /* (b) [REMOVE_PAGE side, <op on side.n>] rejects; the page survives. */
        {
            int variant;
            for (variant = 0; variant < 2; ++variant) {
                uim_PageId chk = uim_PAGE_INVALID;
                revC = uim_runtime_session_layout_revision(sC);
                fill_env(&env, sidC, "doc-rev7-g3", revC, cmdC++, 0u, tokC, 2u);
                memset(&env.operations[0], 0, sizeof(env.operations[0]));
                env.operations[0].op = uim_PATCH_OP_REMOVE_PAGE;
                snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "side");
                memset(&env.operations[1], 0, sizeof(env.operations[1]));
                if (variant == 0) {
                    env.operations[1].op = uim_PATCH_OP_SET_RECT;
                    snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "side.n");
                    env.operations[1].handle = find_node(&sync, "side.n")->handle;
                    env.operations[1].rect = (uim_Rect){5.0f, 5.0f, 9.0f, 9.0f};
                } else {
                    env.operations[1].op = uim_PATCH_OP_SET_VISIBILITY;
                    snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "side.n");
                    env.operations[1].handle = find_node(&sync, "side.n")->handle;
                    env.operations[1].visible = false;
                    env.operations[1].enabled = true;
                }
                CHECK(uim_edit_apply_patch(sC, &env, &ack) == uim_OK);
                CHECK(ack.status == uim_ACK_REJECTED);
                CHECK(uim_runtime_session_layout_revision(sC) == revC);
                CHECK(uim_page_find(mC, "side", &chk) == uim_OK);
                CHECK(uim_edit_sync(sC, NULL, &sync) == uim_OK);
                CHECK(find_node(&sync, "side.n") != NULL);
            }
        }
        hsC = find_node(&sync, "side.n")->handle;

        /* (c) Cross-page parent (REPARENT and ADD_NODE) rejected. */
        {
            revC = uim_runtime_session_layout_revision(sC);
            fill_env(&env, sidC, "doc-rev7-g3", revC, cmdC++, 0u, tokC, 1u);
            memset(&env.operations[0], 0, sizeof(env.operations[0]));
            env.operations[0].op = uim_PATCH_OP_REPARENT;
            snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.b");
            env.operations[0].handle = hbC;
            snprintf(env.operations[0].parent_id, sizeof(env.operations[0].parent_id), "%s", "side.n");
            CHECK(uim_edit_apply_patch(sC, &env, &ack) == uim_OK);
            CHECK(ack.status == uim_ACK_REJECTED);
            CHECK(uim_runtime_session_layout_revision(sC) == revC);

            fill_env(&env, sidC, "doc-rev7-g3", revC, cmdC++, 0u, tokC, 1u);
            memset(&env.operations[0], 0, sizeof(env.operations[0]));
            env.operations[0].op = uim_PATCH_OP_ADD_NODE;
            snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "x.cross");
            snprintf(env.operations[0].new_page_id, sizeof(env.operations[0].new_page_id), "%s", "main");
            snprintf(env.operations[0].parent_id, sizeof(env.operations[0].parent_id), "%s", "side.n");
            env.operations[0].component_id = uim_COMPONENT_LABEL;
            env.operations[0].rect = (uim_Rect){0.0f, 0.0f, 10.0f, 10.0f};
            CHECK(uim_edit_apply_patch(sC, &env, &ack) == uim_OK);
            CHECK(ack.status == uim_ACK_REJECTED);
            CHECK(uim_runtime_session_layout_revision(sC) == revC);

            fill_env(&env, sidC, "doc-rev7-g3", revC, cmdC++, 0u, tokC, 1u);
            memset(&env.operations[0], 0, sizeof(env.operations[0]));
            env.operations[0].op = uim_PATCH_OP_ADD_NODE;
            snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "x.cross2");
            snprintf(env.operations[0].new_page_id, sizeof(env.operations[0].new_page_id), "%s", "side");
            snprintf(env.operations[0].parent_id, sizeof(env.operations[0].parent_id), "%s", "panel.a");
            env.operations[0].component_id = uim_COMPONENT_LABEL;
            env.operations[0].rect = (uim_Rect){0.0f, 0.0f, 10.0f, 10.0f};
            CHECK(uim_edit_apply_patch(sC, &env, &ack) == uim_OK);
            CHECK(ack.status == uim_ACK_REJECTED);
            CHECK(uim_runtime_session_layout_revision(sC) == revC);
        }

        /* Build a parent chain: panel.b under panel.a. */
        revC = uim_runtime_session_layout_revision(sC);
        fill_env(&env, sidC, "doc-rev7-g3", revC, cmdC++, 0u, tokC, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_REPARENT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.b");
        env.operations[0].handle = hbC;
        snprintf(env.operations[0].parent_id, sizeof(env.operations[0].parent_id), "%s", "panel.a");
        CHECK(uim_edit_apply_patch(sC, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        revC = uim_runtime_session_layout_revision(sC);

        /* (d) Cycle detection through an in-batch rename of the parent key. */
        fill_env(&env, sidC, "doc-rev7-g3", revC, cmdC++, 0u, tokC, 2u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_SET_STABLE_KEY;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.b");
        env.operations[0].handle = hbC;
        snprintf(env.operations[0].stable_key, sizeof(env.operations[0].stable_key), "%s", "panel.bx");
        memset(&env.operations[1], 0, sizeof(env.operations[1]));
        env.operations[1].op = uim_PATCH_OP_REPARENT;
        snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "panel.a");
        env.operations[1].handle = haC;
        snprintf(env.operations[1].parent_id, sizeof(env.operations[1].parent_id), "%s", "panel.bx");
        CHECK(uim_edit_apply_patch(sC, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);
        CHECK(uim_runtime_session_layout_revision(sC) == revC);
        CHECK(uim_edit_sync(sC, NULL, &sync) == uim_OK);
        CHECK(find_node(&sync, "panel.b") != NULL);

        /* Cycle through an in-batch ADD_NODE parent. */
        fill_env(&env, sidC, "doc-rev7-g3", revC, cmdC++, 0u, tokC, 2u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_ADD_NODE;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "n.child");
        snprintf(env.operations[0].parent_id, sizeof(env.operations[0].parent_id), "%s", "panel.a");
        env.operations[0].component_id = uim_COMPONENT_LABEL;
        env.operations[0].rect = (uim_Rect){0.0f, 0.0f, 20.0f, 20.0f};
        memset(&env.operations[1], 0, sizeof(env.operations[1]));
        env.operations[1].op = uim_PATCH_OP_REPARENT;
        snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "panel.a");
        env.operations[1].handle = haC;
        snprintf(env.operations[1].parent_id, sizeof(env.operations[1].parent_id), "%s", "n.child");
        CHECK(uim_edit_apply_patch(sC, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);
        CHECK(uim_runtime_session_layout_revision(sC) == revC);

        /* ADD_NODE whose parent was removed earlier in the same batch. */
        fill_env(&env, sidC, "doc-rev7-g3", revC, cmdC++, 0u, tokC, 2u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_REMOVE_NODE;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = haC;
        memset(&env.operations[1], 0, sizeof(env.operations[1]));
        env.operations[1].op = uim_PATCH_OP_ADD_NODE;
        snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "n.orphan");
        snprintf(env.operations[1].parent_id, sizeof(env.operations[1].parent_id), "%s", "panel.a");
        env.operations[1].component_id = uim_COMPONENT_LABEL;
        env.operations[1].rect = (uim_Rect){0.0f, 0.0f, 20.0f, 20.0f};
        CHECK(uim_edit_apply_patch(sC, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);
        CHECK(uim_runtime_session_layout_revision(sC) == revC);

        /* (e) Stable key uniqueness is document-wide: a key owned by another
         * page (side.n) is rejected; a key released by an in-batch remove is
         * accepted for reuse. */
        fill_env(&env, sidC, "doc-rev7-g3", revC, cmdC++, 0u, tokC, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_SET_STABLE_KEY;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.b");
        env.operations[0].handle = hbC;
        snprintf(env.operations[0].stable_key, sizeof(env.operations[0].stable_key), "%s", "side.n");
        CHECK(uim_edit_apply_patch(sC, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);
        CHECK(uim_runtime_session_layout_revision(sC) == revC);

        fill_env(&env, sidC, "doc-rev7-g3", revC, cmdC++, 0u, tokC, 2u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_REMOVE_NODE;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.b");
        env.operations[0].handle = hbC;
        memset(&env.operations[1], 0, sizeof(env.operations[1]));
        env.operations[1].op = uim_PATCH_OP_SET_STABLE_KEY;
        snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "panel.a");
        env.operations[1].handle = haC;
        snprintf(env.operations[1].stable_key, sizeof(env.operations[1].stable_key), "%s", "panel.b");
        CHECK(uim_edit_apply_patch(sC, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        CHECK(ack.accepted_revision == revC + 1u);
        CHECK(uim_edit_sync(sC, NULL, &sync) == uim_OK);
        CHECK(find_node(&sync, "panel.b") != NULL);
        CHECK(find_node(&sync, "panel.a") == NULL);
        hoC = haC; (void)hoC; (void)hsC;

        CHECK(uim_runtime_session_shutdown(sC) == uim_OK);
        uim_runtime_session_destroy(sC);
        uim_component_manager_destroy(mC);
    }
#undef env
#undef ack
#undef sync
}

static void t_rev7_g3_layout_sync(uim_PatchEnvelope *penv, uim_Ack *pack, uim_SyncResponse *psync) {
#define env (*penv)
#define ack (*pack)
#define sync (*psync)
    /* Layout resolution: anchored children sync after parent SET_RECT, and a
     * failing resolve rolls the whole envelope back with zero modification. */
    {
        UIM_ComponentManager *mD = NULL;
        UIM_RuntimeSession *sD = NULL;
        uim_PageId pD = uim_PAGE_INVALID;
        char tokD[UIM_EDIT_TOKEN_CAP] = {0};
        uint64_t sidD, revD, cmdD = 9700u;
        uim_Handle haD, hbD;
        uim_BoundsRecord bChild0, bChild1, bParent0, bParent1;

        CHECK(setup_document(&mD, &sD, &pD, "doc-rev7-g3r", 0u) == uim_OK);
        sidD = uim_runtime_session_id(sD);
        CHECK(acquire_lock(sD, "doc-rev7-g3r", "main", tokD, sizeof(tokD)) == uim_OK);
        CHECK(uim_edit_sync(sD, NULL, &sync) == uim_OK);
        haD = find_node(&sync, "panel.a")->handle;
        hbD = find_node(&sync, "panel.b")->handle;

        /* panel.b under panel.a, anchored to the whole parent area with a
         * 10px inset on every side. */
        revD = uim_runtime_session_layout_revision(sD);
        fill_env(&env, sidD, "doc-rev7-g3r", revD, cmdD++, 0u, tokD, 2u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_REPARENT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.b");
        env.operations[0].handle = hbD;
        snprintf(env.operations[0].parent_id, sizeof(env.operations[0].parent_id), "%s", "panel.a");
        memset(&env.operations[1], 0, sizeof(env.operations[1]));
        env.operations[1].op = uim_PATCH_OP_SET_CONSTRAINT;
        snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "panel.b");
        env.operations[1].handle = hbD;
        env.operations[1].constraints.enabled = true;
        env.operations[1].constraints.anchor_max_x = 1.0f;
        env.operations[1].constraints.anchor_max_y = 1.0f;
        env.operations[1].constraints.offset_left = 10.0f;
        env.operations[1].constraints.offset_top = 10.0f;
        env.operations[1].constraints.offset_right = 10.0f;
        env.operations[1].constraints.offset_bottom = 10.0f;
        CHECK(uim_edit_apply_patch(sD, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        CHECK(uim_runtime_session_bounds(sD, "panel.b", &bChild0) == uim_OK);
        CHECK(fabsf(bChild0.rect.x - 10.0f) < 1e-3f);
        CHECK(fabsf(bChild0.rect.width - 80.0f) < 1e-3f);

        /* Parent SET_RECT: the anchored child (non-target) is re-resolved and
         * synced; both bounds generations bump exactly once per envelope. */
        revD = uim_runtime_session_layout_revision(sD);
        CHECK(uim_runtime_session_bounds(sD, "panel.a", &bParent0) == uim_OK);
        fill_env(&env, sidD, "doc-rev7-g3r", revD, cmdD++, 0u, tokD, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_SET_RECT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = haD;
        env.operations[0].rect = (uim_Rect){0.0f, 0.0f, 200.0f, 150.0f};
        CHECK(uim_edit_apply_patch(sD, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        CHECK(uim_runtime_session_bounds(sD, "panel.b", &bChild1) == uim_OK);
        CHECK(fabsf(bChild1.rect.x - 10.0f) < 1e-3f);
        CHECK(fabsf(bChild1.rect.width - 180.0f) < 1e-3f);
        CHECK(fabsf(bChild1.rect.height - 130.0f) < 1e-3f);
        CHECK(bChild1.bounds_generation == bChild0.bounds_generation + 1u);
        CHECK(uim_runtime_session_bounds(sD, "panel.a", &bParent1) == uim_OK);
        CHECK(bParent1.bounds_generation == bParent0.bounds_generation + 1u);

        /* Failing layout resolve: child anchored with a huge negative right
         * offset; a 3e38 parent width overflows the child's resolved rect
         * (non-finite) -> RANGE -> whole envelope rolled back. */
        revD = uim_runtime_session_layout_revision(sD);
        fill_env(&env, sidD, "doc-rev7-g3r", revD, cmdD++, 0u, tokD, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_SET_CONSTRAINT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.b");
        env.operations[0].handle = hbD;
        env.operations[0].constraints.enabled = true;
        env.operations[0].constraints.anchor_max_x = 1.0f;
        env.operations[0].constraints.anchor_max_y = 1.0f;
        env.operations[0].constraints.offset_right = -1.0e38f;
        CHECK(uim_edit_apply_patch(sD, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        revD = uim_runtime_session_layout_revision(sD);
        CHECK(uim_runtime_session_bounds(sD, "panel.a", &bParent0) == uim_OK);
        CHECK(uim_runtime_session_bounds(sD, "panel.b", &bChild0) == uim_OK);
        fill_env(&env, sidD, "doc-rev7-g3r", revD, cmdD++, 0u, tokD, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_SET_RECT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = haD;
        env.operations[0].rect = (uim_Rect){0.0f, 0.0f, 3.0e38f, 100.0f};
        CHECK(uim_edit_apply_patch(sD, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);
        CHECK(uim_runtime_session_layout_revision(sD) == revD);
        CHECK(uim_runtime_session_bounds(sD, "panel.a", &bParent1) == uim_OK);
        CHECK(bParent1.rect.width == bParent0.rect.width);
        CHECK(bParent1.bounds_generation == bParent0.bounds_generation);
        CHECK(uim_runtime_session_bounds(sD, "panel.b", &bChild1) == uim_OK);
        CHECK(bChild1.rect.width == bChild0.rect.width);
        CHECK(bChild1.bounds_generation == bChild0.bounds_generation);

        CHECK(uim_runtime_session_shutdown(sD) == uim_OK);
        uim_runtime_session_destroy(sD);
        uim_component_manager_destroy(mD);
    }
#undef env
#undef ack
#undef sync
}

static void t_rev7_g3_remove_page_cleanup(uim_PatchEnvelope *penv, uim_Ack *pack, uim_SyncResponse *psync) {
#define env (*penv)
#define ack (*pack)
#define sync (*psync)
    /* REMOVE_PAGE cleans selection and preview entries of the page nodes. */
    {
        UIM_ComponentManager *mE = NULL;
        UIM_RuntimeSession *sE = NULL;
        uim_PageId pE = uim_PAGE_INVALID, pSideE = uim_PAGE_INVALID;
        uim_NodeId snE = uim_NODE_INVALID;
        char tokE[UIM_EDIT_TOKEN_CAP] = {0};
        uint64_t sidE, revE, cmdE = 9750u;
        uim_Handle hsE;

        CHECK(setup_document(&mE, &sE, &pE, "doc-rev7-g3p", 0u) == uim_OK);
        CHECK(uim_page_create(mE, "side", &pSideE) == uim_OK);
        {
            uim_NodeDesc d = {0};
            d.stable_key = "side.k";
            d.page_id = pSideE;
            d.component_id = uim_COMPONENT_LABEL;
            d.local_rect = (uim_Rect){0.0f, 0.0f, 30.0f, 30.0f};
            d.visible = true;
            d.enabled = true;
            CHECK(uim_node_create(mE, &d, &snE) == uim_OK);
        }
        sidE = uim_runtime_session_id(sE);
        CHECK(acquire_lock(sE, "doc-rev7-g3p", "main", tokE, sizeof(tokE)) == uim_OK);
        CHECK(uim_runtime_session_instantiate_page(sE, pSideE) == uim_OK);
        CHECK(uim_edit_sync(sE, NULL, &sync) == uim_OK);
        hsE = find_node(&sync, "side.k")->handle;
        CHECK(uim_runtime_session_set_selection(sE, pSideE, &snE, 1u) == uim_OK);
        revE = uim_runtime_session_layout_revision(sE);
        fill_env(&env, sidE, "doc-rev7-g3p", revE, cmdE++, 55u, tokE, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_GESTURE_PREVIEW_OVERRIDE;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "side.k");
        env.operations[0].handle = hsE;
        env.operations[0].rect = (uim_Rect){1.0f, 1.0f, 20.0f, 20.0f};
        CHECK(uim_edit_apply_patch(sE, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && ack.preview);
        CHECK(sE->preview_count == 1u);

        revE = uim_runtime_session_layout_revision(sE);
        fill_env(&env, sidE, "doc-rev7-g3p", revE, cmdE++, 0u, tokE, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_REMOVE_PAGE;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "side");
        CHECK(uim_edit_apply_patch(sE, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        CHECK(ack.accepted_revision == revE + 1u);
        CHECK(uim_runtime_session_get_selection(sE, &sync.selection) == uim_OK);
        CHECK(sync.selection.count == 0u);
        CHECK(sE->preview_count == 0u);
        CHECK(uim_edit_sync(sE, NULL, &sync) == uim_OK);
        CHECK(find_node(&sync, "side.k") == NULL);

        CHECK(uim_runtime_session_shutdown(sE) == uim_OK);
        uim_runtime_session_destroy(sE);
        uim_component_manager_destroy(mE);
    }
#undef env
#undef ack
#undef sync
}

static void t_rev7_g4_preview(uim_PatchEnvelope *penv, uim_Ack *pack, uim_SyncResponse *psync) {
#define env (*penv)
#define ack (*pack)
#define sync (*psync)
    /* =====================================================================
     * Review closure 4: preview completeness and slot lifecycle
     * ===================================================================== */
    {
        UIM_ComponentManager *mP = NULL;
        UIM_RuntimeSession *sP = NULL;
        uim_PageId pP = uim_PAGE_INVALID;
        char tokP[UIM_EDIT_TOKEN_CAP] = {0};
        uint64_t sidP, revP, cmdP = 9800u;
        uim_Handle haP;

        CHECK(setup_document(&mP, &sP, &pP, "doc-rev7-g4", 0u) == uim_OK);
        sidP = uim_runtime_session_id(sP);
        CHECK(acquire_lock(sP, "doc-rev7-g4", "main", tokP, sizeof(tokP)) == uim_OK);
        CHECK(uim_edit_sync(sP, NULL, &sync) == uim_OK);
        haP = find_node(&sync, "panel.a")->handle;
        revP = uim_runtime_session_layout_revision(sP);

        /* (a) Fill all preview slots, then [ADD_NODE atom.x, preview]: the
         * envelope is rejected, atom.x never exists, revision unchanged. */
        {
            uint64_t g;
            for (g = 1u; g <= (uint64_t)UIM_EDIT_MAX_NODES; ++g) {
                fill_env(&env, sidP, "doc-rev7-g4", revP, cmdP++, g, tokP, 1u);
                memset(&env.operations[0], 0, sizeof(env.operations[0]));
                env.operations[0].op = uim_PATCH_OP_GESTURE_PREVIEW_OVERRIDE;
                snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
                env.operations[0].handle = haP;
                env.operations[0].rect = (uim_Rect){0.0f, 0.0f, 5.0f, 5.0f};
                CHECK(uim_edit_apply_patch(sP, &env, &ack) == uim_OK);
                CHECK(ack.status == uim_ACK_ACCEPTED && ack.preview);
            }
            CHECK(sP->preview_count == UIM_EDIT_MAX_NODES);
            revP = uim_runtime_session_layout_revision(sP);
            fill_env(&env, sidP, "doc-rev7-g4", revP, cmdP++, 999u, tokP, 2u);
            memset(&env.operations[0], 0, sizeof(env.operations[0]));
            env.operations[0].op = uim_PATCH_OP_ADD_NODE;
            snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "atom.x");
            env.operations[0].component_id = uim_COMPONENT_LABEL;
            env.operations[0].rect = (uim_Rect){10.0f, 10.0f, 20.0f, 20.0f};
            env.operations[0].visible = true;
            env.operations[0].enabled = true;
            memset(&env.operations[1], 0, sizeof(env.operations[1]));
            env.operations[1].op = uim_PATCH_OP_GESTURE_PREVIEW_OVERRIDE;
            snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "panel.a");
            env.operations[1].handle = haP;
            env.operations[1].rect = (uim_Rect){1.0f, 1.0f, 9.0f, 9.0f};
            CHECK(uim_edit_apply_patch(sP, &env, &ack) == uim_OK);
            CHECK(ack.status == uim_ACK_REJECTED);
            CHECK(uim_runtime_session_layout_revision(sP) == revP);
            CHECK(uim_edit_sync(sP, NULL, &sync) == uim_OK);
            CHECK(find_node(&sync, "atom.x") == NULL);
            CHECK(sP->preview_count == UIM_EDIT_MAX_NODES);
        }

        /* (b) NaN / negative-size preview and invalid preview constraints
         * are rejected before touching the preview table. */
        {
            uim_Handle dummy = haP;
            revP = uim_runtime_session_layout_revision(sP);
            fill_env(&env, sidP, "doc-rev7-g4", revP, cmdP++, 2001u, tokP, 1u);
            memset(&env.operations[0], 0, sizeof(env.operations[0]));
            env.operations[0].op = uim_PATCH_OP_GESTURE_PREVIEW_OVERRIDE;
            snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.b");
            env.operations[0].handle = dummy;
            env.operations[0].rect = (uim_Rect){0.0f, 0.0f, NAN, 10.0f};
            CHECK(uim_edit_apply_patch(sP, &env, &ack) == uim_OK);
            CHECK(ack.status == uim_ACK_REJECTED);

            env.operations[0].rect = (uim_Rect){0.0f, 0.0f, -5.0f, 10.0f};
            CHECK(uim_edit_apply_patch(sP, &env, &ack) == uim_OK);
            CHECK(ack.status == uim_ACK_REJECTED);

            env.operations[0].rect = (uim_Rect){0.0f, 0.0f, 10.0f, 10.0f};
            env.operations[0].constraints.enabled = true;
            env.operations[0].constraints.anchor_min_x = 2.0f;
            CHECK(uim_edit_apply_patch(sP, &env, &ack) == uim_OK);
            CHECK(ack.status == uim_ACK_REJECTED);
            CHECK(sP->preview_count == UIM_EDIT_MAX_NODES);
        }

        CHECK(uim_runtime_session_shutdown(sP) == uim_OK);
        uim_runtime_session_destroy(sP);
        uim_component_manager_destroy(mP);
    }
#undef env
#undef ack
#undef sync
}

static void t_rev7_g4_mixed_rollback(uim_PatchEnvelope *penv, uim_Ack *pack, uim_SyncResponse *psync) {
#define env (*penv)
#define ack (*pack)
#define sync (*psync)
    /* Mixed batch: preview mutated first then a Pass2 failure restores the
     * preview table field-by-field. */
    {
        UIM_ComponentManager *mX = NULL;
        UIM_RuntimeSession *sX = NULL;
        uim_PageId pX = uim_PAGE_INVALID;
        char tokX[UIM_EDIT_TOKEN_CAP] = {0};
        uint64_t sidX, revX, cmdX = 9810u;
        uim_Handle haX, hbX;
        UIM_PreviewEntry prev_snap[UIM_EDIT_MAX_NODES];
        size_t prev_count_snap;
        uim_BoundsRecord bBefore, bAfter;

        CHECK(setup_document(&mX, &sX, &pX, "doc-rev7-g4m", 0u) == uim_OK);
        sidX = uim_runtime_session_id(sX);
        CHECK(acquire_lock(sX, "doc-rev7-g4m", "main", tokX, sizeof(tokX)) == uim_OK);
        CHECK(uim_edit_sync(sX, NULL, &sync) == uim_OK);
        haX = find_node(&sync, "panel.a")->handle;
        hbX = find_node(&sync, "panel.b")->handle;

        /* Give panel.b an overflowing constraint; then a huge parent width makes
         * the layout resolve fail in Pass2 after the preview op mutated state. */
        revX = uim_runtime_session_layout_revision(sX);
        fill_env(&env, sidX, "doc-rev7-g4m", revX, cmdX++, 0u, tokX, 2u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_REPARENT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.b");
        env.operations[0].handle = hbX;
        snprintf(env.operations[0].parent_id, sizeof(env.operations[0].parent_id), "%s", "panel.a");
        memset(&env.operations[1], 0, sizeof(env.operations[1]));
        env.operations[1].op = uim_PATCH_OP_SET_CONSTRAINT;
        snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "panel.b");
        env.operations[1].handle = hbX;
        env.operations[1].constraints.enabled = true;
        env.operations[1].constraints.anchor_max_x = 1.0f;
        env.operations[1].constraints.anchor_max_y = 1.0f;
        env.operations[1].constraints.offset_right = -1.0e38f;
        CHECK(uim_edit_apply_patch(sX, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);

        prev_count_snap = sX->preview_count;
        memcpy(prev_snap, sX->previews, sizeof(prev_snap));
        revX = uim_runtime_session_layout_revision(sX);
        CHECK(uim_runtime_session_bounds(sX, "panel.a", &bBefore) == uim_OK);
        fill_env(&env, sidX, "doc-rev7-g4m", revX, cmdX++, 77u, tokX, 2u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_GESTURE_PREVIEW_OVERRIDE;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = haX;
        env.operations[0].rect = (uim_Rect){5.0f, 5.0f, 60.0f, 60.0f};
        memset(&env.operations[1], 0, sizeof(env.operations[1]));
        env.operations[1].op = uim_PATCH_OP_SET_RECT;
        snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "panel.a");
        env.operations[1].handle = haX;
        env.operations[1].rect = (uim_Rect){0.0f, 0.0f, 3.0e38f, 100.0f};
        CHECK(uim_edit_apply_patch(sX, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);
        CHECK(uim_runtime_session_layout_revision(sX) == revX);
        CHECK(sX->preview_count == prev_count_snap);
        CHECK(memcmp(sX->previews, prev_snap, sizeof(prev_snap)) == 0);
        CHECK(uim_runtime_session_bounds(sX, "panel.a", &bAfter) == uim_OK);
        CHECK(bAfter.rect.width == bBefore.rect.width);
        CHECK(bAfter.bounds_generation == bBefore.bounds_generation);

        CHECK(uim_runtime_session_shutdown(sX) == uim_OK);
        uim_runtime_session_destroy(sX);
        uim_component_manager_destroy(mX);
    }
#undef env
#undef ack
#undef sync
}

static void t_rev7_g4_gesture_slots(uim_PatchEnvelope *penv, uim_Ack *pack, uim_SyncResponse *psync) {
#define env (*penv)
#define ack (*pack)
#define sync (*psync)
    /* Gesture begin/cancel/commit slot lifecycle: slots are reclaimed, repeated
     * rounds never exhaust the table, begin rejects while a gesture is active,
     * commit drops the gesture previews. */
    {
        UIM_ComponentManager *mG = NULL;
        UIM_RuntimeSession *sG = NULL;
        uim_PageId pG = uim_PAGE_INVALID;
        char tokG[UIM_EDIT_TOKEN_CAP] = {0};
        uint64_t sidG, revG, cmdG = 9850u;
        uim_Handle haG;
        int round;

        CHECK(setup_document(&mG, &sG, &pG, "doc-rev7-g4g", 0u) == uim_OK);
        sidG = uim_runtime_session_id(sG);
        CHECK(acquire_lock(sG, "doc-rev7-g4g", "main", tokG, sizeof(tokG)) == uim_OK);
        CHECK(uim_edit_sync(sG, NULL, &sync) == uim_OK);
        haG = find_node(&sync, "panel.a")->handle;

        for (round = 0; round < 200; ++round) {
            uint64_t g = 3000u + (uint64_t)round;
            revG = uim_runtime_session_layout_revision(sG);
            CHECK(uim_edit_gesture_begin(sG, g, revG, tokG, &ack) == uim_OK);
            CHECK(ack.status == uim_ACK_ACCEPTED);
            fill_env(&env, sidG, "doc-rev7-g4g", revG, cmdG++, g, tokG, 1u);
            memset(&env.operations[0], 0, sizeof(env.operations[0]));
            env.operations[0].op = uim_PATCH_OP_GESTURE_PREVIEW_OVERRIDE;
            snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
            env.operations[0].handle = haG;
            env.operations[0].rect = (uim_Rect){1.0f, 1.0f, 30.0f, 30.0f};
            CHECK(uim_edit_apply_patch(sG, &env, &ack) == uim_OK);
            CHECK(ack.status == uim_ACK_ACCEPTED && ack.preview);
            CHECK(sG->preview_count == 1u);
            CHECK(uim_edit_cancel_gesture(sG, g) == uim_OK);
            CHECK(sG->preview_count == 0u);
            CHECK(!sG->gesture_active);
        }
        /* begin while another gesture is active is refused explicitly. */
        revG = uim_runtime_session_layout_revision(sG);
        CHECK(uim_edit_gesture_begin(sG, 4101u, revG, tokG, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        CHECK(uim_edit_gesture_begin(sG, 4102u, revG, tokG, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);
        CHECK(sG->active_gesture == 4101u);
        CHECK(uim_edit_cancel_gesture(sG, 4101u) == uim_OK);

        /* commit clears every preview of the gesture and advances revision. */
        CHECK(uim_edit_gesture_begin(sG, 4200u, revG, tokG, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        fill_env(&env, sidG, "doc-rev7-g4g", revG, cmdG++, 4200u, tokG, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_GESTURE_PREVIEW_OVERRIDE;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = haG;
        env.operations[0].rect = (uim_Rect){2.0f, 2.0f, 40.0f, 40.0f};
        CHECK(uim_edit_apply_patch(sG, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && ack.preview);
        CHECK(sG->preview_count == 1u);
        fill_env(&env, sidG, "doc-rev7-g4g", revG, cmdG++, 4200u, tokG, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_SET_VISIBILITY;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = haG;
        env.operations[0].visible = false;
        env.operations[0].enabled = true;
        CHECK(uim_edit_gesture_commit(sG, 4200u, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED && !ack.noop);
        CHECK(ack.accepted_revision == revG + 1u);
        CHECK(sG->preview_count == 0u);
        CHECK(!sG->gesture_active);
        revG = uim_runtime_session_layout_revision(sG);
        CHECK(uim_edit_cancel_gesture(sG, 4200u) == uim_ERR_NOT_FOUND);

        CHECK(uim_runtime_session_shutdown(sG) == uim_OK);
        uim_runtime_session_destroy(sG);
        uim_component_manager_destroy(mG);
    }
#undef env
#undef ack
#undef sync
}

static void t_rev7_g5_snapshot_oom(uim_PatchEnvelope *penv, uim_Ack *pack, uim_SyncResponse *psync) {
#define env (*penv)
#define ack (*pack)
#define sync (*psync)
    /* =====================================================================
     * Review closure 5: snapshot / restore OOM safety with full injection
     * ===================================================================== */
    {
        UIM_ComponentManager *mS = NULL;
        uim_PageId pgS = uim_PAGE_INVALID;
        uim_NodeId n1S = uim_NODE_INVALID, n2S = uim_NODE_INVALID, addS = uim_NODE_INVALID;
        uim_ComponentInstanceId instS = uim_COMPONENT_INSTANCE_INVALID;
        uim_NodeInfo ni;
        int snap_nomem = 0, snap_ok = 0;
        int t;

        CHECK(uim_component_manager_create(NULL, &mS) == uim_OK);
        CHECK(uim_page_create(mS, "main", &pgS) == uim_OK);
        {
            uim_NodeDesc d = {0};
            d.stable_key = "s.one";
            d.page_id = pgS;
            d.component_id = uim_COMPONENT_NUMERIC_FIELD;
            d.local_rect = (uim_Rect){1.0f, 2.0f, 30.0f, 40.0f};
            d.visible = true;
            d.enabled = true;
            d.style_token = "style.one";
            d.action_binding = "bind.one";
            CHECK(uim_node_create(mS, &d, &n1S) == uim_OK);
            d.stable_key = "s.two";
            d.parent_id = n1S;
            d.local_rect = (uim_Rect){5.0f, 6.0f, 70.0f, 80.0f};
            CHECK(uim_node_create(mS, &d, &n2S) == uim_OK);
        }
        CHECK(uim_component_instance_attach(mS, n1S, uim_COMPONENT_NUMERIC_FIELD, 1u, &instS) == uim_OK);
        CHECK(uim_component_instance_set_property(mS, instS, uim_PROPERTY_VALUE, uim_value_float(60.0)) == uim_OK);
        CHECK(uim_component_instance_set_property(mS, instS, uim_PROPERTY_TEXT, uim_value_string("hello", 5u)) == uim_OK);

        /* (a) Snapshot allocation-failure sweep: every allocation point fails
         * cleanly with NOMEM; the manager stays readable, operable, and still
         * holds its data. */
        for (t = 0; t < 400; ++t) {
            UIM_ManagerSnapshot *sp = NULL;
            uim_Result sr;
            uim_test_alloc_fail_after(t);
            sr = uim_manager_snapshot(mS, &sp);
            uim_test_alloc_fail_after(-1);
            if (sr == uim_OK) {
                CHECK(sp != NULL);
                uim_manager_snapshot_free(sp);
                snap_ok = 1;
                break;
            }
            CHECK(sr == uim_ERR_NOMEM);
            CHECK(sp == NULL);
            snap_nomem++;
            /* Manager remains readable and operable after each failed snapshot. */
            CHECK(uim_node_get(mS, n1S, &ni) == uim_OK);
            CHECK(ni.local_rect.width == 30.0f);
            CHECK(uim_node_set_z_order(mS, n1S, 9) == uim_OK);
            CHECK(uim_node_get(mS, n1S, &ni) == uim_OK);
            CHECK(ni.z_order == 9);
            CHECK(uim_node_set_z_order(mS, n1S, 0) == uim_OK);
        }
        CHECK(snap_ok == 1);
        CHECK(snap_nomem > 0);

        /* (b) Restore allocation-failure sweep: a failed restore leaves the
         * manager completely intact (still the pre-restore mutated state), and
         * the next attempt succeeds; after success the snapshot state is back. */
        {
            UIM_ManagerSnapshot *good = NULL;
            int rest_nomem = 0, restored = 0;
            CHECK(uim_manager_snapshot(mS, &good) == uim_OK);
            /* Mutate the manager to a distinctly different state. */
            CHECK(uim_node_set_rect(mS, n1S, (uim_Rect){11.0f, 12.0f, 33.0f, 44.0f}) == uim_OK);
            {
                uim_NodeDesc d = {0};
                d.stable_key = "s.added";
                d.page_id = pgS;
                d.component_id = uim_COMPONENT_LABEL;
                d.local_rect = (uim_Rect){0.0f, 0.0f, 10.0f, 10.0f};
                d.visible = true;
                d.enabled = true;
                CHECK(uim_node_create(mS, &d, &addS) == uim_OK);
            }
            CHECK(uim_component_instance_set_property(mS, instS, uim_PROPERTY_VALUE, uim_value_float(77.0)) == uim_OK);

            for (t = 0; t < 400; ++t) {
                uim_Result rr;
                uim_test_alloc_fail_after(t);
                rr = uim_manager_restore(mS, good);
                uim_test_alloc_fail_after(-1);
                if (rr == uim_OK) { restored = 1; break; }
                CHECK(rr == uim_ERR_NOMEM);
                rest_nomem++;
                /* Failed restore keeps the pre-restore (mutated) manager whole. */
                CHECK(uim_node_get(mS, n1S, &ni) == uim_OK);
                CHECK(ni.local_rect.width == 33.0f);
                CHECK(uim_node_get(mS, addS, &ni) == uim_OK);
                CHECK(uim_node_set_z_order(mS, n2S, 4) == uim_OK);
                CHECK(uim_node_get(mS, n2S, &ni) == uim_OK);
                CHECK(ni.z_order == 4);
                CHECK(uim_node_set_z_order(mS, n2S, 0) == uim_OK);
            }
            CHECK(restored == 1);
            CHECK(rest_nomem > 0);
            /* Snapshot state is back: node rect, no added node, property value. */
            CHECK(uim_node_get(mS, n1S, &ni) == uim_OK);
            CHECK(ni.local_rect.width == 30.0f);
            CHECK(uim_node_get(mS, addS, &ni) == uim_ERR_NOT_FOUND);
            {
                uim_Value v;
                CHECK(uim_component_instance_get_property(mS, instS, uim_PROPERTY_VALUE, &v) == uim_OK);
                CHECK(v.as.real == 60.0);
            }
            /* Manager remains usable and destroyable after the restore. */
            CHECK(uim_node_set_visible(mS, n1S, false) == uim_OK);
            uim_manager_snapshot_free(good);
        }

        /* (c) Hand-built partial snapshots must free safely (NULL arrays with
         * nonzero counts, partially filled arrays). */
        {
            UIM_ManagerSnapshot *p1 = (UIM_ManagerSnapshot *)calloc(1u, sizeof(*p1));
            UIM_ManagerSnapshot *p2 = (UIM_ManagerSnapshot *)calloc(1u, sizeof(*p2));
            CHECK(p1 != NULL && p2 != NULL);
            p1->page_count = 5u; p1->node_count = 7u; p1->inst_count = 9u;
            p1->pages = NULL; p1->nodes = NULL; p1->instances = NULL;
            uim_manager_snapshot_free(p1);
            p2->page_count = 2u; p2->pages_filled = 1u;
            p2->pages = (Page *)calloc(2u, sizeof(Page));
            CHECK(p2->pages != NULL);
            if (p2->pages != NULL) {
                p2->pages[0].id = 1u;
                p2->pages[0].key = (char *)malloc(4u);
                CHECK(p2->pages[0].key != NULL);
                if (p2->pages[0].key != NULL) memcpy(p2->pages[0].key, "key", 4u);
            }
            p2->node_count = 0u; p2->nodes = NULL;
            p2->inst_count = 1u; p2->inst_filled = 0u; p2->instances = NULL;
            uim_manager_snapshot_free(p2);
        }
        uim_component_manager_destroy(mS);
        (void)pgS; (void)n2S; (void)addS;

        /* (d) Apply-path NOMEM sweep now also covers snapshot allocations:
         * every threshold either accepts the batch atomically or leaves the
         * manager unchanged and usable. */
        {
        int rejected = 0, accepted = 0;
        for (t = 0; t < 160; ++t) {
            UIM_ComponentManager *mT = NULL;
            UIM_RuntimeSession *sT = NULL;
            uim_PageId pT = uim_PAGE_INVALID;
            char tokT[UIM_EDIT_TOKEN_CAP] = {0};
            uint64_t sidT, revT;

            CHECK(setup_document(&mT, &sT, &pT, "doc-rev7-g5", 0u) == uim_OK);
            sidT = uim_runtime_session_id(sT);
            CHECK(acquire_lock(sT, "doc-rev7-g5", "main", tokT, sizeof(tokT)) == uim_OK);
            CHECK(uim_edit_sync(sT, NULL, &sync) == uim_OK);
            revT = uim_runtime_session_layout_revision(sT);
            fill_env(&env, sidT, "doc-rev7-g5", revT, 9900u + (uint64_t)t, 0u, tokT, 2u);
            memset(&env.operations[0], 0, sizeof(env.operations[0]));
            env.operations[0].op = uim_PATCH_OP_ADD_NODE;
            snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "gx.one");
            env.operations[0].component_id = uim_COMPONENT_LABEL;
            env.operations[0].rect = (uim_Rect){5.0f, 6.0f, 7.0f, 8.0f};
            env.operations[0].visible = true;
            env.operations[0].enabled = true;
            memset(&env.operations[1], 0, sizeof(env.operations[1]));
            env.operations[1].op = uim_PATCH_OP_ADD_NODE;
            snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "gx.two");
            env.operations[1].component_id = uim_COMPONENT_LABEL;
            env.operations[1].rect = (uim_Rect){9.0f, 10.0f, 11.0f, 12.0f};
            env.operations[1].visible = true;
            env.operations[1].enabled = true;

            /* Injection stays armed through apply: a NOMEM failure after the
             * manager was mutated rolls back by allocation-free snapshot
             * takeover with the injection still active (there is no suspend
             * hook), so the rollback succeeds and the state has zero drift. */
            uim_test_alloc_fail_after(t);
            CHECK(uim_edit_apply_patch(sT, &env, &ack) == uim_OK);
            uim_test_alloc_fail_after(-1);

            if (ack.status == uim_ACK_REJECTED) {
                rejected++;
                CHECK(uim_runtime_session_layout_revision(sT) == revT);
                CHECK(uim_edit_sync(sT, NULL, &sync) == uim_OK);
                CHECK(find_node(&sync, "gx.one") == NULL);
                CHECK(find_node(&sync, "gx.two") == NULL);
                CHECK(find_node(&sync, "panel.a") != NULL);
                /* Still operable after the rolled-back failure. */
                {
                    uim_PatchEnvelope e2;
                    fill_env(&e2, sidT, "doc-rev7-g5", revT, 9700u + (uint64_t)t, 0u, tokT, 1u);
                    memset(&e2.operations[0], 0, sizeof(e2.operations[0]));
                    e2.operations[0].op = uim_PATCH_OP_SET_VISIBILITY;
                    snprintf(e2.operations[0].node_id, sizeof(e2.operations[0].node_id), "%s", "panel.a");
                    e2.operations[0].handle = find_node(&sync, "panel.a")->handle;
                    e2.operations[0].visible = false;
                    e2.operations[0].enabled = true;
                    CHECK(uim_edit_apply_patch(sT, &e2, &ack) == uim_OK);
                    CHECK(ack.status == uim_ACK_ACCEPTED);
                    CHECK(uim_runtime_session_layout_revision(sT) == revT + 1u);
                }
            } else {
                accepted++;
                CHECK(ack.status == uim_ACK_ACCEPTED);
                CHECK(uim_runtime_session_layout_revision(sT) == revT + 1u);
            }
            CHECK(uim_runtime_session_shutdown(sT) == uim_OK);
            uim_runtime_session_destroy(sT);
            uim_component_manager_destroy(mT);
        }
        CHECK(rejected > 0);
        CHECK(accepted > 0);
        }
    }
#undef env
#undef ack
#undef sync
}

/* Frame flush same-frame duplicate command_id and small ack capacity:
 * (1) success frame with duplicate id -> both accepted, identical final
 *     accepted_revision / bounds revision, duplicate dedup=true, second op
 *     not executed twice;
 * (2) failed frame with duplicate id -> every member rejected, no dedup
 *     residue;
 * (3) ack_cap < n with a duplicate -> in-capacity Acks keep correct final
 *     revisions (no scratch overwrite). */
static void t_rev7_g2_duplicate_and_ackcap(uim_PatchEnvelope *penv, uim_Ack *pack, uim_SyncResponse *psync) {
#define env (*penv)
#define ack (*pack)
#define sync (*psync)
    UIM_ComponentManager *mD = NULL;
    UIM_RuntimeSession *sD = NULL;
    uim_PageId pD = uim_PAGE_INVALID;
    char tokD[UIM_EDIT_TOKEN_CAP] = {0};
    uint64_t sidD, revD, cmdD = 9250u;
    uim_Handle haD, hbD;
    uim_Ack out[3];

    CHECK(setup_document(&mD, &sD, &pD, "doc-rev7-g2d", 0u) == uim_OK);
    sidD = uim_runtime_session_id(sD);
    CHECK(acquire_lock(sD, "doc-rev7-g2d", "main", tokD, sizeof(tokD)) == uim_OK);
    CHECK(uim_edit_sync(sD, NULL, &sync) == uim_OK);
    haD = find_node(&sync, "panel.a")->handle;
    hbD = find_node(&sync, "panel.b")->handle;

    /* (1) Success frame: [cmd X: hide panel.a, cmd X duplicate: hide panel.b]. */
    revD = uim_runtime_session_layout_revision(sD);
    fill_env(&env, sidD, "doc-rev7-g2d", revD, 12001u, 0u, tokD, 1u);
    fill_visibility_op(&env.operations[0], "panel.a", haD, false, true);
    CHECK(uim_runtime_session_submit_patch(sD, &env, &ack) == uim_OK);
    fill_env(&env, sidD, "doc-rev7-g2d", revD, 12001u, 0u, tokD, 1u);
    fill_visibility_op(&env.operations[0], "panel.b", hbD, false, true);
    CHECK(uim_runtime_session_submit_patch(sD, &env, &ack) == uim_OK);
    {
        size_t cnt = 0u;
        size_t b;
        CHECK(uim_runtime_session_flush_pending(sD, out, 2u, &cnt) == uim_OK);
        CHECK(cnt == 2u);
        CHECK(out[0].status == uim_ACK_ACCEPTED && !out[0].dedup);
        CHECK(out[1].status == uim_ACK_ACCEPTED && out[1].dedup);
        CHECK(out[0].command_id == 12001u && out[1].command_id == 12001u);
        CHECK(out[0].accepted_revision == revD + 1u);
        CHECK(out[1].accepted_revision == revD + 1u);
        CHECK(out[1].bounds_count == out[0].bounds_count);
        for (b = 0u; b < out[1].bounds_count; ++b)
            CHECK(out[1].bounds[b].layout_revision == revD + 1u);
        CHECK(uim_runtime_session_layout_revision(sD) == revD + 1u);
    }
    /* The duplicate's op (hide panel.b) must NOT have executed. */
    {
        size_t k;
        int seen_a = 0, seen_b = 0;
        for (k = 0u; k < sD->instance_count; ++k) {
            if (strcmp(sD->instances[k].node_id, "panel.a") == 0) {
                seen_a = 1;
                CHECK(!sD->instances[k].visible);
            }
            if (strcmp(sD->instances[k].node_id, "panel.b") == 0) {
                seen_b = 1;
                CHECK(sD->instances[k].visible);
            }
        }
        CHECK(seen_a && seen_b);
    }
    {
        uim_Ack q;
        CHECK(uim_edit_query_command(sD, 12001u, &q) == uim_OK);
        CHECK(q.status == uim_ACK_ACCEPTED && q.accepted_revision == revD + 1u);
    }

    /* (2) Failed frame: [cmd Y: show panel.a, cmd Y duplicate, cmd Z invalid]. */
    revD = uim_runtime_session_layout_revision(sD);
    fill_env(&env, sidD, "doc-rev7-g2d", revD, 12010u, 0u, tokD, 1u);
    fill_visibility_op(&env.operations[0], "panel.a", haD, true, true);
    CHECK(uim_runtime_session_submit_patch(sD, &env, &ack) == uim_OK);
    fill_env(&env, sidD, "doc-rev7-g2d", revD, 12010u, 0u, tokD, 1u);
    fill_visibility_op(&env.operations[0], "panel.a", haD, true, true);
    CHECK(uim_runtime_session_submit_patch(sD, &env, &ack) == uim_OK);
    fill_env(&env, sidD, "doc-rev7-g2d", revD, 12011u, 0u, tokD, 1u);
    memset(&env.operations[0], 0, sizeof(env.operations[0]));
    env.operations[0].op = uim_PATCH_OP_SET_RECT;
    snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "no.such.node");
    env.operations[0].rect = (uim_Rect){1.0f, 1.0f, 5.0f, 5.0f};
    CHECK(uim_runtime_session_submit_patch(sD, &env, &ack) == uim_OK);
    {
        size_t cnt = 0u;
        CHECK(uim_runtime_session_flush_pending(sD, out, 3u, &cnt) == uim_OK);
        CHECK(cnt == 3u);
        CHECK(out[0].status == uim_ACK_REJECTED);
        CHECK(out[1].status == uim_ACK_REJECTED);
        CHECK(out[2].status == uim_ACK_REJECTED);
        CHECK(uim_runtime_session_layout_revision(sD) == revD);
    }
    /* Zero drift: panel.a is still hidden from part (1). */
    {
        size_t k;
        int seen_a = 0;
        for (k = 0u; k < sD->instance_count; ++k)
            if (strcmp(sD->instances[k].node_id, "panel.a") == 0) {
                seen_a = 1;
                CHECK(!sD->instances[k].visible);
            }
        CHECK(seen_a);
    }
    /* No dedup residue for either command of the rolled-back frame. */
    {
        uim_Ack q;
        CHECK(uim_edit_query_command(sD, 12010u, &q) == uim_ERR_NOT_FOUND);
        CHECK(uim_edit_query_command(sD, 12011u, &q) == uim_ERR_NOT_FOUND);
    }

    /* (3) ack_cap < n with duplicate: three pending, capacity two. */
    revD = uim_runtime_session_layout_revision(sD);
    fill_env(&env, sidD, "doc-rev7-g2d", revD, 12020u, 0u, tokD, 1u);
    fill_visibility_op(&env.operations[0], "panel.b", hbD, false, true);
    CHECK(uim_runtime_session_submit_patch(sD, &env, &ack) == uim_OK);
    fill_env(&env, sidD, "doc-rev7-g2d", revD, 12020u, 0u, tokD, 1u);
    fill_visibility_op(&env.operations[0], "panel.a", haD, true, true);
    CHECK(uim_runtime_session_submit_patch(sD, &env, &ack) == uim_OK);
    fill_env(&env, sidD, "doc-rev7-g2d", revD, 12021u, 0u, tokD, 1u);
    memset(&env.operations[0], 0, sizeof(env.operations[0]));
    env.operations[0].op = uim_PATCH_OP_REORDER;
    snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.b");
    env.operations[0].handle = hbD;
    env.operations[0].z_order = 6;
    env.operations[0].child_order = 2u;
    CHECK(uim_runtime_session_submit_patch(sD, &env, &ack) == uim_OK);
    {
        size_t cnt = 0u;
        size_t b;
        CHECK(uim_runtime_session_flush_pending(sD, out, 2u, &cnt) == uim_OK);
        CHECK(cnt == 2u);
        CHECK(out[0].status == uim_ACK_ACCEPTED && !out[0].dedup);
        CHECK(out[1].status == uim_ACK_ACCEPTED && out[1].dedup);
        CHECK(out[0].command_id == 12020u && out[1].command_id == 12020u);
        CHECK(out[0].accepted_revision == revD + 1u);
        CHECK(out[1].accepted_revision == revD + 1u);
        CHECK(out[1].bounds_count == out[0].bounds_count);
        for (b = 0u; b < out[1].bounds_count; ++b)
            CHECK(out[1].bounds[b].layout_revision == revD + 1u);
        CHECK(uim_runtime_session_layout_revision(sD) == revD + 1u);
    }
    {
        uim_Ack q;
        CHECK(uim_edit_query_command(sD, 12020u, &q) == uim_OK);
        CHECK(q.accepted_revision == revD + 1u);
        /* The third (beyond ack_cap) executed command is still recorded. */
        CHECK(uim_edit_query_command(sD, 12021u, &q) == uim_OK);
        CHECK(q.status == uim_ACK_ACCEPTED && q.accepted_revision == revD + 1u);
    }

    CHECK(uim_runtime_session_shutdown(sD) == uim_OK);
    uim_runtime_session_destroy(sD);
    uim_component_manager_destroy(mD);
#undef env
#undef ack
#undef sync
}

int main(void) {
    UIM_ComponentManager *mgr = NULL;
    UIM_RuntimeSession *session = NULL;
    uim_PageId page = uim_PAGE_INVALID;
    uim_Result r;
    char token[UIM_EDIT_TOKEN_CAP] = {0};
    uim_SyncResponse sync;
    uim_PatchEnvelope env;
    uim_Ack ack;
    uint64_t session_id;

    r = setup_document(&mgr, &session, &page, "doc-edit", 0u);
    CHECK(r == uim_OK);
    session_id = uim_runtime_session_id(session);

    /* ---------- Sync is read-only ---------- */
    {
        uim_SyncRequest req = {0};
        req.session_id = session_id;
        snprintf(req.document_id, sizeof(req.document_id), "%s", "doc-edit");
        req.reason = uim_SYNC_ATTACH;

        CHECK(uim_edit_sync(session, &req, &sync) == uim_OK);
        CHECK(sync.layout_revision == 0u);
        CHECK(sync.node_count == 2u);
        CHECK(sync.bounds_count == 2u);
        CHECK(sync.selection.count == 0u);
        CHECK(sync.authoring_lock == uim_AUTHORING_LOCK_NONE);
        CHECK(sync.run_mode == uim_RUN_MODE_EDITING);
        CHECK(find_node(&sync, "panel.a") != NULL);
        CHECK(find_node(&sync, "panel.a")->handle.generation == 1u);

        /* Second Sync leaves revision and node table unchanged. */
        CHECK(uim_edit_sync(session, &req, &sync) == uim_OK);
        CHECK(sync.layout_revision == 0u);
        CHECK(sync.node_count == 2u);
    }

    /* ---------- Patch without lock is rejected ---------- */
    {
        const uim_NodeInstanceRecord *a = find_node(&sync, "panel.a");
        fill_env(&env, session_id, "doc-edit", 0u, 101u, 0u, NULL, 1u);
        fill_visibility_op(&env.operations[0], "panel.a", a->handle, false, true);
        CHECK(uim_edit_apply_patch(session, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);
        CHECK(ack.error_code == uim_EDIT_ERR_LOCK_DENIED);
        CHECK(uim_runtime_session_layout_revision(session) == 0u);
    }

    /* ---------- Authoring lock: acquire ---------- */
    CHECK(acquire_lock(session, "doc-edit", "main", token, sizeof(token)) == uim_OK);

    /* ---------- First accepted patch after Sync ---------- */
    {
        const uim_NodeInstanceRecord *a = find_node(&sync, "panel.a");
        fill_env(&env, session_id, "doc-edit", 0u, 1u, 0u, token, 1u);
        fill_visibility_op(&env.operations[0], "panel.a", a->handle, false, true);
        CHECK(uim_edit_apply_patch(session, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        CHECK(ack.accepted_revision == 1u);
        CHECK(ack.canonical_count == 1u);
        CHECK(ack.canonical[0].visible == false);
        CHECK(uim_runtime_session_layout_revision(session) == 1u);
    }

    /* ---------- CAS conflict: stale base revision rejected ---------- */
    {
        const uim_NodeInstanceRecord *a = find_node(&sync, "panel.a");
    uim_SyncRequest req = {0};
        fill_env(&env, session_id, "doc-edit", 0u, 2u, 0u, token, 1u);
        fill_visibility_op(&env.operations[0], "panel.a", a->handle, true, true);
        CHECK(uim_edit_apply_patch(session, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_CONFLICT);
        CHECK(ack.accepted_revision == 1u);
        CHECK(ack.error_code == uim_EDIT_ERR_REVISION_CONFLICT);
        CHECK(uim_runtime_session_layout_revision(session) == 1u);

        req.session_id = session_id;
        snprintf(req.document_id, sizeof(req.document_id), "%s", "doc-edit");
        req.reason = uim_SYNC_CONFLICT;
        CHECK(uim_edit_sync(session, &req, &sync) == uim_OK);
        CHECK(sync.layout_revision == 1u);

        /* Re-based new command, new command_id. */
        fill_env(&env, session_id, "doc-edit", 1u, 3u, 0u, token, 1u);
    {
        uim_PatchOp *op = &env.operations[0];
        memset(op, 0, sizeof(*op));
        op->op = uim_PATCH_OP_SET_STYLE_TOKEN;
        snprintf(op->node_id, sizeof(op->node_id), "%s", "panel.a");
        op->handle = find_node(&sync, "panel.a")->handle;
        snprintf(op->style_token, sizeof(op->style_token), "%s", "token.primary");
    }
        CHECK(uim_edit_apply_patch(session, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        CHECK(ack.accepted_revision == 2u);
        CHECK(strcmp(ack.canonical[0].style_token, "token.primary") == 0);
    }

    /* ---------- Old generation rejected; resync; new generation succeeds ---------- */
    {
        /* Recreate the manager node behind the stable key panel.a (destroy and
         * create again under the same key), then re-instantiate the page so the
         * handle generation bumps 1 -> 2 for the new instance. */
        uim_NodeId old_nid = uim_NODE_INVALID;
        uim_NodeDesc nd = {0};
        CHECK(uim_node_find_stable_key(mgr, page, "panel.a", &old_nid) == uim_OK);
        CHECK(uim_node_destroy(mgr, old_nid) == uim_OK);
        nd.stable_key = "panel.a";
        nd.page_id = page;
        nd.component_id = uim_COMPONENT_LABEL;
        nd.local_rect = (uim_Rect){0.0f, 0.0f, 100.0f, 100.0f};
        nd.visible = true;
        nd.enabled = true;
        CHECK(uim_node_create(mgr, &nd, &old_nid) == uim_OK);
        CHECK(uim_runtime_session_instantiate_page(session, page) == uim_OK);
        /* An idempotent repeated instantiate must NOT bump the generation. */
        CHECK(uim_runtime_session_instantiate_page(session, page) == uim_OK);
        uim_SyncRequest req = {0};
        req.session_id = session_id;
        snprintf(req.document_id, sizeof(req.document_id), "%s", "doc-edit");
        req.reason = uim_SYNC_INVALID_TARGET;
        CHECK(uim_edit_sync(session, &req, &sync) == uim_OK);
        CHECK(find_node(&sync, "panel.a")->handle.generation == 2u);

        /* Stale generation 1 target. */
        fill_env(&env, session_id, "doc-edit", 2u, 4u, 0u, token, 1u);
        {
            uim_Handle stale = find_node(&sync, "panel.a")->handle;
            stale.generation = 1u;
            fill_visibility_op(&env.operations[0], "panel.a", stale, true, true);
        }
        CHECK(uim_edit_apply_patch(session, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);
        CHECK(ack.error_code == uim_EDIT_ERR_INVALID_TARGET);
        CHECK(uim_runtime_session_layout_revision(session) == 2u);

        /* New generation 2 succeeds. */
        fill_env(&env, session_id, "doc-edit", 2u, 5u, 0u, token, 1u);
        {
            uim_PatchOp *op = &env.operations[0];
            uim_LayoutConstraints c = {0};
            memset(op, 0, sizeof(*op));
            op->op = uim_PATCH_OP_SET_CONSTRAINT;
            snprintf(op->node_id, sizeof(op->node_id), "%s", "panel.a");
            op->handle = find_node(&sync, "panel.a")->handle;
            c.enabled = true;
            c.anchor_min_x = 0.0f;
            c.anchor_max_x = 1.0f;
            c.anchor_min_y = 0.0f;
            c.anchor_max_y = 1.0f;
            c.offset_left = 4.0f;
            op->constraints = c;
        }
        CHECK(uim_edit_apply_patch(session, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        CHECK(ack.accepted_revision == 3u);
        CHECK(ack.canonical[0].constraints.enabled == true);
    }

    /* ---------- No-op: accepted, revision unchanged, no history ---------- */
    {
        fill_env(&env, session_id, "doc-edit", 3u, 6u, 0u, token, 1u);
        fill_visibility_op(&env.operations[0], "panel.b",
                            find_node(&sync, "panel.b")->handle, true, true);
        CHECK(uim_edit_apply_patch(session, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        CHECK(ack.noop == true);
        CHECK(uim_runtime_session_layout_revision(session) == 3u);
    }

    /* ---------- Idempotency: duplicate command replays the original ack ---------- */
    {
        fill_env(&env, session_id, "doc-edit", 3u, 7u, 0u, token, 1u);
        {
            uim_PatchOp *op = &env.operations[0];
            memset(op, 0, sizeof(*op));
            op->op = uim_PATCH_OP_REORDER;
            snprintf(op->node_id, sizeof(op->node_id), "%s", "panel.a");
            op->handle = find_node(&sync, "panel.a")->handle;
            op->z_order = 5;
            op->child_order = 2u;
        }
        CHECK(uim_edit_apply_patch(session, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        CHECK(ack.accepted_revision == 4u);

        /* Replay identical envelope: original result, no second application. */
        CHECK(uim_edit_apply_patch(session, &env, &ack) == uim_OK);
        CHECK(ack.dedup == true);
        CHECK(ack.accepted_revision == 4u);
        CHECK(uim_runtime_session_layout_revision(session) == 4u);
    }

    /* ---------- Query known / unknown command ---------- */
    {
    uim_Ack queried;
        CHECK(uim_edit_query_command(session, 7u, &queried) == uim_OK);
        CHECK(queried.command_id == 7u);
        CHECK(queried.status == uim_ACK_ACCEPTED);
        CHECK(uim_edit_query_command(session, 9999u, &queried) == uim_ERR_NOT_FOUND);
        /* Conflict result from the earlier CAS round is also replayable. */
        CHECK(uim_edit_query_command(session, 2u, &queried) == uim_OK);
        CHECK(queried.status == uim_ACK_CONFLICT);
    }

    /* ---------- Gesture preview: no revision advance, cancel drops it ---------- */
    {
        fill_env(&env, session_id, "doc-edit", 4u, 8u, 10u, token, 1u);
        {
            uim_PatchOp *op = &env.operations[0];
            memset(op, 0, sizeof(*op));
            op->op = uim_PATCH_OP_GESTURE_PREVIEW_OVERRIDE;
            snprintf(op->node_id, sizeof(op->node_id), "%s", "panel.a");
            op->handle = find_node(&sync, "panel.a")->handle;
            op->rect = (uim_Rect){10.0f, 20.0f, 80.0f, 80.0f};
        }
        CHECK(uim_edit_apply_patch(session, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        CHECK(ack.preview == true);
        CHECK(uim_runtime_session_layout_revision(session) == 4u);
        CHECK(fabs(ack.canonical[0].rect.x - 10.0f) < 1e-6);

        CHECK(uim_edit_cancel_gesture(session, 10u) == uim_OK);
        CHECK(uim_edit_cancel_gesture(session, 10u) == uim_ERR_NOT_FOUND);
    }

    /* ---------- Wrong token rejected ---------- */
    {
        fill_env(&env, session_id, "doc-edit", 4u, 9u, 0u, "lock-999", 1u);
        fill_visibility_op(&env.operations[0], "panel.b",
                            find_node(&sync, "panel.b")->handle, false, true);
        CHECK(uim_edit_apply_patch(session, &env, &ack) == uim_OK);
        CHECK(ack.error_code == uim_EDIT_ERR_LOCK_EXPIRED);
    }

    /* ---------- Protocol mismatch rejected ---------- */
    {
        fill_env(&env, session_id, "doc-edit", 4u, 10u, 0u, token, 1u);
        env.protocol_version = 999u;
        fill_visibility_op(&env.operations[0], "panel.b",
                            find_node(&sync, "panel.b")->handle, false, true);
        CHECK(uim_edit_apply_patch(session, &env, &ack) == uim_OK);
        CHECK(ack.error_code == uim_EDIT_ERR_PROTOCOL);
    }

    CHECK(uim_runtime_session_shutdown(session) == uim_OK);
    uim_runtime_session_destroy(session);
    uim_component_manager_destroy(mgr);

    /* ---------- Lock lifecycle: renew / expire / stale token / release ---------- */
    {
        UIM_ComponentManager *mgr2 = NULL;
        UIM_RuntimeSession *s2 = NULL;
        uim_PageId p2 = uim_PAGE_INVALID;
        char t1[UIM_EDIT_TOKEN_CAP] = {0}, t2[UIM_EDIT_TOKEN_CAP] = {0};
    uim_LockRequest req = {0};
    uim_LockReceipt rcpt = {0};
    uint64_t sid2;

        CHECK(setup_document(&mgr2, &s2, &p2, "doc-lock", 0u) == uim_OK);
        sid2 = uim_runtime_session_id(s2);

        /* Acquire. */
        CHECK(acquire_lock(s2, "doc-lock", "main", t1, sizeof(t1)) == uim_OK);
        CHECK(t1[0] != '\0');

        /* Renew valid token. */
        req.session_id = sid2;
        snprintf(req.document_id, sizeof(req.document_id), "%s", "doc-lock");
        snprintf(req.page_id, sizeof(req.page_id), "%s", "main");
        req.op = uim_LOCK_OP_RENEW;
        snprintf(req.authoring_lock_token, sizeof(req.authoring_lock_token), "%s", t1);
        CHECK(uim_edit_lock(s2, &req, &rcpt) == uim_OK);
        CHECK(rcpt.status == uim_LOCK_STATUS_GRANTED);

        /* Advance clock past the default TTL: renewal expires the token. */
        uim_edit_set_now_ms(s2, 10u * 1000u * 1000u);
        CHECK(uim_edit_lock(s2, &req, &rcpt) == uim_OK);
        CHECK(rcpt.status == uim_LOCK_STATUS_EXPIRED);

        /* Expired lock can be re-acquired with a fresh token. */
        req.op = uim_LOCK_OP_ACQUIRE;
        req.authoring_lock_token[0] = '\0';
        CHECK(uim_edit_lock(s2, &req, &rcpt) == uim_OK);
        CHECK(rcpt.status == uim_LOCK_STATUS_GRANTED);
        snprintf(t2, sizeof(t2), "%s", rcpt.authoring_lock_token);

        /* Old token cannot release. */
        req.op = uim_LOCK_OP_RELEASE;
        snprintf(req.authoring_lock_token, sizeof(req.authoring_lock_token), "%s", t1);
        CHECK(uim_edit_lock(s2, &req, &rcpt) == uim_OK);
        CHECK(rcpt.status == uim_LOCK_STATUS_DENIED);

        /* Fresh token releases. */
        snprintf(req.authoring_lock_token, sizeof(req.authoring_lock_token), "%s", t2);
        CHECK(uim_edit_lock(s2, &req, &rcpt) == uim_OK);
        CHECK(rcpt.status == uim_LOCK_STATUS_RELEASED);

        CHECK(uim_runtime_session_shutdown(s2) == uim_OK);
        uim_runtime_session_destroy(s2);
        uim_component_manager_destroy(mgr2);
    }

    /* ---------- Codec: round-trip and truncation/version safety ---------- */
    {
        unsigned char *enc = NULL;
        size_t enc_size = 0u;
        uim_PatchEnvelope decoded;
        uim_Ack ack_in, ack_out;
        unsigned char *ack_enc = NULL;
        size_t ack_size = 0u;

        fill_env(&env, 0xdeadbeefULL, "doc-codec", 7u, 42u, 17u, "lock-3", 1u);
        {
            uim_PatchOp *op = &env.operations[0];
            memset(op, 0, sizeof(*op));
            op->op = uim_PATCH_OP_REBIND_ACTION;
            snprintf(op->node_id, sizeof(op->node_id), "%s", "panel.a");
            op->handle.index = 3u;
            op->handle.generation = 2u;
            op->z_order = -1;
            op->child_order = 9u;
            snprintf(op->action_binding, sizeof(op->action_binding), "%s", "setting.volume");
        }
        CHECK(uim_edit_envelope_encode(&env, &enc, &enc_size) == uim_OK);
        CHECK(enc != NULL && enc_size > 12u);
        CHECK(uim_edit_envelope_decode(enc, enc_size, &decoded) == uim_OK);
        CHECK(decoded.protocol_version == env.protocol_version);
        CHECK(decoded.session_id == env.session_id);
        CHECK(strcmp(decoded.document_id, env.document_id) == 0);
        CHECK(decoded.base_revision == env.base_revision);
        CHECK(decoded.command_id == env.command_id);
        CHECK(decoded.gesture_id == env.gesture_id);
        CHECK(strcmp(decoded.authoring_lock_token, env.authoring_lock_token) == 0);
        CHECK(decoded.operation_count == 1u);
        CHECK(decoded.operations[0].op == env.operations[0].op);
        CHECK(strcmp(decoded.operations[0].node_id, env.operations[0].node_id) == 0);
        CHECK(decoded.operations[0].handle.generation == 2u);
        CHECK(decoded.operations[0].z_order == -1);
        CHECK(decoded.operations[0].child_order == 9u);
        CHECK(strcmp(decoded.operations[0].action_binding, "setting.volume") == 0);

        /* Ack round-trip. */
        memset(&ack_in, 0, sizeof(ack_in));
        ack_in.command_id = 42u;
        ack_in.gesture_id = 17u;
        ack_in.session_id = 0xdeadbeefULL;
        ack_in.status = uim_ACK_ACCEPTED;
        ack_in.noop = false;
        ack_in.dedup = false;
        ack_in.accepted_revision = 8u;
        ack_in.canonical_count = 1u;
        snprintf(ack_in.canonical[0].node_id, sizeof(ack_in.canonical[0].node_id), "%s", "panel.a");
        ack_in.canonical[0].handle.index = 3u;
        ack_in.canonical[0].handle.generation = 2u;
        ack_in.canonical[0].rect = (uim_Rect){1.0f, 2.0f, 3.0f, 4.0f};
        ack_in.canonical[0].enabled = true;
        ack_in.bounds_count = 1u;
        ack_in.bounds[0].session_id = 0xdeadbeefULL;
        snprintf(ack_in.bounds[0].document_id, sizeof(ack_in.bounds[0].document_id), "%s", "doc-codec");
        ack_in.bounds[0].layout_revision = 8u;
        snprintf(ack_in.bounds[0].node_id, sizeof(ack_in.bounds[0].node_id), "%s", "panel.a");
        ack_in.bounds[0].bounds_generation = 4u;
        ack_in.bounds[0].rect = ack_in.canonical[0].rect;
        ack_in.selection.selection_revision = 2u;
        snprintf(ack_in.selection.page_id, sizeof(ack_in.selection.page_id), "%s", "main");
        ack_in.selection.count = 1u;
        snprintf(ack_in.selection.node_ids[0], sizeof(ack_in.selection.node_ids[0]), "%s", "panel.a");
        ack_in.error_code = uim_EDIT_ERR_NONE;

        CHECK(uim_edit_ack_encode(&ack_in, &ack_enc, &ack_size) == uim_OK);
        CHECK(uim_edit_ack_decode(ack_enc, ack_size, &ack_out) == uim_OK);
        CHECK(ack_out.command_id == 42u);
        CHECK(ack_out.status == uim_ACK_ACCEPTED);
        CHECK(ack_out.accepted_revision == 8u);
        CHECK(ack_out.canonical_count == 1u);
        CHECK(ack_out.bounds_count == 1u);
        CHECK(ack_out.bounds[0].bounds_generation == 4u);
        CHECK(ack_out.selection.count == 1u);
        CHECK(strcmp(ack_out.selection.node_ids[0], "panel.a") == 0);

        /* Truncated / malformed inputs must not crash or overrun. */
        CHECK(uim_edit_envelope_decode(enc, 8u, &decoded) != uim_OK);
        CHECK(uim_edit_envelope_decode(enc, enc_size - 1u, &decoded) != uim_OK);
        CHECK(uim_edit_envelope_decode(NULL, enc_size, &decoded) != uim_OK);
        CHECK(uim_edit_ack_decode(ack_enc, 8u, &ack_out) != uim_OK);

        uim_edit_bytes_free(enc);
        uim_edit_bytes_free(ack_enc);
    }

    /* ---------- Structural ops, layout resolve, validation, batch, gesture, reload ---------- */
    {
        UIM_ComponentManager *mgr3 = NULL;
        UIM_RuntimeSession *s3 = NULL;
        uim_PageId p3 = uim_PAGE_INVALID;
        char t3[UIM_EDIT_TOKEN_CAP] = {0};
        uim_SyncResponse sync3;
        uim_PatchEnvelope e3;
        uim_Ack a3;
        uint64_t sid3;
        uint64_t rev_before;
        const uim_NodeInstanceRecord *na;
        uim_Ack batch[2];
        size_t batch_count = 0u;

        CHECK(setup_document(&mgr3, &s3, &p3, "doc-feat", 0u) == uim_OK);
        sid3 = uim_runtime_session_id(s3);
        CHECK(acquire_lock(s3, "doc-feat", "main", t3, sizeof(t3)) == uim_OK);
        CHECK(uim_runtime_session_set_viewport(s3, 100.0f, 100.0f) == uim_OK);
        CHECK(uim_edit_sync(s3, NULL, &sync3) == uim_OK);
        na = find_node(&sync3, "panel.a");
        CHECK(na != NULL);

        /* Layout resolve: requested width 105 clamps to the 100-wide anchor box. */
        {
            fill_env(&e3, sid3, "doc-feat", 0u, 101u, 0u, t3, 1u);
            {
                uim_PatchOp *op = &e3.operations[0];
                uim_LayoutConstraints c = {0};
                memset(op, 0, sizeof(*op));
                op->op = uim_PATCH_OP_SET_CONSTRAINT;
                snprintf(op->node_id, sizeof(op->node_id), "%s", "panel.a");
                op->handle = na->handle;
                op->rect = (uim_Rect){0.0f, 0.0f, 105.0f, 80.0f};
                c.enabled = true;
                c.anchor_min_x = 0.0f; c.anchor_max_x = 1.0f;
                c.anchor_min_y = 0.0f; c.anchor_max_y = 1.0f;
                op->constraints = c;
            }
            CHECK(uim_edit_apply_patch(s3, &e3, &a3) == uim_OK);
            CHECK(a3.status == uim_ACK_ACCEPTED);
            CHECK(a3.canonical_count == 1u);
            CHECK(fabs(a3.canonical[0].rect.width - 100.0f) < 1e-4);
        }

        /* ADD_NODE: new child under panel.a, fresh handle generation 1. */
        {
            rev_before = uim_runtime_session_layout_revision(s3);
            fill_env(&e3, sid3, "doc-feat", rev_before, 102u, 0u, t3, 1u);
            {
                uim_PatchOp *op = &e3.operations[0];
                memset(op, 0, sizeof(*op));
                op->op = uim_PATCH_OP_ADD_NODE;
                snprintf(op->node_id, sizeof(op->node_id), "%s", "panel.c");
                snprintf(op->parent_id, sizeof(op->parent_id), "%s", "panel.a");
                op->component_id = uim_COMPONENT_LABEL;
                op->rect = (uim_Rect){5.0f, 5.0f, 40.0f, 40.0f};
                op->visible = true;
                op->enabled = true;
            }
            CHECK(uim_edit_apply_patch(s3, &e3, &a3) == uim_OK);
            CHECK(a3.status == uim_ACK_ACCEPTED);
            CHECK(a3.canonical_count == 1u);
            CHECK(a3.canonical[0].handle.generation == 1u);
            CHECK(uim_edit_sync(s3, NULL, &sync3) == uim_OK);
            CHECK(find_node(&sync3, "panel.c") != NULL);
        }

        /* REPARENT panel.c to root (empty parent_id). */
        {
            rev_before = uim_runtime_session_layout_revision(s3);
            fill_env(&e3, sid3, "doc-feat", rev_before, 103u, 0u, t3, 1u);
            {
                uim_PatchOp *op = &e3.operations[0];
                memset(op, 0, sizeof(*op));
                op->op = uim_PATCH_OP_REPARENT;
                snprintf(op->node_id, sizeof(op->node_id), "%s", "panel.c");
                op->handle = find_node(&sync3, "panel.c")->handle;
                op->parent_id[0] = '\0';
            }
            CHECK(uim_edit_apply_patch(s3, &e3, &a3) == uim_OK);
            CHECK(a3.status == uim_ACK_ACCEPTED);
        }

        /* Validation matrix: rejected, revision unchanged. */
        {
            uim_Handle hc = find_node(&sync3, "panel.c")->handle;
            rev_before = uim_runtime_session_layout_revision(s3);

            /* Unknown op. */
            fill_env(&e3, sid3, "doc-feat", rev_before, 104u, 0u, t3, 1u);
            e3.operations[0].op = (uim_PatchOpType)99;
            CHECK(uim_edit_apply_patch(s3, &e3, &a3) == uim_OK);
            CHECK(a3.status == uim_ACK_REJECTED);

            /* Out-of-range anchor. */
            fill_env(&e3, sid3, "doc-feat", rev_before, 105u, 0u, t3, 1u);
            {
                uim_PatchOp *op = &e3.operations[0];
                memset(op, 0, sizeof(*op));
                op->op = uim_PATCH_OP_SET_CONSTRAINT;
                snprintf(op->node_id, sizeof(op->node_id), "%s", "panel.a");
                op->handle = find_node(&sync3, "panel.a")->handle;
                op->constraints.enabled = true;
                op->constraints.anchor_min_x = 1.5f;
            }
            CHECK(uim_edit_apply_patch(s3, &e3, &a3) == uim_OK);
            CHECK(a3.status == uim_ACK_REJECTED);

            /* Duplicate add id. */
            fill_env(&e3, sid3, "doc-feat", rev_before, 106u, 0u, t3, 1u);
            {
                uim_PatchOp *op = &e3.operations[0];
                memset(op, 0, sizeof(*op));
                op->op = uim_PATCH_OP_ADD_NODE;
                snprintf(op->node_id, sizeof(op->node_id), "%s", "panel.a");
                op->component_id = uim_COMPONENT_LABEL;
            }
            CHECK(uim_edit_apply_patch(s3, &e3, &a3) == uim_OK);
            CHECK(a3.status == uim_ACK_REJECTED);

            /* Reparent self. */
            fill_env(&e3, sid3, "doc-feat", rev_before, 107u, 0u, t3, 1u);
            {
                uim_PatchOp *op = &e3.operations[0];
                memset(op, 0, sizeof(*op));
                op->op = uim_PATCH_OP_REPARENT;
                snprintf(op->node_id, sizeof(op->node_id), "%s", "panel.c");
                op->handle = hc;
                snprintf(op->parent_id, sizeof(op->parent_id), "%s", "panel.c");
            }
            CHECK(uim_edit_apply_patch(s3, &e3, &a3) == uim_OK);
            CHECK(a3.status == uim_ACK_REJECTED);

            CHECK(uim_runtime_session_layout_revision(s3) == rev_before);
        }

        /* REMOVE_NODE panel.c; stale generation then gone. */
        {
            rev_before = uim_runtime_session_layout_revision(s3);
            fill_env(&e3, sid3, "doc-feat", rev_before, 108u, 0u, t3, 1u);
            {
                uim_PatchOp *op = &e3.operations[0];
                memset(op, 0, sizeof(*op));
                op->op = uim_PATCH_OP_REMOVE_NODE;
                snprintf(op->node_id, sizeof(op->node_id), "%s", "panel.c");
                op->handle = find_node(&sync3, "panel.c")->handle;
            }
            CHECK(uim_edit_apply_patch(s3, &e3, &a3) == uim_OK);
            CHECK(a3.status == uim_ACK_ACCEPTED);
            CHECK(uim_edit_sync(s3, NULL, &sync3) == uim_OK);
            CHECK(find_node(&sync3, "panel.c") == NULL);
        }

        /* Late bounds/selection: fresh record is current; after a new revision the
         * older record is rejected by reconciliation. */
        {
            uim_BoundsRecord stale_b;
            CHECK(uim_edit_sync(s3, NULL, &sync3) == uim_OK);
            CHECK(uim_edit_bounds_is_current(s3, &sync3.bounds[0]) == true);
            stale_b = sync3.bounds[0];
            stale_b.layout_revision = stale_b.layout_revision - 1u;
            CHECK(uim_edit_bounds_is_current(s3, &stale_b) == false);
            CHECK(uim_edit_selection_is_current(s3, &sync3.selection) == true);
        }

        /* Frame batch: two pending patches flushed atomically, two Acks. */
        {
            rev_before = uim_runtime_session_layout_revision(s3);
            fill_env(&e3, sid3, "doc-feat", rev_before, 109u, 0u, t3, 1u);
            fill_visibility_op(&e3.operations[0], "panel.a",
                               find_node(&sync3, "panel.a")->handle, true, true);
            CHECK(uim_runtime_session_submit_patch(s3, &e3, &a3) == uim_OK);

            fill_env(&e3, sid3, "doc-feat", rev_before, 110u, 0u, t3, 1u);
            fill_visibility_op(&e3.operations[0], "panel.b",
                               find_node(&sync3, "panel.b")->handle, false, true);
            CHECK(uim_runtime_session_submit_patch(s3, &e3, &a3) == uim_OK);

            CHECK(uim_runtime_session_flush_pending(s3, batch, 2u, &batch_count) == uim_OK);
            CHECK(batch_count == 2u);
            CHECK(batch[0].status == uim_ACK_ACCEPTED);
            CHECK(batch[1].status == uim_ACK_ACCEPTED);
            CHECK(uim_runtime_session_layout_revision(s3) > rev_before);
        }

        /* Batch atomic reject: a valid + an invalid target flush together;
         * the whole batch keeps the old revision, the invalid Ack is rejected. */
        {
            uim_Handle dummy_handle;
            rev_before = uim_runtime_session_layout_revision(s3);
            fill_env(&e3, sid3, "doc-feat", rev_before, 112u, 0u, t3, 1u);
            fill_visibility_op(&e3.operations[0], "panel.a",
                               find_node(&sync3, "panel.a")->handle, true, true);
            CHECK(uim_runtime_session_submit_patch(s3, &e3, &a3) == uim_OK);

            fill_env(&e3, sid3, "doc-feat", rev_before, 113u, 0u, t3, 1u);
            memset(&dummy_handle, 0, sizeof(dummy_handle));
            fill_visibility_op(&e3.operations[0], "no.such.node", dummy_handle, false, true);
            CHECK(uim_runtime_session_submit_patch(s3, &e3, &a3) == uim_OK);

            CHECK(uim_runtime_session_flush_pending(s3, batch, 2u, &batch_count) == uim_OK);
            CHECK(batch_count == 2u);
            CHECK(batch[0].status == uim_ACK_REJECTED || batch[1].status == uim_ACK_REJECTED);
            CHECK(uim_runtime_session_layout_revision(s3) == rev_before);
        }

        /* Gesture begin -> commit; focus-lost and capture-lost cancel a fresh gesture. */
        {
            rev_before = uim_runtime_session_layout_revision(s3);
            CHECK(uim_edit_gesture_begin(s3, 21u, rev_before, t3, &a3) == uim_OK);
            CHECK(a3.status == uim_ACK_ACCEPTED);

            fill_env(&e3, sid3, "doc-feat", rev_before, 111u, 21u, t3, 1u);
            fill_visibility_op(&e3.operations[0], "panel.b",
                               find_node(&sync3, "panel.b")->handle, true, true);
            CHECK(uim_edit_gesture_commit(s3, 21u, &e3, &a3) == uim_OK);
            CHECK(a3.status == uim_ACK_ACCEPTED);

            CHECK(uim_edit_gesture_begin(s3, 22u,
                    uim_runtime_session_layout_revision(s3), t3, &a3) == uim_OK);
            CHECK(uim_edit_on_focus_lost(s3) == uim_OK);
            CHECK(uim_edit_cancel_gesture(s3, 22u) == uim_ERR_NOT_FOUND);

            CHECK(uim_edit_gesture_begin(s3, 23u,
                    uim_runtime_session_layout_revision(s3), t3, &a3) == uim_OK);
            CHECK(uim_edit_on_pointer_capture_lost(s3) == uim_OK);
            CHECK(uim_edit_cancel_gesture(s3, 23u) == uim_ERR_NOT_FOUND);
        }

        /* Retire queue: the old resource is queued and drained once. */
        {
            int dummy_old = 0;
            CHECK(internal_reload_retire(s3, &dummy_old) == uim_OK);
            CHECK(uim_runtime_session_reload_drain_fence(s3) == uim_OK);
        }

        /* Codec: ADD_NODE structural fields round-trip. */
        {
            unsigned char *enc = NULL; size_t enc_size = 0u;
            uim_PatchEnvelope decoded;
            fill_env(&e3, sid3, "doc-feat", 1u, 112u, 0u, t3, 1u);
            {
                uim_PatchOp *op = &e3.operations[0];
                memset(op, 0, sizeof(*op));
                op->op = uim_PATCH_OP_ADD_NODE;
                snprintf(op->node_id, sizeof(op->node_id), "%s", "panel.x");
                snprintf(op->parent_id, sizeof(op->parent_id), "%s", "panel.a");
                snprintf(op->new_page_id, sizeof(op->new_page_id), "%s", "main");
                op->component_id = uim_COMPONENT_LABEL;
                snprintf(op->component_type, sizeof(op->component_type), "%s", "label");
                op->rect = (uim_Rect){1.0f, 2.0f, 3.0f, 4.0f};
            }
            CHECK(uim_edit_envelope_encode(&e3, &enc, &enc_size) == uim_OK);
            CHECK(uim_edit_envelope_decode(enc, enc_size, &decoded) == uim_OK);
            CHECK(decoded.operations[0].op == uim_PATCH_OP_ADD_NODE);
            CHECK(strcmp(decoded.operations[0].parent_id, "panel.a") == 0);
            CHECK(strcmp(decoded.operations[0].new_page_id, "main") == 0);
            CHECK(decoded.operations[0].component_id == uim_COMPONENT_LABEL);
            CHECK(strcmp(decoded.operations[0].component_type, "label") == 0);
            uim_edit_bytes_free(enc);
        }

        CHECK(uim_runtime_session_shutdown(s3) == uim_OK);
        uim_runtime_session_destroy(s3);
        uim_component_manager_destroy(mgr3);
    }

    /* ---------- New ops: SET_RECT / ATTACH / DETACH / PROPERTY / STABLE_KEY / PAGE ---------- */
    {
        UIM_ComponentManager *mgr2 = NULL;
        UIM_RuntimeSession *s2 = NULL;
        uim_PageId pg2 = uim_PAGE_INVALID;
        char tok2[UIM_EDIT_TOKEN_CAP] = {0};
        uim_SyncRequest syreq = {0};
        uint64_t sid2;
        uim_Handle h;

        CHECK(setup_document(&mgr2, &s2, &pg2, "doc-newops", 0u) == uim_OK);
        sid2 = uim_runtime_session_id(s2);
        CHECK(acquire_lock(s2, "doc-newops", "main", tok2, sizeof(tok2)) == uim_OK);
        syreq.session_id = sid2;
        snprintf(syreq.document_id, sizeof(syreq.document_id), "%s", "doc-newops");
        CHECK(uim_edit_sync(s2, &syreq, &sync) == uim_OK);
        h = find_node(&sync, "panel.a")->handle;

        /* SET_RECT: formal geometry lands in the manager and canonical ack. */
        fill_env(&env, sid2, "doc-newops", 0u, 301u, 0u, tok2, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_SET_RECT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = h;
        env.operations[0].rect = (uim_Rect){10.0f, 20.0f, 120.0f, 80.0f};
        CHECK(uim_edit_apply_patch(s2, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        CHECK(ack.canonical[0].rect.width == 120.0f);
        CHECK(ack.canonical[0].rect.height == 80.0f);

        /* ATTACH_COMPONENT: registry type is accepted, ack returns instance_id. */
        fill_env(&env, sid2, "doc-newops", 1u, 302u, 0u, tok2, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_ATTACH_COMPONENT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = h;
        env.operations[0].component_id = uim_COMPONENT_NUMERIC_FIELD;
        CHECK(uim_edit_apply_patch(s2, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        CHECK(ack.canonical[0].instance_id != uim_COMPONENT_INSTANCE_INVALID);

        /* SET_STYLE_TOKEN / REBIND_ACTION persist to the manager node (not only
         * the session table). Serialize/deserialize roundtrip is a B-side
         * persist concern once the project node line carries these strings. */
        {
            uim_NodeId nid = uim_NODE_INVALID;
            const char *tok = "", *act = "";
            fill_env(&env, sid2, "doc-newops", uim_runtime_session_layout_revision(s2), 3025u, 0u, tok2, 1u);
            memset(&env.operations[0], 0, sizeof(env.operations[0]));
            env.operations[0].op = uim_PATCH_OP_SET_STYLE_TOKEN;
            snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
            env.operations[0].handle = h;
            snprintf(env.operations[0].style_token, sizeof(env.operations[0].style_token), "%s", "primary");
            CHECK(uim_edit_apply_patch(s2, &env, &ack) == uim_OK);
            CHECK(ack.status == uim_ACK_ACCEPTED);

            fill_env(&env, sid2, "doc-newops", uim_runtime_session_layout_revision(s2), 3026u, 0u, tok2, 1u);
            memset(&env.operations[0], 0, sizeof(env.operations[0]));
            env.operations[0].op = uim_PATCH_OP_REBIND_ACTION;
            snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
            env.operations[0].handle = h;
            snprintf(env.operations[0].action_binding, sizeof(env.operations[0].action_binding), "%s", "act.submit");
            CHECK(uim_edit_apply_patch(s2, &env, &ack) == uim_OK);
            CHECK(ack.status == uim_ACK_ACCEPTED);

            CHECK(uim_node_find_stable_key(mgr2, pg2, "panel.a", &nid) == uim_OK);
            CHECK(uim_node_get_style_token(mgr2, nid, &tok) == uim_OK);
            CHECK(strcmp(tok, "primary") == 0);
            CHECK(uim_node_get_action_binding(mgr2, nid, &act) == uim_OK);
            CHECK(strcmp(act, "act.submit") == 0);
        }

        /* SET_COMPONENT_PROPERTY: write the numeric value. */
        fill_env(&env, sid2, "doc-newops", uim_runtime_session_layout_revision(s2), 303u, 0u, tok2, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_SET_COMPONENT_PROPERTY;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = h;
        env.operations[0].property_id = uim_PROPERTY_VALUE;
        env.operations[0].value = uim_value_float(42.0);
        CHECK(uim_edit_apply_patch(s2, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        /* Canonical echoes the last property write (Editor reconciles against it). */
        CHECK(ack.canonical[0].instance_id != uim_COMPONENT_INSTANCE_INVALID);
        CHECK(ack.canonical[0].property_id == uim_PROPERTY_VALUE);
        CHECK(ack.canonical[0].value.type == uim_VALUE_FLOAT64);
        CHECK(fabs(ack.canonical[0].value.as.real - 42.0) < 1e-6);
        {
            uint64_t rev_at = uim_runtime_session_layout_revision(s2);
            fill_env(&env, sid2, "doc-newops", rev_at, 3031u, 0u, tok2, 1u);
            memset(&env.operations[0], 0, sizeof(env.operations[0]));
            env.operations[0].op = uim_PATCH_OP_SET_COMPONENT_PROPERTY;
            snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
            env.operations[0].handle = h;
            env.operations[0].property_id = uim_PROPERTY_VALUE;
            env.operations[0].value = uim_value_string("not-a-number", 12u);
            CHECK(uim_edit_apply_patch(s2, &env, &ack) == uim_OK);
            CHECK(ack.status == uim_ACK_REJECTED);
            CHECK(ack.error_code == uim_EDIT_ERR_VALIDATION_FAILED);
            CHECK(uim_runtime_session_layout_revision(s2) == rev_at);
        }

        /* Property reject matrix: out-of-range / inconsistent writes keep the
         * old state and revision. Numeric instance defaults min=0, max=100,
         * step=1 until overridden. */
        {
            uint64_t rev_at;

            /* value below min */
            rev_at = uim_runtime_session_layout_revision(s2);
            fill_env(&env, sid2, "doc-newops", rev_at, 3032u, 0u, tok2, 1u);
            memset(&env.operations[0], 0, sizeof(env.operations[0]));
            env.operations[0].op = uim_PATCH_OP_SET_COMPONENT_PROPERTY;
            snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
            env.operations[0].handle = h;
            env.operations[0].property_id = uim_PROPERTY_VALUE;
            env.operations[0].value = uim_value_float(-5.0);
            CHECK(uim_edit_apply_patch(s2, &env, &ack) == uim_OK);
            CHECK(ack.status == uim_ACK_REJECTED);
            CHECK(ack.error_code == uim_EDIT_ERR_VALIDATION_FAILED);
            CHECK(uim_runtime_session_layout_revision(s2) == rev_at);

            /* value above max */
            rev_at = uim_runtime_session_layout_revision(s2);
            fill_env(&env, sid2, "doc-newops", rev_at, 3033u, 0u, tok2, 1u);
            memset(&env.operations[0], 0, sizeof(env.operations[0]));
            env.operations[0].op = uim_PATCH_OP_SET_COMPONENT_PROPERTY;
            snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
            env.operations[0].handle = h;
            env.operations[0].property_id = uim_PROPERTY_VALUE;
            env.operations[0].value = uim_value_float(150.0);
            CHECK(uim_edit_apply_patch(s2, &env, &ack) == uim_OK);
            CHECK(ack.status == uim_ACK_REJECTED);
            CHECK(ack.error_code == uim_EDIT_ERR_VALIDATION_FAILED);
            CHECK(uim_runtime_session_layout_revision(s2) == rev_at);

            /* step must be > 0 */
            rev_at = uim_runtime_session_layout_revision(s2);
            fill_env(&env, sid2, "doc-newops", rev_at, 3034u, 0u, tok2, 1u);
            memset(&env.operations[0], 0, sizeof(env.operations[0]));
            env.operations[0].op = uim_PATCH_OP_SET_COMPONENT_PROPERTY;
            snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
            env.operations[0].handle = h;
            env.operations[0].property_id = uim_PROPERTY_STEP;
            env.operations[0].value = uim_value_float(0.0);
            CHECK(uim_edit_apply_patch(s2, &env, &ack) == uim_OK);
            CHECK(ack.status == uim_ACK_REJECTED);
            CHECK(ack.error_code == uim_EDIT_ERR_VALIDATION_FAILED);
            CHECK(uim_runtime_session_layout_revision(s2) == rev_at);

            /* precision must be a non-negative integer */
            rev_at = uim_runtime_session_layout_revision(s2);
            fill_env(&env, sid2, "doc-newops", rev_at, 3035u, 0u, tok2, 1u);
            memset(&env.operations[0], 0, sizeof(env.operations[0]));
            env.operations[0].op = uim_PATCH_OP_SET_COMPONENT_PROPERTY;
            snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
            env.operations[0].handle = h;
            env.operations[0].property_id = uim_PROPERTY_PRECISION;
            env.operations[0].value = uim_value_int(-1);
            CHECK(uim_edit_apply_patch(s2, &env, &ack) == uim_OK);
            CHECK(ack.status == uim_ACK_REJECTED);
            CHECK(ack.error_code == uim_EDIT_ERR_VALIDATION_FAILED);
            CHECK(uim_runtime_session_layout_revision(s2) == rev_at);

            /* min > max: lower value first, then shrink max, then raise min. */
            fill_env(&env, sid2, "doc-newops", uim_runtime_session_layout_revision(s2), 3036u, 0u, tok2, 1u);
            memset(&env.operations[0], 0, sizeof(env.operations[0]));
            env.operations[0].op = uim_PATCH_OP_SET_COMPONENT_PROPERTY;
            snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
            env.operations[0].handle = h;
            env.operations[0].property_id = uim_PROPERTY_VALUE;
            env.operations[0].value = uim_value_float(10.0);
            CHECK(uim_edit_apply_patch(s2, &env, &ack) == uim_OK);
            CHECK(ack.status == uim_ACK_ACCEPTED);

            fill_env(&env, sid2, "doc-newops", uim_runtime_session_layout_revision(s2), 3037u, 0u, tok2, 1u);
            memset(&env.operations[0], 0, sizeof(env.operations[0]));
            env.operations[0].op = uim_PATCH_OP_SET_COMPONENT_PROPERTY;
            snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
            env.operations[0].handle = h;
            env.operations[0].property_id = uim_PROPERTY_MAX;
            env.operations[0].value = uim_value_float(20.0);
            CHECK(uim_edit_apply_patch(s2, &env, &ack) == uim_OK);
            CHECK(ack.status == uim_ACK_ACCEPTED);

            rev_at = uim_runtime_session_layout_revision(s2);
            fill_env(&env, sid2, "doc-newops", rev_at, 3038u, 0u, tok2, 1u);
            memset(&env.operations[0], 0, sizeof(env.operations[0]));
            env.operations[0].op = uim_PATCH_OP_SET_COMPONENT_PROPERTY;
            snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
            env.operations[0].handle = h;
            env.operations[0].property_id = uim_PROPERTY_MIN;
            env.operations[0].value = uim_value_float(80.0);
            CHECK(uim_edit_apply_patch(s2, &env, &ack) == uim_OK);
            CHECK(ack.status == uim_ACK_REJECTED);
            CHECK(ack.error_code == uim_EDIT_ERR_VALIDATION_FAILED);
            CHECK(uim_runtime_session_layout_revision(s2) == rev_at);
        }

        /* Reject: stable key already used by another node in the same page. */
        {
            uint64_t rev_at = uim_runtime_session_layout_revision(s2);
            fill_env(&env, sid2, "doc-newops", rev_at, 3041u, 0u, tok2, 1u);
            memset(&env.operations[0], 0, sizeof(env.operations[0]));
            env.operations[0].op = uim_PATCH_OP_SET_STABLE_KEY;
            snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
            env.operations[0].handle = h;
            snprintf(env.operations[0].stable_key, sizeof(env.operations[0].stable_key), "%s", "panel.b");
            CHECK(uim_edit_apply_patch(s2, &env, &ack) == uim_OK);
            CHECK(ack.status == uim_ACK_REJECTED);
            CHECK(ack.error_code == uim_EDIT_ERR_VALIDATION_FAILED);
            CHECK(uim_runtime_session_layout_revision(s2) == rev_at);
        }

        /* SET_STABLE_KEY: node renames within its page; handle identity kept. */
        fill_env(&env, sid2, "doc-newops", uim_runtime_session_layout_revision(s2), 304u, 0u, tok2, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_SET_STABLE_KEY;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = h;
        snprintf(env.operations[0].stable_key, sizeof(env.operations[0].stable_key), "%s", "panel.c");
        CHECK(uim_edit_apply_patch(s2, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        CHECK(uim_edit_sync(s2, &syreq, &sync) == uim_OK);
        CHECK(find_node(&sync, "panel.c") != NULL);
        CHECK(find_node(&sync, "panel.a") == NULL);

        /* ADD_PAGE: structural op bumps revision, ack carries the created page
         * id, and the page resolves in the manager. */
        {
            uint64_t rev_before = uim_runtime_session_layout_revision(s2);
            uim_PageId created = uim_PAGE_INVALID;
            fill_env(&env, sid2, "doc-newops", rev_before, 305u, 0u, tok2, 1u);
            memset(&env.operations[0], 0, sizeof(env.operations[0]));
            env.operations[0].op = uim_PATCH_OP_ADD_PAGE;
            snprintf(env.operations[0].page_name, sizeof(env.operations[0].page_name), "%s", "side");
            CHECK(uim_edit_apply_patch(s2, &env, &ack) == uim_OK);
            CHECK(ack.status == uim_ACK_ACCEPTED);
            CHECK(!ack.noop);
            CHECK(ack.created_page != uim_PAGE_INVALID);
            CHECK(uim_runtime_session_layout_revision(s2) == rev_before + 1u);
            CHECK(uim_page_find(mgr2, "side", &created) == uim_OK);
            CHECK(created == ack.created_page);
        }

        /* REMOVE_PAGE: structural op bumps revision and drops the page. */
        {
            uint64_t rev_before = uim_runtime_session_layout_revision(s2);
            uim_PageId gone = uim_PAGE_INVALID;
            fill_env(&env, sid2, "doc-newops", rev_before, 306u, 0u, tok2, 1u);
            memset(&env.operations[0], 0, sizeof(env.operations[0]));
            env.operations[0].op = uim_PATCH_OP_REMOVE_PAGE;
            snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "side");
            CHECK(uim_edit_apply_patch(s2, &env, &ack) == uim_OK);
            CHECK(ack.status == uim_ACK_ACCEPTED);
            CHECK(!ack.noop);
            CHECK(uim_runtime_session_layout_revision(s2) == rev_before + 1u);
            CHECK(uim_page_find(mgr2, "side", &gone) != uim_OK);
        }

        /* Reject: removing the active (main) page keeps revision. */
        {
            uint64_t rev_before = uim_runtime_session_layout_revision(s2);
            fill_env(&env, sid2, "doc-newops", rev_before, 308u, 0u, tok2, 1u);
            memset(&env.operations[0], 0, sizeof(env.operations[0]));
            env.operations[0].op = uim_PATCH_OP_REMOVE_PAGE;
            snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "main");
            CHECK(uim_edit_apply_patch(s2, &env, &ack) == uim_OK);
            CHECK(ack.status == uim_ACK_REJECTED);
            CHECK(uim_runtime_session_layout_revision(s2) == rev_before);
        }

        /* Reject: removing a nonexistent page keeps revision. */
        {
            uint64_t rev_before = uim_runtime_session_layout_revision(s2);
            fill_env(&env, sid2, "doc-newops", rev_before, 309u, 0u, tok2, 1u);
            memset(&env.operations[0], 0, sizeof(env.operations[0]));
            env.operations[0].op = uim_PATCH_OP_REMOVE_PAGE;
            snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "ghost");
            CHECK(uim_edit_apply_patch(s2, &env, &ack) == uim_OK);
            CHECK(ack.status == uim_ACK_REJECTED);
            CHECK(uim_runtime_session_layout_revision(s2) == rev_before);
        }

        /* Reject: invalid rect (negative height). */
        fill_env(&env, sid2, "doc-newops", uim_runtime_session_layout_revision(s2), 307u, 0u, tok2, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_SET_RECT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.c");
        env.operations[0].handle = h;
        env.operations[0].rect = (uim_Rect){0.0f, 0.0f, 50.0f, -5.0f};
        CHECK(uim_edit_apply_patch(s2, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);

        CHECK(uim_runtime_session_shutdown(s2) == uim_OK);
        uim_runtime_session_destroy(s2);
        uim_component_manager_destroy(mgr2);
    }

    /* ADD_NODE with the two builtin numeric types: instantiate, attach, write
     * value, and hit-test by local_rect; an unregistered type is rejected. */
    {
        UIM_ComponentManager *mgr4 = NULL;
        UIM_RuntimeSession *s4 = NULL;
        uim_PageId pg4 = uim_PAGE_INVALID;
        uint64_t sid4 = 0;
        char tok4[64] = "lock-4";
        uim_SyncRequest syreq4 = {0};
        const uim_NodeInstanceRecord *na = NULL;
        uim_NodeId hit = uim_NODE_INVALID;
        uim_NodeInfo hit_info = {0};
        uint64_t rev_at;

        CHECK(setup_document(&mgr4, &s4, &pg4, "doc-nodes", 0u) == uim_OK);
        sid4 = uim_runtime_session_id(s4);
        CHECK(acquire_lock(s4, "doc-nodes", "main", tok4, sizeof(tok4)) == uim_OK);

        fill_env(&env, sid4, "doc-nodes", uim_runtime_session_layout_revision(s4), 401u, 0u, tok4, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_ADD_NODE;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "num.a");
        env.operations[0].component_id = uim_COMPONENT_NUMERIC_FIELD;
        env.operations[0].rect = (uim_Rect){0.0f, 150.0f, 120.0f, 60.0f};
        env.operations[0].visible = true;
        env.operations[0].enabled = true;
        CHECK(uim_edit_apply_patch(s4, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        CHECK(ack.canonical_count == 1u);
        CHECK(ack.canonical[0].handle.generation == 1u);

        fill_env(&env, sid4, "doc-nodes", uim_runtime_session_layout_revision(s4), 402u, 0u, tok4, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_ADD_NODE;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "step.a");
        env.operations[0].component_id = uim_COMPONENT_STEPPER;
        env.operations[0].rect = (uim_Rect){150.0f, 150.0f, 120.0f, 60.0f};
        env.operations[0].visible = true;
        env.operations[0].enabled = true;
        CHECK(uim_edit_apply_patch(s4, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);

        syreq4.session_id = sid4;
        snprintf(syreq4.document_id, sizeof(syreq4.document_id), "%s", "doc-nodes");
        CHECK(uim_edit_sync(s4, &syreq4, &sync) == uim_OK);
        na = find_node(&sync, "num.a");
        CHECK(na != NULL);

        /* Attach the numeric instance and write its value; canonical echoes it. */
        fill_env(&env, sid4, "doc-nodes", uim_runtime_session_layout_revision(s4), 403u, 0u, tok4, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_ATTACH_COMPONENT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "num.a");
        env.operations[0].handle = na->handle;
        env.operations[0].component_id = uim_COMPONENT_NUMERIC_FIELD;
        CHECK(uim_edit_apply_patch(s4, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        CHECK(ack.canonical[0].instance_id != uim_COMPONENT_INSTANCE_INVALID);

        fill_env(&env, sid4, "doc-nodes", uim_runtime_session_layout_revision(s4), 404u, 0u, tok4, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_SET_COMPONENT_PROPERTY;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "num.a");
        env.operations[0].handle = na->handle;
        env.operations[0].property_id = uim_PROPERTY_VALUE;
        env.operations[0].value = uim_value_float(33.0);
        CHECK(uim_edit_apply_patch(s4, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        CHECK(ack.canonical[0].property_id == uim_PROPERTY_VALUE);
        CHECK(fabs(ack.canonical[0].value.as.real - 33.0) < 1e-6);

        /* Hit-test the numeric node by local_rect. */
        hit = uim_runtime_pick(s4, pg4, 60.0f, 180.0f);
        CHECK(hit != uim_NODE_INVALID);
        CHECK(uim_node_get(mgr4, hit, &hit_info) == uim_OK);
        CHECK(strcmp(hit_info.stable_key, "num.a") == 0);

        /* Unregistered component id rejected on ADD_NODE; state and revision kept. */
        rev_at = uim_runtime_session_layout_revision(s4);
        fill_env(&env, sid4, "doc-nodes", rev_at, 405u, 0u, tok4, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_ADD_NODE;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "bad.a");
        env.operations[0].component_id = 0x000100FFu;
        env.operations[0].rect = (uim_Rect){0.0f, 260.0f, 40.0f, 40.0f};
        env.operations[0].visible = true;
        env.operations[0].enabled = true;
        CHECK(uim_edit_apply_patch(s4, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);
        CHECK(ack.error_code == uim_EDIT_ERR_VALIDATION_FAILED);
        CHECK(uim_runtime_session_layout_revision(s4) == rev_at);

        CHECK(uim_runtime_session_shutdown(s4) == uim_OK);
        uim_runtime_session_destroy(s4);
        uim_component_manager_destroy(mgr4);
    }

    /* ---------- Batch-forward resolution, atomic reject, CLEAR, node payload ---------- */
    {
        UIM_ComponentManager *mgr5 = NULL;
        UIM_RuntimeSession *s5 = NULL;
        uim_PageId pg5 = uim_PAGE_INVALID;
        char tok5[UIM_EDIT_TOKEN_CAP] = {0};
        uim_SyncRequest syreq5 = {0};
        uint64_t sid5, rev_at;
        uim_Result pr;
        uim_NodeInfo ni = {0};
        uim_Value v = {0};

        CHECK(setup_document(&mgr5, &s5, &pg5, "doc-batch", 0u) == uim_OK);
        sid5 = uim_runtime_session_id(s5);
        CHECK(acquire_lock(s5, "doc-batch", "main", tok5, sizeof(tok5)) == uim_OK);
        syreq5.session_id = sid5;
        snprintf(syreq5.document_id, sizeof(syreq5.document_id), "%s", "doc-batch");
        CHECK(uim_edit_sync(s5, &syreq5, &sync) == uim_OK);

        /* Parent-first batch: parent then child both resolve and land together. */
        rev_at = uim_runtime_session_layout_revision(s5);
        fill_env(&env, sid5, "doc-batch", rev_at, 501u, 0u, tok5, 2u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_ADD_NODE;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "batch.p");
        env.operations[0].component_id = uim_COMPONENT_LABEL;
        env.operations[0].rect = (uim_Rect){0.0f, 200.0f, 80.0f, 60.0f};
        env.operations[0].visible = true; env.operations[0].enabled = true;
        memset(&env.operations[1], 0, sizeof(env.operations[1]));
        env.operations[1].op = uim_PATCH_OP_ADD_NODE;
        snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "batch.c");
        snprintf(env.operations[1].parent_id, sizeof(env.operations[1].parent_id), "%s", "batch.p");
        env.operations[1].component_id = uim_COMPONENT_LABEL;
        env.operations[1].rect = (uim_Rect){5.0f, 210.0f, 40.0f, 40.0f};
        env.operations[1].visible = true; env.operations[1].enabled = true;
        CHECK(uim_edit_apply_patch(s5, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        CHECK(!ack.noop);
        CHECK(uim_runtime_session_layout_revision(s5) == rev_at + 1u);
        CHECK(uim_edit_sync(s5, &syreq5, &sync) == uim_OK);
        CHECK(find_node(&sync, "batch.p") != NULL);
        CHECK(find_node(&sync, "batch.c") != NULL);

        /* Child-before-parent: whole batch rejected, nothing applied. */
        rev_at = uim_runtime_session_layout_revision(s5);
        fill_env(&env, sid5, "doc-batch", rev_at, 502u, 0u, tok5, 2u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_ADD_NODE;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "bad.c");
        snprintf(env.operations[0].parent_id, sizeof(env.operations[0].parent_id), "%s", "bad.parent");
        env.operations[0].component_id = uim_COMPONENT_LABEL;
        env.operations[0].rect = (uim_Rect){0.0f, 0.0f, 20.0f, 20.0f};
        env.operations[1].op = uim_PATCH_OP_ADD_NODE;
        snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "bad.parent");
        env.operations[1].component_id = uim_COMPONENT_LABEL;
        env.operations[1].rect = (uim_Rect){0.0f, 0.0f, 20.0f, 20.0f};
        CHECK(uim_edit_apply_patch(s5, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);
        CHECK(uim_runtime_session_layout_revision(s5) == rev_at);
        CHECK(uim_edit_sync(s5, &syreq5, &sync) == uim_OK);
        CHECK(find_node(&sync, "bad.c") == NULL);
        CHECK(find_node(&sync, "bad.parent") == NULL);

        /* Atomic reject: a later illegal op keeps the earlier op out too. */
        rev_at = uim_runtime_session_layout_revision(s5);
        fill_env(&env, sid5, "doc-batch", rev_at, 503u, 0u, tok5, 2u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_ADD_NODE;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "atom.n");
        env.operations[0].component_id = uim_COMPONENT_LABEL;
        env.operations[0].rect = (uim_Rect){0.0f, 0.0f, 20.0f, 20.0f};
        env.operations[1].op = (uim_PatchOpType)99u;
        CHECK(uim_edit_apply_patch(s5, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);
        CHECK(uim_runtime_session_layout_revision(s5) == rev_at);
        CHECK(uim_edit_sync(s5, &syreq5, &sync) == uim_OK);
        CHECK(find_node(&sync, "atom.n") == NULL);

        /* Batch ADD_PAGE then ADD_NODE into the new page. */
        rev_at = uim_runtime_session_layout_revision(s5);
        fill_env(&env, sid5, "doc-batch", rev_at, 504u, 0u, tok5, 2u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_ADD_PAGE;
        snprintf(env.operations[0].page_name, sizeof(env.operations[0].page_name), "%s", "batchpage");
        memset(&env.operations[1], 0, sizeof(env.operations[1]));
        env.operations[1].op = uim_PATCH_OP_ADD_NODE;
        snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "bp.n");
        snprintf(env.operations[1].new_page_id, sizeof(env.operations[1].new_page_id), "%s", "batchpage");
        env.operations[1].component_id = uim_COMPONENT_LABEL;
        env.operations[1].rect = (uim_Rect){0.0f, 0.0f, 30.0f, 30.0f};
        CHECK(uim_edit_apply_patch(s5, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        CHECK(uim_runtime_session_layout_revision(s5) == rev_at + 1u);

        /* ADD_NODE carries action_id and component config, readable back. */
        rev_at = uim_runtime_session_layout_revision(s5);
        fill_env(&env, sid5, "doc-batch", rev_at, 505u, 0u, tok5, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_ADD_NODE;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "cfg.n");
        env.operations[0].component_id = uim_COMPONENT_LABEL;
        env.operations[0].rect = (uim_Rect){0.0f, 260.0f, 30.0f, 30.0f};
        env.operations[0].action_id = 7u;
        env.operations[0].component_config_size = 3u;
        env.operations[0].component_config[0] = 'c';
        env.operations[0].component_config[1] = 'f';
        env.operations[0].component_config[2] = 'g';
        CHECK(uim_edit_apply_patch(s5, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        {
            uim_NodeId cfg_nid = uim_NODE_INVALID;
            CHECK(uim_node_find_stable_key(mgr5, pg5, "cfg.n", &cfg_nid) == uim_OK);
            CHECK(uim_node_get(mgr5, cfg_nid, &ni) == uim_OK);
            CHECK(ni.action_id == 7u);
            CHECK(ni.component_config_size == 3u);
            CHECK(ni.component_config != NULL);
            CHECK(((const char *)ni.component_config)[0] == 'c');
        }

        /* Batch ATTACH + SET: the node attached earlier in the batch is targeted. */
        rev_at = uim_runtime_session_layout_revision(s5);
        fill_env(&env, sid5, "doc-batch", rev_at, 506u, 0u, tok5, 3u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_ADD_NODE;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "prop.n");
        env.operations[0].component_id = uim_COMPONENT_NUMERIC_FIELD;
        env.operations[0].rect = (uim_Rect){0.0f, 300.0f, 60.0f, 40.0f};
        memset(&env.operations[1], 0, sizeof(env.operations[1]));
        env.operations[1].op = uim_PATCH_OP_ATTACH_COMPONENT;
        snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "prop.n");
        env.operations[1].component_id = uim_COMPONENT_NUMERIC_FIELD;
        memset(&env.operations[2], 0, sizeof(env.operations[2]));
        env.operations[2].op = uim_PATCH_OP_SET_COMPONENT_PROPERTY;
        snprintf(env.operations[2].node_id, sizeof(env.operations[2].node_id), "%s", "prop.n");
        env.operations[2].property_id = uim_PROPERTY_VALUE;
        env.operations[2].value = uim_value_float(25.0);
        CHECK(uim_edit_apply_patch(s5, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        CHECK(ack.canonical[ack.canonical_count - 1u].property_id == uim_PROPERTY_VALUE);
        {
            uim_ComponentInstanceId inst = ack.canonical[ack.canonical_count - 1u].instance_id;
            CHECK(inst != uim_COMPONENT_INSTANCE_INVALID);
            pr = uim_component_instance_get_property(mgr5, inst, uim_PROPERTY_VALUE, &v);
            CHECK(pr == uim_OK);
            CHECK(fabs(v.as.real - 25.0) < 1e-6);

            /* CLEAR the override: falls back to the registry default. */
            rev_at = uim_runtime_session_layout_revision(s5);
            fill_env(&env, sid5, "doc-batch", rev_at, 507u, 0u, tok5, 1u);
            memset(&env.operations[0], 0, sizeof(env.operations[0]));
            env.operations[0].op = uim_PATCH_OP_CLEAR_COMPONENT_PROPERTY;
            snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "prop.n");
            env.operations[0].instance_id = inst;
            env.operations[0].property_id = uim_PROPERTY_VALUE;
            CHECK(uim_edit_apply_patch(s5, &env, &ack) == uim_OK);
            CHECK(ack.status == uim_ACK_ACCEPTED);
            pr = uim_component_instance_get_property(mgr5, inst, uim_PROPERTY_VALUE, &v);
            CHECK(pr == uim_ERR_NOT_FOUND);
        }

        CHECK(uim_runtime_session_shutdown(s5) == uim_OK);
        uim_runtime_session_destroy(s5);
        uim_component_manager_destroy(mgr5);
    }

    /* ---------- Fix: REMOVE_NODE purges the whole subtree session entries ---------- */
    {
        UIM_ComponentManager *mgr6 = NULL;
        UIM_RuntimeSession *s6 = NULL;
        uim_PageId pg6 = uim_PAGE_INVALID;
        uim_NodeDesc desc6 = {0};
        uim_NodeId root = uim_NODE_INVALID, c1 = uim_NODE_INVALID;
        uim_NodeId g1 = uim_NODE_INVALID, g2 = uim_NODE_INVALID;
        uim_RuntimeSessionConfig sc6 = {0};
        uim_Result pr;
        uint64_t rev_at;
        char tok6[UIM_EDIT_TOKEN_CAP] = {0};
        uint64_t sid6;

        pr = uim_component_manager_create(&(UIM_ComponentManagerConfig){0}, &mgr6);
        CHECK(pr == uim_OK);
        CHECK(uim_page_create(mgr6, "main", &pg6) == uim_OK);
        desc6.stable_key = "tree.root";
        desc6.page_id = pg6;
        desc6.component_id = uim_COMPONENT_LABEL;
        desc6.local_rect = (uim_Rect){0.0f, 0.0f, 100.0f, 100.0f};
        desc6.visible = true; desc6.enabled = true;
        CHECK(uim_node_create(mgr6, &desc6, &root) == uim_OK);
        desc6.stable_key = "tree.child1";
        desc6.parent_id = root;
        CHECK(uim_node_create(mgr6, &desc6, &c1) == uim_OK);
        desc6.stable_key = "tree.grand1";
        desc6.parent_id = c1;
        CHECK(uim_node_create(mgr6, &desc6, &g1) == uim_OK);
        desc6.stable_key = "tree.grand2";
        desc6.parent_id = c1;
        CHECK(uim_node_create(mgr6, &desc6, &g2) == uim_OK);

        sc6.document_id = "doc-subtree";
        sc6.manager = mgr6;
        sc6.initial_page = pg6;
        CHECK(uim_runtime_session_create(&sc6, &s6) == uim_OK);
        sid6 = uim_runtime_session_id(s6);
        CHECK(acquire_lock(s6, "doc-subtree", "main", tok6, sizeof(tok6)) == uim_OK);
        CHECK(uim_edit_sync(s6, NULL, &sync) == uim_OK);
        CHECK(find_node(&sync, "tree.root") != NULL);
        CHECK(find_node(&sync, "tree.child1") != NULL);
        CHECK(find_node(&sync, "tree.grand1") != NULL);
        CHECK(find_node(&sync, "tree.grand2") != NULL);

        /* Remove the root: every descendant session entry is purged too. */
        rev_at = uim_runtime_session_layout_revision(s6);
        fill_env(&env, sid6, "doc-subtree", rev_at, 510u, 0u, tok6, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_REMOVE_NODE;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "tree.root");
        env.operations[0].handle = find_node(&sync, "tree.root")->handle;
        CHECK(uim_edit_apply_patch(s6, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        CHECK(uim_runtime_session_layout_revision(s6) == rev_at + 1u);
        CHECK(uim_edit_sync(s6, NULL, &sync) == uim_OK);
        CHECK(find_node(&sync, "tree.root") == NULL);
        CHECK(find_node(&sync, "tree.child1") == NULL);
        CHECK(find_node(&sync, "tree.grand1") == NULL);
        CHECK(find_node(&sync, "tree.grand2") == NULL);

        /* Parent-first re-add: no leftover entry mis-read as a duplicate. */
        rev_at = uim_runtime_session_layout_revision(s6);
        fill_env(&env, sid6, "doc-subtree", rev_at, 511u, 0u, tok6, 2u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_ADD_NODE;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "tree.root");
        env.operations[0].component_id = uim_COMPONENT_LABEL;
        env.operations[0].rect = (uim_Rect){0.0f, 0.0f, 80.0f, 60.0f};
        env.operations[0].visible = true; env.operations[0].enabled = true;
        memset(&env.operations[1], 0, sizeof(env.operations[1]));
        env.operations[1].op = uim_PATCH_OP_ADD_NODE;
        snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "tree.child1");
        snprintf(env.operations[1].parent_id, sizeof(env.operations[1].parent_id), "%s", "tree.root");
        env.operations[1].component_id = uim_COMPONENT_LABEL;
        env.operations[1].rect = (uim_Rect){5.0f, 10.0f, 40.0f, 40.0f};
        env.operations[1].visible = true; env.operations[1].enabled = true;
        CHECK(uim_edit_apply_patch(s6, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        CHECK(uim_runtime_session_layout_revision(s6) == rev_at + 1u);
        CHECK(uim_edit_sync(s6, NULL, &sync) == uim_OK);
        CHECK(find_node(&sync, "tree.root") != NULL);
        CHECK(find_node(&sync, "tree.child1") != NULL);

        CHECK(uim_runtime_session_shutdown(s6) == uim_OK);
        uim_runtime_session_destroy(s6);
        uim_component_manager_destroy(mgr6);
    }

    /* ---------- Fix: DETACH then same-batch re-ATTACH + SET keeps new value ---------- */
    {
        UIM_ComponentManager *mgr7 = NULL;
        UIM_RuntimeSession *s7 = NULL;
        uim_PageId pg7 = uim_PAGE_INVALID;
        uim_ComponentInstanceId inst = uim_COMPONENT_INSTANCE_INVALID;
        uim_Value v = {0};
        uim_Result pr;
        uint64_t rev_at;
        char tok7[UIM_EDIT_TOKEN_CAP] = {0};
        uint64_t sid7;

        CHECK(setup_document(&mgr7, &s7, &pg7, "doc-reattach", 0u) == uim_OK);
        sid7 = uim_runtime_session_id(s7);
        CHECK(acquire_lock(s7, "doc-reattach", "main", tok7, sizeof(tok7)) == uim_OK);
        CHECK(uim_edit_sync(s7, NULL, &sync) == uim_OK);

        /* Attach numeric field and write v1=25 in one batch. */
        fill_env(&env, sid7, "doc-reattach", 0u, 520u, 0u, tok7, 2u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_ATTACH_COMPONENT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].component_id = uim_COMPONENT_NUMERIC_FIELD;
        memset(&env.operations[1], 0, sizeof(env.operations[1]));
        env.operations[1].op = uim_PATCH_OP_SET_COMPONENT_PROPERTY;
        snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "panel.a");
        env.operations[1].property_id = uim_PROPERTY_VALUE;
        env.operations[1].value = uim_value_float(25.0);
        CHECK(uim_edit_apply_patch(s7, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        inst = ack.canonical[ack.canonical_count - 1u].instance_id;
        CHECK(inst != uim_COMPONENT_INSTANCE_INVALID);
        pr = uim_component_instance_get_property(mgr7, inst, uim_PROPERTY_VALUE, &v);
        CHECK(pr == uim_OK);
        CHECK(fabs(v.as.real - 25.0) < 1e-6);

        /* Detach the component. */
        rev_at = uim_runtime_session_layout_revision(s7);
        fill_env(&env, sid7, "doc-reattach", rev_at, 521u, 0u, tok7, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_DETACH_COMPONENT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].component_id = uim_COMPONENT_NUMERIC_FIELD;
        CHECK(uim_edit_apply_patch(s7, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);

        /* Re-attach and write v2=40 in one batch: the new instance wins, no loss. */
        rev_at = uim_runtime_session_layout_revision(s7);
        fill_env(&env, sid7, "doc-reattach", rev_at, 522u, 0u, tok7, 2u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_ATTACH_COMPONENT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].component_id = uim_COMPONENT_NUMERIC_FIELD;
        memset(&env.operations[1], 0, sizeof(env.operations[1]));
        env.operations[1].op = uim_PATCH_OP_SET_COMPONENT_PROPERTY;
        snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "panel.a");
        env.operations[1].property_id = uim_PROPERTY_VALUE;
        env.operations[1].value = uim_value_float(40.0);
        CHECK(uim_edit_apply_patch(s7, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        inst = ack.canonical[ack.canonical_count - 1u].instance_id;
        CHECK(inst != uim_COMPONENT_INSTANCE_INVALID);
        pr = uim_component_instance_get_property(mgr7, inst, uim_PROPERTY_VALUE, &v);
        CHECK(pr == uim_OK);
        CHECK(fabs(v.as.real - 40.0) < 1e-6);

        CHECK(uim_runtime_session_shutdown(s7) == uim_OK);
        uim_runtime_session_destroy(s7);
        uim_component_manager_destroy(mgr7);
    }

    /* ---------- Fix: ADD_NODE carries binding_id back through the manager ---------- */
    {
        UIM_ComponentManager *mgr8 = NULL;
        UIM_RuntimeSession *s8 = NULL;
        uim_PageId pg8 = uim_PAGE_INVALID;
        uim_NodeInfo ni = {0};
        uim_NodeId nid = uim_NODE_INVALID;
        uint64_t rev_at;
        char tok8[UIM_EDIT_TOKEN_CAP] = {0};
        uint64_t sid8;

        CHECK(setup_document(&mgr8, &s8, &pg8, "doc-binding", 0u) == uim_OK);
        sid8 = uim_runtime_session_id(s8);
        CHECK(acquire_lock(s8, "doc-binding", "main", tok8, sizeof(tok8)) == uim_OK);
        CHECK(uim_edit_sync(s8, NULL, &sync) == uim_OK);

        rev_at = uim_runtime_session_layout_revision(s8);
        fill_env(&env, sid8, "doc-binding", rev_at, 530u, 0u, tok8, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_ADD_NODE;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "bind.n");
        env.operations[0].component_id = uim_COMPONENT_LABEL;
        env.operations[0].rect = (uim_Rect){0.0f, 300.0f, 30.0f, 30.0f};
        env.operations[0].binding_id = 42u;
        env.operations[0].visible = true; env.operations[0].enabled = true;
        CHECK(uim_edit_apply_patch(s8, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        CHECK(uim_node_find_stable_key(mgr8, pg8, "bind.n", &nid) == uim_OK);
        CHECK(uim_node_get(mgr8, nid, &ni) == uim_OK);
        CHECK(ni.binding_id == 42u);

        CHECK(uim_runtime_session_shutdown(s8) == uim_OK);
        uim_runtime_session_destroy(s8);
        uim_component_manager_destroy(mgr8);
    }

    /* ---------- Atomicity, ownership, capacity regression ---------- */
    {
        UIM_ComponentManager *mgrA = NULL;
        UIM_RuntimeSession *sA = NULL;
        uim_PageId pgA = uim_PAGE_INVALID;
        uim_NodeId nidA = uim_NODE_INVALID;
        char tokA[UIM_EDIT_TOKEN_CAP] = {0};
        uint64_t sidA, rev0, cmd = 900u;
        const uim_NodeInstanceRecord *na, *nb;
        uim_ComponentInstanceId inst_a = 0u, inst_b = 0u;
        uim_Value intval;
        size_t k;

        CHECK(setup_document(&mgrA, &sA, &pgA, "doc-atomic", 0u) == uim_OK);
        sidA = uim_runtime_session_id(sA);
        CHECK(acquire_lock(sA, "doc-atomic", "main", tokA, sizeof(tokA)) == uim_OK);
        CHECK(uim_edit_sync(sA, NULL, &sync) == uim_OK);
        na = find_node(&sync, "panel.a");
        nb = find_node(&sync, "panel.b");
        CHECK(na != NULL && nb != NULL);

        /* (a) ADD_NODE + ADD_PAGE to an existing page: whole batch rejected, node
         *     absent, revision unchanged. */
        rev0 = uim_runtime_session_layout_revision(sA);
        fill_env(&env, sidA, "doc-atomic", rev0, cmd++, 0u, tokA, 2u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_ADD_NODE;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "atom.n");
        env.operations[0].component_id = uim_COMPONENT_LABEL;
        env.operations[0].visible = true; env.operations[0].enabled = true;
        memset(&env.operations[1], 0, sizeof(env.operations[1]));
        env.operations[1].op = uim_PATCH_OP_ADD_PAGE;
        snprintf(env.operations[1].page_name, sizeof(env.operations[1].page_name), "%s", "main");
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);
        CHECK(uim_node_find_stable_key(mgrA, pgA, "atom.n", &nidA) != uim_OK);
        CHECK(uim_runtime_session_layout_revision(sA) == rev0);

        /* (b) Two SET_STABLE_KEY renaming to the same key: rejected, names kept. */
        fill_env(&env, sidA, "doc-atomic", rev0, cmd++, 0u, tokA, 2u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_SET_STABLE_KEY;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = na->handle;
        snprintf(env.operations[0].stable_key, sizeof(env.operations[0].stable_key), "%s", "dup");
        memset(&env.operations[1], 0, sizeof(env.operations[1]));
        env.operations[1].op = uim_PATCH_OP_SET_STABLE_KEY;
        snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "panel.b");
        env.operations[1].handle = nb->handle;
        snprintf(env.operations[1].stable_key, sizeof(env.operations[1].stable_key), "%s", "dup");
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);
        CHECK(uim_node_find_stable_key(mgrA, pgA, "panel.a", &nidA) == uim_OK);
        CHECK(uim_node_find_stable_key(mgrA, pgA, "panel.b", &nidA) == uim_OK);
        CHECK(uim_runtime_session_layout_revision(sA) == rev0);

        /* (c) ADD_NODE + illegal SET: rejected, node/instance absent, revision kept. */
        fill_env(&env, sidA, "doc-atomic", rev0, cmd++, 0u, tokA, 2u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_ADD_NODE;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "atom.n");
        env.operations[0].component_id = uim_COMPONENT_LABEL;
        env.operations[0].visible = true; env.operations[0].enabled = true;
        memset(&env.operations[1], 0, sizeof(env.operations[1]));
        env.operations[1].op = uim_PATCH_OP_SET_COMPONENT_PROPERTY;
        snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "atom.n");
        env.operations[1].property_id = 999u;
        env.operations[1].value = uim_value_float(1.0);
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);
        CHECK(uim_node_find_stable_key(mgrA, pgA, "atom.n", &nidA) != uim_OK);
        CHECK(uim_runtime_session_layout_revision(sA) == rev0);

        /* (d) Batch remove where the second target is missing: all kept. */
        fill_env(&env, sidA, "doc-atomic", rev0, cmd++, 0u, tokA, 2u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_REMOVE_NODE;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = na->handle;
        memset(&env.operations[1], 0, sizeof(env.operations[1]));
        env.operations[1].op = uim_PATCH_OP_REMOVE_NODE;
        snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "nope");
        env.operations[1].handle = nb->handle;
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);
        CHECK(uim_node_find_stable_key(mgrA, pgA, "panel.a", &nidA) == uim_OK);
        CHECK(uim_runtime_session_layout_revision(sA) == rev0);

        /* Commit: attach numeric to panel.a, stepper to panel.b. */
        fill_env(&env, sidA, "doc-atomic", rev0, cmd++, 0u, tokA, 2u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_ATTACH_COMPONENT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = na->handle;
        env.operations[0].component_id = uim_COMPONENT_NUMERIC_FIELD;
        memset(&env.operations[1], 0, sizeof(env.operations[1]));
        env.operations[1].op = uim_PATCH_OP_ATTACH_COMPONENT;
        snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "panel.b");
        env.operations[1].handle = nb->handle;
        env.operations[1].component_id = uim_COMPONENT_STEPPER;
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        inst_a = ack.canonical[0].instance_id;
        inst_b = ack.canonical[1].instance_id;
        CHECK(inst_a != 0u && inst_b != 0u);

        /* Ownership: own instance SET succeeds. */
        fill_env(&env, sidA, "doc-atomic", uim_runtime_session_layout_revision(sA), cmd++, 0u, tokA, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_SET_COMPONENT_PROPERTY;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = na->handle;
        env.operations[0].instance_id = inst_a;
        env.operations[0].property_id = uim_PROPERTY_VALUE;
        env.operations[0].value = uim_value_float(25.0);
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);

        /* Foreign instance SET/CLEAR/DETACH are rejected; state unchanged. */
        fill_env(&env, sidA, "doc-atomic", uim_runtime_session_layout_revision(sA), cmd++, 0u, tokA, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_SET_COMPONENT_PROPERTY;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = na->handle;
        env.operations[0].instance_id = inst_b;
        env.operations[0].property_id = uim_PROPERTY_VALUE;
        env.operations[0].value = uim_value_float(80.0);
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);

        fill_env(&env, sidA, "doc-atomic", uim_runtime_session_layout_revision(sA), cmd++, 0u, tokA, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_CLEAR_COMPONENT_PROPERTY;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = na->handle;
        env.operations[0].instance_id = inst_b;
        env.operations[0].property_id = uim_PROPERTY_VALUE;
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);

        fill_env(&env, sidA, "doc-atomic", uim_runtime_session_layout_revision(sA), cmd++, 0u, tokA, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_DETACH_COMPONENT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = na->handle;
        env.operations[0].instance_id = inst_b;
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);

        /* Pending-attach rejects: unknown property, wrong type, out of range. */
        fill_env(&env, sidA, "doc-atomic", uim_runtime_session_layout_revision(sA), cmd++, 0u, tokA, 2u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_ATTACH_COMPONENT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.b");
        env.operations[0].handle = nb->handle;
        env.operations[0].component_id = uim_COMPONENT_NUMERIC_FIELD;
        memset(&env.operations[1], 0, sizeof(env.operations[1]));
        env.operations[1].op = uim_PATCH_OP_SET_COMPONENT_PROPERTY;
        snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "panel.b");
        env.operations[1].property_id = 999u;
        env.operations[1].value = uim_value_float(1.0);
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);

        intval.type = uim_VALUE_INT64;
        intval.as.integer = 5;
        fill_env(&env, sidA, "doc-atomic", uim_runtime_session_layout_revision(sA), cmd++, 0u, tokA, 2u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_ATTACH_COMPONENT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.b");
        env.operations[0].handle = nb->handle;
        env.operations[0].component_id = uim_COMPONENT_NUMERIC_FIELD;
        memset(&env.operations[1], 0, sizeof(env.operations[1]));
        env.operations[1].op = uim_PATCH_OP_SET_COMPONENT_PROPERTY;
        snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "panel.b");
        env.operations[1].property_id = uim_PROPERTY_VALUE;
        env.operations[1].value = intval;
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);

        fill_env(&env, sidA, "doc-atomic", uim_runtime_session_layout_revision(sA), cmd++, 0u, tokA, 2u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_ATTACH_COMPONENT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.b");
        env.operations[0].handle = nb->handle;
        env.operations[0].component_id = uim_COMPONENT_NUMERIC_FIELD;
        memset(&env.operations[1], 0, sizeof(env.operations[1]));
        env.operations[1].op = uim_PATCH_OP_SET_COMPONENT_PROPERTY;
        snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "panel.b");
        env.operations[1].property_id = uim_PROPERTY_VALUE;
        env.operations[1].value = uim_value_float(150.0);
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);

        /* Capacity: 40 ADD_NODE in one envelope accepted, single revision +1. */
        rev0 = uim_runtime_session_layout_revision(sA);
        fill_env(&env, sidA, "doc-atomic", rev0, cmd++, 0u, tokA, 40u);
        for (k = 0u; k < 40u; ++k) {
            memset(&env.operations[k], 0, sizeof(env.operations[k]));
            env.operations[k].op = uim_PATCH_OP_ADD_NODE;
            snprintf(env.operations[k].node_id, sizeof(env.operations[k].node_id),
                     "cap.%u", (unsigned)k);
            env.operations[k].component_id = uim_COMPONENT_LABEL;
            env.operations[k].visible = true; env.operations[k].enabled = true;
        }
        CHECK(uim_edit_apply_patch(sA, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        CHECK(uim_runtime_session_layout_revision(sA) == rev0 + 1u);
        CHECK(uim_edit_sync(sA, NULL, &sync) == uim_OK);
        CHECK(sync.node_count >= 42u);

        CHECK(uim_runtime_session_shutdown(sA) == uim_OK);
        uim_runtime_session_destroy(sA);
        uim_component_manager_destroy(mgrA);
    }


    /* ---------- Codec: new op tail fields round-trip ---------- */
    {
        uim_PatchEnvelope e3;
        uim_PatchEnvelope dec;
        unsigned char *enc = NULL;
        size_t enc_size = 0u;
        fill_env(&e3, 0x12345678ULL, "doc-codec2", 9u, 77u, 11u, "lock-9", 5u);

        e3.operations[0].op = uim_PATCH_OP_SET_RECT;
        snprintf(e3.operations[0].node_id, sizeof(e3.operations[0].node_id), "%s", "panel.a");
        e3.operations[0].handle.index = 1u;
        e3.operations[0].handle.generation = 2u;
        e3.operations[0].rect = (uim_Rect){3.0f, 4.0f, 11.0f, 13.0f};
        e3.operations[0].action_id = 9u;
        e3.operations[0].binding_id = 123456789u;
        e3.operations[0].component_config_size = 4u;
        e3.operations[0].component_config[0] = 't';
        e3.operations[0].component_config[1] = 'e';
        e3.operations[0].component_config[2] = 's';
        e3.operations[0].component_config[3] = 't';

        e3.operations[1].op = uim_PATCH_OP_ATTACH_COMPONENT;
        snprintf(e3.operations[1].node_id, sizeof(e3.operations[1].node_id), "%s", "panel.a");
        e3.operations[1].component_id = uim_COMPONENT_STEPPER;
        e3.operations[1].instance_id = 42u;

        e3.operations[2].op = uim_PATCH_OP_SET_COMPONENT_PROPERTY;
        snprintf(e3.operations[2].node_id, sizeof(e3.operations[2].node_id), "%s", "panel.a");
        e3.operations[2].instance_id = 42u;
        e3.operations[2].property_id = uim_PROPERTY_ACTION_BINDING;
        e3.operations[2].value = uim_value_string("setting.jump", 12u);
        snprintf(e3.operations[2].value_text, sizeof(e3.operations[2].value_text), "%s", "setting.jump");

        e3.operations[3].op = uim_PATCH_OP_SET_STABLE_KEY;
        snprintf(e3.operations[3].node_id, sizeof(e3.operations[3].node_id), "%s", "panel.a");
        snprintf(e3.operations[3].stable_key, sizeof(e3.operations[3].stable_key), "%s", "panel.renamed");

        e3.operations[4].op = uim_PATCH_OP_ADD_PAGE;
        snprintf(e3.operations[4].page_name, sizeof(e3.operations[4].page_name), "%s", "side");

        CHECK(uim_edit_envelope_encode(&e3, &enc, &enc_size) == uim_OK);
        CHECK(uim_edit_envelope_decode(enc, enc_size, &dec) == uim_OK);
        CHECK(dec.operation_count == 5u);
        CHECK(dec.operations[0].action_id == 9u);
        CHECK(dec.operations[0].binding_id == 123456789u);
        CHECK(dec.operations[0].component_config_size == 4u);
        CHECK(dec.operations[0].component_config[0] == 't');
        CHECK(dec.operations[0].component_config[3] == 't');
        CHECK(dec.operations[1].component_id == uim_COMPONENT_STEPPER);
        CHECK(dec.operations[1].instance_id == 42u);
        CHECK(dec.operations[2].property_id == uim_PROPERTY_ACTION_BINDING);
        CHECK(dec.operations[2].value.type == uim_VALUE_STRING);
        CHECK(strcmp(dec.operations[2].value_text, "setting.jump") == 0);
        CHECK(dec.operations[2].value.as.string.data == dec.operations[2].value_text);
        CHECK(strcmp(dec.operations[3].stable_key, "panel.renamed") == 0);
        CHECK(strcmp(dec.operations[4].page_name, "side") == 0);
        uim_edit_bytes_free(enc);
    }

    /* ---------- Round 3: batch atomicity (front-loaded rejection) ---------- */
    {
        UIM_ComponentManager *mgrT = NULL;
        UIM_RuntimeSession *sT = NULL;
        uim_PageId pMain = uim_PAGE_INVALID, pSide = uim_PAGE_INVALID;
        uim_NodeId nA = uim_NODE_INVALID, nB = uim_NODE_INVALID, nC = uim_NODE_INVALID;
        uim_NodeDesc d = {0};
        uim_RuntimeSessionConfig scfg = {0};
        char tokT[UIM_EDIT_TOKEN_CAP] = {0};
        uint64_t sidT, rev0, cmd = 5000u;
        const uim_NodeInstanceRecord *na, *nb, *nc;
        struct Snap { uint64_t rev; size_t nodes, bounds, sel, mgr_nodes; };
        struct Snap before, after;

        UIM_ComponentManagerConfig mcfg = {0};
        CHECK(uim_component_manager_create(&mcfg, &mgrT) == uim_OK);
        CHECK(uim_page_create(mgrT, "main", &pMain) == uim_OK);
        CHECK(uim_page_create(mgrT, "side", &pSide) == uim_OK);

        d.stable_key = "panel.a"; d.page_id = pMain;
        d.local_rect = (uim_Rect){0.0f, 0.0f, 100.0f, 100.0f};
        d.visible = true; d.enabled = true;
        CHECK(uim_node_create(mgrT, &d, &nA) == uim_OK);
        d.stable_key = "panel.b";
        d.local_rect = (uim_Rect){200.0f, 0.0f, 100.0f, 100.0f};
        CHECK(uim_node_create(mgrT, &d, &nB) == uim_OK);
        d.stable_key = "panel.c"; d.parent_id = nA;
        d.local_rect = (uim_Rect){10.0f, 10.0f, 60.0f, 60.0f};
        CHECK(uim_node_create(mgrT, &d, &nC) == uim_OK);

        scfg.document_id = "doc-atom3";
        scfg.manager = mgrT;
        scfg.initial_page = pMain;
        CHECK(uim_runtime_session_create(&scfg, &sT) == uim_OK);
        sidT = uim_runtime_session_id(sT);
        CHECK(acquire_lock(sT, "doc-atom3", "main", tokT, sizeof(tokT)) == uim_OK);
        CHECK(uim_edit_sync(sT, NULL, &sync) == uim_OK);
        na = find_node(&sync, "panel.a");
        nb = find_node(&sync, "panel.b");
        nc = find_node(&sync, "panel.c");
        CHECK(na != NULL && nb != NULL && nc != NULL);

        #define SNAP_BEFORE() do { \
            before.rev = uim_runtime_session_layout_revision(sT); \
            CHECK(uim_edit_sync(sT, NULL, &sync) == uim_OK); \
            before.nodes = sync.node_count; before.bounds = sync.bounds_count; \
            before.sel = sync.selection.count; \
            { size_t mc = 0u; uim_page_get_node_count(mgrT, pMain, &mc); before.mgr_nodes = mc; } \
        } while (0)
        #define SNAP_AFTER_CHECK() do { \
            CHECK(uim_edit_sync(sT, NULL, &sync) == uim_OK); \
            after.nodes = sync.node_count; after.bounds = sync.bounds_count; \
            after.sel = sync.selection.count; \
            { size_t mc = 0u; uim_page_get_node_count(mgrT, pMain, &mc); after.mgr_nodes = mc; } \
            CHECK(uim_runtime_session_layout_revision(sT) == before.rev); \
            CHECK(after.nodes == before.nodes); CHECK(after.bounds == before.bounds); \
            CHECK(after.sel == before.sel); CHECK(after.mgr_nodes == before.mgr_nodes); \
        } while (0)

        /* (i) duplicate REMOVE_PAGE in one batch. */
        SNAP_BEFORE();
        rev0 = before.rev;
        fill_env(&env, sidT, "doc-atom3", rev0, cmd++, 0u, tokT, 2u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_REMOVE_PAGE;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "side");
        memset(&env.operations[1], 0, sizeof(env.operations[1]));
        env.operations[1].op = uim_PATCH_OP_REMOVE_PAGE;
        snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "side");
        CHECK(uim_edit_apply_patch(sT, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);
        SNAP_AFTER_CHECK();

        /* (ii) REMOVE parent + child in one batch: overlap rejects, subtree kept. */
        SNAP_BEFORE();
        fill_env(&env, sidT, "doc-atom3", before.rev, cmd++, 0u, tokT, 2u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_REMOVE_NODE;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = na->handle;
        memset(&env.operations[1], 0, sizeof(env.operations[1]));
        env.operations[1].op = uim_PATCH_OP_REMOVE_NODE;
        snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "panel.c");
        env.operations[1].handle = nc->handle;
        CHECK(uim_edit_apply_patch(sT, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);
        SNAP_AFTER_CHECK();
        CHECK(find_node(&sync, "panel.a") != NULL);
        CHECK(find_node(&sync, "panel.c") != NULL);

        /* (iii) REPARENT to a nonexistent parent. */
        SNAP_BEFORE();
        fill_env(&env, sidT, "doc-atom3", before.rev, cmd++, 0u, tokT, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_REPARENT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.b");
        env.operations[0].handle = nb->handle;
        snprintf(env.operations[0].parent_id, sizeof(env.operations[0].parent_id), "%s", "ghost.parent");
        CHECK(uim_edit_apply_patch(sT, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);
        SNAP_AFTER_CHECK();

        /* (iv) REPARENT cycle: reparent ancestor under its own descendant. */
        SNAP_BEFORE();
        fill_env(&env, sidT, "doc-atom3", before.rev, cmd++, 0u, tokT, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_REPARENT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = na->handle;
        snprintf(env.operations[0].parent_id, sizeof(env.operations[0].parent_id), "%s", "panel.c");
        CHECK(uim_edit_apply_patch(sT, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);
        SNAP_AFTER_CHECK();

        #undef SNAP_BEFORE
        #undef SNAP_AFTER_CHECK

        CHECK(uim_runtime_session_shutdown(sT) == uim_OK);
        uim_runtime_session_destroy(sT);
        uim_component_manager_destroy(mgrT);
    }

    /* ---------- Round 3: same-batch staged property consistency ---------- */
    {
        UIM_ComponentManager *mgrP = NULL;
        UIM_RuntimeSession *sP = NULL;
        uim_PageId pgP = uim_PAGE_INVALID;
        char tokP[UIM_EDIT_TOKEN_CAP] = {0};
        uint64_t sidP, rev0, cmd = 6000u;
        const uim_NodeInstanceRecord *pa, *pb;

        CHECK(setup_document(&mgrP, &sP, &pgP, "doc-prop3", 0u) == uim_OK);
        sidP = uim_runtime_session_id(sP);
        CHECK(acquire_lock(sP, "doc-prop3", "main", tokP, sizeof(tokP)) == uim_OK);
        CHECK(uim_edit_sync(sP, NULL, &sync) == uim_OK);
        pa = find_node(&sync, "panel.a");
        pb = find_node(&sync, "panel.b");
        CHECK(pa != NULL && pb != NULL);

        /* Attach a NumericField to panel.a so the existing live instance seeds
         * the staged numeric state (default value 50, min 0, max 100). */
        fill_env(&env, sidP, "doc-prop3", 0u, cmd++, 0u, tokP, 1u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_ATTACH_COMPONENT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = pa->handle;
        env.operations[0].component_id = uim_COMPONENT_NUMERIC_FIELD;
        CHECK(uim_edit_apply_patch(sP, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);

        /* [SET MIN=40, SET VALUE=30]: after MIN=40, VALUE=30 < staged min 40. */
        rev0 = uim_runtime_session_layout_revision(sP);
        fill_env(&env, sidP, "doc-prop3", rev0, cmd++, 0u, tokP, 2u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_SET_COMPONENT_PROPERTY;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.a");
        env.operations[0].handle = pa->handle;
        env.operations[0].property_id = uim_PROPERTY_MIN;
        env.operations[0].value = uim_value_float(40.0);
        memset(&env.operations[1], 0, sizeof(env.operations[1]));
        env.operations[1].op = uim_PATCH_OP_SET_COMPONENT_PROPERTY;
        snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "panel.a");
        env.operations[1].handle = pa->handle;
        env.operations[1].property_id = uim_PROPERTY_VALUE;
        env.operations[1].value = uim_value_float(30.0);
        CHECK(uim_edit_apply_patch(sP, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);
        CHECK(uim_runtime_session_layout_revision(sP) == rev0);

        /* [ATTACH, SET VALUE=30, SET MIN=40]: planned attach; staged VALUE=30
         * then MIN=40 leaves 30 < 40, reject. */
        fill_env(&env, sidP, "doc-prop3", rev0, cmd++, 0u, tokP, 3u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_ATTACH_COMPONENT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.b");
        env.operations[0].handle = pb->handle;
        env.operations[0].component_id = uim_COMPONENT_NUMERIC_FIELD;
        memset(&env.operations[1], 0, sizeof(env.operations[1]));
        env.operations[1].op = uim_PATCH_OP_SET_COMPONENT_PROPERTY;
        snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "panel.b");
        env.operations[1].property_id = uim_PROPERTY_VALUE;
        env.operations[1].value = uim_value_float(30.0);
        memset(&env.operations[2], 0, sizeof(env.operations[2]));
        env.operations[2].op = uim_PATCH_OP_SET_COMPONENT_PROPERTY;
        snprintf(env.operations[2].node_id, sizeof(env.operations[2].node_id), "%s", "panel.b");
        env.operations[2].property_id = uim_PROPERTY_MIN;
        env.operations[2].value = uim_value_float(40.0);
        CHECK(uim_edit_apply_patch(sP, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);
        CHECK(uim_runtime_session_layout_revision(sP) == rev0);

        /* READ_ONLY branch: planned attach of the test read-only descriptor,
         * then a write to its VALUE property is rejected; descriptor kept. */
        CHECK(uim_component_registry_set_test_descriptor(&k_test_ro_desc) == uim_OK);
        fill_env(&env, sidP, "doc-prop3", rev0, cmd++, 0u, tokP, 2u);
        memset(&env.operations[0], 0, sizeof(env.operations[0]));
        env.operations[0].op = uim_PATCH_OP_ATTACH_COMPONENT;
        snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.b");
        env.operations[0].handle = pb->handle;
        env.operations[0].component_id = 0x000100FFu;
        memset(&env.operations[1], 0, sizeof(env.operations[1]));
        env.operations[1].op = uim_PATCH_OP_SET_COMPONENT_PROPERTY;
        snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "panel.b");
        env.operations[1].property_id = uim_PROPERTY_VALUE;
        env.operations[1].value = uim_value_float(10.0);
        CHECK(uim_edit_apply_patch(sP, &env, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);
        CHECK(ack.error_code == uim_EDIT_ERR_VALIDATION_FAILED);
        CHECK(uim_runtime_session_layout_revision(sP) == rev0);
        CHECK(uim_component_registry_set_test_descriptor(NULL) == uim_OK);

        CHECK(uim_runtime_session_shutdown(sP) == uim_OK);
        uim_runtime_session_destroy(sP);
        uim_component_manager_destroy(mgrP);
    }

    /* ---------- Round 3: mid-Pass2 NOMEM rolls the whole batch back -------- */
    {
        int fail_t;
        int rejected = 0;

        /* Sweep the allocation-failure threshold across the batch. At T=1 the
         * first ADD_NODE has already mutated manager + session when the second
         * ADD_NODE's allocation fails; the batch must roll back field-by-field. */
        for (fail_t = 0; fail_t <= 3; ++fail_t) {
            UIM_ComponentManager *mgrT = NULL;
            UIM_RuntimeSession *sT = NULL;
            uim_PageId pMain = uim_PAGE_INVALID;
            char tokT[UIM_EDIT_TOKEN_CAP] = {0};
            uint64_t sidT, rev0, cmd = 7000u + (uint64_t)fail_t;
            const uim_NodeInstanceRecord *na, *nb;
            size_t nodes_before, sel_before, mgr_nodes_before, mc;

            CHECK(setup_document(&mgrT, &sT, &pMain, "doc-tx", 0u) == uim_OK);
            sidT = uim_runtime_session_id(sT);
            CHECK(acquire_lock(sT, "doc-tx", "main", tokT, sizeof(tokT)) == uim_OK);
            CHECK(uim_edit_sync(sT, NULL, &sync) == uim_OK);
            na = find_node(&sync, "panel.a");
            nb = find_node(&sync, "panel.b");
            CHECK(na != NULL && nb != NULL);

            rev0 = uim_runtime_session_layout_revision(sT);
            nodes_before = sync.node_count;
            sel_before = sync.selection.count;
            CHECK(uim_page_get_node_count(mgrT, pMain, &mgr_nodes_before) == uim_OK);

            fill_env(&env, sidT, "doc-tx", rev0, cmd++, 0u, tokT, 2u);
            memset(&env.operations[0], 0, sizeof(env.operations[0]));
            env.operations[0].op = uim_PATCH_OP_ADD_NODE;
            snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.x");
            env.operations[0].component_id = uim_COMPONENT_LABEL;
            env.operations[0].rect = (uim_Rect){300.0f, 0.0f, 100.0f, 100.0f};
            env.operations[0].visible = true;
            env.operations[0].enabled = true;
            memset(&env.operations[1], 0, sizeof(env.operations[1]));
            env.operations[1].op = uim_PATCH_OP_ADD_NODE;
            snprintf(env.operations[1].node_id, sizeof(env.operations[1].node_id), "%s", "panel.y");
            env.operations[1].component_id = uim_COMPONENT_LABEL;
            env.operations[1].rect = (uim_Rect){400.0f, 0.0f, 100.0f, 100.0f};
            env.operations[1].visible = true;
            env.operations[1].enabled = true;

            uim_test_alloc_fail_after(fail_t);
            CHECK(uim_edit_apply_patch(sT, &env, &ack) == uim_OK);
            uim_test_alloc_fail_after(-1);

            if (ack.status == uim_ACK_REJECTED) {
                rejected++;
                /* Field-by-field rollback: revision, instance table, manager
                 * nodes, selection; neither new node survives. */
                CHECK(uim_runtime_session_layout_revision(sT) == rev0);
                CHECK(uim_edit_sync(sT, NULL, &sync) == uim_OK);
                CHECK(sync.node_count == nodes_before);
                CHECK(sync.selection.count == sel_before);
                CHECK(uim_page_get_node_count(mgrT, pMain, &mc) == uim_OK);
                CHECK(mc == mgr_nodes_before);
                CHECK(find_node(&sync, "panel.x") == NULL);
                CHECK(find_node(&sync, "panel.y") == NULL);
                CHECK(find_node(&sync, "panel.a") != NULL);
                CHECK(find_node(&sync, "panel.b") != NULL);
                CHECK(uim_runtime_session_manager(sT) == mgrT);
            }

            CHECK(uim_runtime_session_shutdown(sT) == uim_OK);
            uim_runtime_session_destroy(sT);
            uim_component_manager_destroy(mgrT);
        }
        /* The hook must actually bite on at least one threshold. */
        CHECK(rejected > 0);

        /* Allocation restored: the same addition applied to a fresh session is
         * accepted and advances the revision. */
        {
            UIM_ComponentManager *mgrR = NULL;
            UIM_RuntimeSession *sR = NULL;
            uim_PageId pR = uim_PAGE_INVALID;
            char tokR[UIM_EDIT_TOKEN_CAP] = {0};
            uint64_t sidR, revR;
            CHECK(setup_document(&mgrR, &sR, &pR, "doc-tx-recover", 0u) == uim_OK);
            sidR = uim_runtime_session_id(sR);
            CHECK(acquire_lock(sR, "doc-tx-recover", "main", tokR, sizeof(tokR)) == uim_OK);
            revR = uim_runtime_session_layout_revision(sR);
            fill_env(&env, sidR, "doc-tx-recover", revR, 7010u, 0u, tokR, 1u);
            memset(&env.operations[0], 0, sizeof(env.operations[0]));
            env.operations[0].op = uim_PATCH_OP_ADD_NODE;
            snprintf(env.operations[0].node_id, sizeof(env.operations[0].node_id), "%s", "panel.x");
            env.operations[0].component_id = uim_COMPONENT_LABEL;
            env.operations[0].rect = (uim_Rect){300.0f, 0.0f, 100.0f, 100.0f};
            env.operations[0].visible = true;
            env.operations[0].enabled = true;
            uim_test_alloc_fail_after(-1);
            CHECK(uim_edit_apply_patch(sR, &env, &ack) == uim_OK);
            CHECK(ack.status == uim_ACK_ACCEPTED);
            CHECK(uim_runtime_session_layout_revision(sR) == revR + 1u);
            CHECK(uim_edit_sync(sR, NULL, &sync) == uim_OK);
            CHECK(find_node(&sync, "panel.x") != NULL);
            CHECK(uim_runtime_session_shutdown(sR) == uim_OK);
            uim_runtime_session_destroy(sR);
            uim_component_manager_destroy(mgrR);
        }
    }

    t_rev7_g1_changes(&env, &ack, &sync);
    t_rev7_g2_frame(&env, &ack, &sync);
    t_rev7_g2_preview_full(&env, &ack, &sync);
    t_rev7_g2_nomem(&env, &ack, &sync);
    t_rev7_g2_duplicate_and_ackcap(&env, &ack, &sync);
    t_rev7_g3_structure(&env, &ack, &sync);
    t_rev7_g3_layout_sync(&env, &ack, &sync);
    t_rev7_g3_remove_page_cleanup(&env, &ack, &sync);
    t_rev7_g4_preview(&env, &ack, &sync);
    t_rev7_g4_mixed_rollback(&env, &ack, &sync);
    t_rev7_g4_gesture_slots(&env, &ack, &sync);
    t_rev7_g5_snapshot_oom(&env, &ack, &sync);

    if (failures == 0) printf("UIM edit channel contract: ALL PASS\n");
    else printf("%d failures\n", failures);
    return failures;
}
