<!-- SPDX-License-Identifier: CC0-1.0 -->

# 协议消息与字段定义（MVP，协议版本 1）

> 细节层，对应 [docs/framework/04-ipc-protocol.md](../../framework/04-ipc-protocol.md) 与 [05-frame-transport.md](../../framework/05-frame-transport.md)。唯一机器定义为 [proto/cardkit.proto](../../../proto/cardkit.proto)；本文说明字段、方向、默认值与版本/测试约定。

## 1. 封装与传输

- 传输：每 Provider 一条 Named Pipe（消息模式）。每条控制消息 = **4 字节小端 `uint32` 长度** + 序列化后的 `cardkit.v1.Envelope`。
- 长度上限：`1 MiB = 1048576` 字节；`length == 0` 无效；`length > 1048576` 拒绝并断开该 Provider（框架 04 §1）。
- `Envelope.seq`：控制消息的单调消息序号（用于 `Ack.seq`）；`Envelope.protocol_version` 为发送方使用的协议版本（MVP=1）。`FrameUpdate` 是帧通知，不是控制 Ack 对象：其帧序号在 `FrameUpdate.seq`，确认用 `FrameAck`（独立消息）。
- 帧像素**绝不进入 Protobuf**：`FrameUpdate` 只带 `instance_id / seq / slot_index / dirty_rects / hits / generation`，引用 Host 授予的共享内存 slot；句柄由 `SurfaceAllocated` 单独送。

## 2. 与第四轮评审速览列表的差异（以框架 04 为准）

评审回复的提醒列表出现 `RegisterInstanceResult`、`StateChanged` 在 Provider→Host、缺少 `SurfaceAllocated/SurfaceReleased/FrameAck` 等字样；这些与已经评审通过的框架 04 不一致。**按评审“以框架为准”的指示，proto 采用框架 04 的最终消息集合**：

| 项目 | 框架 04 最终定义（proto 采用） |
| --- | --- |
| `RegisterInstanceResult` | **不存在**。`instance_id` 由 Host 生成（ADR-005 已删除该旧消息）；`CreateInstance` 的送达/拒绝由通用控制 `Ack` 与后续 `FrameUpdate`/错误断开表达。 |
| `StateChanged` | **Host → Provider**（Host 是 KV 权威；接受并落盘后通知 Provider）。 |
| `FrameAck` | **Host → Provider**，独立消息，引用 `(instance_id, seq)`；与通用控制 `Ack(seq)`（消息序号）互不混用。 |
| `SurfaceAllocated` / `SurfaceReleased` | **Host → Provider**（surface 生命周期由 Host 拥有）。 |
| `Ack` | 双向（每条控制消息的接收方对发送方 `seq` 的送达确认）；`Heartbeat` 双向（MVP Provider 每 5s 发，Host 15s 判失联）。 |

## 3. 通用类型与枚举（默认值均为 `*_UNKNOWN = 0`）

- `Rect {int32 x=1; int32 y=2; int32 w=3; int32 h=4;}`：`dirty_rects` 与 `HitRegion.rect` 用**卡片本地物理像素**（不是 DIP）。
- `Event.local_x` / `local_y`（以及 `HitRegion.rect`、`dirty_rects`）：**都是卡片本地物理像素**（不是 DIP），原点在卡片左上；Host 负责屏幕/DIP 到本地物理像素的换算。
- `SizeClass {uint32 w=1; uint32 h=2;}`：网格档位（如 2×2）；`PixelSize {uint32 w=1; uint32 h=2;}`：物理像素。
- `Theme {bool dark=1; uint32 accent_argb=2; bool high_contrast=3;}`。
- `VersionRange {uint32 min_version=1; uint32 max_version=2;}`。
- `HitKind { HIT_KIND_UNKNOWN=0; HIT_KIND_TAP=1; HIT_KIND_PRESS=2; HIT_KIND_DRAG=3; HIT_KIND_HOVER=4; }`。
- `Cursor { CURSOR_UNKNOWN=0; CURSOR_DEFAULT=1; CURSOR_HAND=2; CURSOR_TEXT=3; CURSOR_WAIT=4; CURSOR_CROSS=5; CURSOR_PROHIBIT=6; CURSOR_RESIZE_NS=7; CURSOR_RESIZE_EW=8; }`。
- `UpdateReason { UPDATE_REASON_UNKNOWN=0; UPDATE_REASON_TICK=1; UPDATE_REASON_USER=2; UPDATE_REASON_VISIBLE=3; }`。
- `EventType { EVENT_TYPE_UNKNOWN=0; EVENT_TYPE_TAP=1; EVENT_TYPE_PRESS=2; EVENT_TYPE_RELEASE=3; EVENT_TYPE_HOVER_ENTER=4; EVENT_TYPE_HOVER_LEAVE=5; EVENT_TYPE_HOVER_MOVE=6; }`。
- `LogLevel { LOG_LEVEL_UNKNOWN=0; LOG_LEVEL_DEBUG=1; LOG_LEVEL_INFO=2; LOG_LEVEL_WARN=3; LOG_LEVEL_ERROR=4; }`。
- `HitRegion {uint32 id=1; Rect rect=2; HitKind kind=3; bool pass_through=4; Cursor cursor=5;}`。

