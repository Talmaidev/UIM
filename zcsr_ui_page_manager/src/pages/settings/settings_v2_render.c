/* settings_v2_render.c — document-driven settings page v2, Paint-chain render seam.
 *
 * The uipage_view_* translation layer is the engine-render integration and is
 * only built inside a consumer that supplies the `zcsr_ui` target. This TU
 * holds the thin render/build_paint wrappers that feed the page's owned
 * component manager + page id into the shared UIPageView chain. The state
 * machine / document / input / callback code stays in settings_v2.c, which
 * keeps zero uipage_view_* references and compiles in standalone UIM builds.
 *
 * 渲染接缝：uipage_view_* 翻译层是引擎渲染集成，仅在提供 zcsr_ui 的消费方构建中
 * 出现。本文件只放把页面所持管理器 + 页面 ID 交给共享 UIPageView 链的薄包装；
 * 状态机/文档/输入/回调留在 settings_v2.c，后者零 uipage_view_* 引用，可在
 * standalone UIM 构建中无条件编译。
 */
#include "../../../include/zcsr_ui_page_manager/ui_settings_v2.h"

#include "uim_page_view.h"

bool uim_settings_page_v2_render(uim_SettingsPageV2 *page, struct UIPageView *view,
                                 struct zcsr_gl_renderer *renderer,
                                 int x, int y, int w, int h) {
    if (!page || !view || !page->manager) return false;
    uipage_view_set_dpi_scale(view, page->dpi_scale);
    return uipage_view_render(view, renderer, page->manager, page->page, x, y, w, h);
}

bool uim_settings_page_v2_build_paint(uim_SettingsPageV2 *page, struct UIPageView *view,
                                      int x, int y, int w, int h,
                                      struct zcsr_paint_buffer **out_buffer,
                                      struct zcsr_paint_target *out_target) {
    if (!page || !view || !page->manager) return false;
    uipage_view_set_dpi_scale(view, page->dpi_scale);
    return uipage_view_build_paint(view, page->manager, page->page, x, y, w, h,
                                   out_buffer, out_target);
}
