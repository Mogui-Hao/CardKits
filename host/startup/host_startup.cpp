// SPDX-License-Identifier: Apache-2.0
#include "host_startup.h"
#include <userenv.h>

#include "grid_layout.h"
#include "ipc_server.h"

#include <algorithm>
#include <cstdio>

using cardkit::host::compositor::Compositor;
using cardkit::host::ipc::PipeServer;
using cardkit::host::ipc::ProviderConfig;
using cardkit::host::ipc::MakePipeName;
using cardkit::host::layout::GridLayout;
using cardkit::host::layout::GridSpec;
using cardkit::host::layout::LayoutCard;
using cardkit::host::layout::LayoutRect;
using cardkit::host::layout::LayoutSnapshot;
using cardkit::host::scheduler::HostScheduler;
using cardkit::host::scheduler::SchedulerConfig;
using cardkit::host::store::Manifest;
using cardkit::host::store::ManifestStore;
using cardkit::host::start_provider::StartedProvider;
using cardkit::host::start_provider::StartProviderFromManifestChecked;

namespace cardkit::host::startup {

struct HostStartup::Card {
  Manifest manifest;
  LayoutCard layout;
  std::wstring appcontainer_name;
  std::wstring sid;
  std::unique_ptr<StartedProvider> provider;
  std::unique_ptr<PipeServer> server;
  std::unique_ptr<HostScheduler> scheduler;
};

HostStartup::HostStartup(Compositor& compositor, std::filesystem::path manifest_dir, std::filesystem::path snapshot_path, cardkit::host::integrity::IntegrityPrompt prompt)
    : compositor_(compositor), manifest_dir_(std::move(manifest_dir)), snapshot_path_(std::move(snapshot_path)), prompt_(std::move(prompt)) {
  if (snapshot_path_.empty()) snapshot_path_ = cardkit::host::layout::DefaultLayoutSnapshotPath();
}
HostStartup::~HostStartup() { Stop(); }

const LayoutCard* HostStartup::FindCard(const std::string& card_type) const {
  for (const auto& card : cards_) if (card->layout.card_type == card_type) return &card->layout;
  return nullptr;
}

void HostStartup::Stop() {
  for (auto& card : cards_) {
    if (card->server) card->server->Stop();
    if (card->provider) card->provider.reset();
    if (card->scheduler) card->scheduler.reset();
    if (card->server) card->server.reset();
    if (!card->appcontainer_name.empty()) DeleteAppContainerProfile(card->appcontainer_name.c_str());
  }
  cards_.clear();
  started_ = false;
}

bool HostStartup::Start(std::wstring* error) {
  if (started_) return true;
  std::vector<std::wstring> warnings;
  const std::vector<Manifest> manifests = ManifestStore(manifest_dir_).Scan(&warnings);
  if (manifests.empty()) { if (error) *error = L"no valid provider manifests found"; return false; }
  if (!cardkit::host::layout::LoadLayoutSnapshot(snapshot_path_, snapshot_, error)) return false;
  cardkit::host::store::UserConfig user_config;
  std::wstring config_error;
  cardkit::host::store::LoadUserConfig(cardkit::host::store::DefaultUserConfigPath(), user_config, &config_error);
  uint64_t next_instance_id = 1;
  for (const auto& c : snapshot_.cards) next_instance_id = std::max(next_instance_id, c.instance_id + 1);
  GridLayout grid(GridSpec{});
  size_t new_place_index = 0;
  bool snapshot_changed = false;
  for (const auto& manifest : manifests) {
    LayoutCard layout;
    bool found = false;
    for (const auto& existing : snapshot_.cards) if (existing.card_type == manifest.card_type) { layout = existing; found = true; break; }
    if (!found) { layout.instance_id = next_instance_id++; layout.card_type = manifest.card_type; layout.rect = grid.Place(new_place_index++); UpsertLayoutCard(snapshot_, layout); snapshot_changed = true; }
    auto card = std::make_unique<Card>();
    card->manifest = manifest; card->layout = layout; card->appcontainer_name = std::wstring(manifest.appcontainer_name.begin(), manifest.appcontainer_name.end());
    card->sid = cardkit::host::start_provider::EnsureAppContainerSid(card->appcontainer_name, error);
    if (card->sid.empty()) { Stop(); return false; }
    const std::wstring sddl = cardkit::host::start_provider::BuildPipeSddl(card->sid, error);
    if (sddl.empty()) { Stop(); return false; }
    const std::wstring pipe_name = MakePipeName(L"startup", GetCurrentProcessId(), ++conn_counter_);
    const std::wstring token = L"startup-token-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(conn_counter_);
    card->provider = StartProviderFromManifestChecked(manifest, pipe_name, token, user_config, prompt_, error);
    if (!card->provider) { Stop(); return false; }
    SchedulerConfig cfg;
    const std::wstring tag = std::wstring(manifest.card_type.begin(), manifest.card_type.end());
    cfg.provider.provider_key = tag; cfg.provider.pipe_name = pipe_name; cfg.provider.connect_token = token;
    cfg.provider.session_id = "host-startup"; cfg.provider.host_version = "host-startup"; cfg.provider.dpi = 96; cfg.provider.theme.set_dark(true);
    cfg.provider.pipe_sddl = sddl; cfg.provider.require_appcontainer = true; cfg.provider.expected_appcontainer_sid = card->sid;
    cfg.provider_process = card->provider->process_handle();
    cfg.instance_id = layout.instance_id; cfg.card_type = manifest.card_type;
    cfg.width = layout.rect.w; cfg.height = layout.rect.h; cfg.offset_x = layout.rect.x; cfg.offset_y = layout.rect.y; cfg.generation = 1;
    card->server = std::make_unique<PipeServer>();
    card->scheduler = std::make_unique<HostScheduler>(*card->server, compositor_, cfg);
    if (!card->scheduler->Start(error)) { Stop(); return false; }
    cards_.push_back(std::move(card));
  }
  if (snapshot_changed && !cardkit::host::layout::SaveLayoutSnapshot(snapshot_path_, snapshot_, error)) { Stop(); return false; }
  compositor_.SetPointerDownHandler([this](int32_t x, int32_t y) {
    for (auto& card : cards_) if (card->scheduler && card->scheduler->InjectTapAtWindow(x, y)) break;
  });
  started_ = true;
  return true;
}

int HostStartup::PollOnce() {
  int presented = 0;
  for (auto& card : cards_) if (card->scheduler) presented += card->scheduler->PollOnce();
  return presented;
}

bool HostStartup::SetCardRect(uint64_t instance_id, LayoutRect rect, std::wstring* error) {
  for (auto& card : cards_) {
    if (card->layout.instance_id != instance_id) continue;
    card->layout.rect = rect;
    cardkit::host::layout::UpsertLayoutCard(snapshot_, card->layout);
    return cardkit::host::layout::SaveLayoutSnapshot(snapshot_path_, snapshot_, error);
  }
  if (error) *error = L"SetCardRect: instance not found";
  return false;
}

}  // namespace cardkit::host::startup
