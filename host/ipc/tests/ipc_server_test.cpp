// SPDX-License-Identifier: Apache-2.0
#include "ipc_server.h"

#include <windows.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using cardkit::host::ipc::Connection;
using cardkit::host::ipc::IpcEventHandler;
using cardkit::host::ipc::MessageAck;
using cardkit::host::ipc::PipeServer;
using cardkit::host::ipc::ProviderConfig;
using cardkit::proto::TryDecodeFramed;
using cardkit::proto::EncodeFramed;
using cardkit::v1::Envelope;

static int g_failures = 0;
static int g_checks = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static DWORD CurrentIntegrityRid() {
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return 0;
  DWORD size = 0;
  GetTokenInformation(token, TokenIntegrityLevel, nullptr, 0, &size);
  std::vector<BYTE> buffer(size);
  DWORD returned = 0;
  DWORD rid = 0;
  if (size > 0 && GetTokenInformation(token, TokenIntegrityLevel, buffer.data(), size, &returned)) {
    auto* label = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(buffer.data());
    const UCHAR count = *GetSidSubAuthorityCount(label->Label.Sid);
    if (count > 0) rid = *GetSidSubAuthority(label->Label.Sid, count - 1);
  }
  CloseHandle(token);
  return rid;
}

static std::wstring UniquePipeName(const wchar_t* tag) {
  static std::atomic<uint64_t> counter{0};
  wchar_t buffer[256];
  swprintf(buffer, 256, L"\\\\.\\pipe\\cardkit-test.%lu.%llu.%ls", GetCurrentProcessId(), static_cast<unsigned long long>(counter.fetch_add(1)), tag);
  return buffer;
}

struct Recorded {
  Envelope envelope;
};

class RecordingHandler : public IpcEventHandler {
 public:
  std::mutex mu;
  std::condition_variable cv;
  int connected = 0;
  int disconnected = 0;
  std::wstring last_reason;
  std::vector<Envelope> messages;
  int32_t action_ack_code = 42;
  std::string action_ack_message = "test-ack";
  std::atomic<Connection*> last_connection{nullptr};

  void OnConnected(Connection& connection) override {
    last_connection.store(&connection, std::memory_order_release);
    { std::lock_guard<std::mutex> lock(mu); ++connected; }
    cv.notify_all();
  }
  void OnMessage(Connection&, const Envelope& envelope, MessageAck* ack) override {
    {
      std::lock_guard<std::mutex> lock(mu);
      messages.push_back(envelope);
      if (ack && envelope.body_case() == Envelope::kActionRequest) { ack->code = action_ack_code; ack->message = action_ack_message; }
    }
    cv.notify_all();
  }
  void OnDisconnected(Connection&, const wchar_t* reason) override {
    { std::lock_guard<std::mutex> lock(mu); ++disconnected; last_reason = reason ? reason : L""; }
    cv.notify_all();
  }
  bool WaitConnected(int n, int ms = 3000) {
    std::unique_lock<std::mutex> lock(mu);
    return cv.wait_for(lock, std::chrono::milliseconds(ms), [&] { return connected >= n; });
  }
  bool WaitDisconnected(int n, int ms = 3000) {
    std::unique_lock<std::mutex> lock(mu);
    return cv.wait_for(lock, std::chrono::milliseconds(ms), [&] { return disconnected >= n; });
  }
  size_t MessageCount() { std::lock_guard<std::mutex> lock(mu); return messages.size(); }
};

