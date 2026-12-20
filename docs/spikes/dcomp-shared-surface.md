<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# Spike 3：`DCompositionCreateSurfaceHandle` 共享 composition surface 零拷贝路径

- **日期**：2026-12-20（第二轮评审追加）
- **分支**：`spike/dcomp-shared-surface`
- **状态**：**失败（按指定 API 路径）**：`CreateSurfaceFromHandle` 返回的对象不实现 `IDCompositionSurface`，无法 `BeginDraw`；V1 按评审的失败分支走已验证的 `IDCompositionSurface` 拷贝路径。
- **源码**：[tools/spikes/dcomp-shared-surface/spike_dcomp_shared.cpp](../../tools/spikes/dcomp-shared-surface/spike_dcomp_shared.cpp)
- **证据**：原始日志属测试产物，不入库（本地运行脚本可重新生成）；本文 §3 保留关键日志摘录。

## 1. 目的（来自第二轮评审）

验证比拷贝更优的零拷贝路径：

1. Host `DCompositionCreateSurfaceHandle` + `DuplicateHandle` 到 AppContainer Provider；
2. Provider 无窗口 `DCompositionCreateDevice` + `CreateSurfaceFromHandle`；
3. `BeginDraw` 返回纹理直接渲染 + `EndDraw`；
4. Host `SetContent(surface)` + `Commit` 截图；
5. Provider `EndDraw` 后 Host 能否立即 `Commit`，有无竞争；
6. `BeginDraw` 返回的纹理能否读回。

## 2. 实际执行的步骤

单 exe（Host / `--provider`）与 Spike 1 相同的 AppContainer 启动方式（`capabilities` 空，profile `cardkit.spike.dcomp3`）：

1. Host `D3D11CreateDevice(BGRA_SUPPORT)` → `DCompositionCreateDevice(hostDxgi)` → 建窗口/target/root visual。
2. Host `DCompositionCreateSurfaceHandle(COMPOSITIONOBJECT_ALL_ACCESS, nullptr, &hSurf)` → **S_OK**。
3. Host 用 `DuplicateHandle` 把 `hSurf` 复制进 suspended AppContainer 子进程（remote=0x4）；ready/done 事件随 `bInheritHandles` 继承；通过 stdin 管道把三个句柄值发给 Provider；`ResumeThread`。
4. Provider：`TokenIsAppContainer=1`；D3D11 device（BGRA_SUPPORT）→ QI `IDXGIDevice` → `DCompositionCreateDevice(dxgiDev, IID_PPV_ARGS(&dcomp))` → **S_OK**（无窗口）。
5. Provider：`dcomp->CreateSurfaceFromHandle(remoteHandle, &surfUnk)` → **S_OK**；`surfUnk->QueryInterface(IID_IDCompositionSurface, ...)` → **0x80004002 E_NOINTERFACE**。
6. Host：`hostDcomp->CreateSurfaceFromHandle(hSurf, &hostSurfUnk)` → **S_OK**；`QueryInterface(IID_IDCompositionSurface)` → **0x80004002 E_NOINTERFACE**。
7. 无法取得 `IDCompositionSurface` → 无法调用 `BeginDraw`，测试在此停止；`readyEvent` 等待 25s 超时，Provider 退出码 8。

补充观察：Provider 中调用 `DCompositionCreateDevice(nullptr, ...)` 返回 S_OK（但本测试只创建/Release 了它，没有用它 `CreateSurfaceFromHandle`/渲染；实际路径使用了 Provider 自己的 `IDXGIDevice`，同样不需要窗口）。

## 3. 关键日志

Host（节选）：

```text
[ok] Host[3] D3D11CreateDevice hr=0x00000000
[ok] Host[3] DCompositionCreateSurfaceHandle(COMPOSITIONOBJECT_ALL_ACCESS) hr=0x00000000
Host[3]: shared composition surface handle=000000000000040c
Host[3]: DuplicateHandle(shared composition surface -> provider) ok=1 remote=0000000000000004 err=0
[ok] Host[3] IDCompositionDevice::CreateSurfaceFromHandle hr=0x00000000
[FAIL] Host[3] QI host IDCompositionSurface hr=0x80004002
Host[3]: wait readyEvent frame 0 FAILED ret=258
Host[3]: provider exit code=8
SPIKE3 RESULT: FAIL
```

Provider（节选）：

```text
Provider[3]: TokenIsAppContainer=1
Provider[3]: received surface handle=0x4 readyEvent=0x4AC doneEvent=0x4B0
[ok] Provider[3] D3D11CreateDevice(BGRA_SUPPORT) hr=0x00000000
Provider[3]: DCompositionCreateDevice(nullptr) hr=0x00000000
[ok] Provider[3] DCompositionCreateDevice(own IDXGIDevice, no window) hr=0x00000000
[ok] Provider[3] IDCompositionDevice::CreateSurfaceFromHandle hr=0x00000000
[FAIL] Provider[3] QI IDCompositionSurface hr=0x80004002
```

