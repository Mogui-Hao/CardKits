<!-- SPDX-License-Identifier: CC-BY-4.0 -->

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
- **语义说明**：`StartProviderFromManifest` 保持签名不变，但内部调用 `StartProviderFromManifestChecked`（无 prompt）；因此**它不再只是裸启动**——完整性检查 Warn 时默认拒绝，Block 不启动；需要警告确认时请调用 `StartProviderFromManifestChecked` 并传 prompt。
- 测试增加：SID 格式、SDDL 含 SID/SYSTEM 且可被 `ConvertStringSecurityDescriptorToSecurityDescriptorW` 解析、命令行含 args/`--pipe-name`/token、`StartProviderFromManifest` 真启动探针并 Job 清理；start-provider tests **25 checks, 0 failures**（manifest tests 63 checks，含 args 解析）。

## 6. 尚未完成 / 未接入

- **未接入 HostScheduler / 最终 E2E**：`StartProviderFromManifest` 尚未被 Host 启动流程调用；Python 在 AppContainer 里的完整链路（ACL 授权 → Python 启动 → 连 pipe → 呈现）尚未验证（探针是 C++）。
- `capabilities` 仍为空（`CapabilityCount=0`）、无 stdout/stderr 重定向、无崩溃重启/退出码上报。
- 尚未实现启动前完整性检查/警告 UI；StartProvider 当前不校验 exe 签名/哈希。
- 未做网格布局与步骤 8 最终端到端（manifest 扫描 → StartProvider Clock+Weather → 网格 → 两卡同屏截图）。

## 7. 最终 AppContainer E2E（2026-12-20）

- 测试：`host/scheduler/tests/scheduler_python_appcontainer_e2e_test.cpp`（CTest `cardkit_appcontainer_e2e_test`）：**20 checks，0 failures**。
- 流程：临时 manifest 目录写入 Clock + Weather 两个 manifest（`exe`=python-mini python.exe，`args`=[样例脚本]，`allowed_dirs`=[python-mini、sdk-python、build/sdk-python、样例目录]（native 已在 sdk-python 包内），`writable_dirs`=[临时 writable]）→ `ManifestStore::Scan` 发现 2 个 → 每个 `EnsureAppContainerSid` + `BuildPipeSddl` → `StartProviderFromManifest` 启动真实 Python 子进程 → `PipeServer`（`pipe_sddl` + `require_appcontainer` + `expected_appcontainer_sid`）→ `HostScheduler` → `GridLayout` 默认位置（(20,20)/(220,20)）→ 两个 Python Provider 在 **AppContainer** 中连接并提交帧 → 截图验证 Clock 背景 RGB=(24,28,36)、Weather 背景 RGB=(20,40,70)。
- 实跑结果：**2.87s**，通过；需要 CTest 设置 `PYTHONPATH=<repo>/sdk-python`（AppContainer Python 继承环境）；native 已输出到 package 内 `sdk-python/cardkit/_native*.pyd`；直接运行 exe 没有该环境会报 `_native` 缺失。
- 环境依赖：使用 `tools/spikes/appcontainer-python/build/python-mini/python.exe`（Spike 2 生成、用户拥有的 python-mini 副本；仓库不跟踪该 build artifact）；系统全局 Python 安装目录不可写 ACL，无法授予 AppContainer SID。E2E 依赖该本地 python-mini，clean clone 需先构建 Spike 2 的 python-mini（或改造成复制运行时）。
- 测试中通过 `CARDKIT_PROVIDER_LOG_DIR` 环境变量把 Provider stdout/stderr 重定向到目录内 `<appcontainer_name>.log`（StartProviderOptions.log_path 新增可选字段）；AppContainer 下 `_native` 需要 PYTHONPATH 继承。
- E2E 结束后停止 PipeServer、释放 StartedProvider（Job 杀 Python）、删除 Ensure 创建的 AppContainer profile、注销 ACL、清理临时目录。
