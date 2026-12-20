<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# Host IPC 细节：Named Pipe + IOCP + 握手/心跳（MVP）

> 细节层，对应 [docs/framework/04-ipc-protocol.md](../../framework/04-ipc-protocol.md)、[08-lifecycle.md](../../framework/08-lifecycle.md) 与 [docs/details/protocol/messages.md](../protocol/messages.md)。实现：[host/ipc/ipc_server.h](../../../host/ipc/ipc_server.h)、[ipc_server.cpp](../../../host/ipc/ipc_server.cpp)。

## 1. 范围

本步（`feat/host-ipc-iocp`）交付 **Host IPC 骨架**：每 Provider 一条 Named Pipe 的 IOCP 服务端、帧读取/长度前缀解析、Hello/Welcome 握手、连接身份与 token 校验、心跳超时、入站消息方向检查、`ActionRequest` 的自动 Ack、发送队列。

**不在本步**：完整 Scheduler/Registry、FrameTransport 共享内存、`FrameAck` 生成（属于第 4 步）、Windows Job Object/AppContainer 启动（由后续 `StartProvider` 集成）、连接断开后的自动重新监听/重启（生命周期收口时补）。

## 2. API 概览

```cpp
namespace cardkit::host::ipc {
class PipeServer {
 public:
  bool RegisterProvider(ProviderConfig config, IpcEventHandler* handler, std::wstring* error = nullptr);
  bool Start(std::wstring* error = nullptr);
  void Stop();
};
class IpcEventHandler {
 public:
  virtual void OnConnected(Connection&) = 0;  // Welcome 已排入发送队列
  virtual void OnMessage(Connection&, const Envelope&, MessageAck* ack) = 0;
  virtual void OnDisconnected(Connection&, const wchar_t* reason) {}
};
}
```

- `ProviderConfig`：`provider_key`、`pipe_name`、`connect_token`、`pipe_sddl`（可选管道 SDDL，空=默认安全描述符）、`session_id`、`host_version`、`dpi`、`theme`、`expected_appcontainer_sid`、`require_appcontainer`、`heartbeat_timeout_ms`（默认 15000）。`require_appcontainer` / `expected_appcontainer_sid` 及 `connect_token` 由调用方（未来 `StartProvider`）从 manifest/启动参数解析后填入——**IPC 层只做校验，不做解析**。
- `MakePipeName(sessionId, hostPid, connId)` 生成 `\\.\pipe\cardkit.{sessionId}.{hostPid}.{connId}`。
- `Connection::Send(const Envelope&)`：线程安全，入队一帧（调用者负责设置 `Envelope.seq` 与 `protocol_version`）；`Connection::AllocateSeq()` 返回连接级单调序号（从 1 起）。`Connection::Disconnect(reason)` 线程安全关闭。
- 所有 `IpcEventHandler` 回调都在 **IOCP worker 线程**上执行；handler 不应阻塞。
- **`OnConnected` 语义**：在 `Welcome` 已排入发送队列之后、写完成之前调用。队列 FIFO，因此在 `OnConnected` 中立即 `Send` 的后续消息必然排在 `Welcome` 之后；但不要把它理解为 Welcome 已送达客户端。
- **分派**：`IpcEventHandler::OnMessage` 是通用接口，上层 Scheduler 通过 `envelope.body_case()`（或 `action_request().action_case()`）自行 switch 分派；不是按类型回调。

## 3. 管道与 IOCP 流程

```mermaid
sequenceDiagram
    autonumber
    participant H as PipeServer (IOCP worker)
    participant OS as Windows
    participant C as Provider（pipe client）
    H->>OS: CreateNamedPipeW(PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED, PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS)
    H->>OS: CreateIoCompletionPort(pipe, iocp, &Connection)
    H->>OS: ConnectNamedPipe(overlapped)
    C->>OS: CreateFileW(pipe)
    OS-->>H: IOCP completion(connect)
    H->>H: BeginRead → ReadFile(overlapped, buffer = 1MiB + 4)
    C->>H: WriteFile(frame = 4-byte LE length + Envelope)
    OS-->>H: IOCP completion(read, N bytes)
    H->>H: 追加到 recv_accum_ → TryDecodeFramed 循环处理完整帧
    H->>H: HandleEnvelope（Hello → Welcome；后续按方向/心跳/Action）
    H->>OS: 写回包（同一时刻只有一个 outstanding write；队列序列化）
```

