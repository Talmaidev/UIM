/* menu_page.c — reusable vertical menu, document/atom + Paint chain implementation.
 *
 * See ui_menu.h for the contract. The interaction state machine is pure; the
 * visual tree lives in a UIM component manager / page, and the shared
 * UIPageView translator produces the neutral Paint primitives. This unit never
 * calls a GL fill rect / text primitive directly.
 *
 * 交互状态机为纯逻辑；可视树位于 UIM 组件管理器 / 页面，共享 UIPageView 翻译器
 * 产出中立 Paint 原语；本单元不直接调用任何 GL fill rect / text 原语。
 */
#include "zcsr_ui_page_manager/ui_menu.h"

#include "uim_component_manager.h"
#include "uim_component_registry.h"
#include "uim_page_view.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define MENU_DEFAULT_ITEM_H 36
#define MENU_DEFAULT_TEXT_SCALE 2.0f
#define MENU_PAD_X 16.0f
#define MENU_BG_W 280.0f
#define MENU_TITLE_GAP 8.0f

struct zcsr_menu {
    const char*           title;
    const zcsr_menu_item* items;
    int                   item_count;
    int                   x, y;
    int                   item_height;
    float                 text_scale;
    float                 dpi_scale;

    /* Configured colors (0..1 RGBA). 配置颜色。 */
    float title_r, title_g, title_b;
    float item_r,  item_g,  item_b;
    float sel_r,   sel_g,   sel_b;
    float sel_bg_r, sel_bg_g, sel_bg_b;
    float disabled_r, disabled_g, disabled_b;

    int selected;  /* 当前选中索引, -1 = 无有效项 */

    /* Owned UIM document tree. 所持 UIM 文档树。 */
    UIM_ComponentManager *manager;
    uim_PageId            page;
    uim_NodeId            title_node;
    uim_ComponentInstanceId title_inst;
    uim_NodeId           *panel_node;
    uim_NodeId           *label_node;
    uim_ComponentInstanceId *panel_inst;
    uim_ComponentInstanceId *label_inst;
};

/* ---- helpers / 辅助 --------------------------------------------------------- */

static float def_color(float v, float d) { return (v == 0.0f) ? d : v; }

static int find_next_enabled(const zcsr_menu* m, int from, int dir) {
    if (m->item_count <= 0) return -1;
    int idx = from;
    int i;
    for (i = 0; i < m->item_count; i++) {
        idx += dir;
        if (idx < 0) idx = m->item_count - 1;
        if (idx >= m->item_count) idx = 0;
        if (!m->items[idx].disabled) return idx;
    }
    return -1;
}

static int first_enabled(const zcsr_menu* m) {
    int i;
    for (i = 0; i < m->item_count; i++) {
        if (!m->items[i].disabled) return i;
    }
    return -1;
}

/* Pack 0..1 RGBA into the UIM 0xAARRGGBB int64 property value. */
static int64_t pack_color(float r, float g, float b, float a) {
    uint32_t u = ((uint32_t)(a * 255.0f + 0.5f) << 24) |
                 ((uint32_t)(r * 255.0f + 0.5f) << 16) |
                 ((uint32_t)(g * 255.0f + 0.5f) << 8) |
                 (uint32_t)(b * 255.0f + 0.5f);
    return (int64_t)u;
}

static void set_prop_text(UIM_ComponentManager* m, uim_ComponentInstanceId inst,
                          const char* text) {
    if (inst == uim_COMPONENT_INSTANCE_INVALID || !text) return;
    (void)uim_component_instance_set_property(m, inst, uim_PROPERTY_TEXT,
                                              uim_value_string(text, strlen(text)));
}

static void set_prop_color(UIM_ComponentManager* m, uim_ComponentInstanceId inst,
                           uim_PropertyId prop, float r, float g, float b, float a) {
    if (inst == uim_COMPONENT_INSTANCE_INVALID) return;
    (void)uim_component_instance_set_property(m, inst, prop,
                                              uim_value_int(pack_color(r, g, b, a)));
}

/* Sync the highlight panel visibility and label colors to the state machine.
 * 按状态机同步高亮面板可见性与文字色。 */
