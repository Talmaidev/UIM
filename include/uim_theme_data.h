#ifndef UIM_THEME_DATA_H
#define UIM_THEME_DATA_H
/* uim_theme_data.h — `.zcstheme` data-level override of the uim_theme.h
 * vocabulary.
 *
 * Contract:
 * - Header-only atom `zcsr_uim_atom_theme_data` (depends on theme atom).
 * - Fixed-size `uim_ThemeData`, no heap allocation, no file IO.
 * - Parse is atomic: on any error `*out` is untouched and `err` carries code,
 *   1-based line and key.
 * - Values are written in 96 DPI logical pixels; uim_theme_init_with_data()
 *   multiplies them once by effective = host_dpi_scale * ui_scale.
 * - Merge is sparse at key level: preset from the highest layer that has one
 *   (user > project > fallback_mode), then project keys, then user keys.
 */
#include "uim_color.h"
#include "uim_theme.h"
#include "uim_types.h"

#include <math.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UIM_THEME_LINE_MAX 255u

typedef struct uim_ThemeDataError {
    uim_Result code;
    uint32_t line;
    char key[64];
} uim_ThemeDataError;

typedef struct uim_ThemeData {
    bool has_preset;
    uim_ThemeMode preset;
    bool has_ui_scale;
    bool has_base_font_px;
    uint32_t font_mask;   /* bit (1u << uim_ThemeFont) */
    uint32_t space_mask;  /* bit step index 0..6 */
    uint32_t radius_mask; /* bit (1u << uim_ThemeRadius) */
    uint32_t metric_mask; /* bit (1u << uim_ThemeMetric) */
    uint32_t color_mask;  /* bit (1u << uim_ThemeColor) */
    float ui_scale;
    float base_font_px;
    float fonts[uim_THEME_FONT_COUNT];
    float space[UIM_THEME_SPACE_STEPS];
    float radius[uim_THEME_RADIUS_COUNT];
    float metrics[uim_THEME_METRIC_COUNT];
    uim_Color colors[uim_THEME_COLOR_COUNT];
} uim_ThemeData;

/* ---- internal helpers ---------------------------------------------------- */

static inline void uim_theme_data__seterr(uim_ThemeDataError *err, uim_Result code,
                                          uint32_t line, const char *key,
                                          size_t key_len) {
    if (!err) return;
    err->code = code;
    err->line = line;
    if (key_len >= sizeof(err->key)) key_len = sizeof(err->key) - 1u;
    if (key && key_len > 0u) memcpy(err->key, key, key_len);
    err->key[key_len] = '\0';
}

static inline bool uim_theme__is_space(char c) {
    return c == ' ' || c == '\t';
}

/* Finite decimal number: [+-]? (digits [ '.' digits* ] | '.' digits)
 * ([eE][+-]?digits)?. Rejects NaN/Inf/hex/trailing junk. */
static inline bool uim_theme__parse_number(const char *s, size_t n, float *out) {
    size_t i = 0u;
    bool neg = false, any = false;
    double mant = 0.0, frac = 0.0, fscale = 1.0;
    long exp10 = 0;
    double value;
    if (!s || !out || n == 0u) return false;
    if (s[i] == '+' || s[i] == '-') {
        neg = (s[i] == '-');
        i++;
    }
    while (i < n && s[i] >= '0' && s[i] <= '9') {
        mant = mant * 10.0 + (double)(s[i] - '0');
        any = true;
        i++;
    }
    if (i < n && s[i] == '.') {
        i++;
        while (i < n && s[i] >= '0' && s[i] <= '9') {
            frac = frac * 10.0 + (double)(s[i] - '0');
            fscale *= 10.0;
            any = true;
            i++;
        }
    }
    if (!any) return false;
    if (i < n && (s[i] == 'e' || s[i] == 'E')) {
        int eneg = 0;
        bool edigit = false;
        i++;
        if (i < n && (s[i] == '+' || s[i] == '-')) {
            eneg = (s[i] == '-');
            i++;
        }
        while (i < n && s[i] >= '0' && s[i] <= '9') {
            if (exp10 < 10000) exp10 = exp10 * 10 + (long)(s[i] - '0');
            edigit = true;
            i++;
        }
        if (!edigit) return false;
        if (eneg) exp10 = -exp10;
    }
    if (i != n) return false;
    value = mant + frac / fscale;
    if (exp10 != 0) value *= pow(10.0, (double)exp10);
    if (neg) value = -value;
    if (!isfinite(value)) return false;
    if (value > 3.402823466e38 || value < -3.402823466e38) return false;
    *out = (float)value;
    return true;
}

