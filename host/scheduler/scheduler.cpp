#include "scheduler.h"

#include "frame_transport.h"

#include <cstdio>
#include <utility>

using cardkit::host::ipc::Connection;
using cardkit::host::ipc::MessageAck;
using cardkit::v1::Envelope;

namespace cardkit::host::scheduler {

struct HostScheduler::Instance {
  Connection* connection = nullptr;
  std::unique_ptr<cardkit::frame::HostFrameTransport> transport;
  bool card_created = false;
  bool mapping_sent = false;
  bool connected = false;
  std::atomic<int> ack_count{0};
  std::atomic<int> frame_update_count{0};
};

HostScheduler::HostScheduler(ipc::PipeServer& server, compositor::Compositor& compositor, SchedulerConfig config)
    : server_(server), compositor_(compositor), config_(std::move(config)) {}

HostScheduler::~HostScheduler() = default;

bool HostScheduler::Start(std::wstring* error) {
  if (!config_.provider_process) { if (error) *error = L"SchedulerConfig.provider_process is null"; return false; }
  if (!server_.RegisterProvider(config_.provider, this, error)) return false;
  return server_.Start(error);
}

void HostScheduler::OnConnected(Connection& connection) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (instance_ && instance_->connected) { connection.Disconnect(L"scheduler already has a provider connection"); return; }
  auto instance = std::make_unique<Instance>();
  instance->connection = &connection;
  instance->connected = true;
  instance->transport = std::make_unique<cardkit::frame::HostFrameTransport>();
  std::wstring error;
  if (!instance->transport->Create(config_.width, config_.height, config_.generation, &error)) {
    instance->connected = false;
    connection.Disconnect(L"HostFrameTransport::Create failed");
    return;
  }
  HANDLE duplicated = nullptr;
  if (!instance->transport->DuplicateTo(config_.provider_process, &duplicated, &error)) {
    instance->connected = false;
    connection.Disconnect(L"HostFrameTransport::DuplicateTo failed");
    return;
  }
  instance_ = std::move(instance);
  const uint64_t instance_id = config_.instance_id;

  // FIFO on the connection: Welcome was queued by IPC, then CreateInstance, then SurfaceAllocated.
  Envelope create;
  create.set_seq(connection.AllocateSeq());
  create.set_protocol_version(cardkit::host::ipc::kSupportedProtocolVersion);
  auto* ci = create.mutable_create_instance();
  ci->set_instance_id(instance_id);
  ci->set_card_type(config_.card_type);
  ci->mutable_size_class()->set_w(config_.size_class_w);
  ci->mutable_size_class()->set_h(config_.size_class_h);
  *ci->mutable_theme() = config_.provider.theme;
  ci->set_init_kv_json("{}");
  const bool create_sent = connection.Send(create);
  if (!create_sent) { instance_->connected = false; instance_.reset(); connection.Disconnect(L"send CreateInstance failed"); return; }

  Envelope allocated;
  allocated.set_seq(connection.AllocateSeq());
  allocated.set_protocol_version(cardkit::host::ipc::kSupportedProtocolVersion);
  auto* sa = allocated.mutable_surface_allocated();
  sa->set_instance_id(instance_id);
  sa->set_generation(config_.generation);
  sa->set_handle(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(duplicated)));
  sa->set_slot_count(cardkit::frame::kSlotCount);
  sa->set_slot_stride(instance_->transport->slot_stride());
  sa->set_header_size(cardkit::frame::kSlotHeaderSize);
  sa->set_width(config_.width);
  sa->set_height(config_.height);
  const bool allocated_sent = connection.Send(allocated);
  if (!allocated_sent) { instance_->connected = false; instance_.reset(); connection.Disconnect(L"send SurfaceAllocated failed"); return; }
  instance_->mapping_sent = true;
  // duplicated handle is owned by the Provider process (delivered as SurfaceAllocated.handle).
}

void HostScheduler::OnMessage(Connection&, const Envelope& envelope, MessageAck* ack) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!instance_) return;
  switch (envelope.body_case()) {
    case Envelope::kAck: ++instance_->ack_count; break;
    case Envelope::kFrameUpdate: ++instance_->frame_update_count; break;
    case Envelope::kActionRequest:
      // MVP Scheduler does not execute actions yet: never report unhandled actions as OK.
      if (ack) { ack->code = 1; ack->message = "action not handled by MVP scheduler"; }
      break;
    default: break;
  }
}

void HostScheduler::OnDisconnected(Connection&, const wchar_t*) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (instance_) instance_->connected = false;
}

int HostScheduler::PollOnce() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!instance_ || !instance_->transport) return 0;
  std::wstring error;
  if (!instance_->card_created) {
    if (!compositor_.CreateCard(config_.instance_id, config_.width, config_.height, config_.offset_x, config_.offset_y, &error)) return 0;
    instance_->card_created = true;
  }
  auto frame = instance_->transport->AcquireLatest();
  if (!frame) return 0;
  const bool presented = compositor_.UpdateCardBGRA(config_.instance_id, frame->width, frame->height, frame->pixels,
                                                    static_cast<uint32_t>(frame->row_pitch), &error);
  const bool released = instance_->transport->Release(frame->slot_index, frame->seq, &error);
  if (!released) return 0;  // slot stays CONSUMING; do not FrameAck an unreturned slot.
  // FrameAck means "Host has finished consuming this seq" (Release succeeded), independent of whether
  // presentation succeeded. A failed UpdateCardBGRA must not leave the Provider waiting for FrameAck.
  if (!presented) OutputDebugStringW(L"HostScheduler: UpdateCardBGRA failed; FrameAck still sent after Release\n");
  Connection* connection = instance_->connection;
  if (connection && !connection->IsClosing()) {
    Envelope ack;
    ack.set_seq(connection->AllocateSeq());
    ack.set_protocol_version(cardkit::host::ipc::kSupportedProtocolVersion);
    auto* frame_ack = ack.mutable_frame_ack();
    frame_ack->set_instance_id(config_.instance_id);
    frame_ack->set_seq(frame->seq);
    connection->Send(ack);
  }
  return presented ? 1 : 0;
}

int HostScheduler::ack_count() const { std::lock_guard<std::mutex> lock(mutex_); return instance_ ? instance_->ack_count.load() : 0; }
int HostScheduler::frame_update_count() const { std::lock_guard<std::mutex> lock(mutex_); return instance_ ? instance_->frame_update_count.load() : 0; }
bool HostScheduler::mapping_sent() const { std::lock_guard<std::mutex> lock(mutex_); return instance_ && instance_->mapping_sent; }
bool HostScheduler::card_created() const { std::lock_guard<std::mutex> lock(mutex_); return instance_ && instance_->card_created; }

}  // namespace cardkit::host::scheduler

