<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# CardKit

CardKit 是一个运行在 Windows 上的桌面卡片平台：**Host 是唯一的 UI 进程与位置权威，Provider 只产出内容帧、交互区域和行为请求**。

**框架文档入口：[docs/framework/00-overview.md](docs/framework/00-overview.md)**

> 设计来源：《桌面卡片库设计思路》（已移至 CardKit-Notes，不入库）与 docs/framework、docs/details 中的决策记录；评审对话记录不入库。

## 当前阶段

**阶段：MVP 实现准备**。框架 v1 已评审通过并合并 `main`；第二轮评审决策（ADR-020/021 等）已写入 `main`（`docs/framework-v2` 合并）；Spike 1/2 通过、Spike 3 失败（V1 走拷贝）、Spike 4 通过（私有桌面）；第三轮评审确认最终 V1 窗口模型（ADR-022：AppContainer 阻止 OpenDesktop + per-Provider 私有桌面 + DACL 冗余 + EnumDesktopWindows 审计，不用 WinEventHook）；Windows SDK 已确认可用；**MVP 实现进行中**：步骤 1（proto + C++ 编解码）已合并 `main`；步骤 2（Host Named Pipe + IOCP）已合并 `main`；步骤 3（Host 单窗口 + DComp `IDCompositionSurface` 拷贝路径）已合并 `main`；步骤 4（共享内存帧传输）已合并 `main`；步骤 5（C++ SDK 骨架 + Scheduler 集成）已合并 `main`；步骤 6 已合并 `main`；步骤 7 已完成并合并 `main`；步骤 8 进行中：**manifest + 用户配置 + StartProvider（AppContainer/ACL/Job/SDDL）+ GridLayout + 真实 Python AppContainer 双卡 E2E + 完整性检查核心（PE/Authenticode/SHA-256/策略）已完成**；完整性检查已接入 StartProvider；MVP 级自签开发证书/签名工具、card_type 确认+审计日志 warning 核心、ADR-020 三项分层已完成；证书吊销/过期与完整对话框形态为 V1 backlog。

路线图见 [docs/framework/00-overview.md](docs/framework/00-overview.md) §5。

- [x] 仓库初始化（`main` 首提交：README + 总览 + `.gitignore`）
- [x] 框架文档 v1 评审通过并合并 `main`（2026-12-20）
- [x] 第二轮评审决策落档（`docs/framework-v2`：MVP 起 AppContainer 宽松配置、启动前完整性检查、信任策略、私有桌面方案；详见 [09-decisions.md](docs/framework/09-decisions.md) ADR-020/021）
- [x] MVP 前置 Spike 1：[AppContainer + D3D11 共享纹理 + DComp](docs/spikes/appcontainer-d3d11.md)（通过但需修正 DComp 呈现路径）
- [x] MVP 前置 Spike 2：[AppContainer + Python 运行时](docs/spikes/appcontainer-python.md)（Python/Pillow 通过；实测 AppContainer 不禁止创建窗口）
- [x] 追加 Spike 3：[DCompositionCreateSurfaceHandle 零拷贝路径](docs/spikes/dcomp-shared-surface.md)（失败：`CreateSurfaceFromHandle` 不返回 `IDCompositionSurface`；V1 走已验证拷贝路径）
- [x] 追加 Spike 4：[私有桌面 + DACL + 审计](docs/spikes/private-desktop.md)（主防线：AppContainer 拒绝 OpenDesktop(Default) err=5 + 私有桌面不可见；DACL 冗余已成功设置/恢复但未被实际触发；V1 审计用 EnumDesktopWindows，不用 WinEventHook）
- [x] 确认 Windows SDK / MSVC 工具链：Windows SDK 10.0.26100.0+ 与 MSVC C++20 通过 `vcvars64.bat` 环境可用（MSVC 编译 Spike 源验证成功）；**Host 生产构建 = MSVC + Windows SDK**，MinGW 仅用于 Spike 烟雾测试
- [x] MVP 步骤 1：`proto/cardkit.proto` + framed C++ 编解码 + 单测（合并 `main`）
- [x] MVP 步骤 2：Host Named Pipe + IOCP 握手/心跳骨架（已合并 `main`；第六轮评审 Bug 已修）
- [x] MVP 步骤 3：Host 单窗口 + DComp root visual + `IDCompositionSurface` 拷贝路径（已合并 `main`）
- [x] MVP 步骤 4：共享内存帧传输（已合并 `main`；第八轮评审修复已并入）
- [x] MVP 步骤 5：C++ SDK 骨架 + Scheduler 集成 + 端到端测试（已合并 `main`；第九轮评审修复已并入）
- [x] MVP 步骤 6：Python SDK：Canvas API 文档 + Pillow 后端 + pybind11 native（已合并 `main`；第十轮修复已并入）
- [ ] MVP 步骤 7：Python IPC 绑定 + ProviderRuntime + Clock/Weather 示例 + 双卡同屏 E2E（分支 `feat/sdk-python-ipc`，待评审；受控启动/完整性检查未接）
- [ ] MVP 步骤 7–9：Clock/Weather 示例（集成完整性检查）、生命周期收口、`LayoutSnapshot`
- [ ] MVP 完成：NormalWindowMode 下 Clock + Weather 两张卡片跑通闭环

