# 02 · Provider：生命周期与协议交互

> 层级：**框架层**。描述 Provider 进程的角色、启动/握手/实例生命周期、回调与 Host 的交互顺序；具体消息字段、线程实现与计时器常量见 `docs/details/protocol/*`、`docs/details/sdk/*`。

## 1. 角色与边界

Provider 是独立的计算进程，**只产出内容帧、HitRegion、KV 修改请求与 ActionRequest**。它：

- 运行在用户会话中，MVP 为**普通进程 + Job Object**；V1 目标为 AppContainer（前置 Spike 验证）。
- **不创建、不拥有任何窗口**；所有视觉由 Host 的 `HostWindow` / `OverlayWindow` + DComp 呈现。
- **不直接画屏幕**；MVP 通过 Pillow（Python）或 Direct2D（C++ 内部）绘制到自己的离屏缓冲，再把 premultiplied BGRA 写入 Host 授予的共享内存槽。
- **不拥有 CardInstance**；`instance_id` 由 Host 分配，Provider 只是按消息在本地建立对应上下文。
- 不直接改 KV/布局/状态文件；通过 `SET_KV`、`REQUEST_RESIZE` 等 `ActionRequest` 请求，Host 校验后执行并通知。
- 只读自己的程序目录/私有资产（图标、图片、字体）；联网与外部文件访问需声明 capability 并由 Host 代理（MVP 不实现网络代理）。

## 2. 进程与启动

MVP 一个 Provider 进程对应一个 manifest 注册（一个 `exe`）；进程可以承载该 `card_type` 的多个实例。Host 在需要该 Provider 时启动它：

```mermaid
sequenceDiagram
    autonumber
    participant H as Host (ProviderHost)
    participant OS as Windows
    participant P as Provider 进程
    participant SDK as SDK 调度线程
    H->>OS: CreateNamedPipe(每 Provider 专属名)
    H->>OS: CreateProcess(manifest.exe, argparse: pipe 名 + 一次性 token)
    H->>OS: AssignProcessToJobObject(KILL_ON_JOB_CLOSE)
    P->>SDK: 启动 SDK 运行时，读取命令行参数
    P->>H: CreateFile(pipe) + 连接
    P->>H: Hello(proto_versions, pid, integrity, card_types, capabilities)
    H->>H: GetNamedPipeClientProcessId → 校验进程 token/AppContainer SID/完整性/token
    alt 校验通过且版本兼容
        H-->>P: Welcome(selected, supported_range, session_id, host_ver, theme, dpi)
        H-->>P: CreateInstance(instance_id, card_type, size, theme, init_kv)
        P->>SDK: on_create(ctx)
        SDK->>H: 写入 Host 给的 shm slot + FrameUpdate
    else 校验失败/版本不兼容
        H-->>P: 断开（附原因）
        P->>P: 退出
    end
    loop 每 5s
        P->>H: Heartbeat
    end
```

要点：

- Host 启动 Provider 时经命令行传入该 Provider 专属的 pipe 名与一次性 token（具体参数名与编码见细节文档）；token 在建立连接和身份校验后不再作为信任依据。
- **身份以内核查询为准**：Host 用 `GetNamedPipeClientProcessId` + 进程 token 查询（`TokenIsAppContainer`、`TokenAppContainerSid`、`TokenIntegrityLevel`）对比 manifest/预期；Hello 里的 `pid`/`integrity` 只做交叉验证。
- 心跳：Provider 每 5s 发 `Heartbeat`；Host 15s 未收到即判失联并进入崩溃流程。
- 版本协商：`Hello(proto_versions[])` ↔ `Welcome(selected, supported_range[])`；不兼容则 Host 拒绝并指示升级。

## 3. 回调契约

```text
on_create(ctx, instance, init_kv)       // Host 的 CreateInstance 到达；可立即绘制并提交首帧
on_update(ctx, reason)                  // reason ∈ {TICK, USER, VISIBLE}；异步；尺寸变化不走这里
on_resize(ctx, size_class, pixel_size, dpi)
on_visible(ctx, bool, obscured_ratio)   // MVP 中 obscured_ratio 恒为 0
on_event(ctx, event)                    // 指针事件；可返回/发送 ActionRequest
on_destroy(ctx)                         // DestroyInstance 到达；释放本地资源
```

