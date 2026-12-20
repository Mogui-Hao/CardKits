<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# 01 · Host：模块划分与内部数据流

> 层级：**框架层**。描述 Host 内部模块边界、线程模型与数据流；模块内的算法、字段、常量见 `docs/details/host/*` 等。上游依据：[00-overview.md](00-overview.md)、[桌面卡片库设计思路.md §4](../../桌面卡片库设计思路.md)。

## 1. 职责与不变量

Host 是用户会话中的常驻 C++ 进程，唯一拥有 UI 与布局权威。它必须：

- 维护显示器 → `HostWindow`、受控 `OverlayWindow`、DComp 视觉树与卡片 visual；
- 发现并启动 Provider、管理每 Provider 的管道连接、Job Object、心跳与崩溃重启；
- 维护 `CardInstance` 注册表（布局槽、可见性、生命周期、KV、尺寸档位）；
- 执行网格布局与坐标换算，决定每张卡片的位置/尺寸/DPI；
- 将 Provider 提交的帧槽转成 D3D11 纹理并合成；
- 把指针输入按 HitMap 路由为 `Event`，校验并执行 `ActionRequest`；
- 持久化 manifest 派生的安装信息（只读）、`layout.json`、`state/{instance_id}.json`。

**不做**：不解析卡片内部视觉结构（只把整帧当一张纹理）、不替 Provider 渲染卡片内容、不在 UI 线程上等待 Provider 回调。崩溃占位卡片是 Host 自己绘制的唯一内置内容（视觉元素由 Host 控制）。

## 2. 模块划分

```mermaid
flowchart TB
    subgraph BOOT["启动与恢复"]
        APP["App / Bootstrap"]
        STORE["Store<br/>manifest · layout · state"]
        CLI["cardkit-cli 管理入口"]
    end
    subgraph CORE["实例与决策"]
        REG["Registry<br/>CardInstance 表"]
        LAY["Layout Engine<br/>网格/自由/列表（策略）"]
        SCH["Scheduler<br/>生命周期 · 更新请求 · 看门狗"]
        POL["Policy<br/>权限/限额/审计"]
    end
    subgraph RUNTIME["运行时与呈现"]
        LAUNCH["ProviderHost<br/>启动 · Job Object · 重启"]
        IPC["IPC Server<br/>每 Provider 一条 Named Pipe · IOCP"]
        FT["FrameTransport<br/>surface 池 · slot 所有权 · 帧接收"]
        WIN["WindowManager<br/>HostWindow · OverlayWindow"]
        COMP["Compositor<br/>D3D11 · IDCompositionSurface · DComp 视觉树"]
        INP["InputRouter<br/>HitMap · 命中测试 · 坐标换算"]
    end
    APP --> STORE
    APP --> REG
    APP --> LAY
    APP --> LAUNCH
    CLI --> REG
    CLI --> LAY
    LAUNCH --> IPC
    IPC --> SCH
    SCH --> REG
    SCH --> FT
    FT --> COMP
    REG --> WIN
    WIN --> COMP
    WIN --> INP
    INP --> SCH
    SCH --> LAUNCH
    POL --- LAUNCH
    POL --- SCH
    POL --- INP
    REG --> STORE
    LAY --> REG
```