- **每 Provider 一条 pipe**，最大实例数 1（`nMaxInstances=1`）。管道为消息模式；每条控制消息作为一次 `WriteFile` message 发送（客户端约定一帧一个 message）。
- IOCP：`CreateIoCompletionPort(INVALID_HANDLE_VALUE, ...)` 建端口；`RegisterProvider` 里 `CreateNamedPipeW` + `CreateIoCompletionPort(pipe, iocp, connPtr)` + overlapped `ConnectNamedPipe`。**单个 IOCP worker 线程**泵所有连接（`GetQueuedCompletionStatus` 250ms 超时用于心跳检查）。
- 读：每次读 completion 的字节追加到连接 `recv_accum_`，循环 `TryDecodeFramed()`；`kIncomplete` 继续等下一轮/下一次 Read；`kTooLarge`/`kInvalidLength`/`kParseError` → 断开。Read buffer 为 `kMaxControlMessageBytes + 4`，超限/`ERROR_MORE_DATA` 也断开。
- 写：`Connection::Send` 先 `EncodeFramed`（失败返回 false），再加锁入队；若当前无 outstanding write，就发队首；完成后再发下一帧。同一连接帧按入队顺序发出。
- `CloseConnection`：关闭 pipe、清空写队列，`OnDisconnected` 对每个连接只回调一次；原因包括 `connect_token mismatch`、`Hello.pid does not match kernel pipe client pid`、`integrity_level mismatch`、`protocol_version mismatch after handshake`、`heartbeat timeout`、`invalid control frame` 等。


- **客户端必须设置消息读模式**：服务端 `CreateNamedPipeW` 的 `PIPE_READMODE_MESSAGE` 只影响服务端读方向；Provider 客户端用 `CreateFileW` 打开后必须调用 `SetNamedPipeHandleState(h, PIPE_READMODE_MESSAGE)`。否则客户端处于字节读模式，Host 连续 `WriteFile` 的 `Welcome`/`CreateInstance`/`SurfaceAllocated` 可能被一次 `ReadFile` 合并读走，简单按帧解析会丢后续消息。（步骤 5 e2e 调试确认。）

## 4. 握手与身份（B3/B4/B5）

1. 连接后只接受 `Envelope.body == Hello`；先到来的其他消息 → 断开。
2. 版本：`Hello.proto_versions` 必须包含 Host 支持的 `1`；`Envelope.protocol_version` 必须非 0 且出现在 `Hello.proto_versions` 中（发送方最偏好版本）。Host 选择 `1`。
3. `Hello.connect_token` 必须等于 `ProviderConfig.connect_token`（命令行一次性 token 的 UTF-8 形式）；不匹配断开。
4. **身份取内核**：`GetNamedPipeClientProcessId` → `OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION)` → `OpenProcessToken` → `TokenIsAppContainer`、`TokenAppContainerSid`、`TokenIntegrityLevel`。
   - `Hello.pid` 必须等于内核 pipe client pid；
   - `Hello.integrity_level` 必须等于 token 完整性 SID 的 RID（如 Medium `0x2000`）；
   - 若 `require_appcontainer` 为真，必须 `TokenIsAppContainer != 0`；若 `expected_appcontainer_sid` 非空，必须等于 `TokenAppContainerSid` 的字符串形式。
   - 任何不匹配立即断开（不发送 Welcome）。
5. 成功 → `selected_version_=1`、`handshake_done_=true` → 发送 `Welcome`（`Envelope.seq=1`、`protocol_version=1`、`selected=1`、`supported_range=[1,1]`、`session_id/host_version/theme/dpi` 来自配置）→ 调用 `OnConnected`。
6. 握手后：每条消息的 `Envelope.protocol_version` 必须等于 `selected_version_`（1）；否则断开。

## 5. 入站消息处理（MVP IPC 层）

| 消息（Provider→Host） | 处理 | 回复 |
| --- | --- | --- |
| `Hello` | 仅握手前允许（§4） | `Welcome`（配对，无额外 Ack） |
| `Heartbeat` | **只刷新心跳时间**；不转给 handler；`Heartbeat.seq` 独立于 `Envelope.seq` | 无（不发 Ack） |
| `Ack` | 交给 handler（`MessageAck*` 传入但忽略结果） | 无 |
| `FrameUpdate` | 交给 handler；帧像素不经此消息；`FrameAck` 属 FrameTransport（第 4 步） | 无（不走控制 Ack） |
| `ActionRequest` | 交给 handler；handler 填 `MessageAck{code,message}` | 自动发送 `Ack { seq=Envelope.seq, code, message }`（`Envelope.seq` 用 Host 下一个序号、`protocol_version=1`） |
| 其他（如 `CreateInstance` 方向错误） | 断开（方向检查） | 无 |

- **心跳超时**：`CheckHeartbeats` 在 IOCP 250ms 等待超时和每次完成事件后运行；`now - last_activity_ > heartbeat_timeout_ms` → 关闭，原因 `heartbeat timeout`。`last_activity_` 在握手成功时初始化，**只有 `Heartbeat` 会刷新它**（B6：其他流量不续命）。超时默认 15000ms，测试可配置较短。
- **Host→Provider 的 Ack 匹配归属**：IPC 层**不跟踪发送送达**，`Connection::Send` 只入队。Host→Provider 的 11 条消息的 Ack 匹配由**上层 Scheduler（步骤 5）**维护 pending 表完成；Provider 回的 `Ack` 经 `kAck` 分支转给 `handler->OnMessage`。
- **handler 在 OnMessage 内 Send 的顺序**：`OnMessage` 中 `connection.Send(...)` 的消息会排在 IPC 自动 `Ack(ActionRequest)` **之前**（同一连接 FIFO）——语义是“先执行完 handler，再 Ack 结果”。
- **Ack 适用范围（B7）**：IPC 层自动 Ack 仅针对入站 `ActionRequest`；`Ack`/`FrameAck`/`Heartbeat` 不 Ack；`FrameUpdate` 走 `FrameAck`（不在本步）；`Hello`→`Welcome` 无需 Ack。**MVP 只发不重试**；本步没有发送超时重发/收 Ack 跟踪（V1 补）。

