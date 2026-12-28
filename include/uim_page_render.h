#ifndef UIM_PAGE_RENDER_H
#define UIM_PAGE_RENDER_H

/* Render a document page into the given viewport rectangle. The document is
 * read only; no node state is modified.
 * 把文档页面画到指定视口矩形；只读文档，不修改任何节点状态。
 *
 * Signature migration (W2 runtime/editor packages update the two call sites):
 *
 *   Retired old signature (no file-level state is kept any more):
 *     bool zcsr_page_render(zcsr_gl_renderer* renderer,
 *                           const UIM_ComponentManager* manager,
 *                           uim_PageId page,
 *                           int x, int y, int w, int h,
 *                           const char* project_root);
 *
 *   Current signature: the caller owns and passes the view explicitly. Multiple
 *   views may coexist; they share no state. The old single shared view was
 *   removed (it serialized player and editor previews and leaked renderer state).
 *
 * 签名迁移（W2 runtime/editor 包更新两处调用点：zcsr_runtime/player/player_module.c、
 * zcsr_editor/src/editor_document.c）。旧签名内部的文件级单例 view 已移除；新签名由
 * 调用方显式持有并传入 UIPageView，多 view 并存互不污染。
 */

#include "uim_project.h"
#include "uim_page_view.h"

#include "zcsr/gl_render.h"

#include <stdbool.h>

bool zcsr_page_render(UIPageView* view,
                      zcsr_gl_renderer* renderer,
                      const UIM_ComponentManager* manager,
                      uim_PageId page,
                      int view_x, int view_y,
                      int view_w, int view_h,
                      const char* project_root);

#endif
