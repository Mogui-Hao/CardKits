# SPDX-License-Identifier: MIT
"""Canvas API (Pillow backend) for the CardKit Python SDK (step 6 skeleton).

The backend-agnostic surface is documented in docs/details/sdk/canvas-api.md.
Pillow draws in RGBA; commit() uses cardkit's pybind11 native helper to produce premultiplied BGRA.
"""
from __future__ import annotations

from dataclasses import dataclass
from typing import Iterable, Sequence, Union

from PIL import Image, ImageDraw, ImageFont

try:  # built native module (cardkit_python_native -> sdk-python/cardkit/_native*.pyd)
    from . import _native
except ImportError:  # pragma: no cover - only when native module was not built
    _native = None

Color = Union[Sequence[int], str]


def normalize_color(color: Color, alpha: int | None = None) -> tuple[int, int, int, int]:
    """Accept (r,g,b), (r,g,b,a) or '#RRGGBB'/'#RRGGBBAA'. Components are 0..255."""
    if isinstance(color, str):
        value = color.strip()
        if value.startswith('#'):
            value = value[1:]
        if len(value) == 6:
            value += 'FF'
        if len(value) != 8:
            raise ValueError('color must be #RRGGBB or #RRGGBBAA')
        try:
            return tuple(int(value[i:i + 2], 16) for i in range(0, 8, 2))  # type: ignore[return-value]
        except ValueError as exc:
            raise ValueError('invalid hex color') from exc
    values = list(color)
    if len(values) == 3:
        values.append(255)
    if len(values) != 4:
        raise ValueError('color must be (r,g,b), (r,g,b,a) or hex')
    out = tuple(int(v) for v in values)
    if any(v < 0 or v > 255 for v in out):
        raise ValueError('color components must be in 0..255')
    if alpha is not None:
        if not 0 <= alpha <= 255:
            raise ValueError('alpha must be in 0..255')
        return (out[0], out[1], out[2], int(alpha))
    return out  # type: ignore[return-value]


@dataclass(frozen=True)
class Frame:
    """Immutable frame snapshot: premultiplied BGRA pixels, width*height*4 bytes."""
    width: int
    height: int
    bgra: bytes


class Canvas:
    """Pillow-backed Canvas. Coordinates and sizes are device pixels; origin is top-left."""

    def __init__(self, width: int, height: int):
        if width <= 0 or height <= 0:
            raise ValueError('canvas dimensions must be positive')
        self._width = int(width)
        self._height = int(height)
        self._image = Image.new('RGBA', (self._width, self._height), (0, 0, 0, 0))
        self._draw = ImageDraw.Draw(self._image)

    @property
    def width(self) -> int:
        return self._width

    @property
    def height(self) -> int:
        return self._height

    def clear(self, color: Color = (0, 0, 0, 0)) -> 'Canvas':
        """Replace every pixel with color; returns self for chaining."""
        self._image.paste(normalize_color(color), (0, 0, self._width, self._height))
        self._draw = ImageDraw.Draw(self._image)
        return self

    def fill_rect(self, x: int, y: int, w: int, h: int, color: Color, radius: int = 0) -> 'Canvas':
        """Fill a rectangle. Rect is clipped by Pillow; radius is optional rounded corners."""
        if w <= 0 or h <= 0:
            return self
        rgba = normalize_color(color)
        box = (int(x), int(y), int(x) + int(w) - 1, int(y) + int(h) - 1)
        if radius and radius > 0:
            self._draw.rounded_rectangle(box, radius=int(radius), fill=rgba)
        else:
            self._draw.rectangle(box, fill=rgba)
        return self

    def text(self, x: int, y: int, text: str, size: int = 20, color: Color = (255, 255, 255, 255),
             anchor: str = 'la', font_path: str | None = None) -> 'Canvas':
        """Draw one line of text with Pillow's TrueType (arrow) font or Pillow's default font."""
        if font_path:
            font = ImageFont.truetype(font_path, int(size))
        else:
            try:
                font = ImageFont.load_default(size=int(size))
            except TypeError:  # older Pillow
                font = ImageFont.load_default()
        self._draw.text((int(x), int(y)), str(text), fill=normalize_color(color), font=font, anchor=anchor)
        return self

    def image(self, x: int, y: int, source: Union[str, bytes, Image.Image],
              w: int | None = None, h: int | None = None) -> 'Canvas':
        """Paste an RGBA image (path, encoded bytes, or PIL.Image) at (x,y), respecting its alpha."""
        if isinstance(source, Image.Image):
            overlay = source.convert('RGBA')
        elif isinstance(source, (bytes, bytearray)):
            from io import BytesIO
            overlay = Image.open(BytesIO(source)).convert('RGBA')
        else:
            overlay = Image.open(source).convert('RGBA')
        if w is not None or h is not None:
            target_w = int(w) if w is not None else overlay.width
            target_h = int(h) if h is not None else overlay.height
            overlay = overlay.resize((target_w, target_h), Image.Resampling.LANCZOS)
        self._image.alpha_composite(overlay, dest=(int(x), int(y)))
        self._draw = ImageDraw.Draw(self._image)
        return self

    def commit(self) -> Frame:
        """Freeze the current image into a premultiplied BGRA frame (native pybind11 helper)."""
        if _native is None:
            raise RuntimeError('cardkit._native is not built; build cardkit_python_native and add its directory to PYTHONPATH')
        bgra = _native.premultiply_bgra(self._image.tobytes(), self._width, self._height)
        return Frame(self._width, self._height, bgra)

