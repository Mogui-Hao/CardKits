<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# 07 · 安全：信任模型、沙箱、权限与启动前完整性

> 层级：**框架层**。描述信任边界、AppContainer、窗口强制方案、启动前完整性检查与信任策略；ACL 自动化、签名/哈希算法细节、失败分层全表与警告 UI 字段见 `docs/details/host/permissions-appcontainer.md`、`docs/details/host/provider-integrity.md` 与 [docs/spikes/](../spikes/README.md)。

## 1. 核心原则

**API 级权限是“受控通道”，OS 级隔离才是“强制边界”。** Host 提供的“只允许调这些接口”的约定挡不住链接标准库就能 `socket()`、`CreateFileW`、`CreateWindowExW` 的 Provider。两者配合才完整。

但 OS 边界也有范围：**Spike 2 实测（2026-12-20）表明，未打包 AppContainer（`TokenIsAppContainer=1`、无 capability）不禁止 `CreateWindowExW`，子进程能创建并显示窗口，Host 也能 `FindWindowW` 看到它**。因此：**文件/网络是 AppContainer 的强制边界；“Provider 不拥有窗口”是架构契约，V1 由私有桌面 + DACL + 审计三层强制**（见 §5）。

## 2. 信任模型（第二轮评审后）

**MVP 起所有 Provider 直接进 AppContainer（宽松 `allowed_dirs` 配置）+ Job Object（ADR-021）**，不再有“MVP 普通进程”这一档；V1 只收紧 ACL 内容（`python-mini` + 私有资产）并加私有桌面。

| 范围 | 运行方式 | 边界 | 阶段 |
| --- | --- | --- | --- |
| 所有 Provider（第三方/开发） | **AppContainer**（`PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES`）+ Job Object | 默认无网络/无文件能力（Spike 2 实测）；文件访问仅 manifest 的 `allowed_dirs`（RX）与 `writable_dirs`（M）；**窗口不产生用户可见效果：MVP 靠架构契约，V1 靠私有桌面 + DACL + 审计** | **MVP 起**；V1 收紧 |
| 第一方内嵌模式 | Host 进程内 DLL（V3 研究项） | 仅第一方；不在 MVP/V1 | V3（不承诺） |

**启动前完整性检查**（ADR-020，详见 §4）与 AppContainer **正交、都在 MVP 上线**：MVP 用 `dev` 策略（宽松）+ 自签名证书 + 工程化警告 UI；V1 默认 `warn`；V2 引入 `strict` 与企业策略覆盖。

### 2.1 已验证的 AppContainer 事实（Spike 1/2）

| 项目 | 实测结果 | 证据 |
| --- | --- | --- |
| 文件读写 | 未授权写用户 Temp / 读 `NTUSER.DAT` → `PermissionError`；授权输出目录可写 | [Spike 2](../spikes/appcontainer-python.md) |
| 网络 | 无 capability → `WinError 10013`（WSAEACCES） | [Spike 2](../spikes/appcontainer-python.md) |
| 窗口创建 | **`CreateWindowExW` 成功且 `ShowWindow` 后可见；Host `FindWindowW` 看到同一子进程 pid 的可见窗口** | [Spike 2](../spikes/appcontainer-python.md) |
| D3D11 | AppContainer 内可创建设备、`OpenSharedResource1` 打开 Host 共享纹理、`IDXGIKeyedMutex` 同步、渲染读回正确 | [Spike 1](../spikes/appcontainer-d3d11.md) |
| Python | 最小 Python 3.13.12（212.9MB 副本）+ Pillow 12.2 + `C:\Windows\Fonts\arial.ttf` 可导入、可渲染 PNG；运行时目录授 SID RX、输出目录授 Modify，字体无需额外授权 | [Spike 2](../spikes/appcontainer-python.md) |
| DComp | `IDCompositionSurface` 拷贝路径可行（Spike 1）；`DCompositionCreateSurfaceHandle` 零拷贝路径由 Spike 3 追加验证 | [Spike 1](../spikes/appcontainer-d3d11.md) |

## 3. 威胁与对应控制

