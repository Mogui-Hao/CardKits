// SPDX-License-Identifier: Apache-2.0
#include "frame_transport.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <limits>
#include <new>
#include <utility>

namespace cardkit::frame {
namespace {

constexpr uint64_t Align256(uint64_t value) { return (value + 255u) & ~uint64_t(255u); }

std::wstring LastErrorText(const wchar_t* what) {
  wchar_t buffer[256];
  swprintf_s(buffer, L"%s (GetLastError=%lu)", what, static_cast<unsigned long>(GetLastError()));
  return buffer;
}

void SetError(std::wstring* error, const wchar_t* what) {
  if (error) *error = what;
}

SlotState LoadState(const SlotHeader* header) {
  return static_cast<SlotState>(header->state.load(std::memory_order_acquire));
}

bool ValidHeader(const SlotHeader* header, uint64_t generation, uint32_t width, uint32_t height) {
  return header->magic == kSlotMagic && header->header_version == kSlotHeaderVersion && header->generation == generation &&
         header->width == width && header->height == height;
}

}  // namespace

uint64_t SlotByteSize(uint32_t width, uint32_t height) noexcept {
  if (width == 0 || height == 0) return 0;
  const uint64_t pixels = static_cast<uint64_t>(width) * static_cast<uint64_t>(height);
  if (pixels > (std::numeric_limits<uint64_t>::max() - kSlotHeaderSize) / 4u) return 0;
  const uint64_t raw = kSlotHeaderSize + pixels * 4u;
  if (raw > std::numeric_limits<uint64_t>::max() - 255u) return 0;
  return Align256(raw);
}

struct HostFrameTransport::Impl {
  HANDLE mapping = nullptr;
  void* view = nullptr;
  uint32_t width = 0;
  uint32_t height = 0;
  uint64_t generation = 0;
  uint64_t slot_stride = 0;
  uint64_t mapping_size = 0;

  SlotHeader* Header(uint32_t index) const {
    return reinterpret_cast<SlotHeader*>(static_cast<uint8_t*>(view) + static_cast<uint64_t>(index) * slot_stride);
  }
  uint8_t* PixelBytes(uint32_t index) const {
    return reinterpret_cast<uint8_t*>(Header(index)) + kSlotHeaderSize;
  }
};

HostFrameTransport::HostFrameTransport() : impl_(std::make_unique<Impl>()) {}
HostFrameTransport::~HostFrameTransport() { Close(); }

bool HostFrameTransport::IsOpen() const noexcept { return impl_ && impl_->view != nullptr; }
uint32_t HostFrameTransport::width() const noexcept { return impl_ ? impl_->width : 0; }
uint32_t HostFrameTransport::height() const noexcept { return impl_ ? impl_->height : 0; }
uint64_t HostFrameTransport::generation() const noexcept { return impl_ ? impl_->generation : 0; }
uint64_t HostFrameTransport::slot_stride() const noexcept { return impl_ ? impl_->slot_stride : 0; }
HANDLE HostFrameTransport::mapping_handle() const noexcept { return impl_ ? impl_->mapping : nullptr; }

void HostFrameTransport::Close() {
  if (!impl_) return;
  if (impl_->view) { UnmapViewOfFile(impl_->view); impl_->view = nullptr; }
  if (impl_->mapping) { CloseHandle(impl_->mapping); impl_->mapping = nullptr; }
  impl_->width = 0; impl_->height = 0; impl_->generation = 0; impl_->slot_stride = 0; impl_->mapping_size = 0;
}

bool HostFrameTransport::Create(uint32_t width, uint32_t height, uint64_t generation, std::wstring* error) {
  Close();
  if (generation == 0) { SetError(error, L"generation must be >= 1 (0 = unallocated)"); return false; }
  const uint64_t stride = SlotByteSize(width, height);
  if (stride == 0) { SetError(error, L"invalid frame dimensions"); return false; }
  if (stride > std::numeric_limits<uint64_t>::max() / kSlotCount) { SetError(error, L"mapping size overflow"); return false; }
  if (stride * kSlotCount > static_cast<uint64_t>(std::numeric_limits<SIZE_T>::max())) { SetError(error, L"mapping size exceeds address space"); return false; }
  const uint64_t mapping_size = stride * kSlotCount;
  const HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
      static_cast<DWORD>(mapping_size >> 32), static_cast<DWORD>(mapping_size & 0xFFFFFFFFu), nullptr);
  if (!mapping) { if (error) *error = LastErrorText(L"CreateFileMappingW failed"); return false; }
  void* view = MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, static_cast<SIZE_T>(mapping_size));
  if (!view) { if (error) *error = LastErrorText(L"MapViewOfFile(host) failed"); CloseHandle(mapping); return false; }
  std::memset(view, 0, static_cast<size_t>(mapping_size));
  impl_->mapping = mapping;
  impl_->view = view;
  impl_->width = width;
  impl_->height = height;
  impl_->generation = generation;
  impl_->slot_stride = stride;
  impl_->mapping_size = mapping_size;
  for (uint32_t i = 0; i < kSlotCount; ++i) {
    SlotHeader* header = new (impl_->Header(i)) SlotHeader();
    header->magic = kSlotMagic;
    header->header_version = kSlotHeaderVersion;
    header->state.store(static_cast<uint32_t>(SlotState::kFree), std::memory_order_relaxed);
    header->seq = 0;
    header->width = width;
    header->height = height;
    header->dirty_rects_count = 0;
    header->generation = generation;
  }
  return true;
}

