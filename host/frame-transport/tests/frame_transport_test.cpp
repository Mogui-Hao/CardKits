// SPDX-License-Identifier: Apache-2.0
#include "frame_transport.h"

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <vector>

using cardkit::frame::CommitStatus;
using cardkit::frame::HostFrameTransport;
using cardkit::frame::ProviderFrameTransport;
using cardkit::frame::RectI32;
using cardkit::frame::SlotByteSize;
using cardkit::frame::SlotState;

static int g_failures = 0;
static int g_checks = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static std::vector<uint8_t> Solid(uint32_t width, uint32_t height, uint8_t r, uint8_t g, uint8_t b) {
  std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4);
  for (size_t i = 0; i < pixels.size(); i += 4) {
    pixels[i + 0] = b; pixels[i + 1] = g; pixels[i + 2] = r; pixels[i + 3] = 255;
  }
  return pixels;
}

static bool PixelIs(const cardkit::frame::ConsumedFrame& frame, uint32_t x, uint32_t y, int r, int g, int b) {
  const uint8_t* p = frame.pixels + static_cast<size_t>(y) * frame.row_pitch + static_cast<size_t>(x) * 4;
  return p[0] == b && p[1] == g && p[2] == r && p[3] == 255;
}

int main() {
  HostFrameTransport host;
  ProviderFrameTransport provider;
  std::wstring error;
  const uint32_t width = 64;
  const uint32_t height = 48;
  CHECK(SlotByteSize(width, height) == 12800);  // 512 + 64*48*4 = 12800, already 256-aligned
  CHECK(SlotByteSize(0, 48) == 0);
  CHECK(host.Create(width, height, 1, &error));
  CHECK(host.IsOpen());
  CHECK(host.generation() == 1);
  CHECK(host.width() == width && host.height() == height);
  CHECK(host.slot_stride() == 12800);
  CHECK(host.slot_count() == 2 && host.header_size() == 512);

  HANDLE duplicated = nullptr;
  CHECK(host.DuplicateTo(GetCurrentProcess(), &duplicated, &error));
  CHECK(duplicated != nullptr);
  CHECK(provider.Open(duplicated, &error));  // takes ownership and closes the duplicated handle
  CHECK(provider.IsOpen());
  CHECK(provider.width() == width && provider.height() == height && provider.generation() == 1);
  CHECK(provider.SlotStateAt(0) == SlotState::kFree && provider.SlotStateAt(1) == SlotState::kFree);

  // seq 1: published directly to a FREE slot, host consumes it and releases it.
  auto red = Solid(width, height, 204, 51, 51);
  CHECK(provider.Commit(1, red.data(), width * 4) == CommitStatus::kPublished);
  { auto frame = host.AcquireLatest(); CHECK(frame.has_value()); if (frame) {
      CHECK(frame->seq == 1); CHECK(frame->width == width && frame->height == height); CHECK(frame->row_pitch == width * 4);
      CHECK(PixelIs(*frame, 0, 0, 204, 51, 51)); CHECK(PixelIs(*frame, 63, 47, 204, 51, 51));
      CHECK(provider.SlotStateAt(frame->slot_index) == SlotState::kConsuming);
      const uint32_t slot = frame->slot_index;
      CHECK(!host.Release(slot, 2, &error));  // wrong seq while CONSUMING
      CHECK(host.Release(slot, 1, &error));
      CHECK(provider.SlotStateAt(slot) == SlotState::kFree);
      CHECK(!host.Release(slot, 1, &error));  // already FREE
  } }
  CHECK(!host.AcquireLatest().has_value());

  // Latest-wins: two READY slots (seq 2, seq 3); host picks 3 and marks 2 SUPERSEDED->FREE without Ack.
  auto green = Solid(width, height, 20, 180, 60);
  auto blue = Solid(width, height, 30, 100, 220);
  CHECK(provider.Commit(2, green.data(), width * 4) == CommitStatus::kPublished);
  CHECK(provider.Commit(3, blue.data(), width * 4) == CommitStatus::kPublished);
  { auto frame = host.AcquireLatest(); CHECK(frame.has_value()); if (frame) {
      CHECK(frame->seq == 3); CHECK(PixelIs(*frame, 32, 24, 30, 100, 220));
      CHECK(provider.SlotStateAt(0) == SlotState::kFree);  // older READY returned as SUPERSEDED -> FREE
      CHECK(provider.SlotStateAt(1) == SlotState::kConsuming);
      CHECK(host.Release(frame->slot_index, frame->seq, &error));
  } }
  CHECK(provider.SlotStateAt(0) == SlotState::kFree && provider.SlotStateAt(1) == SlotState::kFree);

  // Pending: fill both slots (seq 4, 5); seq 6 cannot publish -> latest pending; host releases -> FlushPending.
  auto yellow = Solid(width, height, 230, 210, 40);
  CHECK(provider.Commit(4, red.data(), width * 4) == CommitStatus::kPublished);
  CHECK(provider.Commit(5, green.data(), width * 4) == CommitStatus::kPublished);
  CHECK(provider.Commit(6, yellow.data(), width * 4) == CommitStatus::kPending);
  CHECK(provider.has_pending()); CHECK(provider.last_published_seq() == 5);
  { auto frame = host.AcquireLatest(); CHECK(frame.has_value()); if (frame) {
      CHECK(frame->seq == 5); CHECK(PixelIs(*frame, 10, 10, 20, 180, 60));
      CHECK(host.Release(frame->slot_index, frame->seq, &error));
  } }
  CHECK(provider.has_pending());
  CHECK(provider.FlushPending());
  CHECK(!provider.has_pending()); CHECK(provider.last_published_seq() == 6);
  { auto frame = host.AcquireLatest(); CHECK(frame.has_value()); if (frame) {
      CHECK(frame->seq == 6); CHECK(PixelIs(*frame, 5, 5, 230, 210, 40));
      CHECK(host.Release(frame->slot_index, frame->seq, &error));
  } }

  // Dirty rect normalization: clip to card bounds, drop invalid rects, >16 rects => full frame.
  const RectI32 rects[] = { {2, 3, 10, 8}, {-5, -5, 10, 10}, {0, 0, -1, 5} };
  CHECK(provider.Commit(7, blue.data(), width * 4, rects, 3) == CommitStatus::kPublished);
  { auto frame = host.AcquireLatest(); CHECK(frame.has_value()); if (frame) {
      CHECK(frame->seq == 7); CHECK(frame->dirty_rects_count == 2);
      CHECK(frame->dirty_rects[0].x == 2 && frame->dirty_rects[0].y == 3 && frame->dirty_rects[0].w == 10 && frame->dirty_rects[0].h == 8);
      CHECK(frame->dirty_rects[1].x == 0 && frame->dirty_rects[1].y == 0 && frame->dirty_rects[1].w == 5 && frame->dirty_rects[1].h == 5);
      CHECK(host.Release(frame->slot_index, frame->seq, &error));
  } }
  std::vector<RectI32> too_many(17, RectI32{1, 1, 2, 2});
  CHECK(provider.Commit(8, red.data(), width * 4, too_many.data(), 17) == CommitStatus::kPublished);
  { auto frame = host.AcquireLatest(); CHECK(frame.has_value()); if (frame) {
      CHECK(frame->seq == 8); CHECK(frame->dirty_rects_count == 0);  // full-frame fallback
      CHECK(host.Release(frame->slot_index, frame->seq, &error));
  } }
  CHECK(provider.Commit(9, green.data(), width * 4) == CommitStatus::kPublished);
  { auto frame = host.AcquireLatest(); CHECK(frame.has_value()); if (frame) {
      CHECK(frame->seq == 9 && frame->dirty_rects_count == 0);
      CHECK(host.Release(frame->slot_index, frame->seq, &error));
  } }

  // After a newer Commit publishes, any older pending frame is discarded (latest-wins).
  CHECK(provider.Commit(10, blue.data(), width * 4) == CommitStatus::kPublished);
  CHECK(provider.Commit(11, red.data(), width * 4) == CommitStatus::kPublished);
  CHECK(provider.Commit(12, green.data(), width * 4) == CommitStatus::kPending);
  CHECK(provider.has_pending());
  // Host consumes seq 11 (frees one slot), then provider publishes newer seq 13 directly -> pending(12) dropped.
  { auto frame = host.AcquireLatest(); CHECK(frame.has_value()); if (frame) { CHECK(frame->seq == 11); CHECK(host.Release(frame->slot_index, frame->seq, &error)); } }
  CHECK(provider.has_pending());  // pending(12) survives until a FREE slot is available
  // The freed slot lets the newer Commit(13) publish directly; it clears older pending(12).
  CHECK(provider.Commit(13, yellow.data(), width * 4) == CommitStatus::kPublished);
  CHECK(!provider.has_pending());
  { auto frame = host.AcquireLatest(); CHECK(frame.has_value()); if (frame) { CHECK(frame->seq == 13); CHECK(PixelIs(*frame, 1, 1, 230, 210, 40)); CHECK(host.Release(frame->slot_index, frame->seq, &error)); } }

  provider.Close();
  host.Close();
  CHECK(!host.IsOpen() && !provider.IsOpen());
  std::printf("frame transport tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