class TestClient {
 public:
  ~TestClient() { Close(); }
  bool Connect(const std::wstring& pipe_name, int timeout_ms = 4000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
      pipe_ = CreateFileW(pipe_name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
      if (pipe_ != INVALID_HANDLE_VALUE) return true;
      const DWORD err = GetLastError();
      if (err == ERROR_PIPE_BUSY) WaitNamedPipeW(pipe_name.c_str(), 100);
      Sleep(10);
    }
    return false;
  }
  bool Send(const Envelope& envelope) {
    std::vector<uint8_t> frame;
    if (EncodeFramed(envelope, frame) != cardkit::proto::FrameError::kOk) return false;
    return SendRaw(frame.data(), static_cast<DWORD>(frame.size()));
  }
  bool SendRaw(const void* data, DWORD length) {
    DWORD written = 0;
    return WriteFile(pipe_, data, length, &written, nullptr) && written == length;
  }
  // 1 = decoded, 0 = pipe closed, -1 = timeout/other, -2 = invalid frame
  int ReadEnvelope(Envelope& out, int timeout_ms = 3000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    std::vector<uint8_t> buffer(static_cast<size_t>(cardkit::proto::kMaxControlMessageBytes) + 4);
    while (std::chrono::steady_clock::now() < deadline) {
      DWORD available = 0;
      if (!PeekNamedPipe(pipe_, nullptr, 0, nullptr, &available, nullptr)) {
        const DWORD err = GetLastError();
        if (err == ERROR_BROKEN_PIPE || err == ERROR_PIPE_NOT_CONNECTED) return 0;
        return -1;
      }
      if (available > 0) {
        DWORD bytes = 0;
        if (!ReadFile(pipe_, buffer.data(), static_cast<DWORD>(buffer.size()), &bytes, nullptr)) return 0;
        const auto status = TryDecodeFramed(std::span<const uint8_t>(buffer.data(), bytes), out);
        return status == cardkit::proto::FrameError::kOk ? 1 : -2;
      }
      Sleep(5);
    }
    return -1;
  }
  bool WaitClosed(int timeout_ms = 3000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
      DWORD available = 0;
      if (!PeekNamedPipe(pipe_, nullptr, 0, nullptr, &available, nullptr)) {
        const DWORD err = GetLastError();
        if (err == ERROR_BROKEN_PIPE || err == ERROR_PIPE_NOT_CONNECTED) return true;
      }
      Sleep(5);
    }
    return false;
  }
  void Close() { if (pipe_ != INVALID_HANDLE_VALUE) { CloseHandle(pipe_); pipe_ = INVALID_HANDLE_VALUE; } }
  HANDLE pipe_ = INVALID_HANDLE_VALUE;
};

static Envelope MakeHello(const std::wstring& token, DWORD pid, DWORD integrity, uint64_t envelope_seq = 1) {
  Envelope env;
  env.set_seq(envelope_seq);
  env.set_protocol_version(1);
  auto* hello = env.mutable_hello();
  hello->add_proto_versions(1);
  hello->set_pid(pid);
  hello->set_integrity_level(integrity);
  hello->add_card_types("com.example.clock");
  hello->add_card_types("com.example.weather");
  const int needed = WideCharToMultiByte(CP_UTF8, 0, token.data(), static_cast<int>(token.size()), nullptr, 0, nullptr, nullptr);
  std::string token_utf8(static_cast<size_t>(needed > 0 ? needed : 0), '\0');
  if (needed > 0) WideCharToMultiByte(CP_UTF8, 0, token.data(), static_cast<int>(token.size()), token_utf8.data(), needed, nullptr, nullptr);
  hello->set_connect_token(token_utf8);
  return env;
}

struct Fixture {
  PipeServer server;
  RecordingHandler handler;
  ProviderConfig cfg;
  bool Start(const wchar_t* tag, const wchar_t* token, uint32_t heartbeat_timeout_ms = 15000) {
    cfg.provider_key = L"test-provider";
    cfg.pipe_name = UniquePipeName(tag);
    cfg.connect_token = token;
    cfg.session_id = "session-test";
    cfg.host_version = "test-host-0.1";
    cfg.dpi = 120;
    cfg.theme.set_dark(true);
    cfg.theme.set_accent_argb(0xFF112233u);
    cfg.heartbeat_timeout_ms = heartbeat_timeout_ms;
    std::wstring error;
    if (!server.RegisterProvider(cfg, &handler, &error)) { std::printf("RegisterProvider failed: %ls\n", error.c_str()); return false; }
    if (!server.Start(&error)) { std::printf("Start failed: %ls\n", error.c_str()); return false; }
    return true;
  }
  bool Handshake(TestClient& client) {
    if (!client.Connect(cfg.pipe_name)) return false;
    if (!client.Send(MakeHello(cfg.connect_token, GetCurrentProcessId(), CurrentIntegrityRid()))) return false;
    Envelope welcome;
    if (client.ReadEnvelope(welcome) != 1) return false;
    if (welcome.body_case() != Envelope::kWelcome) return false;
    return handler.WaitConnected(1);
  }
};

