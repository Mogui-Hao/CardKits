// SPDX-License-Identifier: Apache-2.0
#include "start_provider.h"

#include <aclapi.h>
#include <sddl.h>
#include <userenv.h>

#include <cstdio>
#include <filesystem>
#include <cstring>
#include <vector>

namespace cardkit::host::start_provider {
namespace {

std::wstring ErrorText(const wchar_t* what, DWORD code) {
  wchar_t buffer[256];
  swprintf_s(buffer, L"%s (error=%lu)", what, static_cast<unsigned long>(code));
  return buffer;
}

bool GrantDirectory(const std::wstring& path, PSID sid, DWORD access_mask, std::wstring* error) {
  PSECURITY_DESCRIPTOR sd = nullptr;
  PACL old_dacl = nullptr;
  DWORD err = GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &old_dacl, nullptr, &sd);
  if (err != ERROR_SUCCESS) { if (error) *error = ErrorText(L"GetNamedSecurityInfoW failed", err) + L" path=" + path; return false; }
  EXPLICIT_ACCESSW ea{};
  ea.grfAccessPermissions = access_mask;
  ea.grfAccessMode = GRANT_ACCESS;
  ea.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
  ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
  ea.Trustee.TrusteeType = TRUSTEE_IS_UNKNOWN;
  ea.Trustee.ptstrName = reinterpret_cast<LPWSTR>(sid);
  PACL new_dacl = nullptr;
  err = SetEntriesInAclW(1, &ea, old_dacl, &new_dacl);
  if (err == ERROR_SUCCESS) {
    err = SetNamedSecurityInfoW(const_cast<LPWSTR>(path.c_str()), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, new_dacl, nullptr);
  }
  if (new_dacl) LocalFree(new_dacl);
  if (sd) LocalFree(sd);
  if (err != ERROR_SUCCESS) { if (error) *error = ErrorText(L"SetNamedSecurityInfoW(grant) failed", err) + L" path=" + path; return false; }
  return true;
}

bool RevokeDirectory(const std::wstring& path, PSID sid) {
  PSECURITY_DESCRIPTOR sd = nullptr;
  PACL old_dacl = nullptr;
  DWORD err = GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &old_dacl, nullptr, &sd);
  if (err != ERROR_SUCCESS) return false;
  EXPLICIT_ACCESSW ea{};
  ea.grfAccessMode = REVOKE_ACCESS;
  ea.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
  ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
  ea.Trustee.TrusteeType = TRUSTEE_IS_UNKNOWN;
  ea.Trustee.ptstrName = reinterpret_cast<LPWSTR>(sid);
  PACL new_dacl = nullptr;
  err = SetEntriesInAclW(1, &ea, old_dacl, &new_dacl);
  if (err == ERROR_SUCCESS) {
    err = SetNamedSecurityInfoW(const_cast<LPWSTR>(path.c_str()), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, new_dacl, nullptr);
  }
  if (new_dacl) LocalFree(new_dacl);
  if (sd) LocalFree(sd);
  return err == ERROR_SUCCESS;
}

}  // namespace

StartedProvider::~StartedProvider() { Close(); }

void StartedProvider::Close() {
  if (job_) { CloseHandle(job_); job_ = nullptr; }  // KILL_ON_JOB_CLOSE terminates the Provider
  if (process_) { WaitForSingleObject(process_, 2000); CloseHandle(process_); process_ = nullptr; }
  if (thread_) { CloseHandle(thread_); thread_ = nullptr; }
  PSID sid = nullptr;
  if (!sid_string_.empty() && ConvertStringSidToSidW(sid_string_.c_str(), &sid)) {
    for (const auto& dir : granted_dirs_) RevokeDirectory(dir, sid);
    LocalFree(sid);
  }
  if (owns_profile_ && !appcontainer_name_.empty()) DeleteAppContainerProfile(appcontainer_name_.c_str());
  granted_dirs_.clear();
  sid_string_.clear();
  appcontainer_name_.clear();
  owns_profile_ = false;
}

