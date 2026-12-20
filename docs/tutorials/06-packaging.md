<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# 06 — 打包与分发（占位，V1）

**MVP 状态**：Python 卡片以源码目录 + manifest 的形式运行；CardKit 目前不提供卡片市场、安装器、自动更新、签名/发布流水线。

## 目前可用的分发形式
1. 把卡片源码目录（含 `main.py`）放在用户可读的路径；
2. 用 `tools/setup-samples.ps1` 的格式写 manifest，把源码目录加入 `allowed_dirs`（RX）；
3. 把 manifest 放到 `%LOCALAPPDATA%\CardKit\providers\` 并启动 `cardkit-host.exe`。

## V1 backlog
- 卡片的 zip 包 / wheel 式安装与卸载；
- manifest 版本/迁移与自动更新；
- 代码签名发布流水线（当前只有开发自签证书工具 `tools/sign-dev-provider.ps1`）；
- `cardkit-cli add/remove` 安装命令。

在 V1 前不要依赖未经审核的第三方卡片；AppContainer + 完整性检查只是 defense-in-depth。
