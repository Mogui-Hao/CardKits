# Spike 1：AppContainer + D3D11 共享纹理 + DComp

- **日期**：2026-12-20
- **分支**：`spike/appcontainer-d3d11`
- **状态**：**完成（结论：共享纹理 + keyed mutex + AppContainer 可行；DComp 直连纹理不可行，改走 Host 的 IDCompositionSurface 路径可行）**
- **源码**：[tools/spikes/appcontainer-d3d11/spike_d3d11.cpp](../../tools/spikes/appcontainer-d3d11/spike_d3d11.cpp) · [run.ps1](../../tools/spikes/appcontainer-d3d11/run.ps1)
- **证据**：[截图](artifacts/appcontainer-d3d11/spike_d3d11_screenshot.png) · [Host 日志](artifacts/appcontainer-d3d11/host-run.log) · [Provider 日志](artifacts/appcontainer-d3d11/provider.log)

## 1. 目的

回答实现前必须知道的问题（见 [问题答复 2026-12-20.md](<../../Q&A/问题答复_2026-12-20-1.md>) 第三部分）：

1. 未打包 AppContainer 进程能否创建/使用 D3D11 设备，打开 Host 给的共享纹理（`OpenSharedResource1`）并在其上渲染？
2. Host 创建的共享纹理（`D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX`）能否用 `DuplicateHandle` 交给 AppContainer 进程，并用 `IDXGIKeyedMutex` 跨进程同步？
3. Host 能否用 DComp 把结果真正显示出来？

> 方向按最终决策：**Host 创建纹理 → `DuplicateHandle` 给 Provider → Provider 只打开并写入**（不采用 Q&A 风险项里“Provider 创建纹理”的旧措辞）。

## 2. 环境

| 项目 | 值 |
| --- | --- |
| OS | Windows 11，NT 10.0.26200.0 |
| GPU | NVIDIA GeForce GT 710，驱动 30.0.14.7514 |
| 编译器 | MinGW-w64 GCC 13.1.0（`D:\cpp\mingw64\bin\g++.exe`，静态链接） |
| 工具链 | MinGW-w64 GCC 13.1.0 编译运行；另已确认 **VS 2026 + Windows SDK 实际安装于自定义路径 `D:\Windows Kits\10`**（`vcvars64.bat` 可用、`dcomp.h`/`d3d11.h` 存在），MSVC 对 spike 源执行 `/c` 编译成功（`CL_EXIT=0`、`OBJ_OK`） |
| 测试程序 | 单个 exe，两种模式：Host（默认）/ Provider（`--provider`，由 Host 以 AppContainer 启动） |

## 3. 被测流程

```mermaid
sequenceDiagram
    autonumber
    participant H as Host
    participant OS as Windows
    participant P as Provider（AppContainer）
    H->>H: D3D11CreateDevice；CreateTexture2D(SHARED_NTHANDLE | SHARED_KEYEDMUTEX)
    H->>H: IDXGIResource1::CreateSharedHandle → sharedNt
    H->>OS: CreateAppContainerProfile("cardkit.spike.d3d11") → SID；icacls build 目录给 SID RX
    H->>OS: CreatePipe(stdin) + CreateProcess(provider, SUSPENDED, AppContainer, CREATE_NO_WINDOW)
    H->>P: DuplicateHandle(sharedNt → provider 进程) → remote=0x4
    H->>P: 通过 stdin 管道把 remote 句柄值发给 Provider（模拟 SurfaceAllocated 控制消息）
    H->>P: ResumeThread
    P->>P: TokenIsAppContainer=1；D3D11CreateDevice；QI ID3D11Device1
    P->>P: OpenSharedResource1(remote)；QI IDXGIKeyedMutex；CreateRenderTargetView
    loop 3 帧（蓝/绿/红）
        P->>P: AcquireSync(0) → ClearRenderTargetView → Flush → ReleaseSync(1)
        H->>H: AcquireSync(1) → CopyResource 到 staging → Map 读回像素（校验 RGB）→ ReleaseSync(0)
    end
    H->>H: 第 3 帧：CopySubresourceRegion 到 IDCompositionSurface（BeginDraw/EndDraw）→ SetContent(surface) → Commit
    H->>H: DwmFlush → BitBlt 屏幕截图 → 校验窗口中心像素
```

## 4. 结果

