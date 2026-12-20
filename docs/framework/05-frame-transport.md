<!-- SPDX-License-Identifier: CC0-1.0 -->

# 05 · 帧传输：模型与同步

> 层级：**框架层**。描述帧槽模型、所有权/状态机、同步与背压语义、Resize/LRU 时的表面回收；字节布局、内存序、错误处理见 [docs/details/protocol/frame-transport.md](../details/protocol/frame-transport.md)。

## 1. 模型总览

| 阶段 | 帧载体 | 谁创建 | 交给 Provider 的方式 | Host 消费方式 |
| --- | --- | --- | --- | --- |
| **MVP** | 共享内存 BGRA 位图（premultiplied，2 个 ring slot/实例） | Host（`CreateFileMapping`） | `DuplicateHandle` + `SurfaceAllocated` 控制消息 | 拷入 DComp 的 `IDCompositionSurface`（`BeginDraw`/`EndDraw`）→ `SetContent` → `Commit` |
| **V1** | D3D11 共享纹理（`SHARED_NTHANDLE \| SHARED_KEYEDMUTEX`） | Host | `IDXGIResource1::CreateSharedHandle` → `DuplicateHandle` → Provider `ID3D11Device1::OpenSharedResource1` | keyed mutex 同步；`AcquireSync(1)` → 拷入 DComp 的 `IDCompositionSurface` → `SetContent` → `Commit` → `ReleaseSync(0)`（**不能直接把纹理作为 visual content**，Spike 1）。Spike 3 的共享 composition surface 路径失败，V1 固定走此拷贝路径 |
| **V2** | GPU 合成优化（仍是 Host 拥有的 surface） | Host | 同上 | 同上；Spike 3 已测共享 composition surface 路径失败（E_NOINTERFACE）；Presentation API 等后续可选 |

**方向固定**：Host 创建 surface 池并主动把句柄复制进 Provider；Provider 不创建、不转交共享对象。帧像素不走 IPC 消息体。

**Spike 1 修正（2026-12-20）**：`IDCompositionVisual::SetContent` 只接受 `IDCompositionSurface`、`IDXGISwapChain1` 或 `CreateSurfaceFromHandle`/`CreateSurfaceFromHwnd` 的包装对象，**不接受 `ID3D11Texture2D`**（带/不带 keyed mutex 都返回 `0x80070057 E_INVALIDARG`）。因此 Host 的呈现路径统一为：取得帧 → 拷入 DComp 的 `IDCompositionSurface`（`CreateSurface` + `BeginDraw`/`EndDraw` 返回 update surface 并拷贝）→ `SetContent(surface)` → `Commit`。V1 共享纹理省去 Provider→Host 的 CPU 拷贝，但**仍多一次 Host 侧 GPU 拷贝，不是全程零拷贝**。证据：[docs/spikes/appcontainer-d3d11.md](../spikes/appcontainer-d3d11.md)。

**Spike 3 结果（2026-12-20，失败）**：按第二轮评审验证的 `DCompositionCreateSurfaceHandle` → `DuplicateHandle` → `CreateSurfaceFromHandle` → `BeginDraw` 路径**失败**：`CreateSurfaceFromHandle` 返回的是给 `SetContent` 用的不透明包装对象，Host 与 Provider 对其 `QueryInterface(IID_IDCompositionSurface)` 均返回 `0x80004002 E_NOINTERFACE`，无法 `BeginDraw`（详见 [docs/spikes/dcomp-shared-surface.md](../spikes/dcomp-shared-surface.md)）。按决策树：**V1 走已验证的 `IDCompositionSurface` 拷贝路径**，不再把该共享 surface 路径作为主路径；`Presentation.h` 的 `IPresentationManager`（composition swapchain）是未验证的后续方向。MVP 不受影响，继续拷贝路径。

### 1.1 像素格式

- **premultiplied BGRA**，每像素 4 字节。DComp 合成时不再做额外混合。对原始颜色 $(R,G,B)$ 与透明度 $\alpha\in[0,1]$，写入值为：

