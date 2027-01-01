/* uim_widget_host.c — page-level interaction host over UIM documents. */
#include "uim_widget_host.h"
#include "uim_component_registry.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define UIM_HOST_CAPTURE_NONE 0
#define UIM_HOST_CAPTURE_SLIDER 1
#define UIM_HOST_CAPTURE_SCROLLBAR 2

static uint32_t host_fnv1a32(const char *s) {
    uint32_t h = 2166136261u;
    if (!s) return 0u;
    while (*s) {
        h ^= (uint32_t)(unsigned char)*s++;
        h *= 16777619u;
    }
    return h ? h : 1u;
}

static bool host_is_visual(uint32_t type) {
    switch (type) {
        case uim_COMPONENT_PANEL:
        case uim_COMPONENT_BUTTON:
        case uim_COMPONENT_TOGGLE:
        case uim_COMPONENT_SLIDER:
        case uim_COMPONENT_DROPDOWN:
        case uim_COMPONENT_LABEL:
        case uim_COMPONENT_SEPARATOR:
        case uim_COMPONENT_IMAGE:
        case uim_COMPONENT_TEXT_INPUT:
        case uim_COMPONENT_SCROLL_VIEW:
        case uim_COMPONENT_NUMERIC_FIELD:
        case uim_COMPONENT_STEPPER:
        case uim_COMPONENT_PROGRESS:
        case uim_COMPONENT_TABS:
        case uim_COMPONENT_SCROLLBAR:
        case uim_COMPONENT_BADGE:
        case uim_COMPONENT_RICH_TEXT:
        case uim_COMPONENT_NINE_SLICE:
        case uim_COMPONENT_DIALOG:
        case uim_COMPONENT_VIRTUAL_GRID:
            return true;
        default:
            return false;
    }
}

static bool host_is_interactive(uint32_t type) {
    switch (type) {
        case uim_COMPONENT_BUTTON:
        case uim_COMPONENT_TOGGLE:
        case uim_COMPONENT_SLIDER:
        case uim_COMPONENT_STEPPER:
        case uim_COMPONENT_TABS:
        case uim_COMPONENT_DROPDOWN:
        case uim_COMPONENT_TEXT_INPUT:
        case uim_COMPONENT_NUMERIC_FIELD:
        case uim_COMPONENT_SCROLLBAR:
            return true;
        default:
            return false;
    }
}

static bool host_visual_of(const UIM_ComponentManager *m, uim_NodeId node,
                           uim_ComponentInstanceId *out_inst, uint32_t *out_type) {
    size_t count = 0u, i;
    if (out_inst) *out_inst = uim_COMPONENT_INSTANCE_INVALID;
    if (out_type) *out_type = 0u;
    if (uim_node_component_count(m, node, &count) != uim_OK) return false;
    for (i = 0u; i < count; ++i) {
        uim_ComponentInstanceInfo ci;
        if (uim_node_component_get_at(m, node, i, &ci) == uim_OK &&
            host_is_visual(ci.type_id)) {
            if (out_inst) *out_inst = ci.instance_id;
            if (out_type) *out_type = ci.type_id;
            return true;
        }
    }
    return false;
}

static bool host_get_num(const UIM_ComponentManager *m, uim_ComponentInstanceId inst,
                         uim_PropertyId prop, double *out) {
    uim_Value v;
    if (inst == uim_COMPONENT_INSTANCE_INVALID) return false;
    if (uim_component_instance_get_property(m, inst, prop, &v) != uim_OK) return false;
    if (v.type == uim_VALUE_FLOAT64) { *out = v.as.real; return true; }
    if (v.type == uim_VALUE_INT64) { *out = (double)v.as.integer; return true; }
    return false;
}

static bool host_get_int(const UIM_ComponentManager *m, uim_ComponentInstanceId inst,
                         uim_PropertyId prop, int64_t *out) {
    uim_Value v;
    if (inst == uim_COMPONENT_INSTANCE_INVALID) return false;
    if (uim_component_instance_get_property(m, inst, prop, &v) != uim_OK) return false;
    if (v.type == uim_VALUE_INT64) { *out = v.as.integer; return true; }
    if (v.type == uim_VALUE_FLOAT64) { *out = (int64_t)v.as.real; return true; }
    if (v.type == uim_VALUE_BOOL) { *out = v.as.boolean ? 1 : 0; return true; }
    return false;
}

static bool host_get_bool(const UIM_ComponentManager *m, uim_ComponentInstanceId inst,
                          uim_PropertyId prop, bool *out) {
    uim_Value v;
    if (inst == uim_COMPONENT_INSTANCE_INVALID) return false;
    if (uim_component_instance_get_property(m, inst, prop, &v) != uim_OK) return false;
    if (v.type == uim_VALUE_BOOL) { *out = v.as.boolean; return true; }
    if (v.type == uim_VALUE_INT64) { *out = v.as.integer != 0; return true; }
    return false;
}

static bool host_get_str(const UIM_ComponentManager *m, uim_ComponentInstanceId inst,
                         uim_PropertyId prop, const char **data, size_t *size) {
    uim_Value v;
    if (data) *data = NULL;
    if (size) *size = 0u;
    if (inst == uim_COMPONENT_INSTANCE_INVALID) return false;
    if (uim_component_instance_get_property(m, inst, prop, &v) != uim_OK) return false;
    if (v.type != uim_VALUE_STRING || v.as.string.data == NULL) return false;
    if (data) *data = v.as.string.data;
    if (size) *size = v.as.string.size;
    return true;
}

