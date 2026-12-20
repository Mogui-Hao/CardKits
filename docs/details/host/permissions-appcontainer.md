# AppContainer / ACL / 私有桌面 细节

> 细节层，对应 [07-security.md](../../framework/07-security.md) 与 [02-provider.md](../../framework/02-provider.md) §7。实测依据：[Spike 2](../../spikes/appcontainer-python.md)（Python/Pillow 与文件、网络、窗口边界）。

## 1. 目标与阶段

- **MVP 起**所有 Provider 进 AppContainer（宽松配置，ADR-021）：同一套 `StartProvider(manifest)` 代码路径，与 V1 的差别只是 `allowed_dirs`/`writable_dirs` 内容。
- **MVP 的宽松配置**：`allowed_dirs` 可包含开发目录与系统 Python 目录（如 `D:\Python\Python313`）、资产目录；`writable_dirs` 为开发状态目录。V1 收紧为 `python-mini` 运行时（约 213MB 副本）+ Provider 私有资产。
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
    { "path": "D:\\Python\\Python313", "access": "RX" },
    { "path": "D:\\Projects\\CardKit\\samples\\weather\\assets", "access": "RX" }
  ],
  "writable_dirs": [
    { "path": "D:\\Projects\\CardKit\\samples\\weather\\state", "access": "M" }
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

## 3. 私有桌面方案（V1，Spike 4 已验证）

目标不是“物理禁止创建窗口”（OS 层无可靠手段），而是 **“Provider 窗口不产生用户可见效果”**。

### 3.1 第一道：私有桌面（主防线）

```cpp
HDESK hDesk = CreateDesktopW(L"CardKit.Private", nullptr, nullptr, 0,
                             GENERIC_ALL, nullptr);
- 在 STARTUPINFOEXW 中设 lpDesktop = L"CardKit.Private"；
- CreateProcess 同时使用 AppContainer SECURITY_CAPABILITIES；
- Host 用 EnumDesktopWindows(hDesk, ...) 审计该桌面窗口。
```

- Provider 可 `CreateWindowExW`/`ShowWindow` 成功，但窗口只存在于私有桌面：默认桌面用户看不到，不抢焦点，不进任务栏/Alt-Tab。
- 需要为每个 Host 会话保留 `HDESK` 句柄；是否每个 Provider 一个桌面（更好的隔离）或共享一个 `CardKit.Private` 桌面，实现时定；关闭时 `CloseDesktop`。
- **Spike 4 实测（2026-12-20，见 [private-desktop.md](../../spikes/private-desktop.md)）**：AppContainer + 私有桌面 `CreateWindowExW`/`ShowWindow` 成功，默认桌面 `FindWindowW` 找不到且截图非洋红；`OpenDesktop("Default")` 被拒 err=5（`SetThreadDesktop` 无句柄）；Host `EnumDesktopWindows(hDesk)` 审计成功；Host 成功设置并恢复 Default DACL Deny `DESKTOP_CREATEWINDOW`（未实际触发）。**私有桌面需给 AppContainer SID 授 `DESKTOP_ALL_ACCESS`。**

### 3.2 第二道：Default 桌面 DACL 拒绝 `DESKTOP_CREATEWINDOW`

- 对 Default 桌面对象的安全描述符，给该 AppContainer SID 添加 **Deny** ACE，mask 至少含 `DESKTOP_CREATEWINDOW`（0x0002）；可同时拒绝 `DESKTOP_SWITCHDESKTOP` 等（实现时定）。桌面 DACL 与 AppContainer capability 正交。
- 用 `GetSecurityInfo`/`SetSecurityInfo`（`SE_WINDOW_OBJECT`）或 `SetUserObjectSecurity` 在 Host 安装/登录初始化时**一次性**设置（幂等；需保留原有 ACE并只加/维护该 Deny ACE）。要确认 Deny ACE 对 AppContainer 低完整性令牌生效。
- 这是防止 Provider 通过 `SetThreadDesktop(OpenDesktop("Default"))` 绕过第一道后仍在默认桌面创建窗口的兜底；Spike 4 中 `OpenDesktop("Default")` 已被 AppContainer 拒绝 err=5，因此 DACL 拒绝后的 `CreateWindowExW` 未能实际触发；Host 的 DACL 设置/恢复成功（err=0），保留作纵深防御。
- 若 `SetThreadDesktop` 失败 → 第一道足够；若成功但 DACL 使 `CreateWindowExW` 失败 → 第二道承担主责，方案仍成立。
- 权限：修改桌面 DACL 可能需要调用者对该桌面对象有 `WRITE_DAC`；Host 在用户会话内通常可设；实现时若失败需记录并进入降级（不可静默）。

### 3.3 第三道：WinEventHook 仅审计

- `SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_CREATE, nullptr, AuditCallback, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS)`。
- 回调中取 `idObject == OBJID_WINDOW`；`GetWindowThreadProcessId` 查 pid 是否属于受管 Provider；确认窗口所在桌面（线程桌面 `GetThreadDesktop` + `GetUserObjectInformation(UOI_NAME)` 或 `EnumDesktopWindows(hDesk)` 成员关系）：私有桌面 → 记录为正常；Default 桌面 → 前两道漏了，记录审计、终止该 Provider、告警。
- **只作审计（Spike 4 未实现 WinEventHook，仅用 `EnumDesktopWindows` 做审计验证）**：`WINEVENT_OUTOFCONTEXT` 走消息队列（窗口已存在数毫秒）、系统派发有限速/可丢事件，不能作为物理强制；不能依赖它阻止窗口出现。
- Host 侧可另用 `EnumDesktopWindows(hDesk, ...)` 周期/按需核对私有桌面窗口归属（审计用）。

### 3.4 Spike 4 检查表

1. AppContainer Provider 启动到私有桌面后，`CreateWindowExW` + `ShowWindow` 是否成功？
2. 该窗口对默认桌面用户是否可见（截图验证，预期不可见）？
3. Provider 尝试 `SetThreadDesktop(OpenDesktop("Default"))` 是否成功？
4. 如果成功，Default 桌面 DACL 拒绝 `DESKTOP_CREATEWINDOW` 后 `CreateWindowExW` 是否失败？
5. Host 如何审计私有桌面上的窗口（`EnumDesktopWindows(hDesk, ...)`）？

**结果分支**：全通过 → 私有桌面 + DACL 为主防线、WinEventHook 审计；SetThreadDesktop 不被阻止但 DACL 有效 → 第二道主责、方案仍成立；全失败 → 降级 WinEventHook 审计 + 文档列风险（最后 fallback）。

## 4. 清理与诊断

- 停止 Provider：终止进程 → 等待退出 → 关闭 pipe/Job →（卸载时）`DeleteAppContainerProfile` → 移除为它添加的 ACL ACE。
- 诊断日志：profile 名/SID、每条 ACL 的 path/access/结果、进程 pid、pipe 名（不打印 token）、身份校验结果。
- 失败路径：ACL/Profile 创建失败 → 启动失败（硬错误，不进入普通进程 fallback）。
