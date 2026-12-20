// SPDX-License-Identifier: Apache-2.0
#include "scheduler.h"
#include "frame_transport.h"
#include "provider_channel.h"
#include "canvas.h"

#include <windows.h>
#include <dwmapi.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

using cardkit::host::compositor::Compositor;
using cardkit::host::compositor::WindowBounds;
using cardkit::host::ipc::PipeServer;
using cardkit::host::scheduler::HostScheduler;
using cardkit::host::scheduler::SchedulerConfig;
using cardkit::v1::Envelope;

static int g_failures = 0;
static int g_checks = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static DWORD CurrentIntegrityRid() {
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return 0;
  DWORD size = 0; GetTokenInformation(token, TokenIntegrityLevel, nullptr, 0, &size);
  std::vector<BYTE> buffer(size); DWORD returned = 0; DWORD rid = 0;
  if (size > 0 && GetTokenInformation(token, TokenIntegrityLevel, buffer.data(), size, &returned)) {
    auto* label = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(buffer.data());
    const UCHAR count = *GetSidSubAuthorityCount(label->Label.Sid);
    if (count > 0) rid = *GetSidSubAuthority(label->Label.Sid, count - 1);
  }
  CloseHandle(token); return rid;
}

static std::wstring UniquePipeName(const wchar_t* tag) {
  static std::atomic<uint64_t> counter{0};
  wchar_t buffer[256];
  swprintf(buffer, 256, L"\\\\.\\pipe\\cardkit-e2e.%lu.%llu.%ls", GetCurrentProcessId(), static_cast<unsigned long long>(counter.fetch_add(1)), tag);
  return buffer;
}

static std::string Utf8(const std::wstring& wide) {
  if (wide.empty()) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
  std::string out(static_cast<size_t>(n > 0 ? n : 0), '\0');
  if (n > 0) WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), n, nullptr, nullptr);
  return out;
}

using E2EClient = cardkit::sdk::ProviderChannel;

struct ProviderOutcome {
  bool ok = false;
  bool welcome_ok = false;
  bool create_ok = false;
  bool surface_ok = false;
  bool commit1_ok = false;
  bool commit2_ok = false;
  bool frame_ack1_ok = false;
  bool frame_ack2_ok = false;
  std::string error;
};

static std::vector<uint8_t> Solid(uint32_t width, uint32_t height, uint8_t r, uint8_t g, uint8_t b) {
  cardkit::sdk::Canvas canvas(width, height);
  canvas.Fill(r, g, b);
  return std::vector<uint8_t>(canvas.data(), canvas.data() + canvas.byte_size());
}

static void ProviderThread(const std::wstring& pipe_name, const std::wstring& token, ProviderOutcome* outcome) {
  E2EClient client;
  if (!client.Connect(pipe_name)) { outcome->error = "connect timeout"; return; }
  const uint64_t instance_id = 101;
  const uint32_t width = 200, height = 160;

  std::wstring handshake_error;
  if (!client.Handshake(token, {"com.example.clock"}, &handshake_error)) { outcome->error = "handshake failed"; return; }
  const Envelope& welcome = client.welcome();
  outcome->welcome_ok = welcome.protocol_version() == 1 && welcome.welcome().selected() == 1 && welcome.welcome().session_id() == "e2e-session";

  Envelope create;
  if (client.Read(create) != 1 || create.body_case() != Envelope::kCreateInstance) { outcome->error = "no CreateInstance"; return; }
  const auto& ci = create.create_instance();
  outcome->create_ok = ci.instance_id() == instance_id && ci.card_type() == "com.example.clock" && ci.size_class().w() == 2 && ci.size_class().h() == 2;
  { Envelope ack; ack.set_seq(100); ack.set_protocol_version(1); ack.mutable_ack()->set_seq(create.seq()); ack.mutable_ack()->set_code(0); client.Send(ack); }

  Envelope allocated;
  const int surface_read = client.Read(allocated);
  if (surface_read != 1 || allocated.body_case() != Envelope::kSurfaceAllocated) {
    outcome->error = "no SurfaceAllocated"; return;
  }
  const auto& sa = allocated.surface_allocated();
  outcome->surface_ok = sa.instance_id() == instance_id && sa.generation() == 1 && sa.slot_count() == 2 && sa.header_size() == 512 &&
                        sa.width() == width && sa.height() == height && sa.slot_stride() == cardkit::frame::SlotByteSize(width, height) && sa.handle() != 0;
  { Envelope ack; ack.set_seq(101); ack.set_protocol_version(1); ack.mutable_ack()->set_seq(allocated.seq()); ack.mutable_ack()->set_code(0); client.Send(ack); }
  if (!outcome->surface_ok) { outcome->error = "SurfaceAllocated fields mismatch"; return; }

  cardkit::frame::ProviderFrameTransport transport;
  std::wstring error;
  HANDLE mapping = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(sa.handle()));
  if (!transport.Open(mapping, &error)) { outcome->error = "ProviderFrameTransport::Open failed"; return; }

  auto publish = [&](uint64_t seq, const std::vector<uint8_t>& pixels, bool* commit_ok, bool* ack_ok) -> bool {
    const auto status = transport.Commit(seq, pixels.data(), width * 4);
    *commit_ok = (status == cardkit::frame::CommitStatus::kPublished);
    if (!*commit_ok) { outcome->error = "Commit did not publish"; return false; }
    uint32_t slot = 3;
    for (uint32_t i = 0; i < 2; ++i) if (transport.SlotStateAt(i) == cardkit::frame::SlotState::kReady) slot = i;
    if (slot == 3) { outcome->error = "no READY slot after Commit"; return false; }
    Envelope update;
    update.set_seq(1000 + seq); update.set_protocol_version(1);
    auto* f = update.mutable_frame_update();
    f->set_instance_id(instance_id); f->set_seq(seq); f->set_slot_index(slot); f->set_generation(1);
    if (!client.Send(update)) { outcome->error = "send FrameUpdate failed"; return false; }
    for (;;) {
      Envelope incoming;
      if (client.Read(incoming) != 1) { outcome->error = "no FrameAck"; return false; }
      if (incoming.body_case() == Envelope::kFrameAck) {
        *ack_ok = incoming.frame_ack().instance_id() == instance_id && incoming.frame_ack().seq() == seq;
        return *ack_ok;
      }
    }
  };
  const auto red = Solid(width, height, 204, 51, 51);
  if (!publish(1, red, &outcome->commit1_ok, &outcome->frame_ack1_ok)) return;
  const auto green = Solid(width, height, 20, 180, 60);
  if (!publish(2, green, &outcome->commit2_ok, &outcome->frame_ack2_ok)) return;
  outcome->ok = outcome->welcome_ok && outcome->create_ok && outcome->surface_ok && outcome->commit1_ok && outcome->commit2_ok && outcome->frame_ack1_ok && outcome->frame_ack2_ok;
  // Keep the connection alive until the main thread has joined us; do not close early.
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