static void host_set_num(UIM_ComponentManager *m, uim_ComponentInstanceId inst,
                         uim_PropertyId prop, double v) {
    if (inst == uim_COMPONENT_INSTANCE_INVALID) return;
    (void)uim_component_instance_set_property(m, inst, prop, uim_value_float(v));
}

static void host_set_bool(UIM_ComponentManager *m, uim_ComponentInstanceId inst,
                          uim_PropertyId prop, bool v) {
    if (inst == uim_COMPONENT_INSTANCE_INVALID) return;
    (void)uim_component_instance_set_property(m, inst, prop, uim_value_bool(v));
}

static bool host_abs_rect(const UIM_ComponentManager *m, uim_NodeId node, uim_Rect *out) {
    uim_NodeId cur = node;
    float x = 0.0f, y = 0.0f;
    int guard = 0;
    if (!out) return false;
    while (cur != uim_NODE_INVALID && cur != 0u && guard++ < 64) {
        uim_NodeInfo info;
        if (uim_node_get(m, cur, &info) != uim_OK) return false;
        x += info.local_rect.x;
        y += info.local_rect.y;
        if (cur == node) {
            out->width = info.local_rect.width;
            out->height = info.local_rect.height;
        }
        cur = info.parent_id;
    }
    out->x = x;
    out->y = y;
    return true;
}

static bool host_visible_chain(const UIM_ComponentManager *m, uim_NodeId node) {
    uim_NodeId cur = node;
    int guard = 0;
    while (cur != uim_NODE_INVALID && cur != 0u && guard++ < 64) {
        uim_NodeInfo info;
        if (uim_node_get(m, cur, &info) != uim_OK) return false;
        if (!info.visible) return false;
        cur = info.parent_id;
    }
    return true;
}

static bool host_is_descendant(const UIM_ComponentManager *m, uim_NodeId node, uim_NodeId ancestor) {
    uim_NodeId cur = node;
    int guard = 0;
    if (node == ancestor) return true;
    while (cur != uim_NODE_INVALID && cur != 0u && guard++ < 64) {
        uim_NodeInfo info;
        if (uim_node_get(m, cur, &info) != uim_OK) return false;
        if (info.parent_id == ancestor) return true;
        cur = info.parent_id;
    }
    return false;
}

static bool host_point_in(const uim_Rect *r, float x, float y) {
    return r && x >= r->x && y >= r->y && x <= r->x + r->width && y <= r->y + r->height;
}

static void host_copy_key(char *dst, size_t cap, const char *src) {
    if (dst && cap > 0u) snprintf(dst, cap, "%s", src ? src : "");
}

static int32_t host_node_index(const uim_WidgetHost *h, uim_NodeId node) {
    size_t i;
    for (i = 0u; i < h->node_count; ++i)
        if (h->nodes[i].node == node) return (int32_t)i;
    return -1;
}

static int32_t host_node_by_atom(const uim_WidgetHost *h, uint32_t atom_id) {
    size_t i;
    for (i = 0u; i < h->node_count; ++i)
        if (h->nodes[i].atom_id == atom_id) return (int32_t)i;
    return -1;
}

static int32_t host_focus_index(const uim_WidgetHost *h) {
    uint32_t id = uim_focus_current(&h->focus);
    return id ? host_node_by_atom(h, id) : -1;
}

/* Modal dialog interception: while the topmost open dialog is modal only
 * nodes inside that dialog's subtree (matched by atom_id == dialog id) may be
 * hit; an unmatched modal dialog blocks everything. */
static int32_t host_hit_node(const uim_WidgetHost *h, float x, float y) {
    uim_NodeId restrict_to = uim_NODE_INVALID;
    bool modal = false;
    size_t i;
    int32_t best = -1;
    if (!h || !h->attached) return -1;
    if (uim_dialog_modal_blocked(&h->dialogs)) {
        const uim_DialogFrame *frame = NULL;
        modal = true;
        if (uim_dialog_top(&h->dialogs, &frame) == uim_OK && frame) {
            int32_t di = host_node_by_atom(h, frame->id);
            if (di >= 0) restrict_to = h->nodes[di].node;
        }
    }
    for (i = 0u; i < h->node_count; ++i) {
        const uim_WidgetHostNode *n = &h->nodes[i];
        if (!n->interactive || !n->enabled) continue;
        if (!host_point_in(&n->rect, x, y)) continue;
        if (modal && (restrict_to == uim_NODE_INVALID ||
                      !host_is_descendant(h->manager, n->node, restrict_to)))
            continue;
        if (best < 0 ||
            n->z_order > h->nodes[best].z_order ||
            (n->z_order == h->nodes[best].z_order &&
             n->child_order >= h->nodes[best].child_order)) {
            best = (int32_t)i;
        }
    }
    return best;
}

static int32_t host_scroll_index_for_node(const uim_WidgetHost *h, uim_NodeId node) {
    size_t i;
    for (i = 0u; i < h->scroll_count; ++i)
        if (h->scrolls[i].node == node) return (int32_t)i;
    return -1;
}

/* -------------------------------------------------------------------------- */
/* Public API                                                                  */
/* -------------------------------------------------------------------------- */

