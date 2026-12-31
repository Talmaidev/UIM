#ifndef UIM_TEMPLATES_H
#define UIM_TEMPLATES_H
/* UIM template sample content.
 *
 * Templates are ordinary UIM pages/nodes/components built with the same core
 * targets as any product page: no genre logic in UIM core, no renderer hooks.
 * Typical use in a game/runtime host:
 *   create manager/registry -> uim_template_build_combat(...)
 *   bind page through RuntimeSession -> render with UIPageView/GL.
 * Interaction helpers below are sample host code: they mutate the component
 * value through the document manager and record actions through uim_user_action.
 */
#include "uim_component_registry.h"
#include "uim_theme.h"
#include "uim_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum uim_TemplateLang {
    uim_TEMPLATE_LANG_EN = 0,
    uim_TEMPLATE_LANG_ZH = 1
} uim_TemplateLang;

/* Builds every page of one template and returns the entry page id (first page
 * is the primary HUD/table/main screen). Existing manager/registry required. */
uim_Result uim_template_build_combat(UIM_ComponentManager *manager,
                                     uim_TemplateLang lang, uim_ThemeMode theme_mode,
                                     uim_PageId *out_entry_page);
uim_Result uim_template_build_anime(UIM_ComponentManager *manager,
                                    uim_TemplateLang lang, uim_ThemeMode theme_mode,
                                    uim_PageId *out_entry_page);
uim_Result uim_template_build_card(UIM_ComponentManager *manager,
                                   uim_TemplateLang lang, uim_ThemeMode theme_mode,
                                   uim_PageId *out_entry_page);
/* Tower defense template pages: td_hud (entry), td_build, td_tower, td_result. */
uim_Result uim_template_build_tower_defense(UIM_ComponentManager *manager,
                                            uim_TemplateLang lang, uim_ThemeMode theme_mode,
                                            uim_PageId *out_entry_page);

/* Sample interaction: hit-test visible nodes topmost-first. Buttons emit the
 * node action; toggles flip checked; sliders set value from x; tabs select the
 * segment under x; steppers +/- step. Returns uim_ERR_NOT_FOUND when nothing
 * interactive is hit. out_key (optional) receives the hit node stable key. */
uim_Result uim_template_click(UIM_ComponentManager *manager, uim_PageId page,
                              float x, float y, char *out_key, size_t out_key_cap);

/* Advance every cooldown-style progress node tagged with variant==2 by dt. */
uim_Result uim_template_tick_cooldowns(UIM_ComponentManager *manager, uim_PageId page,
                                       float dt);

/* Sample motion used by reward/reveal/card sequences. */
typedef struct uim_TemplateReveal {
    float alpha;
    float scale;
    float lift;
    bool finished;
} uim_TemplateReveal;

/* Start/advance a reward or card-reveal queue (alpha/scale/lift channels). */
void uim_template_reveal_start(void *queue_storage);
void uim_template_reveal_tick(void *queue_storage, float dt, uim_TemplateReveal *out);

const char *uim_template_combat_page_manifest(size_t index);
const char *uim_template_anime_page_manifest(size_t index);
const char *uim_template_card_page_manifest(size_t index);
const char *uim_template_tower_defense_page_manifest(size_t index);

/* Card board drag-and-drop targets: collects the static
 * board.slot.1..4 frames (drop slots, snap RECT, group 1) and board.card.1..5
 * frames (draggable cards, snap NONE) of the card_board page as uim_DropTarget
 * entries for use with uim_drag_drop_move/end. Returns uim_ERR_NOT_FOUND when
 * the page or a node is missing, uim_ERR_BUFFER when cap < 9. */
struct uim_DropTarget;
uim_Result uim_template_card_drag_targets(UIM_ComponentManager *manager, uim_PageId page,
                                          struct uim_DropTarget *out, size_t cap,
                                          size_t *out_count);

#ifdef __cplusplus
}
#endif
#endif /* UIM_TEMPLATES_H */