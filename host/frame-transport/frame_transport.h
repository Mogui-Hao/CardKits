// SPDX-License-Identifier: Apache-2.0
// Shared-memory frame transport (MVP): Host creates a mapping with two 512-byte-header slots;
// the Provider receives a duplicated handle and publishes frames via FREE -> WRITING -> READY.
// Host consumes the latest READY per cycle (READY -> CONSUMING -> FREE); older READY slots are skipped READY -> FREE.
#pragma once

#include <windows.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace cardkit::frame {

constexpr uint32_t kSlotMagic = 0x434B5348u;  // 'CKSH'
constexpr uint32_t kSlotHeaderVersion = 1u;
constexpr uint32_t kMaxDirtyRects = 16u;
constexpr uint32_t kSlotHeaderSize = 512u;
constexpr uint32_t kSlotCount = 2u;

enum class SlotState : uint32_t {
  kFree = 0,
  kWriting = 1,
  kReady = 2,
  kConsuming = 3,
};

struct RectI32 {
  int32_t x = 0;
  int32_t y = 0;
  int32_t w = 0;
  int32_t h = 0;
};

// Fixed 512-byte slot header; pixel data (premultiplied BGRA) immediately follows at offset 512.
struct SlotHeader {
  uint32_t magic = kSlotMagic;
  uint32_t header_version = kSlotHeaderVersion;
  std::atomic<uint32_t> state{static_cast<uint32_t>(SlotState::kFree)};
  uint32_t reserved0 = 0;
  uint64_t seq = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t dirty_rects_count = 0;
  uint32_t reserved1 = 0;
  RectI32 dirty_rects[kMaxDirtyRects]{};
  uint64_t generation = 0;
  uint8_t reserved[512 - 304];
};

static_assert(std::atomic<uint32_t>::is_always_lock_free, "slot state atomic must be lock-free");
static_assert(kSlotHeaderSize == 512, "slot header size constant");
static_assert(sizeof(SlotHeader) == kSlotHeaderSize, "SlotHeader must be 512 bytes");
static_assert(offsetof(SlotHeader, generation) == 296, "generation offset is part of the binary layout");

// align_256(kSlotHeaderSize + 4*w*h); returns 0 on invalid/overflow.
uint64_t SlotByteSize(uint32_t width, uint32_t height) noexcept;

struct ConsumedFrame {
  uint32_t slot_index = 0;
  uint64_t seq = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t dirty_rects_count = 0;
  RectI32 dirty_rects[kMaxDirtyRects]{};
  const uint8_t* pixels = nullptr;
  size_t row_pitch = 0;
};

class HostFrameTransport {
 public:
  HostFrameTransport();
  ~HostFrameTransport();
  HostFrameTransport(const HostFrameTransport&) = delete;
  HostFrameTransport& operator=(const HostFrameTransport&) = delete;

  // Creates one unnamed pagefile-backed mapping: 2 slots of SlotByteSize(width,height). generation starts at >=1.
  bool Create(uint32_t width, uint32_t height, uint64_t generation, std::wstring* error = nullptr);
  void Close();
  bool IsOpen() const noexcept;

  // Duplicates the mapping handle into target_process (e.g. the suspended Provider).
  bool DuplicateTo(HANDLE target_process, HANDLE* out_handle, std::wstring* error = nullptr) const;

  // Picks the highest-seq READY slot (if any), CAS READY->CONSUMING; older READY slots are skipped READY->FREE.
  // Not thread-safe: single Host consumer, call from one thread.
  std::optional<ConsumedFrame> AcquireLatest();
  // CONSUMING -> FREE for the consumed (slot_index, seq); caller sends FrameAck only after this succeeds.
  bool Release(uint32_t slot_index, uint64_t seq, std::wstring* error = nullptr);

  uint32_t width() const noexcept;
  uint32_t height() const noexcept;
  uint64_t generation() const noexcept;
  uint64_t slot_stride() const noexcept;
  static constexpr uint32_t header_size() noexcept { return kSlotHeaderSize; }
  static constexpr uint32_t slot_count() noexcept { return kSlotCount; }
  HANDLE mapping_handle() const noexcept;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

enum class CommitStatus { kPublished, kPending, kError };

// Not thread-safe: Commit / FlushPending / Close must be called from the same thread (the Provider render thread).
class ProviderFrameTransport {
 public:
  ProviderFrameTransport();
  ~ProviderFrameTransport();
  ProviderFrameTransport(const ProviderFrameTransport&) = delete;
  ProviderFrameTransport& operator=(const ProviderFrameTransport&) = delete;

  // Takes ownership of the duplicated mapping handle, maps it and validates slot headers. Closes the handle.
  bool Open(HANDLE mapping_handle, std::wstring* error = nullptr);
  void Close();
  bool IsOpen() const noexcept;

  // Latest-wins commit: publish into a FREE slot; if neither slot is FREE, keep only the newest pending frame.
  // dirty_rects_count == 0 means full frame; > kMaxDirtyRects is normalized to 0. Row pitch is in bytes.
  CommitStatus Commit(uint64_t seq, const uint8_t* bgra, uint32_t row_pitch,
                      const RectI32* dirty_rects = nullptr, uint32_t dirty_rects_count = 0);
  // Try to publish the pending frame into a FREE slot (call on FrameAck or on a periodic check).
  // Returns true if a pending frame was published (or there is no pending frame).
  // Returns false => both slots are currently unavailable (READY/WRITING/CONSUMING); pending stays intact and
  // the caller should retry later (e.g. after the next FrameAck or on a timer). This is NOT an error.
  bool FlushPending();
  bool has_pending() const noexcept;
  uint64_t last_published_seq() const noexcept;
  // Slot index written by the most recent successful Publish (Commit or FlushPending).
  uint32_t last_published_slot() const noexcept;

  uint32_t width() const noexcept;
  uint32_t height() const noexcept;
  uint64_t generation() const noexcept;
  // Diagnostic only; not for production decisions (state can change concurrently).
  SlotState SlotStateAt(uint32_t slot_index) const noexcept;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace cardkit::frame
