/* uim_flyout contract: opt-in hover intent, dwell delay, close grace,
 * click/keyboard pinning and suppress-until-leave dismissal. */
#include "uim_flyout.h"

#include <math.h>
#include <stdio.h>

static int failures;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL %d: %s\n", __LINE__, #cond); failures++; } } while (0)

int main(void) {
    uim_Flyout f;

    CHECK(uim_flyout_init(&f, 0.25f, 0.15f) == uim_OK);
    CHECK(!uim_flyout_hover_open_enabled(&f));
    CHECK(!uim_flyout_is_open(&f));

    /* Hover is inert until explicitly enabled. */
    CHECK(uim_flyout_set_hover(&f, 7u, true) == uim_OK);
    CHECK(uim_flyout_tick(&f, 1.0f) == uim_FLYOUT_EVENT_NONE);
    CHECK(!uim_flyout_is_open(&f));

    uim_flyout_set_hover_open(&f, true);
    /* Dwell below delay does nothing. */
    CHECK(uim_flyout_tick(&f, 0.10f) == uim_FLYOUT_EVENT_NONE);
    CHECK(!uim_flyout_is_open(&f));
    /* Crossing delay emits OPENED once. */
    CHECK(uim_flyout_tick(&f, 0.16f) == uim_FLYOUT_EVENT_OPENED);
    CHECK(uim_flyout_is_open(&f));
    CHECK(uim_flyout_source(&f) == uim_FLYOUT_SOURCE_HOVER);
    CHECK(!uim_flyout_is_pinned(&f));
    CHECK(uim_flyout_tick(&f, 1.0f) == uim_FLYOUT_EVENT_NONE);

    /* Leaving both trigger and popup starts grace; moving back in cancels. */
    CHECK(uim_flyout_set_hover(&f, 7u, false) == uim_OK);
    CHECK(uim_flyout_tick(&f, 0.08f) == uim_FLYOUT_EVENT_NONE);
    CHECK(uim_flyout_is_open(&f));
    uim_flyout_set_popup_hover(&f, true);
    CHECK(uim_flyout_tick(&f, 0.05f) == uim_FLYOUT_EVENT_NONE);
    CHECK(uim_flyout_is_open(&f));
    uim_flyout_set_popup_hover(&f, false);
    CHECK(uim_flyout_tick(&f, 0.14f) == uim_FLYOUT_EVENT_NONE);
    CHECK(uim_flyout_is_open(&f));
    CHECK(uim_flyout_tick(&f, 0.02f) == uim_FLYOUT_EVENT_CLOSED);
    CHECK(!uim_flyout_is_open(&f));

    /* Click and keyboard opens are pinned; grace never closes them. */
    uim_flyout_note_open(&f, uim_FLYOUT_SOURCE_CLICK);
    CHECK(uim_flyout_is_pinned(&f));
    CHECK(uim_flyout_tick(&f, 5.0f) == uim_FLYOUT_EVENT_NONE);
    CHECK(uim_flyout_is_open(&f));
    uim_flyout_note_closed(&f, false);
    uim_flyout_note_open(&f, uim_FLYOUT_SOURCE_KEYBOARD);
    CHECK(uim_flyout_is_pinned(&f));
    CHECK(uim_flyout_tick(&f, 5.0f) == uim_FLYOUT_EVENT_NONE);

    /* Dismiss suppresses reopen while the pointer stays on the trigger. */
    CHECK(uim_flyout_set_hover(&f, 7u, true) == uim_OK);
    uim_flyout_dismiss(&f);
    CHECK(!uim_flyout_is_open(&f));
    CHECK(uim_flyout_tick(&f, 1.0f) == uim_FLYOUT_EVENT_NONE);
    CHECK(!uim_flyout_is_open(&f));
    CHECK(uim_flyout_set_hover(&f, 7u, false) == uim_OK);
    CHECK(uim_flyout_set_hover(&f, 7u, true) == uim_OK);
    CHECK(uim_flyout_tick(&f, 0.25f) == uim_FLYOUT_EVENT_OPENED);

    /* Switching triggers resets dwell. */
    uim_flyout_note_closed(&f, false);
    CHECK(uim_flyout_set_hover(&f, 9u, true) == uim_OK);
    CHECK(uim_flyout_tick(&f, 0.20f) == uim_FLYOUT_EVENT_NONE);
    CHECK(uim_flyout_set_hover(&f, 10u, true) == uim_OK);
    CHECK(uim_flyout_tick(&f, 0.20f) == uim_FLYOUT_EVENT_NONE);
    CHECK(uim_flyout_tick(&f, 0.06f) == uim_FLYOUT_EVENT_OPENED);

    /* Disabling hover closes a hover-opened popup and clamps nothing else. */
    uim_flyout_set_hover_open(&f, false);
    CHECK(!uim_flyout_is_open(&f));
    uim_flyout_set_delays(&f, -1.0f, 0.05f);
    CHECK(f.hover_delay == 0.25f);
    CHECK(f.close_grace == 0.05f);
    CHECK(uim_flyout_init(&f, -1.0f, 0.1f) == uim_ERR_ARGUMENT);
    CHECK(uim_flyout_tick(&f, -0.1f) == uim_FLYOUT_EVENT_NONE);
    CHECK(uim_flyout_init(&f, 0.0f, 0.0f) == uim_OK);
    uim_flyout_set_hover_open(&f, true);
    CHECK(uim_flyout_set_hover(&f, 1u, true) == uim_OK);
    CHECK(uim_flyout_tick(&f, 0.01f) == uim_FLYOUT_EVENT_OPENED);

    if (failures) { printf("flyout_test: %d failure(s)\n", failures); return 1; }
    printf("flyout_test: ok\n");
    return 0;
}