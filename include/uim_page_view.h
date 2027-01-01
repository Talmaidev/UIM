#ifndef UIM_PAGE_VIEW_H
#define UIM_PAGE_VIEW_H
/* Per-owner UIM document -> Paint preview. player and editor both create and
 * own a UIPageView; the view has no file-level shared state.
 *
 * 归属清晰的 UIM 文档 → Paint 预览。player/editor 各自创建并持有 UIPageView；
 * 视图本身不持有任何文件级共享状态。
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "zcsr/gl_render.h"
#include "zcsr/font.h"
#include "zcsr/ui_paint.h"
#include "uim_component_manager.h"
#include "uim_theme.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct UIPageView UIPageView;

/* Create a fresh view. Multiple views coexist; they share no renderer,
 * texture cache or retire queue.
 * 创建全新视图；多 view 并存，不共享渲染器、纹理缓存或退役队列。 */
UIPageView* uipage_view_create(void);

/* Destroy the view. Cached textures are released through the borrowed renderer
 * (see lifetime contract below); any retired texture still pending a fence is
 * drained and released here.
 * 销毁视图；缓存纹理经借用的渲染器释放；仍在 fence 退役队列中的纹理在此排空释放。 */
void uipage_view_destroy(UIPageView* view);

/* Number of retired textures still waiting for a fence to drain. 仍在 fence 退役队列中、
 * 等待排空的纹理条数（可观测）。 */
size_t uipage_view_retired_count(const UIPageView* view);

/* Drain retired textures whose expire fence has reached `fence_ns`. The queue
 * releases each retired entry exactly once, in fence order: matched cached
 * textures are released and counted down, entries above the fence stay queued,
 * and a released handle is never presented to a later drain. No retired entries
 * returns OK. 排空 expire fence 已达标的退役纹理；队列按 fence 顺序每条只释放一次，
 * 未达标者保留；已释放句柄不再进入后续 drain；无退役返回 OK。
 *
 * Producer / ownership: this headless UIM view does NOT own GL textures and does
 * not issue GL calls itself. The real producer of a retired handle is the
 * consumer-side GL translator / host resource owner that maps a Paint texture
 * to a GPU texture; it calls submit_retired when its reference count drops
 * (document/font switch, asset eviction). The seam unit tests for this queue
 * live on the runtime side; UIM only stores the expired fence and defers the
 * actual release to a drain the host drives. */
uim_Result uipage_view_drain_retired(UIPageView* view, uint64_t fence_ns);

/* Queue a released texture handle for delayed fence-gated release. `fence` is
 * the expire fence recorded against this entry: the handle is dequeued and
 * released only once a drain fence at or above it is reached. Called by the
 * translator/host when a texture's reference count drops; the handle is matched
 * against the view's cached resources at drain time, and unmatched handles are
 * still dequeued. 把已释放纹理句柄提交到退役队列；`fence` 为该条记录的 expire
 * fence，drain fence 达标后才按 fence 顺序释放一次；drain 时按句柄匹配本地资源，
 * 未匹配句柄同样出队。 */
uim_Result uipage_view_submit_retired(UIPageView* view,
                                      zcsr_paint_texture_handle texture, uint64_t fence);

/* Asset base directory for Image `asset` paths (project root). Optional. */
bool uipage_view_set_project_root(UIPageView* view, const char* root);

/* Theme binding (single theme source: UIM uim_theme.h). The view owns
 * a by-value uim_Theme initialized to the default Dark preset at create.
 * set_theme copies `*theme` (NULL resets to the default Dark preset) and
 * invalidates the build cache because resolved role colors are baked into the
 * Paint command buffer. When an authored node has no explicit color property,
 * the translator resolves its surface/text/accent defaults from this theme.
 * 主题绑定：视图按值持有 uim_Theme（创建时为默认 Dark）；set_theme 复制并作废
 * 构建缓存；节点未显式设置颜色属性时，翻译器按该主题解析 surface/text/accent。 */
bool uipage_view_set_theme(UIPageView* view, const uim_Theme* theme);
const uim_Theme* uipage_view_theme(const UIPageView* view);

/* Scroll table: per-view scroll offsets keyed by a scroll-view node's stable
 * key. The translator shifts only the subtree of a matching node by
 * (-offset_x, -offset_y); the scroll-view node's own rect and clip stay put.
 * Changing the table invalidates the build cache. clear_scroll removes all
 * entries. 按 scroll-view 节点的 stable key 记录滚动偏移；只平移该节点子树，
 * 节点自身矩形与裁剪不变；修改会作废构建缓存。 */