std::unique_ptr<StartedProvider> StartProvider(const StartProviderOptions& options, std::wstring* error) {
  if (options.appcontainer_name.empty()) { if (error) *error = L"appcontainer_name is required"; return nullptr; }
  if (options.command_line.empty()) { if (error) *error = L"command_line is required"; return nullptr; }

  PSID sid = nullptr;
  HRESULT hr = CreateAppContainerProfile(options.appcontainer_name.c_str(), L"CardKit Provider", L"CardKit Provider", nullptr, 0, &sid);
  bool owns_profile = false;
  if (SUCCEEDED(hr)) {
    owns_profile = true;
  } else if (hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)) {
    hr = DeriveAppContainerSidFromAppContainerName(options.appcontainer_name.c_str(), &sid);
  }
  if (FAILED(hr) || sid == nullptr) { if (error) *error = L"CreateAppContainerProfile/DeriveAppContainerSid failed"; return nullptr; }

  LPWSTR sid_text = nullptr;
  if (!ConvertSidToStringSidW(sid, &sid_text)) { if (error) *error = ErrorText(L"ConvertSidToStringSidW failed", GetLastError()); FreeSid(sid); if (owns_profile) DeleteAppContainerProfile(options.appcontainer_name.c_str()); return nullptr; }
  std::wstring sid_string(sid_text);
  LocalFree(sid_text);

  auto provider = std::make_unique<StartedProvider>();
  provider->appcontainer_name_ = options.appcontainer_name;
  provider->sid_string_ = sid_string;
  provider->owns_profile_ = owns_profile;

  // Grant RX / M recursively to the AppContainer SID (direct Win32 ACL APIs, no shell).
  for (const auto& dir : options.allowed_read_execute_dirs) {
    if (!GrantDirectory(dir, sid, GENERIC_READ | GENERIC_EXECUTE, error)) { for (const auto& g : provider->granted_dirs_) RevokeDirectory(g, sid); FreeSid(sid); if (owns_profile) DeleteAppContainerProfile(options.appcontainer_name.c_str()); return nullptr; }
    provider->granted_dirs_.push_back(dir);
  }
  for (const auto& dir : options.writable_dirs) {
    if (!GrantDirectory(dir, sid, GENERIC_READ | GENERIC_WRITE | GENERIC_EXECUTE | DELETE, error)) { for (const auto& g : provider->granted_dirs_) RevokeDirectory(g, sid); FreeSid(sid); if (owns_profile) DeleteAppContainerProfile(options.appcontainer_name.c_str()); return nullptr; }
    provider->granted_dirs_.push_back(dir);
  }

  SIZE_T attr_size = 0;
  InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_size);
  std::vector<BYTE> attr_buffer(attr_size);
  auto* attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_buffer.data());
  if (!InitializeProcThreadAttributeList(attrs, 1, 0, &attr_size)) { if (error) *error = ErrorText(L"InitializeProcThreadAttributeList failed", GetLastError()); for (const auto& g : provider->granted_dirs_) RevokeDirectory(g, sid); FreeSid(sid); if (owns_profile) DeleteAppContainerProfile(options.appcontainer_name.c_str()); return nullptr; }
  SECURITY_CAPABILITIES sc{};
  sc.AppContainerSid = sid;
  sc.Capabilities = nullptr; sc.CapabilityCount = 0; sc.Reserved = 0;
  if (!UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES, &sc, sizeof(sc), nullptr, nullptr)) { if (error) *error = ErrorText(L"UpdateProcThreadAttribute failed", GetLastError()); DeleteProcThreadAttributeList(attrs); for (const auto& g : provider->granted_dirs_) RevokeDirectory(g, sid); FreeSid(sid); if (owns_profile) DeleteAppContainerProfile(options.appcontainer_name.c_str()); return nullptr; }

  HANDLE log_handle = INVALID_HANDLE_VALUE;
  HANDLE nul_handle = INVALID_HANDLE_VALUE;
  SECURITY_ATTRIBUTES inherit_sa{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
  STARTUPINFOEXW startup{};
  startup.StartupInfo.cb = sizeof(startup);
  startup.lpAttributeList = attrs;
  if (!options.log_path.empty()) {
    log_handle = CreateFileW(options.log_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit_sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    nul_handle = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit_sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (log_handle != INVALID_HANDLE_VALUE) {
      startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
      startup.StartupInfo.hStdOutput = log_handle;
      startup.StartupInfo.hStdError = log_handle;
      startup.StartupInfo.hStdInput = nul_handle != INVALID_HANDLE_VALUE ? nul_handle : nullptr;
    }
  }
  std::vector<wchar_t> command(options.command_line.begin(), options.command_line.end()); command.push_back(0);
  PROCESS_INFORMATION process{};
  const wchar_t* working_directory = options.working_directory.empty() ? nullptr : options.working_directory.c_str();
  const BOOL created = CreateProcessW(nullptr, command.data(), nullptr, nullptr, log_handle != INVALID_HANDLE_VALUE,
      CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, nullptr, working_directory, &startup.StartupInfo, &process);
  const DWORD create_error = GetLastError();
  if (log_handle != INVALID_HANDLE_VALUE) CloseHandle(log_handle);
  if (nul_handle != INVALID_HANDLE_VALUE) CloseHandle(nul_handle);
  DeleteProcThreadAttributeList(attrs);
  FreeSid(sid);
  if (!created) { if (error) *error = ErrorText(L"CreateProcessW(AppContainer) failed", create_error); for (const auto& g : provider->granted_dirs_) { PSID s2 = nullptr; if (ConvertStringSidToSidW(sid_string.c_str(), &s2)) { RevokeDirectory(g, s2); LocalFree(s2); } } if (owns_profile) DeleteAppContainerProfile(options.appcontainer_name.c_str()); return nullptr; }

  HANDLE job = CreateJobObjectW(nullptr, nullptr);
  bool ok = job != nullptr;
  if (ok) {
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    ok = SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)) != FALSE;
  }
  if (ok) ok = AssignProcessToJobObject(job, process.hProcess) != FALSE;
  if (!ok) {
    if (error) *error = ErrorText(L"Job Object setup/AssignProcessToJobObject failed", GetLastError());
    TerminateProcess(process.hProcess, 1);
    WaitForSingleObject(process.hProcess, 2000);
    if (job) CloseHandle(job);
    CloseHandle(process.hThread); CloseHandle(process.hProcess);
    PSID s2 = nullptr; if (ConvertStringSidToSidW(sid_string.c_str(), &s2)) { for (const auto& g : provider->granted_dirs_) RevokeDirectory(g, s2); LocalFree(s2); }
    if (owns_profile) DeleteAppContainerProfile(options.appcontainer_name.c_str());
    return nullptr;
  }
  provider->job_ = job;
  provider->process_ = process.hProcess;
  provider->thread_ = process.hThread;
  provider->pid_ = process.dwProcessId;
  if (ResumeThread(process.hThread) == static_cast<DWORD>(-1)) {
    if (error) *error = ErrorText(L"ResumeThread failed", GetLastError());
    provider->Close();
    return nullptr;
  }
  return provider;
}

