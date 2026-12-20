// SPDX-License-Identifier: Apache-2.0
#include "ipc_server.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <limits>

#include <sddl.h>

using cardkit::v1::Ack;
using cardkit::v1::Envelope;
using cardkit::v1::FrameUpdate;
using cardkit::v1::Heartbeat;
using cardkit::v1::Hello;
using cardkit::v1::Welcome;

namespace cardkit::host::ipc {
namespace {

std::string Utf8FromWide(const std::wstring& wide) {
  if (wide.empty()) return {};
  const int needed = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
  if (needed <= 0) return {};
  std::string out(static_cast<size_t>(needed), '\0');
  WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), needed, nullptr, nullptr);
  return out;
}

struct ClientIdentity {
  DWORD pid = 0;
  bool is_appcontainer = false;
  std::wstring appcontainer_sid;
  DWORD integrity_rid = 0;
};

// Identity comes from the kernel (pipe client pid + token), never from Hello fields.
bool QueryClientIdentity(HANDLE pipe, ClientIdentity& out, std::wstring* error) {
  ULONG pid = 0;
  if (!GetNamedPipeClientProcessId(pipe, &pid)) { if (error) *error = L"GetNamedPipeClientProcessId failed"; return false; }
  out.pid = pid;
  HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!process) { if (error) *error = L"OpenProcess(client) failed"; return false; }
  HANDLE token = nullptr;
  const BOOL opened = OpenProcessToken(process, TOKEN_QUERY, &token);
  CloseHandle(process);
  if (!opened) { if (error) *error = L"OpenProcessToken(client) failed"; return false; }

  DWORD returned = 0;
  DWORD is_ac = 0;
  GetTokenInformation(token, TokenIsAppContainer, &is_ac, sizeof(is_ac), &returned);
  out.is_appcontainer = (is_ac != 0);

  DWORD size = 0;
  GetTokenInformation(token, TokenAppContainerSid, nullptr, 0, &size);
  if (size > 0) {
    std::vector<BYTE> buffer(size);
    if (GetTokenInformation(token, TokenAppContainerSid, buffer.data(), size, &returned)) {
      auto* info = reinterpret_cast<TOKEN_APPCONTAINER_INFORMATION*>(buffer.data());
      LPWSTR sid_text = nullptr;
      if (info->TokenAppContainer && ConvertSidToStringSidW(info->TokenAppContainer, &sid_text)) {
        out.appcontainer_sid = sid_text;
        LocalFree(sid_text);
      }
    }
  }

  size = 0;
  GetTokenInformation(token, TokenIntegrityLevel, nullptr, 0, &size);
  if (size > 0) {
    std::vector<BYTE> buffer(size);
    if (GetTokenInformation(token, TokenIntegrityLevel, buffer.data(), size, &returned)) {
      auto* label = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(buffer.data());
      if (label->Label.Sid) {
        const UCHAR count = *GetSidSubAuthorityCount(label->Label.Sid);
        if (count > 0) out.integrity_rid = *GetSidSubAuthority(label->Label.Sid, count - 1);
      }
    }
  }
  CloseHandle(token);
  return true;
}

bool IsProviderToHostAllowed(const Envelope& envelope) {
  switch (envelope.body_case()) {
    case Envelope::kFrameUpdate:
    case Envelope::kActionRequest:
    case Envelope::kHeartbeat:
    case Envelope::kAck:
      return true;
    default:
      return false;
  }
}

}  // namespace

std::wstring MakePipeName(const std::wstring& session_id, uint32_t host_pid, uint64_t conn_id) {
  return L"\\\\.\\pipe\\cardkit." + session_id + L"." + std::to_wstring(host_pid) + L"." + std::to_wstring(conn_id);
}

Connection::Connection(ProviderConfig config) : config_(std::move(config)) {}
Connection::~Connection() {
  if (pipe_ != INVALID_HANDLE_VALUE) { CloseHandle(pipe_); pipe_ = INVALID_HANDLE_VALUE; }
}

