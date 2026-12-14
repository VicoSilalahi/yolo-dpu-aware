#!/usr/bin/env python3
"""PC Ground Station Visualizer (ICD-20 WebSocket + ICD-21 UDP MJPEG)."""

import argparse
import asyncio
from collections import OrderedDict
import json
import os
import socket
import struct
import threading

import cv2
import numpy as np
import websockets


def _udp_preview_loop(port: int, stop_evt: threading.Event, headless: bool) -> None:
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind(('0.0.0.0', port))
    sock.settimeout(0.5)
    frames = 0
    while not stop_evt.is_set():
        try:
            data, _ = sock.recvfrom(65535)
        except socket.timeout:
            continue
        frames += 1
        if not headless:
            img = cv2.imdecode(np.frombuffer(data, dtype=np.uint8), cv2.IMREAD_COLOR)
            if img is not None:
                cv2.imshow('KV260 Live Preview (ICD-21)', img)
                if cv2.waitKey(1) & 0xFF == ord('q'):
                    stop_evt.set()
        elif frames % 10 == 0:
            print(f'[UDP] Received {frames} preview frames')
    sock.close()
    if not headless:
        cv2.destroyAllWindows()


def _ws_render_loop(
    frame_lock: threading.Lock,
    frame_evt: threading.Event,
    latest_frame: list,
    stop_evt: threading.Event,
    headless: bool,
) -> None:
    preview_frames = 0
    while not stop_evt.is_set():
        if not frame_evt.wait(timeout=0.5):
            continue
        frame_evt.clear()
        with frame_lock:
            item = latest_frame[0]
            latest_frame[0] = None
        if item is None:
            continue
        jpeg, dets = item
        preview_frames += 1
        if not headless:
            img = cv2.imdecode(np.frombuffer(jpeg, dtype=np.uint8), cv2.IMREAD_COLOR)
            if img is not None:
                sx, sy = 480.0 / 640.0, 360.0 / 480.0
                for d in dets:
                    x1, y1, x2, y2 = d.get('bbox_xyxy', [0, 0, 0, 0])
                    p1 = (int(x1 * sx), int(y1 * sy))
                    p2 = (int(x2 * sx), int(y2 * sy))
                    cv2.rectangle(img, p1, p2, (0, 0, 255), 2)
                    lbl = f"{d.get('class_name')} {d.get('confidence', 0):.2f} L={d.get('length_cm', 0):.1f}cm"
                    cv2.putText(img, lbl, (p1[0], max(15, p1[1] - 5)), cv2.FONT_HERSHEY_SIMPLEX, 0.45, (0, 255, 255), 1)
                cv2.putText(img, f'Defects: {len(dets)}', (8, 20), cv2.FONT_HERSHEY_SIMPLEX, 0.55, (0, 255, 0), 2)
                cv2.imshow('KV260 Live Preview (WS)', img)
                if cv2.waitKey(1) & 0xFF == ord('q'):
                    stop_evt.set()
        elif preview_frames % 30 == 0:
            print(f'[WS-PREVIEW] Received {preview_frames} frames (defects={len(dets)})')
    if not headless:
        cv2.destroyAllWindows()


async def _ws_client(host: str, port: int, out_dir: str, stop_evt: threading.Event, headless: bool) -> None:
    os.makedirs(out_dir, exist_ok=True)
    uri = f'ws://{host}:{port}/ws'
    print(f'[WS] Connecting to {uri} ...')
    latest_defects = []
    defects_by_stamp: OrderedDict[int, list] = OrderedDict()

    frame_lock = threading.Lock()
    frame_evt = threading.Event()
    latest_frame: list = [None]
    render_t = threading.Thread(
        target=_ws_render_loop,
        args=(frame_lock, frame_evt, latest_frame, stop_evt, headless),
        daemon=True,
    )
    render_t.start()

    async with websockets.connect(uri, max_size=4 * 1024 * 1024) as ws:
        sock = ws.transport.get_extra_info('socket')
        if sock is not None:
            try:
                sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            except OSError:
                pass
        print('[WS] Connected!')
        while not stop_evt.is_set():
            try:
                raw = await asyncio.wait_for(ws.recv(), timeout=1.0)
            except asyncio.TimeoutError:
                continue
            if isinstance(raw, str):
                try:
                    msg = json.loads(raw)
                    if msg.get('type') == 'defects':
                        sn = int(msg.get('stamp_ns', 0))
                        dets = msg.get('defects', [])
                        latest_defects = dets
                        defects_by_stamp[sn] = dets
                        if len(defects_by_stamp) > 30:
                            defects_by_stamp.popitem(last=False)
                except Exception:
                    pass
                continue
            if not isinstance(raw, bytes) or len(raw) < 4:
                continue
            (json_len,) = struct.unpack('>I', raw[:4])
            if json_len == 0 and len(raw) >= 12:
                (sn,) = struct.unpack('>Q', raw[4:12])
                dets = defects_by_stamp.get(sn, latest_defects)
                with frame_lock:
                    latest_frame[0] = (raw[12:], dets)
                frame_evt.set()
                continue
            meta = json.loads(raw[4:4 + json_len].decode('utf-8'))
            jpeg = raw[4 + json_len:]
            uuid = meta.get('defect_uuid', 'unknown')
            if jpeg:
                snap_path = os.path.join(out_dir, f'{uuid}.jpg')
                with open(snap_path, 'wb') as f:
                    f.write(jpeg)
            print(
                f"[DEFECT] {meta.get('class_name')} conf={meta.get('confidence', 0):.2f} "
                f"len={meta.get('length_cm', 0):.1f}cm area={meta.get('area_cm2', 0):.1f}cm2 "
                f"uuid={uuid[:8]}... bytes={len(jpeg)}"
            )
            ack = json.dumps({
                'defect_id': uuid,
                'sha256': meta.get('sha256', ''),
                'accepted': True,
            })
            await ws.send(ack)


def main() -> None:
    ap = argparse.ArgumentParser(description='KV260 Ground Station Visualizer')
    ap.add_argument('--host', default='100.125.199.11', help='KV260 IP (Tailscale or LAN)')
    ap.add_argument('--ws-port', type=int, default=8765)
    ap.add_argument('--udp-port', type=int, default=5600)
    ap.add_argument('--out-dir', default='ground_station/received_defects')
    ap.add_argument('--headless', action='store_true', help='Disable cv2.imshow window')
    args = ap.parse_args()

    stop_evt = threading.Event()
    udp_t = threading.Thread(
        target=_udp_preview_loop, args=(args.udp_port, stop_evt, args.headless), daemon=True
    )
    udp_t.start()
    try:
        asyncio.run(_ws_client(args.host, args.ws_port, args.out_dir, stop_evt, args.headless))
    except KeyboardInterrupt:
        pass
    finally:
        stop_evt.set()


if __name__ == '__main__':
    main()
