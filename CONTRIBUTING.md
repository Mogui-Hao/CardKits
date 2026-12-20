# CardKit 贡献流程

> 本文摘自 [问题答复 2026-12-20.md](<Q&A/问题答复_2026-12-20-1.md>) 第二部分（项目工作要求），是该流程在仓库中的可执行版本；两者不一致时以问答文档为准并回改本文。

## A. 框架先行原则

**任何实现开始之前，先定整体流程框架。** 框架是骨架，具体功能是血肉，顺序不能反。

- `docs/framework/` 只写**框架**：模块划分、数据流、状态机、接口边界、时序；不写具体算法、字段清单、常量值。
- `docs/details/` 写**具体逻辑**：一个功能点一个文件（算法、公式、字段、边界条件、伪代码）。
- 代码目录（`host/`、`sdk-*/`）里的每个模块，**在 `docs/details/` 必须有对应文档**；没有对应文档的模块不允许提交。
- **框架评审通过后**才能进入具体功能实现。
- 开工前：对照框架文档确认本次改动属于哪个模块、遵循哪条数据流、是否违反状态机约束。
- 完成时：对照框架文档核对是否引入框架外耦合、破坏接口边界、需要更新框架文档。
- **框架变更流程**：任何影响框架结构的改动（新增模块、修改数据流、改变状态机、改接口签名）必须**先改框架文档，评审通过，再改代码**；不允许“代码先行、文档后补”。
- 文档变更影响：框架文档变更 → 触发细节文档评审；细节文档变更 → 只影响对应模块，不触发框架评审（除非改变接口边界）。

## B. 目录结构与文件职责

```text
cardkit/
├── README.md                          # 项目总览，指向框架文档
├── CONTRIBUTING.md                    # 本文
├── 桌面卡片库设计思路.md                # 原始设计（已按 Q&A 修订）
├── Q&A/                               # 问答/决策记录
├── docs/
│   ├── framework/                     # 【框架层】
│   │   ├── 00-overview.md             # 总览：目标、角色、架构图
│   │   ├── 01-host.md                 # Host 模块划分与内部数据流
│   │   ├── 02-provider.md             # Provider 生命周期与协议交互
│   │   ├── 03-sdk.md                  # SDK 分层与 ABI 边界
│   │   ├── 04-ipc-protocol.md         # 消息集合与时序图
│   │   ├── 05-frame-transport.md      # 帧传输模型与同步
│   │   ├── 06-layout.md               # 布局引擎与坐标系统
│   │   ├── 07-security.md             # 信任模型、沙箱、权限
│   │   ├── 08-lifecycle.md            # 状态机与调度
│   │   └── 09-decisions.md            # 关键决策记录（ADR 风格）
│   ├── details/                       # 【细节层】一个功能一文件
│   │   ├── host/                      # compositor-dcomp.md、ipc-iocp.md、input-hitmap.md、layout-grid.md、permissions-appcontainer.md、desktop-icons.md …
│   │   ├── sdk/                       # c-abi.md、canvas-d2d.md、canvas-pillow.md、pybind11-binding.md …
│   │   ├── protocol/                  # messages.md、versioning.md、backpressure.md …
│   │   └── algorithms/                # frame-merge.md、fps-tiering.md、dpi-conversion.md、icon-collision.md …
│   └── spikes/                        # technical spike records
│       ├── appcontainer-d3d11.md
│       └── appcontainer-python.md
├── proto/                             # 协议定义（代码）
├── host/                              # Host 代码
├── sdk-cpp/                           # C++ SDK 核心 / C ABI
├── sdk-python/                        # Python SDK（pybind11 + Pillow）
├── samples/                           # Clock / Weather 示例
├── tools/                             # cardkit-cli / cardkit-debug
└── .gitignore
```

- 细节文件名即主题；`docs/details/<module>/<feature>.md` 与源码模块一一对应。
- 框架层不写常量/字段清单；需要引用具体值时指向细节文档。

## C. 文档格式：Markdown + Mermaid + LaTeX