std::wstring EnsureAppContainerSid(const std::wstring& appcontainer_name, std::wstring* error) {
  if (appcontainer_name.empty()) { if (error) *error = L"appcontainer_name is required"; return {}; }
  PSID sid = nullptr;
  HRESULT hr = CreateAppContainerProfile(appcontainer_name.c_str(), L"CardKit Provider", L"CardKit Provider", nullptr, 0, &sid);
  if (FAILED(hr) && hr != HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)) { if (error) *error = L"CreateAppContainerProfile failed"; return {}; }
  if (hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)) {
    hr = DeriveAppContainerSidFromAppContainerName(appcontainer_name.c_str(), &sid);
    if (FAILED(hr) || sid == nullptr) { if (error) *error = L"DeriveAppContainerSidFromAppContainerName failed"; return {}; }
  }
  LPWSTR text = nullptr;
  if (!ConvertSidToStringSidW(sid, &text)) { if (error) *error = ErrorText(L"ConvertSidToStringSidW failed", GetLastError()); FreeSid(sid); return {}; }
  std::wstring result(text);
  LocalFree(text);
  FreeSid(sid);
  return result;
}

std::wstring BuildPipeSddl(const std::wstring& appcontainer_sid_string, std::wstring* error) {
  if (appcontainer_sid_string.empty()) { if (error) *error = L"appcontainer SID is empty"; return {}; }
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) { if (error) *error = ErrorText(L"OpenProcessToken failed", GetLastError()); return {}; }
  DWORD size = 0;
  GetTokenInformation(token, TokenUser, nullptr, 0, &size);
  std::vector<BYTE> buffer(size);
  DWORD returned = 0;
  std::wstring user_sid;
  if (size > 0 && GetTokenInformation(token, TokenUser, buffer.data(), size, &returned)) {
    auto* user = reinterpret_cast<TOKEN_USER*>(buffer.data());
    LPWSTR text = nullptr;
    if (ConvertSidToStringSidW(user->User.Sid, &text)) { user_sid = text; LocalFree(text); }
  }
  CloseHandle(token);
  if (user_sid.empty()) { if (error) *error = L"cannot get current user SID"; return {}; }
  const std::wstring sddl = L"D:P(A;;GA;;;SY)(A;;GA;;;" + user_sid + L")(A;;GA;;;" + appcontainer_sid_string + L")";
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &descriptor, nullptr)) { if (error) *error = ErrorText(L"generated pipe SDDL is invalid", GetLastError()); return {}; }
  LocalFree(descriptor);
  return sddl;
}

std::wstring BuildProviderCommandLine(const cardkit::host::store::Manifest& manifest, const std::wstring& pipe_name, const std::wstring& connect_token) {
  std::wstring command = L"\"" + manifest.exe + L"\"";
  for (const auto& arg : manifest.args) command += L" \"" + arg + L"\"";
  command += L" --pipe-name \"" + pipe_name + L"\" --connect-token \"" + connect_token + L"\"";
  return command;
}

