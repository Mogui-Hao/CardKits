<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# docs/details · 细节层

一功能一文件。写算法、公式、字段、边界条件、伪代码；不写框架层的角色/数据流总览（那在 `docs/framework/`）。

- `host/`：Host 各模块细节。**已写**：[compositor-dcomp.md](host/compositor-dcomp.md)、[permissions-appcontainer.md](host/permissions-appcontainer.md)、[provider-integrity.md](host/provider-integrity.md)、[ipc-iocp.md](host/ipc-iocp.md)、[scheduler.md](host/scheduler.md)、[manifest-store.md](host/manifest-store.md)、[start-provider.md](host/start-provider.md)、[layout-grid.md](host/layout-grid.md)、[integrity-check.md](host/integrity-check.md)、[layout-snapshot.md](host/layout-snapshot.md)；待补：input-hitmap、desktop-icons、scheduler-timers、provider-lifecycle、resize、storage…
- `sdk/`：**已写** [provider-channel.md](sdk-cpp/provider-channel.md)（C++ ProviderChannel + CPU Canvas）、[canvas-api.md](sdk/canvas-api.md)（Canvas 跨后端接口）、[python-cli.md](sdk/python-cli.md)（Python 绑定/事件循环/CLI 传参）；**已实现** Python Pillow Canvas + ProviderRuntime（`sdk-python/`，pybind11 native bridge）。待补 C ABI 导出清单与约定、canvas-d2d、pybind11-binding、frame-writer…
- `protocol/`：**已写** [frame-transport.md](protocol/frame-transport.md)（共享内存 slot/CONSUMING/pending/keyed mutex）、[messages.md](protocol/messages.md)（字段表 + 编解码构建/测试）；待补 versioning（版本矩阵）。
- `algorithms/`：frame-merge、fps-tiering、dpi-conversion、icon-collision…（待补）

**规则**：代码目录里的每个模块在本目录必须有对应文档才能提交；尚未实现的模块先在此登记占位，实现时补全并由 PR 评审。

- Python SDK 教程：[docs/tutorials/README.md](../../tutorials/README.md)；API：[docs/api/python-sdk.md](../../api/python-sdk.md)。
