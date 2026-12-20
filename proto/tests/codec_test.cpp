// SPDX-License-Identifier: MIT
#include "codec.h"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using cardkit::v1::Envelope;
namespace cp = cardkit::proto;

static int g_failures = 0;
static int g_checks = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static bool RoundTrip(const Envelope& env, const char* name) {
  std::vector<uint8_t> framed;
  const cp::FrameError enc = cp::EncodeFramed(env, framed);
  if (enc != cp::FrameError::kOk) { ++g_failures; std::printf("FAIL %s: EncodeFramed=%s\n", name, cp::FrameErrorName(enc)); return false; }
  Envelope out; size_t consumed = 0;
  const cp::FrameError dec = cp::TryDecodeFramed(std::span<const uint8_t>(framed.data(), framed.size()), out, &consumed);
  if (dec != cp::FrameError::kOk) { ++g_failures; std::printf("FAIL %s: TryDecodeFramed=%s\n", name, cp::FrameErrorName(dec)); return false; }
  ++g_checks;
  if (consumed != framed.size() || out.SerializeAsString() != env.SerializeAsString()) {
    ++g_failures; std::printf("FAIL %s: round-trip mismatch (consumed=%zu size=%zu)\n", name, consumed, framed.size()); return false;
  }
  return true;
}

static Envelope EnvWith(cardkit::v1::Theme* = nullptr) { return Envelope{}; }

