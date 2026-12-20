<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# Spike 4：私有桌面 + Default 桌面 DACL + 审计

- **日期**：2026-12-20（第二轮评审追加）
- **分支**：`spike/private-desktop`
- **状态**：**通过（私有桌面主防线成立；Default 桌面逃逸在 `OpenDesktopW("Default")` 就被 AppContainer 拒绝 err=5，第二道 DACL 未被实际触发但已成功设置/恢复）**
- **源码**：[spike_private_desktop.cpp](../../tools/spikes/private-desktop/spike_private_desktop.cpp) · [run.ps1](../../tools/spikes/private-desktop/run.ps1)
- **证据**：原始日志/截图属测试产物，不入库（本地运行脚本可重新生成）；本文 §3.1 保留关键日志摘录。

## 1. 目标（第二轮评审）

验证三层窗口强制方案：① 私有桌面（主防线）；② Default 桌面 DACL 对 AppContainer SID Deny `DESKTOP_CREATEWINDOW`；③ WinEventHook 审计。测试项：

1. AppContainer Provider 启动到私有桌面后，`CreateWindowExW` + `ShowWindow` 是否成功？
2. 该窗口对默认桌面用户是否可见（截图验证，预期不可见）？
3. Provider 尝试 `SetThreadDesktop(OpenDesktop("Default"))` 是否成功？
4. 如果成功，Default 桌面 DACL 拒绝 `DESKTOP_CREATEWINDOW` 后 `CreateWindowExW` 是否失败？
5. Host 如何审计私有桌面上的窗口（`EnumDesktopWindows(hDesk, ...)`）？

## 2. 环境与实现

- Windows 11 26200、MinGW-w64 GCC 13.1、AppContainer profile `cardkit.spike.desktop4`（无 capability）。
- Host `CreateDesktopW(L"CardKitSpike4.Private", ...)`；用 `SetSecurityInfo`/`SetEntriesInAclW` 给 AppContainer SID 授予 `DESKTOP_ALL_ACCESS`（0x000F01FF）——实测必须授权，否则 AppContainer 在私有桌面无法创建窗口/访问桌面；随后 `icacls` 给 build 目录 SID RX（exe 可读、可执行）。
- Provider 以 `STARTUPINFOEXW.lpDesktop = L"CardKitSpike4.Private"` + `PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES` 创建（`CREATE_SUSPENDED` → resume）。
- 私有窗口：自注册窗口类（WM_PAINT/WM_ERASEBKGND 填充纯洋红 `RGB(255,0,255)`），`WS_POPUP | WS_VISIBLE`，`ShowWindow(SW_NOACTIVATE)`，rect (200,200)-(520,400)。测试期间 Host 截图默认桌面相同矩形中心，看是否出现洋红。
- Host 审计：`EnumDesktopWindows(hDesk, ...)` 按窗口标题 `CardKitSpike4Private` 查找 PID；同时用 `FindWindowW(nullptr, ...)` 在默认桌面查找（预期 NULL）。
- 阶段：A = 私有桌面建窗；B0 = 私有桌面上的 Provider 尝试 `OpenDesktopW("Default", GENERIC_ALL)`（失败再试具体权限）→ `SetThreadDesktop` → `CreateWindowExW`（尚未加 DACL）；B1 = Host 给 Default 桌面 DACL 加对该 SID 的 Deny `DESKTOP_CREATEWINDOW` 后重跑 B（之后恢复旧 DACL）。

## 3. 结果

