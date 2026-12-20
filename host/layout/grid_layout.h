// SPDX-License-Identifier: Apache-2.0
// MVP step 8: simple 2-column grid layout for NormalWindowMode cards (physical pixels).
#pragma once

#include <cstddef>
#include <cstdint>

namespace cardkit::host::layout {

struct LayoutRect { int32_t x = 0; int32_t y = 0; uint32_t w = 0; uint32_t h = 0; };

struct GridSpec {
  int32_t origin_x = 20;
  int32_t origin_y = 20;
  uint32_t columns = 2;
  uint32_t cell_width = 180;
  uint32_t cell_height = 150;
  uint32_t gap_x = 20;
  uint32_t gap_y = 20;
};

class GridLayout {
 public:
  explicit GridLayout(GridSpec spec);
  LayoutRect Place(size_t index) const;  // row-major: index 0 = top-left, then left-to-right, top-to-bottom
  uint32_t WidthForRows(uint32_t rows) const;   // fits origin+columns+cells+gaps
  uint32_t HeightForRows(uint32_t rows) const;
  const GridSpec& spec() const { return spec_; }

 private:
  GridSpec spec_;
};

}  // namespace cardkit::host::layout