uim_Result uim_widget_host_init(uim_WidgetHost *h, UIM_ComponentManager *manager,
                                uim_PageId page) {
    if (!h || !manager || page == uim_PAGE_INVALID) return uim_ERR_ARGUMENT;
    memset(h, 0, sizeof(*h));
    h->manager = manager;
    h->page = page;
    h->attached = true;
    h->capture_kind = UIM_HOST_CAPTURE_NONE;
    h->pressed_node = -1;
    (void)uim_button_init(&h->button, 0.4f, 0.1f);
    (void)uim_toggle_init(&h->toggle, false);
    (void)uim_slider_init(&h->slider, 0.0f, 100.0f, 0.0f, 1.0f);
    (void)uim_stepper_init(&h->stepper, 0.0, 100.0, 0.0, 1.0);
    (void)uim_tabs_init(&h->tabs, 0u, 0u);
    (void)uim_dropdown_init(&h->dropdown, 0u, 0u);
    (void)uim_tooltip_init(&h->tooltip, 0.5f);
    (void)uim_dialog_init(&h->dialogs);
    (void)uim_toast_init(&h->toasts);
    return uim_widget_host_rebuild(h);
}

uim_Result uim_widget_host_rebuild(uim_WidgetHost *h) {
    struct SavedScroll { char key[UIM_WIDGET_HOST_KEY_CAP]; float ox, oy; };
    struct SavedScroll saved[UIM_WIDGET_HOST_MAX_SCROLLS];
    size_t saved_count = 0u, i;
    size_t count = 0u;
    uint32_t ids[UIM_FOCUS_CAPACITY];
    uim_Rect rects[UIM_FOCUS_CAPACITY];
    size_t focus_count = 0u;

    if (!h || !h->manager || !h->attached || h->page == uim_PAGE_INVALID)
        return uim_ERR_ARGUMENT;
    for (i = 0u; i < h->scroll_count; ++i) {
        snprintf(saved[saved_count].key, sizeof(saved[saved_count].key), "%s",
                 h->scrolls[i].stable_key);
        saved[saved_count].ox = h->scrolls[i].scroll.offset_x;
        saved[saved_count].oy = h->scrolls[i].scroll.offset_y;
        ++saved_count;
    }
    h->nodes[0].node = uim_NODE_INVALID;
    h->node_count = 0u;
    h->scroll_count = 0u;
    h->field_count = 0u;
    h->capture_id = 0u;
    h->capture_kind = UIM_HOST_CAPTURE_NONE;
    h->capture_node = 0u;
    h->pressed_node = -1;
    h->hover_id = 0u;
    (void)uim_focus_init(&h->focus);

    if (uim_page_get_node_count(h->manager, h->page, &count) != uim_OK) return uim_ERR_NOT_FOUND;

    for (i = 0u; i < count && h->node_count < UIM_WIDGET_HOST_MAX_NODES; ++i) {
        uim_NodeInfo info;
        uim_ComponentInstanceId inst = uim_COMPONENT_INSTANCE_INVALID;
        uint32_t type = 0u;
        uint32_t atom;
        uim_WidgetHostNode *slot;
        if (uim_page_get_node_at(h->manager, h->page, i, &info) != uim_OK) continue;
        if (!host_visible_chain(h->manager, info.id)) continue;
        if (!host_visual_of(h->manager, info.id, &inst, &type)) continue;
        atom = host_fnv1a32(info.stable_key);
        if (atom == 0u) atom = 1u;
        /* Keep atom ids unique within the host. */
        {
            bool dup = true;
            int guard = 0;
            while (dup && guard++ < 64) {
                dup = false;
                for (size_t k = 0u; k < h->node_count; ++k) {
                    if (h->nodes[k].atom_id == atom) { atom = atom == 0xffffffffu ? 1u : atom + 1u; dup = true; break; }
                }
            }
        }
        slot = &h->nodes[h->node_count];
        memset(slot, 0, sizeof(*slot));
        slot->node = info.id;
        slot->instance = inst;
        slot->atom_id = atom;
        slot->type = type;
        slot->interactive = host_is_interactive(type);
        slot->enabled = info.enabled;
        slot->z_order = info.z_order;
        slot->child_order = info.child_order;
        host_copy_key(slot->stable_key, sizeof(slot->stable_key), info.stable_key);
        if (!host_abs_rect(h->manager, info.id, &slot->rect)) {
            slot->rect = info.local_rect;
        }
        if (slot->interactive && slot->enabled && focus_count < UIM_FOCUS_CAPACITY) {
            ids[focus_count] = slot->atom_id;
            rects[focus_count] = slot->rect;
            ++focus_count;
        }
        ++h->node_count;
    }
    (void)uim_focus_set_items(&h->focus, ids, focus_count > 0u ? rects : NULL, focus_count);

    /* Scroll view states: inherit offset across rebuilds by stable_key. */
    for (i = 0u; i < h->node_count && h->scroll_count < UIM_WIDGET_HOST_MAX_SCROLLS; ++i) {
        uim_WidgetHostNode *n = &h->nodes[i];
        uim_WidgetHostScroll *s;
        float content_w, content_h, max_r = n->rect.x, max_b = n->rect.y;
        size_t j;
        if (n->type != uim_COMPONENT_SCROLL_VIEW) continue;
        for (j = 0u; j < h->node_count; ++j) {
            if (j == i) continue;
            if (!host_is_descendant(h->manager, h->nodes[j].node, n->node)) continue;
            if (h->nodes[j].rect.x + h->nodes[j].rect.width > max_r)
                max_r = h->nodes[j].rect.x + h->nodes[j].rect.width;
            if (h->nodes[j].rect.y + h->nodes[j].rect.height > max_b)
                max_b = h->nodes[j].rect.y + h->nodes[j].rect.height;
        }
        content_w = max_r - n->rect.x;
        content_h = max_b - n->rect.y;
        if (content_w < n->rect.width) content_w = n->rect.width;
        if (content_h < n->rect.height) content_h = n->rect.height;
        s = &h->scrolls[h->scroll_count];
        memset(s, 0, sizeof(*s));
        s->node = n->node;
        s->atom_id = n->atom_id;
        host_copy_key(s->stable_key, sizeof(s->stable_key), n->stable_key);
        (void)uim_scroll_init(&s->scroll, n->rect.width, n->rect.height, 40.0f);
        (void)uim_scroll_set_content(&s->scroll, content_w, content_h);
        for (j = 0u; j < saved_count; ++j) {
            if (strcmp(saved[j].key, s->stable_key) == 0) {
                (void)uim_scroll_set_offset(&s->scroll, saved[j].ox, saved[j].oy);
                break;
            }
        }
        ++h->scroll_count;
    }
    return uim_OK;
}

