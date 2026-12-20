// SPDX-License-Identifier: Apache-2.0
#include "integrity_check.h"

#include <windows.h>
#include <bcrypt.h>
#include <softpub.h>
#include <wintrust.h>

#include <cstdio>
#include <cctype>
#include <cwctype>
#include <ctime>
#include <algorithm>
#include <iostream>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <vector>

namespace cardkit::host::integrity {
namespace {

bool CheckPe(const std::wstring& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  IMAGE_DOS_HEADER dos{};
  in.read(reinterpret_cast<char*>(&dos), sizeof(dos));
  if (!in || dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew <= 0) return false;
  in.seekg(0, std::ios::end);
  const std::streamoff file_size = in.tellg();
  if (file_size <= static_cast<std::streamoff>(dos.e_lfanew) || dos.e_lfanew > 0x40000000) return false;
  in.seekg(dos.e_lfanew, std::ios::beg);
  DWORD signature = 0;
  in.read(reinterpret_cast<char*>(&signature), sizeof(signature));
  if (!in || signature != IMAGE_NT_SIGNATURE) return false;
  IMAGE_FILE_HEADER file{};
  in.read(reinterpret_cast<char*>(&file), sizeof(file));
  if (!in) return false;
  if ((file.Characteristics & IMAGE_FILE_EXECUTABLE_IMAGE) == 0) return false;
  if (file.Characteristics & IMAGE_FILE_DLL) return false;
  if (file.SizeOfOptionalHeader < sizeof(IMAGE_OPTIONAL_HEADER32)) return false;
  const std::streamoff optional_start = in.tellg();
  const std::streamoff optional_end = optional_start + file.SizeOfOptionalHeader;
  if (optional_end > file_size) return false;
  WORD magic = 0;
  in.read(reinterpret_cast<char*>(&magic), sizeof(magic));
  if (magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC && magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return false;
  WORD subsystem = 0; DWORD size_of_image = 0;
  if (magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
    IMAGE_OPTIONAL_HEADER64 opt{};
    in.seekg(optional_start, std::ios::beg);
    in.read(reinterpret_cast<char*>(&opt), sizeof(opt));
    if (!in) return false;
    subsystem = opt.Subsystem; size_of_image = opt.SizeOfImage;
  } else {
    IMAGE_OPTIONAL_HEADER32 opt{};
    in.seekg(optional_start, std::ios::beg);
    in.read(reinterpret_cast<char*>(&opt), sizeof(opt));
    if (!in) return false;
    subsystem = opt.Subsystem; size_of_image = opt.SizeOfImage;
  }
  if (subsystem != IMAGE_SUBSYSTEM_WINDOWS_CUI && subsystem != IMAGE_SUBSYSTEM_WINDOWS_GUI) return false;
  if (size_of_image == 0) return false;
  const std::streamoff section_table = optional_end;
  if (section_table + static_cast<std::streamoff>(file.NumberOfSections) * sizeof(IMAGE_SECTION_HEADER) > file_size) return false;
  in.seekg(section_table, std::ios::beg);
  for (WORD i = 0; i < file.NumberOfSections; ++i) {
    IMAGE_SECTION_HEADER section{};
    in.read(reinterpret_cast<char*>(&section), sizeof(section));
    if (!in) return false;
    if (section.SizeOfRawData > 0) {
      const uint64_t end = static_cast<uint64_t>(section.PointerToRawData) + section.SizeOfRawData;
      if (end > static_cast<uint64_t>(file_size)) return false;
    }
  }
  return true;
}

SignatureStatus CheckAuthenticode(const std::wstring& path) {
  WINTRUST_FILE_INFO file{};
  file.cbStruct = sizeof(file);
  file.pcwszFilePath = path.c_str();
  WINTRUST_DATA data{};
  data.cbStruct = sizeof(data);
  data.dwUIChoice = WTD_UI_NONE;
  data.fdwRevocationChecks = WTD_REVOKE_NONE;
  data.dwUnionChoice = WTD_CHOICE_FILE;
  data.pFile = &file;
  data.dwStateAction = WTD_STATEACTION_VERIFY;
  data.dwProvFlags = 0;
  GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
  LONG status = WinVerifyTrust(nullptr, &action, &data);
  data.dwStateAction = WTD_STATEACTION_CLOSE;
  WinVerifyTrust(nullptr, &action, &data);
  if (status == ERROR_SUCCESS) return SignatureStatus::Valid;
  switch (static_cast<DWORD>(status)) {
    case TRUST_E_NOSIGNATURE: case TRUST_E_SUBJECT_FORM_UNKNOWN: case TRUST_E_PROVIDER_UNKNOWN:
      return SignatureStatus::Missing;
    case CERT_E_EXPIRED: return SignatureStatus::Expired;
    case CERT_E_REVOKED: return SignatureStatus::Revoked;
    case CERT_E_UNTRUSTEDROOT: case CERT_E_UNTRUSTEDTESTROOT: case CERT_E_CHAINING:
      return SignatureStatus::UntrustedRoot;
    case TRUST_E_BAD_DIGEST: return SignatureStatus::Invalid;
    default: return SignatureStatus::Unknown;
  }
}

bool ComputeSha256(const std::wstring& path, std::wstring& hex) {
  BCRYPT_ALG_HANDLE alg = nullptr;
  BCRYPT_HASH_HANDLE hash = nullptr;
  if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return false;
  DWORD object_length = 0, result_length = 0;
  BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&object_length), sizeof(object_length), &result_length, 0);
  std::vector<UCHAR> object(object_length);
  bool ok = BCryptCreateHash(alg, &hash, object.data(), object_length, nullptr, 0, 0) >= 0;
  if (ok) {
    std::ifstream in(path, std::ios::binary);
    char buffer[65536];
    while (in.good()) {
      in.read(buffer, sizeof(buffer));
      const std::streamsize got = in.gcount();
      if (got > 0 && BCryptHashData(hash, reinterpret_cast<PUCHAR>(buffer), static_cast<ULONG>(got), 0) < 0) { ok = false; break; }
    }
    if (in.bad()) ok = false;
  }
  UCHAR digest[32]{};
  if (ok) ok = BCryptFinishHash(hash, digest, sizeof(digest), 0) >= 0;
  if (hash) BCryptDestroyHash(hash);
  BCryptCloseAlgorithmProvider(alg, 0);
  if (!ok) return false;
  std::wostringstream out;
  for (UCHAR byte : digest) out << std::hex << std::setw(2) << std::setfill(L'0') << static_cast<unsigned>(byte);
  hex = out.str();
  return true;
}

void Add(IntegrityReport& report, const char* kind, Severity severity, const std::wstring& message, const std::wstring& expected = L"", const std::wstring& actual = L"") {
  IntegrityFinding finding; finding.kind = kind; finding.severity = severity; finding.message = message; finding.expected = expected; finding.actual = actual;
  report.findings.push_back(std::move(finding));
}

}  // namespace

