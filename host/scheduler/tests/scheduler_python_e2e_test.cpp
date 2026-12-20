// SPDX-License-Identifier: Apache-2.0
#include "scheduler.h"

#include <windows.h>
#include <dwmapi.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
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

static std::wstring UniquePipeName() {
  static std::atomic<uint64_t> counter{0};
  wchar_t buffer[256];
  swprintf(buffer, 256, L"\\\\.\\pipe\\cardkit-py-e2e.%lu.%llu", GetCurrentProcessId(), static_cast<unsigned long long>(counter.fetch_add(1)));
  return buffer;
}

struct Rgb { int r = -1, g = -1, b = -1; };
static Rgb CaptureWindowPixel(HWND hwnd, int rel_x, int rel_y) {
  Rgb out; RECT rc{}; if (!GetWindowRect(hwnd, &rc)) return out;
  const int width = rc.right - rc.left, height = rc.bottom - rc.top;
  if (rel_x < 0 || rel_y < 0 || rel_x >= width || rel_y >= height) return out;
  HDC screen = GetDC(nullptr); HDC mem = CreateCompatibleDC(screen);
  BITMAPINFO bmi{}; bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bmi.bmiHeader.biWidth = width; bmi.bmiHeader.biHeight = -height;
  bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32; bmi.bmiHeader.biCompression = BI_RGB;
  void* bits = nullptr; HBITMAP bmp = CreateDIBSection(mem, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
  if (bmp && bits) {
    HGDIOBJ old = SelectObject(mem, bmp);
    if (BitBlt(mem, 0, 0, width, height, screen, rc.left, rc.top, SRCCOPY | CAPTUREBLT)) {
      const unsigned char* p = static_cast<const unsigned char*>(bits) + (static_cast<size_t>(rel_y) * width + rel_x) * 4;
      out.b = p[0]; out.g = p[1]; out.r = p[2];
    }
    SelectObject(mem, old); DeleteObject(bmp);
  }
  DeleteDC(mem); ReleaseDC(nullptr, screen); return out;
}

static bool Near(int actual, int expected, int tol = 8) { return std::abs(actual - expected) <= tol; }

int main() {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  Compositor compositor; WindowBounds bounds{80, 80, 400, 300}; std::wstring error;
  if (!compositor.Initialize(GetModuleHandleW(nullptr), L"CardKit Python Provider E2E", bounds, &error)) {
    std::printf("Compositor Initialize failed: %ls\n", error.c_str()); return 1;
  }
  compositor.PumpMessages();

  PipeServer server; SchedulerConfig config;
  config.provider.provider_key = L"clock-python";
  config.provider.pipe_name = UniquePipeName();
  config.provider.connect_token = L"py-e2e-token";
  config.provider.session_id = "py-e2e-session";
  config.provider.host_version = "py-e2e-host";
  config.provider.dpi = 96; config.provider.theme.set_dark(true);
  config.instance_id = 1; config.card_type = "com.example.clock";
  config.width = 180; config.height = 150; config.offset_x = 20; config.offset_y = 22; config.generation = 1;
  // Launch the Python provider sample as a real child process (CLI protocol). The child retries Connect
  // for up to 4s, so the Host pipe can be registered immediately after CreateProcess returns.
  const std::wstring python = Widen(CARDKIT_PYTHON_EXECUTABLE);
  const std::wstring script = Widen(CARDKIT_CLOCK_SAMPLE);
  std::wstring command = L"\"" + python + L"\" \"" + script + L"\" --pipe-name \"" + config.provider.pipe_name +
                        L"\" --connect-token \"" + config.provider.connect_token + L"\" --duration 8";
  std::vector<wchar_t> command_line(command.begin(), command.end()); command_line.push_back(0);
  STARTUPINFOW startup{}; startup.cb = sizeof(startup); PROCESS_INFORMATION process{};
  const BOOL launched = CreateProcessW(python.c_str(), command_line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process);
  CHECK(launched != FALSE);
  if (!launched) { std::printf("CreateProcessW failed: %lu\n", GetLastError()); server.Stop(); compositor.Shutdown(); return 1; }
  CloseHandle(process.hThread);

  // DuplicateHandle must target the *Provider process* (the Python child), not the Host process.
  config.provider_process = process.hProcess;
  auto scheduler_ptr = std::make_unique<HostScheduler>(server, compositor, config);
  HostScheduler& scheduler = *scheduler_ptr;
  CHECK(scheduler.Start(&error));
  if (g_failures) { std::printf("scheduler.Start failed: %ls\n", error.c_str()); TerminateProcess(process.hProcess, 1); CloseHandle(process.hProcess); compositor.Shutdown(); return 1; }

  int presented = 0;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (presented < 2 && std::chrono::steady_clock::now() < deadline) {
    presented += scheduler.PollOnce();
    compositor.PumpMessages();
    Sleep(10);
  }
  CHECK(presented >= 2);
  CHECK(scheduler.frame_update_count() >= 2);
  CHECK(scheduler.ack_count() >= 2);
  CHECK(scheduler.mapping_sent()); CHECK(scheduler.card_created());

  compositor.PumpMessages(); DwmFlush(); Sleep(200); compositor.PumpMessages();
  const Rgb background = CaptureWindowPixel(compositor.window(), 20 + 178, 22 + 148);
  const Rgb accent = CaptureWindowPixel(compositor.window(), 20 + 100, 22 + 2);
  std::printf("python provider screen corner RGB=(%d,%d,%d) expected=(24,28,36)\n", background.r, background.g, background.b);
  std::printf("python provider accent RGB=(%d,%d,%d) expected=(80,160,255)\n", accent.r, accent.g, accent.b);
  CHECK(Near(background.r, 24) && Near(background.g, 28) && Near(background.b, 36));
  CHECK(Near(accent.r, 80) && Near(accent.g, 160) && Near(accent.b, 255));

  server.Stop();
  const DWORD wait_result = WaitForSingleObject(process.hProcess, 4000);
  if (wait_result == WAIT_TIMEOUT) { TerminateProcess(process.hProcess, 1); WaitForSingleObject(process.hProcess, 2000); }
  CloseHandle(process.hProcess);
  compositor.Shutdown();
  std::printf("scheduler python e2e tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
