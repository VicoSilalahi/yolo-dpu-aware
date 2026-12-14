#!/usr/bin/env python3
"""Dummy data source for testing comm_telemetry_node (ROS 2) or ground_station (--ws)."""

import argparse
import asyncio
import json
import math
import os
import struct
import tempfile
import time
import uuid

import cv2
import numpy as np


async def _run_ws_server(host: str, port: int) -> None:
    import websockets

    clients: set = set()

    async def handler(ws):
        clients.add(ws)
        print(f'[DUMMY-WS] Client connected ({len(clients)} total)')
        try:
            async for msg in ws:
                pass
        except Exception:
            pass
        finally:
            clients.discard(ws)

    async def broadcast_loop():
        idx = 0
        t0 = time.monotonic()
        while True:
            await asyncio.sleep(1.0 / 30.0)
            if not clients:
                continue
            now_ns = time.time_ns()
            elapsed = time.monotonic() - t0

            # 1. Video frame (480x360 JPEG)
            img = np.full((360, 480, 3), 24, dtype=np.uint8)
            cx = int(240 + 120 * math.cos(elapsed * 1.5))
            cy = int(180 + 70 * math.sin(elapsed * 2.0))
            cv2.rectangle(img, (cx - 40, cy - 30), (cx + 40, cy + 30), (0, 200, 255), 2)
            cv2.putText(
                img, f'DUMMY WS {idx}', (16, 330),
                cv2.FONT_HERSHEY_SIMPLEX, 0.7, (0, 255, 128), 2,
            )
            _, jpg = cv2.imencode('.jpg', img, [cv2.IMWRITE_JPEG_QUALITY, 75])
            frame_pkt = struct.pack('>IQ', 0, now_ns) + jpg.tobytes()

            # 2. Defects JSON (10 Hz)
            dets_pkt = None
            if idx % 3 == 0:
                x1, y1 = int((cx - 40) * 640 / 480), int((cy - 30) * 480 / 360)
                x2, y2 = int((cx + 40) * 640 / 480), int((cy + 30) * 480 / 360)
                dets_pkt = json.dumps({
                    'type': 'defects',
                    'stamp_ns': now_ns,
                    'defects': [{
                        'class_name': 'crack',
                        'confidence': 0.91,
                        'length_cm': round(14.0 + 3.0 * math.sin(elapsed), 1),
                        'bbox_xyxy': [x1, y1, x2, y2],
                    }],
                })

            # 3. Telemetry JSON (5 Hz)
            tel_pkt = None
            if idx % 6 == 0:
                dist = 2.2 + 0.9 * math.sin(elapsed * 0.4)
                alert = 'CRITICAL' if dist < 1.5 else ('WARN' if dist < 1.9 else 'SAFE')
                bat = max(15.0, 95.0 - (elapsed * 0.2) % 80.0)
                tel_pkt = json.dumps({
                    'type': 'telemetry',
                    'stamp_ns': now_ns,
                    'drone': {
                        'lat': round(-6.2088 + 0.0001 * math.cos(elapsed * 0.3), 7),
                        'lon': round(106.8456 + 0.0001 * math.sin(elapsed * 0.3), 7),
                        'alt_m': round(12.5 + 1.2 * math.sin(elapsed * 0.5), 2),
                        'x': round(3.0 * math.cos(elapsed * 0.3), 2),
                        'y': round(3.0 * math.sin(elapsed * 0.3), 2),
                        'z': round(12.5 + 1.2 * math.sin(elapsed * 0.5), 2),
                        'yaw_deg': round((elapsed * 20.0) % 360.0, 1),
                        'battery_pct': round(bat, 1),
                        'battery_v': round(20.0 + (bat / 100.0) * 5.2, 2),
                    },
                    'inspection': {
                        'facade_dist_m': round(dist, 2),
                        'tilt_deg': round(2.5 * math.sin(elapsed * 0.7), 1),
                        'gsd_mm_px': round(dist * 0.55, 2),
                        'proximity_alert': alert,
                    },
                })

            # 4. DefectRecord (every ~3s)
            rec_pkt = None
            if idx > 0 and idx % 90 == 0:
                uid = str(uuid.uuid4())
                meta = json.dumps({
                    'defect_uuid': uid,
                    'class_name': 'spalling' if (idx // 90) % 2 else 'crack',
                    'confidence': 0.89,
                    'length_cm': 18.5,
                    'area_cm2': 42.0,
                    'sha256': '',
                }).encode('utf-8')
                rec_pkt = struct.pack('>I', len(meta)) + meta + jpg.tobytes()

            dead = []
            for ws in list(clients):
                try:
                    await ws.send(frame_pkt)
                    if dets_pkt:
                        await ws.send(dets_pkt)
                    if tel_pkt:
                        await ws.send(tel_pkt)
                    if rec_pkt:
                        await ws.send(rec_pkt)
                except Exception:
                    dead.append(ws)
            for ws in dead:
                clients.discard(ws)
            idx += 1

    print(f'[DUMMY-WS] Listening on ws://{host}:{port}/ws')
    async with websockets.serve(handler, host, port):
        await broadcast_loop()


def _run_ros2_node() -> None:
    import rclpy
    from rclpy.node import Node
    from sensor_msgs.msg import Image
    from inspection_interfaces.msg import DefectRecord

    class DummySourceNode(Node):
        def __init__(self) -> None:
            super().__init__('dummy_telemetry_source')
            self._img_pub = self.create_publisher(Image, '/camera/color/image_raw', 10)
            self._rec_pub = self.create_publisher(DefectRecord, '/inspection/records', 10)
            self._frame_idx = 0
            self._tmp_dir = tempfile.mkdtemp(prefix='dummy_defects_')
            self.create_timer(0.1, self._pub_image)
            self.create_timer(2.0, self._pub_record)

        def _pub_image(self) -> None:
            img = np.zeros((480, 640, 3), dtype=np.uint8)
            cv2.putText(
                img, f'DUMMY FRAME {self._frame_idx}', (40, 240),
                cv2.FONT_HERSHEY_SIMPLEX, 1.2, (0, 255, 0), 2,
            )
            self._frame_idx += 1
            msg = Image()
            msg.header.stamp = self.get_clock().now().to_msg()
            msg.header.frame_id = 'd455_color_optical_frame'
            msg.height, msg.width = 480, 640
            msg.encoding = 'bgr8'
            msg.step = 640 * 3
            msg.data = img.tobytes()
            self._img_pub.publish(msg)

        def _pub_record(self) -> None:
            uid = str(uuid.uuid4())
            snap = os.path.join(self._tmp_dir, f'{uid}.jpg')
            img = np.full((360, 480, 3), 40, dtype=np.uint8)
            cv2.rectangle(img, (100, 100), (380, 260), (0, 0, 255), 2)
            cv2.imwrite(snap, img)
            rec = DefectRecord()
            rec.header.stamp = self.get_clock().now().to_msg()
            rec.defect_uuid = uid
            rec.class_id = 1
            rec.class_name = 'crack'
            rec.confidence = 0.88
            rec.length_cm = 18.5
            rec.area_cm2 = 120.0
            rec.snapshot_path = snap
            rec.is_update = False
            self._rec_pub.publish(rec)

    rclpy.init()
    node = DummySourceNode()
    try:
        rclpy.spin(node)
    except KeyboardInterrupt:
        pass
    finally:
        node.destroy_node()
        rclpy.shutdown()


def main() -> None:
    ap = argparse.ArgumentParser(description='Dummy Telemetry & Video Source')
    ap.add_argument('--ws', action='store_true', help='Run standalone WebSocket server (no ROS 2)')
    ap.add_argument('--host', default='0.0.0.0')
    ap.add_argument('--port', type=int, default=8765)
    args = ap.parse_args()

    use_ws = args.ws
    if not use_ws:
        try:
            import rclpy  # noqa: F401
        except ImportError:
            use_ws = True

    if use_ws:
        try:
            asyncio.run(_run_ws_server(args.host, args.port))
        except KeyboardInterrupt:
            pass
    else:
        _run_ros2_node()


if __name__ == '__main__':
    main()