| 模块 | 负责 | 不负责 | 主要交互 |
| --- | --- | --- | --- |
| **App / Bootstrap** | 单实例守卫、读 manifest/layout/state、初始化各子系统、创建可视化窗口、启动恢复、退出收尾 | 业务调度细节 | 所有模块的装配 |
| **ProviderHost** | 启动 Provider `CreateProcess`、建立 Job Object、传 pipe 名与一次性 token、心跳失联判定、退出清理、指数退避重启 | 协议编解码、帧内容 | IPC、Scheduler、Policy |
| **IPC Server** | 为每 Provider 建一条 Named Pipe，IOCP 收发、长度前缀与 Protobuf 编解码、身份校验、版本协商、控制消息 Ack | 心跳业务判定、UI 操作 | ProviderHost、Scheduler、FrameTransport |
| **Registry** | `CardInstance` 的主表：`instance_id`、`card_type`、布局槽、可见性、尺寸档位、状态、KV 引用 | 绘制、调度计时 | Layout、Scheduler、Store |
| **Layout Engine** | 可插拔布局策略（MVP 网格）；放置/移动/缩放的合法性与冲突；坐标换算；输出实例矩形；`LayoutSnapshot` | 窗口绘制、DPI 变更事件来源 | Registry、Store、InputRouter、Compositor |
| **Scheduler** | 生命周期状态机；产生 `RequestUpdate(TICK/USER/VISIBLE)`；帧合并与就绪判定；响应超时看门狗；可见性信号驱动暂停/恢复；发 `Resize`/`Visible` 等命令 | 解码、绘制 | IPC、Registry、FrameTransport、ProviderHost |
| **FrameTransport** | surface 池所有权（Host 创建、`DuplicateHandle`）、slot 状态机、帧接收/丢弃、`FrameAck`、Resize 时重建、LRU 释放 | 像素合成、协议编解码 | IPC、Compositor、Scheduler |
| **WindowManager** | 创建/维护每显示器 `HostWindow`（全屏、`WS_EX_NOACTIVATE`、`HTTRANSPARENT` 命中）与受控 `OverlayWindow`；窗口消息泵；把输入消息交给 InputRouter | 卡片内容、视觉布局细节 | Compositor、InputRouter |
| **Compositor** | D3D11 设备 + DComp 视觉树；把帧内容更新到 DComp 的 `IDCompositionSurface`（`BeginDraw`/`EndDraw`；MVP 从 BGRA 槽拷入 update texture，V1 从 keyed-mutex 共享纹理拷入）；DComp root visual 与卡片 visual 的增删/偏移/裁剪/圆角/阴影/透明度；按合成周期提交 | 帧槽生命周期、Provider 调度 | FrameTransport、Registry、WindowManager |
| **InputRouter** | 以各卡片最新已消费帧的 HitMap 做从顶到底的命中测试；屏幕坐标 → 卡片本地物理像素；生成 `Event` | 理解按钮语义、执行 Action | WindowManager、Registry、Scheduler |
| **Policy** | 权限/能力校验、Action 限流与审计、Job Object 限额策略（MVP：Job Object + 可选限额） | 具体执行 | ProviderHost、Scheduler、InputRouter |
| **Store** | 读 manifest 目录；原子持久化 `layout.json` 与 `state/{instance_id}.json`；启动恢复 | 协议、UI | App、Registry、Layout |
| **Diagnostics** | 日志、状态快照、调试工具接口（`tools/cardkit-debug`） | 运行时决策 | 所有模块（只读投影） |

## 3. 线程模型

| 执行上下文 | 拥有/可操作 | 不得做 |
| --- | --- | --- |
| **UI 线程（主线程）** | HWND 消息泵；`HostWindow`/`OverlayWindow`；DComp 设备与视觉树；合成周期 | 等待 Provider 回调；阻塞式管道读写；执行长耗时布局/IO |
| **IPC / IOCP 线程** | Named Pipe 完成端口、帧消息解码、连接身份校验；向 UI 线程投递事件队列 | 直接碰 HWND、DComp、Registry 可变状态（须经投递/加锁边界） |
| **Scheduler / Watchdog** | 定时器（TICK）、响应超时诊断、心跳失联判定、重启退避；产生要发给 Provider 的命令并投递给 IPC 线程 | 直接碰 UI；阻塞 UI 线程 |
| **Worker（按需）** | 大块 BGRA 拷贝/纹理上传的卸载（V1 可优化；MVP 可在 UI 线程完成，但必须有预算） | 修改视觉树所有权（须回 UI 线程提交） |

线程边界规则：

1. **只有 UI 线程修改 DComp 视觉树/HWND**；其他线程通过“投递到 UI 队列”请求。
2. **只有 FrameTransport 的加锁/原子状态修改 slot 归属**；UI 线程不得直接写 Provider 正在写的槽。
3. **UI 线程的合成周期绝不等待 Provider**：周期到点只扫描“已就绪可消费”的帧并消费最新者。合帧周期目标：

$$
T_{\text{compose}} = \frac{1}{\text{target\_fps}},\qquad \text{MVP target\_fps}=60 \Rightarrow T_{\text{compose}}\approx 16.6\,\text{ms}
$$