### 3.1 `Ack.code` 错误码（MVP）

`Ack { seq, code, message }` 中 `code` 的语义（`message` 可选、人类可读、供日志；程序判断以 `code` 为准）：

| code | 名称 | 含义 |
| --- | --- | --- |
| `0` | Ok | 成功 |
| `1` | Unknown | 未分类错误 |
| `2` | InvalidArgument | 参数/字段非法（如 `Rect` 负宽高、非法路径、未知枚举） |
| `3` | PermissionDenied | 权限/策略拒绝（Action 未授权、KV 越权等） |
| `4` | NotFound | 目标不存在（未知 instance_id、未知 card_type、未知资源） |
| `5` | Busy / RateLimited | 暂时不可用或触发限流，可稍后重试 |
| `100+` | Provider-specific | 保留给 Provider 自定义错误，`message` 说明；Host 仅透传/记录 |

`Ack` 不承载通用控制消息之外的帧确认；帧确认用 `FrameAck`。

## 4. 消息表

| 消息 | 方向 | 字段（字段号=名） |
| --- | --- | --- |
| `Hello` | P→H | 1 `repeated uint32 proto_versions`；2 `uint32 pid`；3 `uint32 integrity_level`；4 `repeated string card_types`；5 `repeated string capabilities`；6 `string connect_token` |
| `Welcome` | H→P | 1 `uint32 selected`；2 `VersionRange supported_range`；3 `string session_id`；4 `string host_version`；5 `Theme theme`；6 `uint32 dpi` |
| `CreateInstance` | H→P | 1 `uint64 instance_id`；2 `string card_type`；3 `SizeClass size_class`；4 `Theme theme`；5 `string init_kv_json` |
| `DestroyInstance` | H→P | 1 `uint64 instance_id` |
| `RequestUpdate` | H→P | 1 `uint64 instance_id`；2 `UpdateReason reason` |
| `Resize` | H→P | 1 `uint64 instance_id`；2 `SizeClass size_class`；3 `PixelSize pixel_size`；4 `uint32 dpi` |
| `Visible` | H→P | 1 `uint64 instance_id`；2 `bool visible`；3 `float obscured_ratio` |
| `Event` | H→P | 1 `uint64 instance_id`；2 `EventType type`；3 `uint32 hit_id`；4 `int32 local_x`；5 `int32 local_y`；6 `uint32 modifiers` |
| `StateChanged` | H→P | 1 `uint64 instance_id`；2 `string kv_json` |
| `SurfaceAllocated` | H→P | 1 `uint64 instance_id`；2 `uint64 generation`；3 `uint64 handle`；4 `uint32 slot_count`；5 `uint64 slot_stride`；6 `uint32 header_size`；7 `uint32 width`；8 `uint32 height` |
| `SurfaceReleased` | H→P | 1 `uint64 instance_id`；2 `uint64 generation` |
| `FrameAck` | H→P | 1 `uint64 instance_id`；2 `uint64 seq` |
| `FrameUpdate` | P→H | 1 `uint64 instance_id`；2 `uint64 seq`；3 `uint32 slot_index`；4 `repeated Rect dirty_rects`；5 `repeated HitRegion hits`；6 `uint64 generation` |
| `ActionRequest` | P→H | 1 `uint64 instance_id`；2 `uint64 request_id`；3–8 `oneof action`：`OpenAppAction open_app=3`、`SetKvAction set_kv=4`、`RequestResizeAction request_resize=5`、`OpenMenuAction open_menu=6`、`CloseMenuAction close_menu=7`、`LogAction log=8` |
| `Heartbeat` | 双向（MVP P→H 每 5s） | 1 `uint64 seq`；2 `uint64 sent_time_unix_ms` |
| `Ack` | 双向 | 1 `uint64 seq`；2 `int32 code`；3 `string message` |

`ActionRequest` 的 oneof 子消息：

- `OpenAppAction { string target=1; }`
- `SetKvAction { string key=1; string value_json=2; }`
- `RequestResizeAction { SizeClass size_class=1; }`
- `OpenMenuAction { repeated MenuItem items=1; int32 preferred_x=2; int32 preferred_y=3; }`；`MenuItem { string id=1; string label=2; bool enabled=3; }`
- `CloseMenuAction {}`（空）
- `LogAction { LogLevel level=1; string message=2; }`

