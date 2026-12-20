// SPDX-License-Identifier: Apache-2.0
#include "layout_snapshot.h"
#include <windows.h>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace cardkit::host::layout {
namespace {
std::wstring Widen(const std::string& s) { if (s.empty()) return {}; int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0); std::wstring out(n > 0 ? (size_t)n : 0, L'\0'); if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n); return out; }
std::string Utf8(const std::wstring& w) { if (w.empty()) return {}; int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr); std::string out(n > 0 ? (size_t)n : 0, '\0'); if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), out.data(), n, nullptr, nullptr); return out; }
bool FindValue(const std::string& block, const char* key, std::string& out) {
  const std::string needle = std::string("\"") + key + "\"";
  size_t pos = block.find(needle); if (pos == std::string::npos) return false;
  pos = block.find(':', pos + needle.size()); if (pos == std::string::npos) return false;
  ++pos; while (pos < block.size() && (block[pos] == ' ' || block[pos] == '\t' || block[pos] == '\n' || block[pos] == '\r')) ++pos;
  if (pos < block.size() && block[pos] == '"') { ++pos; const size_t end = block.find('"', pos); if (end == std::string::npos) return false; out = block.substr(pos, end - pos); return true; }
  size_t end = pos; while (end < block.size() && (block[end] == '-' || block[end] == '+' || (block[end] >= '0' && block[end] <= '9'))) ++end;
  if (end == pos) return false; out = block.substr(pos, end - pos); return true;
}
bool ToU64(const std::string& s, uint64_t& out) { try { out = std::stoull(s); return true; } catch (...) { return false; } }
bool ToI32(const std::string& s, int32_t& out) { try { out = std::stol(s); return true; } catch (...) { return false; } }
}

std::filesystem::path DefaultLayoutSnapshotPath() {
  wchar_t buffer[32768]; const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer, 32768);
  if (n == 0 || n >= 32768) return {};
  return std::filesystem::path(std::wstring(buffer, n)) / L"CardKit" / L"layout.json";
}

bool UpsertLayoutCard(LayoutSnapshot& snapshot, const LayoutCard& card) {
  for (auto& existing : snapshot.cards) if (existing.instance_id == card.instance_id) { existing = card; return true; }
  snapshot.cards.push_back(card); return false;
}

bool SaveLayoutSnapshot(const std::filesystem::path& file, const LayoutSnapshot& snapshot, std::wstring* error) {
  std::error_code ec; if (!file.parent_path().empty()) std::filesystem::create_directories(file.parent_path(), ec);
  const std::filesystem::path temp = file.wstring() + L".tmp";
  std::ostringstream out; out << "{\n  \"schema_version\": " << snapshot.schema_version << ",\n  \"cards\": [\n";
  for (size_t i = 0; i < snapshot.cards.size(); ++i) {
    const auto& c = snapshot.cards[i];
    out << "    {\"instance_id\": " << c.instance_id << ", \"card_type\": \"" << c.card_type << "\", \"x\": " << c.rect.x << ", \"y\": " << c.rect.y << ", \"w\": " << c.rect.w << ", \"h\": " << c.rect.h << "}";
    if (i + 1 < snapshot.cards.size()) out << ",";
    out << "\n";
  }
  out << "  ]\n}\n";
  { std::ofstream stream(temp, std::ios::binary | std::ios::trunc); if (!stream) { if (error) *error = L"cannot open layout temp file"; return false; } stream << out.str(); stream.flush(); if (!stream) { if (error) *error = L"cannot write layout temp file"; return false; } }
  if (!MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) { if (error) *error = L"MoveFileExW(replace layout.json) failed"; std::filesystem::remove(temp, ec); return false; }
  return true;
}

bool LoadLayoutSnapshot(const std::filesystem::path& file, LayoutSnapshot& out, std::wstring* error) {
  out = LayoutSnapshot{};
  std::error_code ec; if (!std::filesystem::exists(file, ec)) return true;
  std::ifstream in(file, std::ios::binary); if (!in) { if (error) *error = L"cannot open layout.json"; return false; }
  std::ostringstream buffer; buffer << in.rdbuf(); const std::string text = buffer.str();
  std::string version; if (!FindValue(text, "schema_version", version)) { if (error) *error = L"layout.json missing schema_version"; return false; }
  uint64_t v = 0; if (!ToU64(version, v) || v != 1) { if (error) *error = L"unsupported layout.json schema_version"; return false; }
  out.schema_version = 1;
  size_t pos = text.find("\"cards\""); if (pos == std::string::npos) return false;
  pos = text.find('[', pos); if (pos == std::string::npos) return false;
  ++pos;
  while (true) {
    const size_t start = text.find('{', pos); if (start == std::string::npos) break;
    const size_t end = text.find('}', start); if (end == std::string::npos) { if (error) *error = L"malformed layout card"; return false; }
    const std::string block = text.substr(start, end - start + 1);
    LayoutCard card; std::string value;
    if (!FindValue(block, "instance_id", value) || !ToU64(value, card.instance_id)) { if (error) *error = L"layout card missing instance_id"; return false; }
    if (!FindValue(block, "card_type", value)) { if (error) *error = L"layout card missing card_type"; return false; } card.card_type = value;
    if (!FindValue(block, "x", value) || !ToI32(value, card.rect.x) || !FindValue(block, "y", value) || !ToI32(value, card.rect.y) || !FindValue(block, "w", value) || !ToU64(value, v) || !FindValue(block, "h", value) || !ToU64(value, v)) { if (error) *error = L"layout card has invalid rect"; return false; }
    // Re-read w/h into uint32 fields.
    FindValue(block, "w", value); card.rect.w = (uint32_t)std::stoul(value); FindValue(block, "h", value); card.rect.h = (uint32_t)std::stoul(value);
    out.cards.push_back(card); pos = end + 1;
  }
  return true;
}

}  // namespace cardkit::host::layout
