<!-- SPDX-License-Identifier: CC0-1.0 -->

# 04 · IPC 协议：消息集合与时序

> 层级：**框架层**。描述传输、握手、消息家族、方向、可靠性语义与版本协商；具体字段编号、编码、错误码与超时常量放在 `docs/details/protocol/*` 与 `proto/cardkit.proto`。

## 1. 传输层

- **每 Provider 一条命名管道**：`\\.\pipe\cardkit.{sessionId}.{hostPid}.{connId}`，消息模式 + 重叠 I/O；Host 端 `CreateNamedPipe` + `ConnectNamedPipe` + IOCP 单线程泵所有连接。
- 客户端（SDK）`CreateFile` + `WaitNamedPipe` 重连（仅对仍有效的 pipe；Host 重启后由 Host 重新拉起 Provider）。
- **帧格式**：4 字节长度前缀（小端）+ Protobuf 消息体。控制消息序列化后上限 1MB；超限 Host 拒绝并断开该 Provider。像素不经管道传输（走 Host 授予的共享内存槽；V1 走共享纹理句柄）。
- **ACL**：每条 pipe 只授权当前用户 SID + 该 Provider 的 AppContainer SID（若有）+ SYSTEM，并设 `PIPE_REJECT_REMOTE_CLIENTS`。
- **身份校验**：不信任 Hello 的自报身份；Host 用 `GetNamedPipeClientProcessId` → `OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION)` → `OpenProcessToken` → `GetTokenInformation` 查 `TokenIsAppContainer`/`TokenAppContainerSid`/`TokenIntegrityLevel`，与 manifest/预期比对。Hello 的 `pid`/`integrity` 只做交叉验证，不一致立即断开。
- ALPC 不采用（无公开稳定 API）；gRPC over pipe 不采用（多一层、性能差）。

## 2. 连接建立与握手

```mermaid
sequenceDiagram
    autonumber
    participant H as Host IPC
    participant L as ProviderHost
    participant P as Provider SDK
    L->>H: 为本次连接创建 pipe 实例（connId）
    L->>P: CreateProcess（命令行：pipe 名 + 一次性 token）
    P->>H: CreateFile(pipe)
    H->>H: GetNamedPipeClientProcessId；校验 token、进程 token/AppContainer SID/完整性
    P->>H: Hello(proto_versions[], pid, integrity, card_types[], capabilities[])
    H->>H: 交叉验证 Hello；选择双方都支持的最高协议版本
    alt 兼容且身份通过
        H-->>P: Welcome(selected, supported_range[], session_id, host_ver, theme, dpi)
        H-->>P: CreateInstance(...)（按 layout.json 恢复的实例）
    else 不兼容
        H-->>P: 拒绝/断开（给出升级提示）
    end
```

- **版本协商**：Hello 带 `proto_versions`（如 `[1,2,3]`）；Welcome 返回 `selected`（如 2）与 `supported_range`（如 `[1,3]`）。Host 拒绝不兼容版本并指出升级方向（Host 或 SDK）。
- **token**：Host 生成一次性连接 token 经命令行传入；Host 在连接建立阶段校验。连接建立后不把 token 当身份依据（身份始终来自内核查询）。
- **Welcome 之后**：Host 先按 `layout.json` 发已有实例的 `CreateInstance`；Provider 不得假设 `Welcome` 后立即有实例。

## 3. 消息家族

方向与语义（字段级定义在 `proto/cardkit.proto`；下表只列家族与用途）：

| 消息 | 方向 | 语义 | 回复/确认 |
| --- | --- | --- | --- |
| `Hello` | Provider → Host | 连接后自报：协议版本集合、pid、完整性、支持的 card_types、capabilities | `Welcome` 或断开 |
| `Welcome` | Host → Provider | 选择协议版本、支持范围、session、Host 版本、主题/DPI | — |
| `CreateInstance` | Host → Provider | 创建实例上下文：`instance_id`、`card_type`、尺寸档位、主题、`init_kv` | Provider `on_create`；控制 Ack |
| `DestroyInstance` | Host → Provider | 销毁实例；Provider 回调 `on_destroy` | 控制 Ack |
| `RequestUpdate` | Host → Provider | 请求重绘：`reason ∈ {TICK, USER, VISIBLE}`；异步 | 新帧 `FrameUpdate`（零帧也合法）；控制 Ack |
| `Resize` | Host → Provider | 尺寸档位/物理像素/DPI 变化 → `on_resize` | 控制 Ack；新帧稍后到 |
| `Visible` | Host → Provider | 显式可见性/遮挡率 → `on_visible`；MVP 只由显式信号驱动，`obscured_ratio=0` | 控制 Ack |
| `Event` | Host → Provider | 指针事件：type、hit_id、本地物理坐标 `local_xy`、modifiers → `on_event` | 控制 Ack |
| `StateChanged` | Host → Provider | Host 已接受并持久化 KV 变更后推给 Provider 确认 | 控制 Ack |
| `SurfaceAllocated` / `SurfaceReleased` | Host → Provider | 把 Host 创建的 surface/槽句柄交给 Provider；或收回（LRU/Resize/Destroy） | 控制 Ack |
| `FrameAck` | Host → Provider | Host 已消费 `(instance_id, seq)` 的帧，相应 slot 可复用 | —（确认本身） |
| `Heartbeat` | Provider → Host（Host 也可发，用于保活） | 保活；Host 15s 未收到 Provider 心跳判失联 | — |
| `Ack(seq)` | 双向 | 控制消息的送达确认；除 `FrameUpdate` 外每条控制消息都有，至少一次语义 + 按 seq 去重 | — |
| `FrameUpdate` | Provider → Host | 通知某实例某 seq 已写入共享内存槽 + `dirty_rects[]` + `hits[]`；像素不在消息中 | 用 `FrameAck`（按 seq 引用），不用控制 Ack |
| `ActionRequest` | Provider → Host | 请求 Host 执行动作（`OPEN_APP`、`SET_KV`、`REQUEST_RESIZE`、`OPEN_MENU`、`CLOSE_MENU`、`LOG`） | 控制 Ack + 按动作结果产生的消息（如 `StateChanged`、`Resize`）；可独立于 Event 任意时刻发送 |

