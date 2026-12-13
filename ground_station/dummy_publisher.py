#!/usr/bin/env python3
"""Dummy ROS 2 data source for testing comm_telemetry_node + ground_station."""

import os
import tempfile
import time
import uuid

import cv2
import numpy as np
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
        self.create_timer(0.1, self._pub_image)   # 10 Hz
        self.create_timer(2.0, self._pub_record)  # 0.5 Hz

    def _pub_image(self) -> None:
        img = np.zeros((480, 640, 3), dtype=np.uint8)
        cv2.putText(
            img,
            f'DUMMY FRAME {self._frame_idx}',
            (40, 240),
            cv2.FONT_HERSHEY_SIMPLEX,
            1.2,
            (0, 255, 0),
            2,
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
        cv2.putText(img, f'crack {uid[:6]}', (105, 90), cv2.FONT_HERSHEY_SIMPLEX, 0.7, (0, 0, 255), 2)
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
        self.get_logger().info(f'Published dummy DefectRecord {uid[:8]}')


def main() -> None:
    rclpy.init()
    node = DummySourceNode()
    try:
        rclpy.spin(node)
    except KeyboardInterrupt:
        pass
    finally:
        node.destroy_node()
        rclpy.shutdown()


if __name__ == '__main__':
    main()
