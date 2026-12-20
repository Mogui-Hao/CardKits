// SPDX-License-Identifier: Apache-2.0
#include "host_startup.h"

#include <windows.h>
#include <dwmapi.h>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using cardkit::host::compositor::Compositor;
using cardkit::host::compositor::WindowBounds;
using cardkit::host::startup::HostStartup;
using cardkit::host::store::Manifest;
using cardkit::host::layout::LayoutSnapshot;

static int g_failures = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static std::wstring Widen(const std::string& s) { if (s.empty()) return {}; int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0); std::wstring out(n > 0 ? (size_t)n : 0, L'\0'); if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n); return out; }
static std::string Utf8(const std::wstring& w) { if (w.empty()) return {}; int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr); std::string out(n > 0 ? (size_t)n : 0, '\0'); if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), out.data(), n, nullptr, nullptr); return out; }
static std::string J(const std::wstring& w) { std::string s = Utf8(w), o; for (char c : s) { if (c == '\\' || c == '"') o.push_back('\\'); o.push_back(c); } return o; }

struct Rgb { int r=-1,g=-1,b=-1; };
static Rgb PixelAtWindow(HWND hwnd, int rx, int ry) {
  Rgb out; RECT rc{}; if (!GetWindowRect(hwnd, &rc)) return out; int w=rc.right-rc.left,h=rc.bottom-rc.top;
  HDC s=GetDC(nullptr), m=CreateCompatibleDC(s); BITMAPINFO bi{}; bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER); bi.bmiHeader.biWidth=w; bi.bmiHeader.biHeight=-h; bi.bmiHeader.biPlanes=1; bi.bmiHeader.biBitCount=32; bi.bmiHeader.biCompression=BI_RGB;
  void* bits=nullptr; HBITMAP b=CreateDIBSection(m,&bi,DIB_RGB_COLORS,&bits,nullptr,0);
  if (b && bits) { HGDIOBJ old=SelectObject(m,b); if (BitBlt(m,0,0,w,h,s,rc.left,rc.top,SRCCOPY|CAPTUREBLT)) { const unsigned char* p=(const unsigned char*)bits+((size_t)ry*w+rx)*4; out.b=p[0]; out.g=p[1]; out.r=p[2]; } SelectObject(m,old); DeleteObject(b); }
  DeleteDC(m); ReleaseDC(nullptr,s); return out;
}
static bool Near(int a,int e){return std::abs(a-e)<=8;}

static void WriteManifest(const std::filesystem::path& dir, const wchar_t* file, const wchar_t* card_type, const std::wstring& name, const std::wstring& script, const std::wstring& python, const std::vector<std::wstring>& dirs, const std::wstring& writable) {
  std::ofstream out(dir / file, std::ios::binary);
  out << "{\n\"card_type\": \"" << Utf8(card_type) << "\",\n\"exe\": \"" << J(python) << "\",\n\"args\": [\"" << J(script) << "\"],\n\"appcontainer_name\": \"" << Utf8(name) << "\",\n\"allowed_dirs\": [";
  for (size_t i = 0; i < dirs.size(); ++i) out << (i ? "," : "") << "{\"path\":\"" << J(dirs[i]) << "\",\"access\":\"RX\"}";
  out << "],\n\"writable_dirs\": [{\"path\":\"" << J(writable) << "\",\"access\":\"M\"}]\n}\n";
}

struct RunResult { size_t cards = 0; std::wstring error; bool ok = false; std::vector<cardkit::host::layout::LayoutCard> snap; };

