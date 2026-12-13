#!/usr/bin/env python3
"""PC Ground Station Visualizer (ICD-20 WebSocket + ICD-21 UDP MJPEG)."""

import argparse
import asyncio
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


async def _ws_client(host: str, port: int, out_dir: str, stop_evt: threading.Event, headless: bool) -> None:
    os.makedirs(out_dir, exist_ok=True)
    uri = f'ws://{host}:{port}/ws'
    print(f'[WS] Connecting to {uri} ...')
    preview_frames = 0
    async with websockets.connect(uri, max_size=4 * 1024 * 1024) as ws:
        print('[WS] Connected!')
        while not stop_evt.is_set():
            try:
                raw = await asyncio.wait_for(ws.recv(), timeout=1.0)
            except asyncio.TimeoutError:
                continue
            if not isinstance(raw, bytes) or len(raw) < 4:
                continue
            (json_len,) = struct.unpack('>I', raw[:4])
            if json_len == 0:
                jpeg = raw[4:]
                preview_frames += 1
                if not headless:
                    img = cv2.imdecode(np.frombuffer(jpeg, dtype=np.uint8), cv2.IMREAD_COLOR)
                    if img is not None:
                        cv2.imshow('KV260 Live Preview (WS)', img)
                        if cv2.waitKey(1) & 0xFF == ord('q'):
                            stop_evt.set()
                elif preview_frames % 10 == 0:
                    print(f'[WS-PREVIEW] Received {preview_frames} frames')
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