void Connection::BeginRead() {
  if (closing_.load(std::memory_order_acquire) || pipe_ == INVALID_HANDLE_VALUE) return;
  std::memset(&read_ov_, 0, sizeof(read_ov_));
  DWORD bytes = 0;
  const BOOL ok = ReadFile(pipe_, read_buffer_.data(), static_cast<DWORD>(read_buffer_.size()), &bytes, &read_ov_);
  if (!ok) {
    const DWORD err = GetLastError();
    if (err != ERROR_IO_PENDING) {
      if (owner_) owner_->CloseConnection(this, L"ReadFile failed");
    }
  }
}

bool Connection::Send(const Envelope& envelope) {
  std::vector<uint8_t> frame;
  if (cardkit::proto::EncodeFramed(envelope, frame) != cardkit::proto::FrameError::kOk) return false;
  std::lock_guard<std::mutex> lock(write_mu_);
  if (closing_.load(std::memory_order_acquire) || pipe_ == INVALID_HANDLE_VALUE) return false;
  write_queue_.push_back(std::move(frame));
  if (!write_pending_) StartNextWriteLocked();
  return true;
}

void Connection::StartNextWriteLocked() {
  if (closing_.load(std::memory_order_acquire) || pipe_ == INVALID_HANDLE_VALUE) return;
  if (write_queue_.empty()) { write_pending_ = false; return; }
  std::memset(&write_ov_, 0, sizeof(write_ov_));
  write_pending_ = true;
  auto& frame = write_queue_.front();
  DWORD bytes = 0;
  const BOOL ok = WriteFile(pipe_, frame.data(), static_cast<DWORD>(frame.size()), &bytes, &write_ov_);
  if (!ok) {
    const DWORD err = GetLastError();
    if (err != ERROR_IO_PENDING) {
      // Do NOT close the handle or set closing_ here (we hold write_mu_). Let the IOCP worker
      // run CloseConnection -> OnDisconnected, even if there is no pending read completion.
      write_pending_ = false;
      write_queue_.clear();
      {
        std::lock_guard<std::mutex> reason_lock(reason_mu_);
        pending_reason_ = L"write failed";
      }
      if (owner_ && owner_->iocp_ != INVALID_HANDLE_VALUE) {
        PostQueuedCompletionStatus(owner_->iocp_, 0, reinterpret_cast<ULONG_PTR>(this), nullptr);
      }
    }
  }
}

void Connection::Disconnect(const wchar_t* reason) {
  if (closing_.exchange(true, std::memory_order_acq_rel)) return;
  {
    std::lock_guard<std::mutex> lock(write_mu_);
    if (pipe_ != INVALID_HANDLE_VALUE) { CloseHandle(pipe_); pipe_ = INVALID_HANDLE_VALUE; }
    write_queue_.clear();
    write_pending_ = false;
  }
  {
    std::lock_guard<std::mutex> reason_lock(reason_mu_);
    pending_reason_ = reason ? reason : L"disconnected";
  }
  if (owner_ && owner_->iocp_ != INVALID_HANDLE_VALUE) {
    PostQueuedCompletionStatus(owner_->iocp_, 0, reinterpret_cast<ULONG_PTR>(this), nullptr);
  }
}

PipeServer::PipeServer() { iocp_ = CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1); }

PipeServer::~PipeServer() {
  Stop();
  for (auto& connection : connections_) {
    if (connection->pipe_ != INVALID_HANDLE_VALUE) { CloseHandle(connection->pipe_); connection->pipe_ = INVALID_HANDLE_VALUE; }
  }
  connections_.clear();
  if (iocp_ != INVALID_HANDLE_VALUE) { CloseHandle(iocp_); iocp_ = INVALID_HANDLE_VALUE; }
}

bool PipeServer::Start(std::wstring* error) {
  if (iocp_ == INVALID_HANDLE_VALUE) { if (error) *error = L"CreateIoCompletionPort failed"; return false; }
  if (running_.exchange(true)) return true;
  worker_ = std::thread([this] { WorkerLoop(); });
  return true;
}

void PipeServer::Stop() {
  if (!running_.exchange(false)) return;
  if (iocp_ != INVALID_HANDLE_VALUE) PostQueuedCompletionStatus(iocp_, 0, kStopKey, nullptr);
  if (worker_.joinable()) worker_.join();
}

