/* UIM page render facade: the single UIM -> Paint translation entry.
 * It never mutates the document. The view is owned by the caller; this file
 * keeps no file-level singleton or mutable state.
 * UIM 页面渲染门面：唯一的 UIM → Paint 翻译入口。只读文档；view 归调用方所有，
 * 本文件不保留任何文件级单例或可变状态。 */
#include "uim_page_render.h"
#include "uim_page_view.h"

#include <stdbool.h>

bool zcsr_page_render(UIPageView* view,
                      zcsr_gl_renderer* renderer,
                      const UIM_ComponentManager* manager,
                      uim_PageId page,
                      int view_x, int view_y,
                      int view_w, int view_h,
                      const char* project_root) {
    if (view == NULL || renderer == NULL || manager == NULL ||
        page == uim_PAGE_INVALID || view_w <= 0 || view_h <= 0) {
        return false;
    }
    if (project_root != NULL) {
        (void)uipage_view_set_project_root(view, project_root);
    }
    return uipage_view_render(view, renderer, (UIM_ComponentManager*)manager,
                              page, view_x, view_y, view_w, view_h);
}