static void TestHandshakeHeartbeatActionAck() {
  Fixture f; CHECK(f.Start(L"hs", L"tok-hs"));
  TestClient client; CHECK(f.Handshake(client));
  Envelope welcome;
  // Welcome was already read in Handshake; send another handshake in a fresh connection? Instead verify recorded OnConnected + send messages.
  // Send Heartbeat (no reply, no Ack) then ActionRequest (Ack with handler code/message).
  { Envelope hb; hb.set_seq(8); hb.set_protocol_version(1); auto* h = hb.mutable_heartbeat(); h->set_seq(1); h->set_sent_time_unix_ms(1766220000000ull); CHECK(client.Send(hb)); }
  { Envelope action; action.set_seq(9); action.set_protocol_version(1); auto* a = action.mutable_action_request(); a->set_instance_id(5); a->set_request_id(77); a->mutable_open_app()->set_target("https://example.com"); CHECK(client.Send(action)); }
  Envelope ack_envelope; CHECK(client.ReadEnvelope(ack_envelope) == 1);
  CHECK(ack_envelope.body_case() == Envelope::kAck);
  CHECK(ack_envelope.protocol_version() == 1);
  CHECK(ack_envelope.seq() >= 2);
  CHECK(ack_envelope.ack().seq() == 9); CHECK(ack_envelope.ack().code() == 42); CHECK(ack_envelope.ack().message() == "test-ack");
  // OnMessage saw the ActionRequest; Heartbeat is not forwarded to the handler.
  CHECK(f.handler.MessageCount() == 1);
  client.Close(); CHECK(f.handler.WaitDisconnected(1));
  f.server.Stop();
}

static void TestWelcomeFields() {
  Fixture f; CHECK(f.Start(L"welcome", L"tok-w"));
  TestClient client; CHECK(client.Connect(f.cfg.pipe_name));
  CHECK(client.Send(MakeHello(f.cfg.connect_token, GetCurrentProcessId(), CurrentIntegrityRid(), 7)));
  Envelope welcome; CHECK(client.ReadEnvelope(welcome) == 1);
  CHECK(welcome.body_case() == Envelope::kWelcome); CHECK(welcome.protocol_version() == 1); CHECK(welcome.seq() == 1);
  CHECK(welcome.welcome().selected() == 1); CHECK(welcome.welcome().supported_range().min_version() == 1); CHECK(welcome.welcome().supported_range().max_version() == 1);
  CHECK(welcome.welcome().session_id() == "session-test"); CHECK(welcome.welcome().host_version() == "test-host-0.1");
  CHECK(welcome.welcome().dpi() == 120); CHECK(welcome.welcome().theme().dark()); CHECK(welcome.welcome().theme().accent_argb() == 0xFF112233u);
  CHECK(f.handler.WaitConnected(1)); client.Close(); f.server.Stop();
}

static void TestBadTokenRejected() {
  Fixture f; CHECK(f.Start(L"badtoken", L"right-token"));
  TestClient client; CHECK(client.Connect(f.cfg.pipe_name));
  CHECK(client.Send(MakeHello(L"wrong-token", GetCurrentProcessId(), CurrentIntegrityRid())));
  Envelope response; CHECK(client.ReadEnvelope(response, 1500) == 0);
  CHECK(f.handler.WaitDisconnected(1)); CHECK(f.handler.connected == 0); CHECK(f.handler.MessageCount() == 0);
  f.server.Stop();
}

static void TestPidMismatchRejected() {
  Fixture f; CHECK(f.Start(L"pidmis", L"tok-pid"));
  TestClient client; CHECK(client.Connect(f.cfg.pipe_name));
  CHECK(client.Send(MakeHello(f.cfg.connect_token, GetCurrentProcessId() + 1, CurrentIntegrityRid())));
  CHECK(client.WaitClosed(2000)); CHECK(f.handler.WaitDisconnected(1)); CHECK(f.handler.connected == 0);
  f.server.Stop();
}

