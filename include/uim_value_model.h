#ifndef UIM_VALUE_MODEL_H
#define UIM_VALUE_MODEL_H
/* uim_value_model.h — shared canonical value model for one settings row.
 *
 * Pure state composition layer: it owns no rendering, window, input focus or
 * OS handle; there are no file-level mutable statics and no renderer/GL
 * dependency. One instance backs one setting (for example
 * `setting.video.dpi_multiplier`) and may be subscribed by several widgets at
 * once: the numeric field, slider, stepper and reset button all read/write the
 * same model through the APIs below; listener callbacks keep the other widgets
 * in sync without recursive dispatch.
 *
 * Canonical value is always double.
 * - numeric field / stepper read and write it as double directly.
 * - the slider atom is float; use the explicit float bridges below; the value
 *   stored in the model stays double.
 * - the committed baseline exists only on this model; dirty is a derived
 *   forwarder, there is no second parallel commit path.
 *
 * Source tags record who last wrote the value:
 * - uim_VALUE_SOURCE_PROGRAM: host / settings session initial or restored state
 * - uim_VALUE_SOURCE_USER: direct widget edit (typed text, slider drag, stepper)
 * - uim_VALUE_SOURCE_APPLY: settings session Apply confirmed the pending value
 * - uim_VALUE_SOURCE_RESET: reset button restored the factory default
 */
#include "uim_types.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum uim_ValueSource {
    uim_VALUE_SOURCE_PROGRAM = 0,
    uim_VALUE_SOURCE_USER,
    uim_VALUE_SOURCE_APPLY,
    uim_VALUE_SOURCE_RESET
} uim_ValueSource;

/* Snapshot delivered to listeners after a successful mutation. */
typedef struct uim_ValueModelEvent {
    double value;          /* current canonical value */
    double committed;      /* committed baseline (model-only) */
    double default_value;  /* reset target */
    uim_ValueSource source;
    bool dirty;            /* value != committed (tolerance-based, see below) */
    bool dragging;
} uim_ValueModelEvent;

typedef void (*uim_ValueModelListener)(void *user, const uim_ValueModelEvent *event);

#define UIM_VALUE_MODEL_MAX_LISTENERS 8

typedef struct uim_ValueModel {
    double value;
    double committed;
    double default_value;
    double min_value;
    double max_value;
    double step;
    int precision;          /* decimal places for display formatting, >= 0 */
    uim_ValueSource source;
    bool dragging;
    bool dirty;            /* cached derived flag, see uim_value_model_is_dirty */
    bool guard;             /* reentrancy guard: true while dispatching */
    uim_ValueModelListener listeners[UIM_VALUE_MODEL_MAX_LISTENERS];
    void *listener_user[UIM_VALUE_MODEL_MAX_LISTENERS];
} uim_ValueModel;

/* Initialize the model. Validates min <= max, step > 0, precision >= 0 and
 * finite arguments; an invalid call returns uim_ERR_ARGUMENT and leaves the
 * state untouched. The initial value is clamped into [min, max] and stored as
 * the committed baseline. No listener is dispatched at init time. */
uim_Result uim_value_model_init(uim_ValueModel *m, double min_value, double max_value,
                                double step, double default_value, double initial_value,
                                int precision);

/* Reconfigure range / step / precision. Same validation rules as init; on
 * error the state is unchanged. Current value and committed baseline are
 * clamped into the new range. */
uim_Result uim_value_model_set_range(uim_ValueModel *m, double min_value, double max_value,
                                     double step, int precision);

/* Write the current value. Out-of-range values are clamped and reported as
 * uim_ERR_RANGE; non-finite values are rejected with uim_ERR_ARGUMENT.
 * The source tag records who wrote the value. */
uim_Result uim_value_model_set_value(uim_ValueModel *m, double value, uim_ValueSource source);

/* Commit: baseline = current value, dirty cleared; tagged APPLY. */
uim_Result uim_value_model_commit(uim_ValueModel *m);

/* Cancel: current value restored to the committed baseline, dirty cleared. */
uim_Result uim_value_model_cancel(uim_ValueModel *m);

/* Reset: current value and baseline both restored to the clamped default,
 * dirty cleared; tagged RESET. */
uim_Result uim_value_model_reset(uim_ValueModel *m);

/* Drag state. The model never grabs focus; the host must check
 * uim_value_model_is_dragging before moving focus away from the editing widget. */
uim_Result uim_value_model_begin_drag(uim_ValueModel *m);
uim_Result uim_value_model_end_drag(uim_ValueModel *m);
bool uim_value_model_is_dragging(const uim_ValueModel *m);

/* Derived dirty flag: |value - committed| > 1e-9 (absolute tolerance). The
 * canonical double values are assigned, clamped and stepped, so the tolerance
 * only absorbs floating-point noise; a real edit stays dirty. */
bool uim_value_model_is_dirty(const uim_ValueModel *m);

uim_Result uim_value_model_get_value(const uim_ValueModel *m, double *out);
uim_Result uim_value_model_get_committed(const uim_ValueModel *m, double *out);
uim_Result uim_value_model_get_default(const uim_ValueModel *m, double *out);
uim_Result uim_value_model_get_range(const uim_ValueModel *m, double *out_min,
                                     double *out_max, double *out_step,
                                     int *out_precision);
uim_ValueSource uim_value_model_get_source(const uim_ValueModel *m);

/* Slider (float) bridges. The in-model canonical value remains double. */
uim_Result uim_value_model_set_slider_float(uim_ValueModel *m, float slider_value,
                                            uim_ValueSource source);
uim_Result uim_value_model_get_slider_float(const uim_ValueModel *m, float *out);

/* Strict full-string number parse. Mid-edit states ("-", "0.", ".", "-."),
 * empty text, NaN/Inf, trailing junk and spaces are rejected with
 * uim_ERR_TYPE: the model is not written and no listener fires. A legal but
 * out-of-range number is clamped and reported uim_ERR_RANGE. On success the
 * parsed value is written with USER source and returned in out_value
 * (out_value may be NULL). */
uim_Result uim_value_model_parse_text(uim_ValueModel *m, const char *text, size_t bytes,
                                     double *out_value);

/* Subscribers. Adding an already registered (listener, user) pair is a no-op
 * success; the list holds at most UIM_VALUE_MODEL_MAX_LISTENERS entries. */
uim_Result uim_value_model_add_listener(uim_ValueModel *m,
                                        uim_ValueModelListener listener, void *user);
uim_Result uim_value_model_remove_listener(uim_ValueModel *m,
                                           uim_ValueModelListener listener, void *user);

/* Reentrancy guard: while a listener callback runs, any mutating call into the
 * model returns uim_ERR_STATE and leaves state untouched; queries run normally.
 * This keeps synchronized back-write from recursing into an unbounded loop. */

#ifdef __cplusplus
}
#endif
#endif /* UIM_VALUE_MODEL_H */
