// SPDX-License-Identifier: Apache-2.0
#include "manifest_store.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>
#include <variant>

namespace cardkit::host::store {
namespace {

std::wstring Widen(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  if (n <= 0) return {};
  std::wstring out(static_cast<size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
  return out;
}

struct Json {
  enum class Type { Null, Bool, Number, String, Array, Object } type = Type::Null;
  bool boolean = false;
  double number = 0.0;
  std::string string;
  std::vector<Json> array;
  std::map<std::string, Json> object;
};

class Parser {
 public:
  explicit Parser(const std::string& text) : text_(text) {}

  bool Parse(Json& out, std::string& error) {
    SkipWs();
    if (!ParseValue(out)) { error = error_; return false; }
    SkipWs();
    if (pos_ != text_.size()) { error = "trailing characters"; return false; }
    return true;
  }

 private:
  void SkipWs() { while (pos_ < text_.size() && std::isspace(static_cast<unsigned char>(text_[pos_]))) ++pos_; }
  bool Fail(const char* message) { error_ = message; return false; }

  bool ParseValue(Json& out) {
    SkipWs();
    if (pos_ >= text_.size()) return Fail("unexpected end");
    const char c = text_[pos_];
    if (c == '{') return ParseObject(out);
    if (c == '[') return ParseArray(out);
    if (c == '"') { out.type = Json::Type::String; return ParseString(out.string); }
    if (c == 't') return Literal("true", out, true);
    if (c == 'f') return Literal("false", out, false);
    if (c == 'n') {
      if (text_.compare(pos_, 4, "null") != 0) return Fail("invalid literal");
      pos_ += 4; out.type = Json::Type::Null; return true;
    }
    return ParseNumber(out);
  }

  bool Literal(const char* word, Json& out, bool value) {
    const size_t length = std::char_traits<char>::length(word);
    if (text_.compare(pos_, length, word) != 0) return Fail("invalid literal");
    pos_ += length;
    out.type = Json::Type::Bool;
    out.boolean = value;
    return true;
  }

  bool ParseNumber(Json& out) {
    const char* start = text_.c_str() + pos_;
    char* end = nullptr;
    const double value = std::strtod(start, &end);
    if (end == start) return Fail("invalid number");
    pos_ += static_cast<size_t>(end - start);
    out.type = Json::Type::Number; out.number = value; return true;
  }

  bool ParseString(std::string& out) {
    if (text_[pos_] != '"') return Fail("expected string");
    ++pos_;
    out.clear();
    while (pos_ < text_.size()) {
      const char c = text_[pos_++];
      if (c == '"') return true;
      if (c != '\\') { out.push_back(c); continue; }
      if (pos_ >= text_.size()) return Fail("unterminated escape");
      const char e = text_[pos_++];
      switch (e) {
        case '"': out.push_back('"'); break;
        case '\\': out.push_back('\\'); break;
        case '/': out.push_back('/'); break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        default: return Fail("unsupported string escape");
      }
    }
    return Fail("unterminated string");
  }

  bool ParseArray(Json& out) {
    out.type = Json::Type::Array; ++pos_; SkipWs();
    if (pos_ < text_.size() && text_[pos_] == ']') { ++pos_; return true; }
    for (;;) {
      Json item; if (!ParseValue(item)) return false; out.array.push_back(std::move(item)); SkipWs();
      if (pos_ >= text_.size()) return Fail("unterminated array");
      if (text_[pos_] == ']') { ++pos_; return true; }
      if (text_[pos_] != ',') return Fail("expected ',' or ']'");
      ++pos_;
    }
  }

  bool ParseObject(Json& out) {
    out.type = Json::Type::Object; ++pos_; SkipWs();
    if (pos_ < text_.size() && text_[pos_] == '}') { ++pos_; return true; }
    for (;;) {
      SkipWs();
      if (pos_ >= text_.size() || text_[pos_] != '"') return Fail("expected object key");
      std::string key; if (!ParseString(key)) return false;
      SkipWs(); if (pos_ >= text_.size() || text_[pos_] != ':') return Fail("expected ':'"); ++pos_;
      Json value; if (!ParseValue(value)) return false; out.object.emplace(std::move(key), std::move(value)); SkipWs();
      if (pos_ >= text_.size()) return Fail("unterminated object");
      if (text_[pos_] == '}') { ++pos_; return true; }
      if (text_[pos_] != ',') return Fail("expected ',' or '}'");
      ++pos_;
    }
  }

  const std::string& text_;
  size_t pos_ = 0;
  std::string error_;
};

bool GetString(const Json& object, const char* key, std::string& out, bool required, std::wstring* error, std::wstring& field_error) {
  auto it = object.object.find(key);
  if (it == object.object.end()) { if (required) field_error = L"missing required field"; return !required; }
  if (it->second.type != Json::Type::String) { field_error = L"field must be a string"; return false; }
  out = it->second.string; return true;
}

bool LoadDirArray(const Json& root, const char* key, std::vector<ManifestDir>& out, std::wstring& message) {
  auto it = root.object.find(key);
  if (it == root.object.end()) return true;
  if (it->second.type != Json::Type::Array) { message = L"allowed_dirs/writable_dirs must be an array"; return false; }
  for (const auto& item : it->second.array) {
    if (item.type != Json::Type::Object) { message = L"directory entry must be an object"; return false; }
    auto path_it = item.object.find("path"); auto access_it = item.object.find("access");
    if (path_it == item.object.end() || path_it->second.type != Json::Type::String || path_it->second.string.empty()) { message = L"directory entry needs a non-empty string path"; return false; }
    if (access_it == item.object.end() || access_it->second.type != Json::Type::String) { message = L"directory entry needs string access"; return false; }
    ManifestDir dir; dir.path = Widen(path_it->second.string); dir.access = access_it->second.string;
    out.push_back(std::move(dir));
  }
  return true;
}

}  // namespace

std::filesystem::path DefaultManifestDir() {
  wchar_t buffer[32768];
  const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer, 32768);
  if (length == 0 || length >= 32768) return {};
  return std::filesystem::path(std::wstring(buffer, length)) / L"CardKit" / L"providers";
}

bool LoadManifest(const std::filesystem::path& file, Manifest& out, std::wstring* error) {
  std::ifstream stream(file, std::ios::binary);
  if (!stream) { if (error) *error = L"cannot open manifest file"; return false; }
  std::ostringstream buffer; buffer << stream.rdbuf();
  std::string text = buffer.str();
  // Windows editors often save UTF-8 with BOM; skip it before JSON parsing.
  if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF && static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF) {
    text.erase(0, 3);
  }
  Json root; std::string parse_error; Parser parser(text);
  if (!parser.Parse(root, parse_error)) { if (error) *error = L"invalid JSON: " + Widen(parse_error); return false; }
  if (root.type != Json::Type::Object) { if (error) *error = L"manifest root must be an object"; return false; }

