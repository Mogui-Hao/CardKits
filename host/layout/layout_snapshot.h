// SPDX-License-Identifier: Apache-2.0
// MVP step 9: persisted card layout snapshot at %LOCALAPPDATA%\CardKit\layout.json.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "grid_layout.h"

namespace cardkit::host::layout {

struct LayoutCard {
  uint64_t instance_id = 0;
  std::string card_type;
  LayoutRect rect;
};

struct LayoutSnapshot {
  uint32_t schema_version = 1;
  std::vector<LayoutCard> cards;
};

std::filesystem::path DefaultLayoutSnapshotPath();

bool LoadLayoutSnapshot(const std::filesystem::path& file, LayoutSnapshot& out, std::wstring* error = nullptr);
// Atomic: write <file>.tmp then MoveFileExW(MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH).
bool SaveLayoutSnapshot(const std::filesystem::path& file, const LayoutSnapshot& snapshot, std::wstring* error = nullptr);
// Insert or update the card with the same instance_id; returns true if updated an existing card.
bool UpsertLayoutCard(LayoutSnapshot& snapshot, const LayoutCard& card);

}  // namespace cardkit::host::layout
