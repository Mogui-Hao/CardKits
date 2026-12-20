# SPDX-License-Identifier: MIT
"""CardKit Python SDK public enum values (mirrors proto/cardkit.proto)."""
from __future__ import annotations

from enum import IntEnum


class EventType(IntEnum):
    """Numeric event_type values in the event message dictionary."""
    UNKNOWN = 0
    TAP = 1
    PRESS = 2
    RELEASE = 3
    HOVER_ENTER = 4
    HOVER_LEAVE = 5
    HOVER_MOVE = 6


class HitKind(IntEnum):
    """Numeric kind values accepted by hits() dicts."""
    UNKNOWN = 0
    TAP = 1
    PRESS = 2
    DRAG = 3
    HOVER = 4


class Cursor(IntEnum):
    """Numeric cursor values accepted by hits() dicts."""
    UNKNOWN = 0
    DEFAULT = 1
    HAND = 2
    TEXT = 3
    WAIT = 4
    CROSS = 5
    PROHIBIT = 6
    RESIZE_NS = 7
    RESIZE_EW = 8