static inline int uim_theme_data__role_from_name(const char *name, size_t n) {
    static const char *const names[uim_THEME_COLOR_COUNT] = {
        "surface", "surface_elevated", "surface_sunken", "border",
        "border_strong", "text", "text_muted", "text_inverse", "accent",
        "accent_hover", "accent_pressed", "on_accent", "danger", "success",
        "warning", "focus_ring", "overlay", "hover", "selected",
        "border_control", "text_disabled"
    };
    int i;
    for (i = 0; i < (int)uim_THEME_COLOR_COUNT; i++) {
        if (strlen(names[i]) == n && memcmp(names[i], name, n) == 0) return i;
    }
    return -1;
}

/* ---- parser -------------------------------------------------------------- */

static inline uim_Result uim_theme_data_parse(uim_ThemeData *out, const char *text,
                                              size_t len, uim_ThemeDataError *err) {
    uim_ThemeData parsed;
    size_t pos = 0u;
    uint32_t line_no = 0u;
    if (err) {
        err->code = uim_OK;
        err->line = 0u;
        err->key[0] = '\0';
    }
    if (!out || (!text && len > 0u)) {
        uim_theme_data__seterr(err, uim_ERR_ARGUMENT, 0u, "", 0u);
        return uim_ERR_ARGUMENT;
    }
    memset(&parsed, 0, sizeof(parsed));
    parsed.preset = uim_THEME_DARK;

    while (pos < len) {
        size_t start = pos;
        size_t end;
        size_t ls, le, vs, ve, eq, klen;
        const char *line;
        const char *key;
        const char *val;
        uim_Result rc = uim_OK;
        line_no++;
        while (pos < len && text[pos] != '\n') pos++;
        end = pos;
        if (pos < len && text[pos] == '\n') pos++;
        if (end > start && text[end - 1u] == '\r') end--;
        line = text + start;
        if (end - start > UIM_THEME_LINE_MAX) {
            uim_theme_data__seterr(err, uim_ERR_BUFFER, line_no, "", 0u);
            return uim_ERR_BUFFER;
        }
        /* trim leading / trailing whitespace */
        ls = 0u;
        le = end - start;
        while (ls < le && uim_theme__is_space(line[ls])) ls++;
        while (le > ls && uim_theme__is_space(line[le - 1u])) le--;
        if (ls == le) continue;
        if (line[ls] == '#' || (ls + 1u < le && line[ls] == '/' && line[ls + 1u] == '/'))
            continue;
        /* find '=' */
        eq = ls;
        while (eq < le && line[eq] != '=') eq++;
        if (eq >= le) {
            uim_theme_data__seterr(err, uim_ERR_ARGUMENT, line_no, line + ls, le - ls);
            return uim_ERR_ARGUMENT;
        }
        key = line + ls;
        klen = eq - ls;
        while (klen > 0u && uim_theme__is_space(key[klen - 1u])) klen--;
        vs = eq + 1u;
        while (vs < le && uim_theme__is_space(line[vs])) vs++;
        ve = le;
        while (ve > vs && uim_theme__is_space(line[ve - 1u])) ve--;
        val = line + vs;
        if (klen == 0u || ve == vs) {
            uim_theme_data__seterr(err, uim_ERR_ARGUMENT, line_no, key, klen);
            return uim_ERR_ARGUMENT;
        }
        if (klen == 6u && memcmp(key, "preset", 6u) == 0) {
            if (ve - vs == 4u && memcmp(val, "dark", 4u) == 0) {
                parsed.preset = uim_THEME_DARK;
                parsed.has_preset = true;
            } else if (ve - vs == 5u && memcmp(val, "light", 5u) == 0) {
                parsed.preset = uim_THEME_LIGHT;
                parsed.has_preset = true;
            } else {
                rc = uim_ERR_ARGUMENT;
            }
        } else if (klen == 8u && memcmp(key, "ui.scale", 8u) == 0) {
            float v;
            if (!uim_theme__parse_number(val, ve - vs, &v)) rc = uim_ERR_ARGUMENT;
            else if (!isfinite(v) || v < 0.5f || v > 3.0f) rc = uim_ERR_RANGE;
            else { parsed.ui_scale = v; parsed.has_ui_scale = true; }
        } else if (klen == 12u && memcmp(key, "font.body_px", 12u) == 0) {
            rc = uim_ERR_NOT_FOUND; /* removed key */
        } else if (klen == 12u && memcmp(key, "font.base_px", 12u) == 0) {
            float v;
            if (!uim_theme__parse_number(val, ve - vs, &v)) rc = uim_ERR_ARGUMENT;
            else if (v < 8.0f || v > 48.0f) rc = uim_ERR_RANGE;
            else {
                parsed.base_font_px = v;
                parsed.fonts[uim_THEME_FONT_BODY] = v;
                parsed.has_base_font_px = true;
                parsed.font_mask |= 1u << (unsigned)uim_THEME_FONT_BODY;
            }
        } else if (klen > 5u && memcmp(key, "font.", 5u) == 0) {
            const char *fk = key + 5u;
            size_t fl = klen - 5u;
            int role = -1;
            if (fl == 10u && memcmp(fk, "caption_px", 10u) == 0)
                role = (int)uim_THEME_FONT_CAPTION;
            else if (fl == 8u && memcmp(fk, "title_px", 8u) == 0)
                role = (int)uim_THEME_FONT_TITLE;
            else if (fl == 10u && memcmp(fk, "display_px", 10u) == 0)
                role = (int)uim_THEME_FONT_DISPLAY;
            if (role < 0) {
                rc = uim_ERR_NOT_FOUND;
            } else {
                float v;
                if (!uim_theme__parse_number(val, ve - vs, &v)) rc = uim_ERR_ARGUMENT;
                else if (v < 8.0f || v > 96.0f) rc = uim_ERR_RANGE;
                else {
                    parsed.fonts[role] = v;
                    parsed.font_mask |= 1u << (unsigned)role;
                }
            }
        } else if (klen == 11u && memcmp(key, "space.step", 10u) == 0 &&
                   key[10] >= '0' && key[10] <= '6') {
            size_t idx = (size_t)(key[10] - '0');
            float v;
            if (!uim_theme__parse_number(val, ve - vs, &v)) rc = uim_ERR_ARGUMENT;
            else if (v < 0.0f || v > 256.0f) rc = uim_ERR_RANGE;
            else {
                parsed.space[idx] = v;
                parsed.space_mask |= 1u << (unsigned)idx;
            }
        } else if (klen == 9u && memcmp(key, "radius.sm", 9u) == 0) {
            float v;
            if (!uim_theme__parse_number(val, ve - vs, &v)) rc = uim_ERR_ARGUMENT;
            else if (v < 0.0f || v > 128.0f) rc = uim_ERR_RANGE;
            else { parsed.radius[uim_THEME_RADIUS_SM] = v; parsed.radius_mask |= 1u << 0; }
        } else if (klen == 9u && memcmp(key, "radius.md", 9u) == 0) {
            float v;
            if (!uim_theme__parse_number(val, ve - vs, &v)) rc = uim_ERR_ARGUMENT;
            else if (v < 0.0f || v > 128.0f) rc = uim_ERR_RANGE;
            else { parsed.radius[uim_THEME_RADIUS_MD] = v; parsed.radius_mask |= 1u << 1; }
        } else if (klen == 9u && memcmp(key, "radius.lg", 9u) == 0) {
            float v;
            if (!uim_theme__parse_number(val, ve - vs, &v)) rc = uim_ERR_ARGUMENT;
            else if (v < 0.0f || v > 128.0f) rc = uim_ERR_RANGE;
            else { parsed.radius[uim_THEME_RADIUS_LG] = v; parsed.radius_mask |= 1u << 2; }
        } else if (klen > 7u && memcmp(key, "metric.", 7u) == 0) {
            int idx = -1;
            float lo = 0.0f, hi = 0.0f;
            const char *mk = key + 7u;
            size_t ml = klen - 7u;
            if (ml == 14u && memcmp(mk, "control_height", 14u) == 0) {
                idx = (int)uim_THEME_METRIC_CONTROL_HEIGHT; lo = 8.0f; hi = 128.0f;
            } else if (ml == 16u && memcmp(mk, "control_padding_x", 16u) == 0) {
                idx = (int)uim_THEME_METRIC_CONTROL_PADDING_X; lo = 0.0f; hi = 64.0f;
            } else if (ml == 10u && memcmp(mk, "row_height", 10u) == 0) {
                idx = (int)uim_THEME_METRIC_ROW_HEIGHT; lo = 8.0f; hi = 128.0f;
            } else if (ml == 3u && memcmp(mk, "gap", 3u) == 0) {
                idx = (int)uim_THEME_METRIC_GAP; lo = 0.0f; hi = 64.0f;
            }
            if (idx < 0) {
                rc = uim_ERR_NOT_FOUND;
            } else {
                float v;
                if (!uim_theme__parse_number(val, ve - vs, &v)) rc = uim_ERR_ARGUMENT;
                else if (v < lo || v > hi) rc = uim_ERR_RANGE;
                else {
                    parsed.metrics[idx] = v;
                    parsed.metric_mask |= 1u << (unsigned)idx;
                }
            }
        } else if (klen > 6u && memcmp(key, "color.", 6u) == 0) {
            int role = uim_theme_data__role_from_name(key + 6u, klen - 6u);
            if (role < 0) {
                rc = uim_ERR_NOT_FOUND;
            } else {
                char buf[16];
                size_t vl = ve - vs;
                uim_Color c;
                if (vl >= sizeof(buf)) {
                    rc = uim_ERR_ARGUMENT;
                } else {
                    memcpy(buf, val, vl);
                    buf[vl] = '\0';
                    if (uim_color_parse(buf, &c) != uim_OK) rc = uim_ERR_ARGUMENT;
                    else {
                        parsed.colors[role] = c;
                        parsed.color_mask |= 1u << (unsigned)role;
                    }
                }
            }
        } else {
            rc = uim_ERR_NOT_FOUND;
        }
        if (rc != uim_OK) {
            uim_theme_data__seterr(err, rc, line_no, key, klen);
            return rc;
        }
    }
    *out = parsed;
    return uim_OK;
}