bool HostFrameTransport::DuplicateTo(HANDLE target_process, HANDLE* out_handle, std::wstring* error) const {
  if (out_handle) *out_handle = nullptr;
  if (!IsOpen() || mapping_handle() == nullptr) { SetError(error, L"mapping not created"); return false; }
  if (!out_handle || !target_process) { SetError(error, L"invalid DuplicateTo arguments"); return false; }
  HANDLE duplicated = nullptr;
  if (!DuplicateHandle(GetCurrentProcess(), mapping_handle(), target_process, &duplicated, FILE_MAP_ALL_ACCESS, FALSE, 0)) {
    if (error) *error = LastErrorText(L"DuplicateHandle(mapping) failed");
    return false;
  }
  *out_handle = duplicated;
  return true;
}

std::optional<ConsumedFrame> HostFrameTransport::AcquireLatest() {
  Impl& s = *impl_;
  if (!s.view) return std::nullopt;
  // Single consumer + Provider never writes a READY slot => CAS failure is theoretically impossible; still bound retries.
  for (int attempt = 0; attempt < 16; ++attempt) {
    int best = -1;
    uint64_t best_seq = 0;
    for (uint32_t i = 0; i < kSlotCount; ++i) {
      SlotHeader* header = s.Header(i);
      if (!ValidHeader(header, s.generation, s.width, s.height)) continue;
      if (LoadState(header) == SlotState::kReady) {
        const uint64_t seq = header->seq;
        if (best < 0 || seq > best_seq) { best = static_cast<int>(i); best_seq = seq; }
      }
    }
    if (best < 0) return std::nullopt;

    // Any other READY slot is older than the selected one: skip it in one CAS READY -> FREE (no FrameAck).
    for (uint32_t i = 0; i < kSlotCount; ++i) {
      if (static_cast<int>(i) == best) continue;
      SlotHeader* header = s.Header(i);
      if (!ValidHeader(header, s.generation, s.width, s.height)) continue;
      uint32_t expected = static_cast<uint32_t>(SlotState::kReady);
      header->state.compare_exchange_strong(expected, static_cast<uint32_t>(SlotState::kFree), std::memory_order_acq_rel, std::memory_order_acquire);
    }

    SlotHeader* selected = s.Header(static_cast<uint32_t>(best));
    uint32_t expected = static_cast<uint32_t>(SlotState::kReady);
    if (!selected->state.compare_exchange_strong(expected, static_cast<uint32_t>(SlotState::kConsuming), std::memory_order_acq_rel, std::memory_order_acquire)) {
      continue;  // state changed while selecting; re-scan
    }
    ConsumedFrame frame;
    frame.slot_index = static_cast<uint32_t>(best);
    frame.seq = selected->seq;
    frame.width = selected->width;
    frame.height = selected->height;
    frame.dirty_rects_count = std::min<uint32_t>(selected->dirty_rects_count, kMaxDirtyRects);
    for (uint32_t i = 0; i < frame.dirty_rects_count; ++i) frame.dirty_rects[i] = selected->dirty_rects[i];
    frame.row_pitch = static_cast<size_t>(selected->width) * 4u;
    frame.pixels = s.PixelBytes(static_cast<uint32_t>(best));
    return frame;
  }
  return std::nullopt;
}

bool HostFrameTransport::Release(uint32_t slot_index, uint64_t seq, std::wstring* error) {
  Impl& s = *impl_;
  if (!s.view || slot_index >= kSlotCount) { SetError(error, L"invalid slot index or mapping not created"); return false; }
  SlotHeader* header = s.Header(slot_index);
  if (!ValidHeader(header, s.generation, s.width, s.height)) { SetError(error, L"slot header magic/version/generation/width/height mismatch"); return false; }
  if (LoadState(header) != SlotState::kConsuming) { SetError(error, L"slot is not CONSUMING"); return false; }
  if (header->seq != seq) { SetError(error, L"slot seq mismatch"); return false; }
  header->state.store(static_cast<uint32_t>(SlotState::kFree), std::memory_order_release);
  return true;
}

