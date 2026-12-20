# SPDX-License-Identifier: MIT
"""Minimal Python Provider event loop (step 7): ProviderChannel + ProviderFrameTransport + Canvas."""
from __future__ import annotations

import time
from typing import Callable, Optional, Sequence

from .canvas import Canvas

try:
    from . import _native
except ImportError as exc:  # pragma: no cover
    _native = None
    _native_import_error = exc

# Values of SlotState/EventType as defined by proto/frame-transport (integers cross the binding).
SLOT_READY = 2
EVENT_TAP = 1


class ProviderRuntime:
    """Single-instance Provider event loop.

    The Host drives TICK via RequestUpdate (or the app may pass tick_seconds for a local timer in
    this MVP harness). Incoming Host messages that need Ack are acknowledged automatically.
    """

    def __init__(self, pipe_name: str, connect_token: str, card_types: Sequence[str], draw: Callable[[Canvas], None],
                 tick_seconds: Optional[float] = None, max_seconds: Optional[float] = None,
                 on_event: Optional[Callable[[dict], bool]] = None,
                 hits: Optional[Callable[[], Sequence[dict]]] = None):
        if _native is None:
            raise RuntimeError(f'cardkit._native is not built (need pybind11 + cardkit_python_native): {globals().get("_native_import_error")!r}')
        self.pipe_name = pipe_name
        self.connect_token = connect_token
        self.card_types = list(card_types)
        self.draw = draw
        self.tick_seconds = tick_seconds
        self.max_seconds = max_seconds
        self.on_event = on_event
        self.hits = hits
        self.channel = None
        self.transport = None
        self.canvas = None
        self.instance_id = 0
        self.generation = 0
        self.seq = 0
        self.pending_seq = None
        self.inflight_seq = None
        self.welcome = None
        self.closed = False

    def _ack(self, msg: dict) -> None:
        if msg.get('type') in ('welcome', 'create_instance', 'surface_allocated', 'request_update',
                               'resize', 'visible', 'event', 'state_changed', 'destroy_instance'):
            self.channel.send_ack(int(msg.get('seq', 0)), 0, '')

    def _publish(self) -> None:
        if self.canvas is None or self.transport is None:
            return
        # Always go through Commit: when both slots are busy, C++ CopyPending replaces the pending frame
        # with this newest one (latest-wins). Do not early-return here.
        self.seq += 1
        frame = self.canvas.commit()
        status = self.transport.commit(self.seq, frame.bgra)
        if status == 1:  # pending (both slots busy); C++ keeps only this newest frame until FREE
            self.pending_seq = self.seq
            return
        if status != 0:
            raise RuntimeError('ProviderFrameTransport.commit returned error')
        # The slot that was actually written is tracked by C++ (NOT inferred by scanning READY slots:
        # an older READY slot with a lower index may still exist when commits are back-to-back).
        slot = int(self.transport.last_published_slot())
        hit_list = self.hits() if self.hits is not None else None
        if not self.channel.send_frame_update(self.instance_id, self.seq, slot, self.generation, hit_list):
            raise RuntimeError('send_frame_update failed')
        self.inflight_seq = self.seq
        self.pending_seq = None  # a newer direct publish superseded any older pending frame

    def _flush_pending(self) -> None:
        if self.pending_seq is None:
            return
        if not self.transport.flush_pending():
            return
        published = int(self.transport.last_published_seq())
        if published != self.pending_seq:
            return
        slot = int(self.transport.last_published_slot())
        hit_list = self.hits() if self.hits is not None else None
        if self.channel.send_frame_update(self.instance_id, published, slot, self.generation, hit_list):
            self.pending_seq = None
            self.inflight_seq = published

    def _handle(self, msg: dict) -> None:
        kind = msg.get('type')
        self._ack(msg)
        if kind == 'welcome':
            self.welcome = msg
        elif kind == 'create_instance':
            self.instance_id = int(msg.get('instance_id', 0))
        elif kind == 'surface_allocated':
            self.instance_id = int(msg['instance_id'])
            self.generation = int(msg['generation'])
            w, h = int(msg['width']), int(msg['height'])
            self.canvas = Canvas(w, h)
            self.transport = _native.ProviderFrameTransport()
            if not self.transport.open(int(msg['handle'])):
                raise RuntimeError('ProviderFrameTransport.open(handle) failed')
            self.draw(self.canvas)
            self._publish()
        elif kind == 'request_update':
            if self.canvas is not None:
                self.draw(self.canvas)
                self._publish()
        elif kind == 'visible':
            # Visible(false) = paused; only Visible(true) triggers a redraw.
            if msg.get('visible', True) and self.canvas is not None:
                self.draw(self.canvas)
                self._publish()
        elif kind == 'event':
            redraw = False
            if self.on_event is not None:
                redraw = bool(self.on_event(msg))
            if redraw and self.canvas is not None:
                self.draw(self.canvas)
                self._publish()
        elif kind == 'frame_ack':
            self._flush_pending()
        elif kind == 'destroy_instance':
            self.closed = True
        elif kind == 'state_changed':
            if self.canvas is not None:
                self.draw(self.canvas)
                self._publish()

    def run(self) -> None:
        if _native is None:
            raise RuntimeError('cardkit._native is not built')
        channel = _native.ProviderChannel()
        self.channel = channel
        if not channel.connect(self.pipe_name, self.connect_token, self.card_types):
            raise RuntimeError('ProviderChannel connect/handshake failed')
        start = time.monotonic()
        last_tick = start
        last_heartbeat = start
        try:
            while not self.closed:
                now = time.monotonic()
                if self.max_seconds is not None and now - start >= self.max_seconds:
                    break
                try:
                    msg = channel.read(50)
                except RuntimeError:  # Host closed the pipe
                    break
                if msg is not None:
                    self._handle(msg)
                    continue
                now = time.monotonic()
                if self.pending_seq is not None:
                    self._flush_pending()
                if self.tick_seconds is not None and self.canvas is not None and now - last_tick >= self.tick_seconds:
                    last_tick = now
                    self.draw(self.canvas)
                    self._publish()
                if now - last_heartbeat >= 5.0:
                    last_heartbeat = now
                    channel.send_heartbeat(int((now - start) * 1000))
        finally:
            if self.transport is not None:
                self.transport.close()
            channel.close()

