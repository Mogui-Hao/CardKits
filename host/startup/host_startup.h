// SPDX-License-Identifier: Apache-2.0
// Step 9 Host startup orchestration: scan manifests, restore/initialize LayoutSnapshot, launch Providers at saved rects.
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "scheduler.h"
#include "layout_snapshot.h"
#include "start_provider.h"
#include "manifest_store.h"
#include "integrity_check.h"

namespace cardkit::host::startup {

class HostStartup {
 public:
  HostStartup(cardkit::host::compositor::Compositor& compositor,
              std::filesystem::path manifest_dir,
              std::filesystem::path snapshot_path = {},
              cardkit::host::integrity::IntegrityPrompt prompt = {});
  ~HostStartup();
  HostStartup(const HostStartup&) = delete;
  HostStartup& operator=(const HostStartup&) = delete;

  // Loads layout.json, scans manifests: existing snapshot cards restore their instance_id/rect, new manifests get
  // the next free instance_id and a GridLayout position (then saved). Launches each Provider in AppContainer.
  bool Start(std::wstring* error = nullptr);
  void Stop();

  // UI thread: poll all schedulers (returns number of frames copied to compositor). Also pump messages on the
  // Compositor separately. Pointer taps are dispatched to all cards via a single Compositor pointer handler.
  int PollOnce();

  // Moves/resizes a card in the snapshot (Upsert + atomic Save). Size changes take effect on next start;
  // offset changes also update the live scheduler/compositor offset.
  bool SetCardRect(uint64_t instance_id, cardkit::host::layout::LayoutRect rect, std::wstring* error = nullptr);

  const cardkit::host::layout::LayoutSnapshot& snapshot() const { return snapshot_; }
  size_t card_count() const { return cards_.size(); }
  const cardkit::host::layout::LayoutCard* FindCard(const std::string& card_type) const;

 private:
  struct Card;
  cardkit::host::compositor::Compositor& compositor_;
  std::filesystem::path manifest_dir_;
  std::filesystem::path snapshot_path_;
  cardkit::host::integrity::IntegrityPrompt prompt_;
  cardkit::host::layout::LayoutSnapshot snapshot_;
  std::vector<std::unique_ptr<Card>> cards_;
  uint64_t conn_counter_ = 0;
  bool started_ = false;
};

}  // namespace cardkit::host::startup