4. **响应超时是诊断而非同步等待**：`RequestUpdate` 发出时由 Scheduler 记下时间戳，之后新帧到达时计算响应时间：

$$
T_{\text{response}} = t_{\text{frame\_ready}} - t_{\text{request\_sent}}
$$

若 $T_{\text{response}} > T_{\text{warn}}$（$T_{\text{warn}}$ 取 50–100ms，细节文档定值），仅记录告警，不取消请求、不阻塞合成、不暂停其他 Provider。

5. **Provider 回调不在 Host 线程执行**：Provider 是独立进程，`on_update` 异步运行于其 SDK 调度线程；Host 只收帧与消息。

## 4. 核心数据流与时序

### 4.1 启动 → 发现 → 握手 → 实例化

```mermaid
sequenceDiagram
    autonumber
    participant Boot as App/Bootstrap
    participant Store as Store
    participant Host as ProviderHost/IPC
    participant Prov as Provider 进程
    participant Reg as Registry/Scheduler
    Boot->>Store: 读 manifest 目录 + layout.json + state/
    Store-->>Boot: card_types、instances、kv
    Boot->>Boot: 创建 HostWindow（每显示器）+ DComp root visual
    Boot->>Host: 为每个需要的 card_type 启动 Provider
    Host->>Host: CreateNamedPipe(专属名) + CreateProcess + AssignProcessToJobObject
    Prov->>Host: 连接 pipe；Hello(proto_versions, …)
    Host->>Host: GetNamedPipeClientProcessId + 校验 token/AppContainer 身份
    Host-->>Prov: Welcome(selected, range, theme, dpi)
    Boot->>Reg: 恢复实例（instance_id、card_type、cell、kv）
    Reg->>Host: CreateInstance(instance_id, card_type, size_class, theme, init_kv) 经 Scheduler
    Host-->>Prov: CreateInstance
    Prov->>Prov: on_create → 渲染首帧
    Prov-->>Host: 写 Host 提供的 shm slot（READY） + FrameUpdate
    Host-->>Prov: FrameAck（消费后）
```

### 4.2 帧路径（MVP，共享内存）

```mermaid
sequenceDiagram
    autonumber
    participant P as Provider SDK
    participant IPC as Host IPC 线程
    participant FT as FrameTransport
    participant UI as Host UI/Compositor
    participant D as DComp/DWM
    P->>P: 选一个 FREE slot → 画 BGRA → 置 READY(seq)
    P->>IPC: FrameUpdate(instance_id, seq, dirty_rects, hits)
    IPC->>FT: 标记实例有新帧 / 投递 UI 就绪
    Note over UI: 合成周期到点（不等待 Provider）
    UI->>FT: 取最新 READY(seq) → 置 CONSUMING
    UI->>UI: BeginDraw(IDCompositionSurface) → 拷/更新 BGRA 到 update texture → EndDraw
    UI->>D: visual.SetContent(surface) + Commit
    UI->>FT: 消费完置 FREE
    UI-->>P: FrameAck(instance_id, seq)
    P->>P: 收到 Ack，slot 可复用
```

更精确的槽状态机、背压与并发不变量见 [05-frame-transport.md](05-frame-transport.md)。

**Spike 1 修正（2026-12-20）**：`IDCompositionVisual::SetContent` 不接受 `ID3D11Texture2D`（带/不带 keyed mutex 都返回 `E_INVALIDARG`）；Host 统一通过 DComp 拥有的 `IDCompositionSurface` 呈现（`CreateSurface` → `BeginDraw` → 拷贝 → `EndDraw` → `SetContent(surface)` → `Commit`）。V1 共享纹理因此多一次 Host 侧 GPU 拷贝；证据见 [docs/spikes/appcontainer-d3d11.md](../spikes/appcontainer-d3d11.md)。

### 4.3 输入 → 事件 → Action