static void TestMissingProtocolVersionAfterHandshakeRejected() {
  Fixture f; CHECK(f.Start(L"protozero", L"tok-p"));
  TestClient client; CHECK(f.Handshake(client));
  Envelope hb; hb.set_seq(2); /* protocol_version deliberately unset = 0 */ hb.mutable_heartbeat()->set_seq(1); CHECK(client.Send(hb));
  CHECK(client.WaitClosed(2000)); CHECK(f.handler.WaitDisconnected(1));
  f.server.Stop();
}

static void TestUnsupportedVersionRejected() {
  Fixture f; CHECK(f.Start(L"badver", L"tok-v"));
  TestClient client; CHECK(client.Connect(f.cfg.pipe_name));
  Envelope hello = MakeHello(f.cfg.connect_token, GetCurrentProcessId(), CurrentIntegrityRid());
  hello.mutable_hello()->clear_proto_versions(); hello.mutable_hello()->add_proto_versions(99); hello.set_protocol_version(99);
  CHECK(client.Send(hello));
  CHECK(client.WaitClosed(2000)); CHECK(f.handler.WaitDisconnected(1)); CHECK(f.handler.connected == 0);
  f.server.Stop();
}

static void TestHeartbeatTimeout() {
  Fixture f; CHECK(f.Start(L"hbtimeout", L"tok-hb", 120));
  TestClient client; CHECK(f.Handshake(client));
  // No heartbeat: server timeout is 120ms; IOCP loop checks every 250ms.
  CHECK(f.handler.WaitDisconnected(1, 4000));
  CHECK(client.WaitClosed(2000));
  f.server.Stop();
}

static void TestOversizedLengthPrefixRejected() {
  Fixture f; CHECK(f.Start(L"oversize", L"tok-big"));
  TestClient client; CHECK(f.Handshake(client));
  const uint32_t too_large = cardkit::proto::kMaxControlMessageBytes + 1;
  uint8_t prefix[4] = { static_cast<uint8_t>(too_large & 0xFF), static_cast<uint8_t>((too_large >> 8) & 0xFF), static_cast<uint8_t>((too_large >> 16) & 0xFF), static_cast<uint8_t>((too_large >> 24) & 0xFF) };
  client.SendRaw(prefix, 4);
  CHECK(f.handler.WaitDisconnected(1, 3000));
  CHECK(client.WaitClosed(2000));
  f.server.Stop();
}


static void TestHelloMissingProtocolVersionRejected() {
  Fixture f; CHECK(f.Start(L"helloprotozero", L"tok-hpz"));
  TestClient client; CHECK(client.Connect(f.cfg.pipe_name));
  Envelope hello = MakeHello(f.cfg.connect_token, GetCurrentProcessId(), CurrentIntegrityRid());
  hello.set_protocol_version(0);  // B5: Hello must explicitly carry its preferred version
  CHECK(client.Send(hello));
  CHECK(client.WaitClosed(2000)); CHECK(f.handler.WaitDisconnected(1)); CHECK(f.handler.connected == 0);
  f.server.Stop();
}

static void TestSendAfterClosingReturnsFalse() {
  Fixture f; CHECK(f.Start(L"sendclosed", L"tok-sc"));
  TestClient client; CHECK(f.Handshake(client));
  Connection* connection = f.handler.last_connection.load(std::memory_order_acquire);
  CHECK(connection != nullptr);
  client.Close();
  CHECK(f.handler.WaitDisconnected(1));
  Envelope heartbeat; heartbeat.set_seq(100); heartbeat.set_protocol_version(1); heartbeat.mutable_heartbeat()->set_seq(5);
  if (connection) CHECK(!connection->Send(heartbeat));
  f.server.Stop();
}

int main() {
  TestWelcomeFields();
  TestHandshakeHeartbeatActionAck();
  TestBadTokenRejected();
  TestPidMismatchRejected();
  TestMissingProtocolVersionAfterHandshakeRejected();
  TestUnsupportedVersionRejected();
  TestHelloMissingProtocolVersionRejected();
  TestSendAfterClosingReturnsFalse();
  TestHeartbeatTimeout();
  TestOversizedLengthPrefixRejected();
  std::printf("ipc tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