int main() {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  const std::filesystem::path base = std::filesystem::temp_directory_path() / (L"cardkit-startup-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
  const std::filesystem::path providers = base / L"providers", snapshot_path = base / L"layout.json", writable = base / L"writable";
  std::error_code ec; std::filesystem::create_directories(providers, ec); std::filesystem::create_directories(writable, ec);
  const std::wstring clock_script = Widen(CARDKIT_CLOCK_SAMPLE), weather_script = Widen(CARDKIT_WEATHER_SAMPLE);
  const std::filesystem::path repo_root = std::filesystem::path(clock_script).parent_path().parent_path().parent_path();
  const std::wstring python = (repo_root / L"tools/spikes/appcontainer-python/build/python-mini/python.exe").wstring();
  CHECK(std::filesystem::exists(python));
  const std::wstring python_home = std::filesystem::path(python).parent_path().wstring();
  const std::wstring sdk_python = Widen(CARDKIT_SDK_PYTHON_DIR), sdk_build = Widen(CARDKIT_SDK_PYTHON_BUILD_DIR);
  const std::wstring clock_dir = std::filesystem::path(clock_script).parent_path().wstring(), weather_dir = std::filesystem::path(weather_script).parent_path().wstring();
  const std::wstring clock_name = L"cardkit.startup.clock." + std::to_wstring(GetCurrentProcessId()), weather_name = L"cardkit.startup.weather." + std::to_wstring(GetCurrentProcessId());
  WriteManifest(providers, L"clock.json", L"com.example.clock", clock_name, clock_script, python, { python_home, sdk_python, sdk_build, clock_dir }, writable.wstring());
  WriteManifest(providers, L"weather.json", L"com.example.weather", weather_name, weather_script, python, { python_home, sdk_python, sdk_build, weather_dir }, writable.wstring());

  WindowBounds bounds{80, 80, 420, 220};
  // --- Phase 1: fresh start -> manifest scan -> grid positions -> snapshot save ---
  std::vector<cardkit::host::layout::LayoutCard> first_snapshot;
  {
    Compositor comp; std::wstring error;
    CHECK(comp.Initialize(GetModuleHandleW(nullptr), L"CardKit HostStartup Restart E2E 1", bounds, &error));
    HostStartup startup(comp, providers, snapshot_path);
    const bool started = startup.Start(&error); CHECK(started);
    if (!started) { std::printf("HostStartup.Start failed: %ls\n", error.c_str()); return 1; }
    int presented = 0; const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(25);
    while (presented < 2 && std::chrono::steady_clock::now() < deadline) { presented += startup.PollOnce(); comp.PumpMessages(); Sleep(10); }
    CHECK(startup.card_count() == 2); CHECK(presented >= 2);
    for (int settle = 0; settle < 200; ++settle) { startup.PollOnce(); comp.PumpMessages(); Sleep(10); }  // let both providers connect/present
    comp.PumpMessages(); DwmFlush(); Sleep(150); comp.PumpMessages();
    const Rgb c = PixelAtWindow(comp.window(), 20 + 178, 20 + 148), w = PixelAtWindow(comp.window(), 220 + 178, 20 + 148);
    CHECK(Near(c.r,24)&&Near(c.g,28)&&Near(c.b,36)); CHECK(Near(w.r,20)&&Near(w.g,40)&&Near(w.b,70));
    first_snapshot = startup.snapshot().cards; CHECK(first_snapshot.size() == 2);
    LayoutSnapshot disk; CHECK(cardkit::host::layout::LoadLayoutSnapshot(snapshot_path, disk, &error)); CHECK(disk.cards.size() == 2);
    for (const auto& card : first_snapshot) { if (card.card_type == "com.example.clock") CHECK(card.rect.x == 20 && card.rect.y == 20); if (card.card_type == "com.example.weather") CHECK(card.rect.x == 220 && card.rect.y == 20); }
    startup.Stop(); comp.Shutdown();
  }

  // --- Phase 2: restart from the saved snapshot -> same positions -> same screen output ---
  {
    Compositor comp; std::wstring error;
    CHECK(comp.Initialize(GetModuleHandleW(nullptr), L"CardKit HostStartup Restart E2E 2", bounds, &error));
    HostStartup startup(comp, providers, snapshot_path);
    CHECK(startup.Start(&error));
    CHECK(startup.card_count() == 2);
    CHECK(startup.snapshot().cards.size() == first_snapshot.size());
    for (const auto& card : startup.snapshot().cards) for (const auto& old : first_snapshot) if (old.instance_id == card.instance_id) CHECK(old.rect.x == card.rect.x && old.rect.y == card.rect.y && old.rect.w == card.rect.w && old.rect.h == card.rect.h);
    int presented = 0; const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(25);
    while (presented < 2 && std::chrono::steady_clock::now() < deadline) { presented += startup.PollOnce(); comp.PumpMessages(); Sleep(10); }
    CHECK(presented >= 2);
    comp.PumpMessages(); DwmFlush(); Sleep(150); comp.PumpMessages();
    const Rgb c = PixelAtWindow(comp.window(), 20 + 178, 20 + 148), w = PixelAtWindow(comp.window(), 220 + 178, 20 + 148);
    CHECK(Near(c.r,24)&&Near(c.g,28)&&Near(c.b,36)); CHECK(Near(w.r,20)&&Near(w.g,40)&&Near(w.b,70));
    // Position change -> Upsert + atomic Save on disk.
    const auto* clock_card = startup.FindCard("com.example.clock"); CHECK(clock_card != nullptr);
    if (clock_card) { auto moved = *clock_card; moved.rect.x = 35; moved.rect.y = 30; CHECK(startup.SetCardRect(clock_card->instance_id, moved.rect, &error)); }
    LayoutSnapshot disk; CHECK(cardkit::host::layout::LoadLayoutSnapshot(snapshot_path, disk, &error));
    bool moved_on_disk = false; for (const auto& card : disk.cards) if (card.card_type == "com.example.clock" && card.rect.x == 35 && card.rect.y == 30) moved_on_disk = true;
    CHECK(moved_on_disk);
    startup.Stop(); comp.Shutdown();
  }
  std::filesystem::remove_all(base, ec);
  std::printf("host startup restart tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