| 威胁 | 控制 |
| --- | --- |
| 其他用户/远程进程连接 pipe | `PIPE_REJECT_REMOTE_CLIENTS`；ACL 只授当前用户 + 该 Provider AppContainer SID + SYSTEM；一次性连接 token；Host 校验 pipe 客户端进程 token。 |
| Provider 伪报身份（Hello 自报 pid/完整性） | **不信 Hello**：`GetNamedPipeClientProcessId` → `OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION)` → `OpenProcessToken` → `TokenIsAppContainer` / `TokenAppContainerSid` / `TokenIntegrityLevel` 对 manifest/预期校验；不一致立即断开。 |
| Provider 伪造/转交共享对象 | Host 创建所有 surface 并主动 `DuplicateHandle` 给 Provider；Host 不接受 Provider 传来的句柄/对象名；打开资源前校验。 |
| Provider 越权动作（开应用、改状态、弹菜单） | 所有 `ActionRequest` 经 Host Policy 校验、限流、审计后执行；KV 上限 64KB/实例；`OPEN_MENU` 由 Host 的受控 OverlayWindow 显示并管焦点/关闭。 |
| Provider 创建窗口/抢焦点/遮挡桌面 | 契约禁止；**AppContainer 不自动阻止窗口创建（Spike 2）**。V1 最终模型（§5）：**AppContainer 阻止 `OpenDesktop("Default")` + per-Provider 私有桌面为主防线**；Default 桌面 DACL Deny `DESKTOP_CREATEWINDOW` 为冗余纵深防御；`EnumDesktopWindows(hDesk, ...)` 主动查询审计（不用 WinEventHook）。MVP 仅架构契约 + 已知风险披露。 |
| Provider 崩溃/忙碌拖垮 Host | 独立进程；Job Object `KILL_ON_JOB_CLOSE` + 可选内存/CPU 限额；心跳失联/pipe 断开检测；异步回调与响应看门狗（只告警）；Host 内置占位卡片。 |
| Provider 恶意刷消息/超大消息 | 控制消息 1MB 上限，超限断开；控制消息限流/背压；每 Provider 一条 pipe 隔离；`OPEN_MENU` 等动作限流。 |
| Provider 直接联网/读文件 | **MVP 起 AppContainer 强制**：无 capability 不能联网；只能访问 manifest 的 `allowed_dirs`（RX）/`writable_dirs`（M）；联网需 V1 的 Host 代理（`REQUEST_NETWORK`，capability + 用户授权 + 审计）。 |
| 菜单/浮层滥用焦点 | 主 `HostWindow` 始终 `WS_EX_NOACTIVATE`；仅受控 `OverlayWindow` 可激活；`WM_ACTIVATEAPP(FALSE)`/`WM_KILLFOCUS` 立即关闭。 |
| 低完整性/AppContainer 下共享对象打不开 | Host 创建共享纹理 + `DuplicateHandle` + keyed mutex 已由 Spike 1 验证；低完整性标签/ACL 配置按细节文档。 |
| 被篡改/损坏的 Provider 二进制 | 启动前完整性检查（ADR-020，§4）：PE 头、Authenticode、SHA-256、独占句柄；分层警告/阻止由 `trust_policy` 决定。 |
| 状态文件损坏/部分写 | 临时文件 + `MoveFileEx(MOVEFILE_REPLACE_EXISTING)` 原子替换；坏文件备份不覆盖。 |

## 4. 启动前完整性检查（ADR-020，MVP 即做）

在 `CreateProcess` 之前执行，与 AppContainer、私有桌面正交。详细流程/错误码/警告 UI 见 [provider-integrity.md](../details/host/provider-integrity.md)。

```mermaid
flowchart TB
    A["1. 文件存在/可读；打开读句柄（FILE_SHARE_READ）"] --> B["2. PE 头基本检查<br/>MZ / PE\\0\\0 / Subsystem / Characteristics / SizeOfImage"]
    B --> C["3. Authenticode 签名验证<br/>WinVerifyTrust + WINTRUST_ACTION_GENERIC_VERIFY_V2"]
    C --> D["4. SHA-256 哈希（BCrypt/CNG）<br/>与 manifest.trusted_hashes 比对"]
    D --> E["5. trust policy（dev/warn/strict）判定<br/>静默通过 / 警告确认 / 硬阻止"]
    E -->|"允许"| F["保留独占读句柄 → CreateProcess（AppContainer + Job Object）→ 关闭句柄"]
    E -->|"阻止"| G["不启动；显示原因；写审计日志"]
```

