<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# 00 · 总览：目标、角色与架构

> 层级：**框架层**。本文只描述角色、模块划分、数据流、接口边界与不变量；字段、常量、算法与公式放在 `docs/details/`。
> 状态：**已评审通过（2026-12-20 第一轮）并合并 `main`**；第二轮评审决策已落入 `docs/framework/` 与 `docs/details/`（ADR-020/021、MVP 起 AppContainer、启动前完整性检查、Spike 3/4）。上游依据：[桌面卡片库设计思路.md](../../桌面卡片库设计思路.md) 与 `09-decisions.md`。

## 1. 项目定位

**CardKit 是一个运行在 Windows 上的桌面卡片平台**：Provider 只关心“画什么、何时画、哪些区域可交互”；位置、尺寸、层级、DPI、遮挡、桌面图标避让由 Host 决策。

MVP 的验收目标：在 NormalWindowMode 的 Host 窗口里同时显示两张卡片——每秒自动刷新的 Clock（2×2，Python，TICK 驱动）与带“刷新”按钮的 Weather（2×2，Python，Event 驱动）；Host 退出时 Provider 被 Job Object 清理；`LayoutSnapshot` 可在重启后恢复。

## 2. 角色与边界

| 角色 | 是什么 | 拥有什么 | 不做什么 |
| --- | --- | --- | --- |
| **Host** | 用户会话中的常驻 C++ 进程；桌面上每块显示器一个 `HostWindow`，另有受控 `OverlayWindow` | 窗口、DComp 视觉树、位置/尺寸/层级、surface 池、调度与生命周期、KV 与布局持久化、权限与 Action 执行 | 不理解卡片内部视觉结构；不替 Provider 决定画什么 |
| **Provider** | 独立的计算进程（C++ / Python 等），MVP 起为 **AppContainer（宽松 `allowed_dirs` 配置）+ Job Object**（ADR-021） | 自己的进程内状态、离屏 Canvas、待提交帧、HitRegion、ActionRequest | 不拥有窗口/HWND；不直接画屏幕；不拥有 CardInstance；不直接读共享 surface 以外的 Host 对象 |
| **SDK** | 各语言的开发库：C++ 核心 + C ABI + 薄绑定 | 协议编解码、管道客户端、共享内存帧写入、生命周期回调、Canvas 抽象 | 不实现另一套协议或 IPC；不把 Host 内部对象暴露给 Provider 代码 |

核心不变量（任何实现与改动都不得破坏）：

1. **Host 是唯一的 UI 进程与位置权威**；Provider 只提交离屏帧、HitRegion 与 ActionRequest。
2. **没有“每卡片一窗口”**：卡片是 Host 视觉树里的 visual；Host 只为“每显示器 + 受控浮层”建窗口，Provider 不创建、不拥有任何窗口。**这是架构契约，不是 AppContainer 的自动保证**——Spike 2 实测 AppContainer 仍能 `CreateWindowExW` 并显示窗口，V1 需 Host 额外策略强制（见 [07-security.md](07-security.md)）。
3. **Host 拥有 surface 生命周期**：surface 由 Host 创建并通过 `DuplicateHandle` 交给 Provider；Provider 只写入，不创建、不转交、不伪造 Host 侧对象。
4. **Host 状态权威**：实例表、布局、KV、可见性、生命周期状态以 Host 为准；Provider 通过协议消息与 ActionRequest 请求改变，Host 校验后执行并持久化。
5. **Provider 之间互不可见、互不直接调用**；跨卡片行为只能经 Host 的 Action/布局规则发生。
6. **Host 不被单个 Provider 阻塞**：Provider 回调是异步的；Host 合成周期只检查并消费已就绪的帧。

## 3. 系统上下文

