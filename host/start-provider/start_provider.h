// MVP step 8: StartProvider in an AppContainer with a KILL_ON_JOB_CLOSE Job Object and per-SID directory ACLs.
#pragma once

#include <windows.h>

#include <memory>
#include <string>
#include <vector>

namespace cardkit::host::start_provider {

struct StartProviderOptions {
  std::wstring appcontainer_name;          // e.g. "cardkit.weather" (profile name)
  std::wstring command_line;               // full command line (quoted executable + args)
  std::wstring working_directory;          // optional
  std::vector<std::wstring> allowed_read_execute_dirs;  // granted RX recursively to the AppContainer SID
  std::vector<std::wstring> writable_dirs;                // granted M recursively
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

}  // namespace cardkit::host::start_provider
