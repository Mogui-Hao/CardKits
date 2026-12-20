// SPDX-License-Identifier: Apache-2.0
// MVP step 8: pre-launch provider integrity checks (PE, Authenticode, SHA-256, trust policy).
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <filesystem>
#include <iosfwd>
#include <vector>

namespace cardkit::host::integrity {

enum class SignatureStatus { Valid, Missing, Invalid, UntrustedRoot, Expired, Revoked, Unknown };
enum class Severity { Warning, High, Blocking };
enum class Decision { Allow, Warn, Block };

struct IntegrityFinding {
  std::string kind;
  Severity severity = Severity::Warning;
  std::wstring message;
  std::wstring expected;
  std::wstring actual;
};

struct IntegrityReport {
  bool file_readable = false;
  bool pe_valid = false;
  SignatureStatus signature = SignatureStatus::Missing;
  bool hash_provided = false;   // trusted_hashes was non-empty
  bool hash_match = false;
  std::wstring sha256_hex;
  bool cert_padding_check_enabled = false;
  std::string policy;           // effective policy: dev | warn | strict
  std::vector<IntegrityFinding> findings;
  Decision decision = Decision::Block;
  std::wstring file_path;
  std::wstring card_type;
};

const wchar_t* SignatureStatusName(SignatureStatus status) noexcept;

// Reads HKLM EnableCertPaddingCheck (both WOW6432Node and normal views); missing/0 means disabled (CVE-2013-3900 hint).
bool EnableCertPaddingCheckEnabled() noexcept;

// Runs read/PE/Authenticode/SHA-256 checks (read-only) and evaluates the effective policy.
IntegrityReport EvaluateIntegrity(const std::wstring& file_path,
                                  const std::vector<std::string>& trusted_hashes,
                                  bool require_signature,
                                  bool require_hash_match,
                                  const std::string& effective_policy,
                                  const std::wstring& card_type = L"");

// Allow -> true; Block -> false; Warn -> asks prompt (default reject if prompt is empty).
using IntegrityPrompt = std::function<bool(const IntegrityReport&)>;
bool AuthorizeLaunch(const IntegrityReport& report, const IntegrityPrompt& prompt = {});

// Minimal std MessageBox prompt (warning only; default button = Cancel). High-risk card-type typing is not implemented.
bool MessageBoxPrompt(const IntegrityReport& report);

// MVP warning UI core (testable console form): structured reasons, default cancel, high-risk requires typing
// report.card_type to continue; continue-once is never persisted. Continue writes an audit log line.
std::filesystem::path DefaultAuditLogPath();
void AppendIntegrityAuditLog(const IntegrityReport& report, const std::wstring& decision,
                             const std::filesystem::path& audit_path = {});
bool ConsoleWarningPrompt(const IntegrityReport& report, std::wistream& in, std::wostream& out,
                          const std::filesystem::path& audit_path = {});
bool ConsoleWarningPrompt(const IntegrityReport& report);

}  // namespace cardkit::host::integrity