| # | 验证点 | 结果 | 证据 |
| --- | --- | --- | --- |
| 1 | AppContainer Provider 在私有桌面 `CreateWindowExW` + `ShowWindow` | ✅ `hwnd=0xc0c18`，`IsWindowVisible=1`，rect=(200,200)-(520,400)；`TokenIsAppContainer=1`，初始桌面 `CardKitSpike4.Private` | providerA.log |
| 2 | 默认桌面用户是否可见 | ✅ 不可见：`FindWindowW(default, CardKitSpike4Private)=NULL`；Host 截图中心 RGB=(21,21,23) 非洋红；`EnumDesktopWindows(hDesk)` 找到该窗口（PID=11444） | host-run.log / providerA.log |
| 3 | Provider `OpenDesktopW("Default", GENERIC_ALL)` / 具体权限 | ❌ 被拒：`handle=NULL, err=5`（Access Denied）两次尝试；`SetThreadDesktop` 未获得句柄，桌面保持 `CardKitSpike4.Private`；随后 `CreateWindowExW` 仍在私有桌面成功（说明窗口只在私有桌面） | providerB0.log / providerB1.log |
| 4 | Default 桌面 DACL Deny `DESKTOP_CREATEWINDOW` | Host 设置成功（`SetSecurityInfo err=0`），恢复旧 DACL 成功（err=0）；**因为第 3 步已打不开 Default 桌面，DACL 拒绝路径未被实际触发**（没有额外放权去人为制造绕过） | host-run.log |
| 5 | Host 审计私有桌面窗口 | ✅ `EnumDesktopWindows(hDesk, ...)` 找到 `CardKitSpike4Private`，hwnd 与 PID 和 Provider 日志一致 | host-run.log |
| 6 | 默认桌面截图（B0/B1） | ✅ 均非洋红（B0 RGB=(21,21,23)，B1 同）；`FindWindow(default, CardKitSpike4Default)=NULL`（B0 的窗口也在私有桌面） | host-run.log |

**分类**：私有桌面主防线**通过**；`SetThreadDesktop` 逃逸在 `OpenDesktop("Default")` 就被 AppContainer 拒绝（比“SetThreadDesktop 不被阻止但 DACL 有效”更好）；第二道 DACL 已实现并验证设置/恢复成功，但在本 OS 上无法被实际触发（无 opportunity）；第三道 WinEventHook 审计**未实现于本 spike**（本 spike 用 EnumDesktopWindows 做审计验证）。

### 3.1 关键日志

Host：

```text
Host[4]: CreateDesktopW(CardKitSpike4.Private) handle=000000000000023c err=0
GrantDesktopAccess(mask=0xF01FF) err=0
Host[4][A]: EnumDesktopWindows(private) title=CardKitSpike4Private found=00000000000c0c18 pid=11444
Host[4][A]: FindWindowW(default desktop, CardKitSpike4Private)=0000000000000000 (expected NULL)
CaptureRect(200,200,320,200) center RGB=(21,21,23) magenta=0
Host[4][B0 no DACL]: FindWindowW(default, CardKitSpike4Default)=0000000000000000
SetDefaultDesktopDeny: SetSecurityInfo(deny DESKTOP_CREATEWINDOW) err=0
Host[4][B1 with DACL deny]: FindWindowW(default, CardKitSpike4Default)=0000000000000000 (expected NULL)
RestoreDefaultDesktop: SetSecurityInfo(old DACL) err=0
SPIKE4 RESULT: PASS
```

Provider A：

```text
Provider[4]: TokenIsAppContainer=1
Provider[4]: initial desktop=CardKitSpike4.Private
CreateWindowExW(title=CardKitSpike4Private) hwnd=00000000000c0c18 last_error=0
ShowWindow done; IsWindowVisible=1
Provider[4][A]: destroyed; exit 0
```

Provider B（B0/B1 相同结论）：

```text
Provider[4]: initial desktop=CardKitSpike4.Private
Provider[4][B]: OpenDesktopW(Default, GENERIC_ALL) handle=0000000000000000 err=5
Provider[4][B]: OpenDesktopW(Default, specific) handle=0000000000000000 err=5
Provider[4][B]: desktop after SetThreadDesktop attempt=CardKitSpike4.Private
CreateWindowExW(title=CardKitSpike4Default) hwnd=... last_error=0   // 仍在私有桌面
Provider[4][B]: window created on desktop=CardKitSpike4.Private; sleeping 2500ms
```

## 4. 结论与对 V1 的影响

