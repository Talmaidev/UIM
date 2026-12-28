/* Value model contract: double canonical value, slider float bridges, strict
 * text handoff, commit/cancel/reset with baseline/dirty, source tags,
 * reentrancy guard, multi-widget subscriber sync without recursion, range /
 * step / precision validation, and null-argument safety. */
#include "uim_value_model.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(cond) do { \
    if (!(cond)) { printf("FAIL %d: %s\n", __LINE__, #cond); failures++; } \
} while (0)

#define CHECK_NEAR(actual, expected, eps) do { \
    double a_ = (double)(actual), e_ = (double)(expected); \
    if (fabs(a_ - e_) > (double)(eps)) { \
        printf("FAIL %d: %s = %.9f, expected %.9f\n", __LINE__, #actual, a_, e_); \
        failures++; \
    } \
} while (0)

/* Simulated widget (numeric field / slider): records the last model snapshot. */
typedef struct widget_sink {
    int calls;
    double last_value;
    double last_committed;
    uim_ValueSource last_source;
    bool last_dirty;
    bool last_dragging;
} widget_sink;

static void widget_on_event(void *user, const uim_ValueModelEvent *event) {
    widget_sink *w = user;
    w->calls++;
    w->last_value = event->value;
    w->last_committed = event->committed;
    w->last_source = event->source;
    w->last_dirty = event->dirty;
    w->last_dragging = event->dragging;
}

/* Listener that attempts a nested write inside its own callback. */
typedef struct guard_sink {
    int calls;
    double last_value;
    uim_Result nested_result;
    uim_ValueModel *model;
} guard_sink;

static void guard_on_event(void *user, const uim_ValueModelEvent *event) {
    guard_sink *g = user;
    g->calls++;
    g->last_value = event->value;
    /* Queries run inside the callback; nested writes are suppressed by guard. */
    g->nested_result = uim_value_model_set_value(g->model, 2.5,
                                                 uim_VALUE_SOURCE_USER);
}

int main(void) {
    uim_ValueModel m;
    double v = 0.0, committed = 0.0, def = 0.0, lo = 0.0, hi = 0.0, step = 0.0;
    int precision = -1;
    float fv = 0.0f;
    widget_sink numeric = {0};
    widget_sink slider = {0};
    guard_sink guard_sink = {0};
    size_t i;

    /* --- Init: baseline == initial, clean, PROGRAM source. ---------------- */
    CHECK(uim_value_model_init(&m, 0.05, 20.0, 0.05, 1.0, 1.0, 2) == uim_OK);
    CHECK(uim_value_model_get_value(&m, &v) == uim_OK);
    CHECK(uim_value_model_get_committed(&m, &committed) == uim_OK);
    CHECK(uim_value_model_get_default(&m, &def) == uim_OK);
    CHECK_NEAR(v, 1.0, 1e-12);
    CHECK_NEAR(committed, 1.0, 1e-12);
    CHECK_NEAR(def, 1.0, 1e-12);
    CHECK(uim_value_model_get_range(&m, &lo, &hi, &step, &precision) == uim_OK);
    CHECK_NEAR(lo, 0.05, 1e-12);
    CHECK_NEAR(hi, 20.0, 1e-12);
    CHECK_NEAR(step, 0.05, 1e-12);
    CHECK(precision == 2);
    CHECK(uim_value_model_get_source(&m) == uim_VALUE_SOURCE_PROGRAM);
    CHECK(uim_value_model_is_dirty(&m) == false);
    CHECK(uim_value_model_is_dragging(&m) == false);

    /* --- Init validation: invalid calls leave state untouched. ------------ */
    CHECK(uim_value_model_init(&m, 1.0, 0.5, 0.05, 1.0, 1.0, 2) == uim_ERR_ARGUMENT);
    CHECK(uim_value_model_init(&m, 0.05, 20.0, 0.0, 1.0, 1.0, 2) == uim_ERR_ARGUMENT);
    CHECK(uim_value_model_init(&m, 0.05, 20.0, -0.05, 1.0, 1.0, 2) == uim_ERR_ARGUMENT);
    CHECK(uim_value_model_init(&m, 0.05, 20.0, 0.05, 1.0, 1.0, -1) == uim_ERR_ARGUMENT);
    CHECK(uim_value_model_init(&m, NAN, 20.0, 0.05, 1.0, 1.0, 2) == uim_ERR_ARGUMENT);
    CHECK(uim_value_model_init(&m, 0.05, 20.0, INFINITY, 1.0, 1.0, 2) == uim_ERR_ARGUMENT);
    CHECK_NEAR(v, 1.0, 1e-12); /* previous valid init still in place */

    /* --- Null argument safety. ------------------------------------------- */
    CHECK(uim_value_model_init(NULL, 0.05, 20.0, 0.05, 1.0, 1.0, 2)
          == uim_ERR_ARGUMENT);
    CHECK(uim_value_model_set_value(NULL, 1.0, uim_VALUE_SOURCE_USER)
          == uim_ERR_ARGUMENT);
    CHECK(uim_value_model_get_value(NULL, &v) == uim_ERR_ARGUMENT);
    CHECK(uim_value_model_get_value(&m, NULL) == uim_ERR_ARGUMENT);
    CHECK(uim_value_model_commit(NULL) == uim_ERR_ARGUMENT);
    CHECK(uim_value_model_cancel(NULL) == uim_ERR_ARGUMENT);
    CHECK(uim_value_model_reset(NULL) == uim_ERR_ARGUMENT);
    CHECK(uim_value_model_begin_drag(NULL) == uim_ERR_ARGUMENT);
    CHECK(uim_value_model_end_drag(NULL) == uim_ERR_ARGUMENT);
    CHECK(uim_value_model_is_dirty(NULL) == false);
    CHECK(uim_value_model_is_dragging(NULL) == false);
    CHECK(uim_value_model_parse_text(NULL, "1.0", 3, NULL) == uim_ERR_ARGUMENT);
    CHECK(uim_value_model_add_listener(NULL, widget_on_event, &numeric)
          == uim_ERR_ARGUMENT);
    CHECK(uim_value_model_add_listener(&m, NULL, &numeric) == uim_ERR_ARGUMENT);

    /* --- Set value: clamp at edges, dirty + USER source. ------------------ */
    CHECK(uim_value_model_set_value(&m, 1.25, uim_VALUE_SOURCE_USER) == uim_OK);
    CHECK(uim_value_model_get_value(&m, &v) == uim_OK);
    CHECK_NEAR(v, 1.25, 1e-12);
    CHECK(uim_value_model_is_dirty(&m) == true);
    CHECK(uim_value_model_get_source(&m) == uim_VALUE_SOURCE_USER);

    CHECK(uim_value_model_set_value(&m, -1.0, uim_VALUE_SOURCE_USER)
          == uim_ERR_RANGE);
    CHECK(uim_value_model_get_value(&m, &v) == uim_OK);
    CHECK_NEAR(v, 0.05, 1e-12);
    CHECK(uim_value_model_set_value(&m, 999.0, uim_VALUE_SOURCE_USER)
          == uim_ERR_RANGE);
    CHECK(uim_value_model_get_value(&m, &v) == uim_OK);
    CHECK_NEAR(v, 20.0, 1e-12);
    CHECK(uim_value_model_set_value(&m, NAN, uim_VALUE_SOURCE_USER)
          == uim_ERR_ARGUMENT);
    CHECK(uim_value_model_get_value(&m, &v) == uim_OK);
    CHECK_NEAR(v, 20.0, 1e-12);

    /* --- Commit / cancel / reset against the model-only baseline. --------- */
    CHECK(uim_value_model_set_value(&m, 1.25, uim_VALUE_SOURCE_USER) == uim_OK);
    CHECK(uim_value_model_commit(&m) == uim_OK);
    CHECK(uim_value_model_get_committed(&m, &committed) == uim_OK);
    CHECK_NEAR(committed, 1.25, 1e-12);
    CHECK(uim_value_model_is_dirty(&m) == false);
    CHECK(uim_value_model_get_source(&m) == uim_VALUE_SOURCE_APPLY);

    CHECK(uim_value_model_set_value(&m, 1.5, uim_VALUE_SOURCE_USER) == uim_OK);
    CHECK(uim_value_model_is_dirty(&m) == true);
    CHECK(uim_value_model_cancel(&m) == uim_OK);
    CHECK(uim_value_model_get_value(&m, &v) == uim_OK);
    CHECK_NEAR(v, 1.25, 1e-12);
    CHECK(uim_value_model_is_dirty(&m) == false);
    CHECK(uim_value_model_get_source(&m) == uim_VALUE_SOURCE_PROGRAM);

    CHECK(uim_value_model_reset(&m) == uim_OK);
    CHECK(uim_value_model_get_value(&m, &v) == uim_OK);
    CHECK(uim_value_model_get_committed(&m, &committed) == uim_OK);
    CHECK_NEAR(v, 1.0, 1e-12);
    CHECK_NEAR(committed, 1.0, 1e-12);
    CHECK(uim_value_model_is_dirty(&m) == false);
    CHECK(uim_value_model_get_source(&m) == uim_VALUE_SOURCE_RESET);

    /* --- Slider float bridges: canonical value stays double. -------------- */
    CHECK(uim_value_model_set_slider_float(&m, 1.5f, uim_VALUE_SOURCE_USER) == uim_OK);
    CHECK(uim_value_model_get_value(&m, &v) == uim_OK);
    CHECK_NEAR(v, 1.5, 1e-12);
    CHECK(uim_value_model_get_slider_float(&m, &fv) == uim_OK);
    CHECK_NEAR(fv, 1.5f, 1e-6f);
    CHECK(uim_value_model_set_slider_float(&m, 50000.0f, uim_VALUE_SOURCE_USER)
          == uim_ERR_RANGE);
    CHECK(uim_value_model_get_slider_float(&m, &fv) == uim_OK);
    CHECK_NEAR(fv, 20.0f, 1e-6f);
    CHECK(uim_value_model_get_slider_float(NULL, &fv) == uim_ERR_ARGUMENT);

    /* --- Multi-widget subscribers: both see the same snapshot. ------------ */
    CHECK(uim_value_model_add_listener(&m, widget_on_event, &numeric) == uim_OK);
    CHECK(uim_value_model_add_listener(&m, widget_on_event, &slider) == uim_OK);
    CHECK(uim_value_model_add_listener(&m, widget_on_event, &numeric) == uim_OK);
    CHECK(numeric.calls == 0 && slider.calls == 0);

    CHECK(uim_value_model_set_value(&m, 1.7, uim_VALUE_SOURCE_USER) == uim_OK);
    CHECK(numeric.calls == 1 && slider.calls == 1);
    CHECK_NEAR(numeric.last_value, 1.7, 1e-12);
    CHECK_NEAR(slider.last_value, 1.7, 1e-12);
    CHECK(numeric.last_source == uim_VALUE_SOURCE_USER);
    CHECK(numeric.last_dirty == true);

    CHECK(uim_value_model_commit(&m) == uim_OK);
    CHECK(numeric.calls == 2 && slider.calls == 2);
    CHECK_NEAR(numeric.last_committed, 1.7, 1e-12);
    CHECK(numeric.last_dirty == false);

    CHECK(uim_value_model_remove_listener(&m, widget_on_event, &slider) == uim_OK);
    CHECK(uim_value_model_set_value(&m, 1.8, uim_VALUE_SOURCE_USER) == uim_OK);
    CHECK(numeric.calls == 3 && slider.calls == 2);
    CHECK(uim_value_model_remove_listener(&m, widget_on_event, &slider)
          == uim_ERR_NOT_FOUND);

    /* --- Reentrancy guard: nested write inside a callback is suppressed. --- */
    guard_sink.model = &m;
    CHECK(uim_value_model_add_listener(&m, guard_on_event, &guard_sink) == uim_OK);
    CHECK(uim_value_model_set_value(&m, 1.6, uim_VALUE_SOURCE_USER) == uim_OK);
    CHECK(guard_sink.calls == 1);               /* no recursive dispatch */
    CHECK(guard_sink.nested_result == uim_ERR_STATE);
    CHECK(uim_value_model_get_value(&m, &v) == uim_OK);
    CHECK_NEAR(v, 1.6, 1e-12);                  /* nested 2.5 never landed */
    CHECK(uim_value_model_remove_listener(&m, guard_on_event, &guard_sink) == uim_OK);

    /* --- Strict text parse: invalid input does not write or fire listeners. */
    CHECK(uim_value_model_set_value(&m, 1.25, uim_VALUE_SOURCE_USER) == uim_OK);
    CHECK(uim_value_model_commit(&m) == uim_OK);
    numeric.calls = 0;

    CHECK(uim_value_model_parse_text(&m, "1.25", 4, &v) == uim_OK);
    CHECK_NEAR(v, 1.25, 1e-12);
    CHECK(uim_value_model_get_source(&m) == uim_VALUE_SOURCE_USER);
    CHECK(numeric.calls == 1);

    CHECK(uim_value_model_parse_text(&m, "-", 1, NULL) == uim_ERR_TYPE);
    CHECK(uim_value_model_parse_text(&m, "0.", 2, NULL) == uim_ERR_TYPE);
    CHECK(uim_value_model_parse_text(&m, "", 0, NULL) == uim_ERR_TYPE);
    CHECK(uim_value_model_parse_text(&m, "abc", 3, NULL) == uim_ERR_TYPE);
    CHECK(uim_value_model_parse_text(&m, "1.5x", 4, NULL) == uim_ERR_TYPE);
    CHECK(uim_value_model_parse_text(&m, " 1.5", 4, NULL) == uim_ERR_TYPE);
    CHECK(uim_value_model_parse_text(&m, "NaN", 3, NULL) == uim_ERR_TYPE);
    CHECK(uim_value_model_parse_text(&m, "Inf", 3, NULL) == uim_ERR_TYPE);
    CHECK(uim_value_model_parse_text(&m, ".", 1, NULL) == uim_ERR_TYPE);
    CHECK(uim_value_model_get_value(&m, &v) == uim_OK);
    CHECK_NEAR(v, 1.25, 1e-12);
    CHECK(numeric.calls == 1);                 /* no listener fired on rejects */

    CHECK(uim_value_model_parse_text(&m, "-2.5", 4, NULL) == uim_ERR_RANGE);
    CHECK(uim_value_model_get_value(&m, &v) == uim_OK);
    CHECK_NEAR(v, 0.05, 1e-12);
    CHECK(uim_value_model_parse_text(&m, "1e2", 3, NULL) == uim_ERR_RANGE);
    CHECK(uim_value_model_get_value(&m, &v) == uim_OK);
    CHECK_NEAR(v, 20.0, 1e-12);
    CHECK(uim_value_model_parse_text(&m, "1.5e1", 5, &v) == uim_OK);
    CHECK_NEAR(v, 15.0, 1e-12);

    /* --- Drag state, exposed without stealing focus. ----------------------- */
    CHECK(uim_value_model_begin_drag(&m) == uim_OK);
    CHECK(uim_value_model_is_dragging(&m) == true);
    CHECK(numeric.last_dragging == true);
    CHECK(uim_value_model_set_value(&m, 2.0, uim_VALUE_SOURCE_USER) == uim_OK);
    CHECK(uim_value_model_end_drag(&m) == uim_OK);
    CHECK(uim_value_model_is_dragging(&m) == false);
    CHECK(numeric.last_dragging == false);

    /* --- Dirty tolerance: sub-epsilon drift is not dirty; an edit is. ---- */
    CHECK(uim_value_model_commit(&m) == uim_OK);
    CHECK(uim_value_model_set_value(&m, 2.0 + 5e-10, uim_VALUE_SOURCE_USER) == uim_OK);
    CHECK(uim_value_model_is_dirty(&m) == false);
    CHECK(uim_value_model_set_value(&m, 2.01, uim_VALUE_SOURCE_USER) == uim_OK);
    CHECK(uim_value_model_is_dirty(&m) == true);

    /* --- Range / step / precision revalidation and clamping. ------------- */
    CHECK(uim_value_model_set_range(&m, 1.0, 5.0, 0.1, 1) == uim_OK);
    CHECK(uim_value_model_get_range(&m, &lo, &hi, &step, &precision) == uim_OK);
    CHECK_NEAR(lo, 1.0, 1e-12);
    CHECK_NEAR(hi, 5.0, 1e-12);
    CHECK_NEAR(step, 0.1, 1e-12);
    CHECK(precision == 1);
    CHECK(uim_value_model_get_value(&m, &v) == uim_OK);
    CHECK_NEAR(v, 2.01, 1e-12); /* inside new range, untouched */
    CHECK(uim_value_model_set_range(&m, 1.0, 2.0, 0.1, 1) == uim_OK);
    CHECK(uim_value_model_get_value(&m, &v) == uim_OK);
    CHECK_NEAR(v, 2.0, 1e-12); /* clamped to new max */

    CHECK(uim_value_model_set_range(&m, 2.0, 1.0, 0.1, 1) == uim_ERR_ARGUMENT);
    CHECK(uim_value_model_set_range(&m, 1.0, 5.0, 0.0, 1) == uim_ERR_ARGUMENT);
    CHECK(uim_value_model_set_range(&m, 1.0, 5.0, 0.1, -2) == uim_ERR_ARGUMENT);
    CHECK(uim_value_model_get_range(&m, &lo, &hi, &step, &precision) == uim_OK);
    CHECK_NEAR(hi, 2.0, 1e-12); /* unchanged after rejected calls */

    /* --- Listener capacity: 8 slots, ninth is NOMEM, freed slot reuses. --- */
    {
        uim_ValueModel cap;
        widget_sink extra[8];
        CHECK(uim_value_model_init(&cap, 0.0, 10.0, 1.0, 5.0, 5.0, 0) == uim_OK);
        for (i = 0; i < 8; i++) {
            CHECK(uim_value_model_add_listener(&cap, widget_on_event, &extra[i])
                  == uim_OK);
        }
        CHECK(uim_value_model_add_listener(&cap, widget_on_event, &numeric)
              == uim_ERR_NOMEM);
        CHECK(uim_value_model_remove_listener(&cap, widget_on_event, &extra[3])
              == uim_OK);
        CHECK(uim_value_model_add_listener(&cap, widget_on_event, &numeric)
              == uim_OK);
    }

    if (failures == 0) printf("UIM value model contract: ALL PASS\n");
    else printf("%d failures\n", failures);
    return failures;
}
