<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# 09 · 关键决策记录（ADR）

> 层级：**框架层**。每条 ADR 记录背景、决策与后果；新决策追加在末尾，已有决策变更时追加新条目并在旧条目注明被取代。详细权衡见 [桌面卡片库设计思路.md](../../桌面卡片库设计思路.md) 与本文件其他 ADR。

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
- **更新（第二轮评审，2026-12-20，见 ADR-021）**：本条的“MVP 普通进程 + Job Object、AppContainer 推后到 V1”被取代——**MVP 起即 AppContainer（宽松 `allowed_dirs`）+ Job Object**；Job Object `KILL_ON_JOB_CLOSE` 仍从 MVP 起启用，AppContainer 不再推后。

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
- **后果**：安全实现 latest-wins；slot 状态与内存序已在 [docs/details/protocol/frame-transport.md](../details/protocol/frame-transport.md) 明确；两 slot 满时新帧的延迟由 Host 消费速度决定。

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
- **更新（Spike 2 / 第二轮评审）**：AppContainer 内 `C:\Windows\Fonts` 默认即可读（Spike 2 实测），无需 Host 注入字体；MVP Python Provider 也不再要求普通进程。运行时目录（MVP 可为系统 Python 目录，V1 收紧为 `python-mini`）通过 manifest 的 `allowed_dirs` 授 SID RX。

## ADR-016 · ActionRequest 是独立消息，Host 校验/限流/审计后执行

- **背景**：Provider 可能任何时刻需要动作（如定时弹菜单、后台完成通知）；全部走 Event 返回不够；又不能信任 Provider 自行执行。
- **决策**：`ActionRequest` 可独立于 `Event` 任意时刻发送；Host Policy 校验权限、限流、审计后执行；MVP 清单：`OPEN_APP`、`SET_KV`、`REQUEST_RESIZE`、`OPEN_MENU`、`CLOSE_MENU`、`LOG`；`REQUEST_NETWORK`/`REQUEST_NOTIFICATION` V1，`OPEN_CARD` V2。
- **后果**：协议需为 ActionRequest 定义 Ack/错误回执；Host 需要动作执行器与审计日志。

## ADR-017 · 框架先行、文档分层与 Git 流程

- **背景**：新增项目工作要求（Q&A 第二部分）要求框架是骨架、实现是血肉，先评审后编码。
- **决策**：`docs/framework/`（模块、数据流、状态机、接口边界、时序）先于实现并需评审；`docs/details/` 一功能一文件（算法、公式、字段、边界）；代码模块必须有对应细节文档才能提交；文档必须用 Mermaid 图，涉及计算/阈值/性能估算处用 LaTeX；分支模型 main/feat/docs/fix；Conventional Commits；PR 描述引用框架章节；首提交仅含 README + 00-overview + .gitignore。
- **后果**：当前分支 `docs/framework-v1` 待评审；框架文档变更需先评审再代码；本 ADR 自身也受该流程约束。
- **更新（2026-12-20）**：框架 v1 已评审通过并合并 `main`；第二轮评审决策在 `docs/framework-v2` 上更新（ADR-018～021 及对应细节文档）。

## ADR-018 · DComp 呈现改走 Host 的 `IDCompositionSurface` 拷贝（Spike 1，2026-12-20）

