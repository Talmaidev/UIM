/* UIM template sample content. All pages are built exclusively from the public
 * UIM document/component API; no engine/editor headers are included here. */
#include "uim_templates.h"
#include "uim_drag_drop.h"

#include "uim_composites.h"
#include "uim_motion_queue.h"
#include "uim_virtual_grid.h"

#include <stdio.h>
#include <string.h>

typedef struct TplCtx {
    UIM_ComponentManager *m;
    uim_PageId page;
    uim_NodeId root;
    uim_TemplateLang lang;
    uim_ThemeMode mode;
    unsigned node_seq;
    unsigned action_seq;
    uint32_t surface, elevated, hover, selected, border;
    uint32_t text, muted, accent, on_accent, danger, success, warning;
} TplCtx;

static const char *L(const TplCtx *c, const char *en, const char *zh) {
    return c->lang == uim_TEMPLATE_LANG_ZH ? zh : en;
}

static float t_unit(float v) {
    if (v < 0.0f) return 0.0f;
    if (v > 1.0f) return 1.0f;
    return v;
}

static uint32_t pack_color(uim_Color c) {
    uint32_t a = (uint32_t)(t_unit(c.a) * 255.0f + 0.5f);
    uint32_t r = (uint32_t)(t_unit(c.r) * 255.0f + 0.5f);
    uint32_t g = (uint32_t)(t_unit(c.g) * 255.0f + 0.5f);
    uint32_t b = (uint32_t)(t_unit(c.b) * 255.0f + 0.5f);
    return (a << 24) | (r << 16) | (g << 8) | b;
}

static void t_colors(TplCtx *c, uim_ThemeMode mode) {
    uim_Theme th;
    (void)uim_theme_init(&th, mode, 1.0f, 16.0f);
    c->surface   = pack_color(th.colors[uim_THEME_SURFACE]);
    c->elevated  = pack_color(th.colors[uim_THEME_SURFACE_ELEVATED]);
    c->hover     = pack_color(th.colors[uim_THEME_HOVER]);
    c->selected  = pack_color(th.colors[uim_THEME_SELECTED]);
    c->border    = pack_color(th.colors[uim_THEME_BORDER_CONTROL]);
    c->text      = pack_color(th.colors[uim_THEME_TEXT]);
    c->muted     = pack_color(th.colors[uim_THEME_TEXT_MUTED]);
    c->accent    = pack_color(th.colors[uim_THEME_ACCENT]);
    c->on_accent = pack_color(th.colors[uim_THEME_ON_ACCENT]);
    c->danger    = pack_color(th.colors[uim_THEME_DANGER]);
    c->success   = pack_color(th.colors[uim_THEME_SUCCESS]);
    c->warning   = pack_color(th.colors[uim_THEME_WARNING]);
}

static void ps(UIM_ComponentManager *m, uim_ComponentInstanceId in, uim_PropertyId p, const char *s) {
    (void)uim_component_instance_set_property(m, in, p, uim_value_string(s, strlen(s)));
}
static void pi(UIM_ComponentManager *m, uim_ComponentInstanceId in, uim_PropertyId p, int64_t v) {
    (void)uim_component_instance_set_property(m, in, p, uim_value_int(v));
}
static void pf(UIM_ComponentManager *m, uim_ComponentInstanceId in, uim_PropertyId p, double v) {
    (void)uim_component_instance_set_property(m, in, p, uim_value_float(v));
}
static void pb(UIM_ComponentManager *m, uim_ComponentInstanceId in, uim_PropertyId p, bool v) {
    (void)uim_component_instance_set_property(m, in, p, uim_value_bool(v));
}

static uim_NodeId t_node(TplCtx *c, const char *key, uim_ComponentTypeId type,
                         float x, float y, float w, float h, int z,
                         uim_ComponentInstanceId *out_inst) {
    char auto_key[48];
    uim_NodeDesc d;
    uim_NodeId id = uim_NODE_INVALID;
    uim_ComponentInstanceId inst = uim_COMPONENT_INSTANCE_INVALID;
    if (out_inst) *out_inst = uim_COMPONENT_INSTANCE_INVALID;
    if (key == NULL) {
        (void)snprintf(auto_key, sizeof(auto_key), "n%04u", ++c->node_seq);
        key = auto_key;
    }
    memset(&d, 0, sizeof(d));
    d.stable_key = key;
    d.page_id = c->page;
    d.parent_id = c->root;
    d.local_rect.x = x; d.local_rect.y = y; d.local_rect.width = w; d.local_rect.height = h;
    d.visible = true;
    d.enabled = true;
    d.z_order = z;
    if (uim_node_create(c->m, &d, &id) != uim_OK) return uim_NODE_INVALID;
    if (type != 0u) {
        if (uim_component_instance_attach(c->m, id, type, 1u, &inst) != uim_OK)
            return uim_NODE_INVALID;
    }
    if (out_inst) *out_inst = inst;
    return id;
}

static void t_anchor(TplCtx *c, uim_NodeId id, uim_Rect r,
                     float ax0, float ay0, float ax1, float ay1) {
    uim_LayoutConstraints lc;
    memset(&lc, 0, sizeof(lc));
    lc.enabled = true;
    lc.anchor_min_x = ax0; lc.anchor_min_y = ay0;
    lc.anchor_max_x = ax1; lc.anchor_max_y = ay1;
    lc.offset_left = r.x - 1280.0f * ax0;
    lc.offset_top = r.y - 720.0f * ay0;
    lc.offset_right = 1280.0f * ax1 - (r.x + r.width);
    lc.offset_bottom = 720.0f * ay1 - (r.y + r.height);
    (void)uim_node_set_layout_constraints(c->m, id, lc);
}

static uim_NodeId t_panel(TplCtx *c, const char *key, float x, float y, float w, float h,
                          int z, uint32_t bg) {
    uim_ComponentInstanceId in;
    uim_NodeId id = t_node(c, key, uim_COMPONENT_PANEL, x, y, w, h, z, &in);
    if (id) pi(c->m, in, uim_PROPERTY_BACKGROUND, (int64_t)bg);
    return id;
}

static uim_NodeId t_label_style(TplCtx *c, const char *key, float x, float y, float w, float h,
                                int z, const char *text, uint32_t color, double size, int align) {
    uim_ComponentInstanceId in;
    uim_NodeId id = t_node(c, key, uim_COMPONENT_LABEL, x, y, w, h, z, &in);
    if (!id) return id;
    ps(c->m, in, uim_PROPERTY_TEXT, text);
    pi(c->m, in, uim_PROPERTY_COLOR, (int64_t)color);
    pf(c->m, in, uim_PROPERTY_FONT_SIZE, size);
    pi(c->m, in, (uim_PropertyId)8, align);
    return id;
}
#define t_label(c,k,x,y,w,h,z,txt) t_label_style((c),(k),(x),(y),(w),(h),(z),(txt),(c)->text,15.0,0)

static uim_NodeId t_rich(TplCtx *c, const char *key, float x, float y, float w, float h,
                         int z, const char *markup, uint32_t color, double size) {
    uim_ComponentInstanceId in;
    uim_NodeId id = t_node(c, key, uim_COMPONENT_RICH_TEXT, x, y, w, h, z, &in);
    if (!id) return id;
    ps(c->m, in, uim_PROPERTY_TEXT, markup);
    pi(c->m, in, uim_PROPERTY_COLOR, (int64_t)color);
    pf(c->m, in, uim_PROPERTY_FONT_SIZE, size);
    return id;
}

static uim_NodeId t_button(TplCtx *c, const char *key, float x, float y, float w, float h,
                           int z, const char *text, bool primary, uint32_t action) {
    uim_ComponentInstanceId in;
    uim_NodeId id = t_node(c, key, uim_COMPONENT_BUTTON, x, y, w, h, z, &in);
    if (!id) return id;
    ps(c->m, in, uim_PROPERTY_TEXT, text);
    pi(c->m, in, uim_PROPERTY_BACKGROUND, (int64_t)(primary ? c->accent : c->elevated));
    pi(c->m, in, uim_PROPERTY_COLOR, (int64_t)(primary ? c->on_accent : c->text));
    pi(c->m, in, (uim_PropertyId)8, 1);
    if (action != 0u) (void)uim_node_set_action_id(c->m, id, action);
    else (void)uim_node_set_action_id(c->m, id, ++c->action_seq + 100u);
    return id;
}

static uim_NodeId t_toggle(TplCtx *c, const char *key, float x, float y, float w, float h,
                           int z, const char *text, bool checked) {
    uim_ComponentInstanceId in;
    uim_NodeId id = t_node(c, key, uim_COMPONENT_TOGGLE, x, y, w, h, z, &in);
    if (!id) return id;
    ps(c->m, in, uim_PROPERTY_TEXT, text);
    pb(c->m, in, uim_PROPERTY_CHECKED, checked);
    pi(c->m, in, uim_PROPERTY_BACKGROUND, (int64_t)(checked ? c->selected : c->elevated));
    pi(c->m, in, uim_PROPERTY_COLOR, (int64_t)c->text);
    pi(c->m, in, (uim_PropertyId)8, 1);
    return id;
}

static uim_NodeId t_slider(TplCtx *c, const char *key, float x, float y, float w, float h,
                           int z, double value, double minv, double maxv) {
    uim_ComponentInstanceId in;
    uim_NodeId id = t_node(c, key, uim_COMPONENT_SLIDER, x, y, w, h, z, &in);
    if (!id) return id;
    pi(c->m, in, uim_PROPERTY_BACKGROUND, (int64_t)c->elevated);
    pi(c->m, in, uim_PROPERTY_COLOR, (int64_t)c->accent);
    pf(c->m, in, uim_PROPERTY_MIN, minv);
    pf(c->m, in, uim_PROPERTY_MAX, maxv);
    pf(c->m, in, uim_PROPERTY_VALUE, value);
    return id;
}

static uim_NodeId t_dropdown(TplCtx *c, const char *key, float x, float y, float w, float h,
                             int z, const char *text) {
    uim_ComponentInstanceId in;
    uim_NodeId id = t_node(c, key, uim_COMPONENT_DROPDOWN, x, y, w, h, z, &in);
    if (!id) return id;
    ps(c->m, in, uim_PROPERTY_TEXT, text);
    pi(c->m, in, uim_PROPERTY_COLOR, (int64_t)c->text);
    return id;
}

static uim_NodeId t_input(TplCtx *c, const char *key, float x, float y, float w, float h,
                          int z, const char *text) {
    uim_ComponentInstanceId in;
    uim_NodeId id = t_node(c, key, uim_COMPONENT_TEXT_INPUT, x, y, w, h, z, &in);
    if (!id) return id;
    ps(c->m, in, uim_PROPERTY_TEXT, text);
    pi(c->m, in, uim_PROPERTY_COLOR, (int64_t)c->text);
    (void)t_panel(c, NULL, x - 2, y - 2, w + 4, h + 4, z - 1, c->elevated);
    return id;
}

static uim_NodeId t_progress(TplCtx *c, const char *key, float x, float y, float w, float h,
                             int z, double value, double maxv, int variant,
                             uint32_t color, uint32_t bg, const char *label) {
    uim_ComponentInstanceId in;
    uim_NodeId id = t_node(c, key, uim_COMPONENT_PROGRESS, x, y, w, h, z, &in);
    if (!id) return id;
    if (maxv <= 0.0) maxv = 100.0;
    pf(c->m, in, uim_PROPERTY_MIN, 0.0);
    pf(c->m, in, uim_PROPERTY_MAX, maxv);
    pf(c->m, in, uim_PROPERTY_VALUE, value);
    pi(c->m, in, uim_PROPERTY_VARIANT, variant);
    pi(c->m, in, uim_PROPERTY_COLOR, (int64_t)color);
    pi(c->m, in, uim_PROPERTY_BACKGROUND, (int64_t)bg);
    if (label != NULL) ps(c->m, in, uim_PROPERTY_TEXT, label);
    pf(c->m, in, uim_PROPERTY_FONT_SIZE, 12.0);
    return id;
}

