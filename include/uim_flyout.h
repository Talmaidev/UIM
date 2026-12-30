#ifndef UIM_FLYOUT_H
#define UIM_FLYOUT_H
/* uim_flyout.h — the flyout / hover-intent atom for interactive popovers.
 *
 * What it owns:
 * - the hover-intent lifecycle of one trigger + popup pair: a configurable
 *   dwell delay before hover opens the popup, a close grace period when the
 *   pointer leaves trigger and popup, keyboard/click pinning, and a
 *   suppress-until-leave state after a menu item is chosen or Escape closes.
 * - no drawing, no geometry, no popup stack and no global state.
 *
 * Typical hosts: menu-bar flyouts, toolbar overflow menus, hover-expand button
 * groups. Hover opening is opt-in (uim_flyout_set_hover_open); with it off the
 * atom only tracks state, so keyboard and click remain the primary path.
 *
 * Contract: pure timing state, no allocation, no globals, no clock source. The
 * host reports hover/open facts and drives uim_flyout_tick(dt). All floats must
 * be finite; delays must be >= 0. The atom is header-only and C/C++ friendly.
 */
#include "uim_types.h"

#include <math.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum uim_FlyoutSource {
    uim_FLYOUT_SOURCE_NONE = 0,
    uim_FLYOUT_SOURCE_CLICK,
    uim_FLYOUT_SOURCE_KEYBOARD,
    uim_FLYOUT_SOURCE_HOVER
} uim_FlyoutSource;

typedef enum uim_FlyoutEvent {
    uim_FLYOUT_EVENT_NONE = 0,
    uim_FLYOUT_EVENT_OPENED,
    uim_FLYOUT_EVENT_CLOSED
} uim_FlyoutEvent;

typedef struct uim_Flyout {
    uint32_t trigger_id;
    float hover_delay;
    float close_grace;
    float hover_time;
    float grace_time;
    bool hover_open_enabled;
    bool trigger_hovered;
    bool popup_hovered;
    bool open;
    bool pinned;
    bool suppressed;
    uim_FlyoutSource source;
} uim_Flyout;

static inline uim_Result uim_flyout_init(uim_Flyout *f, float hover_delay,
                                         float close_grace) {
    if (!f || !isfinite(hover_delay) || !isfinite(close_grace) ||
        hover_delay < 0.0f || close_grace < 0.0f)
        return uim_ERR_ARGUMENT;
    f->trigger_id = 0u;
    f->hover_delay = hover_delay;
    f->close_grace = close_grace;
    f->hover_time = 0.0f;
    f->grace_time = 0.0f;
    f->hover_open_enabled = false;
    f->trigger_hovered = false;
    f->popup_hovered = false;
    f->open = false;
    f->pinned = false;
    f->suppressed = false;
    f->source = uim_FLYOUT_SOURCE_NONE;
    return uim_OK;
}

/* Hover opening is off by default; explicit user preference turns it on. */
static inline void uim_flyout_set_hover_open(uim_Flyout *f, bool enabled) {
    if (!f) return;
    f->hover_open_enabled = enabled;
    if (!enabled) {
        f->hover_time = 0.0f;
        f->grace_time = 0.0f;
        if (f->open && f->source == uim_FLYOUT_SOURCE_HOVER) {
            f->open = false;
            f->source = uim_FLYOUT_SOURCE_NONE;
        }
    }
}

static inline void uim_flyout_set_delays(uim_Flyout *f, float hover_delay,
                                         float close_grace) {
    if (!f) return;
    if (isfinite(hover_delay) && hover_delay >= 0.0f) f->hover_delay = hover_delay;
    if (isfinite(close_grace) && close_grace >= 0.0f) f->close_grace = close_grace;
}

/* Report pointer hover over the trigger. A new trigger id, leaving and
 * re-entering, or leaving after dismissal restarts hover intent. */
