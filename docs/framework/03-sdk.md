<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# 03 · SDK：分层与 ABI 边界

> 层级：**框架层**。描述 SDK 的分层、每层职责、ABI/协议版本边界与线程约定；导出函数清单、结构体字段与打包细节见 `docs/details/sdk/*`。

## 1. 目标

用一套 C++ 核心实现协议、管道、帧槽与生命周期；各语言只做薄绑定。**不每个语言各写一套 IPC/协议**，否则帧传输（共享内存槽/`IDXGIKeyedMutex`）、版本协商、重连、背压会重复 N 遍并产生跨语言行为差异。

## 2. 分层

```mermaid
flowchart TB
    PYUSER["Python 卡片代码<br/>ctx.canvas（Pillow）· ctx.hit · 回调"] --> BIND["pybind11 薄绑定<br/>Pythonic API"]
    BIND --> PILLOW["Python Canvas 后端<br/>Pillow Image → premultiplied BGRA"]
    BIND --> ABI["C ABI<br/>handle-based · 纯 C 类型 · 错误码"]
    PILLOW --> ABI
    ABI --> CORE["C++ 核心<br/>协议编解码 · 管道客户端 · 帧槽写入 · 实例调度 · 生命周期"]
    CPPUSER["公开 C++ SDK（V1）<br/>Provider/Card/Context/Canvas"] --> ABI
    CPPUSER --> D2D["C++ Canvas 后端（V1 公开）<br/>Direct2D + DirectWrite"]
    D2D --> ABI
    OTHER["Rust / C# / Go 薄包装（未来）"] --> ABI
```

| 层 | MVP 状态 | 职责 | 不负责 |
| --- | --- | --- | --- |
| **C++ 核心** | 内部实现（不发布公开头文件） | 连接 Host pipe；Protobuf 编解码；Heartbeat；控制消息 Ack/去重；实例表与回调派发；`RequestUpdate/Resize/Event/Destroy` 路由到用户回调；共享内存槽选择与写帧；ActionRequest 发送；本地 KV 副本 | 绘制具体图形（由 Canvas 后端）；窗口/屏幕访问 |
| **C ABI** | MVP 内部边界（按稳定来设计，不公开承诺） | handle-based 导出；纯 C 类型；错误码；显式生命周期；回调函数指针 + `user_data`；版本化结构体（首字段 `struct_size`，尾部追加）；UTF-8 + 显式长度 | 暴露 C++ 异常、STL 容器、虚函数表、对象布局 |
| **pybind11 绑定** | MVP 交付 | 把 C ABI/核心包装成 Pythonic API；GIL 与调度线程切换；把 Python 回调包成 C 回调；`ctx.canvas`（Pillow）与 `ctx.hit` 的绑定/代管 | 重写协议、管道、帧同步 |
| **Python Canvas 后端（Pillow）** | MVP 交付 | 在 Pillow Image 上绘制文字/矩形/图片等；`commit()` 时转成 premultiplied BGRA 并交给核心写入帧槽；保存 HitRegion 表 | GPU 合成、共享纹理 |
| **C++ Canvas 后端（D2D + DirectWrite）** | MVP 内部骨架，V1 公开 | 与 Python 表面上相同的 Canvas 抽象的原生实现；处理字体栈/复杂文本/emoji/Color Font/ClearType；输出同样的 BGRA 帧 | 窗口、输入（Host 做） |
| **其他语言薄包装** | 未来 | 经 C ABI 调核心 | 各自实现协议 |

**阶段边界**：MVP 交付“内部 C++ 核心 + C ABI（供 Python SDK 用）+ Pillow 后端”；**不发布公开 C++ SDK 头文件**。V1 才公开 C++ SDK（头文件 + 库）并正式承诺 **C ABI 稳定**。稳定承诺不等到 V3。

**Host 侧启动辅助 `StartProvider(manifest)`（MVP 交付，ADR-021）**：SDK 同一入口统一处理 manifest 校验、启动前完整性检查（ADR-020）、AppContainer profile 创建/复用、`allowed_dirs`/`writable_dirs` ACL 配置、`CreateNamedPipe` + `CreateProcess`（AppContainer + Job Object）与 pipe 名/一次性 token 下发。**MVP 与 V1 是同一代码路径**，差别只是 manifest 的目录内容（MVP 宽松：开发目录 + 系统 Python 目录；V1 收紧：`python-mini` + Provider 私有资产）。详见 [permissions-appcontainer.md](../details/host/permissions-appcontainer.md) 与 [provider-integrity.md](../details/host/provider-integrity.md)。

## 3. 帧写入路径（Python MVP）

```mermaid
sequenceDiagram
    autonumber
    participant U as Python 卡片 on_update
    participant PC as Pillow Canvas
    participant Core as C++ 核心（pybind11 后）
    participant Slot as Host 授予的 shm slot
    participant H as Host
    U->>PC: ctx.canvas.clear/text/image/…（Pillow Image）
    U->>U: ctx.hit(id, rect, kind, cursor) 记录声明式区域
    U->>PC: ctx.canvas.commit()
    PC->>Core: premultiplied BGRA bytes + hit list
    Core->>Slot: 取实例的一个 FREE slot（无则按 latest-wins 保留本地 pending）
    Core->>Slot: 写 header（seq,width,height,dirty_rects,state=READY）+ 像素
    Core-->>H: FrameUpdate(instance_id, seq, dirty_rects, hits) 通知
    H-->>Core: 消费后 FrameAck(instance_id, seq) → 槽变 FREE
```

