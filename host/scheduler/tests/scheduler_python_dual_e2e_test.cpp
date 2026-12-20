// SPDX-License-Identifier: Apache-2.0
#include "scheduler.h"

#include <windows.h>
#include <dwmapi.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using cardkit::host::compositor::Compositor;
using cardkit::host::compositor::WindowBounds;
using cardkit::host::ipc::PipeServer;
using cardkit::host::scheduler::HostScheduler;
using cardkit::host::scheduler::SchedulerConfig;

static int g_failures = 0;
static int g_checks = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static std::wstring Widen(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring out(static_cast<size_t>(n > 0 ? n : 0), L'\0');
  if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
  return out;
}

static std::wstring UniquePipeName(const wchar_t* tag) {
  static std::atomic<uint64_t> counter{0};
  wchar_t buffer[256];
  swprintf(buffer, 256, L"\\\\.\\pipe\\cardkit-py-dual.%lu.%llu.%ls", GetCurrentProcessId(), static_cast<unsigned long long>(counter.fetch_add(1)), tag);
  return buffer;
}

struct Rgb { int r = -1, g = -1, b = -1; };
struct Capture { int width = 0; int height = 0; std::vector<uint8_t> bgra; };

static Capture CaptureWindow(HWND hwnd) {
  Capture cap; RECT rc{}; if (!GetWindowRect(hwnd, &rc)) return cap;
  const int width = rc.right - rc.left, height = rc.bottom - rc.top;
  cap.width = width; cap.height = height; cap.bgra.assign(static_cast<size_t>(width) * height * 4, 0);
  HDC screen = GetDC(nullptr); HDC mem = CreateCompatibleDC(screen);
  BITMAPINFO bmi{}; bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bmi.bmiHeader.biWidth = width; bmi.bmiHeader.biHeight = -height;
  bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32; bmi.bmiHeader.biCompression = BI_RGB;
  void* bits = nullptr; HBITMAP bmp = CreateDIBSection(mem, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
  if (bmp && bits) {
    HGDIOBJ old = SelectObject(mem, bmp);
    if (BitBlt(mem, 0, 0, width, height, screen, rc.left, rc.top, SRCCOPY | CAPTUREBLT)) {
      std::memcpy(cap.bgra.data(), bits, cap.bgra.size());
    }
    SelectObject(mem, old); DeleteObject(bmp);
  }
  DeleteDC(mem); ReleaseDC(nullptr, screen); return cap;
}

static Rgb PixelAt(const Capture& cap, int x, int y) {
  Rgb out; if (x < 0 || y < 0 || x >= cap.width || y >= cap.height) return out;
  const uint8_t* p = cap.bgra.data() + (static_cast<size_t>(y) * cap.width + x) * 4;
  out.b = p[0]; out.g = p[1]; out.r = p[2]; return out;
}

static bool Near(int a, int e) { return std::abs(a - e) <= 8; }

static int CountChanged(const Capture& a, const Capture& b, int x0, int y0, int w, int h) {
  int changed = 0;
  for (int y = y0; y < y0 + h && y < a.height && y < b.height; ++y) {
    for (int x = x0; x < x0 + w && x < a.width && x < b.width; ++x) {
      const size_t i = (static_cast<size_t>(y) * a.width + x) * 4;
      if (a.bgra[i] != b.bgra[i] || a.bgra[i + 1] != b.bgra[i + 1] || a.bgra[i + 2] != b.bgra[i + 2]) ++changed;
    }
  }
  return changed;
}

static bool LaunchProvider(const std::wstring& script, const std::wstring& pipe, const std::wstring& token, PROCESS_INFORMATION* out) {
  const std::wstring python = Widen(CARDKIT_PYTHON_EXECUTABLE);
  std::wstring command = L"\"" + python + L"\" \"" + script + L"\" --pipe-name \"" + pipe +
                        L"\" --connect-token \"" + token + L"\" --duration 10";
  std::vector<wchar_t> cmd(command.begin(), command.end()); cmd.push_back(0);
  STARTUPINFOW startup{}; startup.cb = sizeof(startup);
  return CreateProcessW(python.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, out) != FALSE;
}

int main() {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  Compositor compositor; WindowBounds bounds{80, 80, 420, 220}; std::wstring error;
  if (!compositor.Initialize(GetModuleHandleW(nullptr), L"CardKit Dual Python Provider E2E", bounds, &error)) {
    std::printf("Compositor Initialize failed: %ls\n", error.c_str()); return 1;
  }
  compositor.PumpMessages();

  PipeServer clock_server, weather_server;
  SchedulerConfig clock_cfg, weather_cfg;
  clock_cfg.provider.provider_key = L"clock-python"; clock_cfg.provider.pipe_name = UniquePipeName(L"clock");
  clock_cfg.provider.connect_token = L"dual-clock-token"; clock_cfg.provider.session_id = "dual-session";
  clock_cfg.provider.theme.set_dark(true); clock_cfg.instance_id = 1; clock_cfg.card_type = "com.example.clock";
  clock_cfg.width = 180; clock_cfg.height = 150; clock_cfg.offset_x = 20; clock_cfg.offset_y = 20; clock_cfg.generation = 1;
  weather_cfg.provider.provider_key = L"weather-python"; weather_cfg.provider.pipe_name = UniquePipeName(L"weather");
  weather_cfg.provider.connect_token = L"dual-weather-token"; weather_cfg.provider.session_id = "dual-session";
  weather_cfg.provider.theme.set_dark(true); weather_cfg.instance_id = 2; weather_cfg.card_type = "com.example.weather";
  weather_cfg.width = 180; weather_cfg.height = 150; weather_cfg.offset_x = 220; weather_cfg.offset_y = 20; weather_cfg.generation = 1;

  PROCESS_INFORMATION clock_process{}, weather_process{};
  const bool clock_launched = LaunchProvider(Widen(CARDKIT_CLOCK_SAMPLE), clock_cfg.provider.pipe_name, clock_cfg.provider.connect_token, &clock_process);
  const bool weather_launched = LaunchProvider(Widen(CARDKIT_WEATHER_SAMPLE), weather_cfg.provider.pipe_name, weather_cfg.provider.connect_token, &weather_process);
  CHECK(clock_launched); CHECK(weather_launched);
  if (!clock_launched || !weather_launched) { std::printf("CreateProcessW failed: %lu\n", GetLastError()); return 1; }
  CloseHandle(clock_process.hThread); CloseHandle(weather_process.hThread);
  clock_cfg.provider_process = clock_process.hProcess;
  weather_cfg.provider_process = weather_process.hProcess;

  auto clock_scheduler = std::make_unique<HostScheduler>(clock_server, compositor, clock_cfg);
  auto weather_scheduler = std::make_unique<HostScheduler>(weather_server, compositor, weather_cfg);
  CHECK(clock_scheduler->Start(&error)); CHECK(weather_scheduler->Start(&error));
  if (g_failures) { std::printf("scheduler.Start failed: %ls\n", error.c_str()); return 1; }

  int clock_presented = 0, weather_presented = 0;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(12);
  while ((clock_presented < 1 || weather_presented < 1 || weather_scheduler->frame_update_count() < 1) && std::chrono::steady_clock::now() < deadline) {
    clock_presented += clock_scheduler->PollOnce();
    weather_presented += weather_scheduler->PollOnce();
    compositor.PumpMessages();
    Sleep(10);
  }
  CHECK(clock_presented >= 1); CHECK(weather_presented >= 1);
  CHECK(weather_scheduler->frame_update_count() >= 1);  // hits[] from the initial Weather FrameUpdate are stored

  // Real window message path: WM_LBUTTONDOWN -> Compositor::Impl::WndProc -> pointer handler -> HostScheduler.
  bool tap_ok = false;
  compositor.SetPointerDownHandler([&](int32_t x, int32_t y) {
    if (weather_scheduler->InjectTapAtWindow(x, y)) tap_ok = true;
  });

  compositor.PumpMessages(); DwmFlush(); Sleep(150); compositor.PumpMessages();
  const Capture before = CaptureWindow(compositor.window());
  const Rgb clock_bg = PixelAt(before, 20 + 178, 20 + 148);
  const Rgb weather_bg = PixelAt(before, 220 + 178, 20 + 148);
  std::printf("dual before: clock corner=(%d,%d,%d) expected=(24,28,36), weather corner=(%d,%d,%d) expected=(20,40,70)\n", clock_bg.r, clock_bg.g, clock_bg.b, weather_bg.r, weather_bg.g, weather_bg.b);
  CHECK(Near(clock_bg.r, 24) && Near(clock_bg.g, 28) && Near(clock_bg.b, 36));
  CHECK(Near(weather_bg.r, 20) && Near(weather_bg.g, 40) && Near(weather_bg.b, 70));

  // Click the Weather Refresh button with a real WM_LBUTTONDOWN message (client coords: offset (220,20) + button center (53,113)).
  const LPARAM lparam = MAKELPARAM(220 + 53, 20 + 113);
  CHECK(PostMessageW(compositor.window(), WM_LBUTTONDOWN, MK_LBUTTON, lparam) != FALSE);
  for (int i = 0; i < 50 && !tap_ok; ++i) { compositor.PumpMessages(); Sleep(5); }
  CHECK(tap_ok);
  const auto event_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(6);
  while (weather_presented < 2 && std::chrono::steady_clock::now() < event_deadline) {
    weather_presented += weather_scheduler->PollOnce();
    compositor.PumpMessages(); Sleep(10);
  }
  CHECK(weather_presented >= 2);
  CHECK(weather_scheduler->frame_update_count() >= 2);

  compositor.PumpMessages(); DwmFlush(); Sleep(180); compositor.PumpMessages();
  const Capture after = CaptureWindow(compositor.window());
  // Weather temperature text area: card offset (220,20) + local text region (10,10)-(160,60).
  const int changed = CountChanged(before, after, 220 + 10, 20 + 10, 150, 55);
  std::printf("dual after: weather temperature text changed pixels=%d\n", changed);
  CHECK(changed >= 10);
  const Rgb clock_bg_after = PixelAt(after, 20 + 178, 20 + 148);
  const Rgb weather_bg_after = PixelAt(after, 220 + 178, 20 + 148);
  CHECK(Near(clock_bg_after.r, 24) && Near(clock_bg_after.g, 28) && Near(clock_bg_after.b, 36));
  CHECK(Near(weather_bg_after.r, 20) && Near(weather_bg_after.g, 40) && Near(weather_bg_after.b, 70));

  clock_server.Stop(); weather_server.Stop();
  for (HANDLE process : { clock_process.hProcess, weather_process.hProcess }) {
    if (WaitForSingleObject(process, 4000) == WAIT_TIMEOUT) { TerminateProcess(process, 1); WaitForSingleObject(process, 2000); }
    CloseHandle(process);
  }
  compositor.Shutdown();
  std::printf("dual python e2e tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
