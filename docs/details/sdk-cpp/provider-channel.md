<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# C++ SDK 骨架（步骤 5）：ProviderChannel 与 Canvas

> 这是 C++ SDK 的**最小骨架**，不是完整 API。完整 `Provider/Card/Context/Canvas`（D2D 后端）与 Python SDK 待后续。

- [sdk-cpp/provider_channel.h](../../../sdk-cpp/provider_channel.h) / [provider_channel.cpp](../../../sdk-cpp/provider_channel.cpp)：Provider 侧 Named Pipe 客户端。
  - `ProviderChannel::Connect(pipe_name, timeout_ms)`：`CreateFileW` 连接 Host pipe 并 `SetNamedPipeHandleState(..., PIPE_READMODE_MESSAGE)`（**必须消息读模式**，否则连续 Host 消息可能被一次 `ReadFile` 合并读走）。
  - `Handshake(connect_token, card_types, error)`：发送 `Hello`（`Envelope.seq=next_seq_++`、`protocol_version=1`、`proto_versions=[1]`、当前进程 pid、`TokenIntegrityLevel` 的 RID、UTF-8 token），读取并保存 `Welcome`（`selected`=1）。
  - `Send(const Envelope&)`（4 字节小端长度前缀 + Envelope，完整一帧一次 `WriteFile`）；`Read(Envelope&, timeout_ms)` 返回 1/0/-1/-2（成功/关闭/超时/坏帧）；`Close()`；`welcome()`、`selected_protocol_version()`。
- [sdk-cpp/canvas.h](../../../sdk-cpp/canvas.h)：CPU premultiplied BGRA `Canvas` 骨架：`Canvas(w,h)`、`Fill(r,g,b,a=255)`、`data()`、`row_pitch()`、`byte_size()`。e2e 测试用 `Canvas` 生成红/绿帧；**D2D Canvas 后端未实现**。
- **D3 / Read 轮询**：`ProviderChannel::Read` 是 `PeekNamedPipe` + 5ms sleep 的轮询（带超时），每 Provider 线程约 200 wakeups/s；单 Provider MVP 可接受，V1 改 `ReadFile` + `OVERLAPPED` + event。
- **D4 / Handshake 同步阻塞 3s**：`Handshake` 发送 Hello 后同步 `Read(welcome_, 3000)`；Host pipe 存在但不响应时 Provider 会卡约 3s，MVP 可接受；V1 可配置超时并支持用户取消/可中断。
- 限制：无 `Provider`/`Card`/`Context` 抽象、无事件循环/定时器、无状态 KV、无 hit test、无 Python binding、无完整性/进程启动；只有足够跑通 e2e 的最小 channel/canvas。
- 测试：端到端测试通过 `ProviderChannel` 完成握手、消息收发、帧发布；见 [host/scheduler.md](../host/scheduler.md) §4。
