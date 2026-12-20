// MVP step 8 (first slice): Provider manifest discovery from %LOCALAPPDATA%\CardKit\providers\*.json.
#pragma once

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace cardkit::host::store {

struct ManifestDir {
  std::wstring path;
  std::string access;  // "RX" or "M" (MVP)
};

struct Manifest {
  std::string card_type;
  std::wstring exe;
  std::string appcontainer_name;
  std::vector<std::string> capabilities;
  std::vector<std::pair<int, int>> sizes;
  std::string display_name;
  std::string version;
  std::vector<ManifestDir> allowed_dirs;
  std::vector<ManifestDir> writable_dirs;
  std::string trust_policy = "warn";       // suggestion only; manifest must not declare "dev"
  std::vector<std::string> trusted_hashes;
  bool require_signature = false;
  bool require_hash_match = false;
  std::filesystem::path source_file;
};

// %LOCALAPPDATA%\CardKit\providers (empty if LOCALAPPDATA is unavailable).
std::filesystem::path DefaultManifestDir();

// Loads one manifest JSON and validates required fields / types / policies. No launching or ACL work here.
bool LoadManifest(const std::filesystem::path& file, Manifest& out, std::wstring* error = nullptr);

class ManifestStore {
 public:
  explicit ManifestStore(std::filesystem::path directory);
  const std::filesystem::path& directory() const { return directory_; }

  // Scans *.json (regular files) in directory, sorted by card_type; invalid files are skipped and appended to warnings.
  std::vector<Manifest> Scan(std::vector<std::wstring>* warnings = nullptr) const;

 private:
  std::filesystem::path directory_;
};

}  // namespace cardkit::host::store
