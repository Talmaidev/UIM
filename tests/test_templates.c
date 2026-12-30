/* Template contract tests: each template builds ordinary UIM pages, stays
 * bilingual/theme-selectable, responds to sample interaction and keeps motion
 * state caller-owned. */
#include "uim_component_manager.h"
#include "uim_motion_queue.h"
#include "uim_templates.h"

#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL %d: %s\n", __LINE__, #cond); failures++; } } while (0)

static UIM_ComponentManager *new_manager(void) {
    UIM_ComponentManagerConfig cfg;
    UIM_ComponentManager *m = NULL;
    cfg.initial_node_capacity = 512u;
    cfg.initial_page_capacity = 16u;
    if (uim_component_manager_create(&cfg, &m) != uim_OK) return NULL;
    return m;
}

static uim_ComponentInstanceInfo comp_of(UIM_ComponentManager *m, uim_PageId page, const char *key) {
    uim_NodeId node = uim_NODE_INVALID;
    uim_ComponentInstanceInfo ci;
    memset(&ci, 0, sizeof(ci));
    if (uim_node_find_stable_key(m, page, key, &node) != uim_OK) return ci;
    if (uim_node_component_get_at(m, node, 0u, &ci) != uim_OK) memset(&ci, 0, sizeof(ci));
    return ci;
}

static double value_of(UIM_ComponentManager *m, uim_PageId page, const char *key) {
    uim_ComponentInstanceInfo ci = comp_of(m, page, key);
    uim_Value v;
    if (ci.instance_id == uim_COMPONENT_INSTANCE_INVALID) return -12345.0;
    if (uim_component_instance_get_property(m, ci.instance_id, uim_PROPERTY_VALUE, &v) != uim_OK)
        return -12345.0;
    return v.type == uim_VALUE_FLOAT64 ? v.as.real : (v.type == uim_VALUE_INT64 ? (double)v.as.integer : -12345.0);
}

static bool check_template(const char *name, int tpl, uim_ThemeMode mode, uim_TemplateLang lang) {
    UIM_ComponentManager *m = new_manager();
    uim_PageId entry = uim_PAGE_INVALID;
    uim_Result rc;
    size_t expect_pages = 0u, pages = 0u, nodes = 0u, i;
    const char *first_key = NULL;
    if (!m) return false;
    rc = tpl == 0 ? uim_template_build_combat(m, lang, mode, &entry) :
         tpl == 1 ? uim_template_build_anime(m, lang, mode, &entry) :
                    uim_template_build_card(m, lang, mode, &entry);
    printf("built %s rc=%d\n", name, (int)rc);
    CHECK(rc == uim_OK && entry != uim_PAGE_INVALID);
    if (rc != uim_OK || entry == uim_PAGE_INVALID) { uim_component_manager_destroy(m); return false; }
    while ((tpl == 0 ? uim_template_combat_page_manifest(expect_pages) :
            tpl == 1 ? uim_template_anime_page_manifest(expect_pages) :
                       uim_template_card_page_manifest(expect_pages)) != NULL) ++expect_pages;
    CHECK(uim_page_count(m, &pages) == uim_OK && pages == expect_pages);
    CHECK(uim_page_get_key(m, entry, &first_key) == uim_OK && first_key != NULL);
    if (tpl == 0) CHECK(strcmp(first_key, "combat_hud") == 0);
    if (tpl == 1) CHECK(strcmp(first_key, "anime_main") == 0);
    if (tpl == 2) CHECK(strcmp(first_key, "card_board") == 0);
    for (i = 0u; i < pages; ++i) {
        uim_PageId p = uim_PAGE_INVALID;
        size_t c = 0u;
        CHECK(uim_page_get_at(m, i, &p) == uim_OK);
        CHECK(uim_page_get_node_count(m, p, &c) == uim_OK && c >= 10u);
        nodes += c;
    }
    CHECK(nodes >= (tpl == 2 ? 100u : 150u));
    /* Root anchors to the requested viewport. */
    {
        uim_NodeId root = uim_NODE_INVALID;
        uim_NodeInfo info;
        CHECK(uim_page_resolve_layout(m, entry, 1920.0f, 1080.0f) == uim_OK);
        CHECK(uim_node_find_stable_key(m, entry, "root", &root) == uim_OK);
        CHECK(uim_node_get(m, root, &info) == uim_OK);
        CHECK(info.local_rect.width == 1920.0f && info.local_rect.height == 1080.0f);
    }
    printf("template %s mode=%d lang=%d pages=%zu nodes=%zu\n", name, (int)mode, (int)lang, pages, nodes);
    uim_component_manager_destroy(m);
    return true;
}