- **背景**：原设计假设 Host 把 Provider 的共享纹理直接作为 `IDCompositionVisual` 的 visual content（设计文档 §17.4 `visual->SetContent(sharedSurface)`，并据此称 V1 共享纹理“零拷贝”）。Spike 1 实测：`SetContent(ID3D11Texture2D*)` 对带/不带 keyed mutex 的纹理都返回 `0x80070057 E_INVALIDARG`；文档确认 `SetContent` 只接受 `IDCompositionSurface`、`IDXGISwapChain1` 或 `CreateSurfaceFromHandle/Hwnd` 包装对象。
- **决策**：V1 使用 Host 创建的 D3D11 共享纹理（`SHARED_NTHANDLE | SHARED_KEYEDMUTEX`）+ keyed mutex（Provider 0→1，Host 1→0）作为 Provider→Host 的帧载体；Host 取得帧后拷贝到 DComp 的 `IDCompositionSurface`（`CreateSurface` → `BeginDraw` → `CopySubresourceRegion` → `EndDraw` → `SetContent(surface)` → `Commit`）。MVP 共享内存同样经 `IDCompositionSurface` 呈现。接受每帧一次 Host 侧 GPU 拷贝；**不再宣称 V1 全程零拷贝**。
- **证据**：[docs/spikes/appcontainer-d3d11.md](../spikes/appcontainer-d3d11.md)：AppContainer 内 D3D11 设备 + Host 共享纹理 + `DuplicateHandle` + `OpenSharedResource1` + keyed mutex 三帧读回通过；`SetContent(sharedTex)` 与 `SetContent(localTex)` 均 E_INVALIDARG；经 `IDCompositionSurface` 路径后屏幕截图中心像素 `RGB=(204,51,51)` 与第 3 帧一致。
- **后果**：设计文档 §8.1/§8.3/§12.4/§12.6/§14/§17.4 与框架 01/05 已改；API 细节（`IDXGIResource1::CreateSharedHandle`、`ID3D11Device1::OpenSharedResource1`）已写入 §17.2。后续可另立 spike 评估 `DCompositionCreateSurfaceHandle`/共享 composition surface 或 `IDXGISwapChain1` 能否减少拷贝。
- **第二轮评审更新（2026-12-20）**：评审不接受在未排除更优 API 前就定拷贝——**追加 Spike 3** 验证 `DCompositionCreateSurfaceHandle` + `DuplicateHandle` + `CreateSurfaceFromHandle` 的共享 composition surface 零拷贝路径（Provider 无窗口 DComp 设备、`BeginDraw` 返回纹理直接渲染、`EndDraw` → Host `SetContent(surface)` + `Commit`、同步语义、读回验证）。**若通过**：V1 走零拷贝，`IDCompositionSurface` 拷贝降为 fallback；**若失败**：V1 接受拷贝，但必须写明已测零拷贝路径及失败原因。**Spike 3 结果（2026-12-20）：失败**——`CreateSurfaceFromHandle` 返回的是给 `SetContent` 用的不透明包装对象，Host 与 Provider 对其 `QueryInterface(IDCompositionSurface)` 均为 `0x80004002 E_NOINTERFACE`，无法 `BeginDraw`（[记录](../spikes/dcomp-shared-surface.md)）。按失败分支：**V1 走已验证的 `IDCompositionSurface` 拷贝路径**；`Presentation.h` 的 `IPresentationManager` 为未验证后续。**Spike 3 不阻塞 MVP**，MVP 仍走已验证的拷贝路径。
- **第三轮评审确认（2026-12-20）**：V1 固定走 `IDCompositionSurface` 拷贝（Spike 1 已验证）；**V1 不追 `Presentation.h`/`IPresentationManager`**（拷贝成本在 MVP/V1 规模下不构成瓶颈；复杂度与问题不匹配）。`Presentation.h` 路径见 ADR-018 待评估项，V1 不追，等 V1 实测性能数据后再决定是否开 spike。文案不使用“全程零拷贝”，准确表述为“Provider→Host 零拷贝（共享纹理），Host→DComp 一次 GPU 拷贝”（MVP 无共享纹理零拷贝）。

## ADR-019 · AppContainer 不禁止窗口创建：无窗口契约需 Host 强制（Spike 2，2026-12-20）

