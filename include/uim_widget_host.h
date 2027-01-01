#ifndef UIM_WIDGET_HOST_H
#define UIM_WIDGET_HOST_H
/* uim_widget_host.h — page-level interaction host for UIM documents.
 *
 * Consumes the UIM document/component model and the header-only atoms
 * (button/toggle/slider/stepper/tabs/dropdown/text_input/scroll/focus/
 * tooltip/dialog/toast). Zero engine/GL dependency, no heap allocation:
 * the host is a caller-owned value (stack or static storage). Pointer
 * coordinates are logical document coordinates (same space as node rects).
 */
#include "uim_component_manager.h"
#include "uim_button.h"
#include "uim_dialog.h"
#include "uim_dropdown.h"
#include "uim_focus.h"
#include "uim_scroll.h"
#include "uim_slider.h"
#include "uim_stepper.h"
#include "uim_tabs.h"
#include "uim_text_input.h"
#include "uim_toast.h"
#include "uim_toggle.h"
#include "uim_tooltip.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UIM_WIDGET_HOST_MAX_NODES 64u
#define UIM_WIDGET_HOST_MAX_FIELDS 16u
#define UIM_WIDGET_HOST_MAX_SCROLLS 32u
#define UIM_WIDGET_HOST_KEY_CAP 64u

typedef struct uim_WidgetHostNode {
    uim_NodeId node;
    uim_ComponentInstanceId instance;
    uint32_t atom_id;
    uim_Rect rect;          /* absolute document rect */
    uint32_t type;          /* uim_COMPONENT_* */
    bool interactive;
    bool enabled;
    int32_t z_order;
    uint32_t child_order;
    char stable_key[UIM_WIDGET_HOST_KEY_CAP];
} uim_WidgetHostNode;

typedef struct uim_WidgetHostField {
    uint32_t atom_id;
    uim_NodeId node;
    uim_ComponentInstanceId instance;
    uim_ComponentTypeId type;
    uim_TextInput input;
    bool editing;
} uim_WidgetHostField;

typedef struct uim_WidgetHostScroll {
    uim_NodeId node;
    uint32_t atom_id;
    uim_ScrollState scroll;
    char stable_key[UIM_WIDGET_HOST_KEY_CAP];
} uim_WidgetHostScroll;

typedef enum uim_WidgetKey {
    UIM_KEY_BACKSPACE = 8,
    UIM_KEY_TAB = 9,
    UIM_KEY_ENTER = 13,
    UIM_KEY_ESCAPE = 27,
    UIM_KEY_SPACE = 32,
    UIM_KEY_LEFT = 37,
    UIM_KEY_UP = 38,
    UIM_KEY_RIGHT = 39,
    UIM_KEY_DOWN = 40,
    UIM_KEY_DELETE = 46
} uim_WidgetKey;

typedef struct uim_WidgetHost {
    UIM_ComponentManager *manager;   /* borrowed */
    uim_PageId page;
    bool attached;

    uim_WidgetHostNode nodes[UIM_WIDGET_HOST_MAX_NODES];
    size_t node_count;
    uim_FocusRing focus;
    uim_Button button;
    uim_Toggle toggle;
    uim_Slider slider;
    uim_Stepper stepper;
    uim_Tabs tabs;
    uim_Dropdown dropdown;
    uim_WidgetHostField fields[UIM_WIDGET_HOST_MAX_FIELDS];
    size_t field_count;
    uim_WidgetHostScroll scrolls[UIM_WIDGET_HOST_MAX_SCROLLS];
    size_t scroll_count;

    uint32_t capture_id;
    int capture_kind;                /* 0 none, 1 slider, 2 scrollbar */
    size_t capture_node;
    int pressed_node;                /* index or -1 */
    float capture_last_x;
    float capture_last_y;
    uint32_t hover_id;
    float hover_x;
    float hover_y;

    uim_Tooltip tooltip;
    uim_DialogStack dialogs;
    uim_ToastQueue toasts;
} uim_WidgetHost;

uim_Result uim_widget_host_init(uim_WidgetHost *h, UIM_ComponentManager *manager,
                                uim_PageId page);
uim_Result uim_widget_host_rebuild(uim_WidgetHost *h);
void       uim_widget_host_shutdown(uim_WidgetHost *h);
uim_Result uim_widget_host_pointer_move(uim_WidgetHost *h, float x, float y);
uim_Result uim_widget_host_pointer_down(uim_WidgetHost *h, float x, float y,
                                        char *out_key, size_t cap);
uim_Result uim_widget_host_pointer_up(uim_WidgetHost *h, float x, float y,
                                      char *out_key, size_t cap);
uim_Result uim_widget_host_click(uim_WidgetHost *h, float x, float y,
                                 char *out_key, size_t cap);
uim_Result uim_widget_host_wheel(uim_WidgetHost *h, float x, float y, float wheel_y);
uim_Result uim_widget_host_key(uim_WidgetHost *h, int key, bool shift, bool ctrl,
                               bool repeat, bool *out_consumed);
uim_Result uim_widget_host_text(uim_WidgetHost *h, const char *utf8);
uim_Result uim_widget_host_tick(uim_WidgetHost *h, float dt);
uim_Result uim_widget_host_scroll_offset(const uim_WidgetHost *h, const char *stable_key,
                                         float *out_x, float *out_y);
uim_Result uim_widget_host_dialog_open(uim_WidgetHost *h, uint32_t id, bool modal);
uim_Result uim_widget_host_dialog_close(uim_WidgetHost *h, uint32_t id);
uim_Result uim_widget_host_toast_push(uim_WidgetHost *h, uint32_t id, float seconds);

#ifdef __cplusplus
}
#endif
#endif /* UIM_WIDGET_HOST_H */