bool EnableCertPaddingCheckEnabled() noexcept {
  bool both = true;
  for (const wchar_t* subkey : { L"SOFTWARE\\Microsoft\\Cryptography\\Wintrust\\Config", L"SOFTWARE\\WOW6432Node\\Microsoft\\Cryptography\\Wintrust\\Config" }) {
    DWORD value = 0, size = sizeof(value), type = 0;
    const LONG result = RegGetValueW(HKEY_LOCAL_MACHINE, subkey, L"EnableCertPaddingCheck", RRF_RT_REG_DWORD, &type, &value, &size);
    if (result != ERROR_SUCCESS || value != 1) both = false;
  }
  return both;
}

const wchar_t* SignatureStatusName(SignatureStatus status) noexcept {
  switch (status) {
    case SignatureStatus::Valid: return L"valid";
    case SignatureStatus::Missing: return L"missing";
    case SignatureStatus::Invalid: return L"invalid";
    case SignatureStatus::UntrustedRoot: return L"untrusted-root";
    case SignatureStatus::Expired: return L"expired";
    case SignatureStatus::Revoked: return L"revoked";
    default: return L"unknown";
  }
}

IntegrityReport EvaluateIntegrity(const std::wstring& file_path, const std::vector<std::string>& trusted_hashes,
                                  bool require_signature, bool require_hash_match,
                                  const std::string& effective_policy, const std::wstring& card_type) {
  IntegrityReport report; report.file_path = file_path; report.card_type = card_type; report.policy = effective_policy;
  std::ifstream probe(file_path, std::ios::binary);
  report.file_readable = probe.good();
  if (!report.file_readable) { Add(report, "file-unreadable", Severity::Blocking, L"Provider executable is missing or unreadable"); report.decision = Decision::Block; return report; }
  report.pe_valid = CheckPe(file_path);
  if (!report.pe_valid) { Add(report, "pe-invalid", Severity::Blocking, L"Provider executable is not a valid PE image"); report.decision = Decision::Block; return report; }

  report.cert_padding_check_enabled = EnableCertPaddingCheckEnabled();
  report.signature = CheckAuthenticode(file_path);
  const bool signature_ok = report.signature == SignatureStatus::Valid;
  if (report.signature == SignatureStatus::Missing) Add(report, "signature-missing", Severity::Warning, L"Provider executable has no Authenticode signature");
  else if (report.signature == SignatureStatus::Expired) Add(report, "signature-expired", Severity::Warning, L"Provider signing certificate is expired");
  else if (report.signature == SignatureStatus::Revoked) Add(report, "signature-revoked", Severity::High, L"Provider signing certificate is revoked");
  else if (report.signature != SignatureStatus::Valid) Add(report, "signature-invalid", Severity::Warning, L"Provider Authenticode signature is not valid/trusted");
  if (require_signature && !signature_ok) Add(report, "signature-required", Severity::High, L"Manifest requires a valid signature");

  report.hash_provided = !trusted_hashes.empty();
  if (!ComputeSha256(file_path, report.sha256_hex)) { Add(report, "hash-error", Severity::High, L"Failed to compute SHA-256"); }
  else if (report.hash_provided) {
    for (const auto& expected : trusted_hashes) {
      std::string lower = expected; for (auto& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      std::wstring expected_w(lower.begin(), lower.end());
      if (lower == std::string(report.sha256_hex.begin(), report.sha256_hex.end())) { report.hash_match = true; break; }
    }
    if (!report.hash_match) Add(report, "hash-mismatch", Severity::Warning, L"SHA-256 does not match manifest trusted_hashes", L"", report.sha256_hex);
  } else if (require_hash_match) {
    Add(report, "hash-required-but-empty", Severity::High, L"Manifest requires hash match but trusted_hashes is empty");
  }
  if (!signature_ok && report.hash_provided && !report.hash_match && report.signature != SignatureStatus::Expired && report.signature != SignatureStatus::Revoked) {
    Add(report, "unsigned-hash-mismatch", Severity::High, L"Signature missing/invalid AND hash does not match manifest");
  }

  bool any_high = false, any_warning = false;
  for (const auto& f : report.findings) { if (f.severity == Severity::High || f.severity == Severity::Blocking) any_high = true; else any_warning = true; }
  if (effective_policy == "strict") report.decision = report.findings.empty() ? Decision::Allow : Decision::Block;
  else if (effective_policy == "dev") report.decision = any_warning || any_high ? Decision::Warn : Decision::Allow;
  else report.decision = any_high ? Decision::Block : (any_warning ? Decision::Warn : Decision::Allow);
  return report;
}

bool AuthorizeLaunch(const IntegrityReport& report, const IntegrityPrompt& prompt) {
  if (report.decision == Decision::Allow) return true;
  if (report.decision == Decision::Block) return false;
  if (!prompt) return false;
  return prompt(report);
}

bool MessageBoxPrompt(const IntegrityReport& report) {
  std::wstring text = L"Provider executable failed integrity checks.\n\n";
  for (const auto& f : report.findings) text += L"- " + f.message + L"\n";
  text += L"\nFile: " + report.file_path + L"\nContinue for this launch only?";
  return MessageBoxW(nullptr, text.c_str(), L"CardKit Provider Integrity Warning", MB_ICONWARNING | MB_OKCANCEL | MB_DEFBUTTON2) == IDOK;
}

std::filesystem::path DefaultAuditLogPath() {
  wchar_t buffer[32768];
  const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer, 32768);
  if (length == 0 || length >= 32768) return {};
  return std::filesystem::path(std::wstring(buffer, length)) / L"CardKit" / L"logs" / L"integrity.log";
}