void uim_widget_host_shutdown(uim_WidgetHost *h) {
    if (!h) return;
    h->attached = false;
    h->node_count = 0u;
    h->field_count = 0u;
    h->scroll_count = 0u;
}

static uim_Result host_start_field(uim_WidgetHost *h, uim_WidgetHostNode *n) {
    uim_WidgetHostField *f = NULL;
    size_t i;
    char buf[64];
    const char *src = NULL;
    size_t len = 0u;
    for (i = 0u; i < h->field_count; ++i) {
        if (h->fields[i].atom_id == n->atom_id) { f = &h->fields[i]; break; }
    }
    if (!f) {
        if (h->field_count >= UIM_WIDGET_HOST_MAX_FIELDS) return uim_ERR_FULL;
        f = &h->fields[h->field_count++];
        memset(f, 0, sizeof(*f));
        f->atom_id = n->atom_id;
        if (uim_text_input_init(&f->input, uim_TEXT_INPUT_MAX_BYTES) != uim_OK)
            return uim_ERR_STATE;
    }
    f->node = n->node;
    f->instance = n->instance;
    f->type = n->type;
    if (n->type == uim_COMPONENT_NUMERIC_FIELD) {
        double num = 0.0;
        (void)host_get_num(h->manager, n->instance, uim_PROPERTY_VALUE, &num);
        snprintf(buf, sizeof(buf), "%.6g", num);
        src = buf;
        len = strlen(buf);
    } else {
        if (host_get_str(h->manager, n->instance, uim_PROPERTY_TEXT, &src, &len)) {
            /* borrowed string stays valid until the next property mutation */
        }
    }
    (void)uim_text_input_set_text(&f->input, src ? src : "", src ? len : 0u);
    (void)uim_text_input_focus(&f->input);
    f->editing = true;
    return uim_OK;
}

static uim_Result host_commit_field(uim_WidgetHost *h, uim_WidgetHostField *f, bool commit) {
    if (!f || !f->editing) return uim_OK;
    if (!commit) {
        (void)uim_text_input_cancel(&f->input, NULL);
        f->editing = false;
        return uim_OK;
    }
    if (f->type == uim_COMPONENT_NUMERIC_FIELD) {
        double parsed = 0.0;
        if (uim_text_input_value_as_double(&f->input, &parsed) != uim_OK)
            return uim_ERR_TYPE; /* keep editing, preserve the original value */
        host_set_num(h->manager, f->instance, uim_PROPERTY_VALUE, parsed);
    } else {
        const char *text = NULL;
        size_t bytes = 0u;
        if (uim_text_input_get_text(&f->input, &text, &bytes) == uim_OK) {
            uim_Value val = uim_value_string(text ? text : "", bytes);
            (void)uim_component_instance_set_property(h->manager, f->instance,
                                                      uim_PROPERTY_TEXT, val);
        }
    }
    (void)uim_text_input_submit(&f->input, NULL);
    f->editing = false;
    {
        uim_NodeInfo info;
        if (uim_node_get(h->manager, f->node, &info) == uim_OK && info.action_id != 0u)
            (void)uim_user_action(h->manager, f->node, uim_value_int(1));
    }
    return uim_OK;
}

static void host_commit_active_fields(uim_WidgetHost *h, uint32_t keep_atom) {
    size_t i;
    for (i = 0u; i < h->field_count; ++i) {
        uim_WidgetHostField *f = &h->fields[i];
        if (!f->editing || f->atom_id == keep_atom) continue;
        if (host_commit_field(h, f, true) != uim_OK)
            (void)host_commit_field(h, f, false);
    }
}

static uim_Result host_slider_click(uim_WidgetHost *h, uim_WidgetHostNode *n,
                                    float x, bool begin_drag) {
    double minv = 0.0, maxv = 100.0, val = 0.0, step = 1.0;
    (void)host_get_num(h->manager, n->instance, uim_PROPERTY_MIN, &minv);
    (void)host_get_num(h->manager, n->instance, uim_PROPERTY_MAX, &maxv);
    (void)host_get_num(h->manager, n->instance, uim_PROPERTY_VALUE, &val);
    (void)host_get_num(h->manager, n->instance, uim_PROPERTY_STEP, &step);
    if (uim_slider_init(&h->slider, (float)minv, (float)maxv, (float)val,
                        (float)(step > 0.0 ? step : 0.0)) != uim_OK) {
        /* min > max or non-finite: clamp range defensively */
        if (minv > maxv) { double t = minv; minv = maxv; maxv = t; }
        (void)uim_slider_init(&h->slider, (float)minv, (float)maxv, (float)val, 1.0f);
    }
    if (begin_drag) {
        (void)uim_slider_begin_drag(&h->slider, x, n->rect.x, n->rect.width);
        h->capture_id = n->atom_id;
        h->capture_kind = UIM_HOST_CAPTURE_SLIDER;
        h->capture_node = (size_t)(n - h->nodes);
    } else {
        (void)uim_slider_set_value(&h->slider, (float)val);
        (void)uim_slider_begin_drag(&h->slider, x, n->rect.x, n->rect.width);
        (void)uim_slider_end_drag(&h->slider);
    }
    host_set_num(h->manager, n->instance, uim_PROPERTY_VALUE, (double)h->slider.value);
    return uim_OK;
}

