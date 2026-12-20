// SPDX-License-Identifier: MIT
// Minimal C++ SDK Canvas skeleton (step 5): CPU premultiplied BGRA pixel buffer.
// A D2D-backed Canvas and the full Card/Context/Provider API are future work.
#pragma once

#include <cstdint>
#include <vector>

namespace cardkit::sdk {

class Canvas {
 public:
  Canvas(uint32_t width, uint32_t height)
      : width_(width), height_(height), pixels_(static_cast<size_t>(width) * height * 4u) {}

  uint32_t width() const noexcept { return width_; }
  uint32_t height() const noexcept { return height_; }
  uint32_t row_pitch() const noexcept { return width_ * 4u; }
  uint8_t* data() noexcept { return pixels_.data(); }
  const uint8_t* data() const noexcept { return pixels_.data(); }
  size_t byte_size() const noexcept { return pixels_.size(); }

  void Fill(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    for (size_t i = 0; i < pixels_.size(); i += 4) {
      pixels_[i] = b; pixels_[i + 1] = g; pixels_[i + 2] = r; pixels_[i + 3] = a;
    }
  }

 private:
  uint32_t width_ = 0;
  uint32_t height_ = 0;
  std::vector<uint8_t> pixels_;
};

}  // namespace cardkit::sdk