static uim_NodeId t_tabs(TplCtx *c, const char *key, float x, float y, float w, float h,
                         int z, const char *labels, int active, int variant) {
    uim_ComponentInstanceId in;
    uim_NodeId id = t_node(c, key, uim_COMPONENT_TABS, x, y, w, h, z, &in);
    if (!id) return id;
    ps(c->m, in, uim_PROPERTY_TEXT, labels);
    pf(c->m, in, uim_PROPERTY_VALUE, (double)active);
    pi(c->m, in, uim_PROPERTY_VARIANT, variant);
    pi(c->m, in, uim_PROPERTY_COLOR, (int64_t)c->accent);
    pi(c->m, in, uim_PROPERTY_BACKGROUND, (int64_t)c->elevated);
    pf(c->m, in, uim_PROPERTY_FONT_SIZE, 13.0);
    return id;
}

static uim_NodeId t_scrollbar(TplCtx *c, const char *key, float x, float y, float w, float h,
                              int z, double value, int variant) {
    uim_ComponentInstanceId in;
    uim_NodeId id = t_node(c, key, uim_COMPONENT_SCROLLBAR, x, y, w, h, z, &in);
    if (!id) return id;
    pf(c->m, in, uim_PROPERTY_MIN, 0.0);
    pf(c->m, in, uim_PROPERTY_MAX, 100.0);
    pf(c->m, in, uim_PROPERTY_VALUE, value);
    pi(c->m, in, uim_PROPERTY_VARIANT, variant);
    pi(c->m, in, uim_PROPERTY_BACKGROUND, (int64_t)c->elevated);
    pi(c->m, in, uim_PROPERTY_COLOR, (int64_t)c->muted);
    return id;
}

static uim_NodeId t_badge(TplCtx *c, const char *key, float x, float y, float w, float h,
                          int z, int64_t count, const char *text, uint32_t bg) {
    uim_ComponentInstanceId in;
    uim_NodeId id = t_node(c, key, uim_COMPONENT_BADGE, x, y, w, h, z, &in);
    if (!id) return id;
    pi(c->m, in, uim_PROPERTY_VALUE, count);
    if (text != NULL) ps(c->m, in, uim_PROPERTY_TEXT, text);
    pi(c->m, in, uim_PROPERTY_BACKGROUND, (int64_t)bg);
    pi(c->m, in, uim_PROPERTY_COLOR, (int64_t)c->text);
    pf(c->m, in, uim_PROPERTY_FONT_SIZE, 11.0);
    return id;
}

static uim_NodeId t_frame(TplCtx *c, const char *key, float x, float y, float w, float h,
                          int z, const char *caption, uint32_t bg) {
    uim_ComponentInstanceId in;
    uim_NodeId id = t_node(c, key, uim_COMPONENT_NINE_SLICE, x, y, w, h, z, &in);
    if (!id) return id;
    ps(c->m, in, uim_PROPERTY_TEXT, caption);
    pi(c->m, in, uim_PROPERTY_BACKGROUND, (int64_t)bg);
    pi(c->m, in, uim_PROPERTY_COLOR, (int64_t)c->border);
    pi(c->m, in, uim_PROPERTY_BORDER, 12);
    pf(c->m, in, uim_PROPERTY_FONT_SIZE, 12.0);
    return id;
}

static uim_NodeId t_dialog(TplCtx *c, const char *key, float x, float y, float w, float h,
                           int z, const char *title) {
    uim_ComponentInstanceId in;
    uim_NodeId id = t_node(c, key, uim_COMPONENT_DIALOG, x, y, w, h, z, &in);
    if (!id) return id;
    ps(c->m, in, uim_PROPERTY_TEXT, title);
    pi(c->m, in, uim_PROPERTY_BACKGROUND, (int64_t)c->elevated);
    pi(c->m, in, uim_PROPERTY_COLOR, (int64_t)c->border);
    pf(c->m, in, uim_PROPERTY_FONT_SIZE, 14.0);
    return id;
}

static uim_NodeId t_grid_panel(TplCtx *c, const char *key, float x, float y, float w, float h,
                               int z, uint32_t bg) {
    uim_ComponentInstanceId in;
    uim_NodeId id = t_node(c, key, uim_COMPONENT_VIRTUAL_GRID, x, y, w, h, z, &in);
    if (id) pi(c->m, in, uim_PROPERTY_BACKGROUND, (int64_t)bg);
    return id;
}

static void t_page_begin(TplCtx *c, UIM_ComponentManager *m, const char *key,
                         const char *display, uim_TemplateLang lang, uim_ThemeMode mode) {
    memset(c, 0, sizeof(*c));
    c->m = m;
    c->lang = lang;
    c->mode = mode;
    t_colors(c, mode);
    if (uim_page_create(m, key, &c->page) != uim_OK) return;
    (void)uim_page_set_name(m, c->page, display);
    {
        uim_ComponentInstanceId in;
        c->root = uim_NODE_INVALID;
        /* Create root as a page-level panel first so page_root() finds it. */
        uim_NodeDesc d;
        uim_NodeId id = uim_NODE_INVALID;
        memset(&d, 0, sizeof(d));
        d.stable_key = "root";
        d.page_id = c->page;
        d.local_rect.x = 0; d.local_rect.y = 0; d.local_rect.width = 1280.0f; d.local_rect.height = 720.0f;
        d.visible = true; d.enabled = true;
        if (uim_node_create(m, &d, &id) != uim_OK) return;
        if (uim_component_instance_attach(m, id, uim_COMPONENT_PANEL, 1u, &in) == uim_OK)
            pi(m, in, uim_PROPERTY_BACKGROUND, (int64_t)c->surface);
        c->root = id;
        t_anchor(c, id, d.local_rect, 0.0f, 0.0f, 1.0f, 1.0f);
    }
    (void)uim_page_resolve_layout(m, c->page, 1280.0f, 720.0f);
}

static void t_make_text_input_bg(TplCtx *c, const char *key, float x, float y, float w, float h,
                                 int z, const char *text) {
    (void)t_panel(c, NULL, x - 2, y - 2, w + 4, h + 4, z - 1, c->elevated);
    uim_ComponentInstanceId in;
    uim_NodeId id = t_node(c, key, uim_COMPONENT_TEXT_INPUT, x, y, w, h, z, &in);
    if (!id) return;
    ps(c->m, in, uim_PROPERTY_TEXT, text);
    pi(c->m, in, uim_PROPERTY_COLOR, (int64_t)c->text);
    pf(c->m, in, uim_PROPERTY_FONT_SIZE, 13.0);
}

/* ===================== competitive 3D ===================== */
static void combat_hud(TplCtx *c) {
    t_page_begin(c, c->m, "combat_hud", L(c, "Combat HUD", "竞技 HUD"), c->lang, c->mode);
    (void)t_frame(c, "hud.minimap", 1010, 24, 240, 180, 5, L(c, "MINIMAP", "小地图"), c->elevated);
    (void)t_progress(c, "hud.health", 24, 624, 300, 24, 6, 78, 100, 0, c->success, c->elevated, "HP 78 / 100");
    (void)t_progress(c, "hud.shield", 24, 656, 300, 18, 6, 42, 100, 0, c->accent, c->elevated, "SHIELD 42");
    (void)t_progress(c, "hud.energy", 24, 680, 300, 16, 6, 65, 100, 0, c->warning, c->elevated, "ENERGY 65");
    (void)t_label(c, "hud.ammo", 340, 624, 160, 34, 6, L(c, "AMMO 24 / 90", "弹药 24 / 90"));
    (void)t_label(c, "hud.score", 520, 624, 220, 30, 6, L(c, "BLUE 12 : 9 RED", "蓝队 12 : 9 红队"));
    (void)t_label(c, "hud.objective", 780, 624, 460, 30, 6, L(c, "OBJECTIVE: Hold zone B", "目标：占领 B 点"));
    (void)t_tabs(c, "hud.compass", 420, 22, 420, 28, 5, "N|NE|E|SE|S|SW|W|NW", 2, 0);
    {
        const char *keys[4] = { "Q", "E", "R", "F" };
        const char *names_en[4] = { "Dash", "Shield", "Burst", "Heal" };
        const char *names_zh[4] = { "冲刺", "护盾", "爆发", "治疗" };
        int i;
        for (i = 0; i < 4; ++i) {
            char k[32];
            char label[64];
            float x = 500.0f + i * 92.0f;
            (void)snprintf(k, sizeof(k), "hud.ability.%d", i + 1);
            (void)snprintf(label, sizeof(label), "%s [%s]", L(c, names_en[i], names_zh[i]), keys[i]);
            (void)t_button(c, k, x, 668, 84, 36, 7, label, i == 0, 0u);
            (void)snprintf(k, sizeof(k), "hud.cd.%d", i + 1);
            (void)t_progress(c, k, x, 656, 84, 10, 6, i == 0 ? 0 : (6 - i * 1.5), 10.0 + i * 2.0,
                             2, c->accent, c->elevated, NULL);
        }
    }
    (void)t_rich(c, "hud.buffs", 24, 548, 320, 56, 6,
                 L(c, "{c=#22C55E}Regen 5s{/c}  {c=#F59E0B}Haste{/c}  {b}Armor +10{/b}",
                   "{c=#22C55E}回复 5秒{/c}  {c=#F59E0B}急速{/c}  {b}护甲 +10{/b}"),
                 c->text, 13.0);
    (void)t_rich(c, "hud.killfeed", 1010, 214, 240, 92, 6,
                 L(c, "{c=#22C55E}You{/c} > Echo\nMira > {c=#EF4444}Kite{/c}\nEcho > Mira",
                   "{c=#22C55E}你{/c} > Echo\nMira > {c=#EF4444}Kite{/c}\nEcho > Mira"),
                 c->text, 12.0);
    (void)t_badge(c, "hud.damage_dir", 620, 92, 28, 28, 6, 1, NULL, c->danger);
    (void)t_panel(c, "hud.respawn", 440, 320, 400, 90, 8, c->elevated);
    (void)t_label_style(c, "hud.respawn_title", 460, 334, 360, 26, 9,
                        L(c, "Respawning in 4s", "4 秒后重生"), c->text, 18.0, 1);
    (void)t_button(c, "hud.spectate", 470, 366, 150, 30, 9, L(c, "Spectate", "观战"), true, 0u);
    (void)t_button(c, "hud.respawn_skip", 640, 366, 150, 30, 9, L(c, "Spawn Now", "立即重生"), false, 0u);
}

