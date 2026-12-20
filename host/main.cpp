// SPDX-License-Identifier: Apache-2.0
// CardKit standalone GPU host entry (MVP). Console subsystem so startup/errors and console warning prompts are visible.
#include <windows.h>

#include <cstdio>
#include <filesystem>
#include <cstdlib>
#include <cwchar>
#include <string>

#include "compositor.h"
#include "host_startup.h"
#include "manifest_store.h"

using cardkit::host::compositor::Compositor;
using cardkit::host::compositor::WindowBounds;
using cardkit::host::startup::HostStartup;

static void PrintUsage() {
  std::wprintf(L"CardKit host\nUsage: cardkit-host [--manifest-dir <dir>] [--snapshot <layout.json>] [--width <px>] [--height <px>] [--duration <seconds>]\n");
}

int wmain(int argc, wchar_t** argv) {
  std::filesystem::path manifest_dir = cardkit::host::store::DefaultManifestDir();
  std::filesystem::path snapshot_path;
  uint32_t width = 420, height = 220;
  unsigned duration_seconds = 0;
  for (int i = 1; i < argc; ++i) {
    std::wstring arg = argv[i];
    auto next = [&](std::wstring& value) -> bool { if (i + 1 >= argc) return false; value = argv[++i]; return true; };
    std::wstring value;
    if (arg == L"--help" || arg == L"-h") { PrintUsage(); return 0; }
    else if (arg == L"--manifest-dir" && next(value)) manifest_dir = value;
    else if (arg == L"--snapshot" && next(value)) snapshot_path = value;
    else if (arg == L"--width" && next(value)) width = static_cast<uint32_t>(_wtoi(value.c_str()));
    else if (arg == L"--height" && next(value)) height = static_cast<uint32_t>(_wtoi(value.c_str()));
    else if (arg == L"--duration" && next(value)) duration_seconds = static_cast<unsigned>(_wtoi(value.c_str()));
    else { std::fwprintf(stderr, L"unknown/incomplete argument: %ls\n", arg.c_str()); PrintUsage(); return 2; }
  }
  if (manifest_dir.empty()) { std::fwprintf(stderr, L"manifest directory is unavailable; pass --manifest-dir\n"); return 2; }
  if (width < 200 || height < 160) { std::fwprintf(stderr, L"window must be at least 200x160\n"); return 2; }

  Compositor compositor;
  WindowBounds bounds{80, 80, width, height};
  std::wstring error;
  if (!compositor.Initialize(GetModuleHandleW(nullptr), L"CardKit", bounds, &error)) {
    std::fwprintf(stderr, L"Compositor Initialize failed: %ls\n", error.c_str());
    return 1;
  }
  HostStartup startup(compositor, manifest_dir, snapshot_path,
                      [](const cardkit::host::integrity::IntegrityReport& report) { return cardkit::host::integrity::ConsoleWarningPrompt(report); });
  if (!startup.Start(&error)) {
    std::fwprintf(stderr, L"HostStartup Start failed: %ls\n", error.c_str());
    std::fwprintf(stderr, L"Manifest dir: %ls\n", manifest_dir.c_str());
    compositor.Shutdown();
    return 1;
  }
  std::wprintf(L"CardKit host running: %zu cards, window %ux%u. Press Ctrl+C to exit.\n", startup.card_count(), width, height);
  std::fflush(stdout);

  const ULONGLONG deadline = duration_seconds > 0 ? GetTickCount64() + static_cast<ULONGLONG>(duration_seconds) * 1000ull : 0;
  bool running = true;
  unsigned long long frames = 0;
  while (running) {
    // PeekMessage loop: WM_LBUTTONDOWN is dispatched to Compositor's pointer handler (tap -> Event).
    compositor.PumpMessages();
    frames += startup.PollOnce();
    if (deadline != 0 && GetTickCount64() >= deadline) break;
    Sleep(10);
  }
  std::wprintf(L"Frames copied to compositor: %llu\n", frames);
  std::fflush(stdout);
  startup.Stop();
  compositor.Shutdown();
  return 0;
}
