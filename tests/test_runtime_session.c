/* RuntimeSession contract: lifecycle, multi-session isolation, run-mode
 * continuity, instance/selection/action state, input arbitration and the
 * shutdown order.  RuntimeSession 契约：生命周期、多 Session 隔离、模式连续、
 * 实例/选中/动作注册表、输入仲裁与关闭顺序。 */
#include "uim_runtime_session.h"
#include "uim_component_runtime.h"
#include "uim_component_manager.h"
#include "uim_component_registry.h"
#include "uim_edit_channel.h"
#include "../src/uim_runtime_session_internal.h"
#include "../src/uim_test_hooks.h"
#include "zcsr_ui_page_manager/page_manager.h"

#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(cond) do { \
    if (!(cond)) { printf("FAIL %d: %s\n", __LINE__, #cond); failures++; } \
} while (0)

/* Build a small two-node document owned by the test. */
static uim_Result make_document(UIM_ComponentManager **out_mgr, uim_PageId *out_page,
                                uim_NodeId *out_n1, uim_NodeId *out_n2) {
    UIM_ComponentManagerConfig config = {0};
    UIM_ComponentManager *mgr = NULL;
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

    *out_mgr = mgr; *out_page = page; *out_n1 = n1; *out_n2 = n2;
    return uim_OK;
fail:
    uim_component_manager_destroy(mgr);
    return r;
}

static int g_action_calls;
static bool action_handler(void *user, const char *action_id, uim_Value value) {
    (void)value;
    g_action_calls++;
    if (user != NULL) *(int *)user = 1;
    return true;
}

/* Retire-release observation helpers. */
static int g_retire_calls;
static void *g_retire_res[8];
static void *g_retire_user;
static void retire_record_cb(void *resource, void *user) {
    if (g_retire_calls < 8) g_retire_res[g_retire_calls] = resource;
    g_retire_user = user;
    g_retire_calls++;
}
static void retire_manager_free(void *resource, void *user) {
    (void)user;    uim_component_manager_destroy((UIM_ComponentManager *)resource);
}

/* Fence observation for the gated retire test. */
static uint64_t g_fence;
static uint64_t fence_query_cb(void *user) { (void)user; return g_fence; }

/* Adapters from the session hook table to the real page manager. */
static uint64_t hook_create(void *user, const char *key) {
    zcsr_setting_page_id id = zcsr_ui_page_manager_create((zcsr_ui_page_manager *)user, key);
    return (uint64_t)id;
}
static bool hook_destroy(void *user, uint64_t id) {
    return zcsr_ui_page_manager_destroy((zcsr_ui_page_manager *)user, (zcsr_setting_page_id)id);
}
static bool hook_find(void *user, const char *key, uint64_t *out_id) {
    zcsr_setting_page_id id;
    bool found = zcsr_ui_page_manager_find((zcsr_ui_page_manager *)user, key, &id);
    if (found && out_id != NULL) *out_id = (uint64_t)id;
    return found;
}
static bool hook_visible(void *user, uint64_t id, bool visible) {
    return zcsr_ui_page_manager_set_visible((zcsr_ui_page_manager *)user,
                                          (zcsr_setting_page_id)id, visible);
}

/* Build a small two-node document on a named page key (keys "<key>.a"/"<key>.b"). */
static uim_Result make_named_document(UIM_ComponentManager **out_mgr, uim_PageId *out_page,
                                      uim_NodeId *out_n1, uim_NodeId *out_n2,
                                      const char *page_key) {
    UIM_ComponentManager *mgr = NULL;
    uim_PageId page = uim_PAGE_INVALID;
    uim_NodeDesc desc = {0};
    uim_NodeId n1 = uim_NODE_INVALID, n2 = uim_NODE_INVALID;
    char k1[64], k2[64];
    uim_Result r;

    r = uim_component_manager_create(NULL, &mgr);
    if (r != uim_OK) return r;
    r = uim_page_create(mgr, page_key, &page);
    if (r != uim_OK) goto fail;
    snprintf(k1, sizeof(k1), "%s.a", page_key);
    snprintf(k2, sizeof(k2), "%s.b", page_key);
    desc.stable_key = k1;
    desc.page_id = page;
    desc.component_id = uim_COMPONENT_LABEL;
    desc.local_rect = (uim_Rect){0.0f, 0.0f, 100.0f, 100.0f};
    desc.visible = true;
    desc.enabled = true;
    r = uim_node_create(mgr, &desc, &n1);
    if (r != uim_OK) goto fail;
    desc.stable_key = k2;
    desc.local_rect = (uim_Rect){200.0f, 0.0f, 100.0f, 100.0f};
    r = uim_node_create(mgr, &desc, &n2);
    if (r != uim_OK) goto fail;
    *out_mgr = mgr; *out_page = page; *out_n1 = n1; *out_n2 = n2;
    return uim_OK;
fail:
    uim_component_manager_destroy(mgr);
    return r;
}

/* Repeat instantiate is idempotent (no generation bump, no active_page write);
 * a capacity failure inserts no partial instance entries. */
static void t_rev7_instantiate_idempotent_and_capacity(void) {
    UIM_ComponentManager *mgr = NULL;
    uim_PageId page = uim_PAGE_INVALID;
    uim_NodeId n1 = uim_NODE_INVALID, n2 = uim_NODE_INVALID;
    UIM_RuntimeSession *session = NULL;
    uim_RuntimeSessionConfig cfg = {0};
    uim_Handle h0, h1;
    uim_BoundsRecord b0, b1;

    CHECK(make_document(&mgr, &page, &n1, &n2) == uim_OK);
    cfg.document_id = "doc-rev7-inst";
    cfg.manager = mgr;
    cfg.initial_page = page;
    CHECK(uim_runtime_session_create(&cfg, &session) == uim_OK);
    CHECK(uim_runtime_session_find_handle(session, "panel.a", &h0) == uim_OK);
    CHECK(h0.generation == 1u);
    CHECK(uim_runtime_session_bounds(session, "panel.a", &b0) == uim_OK);
    CHECK(uim_runtime_session_instantiate_page(session, page) == uim_OK);
    CHECK(uim_runtime_session_instantiate_page(session, page) == uim_OK);
    CHECK(uim_runtime_session_find_handle(session, "panel.a", &h1) == uim_OK);
    CHECK(h1.generation == h0.generation);
    CHECK(h1.index == h0.index);
    CHECK(uim_runtime_session_bounds(session, "panel.a", &b1) == uim_OK);
    CHECK(b1.bounds_generation == b0.bounds_generation);
    CHECK(session->instance_count == 2u);

    /* instantiate_page never writes active_page. */
    {
        uim_PageId page2 = uim_PAGE_INVALID;
        CHECK(uim_page_create(mgr, "second", &page2) == uim_OK);
        CHECK(uim_runtime_session_set_active_page(session, page2) == uim_OK);
        CHECK(uim_runtime_session_instantiate_page(session, page) == uim_OK);
        CHECK(uim_runtime_session_active_page(session) == page2);
        CHECK(uim_runtime_session_instantiate_page(session, page2) == uim_OK);
        CHECK(uim_runtime_session_active_page(session) == page2);
    }
    CHECK(uim_runtime_session_shutdown(session) == uim_OK);
    uim_runtime_session_destroy(session);
    uim_component_manager_destroy(mgr);

    /* Capacity failure: page nodes do not fit (2 existing + (MAX-1) new >
     * UIM_EDIT_MAX_NODES) -> RANGE and no partial insertion, the existing
     * entries are untouched. */
    {
        UIM_ComponentManager *m2 = NULL;
        uim_PageId main2 = uim_PAGE_INVALID, big = uim_PAGE_INVALID;
        UIM_RuntimeSession *s2 = NULL;
        uim_RuntimeSessionConfig cfg2 = {0};
        uim_NodeDesc d = {0};
        uim_NodeId extra = uim_NODE_INVALID;
        char last_key[32];
        int k;

        CHECK(make_document(&m2, &main2, &n1, &n2) == uim_OK);
        CHECK(uim_page_create(m2, "big", &big) == uim_OK);
        for (k = 0; k < (int)UIM_EDIT_MAX_NODES - 1; ++k) {
            char key[32];
            snprintf(key, sizeof(key), "big.%d", k);
            memset(&d, 0, sizeof(d));
            d.stable_key = key;
            d.page_id = big;
            d.component_id = uim_COMPONENT_LABEL;
            d.local_rect = (uim_Rect){0.0f, 0.0f, 10.0f, 10.0f};
            d.visible = true;
            d.enabled = true;
            CHECK(uim_node_create(m2, &d, &extra) == uim_OK);
        }
        snprintf(last_key, sizeof(last_key), "big.%d", (int)UIM_EDIT_MAX_NODES - 2);
        cfg2.document_id = "doc-rev7-cap";
        cfg2.manager = m2;
        cfg2.initial_page = main2;
        CHECK(uim_runtime_session_create(&cfg2, &s2) == uim_OK);
        CHECK(s2->instance_count == 2u);
        CHECK(uim_runtime_session_instantiate_page(s2, big) == uim_ERR_RANGE);
        CHECK(s2->instance_count == 2u);
        CHECK(uim_runtime_session_find_handle(s2, "big.0", &h0) == uim_ERR_NOT_FOUND);
        CHECK(uim_runtime_session_find_handle(s2, last_key, &h0) == uim_ERR_NOT_FOUND);
        CHECK(uim_runtime_session_find_handle(s2, "panel.a", &h0) == uim_OK);
        CHECK(uim_runtime_session_shutdown(s2) == uim_OK);
        uim_runtime_session_destroy(s2);
        uim_component_manager_destroy(m2);
    }
}

/* Rebind pre-checks: wrong-page root rejected; full retire queue pre-rejected
 * (no state change, old manager not retired, staged page freed); then success. */
static void t_rev7_rebind_root_and_retired_full(void) {
    UIM_ComponentManager *old_mgr = NULL, *new_mgr = NULL;
    uim_PageId old_page = uim_PAGE_INVALID, new_page = uim_PAGE_INVALID;
    uim_PageId other_page = uim_PAGE_INVALID;
    uim_NodeId o1 = uim_NODE_INVALID, o2 = uim_NODE_INVALID;
    uim_NodeId n1 = uim_NODE_INVALID, n2 = uim_NODE_INVALID;
    uim_NodeId other_root = uim_NODE_INVALID;
    UIM_RuntimeSession *s = NULL;
    uim_RuntimeSessionConfig cfg = {0};
    uim_Ack ack;
    uint64_t rev_before;

    CHECK(make_document(&old_mgr, &old_page, &o1, &o2) == uim_OK);
    CHECK(make_document(&new_mgr, &new_page, &n1, &n2) == uim_OK);
    CHECK(uim_page_create(new_mgr, "other", &other_page) == uim_OK);
    {
        uim_NodeDesc d = {0};
        d.stable_key = "other.root";
        d.page_id = other_page;
        d.component_id = uim_COMPONENT_LABEL;
        d.local_rect = (uim_Rect){0.0f, 0.0f, 10.0f, 10.0f};
        d.visible = true;
        d.enabled = true;
        CHECK(uim_node_create(new_mgr, &d, &other_root) == uim_OK);
    }
    cfg.document_id = "doc-rev7-root";
    cfg.initial_layout_revision = 5u;
    cfg.manager = old_mgr;
    cfg.initial_page = old_page;
    CHECK(uim_runtime_session_create(&cfg, &s) == uim_OK);
    g_retire_calls = 0;
    CHECK(uim_runtime_session_reload_set_retire_release(s, retire_record_cb, NULL) == uim_OK);
    rev_before = uim_runtime_session_layout_revision(s);

    /* Wrong root page: the root exists but belongs to another page. */
    CHECK(uim_runtime_session_reload_commit(s, rev_before, new_mgr, new_page,
                                            other_root, &ack) == uim_OK);
    CHECK(ack.status == uim_ACK_REJECTED);
    CHECK(uim_runtime_session_manager(s) == old_mgr);
    CHECK(uim_runtime_session_layout_revision(s) == rev_before);
    CHECK(uim_runtime_session_external_reload_requested(s) == false);
    CHECK(g_retire_calls == 0);

    /* Retire queue full: pre-rejected before any state change. */
    {
        int slots[32];
        int k;
        for (k = 0; k < 32; ++k)
            CHECK(internal_reload_retire(s, &slots[k]) == uim_OK);
        CHECK(uim_runtime_session_reload_commit(s, rev_before, new_mgr, new_page,
                                                n1, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);
        CHECK(uim_runtime_session_manager(s) == old_mgr);
        CHECK(uim_runtime_session_layout_revision(s) == rev_before);
        CHECK(uim_runtime_session_external_reload_requested(s) == false);
        CHECK(g_retire_calls == 0);
        CHECK(uim_runtime_session_reload_drain_fence(s) == uim_OK);
        CHECK(g_retire_calls == 32);
        CHECK(s->retired_count == 0u);
    }

    /* Drain freed the queue: the same commit now succeeds and retires the old
     * manager once. */
    CHECK(uim_runtime_session_reload_commit(s, rev_before, new_mgr, new_page, n1, &ack) == uim_OK);
    CHECK(ack.status == uim_ACK_ACCEPTED);
    CHECK(uim_runtime_session_manager(s) == new_mgr);
    CHECK(uim_runtime_session_layout_revision(s) == rev_before + 1u);
    CHECK(g_retire_calls == 32);
    CHECK(uim_runtime_session_reload_drain_fence(s) == uim_OK);
    CHECK(g_retire_calls == 33);
    CHECK(uim_runtime_session_shutdown(s) == uim_OK);
    uim_runtime_session_destroy(s);
    uim_component_manager_destroy(old_mgr);
    uim_component_manager_destroy(new_mgr);
}

/* Rebind with page-container hooks: container_pages tracks the new document's
 * host page for different keys, same key (reused), pre-seeded reuse, chained
 * reloads; shutdown destroys the tracked host page so the host count is zero. */
static void t_rev7_rebind_container_lifecycle(void) {
    /* (1) Different page key reload; two chained reloads; shutdown -> count 0. */
    {
        UIM_ComponentManager *m1 = NULL, *m2 = NULL, *m3 = NULL;
        uim_PageId p1 = uim_PAGE_INVALID, p2 = uim_PAGE_INVALID, p3 = uim_PAGE_INVALID;
        uim_NodeId a1 = 0, a2 = 0, b1 = 0, b2 = 0, c1 = 0, c2 = 0;
        zcsr_ui_page_manager pm;
        uim_PageContainerHooks hooks;
        UIM_RuntimeSession *s = NULL;
        uim_RuntimeSessionConfig cfg = {0};
        uim_Ack ack;
        uint64_t rev, cid = 0u;
        uim_Handle h;

        CHECK(make_document(&m1, &p1, &a1, &a2) == uim_OK);
        CHECK(make_named_document(&m2, &p2, &b1, &b2, "side") == uim_OK);
        CHECK(make_named_document(&m3, &p3, &c1, &c2, "third") == uim_OK);
        zcsr_ui_page_manager_init(&pm);
        memset(&hooks, 0, sizeof(hooks));
        hooks.user = &pm;
        hooks.create_page = hook_create;
        hooks.destroy_page = hook_destroy;
        hooks.find_page = hook_find;
        hooks.set_page_visible = hook_visible;
        cfg.document_id = "doc-rev7-ct1";
        cfg.manager = m1;
        cfg.initial_page = p1;
        cfg.page_hooks = &hooks;
        CHECK(uim_runtime_session_create(&cfg, &s) == uim_OK);
        CHECK(zcsr_ui_page_manager_count(&pm) == 1u);
        CHECK(s->container_page_count == 1u);
        CHECK(hook_find(&pm, "main", &cid) == true);
        CHECK(s->container_pages[0] == cid);

        rev = uim_runtime_session_layout_revision(s);
        CHECK(uim_runtime_session_reload_commit(s, rev, m2, p2, b1, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        CHECK(zcsr_ui_page_manager_count(&pm) == 1u); /* old main destroyed, side stays */
        CHECK(hook_find(&pm, "main", &cid) == false);
        CHECK(hook_find(&pm, "side", &cid) == true);
        CHECK(s->container_page_count == 1u);
        CHECK(s->container_pages[0] == cid);
        CHECK(uim_runtime_session_find_handle(s, "side.a", &h) == uim_OK);
        CHECK(uim_runtime_session_find_handle(s, "panel.a", &h) == uim_ERR_NOT_FOUND);

        rev = uim_runtime_session_layout_revision(s);
        CHECK(uim_runtime_session_reload_commit(s, rev, m3, p3, c1, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        CHECK(zcsr_ui_page_manager_count(&pm) == 1u); /* old side destroyed once, third stays */
        CHECK(hook_find(&pm, "side", &cid) == false);
        CHECK(hook_find(&pm, "third", &cid) == true);
        CHECK(s->container_page_count == 1u);
        CHECK(s->container_pages[0] == cid);

        CHECK(uim_runtime_session_shutdown(s) == uim_OK);
        CHECK(zcsr_ui_page_manager_count(&pm) == 0u);
        uim_runtime_session_destroy(s);
        uim_component_manager_destroy(m1);
        uim_component_manager_destroy(m2);
        uim_component_manager_destroy(m3);
    }

    /* (2) Same-key reload: the host page is reused through find_page; it stays
     * alive and tracked across the commit, and shutdown frees it. */
    {
        UIM_ComponentManager *m1 = NULL, *m2 = NULL;
        uim_PageId p1 = uim_PAGE_INVALID, p2 = uim_PAGE_INVALID;
        uim_NodeId a1 = 0, a2 = 0, b1 = 0, b2 = 0;
        zcsr_ui_page_manager pm;
        uim_PageContainerHooks hooks;
        UIM_RuntimeSession *s = NULL;
        uim_RuntimeSessionConfig cfg = {0};
        uim_Ack ack;
        uint64_t rev, cid0 = 0u, cid = 0u;
        uim_Handle h;

        CHECK(make_document(&m1, &p1, &a1, &a2) == uim_OK);
        CHECK(make_named_document(&m2, &p2, &b1, &b2, "main") == uim_OK);
        zcsr_ui_page_manager_init(&pm);
        memset(&hooks, 0, sizeof(hooks));
        hooks.user = &pm;
        hooks.create_page = hook_create;
        hooks.destroy_page = hook_destroy;
        hooks.find_page = hook_find;
        hooks.set_page_visible = hook_visible;
        cfg.document_id = "doc-rev7-ct2";
        cfg.manager = m1;
        cfg.initial_page = p1;
        cfg.page_hooks = &hooks;
        CHECK(uim_runtime_session_create(&cfg, &s) == uim_OK);
        CHECK(hook_find(&pm, "main", &cid0) == true);
        CHECK(s->container_page_count == 1u && s->container_pages[0] == cid0);

        rev = uim_runtime_session_layout_revision(s);
        CHECK(uim_runtime_session_reload_commit(s, rev, m2, p2, b1, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        /* Reused host page survives the commit and stays tracked. */
        CHECK(zcsr_ui_page_manager_count(&pm) == 1u);
        CHECK(hook_find(&pm, "main", &cid) == true);
        CHECK(cid == cid0);
        CHECK(s->container_page_count == 1u);
        CHECK(s->container_pages[0] == cid0);
        CHECK(uim_runtime_session_find_handle(s, "main.a", &h) == uim_OK);
        CHECK(uim_runtime_session_find_handle(s, "panel.a", &h) == uim_ERR_NOT_FOUND);
        CHECK(uim_runtime_session_shutdown(s) == uim_OK);
        CHECK(zcsr_ui_page_manager_count(&pm) == 0u);
        uim_runtime_session_destroy(s);
        uim_component_manager_destroy(m1);
        uim_component_manager_destroy(m2);
    }

    /* (3) Reused pre-seeded host page (find_page hit that was not part of the
     * old document): old pages are destroyed, the reused page is tracked. */
    {
        UIM_ComponentManager *m1 = NULL, *m2 = NULL;
        uim_PageId p1 = uim_PAGE_INVALID, p2 = uim_PAGE_INVALID;
        uim_NodeId a1 = 0, a2 = 0, b1 = 0, b2 = 0;
        zcsr_ui_page_manager pm;
        uim_PageContainerHooks hooks;
        UIM_RuntimeSession *s = NULL;
        uim_RuntimeSessionConfig cfg = {0};
        uim_Ack ack;
        uint64_t rev, cid = 0u, reuse_cid = 0u;

        CHECK(make_document(&m1, &p1, &a1, &a2) == uim_OK);
        CHECK(make_named_document(&m2, &p2, &b1, &b2, "reuse") == uim_OK);
        zcsr_ui_page_manager_init(&pm);
        memset(&hooks, 0, sizeof(hooks));
        hooks.user = &pm;
        hooks.create_page = hook_create;
        hooks.destroy_page = hook_destroy;
        hooks.find_page = hook_find;
        hooks.set_page_visible = hook_visible;
        cfg.document_id = "doc-rev7-ct3";
        cfg.manager = m1;
        cfg.initial_page = p1;
        cfg.page_hooks = &hooks;
        CHECK(uim_runtime_session_create(&cfg, &s) == uim_OK);
        CHECK(zcsr_ui_page_manager_count(&pm) == 1u);
        /* Pre-seed the host page that the new document will bind. */
        reuse_cid = hook_create(&pm, "reuse");
        CHECK(reuse_cid != 0u);
        CHECK(zcsr_ui_page_manager_count(&pm) == 2u);

        rev = uim_runtime_session_layout_revision(s);
        CHECK(uim_runtime_session_reload_commit(s, rev, m2, p2, b1, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        CHECK(zcsr_ui_page_manager_count(&pm) == 1u); /* old main destroyed; reuse kept */
        CHECK(hook_find(&pm, "main", &cid) == false);
        CHECK(hook_find(&pm, "reuse", &cid) == true);
        CHECK(cid == reuse_cid);
        CHECK(s->container_page_count == 1u);
        CHECK(s->container_pages[0] == reuse_cid);
        CHECK(uim_runtime_session_shutdown(s) == uim_OK);
        CHECK(zcsr_ui_page_manager_count(&pm) == 0u);
        uim_runtime_session_destroy(s);
        uim_component_manager_destroy(m1);
        uim_component_manager_destroy(m2);
    }

    /* (4) Failed reload with a freshly staged host page destroys only that
     * staged page; old host page and tracking stay untouched. */
    {
        UIM_ComponentManager *m1 = NULL, *m2 = NULL;
        uim_PageId p1 = uim_PAGE_INVALID, p2 = uim_PAGE_INVALID;
        uim_NodeId a1 = 0, a2 = 0, b1 = 0, b2 = 0;
        zcsr_ui_page_manager pm;
        uim_PageContainerHooks hooks;
        UIM_RuntimeSession *s = NULL;
        uim_RuntimeSessionConfig cfg = {0};
        uim_Ack ack;
        uint64_t rev, cid = 0u, main_cid = 0u;
        int k;

        /* New manager page "side" with UIM_EDIT_MAX_NODES+1 nodes (> capacity) to force failure. */
        CHECK(make_document(&m1, &p1, &a1, &a2) == uim_OK);
        CHECK(uim_component_manager_create(NULL, &m2) == uim_OK);
        CHECK(uim_page_create(m2, "side", &p2) == uim_OK);
        for (k = 0; k < (int)UIM_EDIT_MAX_NODES + 1; ++k) {
            uim_NodeDesc d = {0};
            uim_NodeId extra = uim_NODE_INVALID;
            char key[32];
            snprintf(key, sizeof(key), "side.%d", k);
            d.stable_key = key;
            d.page_id = p2;
            d.component_id = uim_COMPONENT_LABEL;
            d.local_rect = (uim_Rect){0.0f, 0.0f, 10.0f, 10.0f};
            d.visible = true;
            d.enabled = true;
            CHECK(uim_node_create(m2, &d, &extra) == uim_OK);
            if (k == 0) b1 = extra;
        }
        zcsr_ui_page_manager_init(&pm);
        memset(&hooks, 0, sizeof(hooks));
        hooks.user = &pm;
        hooks.create_page = hook_create;
        hooks.destroy_page = hook_destroy;
        hooks.find_page = hook_find;
        hooks.set_page_visible = hook_visible;
        cfg.document_id = "doc-rev7-ct4";
        cfg.manager = m1;
        cfg.initial_page = p1;
        cfg.page_hooks = &hooks;
        CHECK(uim_runtime_session_create(&cfg, &s) == uim_OK);
        CHECK(hook_find(&pm, "main", &main_cid) == true);
        CHECK(zcsr_ui_page_manager_count(&pm) == 1u);

        rev = uim_runtime_session_layout_revision(s);
        CHECK(uim_runtime_session_reload_commit(s, rev, m2, p2, b1, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);
        CHECK(uim_runtime_session_manager(s) == m1);
        CHECK(uim_runtime_session_layout_revision(s) == rev);
        CHECK(zcsr_ui_page_manager_count(&pm) == 1u);
        CHECK(hook_find(&pm, "side", &cid) == false);
        CHECK(hook_find(&pm, "main", &cid) == true);
        CHECK(cid == main_cid);
        CHECK(s->container_page_count == 1u);
        CHECK(s->container_pages[0] == main_cid);
        CHECK(uim_runtime_session_shutdown(s) == uim_OK);
        CHECK(zcsr_ui_page_manager_count(&pm) == 0u);
        uim_runtime_session_destroy(s);
        uim_component_manager_destroy(m1);
        uim_component_manager_destroy(m2);
    }
}

/* Same-key reload chain with a real retire callback: the old manager (and its
 * page-key memory) is destroyed at drain between reloads; the host page key
 * must stay valid because the page manager owns its own copy (ASAN-guarded). */
static void t_rev7_same_key_reload_owned_page_key(void) {
    UIM_ComponentManager *m1 = NULL, *m2 = NULL, *m3 = NULL;
    uim_PageId p1 = uim_PAGE_INVALID, p2 = uim_PAGE_INVALID, p3 = uim_PAGE_INVALID;
    uim_NodeId a1 = 0, a2 = 0, b1 = 0, b2 = 0, c1 = 0, c2 = 0;
    zcsr_ui_page_manager pm;
    uim_PageContainerHooks hooks;
    UIM_RuntimeSession *s = NULL;
    uim_RuntimeSessionConfig cfg = {0};
    uim_Ack ack;
    uint64_t rev, cid0 = 0u, cid = 0u;
    uim_Handle h;

    CHECK(make_named_document(&m1, &p1, &a1, &a2, "main") == uim_OK);
    CHECK(make_named_document(&m2, &p2, &b1, &b2, "main") == uim_OK);
    CHECK(make_named_document(&m3, &p3, &c1, &c2, "main") == uim_OK);
    zcsr_ui_page_manager_init(&pm);
    memset(&hooks, 0, sizeof(hooks));
    hooks.user = &pm;
    hooks.create_page = hook_create;
    hooks.destroy_page = hook_destroy;
    hooks.find_page = hook_find;
    hooks.set_page_visible = hook_visible;
    cfg.document_id = "doc-rev7-ownedkey";
    cfg.manager = m1;
    cfg.initial_page = p1;
    cfg.page_hooks = &hooks;
    CHECK(uim_runtime_session_create(&cfg, &s) == uim_OK);
    CHECK(hook_find(&pm, "main", &cid0) == true);
    CHECK(s->container_page_count == 1u);
    CHECK(s->container_pages[0] == cid0);
    /* Real retire callback: drains actually destroy the retired old managers. */
    CHECK(uim_runtime_session_reload_set_retire_release(s, retire_manager_free, NULL) == uim_OK);

    rev = uim_runtime_session_layout_revision(s);
    CHECK(uim_runtime_session_reload_commit(s, rev, m2, p2, b1, &ack) == uim_OK);
    CHECK(ack.status == uim_ACK_ACCEPTED);
    CHECK(hook_find(&pm, "main", &cid) == true);
    CHECK(cid == cid0);
    CHECK(s->container_page_count == 1u);
    CHECK(s->container_pages[0] == cid0);
    CHECK(uim_runtime_session_reload_drain_fence(s) == uim_OK); /* frees old m1 */

    /* Host page key is owned by the page manager: lookup still works after the
     * old manager (which supplied the original key pointer) is gone. */
    CHECK(hook_find(&pm, "main", &cid) == true);
    CHECK(cid == cid0);
    CHECK(zcsr_ui_page_manager_key(&pm, (zcsr_setting_page_id)cid0) != NULL);
    CHECK(strcmp(zcsr_ui_page_manager_key(&pm, (zcsr_setting_page_id)cid0), "main") == 0);

    /* Second same-key reload: find_page during rebind must hit the reused host
     * page again without touching a dangling key. */
    rev = uim_runtime_session_layout_revision(s);
    CHECK(uim_runtime_session_reload_commit(s, rev, m3, p3, c1, &ack) == uim_OK);
    CHECK(ack.status == uim_ACK_ACCEPTED);
    CHECK(hook_find(&pm, "main", &cid) == true);
    CHECK(cid == cid0);
    CHECK(s->container_page_count == 1u);
    CHECK(s->container_pages[0] == cid0);
    CHECK(uim_runtime_session_reload_drain_fence(s) == uim_OK); /* frees old m2 */
    CHECK(hook_find(&pm, "main", &cid) == true);
    CHECK(cid == cid0);
    CHECK(uim_runtime_session_find_handle(s, "main.a", &h) == uim_OK);

    CHECK(uim_runtime_session_shutdown(s) == uim_OK);
    CHECK(zcsr_ui_page_manager_count(&pm) == 0u);
    uim_runtime_session_destroy(s);
    /* m1 and m2 were destroyed by the retire callback at drain; only m3 is
     * still owned by the test. */
    uim_component_manager_destroy(m3);
}

int main(void) {
    /* ---------- Basic create, borrowed manager, instantiation ---------- */
    {
        UIM_ComponentManager *mgr = NULL;
        uim_PageId page = uim_PAGE_INVALID;
        uim_NodeId n1 = uim_NODE_INVALID, n2 = uim_NODE_INVALID;
        UIM_RuntimeSession *session = NULL;
        uim_RuntimeSessionConfig cfg = {0};
        uim_Handle h;
        uim_BoundsRecord bounds;
        uim_SelectionSnapshot sel;
        uim_Result r;

        CHECK(make_document(&mgr, &page, &n1, &n2) == uim_OK);
        cfg.document_id = "doc-basic";
        cfg.initial_layout_revision = 3u;
        cfg.manager = mgr;
        cfg.initial_page = page;

        r = uim_runtime_session_create(&cfg, &session);
        CHECK(r == uim_OK);
        CHECK(session != NULL);
        CHECK(uim_runtime_session_document_id(session) != NULL);
        CHECK(strcmp(uim_runtime_session_document_id(session), "doc-basic") == 0);
        CHECK(uim_runtime_session_layout_revision(session) == 3u);
        CHECK(uim_runtime_session_run_mode(session) == uim_RUN_MODE_EDITING);
        CHECK(uim_runtime_session_manager(session) == mgr); /* borrowed, not owned */
        CHECK(!uim_runtime_session_is_shutdown(session));

        CHECK(uim_runtime_session_find_handle(session, "panel.a", &h) == uim_OK);
        CHECK(h.generation == 1u);
        CHECK(uim_runtime_session_find_handle(session, "missing", &h) == uim_ERR_NOT_FOUND);

        CHECK(uim_runtime_session_bounds(session, "panel.a", &bounds) == uim_OK);
        CHECK(bounds.session_id == uim_runtime_session_id(session));
        CHECK(bounds.handle.generation == 1u);
        CHECK(bounds.rect.width == 100.0f);

        CHECK(uim_runtime_session_get_selection(session, &sel) == uim_OK);
        CHECK(sel.count == 0u);
        CHECK(uim_runtime_session_set_selection(session, page, &n1, 1u) == uim_OK);
        CHECK(uim_runtime_session_get_selection(session, &sel) == uim_OK);
        CHECK(sel.count == 1u);
        CHECK(sel.selection_revision == 1u);
        CHECK(strcmp(sel.node_ids[0], "panel.a") == 0);

        /* Action registry: register, lookup, dispatch, unknown. */
        CHECK(uim_runtime_session_register_action(session, "setting.test.ping", action_handler, NULL) == uim_OK);
        CHECK(uim_runtime_session_has_action(session, "setting.test.ping"));
        CHECK(!uim_runtime_session_has_action(session, "setting.test.missing"));
        g_action_calls = 0;
        CHECK(uim_runtime_session_dispatch_action(session, "setting.test.ping", uim_value_bool(true)) == uim_OK);
        CHECK(g_action_calls == 1);
        CHECK(uim_runtime_session_dispatch_action(session, "setting.test.missing", uim_value_bool(true)) == uim_ERR_NOT_FOUND);

        /* Borrowed manager must survive shutdown. */
        CHECK(uim_runtime_session_shutdown(session) == uim_OK);
        CHECK(uim_runtime_session_is_shutdown(session));
        CHECK(uim_runtime_session_shutdown(session) == uim_OK); /* idempotent */
        uim_runtime_session_destroy(session);
        uim_component_manager_destroy(mgr);
    }

    /* ---------- Two sessions in the same process: independent state ---------- */
    {
        uim_RuntimeSessionConfig ca = {0}, cb = {0};
    UIM_RuntimeSession *sa = NULL, *sb = NULL;
    uim_SessionHandle ha, hb;
    uim_Result r;
    ca.document_id = "doc-a"; ca.initial_layout_revision = 0u;
    cb.document_id = "doc-b"; cb.initial_layout_revision = 0u;

    r = uim_runtime_session_create(&ca, &sa);
    CHECK(r == uim_OK);
    r = uim_runtime_session_create(&cb, &sb);
    CHECK(r == uim_OK);
    CHECK(sa != sb);
    CHECK(uim_runtime_session_id(sa) != uim_runtime_session_id(sb));
    CHECK(strcmp(uim_runtime_session_document_id(sa), "doc-a") == 0);
    CHECK(strcmp(uim_runtime_session_document_id(sb), "doc-b") == 0);

    CHECK(uim_runtime_session_register_action(sa, "a.action", action_handler, NULL) == uim_OK);
    CHECK(uim_runtime_session_has_action(sa, "a.action"));
    CHECK(!uim_runtime_session_has_action(sb, "a.action"));

    ha = uim_runtime_session_handle(sa);
    hb = uim_runtime_session_handle(sb);
    CHECK(uim_session_handle_valid(&ha));
    CHECK(uim_session_handle_valid(&hb));

    /* Destroying A leaves B fully usable. The handle becomes invalid on
     * shutdown (the struct stays allocated until destroy); the freed handle
     * is not dereferenced after destroy(). */
    CHECK(uim_runtime_session_shutdown(sa) == uim_OK);
    CHECK(!uim_session_handle_valid(&ha));
    uim_runtime_session_destroy(sa);
    CHECK(uim_session_handle_valid(&hb));
    CHECK(uim_runtime_session_set_run_mode(sb, uim_RUN_MODE_PLAYING) == uim_OK);
    CHECK(uim_runtime_session_run_mode(sb) == uim_RUN_MODE_PLAYING);
    CHECK(uim_runtime_session_layout_revision(sb) == 0u);

    CHECK(uim_runtime_session_shutdown(sb) == uim_OK);
    uim_runtime_session_destroy(sb);
    }

    /* ---------- Lifecycle: Editing -> Play -> Pause -> Stop -> close ---------- */
    {
        UIM_ComponentManager *mgr = NULL;
        uim_PageId page = uim_PAGE_INVALID;
        uim_NodeId n1 = uim_NODE_INVALID, n2 = uim_NODE_INVALID;
        UIM_RuntimeSession *session = NULL;
        uim_RuntimeSessionConfig cfg = {0};
        uim_Handle h_before, h_after;
        uim_BoundsRecord bounds_before, bounds_after;
        uim_SelectionSnapshot sel;

        CHECK(make_document(&mgr, &page, &n1, &n2) == uim_OK);
        cfg.document_id = "doc-lifecycle";
        cfg.initial_layout_revision = 0u;
        cfg.manager = mgr;
        cfg.initial_page = page;
        CHECK(uim_runtime_session_create(&cfg, &session) == uim_OK);

    /* Editing: no Play required before opening/document session exists. */
    CHECK(uim_runtime_session_run_mode(session) == uim_RUN_MODE_EDITING);
    CHECK(uim_runtime_session_find_handle(session, "panel.a", &h_before) == uim_OK);
    CHECK(uim_runtime_session_bounds(session, "panel.a", &bounds_before) == uim_OK);

    /* Play: begin snapshots the active page. */
    CHECK(uim_runtime_session_set_run_mode(session, uim_RUN_MODE_PLAYING) == uim_OK);
    CHECK(uim_runtime_begin(session, page));
    CHECK(uim_runtime_paused(session) == false);

    /* Pause: tick is held back. */
    uim_runtime_set_paused(session, true);
    CHECK(uim_runtime_paused(session));
    uim_runtime_tick(session, page, 1.0 / 60.0);
    uim_runtime_set_paused(session, false);

    /* Stop returns to Editing: no shutdown, state continuous. */
    CHECK(uim_runtime_session_set_run_mode(session, uim_RUN_MODE_EDITING) == uim_OK);
    CHECK(uim_runtime_session_run_mode(session) == uim_RUN_MODE_EDITING);
    CHECK(!uim_runtime_session_is_shutdown(session));
    CHECK(uim_runtime_session_layout_revision(session) == 0u);
    CHECK(uim_runtime_session_find_handle(session, "panel.a", &h_after) == uim_OK);
    CHECK(h_after.generation == h_before.generation);
    CHECK(uim_runtime_session_bounds(session, "panel.a", &bounds_after) == uim_OK);
    CHECK(bounds_after.bounds_generation == bounds_before.bounds_generation);
    CHECK(uim_runtime_session_get_selection(session, &sel) == uim_OK);

    /* After close: handle invalid and further APIs report STATE. */
    CHECK(uim_runtime_session_shutdown(session) == uim_OK);
    CHECK(uim_runtime_session_set_run_mode(session, uim_RUN_MODE_PLAYING) == uim_ERR_STATE);
    CHECK(uim_runtime_session_instantiate_page(session, page) == uim_ERR_STATE);
    CHECK(uim_runtime_session_set_selection(session, page, &n1, 1u) == uim_ERR_STATE);
    uim_runtime_session_destroy(session);
    uim_component_manager_destroy(mgr);
    }

    /* ---------- Input arbitration: locked page does not receive input ---------- */
    {
        UIM_ComponentManager *mgr = NULL;
        uim_PageId main = uim_PAGE_INVALID, other = uim_PAGE_INVALID;
        uim_NodeId n1 = uim_NODE_INVALID, n2 = uim_NODE_INVALID;
    UIM_RuntimeSession *session = NULL;
    uim_RuntimeSessionConfig cfg = {0};
    uim_LockRequest lock_req = {0};
    uim_LockReceipt lock_rcpt = {0};
    uim_Result r;

    CHECK(make_document(&mgr, &main, &n1, &n2) == uim_OK);
    CHECK(uim_page_create(mgr, "other", &other) == uim_OK);
    cfg.document_id = "doc-lock";
    cfg.initial_layout_revision = 0u;
    cfg.manager = mgr;
    cfg.initial_page = main;
    CHECK(uim_runtime_session_create(&cfg, &session) == uim_OK);

    CHECK(uim_runtime_session_page_accepts_input(session, main));
    CHECK(uim_runtime_session_page_accepts_input(session, other));

    lock_req.session_id = uim_runtime_session_id(session);
    snprintf(lock_req.document_id, sizeof(lock_req.document_id), "%s", "doc-lock");
    snprintf(lock_req.page_id, sizeof(lock_req.page_id), "%s", "main");
    lock_req.op = uim_LOCK_OP_ACQUIRE;
    r = uim_edit_lock(session, &lock_req, &lock_rcpt);
    CHECK(r == uim_OK);
    CHECK(lock_rcpt.status == uim_LOCK_STATUS_GRANTED);
    CHECK(lock_rcpt.authoring_lock_token[0] != '\0');

    CHECK(!uim_runtime_session_page_accepts_input(session, main));
    CHECK(uim_runtime_session_page_accepts_input(session, other));

    CHECK(uim_runtime_session_shutdown(session) == uim_OK);
    uim_runtime_session_destroy(session);
    uim_component_manager_destroy(mgr);
    }

    /* ---------- Page container hooks bound to the real page manager ---------- */
    {
        UIM_ComponentManager *mgr = NULL;
        uim_PageId page = uim_PAGE_INVALID;
        uim_NodeId n1 = uim_NODE_INVALID, n2 = uim_NODE_INVALID;
        UIM_RuntimeSession *session = NULL;
        uim_RuntimeSessionConfig cfg = {0};
        zcsr_ui_page_manager pm;
        uim_PageContainerHooks hooks;
        uint64_t cid = 0u;

        zcsr_ui_page_manager_init(&pm);
        memset(&hooks, 0, sizeof(hooks));
        hooks.user = &pm;
        hooks.create_page = hook_create;
        hooks.destroy_page = hook_destroy;
        hooks.find_page = hook_find;
        hooks.set_page_visible = hook_visible;

        CHECK(make_document(&mgr, &page, &n1, &n2) == uim_OK);
        cfg.document_id = "doc-hooks";
        cfg.initial_layout_revision = 0u;
        cfg.manager = mgr;
        cfg.initial_page = page;
        cfg.page_hooks = &hooks;
        CHECK(uim_runtime_session_create(&cfg, &session) == uim_OK);
        CHECK(zcsr_ui_page_manager_count(&pm) == 1u);
        CHECK(hook_find(&pm, "main", &cid));
        CHECK(zcsr_ui_page_manager_visible(&pm, (zcsr_setting_page_id)cid));
        CHECK(zcsr_ui_page_manager_set_visible(&pm, (zcsr_setting_page_id)cid, true));

        /* Input arbitration: Editor consumes input -> Runtime must not forward. */
        CHECK(uim_runtime_session_input_allowed(session, page));
        uim_runtime_session_set_editor_owns_input(session, true);
        CHECK(!uim_runtime_session_input_allowed(session, page));
        uim_runtime_session_set_editor_owns_input(session, false);
        CHECK(uim_runtime_session_input_allowed(session, page));

        /* Pointer capture ownership. */
        CHECK(!uim_runtime_session_has_pointer_capture(session, NULL));
        CHECK(uim_runtime_session_capture_pointer(session, 7u) == uim_OK);
        {
            uint64_t g = 0u;
            CHECK(uim_runtime_session_has_pointer_capture(session, &g));
            CHECK(g == 7u);
        }
        CHECK(uim_runtime_session_release_pointer(session) == uim_OK);
        CHECK(!uim_runtime_session_has_pointer_capture(session, NULL));

        CHECK(uim_runtime_session_shutdown(session) == uim_OK);
        CHECK(zcsr_ui_page_manager_count(&pm) == 0u);
        uim_runtime_session_destroy(session);
        uim_component_manager_destroy(mgr);
    }

    /* ---------- Cancel trigger #2: lock expiry cancels the active gesture ---------- */
    {
        UIM_ComponentManager *mgr = NULL;
        uim_PageId page = uim_PAGE_INVALID, n1 = uim_NODE_INVALID, n2 = uim_NODE_INVALID;
        UIM_RuntimeSession *session = NULL;
        uim_RuntimeSessionConfig cfg = {0};
        uim_LockRequest lock_req = {0};
        uim_LockReceipt lock_rcpt = {0};
        uim_Ack ack = {0};
        uint64_t rev_before;

        CHECK(make_document(&mgr, &page, &n1, &n2) == uim_OK);
        cfg.document_id = "doc-expire";
        cfg.initial_layout_revision = 0u;
        cfg.manager = mgr;
        cfg.initial_page = page;
        CHECK(uim_runtime_session_create(&cfg, &session) == uim_OK);

        lock_req.session_id = uim_runtime_session_id(session);
        snprintf(lock_req.document_id, sizeof(lock_req.document_id), "%s", "doc-expire");
        snprintf(lock_req.page_id, sizeof(lock_req.page_id), "%s", "main");
        lock_req.op = uim_LOCK_OP_ACQUIRE;
        CHECK(uim_edit_lock(session, &lock_req, &lock_rcpt) == uim_OK);
        CHECK(lock_rcpt.status == uim_LOCK_STATUS_GRANTED);

        CHECK(uim_runtime_session_advance_time(session, 0u) == uim_OK);
        rev_before = uim_runtime_session_layout_revision(session);
        CHECK(uim_edit_gesture_begin(session, 41u, rev_before,
               lock_rcpt.authoring_lock_token, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);

        /* Advance past the lock TTL: lock releases and the gesture cancels,
         * without advancing the revision. */
        CHECK(uim_runtime_session_advance_time(session, 999999u) == uim_OK);
        CHECK(uim_runtime_session_layout_revision(session) == rev_before);

        /* The cancelled gesture can no longer begin, and a later patch is rejected. */
        CHECK(uim_edit_gesture_begin(session, 41u, rev_before,
               lock_rcpt.authoring_lock_token, &ack) == uim_OK);
        CHECK(ack.status != uim_ACK_ACCEPTED);

        CHECK(uim_runtime_session_shutdown(session) == uim_OK);
        uim_runtime_session_destroy(session);
        uim_component_manager_destroy(mgr);
    }

    /* ---------- Cancel trigger #3: page destroy cancels its gesture ---------- */
    {
        UIM_ComponentManager *mgr = NULL;
        uim_PageId page = uim_PAGE_INVALID, n1 = uim_NODE_INVALID, n2 = uim_NODE_INVALID;
        UIM_RuntimeSession *session = NULL;
        uim_RuntimeSessionConfig cfg = {0};
        zcsr_ui_page_manager pm;
        uim_PageContainerHooks hooks;
        uim_LockRequest lock_req = {0};
        uim_LockReceipt lock_rcpt = {0};
        uim_Ack ack = {0};
        uint64_t rev_before;

        zcsr_ui_page_manager_init(&pm);
        memset(&hooks, 0, sizeof(hooks));
        hooks.user = &pm;
        hooks.create_page = hook_create;
        hooks.destroy_page = hook_destroy;
        hooks.find_page = hook_find;
        hooks.set_page_visible = hook_visible;

        CHECK(make_document(&mgr, &page, &n1, &n2) == uim_OK);
        cfg.document_id = "doc-pagedown";
        cfg.initial_layout_revision = 0u;
        cfg.manager = mgr;
        cfg.initial_page = page;
        cfg.page_hooks = &hooks;
        CHECK(uim_runtime_session_create(&cfg, &session) == uim_OK);
        CHECK(zcsr_ui_page_manager_count(&pm) == 1u);

        lock_req.session_id = uim_runtime_session_id(session);
        snprintf(lock_req.document_id, sizeof(lock_req.document_id), "%s", "doc-pagedown");
        snprintf(lock_req.page_id, sizeof(lock_req.page_id), "%s", "main");
        lock_req.op = uim_LOCK_OP_ACQUIRE;
        CHECK(uim_edit_lock(session, &lock_req, &lock_rcpt) == uim_OK);
        rev_before = uim_runtime_session_layout_revision(session);
        CHECK(uim_edit_gesture_begin(session, 42u, rev_before,
               lock_rcpt.authoring_lock_token, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        CHECK(uim_runtime_session_capture_pointer(session, 42u) == uim_OK);
        CHECK(uim_runtime_session_has_pointer_capture(session, NULL));

        CHECK(uim_runtime_session_destroy_page(session, "main") == uim_OK);
        CHECK(zcsr_ui_page_manager_count(&pm) == 0u);
        CHECK(uim_runtime_session_layout_revision(session) == rev_before);

        /* The gesture bound to the destroyed page is gone: its capture is released. */
        CHECK(!uim_runtime_session_has_pointer_capture(session, NULL));

        CHECK(uim_runtime_session_shutdown(session) == uim_OK);
        uim_runtime_session_destroy(session);
        uim_component_manager_destroy(mgr);
    }

    /* ---------- Retire-release callback: ordered, one-shot, idempotent ---------- */
    {
        UIM_ComponentManager *mgr = NULL;
        uim_PageId page = uim_PAGE_INVALID;
        uim_NodeId n1 = uim_NODE_INVALID, n2 = uim_NODE_INVALID;
        UIM_RuntimeSession *session = NULL;
        uim_RuntimeSessionConfig cfg = {0};
        uim_Ack ack = {0};
        int r1 = 1, r2 = 2, r3 = 3;
        int marker = 0;

        CHECK(make_document(&mgr, &page, &n1, &n2) == uim_OK);
        cfg.document_id = "doc-retire";
        cfg.initial_layout_revision = 0u;
        cfg.manager = mgr;
        cfg.initial_page = page;
        CHECK(uim_runtime_session_create(&cfg, &session) == uim_OK);

        g_retire_calls = 0;
        CHECK(uim_runtime_session_reload_set_retire_release(session, retire_record_cb, &marker) == uim_OK);
        CHECK(internal_reload_retire(session, &r1) == uim_OK);
        CHECK(internal_reload_retire(session, &r2) == uim_OK);
        CHECK(internal_reload_retire(session, &r3) == uim_OK);
        CHECK(uim_runtime_session_reload_drain_fence(session) == uim_OK);
        CHECK(g_retire_calls == 3);
        CHECK(g_retire_res[0] == (void *)&r1);
        CHECK(g_retire_res[1] == (void *)&r2);
        CHECK(g_retire_res[2] == (void *)&r3);
        CHECK(g_retire_user == (void *)&marker);

        /* Second drain finds an empty queue: no double release. */
        CHECK(uim_runtime_session_reload_drain_fence(session) == uim_OK);
        CHECK(g_retire_calls == 3);

        CHECK(uim_runtime_session_shutdown(session) == uim_OK);
        uim_runtime_session_destroy(session);
        uim_component_manager_destroy(mgr);
    }

    /* ---------- In-place document rebind: stale handles, rebuilt table ---------- */
    {
        UIM_ComponentManager *old_mgr = NULL, *new_mgr = NULL;
        uim_PageId old_page = uim_PAGE_INVALID, new_page = uim_PAGE_INVALID;
        uim_NodeId o1 = uim_NODE_INVALID, o2 = uim_NODE_INVALID;
        uim_NodeId n1 = uim_NODE_INVALID, n2 = uim_NODE_INVALID;
        UIM_RuntimeSession *session = NULL;
        uim_RuntimeSessionConfig cfg = {0};
        uim_Handle h_old, h_new;
        uim_BoundsRecord b;
        uim_SelectionSnapshot sel;
        uint64_t rev_before;

        CHECK(make_document(&old_mgr, &old_page, &o1, &o2) == uim_OK);
        CHECK(make_document(&new_mgr, &new_page, &n1, &n2) == uim_OK);
        {
            uim_NodeDesc old_desc = {0};
            uim_NodeId old_only = uim_NODE_INVALID;
            old_desc.stable_key = "old.only";
            old_desc.page_id = old_page;
            old_desc.component_id = uim_COMPONENT_LABEL;
            old_desc.local_rect = (uim_Rect){300.0f, 0.0f, 40.0f, 40.0f};
            old_desc.visible = true;
            old_desc.enabled = true;
            CHECK(uim_node_create(old_mgr, &old_desc, &old_only) == uim_OK);
        }

        cfg.document_id = "doc-rebind";
        cfg.initial_layout_revision = 3u;
        cfg.manager = old_mgr;
        cfg.initial_page = old_page;
        CHECK(uim_runtime_session_create(&cfg, &session) == uim_OK);
        CHECK(uim_runtime_session_find_handle(session, "panel.a", &h_old) == uim_OK);
        rev_before = uim_runtime_session_layout_revision(session);

        /* The retired old manager is released through the retire callback. */
        CHECK(uim_runtime_session_reload_set_retire_release(session, retire_manager_free, NULL) == uim_OK);

        CHECK(internal_rebind_document(session, new_mgr, new_page, n1) == uim_OK);
        CHECK(uim_runtime_session_layout_revision(session) == rev_before + 1u);
        CHECK(uim_runtime_session_manager(session) == new_mgr);

        /* Old handle is stale: the old-only node no longer resolves. */
        CHECK(uim_runtime_session_find_handle(session, "old.only", &h_old) == uim_ERR_NOT_FOUND);
        /* New page instantiated: its node resolves with a fresh generation. */
        CHECK(uim_runtime_session_find_handle(session, "panel.b", &h_new) == uim_OK);
        CHECK(h_new.generation == 1u);
        CHECK(uim_runtime_session_bounds(session, "panel.b", &b) == uim_OK);
        /* Selection snapshot reset. */
        CHECK(uim_runtime_session_get_selection(session, &sel) == uim_OK);
        CHECK(sel.count == 0u);

        /* Drain releases the retired old manager via the callback. */
        CHECK(uim_runtime_session_reload_drain_fence(session) == uim_OK);

        CHECK(uim_runtime_session_shutdown(session) == uim_OK);
        uim_runtime_session_destroy(session);
        /* new_mgr is borrowed by the test; old_mgr was freed by the callback. */
        uim_component_manager_destroy(new_mgr);
    }

    /* ---------- Fence-gated retire: held until expire fence, released once ---------- */
    {
        UIM_ComponentManager *mgr = NULL;
        uim_PageId pg = uim_PAGE_INVALID;
        uim_NodeId n1 = uim_NODE_INVALID, n2 = uim_NODE_INVALID;
        UIM_RuntimeSession *session = NULL;
        uim_RuntimeSessionConfig cfg = {0};
        uim_Handle h;
        int r1 = 11, r2 = 22;

        CHECK(make_document(&mgr, &pg, &n1, &n2) == uim_OK);
        cfg.document_id = "doc-fence";
        cfg.initial_layout_revision = 0u;
        cfg.manager = mgr;
        cfg.initial_page = pg;
        CHECK(uim_runtime_session_create(&cfg, &session) == uim_OK);

        g_retire_calls = 0;
        g_fence = 100u;
        CHECK(uim_runtime_session_reload_set_retire_release(session, retire_record_cb, NULL) == uim_OK);
        CHECK(uim_runtime_session_reload_set_fence_source(session, fence_query_cb, NULL) == uim_OK);
        CHECK(internal_reload_retire(session, &r1) == uim_OK); /* expire = 101 */
        CHECK(internal_reload_retire(session, &r2) == uim_OK);

        /* Drain at fence 100: both still ahead of their expire fence, not released. */
        g_fence = 100u;
        CHECK(uim_runtime_session_reload_drain_fence(session) == uim_OK);
        CHECK(g_retire_calls == 0);

        /* Advance to 101: both released exactly once. */
        g_fence = 101u;
        CHECK(uim_runtime_session_reload_drain_fence(session) == uim_OK);
        CHECK(g_retire_calls == 2);

        /* Second drain: empty queue, no double release. */
        CHECK(uim_runtime_session_reload_drain_fence(session) == uim_OK);
        CHECK(g_retire_calls == 2);

        CHECK(uim_runtime_session_find_handle(session, "panel.a", &h) == uim_OK);
        CHECK(uim_runtime_session_shutdown(session) == uim_OK);
        uim_runtime_session_destroy(session);
        uim_component_manager_destroy(mgr);
    }

    /* ---------- rebind failure keeps the old authoritative state intact ---------- */
    {
        UIM_ComponentManager *old_mgr = NULL, *new_mgr = NULL;
        uim_PageId old_page = uim_PAGE_INVALID, new_page = uim_PAGE_INVALID;
        uim_NodeId o1 = uim_NODE_INVALID, o2 = uim_NODE_INVALID;
        uim_NodeId n1 = uim_NODE_INVALID, n2 = uim_NODE_INVALID;
        UIM_RuntimeSession *session = NULL;
        uim_RuntimeSessionConfig cfg = {0};
        uim_Handle h;
        uint64_t rev_before;

        CHECK(make_document(&old_mgr, &old_page, &o1, &o2) == uim_OK);
        CHECK(make_document(&new_mgr, &new_page, &n1, &n2) == uim_OK);
        cfg.document_id = "doc-rebind-fail";
        cfg.initial_layout_revision = 3u;
        cfg.manager = old_mgr;
        cfg.initial_page = old_page;
        CHECK(uim_runtime_session_create(&cfg, &session) == uim_OK);
        rev_before = uim_runtime_session_layout_revision(session);

        /* Invalid page id: argument rejection, old state untouched. */
        CHECK(internal_rebind_document(session, new_mgr, uim_PAGE_INVALID,
                                                  uim_NODE_INVALID) == uim_ERR_ARGUMENT);
        CHECK(uim_runtime_session_manager(session) == old_mgr);
        CHECK(uim_runtime_session_find_handle(session, "panel.a", &h) == uim_OK);
        CHECK(uim_runtime_session_layout_revision(session) == rev_before);

        /* Page not present in the new manager: NOT_FOUND, still untouched. */
        CHECK(internal_rebind_document(session, new_mgr, 999999u,
                                                  uim_NODE_INVALID) == uim_ERR_NOT_FOUND);
        CHECK(uim_runtime_session_manager(session) == old_mgr);
        CHECK(uim_runtime_session_find_handle(session, "panel.a", &h) == uim_OK);
        CHECK(uim_runtime_session_layout_revision(session) == rev_before);

        CHECK(uim_runtime_session_shutdown(session) == uim_OK);
        uim_runtime_session_destroy(session);
        uim_component_manager_destroy(old_mgr);
        uim_component_manager_destroy(new_mgr);
    }

    /* ---------- Shutdown releases retired resources unconditionally ---------- */
    {
        UIM_ComponentManager *mgr = NULL;
        uim_PageId page = uim_PAGE_INVALID;
        uim_NodeId n1 = uim_NODE_INVALID, n2 = uim_NODE_INVALID;
        UIM_RuntimeSession *session = NULL;
        uim_RuntimeSessionConfig cfg = {0};
        int r1 = 101, r2 = 202;

        CHECK(make_document(&mgr, &page, &n1, &n2) == uim_OK);
        cfg.document_id = "doc-shutdown-release";
        cfg.manager = mgr;
        cfg.initial_page = page;
        CHECK(uim_runtime_session_create(&cfg, &session) == uim_OK);

        g_retire_calls = 0;
        g_fence = 100u;
        CHECK(uim_runtime_session_reload_set_retire_release(session, retire_record_cb, NULL) == uim_OK);
        CHECK(uim_runtime_session_reload_set_fence_source(session, fence_query_cb, NULL) == uim_OK);
        CHECK(internal_reload_retire(session, &r1) == uim_OK);
        CHECK(internal_reload_retire(session, &r2) == uim_OK);

        /* Fence not reached: a normal drain keeps both queued (no callback). */
        g_fence = 100u;
        CHECK(uim_runtime_session_reload_drain_fence(session) == uim_OK);
        CHECK(g_retire_calls == 0);

        /* Shutdown dispatches every retired entry exactly once, ignoring fence. */
        CHECK(uim_runtime_session_shutdown(session) == uim_OK);
        CHECK(g_retire_calls == 2);
        CHECK(g_retire_res[0] == (void *)&r1);
        CHECK(g_retire_res[1] == (void *)&r2);

        /* Second shutdown must not call the release callback again. */
        CHECK(uim_runtime_session_shutdown(session) == uim_OK);
        CHECK(g_retire_calls == 2);

        uim_runtime_session_destroy(session);
        uim_component_manager_destroy(mgr);
    }

    /* ---------- External reload: peek (non-consuming) vs consume ---------- */
    {
        UIM_ComponentManager *mgr = NULL;
        uim_PageId page = uim_PAGE_INVALID;
        uim_NodeId n1 = uim_NODE_INVALID, n2 = uim_NODE_INVALID;
        UIM_RuntimeSession *session = NULL;
        uim_RuntimeSessionConfig cfg = {0};

        CHECK(make_document(&mgr, &page, &n1, &n2) == uim_OK);
        cfg.document_id = "doc-consume";
        cfg.manager = mgr;
        cfg.initial_page = page;
        CHECK(uim_runtime_session_create(&cfg, &session) == uim_OK);

        CHECK(uim_runtime_session_external_reload_requested(session) == false);
        CHECK(uim_runtime_session_consume_external_reload(NULL) == false);
        CHECK(uim_runtime_session_consume_external_reload(session) == false);

        CHECK(uim_runtime_session_shutdown(session) == uim_OK);
        uim_runtime_session_destroy(session);
        uim_component_manager_destroy(mgr);
    }

    /* ---------- Rebind over capacity: failure keeps old state intact ---------- */
    {
        UIM_ComponentManager *old_mgr = NULL, *new_mgr = NULL;
        uim_PageId old_page = uim_PAGE_INVALID, new_page = uim_PAGE_INVALID;
        uim_NodeId o1 = uim_NODE_INVALID, o2 = uim_NODE_INVALID;
        uim_NodeId n1 = uim_NODE_INVALID, n2 = uim_NODE_INVALID;
        UIM_RuntimeSession *session = NULL;
        uim_RuntimeSessionConfig cfg = {0};
        uim_LockRequest lreq = {0};
        uim_LockReceipt lrcpt = {0};
        uim_Handle h;
        uint64_t rev_before;
        size_t k;

        CHECK(make_document(&old_mgr, &old_page, &o1, &o2) == uim_OK);
        CHECK(make_document(&new_mgr, &new_page, &n1, &n2) == uim_OK);
        /* UIM_EDIT_MAX_NODES + 1 nodes in the new page: exceeds the table. */
        for (k = 2u; k < (size_t)UIM_EDIT_MAX_NODES + 1u; ++k) {
            uim_NodeDesc d = {0};
            uim_NodeId extra = uim_NODE_INVALID;
            char key[32];
            snprintf(key, sizeof(key), "x.%u", (unsigned)k);
            d.stable_key = key;
            d.page_id = new_page;
            d.component_id = uim_COMPONENT_LABEL;
            d.local_rect = (uim_Rect){0.0f, 0.0f, 40.0f, 40.0f};
            d.visible = true; d.enabled = true;
            CHECK(uim_node_create(new_mgr, &d, &extra) == uim_OK);
        }

        cfg.document_id = "doc-rebind-cap";
        cfg.initial_layout_revision = 3u;
        cfg.manager = old_mgr;
        cfg.initial_page = old_page;
        CHECK(uim_runtime_session_create(&cfg, &session) == uim_OK);
        rev_before = uim_runtime_session_layout_revision(session);

        /* Acquire the authoring lock so we can observe it survives the failure. */
        lreq.session_id = uim_runtime_session_id(session);
        snprintf(lreq.document_id, sizeof(lreq.document_id), "%s", "doc-rebind-cap");
        snprintf(lreq.page_id, sizeof(lreq.page_id), "%s", "main");
        lreq.op = uim_LOCK_OP_ACQUIRE;
        CHECK(uim_edit_lock(session, &lreq, &lrcpt) == uim_OK);
        CHECK(lrcpt.status == uim_LOCK_STATUS_GRANTED);

        g_retire_calls = 0;
        CHECK(uim_runtime_session_reload_set_retire_release(session, retire_record_cb, NULL) == uim_OK);

        CHECK(uim_runtime_session_external_reload_requested(session) == false);
        CHECK(internal_rebind_document(session, new_mgr, new_page, n1) == uim_ERR_RANGE);

        /* Old authoritative state fully preserved. */
        CHECK(uim_runtime_session_manager(session) == old_mgr);
        CHECK(uim_runtime_session_find_handle(session, "panel.a", &h) == uim_OK);
        CHECK(uim_runtime_session_layout_revision(session) == rev_before);
        CHECK(uim_runtime_session_external_reload_requested(session) == false);
        /* Old manager was NOT retired: no release callback fired. */
        CHECK(g_retire_calls == 0);
        /* Lock still held: the locked page still rejects editor input. */
        CHECK(uim_runtime_session_page_accepts_input(session, old_page) == false);

        CHECK(uim_runtime_session_shutdown(session) == uim_OK);
        uim_runtime_session_destroy(session);
        uim_component_manager_destroy(old_mgr);
        uim_component_manager_destroy(new_mgr);
    }

    /* ---------- Rebind: newly created prebuilt page is rolled back on failure -------- */
    {
        UIM_ComponentManager *old_mgr = NULL, *new_mgr = NULL;
        uim_PageId old_page = uim_PAGE_INVALID, new_page = uim_PAGE_INVALID;
        uim_NodeId o1 = uim_NODE_INVALID, o2 = uim_NODE_INVALID;
        uim_NodeId n1 = uim_NODE_INVALID;
        UIM_RuntimeSession *session = NULL;
        uim_RuntimeSessionConfig cfg = {0};
        zcsr_ui_page_manager pm;
        uim_PageContainerHooks hooks;
        uim_Handle h;
        uint64_t rev_before;
        size_t k;
        uint64_t cid = 0u;

        CHECK(make_document(&old_mgr, &old_page, &o1, &o2) == uim_OK);
        CHECK(uim_component_manager_create(NULL, &new_mgr) == uim_OK);
        CHECK(uim_page_create(new_mgr, "side", &new_page) == uim_OK);
        for (k = 0u; k < (size_t)UIM_EDIT_MAX_NODES + 1u; ++k) {
            uim_NodeDesc d = {0};
            uim_NodeId extra = uim_NODE_INVALID;
            char key[32];
            snprintf(key, sizeof(key), "side.%u", (unsigned)k);
            d.stable_key = key;
            d.page_id = new_page;
            d.component_id = uim_COMPONENT_LABEL;
            d.local_rect = (uim_Rect){0.0f, 0.0f, 40.0f, 40.0f};
            d.visible = true; d.enabled = true;
            CHECK(uim_node_create(new_mgr, &d, &extra) == uim_OK);
            if (k == 0u) n1 = extra;
        }

        zcsr_ui_page_manager_init(&pm);
        memset(&hooks, 0, sizeof(hooks));
        hooks.user = &pm;
        hooks.create_page = hook_create;
        hooks.destroy_page = hook_destroy;
        hooks.find_page = hook_find;
        hooks.set_page_visible = hook_visible;

        cfg.document_id = "doc-rebind-hook-new";
        cfg.initial_layout_revision = 3u;
        cfg.manager = old_mgr;
        cfg.initial_page = old_page;
        cfg.page_hooks = &hooks;
        CHECK(uim_runtime_session_create(&cfg, &session) == uim_OK);
        rev_before = uim_runtime_session_layout_revision(session);
        /* Session seeding created the old "main" host page. */
        CHECK(zcsr_ui_page_manager_count(&pm) == 1u);

        /* Capacity failure: the staged "side" page was just created by create_page,
         * so it must be destroyed on rollback; the old "main" stays. */
        CHECK(internal_rebind_document(session, new_mgr, new_page, n1) == uim_ERR_RANGE);
        CHECK(uim_runtime_session_manager(session) == old_mgr);
        CHECK(uim_runtime_session_find_handle(session, "panel.a", &h) == uim_OK);
        CHECK(uim_runtime_session_layout_revision(session) == rev_before);
        CHECK(zcsr_ui_page_manager_count(&pm) == 1u);
        CHECK(hook_find(&pm, "side", &cid) == false);
        CHECK(hook_find(&pm, "main", &cid) == true);

        CHECK(uim_runtime_session_shutdown(session) == uim_OK);
        uim_runtime_session_destroy(session);
        uim_component_manager_destroy(old_mgr);
        uim_component_manager_destroy(new_mgr);
    }

    /* ---------- Rebind: a reused host page (find_page hit) is NOT destroyed -------- */
    {
        UIM_ComponentManager *old_mgr = NULL, *new_mgr = NULL;
        uim_PageId old_page = uim_PAGE_INVALID, new_page = uim_PAGE_INVALID;
        uim_NodeId o1 = uim_NODE_INVALID, o2 = uim_NODE_INVALID;
        uim_NodeId n1 = uim_NODE_INVALID;
        UIM_RuntimeSession *session = NULL;
        uim_RuntimeSessionConfig cfg = {0};
        zcsr_ui_page_manager pm;
        uim_PageContainerHooks hooks;
        uim_Handle h;
        uint64_t rev_before;
        size_t k;
        uint64_t cid = 0u;

        CHECK(make_document(&old_mgr, &old_page, &o1, &o2) == uim_OK);
        CHECK(uim_component_manager_create(NULL, &new_mgr) == uim_OK);
        CHECK(uim_page_create(new_mgr, "side", &new_page) == uim_OK);
        for (k = 0u; k < (size_t)UIM_EDIT_MAX_NODES + 1u; ++k) {
            uim_NodeDesc d = {0};
            uim_NodeId extra = uim_NODE_INVALID;
            char key[32];
            snprintf(key, sizeof(key), "side.%u", (unsigned)k);
            d.stable_key = key;
            d.page_id = new_page;
            d.component_id = uim_COMPONENT_LABEL;
            d.local_rect = (uim_Rect){0.0f, 0.0f, 40.0f, 40.0f};
            d.visible = true; d.enabled = true;
            CHECK(uim_node_create(new_mgr, &d, &extra) == uim_OK);
            if (k == 0u) n1 = extra;
        }

        zcsr_ui_page_manager_init(&pm);
        memset(&hooks, 0, sizeof(hooks));
        hooks.user = &pm;
        hooks.create_page = hook_create;
        hooks.destroy_page = hook_destroy;
        hooks.find_page = hook_find;
        hooks.set_page_visible = hook_visible;

        cfg.document_id = "doc-rebind-hook-hit";
        cfg.initial_layout_revision = 3u;
        cfg.manager = old_mgr;
        cfg.initial_page = old_page;
        cfg.page_hooks = &hooks;
        CHECK(uim_runtime_session_create(&cfg, &session) == uim_OK);
        rev_before = uim_runtime_session_layout_revision(session);

        /* Pre-seed a host page matching the new manager's page key; rebind finds
         * it via find_page, so it is a reused page and must survive the failure. */
        CHECK(hook_create(&pm, "side") != 0u);
        CHECK(zcsr_ui_page_manager_count(&pm) == 2u);

        CHECK(internal_rebind_document(session, new_mgr, new_page, n1) == uim_ERR_RANGE);
        CHECK(uim_runtime_session_manager(session) == old_mgr);
        CHECK(uim_runtime_session_find_handle(session, "panel.a", &h) == uim_OK);
        CHECK(uim_runtime_session_layout_revision(session) == rev_before);
        /* Both the reused "side" and the old "main" survive: none destroyed. */
        CHECK(zcsr_ui_page_manager_count(&pm) == 2u);
        CHECK(hook_find(&pm, "side", &cid) == true);
        CHECK(hook_find(&pm, "main", &cid) == true);

        CHECK(uim_runtime_session_shutdown(session) == uim_OK);
        uim_runtime_session_destroy(session);
        uim_component_manager_destroy(old_mgr);
        uim_component_manager_destroy(new_mgr);
    }

    /* ---------- reload_commit: atomic success, old manager retired once -------- */
    {
        UIM_ComponentManager *old_mgr = NULL, *new_mgr = NULL;
        uim_PageId old_page = uim_PAGE_INVALID, new_page = uim_PAGE_INVALID;
        uim_NodeId o1 = uim_NODE_INVALID, o2 = uim_NODE_INVALID;
        uim_NodeId n1 = uim_NODE_INVALID, n2 = uim_NODE_INVALID;
        UIM_RuntimeSession *session = NULL;
        uim_RuntimeSessionConfig cfg = {0};
        uim_Ack ack = {0};
        uim_Handle h;
        uint64_t rev_before;

        CHECK(make_document(&old_mgr, &old_page, &o1, &o2) == uim_OK);
        CHECK(make_document(&new_mgr, &new_page, &n1, &n2) == uim_OK);
        cfg.document_id = "doc-commit-ok";
        cfg.initial_layout_revision = 3u;
        cfg.manager = old_mgr;
        cfg.initial_page = old_page;
        CHECK(uim_runtime_session_create(&cfg, &session) == uim_OK);

        g_retire_calls = 0;
        g_fence = 100u;
        CHECK(uim_runtime_session_reload_set_retire_release(session, retire_record_cb, NULL) == uim_OK);
        CHECK(uim_runtime_session_reload_set_fence_source(session, fence_query_cb, NULL) == uim_OK);

        rev_before = uim_runtime_session_layout_revision(session);
        CHECK(uim_runtime_session_reload_commit(session, rev_before, new_mgr, new_page, n1, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_ACCEPTED);
        CHECK(uim_runtime_session_layout_revision(session) == rev_before + 1u);
        CHECK(uim_runtime_session_external_reload_requested(session) == true);
        CHECK(uim_runtime_session_manager(session) == new_mgr);
        CHECK(uim_runtime_session_find_handle(session, "panel.b", &h) == uim_OK);

        /* CAS conflict: a stale expected revision is rejected, state unchanged. */
        CHECK(uim_runtime_session_reload_commit(session, rev_before, new_mgr, new_page, n1, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_CONFLICT);
        CHECK(ack.accepted_revision == rev_before + 1u);
        CHECK(uim_runtime_session_layout_revision(session) == rev_before + 1u);

        /* Old manager retired, held by the fence; drain releases it exactly once. */
        CHECK(g_retire_calls == 0);
        g_fence = 100u;
        CHECK(uim_runtime_session_reload_drain_fence(session) == uim_OK);
        CHECK(g_retire_calls == 0);
        g_fence = 101u;
        CHECK(uim_runtime_session_reload_drain_fence(session) == uim_OK);
        CHECK(g_retire_calls == 1);
        CHECK(g_retire_res[0] == (void *)old_mgr);

        CHECK(uim_runtime_session_shutdown(session) == uim_OK);
        uim_runtime_session_destroy(session);
        uim_component_manager_destroy(new_mgr);
        uim_component_manager_destroy(old_mgr);
    }

    /* ---------- reload_commit: capacity failure keeps old state, staged page rolled back -------- */
    {
        UIM_ComponentManager *old_mgr = NULL, *new_mgr = NULL;
        uim_PageId old_page = uim_PAGE_INVALID, new_page = uim_PAGE_INVALID;
        uim_NodeId o1 = uim_NODE_INVALID, o2 = uim_NODE_INVALID;
        uim_NodeId n1 = uim_NODE_INVALID;
        UIM_RuntimeSession *session = NULL;
        uim_RuntimeSessionConfig cfg = {0};
        zcsr_ui_page_manager pm;
        uim_PageContainerHooks hooks;
        uim_Ack ack = {0};
        uim_Handle h;
        uint64_t rev_before, cid = 0u;
        size_t k;

        CHECK(make_document(&old_mgr, &old_page, &o1, &o2) == uim_OK);
        CHECK(uim_component_manager_create(NULL, &new_mgr) == uim_OK);
        CHECK(uim_page_create(new_mgr, "side", &new_page) == uim_OK);
        for (k = 0u; k < (size_t)UIM_EDIT_MAX_NODES + 1u; ++k) {
            uim_NodeDesc d = {0};
            uim_NodeId extra = uim_NODE_INVALID;
            char key[32];
            snprintf(key, sizeof(key), "side.%u", (unsigned)k);
            d.stable_key = key;
            d.page_id = new_page;
            d.component_id = uim_COMPONENT_LABEL;
            d.local_rect = (uim_Rect){0.0f, 0.0f, 40.0f, 40.0f};
            d.visible = true; d.enabled = true;
            CHECK(uim_node_create(new_mgr, &d, &extra) == uim_OK);
            if (k == 0u) n1 = extra;
        }

        zcsr_ui_page_manager_init(&pm);
        memset(&hooks, 0, sizeof(hooks));
        hooks.user = &pm;
        hooks.create_page = hook_create;
        hooks.destroy_page = hook_destroy;
        hooks.find_page = hook_find;
        hooks.set_page_visible = hook_visible;

        cfg.document_id = "doc-commit-fail";
        cfg.initial_layout_revision = 3u;
        cfg.manager = old_mgr;
        cfg.initial_page = old_page;
        cfg.page_hooks = &hooks;
        CHECK(uim_runtime_session_create(&cfg, &session) == uim_OK);
        rev_before = uim_runtime_session_layout_revision(session);
        g_retire_calls = 0;

        CHECK(uim_runtime_session_reload_commit(session, rev_before, new_mgr, new_page, n1, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_REJECTED);

        /* Authoritative state fully preserved. */
        CHECK(uim_runtime_session_manager(session) == old_mgr);
        CHECK(uim_runtime_session_find_handle(session, "panel.a", &h) == uim_OK);
        CHECK(uim_runtime_session_layout_revision(session) == rev_before);
        CHECK(uim_runtime_session_external_reload_requested(session) == false);
        /* Old manager was NOT retired. */
        CHECK(g_retire_calls == 0);
        /* Staged "side" page destroyed; old "main" survives. */
        CHECK(zcsr_ui_page_manager_count(&pm) == 1u);
        CHECK(hook_find(&pm, "side", &cid) == false);
        CHECK(hook_find(&pm, "main", &cid) == true);

        CHECK(uim_runtime_session_manager(session) == old_mgr);
        CHECK(uim_runtime_session_find_handle(session, "panel.a", &h) == uim_OK);

        CHECK(uim_runtime_session_shutdown(session) == uim_OK);
        uim_runtime_session_destroy(session);
        uim_component_manager_destroy(old_mgr);
        uim_component_manager_destroy(new_mgr);
    }

    /* ---------- reload_commit: not prepared rejects; shutdown rejects -------- */
    {
        UIM_ComponentManager *old_mgr = NULL, *new_mgr = NULL;
        uim_PageId old_page = uim_PAGE_INVALID, new_page = uim_PAGE_INVALID;
        uim_NodeId o1 = uim_NODE_INVALID, o2 = uim_NODE_INVALID;
        uim_NodeId n1 = uim_NODE_INVALID, n2 = uim_NODE_INVALID;
        UIM_RuntimeSession *session = NULL;
        uim_RuntimeSessionConfig cfg = {0};
        uim_Ack ack = {0};
        uim_Handle h;
        uint64_t rev_before;

        CHECK(make_document(&old_mgr, &old_page, &o1, &o2) == uim_OK);
        CHECK(make_document(&new_mgr, &new_page, &n1, &n2) == uim_OK);
        cfg.document_id = "doc-commit-guard";
        cfg.initial_layout_revision = 3u;
        cfg.manager = old_mgr;
        cfg.initial_page = old_page;
        CHECK(uim_runtime_session_create(&cfg, &session) == uim_OK);
        rev_before = uim_runtime_session_layout_revision(session);

        /* CAS conflict: stale expected revision rejected, state unchanged. */
        CHECK(uim_runtime_session_reload_commit(session, rev_before + 7u, new_mgr, new_page, n1, &ack) == uim_OK);
        CHECK(ack.status == uim_ACK_CONFLICT);
        CHECK(uim_runtime_session_manager(session) == old_mgr);
        CHECK(uim_runtime_session_layout_revision(session) == rev_before);
        CHECK(uim_runtime_session_external_reload_requested(session) == false);
        CHECK(uim_runtime_session_find_handle(session, "panel.a", &h) == uim_OK);

        /* Shutdown: ERR_STATE, state unchanged. */
        CHECK(uim_runtime_session_shutdown(session) == uim_OK);
        CHECK(uim_runtime_session_reload_commit(session, rev_before, new_mgr, new_page, n1, &ack) == uim_ERR_STATE);

        uim_runtime_session_destroy(session);
        uim_component_manager_destroy(old_mgr);
        uim_component_manager_destroy(new_mgr);
    }

    t_rev7_instantiate_idempotent_and_capacity();
    t_rev7_rebind_root_and_retired_full();
    t_rev7_rebind_container_lifecycle();
    t_rev7_same_key_reload_owned_page_key();

    if (failures == 0) printf("UIM runtime session contract: ALL PASS\n");
    else printf("%d failures\n", failures);
    return failures;
}