static void TestRoundTrips() {
  { Envelope e; e.set_seq(1); e.set_protocol_version(1); auto* m = e.mutable_hello(); m->add_proto_versions(1); m->add_proto_versions(2); m->set_pid(1234); m->set_integrity_level(4096); m->add_card_types("com.example.clock"); m->add_card_types("com.example.weather"); m->add_capabilities("pointer"); m->set_connect_token("one-time-token"); RoundTrip(e, "Hello"); }
  { Envelope e; e.set_seq(2); e.set_protocol_version(1); auto* m = e.mutable_welcome(); m->set_selected(1); m->mutable_supported_range()->set_min_version(1); m->mutable_supported_range()->set_max_version(1); m->set_session_id("session-1"); m->set_host_version("0.1.0"); m->mutable_theme()->set_dark(true); m->mutable_theme()->set_accent_argb(0xFF112233u); m->mutable_theme()->set_high_contrast(false); m->set_dpi(144); RoundTrip(e, "Welcome"); }
  { Envelope e; auto* m = e.mutable_create_instance(); m->set_instance_id(0x1122334455667788ull); m->set_card_type("com.example.weather"); m->mutable_size_class()->set_w(2); m->mutable_size_class()->set_h(2); m->mutable_theme()->set_dark(false); m->set_init_kv_json("{\"city\":\"Shanghai\"}"); RoundTrip(e, "CreateInstance"); }
  { Envelope e; e.mutable_destroy_instance()->set_instance_id(42); RoundTrip(e, "DestroyInstance"); }
  { Envelope e; auto* m = e.mutable_request_update(); m->set_instance_id(42); m->set_reason(cardkit::v1::UPDATE_REASON_TICK); RoundTrip(e, "RequestUpdate"); }
  { Envelope e; auto* m = e.mutable_resize(); m->set_instance_id(42); m->mutable_size_class()->set_w(4); m->mutable_size_class()->set_h(4); m->mutable_pixel_size()->set_w(512); m->mutable_pixel_size()->set_h(512); m->set_dpi(96); RoundTrip(e, "Resize"); }
  { Envelope e; auto* m = e.mutable_visible(); m->set_instance_id(42); m->set_visible(true); m->set_obscured_ratio(0.25f); RoundTrip(e, "Visible"); }
  { Envelope e; auto* m = e.mutable_event(); m->set_instance_id(42); m->set_type(cardkit::v1::EVENT_TYPE_HOVER_MOVE); m->set_hit_id(7); m->set_local_x(120); m->set_local_y(80); m->set_modifiers(0x0004u); RoundTrip(e, "Event"); }
  { Envelope e; auto* m = e.mutable_state_changed(); m->set_instance_id(42); m->set_kv_json("{\"city\":\"Beijing\"}"); RoundTrip(e, "StateChanged"); }
  { Envelope e; auto* m = e.mutable_surface_allocated(); m->set_instance_id(42); m->set_generation(3); m->set_handle(0x123456789abcdef0ull); m->set_slot_count(2); m->set_slot_stride(262912); m->set_header_size(512); m->set_width(256); m->set_height(256); RoundTrip(e, "SurfaceAllocated"); }
  { Envelope e; auto* m = e.mutable_surface_released(); m->set_instance_id(42); m->set_generation(3); RoundTrip(e, "SurfaceReleased"); }
  { Envelope e; auto* m = e.mutable_frame_ack(); m->set_instance_id(42); m->set_seq(17); RoundTrip(e, "FrameAck"); }
  { Envelope e; auto* m = e.mutable_frame_update(); m->set_instance_id(42); m->set_seq(17); m->set_slot_index(1); m->set_generation(3); auto* r = m->add_dirty_rects(); r->set_x(10); r->set_y(20); r->set_w(100); r->set_h(40); auto* h = m->add_hits(); h->set_id(9); h->mutable_rect()->set_x(1); h->mutable_rect()->set_y(2); h->mutable_rect()->set_w(30); h->mutable_rect()->set_h(20); h->set_kind(cardkit::v1::HIT_KIND_TAP); h->set_pass_through(false); h->set_cursor(cardkit::v1::CURSOR_HAND); RoundTrip(e, "FrameUpdate"); }
  { Envelope e; auto* a = e.mutable_action_request(); a->set_instance_id(42); a->set_request_id(99); a->mutable_open_app()->set_target("https://example.com"); RoundTrip(e, "ActionRequest.open_app"); }
  { Envelope e; auto* a = e.mutable_action_request(); a->set_instance_id(42); a->set_request_id(100); a->mutable_set_kv()->set_key("city"); a->mutable_set_kv()->set_value_json("\"Shanghai\""); RoundTrip(e, "ActionRequest.set_kv"); }
  { Envelope e; auto* a = e.mutable_action_request(); a->set_instance_id(42); a->set_request_id(101); a->mutable_request_resize()->mutable_size_class()->set_w(4); a->mutable_request_resize()->mutable_size_class()->set_h(2); RoundTrip(e, "ActionRequest.request_resize"); }
  { Envelope e; auto* a = e.mutable_action_request(); a->set_instance_id(42); a->set_request_id(102); auto* om = a->mutable_open_menu(); auto* it = om->add_items(); it->set_id("refresh"); it->set_label("Refresh"); it->set_enabled(true); om->set_preferred_x(200); om->set_preferred_y(120); RoundTrip(e, "ActionRequest.open_menu"); }
  { Envelope e; auto* a = e.mutable_action_request(); a->set_instance_id(42); a->set_request_id(103); a->mutable_close_menu(); RoundTrip(e, "ActionRequest.close_menu"); }
  { Envelope e; auto* a = e.mutable_action_request(); a->set_instance_id(42); a->set_request_id(104); a->mutable_log()->set_level(cardkit::v1::LOG_LEVEL_INFO); a->mutable_log()->set_message("hello"); RoundTrip(e, "ActionRequest.log"); }
  { Envelope e; auto* m = e.mutable_heartbeat(); m->set_seq(3); m->set_sent_time_unix_ms(1766220000000ull); RoundTrip(e, "Heartbeat"); }
  { Envelope e; auto* m = e.mutable_ack(); m->set_seq(3); m->set_code(0); m->set_message("ok"); RoundTrip(e, "Ack"); }
}

