// SPDX-License-Identifier: MIT
// CardKit MVP control-message framing: 4-byte little-endian length prefix + protobuf Envelope.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "cardkit.pb.h"

namespace cardkit::proto {

using cardkit::v1::Envelope;

inline constexpr uint32_t kMaxControlMessageBytes = 1024u * 1024u;  // 1 MiB (inclusive)

enum class FrameError : uint32_t {
  kOk = 0,
  kInvalidLength,  // length prefix == 0 (empty payload is not a valid control message)
  kTooLarge,       // length prefix > kMaxControlMessageBytes
  kIncomplete,     // fewer bytes than the prefix/announced payload
  kParseError,     // protobuf parse failed
  kSerializeError, // protobuf serialize failed or produced 0 bytes
};

const char* FrameErrorName(FrameError error) noexcept;

// Validates a payload length without looking at its bytes.
FrameError ValidatePayloadLength(uint32_t length) noexcept;

// Appends a 4-byte little-endian prefix.
void AppendLengthPrefix(uint32_t length, std::vector<uint8_t>& out);

// Parses a 4-byte little-endian prefix from the first 4 bytes of `bytes`; false if fewer than 4 bytes.
bool ParseLengthPrefix(std::span<const uint8_t> bytes, uint32_t& length) noexcept;

// Serializes `message` and writes prefix + payload to `out`. On failure `out` is unchanged.
FrameError EncodeFramed(const Envelope& message, std::vector<uint8_t>& out);

// Tries to decode one frame from the beginning of `bytes`.
// On kOk: `out` filled and `consumed` (if non-null) set to 4 + payload length.
FrameError TryDecodeFramed(std::span<const uint8_t> bytes, Envelope& out, size_t* consumed = nullptr);

}  // namespace cardkit::proto