| # | 验证点 | 结果 | 证据 |
| --- | --- | --- | --- |
| 1 | 创建/启动未打包 AppContainer Provider 进程，子进程 `TokenIsAppContainer=1` | ✅ | provider.log：`TokenIsAppContainer=1`；Host：`CreateProcessW ... ok=1` |
| 2 | Host 创建 `SHARED_NTHANDLE \| SHARED_KEYEDMUTEX` 纹理并 `CreateSharedHandle` | ✅ | `CreateTexture2D` / `CreateSharedHandle` hr=0x0；`misc=0x900` |
| 3 | `DuplicateHandle` 进 AppContainer 进程，Provider `OpenSharedResource1` 成功 | ✅ | Host：`DuplicateHandle ... ok=1 remote=0x4`；Provider：`OpenSharedResource1 hr=0x0`、`opened texture 256x256 format=87 misc=0x900` |
| 4 | keyed mutex 跨进程双向同步（Provider 0→1，Host 1→0），3 帧读回像素正确 | ✅ | Host：`frame 0 readback BGRA=(76,51,25,255) expected RGB=(26,51,77) match=1`；frame1 绿 (51,204,51)、frame2 红 (204,51,51) 同样 match=1 |
| 5 | 直接把 D3D11 共享纹理作为 `IDCompositionVisual::SetContent` 内容 | ❌ **E_INVALIDARG (0x80070057)** | `SetContent(keyed-mutex shared texture) hr=0x80070057`；换成 Host 本地非共享纹理也 `hr=0x80070057` → 不是 keyed mutex 的问题 |
| 6 | 经 `IDCompositionSurface` 显示（Host 拷贝后） | ✅ | `CreateSurface hr=0x0`；`BeginDraw hr=0x0 offset=(1,1)`；`EndDraw hr=0x0`；`Commit hr=0x0`；**屏幕截图窗口中心 RGB=(204,51,51) = 第 3 帧红色** |

**最终结果**：`SPIKE1 RESULT: PASS`（带一条必须落实的呈现路径修正，见 §5）。

### 4.1 关键原始日志（节选）

```text
Host: CreateTexture2D(SHARED_NTHANDLE|KEYEDMUTEX) hr=0x00000000
Host: DuplicateHandle(sharedNt -> provider process) ok=1 remote=0x4 err=0
Host: frame 2 readback BGRA=(51,51,204,255) expected RGB=(204,51,51) match=1
Host: DComp SetContent(keyed-mutex shared texture) hr=0x80070057
Host: DComp SetContent(local non-shared texture) hr=0x80070057
Host: DComp SetContent(IDCompositionSurface) hr=0x00000000
Host: IDCompositionSurface::BeginDraw hr=0x00000000 offset=(1,1)
Host: BeginDraw update copy hr=0x00000000 EndDraw hr=0x00000000
Host: DComp Commit(surface path) hr=0x00000000
Host: DComp screenshot center RGB=(204,51,51) expected=(204,51,51) match=1
SPIKE1 RESULT: PASS
```

Provider 日志关键行：

```text
Provider: TokenIsAppContainer=1
Provider: received shared handle value=0x4
Provider: OpenSharedResource1 hr=0x00000000
Provider: opened texture 256x256 format=87 misc=0x900
Provider: QI IDXGIKeyedMutex hr=0x00000000
Provider: frame 0/1/2 rendered and ReleaseSync(1) -> hr=0x00000000
```

## 5. 发现与对设计的影响

### 5.1 已证实可行

- 未打包 AppContainer 进程中可创建 D3D11 设备、打开 Host 传来的共享纹理、创建 RTV 并清屏渲染；不需要额外 capability（本测试 `CapabilityCount=0`）。
- Host 创建 `NTHANDLE | KEYEDMUTEX` 纹理 → `CreateSharedHandle` → `DuplicateHandle` 进 AppContainer 进程 → `OpenSharedResource1` + `IDXGIKeyedMutex` 可行；keyed mutex 初始 key 0 归 Provider（生产者），Host 消费者用 key 1→0，3 帧读回一致。
- `WS_EX_NOREDIRECTIONBITMAP` + DComp 窗口 + `IDCompositionSurface` 真实上屏（GDI 屏幕截图读到正确颜色）。

### 5.2 必须修正的架构假设：DComp 不能直接吃 `ID3D11Texture2D`

