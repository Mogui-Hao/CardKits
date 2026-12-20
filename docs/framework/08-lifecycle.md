<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# 08 · 生命周期与调度

> 层级：**框架层**。描述实例状态机、触发信号、调度节拍与看门狗语义；退避参数、定时器实现与帧率分级细节见 `docs/details/algorithms/*`、`docs/details/host/provider-lifecycle.md`。

## 1. 状态机

```mermaid
stateDiagram-v2
    [*] --> Creating: Host 建立实例记录（instance_id 已分配）
    Creating --> Active: 首帧被 Host 消费 / 实例就绪
    Creating --> Destroyed: 取消/DestroyInstance
    Active --> Paused: Visible(false) / 虚拟桌面切换 / 全屏独占
    Paused --> Active: Visible(true) + RequestUpdate(VISIBLE)
    Active --> Obscured: z-order 遮挡（V2）
    Obscured --> Active: 遮挡解除（V2）
    Obscured --> Paused: 遮挡率超阈值（V2）
    Active --> Crashed: 心跳超时 / pipe 断开 / Provider 退出 / 协议违规
    Obscured --> Crashed: 失联/崩溃（V2）
    Crashed --> Creating: 指数退避重启 Provider + 重发 CreateInstance
    Active --> Destroyed: DestroyInstance / 用户移除
    Paused --> Destroyed
    Crashed --> Destroyed
    Destroyed --> [*]
```

| 状态 | 含义 | Host 行为 | Provider 感知 |
| --- | --- | --- | --- |
| **Creating** | 实例记录存在，等待 Provider `on_create` 首帧 | 已发 `CreateInstance`；分配/交付表面；首帧前可显示 Host 占位；缓存可见性信号 | 收到 `CreateInstance` → `on_create` |
| **Active** | 正常可见、接受调度 | 发 `TICK`/`USER`/`VISIBLE` 更新请求；消费帧、命中测试；可被输入路由命中 | 正常回调与推帧 |
| **Obscured** | 仅 V2：z-order 部分遮挡 | `obscured_ratio` 度量与阈值判定；MVP 不进入此状态 | `Visible(bool, obscured_ratio)` |
| **Paused** | 不可见/不活跃，暂停调度 | 停发 `TICK`；不再要求新帧；保留实例上下文与 KV；可 LRU 释放表面 | 收 `Visible(false, …)` → `on_visible`；暂停定时刷新 |
| **Crashed** | Provider 失联/崩溃 | 立即显示 Host 内置占位卡片；清理该 Provider 的实例表面；指数退避重启；重连后重发全部 `CreateInstance` | 进程已死/被终止；新进程重新握手 |
| **Destroyed** | 实例终止（终态） | 发 `DestroyInstance`；回收表面/视觉/布局槽/KV（按移除语义）；不再调度 | `on_destroy`；释放本地上下文 |

### 1.1 暂停信号（MVP）

`Paused` 只由三个显式信号驱动，**MVP 不做 z-order 遮挡检测**（`obscured_ratio` 视为 0，`Obscured` 留给 V2）：

1. `Visible(false)`：Host 布局/桌面切换主动发；
2. 虚拟桌面切换：`SetWinEventHook` 监听 `EVENT_SYSTEM_DESKTOPSWITCH`；
3. 全屏独占：`SHQueryUserNotificationState` 返回 `QUNS_BUSY` / `QUNS_RUNNING_D3D_FULL_SCREEN` / `QUNS_PRESENTATION_MODE` 等。

恢复：`Visible(true)`（或重新激活）→ Host 发 `Visible(true)` + `RequestUpdate(reason=VISIBLE)`。

V2 的 z-order 遮挡检测方案（届时再做）：`SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE | EVENT_SYSTEM_FOREGROUND)` 跟踪 z-order；变更触发时枚举上层窗口，用 `DwmGetWindowAttribute(DWMWA_EXTENDED_FRAME_BOUNDS)` + 窗口区域算与卡片矩形的重叠面积得 `obscured_ratio`；500ms 防抖。

### 1.2 表面 LRU 与 Resize 独立于状态机

- Host 可因内存回收释放某实例表面（如长时间 Paused）。释放前发 `SurfaceReleased(instance_id)`，Provider 确认后 Host 关闭旧映射；Provider 丢弃本地缓冲。重新需要时 `SurfaceAllocated(instance_id, ...)`，Provider 重建本地视图。
- Resize 走 `SurfaceReleased` →（新尺寸）`SurfaceAllocated` → `Resize`；Provider 只收最终尺寸。

### 1.3 崩溃与恢复

```mermaid
sequenceDiagram
    autonumber
    participant S as Host Scheduler/ProviderHost
    participant P as Provider 进程（旧）
    participant UI as Compositor
    P--xS: pipe 断开 / 心跳 15s 超时 / 退出
    S->>S: 标记 Crashed（清理该 Provider 的计时器/未决请求）
    S->>UI: 显示 Host 内置占位卡片（灰底圆角 + "Card crashed" + 重试提示）
    S->>S: 释放/作废该 Provider 实例的帧槽
    loop 指数退避
        S->>S: 退避计时到
        S->>P: 重新 CreateProcess（新 pipe、新 token、Job Object）
        P->>S: 连接 → Hello → Welcome
        S-->>P: 重发全部 CreateInstance（含 Host 持久化 KV）
        P-->>S: 首帧 FrameUpdate
        S->>UI: 移除占位，挂新帧
    end
```

