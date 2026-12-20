// SPDX-License-Identifier: Apache-2.0
#include "scheduler.h"
#include "start_provider.h"
#include "manifest_store.h"
#include "grid_layout.h"

#include <windows.h>
#include <dwmapi.h>
#include <userenv.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

using cardkit::host::compositor::Compositor;
using cardkit::host::compositor::WindowBounds;
using cardkit::host::ipc::PipeServer;
using cardkit::host::scheduler::HostScheduler;
using cardkit::host::scheduler::SchedulerConfig;
using cardkit::host::store::Manifest;
using cardkit::host::store::ManifestStore;
using cardkit::host::start_provider::StartedProvider;
using cardkit::host::start_provider::StartProviderFromManifest;

static int g_failures = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static std::wstring Widen(const std::string& s) { if (s.empty()) return {}; int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0); std::wstring out(n > 0 ? (size_t)n : 0, L'\0'); if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n); return out; }
static std::string Utf8(const std::wstring& w) { if (w.empty()) return {}; int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr); std::string out(n > 0 ? (size_t)n : 0, '\0'); if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), out.data(), n, nullptr, nullptr); return out; }
static std::string JsonEscape(const std::wstring& w) { std::string s = Utf8(w); std::string out; for (char c : s) { if (c == '\\' || c == '"') out.push_back('\\'); out.push_back(c == '\n' ? ' ' : c); } return out; }

struct Rgb { int r=-1,g=-1,b=-1; };
static Rgb PixelAtWindow(HWND hwnd, int rx, int ry) {
  Rgb out; RECT rc{}; if (!GetWindowRect(hwnd, &rc)) return out; int w=rc.right-rc.left, h=rc.bottom-rc.top;
  HDC screen=GetDC(nullptr), mem=CreateCompatibleDC(screen); BITMAPINFO bmi{}; bmi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER); bmi.bmiHeader.biWidth=w; bmi.bmiHeader.biHeight=-h; bmi.bmiHeader.biPlanes=1; bmi.bmiHeader.biBitCount=32; bmi.bmiHeader.biCompression=BI_RGB;
  void* bits=nullptr; HBITMAP bmp=CreateDIBSection(mem,&bmi,DIB_RGB_COLORS,&bits,nullptr,0);
  if (bmp && bits) { HGDIOBJ old=SelectObject(mem,bmp); if (BitBlt(mem,0,0,w,h,screen,rc.left,rc.top,SRCCOPY|CAPTUREBLT)) { const unsigned char* p=(const unsigned char*)bits+((size_t)ry*w+rx)*4; out.b=p[0]; out.g=p[1]; out.r=p[2]; } SelectObject(mem,old); DeleteObject(bmp); }
  DeleteDC(mem); ReleaseDC(nullptr,screen); return out;
}
static bool Near(int a, int e) { return std::abs(a-e) <= 8; }

struct CardSetup {
  std::unique_ptr<PipeServer> server;
  std::unique_ptr<HostScheduler> scheduler;
  std::unique_ptr<StartedProvider> provider;
  std::wstring appcontainer_name;
};