## 4. 失败原因（API 语义）

- `IDCompositionDevice::CreateSurfaceFromHandle(HANDLE, IUnknown**)` 返回的是给 **`IDCompositionVisual::SetContent`** 使用的**不透明包装对象**（Microsoft 的 *Composition swapchain code examples* 中也只把它作为 `IUnknown` 传给 `SetContent`），**并不支持 `QueryInterface(IDCompositionSurface)`，也没有 `BeginDraw`**。
- `DCompositionCreateSurfaceHandle` 创建的 composition surface 句柄用于绑定 **presentation surface / swap chain**（官方示例通过 `Presentation.h` 的 `CreatePresentationFactory` → `IPresentationManager::CreatePresentationSurface(handle, &surface)` → 申请 buffer → `SetBuffer` → `Present` 来渲染）；它不是可由 `IDCompositionSurface::BeginDraw` 直接绘制的表面。
- 因此第二轮评审给出的“`CreateSurfaceFromHandle` → `IDCompositionSurface::BeginDraw` → 直接渲染”的 API 组合在 Windows 11 26200 上不成立；不是权限/AppContainer 问题（Host 进程同样 QI 失败）。

## 5. 结论与路线决定

按第二轮评审的决策树：**Spike 3 失败 → V1 接受 `IDCompositionSurface` 拷贝路径（已验证可行，Spike 1），并写明已测零拷贝路径与失败原因**。

- V1 的呈现继续使用：Host 取帧后 `IDCompositionSurface::BeginDraw` → 拷入 update texture → `EndDraw` → `SetContent(surface)` → `Commit`（见 [compositor-dcomp.md](../../details/host/compositor-dcomp.md)）。
- 不将 `DCompositionCreateSurfaceHandle` 作为 V1 主路径；是否值得继续研究 `Presentation.h` 的 `IPresentationManager`（真正的 composition swapchain API，可能实现零拷贝但复杂且需要额外缓冲/呈现/同步）留作未决后续项，本轮不下结论。
- 更新：ADR-018、[05-frame-transport.md](../../framework/05-frame-transport.md)、00-overview / README 的 Spike 3 状态；V1 默认回到拷贝路径。

## 6. 复现

```powershell
# 从仓库根目录（MinGW 编译）
& $env:MINGW_GXX -std=c++20 -O1 -static -static-libgcc -static-libstdc++ -D_WIN32_WINNT=0x0A00 `
  tools/spikes/dcomp-shared-surface/spike_dcomp_shared.cpp -o tools/spikes/dcomp-shared-surface/build/spike_dcomp_shared.exe `
  -ld3d11 -ldxgi -ldcomp -ldwmapi -luserenv -ladvapi32 -luser32 -lgdi32 -lole32 -luuid
.\tools\spikes\dcomp-shared-surface\build\spike_dcomp_shared.exe
```

产物在 `tools/spikes/dcomp-shared-surface/build/`（已 gitignore）：`host-run.log`、`provider.log`。

## 7. 未验证的潜在后续

- `Presentation.h` / `CreatePresentationFactory` / `IPresentationManager` / `IPresentationSurface` 的 composition swapchain API 是否能在 AppContainer 中工作并实现真正的零拷贝（需要单独 spike，涉及 D3D 设备标志、shared displayable 纹理、buffer available 事件、present retire 同步）。
- 本轮仅测了评审明确提出的 `DCompositionCreateSurfaceHandle` + `CreateSurfaceFromHandle` + `BeginDraw` 路径。

## 8. 第三轮评审确认（2026-12-20）

- 评审接受本次失败结果并确认：`DCompositionCreateSurfaceHandle` 创建的是 **presentation surface**（给 `IDCompositionVisual::SetContent` 用），不是可由 `BeginDraw` 直接绘制的 `IDCompositionSurface`；两者同名但语义不同，`E_NOINTERFACE` 是正确诊断。
- **V1 不追 `Presentation.h` / `IPresentationManager`**：拷贝成本在 MVP/V1 卡片规模下不构成瓶颈（256×256×4=256KB，GPU `CopyResource` 约 0.1ms；10 卡片×60fps≈153MB/s，远低于现代 GPU 带宽）；IPresentationManager 的复杂度与多卡片合成不匹配。
- **`Presentation.h` 路径见 ADR-018 待评估项，V1 不追，等 V1 实测性能数据后再决定是否开 spike。**
- 文案约定：不使用“全程零拷贝”宣传；准确表述为“Provider→Host 零拷贝（共享纹理），Host→DComp 一次 GPU 拷贝”（MVP 为共享内存→DComp surface 拷贝，没有共享纹理零拷贝）。