- 崩溃判定：pipe 断开立即判；否则心跳 15s（3 次 × 5s）未收到判失联。Host 终止该进程（若仍在）再走重启。
- 重启成功的实例回到 `Creating` → 首帧 → `Active`；KV 与布局保持。
- 占位卡片由 Host 自己渲染（唯一内置内容），不等 Provider。

## 2. 调度模型

### 2.1 两种更新来源（混合模式）

1. **Host 拉：`RequestUpdate(instance_id, reason)`**，`reason ∈ {TICK, USER, VISIBLE}`；Provider `on_update(ctx, reason)`。
   - `TICK`：Host 定时器驱动（如 Clock 每秒一次）；仅 Active 状态发。
   - `USER`：用户交互之后 Host 侧请求（具体触发规则细节文档）；
   - `VISIBLE`：从 Paused 恢复或首次可见后补发。
2. **Provider 推：主动 `FrameUpdate`**（例如后台任务完成）；Host 不阻塞等待，按帧槽/就绪规则消费。

`on_update(RESIZE)` 已删除：尺寸变化只走 `Resize` → `on_resize`。

### 2.2 两个时钟

| 时钟 | 量级 | 语义 |
| --- | --- | --- |
| **Host 合成周期** | $T_{\text{compose}} = \frac{1}{60}\,\text{s} \approx 16.6\,\text{ms}$ | UI 线程每周期检查是否有就绪帧：有就消费最新者贴 DComp，没有就用旧帧；**不等 Provider**。 |
| **响应超时（诊断）** | $T_{\text{warn}} = 50\text{–}100\,\text{ms}$ | Host 记录 `RequestUpdate` 发出到对应新帧就绪的时间 $T_{\text{response}}$；超过 $T_{\text{warn}}$ 只记录告警（Provider 慢），不取消请求、不阻塞合成、不影响其他卡片。 |

$$
T_{\text{compose}} = \frac{1}{60}\,\text{s} \approx 16.6\,\text{ms},\qquad T_{\text{response}} = t_{\text{frame\_ready}} - t_{\text{request\_sent}}
$$

**`on_update` 是异步的**：Host 发完请求继续自己的循环；Provider 在 SDK 调度线程跑回调，完成后写帧并通知。Host 不得在 UI 线程上等待某 Provider 的 `on_update` 返回。

### 2.3 合并、帧率与限流

- **合成周期内帧合并**：同一实例多次 `FrameUpdate` 只取最新 READY（latest-wins，见 [05-frame-transport.md](05-frame-transport.md)）；`seq` 丢弃乱序旧帧。
- **帧率分级（V1/V2 完善）**：可见活跃高刷新 → 可见静态低频 → 不可见 0。MVP 只做可见/不可见，由 `Paused`/`Active` 控制；MVP 不做 Host 侧最小帧间隔限流（如 33ms 属 V1）。
- **首帧延迟（V1）**：Provider 预热池（预启动若干 Provider 进程）+ 骨架帧占位。MVP 用 Host 占位即可。
- **骨架/占位**：MVP 首帧前的占位、崩溃后的占位均由 Host 内置 visual 提供，不依赖 Provider。

### 2.4 调度器责任边界

- Scheduler 是生命周期与更新请求的单一决策者（单线程/actor 模型；跨线程输入经队列）。
- Scheduler 只产生“要发给谁什么消息/何时再看”的决策；实际 pipe 写在 IPC 线程、实际 DComp 操作在 UI 线程。
- 每实例维护：状态、可见性、上次请求时间戳、待消费帧标记、TICK 定时器、响应超时计时；这些状态的并发访问必须遵守线程边界（细节文档）。

## 3. 异常与边界

| 场景 | 处理 |
| --- | --- |
| Creating 期间 `Visible(false)` | 缓存当前可见性；首帧/进入 Active 后按最新可见性决定是否立即 Paused。 |
| Paused 期间 `FrameUpdate` 到达 | 可暂存/消费为最新帧但不调度 TICK；恢复时继续用旧帧或请求 `VISIBLE` 刷新。 |
| 连续崩溃 | 指数退避重启；退避期间保持 Crashed 占位；用户可手动移除实例（→ Destroyed）。 |
| 请求发出后 Provider 一直不回 | 仅记录响应超时告警；不自动重启（心跳正常即可）；下一 TICK 继续按计划发。 |
| Provider 主动推送过快 | 由帧槽 latest-wins 背压吸收；MVP 不设额外限流。 |
| 销毁与在途帧竞争 | DestroyInstance 后忽略该实例后续 FrameUpdate/Event；回收表面须等在途消费结束。 |

> 细节文档待补：`docs/details/algorithms/fps-tiering.md`、`docs/details/algorithms/frame-merge.md`、`docs/details/host/provider-lifecycle.md`、`docs/details/host/scheduler-timers.md`。
