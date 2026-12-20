# CardKit

CardKit 是一个运行在 Windows 上的桌面卡片平台：**Host 是唯一的 UI 进程与位置权威，Provider 只产出内容帧、交互区域和行为请求**。

**框架文档入口：[docs/framework/00-overview.md](docs/framework/00-overview.md)**

> 设计来源：[桌面卡片库设计思路.md](桌面卡片库设计思路.md)（原始交接文档，已按 2026-12-20 答复修订）；问答与工作要求：[Q&A/问题答复_2026-12-20-1.md](<Q&A/问题答复_2026-12-20-1.md>)。
> 补充：[第二轮评审回复（Q&A 2026-12-20-2）](<Q&A/问题答复_2026-12-20-2.md>)。

## 当前阶段

**阶段：MVP 实现准备**。框架 v1 已评审通过并合并 `main`；第二轮评审决策（ADR-020/021 等）已写入 `main`（`docs/framework-v2` 合并）；Spike 1/2 通过、Spike 3 失败（V1 走拷贝）、Spike 4 通过（私有桌面） ；Windows SDK 已确认可用；MVP 实现尚未开始。

路线图见 [docs/framework/00-overview.md](docs/framework/00-overview.md) §5 与 [design 文档 §16](桌面卡片库设计思路.md)。

- [x] 仓库初始化（`main` 首提交：README + 总览 + `.gitignore`）
- [x] 框架文档 v1 评审通过并合并 `main`（2026-12-20）
- [x] 第二轮评审决策落档（`docs/framework-v2`：MVP 起 AppContainer 宽松配置、启动前完整性检查、信任策略、私有桌面方案；详见 [Q&A-2](<Q&A/问题答复_2026-12-20-2.md>)）
- [x] MVP 前置 Spike 1：[AppContainer + D3D11 共享纹理 + DComp](docs/spikes/appcontainer-d3d11.md)（通过但需修正 DComp 呈现路径）
- [x] MVP 前置 Spike 2：[AppContainer + Python 运行时](docs/spikes/appcontainer-python.md)（Python/Pillow 通过；实测 AppContainer 不禁止创建窗口）
- [x] 追加 Spike 3：[DCompositionCreateSurfaceHandle 零拷贝路径](docs/spikes/dcomp-shared-surface.md)（失败：`CreateSurfaceFromHandle` 不返回 `IDCompositionSurface`；V1 走已验证拷贝路径）
- [x] 追加 Spike 4：[私有桌面 + DACL + 审计](docs/spikes/private-desktop.md)（私有桌面主防线通过；OpenDesktop(Default) 被 AppContainer 拒绝 err=5；DACL 已成功设置/恢复但未被实际触发；WinEventHook 未实现）
- [x] 确认 Windows SDK / MSVC 工具链（SDK 实际位于 `D:\Windows Kits\10`；`vcvars64.bat` 可用，MSVC `/c` 编译 spike 源成功；Host 正式构建走 MSVC + Windows SDK，MinGW 仅 Spike 脚本默认）
- [ ] MVP 实现：NormalWindowMode 下 Clock + Weather 两张卡片跑通闭环

**前置 Spike 结论速览**：

- **Spike 1**：AppContainer 内 D3D11 + Host 创建的共享纹理（NTHANDLE + keyed mutex）+ `DuplicateHandle` + `OpenSharedResource1` + keyed mutex 三帧同步通过；但 **DComp 不能直接 `SetContent(ID3D11Texture2D)`**（E_INVALIDARG），Host 必须拷贝到 `IDCompositionSurface`（BeginDraw/EndDraw）再 `SetContent`，故 V1 多一次 Host 侧 GPU 拷贝（非零拷贝）。
- **Spike 2**：最小 Python 3.13.12（212.9MB）+ Pillow 12.2 + 系统 `arial.ttf` 在 AppContainer 内可运行（运行时目录授 SID RX、输出目录授 Modify）；未授权文件读写与网络被拒；**但 AppContainer 不禁止 `CreateWindowExW`（创建的窗口可见，Host 确认），安全模型需以 Host 策略强制“无窗口契约”**。
- **Spike 3（追加，失败）**：测试 `DCompositionCreateSurfaceHandle` + `CreateSurfaceFromHandle` + `BeginDraw` 零拷贝路径；`CreateSurfaceFromHandle` 返回给 `SetContent` 的不透明包装，Host 与 AppContainer Provider 对其 QI `IDCompositionSurface` 均为 `E_NOINTERFACE`，无法 `BeginDraw` → 按第二轮决策树，V1 走 `IDCompositionSurface` 拷贝路径。
- **工具链现状**：VS 2026 的 MSVC 与 Windows SDK 均可用——SDK 在自定义根 `D:\Windows Kits\10`（默认目录探测不到；`vcvars64.bat` 可正确设置 INCLUDE/LIB），MSVC 对 Spike 1 源 `/c` 编译成功。Spike 脚本仍使用 MinGW-w64 GCC 13.1（双工具链烟雾测试）；正式 Host 构建用 MSVC C++20 + Windows SDK。

