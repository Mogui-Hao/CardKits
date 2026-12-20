// SPDX-License-Identifier: Apache-2.0
// Host IPC: per-Provider Named Pipe server with a single IOCP worker thread.
#pragma once

#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "codec.h"

namespace cardkit::host::ipc {

using cardkit::v1::Envelope;
using cardkit::v1::Theme;

inline constexpr uint32_t kSupportedProtocolVersion = 1;

// \\.\pipe\cardkit.{sessionId}.{hostPid}.{connId}  (framework 04 §1)
std::wstring MakePipeName(const std::wstring& session_id, uint32_t host_pid, uint64_t conn_id);

struct ProviderConfig {
  std::wstring provider_key;                 // diagnostic label (e.g. L"weather")
  std::wstring pipe_name;                    // full pipe path; use MakePipeName()
  std::wstring connect_token;                // one-time token passed on the Provider command line
  std::wstring pipe_sddl;                    // optional SDDL security descriptor for CreateNamedPipeW; empty = default
  std::string session_id;                    // Welcome.session_id
  std::string host_version = "0.1.0";       // Welcome.host_version
  uint32_t dpi = 96;
  Theme theme;                               // Welcome.theme
  std::wstring expected_appcontainer_sid;    // e.g. L"S-1-15-2-..."; empty = not enforced
  bool require_appcontainer = false;
  uint32_t heartbeat_timeout_ms = 15000;     // framework: 3 x 5s
};

struct MessageAck {
  int32_t code = 0;        // 0=OK; 1 Unknown; 2 InvalidArgument; 3 PermissionDenied; 4 NotFound; 5 Busy
  std::string message;
};

class PipeServer;
class Connection;

class IpcEventHandler {
 public:
  virtual ~IpcEventHandler() = default;
  // Called after Welcome has been queued for a successfully handshaken Provider.
  virtual void OnConnected(Connection& connection) {}
  // Called for valid Provider->Host messages after handshake (not Hello/Heartbeat).
  // For ActionRequest the returned MessageAck is sent back as Ack(seq=Envelope.seq).
  virtual void OnMessage(Connection& connection, const Envelope& envelope, MessageAck* ack) = 0;
  virtual void OnDisconnected(Connection& connection, const wchar_t* reason) {}
};

class Connection {
 public:
  Connection(const Connection&) = delete;
  Connection& operator=(const Connection&) = delete;
  ~Connection();

  const ProviderConfig& config() const { return config_; }
  bool IsHandshaken() const { return handshake_done_; }
  bool IsClosing() const { return closing_.load(std::memory_order_acquire); }
  uint32_t selected_protocol_version() const { return selected_version_; }
  // Monotonic outgoing control-message sequence for this connection (starts at 1).
  uint64_t AllocateSeq() { return next_host_seq_.fetch_add(1, std::memory_order_relaxed); }
  // Thread-safe; queues a framed Envelope. Caller must set Envelope.seq/protocol_version.
  bool Send(const Envelope& envelope);
  // Closes the pipe; safe to call from any thread. OnDisconnected is invoked once on the IOCP worker.
  void Disconnect(const wchar_t* reason);

 private:
  friend class PipeServer;
  explicit Connection(ProviderConfig config);

  enum class Stage { kConnecting, kHandshaking, kReady, kClosed };

  void BeginRead();
  void StartNextWriteLocked();
  void CloseFromWorker(const wchar_t* reason);

  ProviderConfig config_;
  IpcEventHandler* handler_ = nullptr;
  PipeServer* owner_ = nullptr;

  HANDLE pipe_ = INVALID_HANDLE_VALUE;
  OVERLAPPED connect_ov_{};
  OVERLAPPED read_ov_{};
  OVERLAPPED write_ov_{};
  std::vector<uint8_t> read_buffer_;
  std::vector<uint8_t> recv_accum_;
  std::deque<std::vector<uint8_t>> write_queue_;
  bool write_pending_ = false;
  std::wstring pending_reason_;
  std::mutex reason_mu_;
  std::mutex write_mu_;
  std::atomic<bool> closing_{false};
  bool disconnect_notified_ = false;
  Stage stage_ = Stage::kConnecting;
  bool handshake_done_ = false;
  uint32_t selected_version_ = 0;
  std::atomic<uint64_t> next_host_seq_{1};
  std::chrono::steady_clock::time_point last_activity_{};
};

class PipeServer {
 public:
  PipeServer();
  ~PipeServer();
  PipeServer(const PipeServer&) = delete;
  PipeServer& operator=(const PipeServer&) = delete;

  // Creates a listening pipe instance for one Provider and posts ConnectNamedPipe.
  // Call before Start() (or while running; the connection vector is protected by a mutex).
  bool RegisterProvider(ProviderConfig config, IpcEventHandler* handler, std::wstring* error = nullptr);
  bool Start(std::wstring* error = nullptr);
  void Stop();

 private:
  friend class Connection;
  static constexpr ULONG_PTR kStopKey = 1;
  static constexpr ULONG_PTR kConnectKey = 2;

  void WorkerLoop();
  void HandleIoCompletion(Connection* connection, DWORD bytes, OVERLAPPED* overlapped, bool succeeded, DWORD error);
  void HandleConnected(Connection* connection);
  void HandleReadComplete(Connection* connection, DWORD bytes);
  void HandleWriteComplete(Connection* connection, DWORD bytes);
  void HandleEnvelope(Connection* connection, const Envelope& envelope);
  void HandleHello(Connection* connection, const Envelope& envelope);
  void CheckHeartbeats();
  void CloseConnection(Connection* connection, const wchar_t* reason);

  HANDLE iocp_ = INVALID_HANDLE_VALUE;
  std::thread worker_;
  std::atomic<bool> running_{false};
  std::mutex connections_mu_;
  std::vector<std::unique_ptr<Connection>> connections_;
};

}  // namespace cardkit::host::ipc
