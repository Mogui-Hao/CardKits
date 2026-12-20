<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# Host Compositor 细节：DComp 视觉树与 `IDCompositionSurface` 呈现

> 细节层，对应 [docs/framework/01-host.md](../../framework/01-host.md) §2 与 [05-frame-transport.md](../../framework/05-frame-transport.md) §3。实测依据：[Spike 1](../../spikes/appcontainer-d3d11.md)。

## 1. 对象与不变量

- **HostWindow**：每显示器一个，覆盖全屏；样式 `WS_POPUP | WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE`。MVP 仅主显示器一个。
- **D3D11 设备**：`D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, ...)`；QI `IDXGIDevice` 传给 `DCompositionCreateDevice`。
- **DComp 设备**：`DCompositionCreateDevice(dxgiDevice, IID_PPV_ARGS(&dcomp))`；`CreateTargetForHwnd(hwnd, TRUE, &target)`；`CreateVisual(&root)` + `target->SetRoot(root)`；每卡片一个 `IDCompositionVisual` 用 `root->AddVisual(card, FALSE, nullptr)` 加入；`Commit()` 提交视觉树。
- **卡片内容**：必须是 DComp 接受的类型（`IDCompositionSurface` / `IDXGISwapChain1` / `CreateSurfaceFromHandle`/`CreateSurfaceFromHwnd` 包装）；**不能是 `ID3D11Texture2D`**（Spike 1：带/不带 keyed mutex 均 `0x80070057 E_INVALIDARG`）。
- **线程**：只有 UI 线程操作 DComp/HWND；Provider 帧的获取（FrameTransport）与 `FrameAck` 也只在 UI 合成周期内进行。

## 2. 初始化（MVP）

```cpp
// 1) D3D11 device + DXGI device
D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                &d3dDevice, nullptr, &d3dContext);
IDXGIDevice* dxgiDevice = nullptr;
d3dDevice->QueryInterface(IID_PPV_ARGS(&dxgiDevice));
// 2) DComp device / target / visuals
DCompositionCreateDevice(dxgiDevice, IID_PPV_ARGS(&dcomp));
dcomp->CreateTargetForHwnd(hwnd, TRUE, &target);
dcomp->CreateVisual(&root); target->SetRoot(root);
dcomp->CreateVisual(&card); root->AddVisual(card, FALSE, nullptr);
// 3) 每张卡片一个 DComp 拥有的 surface（尺寸 = pixel_size；premultiplied）
dcomp->CreateSurface(width, height, DXGI_FORMAT_B8G8R8A8_UNORM,
                     DXGI_ALPHA_MODE_PREMULTIPLIED, &cardSurface);
card->SetContent(cardSurface);
card->SetOffsetX(pixelRect.left); card->SetOffsetY(pixelRect.top);
dcomp->Commit();
```

- `width/height` 取 Host 下发的 `pixel_size`（物理像素）；`Layout Engine` 给出 `pixelRect`（见 06）。外层圆角/阴影/整体透明度等 Host 属性后续启用时再设；MVP 的最小实现至少设置 offset（及可选的 clip）。
- `D3D11_CREATE_DEVICE_BGRA_SUPPORT` 是 D2D/DComp 互操作推荐标志；Spike 1 未加该标志也跑通，但正式实现统一加上。

## 3. 一帧的完整时序（`BeginDraw`/`EndDraw` 拷贝路径）

```mermaid
sequenceDiagram
    autonumber
    participant FT as FrameTransport（UI 线程）
    participant C as Compositor
    participant S as IDCompositionSurface
    participant D as DComp/DWM
    FT->>C: 交付最新 READY(seq)（slot 已置 CONSUMING）
    C->>S: BeginDraw(updateRect, IID_IDXGISurface, &updateObject, &offset)
    S-->>C: IDXGISurface + updateOffset
    C->>C: QI → ID3D11Texture2D；将像素写到 [offset.x, offset.y]
    C->>C: 等待拷贝完成（D3D11 query/Flush）
    C->>S: EndDraw()
    C->>D: visual.SetContent(surface) + dcomp.Commit()
    C->>FT: slot → FREE；FrameAck(instance_id, seq)
```

### 3.1 步骤细节（Spike 1 实测通过的调用顺序）

