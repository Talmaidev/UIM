#ifndef UIM_COMPOSITES_H
#define UIM_COMPOSITES_H
/* uim_composites.h — reusable composite state built only from existing atoms
 * No globals/static widget state: each page/session owns
 * its own instances and binds them to nodes/commands through its host.
 *
 * Composition rule: this header does not fork atom semantics. Tabs
 * delegate to uim_Tabs, progress/cooldown to uim_Progress, dialogs to
 * uim_DialogStack, toasts to uim_ToastQueue, tooltips to uim_Tooltip, focus to
 * uim_FocusRing.
 */
#include "uim_button.h"
#include "uim_dialog.h"
#include "uim_focus.h"
#include "uim_progress.h"
#include "uim_tabs.h"
#include "uim_theme.h"
#include "uim_toast.h"
#include "uim_tooltip.h"
#include "uim_types.h"
#include "uim_virtual_grid.h"

#include <math.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---------- Unified visual state ---------- */
typedef enum uim_WidgetVisualState {
    uim_WIDGET_NORMAL = 0,
    uim_WIDGET_HOVER,
    uim_WIDGET_PRESSED,
    uim_WIDGET_DISABLED,
    uim_WIDGET_SELECTED,
    uim_WIDGET_FOCUS,
    uim_WIDGET_COOLDOWN,
    uim_WIDGET_LOCKED
} uim_WidgetVisualState;

typedef struct uim_WidgetStateInput {
    bool hovered;
    bool pressed;
    bool disabled;
    bool selected;
    bool focused;
    bool cooldown;
    bool locked;
} uim_WidgetStateInput;

static inline uim_WidgetVisualState uim_widget_visual_state(const uim_WidgetStateInput *in) {
    if (!in) return uim_WIDGET_DISABLED;
    if (in->disabled) return uim_WIDGET_DISABLED;
    if (in->locked) return uim_WIDGET_LOCKED;
    if (in->cooldown) return uim_WIDGET_COOLDOWN;
    if (in->pressed) return uim_WIDGET_PRESSED;
    if (in->selected) return uim_WIDGET_SELECTED;
    if (in->hovered) return uim_WIDGET_HOVER;
    if (in->focused) return uim_WIDGET_FOCUS;
    return uim_WIDGET_NORMAL;
}

/* Map state to the semantic theme role used for a control fill. */
static inline uim_ThemeColor uim_widget_fill_role(uim_WidgetVisualState state) {
    switch (state) {
    case uim_WIDGET_HOVER:    return uim_THEME_HOVER;
    case uim_WIDGET_PRESSED:  return uim_THEME_SELECTED;
    case uim_WIDGET_SELECTED: return uim_THEME_SELECTED;
    case uim_WIDGET_DISABLED: return uim_THEME_SURFACE_SUNKEN;
    case uim_WIDGET_COOLDOWN: return uim_THEME_SURFACE_SUNKEN;
    case uim_WIDGET_LOCKED:   return uim_THEME_SURFACE_SUNKEN;
    case uim_WIDGET_FOCUS:    return uim_THEME_HOVER;
    case uim_WIDGET_NORMAL:
    default:                  return uim_THEME_SURFACE_ELEVATED;
    }
}

/* ---------- Segmented control / tab strip (wraps uim_Tabs) ---------- */
static inline uim_Result uim_segmented_init(uim_Tabs *tabs, size_t count, size_t active) {
    return uim_tabs_init(tabs, count, active);
}

static inline uim_Result uim_segmented_click(uim_Tabs *tabs, const uim_Rect *tab_rects,
                                             size_t rect_count, float x, float y,
                                             size_t *out_changed, bool *out_value) {
    size_t hit = 0u, before;
    uim_Result rc;
    if (!tabs || !out_changed || !out_value) return uim_ERR_ARGUMENT;
    before = tabs->active;
    rc = uim_tabs_hit(tabs, tab_rects, rect_count, x, y, &hit);
    if (rc != uim_OK) { *out_changed = 0u; *out_value = false; return rc; }
    rc = uim_tabs_select(tabs, hit);
    *out_changed = tabs->active != before ? 1u : 0u;
    *out_value = *out_changed != 0u;
    return rc;
}

/* ---------- Cooldown / radial timer (wraps uim_Progress) ---------- */
typedef struct uim_Cooldown {
    uim_Progress progress;
    float total;
    float remaining;
    bool active;
} uim_Cooldown;

static inline uim_Result uim_cooldown_init(uim_Cooldown *c, float total_seconds) {
    if (!c || !isfinite(total_seconds) || total_seconds <= 0.0f) return uim_ERR_ARGUMENT;
    if (uim_progress_init(&c->progress, 0.0f, total_seconds) != uim_OK)
        return uim_ERR_ARGUMENT;
    c->total = total_seconds;
    c->remaining = 0.0f;
    c->active = false;
    return uim_OK;
}