static void menu_sync_state(zcsr_menu* m) {
    int i;
    if (!m->manager) return;
    for (i = 0; i < m->item_count; i++) {
        const zcsr_menu_item* it = &m->items[i];
        bool is_sel = (i == m->selected);
        float fg_r, fg_g, fg_b;

        (void)uim_node_set_visible(m->manager, m->panel_node[i], is_sel);

        if (it->disabled) {
            fg_r = m->disabled_r; fg_g = m->disabled_g; fg_b = m->disabled_b;
        } else if (is_sel) {
            fg_r = m->sel_r; fg_g = m->sel_g; fg_b = m->sel_b;
        } else {
            fg_r = m->item_r; fg_g = m->item_g; fg_b = m->item_b;
        }
        set_prop_color(m->manager, m->label_inst[i], uim_PROPERTY_COLOR,
                       fg_r, fg_g, fg_b, 1.0f);
    }
}

static int menu_title_h(const zcsr_menu* m) {
    return (m->title && m->title[0]) ? m->item_height + (int)MENU_TITLE_GAP : 0;
}

static uim_Result menu_build_tree(zcsr_menu* m) {
    UIM_ComponentManagerConfig cfg;
    uim_PageId page_id = uim_PAGE_INVALID;
    uim_NodeId node, root_node;
    uim_ComponentInstanceId inst = uim_COMPONENT_INSTANCE_INVALID;
    uim_NodeDesc desc;
    size_t i;
    uim_Result rc;
    int root_h = menu_title_h(m) + m->item_count * m->item_height;

    memset(&cfg, 0, sizeof(cfg));
    cfg.initial_page_capacity = 1u;
    cfg.initial_node_capacity = (size_t)m->item_count * 2u + 2u;

    rc = uim_component_manager_create(&cfg, &m->manager);
    if (rc != uim_OK) return rc;

    rc = uim_page_create(m->manager, "menu", &page_id);
    if (rc != uim_OK) goto fail_manager;
    m->page = page_id;

    /* Text-less root label; all title/item nodes hang off it. The translator
     * walks a single root subtree, so sibling root-level nodes are skipped. A
     * label root emits no fill rect; only the selected highlight panel does.
     * 无文本根标签；标题/项节点都挂在其下。根标签不产生 fill rect，仅选中高亮面板出填充。 */
    memset(&desc, 0, sizeof(desc));
    desc.stable_key = "menu.root";
    desc.page_id = page_id;
    desc.component_id = uim_COMPONENT_LABEL;
    desc.local_rect = (uim_Rect){ (float)m->x - 8.0f, (float)m->y, MENU_BG_W, (float)root_h };
    desc.visible = true;
    desc.enabled = true;
    desc.z_order = 0;
    desc.space = uim_SPACE_2D;
    rc = uim_node_create(m->manager, &desc, &root_node);
    if (rc != uim_OK) goto fail_manager;
    rc = uim_component_instance_attach(m->manager, root_node, uim_COMPONENT_LABEL, 1u, &inst);
    if (rc != uim_OK) goto fail_manager;

    /* Title label. 标题节点。 */
    if (m->title && m->title[0]) {
        memset(&desc, 0, sizeof(desc));
        desc.stable_key = "menu.title";
        desc.page_id = page_id;
        desc.parent_id = root_node;
        desc.component_id = uim_COMPONENT_LABEL;
        desc.local_rect = (uim_Rect){ (float)m->x, (float)m->y, MENU_BG_W, (float)m->item_height };
        desc.visible = true;
        desc.enabled = true;
        desc.z_order = 0;
        desc.space = uim_SPACE_2D;
        rc = uim_node_create(m->manager, &desc, &node);
        if (rc != uim_OK) goto fail_manager;
        m->title_node = node;
        rc = uim_component_instance_attach(m->manager, node, uim_COMPONENT_LABEL, 1u, &inst);
        if (rc != uim_OK) goto fail_manager;
        m->title_inst = inst;
        set_prop_text(m->manager, inst, m->title);
        set_prop_color(m->manager, inst, uim_PROPERTY_COLOR,
                       m->title_r, m->title_g, m->title_b, 1.0f);
        (void)uim_component_instance_set_property(
            m->manager, inst, uim_PROPERTY_FONT_SIZE,
            uim_value_float(14.0 * m->text_scale / MENU_DEFAULT_TEXT_SCALE));
    }

    /* Per-item highlight panel + label. 逐项高亮面板 + 标签。 */
    for (i = 0u; i < (size_t)m->item_count; ++i) {
        const zcsr_menu_item* it = &m->items[i];
        char key_buf[64];
        float row_y = (float)m->y + (float)menu_title_h(m) + (float)i * (float)m->item_height;

        snprintf(key_buf, sizeof(key_buf), "menu.item.bg.%zu", i);
        memset(&desc, 0, sizeof(desc));
        desc.stable_key = key_buf;
        desc.page_id = page_id;
        desc.parent_id = root_node;
        desc.component_id = uim_COMPONENT_PANEL;
        desc.local_rect = (uim_Rect){ (float)m->x - 8.0f, row_y - 2.0f,
                                      MENU_BG_W, (float)m->item_height - 4.0f };
        desc.visible = false;
        desc.enabled = true;
        desc.z_order = 0;
        desc.space = uim_SPACE_2D;
        rc = uim_node_create(m->manager, &desc, &node);
        if (rc != uim_OK) goto fail_manager;
        m->panel_node[i] = node;
        rc = uim_component_instance_attach(m->manager, node, uim_COMPONENT_PANEL, 1u, &inst);
        if (rc != uim_OK) goto fail_manager;
        m->panel_inst[i] = inst;
        set_prop_color(m->manager, inst, uim_PROPERTY_BACKGROUND,
                       m->sel_bg_r, m->sel_bg_g, m->sel_bg_b, 0.7f);

        snprintf(key_buf, sizeof(key_buf), "menu.item.label.%zu", i);
        memset(&desc, 0, sizeof(desc));
        desc.stable_key = key_buf;
        desc.page_id = page_id;
        desc.parent_id = root_node;
        desc.component_id = uim_COMPONENT_LABEL;
        desc.local_rect = (uim_Rect){ (float)m->x + MENU_PAD_X, row_y,
                                      MENU_BG_W - MENU_PAD_X, (float)m->item_height };
        desc.visible = true;
        desc.enabled = !it->disabled;
        desc.z_order = 1;
        desc.space = uim_SPACE_2D;
        rc = uim_node_create(m->manager, &desc, &node);
        if (rc != uim_OK) goto fail_manager;
        m->label_node[i] = node;
        rc = uim_component_instance_attach(m->manager, node, uim_COMPONENT_LABEL, 1u, &inst);
        if (rc != uim_OK) goto fail_manager;
        m->label_inst[i] = inst;
        set_prop_text(m->manager, inst, it->label);
        (void)uim_component_instance_set_property(
            m->manager, inst, uim_PROPERTY_FONT_SIZE,
            uim_value_float(14.0 * m->text_scale / MENU_DEFAULT_TEXT_SCALE));
    }

    rc = uim_page_resolve_layout(m->manager, page_id, 800.0f, 600.0f);
    if (rc != uim_OK) goto fail_manager;

    menu_sync_state(m);
    return uim_OK;

fail_manager:
    uim_component_manager_destroy(m->manager);
    m->manager = NULL;
    return rc;
}

