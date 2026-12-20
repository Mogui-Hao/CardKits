# Python Provider SDK：CLI 传参、pybind11 绑定、事件循环与示例（步骤 7）

> 实现：`sdk-python/native/module.cpp`（pybind11）、`sdk-python/cardkit/provider.py`（ProviderRuntime）、`samples/clock-python/main.py`、`samples/weather-python/main.py`、`host/scheduler/tests/scheduler_python_e2e_test.cpp`。

## 1. CLI 传参协议（StartProvider 将来按此传）

```text
python samples/clock-python/main.py --pipe-name <\\.\pipe\cardkit...> --connect-token <one-time-token> [--duration <seconds>]
```

- `--pipe-name`：Host 为该 Provider 创建的 Named Pipe 名（含 `\\.\pipe\` 前缀）。
- `--connect-token`：Host 启动 Provider 时经命令行传入的一次性 token（对应 B4）。
- 可回退到环境变量 `CARDKIT_PIPE_NAME` / `CARDKIT_CONNECT_TOKEN`（参数优先；两者必须能解析到非空值）。
- `--duration`：仅测试/样例用，秒；0 或缺省 = 运行到 Host 关闭管道。
- 卡类型由示例脚本固定（Clock: `com.example.clock`；Weather: `com.example.weather`）；未来的 manifest `entrypoint` + `args` 负责拼装上面命令行，Host 不关心 Python 内部。

## 2. Python 绑定（`_native`，pybind11）

- `ProviderChannel`：`connect(pipe_name, token, card_types)->bool`（连接 + Hello/Welcome 握手）、`read(timeout_ms)->dict|None`（返回消息字典，管道关闭抛 `RuntimeError`，超时返回 None）、`send_ack(ack_seq, code=0, message='')`、`send_heartbeat(hb_seq)`、`send_frame_update(instance_id, seq, slot_index, generation)`、`close()`。
- `read` 返回的 dict `type`：`welcome`、`create_instance`、`surface_allocated`、`request_update`、`resize`、`visible`、`event`、`state_changed`、`frame_ack`、`ack`、`destroy_instance` 等，字段与 protobuf 对应（如 surface_allocated: `handle/generation/width/height/slot_count/slot_stride/header_size`）。
- `ProviderFrameTransport`：`open(handle_value)->bool`（**Provider 进程内**的 SurfaceAllocated.handle；接管并关闭该句柄）、`commit(seq, frame.bgra)->int`（0=Published，1=Pending，2=错误）、`flush_pending()->bool`、`has_pending()`、`slot_state(i)`（0 FREE/1 WRITING/2 READY/3 CONSUMING）、`width()/height()/last_published_seq()`、`close()`。
- `premultiply_bgra(rgba, width, height)->bytes` 仍由 Canvas::commit 使用。

## 3. ProviderRuntime 事件循环（`cardkit.provider.ProviderRuntime`）

- 构造：`ProviderRuntime(pipe_name, connect_token, card_types, draw, tick_seconds=None, max_seconds=None, on_event=None)`；`draw(canvas)` 为同步绘制回调。
- `run()`：`ProviderChannel.connect` + Handshake → 循环 `read(50ms)`：
  - 对需要 Ack 的消息（welcome/create_instance/surface_allocated/request_update/resize/visible/event/state_changed/destroy_instance）自动 `send_ack(msg.seq)`；
  - `surface_allocated`：创建 `Canvas(width,height)`、`ProviderFrameTransport.open(handle)`、`draw()`、`commit` → 找 READY slot → `send_frame_update`；
  - `request_update` / `visible`：重画并发布；`frame_ack`：`flush_pending`；`event`：调用 `on_event(msg)`，返回 True 则重画发布；`destroy_instance`：退出；
  - 两槽都满时 `commit` 返回 Pending，C++ 仅保留最新 pending；等收到 FrameAck/槽 FREE 后 `flush_pending` 并发送对应 `FrameUpdate`；
  - 每 5s 发送 Heartbeat；`tick_seconds` 提供本地定时重绘（MVP 测试/示例用；Host 的 RequestUpdate 驱动也支持）。

## 4. 示例

- **Clock** `samples/clock-python/main.py`：`Canvas.clear((24,28,36))` + 顶部 accent bar `(80,160,255)` + `text(time.strftime('%H:%M:%S'))` + 日期；`tick_seconds=1.0`。
- **Weather** `samples/weather-python/main.py`：`clear((20,40,70))` + `text('22°C')` + `text('Shanghai')` + `fill_rect` 刷新按钮 + `text('Refresh')`；`on_event` 在 `event_type==1` 且 `hit_id==1` 时 22↔24 切换并重绘。**Weather 的 Event 目前没有 Host 端触发路径**（见 §6）。

## 5. 端到端测试（已完成部分）

`host/scheduler/tests/scheduler_python_e2e_test.cpp`（CTest `cardkit_scheduler_python_e2e_test`）：

- 真实窗口（Compositor）+ C++ PipeServer + HostScheduler（单 Clock 实例，180×150，offset (20,22)）+ **真实 Python 子进程**（`CreateProcessW` 启动 `samples/clock-python/main.py --pipe-name ... --connect-token ... --duration 8`）。
- **关键**：`SchedulerConfig.provider_process` 必须是 Python 子进程的 `PROCESS_INFORMATION.hProcess`（不是 Host 自身）；`DuplicateHandle` 才能把 mapping 句柄复制进 Python 进程，`SurfaceAllocated.handle` 才是 Python 进程内的有效句柄。测试在 `CreateProcessW` 后设置并使用该 handle。
- 验证：Hello/Welcome 握手；CreateInstance + SurfaceAllocated；Python Provider 打开共享内存、两帧（首帧 + 1s tick）发布；Host 消费并截图：窗口内卡片右下角背景 RGB=(24,28,36)、顶部 accent bar RGB=(80,160,255) 均匹配；`frame_update_count>=2`、`ack_count>=2`、`mapping_sent`、`card_created`。
- 结果（2026-12-20，MSVC 19.51 / Windows SDK 10.0.28000.0）：**9 checks, 0 failures**；全量 `ctest` **7/7 passed**。

## 6. 尚未完成 / 已知限制

- **Weather 未端到端**：Weather 示例与 `on_event` 已写，但 HostScheduler 还没有输入命中/`Event` 注入路径（需要把鼠标/击点转成 `Event` 并带 `hit_id`）；因此“Event 驱动刷新按钮”还没有真实闭环验证。
- **两卡同屏未验证**：现在 HostScheduler 每个对象仍是单 Provider/单实例；C++ e2e 与 Python e2e 都只验证单卡。要达到原验收（NormalWindowMode 下 Clock 2×2 + Weather 2×2 同时显示），需要多实例 Scheduler/Layout 或在一个 Compositor 上编排两个独立 Scheduler（代码结构允许，但未实现/验证）。
- **未接启动前完整性检查**：自签证书、`dev` 策略、工程化警告 UI 仍在后续步骤；当前 Python 子进程是测试直接启动，不走 `StartProvider`/AppContainer/Job Object（CLI 协议已预留，未来 `StartProvider` 按 §1 传参）。
- ProviderRuntime 对 Ack 只发不收（Host→Provider 的 Ack pending/重试未做，按 B7 MVP 只发不重试）；ProviderRuntime 单线程同步；`read` 仍是轮询 5ms sleep。
- Canvas 在 Weather 中 `text('Refresh')` 默认字体；emoji 不支持（见 canvas-api.md）。
