// SPDX-License-Identifier: MIT
#include "codec.h"

#include <limits>
#include <string>

namespace cardkit::proto {

const char* FrameErrorName(FrameError error) noexcept {
  switch (error) {
    case FrameError::kOk: return "ok";
    case FrameError::kInvalidLength: return "invalid-length";
    case FrameError::kTooLarge: return "too-large";
    case FrameError::kIncomplete: return "incomplete";
    case FrameError::kParseError: return "parse-error";
    case FrameError::kSerializeError: return "serialize-error";
  }
  return "unknown";
}

FrameError ValidatePayloadLength(uint32_t length) noexcept {
  if (length == 0) return FrameError::kInvalidLength;
  if (length > kMaxControlMessageBytes) return FrameError::kTooLarge;
  return FrameError::kOk;
}

void AppendLengthPrefix(uint32_t length, std::vector<uint8_t>& out) {
  out.push_back(static_cast<uint8_t>(length & 0xFFu));
  out.push_back(static_cast<uint8_t>((length >> 8) & 0xFFu));
  out.push_back(static_cast<uint8_t>((length >> 16) & 0xFFu));
  out.push_back(static_cast<uint8_t>((length >> 24) & 0xFFu));
}

bool ParseLengthPrefix(std::span<const uint8_t> bytes, uint32_t& length) noexcept {
  if (bytes.size() < 4) return false;
  length = static_cast<uint32_t>(bytes[0]) |
           (static_cast<uint32_t>(bytes[1]) << 8) |
           (static_cast<uint32_t>(bytes[2]) << 16) |
           (static_cast<uint32_t>(bytes[3]) << 24);
  return true;
}

FrameError EncodeFramed(const Envelope& message, std::vector<uint8_t>& out) {
  std::string payload;
  if (!message.SerializeToString(&payload) || payload.empty()) return FrameError::kSerializeError;
  if (payload.size() > std::numeric_limits<uint32_t>::max()) return FrameError::kSerializeError;
  const uint32_t length = static_cast<uint32_t>(payload.size());
  const FrameError lengthError = ValidatePayloadLength(length);
  if (lengthError != FrameError::kOk) return lengthError;

  std::vector<uint8_t> frame;
  frame.reserve(4 + payload.size());
  AppendLengthPrefix(length, frame);
  frame.insert(frame.end(), payload.begin(), payload.end());
  out = std::move(frame);
  return FrameError::kOk;
}

FrameError TryDecodeFramed(std::span<const uint8_t> bytes, Envelope& out, size_t* consumed) {
  if (bytes.size() < 4) return FrameError::kIncomplete;
  uint32_t length = 0;
  ParseLengthPrefix(bytes, length);
  const FrameError lengthError = ValidatePayloadLength(length);
  if (lengthError != FrameError::kOk) return lengthError;
  if (bytes.size() - 4 < length) return FrameError::kIncomplete;
  if (!out.ParseFromArray(bytes.data() + 4, static_cast<int>(length))) return FrameError::kParseError;
  if (consumed != nullptr) *consumed = static_cast<size_t>(4) + length;
  return FrameError::kOk;
}

}  // namespace cardkit::proto
