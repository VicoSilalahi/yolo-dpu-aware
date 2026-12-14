"""Background WebSocket client for the Ground Station (ICD-20)."""

import asyncio
from collections import OrderedDict, deque
import json
import os
import socket
import struct
import threading
import time
from typing import Callable

import websockets


class GroundStationWSClient:
    """Thread-safe async WebSocket client with auto-reconnect and frame-time stats."""

    def __init__(
        self,
        host: str,
        port: int,
        out_dir: str,
        on_status: Callable[[str], None] | None = None,
        on_frame: Callable[[bytes, list, dict], None] | None = None,
        on_telemetry: Callable[[dict], None] | None = None,
        on_record: Callable[[dict, str], None] | None = None,
    ) -> None:
        self.host = host
        self.port = port
        self.out_dir = out_dir
        self.on_status = on_status
        self.on_frame = on_frame
        self.on_telemetry = on_telemetry
        self.on_record = on_record

        self._stop_evt = threading.Event()
        self._thread: threading.Thread | None = None

    def start(self) -> None:
        if self._thread is not None and self._thread.is_alive():
            return
        self._stop_evt.clear()
        self._thread = threading.Thread(target=self._run_thread, daemon=True)
        self._thread.start()

    def stop(self) -> None:
        self._stop_evt.set()
        if self._thread is not None:
            self._thread.join(timeout=2.0)
            self._thread = None

    def _emit_status(self, status: str) -> None:
        if self.on_status:
            self.on_status(status)

    def _run_thread(self) -> None:
        asyncio.run(self._loop())

    async def _loop(self) -> None:
        os.makedirs(self.out_dir, exist_ok=True)
        uri = f'ws://{self.host}:{self.port}/ws'
        while not self._stop_evt.is_set():
            self._emit_status('CONNECTING')
            try:
                await self._connect_and_read(uri)
            except Exception as exc:
                if not self._stop_evt.is_set():
                    self._emit_status(f'RECONNECTING ({type(exc).__name__})')
                    await asyncio.sleep(1.5)
        self._emit_status('DISCONNECTED')

    async def _connect_and_read(self, uri: str) -> None:
        latest_defects: list = []
        defects_by_stamp: OrderedDict[int, list] = OrderedDict()
        stats = {
            'video_fps': 0.0,
            'infer_fps': 0.0,
            'mbps': 0.0,
            'last_gap_ms': 0.0,
            'jitter_ms': 0.0,
            'net_freeze': False,
            'freeze_count': 0,
            'gap_history': deque(maxlen=60),
        }
        win_t0 = time.monotonic()
        win_frames = 0
        win_infers = 0
        win_bytes = 0
        prev_frame_t = 0.0
        ema_gap_ms = 33.3
        last_freeze_t = 0.0

        async with websockets.connect(uri, max_size=4 * 1024 * 1024) as ws:
            sock = ws.transport.get_extra_info('socket')
            if sock is not None:
                try:
                    sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                except OSError:
                    pass
            self._emit_status('CONNECTED')

            while not self._stop_evt.is_set():
                try:
                    raw = await asyncio.wait_for(ws.recv(), timeout=1.0)
                except asyncio.TimeoutError:
                    continue

                now = time.monotonic()
                win_bytes += len(raw) if isinstance(raw, (bytes, bytearray)) else len(raw.encode('utf-8'))
                if now - win_t0 >= 1.0:
                    dt = now - win_t0
                    stats['video_fps'] = win_frames / dt
                    stats['infer_fps'] = win_infers / dt
                    stats['mbps'] = (win_bytes * 8.0) / (dt * 1e6)
                    win_t0 = now
                    win_frames = 0
                    win_infers = 0
                    win_bytes = 0

                if isinstance(raw, str):
                    try:
                        msg = json.loads(raw)
                        mtype = msg.get('type')
                        if mtype == 'defects':
                            win_infers += 1
                            sn = int(msg.get('stamp_ns', 0))
                            dets = msg.get('defects', [])
                            latest_defects = dets
                            defects_by_stamp[sn] = dets
                            if len(defects_by_stamp) > 30:
                                defects_by_stamp.popitem(last=False)
                        elif mtype == 'telemetry' and self.on_telemetry:
                            self.on_telemetry(msg)
                    except Exception:
                        pass
                    continue

                if not isinstance(raw, bytes) or len(raw) < 4:
                    continue

                (json_len,) = struct.unpack('>I', raw[:4])
                if json_len == 0 and len(raw) >= 12:
                    win_frames += 1
                    if prev_frame_t > 0.0:
                        gap_ms = (now - prev_frame_t) * 1000.0
                        ema_gap_ms = 0.85 * ema_gap_ms + 0.15 * gap_ms
                        stats['last_gap_ms'] = gap_ms
                        stats['jitter_ms'] = abs(gap_ms - ema_gap_ms)
                        stats['gap_history'].append(gap_ms)
                        if gap_ms > max(180.0, ema_gap_ms * 2.5):
                            last_freeze_t = now
                            stats['freeze_count'] += 1
                    stats['net_freeze'] = (now - last_freeze_t) < 2.0
                    prev_frame_t = now
                    (sn,) = struct.unpack('>Q', raw[4:12])
                    dets = defects_by_stamp.get(sn, latest_defects)
                    if self.on_frame:
                        self.on_frame(raw[12:], dets, dict(stats))
                    continue

                meta = json.loads(raw[4:4 + json_len].decode('utf-8'))
                jpeg = raw[4 + json_len:]
                uid = meta.get('defect_uuid', 'unknown')
                snap_path = ''
                if jpeg:
                    snap_path = os.path.join(self.out_dir, f'{uid}.jpg')
                    with open(snap_path, 'wb') as f:
                        f.write(jpeg)
                if self.on_record:
                    self.on_record(meta, snap_path)
                ack = json.dumps({
                    'defect_id': uid,
                    'sha256': meta.get('sha256', ''),
                    'accepted': True,
                })
                await ws.send(ack)