```mermaid
sequenceDiagram
    autonumber
    participant U as 用户指针
    participant W as WindowManager/InputRouter
    participant S as Scheduler/Registry
    participant P as Provider SDK
    U->>W: WM_MOUSE*/WM_POINTER*（HostWindow）
    W->>W: 屏幕坐标 → 本地物理像素；按 z 序查最新帧 HitMap
    alt 命中 HitRegion
        W->>P: Event(instance_id, type, hit_id, local_xy, modifiers)
        P->>P: on_event → 可能更新 KV / 返回 ActionRequest / 重绘
        P-->>S: ActionRequest(OPEN_APP/SET_KV/REQUEST_RESIZE/OPEN_MENU/CLOSE_MENU/LOG)
        S->>S: Policy 校验/限流/审计 → 执行（如 ShellExecute、改 KV、开 OverlayWindow）
    else 空白区域
        W->>W: WM_NCHITTEST 返回 HTTRANSPARENT（需 spike 验证跨进程穿透）
    end
```

`ActionRequest` 也可以不来自 `on_event`（Provider 主动发）。`SET_KV` 由 Host 落盘并推 `StateChanged`；`OPEN_MENU` 由 Host 在 `OverlayWindow` 上显示 Provider 提交的菜单 Frame；`REQUEST_RESIZE` 经 Layout 校验后以 `Resize` 下发。

### 4.4 暂停/恢复与持久化

```mermaid
flowchart LR
    SIG["Visible(false) / 虚拟桌面切换 / 全屏独占"] --> SCH["Scheduler"]
    SCH -->|"Visible(false)：停 TICK 调度"| P["Provider"]
    RESUME["Visible(true) / 回到桌面 / 退出全屏"] --> SCH
    SCH -->|"Visible(true) + RequestUpdate(VISIBLE)"| P
    KV["SET_KV"] --> POL["Policy 校验（≤64KB）"] --> STORE["Store 原子写 state/{id}.json"] --> SC["StateChanged 给 Provider"]
    LAYOUT["布局变化"] --> STORE2["Store 原子写 layout.json"]
```

## 5. 模块依赖方向（约束）

- `App/Bootstrap` 可依赖所有模块做装配；业务模块之间按上图箭头单向依赖。
- `Layout Engine` 不依赖 `IPC Server` 或 `Compositor`；只通过 Registry 读实例、通过 Scheduler/命令出口产出变更。
- `InputRouter` 不直接执行 Action、不写 KV；只生成 `Event` 交给 Scheduler/IPC 发往 Provider。
- `Compositor` 不调用 Provider、不管理帧槽生命周期；只消费 FrameTransport 交付的“可合成帧”。
- `IPC Server` 不直接改视觉树/Registry 可变状态；所有跨线程变更都通过消息/命令投递到 UI 或 Scheduler 拥有者。
- 任何模块需要越过上述边界，先改框架文档并重新评审（流程见 [CONTRIBUTING.md](../../CONTRIBUTING.md)）。

## 6. 故障与错误出口

| 故障 | Host 处理 | 用户可见结果 |
| --- | --- | --- |
| Provider 启动失败 / 握手超时 | 关闭对应 pipe；进入 Crashed 退避重试；记日志 | Host 内置占位卡片 + 重试提示 |
| 心跳失联 / 管道断开 | 终止该 Provider 进程；清理该实例表面；进入 Crashed 流程 | 占位卡片 |
| 帧迟到 / 超时 | 只记录告警；继续用旧帧合成 | 无闪烁、无阻塞 |
| 消息超限 / 协议违规 / 身份不符（Hello 与内核校验不一致） | 断开该 pipe、终止进程、记审计日志 | 占位卡片 |
| surface 分配失败 / 帧槽耗尽 | 该实例显示旧帧或占位；记录错误 | 卡片不可用提示，不影响其他卡片 |
| `layout.json` 损坏 | 备份坏文件为 *.bad；用空布局/默认值启动 | 无卡片或默认布局 |
| D3D 设备丢失（V1） | 重建 D3D 设备、纹理、视觉树并重请求帧 | 卡片短暂空白后恢复 |

## 7. 落地时需补的细节文档

`docs/details/host/`：`compositor-dcomp.md`、`ipc-iocp.md`、`input-hitmap.md`、`layout-grid.md`、`provider-lifecycle.md`、`storage.md` 等。每个 Host 源文件模块提交前必须有对应细节文档（见 CONTRIBUTING）。
