<!-- SPDX-License-Identifier: CC-BY-4.0 -->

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

- **Weather 已端到端（步骤 7 收尾，见 §8）**：HostScheduler 现在保存 `FrameUpdate.hits[]` 并提供 `InjectTapAtWindow(window_x, window_y)`；Weather 示例通过 `send_frame_update` 上报刷新按钮 `HitRegion(id=1)`；测试直接注入窗口坐标 tap → Event(TAP, hit_id=1) → `on_event` 22↔24 → 新帧 → 文本像素变化 210（断言 ≥10）。
- **两卡同屏已验证（步骤 7 收尾，见 §8）**：用两个 `PipeServer` + 两个 `HostScheduler` 对象共享同一个 `Compositor`（Clock 实例 id=1 @ (20,20)，Weather id=2 @ (220,20)），同时启动两个 Python 子进程；双卡背景/文本像素截图验证通过。HostScheduler 每个对象仍是单 Provider/单实例；尚未重构为单个 Scheduler 的多实例 map。
- **未接启动前完整性检查**：自签证书、`dev` 策略、工程化警告 UI 仍在后续步骤；当前 Python 子进程是测试直接启动，不走 `StartProvider`/AppContainer/Job Object（CLI 协议已预留，未来 `StartProvider` 按 §1 传参）。
- ProviderRuntime 对 Ack 只发不收（Host→Provider 的 Ack pending/重试未做，按 B7 MVP 只发不重试）；ProviderRuntime 单线程同步；`read` 仍是轮询 5ms sleep。
- Canvas 在 Weather 中 `text('Refresh')` 默认字体；emoji 不支持（见 canvas-api.md）。

## 7. 线程模型、seq 与 slot_index 补充（第 11 轮问答）

- **单线程**：`ProviderRuntime.run()` 是唯一事件循环；`read(50ms)`（C++ ProviderChannel 内部 PeekNamedPipe + 5ms sleep 轮询）、tick 检查、绘图、commit、发送都在同一个线程。没有 read 线程/tick 线程；Pillow Canvas 只在 `_handle(surface_allocated)` 创建，`draw()`/`commit()` 都在 run 线程，因此对 Pillow 无并发访问。
- **frame seq**：Provider 自己维护、从 1 开始（`ProviderRuntime.seq=0`，每次 `_publish` 先 +1）、逐帧递增；CreateInstance/SurfaceAllocated 不携带初始 seq。`FrameAck.seq` 回显该帧 seq。`Envelope.seq` 是独立的控制消息序号（pybind ProviderChannel 内部 next_seq_ 从 1000 起）。
- **slot_index 来源（已修）**：`ProviderFrameTransport.Commit` 仅返回状态；C++ 现在记录 `last_published_slot()`（以及 `last_published_seq()`），pybind 暴露；`_publish` 用 `transport.last_published_slot()` 发送 `FrameUpdate.slot_index`。**不再用 `_ready_slot()` 扫描 READY**——若旧 READY slot 仍在、两帧连发，扫描可能拿到旧 slot。`_flush_pending` 在收到 `frame_ack` 或 read 超时且 pending 存在时调用 `flush_pending()`；成功后用 `last_published_seq()/last_published_slot()` 发对应 `FrameUpdate`。
- **CLI 完整命令**：`<python-exe> <repo-root>/samples/clock-python/main.py --pipe-name "<\\\\.\\pipe\\cardkit-py-e2e.<pid>.<n>>" --connect-token "py-e2e-token" --duration 8`；除前两个外仅测试用 `--duration`（秒；缺省 0 = 运行到 Host 关闭）；无 `--card-type`（示例脚本固定 card_types）。环境变量回退 `CARDKIT_PIPE_NAME`/`CARDKIT_CONNECT_TOKEN`。
- **Python E2E 的 9 checks**：`launched`（CreateProcessW 成功）、`scheduler.Start`、`presented>=2`、`frame_update_count>=2`、`ack_count>=2`、`mapping_sent`、`card_created`、最终截图背景 RGB=(24,28,36)±8、accent bar RGB=(80,160,255)±8。第二帧由 Provider 本地 `tick_seconds=1.0` 驱动（不是 Host RequestUpdate）；`presented` 是 Host `PollOnce` 成功呈现的帧数（两帧 = 首帧+1s tick）。截图只在结束后取一次，两帧背景/accent 相同，**不单独证明时间文字改变/第二帧内容差异**，只证明最终呈现像素。
- **API 形态**：回调配置，不是类继承。`ProviderRuntime(pipe, token, card_types, draw, tick_seconds=None, max_seconds=None, on_event=None)`；Weather 示例定义模块级 `def on_event(msg: dict) -> bool` 并传 `on_event=on_event`，`draw(canvas)` 闭包读写模块级 `STATE`。

