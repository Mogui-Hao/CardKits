#include "start_provider.h"

#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

using cardkit::host::start_provider::StartProvider;
using cardkit::host::start_provider::StartProviderOptions;

static int g_failures = 0;
static int g_checks = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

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

  std::printf("start provider tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