1. **BeginDraw**：`POINT off{}; IDXGISurface* upd = nullptr; hr = surface->BeginDraw(nullptr, IID_IDXGISurface, (void**)&upd, &off);`。`nullptr` 表示整张 surface 更新；若只需更新脏区可传 `RECT`。**返回的 `off` 不保证是 (0,0)**（Spike 1 中观察到 (1,1)），写入时必须使用该偏移。
2. **取得更新纹理**：`upd->QueryInterface(IID_PPV_ARGS(&updTex))`。`updTex` 属于创建 DComp 设备时传入的 DXGI/D3D 设备（Host 的 `d3dDevice`）。
3. **写入像素**：
   - **MVP（共享内存 BGRA）**：把 slot 的 premultiplied BGRA 写入 `updTex` 的 `[off.x, off.y]` 区域——可用 `ID3D11DeviceContext::UpdateSubresource`（整帧，`srcRowPitch = width*4`）或先做上传纹理再 `CopySubresourceRegion`（脏矩形）。必须在 `EndDraw()` 前完成 CPU→GPU 写入。
   - **V1（keyed-mutex 共享纹理）**：Host `AcquireSync(1, timeout)` 后，`CopySubresourceRegion(updTex, 0, off.x, off.y, 0, sharedTexture, 0, nullptr)`（整帧）或按脏区 copy；等 GPU 拷贝完成后 `ReleaseSync(0)`。
4. **等待拷贝**：用 `ID3D11Query(D3D11_QUERY_EVENT)` + `End/GetData` 自旋或 `Flush` 后确保拷贝完成。Spike 1 在 `EndDraw` 前等待 query 完成。
5. **EndDraw**：`surface->EndDraw()`；随后 `dcomp->Commit()`（同一次提交也会提交 `SetContent`/offset 等视觉树变化）。`DwmFlush()` 可用于测试/截图同步，生产不要求每帧调用。
6. **归还帧**：`slot.state = FREE`，发 `FrameAck(instance_id, seq)`（见 [frame-transport.md](../protocol/frame-transport.md)）。

### 3.2 `SetContent` 的时机

- 在 surface 创建后即可 `card->SetContent(cardSurface)`；在首个 `EndDraw` 前 visual 内容为空/旧。每次 `Commit()` 提交视觉树；`surface` 内容的更新在 `EndDraw` 后由 DComp 生效。
- `IDCompositionVisual::SetContent(nullptr)` 可清空内容（用于收起卡片/错误占位切换）。
- **不要**调用 `card->SetContent(sharedTexture)`（纹理指针）——E_INVALIDARG，Spike 1 已验证。

## 4. 错误处理与边界

| 失败点 | 处理 |
| --- | --- |
| `BeginDraw` 失败（HRESULT） | 记录日志；放弃本帧；slot 置 FREE（不发送 FrameAck 或按需发送）；继续用旧帧显示；下个周期重试。绝不在失败后调用 `EndDraw`。 |
| `QueryInterface` 失败/更新纹理不可用 | 放弃本帧；结束/中止绘制（能 `EndDraw` 则调用以免 surface 停留在绘制中状态）；记日志。 |
| `EndDraw`/`Commit` 失败 | 记录 HRESULT；旧帧继续显示；命中测试继续用上次成功呈现帧的 HitMap。 |
| surface 尺寸与 `pixel_size` 不一致 | 创建新 surface 并 `SetContent` 替换旧；旧 surface 在安全时机 `Release`；当帧可显示旧内容直到新帧到来。 |
| 设备丢失（V1） | 重建 D3D/DComp 设备、surface、视觉树并重请求帧（见框架 08）。 |
| 合成线程超时/耗时 | 帧拷贝与提交在 UI 线程有预算；不同步等待 Provider；拷贝失败只影响自己卡片。 |

## 5. 性能与验证

- 呈现路径有一次 Host 侧拷贝：整帧字节数

$$
B_{\text{copy}} = 4 \cdot w \cdot h \quad\text{bytes（dirty rects 时可只拷 } \sum_i 4 w_i h_i\text{）}
$$

- Spike 1 实测：256×256 三帧（蓝/绿/红）→ Host 读回 BGRA 正确 → `IDCompositionSurface` 路径 → GDI 屏幕截图中心 RGB=(204,51,51)；`SetContent(sharedTex)` 与 `SetContent(localTex)` 均 `0x80070057`。
- **Spike 3（已跑，失败，2026-12-20）**：`CreateSurfaceFromHandle` 返回的是 presentation surface 包装，不是可 `BeginDraw` 的 `IDCompositionSurface`；V1 不追 `Presentation.h`/`IPresentationManager`，等 V1 实测性能数据后再决定是否开 spike。MVP/V1 继续使用本 `IDCompositionSurface` 拷贝路径（见 [ADR-018](../framework/09-decisions.md) 与 [dcomp-shared-surface.md](../../spikes/dcomp-shared-surface.md) §8）。
- 可视化证据（截图属测试产物，不入库）：本地运行 Spike 1 脚本可在 build 目录重新生成截图。

## 6. 实现核对清单