回调语义：

| 触发（Host → Provider） | Provider 回调 | 约定 |
| --- | --- | --- |
| `CreateInstance(instance_id, card_type, size_class, theme, init_kv)` | `on_create` | 建立实例上下文；SDK 记录 `instance_id`；Host 在建立实例时已分配 surface 句柄并交付；Provider 可绘制并提交首帧。 |
| `RequestUpdate(instance_id, reason)`，`reason ∈ {TICK, USER, VISIBLE}` | `on_update(ctx, reason)` | **异步**：Host 不等待；Provider 在 SDK 调度线程上执行，完成绘制后自行提交 `FrameUpdate`。一个 `on_update` 可以提交零帧或多帧；没有变化时不强制推帧。`RESIZE` 不会出现在这里。 |
| `Resize(instance_id, size_class, pixel_size, dpi)` | `on_resize` | 尺寸/DPI 变化只经此路径；Provider 按新的 `pixel_size`（物理像素）重绘并提交新帧。 |
| `Visible(instance_id, bool, obscured_ratio)` | `on_visible` | `false` 时暂停定时刷新（MVP 触发仅显式信号；`obscured_ratio=0`）；`true` 后 Host 会补发 `RequestUpdate(VISIBLE)`。 |
| `Event(instance_id, type, hit_id, local_xy, modifiers)` | `on_event` | `local_xy` 是卡片本地物理像素；Provider 自己维护按下/悬停状态并重绘。 |
| `DestroyInstance(instance_id)` | `on_destroy` | 释放本地上下文与缓存；SDK 关闭该实例的本地帧缓存与句柄。 |
| `SurfaceReleased(instance_id)` / `SurfaceAllocated(instance_id, ...)` | （SDK 内部生命周期事件，不新增用户回调） | Host 因 LRU/内存回收释放表面时通知 Provider 丢弃本地缓冲；重新分配后 Provider 重建并等待/触发下一帧。 |

`ActionRequest` 是独立消息，**不限于 `on_event` 的返回**：Provider 可在任意时刻发送（例如定时器、工作线程完成后），由 SDK 串行化写入 pipe。`on_event` 返回 Action 只是语法糖。

## 4. 典型交互时序

### 4.1 Clock：Host 定时 TICK 驱动每秒刷新

```mermaid
sequenceDiagram
    autonumber
    participant S as Host Scheduler
    participant P as Clock Provider（SDK 调度线程）
    participant F as FrameTransport
    S->>P: RequestUpdate(instance_id, TICK)
    P->>P: on_update(ctx, TICK) → 绘制当前时间 → 写 slot
    P-->>F: 写 READY(seq) + FrameUpdate
    F-->>P: 合成消费后 FrameAck(seq)
    Note over S,P: 下一次 TICK 由 Host 定时器触发；Provider 不自行抢跑 Host 的调度机会 |
```

### 4.2 Weather：点击“刷新”触发事件与回推

```mermaid
sequenceDiagram
    autonumber
    participant U as 用户
    participant H as Host InputRouter/Scheduler
    participant P as Weather Provider
    U->>H: 点击刷新按钮区域
    H->>H: 用最新已消费帧的 HitMap 命中 hit_id="refresh"
    H->>P: Event(instance_id, TAP, hit_id="refresh", local_xy, modifiers)
    P->>P: on_event → 更新本地状态 → 绘制新帧到 FREE slot
    P-->>H: FrameUpdate(instance_id, seq+1, …) / 可选 ActionRequest(SET_KV, …)
    H->>H: 合成周期消费最新 READY(seq+1) → DComp 更新
    H-->>P: FrameAck(instance_id, seq+1)；若 SET_KV：落盘后 StateChanged
```

### 4.3 Resize / Visible / Destroy

```mermaid
sequenceDiagram
    autonumber
    participant H as Host Scheduler
    participant P as Provider
    H->>P: Resize(size_class, pixel_size, dpi)
    P->>P: on_resize → 按新像素尺寸重绘
    P-->>H: FrameUpdate（新 seq）
    H->>P: Visible(false, 0)（布局隐藏/桌面切换/全屏独占）
    P->>P: on_visible(false) → 暂停定时刷新
    H->>P: Visible(true, 0) + RequestUpdate(reason=VISIBLE)
    P->>P: on_visible(true) → on_update(VISIBLE) → 新帧
    H->>P: DestroyInstance(instance_id)
    P->>P: on_destroy → 释放本地上下文
```

