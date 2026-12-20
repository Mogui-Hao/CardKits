# 09 · 关键决策记录（ADR）

> 层级：**框架层**。每条 ADR 记录背景、决策与后果；新决策追加在末尾，已有决策变更时追加新条目并在旧条目注明被取代。详细权衡见 [桌面卡片库设计思路.md](../../桌面卡片库设计思路.md) 与 [问题答复 2026-12-20.md](<../../Q&A/问题答复 2026-12-20.md>)。

---

## ADR-001 · Host 是用户会话普通进程，不是 Windows Service

- **背景**：Service 在 Session 0 无桌面，无法创建可见窗口、DComp/D3D 交换链。
- **决策**：Host 作为登录用户会话的普通进程运行（`HKCU\...\Run` 或登录触发的计划任务），不需要管理员权限。
- **后果**：可直接使用 DComp/D3D11/HWND；服务化被排除（如需 Session 0 仲裁，复杂度高，不做）。

## ADR-002 · 每显示器一个 HostWindow + 受控 OverlayWindow

- **背景**：原设计为单顶层窗口；多屏 DPI 独立，且悬浮菜单需要可激活/失焦关闭的窗口语义。
- **决策**：每块显示器一个覆盖全屏的 `HostWindow`（`WS_POPUP | WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE`）；另设 Host 内部受控、可激活的 `OverlayWindow` 承载菜单/tooltip。**MVP 只实现主显示器一个 HostWindow**；多屏在 V1。主窗口空白区 `WM_NCHITTEST` 返回 `HTTRANSPARENT`（列为前置 spike）。
- **后果**：Provider 仍无窗口；打破“单顶层窗口”表述，文档需统一为“每显示器 HostWindow + 受控 OverlayWindow”；跨进程点击穿透待 spike 验证。

## ADR-003 · DComp + D3D11 合成：Provider 离屏光栅化，Host 只拼贴

- **背景**：卡片位置/尺寸/裁剪/圆角/阴影/透明度/动画需要由 Host 无感控制；每卡片一窗口会导致焦点/联动问题。
- **决策**：卡片是 `IDCompositionVisual`；Provider 只产出一张离屏帧；Host 用 DComp visual 合成。卡片内部视觉（文字/图标/内部圆角/内部动画/内部模糊）由 Provider 纹理承担；外层圆角/阴影/整体透明度/位置缩放由 Host 负责。
- **后果**：不是“双重合成”，而是 Provider 光栅化一次 + Host GPU 拼贴一次；Host 不理解卡片内部结构。

## ADR-004 · Provider 是独立 EXE；MVP 普通进程 + Job Object，V1 AppContainer

- **背景**：进程内 DLL 无隔离、崩溃拖垮 Host、AppContainer 不可用；AppContainer 的 Python 运行时与 D3D11 共享纹理成本未知。
- **决策**：Provider 第三方默认形态为独立 EXE；MVP 所有 Provider 为普通进程 + Job Object；AppContainer 是 V1 目标，先做两个前置 Spike（AppContainer+D3D11+DComp；AppContainer+Python）。spike 失败走 fallback/混合信任模型。
- **后果**：MVP 的沙箱不完整（普通进程能联网/读文件），须在安全文档披露；Job Object 的 `KILL_ON_JOB_CLOSE` 在 MVP 即启用。

## ADR-005 · 每 Provider 一条 Named Pipe + IOCP + Protobuf；身份以内核查询为准

- **背景**：需按 Provider 限流、独立重连、ACL 简单；Hello 自报字段不可信；多条 Provider 共享 pipe 会造成 ACL/身份混杂。
- **决策**：pipe 名 `\\.\pipe\cardkit.{sessionId}.{hostPid}.{connId}`，ACL 只授权当前用户 + 该 Provider 的 AppContainer SID + SYSTEM，`PIPE_REJECT_REMOTE_CLIENTS`；4 字节长度前缀 + Protobuf；Host 启动时命令行传 pipe 名 + 一次性 token；身份用 `GetNamedPipeClientProcessId` + token 查询（`TokenIsAppContainer`/`TokenAppContainerSid`/`TokenIntegrityLevel`）校验；`Ack(seq)` 至少一次送达、按 seq 去重；心跳 5s/超时 15s；控制消息 1MB 上限；版本用 `proto_versions[]`/`Welcome(selected, supported_range[])` 协商。
- **后果**：`RegisterInstanceResult` 被删除（instance_id 由 Host 生成）；`StateChanged` 方向改为 Host→Provider；新增 `FrameAck`、`SurfaceAllocated`/`SurfaceReleased`。

## ADR-006 · Host 拥有 surface 并主动传句柄