## 6. 当前局限（后续步骤补齐）

- 每 Provider 仅一个 pipe 实例；**连接断开后不自动重新创建监听实例**（Provider 重启/重连属生命周期收口）。
- 未接入 `StartProvider(manifest)` 的 AppContainer/Job Object 启动与按 Provider 的 pipe ACL（当前 `CreateNamedPipeW` 使用默认安全描述符）。`ProviderConfig.require_appcontainer`/`expected_appcontainer_sid` 已支持身份校验，但默认 false/空。
- 未实现 `FrameAck`/`SurfaceAllocated`/FrameTransport；`FrameUpdate` 只回调给 handler。
- 无发送队列背压上限/ACK 跟踪、无非阻塞 handler 线程池；handler 慢会阻塞 IOCP worker（当前仅骨架；Scheduler 接入时回调需轻量）。
- 无正式日志模块（`OnDisconnected(reason)` 暴露原因，由上层记录）。

- **发送队列无上限**：`write_queue_` 是 `std::deque`，无容量限制；对端不读时可持续增长，没有背压。MVP 可接受（上层发消息量小），V1 加限额/背压/审计。
- **闭连接对象累积**：`connections_` 只增不减；`CloseConnection` 只关闭句柄/置 `closing_`，不删除 `Connection`（每个连接仍持有约 1MiB 读缓冲）。长时间运行会累积；MVP 可接受，V1 在安全时机清理已关闭连接。
- **调试日志**：无正式日志模块；`CloseConnection` 目前用 `OutputDebugStringW` 打印断开原因，同时通过 `OnDisconnected(connection, reason)` 交给上层记录。
- **Ack 匹配**：Host→Provider 发送的 Ack 匹配不由 IPC 层实现，由 Scheduler 步骤 5 维护 pending 表；IPC 层只把 Provider 的 `Ack` 转给 handler。
- **`pending_reason_` 锁**：与写队列锁分离为 `reason_mu_`（避免语义混淆）。
## 7. 测试（`host/ipc/tests/ipc_server_test.cpp`）

`ctest --test-dir build -C Release --output-on-failure` → **2/2 passed**（codec 118 checks + IPC 72 checks, 0 failures；2026-12-20，MSVC 19.51 / Windows SDK 10.0.28000.0）。

覆盖：

- Welcome 字段/版本/序号；连接成功 `OnConnected` 一次。
- 完整握手 → `Heartbeat`（不回调、不回复）→ `ActionRequest` → `Ack(seq=Envelope.seq, code=42, message="test-ack")`；`OnMessage` 只看到 ActionRequest。
- 错误 token → 无 Welcome、断开、不触发 `OnConnected`。
- `Hello.pid` 与内核 pid 不一致 → 断开。
- 握手后 `Envelope.protocol_version = 0` → 断开。
- `Hello.proto_versions` 不支持 → 断开。
- 心跳超时（120ms 配置）→ `heartbeat timeout` 断开。
- 长度前缀 >1 MiB → 断开。
- `Hello` 缺 `Envelope.protocol_version`（=0）→ 断开。
- `Connection::Send` 在 closing 后返回 false。
- 代码审查 Bug 修复：同步 `WriteFile` 立即失败时不再自行 `CloseHandle`，而是设置 `pending_reason_="write failed"` 并 `PostQueuedCompletionStatus`，由 IOCP worker 统一 `CloseConnection` → `OnDisconnected`（即使没有 pending read）。
- `ProviderConfig.pipe_sddl`：空串走默认；非空经 `ConvertStringSecurityDescriptorToSecurityDescriptorW` 生成 `SECURITY_ATTRIBUTES` 传给 `CreateNamedPipeW`（为 V1 AppContainer SID ACL 预留）。

## 8. 构建

```powershell
cmake -S . -B build -G "Visual Studio 18 2026" -A x64 -DBUILD_TESTING=ON -DFETCHCONTENT_SOURCE_DIR_PROTOBUF=<repo-root>/build/_deps/protobuf-src
cmake --build build --config Release --target cardkit_host_ipc_tests
ctest --test-dir build -C Release --output-on-failure
```

CMake target：`cardkit_host_ipc`（静态库，链接 `cardkit_proto` 与 `advapi32`），`cardkit_host_ipc_tests`（CTest）。