static inline uim_Result uim_flyout_set_hover(uim_Flyout *f, uint32_t trigger_id,
                                              bool hovered) {
    if (!f) return uim_ERR_ARGUMENT;
    if (!hovered) {
        f->trigger_hovered = false;
        f->hover_time = 0.0f;
        f->suppressed = false;
        return uim_OK;
    }
    if (!f->trigger_hovered || f->trigger_id != trigger_id) {
        f->trigger_id = trigger_id;
        f->hover_time = 0.0f;
        f->suppressed = false;
        if (f->open && f->source == uim_FLYOUT_SOURCE_HOVER) {
            f->open = false;
            f->source = uim_FLYOUT_SOURCE_NONE;
            f->grace_time = 0.0f;
        }
    }
    f->trigger_hovered = true;
    return uim_OK;
}

/* Report pointer hover over the popup body; keeping the pointer inside resets
 * the close grace timer. */
static inline void uim_flyout_set_popup_hover(uim_Flyout *f, bool hovered) {
    if (!f) return;
    f->popup_hovered = hovered;
    if (hovered) f->grace_time = 0.0f;
}

/* Mirror external popup state (e.g. ImGui BeginMenu returned true). Click and
 * keyboard opens are pinned; hover opens are not. */
static inline void uim_flyout_note_open(uim_Flyout *f, uim_FlyoutSource source) {
    if (!f) return;
    if (source == uim_FLYOUT_SOURCE_NONE) source = uim_FLYOUT_SOURCE_CLICK;
    f->open = true;
    f->source = source;
    f->pinned = source != uim_FLYOUT_SOURCE_HOVER;
    f->hover_time = 0.0f;
    f->grace_time = 0.0f;
    f->suppressed = false;
}

/* Mirror an external close. dismiss_suppress keeps hover from immediately
 * reopening until the pointer leaves and re-enters the trigger. */
static inline void uim_flyout_note_closed(uim_Flyout *f, bool dismiss_suppress) {
    if (!f) return;
    f->open = false;
    f->pinned = false;
    f->popup_hovered = false;
    f->source = uim_FLYOUT_SOURCE_NONE;
    f->hover_time = 0.0f;
    f->grace_time = 0.0f;
    if (dismiss_suppress) f->suppressed = true;
}

/* Close the popup and suppress hover reopen until the pointer leaves. */
static inline void uim_flyout_dismiss(uim_Flyout *f) {
    if (!f) return;
    uim_flyout_note_closed(f, true);
}

/* Advance timers. Returns OPENED on the tick hover intent fires, CLOSED on the
 * tick the close grace expires for a hover-opened popup. */
static inline uim_FlyoutEvent uim_flyout_tick(uim_Flyout *f, float dt) {
    if (!f || !isfinite(dt) || dt < 0.0f) return uim_FLYOUT_EVENT_NONE;
    if (f->open) {
        if (f->source == uim_FLYOUT_SOURCE_HOVER && !f->pinned &&
            !f->trigger_hovered && !f->popup_hovered) {
            f->grace_time += dt;
            if (f->grace_time >= f->close_grace) {
                uim_flyout_note_closed(f, false);
                return uim_FLYOUT_EVENT_CLOSED;
            }
        } else {
            f->grace_time = 0.0f;
        }
        return uim_FLYOUT_EVENT_NONE;
    }
    if (!f->hover_open_enabled || !f->trigger_hovered || f->suppressed) {
        if (!f->trigger_hovered) f->hover_time = 0.0f;
        return uim_FLYOUT_EVENT_NONE;
    }
    f->hover_time += dt;
    if (f->hover_time + 1e-6f >= f->hover_delay) {
        f->open = true;
        f->source = uim_FLYOUT_SOURCE_HOVER;
        f->pinned = false;
        f->hover_time = 0.0f;
        f->grace_time = 0.0f;
        return uim_FLYOUT_EVENT_OPENED;
    }
    return uim_FLYOUT_EVENT_NONE;
}

static inline bool uim_flyout_is_open(const uim_Flyout *f) {
    return f && f->open;
}

static inline bool uim_flyout_is_pinned(const uim_Flyout *f) {
    return f && f->pinned;
}

static inline uim_FlyoutSource uim_flyout_source(const uim_Flyout *f) {
    return f ? f->source : uim_FLYOUT_SOURCE_NONE;
}

static inline bool uim_flyout_hover_open_enabled(const uim_Flyout *f) {
    return f && f->hover_open_enabled;
}

#ifdef __cplusplus
}
#endif
#endif /* UIM_FLYOUT_H */