static inline uim_Result uim_cooldown_start(uim_Cooldown *c, float seconds) {
    if (!c || !isfinite(seconds) || seconds < 0.0f) return uim_ERR_ARGUMENT;
    if (seconds > c->total) {
        c->total = seconds;
        (void)uim_progress_set_range(&c->progress, 0.0f, c->total);
    }
    c->remaining = seconds;
    c->active = seconds > 0.0f;
    (void)uim_progress_set_value(&c->progress, seconds);
    return uim_OK;
}

/* Remaining fraction in [0,1]; ready when !active. */
static inline float uim_cooldown_fraction(const uim_Cooldown *c) {
    float f;
    if (!c || c->total <= 0.0f) return 0.0f;
    f = c->remaining / c->total;
    if (f < 0.0f) f = 0.0f;
    if (f > 1.0f) f = 1.0f;
    return f;
}

static inline bool uim_cooldown_ready(const uim_Cooldown *c) {
    return !c || !c->active || c->remaining <= 0.0f;
}

static inline uim_Result uim_cooldown_advance(uim_Cooldown *c, float dt) {
    if (!c || !isfinite(dt) || dt < 0.0f) return uim_ERR_ARGUMENT;
    if (!c->active) return uim_OK;
    c->remaining -= dt;
    if (c->remaining <= 0.0f) {
        c->remaining = 0.0f;
        c->active = false;
    }
    (void)uim_progress_set_value(&c->progress, c->remaining);
    return uim_OK;
}

/* ---------- Linear / radial progress (wraps uim_Progress) ---------- */
typedef struct uim_BarProgress {
    uim_Progress progress;
    bool radial;
} uim_BarProgress;

static inline uim_Result uim_bar_progress_init(uim_BarProgress *b, float min_value,
                                               float max_value, bool radial) {
    if (!b) return uim_ERR_ARGUMENT;
    if (uim_progress_init(&b->progress, min_value, max_value) != uim_OK)
        return uim_ERR_ARGUMENT;
    b->radial = radial;
    return uim_OK;
}

/* ---------- Confirm/modal host (wraps uim_DialogStack) ---------- */
typedef struct uim_ConfirmHost {
    uim_DialogStack stack;
    uint32_t dialog_id;
    uim_Button confirm_button;
    uim_Button cancel_button;
    bool modal;
    bool has_result;
    uim_DialogResult result;
} uim_ConfirmHost;

static inline uim_Result uim_confirm_init(uim_ConfirmHost *h) {
    if (!h) return uim_ERR_ARGUMENT;
    if (uim_dialog_init(&h->stack) != uim_OK) return uim_ERR_ARGUMENT;
    (void)uim_button_init(&h->confirm_button, 0.4f, 0.1f);
    (void)uim_button_init(&h->cancel_button, 0.4f, 0.1f);
    h->dialog_id = 0u;
    h->modal = true;
    h->has_result = false;
    h->result = uim_DIALOG_RESULT_NONE;
    return uim_OK;
}

static inline uim_Result uim_confirm_open(uim_ConfirmHost *h, uint32_t id, bool modal,
                                          uint32_t focus_owner) {
    uim_Result rc;
    if (!h || id == 0u) return uim_ERR_ARGUMENT;
    rc = uim_dialog_open(&h->stack, id, modal, focus_owner, NULL);
    if (rc != uim_OK) return rc;
    h->dialog_id = id;
    h->modal = modal;
    h->has_result = false;
    h->result = uim_DIALOG_RESULT_NONE;
    return uim_OK;
}

static inline uim_Result uim_confirm_resolve(uim_ConfirmHost *h, uim_DialogResult result) {
    uim_Result rc;
    if (!h || h->dialog_id == 0u) return uim_ERR_STATE;
    rc = uim_dialog_resolve(&h->stack, h->dialog_id, result);
    if (rc != uim_OK) return rc;
    (void)uim_dialog_dismiss_closed(&h->stack);
    h->result = result;
    h->has_result = true;
    h->dialog_id = 0u;
    return uim_OK;
}

static inline bool uim_confirm_blocks_background(const uim_ConfirmHost *h) {
    return h && uim_dialog_modal_blocked(&h->stack);
}

/* ---------- Toast / banner host (wraps uim_ToastQueue) ---------- */
typedef struct uim_ToastHost {
    uim_ToastQueue queue;
    uim_Tooltip tooltip;
} uim_ToastHost;

