# UIM Geometry Presets

UIM 管理最小必备核心主流热门组件及其预设。基础几何预设是 UIM 组件层的纯数据目录，不调用渲染器、不持有 GPU 资源、不依赖窗口或平台 API。

## 1. Architecture Placement

```text
UIM Component Manager
├─ 组件注册表 / 实例 / 生命周期
├─ 输入与文本值组件
├─ 几何预设目录 (uim_geometry_presets)
│    ├─ 稳定 key / 默认尺寸 / 默认细分参数
│    └─ 参数校验（允许在预设之上自定义）
└─ 页面与文档预设（uim_component_manager_presets）

消费方（runtime / engine / tools）
└─ uim_geometry_preset_defaults / validate
   └─ 把通过校验的参数映射为顶点、索引与 UV
```

UIM 提供一套可直接使用的默认预设；调用方可以修改尺寸与细分参数，但不能删除或替换默认目录本身。预设是几何身份与参数默认值的唯一来源，网格生成属于消费方。

## 2. Default Geometry Parameters

所有长度使用引擎世界的无量纲单位，默认包围尺寸为 1；胶囊默认总高度为 2。`width`、`height`、`depth` 分别沿局部 X、Y、Z 轴；球体与圆柱/圆锥的直径由 `width`、`depth` 表示。

| stable_key | kind | 默认尺寸 `(w,h,d)` | 径向细分数 | 高度细分数 |
| --- | --- | --- | --- | --- |
| `geometry.quad` | `uim_GEOMETRY_PRESET_QUAD` | `(1, 1, 0)` | 1 | 1 |
| `geometry.plane` | `uim_GEOMETRY_PRESET_PLANE` | `(1, 1, 0)` | 1 | 1 |
| `geometry.cube` | `uim_GEOMETRY_PRESET_CUBE` | `(1, 1, 1)` | 1 | 1 |
| `geometry.sphere` | `uim_GEOMETRY_PRESET_SPHERE` | `(1, 1, 1)` | 16 | 8 |
| `geometry.cylinder` | `uim_GEOMETRY_PRESET_CYLINDER` | `(1, 1, 1)` | 16 | 1 |
| `geometry.capsule` | `uim_GEOMETRY_PRESET_CAPSULE` | `(1, 2, 1)` | 16 | 8 |
| `geometry.cone` | `uim_GEOMETRY_PRESET_CONE` | `(1, 1, 1)` | 16 | 1 |

## 3. Parameter Constraints

对任意预设 `P = (w, h, d, radial_segments, height_segments)`：

```text
quad / plane: w > 0, h > 0, d = 0
solid shapes: w > 0, h > 0, d > 0
1 <= radial_segments <= 256
1 <= height_segments <= 256
所有浮点值必须有限且 <= 100000
```

违反约束返回 `uim_ERR_RANGE`，不修改调用方输入；空指针返回 `uim_ERR_ARGUMENT`；未知 kind 返回 `uim_ERR_RANGE`；未知 stable key 返回 `uim_ERR_NOT_FOUND`。

## 4. Boundary with the Tools Layer

- UIM：拥有 `preset catalog`、默认值和参数合法性规则。
- `zcsr_tools` / runtime / engine：按预设参数生成自己的网格格式，或把外部建模资产转换成同一网格格式。
- 渲染器：只消费生成后的顶点/索引/材质数据，不反向拥有预设目录。