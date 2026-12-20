// SPDX-License-Identifier: Apache-2.0
#include "grid_layout.h"

namespace cardkit::host::layout {

GridLayout::GridLayout(GridSpec spec) : spec_(spec) {
  if (spec_.columns == 0) spec_.columns = 1;
  if (spec_.cell_width == 0) spec_.cell_width = 1;
  if (spec_.cell_height == 0) spec_.cell_height = 1;
}

LayoutRect GridLayout::Place(size_t index) const {
  const size_t column = index % spec_.columns;
  const size_t row = index / spec_.columns;
  LayoutRect rect;
  rect.x = spec_.origin_x + static_cast<int32_t>(column * (spec_.cell_width + spec_.gap_x));
  rect.y = spec_.origin_y + static_cast<int32_t>(row * (spec_.cell_height + spec_.gap_y));
  rect.w = spec_.cell_width;
  rect.h = spec_.cell_height;
  return rect;
}

uint32_t GridLayout::WidthForRows(uint32_t) const {
  return static_cast<uint32_t>(spec_.origin_x) * 2u + spec_.columns * spec_.cell_width + (spec_.columns - 1u) * spec_.gap_x;
}

uint32_t GridLayout::HeightForRows(uint32_t rows) const {
  if (rows == 0) return static_cast<uint32_t>(spec_.origin_y) * 2u;
  return static_cast<uint32_t>(spec_.origin_y) * 2u + rows * spec_.cell_height + (rows - 1u) * spec_.gap_y;
}

}  // namespace cardkit::host::layout