static void combat_lobby(TplCtx *c) {
    int i;
    t_page_begin(c, c->m, "combat_lobby", L(c, "Lobby", "大厅"), c->lang, c->mode);
    (void)t_label_style(c, "lobby.title", 40, 30, 500, 40, 5, L(c, "SQUAD LOBBY", "小队大厅"), c->text, 28.0, 0);
    (void)t_toggle(c, "lobby.ready_up", 40, 90, 180, 34, 5, L(c, "Ready Up", "准备"), true);
    (void)t_button(c, "lobby.start", 240, 90, 160, 34, 5, L(c, "Start Match", "开始比赛"), true, 0u);
    (void)t_button(c, "lobby.settings", 420, 90, 140, 34, 5, L(c, "Settings", "设置"), false, 0u);
    (void)t_badge(c, "lobby.notify", 570, 90, 32, 32, 5, 3, "3", c->danger);
    (void)t_tabs(c, "lobby.tabs", 40, 150, 420, 32, 5, L(c, "Squad|Loadout|Rank|Settings", "小队|配装|段位|设置"), 0, 1);
    for (i = 0; i < 4; ++i) {
        char k[32], b[64];
        float y = 200.0f + i * 70.0f;
        (void)snprintf(k, sizeof(k), "lobby.member.%d", i + 1);
        (void)t_panel(c, k, 40, y, 520, 58, 5, i == 0 ? c->selected : c->elevated);
        (void)snprintf(k, sizeof(k), "lobby.member.%d.name", i + 1);
        (void)snprintf(b, sizeof(b), "%s %d  -  %s", L(c, "Player", "玩家"), i + 1,
                       i == 0 ? L(c, "Squad Leader", "队长") : L(c, "Online", "在线"));
        (void)t_label(c, k, 56, y + 14, 330, 28, 6, b);
        (void)snprintf(k, sizeof(k), "lobby.member.%d.kick", i + 1);
        (void)t_button(c, k, 430, y + 12, 110, 32, 6, L(c, "Kick", "踢出"), false, 0u);
    }
    (void)t_panel(c, "lobby.chat_bg", 610, 200, 620, 420, 4, c->elevated);
    (void)t_rich(c, "lobby.chat", 626, 216, 590, 360, 6,
                 L(c, "{b}System{/b}: Welcome to the lobby.\nMira: Ready when you are.\n{c=#F59E0B}Tip{/c}: Press F to open loadout.",
                   "{b}系统{/b}：欢迎来到大厅。\nMira：随时可以开始。\n{c=#F59E0B}提示{/c}：按 F 打开配装。"),
                 c->text, 13.0);
    t_make_text_input_bg(c, "lobby.chat_input", 620, 580, 470, 30, 6, L(c, "Type a message...", "输入消息..."));
    (void)t_button(c, "lobby.send", 1110, 580, 100, 30, 6, L(c, "Send", "发送"), true, 0u);
}

static void combat_party(TplCtx *c) {
    int i;
    t_page_begin(c, c->m, "combat_party", L(c, "Party", "队伍"), c->lang, c->mode);
    (void)t_label_style(c, "party.title", 40, 30, 500, 40, 5, L(c, "PARTY MANAGEMENT", "队伍管理"), c->text, 28.0, 0);
    (void)t_button(c, "party.invite", 40, 86, 170, 34, 5, L(c, "Invite Friend", "邀请好友"), true, 0u);
    (void)t_dropdown(c, "party.privacy", 230, 86, 180, 34, 5, L(c, "Open Party", "公开队伍"));
    for (i = 0; i < 4; ++i) {
        char k[32], b[64];
        float x = 40.0f + i * 300.0f;
        (void)snprintf(k, sizeof(k), "party.card.%d", i + 1);
        (void)t_panel(c, k, x, 150, 270, 250, 5, c->elevated);
        (void)snprintf(k, sizeof(k), "party.card.%d.level", i + 1);
        (void)snprintf(b, sizeof(b), "%s %d  Lv.%d", L(c, "Player", "玩家"), i + 1, 12 + i * 3);
        (void)t_label_style(c, k, x + 14, 164, 242, 28, 6, b, c->text, 17.0, 0);
        (void)snprintf(k, sizeof(k), "party.card.%d.hp", i + 1);
        (void)t_progress(c, k, x + 14, 206, 242, 16, 6, 80 - i * 8, 100.0, 0, c->success, c->surface, "HP");
        (void)snprintf(k, sizeof(k), "party.card.%d.energy", i + 1);
        (void)t_progress(c, k, x + 14, 232, 242, 12, 6, 55 + i * 5, 100.0, 0, c->accent, c->surface, "EN");
        (void)snprintf(k, sizeof(k), "party.card.%d.tabs", i + 1);
        (void)t_tabs(c, k, x + 14, 260, 242, 30, 6, L(c, "Loadout|Stats", "配装|数据"), 0, 1);
        (void)snprintf(k, sizeof(k), "party.card.%d.swap", i + 1);
        (void)t_button(c, k, x + 14, 306, 116, 32, 6, L(c, "Swap", "交换"), false, 0u);
        (void)snprintf(k, sizeof(k), "party.card.%d.lead", i + 1);
        (void)t_button(c, k, x + 140, 306, 116, 32, 6, L(c, "Make Lead", "设为队长"), false, 0u);
    }
    (void)t_label(c, "party.voice", 40, 430, 220, 28, 5, L(c, "Voice Settings", "语音设置"));
    (void)t_slider(c, "party.mic", 40, 466, 320, 22, 5, 70, 0, 100);
    (void)t_toggle(c, "party.mute", 380, 460, 180, 32, 5, L(c, "Mute All", "全部静音"), false);
}

static void combat_loadout(TplCtx *c) {
    int i;
    t_page_begin(c, c->m, "combat_loadout", L(c, "Loadout", "配装"), c->lang, c->mode);
    (void)t_label_style(c, "loadout.title", 40, 30, 500, 40, 5, L(c, "LOADOUT", "配装"), c->text, 28.0, 0);
    (void)t_tabs(c, "loadout.class", 40, 86, 420, 32, 5, L(c, "Assault|Support|Recon", "突击|支援|侦察"), 0, 1);
    for (i = 0; i < 3; ++i) {
        char k[32], b[64];
        float y = 146.0f + i * 116.0f;
        (void)snprintf(k, sizeof(k), "loadout.weapon.%d", i + 1);
        (void)t_panel(c, k, 40, y, 560, 100, 5, i == 0 ? c->selected : c->elevated);
        (void)snprintf(k, sizeof(k), "loadout.weapon.%d.label", i + 1);
        (void)snprintf(b, sizeof(b), "%s %d", L(c, "Weapon Slot", "武器位"), i + 1);
        (void)t_label(c, k, 56, y + 12, 160, 26, 6, b);
        (void)snprintf(k, sizeof(k), "loadout.weapon.%d.pick", i + 1);
        (void)t_dropdown(c, k, 220, y + 10, 240, 30, 6,
                         i == 0 ? L(c, "VK-7 Rifle", "VK-7 步枪") :
                         i == 1 ? L(c, "P9 Sidearm", "P9 手枪") : L(c, "A2 Blade", "A2 近战"));
        (void)snprintf(k, sizeof(k), "loadout.weapon.%d.equip", i + 1);
        (void)t_button(c, k, 470, y + 10, 112, 30, 6, L(c, "Equip", "装备"), i == 0, 0u);
        (void)snprintf(k, sizeof(k), "loadout.weapon.%d.mod", i + 1);
        (void)t_toggle(c, k, 220, y + 54, 120, 28, 6, L(c, "Scope", "瞄具"), i == 0);
        (void)snprintf(k, sizeof(k), "loadout.weapon.%d.mag", i + 1);
        (void)t_toggle(c, k, 350, y + 54, 120, 28, 6, L(c, "Light Mag", "轻弹匣"), false);
    }
    (void)t_panel(c, "loadout.detail", 640, 146, 560, 320, 5, c->elevated);
    (void)t_label_style(c, "loadout.detail.title", 660, 162, 500, 30, 6, L(c, "VK-7 Rifle", "VK-7 步枪"), c->text, 20.0, 0);
    (void)t_rich(c, "loadout.detail.stats", 660, 204, 520, 130, 6,
                 L(c, "{b}Damage{/b} 34  {b}Fire Rate{/b} 720 rpm\n{b}Range{/b} 42m  {c=#EDEDED}Recoil{/c} Medium\n{c=#F59E0B}Armor penetrating rounds{/c}",
                   "{b}伤害{/b} 34  {b}射速{/b} 720 发/分\n{b}射程{/b} 42米  {c=#EDEDED}后坐力{/c} 中\n{c=#F59E0B}穿甲弹{/c}"),
                 c->text, 14.0);
    (void)t_label(c, "loadout.precision", 660, 350, 180, 28, 6, L(c, "ADS Sensitivity", "开镜灵敏度"));
    (void)t_slider(c, "loadout.sens", 840, 353, 300, 22, 6, 52, 0, 100);
    (void)t_button(c, "loadout.reset", 660, 410, 160, 34, 6, L(c, "Reset Loadout", "重置配装"), false, 0u);
    (void)t_button(c, "loadout.save", 840, 410, 160, 34, 6, L(c, "Save Loadout", "保存配装"), true, 0u);
}

static void combat_rank(TplCtx *c) {
    int i;
    t_page_begin(c, c->m, "combat_rank", L(c, "Rank", "段位"), c->lang, c->mode);
    (void)t_label_style(c, "rank.title", 40, 30, 500, 40, 5, L(c, "COMPETITIVE RANK", "竞技段位"), c->text, 28.0, 0);
    (void)t_frame(c, "rank.emblem", 40, 90, 260, 180, 5, L(c, "DIAMOND II", "钻石 II"), c->elevated);
    (void)t_progress(c, "rank.progress", 40, 288, 400, 22, 5, 68, 100, 0, c->accent, c->elevated, L(c, "68 / 100 RR", "68 / 100 排位分"));
    (void)t_badge(c, "rank.badge", 320, 96, 40, 40, 6, 1, "2", c->success);
    (void)t_rich(c, "rank.summary", 40, 330, 440, 120, 5,
                 L(c, "{b}Wins{/b} 42  {b}Losses{/b} 17\n{b}K/D{/b} 1.42  {b}Top 3{/b} 61%\n{c=#22C55E}Promotion series in 2 wins{/c}",
                   "{b}胜场{/b} 42  {b}负场{/b} 17\n{b}K/D{/b} 1.42  {b}前三{/b} 61%\n{c=#22C55E}再胜 2 场进入晋级赛{/c}"),
                 c->text, 14.0);
    for (i = 0; i < 3; ++i) {
        char k[32], b[64];
        float x = 520.0f + i * 180.0f;
        (void)snprintf(k, sizeof(k), "rank.reward.%d", i + 1);
        (void)snprintf(b, sizeof(b), "%s %d", L(c, "Reward", "奖励"), i + 1);
        (void)t_frame(c, k, x, 120, 160, 170, 5, b, c->elevated);
        (void)snprintf(k, sizeof(k), "rank.claim.%d", i + 1);
        (void)t_button(c, k, x + 18, 230, 124, 30, 6, i == 0 ? L(c, "Claimed", "已领取") : L(c, "Claim", "领取"), i != 0, 0u);
    }
    (void)t_tabs(c, "rank.history", 520, 330, 500, 32, 5, L(c, "Recent|Season|Leaderboard", "最近|赛季|排行榜"), 0, 1);
    (void)t_rich(c, "rank.matches", 520, 378, 520, 180, 5,
                 L(c, "Win vs Nova 13-9\nLoss vs Echo 11-13\nWin vs Kite 13-7",
                   "胜 Nova 13-9\n负 Echo 11-13\n胜 Kite 13-7"), c->muted, 13.0);
}