static uim_Result host_stepper_click(uim_WidgetHost *h, uim_WidgetHostNode *n, float x) {
    double minv = 0.0, maxv = 100.0, val = 0.0, step = 1.0;
    int delta;
    (void)host_get_num(h->manager, n->instance, uim_PROPERTY_MIN, &minv);
    (void)host_get_num(h->manager, n->instance, uim_PROPERTY_MAX, &maxv);
    (void)host_get_num(h->manager, n->instance, uim_PROPERTY_VALUE, &val);
    (void)host_get_num(h->manager, n->instance, uim_PROPERTY_STEP, &step);
    if (step <= 0.0) step = 1.0;
    if (minv > maxv) { double t = minv; minv = maxv; maxv = t; }
    if (uim_stepper_init(&h->stepper, minv, maxv, val, step) != uim_OK)
        (void)uim_stepper_init(&h->stepper, minv, maxv, val, 1.0);
    delta = x < n->rect.x + n->rect.width * 0.5f ? -1 : 1;
    (void)uim_stepper_step(&h->stepper, delta);
    host_set_num(h->manager, n->instance, uim_PROPERTY_VALUE, h->stepper.value);
    return uim_OK;
}

static uim_Result host_tabs_click(uim_WidgetHost *h, uim_WidgetHostNode *n, float x) {
    const char *labels = NULL;
    size_t len = 0u, pos, count = 1u, idx;
    double frac;
    if (host_get_str(h->manager, n->instance, uim_PROPERTY_TEXT, &labels, &len) && labels) {
        for (pos = 0u; pos < len; ++pos) if (labels[pos] == '|') ++count;
    }
    frac = n->rect.width > 0.0f ? (double)(x - n->rect.x) / (double)n->rect.width : 0.0;
    if (frac < 0.0) frac = 0.0;
    if (frac >= 1.0) frac = 0.999999;
    idx = (size_t)(frac * (double)count);
    if (idx >= count) idx = count - 1u;
    (void)uim_tabs_init(&h->tabs, count, idx);
    (void)uim_tabs_select(&h->tabs, idx);
    host_set_num(h->manager, n->instance, uim_PROPERTY_VALUE, (double)idx);
    return uim_OK;
}

static uim_Result host_dropdown_click(uim_WidgetHost *h, uim_WidgetHostNode *n) {
    size_t children = 0u, c = 0u;
    uim_NodeInfo child;
    int64_t maxv = 100, cur = 0;
    double val = 0.0;
    size_t count, selected;
    while (uim_node_get_child(h->manager, n->node, c, &child) == uim_OK) { ++children; ++c; }
    if (children > 0u) {
        count = children;
    } else {
        if (!host_get_int(h->manager, n->instance, uim_PROPERTY_MAX, &maxv)) maxv = 100;
        if (maxv < 0) maxv = 0;
        if (maxv > 63) maxv = 63;
        count = (size_t)maxv + 1u;
    }
    if (host_get_num(h->manager, n->instance, uim_PROPERTY_VALUE, &val)) cur = (int64_t)val;
    selected = cur < 0 ? 0u : (size_t)cur;
    if (selected >= count) selected = 0u;
    if (uim_dropdown_init(&h->dropdown, count, selected) != uim_OK) return uim_ERR_STATE;
    (void)uim_dropdown_step(&h->dropdown, 1);
    host_set_num(h->manager, n->instance, uim_PROPERTY_VALUE, (double)h->dropdown.selected);
    return uim_OK;
}

uim_Result uim_widget_host_pointer_move(uim_WidgetHost *h, float x, float y) {
    if (!h || !h->attached || !isfinite(x) || !isfinite(y)) return uim_ERR_ARGUMENT;
    h->hover_x = x;
    h->hover_y = y;
    if (h->capture_kind == UIM_HOST_CAPTURE_SLIDER && h->capture_node < h->node_count) {
        uim_WidgetHostNode *n = &h->nodes[h->capture_node];
        (void)uim_slider_drag_to(&h->slider, x, n->rect.x, n->rect.width);
        host_set_num(h->manager, n->instance, uim_PROPERTY_VALUE, (double)h->slider.value);
        return uim_OK;
    }
    if (h->capture_kind == UIM_HOST_CAPTURE_SCROLLBAR && h->capture_node < h->node_count) {
        uim_WidgetHostNode *n = &h->nodes[h->capture_node];
        int32_t si = -1;
        size_t k;
        for (k = 0u; k < h->scroll_count; ++k) { si = (int32_t)k; break; }
        if (si >= 0) {
            uim_WidgetHostScroll *s = &h->scrolls[si];
            bool horizontal = n->rect.width >= n->rect.height;
            float track = horizontal ? n->rect.width : n->rect.height;
            float delta = horizontal ? (x - h->capture_last_x) : (y - h->capture_last_y);
            (void)uim_scrollbar_drag(&s->scroll,
                                     horizontal ? uim_LAYOUT_ROW : uim_LAYOUT_COLUMN,
                                     track, delta);
        }
        h->capture_last_x = x;
        h->capture_last_y = y;
        return uim_OK;
    }
    {
        int32_t hit = host_hit_node(h, x, y);
        if (hit >= 0) {
            uim_WidgetHostNode *n = &h->nodes[hit];
            const char *tag = NULL;
            size_t tag_len = 0u;
            h->hover_id = n->atom_id;
            if (host_get_str(h->manager, n->instance, uim_PROPERTY_TAG, &tag, &tag_len) &&
                tag && tag_len > 0u) {
                (void)uim_tooltip_set_hover(&h->tooltip, n->atom_id, true);
            } else {
                (void)uim_tooltip_set_hover(&h->tooltip, 0u, false);
            }
        } else {
            h->hover_id = 0u;
            (void)uim_tooltip_set_hover(&h->tooltip, 0u, false);
        }
    }
    return uim_OK;
}

