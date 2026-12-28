/* Value model implementation: pure state composition, no allocation, no
 * renderer/OS dependency. See uim_value_model.h for the contract. */
#include "uim_value_model.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* Absolute tolerance for the derived dirty flag; see header comment. */
#define UIM_VALUE_MODEL_EPSILON 1e-9

static bool value_finite(double v) { return isfinite(v) != 0; }

static void value_dispatch(uim_ValueModel *m) {
    uim_ValueModelEvent event;
    size_t i;
    if (m->guard) return; /* reentrancy guard: do not re-enter */
    event.value = m->value;
    event.committed = m->committed;
    event.default_value = m->default_value;
    event.source = m->source;
    event.dirty = fabs(m->value - m->committed) > UIM_VALUE_MODEL_EPSILON;
    event.dragging = m->dragging;
    m->guard = true;
    for (i = 0; i < UIM_VALUE_MODEL_MAX_LISTENERS; i++) {
        if (m->listeners[i] != NULL) {
            m->listeners[i](m->listener_user[i], &event);
        }
    }
    m->guard = false;
}

uim_Result uim_value_model_init(uim_ValueModel *m, double min_value, double max_value,
                                double step, double default_value, double initial_value,
                                int precision) {
    double clamped;
    if (!m) return uim_ERR_ARGUMENT;
    if (!value_finite(min_value) || !value_finite(max_value) || !value_finite(step) ||
        !value_finite(default_value) || !value_finite(initial_value) ||
        min_value > max_value || step <= 0.0 || precision < 0)
        return uim_ERR_ARGUMENT;
    memset(m, 0, sizeof(*m));
    m->min_value = min_value;
    m->max_value = max_value;
    m->step = step;
    m->default_value = default_value;
    m->precision = precision;
    clamped = initial_value;
    if (clamped < min_value) clamped = min_value;
    else if (clamped > max_value) clamped = max_value;
    m->value = clamped;
    m->committed = clamped;
    m->source = uim_VALUE_SOURCE_PROGRAM;
    m->dragging = false;
    m->guard = false;
    return uim_OK;
}

uim_Result uim_value_model_set_range(uim_ValueModel *m, double min_value, double max_value,
                                     double step, int precision) {
    if (!m) return uim_ERR_ARGUMENT;
    if (m->guard) return uim_ERR_STATE;
    if (!value_finite(min_value) || !value_finite(max_value) || !value_finite(step) ||
        min_value > max_value || step <= 0.0 || precision < 0)
        return uim_ERR_ARGUMENT;
    m->min_value = min_value;
    m->max_value = max_value;
    m->step = step;
    m->precision = precision;
    if (m->value < min_value) m->value = min_value;
    else if (m->value > max_value) m->value = max_value;
    if (m->committed < min_value) m->committed = min_value;
    else if (m->committed > max_value) m->committed = max_value;
    value_dispatch(m);
    return uim_OK;
}

uim_Result uim_value_model_set_value(uim_ValueModel *m, double value,
                                     uim_ValueSource source) {
    double clamped;
    uim_Result result = uim_OK;
    if (!m) return uim_ERR_ARGUMENT;
    if (m->guard) return uim_ERR_STATE;
    if (!value_finite(value)) return uim_ERR_ARGUMENT;
    clamped = value;
    if (clamped < m->min_value) {
        clamped = m->min_value;
        result = uim_ERR_RANGE;
    } else if (clamped > m->max_value) {
        clamped = m->max_value;
        result = uim_ERR_RANGE;
    }
    m->value = clamped;
    m->source = source;
    m->dirty = fabs(clamped - m->committed) > UIM_VALUE_MODEL_EPSILON;
    value_dispatch(m);
    return result;
}

uim_Result uim_value_model_commit(uim_ValueModel *m) {
    if (!m) return uim_ERR_ARGUMENT;
    if (m->guard) return uim_ERR_STATE;
    m->committed = m->value;
    m->dirty = false;
    m->source = uim_VALUE_SOURCE_APPLY;
    value_dispatch(m);
    return uim_OK;
}

uim_Result uim_value_model_cancel(uim_ValueModel *m) {
    if (!m) return uim_ERR_ARGUMENT;
    if (m->guard) return uim_ERR_STATE;
    m->value = m->committed;
    m->dirty = false;
    m->source = uim_VALUE_SOURCE_PROGRAM;
    value_dispatch(m);
    return uim_OK;
}

uim_Result uim_value_model_reset(uim_ValueModel *m) {
    double restored;
    if (!m) return uim_ERR_ARGUMENT;
    if (m->guard) return uim_ERR_STATE;
    restored = m->default_value;
    if (restored < m->min_value) restored = m->min_value;
    else if (restored > m->max_value) restored = m->max_value;
    m->value = restored;
    m->committed = restored;
    m->dirty = false;
    m->source = uim_VALUE_SOURCE_RESET;
    value_dispatch(m);
    return uim_OK;
}

uim_Result uim_value_model_begin_drag(uim_ValueModel *m) {
    if (!m) return uim_ERR_ARGUMENT;
    if (m->guard) return uim_ERR_STATE;
    m->dragging = true;
    value_dispatch(m);
    return uim_OK;
}

uim_Result uim_value_model_end_drag(uim_ValueModel *m) {
    if (!m) return uim_ERR_ARGUMENT;
    if (m->guard) return uim_ERR_STATE;
    m->dragging = false;
    value_dispatch(m);
    return uim_OK;
}

