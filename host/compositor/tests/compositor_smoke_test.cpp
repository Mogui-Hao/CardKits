// SPDX-License-Identifier: Apache-2.0
#include "compositor.h"

#include <windows.h>
#include <dwmapi.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

using cardkit::host::compositor::Compositor;
using cardkit::host::compositor::WindowBounds;

static int g_failures = 0;
static int g_checks = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

struct Rgb { int r = -1; int g = -1; int b = -1; };

static Rgb CaptureWindowPixel(HWND hwnd, int rel_x, int rel_y) {
  Rgb out;
  RECT rc{};
  if (!GetWindowRect(hwnd, &rc)) return out;
  const int width = rc.right - rc.left;
  const int height = rc.bottom - rc.top;
  if (rel_x < 0 || rel_y < 0 || rel_x >= width || rel_y >= height) return out;
  HDC screen = GetDC(nullptr);
  HDC mem = CreateCompatibleDC(screen);
  BITMAPINFO bmi{};
  bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bmi.bmiHeader.biWidth = width;
  bmi.bmiHeader.biHeight = -height;
  bmi.bmiHeader.biPlanes = 1;
  bmi.bmiHeader.biBitCount = 32;
  bmi.bmiHeader.biCompression = BI_RGB;
  void* bits = nullptr;
  HBITMAP bmp = CreateDIBSection(mem, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
  if (bmp && bits) {
    HGDIOBJ old = SelectObject(mem, bmp);
    const BOOL ok = BitBlt(mem, 0, 0, width, height, screen, rc.left, rc.top, SRCCOPY | CAPTUREBLT);
    if (ok) {
      const unsigned char* p = static_cast<const unsigned char*>(bits) + (static_cast<size_t>(rel_y) * width + rel_x) * 4;
      out.b = p[0]; out.g = p[1]; out.r = p[2];
    }
    SelectObject(mem, old);
    DeleteObject(bmp);
  }
  DeleteDC(mem);
  ReleaseDC(nullptr, screen);
  return out;
}

static bool Near(int actual, int expected, int tolerance = 6) { return std::abs(actual - expected) <= tolerance; }

static void FillSolid(std::vector<uint8_t>& pixels, uint32_t width, uint32_t height, uint8_t r, uint8_t g, uint8_t b) {
  pixels.resize(static_cast<size_t>(width) * height * 4);
  for (size_t i = 0; i < pixels.size(); i += 4) {
    pixels[i + 0] = b; pixels[i + 1] = g; pixels[i + 2] = r; pixels[i + 3] = 255;
  }
}

static void PumpAndWait(Compositor& compositor, int sleep_ms = 180) {
  compositor.PumpMessages();
  DwmFlush();
  Sleep(sleep_ms);
  compositor.PumpMessages();
}

int main() {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  Compositor compositor;
  WindowBounds bounds{80, 80, 400, 300};
  std::wstring error;
  const bool init_ok = compositor.Initialize(GetModuleHandleW(nullptr), L"CardKit Compositor Smoke", bounds, &error);
  CHECK(init_ok);
  if (!init_ok) { std::printf("Initialize failed: %ls\n", error.c_str()); return 1; }
  PumpAndWait(compositor, 100);

  // Card A: red, 200x160 at (20,20). Card B: blue, 150x120 at (230,150).
  CHECK(compositor.CreateCard(101, 200, 160, 20, 20, &error));
  CHECK(compositor.CreateCard(102, 150, 120, 230, 150, &error));
  CHECK(!compositor.CreateCard(101, 200, 160, 20, 20, &error));
  std::vector<uint8_t> red; FillSolid(red, 200, 160, 204, 51, 51);
  CHECK(compositor.UpdateCardBGRA(101, 200, 160, red.data(), 200 * 4, &error));
  std::vector<uint8_t> blue; FillSolid(blue, 150, 120, 30, 100, 220);
  CHECK(compositor.UpdateCardBGRA(102, 150, 120, blue.data(), 150 * 4, &error));
  PumpAndWait(compositor);

  // Center of card A (window-relative 120,100) must be red; center of card B (305,210) must be blue.
  Rgb a = CaptureWindowPixel(compositor.window(), 120, 100);
  Rgb b = CaptureWindowPixel(compositor.window(), 305, 210);
  std::printf("card A center RGB=(%d,%d,%d) expected=(204,51,51)\n", a.r, a.g, a.b);
  std::printf("card B center RGB=(%d,%d,%d) expected=(30,100,220)\n", b.r, b.g, b.b);
  CHECK(Near(a.r, 204) && Near(a.g, 51) && Near(a.b, 51));
  CHECK(Near(b.r, 30) && Near(b.g, 100) && Near(b.b, 220));

  // Second frame for A (green) via the same IDCompositionSurface path.
  std::vector<uint8_t> green; FillSolid(green, 200, 160, 20, 180, 60);
  CHECK(compositor.UpdateCardBGRA(101, 200, 160, green.data(), 200 * 4, &error));
  PumpAndWait(compositor);
  a = CaptureWindowPixel(compositor.window(), 120, 100);
  std::printf("card A updated center RGB=(%d,%d,%d) expected=(20,180,60)\n", a.r, a.g, a.b);
  CHECK(Near(a.r, 20) && Near(a.g, 180) && Near(a.b, 60));

  // Invalid dimensions are rejected without touching the old visual content.
  CHECK(!compositor.UpdateCardBGRA(101, 199, 160, green.data(), 199 * 4, &error));
  CHECK(compositor.RemoveCard(102, &error));
  CHECK(!compositor.RemoveCard(102, &error));
  PumpAndWait(compositor, 100);
  compositor.Shutdown();
  std::printf("compositor smoke tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
