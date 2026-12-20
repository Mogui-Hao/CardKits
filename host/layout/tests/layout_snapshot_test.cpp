// SPDX-License-Identifier: Apache-2.0
#include "layout_snapshot.h"
#include <windows.h>
#include <cstdio>
#include <filesystem>
#include <fstream>

using namespace cardkit::host::layout;
static int g_failures = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

int main() {
  const std::filesystem::path base = std::filesystem::temp_directory_path() / (L"cardkit-layout-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
  const std::filesystem::path file = base / L"layout.json";
  std::wstring error;
  LayoutSnapshot missing; CHECK(LoadLayoutSnapshot(file, missing, &error)); CHECK(missing.cards.empty());

  LayoutSnapshot snap;
  LayoutCard c1; c1.instance_id = 1; c1.card_type = "com.example.clock"; c1.rect = {20, 20, 180, 150};
  LayoutCard c2; c2.instance_id = 2; c2.card_type = "com.example.weather"; c2.rect = {220, 20, 180, 150};
  CHECK(!UpsertLayoutCard(snap, c1)); CHECK(!UpsertLayoutCard(snap, c2)); CHECK(snap.cards.size() == 2);
  CHECK(SaveLayoutSnapshot(file, snap, &error)); CHECK(std::filesystem::exists(file));
  CHECK(!std::filesystem::exists(file.wstring() + L".tmp"));
  LayoutSnapshot loaded; CHECK(LoadLayoutSnapshot(file, loaded, &error)); CHECK(loaded.cards.size() == 2);
  if (loaded.cards.size() == 2) {
    CHECK(loaded.cards[0].instance_id == 1 && loaded.cards[0].card_type == "com.example.clock");
    CHECK(loaded.cards[0].rect.x == 20 && loaded.cards[0].rect.y == 20 && loaded.cards[0].rect.w == 180 && loaded.cards[0].rect.h == 150);
    CHECK(loaded.cards[1].instance_id == 2 && loaded.cards[1].rect.x == 220 && loaded.cards[1].rect.y == 20);
  }
  // Upsert changes an existing card's position without duplicating it.
  LayoutCard moved = loaded.cards[1]; moved.rect.x = 260; moved.rect.y = 60; moved.rect.w = 200; moved.rect.h = 160;
  CHECK(UpsertLayoutCard(loaded, moved)); CHECK(loaded.cards.size() == 2);
  CHECK(SaveLayoutSnapshot(file, loaded, &error)); LayoutSnapshot reloaded; CHECK(LoadLayoutSnapshot(file, reloaded, &error));
  CHECK(reloaded.cards.size() == 2);
  for (const auto& c : reloaded.cards) if (c.instance_id == 2) CHECK(c.rect.x == 260 && c.rect.w == 200);
  const auto def = DefaultLayoutSnapshotPath(); CHECK(!def.empty()); CHECK(def.filename() == L"layout.json"); CHECK(def.parent_path().filename() == L"CardKit");

  { std::ofstream bad(file, std::ios::binary | std::ios::trunc); bad << "not json"; }
  LayoutSnapshot invalid; CHECK(!LoadLayoutSnapshot(file, invalid, &error)); CHECK(!error.empty());
  std::error_code ec; std::filesystem::remove_all(base, ec);
  std::printf("layout snapshot tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
