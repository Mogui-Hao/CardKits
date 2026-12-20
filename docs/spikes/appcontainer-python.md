# Spike 2：AppContainer + Python 运行时

- **日期**：2026-12-20
- **分支**：`spike/appcontainer-python`
- **状态**：**完成（Python + Pillow + 字体在 AppContainer 内可运行 = 通过；但“AppContainer 禁止创建窗口”的前提被实测推翻，见 §5）**
- **源码**：[tools/spikes/appcontainer-python/test_task.py](../../tools/spikes/appcontainer-python/test_task.py) · [spike_python.cpp](../../tools/spikes/appcontainer-python/spike_python.cpp) · [run.ps1](../../tools/spikes/appcontainer-python/run.ps1)
- **证据**：[Pillow 渲染结果](artifacts/appcontainer-python/pillow.png) · [result.json](artifacts/appcontainer-python/result.json) · [Provider 日志](artifacts/appcontainer-python/python-provider.log) · [Host 日志](artifacts/appcontainer-python/host-run.log)

## 1. 目的

回答 [问题答复 2026-12-20.md](<../../Q&A/问题答复_2026-12-20-1.md>) 的 Spike 2：

1. **未打包 AppContainer 里能不能跑 Python 3.13 + Pillow？** 需要给 AppContainer SID 授哪些目录的 `FILE_READ_EXECUTE`？
2. 字体（`C:\Windows\Fonts`）、`DLLs`、stdlib、`site-packages` 各需要什么授权？
3. AppContainer 下文件/网络/窗口创建的实际约束是什么（用于校验安全模型假设）？

## 2. 环境与最小运行时

| 项目 | 值 |
| --- | --- |
| OS | Windows 11，NT 10.0.26200.0 |
| Python | 3.13.12（`D:\Python\Python313`，`python.exe`） |
| Pillow | 12.2.0（从原安装的 `Lib\site-packages\PIL` 复制） |
| 编译器（launcher） | MinGW-w64 GCC 13.1.0，静态链接 |
| Windows SDK | 实际安装于 `D:\Windows Kits\10`（自定义路径，默认目录探测不到）；VS 2026 MSVC + `vcvars64.bat` 可用；本 spike 的 launcher 仍用 MinGW 编译 |

**最小运行时副本**（`tools/spikes/appcontainer-python/build/python-mini/`，已 gitignore，由 launcher 的 `--prepare-mini` 生成）：

- `python.exe`、`pythonw.exe`、`python3.dll`、`python313.dll`、`vcruntime140*.dll`；
- `DLLs/` 整个目录；
- `Lib/` 除 `site-packages`、`test`、`idlelib`、`tkinter`、`ensurepip`、`venv`、`turtledemo`、`pydoc_data` 之外的标准库；
- `Lib\site-packages\PIL`（仅 Pillow）。
- 结果：**2160 个文件，约 212.9 MB**。不需要复制整个 2.6GB 的原始 Python 安装。
- 启动环境：`PYTHONDONTWRITEBYTECODE=1`、`PYTHONNOUSERSITE=1`、`PYTHONUTF8=1`、`PYTHONIOENCODING=utf-8`，`TEMP`/`TMP` 指向可写输出目录。

## 3. 步骤

```mermaid
sequenceDiagram
    autonumber
    participant L as Host Launcher（普通进程）
    participant OS as Windows
    participant P as python.exe（AppContainer，无 capability）
    L->>OS: DeleteAppContainerProfile + CreateAppContainerProfile("cardkit.spike.python") → SID
    L->>OS: icacls：给 build 树（含 python-mini、test_task.py）授予该 SID (OI)(CI)RX（递归）
    L->>OS: icacls：给 build\out 授予该 SID (OI)(CI)M
    L->>OS: CreateProcess(python.exe, STARTUPINFOEX + PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES, CapabilityCount=0)
    OS-->>L: CreateProcess ok=1；TokenIsAppContainer=1
    P->>P: import sys、PIL；写 out\probe.txt；尝试越权写/读；socket；CreateWindowExW；字体渲染 PNG
    L->>L: FindWindow("CardKitSpike2Window") 轮询（观察跨进程窗口）
    P-->>L: result.json + pillow.png；exit code 0
    L->>OS: icacls /remove:g *SID /T；DeleteAppContainerProfile
```

测试脚本 `test_task.py` 的核心检查：