  Manifest manifest; std::wstring field_error;
  auto fail = [&](const char* field) { if (error) *error = std::wstring(L"manifest field '") + Widen(field) + L"': " + field_error; return false; };
  if (!GetString(root, "card_type", manifest.card_type, true, error, field_error)) return fail("card_type");
  if (manifest.card_type.empty()) { if (error) *error = L"manifest card_type must not be empty"; return false; }
  std::string exe_utf8;
  if (!GetString(root, "exe", exe_utf8, true, error, field_error)) return fail("exe");
  if (exe_utf8.empty()) { if (error) *error = L"manifest exe must not be empty"; return false; }
  manifest.exe = Widen(exe_utf8);
  if (!GetString(root, "appcontainer_name", manifest.appcontainer_name, false, error, field_error)) return fail("appcontainer_name");
  if (!GetString(root, "display_name", manifest.display_name, false, error, field_error)) return fail("display_name");
  if (!GetString(root, "version", manifest.version, false, error, field_error)) return fail("version");
  manifest.trust_policy_specified = root.object.find("trust_policy") != root.object.end();
  if (!GetString(root, "trust_policy", manifest.trust_policy, false, error, field_error)) return fail("trust_policy");
  if (manifest.trust_policy == "dev") { if (error) *error = L"manifest must not declare trust_policy=dev (dev is local user-only)"; return false; }
  if (manifest.trust_policy != "warn" && manifest.trust_policy != "strict") { if (error) *error = L"trust_policy must be warn or strict (or omitted)"; return false; }

  auto bool_field = [&](const char* key, bool& target) -> bool {
    auto it = root.object.find(key); if (it == root.object.end()) return true;
    if (it->second.type != Json::Type::Bool) { field_error = L"field must be boolean"; return false; }
    target = it->second.boolean; return true;
  };
  if (!bool_field("require_signature", manifest.require_signature)) return fail("require_signature");
  if (!bool_field("require_hash_match", manifest.require_hash_match)) return fail("require_hash_match");

  auto string_array = [&](const char* key, std::vector<std::string>& target) -> bool {
    auto it = root.object.find(key); if (it == root.object.end()) return true;
    if (it->second.type != Json::Type::Array) { field_error = L"field must be an array of strings"; return false; }
    for (const auto& item : it->second.array) { if (item.type != Json::Type::String) { field_error = L"array item must be string"; return false; } target.push_back(item.string); }
    return true;
  };
  if (!string_array("capabilities", manifest.capabilities)) return fail("capabilities");
  if (!string_array("trusted_hashes", manifest.trusted_hashes)) return fail("trusted_hashes");
  if (auto it = root.object.find("args"); it != root.object.end()) {
    if (it->second.type != Json::Type::Array) { if (error) *error = L"manifest args must be an array of strings"; return false; }
    for (const auto& item : it->second.array) {
      if (item.type != Json::Type::String) { if (error) *error = L"manifest args items must be strings"; return false; }
      manifest.args.push_back(Widen(item.string));
    }
  }