- `IDCompositionVisual::SetContent` 只接受：`IDCompositionSurface`、`IDXGISwapChain1`、`CreateSurfaceFromHandle`/`CreateSurfaceFromHwnd` 返回的包装对象；**不接受 D3D11 纹理**。实测对带/不带 keyed mutex 的纹理都返回 `0x80070057`（与 keyed mutex 无关）。
- 因此以下旧表述都要改：
  - “Host 把共享纹理作为 DComp visual content / `visual->SetContent(sharedSurface)`”；
  - V1 性能模型里“共享纹理直接进 DComp 零拷贝”的假设。
- **可行的 V1 路径（本 spike 已验证）**：Provider 渲染到 Host 共享纹理（keyed mutex 保护）→ Host 取帧后拷贝到 DComp 自己的 `IDCompositionSurface`（`CreateSurface` + `BeginDraw`/`EndDraw`，update surface 由 DComp 返回）→ `SetContent(surface)` + `Commit`。代价：**每帧多一次 Host 侧 GPU 拷贝**，并非零拷贝。
- 待评估的更轻路径（本 spike 未做）：`DCompositionCreateSurfaceHandle` + `CreateSurfaceFromHandle` 的共享 composition surface、`IDXGISwapChain1`（swap chain）等；若要保住“零拷贝”宣传需另立 spike → **第二轮评审已追加 Spike 3**。
- 另外两处 API 细节（写代码时避免）：`CreateSharedHandle` 在 `IDXGIResource1` 上（不是 `ID3D11Texture2D` 直接方法）；`OpenSharedResource1` 在 `ID3D11Device1` 上。设计文档 §17.2 的伪代码已按此更新。

### 5.3 工具链发现

- 之前误判“缺 Windows SDK”：实际 SDK 在自定义根 `D:\Windows Kits\10\`（注册表 `KitsRoot10`），默认目录探测没有找到。`vcvars64.bat` 可正确设置 INCLUDE/LIB；用 MSVC 19.51 (`cl /std:c++20 /c`) 编译 `spike_d3d11.cpp` 成功（`CL_EXIT=0`、生成 obj）。MinGW 仍是 spike 脚本的默认编译路径（双工具链烟雾测试）；Host 生产构建走 MSVC + Windows SDK。

## 6. 复现

```powershell
# 从仓库根目录
powershell -ExecutionPolicy Bypass -File tools/spikes/appcontainer-d3d11/run.ps1
```

或手动：

```powershell
& 'D:\cpp\mingw64\bin\g++.exe' -std=c++20 -O1 -static -static-libgcc -static-libstdc++ -D_WIN32_WINNT=0x0A00 `
  tools/spikes/appcontainer-d3d11/spike_d3d11.cpp -o tools/spikes/appcontainer-d3d11/build/spike_d3d11.exe `
  -ld3d11 -ldxgi -ldcomp -ldwmapi -luserenv -ladvapi32 -luser32 -lgdi32 -lole32 -luuid
.\tools\spikes\appcontainer-d3d11\build\spike_d3d11.exe
```

程序退出码 0 且打印 `SPIKE1 RESULT: PASS`；产物在 `tools/spikes/appcontainer-d3d11/build/`（已 gitignore）：`host-run.log`、`provider.log`、`spike_d3d11_screenshot.bmp`。脚本会自动创建 AppContainer profile、给 build 目录临时授 SID RX，运行结束后 `DeleteAppContainerProfile` 并 `icacls /remove:g` 撤销 ACL。

## 7. 遗留问题

- 评估 `DCompositionCreateSurfaceHandle` / 共享 composition surface 或 swap chain 是否能避免 Host 每帧拷贝。
- Host 的 DComp surface 方案需要测帧率/拷贝开销；在 60fps 目标下是否满足预算未知。
- MSVC 链接/运行整条 spike 尚未在脚本中切换（仅 `/c` 编译用 MSVC 验证通过）；Host 生产构建使用 MSVC + Windows SDK。
- 共享纹理在 `Resize` 时的重建/同步、LRU 释放、帧槽 ack 与 keyed mutex 的配合尚未测。

> 追加 Spike 3（第二轮评审）：见 [dcomp-shared-surface.md](dcomp-shared-surface.md)（`DCompositionCreateSurfaceHandle` 零拷贝路径，结果失败）。