static void combat_settings(TplCtx *c) {
    int i;
    t_page_begin(c, c->m, "combat_settings", L(c, "Settings", "设置"), c->lang, c->mode);
    (void)t_label_style(c, "settings.title", 40, 30, 500, 40, 5, L(c, "SETTINGS", "设置"), c->text, 28.0, 0);
    (void)t_tabs(c, "settings.tabs", 40, 86, 420, 32, 5, L(c, "Graphics|Audio|Controls", "画面|音频|控制"), 0, 1);
    for (i = 0; i < 4; ++i) {
        char k[32];
        float y = 146.0f + i * 66.0f;
        (void)snprintf(k, sizeof(k), "settings.slider.%d", i + 1);
        (void)t_label(c, k, 40, y, 180, 28, 5,
                      i == 0 ? L(c, "Field of View", "视野") : i == 1 ? L(c, "Master Volume", "主音量") :
                      i == 2 ? L(c, "Mouse Sensitivity", "鼠标灵敏度") : L(c, "Voice Volume", "语音音量"));
        (void)t_slider(c, NULL, 230, y + 2, 300, 22, 5, i == 0 ? 90 : 70, 0, 100);
    }
    (void)t_dropdown(c, "settings.quality", 40, 420, 250, 32, 5, L(c, "Quality: High", "画质：高"));
    (void)t_dropdown(c, "settings.display", 310, 420, 250, 32, 5, L(c, "Display: Fullscreen", "显示：全屏"));
    (void)t_toggle(c, "settings.vsync", 40, 470, 220, 30, 5, L(c, "VSync", "垂直同步"), true);
    (void)t_toggle(c, "settings.subtitles", 280, 470, 220, 30, 5, L(c, "Subtitles", "字幕"), true);
    t_make_text_input_bg(c, "settings.name", 40, 520, 320, 30, 5, "Player");
    (void)t_label(c, "settings.fov_num", 390, 520, 120, 28, 5, L(c, "FOV Value", "视野数值"));
    {
        uim_ComponentInstanceId in;
        uim_NodeId id = t_node(c, "settings.stepper", uim_COMPONENT_STEPPER, 520, 520, 150, 32, 5, &in);
        if (id) {
            ps(c->m, in, uim_PROPERTY_TEXT, "90");
            pf(c->m, in, uim_PROPERTY_VALUE, 90.0);
            pf(c->m, in, uim_PROPERTY_MIN, 70.0);
            pf(c->m, in, uim_PROPERTY_MAX, 110.0);
            pf(c->m, in, uim_PROPERTY_STEP, 1.0);
            pi(c->m, in, uim_PROPERTY_BACKGROUND, (int64_t)c->elevated);
            pi(c->m, in, uim_PROPERTY_COLOR, (int64_t)c->text);
        }
    }
    (void)t_button(c, "settings.apply", 40, 590, 160, 34, 5, L(c, "Apply", "应用"), true, 0u);
    (void)t_button(c, "settings.reset", 220, 590, 160, 34, 5, L(c, "Reset", "重置"), false, 0u);
}

static void combat_keybind(TplCtx *c) {
    int i;
    const char *en[6] = { "Move Forward", "Move Back", "Fire", "Ability 1", "Reload", "Scoreboard" };
    const char *zh[6] = { "前进", "后退", "开火", "技能 1", "换弹", "计分板" };
    const char *keys[6] = { "W", "S", "Left Mouse", "Q", "R", "Tab" };
    t_page_begin(c, c->m, "combat_keybind", L(c, "Keybinds", "按键绑定"), c->lang, c->mode);
    (void)t_label_style(c, "keybind.title", 40, 30, 500, 40, 5, L(c, "KEYBINDS", "按键绑定"), c->text, 28.0, 0);
    for (i = 0; i < 6; ++i) {
        char k[32];
        float y = 94.0f + i * 66.0f;
        (void)snprintf(k, sizeof(k), "keybind.row.%d.label", i + 1);
        (void)t_label(c, k, 40, y + 4, 260, 28, 5, L(c, en[i], zh[i]));
        (void)snprintf(k, sizeof(k), "keybind.row.%d.btn", i + 1);
        (void)t_button(c, k, 330, y, 180, 34, 5, keys[i], false, 0u);
        (void)snprintf(k, sizeof(k), "keybind.row.%d.alt", i + 1);
        (void)t_button(c, k, 530, y, 140, 34, 5, L(c, "Add Alt", "添加备用"), false, 0u);
    }
    (void)t_button(c, "keybind.reset", 40, 520, 200, 34, 5, L(c, "Reset Defaults", "恢复默认"), true, 0u);
    (void)t_rich(c, "keybind.hint", 40, 574, 600, 40, 5,
                 L(c, "Selected binding: {c=#FFD166}Ability 1{/c}. Press a key to rebind.",
                   "当前绑定：{c=#FFD166}技能 1{/c}。按下新按键即可重绑。"), c->text, 13.0);
}

uim_Result uim_template_build_combat(UIM_ComponentManager *manager,
                                     uim_TemplateLang lang, uim_ThemeMode theme_mode,
                                     uim_PageId *out_entry_page) {
    TplCtx c;
    if (!manager || !out_entry_page) return uim_ERR_ARGUMENT;
    memset(&c, 0, sizeof(c));
    c.m = manager;
    c.lang = lang;
    c.mode = theme_mode;
    combat_hud(&c);
    if (c.page == uim_PAGE_INVALID) return uim_ERR_STATE;
    *out_entry_page = c.page;
    combat_lobby(&c);
    combat_party(&c);
    combat_loadout(&c);
    combat_rank(&c);
    combat_settings(&c);
    combat_keybind(&c);
    return uim_OK;
}

/* ===================== anime open world ===================== */
static void anime_main(TplCtx *c) {
    int i;
    t_page_begin(c, c->m, "anime_main", L(c, "Open World", "开放世界"), c->lang, c->mode);
    (void)t_panel(c, "anime.quest.bg", 24, 24, 330, 150, 5, c->elevated);
    (void)t_label_style(c, "anime.quest.title", 40, 36, 290, 26, 6, L(c, "QUEST TRACKER", "任务追踪"), c->text, 16.0, 0);
    (void)t_rich(c, "anime.quest.text", 40, 68, 296, 96, 6,
                 L(c, "{c=#FFD166}Main{/c}: Explore the Wind Ruins\n- Reach the summit\n- Defeat 3 Anemo Slimes (2/3)",
                   "{c=#FFD166}主线{/c}：探索风之遗迹\n- 到达山顶\n- 击败 3 只风史莱姆 (2/3)"),
                 c->text, 13.0);
    (void)t_progress(c, "anime.enemy.hp", 900, 48, 330, 22, 6, 72, 100, 0, c->danger, c->elevated, L(c, "Enemy HP 72%", "敌人生命 72%"));
    (void)t_progress(c, "anime.enemy.stagger", 900, 76, 330, 14, 6, 35, 100, 0, c->warning, c->elevated, L(c, "Stagger", "失衡"));
    for (i = 0; i < 4; ++i) {
        char k[32], b[64];
        float x = 900.0f + i * 84.0f;
        (void)snprintf(k, sizeof(k), "anime.party.%d.label", i + 1);
        (void)snprintf(b, sizeof(b), "%s %d", L(c, "Char", "角色"), i + 1);
        (void)t_label(c, k, x, 560, 78, 22, 6, b);
        (void)snprintf(k, sizeof(k), "anime.party.%d.hp", i + 1);
        (void)t_progress(c, k, x, 586, 78, 10, 6, 90 - i * 12, 100.0, 0, c->success, c->elevated, NULL);
        (void)snprintf(k, sizeof(k), "anime.party.%d.energy", i + 1);
        (void)t_progress(c, k, x, 602, 78, 8, 6, 60 + i * 8, 100.0, 0, c->accent, c->elevated, NULL);
        (void)snprintf(k, sizeof(k), "anime.party.%d.swap", i + 1);
        (void)t_button(c, k, x, 618, 78, 26, 6, L(c, "Swap", "切换"), i == 0, 0u);
    }
    (void)t_progress(c, "anime.skill.cd", 1040, 620, 70, 70, 7, 4.0, 8.0, 1, c->accent, c->elevated, L(c, "E", "E"));
    (void)t_progress(c, "anime.burst.cd", 1130, 620, 70, 70, 7, 6.0, 12.0, 1, c->warning, c->elevated, L(c, "Q", "Q"));
    (void)t_progress(c, "anime.stamina", 760, 676, 240, 14, 6, 80, 100, 0, c->success, c->elevated, L(c, "Stamina", "体力"));
    (void)t_dialog(c, "anime.dialogue", 120, 420, 700, 170, 8, "Paimon / 派蒙");
    (void)t_panel(c, "anime.portrait", 136, 454, 98, 110, 9, c->selected);
    (void)t_label_style(c, "anime.portrait.text", 136, 492, 98, 30, 10, L(c, "Portrait", "立绘"), c->text, 13.0, 1);
    (void)t_rich(c, "anime.dialogue.text", 250, 464, 540, 70, 9,
                 L(c, "Traveler, the {c=#FFD166}Wind Ruins{/c} are just ahead! Shall we explore them together?",
                   "旅行者，前面就是{c=#FFD166}风之遗迹{/c}了！要一起去看看吗？"), c->text, 15.0);
    (void)t_toggle(c, "anime.auto", 620, 540, 90, 28, 9, L(c, "Auto", "自动"), false);
    (void)t_button(c, "anime.skip", 720, 540, 90, 28, 9, L(c, "Skip", "跳过"), false, 0u);
    (void)t_button(c, "anime.choice.1", 250, 546, 170, 28, 9, L(c, "Let's go!", "出发吧！"), true, 0u);
    (void)t_button(c, "anime.choice.2", 430, 546, 170, 28, 9, L(c, "Not yet", "再等等"), false, 0u);
}

static void anime_party(TplCtx *c) {
    int i;
    t_page_begin(c, c->m, "anime_party", L(c, "Party", "队伍"), c->lang, c->mode);
    (void)t_label_style(c, "party2.title", 40, 30, 600, 40, 5, L(c, "PARTY SETUP", "队伍配置"), c->text, 28.0, 0);
    (void)t_tabs(c, "party2.tabs", 40, 86, 420, 32, 5, L(c, "Characters|Equipment|Synergy", "角色|装备|共鸣"), 0, 1);
    for (i = 0; i < 4; ++i) {
        char k[32], b[64];
        float x = 40.0f + i * 300.0f;
        (void)snprintf(k, sizeof(k), "party2.card.%d", i + 1);
        (void)t_frame(c, k, x, 150, 270, 300, 5, "", c->elevated);
        (void)snprintf(k, sizeof(k), "party2.card.%d.name", i + 1);
        (void)snprintf(b, sizeof(b), "%s %d  %s", L(c, "Character", "角色"), i + 1,
                       i == 0 ? "Anemo" : i == 1 ? "Hydro" : i == 2 ? "Pyro" : "Cryo");
        (void)t_label_style(c, k, x + 16, 166, 238, 30, 6, b, c->text, 18.0, 0);
        (void)snprintf(k, sizeof(k), "party2.card.%d.hp", i + 1);
        (void)t_progress(c, k, x + 16, 214, 238, 18, 6, 92 - i * 9, 100.0, 0, c->success, c->surface, "HP");
        (void)snprintf(k, sizeof(k), "party2.card.%d.energy", i + 1);
        (void)t_progress(c, k, x + 16, 240, 238, 14, 6, 40 + i * 12, 100.0, 0, c->accent, c->surface, "Energy");
        (void)snprintf(k, sizeof(k), "party2.card.%d.badge", i + 1);
        (void)t_badge(c, k, x + 220, 164, 32, 32, 7, 1 + i, NULL, c->warning);
        (void)snprintf(k, sizeof(k), "party2.card.%d.swap", i + 1);
        (void)t_button(c, k, x + 16, 284, 110, 34, 6, L(c, "Swap", "切换"), i == 0, 0u);
        (void)snprintf(k, sizeof(k), "party2.card.%d.detail", i + 1);
        (void)t_button(c, k, x + 140, 284, 114, 34, 6, L(c, "Details", "详情"), false, 0u);
        (void)snprintf(k, sizeof(k), "party2.card.%d.rich", i + 1);
        (void)t_rich(c, k, x + 16, 342, 238, 84, 6,
                     L(c, "{b}Role{/b} Sub-DPS\n{c=#FFD166}Elemental burst ready{/c}",
                       "{b}定位{/b} 副输出\n{c=#FFD166}元素爆发已就绪{/c}"), c->text, 13.0);
    }
    (void)t_button(c, "party2.auto_fill", 40, 490, 180, 34, 5, L(c, "Auto Fill", "自动编队"), true, 0u);
    (void)t_button(c, "party2.save", 240, 490, 160, 34, 5, L(c, "Save Party", "保存队伍"), false, 0u);
}

