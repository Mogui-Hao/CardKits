// SPDX-License-Identifier: MIT
#include "provider_channel.h"

#include <chrono>
#include <thread>
#include <vector>

namespace cardkit::sdk {
namespace {

DWORD CurrentIntegrityRid() {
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

std::string Utf8(const std::wstring& wide) {
  if (wide.empty()) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
  std::string out(static_cast<size_t>(n > 0 ? n : 0), '\0');
  if (n > 0) WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), n, nullptr, nullptr);
  return out;
}

}  // namespace

ProviderChannel::ProviderChannel() = default;
ProviderChannel::~ProviderChannel() { Close(); }

void ProviderChannel::Close() {
  if (pipe_ != INVALID_HANDLE_VALUE) { CloseHandle(pipe_); pipe_ = INVALID_HANDLE_VALUE; }
}

bool ProviderChannel::Connect(const std::wstring& pipe_name, int timeout_ms) {
  Close();
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (std::chrono::steady_clock::now() < deadline) {
    pipe_ = CreateFileW(pipe_name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (pipe_ != INVALID_HANDLE_VALUE) {
      DWORD mode = PIPE_READMODE_MESSAGE;
      if (!SetNamedPipeHandleState(pipe_, &mode, nullptr, nullptr)) {
        CloseHandle(pipe_);
        pipe_ = INVALID_HANDLE_VALUE;
        continue;
      }
      return true;
    }
    if (GetLastError() == ERROR_PIPE_BUSY) WaitNamedPipeW(pipe_name.c_str(), 100);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return false;
}

bool ProviderChannel::Send(const cardkit::v1::Envelope& envelope) {
  if (pipe_ == INVALID_HANDLE_VALUE) return false;
  std::vector<uint8_t> frame;
  if (cardkit::proto::EncodeFramed(envelope, frame) != cardkit::proto::FrameError::kOk) return false;
  DWORD written = 0;
  return WriteFile(pipe_, frame.data(), static_cast<DWORD>(frame.size()), &written, nullptr) && written == frame.size();
}

int ProviderChannel::Read(cardkit::v1::Envelope& out, int timeout_ms) {
  if (pipe_ == INVALID_HANDLE_VALUE) return 0;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  std::vector<uint8_t> buffer(static_cast<size_t>(cardkit::proto::kMaxControlMessageBytes) + 4);
  while (std::chrono::steady_clock::now() < deadline) {
    DWORD available = 0;
    if (!PeekNamedPipe(pipe_, nullptr, 0, nullptr, &available, nullptr)) {
      const DWORD err = GetLastError();
      return (err == ERROR_BROKEN_PIPE || err == ERROR_PIPE_NOT_CONNECTED) ? 0 : -1;
    }
    if (available > 0) {
      DWORD bytes = 0;
      if (!ReadFile(pipe_, buffer.data(), static_cast<DWORD>(buffer.size()), &bytes, nullptr)) return 0;
      return cardkit::proto::TryDecodeFramed(std::span<const uint8_t>(buffer.data(), bytes), out) == cardkit::proto::FrameError::kOk ? 1 : -2;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return -1;
}

bool ProviderChannel::Handshake(const std::wstring& connect_token, const std::vector<std::string>& card_types, std::wstring* error) {
  if (pipe_ == INVALID_HANDLE_VALUE) { if (error) *error = L"ProviderChannel not connected"; return false; }
  cardkit::v1::Envelope hello;
  hello.set_seq(next_seq_++);
  hello.set_protocol_version(1);
  auto* h = hello.mutable_hello();
  h->add_proto_versions(1);
  h->set_pid(static_cast<uint32_t>(GetCurrentProcessId()));
  h->set_integrity_level(CurrentIntegrityRid());
  for (const auto& type : card_types) h->add_card_types(type);
  h->set_connect_token(Utf8(connect_token));
  if (!Send(hello)) { if (error) *error = L"send Hello failed"; return false; }
  if (Read(welcome_, 3000) != 1 || welcome_.body_case() != cardkit::v1::Envelope::kWelcome) { if (error) *error = L"no valid Welcome"; return false; }
  selected_version_ = welcome_.welcome().selected();
  if (selected_version_ != 1) { if (error) *error = L"unsupported selected protocol version"; return false; }
  return true;
}

}  // namespace cardkit::sdk