std::unique_ptr<StartedProvider> StartProviderFromManifestChecked(const cardkit::host::store::Manifest& manifest, const std::wstring& pipe_name, const std::wstring& connect_token, const cardkit::host::store::UserConfig& user_config, const cardkit::host::integrity::IntegrityPrompt& prompt, std::wstring* error, cardkit::host::integrity::IntegrityReport* out_report) {
  using namespace cardkit::host::integrity;
  if (manifest.appcontainer_name.empty()) { if (error) *error = L"manifest appcontainer_name is required for StartProvider"; return nullptr; }
  if (manifest.exe.empty()) { if (error) *error = L"manifest exe is required"; return nullptr; }
  HANDLE read_handle = CreateFileW(manifest.exe.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
  const auto resolution = cardkit::host::store::ResolveTrustPolicy(user_config, manifest);
  std::vector<std::string> hashes = manifest.trusted_hashes;
  const std::wstring card_type(manifest.card_type.begin(), manifest.card_type.end());
  IntegrityReport report = EvaluateIntegrity(manifest.exe, hashes, manifest.require_signature, manifest.require_hash_match, resolution.policy, card_type);
  if (out_report) *out_report = report;
  if (read_handle == INVALID_HANDLE_VALUE) {
    if (error) *error = L"integrity check: provider executable is unreadable";
    return nullptr;
  }
  const bool allowed = AuthorizeLaunch(report, prompt);
  if (!allowed) {
    CloseHandle(read_handle);
    if (error) *error = L"integrity check blocked or warning was declined";
    return nullptr;
  }
  StartProviderOptions options;
  options.appcontainer_name = std::wstring(manifest.appcontainer_name.begin(), manifest.appcontainer_name.end());
  options.command_line = BuildProviderCommandLine(manifest, pipe_name, connect_token);
  options.working_directory = std::filesystem::path(manifest.exe).parent_path().wstring();
  for (const auto& dir : manifest.allowed_dirs) options.allowed_read_execute_dirs.push_back(dir.path);
  for (const auto& dir : manifest.writable_dirs) options.writable_dirs.push_back(dir.path);
  wchar_t log_dir[32768]; const DWORD log_len = GetEnvironmentVariableW(L"CARDKIT_PROVIDER_LOG_DIR", log_dir, 32768);
  if (log_len > 0 && log_len < 32768) options.log_path = (std::filesystem::path(std::wstring(log_dir, log_len)) / (std::wstring(manifest.appcontainer_name.begin(), manifest.appcontainer_name.end()) + L".log")).wstring();
  // The exclusive read handle is held until CreateProcessW returns (closes it inside StartProvider via an extra option
  // would be cleaner; for now it stays open here and is closed right after StartProvider returns).
  auto provider = StartProvider(options, error);
  CloseHandle(read_handle);
  return provider;
}

std::unique_ptr<StartedProvider> StartProviderFromManifest(const cardkit::host::store::Manifest& manifest, const std::wstring& pipe_name, const std::wstring& connect_token, std::wstring* error) {
  cardkit::host::store::UserConfig none;
  return StartProviderFromManifestChecked(manifest, pipe_name, connect_token, none, {}, error);
}

std::unique_ptr<StartedProvider> StartProviderFromManifestUnused(const cardkit::host::store::Manifest& manifest, const std::wstring& pipe_name, const std::wstring& connect_token, std::wstring* error) {
  if (manifest.appcontainer_name.empty()) { if (error) *error = L"manifest appcontainer_name is required for StartProvider"; return nullptr; }
  if (manifest.exe.empty()) { if (error) *error = L"manifest exe is required"; return nullptr; }
  StartProviderOptions options;
  options.appcontainer_name = std::wstring(manifest.appcontainer_name.begin(), manifest.appcontainer_name.end());
  options.command_line = BuildProviderCommandLine(manifest, pipe_name, connect_token);
  options.working_directory = std::filesystem::path(manifest.exe).parent_path().wstring();
  for (const auto& dir : manifest.allowed_dirs) options.allowed_read_execute_dirs.push_back(dir.path);
  for (const auto& dir : manifest.writable_dirs) options.writable_dirs.push_back(dir.path);
  wchar_t log_dir[32768]; const DWORD log_len = GetEnvironmentVariableW(L"CARDKIT_PROVIDER_LOG_DIR", log_dir, 32768);
  if (log_len > 0 && log_len < 32768) options.log_path = (std::filesystem::path(std::wstring(log_dir, log_len)) / (std::wstring(manifest.appcontainer_name.begin(), manifest.appcontainer_name.end()) + L".log")).wstring();
  return StartProvider(options, error);
}

}  // namespace cardkit::host::start_provider
