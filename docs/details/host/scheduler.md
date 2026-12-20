<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# Host Scheduler 骨架与端到端链路（MVP 步骤 5）

> 细节层，对应 [framework/04-ipc-protocol.md](../../framework/04-ipc-protocol.md)、[05-frame-transport.md](../../framework/05-frame-transport.md)、[08-lifecycle.md](../../framework/08-lifecycle.md)。实现：[host/scheduler/scheduler.h](../../../host/scheduler/scheduler.h)、[scheduler.cpp](../../../host/scheduler/scheduler.cpp)。

## 1. 本步范围

`HostScheduler` 是第一个把已有模块串起来的骨架：**PipeServer（IPC）→ HostFrameTransport（共享内存）→ Compositor（D2D/DComp 呈现）**，配合 SDK 侧最小 `ProviderChannel` / `Canvas` 与一个真实窗口的端到端测试。

**范围限制（骨架，不是最终 Scheduler）**：单个 Provider、单个实例、固定 `instance_id`、固定尺寸；不做多实例/多 Provider、请求更新/定时器、Action 处理、DestroyInstance、Resize、LayoutSnapshot、Provider 进程启动/ACL、实例错误占位。这些在后续步骤实现。

## 2. 配置与生命周期

- `SchedulerConfig`：`provider`（`ipc::ProviderConfig`）、`provider_process`（`DuplicateHandle` 的目标进程；e2e 用同进程）、`instance_id`、`card_type`、`width/height`、`offset_x/offset_y`、`size_class_w/h`、`generation`。
- `HostScheduler(server, compositor, config)`；`Start()` → `server.RegisterProvider(config.provider, this)` + `server.Start()`；调用者持有并最终 `server.Stop()`。

### OnConnected（IOCP worker 线程）

1. 创建 `HostFrameTransport`（width×height，generation）并 `DuplicateTo(config.provider_process)` 得到 Provider 可用的句柄值。
2. 通过同一连接按 FIFO 发送：`CreateInstance`（instance_id、card_type、size_class、theme、init_kv_json="{}"）→ `SurfaceAllocated`（handle=duplicated handle 数值、generation、slot_count=2、slot_stride、header_size=512、width/height）。每条都设置 `Envelope.seq = connection.AllocateSeq()`、`protocol_version=1`。
3. 失败（Create/Duplicate/Send）→ 记录/断开；不调用 Compositor（避免 IOCP worker 上做 DComp）。

### OnMessage / OnDisconnected（IOCP worker 线程）

- `Ack` → `ack_count++`（Host→Provider 发送的送达确认；本骨架仅计数，未做 pending 表/重试）；`FrameUpdate` → `frame_update_count++`（仅记录有就绪帧；实际消费以 slot 状态为准）；其他忽略。
- `OnDisconnected` → 标记实例 disconnected。

## 3. PollOnce（UI 线程）

`HostScheduler::PollOnce()` 在 UI 线程每个合成周期调用（返回消耗并呈现的帧数，0/1）：

1. 首次调用时 `Compositor::CreateCard(instance_id, width, height, offset, generation)`（延迟到 UI 线程，不在 IOCP worker 调）。
2. `HostFrameTransport::AcquireLatest()`：取最大 seq 的 READY slot（CAS READY→CONSUMING；旧 READY 直接 CAS→FREE）。
3. `Compositor::UpdateCardBGRA(instance_id, frame.width, frame.height, frame.pixels, frame.row_pitch)`：阻塞等待 GPU 拷贝完成（见 compositor 局限）。
4. `HostFrameTransport::Release(slot, seq)`：CONSUMING→FREE。
5. 若 Update 成功且连接仍打开：发送 `FrameAck { instance_id, seq=frame.seq }`（`Envelope.seq=connection.AllocateSeq()`、`protocol_version=1`）。**顺序：呈现完成 → 归还 slot → FrameAck**。
6. **无论 UpdateCardBGRA 成功与否，只要 Release 成功就发 FrameAck**：`FrameAck` 的语义是“Host 已消费完该 seq（Release 成功）”；呈现失败是 Host 自己的问题，不应让 Provider 永远等 FrameAck。`PollOnce` 返回 `presented ? 1 : 0`，呈现失败时会 `OutputDebugStringW` 记录。
7. 未处理的 `ActionRequest`：`HostScheduler::OnMessage` 把 `MessageAck` 设为 `code=1 (Unknown)`、`message="action not handled by MVP scheduler"`，**绝不默认回 OK**。