  if (auto it = root.object.find("sizes"); it != root.object.end()) {
    if (it->second.type != Json::Type::Array) { if (error) *error = L"manifest sizes must be an array"; return false; }
    for (const auto& size : it->second.array) {
      if (size.type != Json::Type::Array || size.array.size() != 2 || size.array[0].type != Json::Type::Number || size.array[1].type != Json::Type::Number) {
        if (error) *error = L"manifest sizes entries must be [w,h]"; return false;
      }
      manifest.sizes.emplace_back(static_cast<int>(size.array[0].number), static_cast<int>(size.array[1].number));
    }
  }
  std::wstring dir_error;
  if (!LoadDirArray(root, "allowed_dirs", manifest.allowed_dirs, dir_error)) { if (error) *error = dir_error; return false; }
  if (!LoadDirArray(root, "writable_dirs", manifest.writable_dirs, dir_error)) { if (error) *error = dir_error; return false; }
  manifest.source_file = file;
  out = std::move(manifest);
  return true;
}

ManifestStore::ManifestStore(std::filesystem::path directory) : directory_(std::move(directory)) {}

std::vector<Manifest> ManifestStore::Scan(std::vector<std::wstring>* warnings) const {
  std::vector<Manifest> result;
  std::error_code ec;
  if (!std::filesystem::exists(directory_, ec) || !std::filesystem::is_directory(directory_, ec)) return result;
  for (const auto& entry : std::filesystem::directory_iterator(directory_, ec)) {
    if (ec) break;
    if (!entry.is_regular_file(ec) || entry.path().extension() != L".json") continue;
    Manifest manifest; std::wstring error;
    if (!LoadManifest(entry.path(), manifest, &error)) {
      if (warnings) warnings->push_back(entry.path().wstring() + L": " + error);
      continue;
    }
    result.push_back(std::move(manifest));
  }
  std::sort(result.begin(), result.end(), [](const Manifest& a, const Manifest& b) {
    if (a.card_type != b.card_type) return a.card_type < b.card_type;
    return a.source_file.filename().wstring() < b.source_file.filename().wstring();
  });
  std::vector<Manifest> unique;
  unique.reserve(result.size());
  for (auto& manifest : result) {
    if (!unique.empty() && unique.back().card_type == manifest.card_type) {
      if (warnings) warnings->push_back(manifest.source_file.wstring() + L": duplicate card_type '" + Widen(manifest.card_type) + L"' ignored (kept " + unique.back().source_file.filename().wstring() + L")");
      continue;
    }
    unique.push_back(std::move(manifest));
  }
  return unique;
}

std::filesystem::path DefaultUserConfigPath() {
  const auto manifest_dir = DefaultManifestDir();
  if (manifest_dir.empty()) return {};
  return manifest_dir.parent_path() / L"config.json";
}

bool LoadUserConfig(const std::filesystem::path& file, UserConfig& out, std::wstring* error) {
  out = UserConfig{};
  if (file.empty()) return true;
  std::error_code ec;
  if (!std::filesystem::exists(file, ec)) return true;  // absent config is the normal first-run state
  std::ifstream stream(file, std::ios::binary);
  if (!stream) { if (error) *error = L"cannot open user config file"; return false; }
  std::ostringstream buffer; buffer << stream.rdbuf();
  std::string text = buffer.str();
  if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF && static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF) text.erase(0, 3);
  Json root; std::string parse_error; Parser parser(text);
  if (!parser.Parse(root, parse_error)) { if (error) *error = L"invalid user config JSON: " + Widen(parse_error); return false; }
  if (root.type != Json::Type::Object) { if (error) *error = L"user config root must be an object"; return false; }
  auto it = root.object.find("trust_policy");
  if (it == root.object.end()) return true;
  if (it->second.type != Json::Type::String) { if (error) *error = L"user config trust_policy must be a string"; return false; }
  const std::string& value = it->second.string;
  if (value != "dev" && value != "warn" && value != "strict") { if (error) *error = L"user config trust_policy must be dev, warn or strict"; return false; }
  out.has_trust_policy = true;
  out.trust_policy = value;
  return true;
}

TrustPolicyResolution ResolveTrustPolicy(const UserConfig& user, const Manifest& manifest) {
  if (user.has_trust_policy) return {user.trust_policy, "user-config"};
  if (manifest.trust_policy_specified) return {manifest.trust_policy, "manifest"};
  return {"warn", "default"};
}

}  // namespace cardkit::host::store
