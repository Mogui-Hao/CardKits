#include "manifest_store.h"

#include <windows.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

using cardkit::host::store::DefaultManifestDir;
using cardkit::host::store::LoadManifest;
using cardkit::host::store::Manifest;
using cardkit::host::store::ManifestStore;

static int g_failures = 0;
static int g_checks = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static void WriteFile(const std::filesystem::path& path, const std::string& text) {
  std::ofstream out(path, std::ios::binary); out << text;
}

int main() {
  const std::filesystem::path base = std::filesystem::temp_directory_path() /
      (L"cardkit-manifest-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
  std::error_code ec; std::filesystem::create_directories(base, ec);
  CHECK(std::filesystem::exists(base));

  WriteFile(base / L"weather.json", R"json({
    "card_type": "com.example.weather",
    "exe": "C:/providers/weather/weather.exe",
    "appcontainer_name": "cardkit.weather",
    "capabilities": ["cardkit.capability.internet"],
    "sizes": [[2,2],[2,4]],
    "display_name": "Weather",
    "version": "1.0.0",
    "allowed_dirs": [{"path": "<python-runtime-dir>", "access": "RX"}],
    "writable_dirs": [{"path": "<repo-root>/state", "access": "M"}],
    "trust_policy": "warn",
    "trusted_hashes": ["abc123"],
    "require_signature": false,
    "require_hash_match": true
  })json");
  WriteFile(base / L"clock.json", R"json({ "card_type": "com.example.clock", "exe": "C:/providers/clock/clock.exe" })json");
  WriteFile(base / L"broken.json", "{ not valid json");
  WriteFile(base / L"dev.json", R"json({ "card_type": "com.example.bad", "exe": "x.exe", "trust_policy": "dev" })json");
  WriteFile(base / L"notes.txt", "ignored");

  ManifestStore store(base);
  std::vector<std::wstring> warnings;
  const auto manifests = store.Scan(&warnings);
  for (const auto& warning : warnings) std::printf("manifest warning: %ls\n", warning.c_str());
  CHECK(manifests.size() == 2);
  CHECK(warnings.size() == 2);  // broken.json + dev.json
  if (manifests.size() == 2) {
    CHECK(manifests[0].card_type == "com.example.clock");
    CHECK(manifests[1].card_type == "com.example.weather");
    const Manifest& w = manifests[1];
    CHECK(w.display_name == "Weather"); CHECK(w.version == "1.0.0");
    CHECK(w.appcontainer_name == "cardkit.weather");
    CHECK(w.sizes.size() == 2 && w.sizes[0].first == 2 && w.sizes[1].second == 4);
    CHECK(w.capabilities.size() == 1 && w.capabilities[0] == "cardkit.capability.internet");
    CHECK(w.allowed_dirs.size() == 1 && w.allowed_dirs[0].access == "RX");
    CHECK(w.writable_dirs.size() == 1 && w.writable_dirs[0].access == "M");
    CHECK(w.trusted_hashes.size() == 1 && w.trusted_hashes[0] == "abc123");
    CHECK(w.require_signature == false); CHECK(w.require_hash_match == true);
    CHECK(w.trust_policy == "warn");
    CHECK(w.source_file.filename() == L"weather.json");
    CHECK(manifests[0].trust_policy == "warn");  // omitted default
  }

  Manifest loaded; std::wstring error;
  CHECK(LoadManifest(base / L"weather.json", loaded, &error));
  CHECK(!LoadManifest(base / L"missing.json", loaded, &error)); CHECK(!error.empty());
  CHECK(!LoadManifest(base / L"dev.json", loaded, &error));
  CHECK(error.find(L"dev") != std::wstring::npos);

  const auto default_dir = DefaultManifestDir();
  CHECK(!default_dir.empty());
  CHECK(default_dir.filename() == L"providers");
  CHECK(default_dir.parent_path().filename() == L"CardKit");

  // BOM (UTF-8) is accepted for files loaded via LoadManifest.
  WriteFile(base / L"bom_manifest.txt", "\xEF\xBB\xBF{ \"card_type\": \"com.example.bom\", \"exe\": \"bom.exe\" }");
  {
    Manifest bom; std::wstring bom_error;
    CHECK(LoadManifest(base / L"bom_manifest.txt", bom, &bom_error));
    CHECK(bom.card_type == "com.example.bom");
  }

  // Optional string type errors must be reported (not silently ignored).
  WriteFile(base / L"bad_display.json", R"json({ "card_type": "com.example.bad2", "exe": "x.exe", "display_name": 123 })json");
  {
    Manifest bad; std::wstring bad_error;
    CHECK(!LoadManifest(base / L"bad_display.json", bad, &bad_error));
    CHECK(bad_error.find(L"display_name") != std::wstring::npos);
  }
  WriteFile(base / L"bad_version.json", R"json({ "card_type": "com.example.bad3", "exe": "x.exe", "version": 2 })json");
  {
    Manifest bad; std::wstring bad_error;
    CHECK(!LoadManifest(base / L"bad_version.json", bad, &bad_error));
    CHECK(bad_error.find(L"version") != std::wstring::npos);
  }
  WriteFile(base / L"bad_appcontainer.json", R"json({ "card_type": "com.example.bad4", "exe": "x.exe", "appcontainer_name": true })json");
  {
    Manifest bad; std::wstring bad_error;
    CHECK(!LoadManifest(base / L"bad_appcontainer.json", bad, &bad_error));
    CHECK(bad_error.find(L"appcontainer_name") != std::wstring::npos);
  }

  // Duplicate card_type: deterministic keep (filename order) + warning; both duplicate candidates still parse.
  WriteFile(base / L"zz-clock-dup.json", R"json({ "card_type": "com.example.clock", "exe": "C:/providers/other-clock.exe" })json");
  {
    std::vector<std::wstring> dup_warnings;
    const auto unique_manifests = ManifestStore(base).Scan(&dup_warnings);
    CHECK(unique_manifests.size() == 2);  // clock + weather; duplicate ignored
    CHECK(dup_warnings.size() >= 1);
    bool saw_duplicate = false;
    for (const auto& warning : dup_warnings) if (warning.find(L"duplicate card_type") != std::wstring::npos) saw_duplicate = true;
    CHECK(saw_duplicate);
    bool clock_is_first = false;
    for (const auto& manifest : unique_manifests) if (manifest.card_type == "com.example.clock" && manifest.source_file.filename() == L"clock.json") clock_is_first = true;
    CHECK(clock_is_first);
  }

  // Missing directory is a normal first-run state: empty result, no warnings.
  {
    std::vector<std::wstring> missing_warnings;
    const auto missing = ManifestStore(base / L"does-not-exist").Scan(&missing_warnings);
    CHECK(missing.empty()); CHECK(missing_warnings.empty());
  }

  // DefaultManifestDir with LOCALAPPDATA unset returns empty; restore afterwards.
  {
    wchar_t saved[32768]; const DWORD saved_len = GetEnvironmentVariableW(L"LOCALAPPDATA", saved, 32768);
    SetEnvironmentVariableW(L"LOCALAPPDATA", nullptr);
    CHECK(DefaultManifestDir().empty());
    if (saved_len > 0 && saved_len < 32768) SetEnvironmentVariableW(L"LOCALAPPDATA", saved);
    CHECK(!DefaultManifestDir().empty());
  }

  std::filesystem::remove_all(base, ec);
  std::printf("manifest store tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
