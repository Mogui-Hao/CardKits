<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# 01 — 从零做第一张卡片

目标：创建一个 `com.example.hello` 卡片，放入 `%LOCALAPPDATA%\CardKit\providers\`，运行 `host.exe` 看到一块 180×150 的彩色区域。

## 1. 目录结构
在仓库根目录创建（和 `samples/clock-python` 同级）：
```text
samples/hello-python/
  main.py
```

## 2. 写 draw 代码
`samples/hello-python/main.py`：
```python
from __future__ import annotations
import argparse
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
for _path in (REPO_ROOT / "sdk-python", REPO_ROOT / "build" / "sdk-python"):
    if _path.exists() and str(_path) not in sys.path:
        sys.path.insert(0, str(_path))

from cardkit import Canvas, ProviderRuntime

def draw(canvas: Canvas) -> None:
    canvas.clear((24, 28, 36))
    canvas.fill_rect(10, 10, 160, 60, (255, 180, 0), radius=12)
    canvas.text(20, 22, "Hello, CardKit!", 22, (24, 28, 36))

def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--pipe-name", required=True)
    parser.add_argument("--connect-token", required=True)
    parser.add_argument("--duration", type=float, default=None)
    args = parser.parse_args()
    ProviderRuntime(args.pipe_name, args.connect_token, ["com.example.hello"], draw,
                    max_seconds=args.duration).run()
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
```

`draw(canvas)` 每次需要重画时被调用；`ProviderRuntime.run()` 负责连接、握手、收消息、Ack、heartbeat、提交帧。

## 3. manifest
CardKit 用 manifest 描述“怎么拉起这个 Provider”。复制现有 `%LOCALAPPDATA%\CardKit\providers\clock.json` 改一份 `hello.json`，或用下面的 PowerShell（替换 `<REPO>` 与 `<PYTHON_MINI>` 为绝对路径）：
```json
{
  "card_type": "com.example.hello",
  "exe": "<PYTHON_MINI>\\python.exe",
  "args": ["<REPO>\\samples\\hello-python\\main.py"],
  "appcontainer_name": "cardkit.hello",
  "allowed_dirs": [
    {"path": "<PYTHON_MINI>", "access": "RX"},
    {"path": "<REPO>\\sdk-python", "access": "RX"},
    {"path": "<REPO>\\samples\\hello-python", "access": "RX"}
  ],
  "writable_dirs": [{"path": "%LOCALAPPDATA%\\CardKit\\writable", "access": "M"}]
}
```
把这段 JSON 存到 `%LOCALAPPDATA%\CardKit\providers\hello.json`（`writable_dirs` 的 `%LOCALAPPDATA%` 请替换成实际绝对路径，例如 `C:\Users\you\AppData\Local\CardKit\writable`）。`tools/setup-samples.ps1` 是自动生成 clock/weather manifest 的参考。

> 安全：`allowed_dirs` 是 AppContainer 可读目录，`writable_dirs` 是可写目录；不要把整个磁盘放进去。exe 必须是 `python-mini\python.exe`（有有效签名），否则默认 warn 策略会在终端要求确认。

## 4. 放好 manifest 并运行 host
```powershell
# 建议先移除 clock/weather 的 manifest，或加大窗口避免新卡位于窗口外：
.\build\host\Release\cardkit-host.exe --width 420 --height 360 --duration 10
```
默认 manifest 目录是 `%LOCALAPPDATA%\CardKit\providers\`；默认 layout 是 `%LOCALAPPDATA%\CardKit\layout.json`。

新实例的位置由 GridLayout 决定：
$$x = origin_x + (i \bmod columns)\,(cell\_width + gap\_x),\quad y = origin_y + \left\lfloor i/columns\right\rfloor\,(cell\_height + gap\_y)$$
默认 `origin=(20,20), columns=2, cell=180×150, gap=20`：第 0 张在 `(20,20)`，第 1 张在 `(220,20)`，第 2 张在 `(20,190)`。

## 5. 验收
- 终端输出 `CardKit host running: 1 cards, window 420x360`；
- 窗口中 `(20,20)` 起出现 180×150 深色卡片，顶部黄色圆角条里写着 `Hello, CardKit!`；
- `Frames copied to compositor:` 在 `--duration 10` 结束时大于 0；
- 再次运行 host 不报错（layout.json 记住位置）；删除 layout 文件则重新按 GridLayout 放置。

## 流程图
```mermaid
flowchart LR
  A[hello.json in providers] --> B[ManifestStore::Scan]
  B --> C[HostStartup loads layout.json]
  C --> D[StartProviderFromManifestChecked]
  D --> E[AppContainer python-mini runs main.py]
  E --> F[ProviderRuntime connect/stream]
  F --> G[Compositor shows Hello card]
```

下一步：[02 Canvas 绘制](02-canvas-drawing.md)。
