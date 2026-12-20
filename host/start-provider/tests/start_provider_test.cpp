// SPDX-License-Identifier: Apache-2.0
#include "start_provider.h"

#include <windows.h>
#include <sddl.h>
#include <userenv.h>

#include <cstdio>
#include <string>
#include <vector>

using cardkit::host::start_provider::StartProvider;
using cardkit::host::start_provider::StartProviderOptions;

static int g_failures = 0;
static int g_checks = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static bool RunAndWait(const std::wstring& command) {
  std::vector<wchar_t> buf(command.begin(), command.end()); buf.push_back(0);
  STARTUPINFOW si{}; si.cb = sizeof(si); PROCESS_INFORMATION pi{};
  if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) { std::printf("sign process create failed err=%lu cmd=%ls\n", GetLastError(), command.c_str()); return false; }
  WaitForSingleObject(pi.hProcess, 120000);
  DWORD code = 1; GetExitCodeProcess(pi.hProcess, &code);
  if (code != 0) std::printf("sign command exit=%lu cmd=%ls\n", code, command.c_str());
  CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
  return code == 0;
}

int main() {
  wchar_t exe_path[32768];
  const DWORD exe_len = GetModuleFileNameW(nullptr, exe_path, 32768);
  CHECK(exe_len > 0);
  std::wstring dir(exe_path, exe_len);
  const size_t slash = dir.find_last_of(L"\\/");
  if (slash != std::wstring::npos) dir.resize(slash);
  const std::wstring probe = dir + L"\\cardkit_start_provider_probe.exe";
  CHECK(GetFileAttributesW(probe.c_str()) != INVALID_FILE_ATTRIBUTES);
  if (GetFileAttributesW(probe.c_str()) == INVALID_FILE_ATTRIBUTES) { std::printf("missing probe helper: %ls\n", probe.c_str()); return 1; }

  StartProviderOptions options;
  options.appcontainer_name = L"cardkit.test.startprovider." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(GetTickCount64());
  options.command_line = L"\"" + probe + L"\" --sleep-ms 30000";
  options.working_directory = dir;
  options.allowed_read_execute_dirs.push_back(dir);
  std::wstring error;
  auto provider = StartProvider(options, &error);
  CHECK(provider != nullptr);
  if (!provider) { std::printf("StartProvider failed: %ls\n", error.c_str()); return 1; }

  CHECK(provider->pid() != 0);
  CHECK(!provider->appcontainer_sid().empty());
  CHECK(provider->appcontainer_sid().rfind(L"S-1-15-2-", 0) == 0);

  // Host-side check: the child token really is an AppContainer token.
  HANDLE token = nullptr;
  CHECK(OpenProcessToken(provider->process_handle(), TOKEN_QUERY, &token) != FALSE);
  DWORD is_appcontainer = 0, returned = 0;
  CHECK(GetTokenInformation(token, TokenIsAppContainer, &is_appcontainer, sizeof(is_appcontainer), &returned) != FALSE);
  CHECK(is_appcontainer != 0);
  if (token) CloseHandle(token);

  // Still running before Close; duplicate a handle so we can observe the Job Object kill after reset().
  CHECK(WaitForSingleObject(provider->process_handle(), 100) == WAIT_TIMEOUT);
  HANDLE watch = nullptr;
  CHECK(DuplicateHandle(GetCurrentProcess(), provider->process_handle(), GetCurrentProcess(), &watch, SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, 0) != FALSE);
  provider.reset();  // Closing the KILL_ON_JOB_CLOSE Job Object must terminate the suspended-AppContainer child.
  CHECK(watch != nullptr);
  if (watch) { CHECK(WaitForSingleObject(watch, 4000) == WAIT_OBJECT_0); CloseHandle(watch); }

  // ---- manifest -> CLI mapping + AppContainer SID + pipe SDDL ----
  {
    const std::wstring sddl_name = L"cardkit.test.sddl." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(GetTickCount64());
    std::wstring sddl_error;
    const std::wstring sid = cardkit::host::start_provider::EnsureAppContainerSid(sddl_name, &sddl_error);
    CHECK(!sid.empty()); CHECK(sid.rfind(L"S-1-15-2-", 0) == 0);
    const std::wstring sddl = cardkit::host::start_provider::BuildPipeSddl(sid, &sddl_error);
    CHECK(!sddl.empty()); CHECK(sddl.find(sid) != std::wstring::npos); CHECK(sddl.find(L"SY") != std::wstring::npos);
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    CHECK(ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &descriptor, nullptr) != FALSE);
    if (descriptor) LocalFree(descriptor);
    DeleteAppContainerProfile(sddl_name.c_str());

    cardkit::host::store::Manifest manifest;
    manifest.card_type = "com.example.probe";
    manifest.exe = probe;
    manifest.args = { L"--sleep-ms", L"30000" };
    manifest.appcontainer_name = "cardkit.test.manifest." + std::to_string(GetCurrentProcessId()) + "." + std::to_string(GetTickCount64());
    cardkit::host::store::ManifestDir allowed; allowed.path = dir; allowed.access = "RX";
    manifest.allowed_dirs.push_back(allowed);
    const std::wstring command = cardkit::host::start_provider::BuildProviderCommandLine(manifest, L"\\\\.\\pipe\\cardkit.test", L"token-1");
    CHECK(command.find(L"\"--sleep-ms\"") != std::wstring::npos);
    CHECK(command.find(L"--pipe-name") != std::wstring::npos);
    CHECK(command.find(L"token-1") != std::wstring::npos);
    std::wstring manifest_error;
    cardkit::host::store::UserConfig no_user_config;
    bool prompt_called = false;
    auto denied = cardkit::host::start_provider::StartProviderFromManifestChecked(manifest, L"\\\\.\\pipe\\cardkit.test", L"token-1", no_user_config, [&](const cardkit::host::integrity::IntegrityReport& r) { prompt_called = r.decision == cardkit::host::integrity::Decision::Warn; return false; }, &manifest_error);
    CHECK(denied == nullptr); CHECK(prompt_called); CHECK(!manifest_error.empty());
    auto manifest_provider = cardkit::host::start_provider::StartProviderFromManifestChecked(manifest, L"\\\\.\\pipe\\cardkit.test", L"token-1", no_user_config, [](const cardkit::host::integrity::IntegrityReport&) { return true; }, &manifest_error);
    CHECK(manifest_provider != nullptr);
    if (manifest_provider) {
      HANDLE watch = nullptr;
      CHECK(DuplicateHandle(GetCurrentProcess(), manifest_provider->process_handle(), GetCurrentProcess(), &watch, SYNCHRONIZE, FALSE, 0) != FALSE);
      manifest_provider.reset();
      if (watch) { CHECK(WaitForSingleObject(watch, 4000) == WAIT_OBJECT_0); CloseHandle(watch); }
    } else {
      std::printf("StartProviderFromManifest failed: %ls\n", manifest_error.c_str());
    }
  }

  // ---- Self-signed dev certificate + sign tool -> integrity Allow path (full E2E for signed probe) ----
  {
    const std::filesystem::path temp_dir = std::filesystem::temp_directory_path() / (L"cardkit-signed-probe-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    std::error_code ec; std::filesystem::create_directories(temp_dir, ec);
    const std::wstring signed_probe = (temp_dir / L"probe-signed.exe").wstring();
    CHECK(CopyFileW(probe.c_str(), signed_probe.c_str(), FALSE) != FALSE);
    wchar_t pwshexe[32768];
    DWORD pwshexe_len = SearchPathW(nullptr, L"pwsh.exe", nullptr, 32768, pwshexe, nullptr);
    if (pwshexe_len == 0) pwshexe_len = SearchPathW(nullptr, L"powershell.exe", nullptr, 32768, pwshexe, nullptr);
    CHECK(pwshexe_len > 0);
    const std::wstring ps = pwshexe_len > 0 ? std::wstring(pwshexe, pwshexe_len) : L"powershell.exe";
    const std::wstring sign_cmd = L"\"" + ps + L"\" -NoProfile -ExecutionPolicy Bypass -File \"" + std::filesystem::path(CARDKIT_SIGN_DEV_SCRIPT).wstring() + L"\" -FilePath \"" + signed_probe + L"\"";
    CHECK(RunAndWait(sign_cmd));
    const auto signed_report = cardkit::host::integrity::EvaluateIntegrity(signed_probe, {}, false, false, "warn", L"com.example.probe");
    CHECK(signed_report.signature == cardkit::host::integrity::SignatureStatus::Valid);
    CHECK(signed_report.decision == cardkit::host::integrity::Decision::Allow);
    CHECK(signed_report.findings.empty());
    cardkit::host::store::Manifest signed_manifest;
    signed_manifest.card_type = "com.example.signed.probe";
    signed_manifest.exe = signed_probe;
    signed_manifest.args = { L"--sleep-ms", L"30000" };
    signed_manifest.appcontainer_name = "cardkit.test.signedprobe." + std::to_string(GetCurrentProcessId()) + "." + std::to_string(GetTickCount64());
    cardkit::host::store::ManifestDir signed_dir; signed_dir.path = temp_dir.wstring(); signed_dir.access = "RX";
    signed_manifest.allowed_dirs.push_back(signed_dir);
    std::wstring signed_error;
    auto signed_provider = cardkit::host::start_provider::StartProviderFromManifest(signed_manifest, L"\\\\.\\pipe\\cardkit.signed", L"token-signed", &signed_error);
    CHECK(signed_provider != nullptr);
    if (signed_provider) {
      HANDLE watch = nullptr;
      CHECK(DuplicateHandle(GetCurrentProcess(), signed_provider->process_handle(), GetCurrentProcess(), &watch, SYNCHRONIZE, FALSE, 0) != FALSE);
      signed_provider.reset();
      if (watch) { CHECK(WaitForSingleObject(watch, 4000) == WAIT_OBJECT_0); CloseHandle(watch); }
    } else { std::printf("signed StartProvider failed: %ls\n", signed_error.c_str()); }
    const std::wstring cleanup_cmd = L"\"" + ps + L"\" -NoProfile -ExecutionPolicy Bypass -File \"" + std::filesystem::path(CARDKIT_SIGN_DEV_SCRIPT).wstring() + L"\" -Cleanup";
    CHECK(RunAndWait(cleanup_cmd));
    std::filesystem::remove_all(temp_dir, ec);
  }

  std::printf("start provider tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
