#!/usr/bin/env python3
"""Simple TF2 broadcaster that pans camera_color_optical_frame back and forth in building frame."""
import argparse
import math
import time

import rclpy
from geometry_msgs.msg import TransformStamped
from rclpy.node import Node
from tf2_ros import TransformBroadcaster


class MockPanTF(Node):
    def __init__(self, speed: float, span: float) -> None:
        super().__init__("mock_pan_tf")
        # TF2 broadcaster to publish camera pose in the building frame
        self.br = TransformBroadcaster(self)
        self.speed = speed
        self.span = span
        self.t0 = time.monotonic()
        # Publish TF at 20 Hz so defect_fusion_storage_node always has a fresh transform
        self.create_timer(0.05, self.publish_tf)

    def publish_tf(self) -> None:
        dt = time.monotonic() - self.t0
        # Smooth cosine pan between 0 and span meters along the X axis
        x = 0.5 * self.span * (1.0 - math.cos(math.pi * self.speed * dt / max(self.span, 1e-3)))

        # Populate TransformStamped (building -> camera_color_optical_frame)
        msg = TransformStamped()
        msg.header.stamp = self.get_clock().now().to_msg()
        msg.header.frame_id = "building"
        msg.child_frame_id = "camera_color_optical_frame"
        msg.transform.translation.x = x
        msg.transform.translation.y = 0.0
        msg.transform.translation.z = 0.0
        msg.transform.rotation.w = 1.0  # Identity rotation
        self.br.sendTransform(msg)


def main() -> None:
    # Parse pan speed (m/s) and total pan distance (m)
    parser = argparse.ArgumentParser()
    parser.add_argument("--speed", type=float, default=0.2, help="Pan speed in m/s (default: 0.2)")
    parser.add_argument("--span", type=float, default=2.0, help="Pan distance in meters (default: 2.0)")
    args, _ = parser.parse_known_args()

    # Initialize ROS 2 node and spin until Ctrl+C
    rclpy.init()
    node = MockPanTF(args.speed, args.span)
    try:
        rclpy.spin(node)
    except KeyboardInterrupt:
        pass
    finally:
        node.destroy_node()
        rclpy.shutdown()


if __name__ == "__main__":
    main()