static void anime_character(TplCtx *c) {
    t_page_begin(c, c->m, "anime_character", L(c, "Character", "角色"), c->lang, c->mode);
    (void)t_label_style(c, "char.title", 40, 30, 500, 40, 5, L(c, "CHARACTER DETAIL", "角色详情"), c->text, 28.0, 0);
    (void)t_tabs(c, "char.tabs", 40, 86, 480, 32, 5, L(c, "Overview|Talents|Weapons|Artifacts", "总览|天赋|武器|圣遗物"), 0, 1);
    (void)t_frame(c, "char.portrait", 40, 140, 260, 320, 5, L(c, "PORTRAIT", "立绘"), c->elevated);
    (void)t_badge(c, "char.rarity", 240, 152, 46, 34, 6, 1, "5", c->warning);
    (void)t_label_style(c, "char.name", 330, 140, 540, 34, 5, L(c, "Aria - Lv. 60 / 80", "艾莉娅 - 等级 60 / 80"), c->text, 22.0, 0);
    (void)t_progress(c, "char.exp", 330, 186, 520, 18, 5, 60, 100, 0, c->accent, c->elevated, L(c, "EXP 60%", "经验 60%"));
    (void)t_rich(c, "char.stats", 330, 222, 560, 140, 5,
                 L(c, "{b}HP{/b} 12,480   {b}ATK{/b} 1,265\n{b}DEF{/b} 740     {b}Elemental Mastery{/b} 180\n{c=#22C55E}Ascension bonus: ATK +12%{/c}",
                   "{b}生命{/b} 12,480   {b}攻击{/b} 1,265\n{b}防御{/b} 740     {b}元素精通{/b} 180\n{c=#22C55E}突破加成：攻击 +12%{/c}"),
                 c->text, 14.0);
    (void)t_progress(c, "char.skill", 330, 386, 70, 70, 6, 3.0, 6.0, 1, c->accent, c->elevated, L(c, "E", "E"));
    (void)t_progress(c, "char.burst", 420, 386, 70, 70, 6, 5.0, 12.0, 1, c->warning, c->elevated, L(c, "Q", "Q"));
    (void)t_button(c, "char.levelup", 520, 400, 170, 36, 6, L(c, "Level Up", "升级"), true, 0u);
    {
        uim_ComponentInstanceId in;
        uim_NodeId id = t_node(c, "char.level_stepper", uim_COMPONENT_STEPPER, 710, 400, 150, 36, 6, &in);
        if (id) {
            ps(c->m, in, uim_PROPERTY_TEXT, "60");
            pf(c->m, in, uim_PROPERTY_VALUE, 60.0);
            pf(c->m, in, uim_PROPERTY_MIN, 1.0);
            pf(c->m, in, uim_PROPERTY_MAX, 80.0);
            pf(c->m, in, uim_PROPERTY_STEP, 1.0);
            pi(c->m, in, uim_PROPERTY_BACKGROUND, (int64_t)c->elevated);
            pi(c->m, in, uim_PROPERTY_COLOR, (int64_t)c->text);
        }
    }
    (void)t_rich(c, "char.talent", 330, 488, 560, 100, 5,
                 L(c, "{c=#FFD166}Whirlwind Blade{/c}: Deals AoE Anemo DMG.\n{b}Passive{/b}: Swirl restores 4 Energy.",
                   "{c=#FFD166}旋风之刃{/c}：造成范围风元素伤害。\n{b}被动{/b}：扩散回复 4 点元素能量。"), c->text, 14.0);
}

static void anime_inventory(TplCtx *c) {
    int i;
    static const char *names_en[12] = { "Wind Feather", "Moon Lily", "Iron Ore", "Silk Roll", "Hero Mask", "Star Dust",
                                        "Ancient Coin", "Frost Core", "Ember Petal", "Sea Glass", "Tome Page", "Crown Shard" };
    static const char *names_zh[12] = { "风之羽", "月见草", "铁矿石", "丝绸卷", "英雄面具", "星尘",
                                        "古钱币", "霜核", "余烬花瓣", "海玻璃", "书页", "王冠碎片" };
    t_page_begin(c, c->m, "anime_inventory", L(c, "Inventory", "背包"), c->lang, c->mode);
    (void)t_label_style(c, "inv.title", 40, 26, 400, 36, 5, L(c, "INVENTORY", "背包"), c->text, 28.0, 0);
    (void)t_tabs(c, "inv.filter", 40, 78, 420, 30, 5, L(c, "All|Weapons|Relics|Materials", "全部|武器|圣遗物|材料"), 0, 1);
    t_make_text_input_bg(c, "inv.search", 480, 78, 260, 30, 5, L(c, "Search items", "搜索物品"));
    (void)t_dropdown(c, "inv.sort", 760, 78, 180, 30, 5, L(c, "Sort: Rarity", "排序：稀有度"));
    (void)t_grid_panel(c, "inv.grid", 40, 128, 760, 520, 4, c->elevated);
    for (i = 0; i < 12; ++i) {
        char k[32];
        int col = i % 4, row = i / 4;
        float x = 56.0f + col * 184.0f, y = 144.0f + row * 160.0f;
        (void)snprintf(k, sizeof(k), "inv.cell.%d", i + 1);
        (void)t_frame(c, k, x, y, 172, 144, 5, "", i == 0 ? c->selected : c->hover);
        (void)snprintf(k, sizeof(k), "inv.cell.%d.label", i + 1);
        (void)t_label_style(c, k, x + 10, y + 48, 152, 42, 6, L(c, names_en[i], names_zh[i]), c->text, 14.0, 1);
        (void)snprintf(k, sizeof(k), "inv.cell.%d.rarity", i + 1);
        (void)t_badge(c, k, x + 132, y + 8, 30, 24, 7, 1, i % 3 == 0 ? "5" : (i % 3 == 1 ? "4" : "3"),
                      i % 3 == 0 ? c->warning : (i % 3 == 1 ? c->accent : c->muted));
        (void)snprintf(k, sizeof(k), "inv.cell.%d.pick", i + 1);
        (void)t_button(c, k, x + 10, y + 100, 152, 30, 6, L(c, "Select", "选择"), i == 0, 0u);
    }
    (void)t_scrollbar(c, "inv.scroll", 804, 128, 12, 520, 6, 30, 0);
    (void)t_panel(c, "inv.detail", 844, 128, 396, 520, 4, c->elevated);
    (void)t_label_style(c, "inv.detail.title", 864, 146, 350, 32, 6, L(c, names_en[0], names_zh[0]), c->text, 20.0, 0);
    (void)t_badge(c, "inv.detail.rarity", 1150, 144, 60, 30, 7, 1, "5", c->warning);
    (void)t_rich(c, "inv.detail.desc", 864, 194, 350, 230, 6,
                 L(c, "{b}Material{/b}\n{c=#FFD166}A feather that carries the wind.{/c}\nUsed for character ascension.\n\nQuantity: 24",
                   "{b}材料{/b}\n{c=#FFD166}承载风之力的羽毛。{/c}\n用于角色突破。\n\n数量：24"), c->text, 14.0);
    (void)t_button(c, "inv.use", 864, 586, 160, 36, 6, L(c, "Use", "使用"), true, 0u);
    (void)t_button(c, "inv.lock", 1044, 586, 160, 36, 6, L(c, "Lock", "锁定"), false, 0u);
}

static void anime_wish(TplCtx *c) {
    t_page_begin(c, c->m, "anime_wish", L(c, "Wish", "祈愿"), c->lang, c->mode);
    (void)t_label_style(c, "wish.title", 40, 26, 500, 40, 5, L(c, "WISH", "祈愿"), c->text, 28.0, 0);
    (void)t_frame(c, "wish.banner", 40, 86, 760, 340, 5, L(c, "FEATURED: Aria", "限定角色：艾莉娅"), c->selected);
    (void)t_tabs(c, "wish.carousel", 40, 440, 520, 32, 5, L(c, "Banner 1|Banner 2|Banner 3", "卡池一|卡池二|卡池三"), 0, 1);
    (void)t_progress(c, "wish.pity", 40, 490, 520, 22, 5, 34, 90, 0, c->warning, c->elevated, L(c, "Pity 34 / 90", "保底 34 / 90"));
    (void)t_rich(c, "wish.rates", 40, 530, 520, 80, 5,
                 L(c, "{c=#FFD166}5-star rate 0.6%{/c}  |  4-star rate 5.1%\n10 wishes guarantee a 4-star or above.",
                   "{c=#FFD166}五星概率 0.6%{/c}  |  四星概率 5.1%\n每 10 次祈愿必得四星及以上。"), c->text, 13.0);
    (void)t_button(c, "wish.x1", 840, 120, 220, 46, 6, L(c, "Wish x1", "祈愿 1 次"), false, 0u);
    (void)t_button(c, "wish.x10", 840, 182, 220, 46, 6, L(c, "Wish x10", "祈愿 10 次"), true, 0u);
    (void)t_badge(c, "wish.guarantee", 860, 250, 180, 34, 6, 1, L(c, "Guaranteed", "大保底"), c->success);
    (void)t_dialog(c, "wish.reward", 840, 310, 300, 220, 8, L(c, "Wish Result", "祈愿结果"));
    (void)t_label_style(c, "wish.reward.rarity", 864, 364, 252, 40, 9, L(c, "5-STAR", "五星"), c->warning, 24.0, 1);
    (void)t_label_style(c, "wish.reward.name", 864, 414, 252, 30, 9, L(c, "Aria", "艾莉娅"), c->text, 20.0, 1);
    (void)t_button(c, "wish.claim", 864, 466, 252, 36, 9, L(c, "Claim", "领取"), true, 0u);
}

