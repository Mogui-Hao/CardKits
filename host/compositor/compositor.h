// SPDX-License-Identifier: Apache-2.0
// Host compositor: single top-level window + D3D11 + DirectComposition visuals.
// Card content is copied into a DComp-owned IDCompositionSurface via BeginDraw/EndDraw.
#pragma once

#include <windows.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace cardkit::host::compositor {

struct WindowBounds {
  int32_t x = 80;
  int32_t y = 80;
  uint32_t width = 400;
  uint32_t height = 300;
};

class Compositor {
 public:
  Compositor();
  ~Compositor();
  Compositor(const Compositor&) = delete;
  Compositor& operator=(const Compositor&) = delete;

  // Creates the Host window, D3D11 device, DComp device/target/root visual. Call on the UI thread.
  bool Initialize(HINSTANCE instance, const std::wstring& title, const WindowBounds& bounds, std::wstring* error = nullptr);

  // Creates a card visual + IDCompositionSurface, attaches it to the root visual and commits.
  bool CreateCard(uint64_t instance_id, uint32_t width, uint32_t height, int32_t offset_x, int32_t offset_y, std::wstring* error = nullptr);

  // Copies a full premultiplied BGRA frame (row_pitch in bytes) into the card's IDCompositionSurface
  // using BeginDraw -> ID3D11Texture2D update at returned offset -> EndDraw -> Commit.
  bool UpdateCardBGRA(uint64_t instance_id, uint32_t width, uint32_t height, const uint8_t* bgra, uint32_t row_pitch, std::wstring* error = nullptr);

  // Removes the card visual and releases its surface; commits the visual tree.
  bool RemoveCard(uint64_t instance_id, std::wstring* error = nullptr);

  // Optional window-client-coordinate tap callback (WM_LBUTTONDOWN lParam is already client coords).
  // Callback runs on the UI thread inside PumpMessages/DispatchMessage, before HostScheduler::PollOnce.
  void SetPointerDownHandler(std::function<void(int32_t, int32_t)> handler);

  HWND window() const;
  void PumpMessages();
  void Shutdown();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace cardkit::host::compositor
