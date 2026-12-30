#ifndef UIM_DOCUMENT_INTERNAL_H
#define UIM_DOCUMENT_INTERNAL_H
/* Private storage shared by the UIM component registry and the UIM document
 * target.  Both translation units must see exactly the same layout: the
 * manager remains one runtime object, while page/node API symbols live in
 * zcsr_uim_document instead of zcsr_uim_component.
 *
 * This header is never installed and must not be included outside UIM/src. */
#include "uim_component_manager.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct { uim_PageId id; char *key; char name[UIM_PAGE_NAME_CAP]; } Page;
typedef struct { uim_NodeId id; uim_NodeDesc d; char *stable_key; char *style_token; char *action_binding; void *config; uim_BindingId binding; } Node;
typedef struct { uim_PropertyId id; char *stable_key; uim_Value value; } Property;
typedef struct { uim_BindingId id; uim_BindingDesc d; } Binding;
typedef struct { uim_PropertyId id; uim_Value initial,committed,pending,snapshot; uint64_t revision; bool snapshot_valid; } Setting;
typedef struct { char *name; uim_PageId page; uim_LayoutNode *nodes; size_t count; } Layout;
typedef struct { char *name; uim_PresetEntry *entries; size_t count; } Preset;
typedef struct { uim_PropertyId property_id; uim_Value value; } ComponentProperty;
typedef struct {
    uim_ComponentInstanceInfo info;
    ComponentProperty *properties;
    size_t property_count, property_cap;
} ComponentInstance;
struct UIM_ComponentManager {
    Page *pages; size_t page_count,page_cap;
    Node *nodes; size_t node_count,node_cap;
    Property *props; size_t prop_count,prop_cap;
    Binding *bindings; size_t binding_count,binding_cap;
    Setting *settings; size_t setting_count,setting_cap;
    Layout *layouts; size_t layout_count,layout_cap;
    Preset *presets; size_t preset_count,preset_cap;
    uim_Event *events; size_t event_count,event_cap;
    ComponentInstance *component_instances; size_t component_instance_count,component_instance_cap;
    uint64_t next_page,next_node,next_binding,next_serial,next_event,next_component_instance,active_serial;
    bool apply_pending;
};

/* Deep snapshot of the page/node/instance collections that an edit batch can
 * mutate. Registrations (props/bindings/settings/layouts/presets/events) are not
 * touched by patches and are not captured. Restore copies the snapshot back
 * into the original manager object, so the manager pointer stays valid. */
typedef struct {
    Page *pages; size_t page_count, pages_filled;
    Node *nodes; size_t node_count, nodes_filled;
    ComponentInstance *instances; size_t inst_count, inst_filled;
    uint64_t next_page, next_node, next_component_instance;
} UIM_ManagerSnapshot;

uim_Result uim_manager_snapshot(UIM_ComponentManager *mgr, UIM_ManagerSnapshot **out);
/* Allocating restore (can fail with NOMEM, manager stays intact on failure).
 * Used by callers that keep the snapshot for repeated restores. */
uim_Result uim_manager_restore(UIM_ComponentManager *mgr, const UIM_ManagerSnapshot *snap);
/* Infallible, allocation-free restore: releases the manager's current
 * collections and takes ownership of the snapshot's pages/nodes/instances
 * directly. The snapshot is consumed (*io_snap becomes NULL) and never freed
 * again; no allocation happens so it cannot fail with NOMEM. Used by the edit
 * transaction rollback paths so a rollback always completes even while the
 * allocation-failure injection is armed. 零分配接管式恢复，绝不因 NOMEM 失败。 */
uim_Result uim_manager_restore_take(UIM_ComponentManager *mgr, UIM_ManagerSnapshot **io_snap);
void uim_manager_snapshot_free(UIM_ManagerSnapshot *snap);

void *uim_test_xmalloc(size_t n);
void *uim_test_xrealloc(void *p, size_t n);

#endif /* UIM_DOCUMENT_INTERNAL_H */
