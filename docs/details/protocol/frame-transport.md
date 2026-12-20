<!-- SPDX-License-Identifier: CC0-1.0 -->

# 帧传输细节：共享内存 slot、`CONSUMING`/pending 与 keyed mutex

> 细节层，对应 [docs/framework/05-frame-transport.md](../../framework/05-frame-transport.md) §2–§3。本文给出可实现的字段布局、状态转换、内存序与同步协议；实现代码与本文不一致时以本文评审更新为准。

## 1. 共享内存布局（MVP，Host 创建）

Host 为每实例创建 1 个 `CreateFileMappingW` 区域，内含 2 个等大 slot；`DuplicateHandle` 进 Provider 进程并通过 `SurfaceAllocated` 交付句柄值与 `generation`、`width/height`、`slot_count`、`slot_stride`、`header_size`。Provider 仅映射该区域，不创建、不转交。

### 1.1 Slot header（固定 512 字节；pixel data 紧随其后）

```cpp
enum class SlotState : uint32_t {
    FREE = 0, WRITING = 1, READY = 2, CONSUMING = 3, SUPERSEDED = 4,
};
struct RectI32 { int32_t x, y, w, h; };             // 卡片本地物理像素
constexpr uint32_t kMaxDirtyRects = 16;             // 超过则 count=0（整帧脏）
constexpr uint32_t kSlotHeaderSize = 512;           // 像素区偏移，256B 对齐
struct SlotHeader {
    uint32_t magic = 0x434B5348;                    // 'CKSH'
    uint32_t header_version = 1;
    std::atomic<uint32_t> state;                    // SlotState
    uint32_t reserved0;
    uint64_t seq;                                   // Provider 每帧递增，>0
    uint32_t width, height;                         // 本 generation 的物理像素
    uint32_t dirty_rects_count;                     // 0 = 整帧
    uint32_t reserved1;
    RectI32 dirty_rects[kMaxDirtyRects];
    uint64_t generation;                            // 与 SurfaceAllocated 对齐
    uint8_t  reserved[512 - 304];                   // 预留尾部，保持 512 字节
};
static_assert(sizeof(SlotHeader) == kSlotHeaderSize);
```

尺寸（$w,h$ 为物理像素，premultiplied BGRA 每像素 4 字节）：

$$
S_{\text{slot}} = \operatorname{align}_{256}\!\big(kSlotHeaderSize + 4wh\big),\qquad S_{\text{mapping}} = 2\,S_{\text{slot}}
$$

`dirty_rects`：坐标是卡片本地物理像素（原点左上）；Host 把每项裁剪到 $[0,w]\times[0,h]$（宽高为负或越界时丢弃该项）。`dirty_rects_count = 0` 表示整帧失效（保守但安全）。若 Provider 需要提交超过 16 个脏矩形，必须改用 `count=0`。

## 2. slot 状态机与所有权

```mermaid
stateDiagram-v2
    [*] --> FREE: Host 初始化
    FREE --> WRITING: Provider 取得所有权并写像素
    WRITING --> READY: 写完像素/header；release 发布 seq
    READY --> CONSUMING: Host 取得最新帧（acquire）
    READY --> SUPERSEDED: Host 看到更新的 READY，旧帧被跳过
    CONSUMING --> FREE: Host 拷贝/呈现完成；发 FrameAck(seq)
    SUPERSEDED --> FREE: Host 归还旧槽（不发 FrameAck）
    FREE --> [*]: Host 回收表面（Resize/LRU/Destroy）
```

### 2.1 内存序（单生产者/单消费者 per slot）