## 5. Provider 内部结构（SDK 运行时）

```mermaid
flowchart LR
    CMD["Host 控制消息"] --> IPC["SDK IPC 客户端<br/>读取/解码/分发"]
    IPC --> DISP["实例调度器<br/>按 instance 串行回调"]
    DISP --> USER["用户代码<br/>on_create/on_update/on_event/..."]
    USER --> CANVAS["Canvas 后端<br/>Pillow（MVP）/ Direct2D（V1）"]
    CANVAS --> SHM["Host 授予的共享内存槽<br/>写 BGRA + HitRegion"]
    SHM --> SEND["FrameUpdate 通知 / FrameAck 处理"]
    SEND --> IPC
    USER --> ACT["ActionRequest / 本地 KV 副本"]
    ACT --> IPC
    HB["Heartbeat 定时器"] --> IPC
```

- **每个实例的回调串行执行**（SDK 调度线程保证同一实例的 `on_create/on_update/on_event/on_resize/...` 不并发重入）；不同实例在 MVP 可在同一调度线程顺序执行。
- 用户代码不得自行调用 `CreateWindowEx` / 访问屏幕；即使 MVP 是普通进程，这也是 SDK 契约的一部分（V1 AppContainer 会由 OS 强制）。
- `ctx.canvas` / `ctx.hit(...)` 只在对应回调作用域内有效；`commit()` 发布帧并附带自上次提交的 HitRegion 表。
- Provider 可选后台线程（例如网络请求/文件读取），但回调仍由 SDK 调度线程串行派发；后台线程不得直接碰 Canvas 或 pipe。
- Provider 侧 `Heartbeat` 由 SDK 内置定时器发送，不依赖用户代码。

## 6. 失败、暂停与退出

| 场景 | 行为 |
| --- | --- |
| `Visible(false)` / 桌面切换 / 全屏独占 | Host 停发 `TICK`，Provider 收 `Visible(false)` 后停自身定时刷新；保留实例上下文以便快速恢复。 |
| `on_update` 忙/超时 | Provider 仍在后台执行，完成后推帧；Host 的 50–100ms 只是诊断告警，不取消、不阻塞。Provider 慢只会影响自己卡片的新帧。 |
| Provider 未捕获异常/崩溃 | 进程死亡；Host 在 15s 心跳失效或 pipe 断开时立即察觉（不等满 15s 若 pipe 已断），显示 Host 内置占位卡片，指数退避重启，重连后重发全部 `CreateInstance`。 |
| Host 退出 / Job Object 关闭 | `KILL_ON_JOB_CLOSE` 清理 Provider 进程，无僵尸。Provider 侧 pipe 断开也应主动退出。 |
| 表面被 LRU 释放 | Provider 收 `SurfaceReleased`：丢弃本地帧缓存与视图，不再写旧句柄；待 `SurfaceAllocated` 后用新句柄重建本地缓冲，并可请求/等待新帧。 |
| 控制消息重复（Ack 重发） | 按 `seq` 去重；CreateInstance/DestroyInstance 等按 `instance_id` 幂等。 |
| 协议错误/超限消息 | Host 断开该 Provider pipe 并终止进程；Provider 不应尝试重连旧的失效 pipe。 |

## 7. Manifest 与资产（Provider 视角）

- Host 通过 `%LOCALAPPDATA%\CardKit\providers\{card_type}.json` 发现 Provider；字段：`card_type`、`exe`、`appcontainer_name`、`capabilities`、`sizes`、`display_name`、`version`（详见设计文档 §5.7）。
- 私有资产在 exe 同目录 `assets/`；MVP 普通进程直接读；AppContainer 阶段由 Host 启动前把该目录 ACL 授权给 Provider 的 AppContainer SID。没有全局图标库与共享系统图标（V1 再做 Host 注入）。
- 字体：Python MVP 用 Pillow `ImageFont.truetype` 读 `C:\Windows\Fonts`；emoji/复杂文本 MVP 不支持，V1 DirectWrite。

> 细节文档待补：`docs/details/protocol/messages.md`、`docs/details/sdk/pybind11-binding.md`、`docs/details/protocol/backpressure.md`。
