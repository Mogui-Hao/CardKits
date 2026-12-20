# StartProvider：AppContainer + ACL + Job Object（步骤 8）

> 实现：[host/start-provider/start_provider.h](../../../host/start-provider/start_provider.h)、[start_provider.cpp](../../../host/start-provider/start_provider.cpp)；测试 [start_provider_test.cpp](../../../host/start-provider/tests/start_provider_test.cpp)。

## 1. API

```cpp
struct StartProviderOptions {
  std::wstring appcontainer_name;   // e.g. "cardkit.weather"
  std::wstring command_line;        // full command line (quoted exe + args)
  std::wstring working_directory;
  std::vector<std::wstring> allowed_read_execute_dirs;  // RX recursive
  std::vector<std::wstring> writable_dirs;                // M recursive
};
std::unique_ptr<StartedProvider> StartProvider(const StartProviderOptions&, std::wstring* error = nullptr);
}
```

- `StartedProvider`：`pid()` / `process_handle()` / `appcontainer_sid()`，`Close()`（析构自动调用，幂等）。

## 2. 启动流程

1. `CreateAppContainerProfile(name, ...)`；若 `ERROR_ALREADY_EXISTS` 则 `DeriveAppContainerSidFromAppContainerName`（已有 profile 不删除），`ConvertSidToStringSidW` 得 SID 字符串。
2. **直接 Win32 ACL API**（不通过 shell/icacls）：对 `allowed_read_execute_dirs` 授 SID `GENERIC_READ | GENERIC_EXECUTE`；对 `writable_dirs` 授 `GENERIC_READ | GENERIC_WRITE | GENERIC_EXECUTE | DELETE`；`GetNamedSecurityInfoW` + `SetEntriesInAclW(GRANT_ACCESS, SUB_CONTAINERS_AND_OBJECTS_INHERIT)` + `SetNamedSecurityInfoW`。任一失败则回滚已授权目录并清理 profile。
3. `STARTUPINFOEXW` + `InitializeProcThreadAttributeList` + `UpdateProcThreadAttribute(PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES)`；`SECURITY_CAPABILITIES` 仅 AppContainerSid（无 capabilities）。
4. `CreateProcessW(nullptr, cmdline, ..., CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, ..., working_directory, ...)`。
5. `CreateJobObjectW` + `SetInformationJobObject(JobObjectExtendedLimitInformation, JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE)` + `AssignProcessToJobObject`；任何一步失败 → `TerminateProcess`、撤销 ACL、清理 profile。
6. `ResumeThread`。

## 3. 清理（`Close`）

关闭 Job Object（**KILL_ON_JOB_CLOSE**，Provider 进程被终止）→ 等进程退出（最多 2s）→ 关闭 process/thread 句柄 → 按 SID 逐目录 `REVOKE_ACCESS`（`SetEntriesInAclW` + `SetNamedSecurityInfoW`）→ 若 profile 是本次创建则 `DeleteAppContainerProfile`。

## 4. 测试（2026-12-20）

- `cardkit_start_provider_tests`：**13 checks, 0 failures**。
- 使用 CMake 构建的探针 `cardkit_start_provider_probe.exe --sleep-ms 30000`（与测试 exe 同目录）；启动前对该目录授 SID RX。
- 验证：`StartProvider` 成功；`pid != 0`；SID 以 `S-1-15-2-` 开头；**Host 用 `OpenProcessToken` + `TokenIsAppContainer` 确认子进程 token 确实是 AppContainer**；进程仍运行（100ms 超时）；`Changed` 前 `DuplicateHandle` 观察句柄；`provider.reset()` 关闭 Job 后 `WaitForSingleObject(watch, 4000) == WAIT_OBJECT_0`（**Job Object KILL_ON_JOB_CLOSE 生效**）。

## 5. Manifest / Python CLI / Pipe SDDL 接入（续）

- `Manifest.args`（新增可选字段，`string[]` → `vector<wstring>`）：固定参数（如 Python 脚本路径）。
- `BuildProviderCommandLine(manifest, pipe_name, connect_token)`：`"<exe>" "<arg1>" ... --pipe-name "<pipe>" --connect-token "<token>"`；所有参数加引号。
- `StartProviderFromManifest(manifest, pipe_name, connect_token, error)`：`exe+args+CLI` → `StartProviderOptions`；`allowed_dirs` → RX、`writable_dirs` → M、`appcontainer_name` 必填、working_directory = exe 父目录。
- `EnsureAppContainerSid(appcontainer_name, error)`：创建/派生 SID 字符串（调用方负责最终 `DeleteAppContainerProfile`；StartProvider 若发现已有 profile 会 derive 且不删除）。
- `BuildPipeSddl(appcontainer_sid_string, error)`：`D:P(A;;GA;;;SY)(A;;GA;;;<当前用户SID>)(A;;GA;;;<AppContainerSID>)`，生成后用 `ConvertStringSecurityDescriptorToSecurityDescriptorW` 校验；供 `ProviderConfig.pipe_sddl` 使用。
- 测试增加：SID 格式、SDDL 含 SID/SYSTEM 且可被 `ConvertStringSecurityDescriptorToSecurityDescriptorW` 解析、命令行含 args/`--pipe-name`/token、`StartProviderFromManifest` 真启动探针并 Job 清理；start-provider tests **25 checks, 0 failures**（manifest tests 63 checks，含 args 解析）。

## 6. 尚未完成 / 未接入

- **未接入 HostScheduler / 最终 E2E**：`StartProviderFromManifest` 尚未被 Host 启动流程调用；Python 在 AppContainer 里的完整链路（ACL 授权 → Python 启动 → 连 pipe → 呈现）尚未验证（探针是 C++）。
- `capabilities` 仍为空（`CapabilityCount=0`）、无 stdout/stderr 重定向、无崩溃重启/退出码上报。
- 尚未实现启动前完整性检查/警告 UI；StartProvider 当前不校验 exe 签名/哈希。
- 未做网格布局与步骤 8 最终端到端（manifest 扫描 → StartProvider Clock+Weather → 网格 → 两卡同屏截图）。
