/* test_templates_host.c — uim_template_click delegates to uim_widget_host and
 * produces identical keys/properties to the historical template click path. */
#include "uim_component_manager.h"
#include "uim_templates.h"
#include "uim_text_layout.h"
#include "uim_widget_host.h"

#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL %d: %s\n", __LINE__, #cond); failures++; } } while (0)

static float host_measure_advance(void *user, uint32_t codepoint) {
    (void)user;
    return codepoint > 0x2E80u ? 12.0f : 6.0f;
}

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

static bool checked_of(UIM_ComponentManager *m, uim_PageId page, const char *key) {
    uim_ComponentInstanceInfo ci = comp_of(m, page, key);
    uim_Value v;
    if (ci.instance_id == uim_COMPONENT_INSTANCE_INVALID) return false;
    if (uim_component_instance_get_property(m, ci.instance_id, uim_PROPERTY_CHECKED, &v) != uim_OK)
        return false;
    return v.type == uim_VALUE_BOOL ? v.as.boolean : false;
}

int main(void) {
    UIM_ComponentManager *m = NULL, *m2 = NULL;
    uim_PageId p = uim_PAGE_INVALID, p2 = uim_PAGE_INVALID;
    char k1[96], k2[96];
    uim_WidgetHost host;

    setvbuf(stdout, NULL, _IONBF, 0);
    printf("templates host test start\n");

    /* Combat: toggle, action button, tabs. */
    m = new_manager();
    m2 = new_manager();
    CHECK(m && m2);
    if (!m || !m2) return 1;
    CHECK(uim_template_build_combat(m, uim_TEMPLATE_LANG_EN, uim_THEME_DARK, &p) == uim_OK);
    CHECK(uim_template_build_combat(m2, uim_TEMPLATE_LANG_EN, uim_THEME_DARK, &p2) == uim_OK);
    CHECK(uim_page_find(m, "combat_lobby", &p) == uim_OK);
    CHECK(uim_page_find(m2, "combat_lobby", &p2) == uim_OK);
    CHECK(uim_widget_host_init(&host, m, p) == uim_OK);
    CHECK(uim_widget_host_click(&host, 100.0f, 100.0f, k1, sizeof(k1)) == uim_OK);
    CHECK(uim_template_click(m2, p2, 100.0f, 100.0f, k2, sizeof(k2)) == uim_OK);
    CHECK(strcmp(k1, k2) == 0 && strcmp(k1, "lobby.ready_up") == 0);
    CHECK(checked_of(m, p, "lobby.ready_up") == checked_of(m2, p2, "lobby.ready_up"));
    CHECK(uim_widget_host_click(&host, 300.0f, 100.0f, k1, sizeof(k1)) == uim_OK);
    CHECK(uim_template_click(m2, p2, 300.0f, 100.0f, k2, sizeof(k2)) == uim_OK);
    CHECK(strcmp(k1, k2) == 0 && strcmp(k1, "lobby.start") == 0);
    CHECK(uim_widget_host_click(&host, 40.0f + 420.0f * 0.6f, 160.0f, k1, sizeof(k1)) == uim_OK);
    CHECK(uim_template_click(m2, p2, 40.0f + 420.0f * 0.6f, 160.0f, k2, sizeof(k2)) == uim_OK);
    CHECK(strcmp(k1, k2) == 0 && strcmp(k1, "lobby.tabs") == 0);
    CHECK(value_of(m, p, "lobby.tabs") == value_of(m2, p2, "lobby.tabs"));
    CHECK(uim_widget_host_click(&host, 5.0f, 5.0f, k1, sizeof(k1)) == uim_ERR_NOT_FOUND);
    uim_widget_host_shutdown(&host);
    uim_component_manager_destroy(m);
    uim_component_manager_destroy(m2);

    /* Anime: tabs hit. */
    m = new_manager();
    m2 = new_manager();
    CHECK(m && m2);
    if (!m || !m2) return 1;
    CHECK(uim_template_build_anime(m, uim_TEMPLATE_LANG_EN, uim_THEME_DARK, &p) == uim_OK);
    CHECK(uim_template_build_anime(m2, uim_TEMPLATE_LANG_EN, uim_THEME_DARK, &p2) == uim_OK);
    CHECK(uim_page_find(m, "anime_inventory", &p) == uim_OK);
    CHECK(uim_page_find(m2, "anime_inventory", &p2) == uim_OK);
    CHECK(uim_widget_host_init(&host, m, p) == uim_OK);
    CHECK(uim_widget_host_click(&host, 40.0f + 420.0f * 0.3f, 90.0f, k1, sizeof(k1)) == uim_OK);
    CHECK(uim_template_click(m2, p2, 40.0f + 420.0f * 0.3f, 90.0f, k2, sizeof(k2)) == uim_OK);
    CHECK(strcmp(k1, k2) == 0 && strcmp(k1, "inv.filter") == 0);
    CHECK(value_of(m, p, "inv.filter") == value_of(m2, p2, "inv.filter"));
    uim_widget_host_shutdown(&host);
    uim_component_manager_destroy(m);
    uim_component_manager_destroy(m2);

    /* Card: end-turn action button. */
    m = new_manager();
    m2 = new_manager();
    CHECK(m && m2);
    if (!m || !m2) return 1;
    CHECK(uim_template_build_card(m, uim_TEMPLATE_LANG_EN, uim_THEME_DARK, &p) == uim_OK);
    CHECK(uim_template_build_card(m2, uim_TEMPLATE_LANG_EN, uim_THEME_DARK, &p2) == uim_OK);
    CHECK(uim_widget_host_init(&host, m, p) == uim_OK);
    CHECK(uim_widget_host_click(&host, 1100.0f, 630.0f, k1, sizeof(k1)) == uim_OK);
    CHECK(uim_template_click(m2, p2, 1100.0f, 630.0f, k2, sizeof(k2)) == uim_OK);
    CHECK(strcmp(k1, k2) == 0 && strcmp(k1, "board.end_turn") == 0);
    uim_widget_host_shutdown(&host);
    uim_component_manager_destroy(m);
    uim_component_manager_destroy(m2);

    /* Tower defense: button action parity. */
    m = new_manager();
    m2 = new_manager();
    CHECK(m && m2);
    if (!m || !m2) return 1;
    CHECK(uim_template_build_tower_defense(m, uim_TEMPLATE_LANG_EN, uim_THEME_DARK, &p) == uim_OK);
    CHECK(uim_template_build_tower_defense(m2, uim_TEMPLATE_LANG_EN, uim_THEME_DARK, &p2) == uim_OK);
    CHECK(uim_widget_host_init(&host, m, p) == uim_OK);
    CHECK(uim_widget_host_click(&host, 1168.0f, 678.0f, k1, sizeof(k1)) == uim_OK);
    CHECK(uim_template_click(m2, p2, 1168.0f, 678.0f, k2, sizeof(k2)) == uim_OK);
    CHECK(strcmp(k1, k2) == 0 && strcmp(k1, "td.hud.next_wave") == 0);
    uim_widget_host_shutdown(&host);
    uim_component_manager_destroy(m);
    uim_component_manager_destroy(m2);

    /* Focus Tab + Enter activation through the host on combat_lobby. */
    m = new_manager();
    CHECK(m != NULL);
    if (!m) return 1;
    CHECK(uim_template_build_combat(m, uim_TEMPLATE_LANG_EN, uim_THEME_DARK, &p) == uim_OK);
    CHECK(uim_page_find(m, "combat_lobby", &p) == uim_OK);
    CHECK(uim_widget_host_init(&host, m, p) == uim_OK);
    {
        bool consumed = false;
        CHECK(uim_widget_host_key(&host, UIM_KEY_TAB, false, false, false, &consumed) == uim_OK && consumed);
        CHECK(uim_widget_host_key(&host, UIM_KEY_ENTER, false, false, false, &consumed) == uim_OK && consumed);
        CHECK(uim_widget_host_key(&host, UIM_KEY_TAB, true, false, false, &consumed) == uim_OK);
    }
    uim_widget_host_shutdown(&host);
    uim_component_manager_destroy(m);

    /* CJK label measurement through uim_text_layout. */
    {
        float width = 0.0f;
        CHECK(uim_text_measure("\xE4\xB8\xAD\xE6\x96\x87", 6u, host_measure_advance, NULL,
                               &width) == uim_OK && width > 0.0f);
    }

    if (failures == 0) {
        printf("OK: templates host delegation parity\n");
        return 0;
    }
    printf("templates_host: %d check(s) failed\n", failures);
    return 1;
}