```mermaid
flowchart LR
    subgraph SESSION["当前登录用户会话"]
        HOST["Host 进程<br/>HostWindow × 显示器<br/>OverlayWindow（受控）"]
        P1["Provider A 进程<br/>Clock · Python"]
        P2["Provider B 进程<br/>Weather · Python"]
        P1 -.->|"离屏帧 / 交互声明 / Action"| HOST
        P2 -.->|"离屏帧 / 交互声明 / Action"| HOST
        HOST -.->|"IPC 控制消息 / Event"| P1
        HOST -.->|"IPC 控制消息 / Event"| P2
    end
    P1 -->|"写：Host 授予的共享内存帧槽（BGRA）"| HOST
    P2 -->|"写：Host 授予的共享内存帧槽（BGRA）"| HOST
    HOST -->|"IDCompositionSurface + DComp 合成"| DISPLAY["桌面显示器"]
    HOST <-->|"布局 / KV / 恢复"| STORE["LocalAppData<br/>providers · layout · state"]
    HOST -->|"启动 / Job Object / 重启"| P1
    HOST -->|"启动 / Job Object / 重启"| P2
```

更细的模块数据流见 [01-host.md](01-host.md)；Provider 侧流程见 [02-provider.md](02-provider.md)。

## 4. 架构分层与边界

```mermaid
flowchart TB
    subgraph H["Host（C++20 / MSVC）"]
        HUI["窗口与输入<br/>HostWindow · OverlayWindow"]
        HREG["实例注册表 Registry<br/>CardInstance"]
        HLAY["布局引擎 Layout"]
        HSCH["调度与生命周期 Scheduler"]
        HIPC["IPC Server<br/>Named Pipe + IOCP"]
        HFT["帧接收 FrameTransport"]
        HCOMP["合成 Compositor<br/>D3D11 + IDCompositionSurface + DComp"]
        HSTORE["持久化 Store<br/>manifest · layout · state"]
        HPOL["权限与策略 Policy<br/>AppContainer · Job Object · 完整性 · 审计"]
    end
    subgraph SDK["SDK"]
        CORE["C++ 核心<br/>协议 · 管道 · 帧写入 · 生命周期"]
        ABI["C ABI（MVP 内部边界；V1 公开稳定）"]
        PY["Python SDK<br/>pybind11 + Pillow Canvas"]
        CPP["公开 C++ SDK<br/>（V1）Direct2D Canvas"]
    end
    HUI <--> HREG
    HUI --> HLAY
    HLAY <--> HREG
    HSCH <--> HREG
    HIPC <--> HSCH
    HIPC <--> HFT
    HFT --> HCOMP
    HUI --> HCOMP
    HSTORE <--> HREG
    HSTORE <--> HLAY
    HSCH --> HPOL
    HIPC <-->|"Named Pipe（每 Provider 一条）"| CORE
    CORE <--> ABI
    ABI <--> PY
    ABI <--> CPP
```

边界规则：

- **Host 与 Provider 之间只有协议**（Named Pipe 控制消息 + Host 授予的共享内存帧槽）；没有 DLL 内嵌的公共路径（内嵌模式属于 V3）。
- **Host 内部 UI 线程是 DComp 的唯一操作者**；IPC/调度线线程不能直接改视觉树。
- **SDK 内部分层**：C++ 核心是唯一协议实现；语言绑定只做薄封装与 Canvas 后端选择。详见 [03-sdk.md](03-sdk.md)。

## 5. 阶段边界

