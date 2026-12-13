"""Sub-system 5: Communication & Telemetry Bridge (KV260)."""

import asyncio
import hashlib
import json
import os
import socket
import struct
import threading
import time

import cv2
import numpy as np
import rclpy
from rclpy.node import Node
from rclpy.qos import DurabilityPolicy, QoSProfile, ReliabilityPolicy
from sensor_msgs.msg import Image

from inspection_interfaces.msg import DefectAck, DefectRecord, LinkHealth

try:
    import websockets
except ImportError:
    websockets = None


def _encode_ws_frame(meta: dict, jpeg_bytes: bytes) -> bytes:
    """Pack [4-byte big-endian json_len][JSON][JPEG] per ICD-20."""
    json_bytes = json.dumps(meta).encode('utf-8')
    return struct.pack('>I', len(json_bytes)) + json_bytes + jpeg_bytes


class TelemetryBridgeNode(Node):
    """Bridges ROS 2 defect records & preview video to the Ground Station."""

    def __init__(self) -> None:
        super().__init__('telemetry_bridge_node')
        self.declare_parameter('records_topic', '/inspection/records')
        self.declare_parameter('image_topic', '/camera/color/image_raw')
        self.declare_parameter('ws_host', '0.0.0.0')
        self.declare_parameter('ws_port', 8765)
        self.declare_parameter('gs_ip', '127.0.0.1')
        self.declare_parameter('udp_port', 5600)
        self.declare_parameter('preview_fps', 10.0)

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

        latched_qos = QoSProfile(
            depth=1,
            reliability=ReliabilityPolicy.RELIABLE,
            durability=DurabilityPolicy.TRANSIENT_LOCAL,
        )
        self._health_pub = self.create_publisher(LinkHealth, '/telemetry/link_health', latched_qos)
        self._ack_pub = self.create_publisher(DefectAck, '/telemetry/defect_ack', 10)

        records_topic = self.get_parameter('records_topic').value
        image_topic = self.get_parameter('image_topic').value
        self.create_subscription(DefectRecord, records_topic, self._on_record, 10)
        self.create_subscription(Image, image_topic, self._on_image, 1)
        self.create_timer(1.0, self._publish_health)

        if websockets is None:
            self.get_logger().error('python3-websockets not installed; WS server disabled')
        else:
            t = threading.Thread(target=self._run_ws_thread, daemon=True)
            t.start()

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
        if self._loop is not None:
            asyncio.run_coroutine_threadsafe(self._broadcast_ws(payload), self._loop)

    def _on_image(self, msg: Image) -> None:
        if self._link_state >= LinkHealth.DEGRADED:
            return
        now = time.monotonic()
        if now - self._last_preview_t < self._preview_interval:
            return
        self._last_preview_t = now

        arr = np.frombuffer(msg.data, dtype=np.uint8)
        if msg.encoding in ('rgb8', 'bgr8'):
            img = arr.reshape((msg.height, msg.width, 3))
            if msg.encoding == 'rgb8':
                img = cv2.cvtColor(img, cv2.COLOR_RGB2BGR)
        else:
            return

        small = cv2.resize(img, (480, 360))
        ok, enc = cv2.imencode('.jpg', small, [cv2.IMWRITE_JPEG_QUALITY, 70])
        if ok and len(enc) < 60000:
            try:
                self._udp_sock.sendto(enc.tobytes(), (self._gs_ip, self._udp_port))
            except OSError:
                pass

    async def _broadcast_ws(self, payload: bytes) -> None:
        with self._ws_clients_lock:
            targets = list(self._ws_clients)
        for ws in targets:
            try:
                await ws.send(payload)
            except Exception:
                pass

    async def _ws_handler(self, websocket, _path=None) -> None:
        with self._ws_clients_lock:
            self._ws_clients.add(websocket)
        self.get_logger().info('Ground Station WebSocket connected')
        try:
            async for raw in websocket:
                try:
                    data = json.loads(raw)
                    ack = DefectAck()
                    ack.header.stamp = self.get_clock().now().to_msg()
                    ack.defect_id = str(data.get('defect_id', ''))
                    ack.sha256 = str(data.get('sha256', ''))
                    ack.accepted = bool(data.get('accepted', True))
                    self._ack_pub.publish(ack)
                except Exception as exc:
                    self.get_logger().warn(f'Invalid ACK from GS: {exc}')
        finally:
            with self._ws_clients_lock:
                self._ws_clients.discard(websocket)
            self.get_logger().info('Ground Station WebSocket disconnected')

    def _run_ws_thread(self) -> None:
        async def runner() -> None:
            self._loop = asyncio.get_running_loop()
            async with websockets.serve(self._ws_handler, self._ws_host, self._ws_port):
                await asyncio.Future()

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