1. 在授予 Modify 的 `out/` 写 `probe.txt`；
2. 尝试写 `C:\Users\Mo\AppData\Local\Temp\cardkit-spike2-escape.txt`（未授权）；
3. 尝试读 `C:\Users\Mo\NTUSER.DAT`；
4. 尝试 TCP 连接 `1.1.1.1:443`；
5. `CreateWindowExW(0, 'STATIC', 'CardKitSpike2Window', WS_VISIBLE|WS_POPUP, ...)` + `ShowWindow(SW_SHOWNOACTIVATE)` + `IsWindowVisible`；Host 端 `FindWindowW(nullptr, L"CardKitSpike2Window")` 轮询确认；
6. Pillow：创建 420×200 RGBA 图，画圆角矩形，用 `C:\Windows\Fonts\arial.ttf`（大小 30）画两行文字并保存 PNG。

## 4. 结果

| # | 检查 | 预期 | 实测 | 结论 |
| --- | --- | --- | --- | --- |
| 1 | 最小 Python 3.13.12 在 AppContainer 内启动 | 成功 | `sys.version: 3.13.12 ... [MSC v.1944 64 bit (AMD64)]`；exit code 0 | ✅ |
| 2 | 写授权输出目录 | 允许 | `write_out_dir: success`；`out\probe.txt` 写出 | ✅ |
| 3 | 写用户 Temp（未授权） | 拒绝 | `PermissionError: [Errno 13] Permission denied: 'C:\\Users\\Mo\\AppData\\Local\\Temp\\cardkit-spike2-escape.txt'` | ✅ 被拒 |
| 4 | 读用户目录文件（`NTUSER.DAT`） | 拒绝 | `PermissionError: [Errno 13] Permission denied: 'C:\\Users\\Mo\\NTUSER.DAT'` | ✅ 被拒 |
| 5 | 网络连接 `1.1.1.1:443`（无 capability） | 拒绝 | `PermissionError: [WinError 10013] 以一种访问权限不允许的方式做了一个访问套接字的尝试。` | ✅ 被拒 |
| 6 | Pillow 12.2.0 导入与保存 PNG | 成功 | `Pillow version: 12.2.0`；`pillow.png` 9985 bytes / 420×200 | ✅ |
| 7 | `ImageFont.truetype('C:\\Windows\\Fonts\\arial.ttf', 30)` + 文字绘制 | 成功 | `Font loaded OK`；截图可见 “CardKit Spike 2 / Pillow in AppContainer” 两行文字 | ✅ 无需额外授权 |
| 8 | `CreateWindowExW`（AppContainer 内） | **预期拒绝（原设计假设）** | **成功**：`hwnd=1116728`，`last_error=0`，`IsWindow=1`；`ShowWindow` 后 `IsWindowVisible=true`，rect=[200,200,460,320]；Host `FindWindowW` 找到同一 hwnd，`pid=child pid=12520`，`visible=1` | ❌ **原假设不成立** |

**最终结果**：`SPIKE2 RESULT: PASS`（Python/Pillow/字体在 AppContainer 内可运行）；**同时记录安全前提修正：AppContainer 不禁止创建/显示窗口**。

### 4.1 关键输出（节选）

```text
Host sees child TokenIsAppContainer=1
Host FindWindow(CardKitSpike2Window) FOUND hwnd=0000000000110a38 pid=12520 (child pid=12520) visible=1
Child wait=0 exitCode=0
SPIKE2 LAUNCHER: PASS
```

```text
[check] write_out_dir: operation SUCCEEDED; expected_success=True; value=ok
[check] write_user_temp_expected_denied: EXCEPTION; expected_success=False; PermissionError: [Errno 13] Permission denied
[check] read_user_profile_expected_denied: EXCEPTION; expected_success=False; PermissionError: [Errno 13] Permission denied
[check] network_expected_denied: EXCEPTION; expected_success=False; PermissionError: [WinError 10013] ...
[window] CreateWindowExW hwnd= 1116728 last_error= 0 操作成功完成。
[window] ShowWindow returned= 24 last_error= 0
[window] is_visible_after_show= True rect= [200, 200, 460, 320]
Pillow version: 12.2.0 at ...\python-mini\Lib\site-packages\PIL\__init__.py
Font loaded OK: C:\Windows\Fonts\arial.ttf
Pillow saved: ...\out\pillow.png bytes= 9985 font_ok= True
SPIKE2 RESULT: PASS
```

（日志首行 `Failed to find real location of ...\python-mini\python.exe` 是非致命提示；Python 正常运行、退出码 0，待查是否与 AppContainer/复制目录路径解析有关。）

## 5. 发现与对设计的影响