- **背景**：文档 §8.2 与 §17.2 示例互相矛盾；AppContainer 下 Provider 不能主动打开 Host 对象；LRU/Resize 生命周期归 Host。
- **决策**：Host 创建 surface 池（MVP `CreateFileMappingW`；V1 D3D11 共享纹理 `CreateSharedHandle`），用 `DuplicateHandle` 复制进 Provider 进程；Provider 只映射/打开并写入。**§17.2 旧示例（Provider 创建）作废。**
- **后果**：句柄方向固定；Provider 不能伪造/转交共享对象；Resize/LRU 由 Host 统一回收与重建。

## ADR-007 · 帧槽所有权与 latest-wins 背压

- **背景**：双缓冲需避免撕裂；Q&A 规定 Provider 可写 FREE、Host 消费后置 FREE 并发 FrameAck；两 slot 都 READY 时 latest-wins。直接“覆写较旧 READY slot”与 Host 正在读之间可能竞争。
- **决策**：增加显式 `CONSUMING` 所有权；Provider 只写自己拥有的 slot（FREE→WRITING→READY），Host 取得最新 READY 后为 CONSUMING 再读，读完 FREE + FrameAck；旧 READY 由 Host 标 SUPERSEDED 归还（无 FrameAck）；Provider 无可写 slot 时只在本地 pending 保留最新帧，不覆写 Host 正在消费的槽。
- **后果**：安全实现 latest-wins；slot 状态与内存序需在 `docs/details/protocol/backpressure.md` 明确；两 slot 满时新帧的延迟由 Host 消费速度决定。

## ADR-008 · SDK 分层：C++ 核心 + C ABI + 薄绑定；MVP 内部 ABI + Pillow，V1 公开 C++ SDK

- **背景**：原文档“只承诺 C ABI 稳定”与路线图 V3“C ABI 稳定化”、V1“C++ SDK”冲突；MVP 要最快跑通。
- **决策**：协议/管道/帧槽/生命周期只在 C++ 核心实现一次；MVP 交付内部 C++ 核心 + C ABI（按稳定设计但不公开承诺）+ pybind11 绑定 + Pillow Canvas 后端，不发布公开 C++ 头文件；V1 公开 C++ SDK（D2D+DirectWrite Canvas）并正式承诺 C ABI 稳定。
- **后果**：V3 去掉“C ABI 稳定化”；Python 后端与 C++ 后端表面相同但绘制后端不同（MVP 不支持 emoji/复杂文本）；`ctx.canvas` 只在回调作用域有效。

## ADR-009 · 声明式 HitRegion、受控 OverlayWindow、MVP 仅指针输入

- **背景**：真实控件需要每卡片 HWND，破坏 NOACTIVATE/单 Host；菜单需可激活和失焦关闭；键盘/IME 需要新的焦点模型。
- **决策**：Provider 提交声明式 HitRegion（id/rect/kind/pass_through/cursor）随帧生效；Host 命中测试后发 `Event`，Provider 回 Action；菜单等越界内容走 `ActionRequest(OPEN_MENU)` → Host 的 `OverlayWindow`。MVP 只支持指针 tap/hover；键盘/文本/IME 不在范围（未来 Host 隐藏 EDIT/TSF 窗口）。
- **后果**：卡片无真实控件、无焦点；`OverlayWindow` 是 Host 内部第二种窗口类型；Action 完整清单：OPEN_APP/SET_KV/REQUEST_RESIZE/OPEN_MENU/CLOSE_MENU/LOG；Action 可独立于 Event 发送。

## ADR-010 · Host 状态权威：manifest 发现、KV 与持久化

- **背景**：实例来源/KV 权威/存储未定义；需要可恢复、可清理、不写注册表。
- **决策**：Provider 发现用 `%LOCALAPPDATA%\CardKit\providers\{card_type}.json` manifest；Host 启动扫描；`instance_id` 由 Host 生成（GUID）；布局与实例持久化到 `layout.json`，KV 持久化到 `state\{instance_id}.json`（临时文件 + MoveFileEx 原子替换），KV 上限 64KB/实例；`SET_KV` 是请求，Host 校验/落盘后推 `StateChanged`；`CreateInstance` 在启动恢复时或 `cardkit-cli add` 时触发。
- **后果**：Provider 不直接写状态文件；新增 `cardkit-cli`（MVP）与管理 UI（V2）入口；manifest 格式成公共契约。

## ADR-011 · 先 NormalWindowMode，WorkerW 挂靠是 V2 验证目标

- **背景**：把 Host 挂成 `SHELLDLL_DefView` 所在 WorkerW 的子窗口通常得到“图标之下”；Win11 24H2 改过桌面窗口层级；Explorer 重启/虚拟桌面切换有影响。
- **决策**：MVP 用 `NormalWindowMode`（不依赖 WorkerW）；把“桌面图标之上、普通应用窗口之下”改为 V2 验证目标，先 spike；宿主模式保留可插拔策略（DesktopHostMode/FloatingHostMode/NormalWindowMode）。
- **后果**：原“WorkerW 挂靠”结论性表述全部改为待验证；V2 前不影响其他设计。