int main() {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  const std::filesystem::path base = std::filesystem::temp_directory_path() / (L"cardkit-appc-e2e-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
  std::error_code ec; std::filesystem::create_directories(base / L"providers", ec); std::filesystem::create_directories(base / L"writable", ec);
  CHECK(std::filesystem::exists(base));

  const std::wstring clock_script = Widen(CARDKIT_CLOCK_SAMPLE);
  const std::wstring weather_script = Widen(CARDKIT_WEATHER_SAMPLE);
  const std::filesystem::path repo_root = std::filesystem::path(clock_script).parent_path().parent_path().parent_path();
  const std::filesystem::path mini_python = repo_root / L"tools/spikes/appcontainer-python/build/python-mini/python.exe";
  CHECK(std::filesystem::exists(mini_python));
  const std::wstring python = mini_python.wstring();
  const std::filesystem::path python_home = mini_python.parent_path();
  const std::wstring sdk_python = Widen(CARDKIT_SDK_PYTHON_DIR);
  const std::wstring sdk_python_build = Widen(CARDKIT_SDK_PYTHON_BUILD_DIR);
  const std::wstring clock_dir = std::filesystem::path(clock_script).parent_path().wstring();
  const std::wstring weather_dir = std::filesystem::path(weather_script).parent_path().wstring();
  const std::wstring writable = (base / L"writable").wstring();

  auto write_manifest = [&](const std::wstring& filename, const wchar_t* card_type, const std::wstring& name, const std::wstring& script, const std::wstring& script_dir) {
    std::ofstream out(base / L"providers" / filename, std::ios::binary);
    out << "{\n\"card_type\": \"" << Utf8(card_type) << "\",\n\"exe\": \"" << JsonEscape(python) << "\",\n\"args\": [\"" << JsonEscape(script) << "\"],\n\"appcontainer_name\": \"" << Utf8(name) << "\",\n";
    out << "\"allowed_dirs\": [\"" << JsonEscape(python_home.wstring()) << "\",\"" << JsonEscape(sdk_python) << "\",\"" << JsonEscape(sdk_python_build) << "\",\"" << JsonEscape(script_dir) << "\"],\n";
    out << "\"writable_dirs\": [\"" << JsonEscape(writable) << "\"]\n}\n";
  };
  const std::wstring clock_name = L"cardkit.e2e.clock." + std::to_wstring(GetCurrentProcessId());
  const std::wstring weather_name = L"cardkit.e2e.weather." + std::to_wstring(GetCurrentProcessId());
  // Build allowed_dirs entries as objects {path,access} matching manifest schema.
  const std::filesystem::path log_dir = std::filesystem::temp_directory_path() / L"cardkit-appc-e2e-logs"; std::filesystem::create_directories(log_dir, ec);
  SetEnvironmentVariableW(L"CARDKIT_PROVIDER_LOG_DIR", log_dir.wstring().c_str());
  auto write_manifest2 = [&](const std::wstring& filename, const wchar_t* card_type, const std::wstring& name, const std::wstring& script, const std::wstring& script_dir) {
    std::ofstream out(base / L"providers" / filename, std::ios::binary);
    out << "{\n\"card_type\": \"" << Utf8(card_type) << "\",\n\"exe\": \"" << JsonEscape(python) << "\",\n\"args\": [\"" << JsonEscape(script) << "\"],\n\"appcontainer_name\": \"" << Utf8(name) << "\",\n\"allowed_dirs\": [";
    std::vector<std::wstring> dirs = { python_home.wstring(), sdk_python, sdk_python_build, script_dir };  // python-mini copy is user-owned so ACL grant is allowed
    for (size_t i = 0; i < dirs.size(); ++i) out << (i ? "," : "") << "{\"path\":\"" << JsonEscape(dirs[i]) << "\",\"access\":\"RX\"}";
    out << "],\n\"writable_dirs\": [{\"path\":\"" << JsonEscape(writable) << "\",\"access\":\"M\"}]\n}\n";
  };
  write_manifest2(L"clock.json", L"com.example.clock", clock_name, clock_script, clock_dir);
  write_manifest2(L"weather.json", L"com.example.weather", weather_name, weather_script, weather_dir);

  std::vector<std::wstring> warnings;
  const auto manifests = ManifestStore(base / L"providers").Scan(&warnings);
  CHECK(manifests.size() == 2); CHECK(warnings.empty());
  Manifest clock_manifest, weather_manifest; bool got_clock=false, got_weather=false;
  for (const auto& m : manifests) { if (m.card_type == "com.example.clock") { clock_manifest = m; got_clock = true; } else if (m.card_type == "com.example.weather") { weather_manifest = m; got_weather = true; } }
  CHECK(got_clock && got_weather);
  if (!got_clock || !got_weather) return 1;

  Compositor compositor; WindowBounds bounds{80, 80, 420, 220}; std::wstring error;
  CHECK(compositor.Initialize(GetModuleHandleW(nullptr), L"CardKit AppContainer E2E", bounds, &error));
  if (!compositor.window()) { std::printf("Compositor init failed: %ls\n", error.c_str()); return 1; }
  cardkit::host::layout::GridSpec grid_spec;
  cardkit::host::layout::GridLayout grid(grid_spec);
  const auto r0 = grid.Place(0), r1 = grid.Place(1);

  CardSetup clock, weather;
  auto setup = [&](CardSetup& setup_, const Manifest& manifest, uint64_t instance_id, const cardkit::host::layout::LayoutRect& rect, const std::wstring& tag) -> bool {
    const std::wstring sid = cardkit::host::start_provider::EnsureAppContainerSid(Widen(manifest.appcontainer_name), &error);
    CHECK(!sid.empty()); if (sid.empty()) return false;
    const std::wstring sddl = cardkit::host::start_provider::BuildPipeSddl(sid, &error);
    CHECK(!sddl.empty()); if (sddl.empty()) return false;
    setup_.appcontainer_name = Widen(manifest.appcontainer_name);
    setup_.server = std::make_unique<PipeServer>();
    SchedulerConfig cfg;
    cfg.provider.provider_key = tag; cfg.provider.pipe_name = cardkit::host::ipc::MakePipeName(L"appc-" + tag, GetCurrentProcessId(), instance_id);
    cfg.provider.connect_token = L"appc-token-" + tag; cfg.provider.session_id = "appc-session"; cfg.provider.host_version = "appc-host"; cfg.provider.dpi = 96; cfg.provider.theme.set_dark(true);
    cfg.provider.pipe_sddl = sddl; cfg.provider.require_appcontainer = true; cfg.provider.expected_appcontainer_sid = sid;
    cfg.instance_id = instance_id; cfg.card_type = manifest.card_type;
    cfg.width = rect.w; cfg.height = rect.h; cfg.offset_x = rect.x; cfg.offset_y = rect.y; cfg.size_class_w = 2; cfg.size_class_h = 2; cfg.generation = 1;
    setup_.provider = StartProviderFromManifest(manifest, cfg.provider.pipe_name, cfg.provider.connect_token, &error);
    CHECK(setup_.provider != nullptr); if (!setup_.provider) { std::printf("StartProviderFromManifest failed: %ls\n", error.c_str()); return false; }
    cfg.provider_process = setup_.provider->process_handle();
    setup_.scheduler = std::make_unique<HostScheduler>(*setup_.server, compositor, cfg);
    CHECK(setup_.scheduler->Start(&error));
    if (g_failures) std::printf("scheduler.Start failed: %ls\n", error.c_str());
    return true;
  };
  if (!setup(clock, clock_manifest, 1, r0, L"clock") || !setup(weather, weather_manifest, 2, r1, L"weather")) return 1;

  int clock_presented = 0, weather_presented = 0;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(25);
  while ((clock_presented < 1 || weather_presented < 1) && std::chrono::steady_clock::now() < deadline) {
    clock_presented += clock.scheduler->PollOnce(); weather_presented += weather.scheduler->PollOnce(); compositor.PumpMessages(); Sleep(10);
  }
  CHECK(clock_presented >= 1); CHECK(weather_presented >= 1);
  CHECK(clock.scheduler->frame_update_count() >= 1); CHECK(weather.scheduler->frame_update_count() >= 1);
  compositor.PumpMessages(); DwmFlush(); Sleep(200); compositor.PumpMessages();
  const Rgb cb = PixelAtWindow(compositor.window(), r0.x + 178, r0.y + 148);
  const Rgb wb = PixelAtWindow(compositor.window(), r1.x + 178, r1.y + 148);
  std::printf("appcontainer e2e: clock background=(%d,%d,%d) weather background=(%d,%d,%d)\n", cb.r,cb.g,cb.b,wb.r,wb.g,wb.b);
  CHECK(Near(cb.r,24)&&Near(cb.g,28)&&Near(cb.b,36)); CHECK(Near(wb.r,20)&&Near(wb.g,40)&&Near(wb.b,70));

  // Cleanup: Stop pipes -> Job close kills Python -> delete profiles created by EnsureAppContainerSid.
  clock.server->Stop(); weather.server->Stop();
  clock.provider.reset(); weather.provider.reset();
  clock.scheduler.reset(); weather.scheduler.reset();
  DeleteAppContainerProfile(clock.appcontainer_name.c_str()); DeleteAppContainerProfile(weather.appcontainer_name.c_str());
  clock.server.reset(); weather.server.reset();
  compositor.Shutdown(); std::filesystem::remove_all(base, ec);
  std::printf("appcontainer e2e tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
