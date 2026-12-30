#ifndef UIM_THEME_EXTERNAL_H
#define UIM_THEME_EXTERNAL_H
/* uim_theme_external.h — reserved external color-role mapping.
 *
 * Only the two built-in presets are editable themes. Hosts that consume
 * VS Code theme JSON or VS2026 .vstheme files map their known color keys onto
 * UIM semantic roles and then call uim_theme_apply_role(). No theme editor and
 * no second token vocabulary exists here; code highlight roles stay host-only.
 */
#include "uim_theme.h"

#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum uim_ExternalThemeSource {
    uim_EXT_THEME_VSCODE = 0,
    uim_EXT_THEME_VS2026
} uim_ExternalThemeSource;

typedef struct uim_ExternalColorToken {
    const char *key;          /* VS Code color id or VS2026 token name */
    uim_ThemeColor role;
} uim_ExternalColorToken;

static inline uim_Result uim_theme_external_map_key(uim_ExternalThemeSource source,
                                                    const char *key,
                                                    uim_ThemeColor *out_role) {
    static const uim_ExternalColorToken vscode[] = {
        { "editor.background",               uim_THEME_SURFACE },
        { "sideBar.background",              uim_THEME_SURFACE_SUNKEN },
        { "editor.foreground",               uim_THEME_TEXT },
        { "foreground",                      uim_THEME_TEXT },
        { "descriptionForeground",           uim_THEME_TEXT_MUTED },
        { "disabledForeground",              uim_THEME_TEXT_DISABLED },
        { "panel.border",                    uim_THEME_BORDER },
        { "editorWidget.border",             uim_THEME_BORDER_CONTROL },
        { "focusBorder",                     uim_THEME_FOCUS_RING },
        { "list.hoverBackground",            uim_THEME_HOVER },
        { "list.activeSelectionBackground",  uim_THEME_SELECTED },
        { "button.background",               uim_THEME_ACCENT },
        { "button.hoverBackground",          uim_THEME_ACCENT_HOVER },
        { "button.foreground",               uim_THEME_ON_ACCENT },
        { "errorForeground",                 uim_THEME_DANGER },
        { "testing.iconPassed",              uim_THEME_SUCCESS },
        { "editorWarning.foreground",        uim_THEME_WARNING },
        { "menu.background",                 uim_THEME_SURFACE_ELEVATED }
    };
    static const uim_ExternalColorToken vs2026[] = {
        { "EnvironmentBackground",           uim_THEME_SURFACE },
        { "EnvironmentForeground",           uim_THEME_TEXT },
        { "PanelSeparator",                  uim_THEME_BORDER },
        { "ControlBorder",                   uim_THEME_BORDER_CONTROL },
        { "ControlFocus",                    uim_THEME_FOCUS_RING },
        { "ButtonBackground",                uim_THEME_ACCENT },
        { "ButtonHoverBackground",           uim_THEME_ACCENT_HOVER },
        { "ButtonText",                      uim_THEME_ON_ACCENT },
        { "SelectionBackground",             uim_THEME_SELECTED },
        { "HoverBackground",                 uim_THEME_HOVER },
        { "DisabledText",                    uim_THEME_TEXT_DISABLED },
        { "ErrorText",                       uim_THEME_DANGER }
    };
    const uim_ExternalColorToken *table;
    size_t n, i;
    if (!key || !out_role) return uim_ERR_ARGUMENT;
    if (source == uim_EXT_THEME_VS2026) {
        table = vs2026; n = sizeof(vs2026) / sizeof(vs2026[0]);
    } else if (source == uim_EXT_THEME_VSCODE) {
        table = vscode; n = sizeof(vscode) / sizeof(vscode[0]);
    } else {
        return uim_ERR_ARGUMENT;
    }
    for (i = 0u; i < n; ++i) {
        if (strcmp(table[i].key, key) == 0) {
            *out_role = table[i].role;
            return uim_OK;
        }
    }
    return uim_ERR_NOT_FOUND;
}

/* Apply one mapped color without changing the active mode/preset. */
static inline uim_Result uim_theme_external_apply_color(uim_Theme *theme,
                                                        const char *key,
                                                        uim_ExternalThemeSource source,
                                                        uim_Color color) {
    uim_ThemeColor role;
    uim_Result rc;
    if (!theme || !isfinite(color.r) || !isfinite(color.g) || !isfinite(color.b) ||
        !isfinite(color.a) || color.r < 0.0f || color.r > 1.0f || color.g < 0.0f ||
        color.g > 1.0f || color.b < 0.0f || color.b > 1.0f || color.a < 0.0f ||
        color.a > 1.0f)
        return uim_ERR_ARGUMENT;
    rc = uim_theme_external_map_key(source, key, &role);
    if (rc != uim_OK) return rc;
    theme->colors[role] = color;
    return uim_OK;
}

/* Parse one "key=#RRGGBB" line (whitespace trimmed, "//" comments ignored)
 * and apply it. Hosts feed parsed JSON key/value pairs; this keeps the mapper
 * file-format independent. */
static inline uim_Result uim_theme_external_apply_line(uim_Theme *theme,
                                                       const char *line,
                                                       uim_ExternalThemeSource source) {
    char key[96];
    char hex[12];
    size_t len = 0u, i, klen;
    const char *p;
    uim_Color color;
    if (!theme || !line) return uim_ERR_ARGUMENT;
    while (*line == ' ' || *line == '\t') ++line;
    if (*line == '\0' || (line[0] == '/' && line[1] == '/')) return uim_ERR_ARGUMENT;
    p = strchr(line, '=');
    if (!p) return uim_ERR_ARGUMENT;
    klen = (size_t)(p - line);
    while (klen > 0u && (line[klen - 1u] == ' ' || line[klen - 1u] == '\t')) --klen;
    if (klen == 0u || klen >= sizeof(key)) return uim_ERR_ARGUMENT;
    for (i = 0u; i < klen; ++i) key[i] = line[i];
    key[klen] = '\0';
    ++p;
    while (*p == ' ' || *p == '\t' || *p == '"') ++p;
    while (len < sizeof(hex) - 1u && p[len] != '\0' && p[len] != '"' &&
           p[len] != ' ' && p[len] != '\t' && p[len] != '\r' && p[len] != '\n') {
        hex[len] = p[len];
        ++len;
    }
    hex[len] = '\0';
    if (uim_color_parse(hex, &color) != uim_OK) return uim_ERR_ARGUMENT;
    return uim_theme_external_apply_color(theme, key, source, color);
}

#ifdef __cplusplus
}
#endif
#endif /* UIM_THEME_EXTERNAL_H */