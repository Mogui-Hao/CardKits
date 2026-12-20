<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# AppContainer / ACL / 私有桌面 细节

> 细节层，对应 [07-security.md](../../framework/07-security.md) 与 [02-provider.md](../../framework/02-provider.md) §7。实测依据：[Spike 2](../../spikes/appcontainer-python.md)（Python/Pillow 与文件、网络、窗口边界）。

## 1. 目标与阶段

- **MVP 起**所有 Provider 进 AppContainer（宽松配置，ADR-021）：同一套 `StartProvider(manifest)` 代码路径，与 V1 的差别只是 `allowed_dirs`/`writable_dirs` 内容。
- **MVP 的宽松配置**：`allowed_dirs` 可包含开发目录与系统 Python 目录（如 `<python-runtime-dir>`）、资产目录；`writable_dirs` 为开发状态目录。V1 收紧为 `python-mini` 运行时（约 213MB 副本）+ Provider 私有资产。
- **私有桌面**（V1，Spike 4 已验证）：窗口主防线；MVP 阶段“Provider 不创建窗口”是架构契约（AppContainer 不阻止窗口创建，Spike 2）。

## 2. `StartProvider(manifest)` 流程（SDK 统一入口）

```mermaid
sequenceDiagram
    autonumber
    participant H as Host / SDK StartProvider
    participant OS as Windows
    participant P as Provider（AppContainer）
    H->>H: 读取并校验 manifest（appcontainer_name、allowed_dirs、writable_dirs、capabilities、trust 字段）
    H->>H: 启动前完整性检查（provider-integrity.md）→ 按 trust_policy 允许/警告/阻止
    H->>OS: CreateAppContainerProfile / DeriveAppContainerSidFromAppContainerName（appcontainer_name）→ SID
    H->>OS: 对每个 allowed_dirs 授 SID (OI)(CI)RX；对 writable_dirs 授 SID (OI)(CI)M
    H->>OS: CreateNamedPipe（每 Provider 一条）+ CreateProcess(AppContainer, suspended, pipe 名 + 一次性 token)
    H->>OS: AssignProcessToJobObject(KILL_ON_JOB_CLOSE + 限额) → ResumeThread
    P->>H: 连接 pipe → Hello → Host 用内核身份核对 SID/TokenIsAppContainer/token
    H-->>P: Welcome → CreateInstance…
```

### 2.1 Profile 与 SID

- 输入：manifest 的 `appcontainer_name`（必须符合 AppContainer profile 命名规则；不含路径分隔符/非法字符；与 `card_type` 分离）。
- 解析优先：若 profile 已存在，用 `DeriveAppContainerSidFromAppContainerName` 取 SID；否则 `CreateAppContainerProfile(name, display, description, capabilities, count, &sid)`。SID 可用于 ACL；字符串形式由 `ConvertSidToStringSidW` 获取。
- capabilities：来自 manifest `capabilities[]`；MVP 默认空（无 `internetClient`）。SID 用作进程 `SECURITY_CAPABILITIES.AppContainerSid`。
- 卸载/删除 Provider 时 `DeleteAppContainerProfile(name)`；删除前先停止进程。

### 2.2 ACL 自动化（`allowed_dirs` / `writable_dirs`）

**实例（第二轮评审 manifest）**：

```json
{
  "allowed_dirs": [
    { "path": "<python-runtime-dir>", "access": "RX" },
    { "path": "<repo-root>/samples/weather/assets", "access": "RX" }
  ],
  "writable_dirs": [
    { "path": "<repo-root>/samples/weather/state", "access": "M" }
  ]
}
```

**规则**：

