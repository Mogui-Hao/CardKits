<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# 02 — Canvas 绘制详解

`Canvas` 是 Pillow 后端、设备像素坐标（左上角为原点，x 向右，y 向下）。所有修改方法都返回 `self`，可链式调用。

| 方法 | 默认值 | 说明 |
| --- | --- | --- |
| `clear(color=(0,0,0,0))` | 透明 | 填满整张画布 |
| `fill_rect(x,y,w,h,color,radius=0)` | — | 填充矩形；`radius>0` 圆角；`w/h<=0` 空操作 |
| `text(x,y,text,size=20,color=(255,255,255,255),anchor='la',font_path=None)` | 见左 | Pillow 字体；无 font_path 时用 `ImageFont.load_default(size)` |
| `image(x,y,source,w=None,h=None)` | — | source 为路径 / 编码 bytes / PIL Image；按 alpha 合成，可缩放 |
| `commit()` | — | 把当前 Pillow RGBA 图像冻结成 `Frame(width,height,bgra)` |

颜色可用 `(r,g,b)`、`(r,g,b,a)` 或 `'#RRGGBB'` / `'#RRGGBBAA'`，分量 0..255（见 `normalize_color`）。

## 完整可运行示例
`samples/hello-python/main.py`（在 01 基础上改写 draw）：
```python
from __future__ import annotations
import argparse, sys
from pathlib import Path
REPO_ROOT = Path(__file__).resolve().parents[2]
for _p in (REPO_ROOT / "sdk-python", REPO_ROOT / "build" / "sdk-python"):
    if _p.exists() and str(_p) not in sys.path: sys.path.insert(0, str(_p))
from cardkit import Canvas, ProviderRuntime

def draw(canvas: Canvas) -> None:
    canvas.clear("#181C24")
    canvas.fill_rect(8, 8, 164, 134, "#202A3A", radius=10)
    canvas.fill_rect(16, 68, 148, 2, "#465A78")
    canvas.text(16, 14, "Canvas demo", 20, "#FFE08A")
    canvas.fill_rect(16, 78, 44, 28, "#4CC38A", radius=6)
    canvas.text(24, 82, "OK", 16, "#101820")
    # 用内置 PIL 图像作为 alpha 叠加示例（不依赖外部文件）：
    from PIL import Image
    badge = Image.new("RGBA", (28, 28), (0, 0, 0, 0))
    from PIL import ImageDraw
    ImageDraw.Draw(badge).ellipse((1, 1, 26, 26), fill=(255, 90, 90, 220))
    canvas.image(130, 112, badge)

def main() -> int:
    import argparse
    p = argparse.ArgumentParser(); p.add_argument("--pipe-name", required=True); p.add_argument("--connect-token", required=True); p.add_argument("--duration", type=float, default=None)
    a = p.parse_args()
    ProviderRuntime(a.pipe_name, a.connect_token, ["com.example.hello"], draw, max_seconds=a.duration).run()
    return 0
if __name__ == "__main__": raise SystemExit(main())
```
manifest 的 `card_type` 用 `com.example.hello`，`allowed_dirs` 必须包含 `sdk-python`、`sdk-python\cardkit`（编译后的 native 模块在 package 内）和样例目录。重新运行 `cardkit-host.exe --duration 10`。

## 坐标与像素
画布大小由 Host 的 `surface_allocated.width/height` 决定（默认卡片 180×150）。矩形覆盖闭区间：
$$x\in[x_0,x_0+w-1],\quad y\in[y_0,y_0+h-1]$$
文字 `anchor='la'` 表示 left-ascender；换成 `'mm'` 可居中。像素坐标是整数；越界由 Pillow 裁剪。

## 颜色与 premultiplied BGRA
Pillow 在 RGBA (straight alpha) 空间绘制；`commit()` 通过 `_native.premultiply_bgra` 转为 Windows DComp 需要的 **预乘 BGRA**：
$$B' = \left\lfloor B \cdot A / 255 \right\rfloor,\quad G' = \left\lfloor G \cdot A / 255 \right\rfloor,\quad R' = \left\lfloor R \cdot A / 255 \right\rfloor,\quad A'=A$$
字节顺序为 `B,G,R,A`。因此 `clear((0,0,0,0))` 是完全透明；直接用 DComp 的透明背景即可看到后面的桌面。`Canvas.commit()` 返回 `Frame(width, height, bgra)`，`bgra` 长度必须恰好 `width*height*4`（否则 native 返回 error/pending 不会变成帧）。

## 验收
运行 `cardkit-host.exe --duration 10`：应看到深蓝灰卡片、顶行浅黄色 `Canvas demo`、一条分隔线、绿色 `OK` 按钮块，右下角有半透明红色圆形叠加。若看不到，按 [05 调试](05-debugging.md) 查看 `CARDKIT_PROVIDER_LOG_DIR` 的 Provider 日志。

下一步：[03 点击区域](03-hit-regions.md)。
