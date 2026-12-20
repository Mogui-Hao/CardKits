# SPDX-License-Identifier: MIT
"""Weather sample provider (Python, Pillow Canvas), Event-driven refresh button."""
from __future__ import annotations

import argparse
import os
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
for _path in (REPO_ROOT / 'sdk-python', REPO_ROOT / 'build' / 'sdk-python'):
    if _path.exists() and str(_path) not in sys.path:
        sys.path.insert(0, str(_path))

from cardkit import Cursor, EventType, HitKind, ProviderRuntime

STATE = {'temperature': 22}


def draw(canvas) -> None:
    canvas.clear((20, 40, 70, 255))
    canvas.text(10, 12, f"{STATE['temperature']}\u00b0C", size=30, color=(255, 255, 255, 255))
    canvas.text(10, 58, 'Shanghai', size=14, color=(170, 200, 230, 255))
    canvas.fill_rect(10, 95, 86, 36, (50, 120, 200, 255), radius=6)
    canvas.text(24, 104, 'Refresh', size=14, color=(255, 255, 255, 255))


def hits() -> list:
    # Button rect in card-local physical pixels; id=1 is used by on_event below.
    return [{'id': 1, 'x': 10, 'y': 95, 'w': 86, 'h': 36, 'kind': HitKind.TAP, 'pass_through': False, 'cursor': Cursor.HAND}]


def on_event(msg: dict) -> bool:
    # Host Event hit_id is assigned by the card's HitRegion; MVP test/host may tap button (0,0,180,150) with id=1.
    if msg.get('event_type') == EventType.TAP and msg.get('hit_id') == 1:
        STATE['temperature'] = 24 if STATE['temperature'] == 22 else 22
        return True
    return False


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument('--pipe-name', default=os.environ.get('CARDKIT_PIPE_NAME', ''))
    parser.add_argument('--connect-token', default=os.environ.get('CARDKIT_CONNECT_TOKEN', ''))
    parser.add_argument('--duration', type=float, default=0.0)
    args = parser.parse_args()
    if not args.pipe_name or not args.connect_token:
        parser.error('--pipe-name and --connect-token (or CARDKIT_PIPE_NAME/CARDKIT_CONNECT_TOKEN) are required')
    runtime = ProviderRuntime(args.pipe_name, args.connect_token, ['com.example.weather'], draw,
                              tick_seconds=None, max_seconds=(args.duration or None), on_event=on_event, hits=hits)
    runtime.run()
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
