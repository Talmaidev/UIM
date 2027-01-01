/* test_widget_host.c — UIM page widget host contract.
 * Exercises document hit ordering, zw/visibility rules, focus ring, atom
 * interactions through properties, scroll/tooltip/dialog/toast wiring. */
#include "uim_component_manager.h"
#include "uim_component_registry.h"
#include "uim_widget_host.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL %d: %s\n", __LINE__, #cond); failures++; } } while (0)

static uim_ComponentInstanceId add_node(UIM_ComponentManager *m, uim_PageId page,
                                        uim_NodeId parent, const char *key,
                                        uint32_t type, uim_Rect rect, int z,
                                        uim_NodeId *out_node) {
    uim_NodeDesc desc;
    uim_NodeId node = uim_NODE_INVALID;
    uim_ComponentInstanceId inst = uim_COMPONENT_INSTANCE_INVALID;
    memset(&desc, 0, sizeof(desc));
    desc.stable_key = key;
    desc.page_id = page;
    desc.parent_id = parent;
    desc.component_id = type;
    desc.local_rect = rect;
    desc.visible = true;
    desc.enabled = true;
    desc.z_order = z;
    CHECK(uim_node_create(m, &desc, &node) == uim_OK);
    CHECK(uim_component_instance_attach(m, node, type, 1u, &inst) == uim_OK);
    if (out_node) *out_node = node;
    return inst;
}

static bool num_of(UIM_ComponentManager *m, uim_ComponentInstanceId inst,
                   uim_PropertyId prop, double *out) {
    uim_Value v;
    if (uim_component_instance_get_property(m, inst, prop, &v) != uim_OK) return false;
    if (v.type == uim_VALUE_FLOAT64) { *out = v.as.real; return true; }
    if (v.type == uim_VALUE_INT64) { *out = (double)v.as.integer; return true; }
    return false;
}

static bool bool_of(UIM_ComponentManager *m, uim_ComponentInstanceId inst,
                    uim_PropertyId prop, bool *out) {
    uim_Value v;
    if (uim_component_instance_get_property(m, inst, prop, &v) != uim_OK) return false;
    if (v.type != uim_VALUE_BOOL) return false;
    *out = v.as.boolean;
    return true;
}

static bool str_of(UIM_ComponentManager *m, uim_ComponentInstanceId inst,
                   uim_PropertyId prop, char *out, size_t cap) {
    uim_Value v;
    if (uim_component_instance_get_property(m, inst, prop, &v) != uim_OK) return false;
    if (v.type != uim_VALUE_STRING || !v.as.string.data) return false;
    snprintf(out, cap, "%.*s", (int)v.as.string.size, v.as.string.data);
    return true;
}