1. **文件存在/可读**：`CreateFileW(GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING)`；**独占读句柄（只允许其他读者，不允许写/删除）保持到 `CreateProcess` 完成**再关闭（缩小 TOCTOU 窗口）。失败 = 硬阻止（启动必败）。
2. **PE 头**：验证 `MZ` / `PE\0\0`、`Subsystem`、`Characteristics`（可执行而非 DLL）、`SizeOfImage` 合法性；失败 = 硬阻止。
3. **Authenticode**：`WinVerifyTrust` + `WINTRUST_ACTION_GENERIC_VERIFY_V2`；签名有效 = 确认发布者身份且文件未被篡改。同时检测 `EnableCertPaddingCheck` 注册表项并记录警告（CVE-2013-3900）。MVP 信任 Host 自签根 CA + 自签 Provider 证书；V1 换正式代码签名证书（只换信任根）。
4. **SHA-256**：用 BCrypt/CNG 对同一读句柄数据计算，与 manifest 的 `trusted_hashes` 比对；签名确认“来自可信发布者”，哈希确认“是我们批准的版本”。
5. **分层处理**：不是一刀切硬阻止；按失败类型和 `trust_policy` 决定静默通过/警告/硬阻止（见 §4.1）。

启动后仍必须做（不因启动前检查而放松）：`GetNamedPipeClientProcessId` + `TokenIsAppContainer` + `TokenAppContainerSid` 校验连上来的就是刚启动的进程；Job Object `KILL_ON_JOB_CLOSE` 与资源限额继续生效。

**TOCTOU 局限（必须写进文档）**：这是防文件被意外替换或恶意供应链的防线，**不是防本地提权的边界**；Host 自身的完整性由系统（安装器签名、WDAC、启动链）保证，不在 CardKit 范围内。WDAC/AppLocker 属 V2/V3 企业部署加固项，不在 Host 代码里硬编码。

### 4.1 trust policy 与失败分层（摘要；全表见细节文档）

| 模式 | 行为 | 适用 |
| --- | --- | --- |
| `strict` | 任何检查失败都硬阻止，用户无权覆盖 | 企业环境、系统内置、生产部署（V2） |
| `warn`（默认） | 按失败类型分层：低风险警告、高风险硬阻止 | 一般用户（V1 默认） |
| `dev` | 所有检查失败都警告并允许继续，签名可选（文件不存在/PE 非法仍无法启动） | 开发者本机（**MVP**） |

- **生效策略优先级**：用户配置 > manifest 的 `trust_policy` 建议 > 默认 `warn`。**`dev` 只能由用户本机显式设置，manifest 自己不得声明 `dev`**。企业可用注册表/WDAC 强制 `strict`，用户无权覆盖。
- **默认硬阻止**：文件不存在/不可读、PE 头损坏、**签名缺失/无效 + 哈希不匹配**（需走显式加白名单，不是确认对话框）、证书被吊销、企业策略禁止。
- **警告**：签名有效 + 哈希不匹配（低风险，可能运维）；签名缺失/无效 + 哈希匹配（中风险，开发版/过期）；证书过期（中风险）。签名有效 + 哈希匹配 = 静默通过。
- **频率限制**：同一 Provider 60 秒内拒绝/继续超过 3 次 → 暂停并提示“请检查配置”。
- **警告 UI 工程化（MVP 就要做）**：内容具体（失败原因/manifest 期望值/实际值/文件路径/签名状态/可能原因）；**默认焦点在“取消”**；无“永不再提示”；“仅本次继续”不持久化；持久化只能走“信任此版本并更新 manifest”（二次确认/输入确认）；高风险继续需输入卡片类型名；**任何一次“继续”都写审计日志**（时间、Provider、失败类型、用户、签名状态、哈希对比）。

## 5. 窗口边界：AppContainer 阻止 OpenDesktop + per-Provider 私有桌面 + DACL 冗余 + EnumDesktopWindows 审计（V1 最终形态）

**目标从“物理禁止创建窗口”改为“Provider 窗口不产生用户可见效果”**：AppContainer 无法阻止 `CreateWindowExW`（Spike 2），Job Object 不提供窗口限制，API Hook 易绕过；私有桌面可让窗口存在但用户看不到、不抢焦点、不进任务栏/Alt-Tab。

| 层 | 作用 | 性质 |
| --- | --- | --- |
| **AppContainer 阻止 `OpenDesktop("Default")`** | 逃逸路径被 OS 拒绝（Spike 4：err=5） | **主防线（OS 强制）** |
| **私有桌面（per-Provider，V1）** | Provider 窗口可创建但用户不可见；需给 AppContainer SID 授 `DESKTOP_ALL_ACCESS` | **主防线（隔离）** |
| **Default 桌面 DACL Deny `DESKTOP_CREATEWINDOW`** | 若未来 Windows 行为变化的兜底；Spike 4 中已成功设置/恢复但未被实际触发 | **纵深防御（冗余）** |
| **`EnumDesktopWindows(hDesk, ...)` 审计** | 事后发现异常窗口（启动后 10 秒、崩溃前、每 60 秒各查一次） | **审计（不主强制）** |