static inline uim_Result uim_toast_host_init(uim_ToastHost *h) {
    if (!h) return uim_ERR_ARGUMENT;
    if (uim_toast_init(&h->queue) != uim_OK) return uim_ERR_ARGUMENT;
    (void)uim_tooltip_init(&h->tooltip, 0.45f);
    return uim_OK;
}

/* ---------- Badge / red dot (pure formatting) ---------- */
typedef struct uim_Badge {
    int count;
    bool dot;
    bool visible;
    char text[16];
} uim_Badge;

static inline uim_Result uim_badge_set(uim_Badge *b, int count, bool dot, int max_shown) {
    if (!b || count < 0 || max_shown < 1) return uim_ERR_ARGUMENT;
    b->count = count;
    b->dot = dot;
    b->visible = dot || count > 0;
    b->text[0] = '\0';
    if (count > 0 && !dot) {
        if (count > max_shown) (void)snprintf(b->text, sizeof(b->text), "%d+", max_shown);
        else (void)snprintf(b->text, sizeof(b->text), "%d", count);
    }
    return uim_OK;
}

/* ---------- Banner (timed, caller-owned) ---------- */
typedef struct uim_Banner {
    bool visible;
    int severity;       /* 0 info, 1 success, 2 warning, 3 danger */
    float remaining;
} uim_Banner;

static inline uim_Result uim_banner_show(uim_Banner *b, int severity, float duration) {
    if (!b || !isfinite(duration) || duration <= 0.0f || severity < 0 || severity > 3)
        return uim_ERR_ARGUMENT;
    b->visible = true;
    b->severity = severity;
    b->remaining = duration;
    return uim_OK;
}

static inline uim_Result uim_banner_tick(uim_Banner *b, float dt) {
    if (!b || !isfinite(dt) || dt < 0.0f) return uim_ERR_ARGUMENT;
    if (!b->visible) return uim_OK;
    b->remaining -= dt;
    if (b->remaining <= 0.0f) {
        b->remaining = 0.0f;
        b->visible = false;
    }
    return uim_OK;
}

/* ---------- Per-node composite binding table (no globals) ----------
 * A page/session embeds this table and looks up by stable node id. Slots are
 * reused once released; state never lives in static storage. */
#define UIM_COMPOSITE_SLOTS 64u

typedef struct uim_CompositeSlot {
    uint64_t node_key;
    uim_WidgetVisualState state;
    uim_Cooldown cooldown;
    uim_BarProgress progress;
    bool used;
} uim_CompositeSlot;

typedef struct uim_CompositeTable {
    uim_CompositeSlot slots[UIM_COMPOSITE_SLOTS];
} uim_CompositeTable;

static inline void uim_composite_table_init(uim_CompositeTable *t) {
    if (t) {
        size_t i;
        for (i = 0u; i < UIM_COMPOSITE_SLOTS; ++i) {
            t->slots[i].used = false;
            t->slots[i].node_key = 0u;
            t->slots[i].state = uim_WIDGET_NORMAL;
        }
    }
}

static inline uim_CompositeSlot *uim_composite_find(uim_CompositeTable *t, uint64_t node_key) {
    size_t i;
    if (!t || node_key == 0u) return NULL;
    for (i = 0u; i < UIM_COMPOSITE_SLOTS; ++i)
        if (t->slots[i].used && t->slots[i].node_key == node_key) return &t->slots[i];
    return NULL;
}

static inline uim_CompositeSlot *uim_composite_ensure(uim_CompositeTable *t, uint64_t node_key) {
    uim_CompositeSlot *s;
    size_t i;
    if (!t || node_key == 0u) return NULL;
    s = uim_composite_find(t, node_key);
    if (s) return s;
    for (i = 0u; i < UIM_COMPOSITE_SLOTS; ++i) {
        if (!t->slots[i].used) {
            t->slots[i].used = true;
            t->slots[i].node_key = node_key;
            t->slots[i].state = uim_WIDGET_NORMAL;
            (void)uim_cooldown_init(&t->slots[i].cooldown, 1.0f);
            (void)uim_bar_progress_init(&t->slots[i].progress, 0.0f, 1.0f, false);
            return &t->slots[i];
        }
    }
    return NULL;
}

static inline uim_Result uim_composite_release(uim_CompositeTable *t, uint64_t node_key) {
    uim_CompositeSlot *s;
    if (!t || node_key == 0u) return uim_ERR_ARGUMENT;
    s = uim_composite_find(t, node_key);
    if (!s) return uim_ERR_NOT_FOUND;
    s->used = false;
    return uim_OK;
}

#ifdef __cplusplus
}
#endif
#endif /* UIM_COMPOSITES_H */