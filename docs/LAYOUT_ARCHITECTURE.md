# UIM Layout Atom Architecture and Formulas

## 1. Architecture Diagram

UIM 的布局是纯矩形数学，所有 atom 只依赖 `uim_types.h`（`uim_Rect`、`uim_Insets`、`uim_Result`），不分配内存、不持有全局状态、不调用渲染器。

```text
uim_types
└─ uim_layout
   ├─ uim_layout_inset     容器内缩
   ├─ uim_layout_align     单盒对齐 / 拉伸
   ├─ uim_layout_split     proportional two-column split
   └─ uim_layout_solve     row / column 主求解器
      ├─ uim_property_row  label / editor 单行
      ├─ uim_splitter      可拖拽比例 + 双栏最小尺寸
      ├─ uim_scroll        偏移与 thumb 几何
      └─ uim_placement     弹层翻转 / 边界钳制
```

输入容器和输出矩形都使用左上原点、`x` 向右、`y` 向下、单位为像素。布局不读取字体度量，也不把 DPI 缩放塞进矩形计算；DPI 在主题/宿主初始化时统一处理。

## 2. Insets

```text
content.x = outer.x + padding.left
content.y = outer.y + padding.top
content.w = max(0, outer.w - padding.left - padding.right)
content.h = max(0, outer.h - padding.top - padding.bottom)
```

负 padding、非有限值或空指针返回 `uim_ERR_ARGUMENT`，输出不变。

## 3. Single-Box Alignment

设容器 `C`、盒尺寸 `(w, h)`、水平对齐 `h_align`、垂直对齐 `v_align`：

```text
STRETCH: 该轴尺寸 = 容器尺寸
START:   偏移 = 0
CENTER:  偏移 = (容器尺寸 - 盒尺寸) / 2
END:     偏移 = 容器尺寸 - 盒尺寸
```

`x = C.x + horizontal_offset`，`y = C.y + vertical_offset`。两个轴独立；一个轴拉伸不影响另一个轴。

## 4. Two-Column Split

设主轴长度 `L`（row 用宽，column 用高），间隔 `g`，第一栏比例 `r`：

```text
free = max(0, L - g)
first_main  = free · clamp(r, 0, 1)
second_main = free - first_main

row:    first  = (C.x, C.y, first_main, C.h)
        second = (C.x + first_main + g, C.y, second_main, C.h)

column: first  = (C.x, C.y, C.w, first_main)
        second = (C.x, C.y + first_main + g, C.w, second_main)
```

`r` 在函数内钳制到 `[0,1]`；容器尺寸非负，`g >= 0`。

## 5. row / column Solver

`uim_layout_solve` 按固定顺序求解：内缩 → 基础尺寸 → grow 分配 → 主轴对齐 → 交叉轴对齐。

### 5.1 Base Size

对每个 item：

```text
base_i = max(0, basis_i)
base_i = max(base_i, min_main_i)
if max_main_i > 0:
    base_i = min(base_i, max_main_i)
```

`grow_i` 是剩余空间权重，`0` 表示固定；`basis_i <= 0` 且 `grow_i > 0` 表示从 0 开始增长。`min_main_i` 必须非负，`max_main_i <= 0` 表示无上限。

### 5.2 Remaining Space

```text
gaps      = g_i · (n - 1)
sum_base  = Σ base_i
free      = main_len - sum_base - gaps
```

只有 `free > 0` 时进入 grow 分配；`free <= 0` 时保持基础尺寸并报告 `uim_ERR_RANGE`。

### 5.3 grow Allocation

最多四轮，每轮：

```text
remaining = main_len - gaps - Σ current_i
grow_sum  = Σ grow_i   (仅 grow_i > 0 且 current_i 未触顶)
```

若 `remaining <= 1e-4` 或 `grow_sum <= 1e-4`，停止。否则对每个未触顶的 item：

```text
share_i   = remaining · grow_i / grow_sum
current_i = min(current_i + share_i, max_main_i)
```

触顶的 item 退出下一轮权重，剩余空间继续分给未触顶项。四轮足够收敛；不收敛的部分保留为 `leftover`。

### 5.4 Main Axis Alignment

```text
leftover = main_len - Σ current_i - gaps
overflow = leftover < 0

main_offset = 0                  START / STRETCH
main_offset = leftover / 2       CENTER
main_offset = leftover           END
```

从 `content` 的主轴起点开始，每个 item 依次放 `current_i`，再前进 `g_i`。溢出时不压缩 item，矩形越过容器并返回 `uim_ERR_RANGE`，由调用方决定换行或滚动。

### 5.5 Cross Axis

```text
item_cross = cross_len                       cross <= 0 或 cross_align = STRETCH
item_cross = min(cross_i, cross_len)         其余情况
cross_offset = 0                             START / STRETCH
cross_offset = (cross_len - item_cross)/2    CENTER
cross_offset = cross_len - item_cross        END
```

row 把主尺寸写到 `width`；column 写到 `height`。交叉轴尺寸写另一轴。

## 6. Property Row

`uim_property_row_layout` 固定 label / editor 两列：

```text
label_w = min(row.label_width, container.w)

label  = (container.x, container.y, label_w, container.h)
editor_x = container.x + label_w + gap
editor_w = max(0, container.x + container.w - editor_x)
editor = (editor_x, container.y, editor_w, container.h)
```

label 垂直占满行高，由绘制层自行垂直居中文字。`label_width` 和 `gap` 非负；编辑器宽度不足时为零宽，不反向压 label。

## 7. Splitter

`uim_splitter` 在 `uim_layout_split` 之上增加比例约束与拖拽状态。设主轴自由长度：

```text
free = max(0, main_len - gap)

free <= 0:  lo = 0, hi = 1
free >  0:  lo = max(0, min_first / free)
            hi = 1 - min_second / free
            if hi > 1: hi = 1
```

若 `lo > hi`，两栏最小值无法同时满足，比例固定为 `0.5`。指针位置换算：

```text
raw = (position - origin) / free
ratio = clamp(raw, lo, hi)
```

`position` 在 row 轴取 `x`，column 轴取 `y`。指针落在约束外时比例仍更新到边界，同时返回 `uim_ERR_RANGE`；`uim_splitter_drag_to` 保留该返回值，调用方可据此显示约束提示。

拖拽只更新 `ratio`；最终两栏矩形仍由 `uim_layout_split` 计算，避免 splitter 与 layout 各写一套几何。

## 8. Invariants

- 所有输入必须是有限值；容器宽高、padding、gap、最小尺寸不得为负。
- 溢出显式上报 `uim_ERR_RANGE`，不静默压缩。
- 输出矩形由调用方提供，atom 不分配、不缓存、不持有全局状态。
- `uim_layout_split` 与 `uim_splitter` 的 split geometry 只有一个实现，后者只维护比例和最小尺寸约束。
- layout atom 与渲染、字体、DPI、平台窗口无关；这些由宿主和上层主题处理。