bool uim_value_model_is_dragging(const uim_ValueModel *m) {
    return m ? m->dragging : false;
}

bool uim_value_model_is_dirty(const uim_ValueModel *m) {
    if (!m) return false;
    return fabs(m->value - m->committed) > UIM_VALUE_MODEL_EPSILON;
}

uim_Result uim_value_model_get_value(const uim_ValueModel *m, double *out) {
    if (!m || !out) return uim_ERR_ARGUMENT;
    *out = m->value;
    return uim_OK;
}

uim_Result uim_value_model_get_committed(const uim_ValueModel *m, double *out) {
    if (!m || !out) return uim_ERR_ARGUMENT;
    *out = m->committed;
    return uim_OK;
}

uim_Result uim_value_model_get_default(const uim_ValueModel *m, double *out) {
    if (!m || !out) return uim_ERR_ARGUMENT;
    *out = m->default_value;
    return uim_OK;
}

uim_Result uim_value_model_get_range(const uim_ValueModel *m, double *out_min,
                                     double *out_max, double *out_step,
                                     int *out_precision) {
    if (!m || !out_min || !out_max || !out_step || !out_precision)
        return uim_ERR_ARGUMENT;
    *out_min = m->min_value;
    *out_max = m->max_value;
    *out_step = m->step;
    *out_precision = m->precision;
    return uim_OK;
}

uim_ValueSource uim_value_model_get_source(const uim_ValueModel *m) {
    return m ? m->source : uim_VALUE_SOURCE_PROGRAM;
}

uim_Result uim_value_model_set_slider_float(uim_ValueModel *m, float slider_value,
                                            uim_ValueSource source) {
    return uim_value_model_set_value(m, (double)slider_value, source);
}

uim_Result uim_value_model_get_slider_float(const uim_ValueModel *m, float *out) {
    double value;
    uim_Result result = uim_value_model_get_value(m, &value);
    if (result != uim_OK) return result;
    *out = (float)value;
    return uim_OK;
}

/* Strict grammar: optional sign, digits with one optional dot and digits,
 * optional exponent with required digits. Rejects partial decimals such as
 * "-", "0.", "." and "-." up front, then strtod + finite check. */
static bool parse_number(const char *text, size_t bytes, double *out_value) {
    size_t i = 0;
    size_t before = 0;
    size_t after = 0;
    bool dot = false;
    char buf[128];
    char *end = NULL;
    double parsed;
    if (bytes == 0 || bytes >= sizeof(buf)) return false;
    if (text[i] == '+' || text[i] == '-') i++;
    while (i < bytes && text[i] >= '0' && text[i] <= '9') { before++; i++; }
    if (i < bytes && text[i] == '.') {
        dot = true;
        i++;
        while (i < bytes && text[i] >= '0' && text[i] <= '9') { after++; i++; }
    }
    if (before + after == 0) return false;
    if (dot && after == 0) return false; /* reject "0." and "-." */
    if (i < bytes && (text[i] == 'e' || text[i] == 'E')) {
        size_t exp_digits = 0;
        i++;
        if (i < bytes && (text[i] == '+' || text[i] == '-')) i++;
        while (i < bytes && text[i] >= '0' && text[i] <= '9') { exp_digits++; i++; }
        if (exp_digits == 0) return false;
    }
    if (i != bytes) return false;
    memcpy(buf, text, bytes);
    buf[bytes] = '\0';
    parsed = strtod(buf, &end);
    if (end != buf + bytes || !isfinite(parsed)) return false;
    *out_value = parsed;
    return true;
}

uim_Result uim_value_model_parse_text(uim_ValueModel *m, const char *text, size_t bytes,
                                      double *out_value) {
    double parsed;
    uim_Result result;
    if (!m) return uim_ERR_ARGUMENT;
    if (m->guard) return uim_ERR_STATE;
    if (!text || bytes == 0) return uim_ERR_TYPE;
    if (!parse_number(text, bytes, &parsed)) return uim_ERR_TYPE;
    result = uim_value_model_set_value(m, parsed, uim_VALUE_SOURCE_USER);
    if (out_value != NULL) *out_value = m->value;
    return result;
}

uim_Result uim_value_model_add_listener(uim_ValueModel *m,
                                         uim_ValueModelListener listener, void *user) {
    size_t i;
    if (!m || !listener) return uim_ERR_ARGUMENT;
    if (m->guard) return uim_ERR_STATE;
    for (i = 0; i < UIM_VALUE_MODEL_MAX_LISTENERS; i++) {
        if (m->listeners[i] == listener && m->listener_user[i] == user)
            return uim_OK; /* idempotent */
    }
    for (i = 0; i < UIM_VALUE_MODEL_MAX_LISTENERS; i++) {
        if (m->listeners[i] == NULL) {
            m->listeners[i] = listener;
            m->listener_user[i] = user;
            return uim_OK;
        }
    }
    return uim_ERR_NOMEM;
}

uim_Result uim_value_model_remove_listener(uim_ValueModel *m,
                                           uim_ValueModelListener listener, void *user) {
    size_t i;
    if (!m || !listener) return uim_ERR_ARGUMENT;
    if (m->guard) return uim_ERR_STATE;
    for (i = 0; i < UIM_VALUE_MODEL_MAX_LISTENERS; i++) {
        if (m->listeners[i] == listener && m->listener_user[i] == user) {
            m->listeners[i] = NULL;
            m->listener_user[i] = NULL;
            return uim_OK;
        }
    }
    return uim_ERR_NOT_FOUND;
}
