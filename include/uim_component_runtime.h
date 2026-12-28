#ifndef UIM_COMPONENT_RUNTIME_H
#define UIM_COMPONENT_RUNTIME_H

/* Document-level runtime loop: advance only node state in MEMORY; do not
 * write to disk or mark dirty. uim_runtime_begin() snapshots current-page
 * node positions; uim_runtime_end() restores them per node, so playback does
 * not modify the project. Every entry point takes the UIM_RuntimeSession
 * explicitly (ownership.md C1); there is no file-level active session.
 * 文档级运行循环：只推进 MEMORY 中的节点状态，不写盘、不置脏。
 * 进入播放时 uim_runtime_begin() 对当前页节点做位置快照，退出时逐节点恢复。
 * 全部入口显式接收 UIM_RuntimeSession，不存在文件级活动 session。 */

#include "uim_runtime_session.h"

#include <stdbool.h>

/* Snapshot the page for playback and mark the session active for tick. */
bool uim_runtime_begin(UIM_RuntimeSession *session, uim_PageId page);
/* Restore the playback snapshot and end the active window of this session. */
void uim_runtime_end(UIM_RuntimeSession *session);
/* dt in seconds; internally clamped to [0, 0.05], and returned immediately
 * when paused or when the session run_mode is not Playing.
 * dt 秒；内部夹到 [0, 0.05]，暂停或 run_mode 非 Playing 时直接返回。 */
void uim_runtime_tick(UIM_RuntimeSession *session, uim_PageId page, double dt);
void uim_runtime_set_paused(UIM_RuntimeSession *session, bool paused);
bool uim_runtime_paused(const UIM_RuntimeSession *session);
/* Step one frame (1/60s), independent of pause state; restore the previous
 * pause state after stepping. 单步一帧（1/60s），不受暂停状态影响，执行后恢复原暂停状态。 */
void uim_runtime_step(UIM_RuntimeSession *session, uim_PageId page);

/* ---------- hit / click / Rule ---------- */

/* Page-coordinate hit test: return the topmost visible and enabled node whose
 * rectangle contains (x,y), or INVALID when nothing matches. 2D nodes use
 * local_rect; 3D nodes require a host-supplied projection callback. */
uim_NodeId uim_runtime_pick(UIM_RuntimeSession *session, uim_PageId page,
                            float x, float y);

typedef bool (*uim_RuntimeProjectNodeFn)(void *user, const UIM_ComponentManager *manager,
                                         const uim_NodeInfo *info, uim_Rect *out_rect);
/* Hit test with 3D projection; equivalent to uim_runtime_pick when project is
 * NULL. 带 3D 投影的命中；project 为 NULL 时等价于 uim_runtime_pick。 */
uim_NodeId uim_runtime_pick_ex(UIM_RuntimeSession *session, uim_PageId page,
                               float x, float y,
                               uim_RuntimeProjectNodeFn project, void *project_user);
/* Run the node's click trigger Rule; return how many actually fired (0 or 1). */
int uim_runtime_fire_click(UIM_RuntimeSession *session, uim_PageId page,
                           uim_NodeId node_id);
/* pick + fire_click 的合体：宿主（编辑器 PLAY / player）一次调用即可。 */
uim_NodeId uim_runtime_click(UIM_RuntimeSession *session, uim_PageId page,
                             float x, float y);
uim_NodeId uim_runtime_click_ex(UIM_RuntimeSession *session, uim_PageId page,
                                float x, float y,
                                uim_RuntimeProjectNodeFn project, void *project_user);
/* goto 效果登记的一次性请求：1-based 页序号，取走后清零。 */
int uim_runtime_take_goto_request(UIM_RuntimeSession *session);

#endif