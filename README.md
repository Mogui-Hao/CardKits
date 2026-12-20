# CardKit

CardKit 是一个运行在 Windows 上的桌面卡片平台：**Host 是唯一的 UI 进程与位置权威，Provider 只产出内容帧、交互区域和行为请求**。

**框架文档入口：[docs/framework/00-overview.md](docs/framework/00-overview.md)**

> 设计来源：[桌面卡片库设计思路.md](桌面卡片库设计思路.md)（原始交接文档，已按 2026-12-20 答复修订）；问答与工作要求：[Q&A/问题答复 2026-12-20.md](<Q&A/问题答复 2026-12-20.md>)。

## 当前阶段

**阶段：MVP 准备（框架评审 + 前置 Spike）**。尚未有可运行实现。

路线图见 [docs/framework/00-overview.md](docs/framework/00-overview.md) §5 与 [design 文档 §16](桌面卡片库设计思路.md)。

- [x] 仓库初始化（`main` 首提交：README + 总览 + `.gitignore`）
- [ ] 框架文档评审（分支 `docs/framework-v1`）
- [ ] MVP 前置 Spike 1：AppContainer + D3D11 共享纹理 + DComp
- [ ] MVP 前置 Spike 2：AppContainer + Python 运行时
- [ ] MVP 实现：NormalWindowMode 下 Clock + Weather 两张卡片跑通闭环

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

## 贡献流程

所有改动遵守 **框架先行 → 细节文档 → 代码 → 验证 → Conventional Commits** 的流程，完整规则见 [CONTRIBUTING.md](CONTRIBUTING.md)（摘自 [Q&A 第二部分](<Q&A/问题答复 2026-12-20.md>)）。

每次开工前对照 [docs/framework/00-overview.md](docs/framework/00-overview.md) 确认模块、数据流与状态机约束；涉及框架变更必须先改框架文档并评审通过。