int main() {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  Compositor compositor;
  WindowBounds bounds{80, 80, 400, 300};
  std::wstring error;
  if (!compositor.Initialize(GetModuleHandleW(nullptr), L"CardKit Scheduler E2E", bounds, &error)) {
    std::printf("Compositor Initialize failed: %ls\n", error.c_str()); return 1;
  }
  compositor.PumpMessages();

  PipeServer server;
  SchedulerConfig config;
  config.provider.provider_key = L"e2e-clock";
  config.provider.pipe_name = UniquePipeName(L"scheduler");
  config.provider.connect_token = L"e2e-token";
  config.provider.session_id = "e2e-session";
  config.provider.host_version = "e2e-host";
  config.provider.dpi = 96;
  config.provider.theme.set_dark(true);
  config.provider_process = GetCurrentProcess();
  config.instance_id = 101;
  config.card_type = "com.example.clock";
  config.width = 200; config.height = 160; config.offset_x = 20; config.offset_y = 22;
  config.size_class_w = 2; config.size_class_h = 2; config.generation = 1;
  HostScheduler scheduler(server, compositor, config);
  CHECK(scheduler.Start(&error));
  if (g_failures) { std::printf("scheduler.Start failed: %ls\n", error.c_str()); return 1; }

  ProviderOutcome outcome;
  std::thread provider_thread(ProviderThread, config.provider.pipe_name, config.provider.connect_token, &outcome);

  int presented = 0;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
  while (presented < 2 && std::chrono::steady_clock::now() < deadline) {
    presented += scheduler.PollOnce();
    compositor.PumpMessages();
    Sleep(5);
  }
  provider_thread.join();

  CHECK(outcome.ok);
  if (!outcome.ok) { std::printf("provider outcome error: %s (welcome=%d create=%d surface=%d c1=%d c2=%d a1=%d a2=%d)\n", outcome.error.c_str(), outcome.welcome_ok, outcome.create_ok, outcome.surface_ok, outcome.commit1_ok, outcome.commit2_ok, outcome.frame_ack1_ok, outcome.frame_ack2_ok); }
  CHECK(presented == 2);
  CHECK(scheduler.frame_update_count() >= 2);
  CHECK(scheduler.ack_count() >= 2);  // Ack for CreateInstance + SurfaceAllocated
  CHECK(scheduler.mapping_sent()); CHECK(scheduler.card_created());

  compositor.PumpMessages(); DwmFlush(); Sleep(180); compositor.PumpMessages();
  const Rgb center = CaptureWindowPixel(compositor.window(), 20 + 100, 22 + 80);
  std::printf("e2e compositor center RGB=(%d,%d,%d) expected=(20,180,60)\n", center.r, center.g, center.b);
  CHECK(std::abs(center.r - 20) <= 6 && std::abs(center.g - 180) <= 6 && std::abs(center.b - 60) <= 6);

  server.Stop();
  compositor.Shutdown();
  std::printf("scheduler e2e tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}