namespace {
std::string ToUtf8(const std::wstring& wide) {
  if (wide.empty()) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
  std::string out(static_cast<size_t>(n > 0 ? n : 0), '\0');
  if (n > 0) WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), n, nullptr, nullptr);
  return out;
}
std::string JsonEscape(const std::string& s) {
  std::string out;
  for (char c : s) { if (c == '\\' || c == '"') out.push_back('\\'); if (c == '\n' || c == '\r') out.push_back(' '); else out.push_back(c); }
  return out;
}
}

void AppendIntegrityAuditLog(const IntegrityReport& report, const std::wstring& decision, const std::filesystem::path& audit_path) {
  const auto path = audit_path.empty() ? DefaultAuditLogPath() : audit_path;
  if (path.empty()) return;
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  std::ofstream out(path, std::ios::binary | std::ios::app);
  if (!out) return;
  std::time_t now = std::time(nullptr);
  std::tm local{};
  localtime_s(&local, &now);
  char time_buffer[32];
  std::strftime(time_buffer, sizeof(time_buffer), "%Y-%m-%dT%H:%M:%S", &local);
  std::string line = "{\"time\":\"" + std::string(time_buffer) + "\",\"decision\":\"" + ToUtf8(decision) + "\",\"card_type\":\"" + JsonEscape(ToUtf8(report.card_type)) + "\",\"exe\":\"" + JsonEscape(ToUtf8(report.file_path)) + "\",\"policy\":\"" + JsonEscape(report.policy) + "\",\"signature\":\"" + JsonEscape(ToUtf8(SignatureStatusName(report.signature))) + "\",\"sha256\":\"" + JsonEscape(ToUtf8(report.sha256_hex)) + "\",\"findings\":[";
  for (size_t i = 0; i < report.findings.size(); ++i) { if (i) line += ","; line += "\"" + JsonEscape(report.findings[i].kind) + "\""; }
  line += "]}\n";
  out.write(line.data(), static_cast<std::streamsize>(line.size()));
}