**前置 Spike 结论速览**：

- **Spike 1**：AppContainer 内 D3D11 + Host 创建的共享纹理（NTHANDLE + keyed mutex）+ `DuplicateHandle` + `OpenSharedResource1` + keyed mutex 三帧同步通过；但 **DComp 不能直接 `SetContent(ID3D11Texture2D)`**（E_INVALIDARG），Host 必须拷贝到 `IDCompositionSurface`（BeginDraw/EndDraw）再 `SetContent`，故 V1 多一次 Host 侧 GPU 拷贝（非零拷贝）。
- **Spike 2**：最小 Python 3.13.12（212.9MB）+ Pillow 12.2 + 系统 `arial.ttf` 在 AppContainer 内可运行（运行时目录授 SID RX、输出目录授 Modify）；未授权文件读写与网络被拒；**但 AppContainer 不禁止 `CreateWindowExW`（创建的窗口可见，Host 确认），安全模型需以 Host 策略强制“无窗口契约”**。
- **Spike 3（追加，失败）**：测试 `DCompositionCreateSurfaceHandle` + `CreateSurfaceFromHandle` + `BeginDraw` 零拷贝路径；`CreateSurfaceFromHandle` 返回给 `SetContent` 的不透明包装，Host 与 AppContainer Provider 对其 QI `IDCompositionSurface` 均为 `E_NOINTERFACE`，无法 `BeginDraw` → 按第二轮决策树，V1 走 `IDCompositionSurface` 拷贝路径。
- **工具链**：**Host 生产构建 = MSVC C++20 + Windows SDK 10.0.26100.0 或更高**，通过 `vcvars64.bat` 环境（Windows SDK 根路径以本机安装/注册表 `KitsRoot10` 为准，不写死）。Spike 脚本仍可用 MinGW-w64（双工具链烟雾测试，不是 Host 构建路径）；MSVC 对 Spike 1 源 `/c` 编译验证通过。

**第二轮评审要点（2026-12-20）**：

