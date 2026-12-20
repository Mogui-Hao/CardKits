// SPDX-License-Identifier: MIT
// Minimal C++ SDK skeleton (step 5): Provider-side Named Pipe channel.
// Full Provider/Card/Context/Canvas API remains future work; this channel is what the e2e test uses.
#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

#include "codec.h"

namespace cardkit::sdk {

class ProviderChannel {
 public:
  ProviderChannel();
  ~ProviderChannel();
  ProviderChannel(const ProviderChannel&) = delete;
  ProviderChannel& operator=(const ProviderChannel&) = delete;

  // Opens the Provider end of the Host pipe and switches it to message read mode.
  bool Connect(const std::wstring& pipe_name, int timeout_ms = 4000);
  // Sends Hello (pid/integrity from the current process, connect_token from CLI/env/config) and reads Welcome.
  bool Handshake(const std::wstring& connect_token, const std::vector<std::string>& card_types = {}, std::wstring* error = nullptr);
  bool IsConnected() const noexcept { return pipe_ != INVALID_HANDLE_VALUE; }
  bool Send(const cardkit::v1::Envelope& envelope);
  // 1 = decoded, 0 = closed, -1 = timeout/error, -2 = malformed frame.
  int Read(cardkit::v1::Envelope& out, int timeout_ms = 3000);
  void Close();

  const cardkit::v1::Envelope& welcome() const noexcept { return welcome_; }
  uint32_t selected_protocol_version() const noexcept { return selected_version_; }

 private:
  HANDLE pipe_ = INVALID_HANDLE_VALUE;
  cardkit::v1::Envelope welcome_;
  uint32_t selected_version_ = 0;
  uint64_t next_seq_ = 100;
};

}  // namespace cardkit::sdk