V1 追加 `REQUEST_NETWORK` / `REQUEST_NOTIFICATION`；V2 追加 `OPEN_CARD`（MVP proto 不定义；新增字段号追加在 100 之前并保留旧号）。

## 5. Envelope oneof（body 字段号）

`Envelope { uint64 seq=1; uint32 protocol_version=2; oneof body { ... } reserved 100 to 199; }`：

```text
hello=10 welcome=11 create_instance=12 destroy_instance=13 request_update=14
resize=15 visible=16 event=17 state_changed=18 surface_allocated=19
surface_released=20 frame_update=21 frame_ack=22 action_request=23 heartbeat=24 ack=25
```

## 6. 版本协商

- `Hello.proto_versions` 是数组；`Welcome.selected` 为单值（Host 选中版本），`Welcome.supported_range` 为 Host 支持范围。
- MVP 双方至少支持 `1`；Host 选择双方交集的最高版本；无交集断开并提示升级。
- 版本无关字段：新增字段使用新字段号并追加尾部；废弃字段保留 `reserved`；枚举新增值只追加；旧端点忽略未知枚举值/未知字段。**不得修改已有字段号/类型/含义。**
- 每个 message 都带 `reserved 100 to 199;` 预留扩展段（`CloseMenuAction` 另 `reserved 1 to 15;`）。当前所有使用的字段号 ≤ 25。

## 7. proto3 语义与测试要求

- 标量字段（proto3）无 `has_*`：未设置 = 类型默认值（0/false/空串/空 repeated）。消息类型字段有 `has_*()`（如 `Theme`、`SizeClass`），`oneof` 有 `*_case()`；默认/未设置时 case 为 `*_NOT_SET`，枚举默认值必须为 `*_UNKNOWN=0`。
- 未知字段：解析时忽略（Protobuf 默认保留未知字段），不导致失败。
- 单元测试至少覆盖：每个顶层消息（含每个 ActionRequest 分支 / 每个 Envelope body 分支）一次序列化↔反序列化往返；未设置默认值与 `has_*` / oneof case；未知字段忽略；oneof 分支全覆盖；长度前缀边界（0 拒绝、恰好 1 MiB 接受、>1 MiB 拒绝）以及不完整帧返回 Incomplete。

## 8. C++ 编解码（以 `proto/codec.h` 为准）

```cpp
namespace cardkit::proto {
using cardkit::v1::Envelope;
inline constexpr uint32_t kMaxControlMessageBytes = 1024u * 1024u;
enum class FrameError : uint32_t { kOk, kInvalidLength, kTooLarge, kIncomplete, kParseError, kSerializeError };
const char* FrameErrorName(FrameError error) noexcept;
FrameError ValidatePayloadLength(uint32_t length) noexcept;
void AppendLengthPrefix(uint32_t length, std::vector<uint8_t>& out);
bool ParseLengthPrefix(std::span<const uint8_t> bytes, uint32_t& length) noexcept;
FrameError EncodeFramed(const Envelope& message, std::vector<uint8_t>& out);
FrameError TryDecodeFramed(std::span<const uint8_t> bytes, Envelope& out, size_t* consumed = nullptr);
}
```

- `EncodeFramed`：序列化并写 4 字节小端长度前缀 + payload；成功时替换 `out`，失败时 `out` 不变。空 `Envelope`（序列化为 0 字节）→ `kSerializeError`；payload 长度为 0 → `kInvalidLength`；>1 MiB → `kTooLarge`。
- `TryDecodeFramed`：成功返回 `kOk` 并填充 `out`；`kIncomplete` 表示还需更多字节（前缀不足 4 或 payload 不足）；拒绝 0（`kInvalidLength`）与 >1 MiB（`kTooLarge`）；payload 无法解析 → `kParseError`；`consumed`（非空时）为 `4 + payload_length`，允许调用者缓冲区含多帧/尾随字节。
- `ValidatePayloadLength`：`0 → kInvalidLength`、`1..1048576 → kOk`、`>1048576 → kTooLarge`。
- `AppendLengthPrefix` / `ParseLengthPrefix`：4 字节小端 `uint32` 工具；`ParseLengthPrefix` 在前缀不足 4 字节时返回 `false`。
- **不**在此层做方向/状态机校验（属于 IPC/Scheduler）；只做消息编解码与帧格式边界。


## 9. 构建与测试（MSVC + Windows SDK）

```powershell
# 从仓库根目录；通过 vcvars64.bat 环境（或直接使用 Visual Studio 生成器）
cmake -S . -B build -G "Visual Studio 18 2026" -A x64 -DBUILD_TESTING=ON
cmake --build build --config Release --target cardkit_codec_tests
ctest --test-dir build -C Release --output-on-failure
```