```mermaid
flowchart TB
    OS["AppContainer 阻止 OpenDesktop(Default)（err=5）<br/>主防线（OS 强制）"] --> H["Host"]
    H --> D["per-Provider 私有桌面<br/>CreateDesktopW(每 Provider 一个)；STARTUPINFO.lpDesktop<br/>给 AppContainer SID 授 DESKTOP_ALL_ACCESS"]
    H --> A["Default 桌面 DACL Deny DESKTOP_CREATEWINDOW<br/>纵深防御（冗余兜底）"]
    H --> E["EnumDesktopWindows(hDesk, ...) 审计<br/>启动后 10s / 崩溃前 / 每 60s"]
    D --> P["Provider 窗口在私有桌面：用户不可见"]
```

- **主防线 1（OS 强制）**：未打包 AppContainer 进程调用 `OpenDesktopW("Default", ...)` 直接被拒（Spike 4 实测 `handle=NULL, err=5`；GENERIC_ALL 与具体权限均失败），`SetThreadDesktop` 拿不到句柄。这比设计预期更强，不需要 DACL 拒绝来充当主防线。
- **主防线 2（隔离，per-Provider）**：V1 每个 Provider 一个独立私有桌面（如 `CreateDesktopW(name)`，按 Provider/SID/会话唯一命名），`STARTUPINFO.lpDesktop` 指向它；**必须给该 AppContainer SID 授 `DESKTOP_ALL_ACCESS`（0x000F01FF）**，否则 Provider 在私有桌面无法创建/使用窗口；私有桌面窗口对默认用户不可见（Spike 4：默认桌面 `FindWindowW` 为 NULL、截图无洋红；`EnumDesktopWindows(hDesk)` 可找到）。Host 持有 `HDESK`，Provider 退出/卸载时 `CloseDesktop`。
- **DACL 冗余**：仍可为 Default 桌面加对该 SID 的 Deny `DESKTOP_CREATEWINDOW`，仅作“未来 Windows 行为变化”的兜底；**不要为了触发它而人为削弱隔离**（Spike 4 中 `OpenDesktop` 已拒绝，DACL 设置/恢复成功但未被触发）。
- **审计（不主强制，V1 不用 WinEventHook）**：V1 用 `EnumDesktopWindows(hDesk, ...)` 主动查询，在**卡片启动后 10 秒、卡片崩溃前、每 60 秒**各跑一次（成本几乎为零）；与预期窗口/进程归属比对，异常则记审计日志并按策略终止/告警。`EnumDesktopWindows` 不是实时阻止机制；事件驱动的 `WinEventHook` 因 out-of-context 消息泵/派发限速/丢事件复杂且不可靠，**V1 从设计中移除**；若未来确认需要实时审计再作为补充审计源。
- **MVP 阶段**：不做私有桌面/DACL；Provider 不创建窗口是架构契约（开发者遵守）+ 完整性检查已足够验证；V1 用 per-Provider 私有桌面强制执行。

**Spike 4 结果（2026-12-20，通过；见 [记录](../spikes/private-desktop.md)）**：① 私有桌面 + AppContainer 下 `CreateWindowExW` + `ShowWindow` 成功（`IsWindowVisible=1`，需 Host 给 SID 授 `DESKTOP_ALL_ACCESS`）；② 默认桌面 `FindWindowW` 找不到该窗口，截图中心 RGB 非洋红；③ Provider `OpenDesktopW("Default", GENERIC_ALL/具体权限)` 均被拒 err=5，`SetThreadDesktop` 无句柄可用，桌面保持私有；④ Host 成功用 `SetSecurityInfo` 加 Deny `DESKTOP_CREATEWINDOW`（err=0）并恢复旧 DACL（err=0），未被实际触发；⑤ Host `EnumDesktopWindows(hDesk, ...)` 找到私有窗口并核对 PID 成功。

## 6. 连接与表面所有权（强制不变量）