- **D3–D5（MVP backlog / 注意）**：① `surface_allocated` 若已有旧 `transport`，当前直接覆写而没有 `close()`（旧 MapViewOfFile view 会泄漏）——MVP 无 resize，V1 resize/generation 重建时必须先 `transport.close()` 并丢弃旧 pending。② `run()` 收到消息后 `continue` 会跳过后面的 tick 检查；Host 持续发事件时本地 tick 可能饿死（MVP Clock 无事件流，可接受；V1 需每次循环都检查 tick 截止时间）。③ `_ack` 用 `int(msg.get('seq', 0))`；当前 Host 消息 seq 均 >0，MVP 安全，V1 加校验。

## 8. 步骤 7 收尾：Event 注入、Weather 端到端、双卡同屏

- **Host 命中输入**：[scheduler.cpp](../../../host/scheduler/scheduler.cpp) `OnMessage(kFrameUpdate)` 保存 `FrameUpdate.hits[]`；`InjectTapAtWindow(window_x, window_y)` 减去卡片 offset 得到本地坐标，反向遍历 hits（跳过 `pass_through`），若在 rect 内则 `Connection::Send(Event{instance_id, type=TAP(1), hit_id, local_x, local_y, modifiers=0})`；无命中返回 false。**已接真实窗口消息**：`Compositor::SetPointerDownHandler(callback)` 在 `Impl::WndProc` 的 `WM_LBUTTONDOWN` 分支取出客户区坐标调用回调；E2E 用 `PostMessageW(compositor.window(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(273,133))`，经 `PumpMessages` → `HostScheduler::InjectTapAtWindow` → Event。仍是 MVP 简化：仅左键 down，无鼠标捕获/抬起/drag/hover；未做 DPI 缩放（只减卡片 offset）。
- **hits 上送**：pybind `send_frame_update(..., hits=...)` 接受 `[{id,x,y,w,h,kind,pass_through,cursor}]` 列表并写入 `FrameUpdate.hits`；`ProviderRuntime` 新增可选 `hits` 回调（每次 publish/flush_pending 发送）。Weather 示例 `hits()` 返回刷新按钮矩形 `{id:1, x:10,y:95,w:86,h:36, kind:TAP, pass_through:false, cursor:HAND}`，`on_event` 在 `event_type==1 && hit_id==1` 时 22↔24 切换并重绘。
- **双卡 E2E**（`host/scheduler/tests/scheduler_python_dual_e2e_test.cpp`，CTest `cardkit_scheduler_python_dual_e2e_test`）：窗口 420×220；Clock 卡 180×150 @ (20,20)，Weather 卡 180×150 @ (220,20)，两个 Python 子进程；两个 PipeServer/HostScheduler 共用一个 Compositor。验证两卡背景 RGB、Weather 按钮 tap（窗口坐标 273,133）返回 true、Event 后的新帧、**Weather 温度文本区域前后截图 changed pixels = 210（断言 ≥10）**、Event 后两卡仍在。**15 checks, 0 failures**；全量 CTest **8/8 passed**（2026-12-20）。
- **仍待完成**：`StartProvider` + AppContainer/Job Object、启动前完整性检查/自签证书/工程化警告 UI、网格布局、manifest 发现、生命周期收口/`LayoutSnapshot`。
- **V1 backlog（第 12 轮）**：`InjectTapAtWindow` 只减 offset，未做 DPI 缩放；`OnMessage(kFrameUpdate)` 每次清空重填 hits（明确语义：**不带 hits 的 FrameUpdate 清空旧 hits**）；`InjectTapAtWindow` 参数是**窗口客户区坐标**（`WM_LBUTTONDOWN` 的 lParam 直接可用）；双 `HostScheduler` 共享一个 `Compositor` 已验证，卡片销毁/生命周期收口留步骤 8。
