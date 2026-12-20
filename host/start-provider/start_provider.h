// SPDX-License-Identifier: Apache-2.0
// MVP step 8: StartProvider in an AppContainer with a KILL_ON_JOB_CLOSE Job Object and per-SID directory ACLs.
#pragma once

#include <windows.h>

#include <memory>
#include <string>
#include <vector>

#include "manifest_store.h"
#include "integrity_check.h"

namespace cardkit::host::start_provider {

struct StartProviderOptions {
  std::wstring appcontainer_name;          // e.g. "cardkit.weather" (profile name)
  std::wstring command_line;               // full command line (quoted executable + args)
  std::wstring working_directory;          // optional
  std::vector<std::wstring> allowed_read_execute_dirs;  // granted RX recursively to the AppContainer SID
  std::vector<std::wstring> writable_dirs;                // granted M recursively
  std::wstring log_path;                                  // optional: redirect stdout/stderr of the Provider to this file
};

class StartedProvider {
 public:
  StartedProvider() = default;
  ~StartedProvider();
  StartedProvider(const StartedProvider&) = delete;
  StartedProvider& operator=(const StartedProvider&) = delete;

  DWORD pid() const noexcept { return pid_; }
  HANDLE process_handle() const noexcept { return process_; }
  const std::wstring& appcontainer_sid() const noexcept { return sid_string_; }

  // Closes the Job Object (KILL_ON_JOB_CLOSE), waits briefly, closes process/thread, revokes ACL grants,
  // and deletes the AppContainer profile if this process created it. Idempotent.
  void Close();

 private:
  friend std::unique_ptr<StartedProvider> StartProvider(const StartProviderOptions&, std::wstring*);
  DWORD pid_ = 0;
  HANDLE process_ = nullptr;
  HANDLE thread_ = nullptr;
  HANDLE job_ = nullptr;
  std::wstring appcontainer_name_;
  std::wstring sid_string_;
  bool owns_profile_ = false;
  std::vector<std::wstring> granted_dirs_;
};

// Creates AppContainer profile (or derives SID if it already exists), grants directory ACLs, creates the process
// suspended in a KILL_ON_JOB_CLOSE Job Object, then resumes it. Returns nullptr + error on failure.
std::unique_ptr<StartedProvider> StartProvider(const StartProviderOptions& options, std::wstring* error = nullptr);

// Returns "S-1-15-2-..." for the AppContainer profile (creating it if needed; caller should later delete it).
std::wstring EnsureAppContainerSid(const std::wstring& appcontainer_name, std::wstring* error = nullptr);

// SDDL: protected DACL granting GENERIC_ALL to SYSTEM, current user, and the AppContainer SID.
// Intended for PipeServer::ProviderConfig::pipe_sddl (PIPE_REJECT_REMOTE_CLIENTS remains separate).
std::wstring BuildPipeSddl(const std::wstring& appcontainer_sid_string, std::wstring* error = nullptr);

// "\\\"exe\\\" \\"arg1\\" ... --pipe-name \\"...\\" --connect-token \\"...\\"" (all args quoted).
std::wstring BuildProviderCommandLine(const cardkit::host::store::Manifest& manifest, const std::wstring& pipe_name, const std::wstring& connect_token);

// Maps a manifest to StartProviderOptions: exe+args+CLI args, allowed_dirs RX, writable_dirs M, appcontainer_name.
std::unique_ptr<StartedProvider> StartProviderFromManifest(const cardkit::host::store::Manifest& manifest, const std::wstring& pipe_name, const std::wstring& connect_token, std::wstring* error = nullptr);

// Security path: holds an exclusive-read handle through integrity checks and CreateProcess; evaluates
// effective trust policy (user config > manifest > default warn) and asks prompt only for Decision::Warn.
std::unique_ptr<StartedProvider> StartProviderFromManifestChecked(
    const cardkit::host::store::Manifest& manifest,
    const std::wstring& pipe_name,
    const std::wstring& connect_token,
    const cardkit::host::store::UserConfig& user_config,
    const cardkit::host::integrity::IntegrityPrompt& prompt,
    std::wstring* error = nullptr,
    cardkit::host::integrity::IntegrityReport* out_report = nullptr);

}  // namespace cardkit::host::start_provider