int main(void) {
    UIM_ComponentManager *m = NULL;
    UIM_ComponentManagerConfig cfg;
    uim_PageId page = uim_PAGE_INVALID;
    uim_NodeId root = uim_NODE_INVALID;
    uim_WidgetHost h;
    char key[96];
    uim_ComponentInstanceId i_btn_hi, i_btn_lo, i_btn_dis, i_btn_inv, i_btn_act;
    uim_ComponentInstanceId i_toggle, i_slider, i_stepper, i_tabs, i_dropdown;
    uim_ComponentInstanceId i_text, i_num, i_tip, i_scroll, i_scroll_child, i_bar;
    uim_ComponentInstanceId i_dialog, i_dialog_btn, i_outside;
    uim_NodeId n_root, n_hi, n_lo, n_dis, n_inv, n_act, n_toggle, n_slider, n_stepper;
    uim_NodeId n_tabs, n_dropdown, n_text, n_num, n_tip, n_scroll, n_scroll_child;
    uim_NodeId n_bar, n_dialog, n_dialog_btn, n_outside;
    uim_Value v;
    double d;
    bool b, consumed;

    setvbuf(stdout, NULL, _IONBF, 0);
    printf("widget host test start\n");
    memset(&cfg, 0, sizeof(cfg));
    cfg.initial_node_capacity = 128u;
    cfg.initial_page_capacity = 8u;
    CHECK(uim_component_manager_create(&cfg, &m) == uim_OK);
    if (!m) return 1;
    CHECK(uim_page_create(m, "main", &page) == uim_OK);
    i_btn_hi = add_node(m, page, uim_NODE_INVALID, "root", uim_COMPONENT_PANEL,
                        (uim_Rect){0.0f, 0.0f, 640.0f, 600.0f}, 0, &n_root);
    (void)i_btn_hi;
    root = n_root;

    i_btn_hi = add_node(m, page, n_root, "btn.hi", uim_COMPONENT_BUTTON,
                        (uim_Rect){10.0f, 10.0f, 80.0f, 30.0f}, 5, &n_hi);
    (void)n_hi;
    CHECK(uim_component_instance_set_property(m, i_btn_hi, uim_PROPERTY_TEXT,
          uim_value_string("Hi", 2u)) == uim_OK);
    CHECK(uim_node_set_action_id(m, n_hi, 7u) == uim_OK);
    i_btn_lo = add_node(m, page, n_root, "btn.lo", uim_COMPONENT_BUTTON,
                        (uim_Rect){10.0f, 10.0f, 80.0f, 30.0f}, 1, &n_lo);
    (void)n_lo;
    i_btn_dis = add_node(m, page, n_root, "btn.disabled", uim_COMPONENT_BUTTON,
                         (uim_Rect){110.0f, 10.0f, 60.0f, 30.0f}, 1, &n_dis);
    (void)i_btn_dis;
    CHECK(uim_node_set_enabled(m, n_dis, false) == uim_OK);
    i_btn_inv = add_node(m, page, n_root, "btn.invisible", uim_COMPONENT_BUTTON,
                         (uim_Rect){180.0f, 10.0f, 60.0f, 30.0f}, 1, &n_inv);
    (void)i_btn_inv;
    CHECK(uim_node_set_visible(m, n_inv, false) == uim_OK);
    i_btn_act = add_node(m, page, n_root, "btn.act", uim_COMPONENT_BUTTON,
                         (uim_Rect){10.0f, 50.0f, 80.0f, 30.0f}, 1, &n_act);
    (void)n_act;
    CHECK(uim_node_set_action_id(m, n_act, 9u) == uim_OK);
    i_toggle = add_node(m, page, n_root, "toggle", uim_COMPONENT_TOGGLE,
                        (uim_Rect){10.0f, 90.0f, 80.0f, 30.0f}, 1, &n_toggle);
    (void)n_toggle;
    CHECK(uim_component_instance_set_property(m, i_toggle, uim_PROPERTY_CHECKED,
          uim_value_bool(false)) == uim_OK);
    i_slider = add_node(m, page, n_root, "slider", uim_COMPONENT_SLIDER,
                        (uim_Rect){10.0f, 130.0f, 200.0f, 24.0f}, 1, &n_slider);
    (void)n_slider;
    CHECK(uim_component_instance_set_property(m, i_slider, uim_PROPERTY_MIN, uim_value_float(0.0)) == uim_OK);
    CHECK(uim_component_instance_set_property(m, i_slider, uim_PROPERTY_MAX, uim_value_float(100.0)) == uim_OK);
    CHECK(uim_component_instance_set_property(m, i_slider, uim_PROPERTY_VALUE, uim_value_float(0.0)) == uim_OK);
    CHECK(uim_component_instance_set_property(m, i_slider, uim_PROPERTY_STEP, uim_value_float(1.0)) == uim_OK);
    i_stepper = add_node(m, page, n_root, "stepper", uim_COMPONENT_STEPPER,
                         (uim_Rect){230.0f, 130.0f, 100.0f, 24.0f}, 1, &n_stepper);
    (void)n_stepper;
    CHECK(uim_component_instance_set_property(m, i_stepper, uim_PROPERTY_MIN, uim_value_float(0.0)) == uim_OK);
    CHECK(uim_component_instance_set_property(m, i_stepper, uim_PROPERTY_MAX, uim_value_float(10.0)) == uim_OK);
    CHECK(uim_component_instance_set_property(m, i_stepper, uim_PROPERTY_VALUE, uim_value_float(5.0)) == uim_OK);
    CHECK(uim_component_instance_set_property(m, i_stepper, uim_PROPERTY_STEP, uim_value_float(1.0)) == uim_OK);
    i_tabs = add_node(m, page, n_root, "tabs", uim_COMPONENT_TABS,
                      (uim_Rect){10.0f, 170.0f, 300.0f, 24.0f}, 1, &n_tabs);
    (void)n_tabs;
    CHECK(uim_component_instance_set_property(m, i_tabs, uim_PROPERTY_TEXT,
          uim_value_string("A|B|C", 5u)) == uim_OK);
    CHECK(uim_component_instance_set_property(m, i_tabs, uim_PROPERTY_VALUE, uim_value_float(0.0)) == uim_OK);
    i_dropdown = add_node(m, page, n_root, "dropdown", uim_COMPONENT_DROPDOWN,
                          (uim_Rect){10.0f, 210.0f, 120.0f, 24.0f}, 1, &n_dropdown);
    (void)n_dropdown;
    CHECK(uim_component_instance_set_property(m, i_dropdown, uim_PROPERTY_MAX, uim_value_int(2)) == uim_OK);
    CHECK(uim_component_instance_set_property(m, i_dropdown, uim_PROPERTY_VALUE, uim_value_float(0.0)) == uim_OK);
    i_text = add_node(m, page, n_root, "text", uim_COMPONENT_TEXT_INPUT,
                      (uim_Rect){10.0f, 250.0f, 200.0f, 24.0f}, 1, &n_text);
    (void)n_text;
    CHECK(uim_component_instance_set_property(m, i_text, uim_PROPERTY_TEXT,
          uim_value_string("hi", 2u)) == uim_OK);
    i_num = add_node(m, page, n_root, "numeric", uim_COMPONENT_NUMERIC_FIELD,
                     (uim_Rect){10.0f, 290.0f, 200.0f, 24.0f}, 1, &n_num);
    (void)n_num;
    CHECK(uim_component_instance_set_property(m, i_num, uim_PROPERTY_VALUE, uim_value_float(42.0)) == uim_OK);
    i_tip = add_node(m, page, n_root, "tip.btn", uim_COMPONENT_BUTTON,
                     (uim_Rect){10.0f, 330.0f, 80.0f, 30.0f}, 1, &n_tip);
    (void)n_tip;
    CHECK(uim_component_instance_set_property(m, i_tip, uim_PROPERTY_TAG,
          uim_value_string("tip.a", 5u)) == uim_OK);
    i_scroll = add_node(m, page, n_root, "scroll.view", uim_COMPONENT_SCROLL_VIEW,
                        (uim_Rect){350.0f, 10.0f, 200.0f, 150.0f}, 1, &n_scroll);
    (void)i_scroll;
    i_scroll_child = add_node(m, page, n_scroll, "scroll.child", uim_COMPONENT_PANEL,
                              (uim_Rect){0.0f, 0.0f, 200.0f, 400.0f}, 2, &n_scroll_child);
    (void)i_scroll_child; (void)n_scroll_child;
    i_bar = add_node(m, page, n_root, "scroll.bar", uim_COMPONENT_SCROLLBAR,
                     (uim_Rect){555.0f, 10.0f, 12.0f, 150.0f}, 2, &n_bar);
    (void)i_bar;
    CHECK(uim_component_instance_set_property(m, i_bar, uim_PROPERTY_VARIANT, uim_value_int(0)) == uim_OK);
    i_dialog = add_node(m, page, n_root, "dialog", uim_COMPONENT_DIALOG,
                        (uim_Rect){350.0f, 250.0f, 200.0f, 150.0f}, 1, &n_dialog);
    (void)i_dialog;
    i_dialog_btn = add_node(m, page, n_dialog, "dialog.ok", uim_COMPONENT_BUTTON,
                            (uim_Rect){10.0f, 10.0f, 80.0f, 30.0f}, 2, &n_dialog_btn);
    (void)i_dialog_btn; (void)n_dialog_btn;
    i_outside = add_node(m, page, n_root, "btn.outside", uim_COMPONENT_BUTTON,
                         (uim_Rect){350.0f, 450.0f, 80.0f, 30.0f}, 2, &n_outside);
    (void)i_outside; (void)n_outside;

    CHECK(uim_widget_host_init(&h, m, page) == uim_OK);

    /* Overlap resolves by z_order: btn.hi (z=5) beats btn.lo (z=1). */
    CHECK(uim_widget_host_click(&h, 50.0f, 25.0f, key, sizeof(key)) == uim_OK);
    CHECK(strcmp(key, "btn.hi") == 0);
    {
        uim_Event ev;
        CHECK(uim_event_poll(m, &ev) == uim_OK && ev.type == uim_EVENT_ACTION);
        CHECK(ev.action_id == 7u);
        uim_event_dispose(&ev);
    }
    /* Disabled and invisible nodes are not hit. */
    CHECK(uim_widget_host_click(&h, 140.0f, 25.0f, key, sizeof(key)) == uim_ERR_NOT_FOUND);
    CHECK(uim_widget_host_click(&h, 210.0f, 25.0f, key, sizeof(key)) == uim_ERR_NOT_FOUND);

    /* Action button pushes a user action event. */
    CHECK(uim_widget_host_click(&h, 45.0f, 65.0f, key, sizeof(key)) == uim_OK);
    CHECK(strcmp(key, "btn.act") == 0);
    {
        uim_Event ev;
        CHECK(uim_event_poll(m, &ev) == uim_OK && ev.type == uim_EVENT_ACTION);
        CHECK(ev.action_id == 9u);
        uim_event_dispose(&ev);
    }

    /* Toggle flips CHECKED on release inside. */
    CHECK(uim_widget_host_click(&h, 50.0f, 105.0f, key, sizeof(key)) == uim_OK);
    CHECK(strcmp(key, "toggle") == 0);
    CHECK(bool_of(m, i_toggle, uim_PROPERTY_CHECKED, &b) && b == true);

    /* Slider: press maps fraction, move drags, release commits. */
    CHECK(uim_widget_host_pointer_down(&h, 160.0f, 142.0f, key, sizeof(key)) == uim_OK);
    CHECK(num_of(m, i_slider, uim_PROPERTY_VALUE, &d) && fabs(d - 75.0) < 0.01);
    CHECK(uim_widget_host_pointer_move(&h, 110.0f, 142.0f) == uim_OK);
    CHECK(num_of(m, i_slider, uim_PROPERTY_VALUE, &d) && fabs(d - 50.0) < 0.01);
    CHECK(uim_widget_host_pointer_up(&h, 110.0f, 142.0f, key, sizeof(key)) == uim_OK);

    /* Stepper halves; Tabs labels; Dropdown range. */
    CHECK(uim_widget_host_click(&h, 240.0f, 142.0f, key, sizeof(key)) == uim_OK);
    CHECK(num_of(m, i_stepper, uim_PROPERTY_VALUE, &d) && fabs(d - 4.0) < 0.001);
    CHECK(uim_widget_host_click(&h, 320.0f, 142.0f, key, sizeof(key)) == uim_OK);
    CHECK(num_of(m, i_stepper, uim_PROPERTY_VALUE, &d) && fabs(d - 5.0) < 0.001);
    CHECK(uim_widget_host_click(&h, 260.0f, 182.0f, key, sizeof(key)) == uim_OK);
    CHECK(strcmp(key, "tabs") == 0);
    CHECK(num_of(m, i_tabs, uim_PROPERTY_VALUE, &d) && d == 2.0);
    CHECK(uim_widget_host_click(&h, 20.0f, 222.0f, key, sizeof(key)) == uim_OK);
    CHECK(num_of(m, i_dropdown, uim_PROPERTY_VALUE, &d) && d == 1.0);

    /* Text input: focus, clear, type, Enter commits. */
    CHECK(uim_widget_host_click(&h, 60.0f, 262.0f, key, sizeof(key)) == uim_OK);
    CHECK(strcmp(key, "text") == 0);
    CHECK(uim_widget_host_key(&h, UIM_KEY_BACKSPACE, false, false, false, &consumed) == uim_OK && consumed);
    CHECK(uim_widget_host_key(&h, UIM_KEY_BACKSPACE, false, false, false, &consumed) == uim_OK && consumed);
    CHECK(uim_widget_host_text(&h, "abc") == uim_OK);
    CHECK(uim_widget_host_key(&h, UIM_KEY_ENTER, false, false, false, &consumed) == uim_OK && consumed);
    {
        char textbuf[64];
        CHECK(str_of(m, i_text, uim_PROPERTY_TEXT, textbuf, sizeof(textbuf)) && strcmp(textbuf, "abc") == 0);
    }

    /* Numeric field: invalid input is rejected and original value kept. */
    CHECK(uim_widget_host_click(&h, 60.0f, 302.0f, key, sizeof(key)) == uim_OK);
    CHECK(strcmp(key, "numeric") == 0);
    CHECK(uim_widget_host_key(&h, UIM_KEY_BACKSPACE, false, false, false, &consumed) == uim_OK);
    CHECK(uim_widget_host_key(&h, UIM_KEY_BACKSPACE, false, false, false, &consumed) == uim_OK);
    CHECK(uim_widget_host_text(&h, "abc") == uim_OK);
    CHECK(uim_widget_host_key(&h, UIM_KEY_ENTER, false, false, false, &consumed) == uim_ERR_TYPE);
    CHECK(consumed);
    CHECK(num_of(m, i_num, uim_PROPERTY_VALUE, &d) && fabs(d - 42.0) < 0.001);
    /* Esc cancels the edit; reopen and commit a valid value. */
    CHECK(uim_widget_host_key(&h, UIM_KEY_ESCAPE, false, false, false, &consumed) == uim_OK && consumed);
    CHECK(uim_widget_host_click(&h, 60.0f, 302.0f, key, sizeof(key)) == uim_OK);
    CHECK(uim_widget_host_key(&h, UIM_KEY_BACKSPACE, false, false, false, &consumed) == uim_OK);
    CHECK(uim_widget_host_key(&h, UIM_KEY_BACKSPACE, false, false, false, &consumed) == uim_OK);
    CHECK(uim_widget_host_text(&h, "7.5") == uim_OK);
    CHECK(uim_widget_host_key(&h, UIM_KEY_ENTER, false, false, false, &consumed) == uim_OK);
    CHECK(num_of(m, i_num, uim_PROPERTY_VALUE, &d) && fabs(d - 7.5) < 0.001);

    /* Focus ring: Tab moves between interactive widgets and wraps. */
    CHECK(h.focus.count > 0u);
    CHECK(uim_widget_host_key(&h, UIM_KEY_TAB, false, false, false, &consumed) == uim_OK && consumed);
    {
        uint32_t first = uim_focus_current(&h.focus);
        size_t n = h.focus.count, i;
        for (i = 0u; i < n; ++i)
            CHECK(uim_widget_host_key(&h, UIM_KEY_TAB, false, false, false, &consumed) == uim_OK);
        CHECK(uim_focus_current(&h.focus) == first);
    }

    /* Tooltip: hovering a node with TAG shows after 0.5s; leaving hides. */
    CHECK(uim_widget_host_pointer_move(&h, 45.0f, 345.0f) == uim_OK);
    CHECK(uim_widget_host_tick(&h, 0.49f) == uim_OK);
    CHECK(!h.tooltip.visible);
    CHECK(uim_widget_host_tick(&h, 0.02f) == uim_OK);
    CHECK(h.tooltip.visible);
    CHECK(uim_widget_host_pointer_move(&h, 5.0f, 590.0f) == uim_OK);
    CHECK(!h.tooltip.visible);

    /* Wheel scrolls the scroll view; rebuild preserves the offset. */
    CHECK(uim_widget_host_wheel(&h, 400.0f, 50.0f, 1.0f) == uim_OK);
    {
        float ox = 0.0f, oy = 0.0f;
        CHECK(uim_widget_host_scroll_offset(&h, "scroll.view", &ox, &oy) == uim_OK);
        CHECK(fabs(oy - 40.0f) < 0.01f);
    }
    /* Scrollbar drag moves the offset further. */
    CHECK(uim_widget_host_pointer_down(&h, 561.0f, 80.0f, key, sizeof(key)) == uim_OK);
    CHECK(uim_widget_host_pointer_move(&h, 561.0f, 90.0f) == uim_OK);
    CHECK(uim_widget_host_pointer_up(&h, 561.0f, 90.0f, key, sizeof(key)) == uim_OK);
    {
        float ox = 0.0f, oy = 0.0f;
        CHECK(uim_widget_host_scroll_offset(&h, "scroll.view", &ox, &oy) == uim_OK);
        CHECK(oy > 40.0f);
        CHECK(uim_widget_host_rebuild(&h) == uim_OK);
        CHECK(uim_widget_host_scroll_offset(&h, "scroll.view", &ox, &oy) == uim_OK);
        CHECK(oy > 40.0f);
    }

    /* Modal dialog blocks outside hits, allows inside subtree, Esc cancels. */
    {
        int32_t di = -1;
        size_t i;
        for (i = 0u; i < h.node_count; ++i)
            if (strcmp(h.nodes[i].stable_key, "dialog") == 0) { di = (int32_t)i; break; }
        CHECK(di >= 0);
        CHECK(uim_widget_host_dialog_open(&h, h.nodes[di].atom_id, true) == uim_OK);
        CHECK(uim_widget_host_click(&h, 390.0f, 465.0f, key, sizeof(key)) == uim_ERR_NOT_FOUND);
        CHECK(uim_widget_host_click(&h, 390.0f, 270.0f, key, sizeof(key)) == uim_OK);
        CHECK(strcmp(key, "dialog.ok") == 0);
        CHECK(uim_widget_host_key(&h, UIM_KEY_ESCAPE, false, false, false, &consumed) == uim_OK && consumed);
        CHECK(uim_widget_host_click(&h, 390.0f, 465.0f, key, sizeof(key)) == uim_OK);
        CHECK(strcmp(key, "btn.outside") == 0);
    }

    /* Toast queue wired to the host. */
    CHECK(uim_widget_host_toast_push(&h, 11u, 1.0f) == uim_OK);
    CHECK(h.toasts.count == 1u);
    CHECK(uim_widget_host_tick(&h, 1.1f) == uim_OK);
    CHECK(h.toasts.count == 0u);

    uim_widget_host_shutdown(&h);
    uim_component_manager_destroy(m);
    if (failures == 0) {
        printf("OK: widget host (hit/z, atoms, focus, scroll, tooltip, dialog, toast)\n");
        return 0;
    }
    printf("widget_host: %d check(s) failed\n", failures);
    return 1;
}