- **背景**：原设计/问答认为 AppContainer 下 `CreateWindowExW` 会被 OS 拒（“物理上无法创建窗口”），并据此把“Provider 无窗口”当成 AppContainer 的强制结果。Spike 2 在一个 `TokenIsAppContainer=1`、`CapabilityCount=0` 的 Python 子进程中实测：`CreateWindowExW` 成功（`last_error=0`）、`ShowWindow` 后 `IsWindowVisible=true`，Host `FindWindowW` 找到同一 pid 的可见窗口。
- **决策**：修正安全表述——AppContainer 强制的是文件/网络等默认拒绝（Spike 2：未授权写用户 Temp / 读 `NTUSER.DAT` 被拒，无 capability 网络 WSAEACCES 10013）；**窗口创建必须由 Host 额外策略强制**；V1 采用对所有 Provider（含 AppContainer）按 PID 的 `EnumWindows`/`FindWindow` 扫描，发现本进程窗口即终止（待实现/验证）；私有桌面/窗口站等更强方案另评估。
- **同时确认**：最小 Python 3.13.12（212.9MB，含 stdlib、DLLs、Pillow，排除其他 site-packages）+ Pillow 12.2 + `C:\Windows\Fonts\arial.ttf` 能在 AppContainer 内运行并渲染 PNG；所需授权：运行时目录授 SID `FILE_READ_EXECUTE`（递归）、可写输出目录授 Modify；系统字体无需额外授权。
- **证据**：[docs/spikes/appcontainer-python.md](../spikes/appcontainer-python.md)（原始日志/截图属测试产物，不入库）。
- **后果**：设计文档 §5.2/§11.1/§11.3/§11.5/§14 与框架 07 已改；安全模型不再把“无窗口”归因于 AppContainer，而列为 V1 待实现的 Host 策略；窗口扫描对普通进程与 AppContainer 一视同仁。
- **第二轮评审更新（2026-12-20）**：放弃“WinEventHook 主强制 / PID 窗口扫描为主”的方案，目标改为**“Provider 窗口不产生用户可见效果”**，V1 采用三层：①**私有桌面**（`CreateDesktopW("CardKit.Private")` + `STARTUPINFO.lpDesktop`，窗口用户不可见，为主防线）；②**Default 桌面 DACL** 对该 AppContainer SID Deny `DESKTOP_CREATEWINDOW`（安装时一次性，检验 `SetThreadDesktop` 绕过）；③**WinEventHook（EVENT_OBJECT_CREATE）仅作审计**（不主强制，原因见 07-security §5）。**Spike 4 结果（2026-12-20）**：私有桌面 `CreateWindowExW`/`ShowWindow` 成功且默认桌面不可见（FindWindow NULL、截图非洋红），`EnumDesktopWindows(hDesk)` 审计成功；Provider `OpenDesktop("Default")` 被拒 err=5，`SetThreadDesktop` 未取得句柄；Host 成功添加/恢复 Default 桌面 Deny `DESKTOP_CREATEWINDOW`，但因打开已被拒，DACL 路径未实际触发；WinEventHook 未实现（以 EnumDesktopWindows 审计代替验证）。**第三轮评审最终形态（见 ADR-022）**：AppContainer 阻止 `OpenDesktop("Default")`（err=5）+ **per-Provider 私有桌面**（主防线）+ Default DACL 冗余（未实际触发）+ **`EnumDesktopWindows(hDesk, ...)` 审计**（启动后 10s / 崩溃前 / 每 60s）；**不用 WinEventHook**。MVP 阶段 Provider 不创建窗口是架构契约，V1 强制执行。详见 [private-desktop.md](../spikes/private-desktop.md)。

## ADR-020 · 启动前完整性检查 + 分层警告策略（2026-12-20 第二轮评审）

- **背景**：AppContainer 只是运行时隔离；Provider 二进制本身是否可信需在 `CreateProcess` 前确认（供应链/文件被替换）。单层失败不等于灾难，一刀切硬阻止可能把用户锁在“卡片全崩”，但“警告 + 用户选继续”必须工程化。
- **决策**：按顺序做启动前检查：① 文件存在/可读（`CreateFile` 以 `FILE_SHARE_READ` 打开，独占读句柄保持到 `CreateProcess` 完成，缓解 TOCTOU）；② PE 头基本检查（`MZ`/`PE\0\0`/Subsystem/Characteristics/SizeOfImage）；③ Authenticode（`WinVerifyTrust` + `WINTRUST_ACTION_GENERIC_VERIFY_V2`，检测 `EnableCertPaddingCheck` 注册表项并警告）；④ SHA-256（BCrypt/CNG）对比 manifest `trusted_hashes`；⑤ 按 `trust_policy` 分层处理。MVP 用自签名根 CA + 自签 Provider 证书（Host 信任自己的根），V1 换正式代码签名证书只换信任根。
- **分层策略**：`strict` = 任何检查失败硬阻止、用户无权覆盖（V2/企业）；`warn`（默认）= 低风险警告、高风险硬阻止（V1）；`dev` = 所有检查失败警告并允许继续、签名可选（MVP，dev 只能用户本机显式设置，manifest 不得声明）。**默认硬阻止**：文件不可读、PE 头损坏、签名缺失/无效 + 哈希不匹配（需走显式白名单）、证书被吊销、企业策略禁止。**警告**：签名有效+哈希不匹配、签名缺失/无效+哈希匹配、证书过期。同一 Provider 60 秒内拒绝/继续 > 3 次 → 暂停并提示检查配置。
- **警告 UI 工程化（MVP 即做）**：失败原因/manifest 期望值/实际值/路径/签名状态具体呈现；默认焦点在“取消”；“仅本次继续”不持久化、无“永不再提示”；“信任此版本并更新 manifest”需二次确认；高风险继续要输入卡片类型名；任何“继续”写审计日志（时间、Provider、失败类型、用户、签名状态、哈希对比）。
- **边界**：启动前检查不是防本地提权边界（Host 自身完整性由系统/安装器负责），TOCTOU 只能缩小窗口不能消除；启动后仍做 pipe 客户端身份校验和 Job Object 约束。WDAC/AppLocker 为 V2/V3 企业加固，不在代码里硬编码。
- **后果**：新增细节文档 [provider-integrity.md](../details/host/provider-integrity.md)；07-security 增补 §4；02-provider/03-sdk 在 `StartProvider(manifest)` 路径接入；`trust_policy`/`trusted_hashes`/`require_signature`/`require_hash_match` 进 manifest。