## ADR-012 · MVP 不做 z-order 遮挡检测；暂停由显式信号驱动

- **背景**：DComp 只裁剪不提供遮挡率/事件；`DXGI_STATUS_OCCLUDED` 只针对交换链 Present；原“遮挡率 > 阈值 → Paused”无数据来源。
- **决策**：MVP 的 Paused 仅由 `Visible(false)`、虚拟桌面切换（`EVENT_SYSTEM_DESKTOPSWITCH`）、全屏独占（`SHQueryUserNotificationState` 的 QUNS_*）驱动；`obscured_ratio` 恒 0、`Obscured` 保留 V2。V2 再做 z-order 检测（WinEventHook + DwmGetWindowAttribute + 重叠面积 + 500ms 防抖）。
- **后果**：文档/代码不实现遮挡面积计算；状态机保留 Obscured 状态。

## ADR-013 · 两个时钟：异步回调 + 60Hz 合成周期 + 50–100ms 响应看门狗

- **背景**：原 50–100ms “同步回调时间预算”与 60fps 混在一起。
- **决策**：Host 合成周期目标 $T_{\text{compose}}=1/60\,\text{s}\approx16.6\,\text{ms}$，只检查并消费就绪帧，不等待 Provider；`on_update` 异步。50–100ms 是 Host 对“RequestUpdate → 对应新帧就绪”的响应时间诊断阈值，超时只告警，不阻塞合成；Host 永不在 UI 线程等单个 Provider。
- **后果**：Scheduler 需记录请求时间戳并计算 $T_{\text{response}}$；慢 Provider 只拖慢自己的卡片。

## ADR-014 · 生命周期、LRU 表面回收与崩溃占位

- **背景**：原状态机缺少 Paused→Active、LRU 通知、崩溃占位归属；Q&A 补充。
- **决策**：状态机为 Creating/Active/Obscured(V2)/Paused/Crashed/Destroyed，Paused→Active 由 `Visible(true)` + `RequestUpdate(VISIBLE)` 触发；Provider 失联/崩溃后 Host 立即显示**Host 自己渲染**的占位卡片，指数退避重启并重发全部 `CreateInstance`；表面回收用 `SurfaceReleased`/`SurfaceAllocated` 显式通知。
- **后果**：Host 需要唯一的内置占位 visual 渲染；Provider 必须处理表面释放/重分配；`DestroyInstance` 清理本地上下文。

## ADR-015 · 渲染与帧格式：premultiplied BGRA；Python=Pillow（MVP），C++=D2D+DirectWrite（V1）

- **背景**：Canvas 渲染栈未定；Python 生态 Pillow 易用但 emoji/复杂文本弱；D2D/DirectWrite 原生但 MVP 不公开 C++ SDK。
- **决策**：两种后端输出统一为 premultiplied BGRA 共享内存位图（V1 升级 D3D11 共享纹理）；MVP Python 用 Pillow `ImageFont.truetype` 读系统字体（Provider 普通进程），emoji/复杂文本不做；C++ 后端用 D2D+DirectWrite（V1 公开）；图标来自 Provider 私有 `assets/`，无全局图标库。
- **后果**：AppContainer 阶段需 Host 注入/打包私有字体；MVP 的 Python Provider 必须是普通进程读 `C:\Windows\Fonts`。

## ADR-016 · ActionRequest 是独立消息，Host 校验/限流/审计后执行

- **背景**：Provider 可能任何时刻需要动作（如定时弹菜单、后台完成通知）；全部走 Event 返回不够；又不能信任 Provider 自行执行。
- **决策**：`ActionRequest` 可独立于 `Event` 任意时刻发送；Host Policy 校验权限、限流、审计后执行；MVP 清单：`OPEN_APP`、`SET_KV`、`REQUEST_RESIZE`、`OPEN_MENU`、`CLOSE_MENU`、`LOG`；`REQUEST_NETWORK`/`REQUEST_NOTIFICATION` V1，`OPEN_CARD` V2。
- **后果**：协议需为 ActionRequest 定义 Ack/错误回执；Host 需要动作执行器与审计日志。

## ADR-017 · 框架先行、文档分层与 Git 流程

- **背景**：新增项目工作要求（Q&A 第二部分）要求框架是骨架、实现是血肉，先评审后编码。
- **决策**：`docs/framework/`（模块、数据流、状态机、接口边界、时序）先于实现并需评审；`docs/details/` 一功能一文件（算法、公式、字段、边界）；代码模块必须有对应细节文档才能提交；文档必须用 Mermaid 图，涉及计算/阈值/性能估算处用 LaTeX；分支模型 main/feat/docs/fix；Conventional Commits；PR 描述引用框架章节；首提交仅含 README + 00-overview + .gitignore。
- **后果**：当前分支 `docs/framework-v1` 待评审；框架文档变更需先评审再代码；本 ADR 自身也受该流程约束。