bool PipeServer::RegisterProvider(ProviderConfig config, IpcEventHandler* handler, std::wstring* error) {
  if (iocp_ == INVALID_HANDLE_VALUE) { if (error) *error = L"IOCP not initialized"; return false; }
  if (config.pipe_name.empty()) { if (error) *error = L"pipe_name is empty"; return false; }
  PSECURITY_DESCRIPTOR sddl_descriptor = nullptr;
  SECURITY_ATTRIBUTES security_attributes{sizeof(SECURITY_ATTRIBUTES), nullptr, FALSE};
  SECURITY_ATTRIBUTES* security_attributes_ptr = nullptr;
  if (!config.pipe_sddl.empty()) {
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(config.pipe_sddl.c_str(), SDDL_REVISION_1, &sddl_descriptor, nullptr)) {
      if (error) *error = L"ConvertStringSecurityDescriptorToSecurityDescriptorW(pipe_sddl) failed";
      return false;
    }
    security_attributes.lpSecurityDescriptor = sddl_descriptor;
    security_attributes_ptr = &security_attributes;
  }
  HANDLE pipe = CreateNamedPipeW(
      config.pipe_name.c_str(),
      PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
      PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
      1, cardkit::proto::kMaxControlMessageBytes + 4, cardkit::proto::kMaxControlMessageBytes + 4, 0, security_attributes_ptr);
  if (sddl_descriptor) LocalFree(sddl_descriptor);
  if (pipe == INVALID_HANDLE_VALUE) { if (error) *error = L"CreateNamedPipeW failed"; return false; }

  std::unique_ptr<Connection> connection(new Connection(std::move(config)));
  connection->handler_ = handler;
  connection->owner_ = this;
  connection->pipe_ = pipe;
  connection->read_buffer_.resize(static_cast<size_t>(cardkit::proto::kMaxControlMessageBytes) + 4);

  if (CreateIoCompletionPort(pipe, iocp_, reinterpret_cast<ULONG_PTR>(connection.get()), 0) == nullptr) {
    if (error) *error = L"CreateIoCompletionPort(pipe) failed";
    return false;
  }
  Connection* raw = connection.get();
  {
    std::lock_guard<std::mutex> lock(connections_mu_);
    connections_.push_back(std::move(connection));
  }
  const BOOL ok = ConnectNamedPipe(pipe, &raw->connect_ov_);
  const DWORD err = GetLastError();
  if (!ok && err != ERROR_IO_PENDING && err != ERROR_PIPE_CONNECTED) {
    if (error) *error = L"ConnectNamedPipe failed";
    return false;
  }
  if (!ok && err == ERROR_PIPE_CONNECTED) {
    PostQueuedCompletionStatus(iocp_, 0, reinterpret_cast<ULONG_PTR>(raw), &raw->connect_ov_);
  }
  return true;
}

void PipeServer::WorkerLoop() {
  while (running_.load(std::memory_order_acquire)) {
    DWORD bytes = 0;
    ULONG_PTR key = 0;
    OVERLAPPED* overlapped = nullptr;
    const BOOL ok = GetQueuedCompletionStatus(iocp_, &bytes, &key, &overlapped, 250);
    if (key == kStopKey && overlapped == nullptr) break;
    if (!ok && overlapped == nullptr) {
      const DWORD err = GetLastError();
      if (err == WAIT_TIMEOUT) CheckHeartbeats();
      continue;
    }
    auto* connection = reinterpret_cast<Connection*>(key);
    if (connection == nullptr) continue;
    if (overlapped == nullptr) {
      std::wstring reason;
      { std::lock_guard<std::mutex> lock(connection->reason_mu_); reason = connection->pending_reason_; }
      CloseConnection(connection, reason.empty() ? L"disconnected" : reason.c_str());
      CheckHeartbeats();
      continue;
    }
    HandleIoCompletion(connection, bytes, overlapped, ok != FALSE, ok ? 0u : GetLastError());
    CheckHeartbeats();
  }
}