## ADR-021 · MVP 起直接使用 AppContainer（宽松配置），不迁就普通进程（2026-12-20 第二轮评审）

- **背景**：Spike 1/2 证明 AppContainer + D3D11 共享纹理 + Python + Pillow 可行；若 MVP 先用普通进程、V1 再迁 AppContainer，SDK 启动接口、manifest、Python 分发、诊断工具都会分散改动，且“Provider 能访问系统 Python”会在 MVP 代码中扎根。
- **决策**：**MVP 起所有 Provider 进 AppContainer**（宽松 `allowed_dirs`/`writable_dirs` 配置），与 V1 同一启动代码路径（SDK `StartProvider(manifest)`：profile 创建 + ACL 自动化 + `CreateProcess` + Job Object）。MVP manifest 的 `allowed_dirs` 可列开发目录 + 系统 Python 目录（如 `<python-runtime-dir>`，实际值由安装/配置提供）；`writable_dirs` 列状态目录；V1 收紧到 `python-mini` + Provider 私有资产。新增 manifest 字段：`allowed_dirs`、`writable_dirs`、`trust_policy`、`trusted_hashes`、`require_signature`、`require_hash_match`。
- **配套**：MVP 同时上线启动前完整性检查（ADR-020，`dev` 策略 + 自签名证书 + 工程化警告 UI）；窗口强制（私有桌面等）不在 MVP，仍为架构契约，V1 由 Spike 4 验证通过后启用（per-Provider 私有桌面；审计用 EnumDesktopWindows，不用 WinEventHook，见 ADR-022）；Spike 3 已失败 → V1 走 `IDCompositionSurface` 拷贝；Spike 4 已通过 → V1 AppContainer 阻止 OpenDesktop + per-Provider 私有桌面主防线，Default DACL 冗余（未实际触发）。
- **后果**：取代 ADR-004 的“MVP 普通进程”部分；更新 00/02/03/07、manifest 格式与 [permissions-appcontainer.md](../details/host/permissions-appcontainer.md)；`.venv`/venv 之外 Python 目录都通过 ACL 显式授权，不能再假设 Provider 可直接访问全局 Python。


## ADR-022 · 窗口拦截最终形态：AppContainer 阻止 OpenDesktop + per-Provider 私有桌面 + DACL 冗余 + EnumDesktopWindows 审计（2026-12-20 第三轮评审）

- **背景**：Spike 4 实测 AppContainer Provider 在私有桌面可创建/显示窗口，但默认桌面不可见；`OpenDesktop("Default")` 被 OS 拒 err=5（比预期更强）；私有桌面需给 AppContainer SID 授 `DESKTOP_ALL_ACCESS`；WinEventHook 作为审计复杂且不可靠。
- **决策**：V1 窗口边界最终形态 = ① **AppContainer 阻止 `OpenDesktop("Default")`**（主防线，OS 强制）+ ② **per-Provider 私有桌面**（主防线，隔离；每 Provider 独立桌面，Host 持有 HDESK，SID 授 `DESKTOP_ALL_ACCESS`）+ ③ **Default 桌面 DACL Deny `DESKTOP_CREATEWINDOW`**（纵深防御/冗余，不为主防线；不人为削弱隔离去触发）+ ④ **`EnumDesktopWindows(hDesk, ...)` 审计**（启动后 10 秒、崩溃前、每 60 秒；只做事后异常发现）。**V1 不用 WinEventHook**（out-of-context 消息泵/限速/丢事件、复杂度高；未来需要实时审计再作补充源）。
- **后果**：更新 07-security §5、permissions-appcontainer、private-desktop 记录；MVP 不做私有桌面/DACL（仅架构契约）；V1 启用 per-Provider 私有桌面；DACL 设置失败记录告警，不静默。

