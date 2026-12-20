# 07 · 安全：信任模型、沙箱与权限

> 层级：**框架层**。描述信任边界、权限与隔离机制的目标/阶段；ACL 构造、SID、令牌查询、Job 限额常量与 Spike 原始结果见 `docs/details/host/permissions-appcontainer.md`、[docs/spikes/appcontainer-d3d11.md](../spikes/appcontainer-d3d11.md)、[docs/spikes/appcontainer-python.md](../spikes/appcontainer-python.md)。

## 1. 核心原则

**API 级权限是“受控通道”，OS 级隔离才是“强制边界”。** Host 提供的“只允许调这些接口”的约定挡不住链接标准库就能 `socket()`、`CreateFileW`、`CreateWindowExW` 的 Provider。两者配合才完整。

但 OS 边界也有范围：**Spike 2 实测（2026-12-20）表明，未打包 AppContainer（`TokenIsAppContainer=1`、无 capability）并不禁止 `CreateWindowExW`——子进程能创建并显示窗口，Host 也能 `FindWindowW` 看到它**。因此“文件/网络”是 AppContainer 的强制边界，而“Provider 不拥有窗口”只能是架构契约，需要额外的 Host 策略（见 §5.2）。

## 2. 信任级别与阶段

| 信任级别 | 运行方式 | 约束 | 阶段 |
| --- | --- | --- | --- |
| 第一方/内部 | 普通进程 + Job Object | 内存/CPU 限额 + `KILL_ON_JOB_CLOSE`；按 PID 枚举窗口可审计 | MVP：**所有** Provider 采用此级 |
| 第三方/不可信 | AppContainer（未打包 exe 也支持）+ Job Object + 可选私有桌面 | 默认无网络/无文件能力（Spike 2 实测）；**不禁止窗口创建（Spike 2 实测）** → 需 Host 额外策略；`OpenProcess` Host 待单独验证；可声明 capability 经 Host 代理 | V1 目标 |

**阶段说明**：MVP 的 Provider 是普通进程 + Job Object，并非 AppContainer；AppContainer 是 V1 目标。前置 Spike 已做（2026-12-20）：

- **Spike 1**：AppContainer 内 D3D11 + Host 创建的共享纹理（`SHARED_NTHANDLE | SHARED_KEYEDMUTEX`）+ `DuplicateHandle` + `OpenSharedResource1` + keyed mutex 三帧同步通过；**DComp 不能直接 `SetContent(ID3D11Texture2D)`（E_INVALIDARG）**，Host 以 `IDCompositionSurface`（`BeginDraw`/`EndDraw`）拷贝呈现，屏幕截图验证通过。V1 因此多一次 Host 侧 GPU 拷贝，非零拷贝。
- **Spike 2**：最小 Python 3.13.12（212.9MB 副本）+ Pillow 12.2 + `C:\Windows\Fonts\arial.ttf` 在 AppContainer 内可运行（运行时目录给 SID RX、输出目录给 SID Modify）；未授权文件读写、无 capability 网络被拒；**`CreateWindowExW` 成功且可见（Host 确认同一 pid 的窗口）**。

两项均通过，AppContainer 仍按路线图在 V1 启用；若后续遇到阻断，MVP fallback 仍是“共享内存 + 普通进程 + Job Object”。混合信任模型（C++ AppContainer、Python 普通进程）为备选。

## 3. 威胁与对应控制