| 阶段 | 定位 | 是否在本次框架范围 |
| --- | --- | --- |
| **MVP 前置 Spike** | **Spike 1/2 已完成并通过评审**（2026-12-20）；**Spike 3 已测并失败**（共享 composition surface 不返回 `IDCompositionSurface`，V1 走拷贝）；**Spike 4 已测并通过**（私有桌面窗口不可见；`OpenDesktop("Default")` 在 AppContainer 中 err=5 被拒；Default DACL 已成功设置/恢复但未被实际触发）。结果见 [docs/spikes/](../spikes/README.md) | 是（已做/进行中） |
| **MVP** | 空仓库跑通闭环：NormalWindowMode（单显示器）、Named Pipe + Protobuf、Host 创建共享内存 BGRA 双缓冲、Python SDK（pybind11 + Pillow）、网格布局、四回调生命周期、**AppContainer（宽松 `allowed_dirs`，SDK `StartProvider(manifest)`）+ Job Object + 启动前完整性检查（`dev` 策略 + 自签名证书 + 工程化警告 UI）**、`LayoutSnapshot`；示例 Clock + Weather | 是 |
| **V1** | 公开 C++ SDK 与稳定 C ABI、D3D11 共享纹理（呈现走已验证的 `IDCompositionSurface` 拷贝；Spike 3 零拷贝路径失败）、AppContainer 收紧（python-mini/私有资产）、**AppContainer 阻止 OpenDesktop("Default") + per-Provider 私有桌面 + DACL 冗余 + EnumDesktopWindows 审计**（Spike 4 验证；ADR-022；不用 WinEventHook）、完整性 `warn` 策略、Per-Monitor V2 + 多屏、预热池、完整状态机、桌面图标避让起步、崩溃恢复 | 否（本框架预留接口） |
| **V2** | WorkerW 桌面挂靠（验证目标）、DComp 动画、Provider 权限声明、帧率分级、z-order 遮挡检测、精确图标避让、完整性 `strict` 与企业策略（WDAC/AppLocker） | 否 |
| **V3** | 第一方内嵌 DLL、多用户会话、GPU 剖析、Rust/C# 绑定示例 | 否 |

**MVP 明确不做**：D3D11 共享纹理与零拷贝呈现（Spike 3 决定 V1 路径）、公开 C++ SDK、私有桌面/窗口强制（V1）、桌面图标避让、遮挡检测、多屏、WorkerW 挂靠、键盘/文本/IME 输入、动画、emoji/复杂文本（V1 走 DirectWrite）；完整性策略只用 `dev`（`warn` 是 V1，`strict`/企业策略是 V2）。

**第三轮评审（2026-12-20）**：确认 V1 拷贝路径（不追 Presentation API）；窗口边界采用 ADR-022 最终模型；Host 生产构建 = MSVC + Windows SDK 10.0.26100.0+；MVP 不做私有桌面/DACL；两条新工作规范（对话不入库、不硬编码路径）落到 .gitignore 与 CONTRIBUTING。

**第二轮评审决定（2026-12-20）**：MVP 起就直接使用 AppContainer（宽松 `allowed_dirs` 配置），不再走“普通进程 → AppContainer”迁移——MVP 与 V1 的启动代码路径相同，仅 manifest 的 `allowed_dirs`/`writable_dirs` 内容不同（ADR-021）。MVP 同时上线启动前完整性检查与分层警告策略（MVP `dev`、V1 `warn`、V2 `strict`/企业策略；ADR-020）。私有桌面窗口强制由 Spike 4 验证通过（私有桌面不可见；OpenDesktop(Default) 被拒 err=5；Default DACL 未实际触发；WinEventHook 待实现）；Spike 3 已失败，V1 走已验证的拷贝路径。

**前置 Spike 结论（2026-12-20，详见 [Spike 1](../spikes/appcontainer-d3d11.md)、[Spike 2](../spikes/appcontainer-python.md)）**：

- **Spike 1**：AppContainer 内 D3D11 + Host 创建的共享纹理（`SHARED_NTHANDLE | SHARED_KEYEDMUTEX`）+ `DuplicateHandle` + `OpenSharedResource1` + keyed mutex 三帧同步均通过；**但 DComp 不能直接 `SetContent(ID3D11Texture2D)`（E_INVALIDARG）**，Host 必须拷贝到 `IDCompositionSurface`（`BeginDraw`/`EndDraw`）再 `SetContent`——V1 多一次 Host 侧 GPU 拷贝，非零拷贝；屏幕截图验证通过。
- **Spike 2**：最小 Python 3.13.12（212.9MB）+ Pillow 12.2 + `C:\Windows\Fonts\arial.ttf` 在 AppContainer 内可运行（运行时目录授 SID RX、输出目录授 Modify）；未授权文件读写和无 capability 网络被拒；**但 `CreateWindowExW` 成功且窗口可见**——原“AppContainer 禁止创建窗口”的假设作废，V1 需 Host 策略强制无窗口契约。