static void TestEnumsAndOneofs() {
  const auto eventTypes = {cardkit::v1::EVENT_TYPE_UNKNOWN, cardkit::v1::EVENT_TYPE_TAP, cardkit::v1::EVENT_TYPE_PRESS, cardkit::v1::EVENT_TYPE_RELEASE, cardkit::v1::EVENT_TYPE_HOVER_ENTER, cardkit::v1::EVENT_TYPE_HOVER_LEAVE, cardkit::v1::EVENT_TYPE_HOVER_MOVE};
  for (auto t : eventTypes) { Envelope e; e.mutable_event()->set_type(t); RoundTrip(e, "EventType-any"); }
  const auto hitKinds = {cardkit::v1::HIT_KIND_UNKNOWN, cardkit::v1::HIT_KIND_TAP, cardkit::v1::HIT_KIND_PRESS, cardkit::v1::HIT_KIND_DRAG, cardkit::v1::HIT_KIND_HOVER};
  const auto cursors = {cardkit::v1::CURSOR_UNKNOWN, cardkit::v1::CURSOR_DEFAULT, cardkit::v1::CURSOR_HAND, cardkit::v1::CURSOR_TEXT, cardkit::v1::CURSOR_WAIT, cardkit::v1::CURSOR_CROSS, cardkit::v1::CURSOR_PROHIBIT, cardkit::v1::CURSOR_RESIZE_NS, cardkit::v1::CURSOR_RESIZE_EW};
  for (auto k : hitKinds) for (auto c : cursors) { Envelope e; auto* h = e.mutable_frame_update()->add_hits(); h->set_kind(k); h->set_cursor(c); RoundTrip(e, "HitKind/Cursor-any"); }
  const auto reasons = {cardkit::v1::UPDATE_REASON_UNKNOWN, cardkit::v1::UPDATE_REASON_TICK, cardkit::v1::UPDATE_REASON_USER, cardkit::v1::UPDATE_REASON_VISIBLE};
  for (auto r : reasons) { Envelope e; e.mutable_request_update()->set_reason(r); RoundTrip(e, "UpdateReason-any"); }

  // proto3 defaults and presence semantics.
  cardkit::v1::CreateInstance ci;
  CHECK(ci.instance_id() == 0); CHECK(ci.card_type().empty()); CHECK(!ci.has_size_class()); CHECK(!ci.has_theme()); CHECK(ci.init_kv_json().empty());
  cardkit::v1::ActionRequest ar; CHECK(ar.action_case() == cardkit::v1::ActionRequest::ACTION_NOT_SET); CHECK(!ar.has_open_app());
  ar.mutable_open_app(); CHECK(ar.action_case() == cardkit::v1::ActionRequest::kOpenApp); CHECK(ar.has_open_app()); CHECK(!ar.has_set_kv());
  ar.mutable_set_kv(); CHECK(ar.action_case() == cardkit::v1::ActionRequest::kSetKv); CHECK(!ar.has_open_app());
  cardkit::v1::Event ev; CHECK(ev.type() == cardkit::v1::EVENT_TYPE_UNKNOWN); CHECK(ev.instance_id() == 0); CHECK(ev.local_x() == 0);
  Envelope empty; CHECK(empty.body_case() == Envelope::BODY_NOT_SET); CHECK(!empty.has_hello());
  empty.mutable_hello(); CHECK(empty.body_case() == Envelope::kHello); empty.mutable_ack(); CHECK(empty.body_case() == Envelope::kAck); CHECK(!empty.has_hello());
}

static std::vector<uint8_t> FramePayload(const std::string& payload) {
  std::vector<uint8_t> f; cp::AppendLengthPrefix(static_cast<uint32_t>(payload.size()), f); f.insert(f.end(), payload.begin(), payload.end()); return f;
}

