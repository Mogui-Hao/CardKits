# docs/details · 细节层

一功能一文件。写算法、公式、字段、边界条件、伪代码；不写框架层的角色/数据流总览（那在 `docs/framework/`）。

- `host/`：Host 各模块细节（compositor-dcomp、ipc-iocp、input-hitmap、layout-grid、permissions-appcontainer、desktop-icons、scheduler-timers、provider-lifecycle、resize、storage…）。
- `sdk/`：C ABI 导出清单与约定、canvas-pillow、canvas-d2d、pybind11-binding、frame-writer…
- `protocol/`：messages（字段表）、versioning（版本矩阵）、backpressure（帧槽/内存序/backpressure）。
- `algorithms/`：frame-merge、fps-tiering、dpi-conversion、icon-collision…

**规则**：代码目录里的每个模块在本目录必须有对应文档才能提交；尚未实现的模块先在此登记占位，实现时补全并由 PR 评审。