**第二轮评审要点（2026-12-20）**：

- **MVP 起即 AppContainer（宽松配置）**：不再走“普通进程 → AppContainer”迁移；SDK `StartProvider(manifest)` 统一处理 profile + `allowed_dirs`(RX)/`writable_dirs`(M) ACL + 启动 + Job Object；manifest 新增 `allowed_dirs`/`writable_dirs`/`trust_policy`/`trusted_hashes`/`require_signature`/`require_hash_match`。
- **启动前完整性检查（MVP 即做）**：文件/PE 头 → Authenticode 签名 → SHA-256 → 独占读句柄（TOCTOU 缓解）；自签名根 CA；`trust_policy`（`dev`/`warn`/`strict`）；警告 UI 默认取消、仅本次继续不持久化、无永不再提示、高风险需输入卡片类型名、继续写审计日志。
- **Spike 3/4 结果决定 V1 架构**：Spike 3 失败 → V1 使用已验证的 `IDCompositionSurface` 拷贝；Spike 4 → V1 私有桌面（通过）+ Default 桌面 DACL 拒绝（已设置，未实际触发）+ WinEventHook/EnumDesktopWindows 仅审计（WinEventHook 待实现）。
- **GitHub**：暂不推送，等 MVP 首个可跑版本出来后再推（本地 `main`/分支保持干净）。

## 目录结构

```text
cardkit/
├── README.md                  # 本文件：项目总览
├── CONTRIBUTING.md            # 贡献流程（框架先行、文档、Git 规范）
├── 桌面卡片库设计思路.md        # 原始设计交接文档（已按 Q&A 修订）
├── Q&A/                       # 问题答复与决策记录（只读参考）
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

## 如何运行示例

当前阶段尚无可运行示例。MVP 完成后，本节将给出从仓库构建 Host、安装 `clock-python` / `weather-python` manifest、以及运行 `cardkit-cli add ...` 的完整命令。

目前可运行的是两条前置 Spike（均为独立实验，不是 MVP 实现）：

```powershell
# Spike 1: AppContainer + D3D11 共享纹理 + DComp（MinGW 编译；需要交互桌面做屏幕截图验证）
powershell -ExecutionPolicy Bypass -File tools/spikes/appcontainer-d3d11/run.ps1

# Spike 2: AppContainer + Python（首次 -RebuildMini 复制约 213MB 最小运行时）
powershell -NoProfile -ExecutionPolicy Bypass -File tools/spikes/appcontainer-python/run.ps1 -RebuildMini
```

Spike 3：`tools/spikes/dcomp-shared-surface/` 与 `docs/spikes/dcomp-shared-surface.md`；Spike 4：`tools/spikes/private-desktop/` 与 `docs/spikes/private-desktop.md`（`run.ps1` 会临时改/恢复 Default 桌面 DACL）。

## 贡献流程

所有改动遵守 **框架先行 → 细节文档 → 代码 → 验证 → Conventional Commits** 的流程，完整规则见 [CONTRIBUTING.md](CONTRIBUTING.md)（摘自 [Q&A 第二部分](<Q&A/问题答复_2026-12-20-1.md>)）。

每次开工前对照 [docs/framework/00-overview.md](docs/framework/00-overview.md) 确认模块、数据流与状态机约束；涉及框架变更必须先改框架文档并评审通过。