- CMake 用 `FetchContent` 取 protobuf `v21.12`（静态 `libprotobuf` + `protoc`），定义 `cardkit_proto` 静态库与 `cardkit_codec_tests`。
- 若 FetchContent 的 git clone 过慢，可手动 `git clone --depth 1 --branch v21.12 https://github.com/protocolbuffers/protobuf.git <repo-root>/build/_deps/protobuf-src` 后追加 `-DFETCHCONTENT_SOURCE_DIR_PROTOBUF=<repo-root>/build/_deps/protobuf-src` 重新 configure。
- 2026-12-20 实测（MSVC 19.51 / Windows SDK 10.0.28000.0）：构建成功，CTest 1/1 passed，`codec tests: 118 checks, 0 failures`。

## 10. 实现约定 B1–B10（与 Host IPC 实现同步落地）

- **B1 `SurfaceAllocated.handle`**：`handle` 是 **Provider 进程内的句柄值**——Host 自己创建 surface 后 `DuplicateHandle` 到 Provider，并把 Provider 侧得到的句柄值用本消息发给 Provider；Provider 不创建、不转交。`generation` **从 1 开始，0 保留表示“未分配”**。
- **B2 `ActionRequest.request_id`**：Provider 生成、按实例单调递增，用于 Host 审计关联。**MVP 没有 `ActionResponse`**：Host 通过 `Ack { seq=Envelope.seq, code, message }` 返回动作结果（`code` 见表 §3.1）；`request_id` 仅作关联。
- **B3 `Hello.pid` / `integrity_level` 不可信**：Host 以 `GetNamedPipeClientProcessId` 与客户端进程 token 查询（`TokenIsAppContainer` / `TokenAppContainerSid` / `TokenIntegrityLevel`）为准；Hello 里的 `pid` / `integrity_level` 仅交叉验证，不一致立即断开。`integrity_level` 值 = 完整性 SID 的 RID（如 Medium 0x2000）。
- **B4 `Hello.connect_token` 生命周期**：Host 启动 Provider 时经命令行传入，**一次性**；Host 比对连接上的 Hello token 与期望值，不匹配拒绝连接（`connect_token` ASCII/UTF-8）。
- **B5 `Envelope.protocol_version` 填值约定**：`Hello` 填发送方最偏好版本（必须在 `Hello.proto_versions` 中且非 0）；`Hello` 之后每条控制消息填 `Welcome.selected`。**每条控制消息都必须显式设置**，不依赖 proto3 默认值省略；缺失/不等于 `selected` 断开。
- **B6 `Heartbeat.seq` vs `Envelope.seq`**：`Heartbeat.seq` 是独立的周期序号（丢包/乱序检测），**独立于** `Envelope.seq`（`Envelope.seq` 仍应设置）。心跳不需要 `Ack`，Host 仅以 **Heartbeat 的收到时刻**判失联（3×5s=15s）。接收实现：仅 `Heartbeat` 刷新心跳时间，其他流量不续命。
- **B7 Ack 适用范围**：**需要 Ack**——`Welcome` / `CreateInstance` / `DestroyInstance` / `RequestUpdate` / `Resize` / `Visible` / `Event` / `StateChanged` / `SurfaceAllocated` / `SurfaceReleased` / `ActionRequest`；**不需要 Ack**——`Ack` 本身 / `FrameAck` / `Heartbeat`；`FrameUpdate` 走 `FrameAck` 不走 `Ack`；`Hello` → `Welcome` 是配对响应，无需额外 Ack。**MVP 只发不重试**（发出后不等超时重发）；V1 加超时重试。实现补充：Host IPC 对接收到的 `ActionRequest` 在 handler 返回后发送 `Ack(seq=Envelope.seq, code, message)`；其余入站消息不自动 Ack。
- **B8 `Hello.capabilities` 命名约定**：`cardkit.capability.*` 命名空间，例如 `cardkit.capability.pointer`、`cardkit.capability.internet`。MVP 为空。
- **B9 `Rect.w` / `Rect.h` 非负**：proto 用 `int32`（与 `x`/`y` 一致），**语义上 `w`/`h` 必须 ≥ 0**；Host 在消费 `dirty_rects` / `HitRegion.rect` 时校验并拒绝负值（非法帧可丢弃并记日志）。
- **B10 `dirty_rects` 空数组语义**：`dirty_rects` 为空 = **整卡重绘**（不是“没有变化”）。没有变化就不发 `FrameUpdate`；V1 的脏矩形优化依赖此语义。

- **D2（Heartbeat.seq 当前实现）**：`ProviderRuntime` 当前发送的 `Heartbeat.seq` 是 **elapsed 毫秒数**（`int((now-start)*1000)`，单调时间戳），不是严格 0,1,2… 周期序号；接收方只检查单调性/收到时刻。V1 改为独立递增计数器。
