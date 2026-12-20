<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# 06 · 布局引擎与坐标系统

> 层级：**框架层**。描述布局引擎的职责、坐标空间、输入输出与与调度/持久化的边界；网格算法、常量、冲突规则见 `docs/details/host/layout-grid.md`、`docs/details/algorithms/dpi-conversion.md`。

## 1. 职责

布局引擎是 Host 的位置权威的实现：

- 维护每块显示器的布局空间（MVP 只有主显示器）与已占用网格单元；
- 在 Provider 声明的尺寸档位（`sizes`）约束下决定每张卡片的放置位置与大小；
- 响应 `cardkit-cli add/remove/move` 等管理命令，做冲突检测/吸附/自动补位；
- 计算实例的物理像素矩形与 DPI，输出给 Compositor/InputRouter，并向 Provider 下发 `Resize(size_class, pixel_size, dpi)`；
- 持久化 `LayoutSnapshot`（`layout.json`），启动恢复；
- 提供显示器/DPI 变化时的重排计算（V1 多屏）。

不负责：窗口/visual 创建（Compositor）、帧内容、输入命中测试（InputRouter 使用布局结果）、KV。

## 2. 可插拔策略

| 策略 | 状态 | 说明 |
| --- | --- | --- |
| **网格布局（默认）** | MVP | 卡片占 $w\times h$ 个网格单元（SizeClass，如 2×2、2×4、4×4）；吸附/冲突检测/自动补位；布局快照以单元坐标表示。 |
| 自由定位 | 以后 | 绝对坐标 + 层级；不与网格混用时需要单独快照格式。 |
| 列表/边栏布局 | 以后 | 线性排列；同一个 `LayoutStrategy` 接口的实现。 |

布局策略是实现同一接口的可替换模块：输入实例表 + 显示器信息 + 命令，输出位置表/冲突结果。**Provider 只声明支持的尺寸档位，不参与位置决策**（Provider 只在收到 `Resize` 后按给定 `pixel_size` 画）。

## 3. 坐标空间

```mermaid
flowchart LR
    MON["显示器物理像素<br/>HostWindow client 区（全屏）"] -->|"÷ scale（DPI/96）"| DIP["显示器 DIP 空间<br/>布局网格坐标系"]
    DIP -->|"× scale + 取整"| MON2["卡片物理矩形<br/>（Compositor visual offset/size）"]
    MON2 -->|"减去卡片原点"| LOCAL["卡片本地物理像素<br/>Provider 帧 / dirty_rect / HitRegion / Event.local_xy"]
    INP["屏幕输入点（物理像素）"] -->|"减去卡片原点"| LOCAL
```

定义（$\text{dpi}$ 为所在显示器的有效 DPI，$\text{scale} = \text{dpi}/96$）：

$$
\text{pixel\_size} = \text{round}\big(\text{dip\_size} \times \frac{\text{dpi}}{96}\big),\qquad \text{scale} = \frac{\text{dpi}}{96}
$$

$$
\text{card\_origin}_{\text{screen}} = \text{monitor\_origin} + \text{visual\_offset},\qquad \text{local\_xy} = \text{screen\_xy} - \text{card\_origin}_{\text{screen}}
$$

- **显示器物理像素空间**：HostWindow 覆盖整个显示器；DComp root visual 坐标即该显示器物理像素（每个显示器独立 HostWindow / DComp 设备，避免跨屏 DIP 换算）。
- **布局 DIP 空间**：网格列/行/单元、内边距等用 DIP 定义；`LayoutSnapshot` 存单元格坐标与尺寸档位，不存物理像素（DPI 变化后可重算）。
- **卡片本地物理像素空间**：Provider 唯一可见的坐标空间；帧像素、`dirty_rects`、HitRegion、`Event.local_xy` 都在此空间。
- **MVP**：只实现主显示器的一个 HostWindow；多屏与 Per-Monitor V2 在 V1 实现（公式与边界见细节文档）。

网格容量（示意）：

$$
\text{cols} = \left\lfloor \frac{W_{\text{avail,DIP}}}{u} \right\rfloor,\qquad \text{rows} = \left\lfloor \frac{H_{\text{avail,DIP}}}{u} \right\rfloor
$$

其中 $u$ 为单元尺寸（DIP），$W_{\text{avail,DIP}},H_{\text{avail,DIP}}$ 为扣除边距/预留后的可用布局区域；实际参数与取整规则放 `docs/details/host/layout-grid.md`。

## 4. 数据流