锁：`HostScheduler` 用一把 `mutex_` 保护 `instance_`/计数；`PollOnce` 持有它调用 UpdateCardBGRA/FrameAck；`OnMessage` 也会取锁（短暂）。这是骨架级串行化，后续 Scheduler 需要更细粒度/无阻塞设计。

## 4. 端到端测试（`host/scheduler/tests/scheduler_e2e_test.cpp`）

真实链路（同进程 Provider 线程模拟真实 Provider + 真实 Host 窗口/GDI 截图）：

```mermaid
sequenceDiagram
    participant P as Provider thread (SDK ProviderChannel)
    participant I as PipeServer (IOCP)
    participant S as HostScheduler
    participant F as HostFrameTransport
    participant C as Compositor
    P->>I: Hello (token/pid/integrity, proto_versions=[1])
    I-->>P: Welcome (selected=1)
    S->>P: CreateInstance (id=101, 2×2, theme)
    S->>P: SurfaceAllocated (handle, generation=1, width=200,height=160, slot_stride)
    P->>I: Ack(CreateInstance) + Ack(SurfaceAllocated)
    P->>F: Open(handle) → Commit(seq=1, red) → READY
    P->>I: FrameUpdate(seq=1, slot_index)
    S->>F: AcquireLatest() (CONSUMING)
    S->>C: UpdateCardBGRA(red)
    S->>F: Release(slot, 1) (FREE)
    S->>P: FrameAck(seq=1)
    P->>F: Commit(seq=2, green) → READY
    P->>I: FrameUpdate(seq=2)
    S->>C: UpdateCardBGRA(green) → 屏幕中心 RGB=(20,180,60)
    S->>P: FrameAck(seq=2)
```

测试结果（2026-12-20，MSVC 19.51 / Windows SDK 10.0.28000.0）：`cardkit_scheduler_e2e_test` **8 checks, 0 failures**；`ctest` **5/5 passed**（codec / host-ipc / compositor smoke / frame-transport / scheduler e2e）。
验证了：Provider 真正 `Connect` 并完成 `Hello/Welcome`；收到 `CreateInstance` 与 `SurfaceAllocated`（字段/handle/generation/stride/尺寸）；打开 duplicated handle；`ProviderFrameTransport::Commit` 两帧均被 Host 消费；`FrameAck(1)`/`FrameAck(2)` 回达；`Compositor` 屏幕中心最终 RGB=(20,180,60)（GDI 截图）；Host 收到 `Ack` 至少 2 个（CreateInstance + SurfaceAllocated），`frame_update_count>=2`，`mapping_sent`、`card_created` 均为真。

**实现注意（e2e 调试发现）**：Provider 端用 `CreateFileW` 打开管道后必须 `SetNamedPipeHandleState(..., PIPE_READMODE_MESSAGE)`；否则客户端是字节读模式，Host 连续发出的 `Welcome`/`CreateInstance`/`SurfaceAllocated` 可能被一次 `ReadFile` 合并读走，简单解析器只解第一帧会丢失后续消息。SDK `ProviderChannel::Connect` 已设置消息读模式。

## 5. 已知局限 / 后续步骤