| 威胁 | 控制（MVP → V1） |
| --- | --- |
| 其他用户/远程进程连接 pipe | `PIPE_REJECT_REMOTE_CLIENTS`；ACL 只授当前用户 + 该 Provider AppContainer SID（若有）+ SYSTEM；一次性连接 token；Host 校验 pipe 客户端进程 token。 |
| Provider 伪报身份（Hello 自报 pid/完整性） | **不信 Hello**：`GetNamedPipeClientProcessId` → `OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION)` → `OpenProcessToken` → `TokenIsAppContainer` / `TokenAppContainerSid` / `TokenIntegrityLevel` 对 manifest/预期校验；不一致立即断开。 |
| Provider 伪造/转交共享对象 | Host 创建所有 surface 并主动 `DuplicateHandle` 给 Provider；Host 不接受 Provider 传来的句柄/对象名；打开资源前校验。 |
| Provider 越权动作（开应用、改状态、弹菜单） | 所有 `ActionRequest` 经 Host Policy 校验、限流、审计后执行；KV 上限 64KB/实例；`OPEN_MENU` 由 Host 的受控 OverlayWindow 显示并管焦点/关闭。 |
| Provider 创建窗口/抢焦点/遮挡桌面 | 契约禁止。**AppContainer 不自动阻止窗口创建（Spike 2 实测）**；Host 应对**所有** Provider（含 AppContainer）用 `EnumWindows`/`FindWindow` 按 PID 扫描本进程窗口，发现即终止（V1 待实现/验证）；更强方案如私有桌面/窗口站待评估。 |
| Provider 崩溃/忙碌拖垮 Host | 独立进程；Job Object `KILL_ON_JOB_CLOSE` + 可选内存/CPU 限额；心跳失联/pipe 断开检测；异步回调与响应看门狗（只告警）；Host 内置占位卡片。 |
| Provider 恶意刷消息/超大消息 | 控制消息 1MB 上限，超限断开；控制消息限流/背压；每 Provider 一条 pipe 隔离；`OPEN_MENU` 等动作限流。 |
| Provider 直接联网/读文件（MVP 普通进程） | MVP 无 OS 强制；靠审计/契约/已知风险披露；V1 AppContainer 无 capability 时网络/文件被 OS 拒绝（Spike 2 实测）；需要时经 Host 代理（`REQUEST_NETWORK`，capability + 用户授权 + 审计）。 |
| 菜单/浮层滥用焦点 | 主 `HostWindow` 始终 `WS_EX_NOACTIVATE`；仅受控 `OverlayWindow` 可激活；`WM_ACTIVATEAPP(FALSE)`/`WM_KILLFOCUS` 立即关闭。 |
| 低完整性/AppContainer 下共享对象打不开 | 共享对象 DACL + Low integrity label（SACL）配置（V1）；Spike 1 中 Host 创建共享纹理 + `DuplicateHandle` + keyed mutex 的路径已通过；失败返回/诊断见细节文档。 |
| 状态文件损坏/部分写 | 临时文件 + `MoveFileEx(MOVEFILE_REPLACE_EXISTING)` 原子替换；坏文件备份不覆盖。 |

## 4. 连接与表面所有权（强制不变量）

- **每 Provider 一条 pipe**，名称含 `{sessionId}.{hostPid}.{connId}`；ACL 只授权当前用户 + 该 Provider 的 AppContainer SID + SYSTEM；不存在“一条 pipe 授权多个 SID”的问题。
- **身份来自内核**：详见 [04-ipc-protocol.md](04-ipc-protocol.md) §1、§2。Hello 仅交叉验证。
- **surface 由 Host 创建并授予**：Host `CreateFileMappingW`（MVP）或 D3D11 纹理（V1）→ `DuplicateHandle(..., hProvProc, ...)` → 控制消息只把句柄数值/元数据告诉 Provider。Provider 不创建、不转交 Host 对象。句柄是受控能力，不能由 Provider 伪造。Spike 1 已验证该路径在 AppContainer 下可行。
- **AppContainer 下**：Provider 无法主动打开 Host 对象，只能使用 Host 复制过来的句柄；低完整性标签/ACL 按要求设置。

## 5. AppContainer 启动流程（V1，非 MSIX 可用）