- **MVP 起即 AppContainer（宽松配置）**：不再走“普通进程 → AppContainer”迁移；SDK `StartProvider(manifest)` 统一处理 profile + `allowed_dirs`(RX)/`writable_dirs`(M) ACL + 启动 + Job Object；manifest 新增 `allowed_dirs`/`writable_dirs`/`trust_policy`/`trusted_hashes`/`require_signature`/`require_hash_match`。
- **启动前完整性检查（MVP 即做）**：文件/PE 头 → Authenticode 签名 → SHA-256 → 独占读句柄（TOCTOU 缓解）；自签名根 CA；`trust_policy`（`dev`/`warn`/`strict`）；警告 UI 默认取消、仅本次继续不持久化、无永不再提示、高风险需输入卡片类型名、继续写审计日志。
- **Spike 3/4 结果决定 V1 架构**：Spike 3 失败 → V1 使用已验证的 `IDCompositionSurface` 拷贝（不追 `Presentation.h`）；Spike 4 → V1 最终窗口模型（ADR-022）：AppContainer 阻止 `OpenDesktop("Default")` + per-Provider 私有桌面（主防线）+ Default 桌面 DACL 冗余 + `EnumDesktopWindows(hDesk, ...)` 审计（启动后 10s/崩溃前/每 60s，不用 WinEventHook）。
- **GitHub**：暂不推送，等 MVP 首个可跑版本出来后再推（本地 `main`/分支保持干净）。

## 目录结构

```text
cardkit/
├── README.md                  # 本文件：项目总览
├── CONTRIBUTING.md            # 贡献流程（框架先行、文档、Git 规范）
├── 桌面卡片库设计思路.md        # 原始设计交接文档（已按评审修订）
├── docs/
│   ├── framework/             # 【框架层】模块、数据流、状态机、接口边界、时序
│   ├── details/               # 【细节层】算法、公式、字段、边界条件（一个功能一文件）
│   └── spikes/                # 技术验证记录
├── proto/                     # 协议定义（MVP 起）
├── host/                      # C++ Host（MVP 起）
├── sdk-cpp/                   # C++ SDK 核心 / C ABI
├── sdk-python/                # Python SDK（pybind11 + Pillow 后端）
├── samples/                   # 示例卡片（Clock / Weather）
└── tools/                     # cardkit-cli 等工具
```

目录职责与文件清单见 [CONTRIBUTING.md](CONTRIBUTING.md) 与 [docs/framework/00-overview.md](docs/framework/00-overview.md) §6。

## 快速开始（5 分钟看到两张卡片）

前置：Windows 11、Visual Studio 2026（MSVC C++20 + Windows SDK 10.0.26100+）、CMake ≥ 3.24、Python 3.13、PowerShell。需要交互式桌面（DComp 窗口）。

### 1) 建虚拟环境并装 Python 依赖
```powershell
python -m venv .venv
.\.venv\Scripts\Activate.ps1
python -m pip install pybind11 pillow
```

### 2) 配置并构建 host.exe + Python native 桥
```powershell
$pydir = (python -m pybind11 --cmakedir).Trim()
cmake -S . -B build -G "Visual Studio 18 2026" -A x64 -DBUILD_TESTING=ON -Dpybind11_DIR="$pydir" -DPython_EXECUTABLE="$PWD\.venv\Scripts\python.exe"
cmake --build build --config Release --target cardkit-host cardkit_python_native -- /m
```
构建产物：`build\host\Release\cardkit-host.exe` 与 `sdk-python\cardkit\_native.cp313-win_amd64.pyd`（native 输出到 package 内；路径随生成器/配置可能不同）。之后 `import cardkit` 通过 `pip install -e .\sdk-python` 即可使用，无需手拼 PYTHONPATH。

### 3) 准备 python-mini（Spike 2 产物，约 213MB，gitignore）
若 `tools\spikes\appcontainer-python\build\python-mini\python.exe` 已存在可跳过；否则：
```powershell
$env:CARDKIT_SPIKE_PYTHON_HOME = "<你的 Python 3.13 安装目录>"
# 如 g++ 不在 PATH：$env:MINGW_GXX = "<mingw g++.exe>"
powershell -NoProfile -ExecutionPolicy Bypass -File tools/spikes/appcontainer-python/run.ps1 -RebuildMini
```
详见 [docs/spikes/appcontainer-python.md](docs/spikes/appcontainer-python.md)。