/* ---- init with data ------------------------------------------------------ */

static inline void uim_theme_data__apply_scaled(uim_Theme *t, const uim_ThemeData *d,
                                                float effective) {
    unsigned i;
    if (!d) return;
    if (d->font_mask & (1u << (unsigned)uim_THEME_FONT_BODY)) {
        t->base_font_px = d->base_font_px;
    }
    for (i = 0u; i < (unsigned)uim_THEME_FONT_COUNT; i++) {
        if (d->font_mask & (1u << i)) t->fonts[i] = d->fonts[i] * effective;
    }
    for (i = 0u; i < UIM_THEME_SPACE_STEPS; i++) {
        if (d->space_mask & (1u << i)) t->space[i] = d->space[i] * effective;
    }
    for (i = 0u; i < (unsigned)uim_THEME_RADIUS_COUNT; i++) {
        if (d->radius_mask & (1u << i)) t->radius[i] = d->radius[i] * effective;
    }
    for (i = 0u; i < (unsigned)uim_THEME_METRIC_COUNT; i++) {
        if (d->metric_mask & (1u << i)) t->metrics[i] = d->metrics[i] * effective;
    }
    for (i = 0u; i < (unsigned)uim_THEME_COLOR_COUNT; i++) {
        if (d->color_mask & (1u << i)) t->colors[i] = d->colors[i];
    }
}