- `std::atomic<uint32_t> state` 是跨进程唯一的锁自由同步点；使用 `memory_order_acquire` / `memory_order_release`（MSVC/Clang 对 `std::atomic` 的操作需对齐且 lock-free；`static_assert(std::atomic<uint32_t>::is_always_lock_free)`）。
- **Provider 发布**：`state.load(acquire) == FREE` → 写 `seq/width/height/dirty_rects` 与像素（普通非原子写）→ `state.store(READY, release)`；随后发 `FrameUpdate` 通知（notify 不承担同步）。
- **Host 消费**：`state.load(acquire) == READY` → 用原子操作取得所有权（`READY → CONSUMING`）→ 读 header 与像素 → 完成后 `state.store(FREE, release)` → 发 `FrameAck(instance_id, seq)`。
- **Host 跳过旧帧**：`READY → SUPERSEDED` → `FREE`；无 FrameAck。
- `FrameUpdate` 消息丢失/延迟不影响正确性：Host 可只在合成周期轮询各实例 slot 的 `state`（通知只做加速）；`FrameAck` 丢失可导致 Provider pending 等更久，但下次 `state` 观察为 `FREE` 时仍可写（Provider 写前总检查状态）。

### 2.2 谁可以写什么

| 字段 | Provider | Host |
| --- | --- | --- |
| `state` | 只在拥有 slot 时写 `WRITING`/`READY` | 只在拥有 slot 时写 `CONSUMING`/`SUPERSEDED`/`FREE` |
| `seq`、`width/height`、`dirty_rects`、像素 | 写（READY 发布前） | 只读（CONSUMING 期间） |
| `generation` | 只读 / 校验 | 分配时写，不变 |
| FrameAck | 收 | 发（仅对已消费的 seq） |

**不变量**：Provider 绝不写 `CONSUMING` 的 slot；Host 绝不读 `WRITING` 的 slot；`READY` 的所有权只通过 Host 的原子取得转移。

## 3. latest-wins：Provider 本地 pending（不加锁、不阻塞）

SDK 维护每实例：`pending`（最新待写帧：seq、BGRA 拷贝或直接生成到 pending 位图、dirty rects、hits）以及当前拥有的 slot 集合。`commit()` 的流程：

```mermaid
flowchart TB
    A["commit(): 生成新帧（seq=n+1）"] --> B{"存在 state==FREE 的 slot？"}
    B -->|"有"| C["取该 slot：写像素/header → state=READY(seq)"]
    C --> D["发 FrameUpdate(instance_id, seq, …)"]
    D --> E["若旧 pending 存在则丢弃（已被更新帧取代）"]
    B -->|"没有（两个都非 FREE）"| F["用新帧替换本地 pending；丢弃旧 pending"]
    F --> G["立即返回（不阻塞调度线程）"]
    H["收到 FrameAck / 观察到 slot==FREE"] --> I{"pending 非空？"}
    I -->|"是"| C
```

- **Host 侧**：每次合成周期对每实例扫描所有 slot，取 `seq` 最大的 `READY`；其余 `READY` 直接 `READY → FREE`（一步 CAS，无观察者需要的中间状态）；选中的 `→ CONSUMING` 消费，完成后 `FREE` + `FrameAck`。
- **Provider 侧**：`commit()` 不等待 Host；若没有 FREE slot，只保留**最新** pending（旧 pending 直接丢弃）。收到 `FrameAck` 或下次周期检查到 slot 为 FREE 时，把 pending 写出。
- **为什么不让 Provider 覆写最旧的 READY slot**：那会与 Host 正在 `CONSUMING` 读取的 slot 竞争/撕裂；把“丢弃中间帧”移到 Provider 本地 pending + Host 只消费最新 READY，语义上同样 latest-wins，且无数据竞争。
- 内存/延迟上界：待写缓冲 1 份；每实例在途最多 2 个 slot；Provider 正常路径的 `commit()` 复杂度为 $O(1)$（最多扫描 2 个 slot 状态）。

## 4. FrameAck / SUPERSEDED 的确认语义

- `FrameAck(instance_id, seq)` 只在 Host **真正消费并完成呈现**该帧后发送。
- 被跳过的旧 READY 帧（直接 `READY → FREE`）不产生 FrameAck；Provider 必须始终在写入前检查 `state == FREE`，不能等待每个 READY 都收到 Ack（否则会卡死）。
- Host 在一个合成周期内最多消费每实例 1 帧（最新者）；被跳过的旧帧直接归还。
- 若 `FrameUpdate` 通知早于 Host 消费到达，Host 只记录“有就绪帧”；消费时以 slot 状态/seq 为准，不信任消息里的数据副本。

## 5. Resize / LRU / generation