- 所有文档使用 Markdown（`.md`）。
- **图表**：架构图/模块图/数据流图/状态机/时序图优先用 **Mermaid**（GitHub 原生渲染）；ASCII 只能作补充。
- **公式**：凡是涉及数值计算、坐标换算、阈值推导、性能估算的地方，必须写 **LaTeX**（`$...$` 行内，`$$...$$` 块级），不允许只写“按比例换算”。变量含义在公式附近用文字说明。示例：

$$
\text{pixel\_size} = \text{dip\_size} \times \frac{\text{dpi}}{96}
$$

$$
T_{\text{compose}} = \frac{1}{\text{fps}},\qquad T_{\text{warn}} = 50\text{–}100\,\text{ms}
$$

## D. Git 管理与 GitHub 上传

### 分支模型

- `main`：稳定分支，只接受通过评审的合并。
- `feat/{module}-{short-desc}`：功能分支（如 `feat/host-ipc-iocp`）。
- `docs/{topic}`：纯文档分支（如 `docs/framework-v1`）。
- `fix/{issue}`：修复分支。
- spike 使用 `spike/{topic}`（如 `spike/appcontainer-d3d11`、`spike/appcontainer-python`）。

### 提交规范（Conventional Commits）

```text
feat(host): 实现 IOCP 命名管道服务端
docs(framework): 补充帧传输时序图
fix(sdk): 修正 dirty_rects 坐标换算
spike(appcontainer): 验证 D3D11 共享纹理跨进程
refactor(host): 拆分 compositor 模块
```

### 提交前检查清单（每次 commit 前自查）

- [ ] 本次改动对应的框架文档是否已更新？（若影响框架）
- [ ] 本次改动对应的 `docs/details/` 文档是否已写/更新？
- [ ] 涉及计算的地方是否有 LaTeX 公式？
- [ ] 涉及流程的地方是否有 Mermaid 图？
- [ ] 是否违反框架文档中的状态机约束 / 接口边界？
- [ ] 是否引入框架外的模块耦合？

### PR / 合并要求

- 每个 PR 描述引用对应的框架章节（如 `docs/framework/05-frame-transport.md` §2.2）。
- 涉及框架变更的 PR 必须先合文档 PR，再合代码 PR。
- PR 模板（`.github/PULL_REQUEST_TEMPLATE.md`）必须包含“框架对照”“细节文档对照”“测试/验证方式”三栏。

### GitHub 上传

- 仓库初始化 `git init`；**首次提交**包含 `README.md` + `docs/framework/00-overview.md` + `.gitignore`。
- `git remote add origin <github-url>`（远程地址由维护者提供；未提供前不推送、不编造地址）。
- 框架文档先合入/推 `main`，后续按分支模型开发。
- GitHub Actions 等 V1 再配；MVP 阶段用手动检查清单。

## E. 开工前与完成时的检查流程

**开工前（每次任务开始）**：

1. 读 `docs/framework/00-overview.md` 确认角色与边界。
2. 读本次任务涉及模块的框架文档（`docs/framework/` 对应章节）。
3. 读对应细节文档（`docs/details/` 对应文件），确认现有约定。
4. 确认本次改动是否影响框架——影响则先改框架文档，评审通过再动代码。
5. 列出本次任务清单，标注对应框架章节。

**完成时（每次任务结束）**：

1. 对照框架文档检查：是否引入框架外耦合、是否破坏接口边界、是否违反状态机。
2. 更新 `docs/details/` 对应文档（算法、公式、字段、边界条件）。
3. 若框架有变，更新 `docs/framework/` 并记录到 `09-decisions.md`（ADR：背景、决策、后果）。
4. 自查提交前检查清单（见 D 节）。
5. 按 Conventional Commits 提交，PR 描述引用框架章节。

### Spike 的文档要求

- Spike 分支独立；结果写入 `docs/spikes/<topic>.md`：环境、步骤、原始输出摘要、结论（通过/失败/部分通过）、对 MVP/V1 路线的影响、遗留问题。
- Spike 代码不直接进 `host/`/`sdk-*` 生产目录；有价值的原型在框架评审通过后按模块重构并补齐细节文档。