static void TestUnknownFieldsAndBoundaries() {
  // Unknown field (field 500, varint 1) must be ignored while known fields still decode.
  Envelope src; auto* ci = src.mutable_create_instance(); ci->set_instance_id(77); ci->set_card_type("com.example.clock");
  std::string payload = src.SerializeAsString();
  payload.push_back(static_cast<char>(0xA0)); payload.push_back(static_cast<char>(0x1F)); payload.push_back(static_cast<char>(0x01));
  std::vector<uint8_t> frame = FramePayload(payload);
  Envelope decoded; size_t consumed = 0;
  CHECK(cp::TryDecodeFramed(std::span<const uint8_t>(frame.data(), frame.size()), decoded, &consumed) == cp::FrameError::kOk);
  CHECK(decoded.has_create_instance()); CHECK(decoded.create_instance().instance_id() == 77); CHECK(consumed == frame.size());

  // Length prefix helpers.
  std::vector<uint8_t> prefix; cp::AppendLengthPrefix(0x01020304u, prefix);
  CHECK(prefix.size() == 4 && prefix[0] == 0x04 && prefix[1] == 0x03 && prefix[2] == 0x02 && prefix[3] == 0x01);
  uint32_t parsed = 0; CHECK(cp::ParseLengthPrefix(std::span<const uint8_t>(prefix.data(), prefix.size()), parsed) && parsed == 0x01020304u);
  CHECK(!cp::ParseLengthPrefix(std::span<const uint8_t>(prefix.data(), 3), parsed));

  // Payload length boundaries: 0 rejected, exactly 1 MiB accepted by the size check, >1 MiB rejected.
  CHECK(cp::ValidatePayloadLength(0) == cp::FrameError::kInvalidLength);
  CHECK(cp::ValidatePayloadLength(cp::kMaxControlMessageBytes) == cp::FrameError::kOk);
  CHECK(cp::ValidatePayloadLength(cp::kMaxControlMessageBytes + 1) == cp::FrameError::kTooLarge);

  // Empty Envelope serializes to zero bytes -> not a valid framed message.
  Envelope empty; std::vector<uint8_t> out{0xAA}; CHECK(cp::EncodeFramed(empty, out) == cp::FrameError::kSerializeError); CHECK(out.size() == 1 && out[0] == 0xAA);

  // Zero length prefix.
  std::vector<uint8_t> zero = {0, 0, 0, 0}; Envelope d; CHECK(cp::TryDecodeFramed(std::span<const uint8_t>(zero.data(), zero.size()), d) == cp::FrameError::kInvalidLength);
  // Too large prefix (even with no payload following).
  std::vector<uint8_t> tooBig; cp::AppendLengthPrefix(cp::kMaxControlMessageBytes + 1, tooBig); CHECK(cp::TryDecodeFramed(std::span<const uint8_t>(tooBig.data(), tooBig.size()), d) == cp::FrameError::kTooLarge);
  // Incomplete header and incomplete payload.
  std::vector<uint8_t> partialHeader = {1, 0}; CHECK(cp::TryDecodeFramed(std::span<const uint8_t>(partialHeader.data(), partialHeader.size()), d) == cp::FrameError::kIncomplete);
  std::vector<uint8_t> partialPayload = {16, 0, 0, 0, 1, 2, 3}; CHECK(cp::TryDecodeFramed(std::span<const uint8_t>(partialPayload.data(), partialPayload.size()), d) == cp::FrameError::kIncomplete);
  // Exactly 1 MiB payload passes the size gate (zeros are not a valid protobuf message, so parse fails, not kTooLarge).
  std::vector<uint8_t> maxFrame(4 + cp::kMaxControlMessageBytes, 0); maxFrame[0] = 0x00; maxFrame[1] = 0x00; maxFrame[2] = 0x10; maxFrame[3] = 0x00;
  const cp::FrameError maxStatus = cp::TryDecodeFramed(std::span<const uint8_t>(maxFrame.data(), maxFrame.size()), d);
  CHECK(maxStatus != cp::FrameError::kTooLarge); CHECK(maxStatus != cp::FrameError::kInvalidLength);
  // Malformed protobuf.
  std::vector<uint8_t> bad = {4, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF}; CHECK(cp::TryDecodeFramed(std::span<const uint8_t>(bad.data(), bad.size()), d) == cp::FrameError::kParseError);
  // Trailing bytes after one frame are not consumed (IOCP buffer can contain multiple frames).
  std::vector<uint8_t> multi = frame; multi.push_back(0x55); size_t consumed2 = 0; Envelope d2; CHECK(cp::TryDecodeFramed(std::span<const uint8_t>(multi.data(), multi.size()), d2, &consumed2) == cp::FrameError::kOk); CHECK(consumed2 == frame.size());
}

int main() {
  TestRoundTrips(); TestEnumsAndOneofs(); TestUnknownFieldsAndBoundaries();
  std::printf("codec tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
