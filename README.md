# CardKit

CardKit 是一个运行在 Windows 上的桌面卡片平台：**Host 是唯一的 UI 进程与位置权威，Provider 只产出内容帧、交互区域和行为请求**。

**框架文档入口：[docs/framework/00-overview.md](docs/framework/00-overview.md)**

> 设计来源：[桌面卡片库设计思路.md](桌面卡片库设计思路.md)（原始交接文档，已按 2026-12-20 答复修订）；问答与工作要求：[Q&A/问题答复_2026-12-20-1.md](<Q&A/问题答复_2026-12-20-1.md>)。

## 当前阶段

**阶段：框架评审 + MVP 实现准备**。框架文档与两条 MVP 前置 Spike 已完成（2026-12-20），等待评审；尚无 MVP 可运行实现。

路线图见 [docs/framework/00-overview.md](docs/framework/00-overview.md) §5 与 [design 文档 §16](桌面卡片库设计思路.md)。

- [x] 仓库初始化（`main` 首提交：README + 总览 + `.gitignore`）
- [ ] 框架文档评审（分支 `docs/framework-v1`，待评审）
- [x] MVP 前置 Spike 1：[AppContainer + D3D11 共享纹理 + DComp](docs/spikes/appcontainer-d3d11.md)（通过但需修正 DComp 呈现路径）
- [x] MVP 前置 Spike 2：[AppContainer + Python 运行时](docs/spikes/appcontainer-python.md)（Python/Pillow 通过；实测 AppContainer 不禁止创建窗口）
- [ ] MVP 实现：NormalWindowMode 下 Clock + Weather 两张卡片跑通闭环

**前置 Spike 结论速览**：

- **Spike 1**：AppContainer 内 D3D11 + Host 创建的共享纹理（NTHANDLE + keyed mutex）+ `DuplicateHandle` + `OpenSharedResource1` + keyed mutex 三帧同步通过；但 **DComp 不能直接 `SetContent(ID3D11Texture2D)`**（E_INVALIDARG），Host 必须拷贝到 `IDCompositionSurface`（BeginDraw/EndDraw）再 `SetContent`，故 V1 多一次 Host 侧 GPU 拷贝（非零拷贝）。
- **Spike 2**：最小 Python 3.13.12（212.9MB）+ Pillow 12.2 + 系统 `arial.ttf` 在 AppContainer 内可运行（运行时目录授 SID RX、输出目录授 Modify）；未授权文件读写与网络被拒；**但 AppContainer 不禁止 `CreateWindowExW`（创建的窗口可见，Host 确认），安全模型需以 Host 策略强制“无窗口契约”**。
- **工具链现状**：本机 VS 2026 的 MSVC 工具集存在，但缺 Windows SDK（dcomp.h/d3d11.h 等）；两条 Spike 暂用 MinGW-w64 GCC 13.1 编译。正式 Host 构建（C++20 / MSVC）前需补齐 Windows SDK 或明确过渡工具链。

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

## 贡献流程

所有改动遵守 **框架先行 → 细节文档 → 代码 → 验证 → Conventional Commits** 的流程，完整规则见 [CONTRIBUTING.md](CONTRIBUTING.md)（摘自 [Q&A 第二部分](<Q&A/问题答复_2026-12-20-1.md>)）。

每次开工前对照 [docs/framework/00-overview.md](docs/framework/00-overview.md) 确认模块、数据流与状态机约束；涉及框架变更必须先改框架文档并评审通过。