static void anime_events(TplCtx *c) {
    int i;
    t_page_begin(c, c->m, "anime_events", L(c, "Events / Shop / Mail", "活动 / 商城 / 邮件"), c->lang, c->mode);
    (void)t_label_style(c, "ev.title", 40, 26, 600, 40, 5, L(c, "EVENTS", "活动"), c->text, 28.0, 0);
    (void)t_tabs(c, "ev.tabs", 40, 86, 540, 32, 5, L(c, "Events|Mail|Shop|Battle Pass", "活动|邮件|商城|战令"), 0, 1);
    for (i = 0; i < 6; ++i) {
        char k[32], b[64];
        int col = i % 3, row = i / 3;
        float x = 40.0f + col * 400.0f, y = 146.0f + row * 190.0f;
        (void)snprintf(k, sizeof(k), "ev.card.%d", i + 1);
        (void)t_frame(c, k, x, y, 380, 170, 5, "", c->elevated);
        (void)snprintf(k, sizeof(k), "ev.card.%d.title", i + 1);
        (void)snprintf(b, sizeof(b), "%s %d", i < 3 ? L(c, "Event", "活动") : i == 3 ? L(c, "Reward Mail", "奖励邮件") : i == 4 ? L(c, "Shop Pack", "商城礼包") : L(c, "Battle Pass", "战令"), i + 1);
        (void)t_label_style(c, k, x + 16, y + 14, 240, 28, 6, b, c->text, 17.0, 0);
        (void)snprintf(k, sizeof(k), "ev.card.%d.badge", i + 1);
        (void)t_badge(c, k, x + 310, y + 14, 50, 26, 6, 1, "NEW", c->danger);
        (void)snprintf(k, sizeof(k), "ev.card.%d.desc", i + 1);
        (void)t_rich(c, k, x + 16, y + 48, 340, 62, 6,
                     L(c, "{b}Ends in 2 days{/b}\n{c=#FFD166}Limited rewards available{/c}",
                       "{b}2 天后结束{/b}\n{c=#FFD166}限时奖励开放中{/c}"), c->text, 12.0);
        (void)snprintf(k, sizeof(k), "ev.card.%d.btn", i + 1);
        (void)t_button(c, k, x + 16, y + 120, 150, 32, 6, L(c, "Open", "打开"), i == 0, 0u);
    }
    (void)t_progress(c, "ev.bp.progress", 40, 540, 500, 22, 5, 18, 30, 0, c->accent, c->elevated, L(c, "Battle Pass Lv.18 / 30", "战令 18 / 30 级"));
    (void)t_button(c, "ev.bp.claim", 570, 536, 160, 34, 5, L(c, "Claim All", "一键领取"), true, 0u);
    (void)t_badge(c, "ev.mail.dot", 750, 536, 28, 28, 5, 2, NULL, c->danger);
}

uim_Result uim_template_build_anime(UIM_ComponentManager *manager,
                                    uim_TemplateLang lang, uim_ThemeMode theme_mode,
                                    uim_PageId *out_entry_page) {
    TplCtx c;
    if (!manager || !out_entry_page) return uim_ERR_ARGUMENT;
    memset(&c, 0, sizeof(c));
    c.m = manager;
    c.lang = lang;
    c.mode = theme_mode;
    anime_main(&c);
    if (c.page == uim_PAGE_INVALID) return uim_ERR_STATE;
    *out_entry_page = c.page;
    anime_party(&c);
    anime_character(&c);
    anime_inventory(&c);
    anime_wish(&c);
    anime_events(&c);
    return uim_OK;
}

/* ===================== card ===================== */
static void card_board(TplCtx *c) {
    int i;
    static const char *names_en[5] = { "Flame Imp", "Shield Bearer", "Arc Weaver", "Dawn Knight", "Shadow Fox" };
    static const char *names_zh[5] = { "烈焰小鬼", "持盾卫士", "奥术织者", "黎明骑士", "暗影狐" };
    t_page_begin(c, c->m, "card_board", L(c, "Card Table", "牌桌"), c->lang, c->mode);
    (void)t_progress(c, "board.hero.hp", 40, 30, 280, 22, 6, 26, 30, 0, c->danger, c->elevated, L(c, "Hero 26 / 30", "英雄 26 / 30"));
    (void)t_progress(c, "board.hero.mana", 40, 58, 280, 16, 6, 5, 10, 0, c->accent, c->elevated, L(c, "Mana 5 / 10", "法力 5 / 10"));
    (void)t_label(c, "board.turn", 520, 26, 240, 30, 6, L(c, "TURN 6", "回合 6"));
    (void)t_progress(c, "board.timer", 1120, 26, 96, 96, 7, 42, 75, 1, c->warning, c->elevated, L(c, "0:42", "0:42"));
    (void)t_button(c, "board.end_turn", 1040, 610, 180, 42, 7, L(c, "End Turn", "结束回合"), true, 0u);
    (void)t_label(c, "board.deck", 1040, 548, 180, 24, 6, L(c, "Deck 18   Graveyard 6", "牌库 18   墓地 6"));
    for (i = 0; i < 4; ++i) {
        char k[32];
        float x = 360.0f + i * 140.0f;
        (void)snprintf(k, sizeof(k), "board.slot.%d", i + 1);
        (void)t_frame(c, k, x, 250, 124, 140, 4, "", i % 2 == 0 ? c->selected : c->elevated);
        if (i % 2 == 0) {
            (void)snprintf(k, sizeof(k), "board.slot.%d.name", i + 1);
            (void)t_label_style(c, k, x + 8, 266, 108, 36, 5,
                                i == 0 ? L(c, names_en[0], names_zh[0]) : L(c, names_en[2], names_zh[2]),
                                c->text, 13.0, 1);
            (void)snprintf(k, sizeof(k), "board.slot.%d.stats", i + 1);
            (void)t_rich(c, k, x + 8, 350, 108, 26, 5,
                         i == 0 ? L(c, "{c=#EF4444}3{/c} / {c=#22C55E}2{/c}", "{c=#EF4444}3{/c} / {c=#22C55E}2{/c}")
                                : L(c, "{c=#EF4444}1{/c} / {c=#22C55E}3{/c}", "{c=#EF4444}1{/c} / {c=#22C55E}3{/c}"), c->text, 14.0);
        }
    }
    for (i = 0; i < 5; ++i) {
        char k[32], b[64], kw[96];
        float x = 350.0f + i * 118.0f;
        float y = 500.0f - (i == 0 || i == 4 ? 0.0f : 18.0f);
        (void)snprintf(k, sizeof(k), "board.card.%d", i + 1);
        (void)t_frame(c, k, x, y, 106, 150, 8, "", i == 2 ? c->selected : c->elevated);
        (void)snprintf(k, sizeof(k), "board.card.%d.cost", i + 1);
        (void)snprintf(b, sizeof(b), "%d", i + 1);
        (void)t_badge(c, k, x + 6, y + 6, 26, 26, 9, 1, b, c->accent);
        (void)snprintf(k, sizeof(k), "board.card.%d.name", i + 1);
        (void)t_label_style(c, k, x + 8, y + 36, 90, 36, 9, L(c, names_en[i], names_zh[i]), c->text, 12.0, 1);
        (void)snprintf(k, sizeof(k), "board.card.%d.rich", i + 1);
        (void)snprintf(kw, sizeof(kw), "%s", L(c, "{c=#FFD166}Taunt{/c}\nBattlecry: +1", "{c=#FFD166}嘲讽{/c}\n战吼：+1"));
        (void)t_rich(c, k, x + 8, y + 78, 90, 40, 9, kw, c->text, 10.0);
        (void)snprintf(k, sizeof(k), "board.card.%d.atk", i + 1);
        (void)snprintf(b, sizeof(b), "A%d  H%d", 2 + i, 3 + i);
        (void)t_label_style(c, k, x + 6, y + 122, 94, 22, 9, b, c->text, 12.0, 1);
    }
    (void)t_rich(c, "board.log", 40, 360, 280, 190, 6,
                 L(c, "{b}Action log{/b}\nYou played Flame Imp.\nEnemy cast Arc Bolt.\n{c=#EF4444}Invalid target!{/c}",
                   "{b}行动记录{/b}\n你打出了烈焰小鬼。\n敌方施放奥术箭。\n{c=#EF4444}目标无效！{/c}"), c->text, 12.0);
    (void)t_panel(c, "board.targeting", 40, 200, 280, 130, 5, c->selected);
    (void)t_rich(c, "board.targeting.text", 56, 216, 248, 100, 6,
                 L(c, "{b}Drag to target{/b}\n{c=#FFD166}Arrow -> Enemy Hero{/c}\nRelease to play card.",
                   "{b}拖动以指定目标{/b}\n{c=#FFD166}箭头 -> 敌方英雄{/c}\n松开即可出牌。"), c->text, 12.0);
    (void)t_toggle(c, "board.preview", 40, 150, 180, 32, 5, L(c, "Card Preview", "卡牌预览"), true);
}

static void card_collection(TplCtx *c) {
    int i;
    t_page_begin(c, c->m, "card_collection", L(c, "Collection", "收藏"), c->lang, c->mode);
    (void)t_label_style(c, "col.title", 40, 26, 400, 40, 5, L(c, "CARD COLLECTION", "卡牌收藏"), c->text, 28.0, 0);
    (void)t_tabs(c, "col.filter", 40, 80, 480, 30, 5, L(c, "All|Fire|Water|Shadow", "全部|火|水|暗"), 1, 1);
    t_make_text_input_bg(c, "col.search", 540, 80, 240, 30, 5, L(c, "Search collection", "搜索收藏"));
    (void)t_dropdown(c, "col.sort", 800, 80, 180, 30, 5, L(c, "Sort: Mana", "排序：法力"));
    (void)t_grid_panel(c, "col.grid", 40, 130, 760, 520, 4, c->elevated);
    for (i = 0; i < 12; ++i) {
        char k[32], b[48];
        int col = i % 4, row = i / 4;
        float x = 56.0f + col * 184.0f, y = 146.0f + row * 160.0f;
        (void)snprintf(k, sizeof(k), "col.card.%d", i + 1);
        (void)t_frame(c, k, x, y, 172, 144, 5, "", i == 1 ? c->selected : c->hover);
        (void)snprintf(k, sizeof(k), "col.card.%d.name", i + 1);
        (void)snprintf(b, sizeof(b), "%s %d", L(c, "Card", "卡牌"), i + 1);
        (void)t_label_style(c, k, x + 10, y + 42, 152, 30, 6, b, c->text, 15.0, 1);
        (void)snprintf(k, sizeof(k), "col.card.%d.rich", i + 1);
        (void)t_rich(c, k, x + 10, y + 74, 152, 28, 6,
                     L(c, "{c=#FFD166}Charge{/c}  Cost 2", "{c=#FFD166}冲锋{/c}  费用 2"), c->text, 11.0);
        (void)snprintf(k, sizeof(k), "col.card.%d.badge", i + 1);
        (void)t_badge(c, k, x + 132, y + 8, 30, 24, 7, 2, "2", c->warning);
        (void)snprintf(k, sizeof(k), "col.card.%d.pick", i + 1);
        (void)t_button(c, k, x + 10, y + 102, 152, 30, 6, L(c, "Select", "选择"), i == 1, 0u);
    }
    (void)t_scrollbar(c, "col.scroll", 804, 130, 12, 520, 6, 40, 0);
    (void)t_frame(c, "col.preview", 844, 130, 396, 380, 5, "", c->selected);
    (void)t_label_style(c, "col.preview.title", 864, 150, 356, 34, 6, L(c, "Preview Card", "预览卡牌"), c->text, 20.0, 0);
    (void)t_rich(c, "col.preview.text", 864, 200, 356, 200, 6,
                 L(c, "{b}Spell{/b}  Cost 2\n{c=#FFD166}Deal 3 damage. Draw a card.{/c}\n\nKeyword: {b}Charge{/b}",
                   "{b}法术{/b}  费用 2\n{c=#FFD166}造成 3 点伤害并抽一张牌。{/c}\n\n关键词：{b}冲锋{/b}"), c->text, 14.0);
    (void)t_button(c, "col.craft", 864, 450, 160, 36, 6, L(c, "Craft", "合成"), true, 0u);
    (void)t_button(c, "col.disenchant", 1044, 450, 160, 36, 6, L(c, "Disenchant", "分解"), false, 0u);
}