void PipeServer::HandleIoCompletion(Connection* connection, DWORD bytes, OVERLAPPED* overlapped, bool succeeded, DWORD error) {
  if (overlapped == &connection->connect_ov_) {
    if (succeeded || error == ERROR_PIPE_CONNECTED) {
      connection->stage_ = Connection::Stage::kHandshaking;
      connection->last_activity_ = std::chrono::steady_clock::now();
      connection->BeginRead();
    } else {
      CloseConnection(connection, L"ConnectNamedPipe completion failed");
    }
    return;
  }
  if (overlapped == &connection->read_ov_) {
    if (connection->closing_.load(std::memory_order_acquire)) { CloseConnection(connection, L"closed"); return; }
    if (succeeded && bytes > 0) {
      connection->recv_accum_.insert(connection->recv_accum_.end(), connection->read_buffer_.begin(), connection->read_buffer_.begin() + bytes);
      while (true) {
        Envelope envelope;
        size_t consumed = 0;
        const auto status = cardkit::proto::TryDecodeFramed(std::span<const uint8_t>(connection->recv_accum_.data(), connection->recv_accum_.size()), envelope, &consumed);
        if (status == cardkit::proto::FrameError::kIncomplete) break;
        if (status != cardkit::proto::FrameError::kOk) { CloseConnection(connection, L"invalid control frame"); break; }
        connection->recv_accum_.erase(connection->recv_accum_.begin(), connection->recv_accum_.begin() + static_cast<std::ptrdiff_t>(consumed));
        HandleEnvelope(connection, envelope);
        if (connection->closing_.load(std::memory_order_acquire)) break;
      }
      if (!connection->closing_.load(std::memory_order_acquire)) connection->BeginRead();
    } else if (succeeded) {
      CloseConnection(connection, L"peer closed pipe");
    } else if (error == ERROR_MORE_DATA) {
      CloseConnection(connection, L"control message exceeds receive buffer");
    } else {
      CloseConnection(connection, L"read failed");
    }
    return;
  }
  if (overlapped == &connection->write_ov_) {
    if (succeeded && bytes > 0) {
      std::lock_guard<std::mutex> lock(connection->write_mu_);
      if (!connection->write_queue_.empty()) connection->write_queue_.pop_front();
      connection->write_pending_ = false;
      connection->StartNextWriteLocked();
    } else {
      CloseConnection(connection, L"write failed");
    }
    return;
  }
  CloseConnection(connection, L"unknown IOCP completion");
}

void PipeServer::HandleEnvelope(Connection* connection, const Envelope& envelope) {
  if (!connection->handshake_done_) {
    if (envelope.body_case() != Envelope::kHello) { CloseConnection(connection, L"expected Hello before other messages"); return; }
    HandleHello(connection, envelope);
    return;
  }
  if (envelope.protocol_version() != connection->selected_version_) { CloseConnection(connection, L"protocol_version mismatch after handshake"); return; }
  if (!IsProviderToHostAllowed(envelope)) { CloseConnection(connection, L"message type not allowed from Provider"); return; }

  switch (envelope.body_case()) {
    case Envelope::kHeartbeat:
      // Liveness is tracked from Heartbeat receive time only (B6); no Ack. Heartbeat.seq is independent of Envelope.seq.
      connection->last_activity_ = std::chrono::steady_clock::now();
      break;
    case Envelope::kAck:
    case Envelope::kFrameUpdate: {
      MessageAck ignored;
      if (connection->handler_) connection->handler_->OnMessage(*connection, envelope, &ignored);
      break;
    }
    case Envelope::kActionRequest: {
      MessageAck ack;
      if (connection->handler_) connection->handler_->OnMessage(*connection, envelope, &ack);
      if (!connection->closing_.load(std::memory_order_acquire)) {
        Envelope response;
        response.set_seq(connection->AllocateSeq());
        response.set_protocol_version(connection->selected_version_);
        auto* ack_message = response.mutable_ack();
        ack_message->set_seq(envelope.seq());
        ack_message->set_code(ack.code);
        ack_message->set_message(ack.message);
        connection->Send(response);
      }
      break;
    }
    default:
      CloseConnection(connection, L"unexpected message");
      break;
  }
}

