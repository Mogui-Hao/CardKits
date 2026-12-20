<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# 03 — Hit regions 与点击事件

## 声明命中区域
`ProviderRuntime(..., hits=hits)` 在每次成功发布帧时调用 `hits()`；返回值是 list[dict]，每个 dict：
| 字段 | 类型 | 说明 |
| --- | --- | --- |
| `id` | int | 命中编号，事件里回传 |
| `x`,`y`,`w`,`h` | int | 相对卡片左上角的矩形（像素） |
| `kind` | `HitKind` 或 int | `TAP=1`、`PRESS=2`、`DRAG=3`、`HOVER=4` |
| `pass_through` | bool（可选） | 是否穿透（默认 false） |
| `cursor` | `Cursor` 或 int（可选） | `HAND=2`、`TEXT=3` 等 |

Host 把鼠标事件按 hit region 转成 `event` 消息；你的 `on_event(msg)` 处理：
```python
from cardkit import EventType, HitKind, Cursor
def hits():
    return [{"id": 1, "x": 10, "y": 95, "w": 86, "h": 36, "kind": HitKind.TAP, "cursor": Cursor.HAND}]

def on_event(msg: dict) -> bool:
    if msg.get("event_type") == EventType.TAP and msg.get("hit_id") == 1:
        state["count"] += 1
        return True  # True => runtime 调用 draw(canvas) 并发布新帧
    return False
```
`event` 消息字段：`instance_id, event_type, hit_id, local_x, local_y, modifiers`。`local_x/local_y` 是相对卡片左上角的像素坐标。

## 完整可运行示例（计数器按钮）
`samples/hello-python/main.py`：
```python
from __future__ import annotations
import argparse, sys
from pathlib import Path
REPO_ROOT = Path(__file__).resolve().parents[2]
for _p in (REPO_ROOT / "sdk-python", REPO_ROOT / "build" / "sdk-python"):
    if _p.exists() and str(_p) not in sys.path: sys.path.insert(0, str(_p))
from cardkit import Canvas, Cursor, EventType, HitKind, ProviderRuntime

state = {"count": 0}

def hits():
    return [{"id": 1, "x": 20, "y": 88, "w": 140, "h": 44, "kind": HitKind.TAP, "cursor": Cursor.HAND}]

def draw(canvas: Canvas) -> None:
    canvas.clear((24, 28, 36))
    canvas.text(20, 20, "Clicks: " + str(state["count"]), 24)
    canvas.fill_rect(20, 88, 140, 44, (250, 204, 21), radius=10)
    canvas.text(64, 98, "+1", 24, (20, 20, 20))

def on_event(msg: dict) -> bool:
    if msg.get("event_type") == EventType.TAP and msg.get("hit_id") == 1:
        state["count"] += 1
        return True
    return False

def main() -> int:
    p = argparse.ArgumentParser(); p.add_argument("--pipe-name", required=True); p.add_argument("--connect-token", required=True); p.add_argument("--duration", type=float, default=None)
    a = p.parse_args()
    ProviderRuntime(a.pipe_name, a.connect_token, ["com.example.hello"], draw,
                    max_seconds=a.duration, on_event=on_event, hits=hits).run()
    return 0
if __name__ == "__main__": raise SystemExit(main())
```
manifest 用 `com.example.hello`、`allowed_dirs` 含 `sdk-python`、样例目录。运行 host 后点击黄色 `+1` 按钮：左上文本应从 `Clicks: 0` 变成 `Clicks: 1` 等。

## 流程
```mermaid
sequenceDiagram
    participant H as Host Scheduler/Compositor
    participant P as ProviderRuntime
    H->>P: event (event_type, hit_id, local_x, local_y, modifiers)
    P->>P: on_event(msg) -> bool
    alt 返回 True
        P->>P: draw(canvas) + commit
        P->>H: FrameUpdate(seq, slot, hits)
        H->>H: UpdateCardBGRA（新帧可见）
    end
    H-->>P: FrameAck
```

注意：`hits()` 的矩形必须与绘制布局一致；修改布局时一起改 hits。`on_event` 返回 `True` 才会重画并发布新帧；返回 `False` 只确认事件。

下一步：[04 定时更新](04-timer-updates.md)。