/* ---- public API / 公开接口 -------------------------------------------------- */

zcsr_menu* zcsr_menu_create(void* buf, size_t bytes, const zcsr_menu_config* cfg) {
    size_t i;
    if (!buf || !cfg || bytes < sizeof(zcsr_menu)) return NULL;
    if (!cfg->items || cfg->item_count <= 0) return NULL;

    zcsr_menu* m = (zcsr_menu*)buf;
    memset(m, 0, sizeof(*m));

    m->title       = cfg->title;
    m->items       = cfg->items;
    m->item_count  = cfg->item_count;
    m->x           = cfg->x;
    m->y           = cfg->y;
    m->item_height = (cfg->item_height > 0) ? cfg->item_height : MENU_DEFAULT_ITEM_H;
    m->text_scale  = (cfg->text_scale > 0.0f) ? cfg->text_scale : MENU_DEFAULT_TEXT_SCALE;
    m->dpi_scale   = 1.0f;

    m->title_r    = def_color(cfg->title_r,    1.0f); m->title_g = def_color(cfg->title_g, 0.9f); m->title_b = def_color(cfg->title_b, 0.5f);
    m->item_r     = def_color(cfg->item_r,     0.8f); m->item_g  = def_color(cfg->item_g,  0.8f); m->item_b  = def_color(cfg->item_b,  0.8f);
    m->sel_r      = def_color(cfg->sel_r,      1.0f); m->sel_g   = def_color(cfg->sel_g,   1.0f); m->sel_b   = def_color(cfg->sel_b,   1.0f);
    m->sel_bg_r   = def_color(cfg->sel_bg_r,   0.2f); m->sel_bg_g= def_color(cfg->sel_bg_g, 0.4f); m->sel_bg_b= def_color(cfg->sel_bg_b, 0.8f);
    m->disabled_r = def_color(cfg->disabled_r, 0.4f); m->disabled_g=def_color(cfg->disabled_g,0.4f);m->disabled_b=def_color(cfg->disabled_b,0.4f);

    m->panel_node  = (uim_NodeId*)malloc(sizeof(uim_NodeId) * (size_t)m->item_count);
    m->label_node  = (uim_NodeId*)malloc(sizeof(uim_NodeId) * (size_t)m->item_count);
    m->panel_inst  = (uim_ComponentInstanceId*)malloc(sizeof(uim_ComponentInstanceId) * (size_t)m->item_count);
    m->label_inst  = (uim_ComponentInstanceId*)malloc(sizeof(uim_ComponentInstanceId) * (size_t)m->item_count);
    if (!m->panel_node || !m->label_node || !m->panel_inst || !m->label_inst) goto fail_alloc;

    for (i = 0u; i < (size_t)m->item_count; ++i) {
        m->panel_node[i] = uim_NODE_INVALID;
        m->label_node[i] = uim_NODE_INVALID;
        m->panel_inst[i] = uim_COMPONENT_INSTANCE_INVALID;
        m->label_inst[i] = uim_COMPONENT_INSTANCE_INVALID;
    }

    if (menu_build_tree(m) != uim_OK) goto fail_alloc;

    m->selected = first_enabled(m);
    menu_sync_state(m);
    return m;

fail_alloc:
    free(m->panel_node); free(m->label_node);
    free(m->panel_inst); free(m->label_inst);
    if (m->manager) uim_component_manager_destroy(m->manager);
    memset(m, 0, sizeof(*m));
    return NULL;
}

