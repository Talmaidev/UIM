/* ui_menu.h — reusable vertical menu, document/atom + Paint chain.
 *
 * Reusable vertical menu: a title plus multiple items, with keyboard navigation
 * and highlight. Interaction is a pure state machine; drawing goes through the
 * UIM document (component manager / page nodes) translated to neutral Paint
 * primitives by the shared UIPageView chain. The menu never calls any GL fill
 * rect / text primitive directly.
 *
 * 通用垂直菜单：标题 + 多个菜单项，键盘导航与高亮。交互为纯状态机；绘制经 UIM
 * 文档（组件管理器 / 页面节点）由共享 UIPageView 链翻译成中立 Paint 原语；菜单
 * 不再直接调用任何 GL fill rect / text 原语。
 *
 * 特性:
 *   - 键盘上下导航 (Up/Down / W/S)
 *   - Enter/Space 确认, ESC 取消
 *   - 当前选中项高亮 (背景节点 + 文字色)
 *   - 支持禁用项 (跳过, 灰色显示)
 *   - 位置/尺寸/颜色经文档节点属性承载
 *
 * 渲染契约:
 *   - 调用方持有并借用 UIPageView（字体提供方 / DPI 由视图供给）；
 *   - `zcsr_menu_render` 走 `uipage_view_render`（提交 GL）；
 *   - `zcsr_menu_build_paint` 走 `uipage_view_build_paint`（无头，取 Paint 缓冲）。
 *
 * 调用方迁移：当前仓内无旧 `zcsr_glrender` 直接调用方。旧自绘签名
 * `zcsr_menu_render(menu, renderer)` 已替换为视图链渲染；新增 build_paint 无头路径。
 */
#ifndef ZCSR_MENU_UI_H
#define ZCSR_MENU_UI_H

#include "zcsr/input.h"
#include "uim_types.h"
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

struct UIPageView;
struct zcsr_gl_renderer;
struct zcsr_paint_buffer;
struct zcsr_paint_target;

/* A menu item. 一个菜单项。 */
typedef struct {
    const char* label;   /* Display text / 显示文字 */
    int         id;      /* ID returned on selection (caller-defined, recommended >= 0) / 选中时返回的 ID (调用者自定义, 建议 >= 0) */
    bool        disabled;/* Disabled: not selectable, shown gray / 禁用: 不可选中, 灰色显示 */
} zcsr_menu_item;

/* Menu configuration; the caller owns it and required fields are copied at create.
 * 菜单配置 (调用者拥有, create 时复制所需字段)。 */
typedef struct {
    const char*         title;       /* Title (NULL means no title) / 标题 (NULL 表示无标题) */
    const zcsr_menu_item* items;     /* Menu item array / 菜单项数组 */
    int                 item_count;  /* Menu item count / 菜单项数量 */
    int                 x;           /* Menu top-left x / 菜单左上角 x */
    int                 y;           /* Menu top-left y (title position) / 菜单左上角 y (标题位置) */
    int                 item_height; /* Item height in pixels (default 36) / 每项高度 (像素, 默认 36) */
    float               text_scale;  /* Text scale (default 2.0) / 文字缩放 (默认 2.0) */

    /* Colors; any may be default, passing 0 uses the default.
     * 颜色 (均可为默认, 传 0 则用默认值)。 */
    float title_r, title_g, title_b;       /* Title color, default 1.0,0.9,0.5 / 标题颜色, 默认 1.0,0.9,0.5 */
    float item_r,  item_g,  item_b;        /* Normal item text color, default 0.8,0.8,0.8 / 普通项文字色, 默认 0.8,0.8,0.8 */
    float sel_r,   sel_g,   sel_b;         /* Selected item text color, default 1.0,1.0,1.0 / 选中项文字色, 默认 1.0,1.0,1.0 */
    float sel_bg_r, sel_bg_g, sel_bg_b;    /* Selected item background color, default 0.2,0.4,0.8 / 选中项背景色, 默认 0.2,0.4,0.8 */
    float disabled_r, disabled_g, disabled_b; /* Disabled item text color, default 0.4,0.4,0.4 / 禁用项文字色, 默认 0.4,0.4,0.4 */
} zcsr_menu_config;

typedef struct zcsr_menu zcsr_menu;

/* Create the menu. buf is caller-supplied and at least sizeof(zcsr_menu); the
 * owned UIM component manager and per-node arrays are allocated internally.
 * NULL means insufficient buf or invalid configuration.
 * 创建菜单. buf 由调用者提供, 至少 sizeof(zcsr_menu)；内部持有 UIM 组件管理器与
 * 逐节点数组。返回 NULL 表示 buf 不足或配置无效. */
zcsr_menu* zcsr_menu_create(void* buf, size_t bytes, const zcsr_menu_config* cfg);

/* Destroy the menu: releases the owned manager and node arrays. 销毁菜单：释放所持管理器与节点数组。 */
void zcsr_menu_destroy(zcsr_menu* menu);

/* Handle a key. Return:
 *   >=0: an item was confirmed; return its id
 *   -1:  no confirmation (ordinary navigation or unhandled key)
 *   -2:  ESC cancel
 * 处理按键. 返回:
 *   >=0: 用户确认了某项, 返回该项的 id
 *   -1:  无确认 (普通导航或按键未处理)
 *   -2:  用户按了 ESC 取消
 */
int zcsr_menu_handle_key(zcsr_menu* menu, zcsr_keycode key, zcsr_key_action action);

/* Render through the Paint chain into the current frame. The view is borrowed
 * for the call; the menu feeds its own manager + page to uipage_view_render.
 * 经 Paint 链渲染当前帧。view 为借用；菜单把自有 manager + page 交给 uipage_view_render。 */
bool zcsr_menu_render(zcsr_menu* menu, struct UIPageView* view,
                      struct zcsr_gl_renderer* renderer, int x, int y, int w, int h);

/* Headless Paint build: translate the menu page into the view's buffer without
 * a GL context. The buffer remains owned by the view.
 * 无头 Paint 构建：不走 GL，把菜单页面翻译进视图缓冲；缓冲归视图所有。 */
bool zcsr_menu_build_paint(zcsr_menu* menu, struct UIPageView* view,
                           int x, int y, int w, int h,
                           struct zcsr_paint_buffer** out_buffer,
                           struct zcsr_paint_target* out_target);

/* Selected item index (0-based); -1 means no valid item.
 * 当前选中项的索引 (0-based), -1 表示无有效项。 */
int zcsr_menu_get_selected_index(const zcsr_menu* menu);

/* Selected item id; -1 means no valid item. 当前选中项的 id, -1 表示无有效项。 */
int zcsr_menu_get_selected_id(const zcsr_menu* menu);

/* Reset selection to the first available item. 重置选择到第一个可用项。 */
void zcsr_menu_reset(zcsr_menu* menu);

/* Manually set the selected index; out-of-range or disabled is ignored.
 * 手动设置选中项索引 (越界或禁用则忽略)。 */
void zcsr_menu_set_selected(zcsr_menu* menu, int index);

/* Runtime-supplied DPI scale (>0); stored for the Paint chain. 运行时供给的 DPI 比例；供 Paint 链使用。 */
void zcsr_menu_set_dpi_scale(zcsr_menu* menu, float dpi_scale);

#ifdef __cplusplus
}
#endif

#endif /* ZCSR_MENU_UI_H */
