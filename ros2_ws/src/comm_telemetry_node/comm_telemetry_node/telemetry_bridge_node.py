"""Sub-system 5: Communication & Telemetry Bridge (KV260)."""

import asyncio
import base64
import hashlib
import json
import math
import os
import socket
import struct
import threading
import time

import cv2
import numpy as np
import rclpy
from rclpy.node import Node
from rclpy.qos import DurabilityPolicy, QoSProfile, ReliabilityPolicy, qos_profile_sensor_data
from nav_msgs.msg import Odometry
from sensor_msgs.msg import BatteryState, Image, NavSatFix

from inspection_interfaces.msg import (
    DefectAck,
    DefectArray,
    DefectRecord,
    FacadeGeometry,
    LinkHealth,
    ProximityAlert,
)

_WS_GUID = '258EAFA5-E914-47DA-95CA-C5AB0DC85B11'


def _ws_pack_frame(opcode: int, data: bytes) -> bytes:
    header = bytearray([0x80 | (opcode & 0x0F)])
    n = len(data)
    if n < 126:
        header.append(n)
    elif n < 65536:
        header.append(126)
        header.extend(struct.pack('>H', n))
    else:
        header.append(127)
        header.extend(struct.pack('>Q', n))
    return bytes(header) + data


async def _ws_read_frame(reader: asyncio.StreamReader):
    b1, b2 = await reader.readexactly(2)
    opcode = b1 & 0x0F
    masked = (b2 & 0x80) != 0
    length = b2 & 0x7F
    if length == 126:
        (length,) = struct.unpack('>H', await reader.readexactly(2))
    elif length == 127:
        (length,) = struct.unpack('>Q', await reader.readexactly(8))
    mask_key = await reader.readexactly(4) if masked else b''
    payload = bytearray(await reader.readexactly(length))
    if masked:
        for i in range(length):
            payload[i] ^= mask_key[i % 4]
    return opcode, bytes(payload)


def _encode_ws_frame(meta: dict, jpeg_bytes: bytes) -> bytes:
    """Pack [4-byte big-endian json_len][JSON][JPEG] per ICD-20."""
    json_bytes = json.dumps(meta).encode('utf-8')
    return struct.pack('>I', len(json_bytes)) + json_bytes + jpeg_bytes