1. Host 停用旧 generation 的所有 slot：把它们标 `FREE` 前先确认没有在途消费；发 `SurfaceReleased(instance_id, generation)`。
2. Provider 收到后停止写旧映射、`UnmapViewOfFile`（等本地在途 commit 完成）、丢弃旧 pending；回控制 Ack。
3. Host 关闭旧 mapping 前等 Ack；分配新 mapping 后发 `SurfaceAllocated(instance_id, handle, generation+1, width, height, stride)`，再发 `Resize(...)`（顺序见框架 05）。
4. Provider 以 `generation` 校验所有写入；旧 generation 的迟到操作丢弃。

## 6. Keyed mutex 约定（V1 共享纹理）

- 纹理由 Host 创建：`D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX`；`IDXGIResource1::CreateSharedHandle` → `DuplicateHandle` 给 Provider → Provider 在 `ID3D11Device1::OpenSharedResource1` 打开。
- **初始 key = 0 属于 Provider（生产者）**：每次帧渲染 `AcquireSync(0, timeout)` → 渲染并 `Flush` → `ReleaseSync(1)`。
- **Host（消费者）**：`AcquireSync(1, timeout)` → 拷到 DComp 的 `IDCompositionSurface`（Spike 1 证实 DComp 不能直接吃纹理）→ `ReleaseSync(0)`。key 必须严格交替：Provider 释放到 1，Host 释放到 0。
- 超时：Host `AcquireSync(1, timeout)` 超时则跳过本帧（保留旧帧继续显示）并记告警，绝不阻塞合成线程；Provider `AcquireSync(0)` 超时则放弃该帧并记录（由 Host 的 FrameAck/重试策略处理）。
- `FrameUpdate` 在 `ReleaseSync(1)` 之后发；`FrameAck` 在 Host `ReleaseSync(0)` 之后发。
- **Spike 1 实测**：3 帧（蓝/绿/红）Host 读回与 Provider 写入一致；key 0→1 / 1→0 交替正确。
- Spike 3 待测的共享 composition surface 不经过 keyed mutex；若通过 V1 改走该路径（见框架 05 / ADR-018 更新）。

## 7. 错误边界

| 场景 | 处理 |
| --- | --- |
| `magic`/`header_version`/`generation` 不符 | Host 忽略该 slot；重新发 `SurfaceAllocated` 或进入实例错误占位。 |
| 脏矩形越界/为负 | 逐项裁剪；裁剪后为空则忽略该项；`count=0` 视为整帧。 |
| Provider 收到旧 generation 的 FrameAck | 忽略。 |
| Host 观察到所有 slot 长期非 FREE | 记告警；不阻塞合成（继续用旧帧）；重发通知或等待。 |
| 映射/句柄打开失败 | Provider 上报错误（LOG），Host 标记该实例表面失败并回退占位。 |

## 8. 实现状态（分支 `feat/frame-transport`，2026-12-20）