uim_Result uim_widget_host_pointer_down(uim_WidgetHost *h, float x, float y,
                                        char *out_key, size_t cap) {
    int32_t hit;
    uim_WidgetHostNode *n;
    if (!h || !h->attached || !isfinite(x) || !isfinite(y)) return uim_ERR_ARGUMENT;
    hit = host_hit_node(h, x, y);
    if (hit < 0) {
        host_commit_active_fields(h, 0u);
        return uim_ERR_NOT_FOUND;
    }
    n = &h->nodes[hit];
    host_commit_active_fields(h, n->type == uim_COMPONENT_TEXT_INPUT ||
                                     n->type == uim_COMPONENT_NUMERIC_FIELD ? n->atom_id : 0u);
    host_copy_key(out_key, cap, n->stable_key);
    (void)uim_focus_set_current(&h->focus, n->atom_id);
    h->pressed_node = -1;

    switch (n->type) {
        case uim_COMPONENT_BUTTON: {
            bool checked = false;
            (void)checked;
            (void)uim_button_set_hover(&h->button, true);
            (void)uim_button_set_focus(&h->button, true);
            (void)uim_button_pointer_down(&h->button);
            h->pressed_node = hit;
            return uim_OK;
        }
        case uim_COMPONENT_TOGGLE: {
            bool checked = false;
            (void)host_get_bool(h->manager, n->instance, uim_PROPERTY_CHECKED, &checked);
            (void)uim_toggle_set(&h->toggle, checked);
            (void)uim_toggle_pointer_down(&h->toggle);
            h->pressed_node = hit;
            return uim_OK;
        }
        case uim_COMPONENT_SLIDER:
            return host_slider_click(h, n, x, true);
        case uim_COMPONENT_STEPPER:
            return host_stepper_click(h, n, x);
        case uim_COMPONENT_TABS:
            return host_tabs_click(h, n, x);
        case uim_COMPONENT_DROPDOWN:
            return host_dropdown_click(h, n);
        case uim_COMPONENT_SCROLLBAR:
            h->capture_id = n->atom_id;
            h->capture_kind = UIM_HOST_CAPTURE_SCROLLBAR;
            h->capture_node = (size_t)hit;
            h->capture_last_x = x;
            h->capture_last_y = y;
            return uim_OK;
        case uim_COMPONENT_TEXT_INPUT:
        case uim_COMPONENT_NUMERIC_FIELD:
            return host_start_field(h, n);
        default:
            return uim_OK;
    }
}

uim_Result uim_widget_host_pointer_up(uim_WidgetHost *h, float x, float y,
                                      char *out_key, size_t cap) {
    int32_t hit;
    if (!h || !h->attached || !isfinite(x) || !isfinite(y)) return uim_ERR_ARGUMENT;
    hit = host_hit_node(h, x, y);
    if (h->capture_kind == UIM_HOST_CAPTURE_SLIDER) {
        size_t idx = h->capture_node;
        if (idx < h->node_count) {
            uim_WidgetHostNode *n = &h->nodes[idx];
            (void)uim_slider_end_drag(&h->slider);
            host_set_num(h->manager, n->instance, uim_PROPERTY_VALUE, (double)h->slider.value);
            host_copy_key(out_key, cap, n->stable_key);
        }
        h->capture_kind = UIM_HOST_CAPTURE_NONE;
        h->capture_id = 0u;
        return uim_OK;
    }
    if (h->capture_kind == UIM_HOST_CAPTURE_SCROLLBAR) {
        h->capture_kind = UIM_HOST_CAPTURE_NONE;
        h->capture_id = 0u;
        return uim_OK;
    }
    if (h->pressed_node >= 0 && (size_t)h->pressed_node < h->node_count) {
        int32_t pressed = h->pressed_node;
        uim_WidgetHostNode *n = &h->nodes[pressed];
        bool released_inside = (hit == pressed);
        h->pressed_node = -1;
        host_copy_key(out_key, cap, n->stable_key);
        if (n->type == uim_COMPONENT_BUTTON) {
            bool clicked = false;
            (void)uim_button_pointer_up(&h->button, released_inside, &clicked);
            if (clicked) {
                uim_NodeInfo info;
                if (uim_node_get(h->manager, n->node, &info) == uim_OK && info.action_id != 0u)
                    (void)uim_user_action(h->manager, n->node, uim_value_int(1));
            }
        } else if (n->type == uim_COMPONENT_TOGGLE) {
            bool changed = false;
            (void)uim_toggle_pointer_up(&h->toggle, released_inside, &changed);
            if (changed) {
                host_set_bool(h->manager, n->instance, uim_PROPERTY_CHECKED, h->toggle.on);
                uim_NodeInfo info;
                if (uim_node_get(h->manager, n->node, &info) == uim_OK && info.action_id != 0u)
                    (void)uim_user_action(h->manager, n->node, uim_value_int(1));
            }
        }
        return uim_OK;
    }
    if (hit >= 0) {
        host_copy_key(out_key, cap, h->nodes[hit].stable_key);
        return uim_OK;
    }
    return uim_ERR_NOT_FOUND;
}