struct ProviderFrameTransport::Impl {
  void* view = nullptr;
  uint32_t width = 0;
  uint32_t height = 0;
  uint64_t generation = 0;
  uint64_t slot_stride = 0;
  bool pending = false;
  uint64_t pending_seq = 0;
  std::vector<uint8_t> pending_pixels;
  std::vector<RectI32> pending_rects;
  uint64_t last_published_seq = 0;
  uint32_t last_published_slot = 0;

  SlotHeader* Header(uint32_t index) const {
    return reinterpret_cast<SlotHeader*>(static_cast<uint8_t*>(view) + static_cast<uint64_t>(index) * slot_stride);
  }
  uint8_t* PixelBytes(uint32_t index) const {
    return reinterpret_cast<uint8_t*>(Header(index)) + kSlotHeaderSize;
  }
  void ClearPending() { pending = false; pending_seq = 0; pending_pixels.clear(); pending_rects.clear(); }
  void Publish(uint32_t index, uint64_t seq, const uint8_t* bgra, uint32_t row_pitch, const std::vector<RectI32>& rects) {
    SlotHeader* header = Header(index);
    header->seq = seq;
    // width/height/generation are written once by Host Create and validated at Open; Provider must not rewrite them.
    header->dirty_rects_count = static_cast<uint32_t>(rects.size());
    for (uint32_t i = 0; i < kMaxDirtyRects; ++i) header->dirty_rects[i] = i < rects.size() ? rects[i] : RectI32{};
    uint8_t* dst = PixelBytes(index);
    const size_t dst_pitch = static_cast<size_t>(width) * 4u;
    for (uint32_t y = 0; y < height; ++y) std::memcpy(dst + static_cast<size_t>(y) * dst_pitch, bgra + static_cast<size_t>(y) * row_pitch, dst_pitch);
    header->state.store(static_cast<uint32_t>(SlotState::kReady), std::memory_order_release);
    last_published_seq = seq;
    last_published_slot = index;
  }
  void CopyPending(uint64_t seq, const uint8_t* bgra, uint32_t row_pitch, const std::vector<RectI32>& rects) {
    pending = true; pending_seq = seq; pending_rects = rects;
    pending_pixels.resize(static_cast<size_t>(width) * height * 4u);
    const size_t dst_pitch = static_cast<size_t>(width) * 4u;
    for (uint32_t y = 0; y < height; ++y) std::memcpy(pending_pixels.data() + static_cast<size_t>(y) * dst_pitch, bgra + static_cast<size_t>(y) * row_pitch, dst_pitch);
  }
};

ProviderFrameTransport::ProviderFrameTransport() : impl_(std::make_unique<Impl>()) {}
ProviderFrameTransport::~ProviderFrameTransport() { Close(); }

bool ProviderFrameTransport::IsOpen() const noexcept { return impl_ && impl_->view != nullptr; }
uint32_t ProviderFrameTransport::width() const noexcept { return impl_ ? impl_->width : 0; }
uint32_t ProviderFrameTransport::height() const noexcept { return impl_ ? impl_->height : 0; }
uint64_t ProviderFrameTransport::generation() const noexcept { return impl_ ? impl_->generation : 0; }
bool ProviderFrameTransport::has_pending() const noexcept { return impl_ && impl_->pending; }
uint64_t ProviderFrameTransport::last_published_seq() const noexcept { return impl_ ? impl_->last_published_seq : 0; }
uint32_t ProviderFrameTransport::last_published_slot() const noexcept { return impl_ ? impl_->last_published_slot : 0; }

void ProviderFrameTransport::Close() {
  if (!impl_) return;
  if (impl_->view) { UnmapViewOfFile(impl_->view); impl_->view = nullptr; }
  impl_->width = 0; impl_->height = 0; impl_->generation = 0; impl_->slot_stride = 0; impl_->ClearPending(); impl_->last_published_seq = 0;
}