- `seq` 由核心按实例递增，保证与 HitMap 绑定；像素与 HitRegion 同属一个逻辑帧。
- Canvas 提交的像素格式：premultiplied BGRA；`dirty_rects` 是卡片本地物理像素（Host 在 `Resize` 时给出的 `pixel_size`）。
- 核心只写 Host 已授予且为 FREE 的槽；**不创建、不转交共享对象**。槽所有权细节见 [05-frame-transport.md](05-frame-transport.md) 与 [frame-transport.md](../details/protocol/frame-transport.md)。
- Backpressure/latest-wins 由核心与 Canvas 提交路径共同遵守：Pending 只保留最新帧；不覆写 Host 正在消费的槽。

## 4. 线程与生命周期约定

1. **回调派发**：SDK 核心拥有调度线程，按实例串行调用用户回调；同一实例的回调不重入。
2. **Canvas 作用域**：`ctx.canvas`、`ctx.hit` 只在对应实例回调执行期间有效；不得跨线程或回调返回后使用。`commit()` 只在回调内调用。
3. **GIL**：pybind11 绑定在调用阻塞式核心接口/等待 pipe 时释放 GIL；在进入 Python 回调前取回。Python 用户代码耗时过长只影响该 Provider（Host 不阻塞）。
4. **句柄生命周期**：C ABI 的 `card_ctx_t*` / `card_canvas_t*` 由创建者显式销毁；回调里的指针只在回调期间有效。Python 对象包装由 pybind11 管生命周期，不手写裸指针暴露给用户。
5. **异常**：C ABI 永不抛 C++ 异常；内部捕获转错误码。Python 回调异常由绑定层捕获、记录并转成错误结果/终止本次回调，不让异常穿过 C ABI。
6. **退出**：Host 退出/Job Object 关闭 → Provider 被终止；Host 断开 pipe 时 SDK 也应尽快退出调度线程并结束进程。

## 5. C ABI 设计原则

- **handle-based**：不透明句柄 + 显式 create/destroy，不暴露 C++ 对象布局。
- **纯 C 类型**：固定宽度整数、`const char*`、简单 struct；不出现 `std::string`/`std::vector`/异常/虚表。
- **错误码**：返回 `card_result_t`；查询错误信息用伴随 API（不依赖 errno）。
- **版本化结构体**：首个字段为 `struct_size`，新字段追加尾部、旧端忽略未知尾部；不得改变已有字段含义/顺序。
- **回调 + user_data**：避免跨语言闭包的 ABI 依赖。
- **字符串**：UTF-8，长度显式传递，不依赖 NUL 终止。
- **线程**：C ABI 文档需写明每个函数的调用线程约束（回调线程可调用 vs 任意线程可调用的控制函数）。

> C ABI 的导出函数清单与结构体字段表放在 `docs/details/sdk/c-abi.md`（MVP 实现时随代码提交，先文档后编码）。

## 6. 版本与兼容

| 边界 | 兼容机制 | 承诺等级 |
| --- | --- | --- |
| **协议（Host ↔ Provider）** | `Hello(proto_versions[])` / `Welcome(selected, supported_range[])`；不兼容拒绝并提示升级；Protobuf 新增字段向后兼容 | MVP 起按版本协商；协议版本号随细节文档定义 |
| **C ABI** | `struct_size` 版本化；只追加不重排；只通过导出函数访问；旧版 Python SDK 可在支持的 Host 版本上工作 | MVP 按稳定来设计但内部；**V1 起正式公开承诺** |
| **Python SDK** | wheel 内含预编译 C++ 核心；跟随 Host 版本同步发布；声明支持的协议版本范围 | MVP 起随 Host 发布 |
| **C++ SDK（公开）** | 与 C ABI 一起 V1 正式发布；C++ 头文件层可随 Host 版本演进但基于稳定 C ABI | V1 起 |

## 7. Canvas 边界（归属）

| 项目 | 归属 | 说明 |
| --- | --- | --- |
| 卡片外轮廓圆角、外阴影、整体透明度、位移/缩放/旋转动画 | Host（DComp） | 跨卡片视觉一致；Provider 无感 |
| 卡片内部元素圆角、文字、图标、按钮、内部动画/模糊/特效 | Provider（Canvas 后端） | 最终都是纹理内容 |
| Python MVP 绘制 | Pillow → premultiplied BGRA | 支持文字、基本形状、图片；emoji/复杂文本不做（V1 DirectWrite） |
| Python MVP 字体 | Pillow `ImageFont.truetype` 读 `C:\Windows\Fonts` | Spike 2 实测：AppContainer 内系统字体默认可读，无需额外授权；V1 使用 `python-mini` 运行时 |
| 图标/图片资源 | Provider 私有 `assets/` | 无全局图标库；共享系统图标（Host 注入位图）属 V1 之后 |

## 8. 反模式（不得违反）

- ❌ 每个语言各写一套 IPC/协议实现。
- ❌ 直接暴露 C++ 类/STL/异常给 Python 或 C ABI。
- ❌ 用 ctypes 手写整个 SDK。
- ❌ 把 D3D11/共享纹理/槽状态机逻辑下放到 Python 层重写。
- ❌ 在 Canvas 回调外持有 `ctx` 或跨线程 `commit()`。
- ❌ 由 Provider 创建窗口或共享对象。