uim_Result uim_widget_host_click(uim_WidgetHost *h, float x, float y,
                                 char *out_key, size_t cap) {
    uim_Result rc;
    if (!h || !h->attached) return uim_ERR_ARGUMENT;
    rc = uim_widget_host_pointer_down(h, x, y, out_key, cap);
    if (rc != uim_OK) return rc;
    return uim_widget_host_pointer_up(h, x, y, out_key, cap);
}

uim_Result uim_widget_host_wheel(uim_WidgetHost *h, float x, float y, float wheel_y) {
    size_t i;
    if (!h || !h->attached || !isfinite(x) || !isfinite(y) || !isfinite(wheel_y))
        return uim_ERR_ARGUMENT;
    for (i = 0u; i < h->scroll_count; ++i) {
        int32_t ni = host_node_index(h, h->scrolls[i].node);
        if (ni < 0) continue;
        if (!host_point_in(&h->nodes[ni].rect, x, y)) continue;
        (void)uim_scroll_by_wheel(&h->scrolls[i].scroll, wheel_y, 0.0f);
        return uim_OK;
    }
    return uim_ERR_NOT_FOUND;
}

uim_Result uim_widget_host_key(uim_WidgetHost *h, int key, bool shift, bool ctrl,
                               bool repeat, bool *out_consumed) {
    int32_t fi = -1;
    (void)ctrl;
    (void)repeat;
    if (out_consumed) *out_consumed = false;
    if (!h || !h->attached) return uim_ERR_ARGUMENT;

    /* Active text editing owns Esc/Enter/Backspace/Delete/Arrows/Space. */
    for (size_t i = 0u; i < h->field_count; ++i) {
        uim_WidgetHostField *f = &h->fields[i];
        if (!f->editing) continue;
        if (key == UIM_KEY_ESCAPE) {
            (void)host_commit_field(h, f, false);
            if (out_consumed) *out_consumed = true;
            return uim_OK;
        }
        if (key == UIM_KEY_ENTER) {
            uim_Result rc = host_commit_field(h, f, true);
            if (out_consumed) *out_consumed = true;
            return rc;
        }
        if (key == UIM_KEY_SPACE) {
            (void)uim_text_input_insert(&f->input, " ", 1u);
            if (out_consumed) *out_consumed = true;
            return uim_OK;
        }
        if (key == UIM_KEY_BACKSPACE) {
            (void)uim_text_input_backspace(&f->input);
            if (out_consumed) *out_consumed = true;
            return uim_OK;
        }
        if (key == UIM_KEY_DELETE) {
            (void)uim_text_input_delete_forward(&f->input);
            if (out_consumed) *out_consumed = true;
            return uim_OK;
        }
        if (key == UIM_KEY_LEFT) {
            (void)uim_text_input_move_cursor(&f->input, shift ? -1 : -1);
            if (out_consumed) *out_consumed = true;
            return uim_OK;
        }
        if (key == UIM_KEY_RIGHT) {
            (void)uim_text_input_move_cursor(&f->input, 1);
            if (out_consumed) *out_consumed = true;
            return uim_OK;
        }
    }

    if (key == UIM_KEY_ESCAPE) {
        const uim_DialogFrame *top = NULL;
        if (uim_dialog_top(&h->dialogs, &top) == uim_OK) {
            (void)uim_dialog_cancel_top(&h->dialogs);
            (void)uim_dialog_dismiss_closed(&h->dialogs);
            if (out_consumed) *out_consumed = true;
            return uim_OK;
        }
        return uim_ERR_NOT_FOUND;
    }
    if (key == UIM_KEY_TAB) {
        uim_Result rc = uim_focus_next(&h->focus, shift ? -1 : 1);
        if (rc == uim_OK && out_consumed) *out_consumed = true;
        return rc;
    }
    if (key == UIM_KEY_ENTER || key == UIM_KEY_SPACE) {
        fi = host_focus_index(h);
        if (fi < 0) return uim_ERR_NOT_FOUND;
        {
            uim_WidgetHostNode *n = &h->nodes[fi];
            float cx = n->rect.x + n->rect.width * 0.5f;
            float cy = n->rect.y + n->rect.height * 0.5f;
            char keybuf[UIM_WIDGET_HOST_KEY_CAP];
            uim_Result rc = uim_widget_host_click(h, cx, cy, keybuf, sizeof(keybuf));
            if (rc == uim_OK && out_consumed) *out_consumed = true;
            return rc;
        }
    }
    if (key == UIM_KEY_UP || key == UIM_KEY_DOWN || key == UIM_KEY_LEFT || key == UIM_KEY_RIGHT) {
        fi = host_focus_index(h);
        if (fi < 0) return uim_ERR_NOT_FOUND;
        {
            uim_WidgetHostNode *n = &h->nodes[fi];
            int delta = (key == UIM_KEY_UP || key == UIM_KEY_LEFT) ? -1 : 1;
            if (n->type == uim_COMPONENT_SLIDER) {
                double minv = 0.0, maxv = 100.0, val = 0.0, step = 1.0;
                (void)host_get_num(h->manager, n->instance, uim_PROPERTY_MIN, &minv);
                (void)host_get_num(h->manager, n->instance, uim_PROPERTY_MAX, &maxv);
                (void)host_get_num(h->manager, n->instance, uim_PROPERTY_VALUE, &val);
                (void)host_get_num(h->manager, n->instance, uim_PROPERTY_STEP, &step);
                if (step <= 0.0) step = 1.0;
                if (minv > maxv) { double t = minv; minv = maxv; maxv = t; }
                (void)uim_slider_init(&h->slider, (float)minv, (float)maxv, (float)val, (float)step);
                (void)uim_slider_step(&h->slider, delta);
                host_set_num(h->manager, n->instance, uim_PROPERTY_VALUE, (double)h->slider.value);
                if (out_consumed) *out_consumed = true;
                return uim_OK;
            }
            if (n->type == uim_COMPONENT_STEPPER) {
                double minv = 0.0, maxv = 100.0, val = 0.0, step = 1.0;
                (void)host_get_num(h->manager, n->instance, uim_PROPERTY_MIN, &minv);
                (void)host_get_num(h->manager, n->instance, uim_PROPERTY_MAX, &maxv);
                (void)host_get_num(h->manager, n->instance, uim_PROPERTY_VALUE, &val);
                (void)host_get_num(h->manager, n->instance, uim_PROPERTY_STEP, &step);
                if (step <= 0.0) step = 1.0;
                if (minv > maxv) { double t = minv; minv = maxv; maxv = t; }
                if (uim_stepper_init(&h->stepper, minv, maxv, val, step) != uim_OK)
                    (void)uim_stepper_init(&h->stepper, minv, maxv, val, 1.0);
                (void)uim_stepper_step(&h->stepper, delta);
                host_set_num(h->manager, n->instance, uim_PROPERTY_VALUE, h->stepper.value);
                if (out_consumed) *out_consumed = true;
                return uim_OK;
            }
        }
    }
    return uim_OK;
}