```mermaid
flowchart TB
    A["CreateAppContainerProfile<br/>或 DeriveAppContainerSidFromAppContainerName"] --> B["SECURITY_CAPABILITIES<br/>通常不授予 capability"]
    B --> C["STARTUPINFOEX<br/>PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES"]
    C --> D["CreateProcess(provider.exe, ...)"]
    D --> E["AssignProcessToJobObject<br/>KILL_ON_JOB_CLOSE + 可选内存/CPU 限额"]
    E --> F["管道 ACL 授予该 AppContainer SID<br/>运行时/资产目录 FILE_READ_EXECUTE；可写目录 Modify"]
```

**Spike 实测（2026-12-20）**：

- 未授权路径读写被拒（`PermissionError`：写用户 Temp、读 `NTUSER.DAT`）；无 capability 网络被拒（`WinError 10013`，WSAEACCES）；`TokenIsAppContainer=1`。
- **窗口创建不被拒**：`CreateWindowExW` 成功（`hwnd` 有效、`last_error=0`），`ShowWindow` 后 `IsWindowVisible=true`，Host `FindWindowW` 找到同一子进程 pid 的可见窗口。原“CreateWindowExW 返回 ERROR_ACCESS_DENIED / 创建 QWidget 直接崩”的结论作废。
- **Python/Pillow**：最小运行时目录与脚本授 AppContainer SID RX（递归），输出目录授 Modify；`C:\Windows\Fonts\arial.ttf` 无需额外授权即可被 Pillow 字体加载；`Pillow 12.2.0` 渲染并保存 PNG 成功。
- **D3D11/DComp**：AppContainer 内 D3D11 设备、`OpenSharedResource1`、keyed mutex 正常；DComp 呈现需 Host 经 `IDCompositionSurface` 拷贝（见 Spike 1）。

### 5.1 AppContainer 的已知缺口

- **不阻止窗口创建**（Spike 2 实测）：必须在 Host 侧用窗口扫描/终止或私有桌面等额外措施实现“无窗口契约”；仅靠 AppContainer 不够。
- AppContainer 不天然围住交互桌面（进程内仍可 `OpenDesktopW("Default") + SetThreadDesktop` 重挂）。严格做法是叠加私有桌面（带 DACL 的 alternate desktop，子进程初始就放入）；对卡片 Provider 可接受——它拿不到 Host 的窗口/纹理句柄，桌面重挂改变不了管控模型。
- 未安装 `internetClient` 等 capability 时网络被 OS 拒；`OpenProcess` Host 的拒绝本轮未单独测试，仍按设计目标验证。

## 6. 纵深防御清单

- 管道 ACL + 服务端身份校验 + 一次性 token（仅连接期）+ 每 Provider 一条 pipe。
- Host 主动传句柄；不接受 Provider 传来的句柄/对象名；校验传回的数据形状/大小/范围。
- 所有 Action 经 Host 执行并审计；`OPEN_APP`/`OPEN_MENU` 等限流；KV ≤64KB/实例；状态文件原子写。
- Job Object：`KILL_ON_JOB_CLOSE`；MVP 至少用此；内存/CPU 限额/看门狗按 `docs/details/host/permissions-appcontainer.md` 落地。
- **所有 Provider（含 AppContainer）**：按 PID 扫描本进程窗口，发现即终止（Spike 2 证明 AppContainer 可创建窗口，故不能只扫普通进程；V1 实现）。
- AppContainer 里 Provider 没网；联网走 Host 代理（`REQUEST_NETWORK`，V1），Host 审核 URL、限流、审计。

## 7. 免责声明定位

只界定责任，不替代技术边界。至少把 Job Object 用上；第三方 AppContainer 是 V1 目标。如果完全不做沙箱，免责声明**必须写**且明确“Provider 可创建窗口/访问网络，Host 不为其行为负责”——但这只解决“出了事谁负责”，不解决“Provider 能不能破坏体验”。MVP 的 Provider 为普通进程是分阶段的已知限制，必须在文档中显式披露。

> 细节文档与 Spike：`docs/details/host/permissions-appcontainer.md`、[Spike 1](../spikes/appcontainer-d3d11.md)、[Spike 2](../spikes/appcontainer-python.md)。
