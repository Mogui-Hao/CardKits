// SPDX-License-Identifier: Apache-2.0
#include "grid_layout.h"
#include <cstdio>
using cardkit::host::layout::GridLayout;
using cardkit::host::layout::GridSpec;
static int g_failures = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
int main() {
  GridSpec spec; GridLayout layout(spec);
  auto r0 = layout.Place(0); CHECK(r0.x == 20 && r0.y == 20 && r0.w == 180 && r0.h == 150);
  auto r1 = layout.Place(1); CHECK(r1.x == 220 && r1.y == 20);
  auto r2 = layout.Place(2); CHECK(r2.x == 20 && r2.y == 190);
  auto r3 = layout.Place(3); CHECK(r3.x == 220 && r3.y == 190);
  CHECK(layout.WidthForRows(2) == 420); CHECK(layout.HeightForRows(2) == 360);
  CHECK(layout.HeightForRows(0) == 40);
  GridSpec custom; custom.origin_x = 0; custom.origin_y = 0; custom.columns = 3; custom.cell_width = 100; custom.cell_height = 50; custom.gap_x = 10; custom.gap_y = 5;
  GridLayout custom_layout(custom);
  auto c2 = custom_layout.Place(2); CHECK(c2.x == 220 && c2.y == 0);
  auto c3 = custom_layout.Place(3); CHECK(c3.x == 0 && c3.y == 55);
  CHECK(custom_layout.WidthForRows(1) == 320); CHECK(custom_layout.HeightForRows(1) == 50);
  GridSpec zero = custom; zero.columns = 0; GridLayout one_col(zero); auto z1 = one_col.Place(1); CHECK(z1.x == 0 && z1.y == 55);
  std::printf("grid layout tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