### 3.1 ActionRequest 清单（MVP）

| Action | Host 行为 | 约束/反馈 |
| --- | --- | --- |
| `OPEN_APP` | `ShellExecute` 打开目标路径/URI | 经 Policy 校验；审计 |
| `SET_KV` | 校验大小（≤64KB/实例）与权限 → 持久化 → 推 `StateChanged` | 超限拒绝并回错误 |
| `REQUEST_RESIZE` | Layout 校验目标 size_class → 接受则 `Resize`，否则拒绝 | Host 最终裁决 |
| `OPEN_MENU` | Host 在受控 `OverlayWindow` 显示菜单/浮层（菜单 Frame 仍由 Provider 提供），位置/屏幕边界由 Host 管 | Host 限流（如每秒 1 次）；失焦即关 |
| `CLOSE_MENU` | 关闭当前 OverlayWindow | — |
| `LOG` | 写 Host 日志（level, message），用于 Provider 调试 | 限流可配 |

V1 增加 `REQUEST_NETWORK`（Host 代理，capability + 用户授权 + 审计）、`REQUEST_NOTIFICATION`（需授权）；V2 增加 `OPEN_CARD`。

## 4. 可靠性语义

### 4.1 控制消息 Ack

- 除 `FrameUpdate` 外，每条控制消息带单调 `seq`；接收方处理后回 `Ack(seq)`。发送方在未确认且超时后重发（至少一次）；接收方按 `(方向, seq)` 去重并保证幂等。
- `FrameUpdate` 不走控制 Ack：它对应共享内存 slot 的 `READY → CONSUMING → FREE` 所有权转移；Host 消费后发 `FrameAck(instance_id, seq)`，Provider 才可复用该 slot。
- `Hello`/`Welcome` 属于握手阶段，不适用控制 Ack；握手本身通过后续消息与断开表达结果。

### 4.2 心跳与失联

```mermaid
sequenceDiagram
    autonumber
    participant P as Provider
    participant H as Host
    loop 每 5s
        P->>H: Heartbeat
    end
    Note over H: 15s（连续 3 次）未收到 → 判失联
    H->>P: 终止进程（Job/CloseHandle/TerminateProcess）
    H->>H: 进入 Crashed 流程：显示占位卡片 → 指数退避重启
```

- pipe 断开（`ERROR_BROKEN_PIPE` 等）立即视同失联，不必等 15s。
- Host 退出：Job Object `KILL_ON_JOB_CLOSE` 清理 Provider；Provider pipe 断开也应主动退出。

### 4.3 版本、错误与断开

- 不兼容版本、身份校验失败、消息超 1MB、格式无法解码：Host 断开该 Provider 连接并记录原因；不拖累其他 Provider。
- 错误码与断开原因枚举、重试退避参数放 `docs/details/protocol/versioning.md`、`messages.md`。
- 新增字段必须向后兼容（Protobuf 新 tag）；协议版本号 = 兼容性单元，增删语义需提升版本；协议变更需更新 `docs/details/protocol/` 与 `proto/` 后再改代码。

## 5. 与帧传输/调度的交接

- IPC 线程只负责收消息、解码、校验；`FrameUpdate` 通知交 FrameTransport/Scheduler，后者在 UI 合成周期决定消费哪一帧（不阻塞 IPC）。
- 控制消息的 `Ack` 由 IPC 线程处理；`FrameAck` 由 UI 消费帧后经 IPC 发出。
- 背压/丢弃策略见 [05-frame-transport.md](05-frame-transport.md)；更新请求与看门狗见 [08-lifecycle.md](08-lifecycle.md)。

## 6. 待补细节文档

[messages.md](../details/protocol/messages.md)（字段表与 proto 定义）、[frame-transport.md](../details/protocol/frame-transport.md)（Ack/latest-wins 细节）；待补 `versioning.md`（版本矩阵）。