static void card_deck(TplCtx *c) {
    int i;
    t_page_begin(c, c->m, "card_deck", L(c, "Deck Builder", "卡组构筑"), c->lang, c->mode);
    (void)t_label_style(c, "deck2.title", 40, 26, 500, 40, 5, L(c, "DECK BUILDER", "卡组构筑"), c->text, 28.0, 0);
    (void)t_tabs(c, "deck2.filter", 40, 80, 420, 30, 5, L(c, "All|Fire|Control|Aggro", "全部|火|控制|快攻"), 0, 1);
    t_make_text_input_bg(c, "deck2.search", 480, 80, 240, 30, 5, L(c, "Search cards", "搜索卡牌"));
    (void)t_label_style(c, "deck2.count", 760, 80, 180, 28, 5, L(c, "Deck 18 / 30", "卡组 18 / 30"), c->text, 14.0, 0);
    (void)t_progress(c, "deck2.countbar", 940, 84, 260, 18, 5, 18, 30, 0, c->accent, c->elevated, NULL);
    (void)t_panel(c, "deck2.list_bg", 40, 130, 620, 420, 4, c->elevated);
    for (i = 0; i < 8; ++i) {
        char k[32], b[64];
        float y = 144.0f + i * 48.0f;
        (void)snprintf(k, sizeof(k), "deck2.slot.%d", i + 1);
        (void)snprintf(b, sizeof(b), "%d. %s %d   x%d", i + 1, L(c, "Card", "卡牌"), i + 1, i < 2 ? 2 : 1);
        (void)t_button(c, k, 56, y, 380, 38, 5, b, false, 0u);
        (void)snprintf(k, sizeof(k), "deck2.slot.%d.up", i + 1);
        (void)t_button(c, k, 446, y, 86, 38, 5, L(c, "Up", "上移"), false, 0u);
        (void)snprintf(k, sizeof(k), "deck2.slot.%d.down", i + 1);
        (void)t_button(c, k, 540, y, 86, 38, 5, L(c, "Down", "下移"), false, 0u);
    }
    (void)t_panel(c, "deck2.pool_bg", 680, 130, 560, 420, 4, c->elevated);
    (void)t_label_style(c, "deck2.pool.title", 696, 144, 400, 28, 5, L(c, "CARD POOL", "卡牌池"), c->muted, 14.0, 0);
    for (i = 0; i < 6; ++i) {
        char k[32], b[64];
        int col = i % 2, row = i / 2;
        float x = 696.0f + col * 264.0f, y = 184.0f + row * 112.0f;
        (void)snprintf(k, sizeof(k), "deck2.pool.%d", i + 1);
        (void)t_frame(c, k, x, y, 250, 100, 5, "", c->hover);
        (void)snprintf(k, sizeof(k), "deck2.pool.%d.name", i + 1);
        (void)snprintf(b, sizeof(b), "%s %d", L(c, "Card", "卡牌"), i + 1);
        (void)t_label_style(c, k, x + 12, y + 12, 150, 26, 6, b, c->text, 15.0, 0);
        (void)snprintf(k, sizeof(k), "deck2.pool.%d.rich", i + 1);
        (void)t_rich(c, k, x + 12, y + 44, 226, 24, 6,
                     L(c, "{c=#FFD166}Battlecry{/c}: Gain +1/+1", "{c=#FFD166}战吼{/c}：获得 +1/+1"), c->text, 11.0);
        (void)snprintf(k, sizeof(k), "deck2.pool.%d.add", i + 1);
        (void)t_button(c, k, x + 170, y + 10, 68, 30, 6, L(c, "+ Add", "+ 加入"), false, 0u);
    }
    t_make_text_input_bg(c, "deck2.import", 40, 574, 580, 32, 5, L(c, "Deck code / import string", "卡组代码 / 导入字符串"));
    (void)t_button(c, "deck2.do_import", 636, 574, 120, 32, 5, L(c, "Import", "导入"), false, 0u);
    (void)t_button(c, "deck2.do_export", 772, 574, 120, 32, 5, L(c, "Export", "导出"), false, 0u);
    (void)t_button(c, "deck2.save", 908, 574, 140, 32, 5, L(c, "Save Deck", "保存卡组"), true, 0u);
}

uim_Result uim_template_build_card(UIM_ComponentManager *manager,
                                   uim_TemplateLang lang, uim_ThemeMode theme_mode,
                                   uim_PageId *out_entry_page) {
    TplCtx c;
    if (!manager || !out_entry_page) return uim_ERR_ARGUMENT;
    memset(&c, 0, sizeof(c));
    c.m = manager;
    c.lang = lang;
    c.mode = theme_mode;
    card_board(&c);
    if (c.page == uim_PAGE_INVALID) return uim_ERR_STATE;
    *out_entry_page = c.page;
    card_collection(&c);
    card_deck(&c);
    return uim_OK;
}

/* ===================== Tower defense template ===================== */
static void td_hud(TplCtx *c) {
    t_page_begin(c, c->m, "td_hud", L(c, "Tower Defense HUD", "塔防 HUD"), c->lang, c->mode);
    (void)t_frame(c, "td.hud.wave", 24, 22, 300, 88, 5, L(c, "WAVE 3 / 10", "波次 3 / 10"), c->elevated);
    (void)t_progress(c, "td.hud.lives", 350, 24, 260, 22, 6, 18, 20, 0, c->success, c->elevated, "LIVES 18 / 20");
    (void)t_label(c, "td.hud.gold", 640, 24, 200, 30, 6, L(c, "GOLD 250", "金币 250"));
    (void)t_label(c, "td.hud.speed", 860, 24, 200, 30, 6, L(c, "SPEED x1", "倍速 x1"));
    (void)t_button(c, "td.hud.pause", 1120, 24, 120, 36, 7, L(c, "Pause", "暂停"), false, 101u);
    (void)t_button(c, "td.hud.next_wave", 1080, 656, 176, 44, 7, L(c, "Next Wave", "下一波"), true, 102u);
}

static void td_build(TplCtx *c) {
    t_page_begin(c, c->m, "td_build", L(c, "Tower Build Menu", "塔建造菜单"), c->lang, c->mode);
    (void)t_panel(c, "td.build.panel", 24, 360, 320, 340, 5, c->elevated);
    (void)t_label(c, "td.build.title", 40, 372, 280, 32, 6, L(c, "BUILD TOWER", "建造防御塔"));
    (void)t_button(c, "td.build.arrow", 40, 420, 288, 48, 7, L(c, "Arrow Tower  50", "箭塔  50"), true, 201u);
    (void)t_button(c, "td.build.cannon", 40, 476, 288, 48, 7, L(c, "Cannon Tower  80", "炮塔  80"), false, 202u);
    (void)t_button(c, "td.build.frost", 40, 532, 288, 48, 7, L(c, "Frost Tower  70", "冰塔  70"), false, 203u);
    (void)t_button(c, "td.build.cancel", 40, 620, 288, 44, 7, L(c, "Cancel", "取消"), false, 204u);
    (void)t_grid_panel(c, "td.build.grid", 400, 120, 560, 560, 4, c->surface);
}

static void td_tower(TplCtx *c) {
    t_page_begin(c, c->m, "td_tower", L(c, "Tower Detail", "防御塔详情"), c->lang, c->mode);
    (void)t_panel(c, "td.tower.panel", 880, 120, 360, 360, 5, c->elevated);
    (void)t_label(c, "td.tower.name", 896, 132, 320, 32, 6, L(c, "Arrow Tower  Lv.2", "箭塔  2 级"));
    (void)t_progress(c, "td.tower.range", 896, 180, 320, 22, 6, 72, 100, 0, c->accent, c->surface, L(c, "Range", "射程"));
    (void)t_progress(c, "td.tower.damage", 896, 212, 320, 22, 6, 55, 100, 0, c->warning, c->surface, L(c, "Damage", "伤害"));
    (void)t_progress(c, "td.tower.rate", 896, 244, 320, 22, 6, 38, 100, 0, c->success, c->surface, L(c, "Fire Rate", "攻速"));
    (void)t_toggle(c, "td.tower.targeting", 896, 290, 320, 34, 7, L(c, "Prefer Strongest", "优先最强"), false);
    (void)t_button(c, "td.tower.upgrade", 896, 344, 150, 44, 7, L(c, "Upgrade  60", "升级  60"), true, 301u);
    (void)t_button(c, "td.tower.sell", 1062, 344, 150, 44, 7, L(c, "Sell  45", "出售  45"), false, 302u);
}

static void td_result(TplCtx *c) {
    t_page_begin(c, c->m, "td_result", L(c, "Wave Result", "关卡结算"), c->lang, c->mode);
    (void)t_dialog(c, "td.result.dialog", 340, 160, 600, 380, 8, L(c, "VICTORY", "胜利"));
    (void)t_label(c, "td.result.stars", 380, 250, 520, 40, 9, L(c, "Stars: 3 / 3", "星级：3 / 3"));
    (void)t_label(c, "td.result.gold", 380, 300, 520, 32, 9, L(c, "Gold earned: 250", "获得金币：250"));
    (void)t_button(c, "td.result.next", 520, 440, 240, 48, 9, L(c, "Next Level", "下一关"), true, 401u);
    (void)t_button(c, "td.result.retry", 520, 496, 240, 44, 9, L(c, "Retry", "重试"), false, 402u);
}

uim_Result uim_template_build_tower_defense(UIM_ComponentManager *manager,
                                            uim_TemplateLang lang, uim_ThemeMode theme_mode,
                                            uim_PageId *out_entry_page) {
    TplCtx c;
    if (!manager || !out_entry_page) return uim_ERR_ARGUMENT;
    memset(&c, 0, sizeof(c));
    c.m = manager;
    c.lang = lang;
    c.mode = theme_mode;
    td_hud(&c);
    if (c.page == uim_PAGE_INVALID) return uim_ERR_STATE;
    *out_entry_page = c.page;
    td_build(&c);
    td_tower(&c);
    td_result(&c);
    return uim_OK;
}

/* ===================== Card board drag_drop targets ===================== */
uim_Result uim_template_card_drag_targets(UIM_ComponentManager *manager, uim_PageId page,
                                          struct uim_DropTarget *out, size_t cap,
                                          size_t *out_count) {
    size_t i, n = 0u;
    if (!manager || page == uim_PAGE_INVALID || !out || !out_count) return uim_ERR_ARGUMENT;
    if (cap < 9u) return uim_ERR_BUFFER;
    for (i = 0u; i < 9u; i++) {
        char key[32];
        uim_NodeId node = uim_NODE_INVALID;
        uim_NodeInfo info;
        uim_DropTarget *t = &out[i];
        if (i < 4u) (void)snprintf(key, sizeof(key), "board.slot.%u", (unsigned)(i + 1u));
        else (void)snprintf(key, sizeof(key), "board.card.%u", (unsigned)(i - 3u));
        if (uim_node_find_stable_key(manager, page, key, &node) != uim_OK) return uim_ERR_NOT_FOUND;
        if (uim_node_get(manager, node, &info) != uim_OK) return uim_ERR_NOT_FOUND;
        memset(t, 0, sizeof(*t));
        t->rect.x = info.local_rect.x;
        t->rect.y = info.local_rect.y;
        t->rect.width = info.local_rect.width;
        t->rect.height = info.local_rect.height;
        t->flags = UIM_DROP_TARGET_ENABLED;
        if (i < 4u) {
            t->id = (uint32_t)(i + 1u);
            t->group_id = 1u;
            t->insert_axis = UIM_DROP_INSERT_NONE;
            t->snap_mode = UIM_DROP_SNAP_RECT;
            t->snap_rect = t->rect;
            t->z_order = 0;
        } else {
            t->id = (uint32_t)(10u + i - 3u);
            t->group_id = 0u;
            t->insert_axis = UIM_DROP_INSERT_NONE;
            t->snap_mode = UIM_DROP_SNAP_NONE;
            t->z_order = 1;
        }
        n++;
    }
    *out_count = n;
    return uim_OK;
}