$$
C_{\text{premult}} = (R' , G' , B' , A) = (\alpha R,\; \alpha G,\; \alpha B,\; \alpha \cdot 255)
$$

- Host 对收到的矩形做边界裁剪；越界/非法矩形丢弃该区域或整帧（细节文档定义）。

## 2. 共享内存帧槽（MVP）

### 2.1 内存布局

每个实例有 $N=2$ 个等大 slot，每个 slot = header + 像素区：

$$
S_{\text{slot}} = \text{align}\big(\text{sizeof}(\text{Header}) + w \cdot h \cdot 4\big),\qquad S_{\text{instance}} = 2 \cdot S_{\text{slot}}
$$

其中 $w,h$ 是卡片物理像素尺寸（Host 在 `Resize` 中下发）；header 至少含 `seq`、`width`、`height`、`dirty_rects_count`、`dirty_rects[]`、`state`。字段偏移与对齐放在 [frame-transport.md](../details/protocol/frame-transport.md)。

### 2.2 slot 状态机

```mermaid
stateDiagram-v2
    [*] --> FREE: Host 创建并初始化
    FREE --> WRITING: Provider 取得所有权并写像素
    WRITING --> READY: 发布 seq + release 语义
    READY --> CONSUMING: Host 取最新帧（acquire 语义）
    READY --> SUPERSEDED: Host 发现更新的 READY，跳过旧帧
    CONSUMING --> FREE: Host 拷贝/合成完成，发 FrameAck(seq)
    SUPERSEDED --> FREE: Host 归还旧槽（无 FrameAck）
    FREE --> [*]: Host 回收表面（Resize/LRU/Destroy）
```

所有权不变量：

1. **Provider 只写自己拥有的 slot**（`FREE`/`WRITING`）；**Host 只读自己拥有的 slot**（`READY` 先由 Host 原子取得为 `CONSUMING` 再读）。
2. **Provider 绝不覆写 Host 已取得（CONSUMING）的 slot**；Host 也不读写 Provider 正在 `WRITING` 的 slot。
3. 发布（`state=READY(seq)`）采用 release 语义；消费前读取采用 acquire 语义；具体原语见细节文档。
4. `FrameAck(instance_id, seq)` 只在 Host 消费完该 seq 后发送；`SUPERSEDED` 的槽仅归还，不发 FrameAck。Provider 写帧前始终重新检查 slot 的 `state == FREE`，不依赖“每个 READY 都会收到 FrameAck”。

### 2.3 latest-wins 背压

- **Host 侧**：同一实例有多个 `READY` 时只消费 `seq` 最新者，较旧者置 `SUPERSEDED` 后归还；乱序旧帧不会覆盖新帧。
- **Provider 侧**：没有可写 `FREE` slot（两个都在 READY/CONSUMING）时，不阻塞、不覆写；只在本地 pending 缓冲保留**最新**一帧，旧的 pending 直接丢弃。收到 `FrameAck`（槽归还 FREE）后把 pending 写入。
- 这样“丢弃中间帧、只保留最新”在 Provider 本地完成，不与 Host 读同一 slot 竞争，避免撕裂。
- MVP 不做 Host 侧最小帧间隔限流；V1 的帧率分级/限流属于 Scheduler 策略（`docs/details/algorithms/fps-tiering.md`）。

### 2.4 dirty_rects

- 坐标为**卡片本地物理像素**，原点在卡片左上；Host 负责 DIP↔物理像素换算（DPI 公式见 `docs/details/algorithms/dpi-conversion.md`）。
- Host 只更新 dirty 区域对应的纹理区域（MVP 可在一次拷贝中处理，但语义仍需保留）；`seq` 用于丢弃乱序旧帧。
- `HitRegion` 表与产生它的 `seq` 绑定；Host 用最近一次已消费帧的 HitMap 做命中测试。

### 2.5 创建、交付与回收

```mermaid
sequenceDiagram
    autonumber
    participant H as Host FrameTransport
    participant OS as Windows
    participant P as Provider SDK
    H->>OS: CreateFileMappingW（每实例 2 slot；DACL：当前用户 + 该 Provider SID/SYSTEM）
    H->>OS: DuplicateHandle(→ hProvProc) → inProvider
    H-->>P: SurfaceAllocated(instance_id, handle 值, slot 数/偏移/尺寸等)
    P->>P: MapViewOfFile(handle)；初始化本地缓冲
    P->>P: 写 FREE slot → READY + FrameUpdate
    H->>H: 消费（CONSUMING）→ 拷入 IDCompositionSurface 呈现 → FREE + FrameAck
    Note over H,P: Resize / LRU / Destroy 时：Host 停用并回收旧表面
    H-->>P: SurfaceReleased(instance_id)
    P->>P: UnmapViewOfFile；丢弃本地帧缓存；不再写旧句柄
    H->>OS: 关闭 Host 侧映射（等待 Provider Ack 后）
    H-->>P: （新尺寸）SurfaceAllocated + Resize
```

- **句柄方向**：Host 创建、Host 复制句柄、Host 关闭；Provider 只映射/打开并使用。Provider 没有资格创建同名对象或向 Host 传句柄。
- **Resize**：Host 决定新 `pixel_size` → 回收旧表面（`SurfaceReleased`，等 Provider 确认不再使用）→ 分配新表面并 `SurfaceAllocated` → 发 `Resize(size_class, pixel_size, dpi)`（顺序细节见 `docs/details/host/resize.md`）。
- **LRU**：Host 可释放不可见实例的表面以降内存；需走 `SurfaceReleased` → Provider 确认 → Host 关闭；重新可见时再分配/发帧。

## 3. 共享纹理（V1）与同步

- Host 用 `D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX` 创建纹理 → `IDXGIResource1::CreateSharedHandle` → `DuplicateHandle` 到 Provider 进程 → `SurfaceAllocated`。Provider 用 `ID3D11Device1::OpenSharedResource1` 打开，取得 `IDXGIKeyedMutex`。
- **keyed mutex 约定**：Provider 是生产者：`AcquireSync(0)` → 渲染 → `ReleaseSync(1)`；Host 是消费者：`AcquireSync(1)` → 拷贝到 `IDCompositionSurface` 的 update texture → `EndDraw` → `SetContent(surface)` → `Commit` → `ReleaseSync(0)`。初始 key 为 0，属于第一个取得者（Provider）。
- **DComp 呈现（Spike 1 证实）**：Host 不能把共享纹理直接传给 `IDCompositionVisual::SetContent`（`E_INVALIDARG`）；必须经 `IDCompositionSurface` 拷贝呈现，因此 V1 不只是 Provider→Host 共享纹理，还要在 Host 侧做一次 GPU 拷贝。该路径已于 Spike 3 实测失败（`CreateSurfaceFromHandle` 返回对象不支持 `IDCompositionSurface`）；V1 固定走拷贝路径，`Presentation.h` 的 `IPresentationManager` 是未验证的后续方向。等待/超时策略与 frame 通知见细节文档。
- `FrameUpdate` 仍只做通知；`seq` 与 `FrameAck` 语义与 MVP 相同。槽/帧数量与队列在 V1 调整时需更新本节。

```mermaid
sequenceDiagram
    autonumber
    participant P as Provider（生产者）
    participant T as Host 创建的共享纹理
    participant H as Host（消费者）
    P->>T: AcquireSync(0) → 渲染 → ReleaseSync(1)
    P-->>H: FrameUpdate(instance_id, seq)
    H->>T: AcquireSync(1, 超时)
    H->>H: 拷入 IDCompositionSurface（BeginDraw/EndDraw）→ SetContent(surface) + Commit
    H->>T: ReleaseSync(0)
    H-->>P: FrameAck(instance_id, seq)
```

## 4. 失败处理

| 场景 | 处理 |
| --- | --- |
| Provider 写入时 Host 已销毁/回收表面 | Host 已先发 `SurfaceReleased` 并等待 Ack；Provider 忽略旧句柄；Host 不再读取旧映射。 |
| 两 slot 都满（Provider 无 FREE） | Provider 保留本地最新 pending 帧，旧 pending 丢弃；不阻塞 Host。 |
| seq 乱序/重复 | Host 只接受比当前已消费 seq 更新的帧；old seq 标 SUPERSEDED 归还，不发 FrameAck。 |
| dirty rect 越界/非法 | Host 丢弃该帧或该区域并记日志；不越界写。 |
| 映射/打开句柄失败 | 该实例进入错误占位；Host 记录失败；不影响其他实例。 |
| `AcquireSync` 超时（V1） | Host 跳过该帧（旧帧继续显示）并记录告警；不能卡住合成线程。 |

> 细节文档：[`docs/details/protocol/frame-transport.md`](../details/protocol/frame-transport.md)（已写：slot 状态/CONSUMING/pending/keyed mutex 约定）；`docs/details/host/resize.md`、`docs/details/sdk/frame-writer.md` 待补。