class TelemetryBridgeNode(Node):
    """Bridges ROS 2 defect records & preview video to the Ground Station."""

    def __init__(self) -> None:
        super().__init__('telemetry_bridge_node')
        self.declare_parameter('records_topic', '/inspection/records')
        self.declare_parameter('defects_topic', '/inspection/defects')
        self.declare_parameter('image_topic', '/camera/color/image_raw')
        self.declare_parameter('facade_topic', '/inspection/facade_geometry')
        self.declare_parameter('proximity_topic', '/inspection/proximity_alert')
        self.declare_parameter('battery_topic', '/drone/battery')
        self.declare_parameter('gps_topic', '/drone/gps')
        self.declare_parameter('odom_topic', '/drone/odom')
        self.declare_parameter('ws_host', '0.0.0.0')
        self.declare_parameter('ws_port', 8765)
        self.declare_parameter('gs_ip', '127.0.0.1')
        self.declare_parameter('udp_port', 5600)
        self.declare_parameter('preview_fps', 30.0)

        self._ws_host = self.get_parameter('ws_host').value
        self._ws_port = int(self.get_parameter('ws_port').value)
        self._gs_ip = self.get_parameter('gs_ip').value
        self._udp_port = int(self.get_parameter('udp_port').value)
        self._preview_interval = 1.0 / max(1.0, float(self.get_parameter('preview_fps').value))

        self._ws_clients: set = set()
        self._ws_clients_lock = threading.Lock()
        self._loop: asyncio.AbstractEventLoop | None = None
        self._link_state = LinkHealth.OUTAGE
        self._last_preview_t = 0.0
        self._udp_sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self._latest_img_lock = threading.Lock()
        self._latest_img_evt = threading.Event()
        self._latest_img = None
        self._ws_preview_lock = threading.Lock()
        self._latest_ws_preview: bytes | None = None
        self._ws_preview_pending = False
        self._telemetry_lock = threading.Lock()
        self._telemetry = {
            'drone': {
                'lat': 0.0, 'lon': 0.0, 'alt_m': 0.0,
                'x': 0.0, 'y': 0.0, 'z': 0.0, 'yaw_deg': 0.0,
                'battery_pct': 0.0, 'battery_v': 0.0,
            },
            'inspection': {
                'facade_dist_m': 0.0, 'tilt_deg': 0.0,
                'gsd_mm_px': 0.0, 'proximity_alert': 'UNKNOWN',
            },
        }

        latched_qos = QoSProfile(
            depth=1,
            reliability=ReliabilityPolicy.RELIABLE,
            durability=DurabilityPolicy.TRANSIENT_LOCAL,
        )
        self._health_pub = self.create_publisher(LinkHealth, '/telemetry/link_health', latched_qos)
        self._ack_pub = self.create_publisher(DefectAck, '/telemetry/defect_ack', 10)

        records_topic = self.get_parameter('records_topic').value
        defects_topic = self.get_parameter('defects_topic').value
        image_topic = self.get_parameter('image_topic').value
        self.create_subscription(DefectRecord, records_topic, self._on_record, 10)
        self.create_subscription(DefectArray, defects_topic, self._on_defects, 10)
        self.create_subscription(Image, image_topic, self._on_image, qos_profile_sensor_data)
        self.create_subscription(
            FacadeGeometry, self.get_parameter('facade_topic').value, self._on_facade, 10
        )
        self.create_subscription(
            ProximityAlert, self.get_parameter('proximity_topic').value, self._on_proximity, 10
        )
        self.create_subscription(
            BatteryState, self.get_parameter('battery_topic').value, self._on_battery, 10
        )
        self.create_subscription(
            NavSatFix, self.get_parameter('gps_topic').value, self._on_gps, 10
        )
        self.create_subscription(
            Odometry, self.get_parameter('odom_topic').value, self._on_odom, 10
        )
        self.create_timer(1.0, self._publish_health)
        self.create_timer(0.2, self._broadcast_telemetry)

        t = threading.Thread(target=self._run_ws_thread, daemon=True)
        t.start()
        pt = threading.Thread(target=self._preview_worker_loop, daemon=True)
        pt.start()

        self.get_logger().info(
            f'TelemetryBridge ready: WS ws://{self._ws_host}:{self._ws_port}/ws, '
            f'UDP preview -> {self._gs_ip}:{self._udp_port}'
        )

    def _publish_health(self) -> None:
        with self._ws_clients_lock:
            n_clients = len(self._ws_clients)
        self._link_state = LinkHealth.OPTIMAL if n_clients > 0 else LinkHealth.OUTAGE
        msg = LinkHealth()
        msg.header.stamp = self.get_clock().now().to_msg()
        msg.state = self._link_state
        msg.throughput_mbps = 0.0
        msg.packet_loss_pct = 0.0
        self._health_pub.publish(msg)

    def _on_facade(self, msg: FacadeGeometry) -> None:
        with self._telemetry_lock:
            ins = self._telemetry['inspection']
            ins['facade_dist_m'] = round(float(msg.distance_m), 3)
            ins['tilt_deg'] = round(math.degrees(float(msg.tilt_angle_rad)), 2)
            ins['gsd_mm_px'] = round(float(msg.gsd_mm_per_px), 3)

    def _on_proximity(self, msg: ProximityAlert) -> None:
        levels = {0: 'SAFE', 1: 'WARN', 2: 'CRITICAL'}
        with self._telemetry_lock:
            self._telemetry['inspection']['proximity_alert'] = levels.get(int(msg.alert_level), 'UNKNOWN')

    def _on_battery(self, msg: BatteryState) -> None:
        pct = float(msg.percentage)
        if pct <= 1.0:
            pct *= 100.0
        with self._telemetry_lock:
            self._telemetry['drone']['battery_pct'] = round(pct, 1)
            self._telemetry['drone']['battery_v'] = round(float(msg.voltage), 2)

    def _on_gps(self, msg: NavSatFix) -> None:
        with self._telemetry_lock:
            self._telemetry['drone']['lat'] = round(float(msg.latitude), 7)
            self._telemetry['drone']['lon'] = round(float(msg.longitude), 7)
            self._telemetry['drone']['alt_m'] = round(float(msg.altitude), 2)

    def _on_odom(self, msg: Odometry) -> None:
        p = msg.pose.pose.position
        q = msg.pose.pose.orientation
        siny = 2.0 * (q.w * q.z + q.x * q.y)
        cosy = 1.0 - 2.0 * (q.y * q.y + q.z * q.z)
        yaw_deg = math.degrees(math.atan2(siny, cosy))
        with self._telemetry_lock:
            d = self._telemetry['drone']
            d['x'] = round(float(p.x), 2)
            d['y'] = round(float(p.y), 2)
            d['z'] = round(float(p.z), 2)
            d['yaw_deg'] = round(yaw_deg, 1)

    def _broadcast_telemetry(self) -> None:
        if self._loop is None or not self._ws_clients:
            return
        with self._telemetry_lock:
            payload = {
                'type': 'telemetry',
                'stamp_ns': self.get_clock().now().nanoseconds,
                'drone': dict(self._telemetry['drone']),
                'inspection': dict(self._telemetry['inspection']),
            }
        asyncio.run_coroutine_threadsafe(
            self._broadcast_ws(json.dumps(payload).encode('utf-8'), opcode=0x1),
            self._loop,
        )

    def _on_record(self, msg: DefectRecord) -> None:
        jpeg_bytes = b''
        if msg.snapshot_path and os.path.isfile(msg.snapshot_path):
            with open(msg.snapshot_path, 'rb') as f:
                jpeg_bytes = f.read()
        sha256 = hashlib.sha256(jpeg_bytes).hexdigest() if jpeg_bytes else ''
        meta = {
            'defect_uuid': msg.defect_uuid,
            'class_id': int(msg.class_id),
            'class_name': msg.class_name,
            'confidence': float(msg.confidence),
            'length_cm': float(msg.length_cm),
            'area_cm2': float(msg.area_cm2),
            'is_update': bool(msg.is_update),
            'sha256': sha256,
            'stamp_sec': int(msg.header.stamp.sec),
            'stamp_nanosec': int(msg.header.stamp.nanosec),
        }
        payload = _encode_ws_frame(meta, jpeg_bytes)
        if self._loop is not None and not self._loop.is_closed():
            try:
                asyncio.run_coroutine_threadsafe(self._broadcast_ws(payload), self._loop)
            except RuntimeError:
                pass

    def _on_defects(self, msg: DefectArray) -> None:
        if self._loop is None or self._loop.is_closed():
            return
        items = [
            {
                'class_name': d.class_name,
                'confidence': float(d.confidence),
                'bbox_xyxy': [float(v) for v in d.bbox_xyxy],
                'length_cm': float(d.length_cm),
                'area_cm2': float(d.area_cm2),
            }
            for d in msg.detections
        ]
        stamp_ns = int(msg.header.stamp.sec) * 1_000_000_000 + int(msg.header.stamp.nanosec)
        txt = json.dumps({'type': 'defects', 'stamp_ns': stamp_ns, 'defects': items}).encode('utf-8')
        try:
            asyncio.run_coroutine_threadsafe(self._broadcast_ws(txt, opcode=0x1), self._loop)
        except RuntimeError:
            pass

    def _on_image(self, msg: Image) -> None:
        if self._link_state >= LinkHealth.DEGRADED:
            return
        now = time.monotonic()
        if now - self._last_preview_t < self._preview_interval:
            return
        self._last_preview_t = now

        if msg.encoding not in ('rgb8', 'bgr8'):
            return
        raw = getattr(msg, '_data', None)
        if raw is None:
            raw = msg.data
        arr = np.frombuffer(raw, dtype=np.uint8)
        stamp_ns = int(msg.header.stamp.sec) * 1_000_000_000 + int(msg.header.stamp.nanosec)
        with self._latest_img_lock:
            self._latest_img = (arr, int(msg.height), int(msg.width), msg.encoding, stamp_ns)
        self._latest_img_evt.set()

    def _preview_worker_loop(self) -> None:
        while rclpy.ok():
            try:
                if not self._latest_img_evt.wait(timeout=0.5):
                    continue
                self._latest_img_evt.clear()
                with self._latest_img_lock:
                    item = self._latest_img
                    self._latest_img = None
                if item is None:
                    continue
                arr, h, w, encoding, stamp_ns = item
                img = arr.reshape((h, w, 3))
                if encoding == 'rgb8':
                    img = cv2.cvtColor(img, cv2.COLOR_RGB2BGR)

                small = cv2.resize(img, (480, 360))
                ok, enc = cv2.imencode('.jpg', small, [cv2.IMWRITE_JPEG_QUALITY, 60])
                if not ok:
                    continue
                jpeg_bytes = enc.tobytes()
                if len(jpeg_bytes) < 60000:
                    try:
                        self._udp_sock.sendto(jpeg_bytes, (self._gs_ip, self._udp_port))
                    except OSError:
                        pass
                if self._loop is not None and not self._loop.is_closed():
                    ws_preview = struct.pack('>IQ', 0, stamp_ns) + jpeg_bytes
                    schedule = False
                    with self._ws_preview_lock:
                        self._latest_ws_preview = ws_preview
                        if not self._ws_preview_pending:
                            self._ws_preview_pending = True
                            schedule = True
                    if schedule:
                        asyncio.run_coroutine_threadsafe(self._flush_ws_preview(), self._loop)
            except Exception as exc:
                self.get_logger().error(f'Preview worker error: {exc}')

    async def _flush_ws_preview(self) -> None:
        try:
            while True:
                with self._ws_preview_lock:
                    payload = self._latest_ws_preview
                    self._latest_ws_preview = None
                    if payload is None:
                        self._ws_preview_pending = False
                        return
                await self._broadcast_ws(payload)
        except Exception as exc:
            with self._ws_preview_lock:
                self._ws_preview_pending = False
            self.get_logger().error(f'WS preview flush error: {exc}')

    async def _broadcast_ws(self, payload: bytes, opcode: int = 0x2) -> None:
        frame = _ws_pack_frame(opcode, payload)
        with self._ws_clients_lock:
            targets = list(self._ws_clients)
        for writer in targets:
            try:
                writer.write(frame)
                await writer.drain()
            except Exception:
                pass

    async def _ws_handler(self, reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
        try:
            req = await reader.readuntil(b'\r\n\r\n')
        except Exception:
            writer.close()
            return
        key = ''
        for line in req.decode('latin-1').split('\r\n'):
            if line.lower().startswith('sec-websocket-key:'):
                key = line.split(':', 1)[1].strip()
                break
        if not key:
            writer.write(b'HTTP/1.1 400 Bad Request\r\n\r\n')
            await writer.drain()
            writer.close()
            return
        accept = base64.b64encode(hashlib.sha1((key + _WS_GUID).encode()).digest()).decode()
        resp = (
            'HTTP/1.1 101 Switching Protocols\r\n'
            'Upgrade: websocket\r\n'
            'Connection: Upgrade\r\n'
            f'Sec-WebSocket-Accept: {accept}\r\n\r\n'
        )
        writer.write(resp.encode('latin-1'))
        await writer.drain()

        sock = writer.get_extra_info('socket')
        if sock is not None:
            try:
                sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            except OSError:
                pass

        with self._ws_clients_lock:
            self._ws_clients.add(writer)
        self._link_state = LinkHealth.OPTIMAL
        self.get_logger().info('Ground Station WebSocket connected')
        try:
            while True:
                opcode, payload = await _ws_read_frame(reader)
                if opcode == 0x8:  # close
                    break
                if opcode == 0x9:  # ping -> pong
                    writer.write(_ws_pack_frame(0xA, payload))
                    await writer.drain()
                    continue
                if opcode in (0x1, 0x2):
                    try:
                        data = json.loads(payload.decode('utf-8'))
                        ack = DefectAck()
                        ack.header.stamp = self.get_clock().now().to_msg()
                        ack.defect_id = str(data.get('defect_id', ''))
                        ack.sha256 = str(data.get('sha256', ''))
                        ack.accepted = bool(data.get('accepted', True))
                        self._ack_pub.publish(ack)
                    except Exception as exc:
                        self.get_logger().warn(f'Invalid ACK from GS: {exc}')
        except (asyncio.IncompleteReadError, ConnectionError):
            pass
        finally:
            with self._ws_clients_lock:
                self._ws_clients.discard(writer)
            writer.close()
            self.get_logger().info('Ground Station WebSocket disconnected')

    def _run_ws_thread(self) -> None:
        async def runner() -> None:
            self._loop = asyncio.get_running_loop()
            server = await asyncio.start_server(self._ws_handler, self._ws_host, self._ws_port)
            async with server:
                await server.serve_forever()

        asyncio.run(runner())


def main(args=None) -> None:
    rclpy.init(args=args)
    node = TelemetryBridgeNode()
    try:
        rclpy.spin(node)
    except KeyboardInterrupt:
        pass
    finally:
        node.destroy_node()
        rclpy.shutdown()


if __name__ == '__main__':
    main()