- **每 Provider 一条 pipe**，名称含 `{sessionId}.{hostPid}.{connId}`；ACL 只授权当前用户 + 该 Provider 的 AppContainer SID + SYSTEM；不存在“一条 pipe 授权多个 SID”的问题。
- **身份来自内核**：详见 [04-ipc-protocol.md](04-ipc-protocol.md) §1、§2。Hello 仅交叉验证。
- **surface 由 Host 创建并授予**：Host `CreateFileMappingW`（MVP）或 D3D11 纹理（V1）→ `DuplicateHandle(..., hProvProc, ...)` → 控制消息只把句柄数值/元数据告诉 Provider。Provider 不创建、不转交 Host 对象。句柄是受控能力，不能由 Provider 伪造。Spike 1 已验证该路径在 AppContainer 下可行。
- AppContainer 下 Provider 无法主动打开 Host 对象，只能使用 Host 复制过来的句柄；低完整性标签/ACL 按要求设置。

## 7. AppContainer 启动与 ACL（MVP 起，宽松配置）

```mermaid
flowchart TB
    A["读取 manifest（appcontainer_name / allowed_dirs / writable_dirs / trust 字段）"] --> B["启动前完整性检查（§4）"]
    B --> C["CreateAppContainerProfile / DeriveAppContainerSidFromAppContainerName → SID"]
    C --> D["allowed_dirs：给 SID (OI)(CI)RX（递归）<br/>writable_dirs：给 SID (OI)(CI)M"]
    D --> E["CreateNamedPipe（每 Provider 一条）<br/>CreateProcess（SECURITY_CAPABILITIES，suspended）"]
    E --> F["AssignProcessToJobObject → ResumeThread"]
    F --> G["pipe 握手；身份核对 TokenIsAppContainer / SID"]
```

- **SDK `StartProvider(manifest)`** 统一做上面全部步骤（ADR-021）；MVP 与 V1 同一代码路径，仅 manifest 目录不同：MVP `allowed_dirs` 宽松（开发目录 + 系统 Python 目录），V1 收紧到 `python-mini` + 私有资产。
- `allowed_dirs`（RX）用于解释器、运行时、资产；`writable_dirs`（M）用于状态/临时输出；系统字体 `C:\Windows\Fonts` 默认可读（Spike 2 实测）。
- `appcontainer_name` 决定 profile/SID；Host 可复用已有 profile 或创建；启动前按 manifest 自动配 ACL；扩展 ACL 细节与路径校验见 [permissions-appcontainer.md](../details/host/permissions-appcontainer.md)。
- 网络：MVP 不授 capability，联网被 OS 拒；V1 `REQUEST_NETWORK` 经 Host 代理（capability + 用户授权 + 审计）。

## 8. 纵深防御清单

- 启动前：完整性检查（PE/签名/SHA-256/独占句柄）+ trust policy；失败按分层处理并审计。
- 管道 ACL + 服务端身份校验 + 一次性 token（仅连接期）+ 每 Provider 一条 pipe。
- Host 主动传句柄；不接受 Provider 传来的句柄/对象名；校验传回的数据形状/大小/范围。
- 所有 Action 经 Host 执行并审计；`OPEN_APP`/`OPEN_MENU` 等限流；KV ≤64KB/实例；状态文件原子写。
- Job Object：`KILL_ON_JOB_CLOSE`、内存/CPU 限额/看门狗。
- 窗口：V1 AppContainer 阻止 `OpenDesktop("Default")` + per-Provider 私有桌面为主防线；Default 桌面 DACL 为冗余；`EnumDesktopWindows(hDesk, ...)` 审计（启动后 10s/崩溃前/每 60s），**不用 WinEventHook**；MVP 架构契约并披露风险。
- AppContainer：默认无网络/无文件 capability；只读 `allowed_dirs`、只写 `writable_dirs`；联网走 Host 代理（V1）。

## 9. 免责声明与范围

只界定责任，不替代技术边界。MVP 起 Provider 在 AppContainer 内运行，但 **AppContainer 不禁止创建窗口**（Spike 2 实测）；MVP 阶段窗口/焦点契约靠开发者遵守并在文档披露，V1 由私有桌面 + DACL + 审计强制。若完全不做沙箱，免责声明必须明确“Provider 可创建窗口/访问网络，Host 不为其行为负责”。Host 自身完整性（安装器签名、WDAC、启动链）不在 CardKit 范围；启动前完整性检查的 TOCTOU 局限见 §4。

> 细节文档：[permissions-appcontainer.md](../details/host/permissions-appcontainer.md)、[provider-integrity.md](../details/host/provider-integrity.md)；Spike：[Spike 1](../spikes/appcontainer-d3d11.md)、[Spike 2](../spikes/appcontainer-python.md)、Spike 3/4（待追加）。