bool ConsoleWarningPrompt(const IntegrityReport& report, std::wistream& in, std::wostream& out, const std::filesystem::path& audit_path) {
  if (report.decision == Decision::Allow) return true;
  if (report.decision == Decision::Block) return false;
  bool high_risk = false;
  for (const auto& f : report.findings) if (f.severity == Severity::High) high_risk = true;
  out << L"CardKit Provider integrity warning\n";
  for (const auto& f : report.findings) out << L"  - [" << (f.severity == Severity::High ? L"HIGH" : (f.severity == Severity::Blocking ? L"BLOCK" : L"warn")) << L"] " << f.message << L"\n";
  out << L"  file: " << report.file_path << L"\n  card_type: " << report.card_type << L"\n  policy: " << std::wstring(report.policy.begin(), report.policy.end()) << L"\n";
  if (high_risk) {
    out << L"High risk. Type the card_type to continue (anything else cancels): ";
    std::wstring line; std::getline(in, line);
    while (!line.empty() && (line.back() == L'\r' || line.back() == L' ' || line.back() == L'\t')) line.pop_back();
    if (line.empty() || line != report.card_type) return false;
  } else {
    out << L"Continue for this launch only? [y/N]: ";
    std::wstring line; std::getline(in, line);
    std::wstring lower;
    for (wchar_t c : line) lower.push_back(static_cast<wchar_t>(std::towlower(c)));
    if (lower != L"y" && lower != L"yes") return false;
  }
  AppendIntegrityAuditLog(report, L"continue_once", audit_path);
  return true;
}

bool ConsoleWarningPrompt(const IntegrityReport& report) {
  return ConsoleWarningPrompt(report, std::wcin, std::wcout);
}

}  // namespace cardkit::host::integrity