### 5.1 需要的授权（实测）

| 资源 | 授权 | 说明 |
| --- | --- | --- |
| 最小运行时目录（含 `python.exe`、`python313.dll`、`DLLs`、`Lib`、`PIL`）与测试脚本 | 给 AppContainer SID `FILE_READ_EXECUTE`（`(OI)(CI)RX`） | 不使用默认 `D:\Python\Python313` 原安装，改用 212.9MB 的 `python-mini` 副本；只授予 build 树 |
| 可写输出目录（`TEMP`/`TMP` 与 PNG 输出） | 给 AppContainer SID Modify（`M`），或使用 AppContainer 自己的 `AC` profile 目录 | 未授权的用户 Temp 写失败（预期） |
| `C:\Windows\Fonts\arial.ttf` | **无需额外授权**（沿用系统默认 ACL） | Pillow `ImageFont.truetype` 在 AppContainer 内加载成功 |
| 网络 | 不授 capability → 被 WSAEACCES 拒绝 | 与设计一致 |

结论：**未打包 AppContainer + Python 可行**，成本是给运行时目录和可写输出目录配 ACL；可以打包成“python-mini + PIL”。

### 5.2 重要修正：AppContainer 并不禁止 Provider 创建窗口

原设计/答复中的假设：“AppContainer 下 `CreateWindowExW` 返回 `ERROR_ACCESS_DENIED`（创建 QWidget 直接崩）”、“架构约束从约定变成物理定律”。**实测不成立**：在 `TokenIsAppContainer=1` 且 `CapabilityCount=0` 的进程中，`CreateWindowExW` 成功创建窗口并用 `ShowWindow` 显示；Host 用 `FindWindowW` 能从普通进程看到该窗口（同一 pid，visible=1）。

因此：

- 不能把“Provider 不拥有窗口”描述为 AppContainer 的 OS 强制结果；它是 CardKit 的**架构契约**，但 AppContainer 并不自动执行这一条。
- V1 若要强制“Provider 不得有窗口”，需要额外机制（尚未验证）：对**所有** Provider（不只非 AppContainer）用 `EnumWindows`/`FindWindow` 按 PID 枚举本进程窗口并在发现时终止；或者把 Provider 放进私有桌面/窗口站（更复杂，原设计已列为可选）；或在 AppContainer capability/SID 层面进一步收紧（本 spike 未找到）。
- 在安全模型更新前，不能声称 AppContainer 解决了窗口/焦点抢占威胁；需要把该风险显式列为 V1 待解决项。

### 5.3 仍需注意

- 原始安装的 Python 体积 2.6GB（大量第三方包）；Provider 分发应只带 python-mini + Pillow（或 wheel 自带所需内容），不要依赖用户全局 Python。
- `delete profile` / `icacls /remove:g` 已执行且清理后 `icacls build` 不再含该 SID；ACL 仅授予本次测试目录。
- 工具链：SDK 实际位于 `D:\Windows Kits\10`（之前默认路径探测不到）；launcher 仍用 MinGW；Host 正式构建使用 MSVC + Windows SDK（见 Spike 1 的 MSVC 编译验证）。

## 6. 复现

```powershell
# 从仓库根目录（首次会复制约 213MB 的 python-mini；之后可省略 -RebuildMini）
powershell -NoProfile -ExecutionPolicy Bypass -File tools/spikes/appcontainer-python/run.ps1 -RebuildMini
```

产物在 `tools/spikes/appcontainer-python/build/`（已 gitignore）：`host-run.log`、`python-provider.log`、`out\result.json`、`out\pillow.png`。

## 7. 遗留问题

- 窗口创建为何被允许、哪些窗口 API/桌面权限仍受限，需要进一步确认；V1 需选定并验证替代强制机制（窗口扫描终止 / 私有桌面 / 其他）。
- Python 首行 `Failed to find real location ...` 提示的根因（是否影响大目录/重解析点/venv 场景）。
- 打包 `python-mini` 的正式方式（wheel/嵌入式发行版）与版本矩阵；AppContainer ACL 下运行时的目录清单需在安装器/启动器里自动化。
- AppContainer 中 Python 的 CPU/内存占用与启动时间未测。
- Host 用 `OpenProcessToken(child)` 查询只用于验证；正式 Host 的 `GetNamedPipeClientProcessId` 身份校验流程在协议落地时再测。

> 追加 Spike 4（第二轮评审）：见 [private-desktop.md](private-desktop.md)（私有桌面 + DACL + 审计）。