void PipeServer::HandleHello(Connection* connection, const Envelope& envelope) {
  const Hello& hello = envelope.hello();
  bool common_version = false;
  for (const uint32_t version : hello.proto_versions()) {
    if (version == kSupportedProtocolVersion) common_version = true;
  }
  if (!common_version) { CloseConnection(connection, L"no common protocol version"); return; }
  if (envelope.protocol_version() == 0) { CloseConnection(connection, L"Hello missing Envelope.protocol_version"); return; }
  bool preferred_listed = false;
  for (const uint32_t version : hello.proto_versions()) {
    if (version == envelope.protocol_version()) preferred_listed = true;
  }
  if (!preferred_listed) { CloseConnection(connection, L"Hello preferred version not in proto_versions"); return; }
  if (Utf8FromWide(connection->config_.connect_token) != hello.connect_token()) { CloseConnection(connection, L"connect_token mismatch"); return; }

  ClientIdentity identity;
  std::wstring identity_error;
  if (!QueryClientIdentity(connection->pipe_, identity, &identity_error)) { CloseConnection(connection, L"cannot query pipe client identity"); return; }
  if (hello.pid() != identity.pid) { CloseConnection(connection, L"Hello.pid does not match kernel pipe client pid"); return; }
  if (hello.integrity_level() != identity.integrity_rid) { CloseConnection(connection, L"Hello.integrity_level mismatch"); return; }
  if (connection->config_.require_appcontainer && !identity.is_appcontainer) { CloseConnection(connection, L"client is not an AppContainer process"); return; }
  if (!connection->config_.expected_appcontainer_sid.empty() && connection->config_.expected_appcontainer_sid != identity.appcontainer_sid) { CloseConnection(connection, L"AppContainer SID mismatch"); return; }

  connection->selected_version_ = kSupportedProtocolVersion;
  connection->handshake_done_ = true;
  connection->stage_ = Connection::Stage::kReady;
  connection->last_activity_ = std::chrono::steady_clock::now();

  Envelope welcome;
  welcome.set_seq(connection->AllocateSeq());
  welcome.set_protocol_version(connection->selected_version_);
  auto* message = welcome.mutable_welcome();
  message->set_selected(connection->selected_version_);
  message->mutable_supported_range()->set_min_version(kSupportedProtocolVersion);
  message->mutable_supported_range()->set_max_version(kSupportedProtocolVersion);
  message->set_session_id(connection->config_.session_id);
  message->set_host_version(connection->config_.host_version);
  *message->mutable_theme() = connection->config_.theme;
  message->set_dpi(connection->config_.dpi);
  connection->Send(welcome);
  if (connection->handler_) connection->handler_->OnConnected(*connection);
}

void PipeServer::CheckHeartbeats() {
  std::vector<Connection*> snapshot;
  { std::lock_guard<std::mutex> lock(connections_mu_); for (auto& c : connections_) snapshot.push_back(c.get()); }
  const auto now = std::chrono::steady_clock::now();
  for (Connection* connection : snapshot) {
    if (!connection->handshake_done_ || connection->closing_.load(std::memory_order_acquire)) continue;
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - connection->last_activity_).count();
    if (elapsed > static_cast<long long>(connection->config_.heartbeat_timeout_ms)) {
      CloseConnection(connection, L"heartbeat timeout");
    }
  }
}

void PipeServer::CloseConnection(Connection* connection, const wchar_t* reason) {
  const bool was_closing = connection->closing_.exchange(true, std::memory_order_acq_rel);
  if (!was_closing) {
    std::lock_guard<std::mutex> lock(connection->write_mu_);
    if (connection->pipe_ != INVALID_HANDLE_VALUE) { CloseHandle(connection->pipe_); connection->pipe_ = INVALID_HANDLE_VALUE; }
    connection->write_queue_.clear();
    connection->write_pending_ = false;
  }
  if (!connection->disconnect_notified_) {
    connection->disconnect_notified_ = true;
    OutputDebugStringW((std::wstring(L"CardKit IPC disconnect: ") + (reason ? reason : L"") + L"\n").c_str());
    if (connection->handler_) connection->handler_->OnDisconnected(*connection, reason);
  }
}

}  // namespace cardkit::host::ipc