int main(void) {
    UIM_ComponentManager *m;
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("templates start\n");
    uim_PageId p = uim_PAGE_INVALID;
    char key[96];
    uim_Event ev;
    uim_Value v;
    uim_ComponentInstanceInfo ci;

    check_template("combat", 0, uim_THEME_DARK, uim_TEMPLATE_LANG_EN);
    check_template("combat", 0, uim_THEME_LIGHT, uim_TEMPLATE_LANG_ZH);
    check_template("anime", 1, uim_THEME_DARK, uim_TEMPLATE_LANG_ZH);
    check_template("anime", 1, uim_THEME_LIGHT, uim_TEMPLATE_LANG_EN);
    check_template("card", 2, uim_THEME_DARK, uim_TEMPLATE_LANG_EN);
    check_template("card", 2, uim_THEME_LIGHT, uim_TEMPLATE_LANG_ZH);

    /* Combat interaction + cooldown tick + layout + click miss */
    m = new_manager();
    CHECK(m != NULL);
    CHECK(uim_template_build_combat(m, uim_TEMPLATE_LANG_EN, uim_THEME_DARK, &p) == uim_OK);
    CHECK(uim_page_find(m, "combat_lobby", &p) == uim_OK);
    ci = comp_of(m, p, "lobby.ready_up");
    CHECK(ci.instance_id != uim_COMPONENT_INSTANCE_INVALID);
    CHECK(uim_template_click(m, p, 100.0f, 100.0f, key, sizeof(key)) == uim_OK);
    CHECK(strcmp(key, "lobby.ready_up") == 0);
    CHECK(uim_component_instance_get_property(m, ci.instance_id, uim_PROPERTY_CHECKED, &v) == uim_OK &&
          v.type == uim_VALUE_BOOL && !v.as.boolean);
    CHECK(uim_template_click(m, p, 300.0f, 100.0f, key, sizeof(key)) == uim_OK);
    CHECK(strcmp(key, "lobby.start") == 0);
    CHECK(uim_event_poll(m, &ev) == uim_OK && ev.type == uim_EVENT_ACTION && ev.action_id != 0u);
    uim_event_dispose(&ev);
    CHECK(uim_template_click(m, p, 500.0f, 100.0f, key, sizeof(key)) == uim_OK);
    CHECK(uim_template_click(m, p, 40.0f + 420.0f * 0.6f, 160.0f, key, sizeof(key)) == uim_OK);
    CHECK(strcmp(key, "lobby.tabs") == 0 && value_of(m, p, "lobby.tabs") == 2.0);
    CHECK(uim_template_click(m, p, 5.0f, 5.0f, key, sizeof(key)) == uim_ERR_NOT_FOUND);

    CHECK(uim_page_find(m, "combat_party", &p) == uim_OK);
    CHECK(uim_template_click(m, p, 40.0f + 160.0f, 466.0f + 11.0f, key, sizeof(key)) == uim_OK);
    CHECK(strcmp(key, "party.mic") == 0 && value_of(m, p, "party.mic") == 50.0);

    CHECK(uim_page_find(m, "combat_hud", &p) == uim_OK);
    {
        double before = value_of(m, p, "hud.cd.2");
        CHECK(before > 1.0);
        CHECK(uim_template_tick_cooldowns(m, p, 1.0f) == uim_OK);
        CHECK(value_of(m, p, "hud.cd.2") < before);
    }
    uim_component_manager_destroy(m);

    /* Anime tabs + wish action */
    m = new_manager();
    CHECK(m != NULL);
    CHECK(uim_template_build_anime(m, uim_TEMPLATE_LANG_ZH, uim_THEME_LIGHT, &p) == uim_OK);
    {
        uim_Theme tl;
        uim_Color sc;
        uint32_t want;
        uim_Value bg;
        CHECK(uim_theme_init(&tl, uim_THEME_LIGHT, 1.0f, 16.0f) == uim_OK);
        sc = tl.colors[uim_THEME_SURFACE];
        want = ((uint32_t)(sc.a * 255.0f + 0.5f) << 24) |
               ((uint32_t)(sc.r * 255.0f + 0.5f) << 16) |
               ((uint32_t)(sc.g * 255.0f + 0.5f) << 8) |
               (uint32_t)(sc.b * 255.0f + 0.5f);
        ci = comp_of(m, p, "root");
        CHECK(ci.instance_id != uim_COMPONENT_INSTANCE_INVALID);
        CHECK(uim_component_instance_get_property(m, ci.instance_id, uim_PROPERTY_BACKGROUND, &bg) == uim_OK &&
              bg.type == uim_VALUE_INT64 && (uint32_t)bg.as.integer == want);
    }
    CHECK(uim_page_find(m, "anime_inventory", &p) == uim_OK);
    CHECK(uim_template_click(m, p, 40.0f + 420.0f * 0.3f, 90.0f, key, sizeof(key)) == uim_OK);
    CHECK(strcmp(key, "inv.filter") == 0 && value_of(m, p, "inv.filter") == 1.0);
    CHECK(uim_page_find(m, "anime_wish", &p) == uim_OK);
    CHECK(uim_template_click(m, p, 950.0f, 200.0f, key, sizeof(key)) == uim_OK);
    CHECK(strcmp(key, "wish.x10") == 0);
    CHECK(uim_event_poll(m, &ev) == uim_OK && ev.type == uim_EVENT_ACTION);
    uim_event_dispose(&ev);
    uim_component_manager_destroy(m);

    /* Card board action + reveal motion queue */
    m = new_manager();
    CHECK(m != NULL);
    CHECK(uim_template_build_card(m, uim_TEMPLATE_LANG_EN, uim_THEME_DARK, &p) == uim_OK);
    CHECK(uim_template_click(m, p, 1100.0f, 630.0f, key, sizeof(key)) == uim_OK);
    CHECK(strcmp(key, "board.end_turn") == 0);
    CHECK(uim_event_poll(m, &ev) == uim_OK && ev.type == uim_EVENT_ACTION);
    uim_event_dispose(&ev);
    uim_component_manager_destroy(m);

    {
        uim_MotionQueue q;
        uim_TemplateReveal rv;
        memset(&rv, 0, sizeof(rv));
        uim_template_reveal_start(&q);
        uim_template_reveal_tick(&q, 0.1f, &rv);
        CHECK(rv.alpha > 0.0f && rv.alpha < 1.0f);
        CHECK(!rv.finished);
        uim_template_reveal_tick(&q, 0.2f, &rv);
        CHECK(rv.alpha == 1.0f && rv.scale >= 0.85f && rv.scale < 1.0f);
        CHECK(!rv.finished);
        uim_template_reveal_tick(&q, 1.0f, &rv);
        CHECK(rv.finished && rv.alpha == 1.0f && rv.scale == 1.0f && rv.lift == 0.0f);
    }

    if (failures == 0) {
        printf("OK: UIM templates (combat 7 pages, anime 6 pages, card 3 pages)\n");
        return 0;
    }
    printf("%d failure(s)\n", failures);
    return 1;
}