- [ ] 设备创建带 `D3D11_CREATE_DEVICE_BGRA_SUPPORT`；窗口带 `WS_EX_NOREDIRECTIONBITMAP`。
- [ ] 每张卡片 `IDCompositionSurface`，`SetContent(surface)`（绝不 SetContent 纹理）。
- [ ] `BeginDraw` 返回的 `offset` 被用于写入位置。
- [ ] `EndDraw` → `Commit` 成功后才归还帧并发 FrameAck。
- [ ] 失败路径不卡死 slot/合成线程。

## 7. 实现状态（分支 `feat/host-compositor`，2026-12-20）

- 实现文件：[host/compositor/compositor.h](../../../host/compositor/compositor.h)、[compositor.cpp](../../../host/compositor/compositor.cpp)；CMake target `cardkit_host_compositor`；冒烟测试 [host/compositor/tests/compositor_smoke_test.cpp](../../../host/compositor/tests/compositor_smoke_test.cpp)。
- API：`Compositor::Initialize(instance, title, WindowBounds, error)`；`CreateCard(instance_id, width, height, offset_x, offset_y, error)`；`UpdateCardBGRA(instance_id, width, height, bgra, row_pitch, error)`；`RemoveCard(instance_id, error)`；`PumpMessages()`；`Shutdown()`。
- 初始化：`WS_POPUP` + `WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST` 单窗口；`D3D11CreateDevice(..., D3D11_CREATE_DEVICE_BGRA_SUPPORT, ...)`；`DCompositionCreateDevice` → `CreateTargetForHwnd(hwnd, TRUE)` → root visual → `Commit`。
- 卡片：每张卡一个 `IDCompositionVisual` + `IDCompositionDevice::CreateSurface(BGRA_UNORM, PREMULTIPLIED)`；`visual->SetContent(surface)`、`SetOffsetX/Y`、`root->AddVisual`。
- 更新（MVP 全帧 BGRA）：`UpdateSubresource(uploadTexture)` → `surface->BeginDraw(nullptr, IID_IDXGISurface, ...)`（使用返回的 `offset`）→ `QI ID3D11Texture2D` → `CopySubresourceRegion(updateTex, 0, offset.x, offset.y, ...)` → `D3D11_QUERY_EVENT` 等待 → `EndDraw()` → `Commit()`。**BeginDraw 成功后任何失败路径都会调用 EndDraw**；BeginDraw 失败不调用 EndDraw。从不 `SetContent(ID3D11Texture2D)`。
- 局限（后续步骤）：仅全帧更新（未接入 dirty rects/FrameTransport）；每个 Compositor 仅一个窗口（MVP 单屏）；未接入 Scheduler/IPC/输入命中；未实现 device-lost 重建；未实现 resize（`RemoveCard`+`CreateCard` 可重建）；无日志模块（返回 `error` 字符串）。
- **`WS_EX_TOPMOST`**：MVP 使用 `WS_EX_TOPMOST` 让 NormalWindowMode 窗口置于最上；V1 挂 WorkerW 时移除 TOPMOST，并调整 `WS_EX_NOACTIVATE` 之外的窗口样式。
- **阻塞与忙等**：`UpdateCardBGRA` 的 `D3D11_QUERY_EVENT` 等待是 `SwitchToThread()` 忙等，会阻塞调用线程直到 GPU 完成 `CopySubresourceRegion`；MVP 单线程同步、单次拷贝 <1ms 可接受。**不要把 `UpdateCardBGRA` 放到 IPC/IOCP worker 线程调用**（IPC 的 `OnMessage` 都在 IOCP worker 上，`FrameUpdate` handler 若直接调用会卡住整个 IPC 泵）；V1 接异步完成检查。**忙等无超时**，GPU 卡死会死循环；V1 加超时。
- **query 缓存**：每个 `CardEntry` 惰性创建并复用 `ID3D11Query`（`D3D11_QUERY_EVENT`），每次更新只 `End/GetData`，不再每次 `CreateQuery`。
- **Backlog（V1）**：`BeginDraw` 具体脏 rect；`WM_ERASEBKGND` 返回 1（若闪烁）；`CoInitializeEx` STA 与上层线程模型协调；限制 D3D feature level（拒绝软件渲染）；`GetData` 超时；Per-Monitor V2 DPI / `WM_DPICHANGED`；`AddVisual` 成功后 `Commit` 失败时 `RemoveVisual` 的错误路径清理（当前概率极低、MVP 可接受）。
- 冒烟测试（真实窗口 + 屏幕 GDI 截图，2026-12-20，MSVC 19.51 / Windows SDK 10.0.28000.0）：**13 checks, 0 failures**。两卡同时显示：Card A 中心 RGB=(204,51,51)、Card B 中心 RGB=(30,100,220)；A 第二帧更新为 (20,180,60)；`CreateCard` 重复 id、非法尺寸更新、`RemoveCard` 未知 id 均被拒绝。截图不落盘/不入库。