- 实现文件：[host/frame-transport/frame_transport.h](../../../host/frame-transport/frame_transport.h)、[frame_transport.cpp](../../../host/frame-transport/frame_transport.cpp)；CMake target `cardkit_frame_transport`；测试 [frame_transport_test.cpp](../../../host/frame-transport/tests/frame_transport_test.cpp)。
- 布局：`SlotHeader` 512 字节（`static_assert(sizeof(SlotHeader)==512)`、`offsetof(generation)==296`、`std::atomic<uint32_t>::is_always_lock_free`）；`SlotByteSize(w,h)=align_256(512+4wh)`；Host 用 `CreateFileMappingW(INVALID_HANDLE_VALUE, PAGE_READWRITE, unnamed)` 创建 2-slot 映射并初始化 `magic/header_version/generation(>=1)/width/height/state=FREE`。
- **Host 侧 API**：`HostFrameTransport::Create(width,height,generation)`、`DuplicateTo(target_process, &handle)`（`DuplicateHandle`，Provider 侧句柄值）、`AcquireLatest()`（扫描 READY 取最大 seq → CAS `READY→CONSUMING`；其他 READY 一步 CAS `READY→FREE`（无 `SUPERSEDED` 中间态），无 Ack；重试上限 16 次，单消费者设计下几乎不会触发）、`Release(slot,seq)`（校验 CONSUMING + seq → `FREE`）；`Close` 释放 view/handle。
- **Provider 侧 API**：`ProviderFrameTransport::Open(mapping_handle)`（取得重复句柄所有权，映射后关闭句柄；**Open 失败后 handle 已关闭，重试必须重新 DuplicateTo**；校验两 slot 的 header/尺寸）；`Commit(seq,bgra,row_pitch,dirty_rects,count)`：取 FREE（CAS→WRITING）→写 seq/dirty/像素→`READY(release)`；两 slot 都非 FREE 时只保留最新 pending（拷贝），返回 `kPending`；`FlushPending()`：**false 表示当下没有 FREE slot（READY/WRITING/CONSUMING 都被占），pending 保留，稍后重试（FrameAck 后/定时器），不是错误**；`has_pending()`、`last_published_seq()`。**`Commit`/`FlushPending`/`Close` 必须同一线程调用（非线程安全）；`HostFrameTransport::AcquireLatest/Release` 同样要求单消费者线程。**
- **实现约定**：`dirty_rects_count==0` 或 >16 或裁剪后为空 → 整帧；逐项裁剪到卡片尺寸并丢弃负数/空/越界项；`AcquireLatest` 的最大 seq 基于 header `seq`，不信任 `FrameUpdate`；Host 只在 `Release` 后由上层发 `FrameAck`，本库不生成 IPC 消息。
- **测试结果**：`cardkit_frame_transport_tests` **84 checks, 0 failures**；`ctest` **4/4 passed**（2026-12-20，MSVC 19.51 / Windows SDK 10.0.28000.0）。覆盖：两 slot 直接发布 + 消费/释放；latest-wins 跳过旧 READY 并归 FREE；双 slot 占满后 latest pending；FlushPending；dirty rect 裁剪/非法项/超 16 回退整帧；空 dirty_rects 整帧；重复 `Release`/错误 seq 拒绝；generation/宽高；`SlotByteSize` 边界。
- **跨进程原子 ABI（B1）**：`SlotHeader::state` 的 `std::atomic<uint32_t>` 目前依赖 MSVC 实现（布局/二进制与 `LONG` 兼容、lock-free），非 MSVC 编译器需审计后再用。
- **ValidHeader 防御（B3）**：Host 侧 `ValidHeader` 同时核对 `width/height` 与 mapping 一致；Provider `Publish` 不再重写 `width/height/generation`（Host Create 一次写入，Open 已校验；避免冗余竞争）。
- **VirtualQuery 依赖（B4）**：`Open` 的 region 大小校验依赖 `MapViewOfFile` 对单个 section 的一个 view 是连续单个 region。
- **`SlotStateAt` 仅诊断（B5）**：有并发竞争，不要用于生产决策。
- **单消费者（B7）**：`AcquireLatest` 假设单个 Host 消费者；多消费者会 CAS 竞争。
- **Resize/generation（B8）**：generation 变化时旧 mapping 失效；Host 必须发新 `SurfaceAllocated` + 新 handle，Provider 应停用旧 mapping（当前步骤尚未实现编排；见步骤 5）。
- **Backlog（C 级）**：`DuplicateTo` 可将 `FILE_MAP_ALL_ACCESS` 缩窄为 `FILE_MAP_READ | FILE_MAP_WRITE`；`Create` 的 memset 保留用于清零 reserved（placement new 覆盖所有已命名字段）。
- **本步未接**：IPC 的 `SurfaceAllocated/SurfaceReleased/FrameUpdate/FrameAck` 消息编排与 Scheduler（步骤 5）；Resize/LRU/generation 重建；V1 keyed-mutex 共享纹理；多生产者/多消费者；`AcquireLatest` 目前是轮询 API（不依赖通知）。

- **D1（slot_index advisory）**：MVP HostScheduler 不依赖 `FrameUpdate.slot_index` 消费帧；`AcquireLatest` 扫描所有 slot 的 `state/seq` 取最大 READY。Provider 仍必须上报正确的 slot_index（C++ `last_published_slot()`）；未来多 buffer/回放可能将其升级为权威字段。
