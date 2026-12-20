#include "integrity_check.h"

#include <windows.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace cardkit::host::integrity;

static int g_failures = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

int main() {
  wchar_t self_path[32768]; GetModuleFileNameW(nullptr, self_path, 32768);
  const std::wstring self = self_path;

  const auto unsigned_warn = EvaluateIntegrity(self, {}, false, false, "warn");
  CHECK(unsigned_warn.file_readable); CHECK(unsigned_warn.pe_valid); CHECK(unsigned_warn.signature == SignatureStatus::Missing);
  CHECK(unsigned_warn.decision == Decision::Warn);
  CHECK(AuthorizeLaunch(unsigned_warn, [](const IntegrityReport&) { return true; }));
  CHECK(!AuthorizeLaunch(unsigned_warn, [](const IntegrityReport&) { return false; }));
  CHECK(!AuthorizeLaunch(unsigned_warn));
  const auto unsigned_dev = EvaluateIntegrity(self, {}, false, false, "dev");
  CHECK(unsigned_dev.decision == Decision::Warn);
  const auto unsigned_strict = EvaluateIntegrity(self, {}, false, false, "strict");
  CHECK(unsigned_strict.decision == Decision::Block);

  const std::wstring sha = unsigned_warn.sha256_hex; CHECK(sha.size() == 64);
  { bool hex_ok = true; for (wchar_t c : sha) if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f'))) hex_ok = false; CHECK(hex_ok); }
  const auto match = EvaluateIntegrity(self, { std::string(sha.begin(), sha.end()) }, false, false, "warn");
  CHECK(match.hash_provided); CHECK(match.hash_match); CHECK(match.decision == Decision::Warn);
  const auto mismatch = EvaluateIntegrity(self, { std::string(64, '0') }, false, false, "warn");
  CHECK(mismatch.hash_provided); CHECK(!mismatch.hash_match); CHECK(mismatch.decision == Decision::Block);
  const auto mismatch_dev = EvaluateIntegrity(self, { std::string(64, '0') }, false, false, "dev");
  CHECK(mismatch_dev.decision == Decision::Warn);
  const auto req_sig = EvaluateIntegrity(self, { std::string(sha.begin(), sha.end()) }, true, false, "warn");
  CHECK(req_sig.decision == Decision::Block);
  const auto req_hash_empty = EvaluateIntegrity(self, {}, false, true, "warn");
  CHECK(req_hash_empty.decision == Decision::Block);

  // Invalid PE (plain text) is always blocked, even in dev.
  const std::filesystem::path temp = std::filesystem::temp_directory_path() / (L"cardkit-integrity-" + std::to_wstring(GetCurrentProcessId()) + L".txt");
  { std::ofstream out(temp, std::ios::binary); out << "this is not a PE file"; }
  const auto bad_pe = EvaluateIntegrity(temp.wstring(), {}, false, false, "dev");
  CHECK(bad_pe.file_readable); CHECK(!bad_pe.pe_valid); CHECK(bad_pe.decision == Decision::Block);
  std::filesystem::remove(temp);
  const auto missing = EvaluateIntegrity((std::filesystem::temp_directory_path() / L"cardkit-does-not-exist.exe").wstring(), {}, false, false, "dev");
  CHECK(!missing.file_readable); CHECK(missing.decision == Decision::Block);

  // A system signed executable should normally be Authenticode-valid (cache-only verification).
  wchar_t system_dir[32768]; GetSystemDirectoryW(system_dir, 32768);
  const std::wstring cmd = L"" CARDKIT_INTEGRITY_SIGNED_EXE "";
  const auto signed_report = EvaluateIntegrity(cmd, {}, false, false, "warn");
  std::printf("signed sample signature=%ls decision=%d findings=%zu\n", SignatureStatusName(signed_report.signature), (int)signed_report.decision, signed_report.findings.size());
  CHECK(signed_report.file_readable && signed_report.pe_valid);
  CHECK(signed_report.signature == SignatureStatus::Valid);
  CHECK(signed_report.decision == Decision::Allow);

  CHECK(std::wstring(SignatureStatusName(SignatureStatus::Missing)) == L"missing");
  { const bool padding = EnableCertPaddingCheckEnabled(); std::printf("EnableCertPaddingCheck=%d\n", (int)padding); }
  std::printf("integrity tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
