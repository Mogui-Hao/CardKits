<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# docs/spikes · 技术验证记录

MVP 前置 Spike（均已完成，2026-12-20；详见各自记录）：

- [appcontainer-d3d11.md](appcontainer-d3d11.md) — AppContainer + D3D11 共享纹理 + DComp：**通过（需修正 DComp 呈现路径）**。AppContainer 内共享纹理 + keyed mutex 可行；DComp 不能直接接受 `ID3D11Texture2D`，Host 须经 `IDCompositionSurface`（BeginDraw/EndDraw）拷贝呈现。
- [appcontainer-python.md](appcontainer-python.md) — AppContainer + Python 运行时：**Python/Pillow/系统字体通过**；**推翻“AppContainer 禁止创建窗口”的前提**（实测可创建可见窗口，Host 可确认）。

证据/日志/截图属测试产物，不入库（`artifacts/` 已 gitignore）；记录保留关键摘录，可用脚本复现。规则：记录环境、步骤、原始证据、结论（通过/失败/部分通过）、对路线的影响、遗留问题。

- [dcomp-shared-surface.md](dcomp-shared-surface.md) — **追加 Spike 3（失败）**：`DCompositionCreateSurfaceHandle` + `CreateSurfaceFromHandle` 不返回 `IDCompositionSurface`（QI E_NOINTERFACE），无法 `BeginDraw`；V1 按决策树走已验证的 `IDCompositionSurface` 拷贝路径。

- [private-desktop.md](private-desktop.md) — **追加 Spike 4（通过）**：AppContainer + 私有桌面窗口对默认桌面不可见，`EnumDesktopWindows` 可审计；`OpenDesktop("Default")` 被拒 err=5；Default DACL Deny `DESKTOP_CREATEWINDOW` 已成功设置/恢复但未实际触发；WinEventHook 审计未实现。
