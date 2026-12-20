# SPDX-License-Identifier: MIT
"""Clock sample provider (Python, Pillow Canvas) for CardKit MVP step 7."""
from __future__ import annotations

import argparse
import os
import sys
import time
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
for _path in (REPO_ROOT / 'sdk-python', REPO_ROOT / 'build' / 'sdk-python'):
    if _path.exists() and str(_path) not in sys.path:
        sys.path.insert(0, str(_path))

from cardkit import ProviderRuntime

BG = (24, 28, 36, 255)


def draw(canvas) -> None:
    canvas.clear(BG)
    canvas.fill_rect(0, 0, canvas.width, 4, (80, 160, 255, 255))
    now = time.localtime()
    canvas.text(10, 26, time.strftime('%H:%M:%S', now), size=27, color=(255, 255, 255, 255))
    canvas.text(10, 92, time.strftime('%Y-%m-%d', now), size=14, color=(160, 180, 200, 255))


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument('--pipe-name', default=os.environ.get('CARDKIT_PIPE_NAME', ''))
    parser.add_argument('--connect-token', default=os.environ.get('CARDKIT_CONNECT_TOKEN', ''))
    parser.add_argument('--duration', type=float, default=0.0, help='0 = run until Host closes')
    args = parser.parse_args()
    if not args.pipe_name or not args.connect_token:
        parser.error('--pipe-name and --connect-token (or CARDKIT_PIPE_NAME/CARDKIT_CONNECT_TOKEN) are required')
    runtime = ProviderRuntime(args.pipe_name, args.connect_token, ['com.example.clock'], draw,
                              tick_seconds=1.0, max_seconds=(args.duration or None))
    runtime.run()
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