```mermaid
flowchart TB
    MAN["manifest sizes[]"] --> LAY["Layout Engine"]
    SNAP["layout.json（LayoutSnapshot）"] --> LAY
    CMD["CLI add/remove/move<br/>（MVP）；管理 UI（V2）"] --> LAY
    MONI["MonitorInfo / DPI"] --> LAY
    REG["Registry / CardInstance"] <--> LAY
    LAY -->|"实例矩形（visual offset/size）+ z 序"| COMP["Compositor"]
    LAY -->|"实例矩形/命中判定数据"| INP["InputRouter"]
    LAY -->|"Resize(size_class, pixel_size, dpi)"| SCH["Scheduler → Provider"]
    LAY -->|"新快照"| STORE["Store：原子写 layout.json"]
```

### 4.1 启动恢复

1. `Store` 读 `%LOCALAPPDATA%\CardKit\layout.json`（可能缺失/损坏 → 空布局或备份坏文件后以默认启动）。
2. Layout 校验每条记录的 `card_type` 是否存在 manifest、size 是否在 `sizes[]` 内、单元是否在网格范围/互不重叠；非法项按细节文档规则处理（拒绝/吸附/标记）。
3. 对合法实例输出矩形 → Registry 建立实例（`instance_id` 保留）→ Scheduler 在 Provider 就绪后发 `CreateInstance`。
4. 之后布局变更先写快照（或同一事务内）再下发命令；崩溃后可从快照恢复。

### 4.2 添加/移动/缩放

```mermaid
sequenceDiagram
    autonumber
    participant C as cardkit-cli / 用户
    participant L as Layout Engine
    participant R as Registry/Store
    participant S as Scheduler
    participant P as Provider
    C->>L: add(card_type, size, cell) 或 move/resize
    L->>L: 校验 sizes[]/边界/占用；分配 instance_id（仅 add）
    alt 合法
        L->>R: 更新实例 + 原子写 layout.json
        L->>S: 新矩形/尺寸档位
        S->>P: CreateInstance（add）或 Resize(size_class, pixel_size, dpi)
        S->>S: 更新 HitMap 区域/合成位置
    else 冲突/非法
        L-->>C: 拒绝或吸附最近空位（规则见细节文档）
    end
```

- **尺寸档位**：Provider 在 manifest 声明 `sizes`（如 `[[2,2],[2,4],[4,4]]`）；Layout 只在档位内 resize，超档位拒绝或最近邻吸附。
- **resize 流程**：Layout 决定新档位 → Scheduler 协调 FrameTransport 回收/重分配表面（见 05）→ 发 `Resize` → Provider `on_resize` 重绘 → 接受新帧。
- **Provider 不参与位置决策**：它只接收最终 `Resize` 与新 `pixel_size`。

## 5. 与 Registry/持久化的边界

- `CardInstance` 的权威表在 Registry；Layout 读写位置字段并产生位置变更，不拥有 KV/生命周期。
- `LayoutSnapshot` 包含每个实例的 `instance_id`、`card_type`、占用单元格位置与尺寸档位（具体 schema 放细节文档）；布局写盘由 Store 以“临时文件 + 原子替换”完成，不得部分写入。
- 位置变化不改 `instance_id`；删除实例需同步删除对应布局槽与 KV（KV 清理策略见细节文档）。

## 6. 失败与边界条件

| 场景 | 行为 |
| --- | --- |
| `layout.json` 缺失 | 以空布局启动；可用 CLI 添加实例。 |
| `layout.json` 损坏 | 另存坏文件；以空/默认布局启动并记录错误；不覆盖用户唯一副本。 |
| 记录指向的 card_type 无 manifest | 跳过该实例并记录日志；其余实例正常恢复。 |
| 记录尺寸不在当前 manifest sizes[] | 按细节文档：降至最近受支持档位或拒绝该实例并记录。 |
| 位置越界/与桌面图标冲突（V1 图标避让） | 重新吸附最近空位或拒绝；MVP 不做图标避让。 |
| 布局变化导致 resize | 走 FrameTransport 表面回收/重分配与 `Resize` 时序，Provider 只收最终结果。 |
| 显示器拔插/DPI 变化（V1） | 重算受影响显示器的布局与 `pixel_size`，下发 `Resize`；其他显示器不受影响。 |

> 细节文档待补：`docs/details/host/layout-grid.md`（算法/占用表/吸附规则/快照 schema）、`docs/details/algorithms/dpi-conversion.md`、`docs/details/host/input-hitmap.md`。
