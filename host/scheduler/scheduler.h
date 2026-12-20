// SPDX-License-Identifier: Apache-2.0
// MVP Host Scheduler skeleton: wires PipeServer (IpcEventHandler) -> HostFrameTransport -> Compositor.
#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

#include "ipc_server.h"
#include "compositor.h"

namespace cardkit::host::scheduler {

struct SchedulerConfig {
  ipc::ProviderConfig provider;          // pipe_name/connect_token/session_id/etc. (filled by caller)
  HANDLE provider_process = nullptr;     // target process for DuplicateHandle (same process in e2e test)
  uint64_t instance_id = 1;
  std::string card_type = "com.example.clock";
  uint32_t width = 200;
  uint32_t height = 160;
  int32_t offset_x = 20;
  int32_t offset_y = 22;
  uint32_t size_class_w = 2;
  uint32_t size_class_h = 2;
  uint64_t generation = 1;
};

// One provider / one instance skeleton for step 5. OnConnected sends CreateInstance then SurfaceAllocated;
// PollOnce (UI thread) consumes the latest READY frame -> Compositor::UpdateCardBGRA -> Release -> FrameAck.
class HostScheduler : public ipc::IpcEventHandler {
 public:
  HostScheduler(ipc::PipeServer& server, compositor::Compositor& compositor, SchedulerConfig config);
  ~HostScheduler() override;

  // Registers this handler on the PipeServer and starts the IOCP worker. Server ownership stays with caller.
  bool Start(std::wstring* error = nullptr);

  void OnConnected(ipc::Connection& connection) override;
  void OnMessage(ipc::Connection& connection, const cardkit::v1::Envelope& envelope, ipc::MessageAck* ack) override;
  void OnDisconnected(ipc::Connection& connection, const wchar_t* reason) override;

  // Call on the UI thread once per composition cycle. Returns 1 if a frame was copied to the compositor.
  int PollOnce();

  // MVP input path: window-relative coordinates -> card-local coords -> hit test against hits from the
  // latest FrameUpdate -> Event{TAP, hit_id, local_x, local_y} -> Connection::Send. Returns false if no hit.
  bool InjectTapAtWindow(int32_t window_x, int32_t window_y);

  int ack_count() const;
  int frame_update_count() const;
  bool mapping_sent() const;
  bool card_created() const;

 private:
  struct Instance;
  ipc::PipeServer& server_;
  compositor::Compositor& compositor_;
  SchedulerConfig config_;
  mutable std::mutex mutex_;
  std::unique_ptr<Instance> instance_;
};

}  // namespace cardkit::host::scheduler