**追加 Spike（不阻塞 MVP，结果写入 ADR-018/019 与对应 spike 记录）**：

- **Spike 3（失败，2026-12-20）**：`DCompositionCreateSurfaceHandle` → `DuplicateHandle` → `CreateSurfaceFromHandle` → `BeginDraw` 零拷贝路径失败：`CreateSurfaceFromHandle` 返回的是给 `SetContent` 用的不透明包装，Host/Provider 对其 QI `IDCompositionSurface` 均为 `0x80004002 E_NOINTERFACE`，无法 `BeginDraw`。按决策树 V1 走已验证的 `IDCompositionSurface` 拷贝；[记录](../spikes/dcomp-shared-surface.md)。
- **Spike 4（通过，2026-12-20）**：AppContainer + 私有桌面可 `CreateWindowExW`/`ShowWindow`；默认桌面 `FindWindowW` 找不到、截图非洋红；`EnumDesktopWindows(hDesk)` 能审计；Provider `OpenDesktopW("Default")` 被拒 err=5，`SetThreadDesktop` 无法取得句柄；Host 成功设置并恢复 Default 桌面 Deny `DESKTOP_CREATEWINDOW`（因上一步已拒绝，DACL 路径未被实际触发）。**最终 V1 模型（第三轮评审，ADR-022）**：AppContainer 阻止 OpenDesktop + **per-Provider 私有桌面** 主防线，DACL 冗余，`EnumDesktopWindows(hDesk, ...)` 审计（启动后 10s/崩溃前/每 60s）；**不用 WinEventHook**。见 [记录](../spikes/private-desktop.md)。

## 6. 文档地图

| 框架文档 | 主题 | 对应细节文档（落地时补） |
| --- | --- | --- |
| [00-overview.md](00-overview.md) | 定位、角色、整体架构、阶段边界 | — |
| [01-host.md](01-host.md) | Host 模块划分、线程与数据流 | `docs/details/host/*` |
| [02-provider.md](02-provider.md) | Provider 进程生命周期、协议交互、回调 | `docs/details/sdk/*` |
| [03-sdk.md](03-sdk.md) | SDK 分层、C ABI 边界、Canvas 后端位置 | `docs/details/sdk/c-abi.md` 等 |
| [04-ipc-protocol.md](04-ipc-protocol.md) | 传输、握手、消息家族、时序、错误 | `docs/details/protocol/*` |
| [05-frame-transport.md](05-frame-transport.md) | 帧模型、surface 归属、同步、背压 | `docs/details/protocol/frame-transport.md` 等 |
| [06-layout.md](06-layout.md) | 布局引擎职责、坐标系统、布局槽 | `docs/details/host/layout-grid.md` 等 |
| [07-security.md](07-security.md) | 信任模型、沙箱、权限边界、启动前完整性、信任策略 | `docs/details/host/permissions-appcontainer.md`、`docs/details/host/provider-integrity.md` |
| [08-lifecycle.md](08-lifecycle.md) | 状态机、调度、更新节拍、崩溃恢复 | `docs/details/algorithms/fps-tiering.md` 等 |
| [09-decisions.md](09-decisions.md) | 关键决策记录（ADR） | — |

规则：框架层只写“什么和什么连、按什么顺序走”；`docs/details/` 一功能一文件，写算法、公式、字段、边界条件。代码目录下每个模块必须在 `docs/details/` 有对应文档才能提交。