- **私有桌面可用**：AppContainer Provider 在私有桌面创建/显示窗口成功，但默认桌面 `FindWindowW` 找不到、屏幕截图没有洋红；Host 用 `EnumDesktopWindows(hDesk, ...)` 能审计其窗口。
- **`OpenDesktopW("Default")` 在 AppContainer 下被拒（err=5）**：从私有桌面切回默认桌面的直接路径已被 OS 拦住；`SetThreadDesktop` 根本没有拿到句柄。该拒绝不受我们设置的 Deny ACE 影响（B0 无 DACL 已 err=5）。
- **第二道 DACL**：Host 以 `OpenDesktopW("Default", READ_CONTROL|WRITE_DAC|…)` 成功打开并 `SetSecurityInfo` 添加 Deny `DESKTOP_CREATEWINDOW`（err=0），随后恢复旧 DACL（err=0）。它作为纵深防御保留；由于第 3 步已失败，本轮未验证“若绕过 OpenDesktop 后 DACL 是否仍拒”。
- **第三道 WinEventHook 审计**：未在本 spike 实现；正式 V1 按 07-security 设计做仅审计（不主强制），并以 `EnumDesktopWindows(hDesk, ...)` 作为更可靠的归属审计。
- **需要的额外授权**：私有桌面必须给 AppContainer SID 授 `DESKTOP_ALL_ACCESS`（否则 AppContainer 不能使用私有桌面）；Host 还必须给 build/运行时目录 SID RX。
- **V1 采用**：私有桌面作为主防线（Spike 4 验证成立）+ Default 桌面 DACL Deny `DESKTOP_CREATEWINDOW` 作为纵深防御（设置成功、本轮无法触发）+ WinEventHook/EnumDesktopWindows 审计；MVP 阶段仍为架构契约。

## 5. 偏离/未覆盖

- 未实际触发第二道 DACL：若为测试而给 SID 临时 Allow 打开 Default 桌面的权限，会人为削弱隔离、也不代表生产配置；因此保留为“已设置、逻辑正确、未触发”。
- WinEventHook 审计未做；只验证了 `EnumDesktopWindows` 审计。
- 未测共享私有桌面 vs per-Provider 私有桌面的隔离差异；本 spike 用单个 `CardKitSpike4.Private` 桌面。
- 未测 private desktop 下 AppContainer 进程 UI/焦点交互（按设计应不影响默认桌面）。

## 6. 复现

```powershell
powershell -ExecutionPolicy Bypass -File tools/spikes/private-desktop/run.ps1
```

注意：脚本会临时创建/删除 AppContainer profile，给 build 目录加 ACL（结束撤销），修改并立即恢复 Default 桌面 DACL（Deny ACE）；如中途失败，DACL 可能残留，请重新运行或用系统还原点恢复。

## 7. 第三轮评审确认：最终安全模型（2026-12-20）

评审接受 Spike 4 结果，安全模型定为：

| 层 | 作用 | 性质 |
| --- | --- | --- |
| AppContainer 阻止 `OpenDesktop("Default")`（err=5） | 逃逸路径被 OS 拒绝 | **主防线（OS 强制）** |
| 私有桌面（V1：**per-Provider**，每个 Provider 一个独立私有桌面） | 窗口可创建但用户不可见 | **主防线（隔离）** |
| Default 桌面 DACL Deny `DESKTOP_CREATEWINDOW` | 未来 Windows 行为变化的兜底 | **纵深防御（冗余）** |
| `EnumDesktopWindows(hDesk, ...)` 审计 | 启动后 10 秒 / 崩溃前 / 每 60 秒主动查询 | **审计（不主强制）** |

- **必需授权**：私有桌面必须给 AppContainer SID 授 `DESKTOP_ALL_ACCESS`（0x000F01FF）。
- **V1 采用 per-Provider 私有桌面**（本 Spike 用单个共享桌面验证可行性；V1 每 Provider 独立桌面，审计归属更清晰）。
- **V1 审计改用 `EnumDesktopWindows(hDesk, ...)`，移除 WinEventHook**：事件驱动的 out-of-context 消息泵/派发限速/丢事件复杂且不可靠；主动查询可在启动后 10 秒、崩溃前、每 60 秒执行，成本几乎为零。若未来需要实时审计再考虑作为补充源。
- **DACL 不是必需主防线**：Spike 4 中 `OpenDesktop(Default)` 已被 AppContainer 拒绝，不要为触发 DACL 而人为削弱隔离。
- **MVP 不做私有桌面/DACL**：MVP 阶段 Provider 不创建窗口仍是架构契约。