1. **路径规范化**：`GetFullPathNameW` → 必须存在且为本地路径（拒绝 UNC/网络路径、空路径、相对路径、含 `..` 的未规范化路径）；拒绝把 `C:\`、`C:\Windows`、`C:\Users` 根目录等危险大目录整棵授权给 Provider（策略白名单/黑名单，具体规则实现时定并写测试）。
2. **access 映射**：`allowed_dirs` 仅 `RX`（`FILE_GENERIC_READ | FILE_GENERIC_EXECUTE` 对应权限）；`writable_dirs` 仅 `M`（Modify：读/写/执行/删除；不授予 `WRITE_DAC`/`WRITE_OWNER`）。不接受 manifest 里的任意 SDDL。
3. **写入方式**：对目标目录根加一条针对该 AppContainer SID 的显式 ACE，带 `OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE`（`(OI)(CI)`），传播到子目录/文件；**不修改其他 SID 的 ACE**。用 Win32 ACL API（`SetEntriesInAclW` + `SetNamedSecurityInfoW(DACL_SECURITY_INFORMATION)`）或等价的 `icacls` 调用；失败 = **启动失败**并记录原因（不能静默漏授权）。
4. **幂等与清理**：重复启动同一 Provider 不应叠加重复 ACE；卸载/清理时可移除本 Provider SID 的授权。Spike 2 用 `icacls ... /grant "*<SID>:(OI)(CI)RX" /T` 与 `/remove:g "*<SID>" /T`，运行后已确认 ACL 被撤销。
5. **`writable_dirs` 与 TEMP**：Provider 输出/临时文件只能写 `writable_dirs`。Python Provider 由 Host 注入环境：`TEMP`/`TMP` 指向可写目录，`PYTHONDONTWRITEBYTECODE=1`，`PYTHONNOUSERSITE=1`，`PYTHONUTF8=1`，`PYTHONIOENCODING=utf-8`（Spike 2 使用）。
6. **系统字体**：`C:\Windows\Fonts` 的默认 ACL 已允许 AppContainer 读取（Spike 2 实测 `arial.ttf` 无需额外授权），不需要写入 `allowed_dirs`。
7. **StartProvider 权限**：ACL 操作在 Host 建立连接/启动进程前完成；ACL 失败不启动进程。启动后管道身份校验仍需 `TokenIsAppContainer=1`、`TokenAppContainerSid == manifest SID`、`TokenIntegrityLevel` 符合预期。

**Spike 2 实测的授权模型**（最小运行时）：给包含 `python-mini` 与脚本的 build 目录授 SID `(OI)(CI)RX`（递归），给 `out` 授 SID `(OI)(CI)M`；未授权写 `%TEMP%` / 读 `NTUSER.DAT` 被拒；网络被拒；`python.exe` + `Pillow` + `arial.ttf` 正常。V1 的 `python-mini`：2160 文件 / 212.9MB（见 Spike 2 记录）。

### 2.3 进程创建要点

- `CreateNamedPipeW` 每条 pipe 的 DACL：当前用户 + 该 AppContainer SID + SYSTEM，`PIPE_REJECT_REMOTE_CLIENTS`；pipe 名 `\\.\pipe\cardkit.{sessionId}.{hostPid}.{connId}`。
- `STARTUPINFOEXW` + `InitializeProcThreadAttributeList` + `UpdateProcThreadAttribute(PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES, &sc, sizeof(sc))`；`sc.AppContainerSid = sid`，`sc.Capabilities` 来自 manifest（MVP 空）。
- 以 `CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT`（需要时 `CREATE_NO_WINDOW`）创建；**先 `AssignProcessToJobObject(hJob, pi.hProcess)` 再 `ResumeThread`**；Job 设 `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`（并按限额策略加内存/CPU 限制）。
- 命令行传该 Provider 专属 pipe 名 + 一次性 token；token 只用于连接建立期，身份始终以 `GetNamedPipeClientProcessId` + token 查询为准。

## 3. 窗口边界最终方案（V1，Spike 4 已验证）

目标不是“物理禁止创建窗口”（OS 层无可靠手段），而是 **“Provider 窗口不产生用户可见效果”**。最终安全模型：

| 层 | 作用 | 性质 |
| --- | --- | --- |
| AppContainer 阻止 `OpenDesktop("Default")` | 逃逸被 OS 拒绝（Spike 4：`handle=NULL, err=5`；GENERIC_ALL 与具体权限均失败） | **主防线（OS 强制）** |
| **per-Provider 私有桌面** | 窗口能创建但用户不可见（默认桌面 `FindWindowW` 为 NULL、截图无洋红） | **主防线（隔离）** |
| Default 桌面 DACL Deny `DESKTOP_CREATEWINDOW` | 应对未来 Windows 行为变化的兜底；Spike 4 设置/恢复成功但未被实际触发 | **纵深防御（冗余）** |
| `EnumDesktopWindows(hDesk, ...)` 主动查询 | 启动后 10 秒、崩溃前、每 60 秒各查一次；异常记审计/告警 | **审计（不主强制）** |

### 3.1 主防线 1：AppContainer 阻止 `OpenDesktop("Default")`

- Spike 4 实测（Windows 11 26200）：启动在私有桌面上的 AppContainer Provider 调用 `OpenDesktopW(L"Default", 0, FALSE, GENERIC_ALL)` 与具体权限（`DESKTOP_CREATEWINDOW | DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS | DESKTOP_ENUMERATE | DESKTOP_SWITCHDESKTOP | DESKTOP_HOOKCONTROL`）均失败：`handle=NULL, err=5`。
- 因此 `SetThreadDesktop(OpenDesktop("Default"))` 拿不到句柄，桌面保持私有；这是 OS 强制的主防线，比 DACL 更强。**不要为了触发 DACL 而人为给 SID 放权打开 Default 桌面。**

### 3.2 主防线 2：per-Provider 私有桌面

- **V1 采用 per-Provider 私有桌面**（每个 Provider 一个独立桌面，隔离度更高、审计归属清晰）。桌面名按 Provider/SID/会话唯一命名（如 `CardKit.Provider.{providerKey}`），Host 持有对应 `HDESK`。
- 创建：`CreateDesktopW(name, nullptr, nullptr, 0, GENERIC_ALL, nullptr)`；**必须给该 Provider 的 AppContainer SID 授 `DESKTOP_ALL_ACCESS`（0x000F01FF）**（`SetSecurityInfo` / `SetEntriesInAclW`，`SE_WINDOW_OBJECT`），否则 AppContainer 在私有桌面无法创建/使用窗口。
- 启动：`STARTUPINFOEXW.lpDesktop = desktopName`，同时 `PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES`；Provider 退出/卸载时 Host `CloseDesktop`。
- 效果（Spike 4 实测）：Provider 在私有桌面 `CreateWindowExW` + `ShowWindow` 成功（`IsWindowVisible=1`），默认桌面 `FindWindowW` 找不到、屏幕截图无洋红（RGB 21,21,23）；不抢焦点、不进任务栏/Alt+Tab。
- Host 审计：`EnumDesktopWindows(hDesk, ...)` 按窗口/PID 归属核对（Spike 4 找到 `CardKitSpike4Private` 并核对 PID 成功）。

### 3.3 纵深防御：Default 桌面 DACL Deny `DESKTOP_CREATEWINDOW`（冗余）

- 对 Default 桌面对象安全描述符，给该 AppContainer SID 添加 **Deny** ACE，mask 含 `DESKTOP_CREATEWINDOW`（0x0002）；`GetSecurityInfo` / `SetSecurityInfo`（`SE_WINDOW_OBJECT`）设置，安装/登录时一次性配置，保留原 ACE。
- **它不是必需的主防线**，只为“未来 Windows 行为变化”兜底；Spike 4 中 `OpenDesktop("Default")` 已被 OS 拒绝（err=5），因此 DACL 路径未被实际触发；Host 设置（err=0）与恢复旧 DACL（err=0）均成功。
- 若实现时设置失败，记录告警并依赖两条主防线；不得静默失败。

### 3.4 审计：`EnumDesktopWindows(hDesk, ...)`（V1 不用 WinEventHook）

- **V1 用 `EnumDesktopWindows(hDesk, ...)` 作为审计机制**；时机：Provider 启动后约 10 秒、Provider 崩溃前、每 60 秒各一次（主动查询、成本几乎为零）。
- 对每个窗口取 PID/标题/矩形，核对是否属于该 Provider 的预期窗口；异常写入审计日志并按策略告警/终止。审计用于“事后发现异常”，不承担实时阻止。
- **WinEventHook 从 V1 设计移除**：`WINEVENT_OUTOFCONTEXT` 需要消息泵、系统事件派发有限速、可丢事件，复杂度高而可靠性不如主动查询；若未来确认需要实时审计能力，再考虑作为补充审计源。

### 3.5 Spike 4 实测结果（2026-12-20，通过；见 [private-desktop.md](../../spikes/private-desktop.md)）

1. AppContainer + 私有桌面 `CreateWindowExW` + `ShowWindow`：成功，`TokenIsAppContainer=1`，初始桌面 `CardKitSpike4.Private`，`IsWindowVisible=1`。
2. 默认桌面不可见：`FindWindowW(NULL)` 找不到该窗口；默认桌面截图中心 RGB=(21,21,23) 非洋红；`EnumDesktopWindows(hDesk)` 找到该窗口（PID 一致）。
3. Provider `OpenDesktopW("Default", ...)` 失败 err=5；`SetThreadDesktop` 无句柄，桌面保持私有；随后 `CreateWindowExW` 仍在私有桌面成功。
4. Default 桌面 DACL Deny `DESKTOP_CREATEWINDOW`：Host 设置成功（err=0）并恢复旧 DACL（err=0）；未被实际触发（因第 3 点已被拒）。
5. Host `EnumDesktopWindows(hDesk, ...)` 审计成功。

### 3.6 原 Spike 4 检查表（归档）

1. 私有桌面下 `CreateWindowExW`/`ShowWindow` 是否成功？→ 是。
2. 默认桌面用户是否可见？→ 不可见。
3. Provider `SetThreadDesktop(OpenDesktop("Default"))` 是否成功？→ 否（`OpenDesktop` 被拒 err=5）。
4. 若成功，DACL 拒绝后 `CreateWindowExW` 是否失败？→ 未触发；Host DACL 设置/恢复成功。
5. Host 如何审计？→ `EnumDesktopWindows(hDesk, ...)`。

## 4. 清理与诊断

- 停止 Provider：终止进程 → 等待退出 → 关闭 pipe/Job →（卸载时）`DeleteAppContainerProfile` → 移除为它添加的 ACL ACE。
- 诊断日志：profile 名/SID、每条 ACL 的 path/access/结果、进程 pid、pipe 名（不打印 token）、身份校验结果。
- 失败路径：ACL/Profile 创建失败 → 启动失败（硬错误，不进入普通进程 fallback）。