bool ProviderFrameTransport::Open(HANDLE mapping_handle, std::wstring* error) {
  Close();
  if (!mapping_handle || mapping_handle == INVALID_HANDLE_VALUE) { SetError(error, L"invalid mapping handle"); return false; }
  void* view = MapViewOfFile(mapping_handle, FILE_MAP_ALL_ACCESS, 0, 0, 0);
  if (!view) { if (error) *error = LastErrorText(L"MapViewOfFile(provider) failed"); CloseHandle(mapping_handle); return false; }
  CloseHandle(mapping_handle);  // MapViewOfFile keeps the section alive; the duplicated handle is no longer needed.
  auto* first = reinterpret_cast<SlotHeader*>(view);
  if (first->magic != kSlotMagic || first->header_version != kSlotHeaderVersion || first->generation == 0 || first->width == 0 || first->height == 0) {
    UnmapViewOfFile(view); SetError(error, L"invalid slot header (magic/version/generation/size)"); return false;
  }
  const uint64_t stride = SlotByteSize(first->width, first->height);
  if (stride == 0) { UnmapViewOfFile(view); SetError(error, L"invalid slot dimensions"); return false; }
  MEMORY_BASIC_INFORMATION region{};
  if (VirtualQuery(view, &region, sizeof(region)) == 0 || region.RegionSize < stride * kSlotCount) {
    UnmapViewOfFile(view); SetError(error, L"mapping view is smaller than two slots"); return false;
  }
  for (uint32_t i = 0; i < kSlotCount; ++i) {
    auto* header = reinterpret_cast<SlotHeader*>(static_cast<uint8_t*>(view) + static_cast<uint64_t>(i) * stride);
    if (!ValidHeader(header, first->generation, first->width, first->height)) {
      UnmapViewOfFile(view); SetError(error, L"slot header mismatch"); return false;
    }
  }
  impl_->view = view;
  impl_->width = first->width;
  impl_->height = first->height;
  impl_->generation = first->generation;
  impl_->slot_stride = stride;
  return true;
}

SlotState ProviderFrameTransport::SlotStateAt(uint32_t slot_index) const noexcept {
  if (!impl_ || !impl_->view || slot_index >= kSlotCount) return SlotState::kFree;
  return static_cast<SlotState>(impl_->Header(slot_index)->state.load(std::memory_order_acquire));
}

CommitStatus ProviderFrameTransport::Commit(uint64_t seq, const uint8_t* bgra, uint32_t row_pitch,
                                            const RectI32* dirty_rects, uint32_t dirty_rects_count) {
  Impl& s = *impl_;
  if (!s.view || seq == 0 || bgra == nullptr || static_cast<uint64_t>(row_pitch) < static_cast<uint64_t>(s.width) * 4u) return CommitStatus::kError;

  std::vector<RectI32> normalized;
  if (dirty_rects != nullptr && dirty_rects_count > 0 && dirty_rects_count <= kMaxDirtyRects) {
    normalized.reserve(dirty_rects_count);
    for (uint32_t i = 0; i < dirty_rects_count; ++i) {
      const RectI32 r = dirty_rects[i];
      const int64_t x1 = std::max<int64_t>(0, r.x);
      const int64_t y1 = std::max<int64_t>(0, r.y);
      const int64_t x2 = std::min<int64_t>(s.width, static_cast<int64_t>(r.x) + r.w);
      const int64_t y2 = std::min<int64_t>(s.height, static_cast<int64_t>(r.y) + r.h);
      if (r.w <= 0 || r.h <= 0 || x2 <= x1 || y2 <= y1) continue;
      normalized.push_back(RectI32{static_cast<int32_t>(x1), static_cast<int32_t>(y1), static_cast<int32_t>(x2 - x1), static_cast<int32_t>(y2 - y1)});
    }
  }
  // More than kMaxDirtyRects, or every rect invalid/clipped away: fall back to full frame (count=0).
  if (dirty_rects == nullptr || dirty_rects_count == 0 || dirty_rects_count > kMaxDirtyRects || normalized.empty()) normalized.clear();

  for (uint32_t i = 0; i < kSlotCount; ++i) {
    SlotHeader* header = s.Header(i);
    uint32_t expected = static_cast<uint32_t>(SlotState::kFree);
    if (header->state.compare_exchange_strong(expected, static_cast<uint32_t>(SlotState::kWriting), std::memory_order_acq_rel, std::memory_order_acquire)) {
      s.Publish(i, seq, bgra, row_pitch, normalized);
      s.ClearPending();  // this new frame supersedes any older pending frame
      return CommitStatus::kPublished;
    }
  }
  // Both slots are in use: keep only the newest pending frame (latest-wins, never block).
  s.CopyPending(seq, bgra, row_pitch, normalized);
  return CommitStatus::kPending;
}

bool ProviderFrameTransport::FlushPending() {
  Impl& s = *impl_;
  if (!s.view) return false;
  if (!s.pending) return true;
  for (uint32_t i = 0; i < kSlotCount; ++i) {
    SlotHeader* header = s.Header(i);
    uint32_t expected = static_cast<uint32_t>(SlotState::kFree);
    if (header->state.compare_exchange_strong(expected, static_cast<uint32_t>(SlotState::kWriting), std::memory_order_acq_rel, std::memory_order_acquire)) {
      const uint64_t seq = s.pending_seq;
      s.Publish(i, seq, s.pending_pixels.data(), s.width * 4u, s.pending_rects);
      s.ClearPending();
      return true;
    }
  }
  return false;
}

}  // namespace cardkit::frame