uim_Result uipage_view_set_scroll(UIPageView* view, const char* node_stable_key,
                                  float offset_x, float offset_y);
uim_Result uipage_view_clear_scroll(UIPageView* view);

/* Pure Image fit math shared by the translator and headless contract tests.
 * variant 0 = stretch (full target, full UV), 1 = contain (letterboxed), 2 =
 * cover (target rect, centered source crop). Source size 0 leaves stdout
 * untouched (stretch). 纯函数：计算 Image 三种 variant 的目标矩形与归一化 UV。 */
void uipage_view_image_fit(uint32_t variant, float source_w, float source_h,
                           ZCSR_Rect target, ZCSR_Rect* out_dst, ZCSR_Rect* out_uv);

/* Runtime-supplied DPI scale (physical pixels per logical unit, > 0). The view
 * never hard-codes 1.0: the runtime host supplies it per window/frame. Changing
 * the value invalidates the layout/render caches on the next render; the only
 * logical->physical conversion still happens once, on the renderer side.
 * 运行时供给的 DPI 比例（物理像素/逻辑单位，>0）；视图不硬编码 1.0。改值后下一帧
 * 作废布局/绘制缓存；逻辑→物理仍只在渲染器侧做一次转换。 */
bool uipage_view_set_dpi_scale(UIPageView* view, float dpi_scale);
float uipage_view_dpi_scale(const UIPageView* view);

/* Font provider (DEC-TEXT-SHAPING-PROVIDER). The borrowed engine font is owned
 * by the caller and must outlive the view. `font_index`/`font_generation` are
 * the stable handle written into every TextRun; a reload or replacement bumps
 * the generation. Setting a new font clears the cached glyph metrics and the
 * build cache; the old generation must never resolve against the new glyphs.
 * 字体提供方：调用方借用的 engine font 长于 view；font_index/generation 写入 TextRun；
 * 重载/替换 bump generation，清空字形度量缓存与构建缓存，旧 generation 不得命中新字形。 */
bool uipage_view_set_font(UIPageView* view, uint32_t font_index,
                          uint32_t font_generation, const zcsr_font* font);
uint32_t uipage_view_font_index(const UIPageView* view);
uint32_t uipage_view_font_generation(const UIPageView* view);
/* Number of codepoints with no glyph in the bound font since the last set_font.
 * Observes the documented missing-glyph fallback path; it is never a silent guess.
 * 自上次 set_font 以来在绑定字体中缺字形的码点数；缺字形走文档化 fallback，可观测。 */
size_t uipage_view_missing_glyphs(const UIPageView* view);
/* Build-cache telemetry: number of fresh builds and number of cache hits. */
uint32_t uipage_view_build_count(const UIPageView* view);
uint32_t uipage_view_cache_hits(const UIPageView* view);

/* Build the neutral Paint command buffer for one page WITHOUT a GL context.
 * The translator walks the UIM document and assembles finalized commands into
 * `*out_buffer`; the resolved target snapshot is written to `out_target`. The
 * buffer remains owned by the view and is borrowed for inspection; callers must
 * not destroy it. `uipage_view_render` builds through this same path and then
 * submits the buffer to the GL renderer.
 * 无头构建：不走 GL，把页面翻译成 finalized Paint 命令缓冲；缓冲归 view 所有，仅供检视。
 * uipage_view_render 复用本路径后再提交 GL。 */
bool uipage_view_build_paint(UIPageView* view, UIM_ComponentManager* manager,
                             uim_PageId page, int x, int y, int w, int h,
                             zcsr_paint_buffer** out_buffer,
                             zcsr_paint_target* out_target);

/* Render one page inside the given client rect (top-left x/y, size w/h).
 *
 * Lifetime contract:
 *   - `renderer` is borrowed for the view's whole lifetime: it must outlive
 *     the view. Textures cached by this view are released through it on destroy.
 *   - The renderer pointer and its textures must not be shared across views.
 *   - The manager is a per-frame borrowed view; the view never stores it as
 *     an owner.
 *
 * 生命周期契约：renderer 被视图整体借用，必须长于视图；视图缓存的纹理在 destroy
 * 时经它释放。渲染器指针与纹理不得跨 view 共享。manager 是逐帧借用，视图不作为
 * 所有者保存。
 */
bool uipage_view_render(UIPageView* view, zcsr_gl_renderer* renderer,
                        UIM_ComponentManager* manager, uim_PageId page,
                        int x, int y, int w, int h);

/* Last computed transform (document coordinates → client pixels). */
float uipage_view_scale(const UIPageView* view);

#ifdef __cplusplus
}
#endif
#endif
