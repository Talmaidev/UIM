/* Template paint-path contract: every template page must translate
 * through UIM document -> UIPageView -> uim_page_render -> engine Paint with a
 * non-empty, clip-balanced command buffer at 1080p/1440p/4K sizes and DPR
 * 1.0/1.25/1.5 in Dark and Light. No GL context is required for this stage. */
#include "uim_component_manager.h"
#include "uim_page_view.h"
#include "uim_templates.h"

#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL %d: %s\n", __LINE__, #cond); failures++; } } while (0)

static int build_and_scan(uim_TemplateLang lang, uim_ThemeMode mode, int tpl, size_t page_index,
                          const char *key, int w, int h, float dpi) {
    UIM_ComponentManagerConfig cfg;
    UIM_ComponentManager *m = NULL;
    UIM_ComponentManager *old = NULL;
    (void)old;
    uim_PageId entry = uim_PAGE_INVALID, page = uim_PAGE_INVALID;
    UIPageView *view = NULL;
    zcsr_paint_buffer *buf = NULL;
    zcsr_paint_target target;
    size_t i, n = 0u, cmd_count;
    int depth = 0, max_depth = 0, text_cmds = 0;
    memset(&cfg, 0, sizeof(cfg));
    cfg.initial_node_capacity = 512u;
    cfg.initial_page_capacity = 16u;
    if (uim_component_manager_create(&cfg, &m) != uim_OK) return 0;
    if ((tpl == 0 ? uim_template_build_combat(m, lang, mode, &entry) :
         tpl == 1 ? uim_template_build_anime(m, lang, mode, &entry) :
         tpl == 2 ? uim_template_build_card(m, lang, mode, &entry) :
                    uim_template_build_tower_defense(m, lang, mode, &entry)) != uim_OK) {
        uim_component_manager_destroy(m);
        return 0;
    }
    if (uim_page_find(m, key, &page) != uim_OK) {
        uim_component_manager_destroy(m);
        return 0;
    }
    view = uipage_view_create();
    if (!view) { uim_component_manager_destroy(m); return 0; }
    (void)uipage_view_set_dpi_scale(view, dpi);
    if (!uipage_view_build_paint(view, m, page, 0, 0, w, h, &buf, &target)) {
        uipage_view_destroy(view); uim_component_manager_destroy(m); return 0;
    }
    cmd_count = buf ? zcsr_paint_command_count(buf) : 0u;
    for (i = 0u; i < cmd_count; ++i) {
        zcsr_paint_command cmd;
        if (zcsr_paint_get_command(buf, i, &cmd) != ZCSR_OK) { failures++; break; }
        if (cmd.type == ZCSR_PAINT_CMD_CLIP_PUSH) { depth++; if (depth > max_depth) max_depth = depth; }
        else if (cmd.type == ZCSR_PAINT_CMD_CLIP_POP) { depth--; }
        else if (cmd.type == ZCSR_PAINT_CMD_TEXT) text_cmds++;
    }
    if (cmd_count < 20u) { printf("FAIL %s@%dx%d dpi=%.2f low commands %zu\n", key, w, h, dpi, cmd_count); failures++; }
    if (depth != 0) { printf("FAIL %s@%dx%d dpi=%.2f unbalanced clip depth %d\n", key, w, h, dpi, depth); failures++; }
    if (max_depth > 0 && max_depth > 8) { printf("FAIL %s clip depth %d\n", key, max_depth); failures++; }
    if (text_cmds < 3) { printf("FAIL %s@%dx%d text commands %d\n", key, w, h, text_cmds); failures++; }
    uipage_view_destroy(view);
    uim_component_manager_destroy(m);
    return 1;
}

int main(void) {
    static const int sizes[3][2] = { { 1920, 1080 }, { 2560, 1440 }, { 3840, 2160 } };
    static const float dpis[3] = { 1.0f, 1.25f, 1.5f };
    static const uim_ThemeMode modes[2] = { uim_THEME_DARK, uim_THEME_LIGHT };
    static const uim_TemplateLang langs[2] = { uim_TEMPLATE_LANG_EN, uim_TEMPLATE_LANG_ZH };
    int tpl, mi; size_t s, pi, n;
    int checked = 0;
    (void)build_and_scan;
    for (tpl = 0; tpl < 4; ++tpl) {
        for (pi = 0u; ; ++pi) {
            const char *key = tpl == 0 ? uim_template_combat_page_manifest(pi) :
                              tpl == 1 ? uim_template_anime_page_manifest(pi) :
                              tpl == 2 ? uim_template_card_page_manifest(pi) :
                                         uim_template_tower_defense_page_manifest(pi);
            if (!key) break;
            for (s = 0u; s < 3u; ++s) {
                for (mi = 0; mi < 2; ++mi) {
                    uim_ThemeMode mode = modes[mi];
                    uim_TemplateLang lang = langs[(pi + s + (size_t)mi) % 2u];
                    float dpi = (s == 0u) ? dpis[0] : dpis[s];
                    if (!build_and_scan(lang, mode, tpl, pi, key, sizes[s][0], sizes[s][1], dpi)) {
                        printf("FAIL build/translate %s\n", key); failures++;
                    }
                    checked++;
                }
            }
        }
    }
    n = (size_t)checked;
    printf("templates paint: %d page renders checked (4 templates, 3 resolutions, DPR 1/1.25/1.5, Dark/Light, EN/ZH)\n", checked);
    if (failures == 0) { printf("OK: template pages through UIM->Paint\n"); return 0; }
    printf("%d failure(s)\n", failures);
    return 1;
}