- 单 Provider/单实例；无实例销毁/重建、Resize/generation 握手、多屏/布局、`RequestUpdate`/Ticker 调度、`ActionRequest` 路由（目前仅 IPC 自动 Ack）、错误占位/重启。
- Host→Provider 的 Ack pending 表/发送重试未实现（MVP 只发不重试；此处仅计数）。
- `PollOnce` 持有 scheduler mutex 并同步 GPU 等待；后续需与异步合成/真实 Scheduler 整合，避免阻塞 IOCP worker。
- Provider 端仍是同进程线程模拟，未接 `StartProvider` 的 AppContainer/Job Object/进程启动（第 7 步示例集成完整性检查）。
- SDK 仅有 `ProviderChannel` 与 CPU `Canvas` 骨架；完整 `Provider/Card/Context/Canvas`、D2D Canvas 后端、Python SDK 未实现。
- **D1 / `provider_process` stale**：`SchedulerConfig.provider_process` 构造时固定。Provider 崩溃后以新 PID 重连时旧句柄失效 → `OnConnected` 的 `DuplicateTo` 失败 → 断开。MVP 单连接无重连可接受；V1 由 `StartProvider` 重新拉起 Provider 时更新 `provider_process`（`CreateProcess` 的 `PROCESS_INFORMATION.hProcess`，需 `PROCESS_DUP_HANDLE` 权限）。`Connection` 目前不暴露 client process HANDLE，只提供 PID。
- **D2 / `PollOnce` 持锁阻塞 IOCP**：`HostScheduler::PollOnce` 在整个调用期间持有 `mutex_` 并调用 `Compositor::UpdateCardBGRA`（`ID3D11Query` 忙等，通常 <1ms 但非保证）。这期间 IOCP worker 收到 `Ack`/`FrameUpdate` 会在 `OnMessage` 等 `mutex_`。MVP 可接受；V1 必须把 `UpdateCardBGRA` 移出锁/改异步 GPU 队列，禁止在 IOCP worker 长阻塞。
- **B1–B3 backlog**：呈现失败目前仅 `OutputDebugStringW`，无正式日志；`instance_` 在 `OnConnected` 发送失败时清理；e2e 的 `provider_thread.join()` 依赖 Provider 内部 Read 的 3s 超时（8s deadline 后 join 最多再等 3s）——可接受但 CI 需知悉。
- **ActionRequest 现状**：MVP Scheduler 不执行任何 action；Provider 会收到 `Ack(code=1, Unknown)`。步骤 7 的 Clock/Weather 刷新按钮需要先实现 ActionRequest 处理（OpenApp/SetKv 等）。
- `FrameUpdate` 只用于计数，没有利用通知做唤醒；`PollOnce` 轮询即可工作（符合框架：通知只做加速）。

- **D1（slot_index 仅 advisory）**：`HostScheduler::OnMessage` 对 `FrameUpdate` 只 `++frame_update_count`，**不读 `slot_index`**。Host 消费帧靠 `HostFrameTransport::AcquireLatest()` 自己扫描全部 slot 取最大 seq（再 CAS READY→CONSUMING），因此 `FrameUpdate.slot_index` 当前是 **advisory / diagnostic** 字段（Provider 仍必须上报正确值，便于未来多 buffer 呈现等；不要以为 Host 在用它定位 slot）。这也正是旧 slot_index bug 被 E2E 掩盖的原因——Host 根本没读该字段。

## 6. Event 注入与双卡（步骤 7 收尾）

- `OnMessage(kFrameUpdate)` 保存/清空重填 `FrameUpdate.hits[]`；`InjectTapAtWindow(window_x, window_y)` 做窗口客户区坐标→卡片本地坐标换算（只减 `offset`，无 DPI 缩放）、反向命中测试（跳过 `pass_through`）并发送 `Event{TAP, hit_id, local_x, local_y}`。**已接真实窗口消息**：`Compositor::SetPointerDownHandler` 在 `WM_LBUTTONDOWN` 调用回调；E2E 用 `PostMessageW` 触发；仍仅左键 down，无捕获/抬起/drag/hover。
- 两个 `HostScheduler` 对象（各自一个 `PipeServer`）+ 一个共享 `Compositor` 可以实现 Clock/Weather 双卡同屏（E2E 已验证，15 checks、0 failures）；`HostScheduler` 本身仍是单实例。
- 仍未接 `StartProvider`/AppContainer/Job Object、启动前完整性检查/警告 UI。

## 7. 第 13 轮评审 V1 backlog

- **多 Scheduler 分发器**：当前 Compositor 只有一个 `pointer_handler`，双卡 E2E 用单 handler 路由到 WeatherScheduler；步骤 8 需顶层坐标分发器（遍历所有 scheduler 的 hit regions）或 per-card 注册。
- **`WM_LBUTTONDOWN` 无条件消费**：窗口内空白区域点击也被消费；NormalWindowMode（浮动窗口）可接受，V1 WorkerW 全屏需 `WM_NCHITTEST` 返回 `HTTRANSPARENT` 让空白区域穿透。
- **`SetPointerDownHandler` 线程契约**：无锁；必须从 UI 线程、在消息开始到达前调用。