/* ===================== Interaction / tick / motion ===================== */
static bool t_point_in_rect(const uim_Rect *r, float x, float y) {
    return r && x >= r->x && y >= r->y && x <= r->x + r->width && y <= r->y + r->height;
}

static bool t_interactive_type(uint32_t type) {
    return type == uim_COMPONENT_BUTTON || type == uim_COMPONENT_TOGGLE ||
           type == uim_COMPONENT_SLIDER || type == uim_COMPONENT_TABS ||
           type == uim_COMPONENT_STEPPER;
}

uim_Result uim_template_click(UIM_ComponentManager *manager, uim_PageId page,
                              float x, float y, char *out_key, size_t out_key_cap) {
    size_t count = 0u, i, best = (size_t)-1;
    int best_z = -2147483647;
    uim_NodeInfo pick, info;
    uim_ComponentInstanceInfo ci;
    uim_Value v;
    if (!manager || page == uim_PAGE_INVALID) return uim_ERR_ARGUMENT;
    if (uim_page_get_node_count(manager, page, &count) != uim_OK) return uim_ERR_NOT_FOUND;
    for (i = 0u; i < count; ++i) {
        uim_NodeInfo candidate;
        uim_ComponentInstanceInfo cinst;
        if (uim_page_get_node_at(manager, page, i, &candidate) != uim_OK) continue;
        if (!candidate.visible || !candidate.enabled) continue;
        if (uim_node_component_get_at(manager, candidate.id, 0u, &cinst) != uim_OK) continue;
        if (!t_interactive_type(cinst.type_id) || !t_point_in_rect(&candidate.local_rect, x, y)) continue;
        if (candidate.z_order > best_z) { best_z = candidate.z_order; best = i; }
    }
    if (best == (size_t)-1) return uim_ERR_NOT_FOUND;
    if (uim_page_get_node_at(manager, page, best, &pick) != uim_OK ||
        uim_node_component_get_at(manager, pick.id, 0u, &ci) != uim_OK)
        return uim_ERR_NOT_FOUND;
    if (out_key && out_key_cap > 0u) {
        (void)snprintf(out_key, out_key_cap, "%s", pick.stable_key ? pick.stable_key : "");
    }
    switch (ci.type_id) {
    case uim_COMPONENT_BUTTON:
        if (pick.action_id != 0u) (void)uim_user_action(manager, pick.id, uim_value_int(1));
        return uim_OK;
    case uim_COMPONENT_TOGGLE: {
        bool checked = false;
        if (uim_component_instance_get_property(manager, ci.instance_id, uim_PROPERTY_CHECKED, &v) == uim_OK &&
            v.type == uim_VALUE_BOOL) checked = v.as.boolean;
        (void)uim_component_instance_set_property(manager, ci.instance_id, uim_PROPERTY_CHECKED,
                                                  uim_value_bool(!checked));
        return uim_OK;
    }
    case uim_COMPONENT_SLIDER: {
        double minv = 0.0, maxv = 100.0, value;
        double frac = (x - pick.local_rect.x) / (pick.local_rect.width > 0.0f ? pick.local_rect.width : 1.0f);
        if (frac < 0.0) frac = 0.0;
        if (frac > 1.0) frac = 1.0;
        if (uim_component_instance_get_property(manager, ci.instance_id, uim_PROPERTY_MIN, &v) == uim_OK &&
            (v.type == uim_VALUE_FLOAT64 || v.type == uim_VALUE_INT64))
            minv = v.type == uim_VALUE_FLOAT64 ? v.as.real : (double)v.as.integer;
        if (uim_component_instance_get_property(manager, ci.instance_id, uim_PROPERTY_MAX, &v) == uim_OK &&
            (v.type == uim_VALUE_FLOAT64 || v.type == uim_VALUE_INT64))
            maxv = v.type == uim_VALUE_FLOAT64 ? v.as.real : (double)v.as.integer;
        value = minv + (maxv - minv) * frac;
        (void)uim_component_instance_set_property(manager, ci.instance_id, uim_PROPERTY_VALUE,
                                                  uim_value_float(value));
        return uim_OK;
    }
    case uim_COMPONENT_TABS: {
        const char *labels = NULL;
        size_t pos, n = 1u, idx;
        double frac = (x - pick.local_rect.x) / (pick.local_rect.width > 0.0f ? pick.local_rect.width : 1.0f);
        if (uim_component_instance_get_property(manager, ci.instance_id, uim_PROPERTY_TEXT, &v) == uim_OK &&
            v.type == uim_VALUE_STRING && v.as.string.data != NULL) {
            labels = v.as.string.data;
            for (pos = 0u; labels[pos] != '\0'; ++pos) if (labels[pos] == '|') ++n;
        }
        if (frac < 0.0) frac = 0.0;
        if (frac >= 1.0) frac = 0.999999;
        idx = (size_t)(frac * (double)n);
        if (idx >= n) idx = n - 1u;
        (void)uim_component_instance_set_property(manager, ci.instance_id, uim_PROPERTY_VALUE,
                                                  uim_value_float((double)idx));
        return uim_OK;
    }
    case uim_COMPONENT_STEPPER: {
        double value = 0.0, step = 1.0, minv = 0.0, maxv = 100.0;
        float rel = (x - pick.local_rect.x) / (pick.local_rect.width > 0.0f ? pick.local_rect.width : 1.0f);
        if (uim_component_instance_get_property(manager, ci.instance_id, uim_PROPERTY_VALUE, &v) == uim_OK &&
            v.type == uim_VALUE_FLOAT64) value = v.as.real;
        if (uim_component_instance_get_property(manager, ci.instance_id, uim_PROPERTY_STEP, &v) == uim_OK &&
            v.type == uim_VALUE_FLOAT64) step = v.as.real;
        if (uim_component_instance_get_property(manager, ci.instance_id, uim_PROPERTY_MIN, &v) == uim_OK &&
            v.type == uim_VALUE_FLOAT64) minv = v.as.real;
        if (uim_component_instance_get_property(manager, ci.instance_id, uim_PROPERTY_MAX, &v) == uim_OK &&
            v.type == uim_VALUE_FLOAT64) maxv = v.as.real;
        if (rel < 0.28f) value -= step;
        else if (rel > 0.72f) value += step;
        if (value < minv) value = minv;
        if (value > maxv) value = maxv;
        (void)uim_component_instance_set_property(manager, ci.instance_id, uim_PROPERTY_VALUE,
                                                  uim_value_float(value));
        return uim_OK;
    }
    default:
        break;
    }
    return uim_ERR_NOT_FOUND;
}

uim_Result uim_template_tick_cooldowns(UIM_ComponentManager *manager, uim_PageId page, float dt) {
    size_t count = 0u, i;
    if (!manager || page == uim_PAGE_INVALID || !isfinite(dt) || dt < 0.0f)
        return uim_ERR_ARGUMENT;
    if (uim_page_get_node_count(manager, page, &count) != uim_OK) return uim_ERR_NOT_FOUND;
    for (i = 0u; i < count; ++i) {
        uim_NodeInfo info;
        uim_ComponentInstanceInfo ci;
        uim_Value v;
        double value, minv, maxv;
        int64_t variant = 0;
        if (uim_page_get_node_at(manager, page, i, &info) != uim_OK) continue;
        if (uim_node_component_get_at(manager, info.id, 0u, &ci) != uim_OK) continue;
        if (ci.type_id != uim_COMPONENT_PROGRESS) continue;
        if (uim_component_instance_get_property(manager, ci.instance_id, uim_PROPERTY_VARIANT, &v) != uim_OK ||
            v.type != uim_VALUE_INT64 || v.as.integer != 2) continue;
        variant = v.as.integer;
        (void)variant;
        value = 0.0; minv = 0.0; maxv = 100.0;
        if (uim_component_instance_get_property(manager, ci.instance_id, uim_PROPERTY_VALUE, &v) == uim_OK &&
            (v.type == uim_VALUE_FLOAT64 || v.type == uim_VALUE_INT64))
            value = v.type == uim_VALUE_FLOAT64 ? v.as.real : (double)v.as.integer;
        if (uim_component_instance_get_property(manager, ci.instance_id, uim_PROPERTY_MIN, &v) == uim_OK &&
            (v.type == uim_VALUE_FLOAT64 || v.type == uim_VALUE_INT64))
            minv = v.type == uim_VALUE_FLOAT64 ? v.as.real : (double)v.as.integer;
        if (uim_component_instance_get_property(manager, ci.instance_id, uim_PROPERTY_MAX, &v) == uim_OK &&
            (v.type == uim_VALUE_FLOAT64 || v.type == uim_VALUE_INT64))
            maxv = v.type == uim_VALUE_FLOAT64 ? v.as.real : (double)v.as.integer;
        value -= (double)dt;
        if (value < minv) value = minv;
        if (value > maxv) value = maxv;
        (void)uim_component_instance_set_property(manager, ci.instance_id, uim_PROPERTY_VALUE,
                                                  uim_value_float(value));
    }
    return uim_OK;
}

void uim_template_reveal_start(void *queue_storage) {
    uim_MotionQueue *q = (uim_MotionQueue *)queue_storage;
    if (!q) return;
    (void)uim_motion_queue_init(q);
    (void)uim_motion_queue_add(q, 0.0f, 0.25f, 0.0f, 1.0f, 0, uim_EASE_QUAD_OUT);
    (void)uim_motion_queue_add(q, 0.0f, 0.30f, 0.85f, 1.0f, 1, uim_EASE_BACK_OUT);
    (void)uim_motion_queue_add(q, 0.0f, 0.30f, 24.0f, 0.0f, 2, uim_EASE_CUBIC_OUT);
}

void uim_template_reveal_tick(void *queue_storage, float dt, uim_TemplateReveal *out) {
    uim_MotionQueue *q = (uim_MotionQueue *)queue_storage;
    if (!q || !out) return;
    (void)uim_motion_queue_tick(q, dt, NULL);
    out->alpha = uim_motion_queue_value(q, 0);
    out->scale = uim_motion_queue_value(q, 1);
    out->lift = uim_motion_queue_value(q, 2);
    out->finished = uim_motion_queue_finished(q);
}

const char *uim_template_combat_page_manifest(size_t index) {
    static const char *pages[] = { "combat_hud", "combat_lobby", "combat_party", "combat_loadout",
                                   "combat_rank", "combat_settings", "combat_keybind" };
    return index < sizeof(pages) / sizeof(pages[0]) ? pages[index] : NULL;
}
const char *uim_template_anime_page_manifest(size_t index) {
    static const char *pages[] = { "anime_main", "anime_party", "anime_character",
                                   "anime_inventory", "anime_wish", "anime_events" };
    return index < sizeof(pages) / sizeof(pages[0]) ? pages[index] : NULL;
}
const char *uim_template_card_page_manifest(size_t index) {
    static const char *pages[] = { "card_board", "card_collection", "card_deck" };
    return index < sizeof(pages) / sizeof(pages[0]) ? pages[index] : NULL;
}

const char *uim_template_tower_defense_page_manifest(size_t index) {
    static const char *pages[] = { "td_hud", "td_build", "td_tower", "td_result" };
    return index < sizeof(pages) / sizeof(pages[0]) ? pages[index] : NULL;
}