/* fallback_mode is used when neither layer carries preset=. ui.scale defaults
 * to 1.0, base font to the base_font_px argument; out-of-range parameters are
 * clamped per uim_theme_init_scaled and reported as uim_ERR_RANGE. */
static inline uim_Result uim_theme_init_with_data(uim_Theme *t, uim_ThemeMode fallback_mode,
                                                  float host_dpi_scale, float base_font_px,
                                                  const uim_ThemeData *project,
                                                  const uim_ThemeData *user) {
    float dpi, ui = 1.0f, base, effective;
    uim_ThemeMode mode;
    uim_Result rc;
    bool clamped = false;
    if (!t || !isfinite(host_dpi_scale) || !isfinite(base_font_px)) return uim_ERR_ARGUMENT;
    if (fallback_mode != uim_THEME_DARK && fallback_mode != uim_THEME_LIGHT)
        return uim_ERR_ARGUMENT;
    dpi = host_dpi_scale;
    if (dpi < 0.5f) { dpi = 0.5f; clamped = true; }
    if (dpi > 4.0f) { dpi = 4.0f; clamped = true; }
    if (user && user->has_ui_scale) ui = user->ui_scale;
    else if (project && project->has_ui_scale) ui = project->ui_scale;
    if (!isfinite(ui)) return uim_ERR_ARGUMENT;
    if (ui < 0.5f) { ui = 0.5f; clamped = true; }
    if (ui > 3.0f) { ui = 3.0f; clamped = true; }
    base = base_font_px;
    if (user && user->has_base_font_px) base = user->base_font_px;
    else if (project && project->has_base_font_px) base = project->base_font_px;
    if (!isfinite(base)) return uim_ERR_ARGUMENT;
    if (base < 8.0f) { base = 8.0f; clamped = true; }
    if (base > 48.0f) { base = 48.0f; clamped = true; }
    if (user && user->has_preset) mode = user->preset;
    else if (project && project->has_preset) mode = project->preset;
    else mode = fallback_mode;
    if (mode != uim_THEME_DARK && mode != uim_THEME_LIGHT) return uim_ERR_ARGUMENT;

    rc = uim_theme_init_scaled(t, mode, dpi, ui, base);
    if (rc == uim_ERR_ARGUMENT) return rc;
    if (rc == uim_ERR_RANGE) clamped = true;

    effective = dpi * ui;
    uim_theme_data__apply_scaled(t, project, effective);
    uim_theme_data__apply_scaled(t, user, effective);
    return clamped ? uim_ERR_RANGE : uim_OK;
}

#ifdef __cplusplus
}
#endif
#endif /* UIM_THEME_DATA_H */
