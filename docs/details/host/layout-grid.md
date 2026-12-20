<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# 网格布局（步骤 8，MVP）

> 实现：[host/layout/grid_layout.h](../../../host/layout/grid_layout.h)、[grid_layout.cpp](../../../host/layout/grid_layout.cpp)；测试 [grid_layout_test.cpp](../../../host/layout/tests/grid_layout_test.cpp)。

## API

```cpp
struct LayoutRect { int32_t x, y; uint32_t w, h; };
struct GridSpec { origin_x=20; origin_y=20; columns=2; cell_width=180; cell_height=150; gap_x=20; gap_y=20; };
class GridLayout { explicit GridLayout(GridSpec); LayoutRect Place(size_t index) const; uint32_t WidthForRows(uint32_t); uint32_t HeightForRows(uint32_t); };
```

- `Place(index)`：行优先（0=左上，向右排，换行向下）；`x = origin_x + column*(cell_width+gap_x)`，`y = origin_y + row*(cell_height+gap_y)`。
- 默认 2 列：index 0→(20,20)，1→(220,20)，2→(20,190)，3→(220,190)；`WidthForRows=420`、`HeightForRows(2)=360`。
- `WidthForRows` 不依赖 rows（列宽固定）；`HeightForRows(0)=2*origin_y`。`columns==0` 归一为 1，cell 宽/高==0 归一为 1。

## 测试

- `cardkit_grid_layout_tests`：**12 checks，0 failures**：默认 4 个单元位置/宽高、容量尺寸、3 列自定义、行优先换行、0 列归一化。

## 未接入 / 限制

- 尚未接入 HostScheduler/最终 E2E：现有 C++/Python 双卡 E2E 仍手写 offsets；最终 E2E 将用 GridLayout 分配 (20,20)/(220,20) 并配合 manifest/StartProvider。
- 未实现自动选择列数、格子尺寸由 `sizes`/`size_class` 折算、DPI 缩放、空位回填/拖拽/持久化（LayoutSnapshot 属步骤 9）。