void zcsr_menu_destroy(zcsr_menu* menu) {
    if (!menu) return;
    if (menu->manager) uim_component_manager_destroy(menu->manager);
    free(menu->panel_node);
    free(menu->label_node);
    free(menu->panel_inst);
    free(menu->label_inst);
    memset(menu, 0, sizeof(*menu));
}

int zcsr_menu_handle_key(zcsr_menu* menu, zcsr_keycode key, zcsr_key_action action) {
    if (!menu || action != ZCSR_KEY_DOWN) return -1;

    switch (key) {
        case ZCSR_KEY_ARROW_UP:
        case ZCSR_KEY_W: {
            int next = find_next_enabled(menu, menu->selected, -1);
            if (next >= 0) { menu->selected = next; menu_sync_state(menu); }
            return -1;
        }
        case ZCSR_KEY_ARROW_DOWN:
        case ZCSR_KEY_S: {
            int next = find_next_enabled(menu, menu->selected, 1);
            if (next >= 0) { menu->selected = next; menu_sync_state(menu); }
            return -1;
        }
        case ZCSR_KEY_ENTER:
        case ZCSR_KEY_SPACE: {
            if (menu->selected >= 0 && menu->selected < menu->item_count) {
                if (!menu->items[menu->selected].disabled) {
                    return menu->items[menu->selected].id;
                }
            }
            return -1;
        }
        case ZCSR_KEY_ESCAPE:
            return -2;
        default:
            return -1;
    }
}

bool zcsr_menu_render(zcsr_menu* menu, struct UIPageView* view,
                      struct zcsr_gl_renderer* renderer, int x, int y, int w, int h) {
    if (!menu || !view || !menu->manager) return false;
    uipage_view_set_dpi_scale(view, menu->dpi_scale);
    return uipage_view_render(view, renderer, menu->manager, menu->page, x, y, w, h);
}

bool zcsr_menu_build_paint(zcsr_menu* menu, struct UIPageView* view,
                           int x, int y, int w, int h,
                           struct zcsr_paint_buffer** out_buffer,
                           struct zcsr_paint_target* out_target) {
    if (!menu || !view || !menu->manager) return false;
    uipage_view_set_dpi_scale(view, menu->dpi_scale);
    return uipage_view_build_paint(view, menu->manager, menu->page, x, y, w, h,
                                   out_buffer, out_target);
}

int zcsr_menu_get_selected_index(const zcsr_menu* menu) {
    return menu ? menu->selected : -1;
}

int zcsr_menu_get_selected_id(const zcsr_menu* menu) {
    if (!menu || menu->selected < 0 || menu->selected >= menu->item_count) return -1;
    return menu->items[menu->selected].id;
}

void zcsr_menu_reset(zcsr_menu* menu) {
    if (!menu) return;
    menu->selected = first_enabled(menu);
    menu_sync_state(menu);
}

void zcsr_menu_set_selected(zcsr_menu* menu, int index) {
    if (!menu) return;
    if (index < 0 || index >= menu->item_count) return;
    if (menu->items[index].disabled) return;
    menu->selected = index;
    menu_sync_state(menu);
}

void zcsr_menu_set_dpi_scale(zcsr_menu* menu, float dpi_scale) {
    if (!menu) return;
    if (dpi_scale > 0.0f) menu->dpi_scale = dpi_scale;
}