### 4) 安装两个示例 manifest 到 %LOCALAPPDATA%\CardKit\providers\
```powershell
.\tools\setup-samples.ps1
```
脚本会按本仓库绝对路径写入 `clock.json` / `weather.json`（allowed_dirs 指向 python-mini、sdk-python、build/sdk-python、样例目录；writable 指向 `%LOCALAPPDATA%\CardKit\writable`）。可用 `-PythonMini <dir>` / `-BuildDir <dir>` 覆盖。

### 5) 启动
```powershell
.\build\host\Release\cardkit-host.exe
# 冒烟自动退出：
.\build\host\Release\cardkit-host.exe --duration 10
```
- 默认读取 `%LOCALAPPDATA%\CardKit\providers\` 与 `%LOCALAPPDATA%\CardKit\layout.json`；
- 可选参数：`--manifest-dir <dir>`、`--snapshot <layout.json>`、`--width <px>`、`--height <px>`、`--duration <seconds>`；
- 默认窗口 420×220：Clock 在 (20,20)，Weather 在 (220,20)；左键点 Weather 的 Refresh 按钮（温度 22↔24 切换）；
- 首次启动把两个实例的位置写入 layout.json；下次启动由 HostStartup 按快照恢复；关闭（Ctrl+C）时 Job 清理 Provider；
- 若完整性检查 Warn（例如替换 python.exe 导致签名/哈希变化），会在终端提示：普通警告输入 `y`；高风险须输入 card_type 才能继续，继续会写 `%LOCALAPPDATA%\CardKit\logs\integrity.log`。

### 6) 跑测试（可选）
```powershell
ctest --test-dir build -C Release --output-on-failure
```
CTest 自动注入 `PYTHONPATH=<repo>/sdk-python`（`pip install -e` 后也可直接 import）。AppContainer E2E 还需要环境里的 python-mini；单独运行 test exe 可能缺 `_native`。

### 前置 Spike（可选，独立实验；不是 MVP 实现）
- [Spike 1](docs/spikes/appcontainer-d3d11.md)、[Spike 2](docs/spikes/appcontainer-python.md)、[Spike 3](docs/spikes/dcomp-shared-surface.md)、[Spike 4](docs/spikes/private-desktop.md)。
- 复现参数：`-Compiler <path>` 或 `$env:MINGW_GXX`（MinGW g++）；`-PythonHome <dir>` 或 `$env:CARDKIT_SPIKE_PYTHON_HOME`；`-RebuildMini` 重新复制约 213MB 最小运行时；Spike 2 字体用 `%SystemRoot%\Fonts\arial.ttf`。
- Spike 4 的 run.ps1 会临时改/恢复 Default 桌面 DACL。

## 从 GitHub Release 下载与本地重新生成

Release 产物（由维护者上传到 GitHub Releases，标签 `v0.1.0`）：

- **`cardkit-host.exe`** — 独立 Host 可执行文件；下载后放到任意目录（建议与 `build\host\Release\` 等价位置），配合 `%LOCALAPPDATA%\CardKit\providers\` 的 manifest 与 python-mini 运行：
  ```powershell
  .\cardkit-host.exe --duration 10
  ```
  使用说明见本页「快速开始」；manifest 中的路径需要指向你本机的 python-mini / 样例 / SDK 目录（运行 `tools\setup-samples.ps1` 可按本仓库路径生成）。
- **`cardkits-0.1.0-cp313-cp313-win_amd64.whl`**（Python 包 `cardkits`，含 `cardkit` 包、编译好的 `_native*.pyd` 和 `_native.pyi` 类型存根）：
  ```powershell
  python -m pip install .\cardkits-0.1.0-cp313-cp313-win_amd64.whl
  python -c "import cardkit; print(cardkit.__version__)"
  ```
  wheel 的 `_native` 是 CPython 3.13 / Windows x64 二进制，需匹配 Python 版本；其他版本请按下面本地构建。

本地重新生成 release 产物（先完成「快速开始」第 1–2 步）：
```powershell
# 1) Host（CMake Release）
cmake --build build --config Release --target cardkit-host -- /m
# 2) 原生扩展先产出到 sdk-python/cardkit/_native*.pyd，再打 wheel
cmake --build build --config Release --target cardkit_python_native -- /m
python -m pip wheel --no-deps .\sdk-python -w dist
Copy-Item build\host\Release\cardkit-host.exe dist\cardkit-host.exe -Force
Get-ChildItem dist
```
（本仓库用 setuptools 的 `pyproject.toml`，wheel 不自动编译 C++；先 CMake build 再 wheel。完整 scikit-build-core/wheel 自动构建与 PyPI 发布为 V1 backlog。）

## 贡献流程

所有改动遵守 **框架先行 → 细节文档 → 代码 → 验证 → Conventional Commits** 的流程，完整规则见 [CONTRIBUTING.md](CONTRIBUTING.md)。

每次开工前对照 [docs/framework/00-overview.md](docs/framework/00-overview.md) 确认模块、数据流与状态机约束；涉及框架变更必须先改框架文档并评审通过。

## Python 开发环境

Python SDK 开发/测试请使用仓库根目录的 `.venv`（不入 Git）：

```powershell
python -m venv .venv
.\.venv\Scripts\Activate.ps1
python -m pip install pybind11 pillow
```

`.gitignore` 已覆盖 `.venv/`、`venv/`、`__pycache__/`、`*.pyc`、`*.pyo`、`*.egg-info/`、`.pytest_cache/`。请勿用系统 Python 全局装包，也不要提交虚拟环境。Python 构建/测试命令见 [docs/details/sdk/canvas-api.md](docs/details/sdk/canvas-api.md) §4。

## AppContainer E2E 的前置条件（恢复测试时重要）

- 需要先生成 Spike 2 的 `python-mini` 副本：`tools/spikes/appcontainer-python/build/python-mini/python.exe`（build artifact，gitignore，不入库；clean clone 先运行 `tools/spikes/appcontainer-python/run.ps1 -RebuildMini -PythonHome <python-home>`，或按 `docs/spikes/appcontainer-python.md` 复现）。
- AppContainer E2E 必须通过 CTest 运行以继承 `PYTHONPATH=<repo>/sdk-python`（`ctest --test-dir build -C Release -R cardkit_appcontainer_e2e_test`）；直接运行 test exe 时缺少该环境会在 AppContainer 中报 `_native` 不可用。
- 完整性检查的 `StartProviderFromManifest` 内部含检查：Warn 默认拒绝（需传 prompt 的 Checked 版本）；`python-mini/python.exe` 签名有效时 Allow。

**MVP 状态（步骤 9 完成）**：步骤 9 LayoutSnapshot 持久化 + HostStartup 重启 E2E 已合入 `main`；全量 ctest 15/15。详见 `docs/details/host/layout-snapshot.md`。

## Licensing

CardKit is **multi-licensed by path**: `host/` is Apache-2.0, `proto/`, SDKs (`sdk-cpp/`, `sdk-python/`), `samples/`, `tools/` are MIT, protocol specs (`04-ipc-protocol.md`, `05-frame-transport.md`, `docs/details/protocol/*.md`) are CC0-1.0, and other documentation (including this README/CONTRIBUTING) is CC-BY-4.0. See the root [LICENSE](LICENSE) for the authoritative path table, full-text files and the host-license trade-off rationale. Source files carry SPDX headers.

**Trademark:** The name **CardKit** (and its logos) is a trademark of the CardKit project. The permissive licenses above grant copyright/patent permissions only; they do not grant permission to use the CardKit name to imply endorsement or to name a modified fork. Compatible independent implementations are welcome under CC0 protocol specs, but must not claim official CardKit status.
