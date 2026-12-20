<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# 04 — 定时更新、request_update、visible 与 latest-wins

## tick_seconds（本地定时）
`ProviderRuntime(..., tick_seconds=1.0)`：事件循环在没有消息时检查 `time.monotonic()`；距上次 tick 超过 `tick_seconds` 就调用 `draw(canvas)` 并发布新帧。适合时钟等简单卡片。

## Host 的 RequestUpdate
Host 也可以发送 `request_update`（字段 `instance_id, reason`）；`ProviderRuntime` 收到后自动 Ack，然后 `draw(canvas)` + 发布。`reason` 枚举（`UpdateReason`，见 proto）：1=TICK、2=USER、3=VISIBLE。

## visible 语义
Host 发送 `visible` 消息（字段 `instance_id, visible`）：
- `visible: false`：暂停；不重画、不发布；
- `visible: true`：重画并发布一帧。

## pending/latest-wins
共享内存只有 2 个 slot。若两帧已满（Host 还没 FrameAck），`ProviderFrameTransport.commit(seq, bgra)` 返回 `1`（pending），C++ 用 **latest-wins** 保留最新待发帧、丢弃更早的 pending；收到 `frame_ack`（字段 `instance_id, frame_seq`）时 `_flush_pending()` 尝试把 pending 写入空闲 slot 并发送 `FrameUpdate`。`ProviderRuntime` 的 `pending_seq` 只在被 frame_ack 确认后清空；直接再次 commit 新帧会覆盖旧的 pending。

$$pending\_seq = \text{最新一次 commit 的 seq};\qquad \text{旧 pending 被新帧覆盖（latest-wins）}$$

## 完整可运行示例（每秒更新 + 点击暂停切换）
`samples/hello-python/main.py`：
```python
from __future__ import annotations
import argparse, sys, time
from pathlib import Path
REPO_ROOT = Path(__file__).resolve().parents[2]
for _p in (REPO_ROOT / "sdk-python", REPO_ROOT / "build" / "sdk-python"):
    if _p.exists() and str(_p) not in sys.path: sys.path.insert(0, str(_p))
from cardkit import Canvas, EventType, HitKind, ProviderRuntime

state = {"seconds": 0, "paused": False, "_last": time.monotonic()}

def hits():
    return [{"id": 2, "x": 20, "y": 80, "w": 140, "h": 40, "kind": HitKind.TAP}]

def draw(canvas: Canvas) -> None:
    canvas.clear((24, 28, 36))
    canvas.text(20, 20, f"{state['seconds']}s", 28)
    canvas.text(20, 84, "Resume" if state["paused"] else "Pause", 20, (250, 204, 21))

def on_event(msg: dict) -> bool:
    if msg.get("event_type") == EventType.TAP and msg.get("hit_id") == 2:
        state["paused"] = not state["paused"]
        return True
    return False

def main() -> int:
    p = argparse.ArgumentParser(); p.add_argument("--pipe-name", required=True); p.add_argument("--connect-token", required=True); p.add_argument("--duration", type=float, default=None)
    a = p.parse_args()
    # tick_seconds=1.0：每秒重画；max_seconds 控制示例退出（生产可省略）
    ProviderRuntime(a.pipe_name, a.connect_token, ["com.example.hello"], draw,
                    tick_seconds=1.0, max_seconds=a.duration, on_event=on_event, hits=hits).run()
    return 0
if __name__ == "__main__": raise SystemExit(main())
```
（示例中 `paused` 仅切换按钮文字；若需真正暂停定时器，可在 `on_event` 里设置 `runtime.tick_seconds = None`，或用 visible 语义由 Host 控制。）

## 验收
运行 host 后数字每秒递增；点击 Pause 文本切换为 Resume。快速连续点击时若出现 pending，Host 在 FrameAck 后只显示最新帧（不会把旧帧重新翻出来）。

```mermaid
sequenceDiagram
    participant P as ProviderRuntime
    participant T as FrameTransport
    participant H as HostScheduler
    P->>T: commit(seq1) -> 0 published
    P->>H: FrameUpdate(seq1, slot0)
    P->>T: commit(seq2) -> 1 pending
    H-->>P: FrameAck(seq1)
    P->>T: flush_pending() -> published(seq2)
    P->>H: FrameUpdate(seq2, slot1)
```

下一步：[05 调试](05-debugging.md)。