uim_Result uim_widget_host_text(uim_WidgetHost *h, const char *utf8) {
    size_t i;
    if (!h || !h->attached || !utf8) return uim_ERR_ARGUMENT;
    for (i = 0u; i < h->field_count; ++i) {
        if (h->fields[i].editing) {
            return uim_text_input_insert(&h->fields[i].input, utf8, strlen(utf8));
        }
    }
    return uim_ERR_STATE;
}

uim_Result uim_widget_host_tick(uim_WidgetHost *h, float dt) {
    size_t i;
    if (!h || !h->attached || !isfinite(dt) || dt < 0.0f) return uim_ERR_ARGUMENT;
    (void)uim_tooltip_tick(&h->tooltip, dt);
    (void)uim_toast_tick(&h->toasts, dt);
    /* Cooldown / radial PROGRESS (VARIANT 2) advances with the host tick. */
    for (i = 0u; i < h->node_count; ++i) {
        uim_WidgetHostNode *n = &h->nodes[i];
        int64_t variant = 0;
        double value = 0.0, minv = 0.0, maxv = 100.0;
        if (n->type != uim_COMPONENT_PROGRESS) continue;
        if (!host_get_int(h->manager, n->instance, uim_PROPERTY_VARIANT, &variant) ||
            variant != 2) continue;
        (void)host_get_num(h->manager, n->instance, uim_PROPERTY_VALUE, &value);
        (void)host_get_num(h->manager, n->instance, uim_PROPERTY_MIN, &minv);
        (void)host_get_num(h->manager, n->instance, uim_PROPERTY_MAX, &maxv);
        value -= (double)dt;
        if (value < minv) value = minv;
        if (value > maxv) value = maxv;
        host_set_num(h->manager, n->instance, uim_PROPERTY_VALUE, value);
    }
    return uim_OK;
}

uim_Result uim_widget_host_scroll_offset(const uim_WidgetHost *h, const char *stable_key,
                                         float *out_x, float *out_y) {
    size_t i;
    if (!h || !stable_key) return uim_ERR_ARGUMENT;
    for (i = 0u; i < h->scroll_count; ++i) {
        if (strcmp(h->scrolls[i].stable_key, stable_key) == 0) {
            if (out_x) *out_x = h->scrolls[i].scroll.offset_x;
            if (out_y) *out_y = h->scrolls[i].scroll.offset_y;
            return uim_OK;
        }
    }
    return uim_ERR_NOT_FOUND;
}

uim_Result uim_widget_host_dialog_open(uim_WidgetHost *h, uint32_t id, bool modal) {
    if (!h || !h->attached || id == 0u) return uim_ERR_ARGUMENT;
    return uim_dialog_open(&h->dialogs, id, modal, uim_focus_current(&h->focus), NULL);
}

uim_Result uim_widget_host_dialog_close(uim_WidgetHost *h, uint32_t id) {
    uim_Result rc;
    if (!h || !h->attached || id == 0u) return uim_ERR_ARGUMENT;
    rc = uim_dialog_resolve(&h->dialogs, id, uim_DIALOG_RESULT_CLOSED);
    (void)uim_dialog_dismiss_closed(&h->dialogs);
    return rc;
}

uim_Result uim_widget_host_toast_push(uim_WidgetHost *h, uint32_t id, float seconds) {
    if (!h || !h->attached) return uim_ERR_ARGUMENT;
    return uim_toast_push(&h->toasts, id, seconds, 0);
}
