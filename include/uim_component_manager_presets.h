/* uim_component_manager_presets.h — Component Manager built-in preset data model
 *
 * This header defines common page and node presets for games. game_test and the
 * editor can call these APIs directly to create a Manager instance without
 * writing Page/Node initialization code by hand.
 *
 * 这里定义游戏常用的页面和节点预设。
 * game_test / editor 都可以直接调用这些 API 创建 Manager 实例，
 * 不需要自己手动写 Page/Node 初始化代码。
 */

#ifndef UIM_COMPONENT_MANAGER_PRESETS_H
#define UIM_COMPONENT_MANAGER_PRESETS_H

#include "uim_component_manager.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Create the complete game Component Manager data model (MainWindow + Settings
 * + `zcsr_light2d`). The returned Manager already contains every preset page
 * and node.
 * 创建完整的游戏 Component Manager 数据模型（MainWindow + Settings +
 * zcsr_light2d）。返回的 Manager 实例已经包含所有预设页面和节点。
 */
uim_Result uim_component_manager_create_game_preset(UIM_ComponentManager** out_manager);

#ifdef __cplusplus
}
#endif

#endif /* UIM_COMPONENT_MANAGER_PRESETS_H */
