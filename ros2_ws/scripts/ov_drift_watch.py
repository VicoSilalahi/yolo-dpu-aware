#!/usr/bin/env python3
"""Live OpenVINS drift watcher (low-CPU edition).

Subscribes to /ov_msckf/odomimu, logs to CSV at a capped rate (default 10 Hz,
OpenVINS publishes at IMU rate ~160-200 Hz), and prints a once-per-second
summary: position, distance from initial sample, accumulated path length,
orientation, speed, and pose covariance.

It also warns if the estimate diverges (|p| from origin > scale or speed >
max_speed), which lets you restart OpenVINS before it runs away.

Run inside kv260-ros2 after sourcing ROS 2 and /workspace/ros2_ws/install:
  python3 /workspace/ros2_ws/scripts/ov_drift_watch.py --csv /tmp/ov_drift.csv
"""
import argparse
import csv
import math
import time

import rclpy
from rclpy.node import Node
from nav_msgs.msg import Odometry


def quat_to_rpy(x, y, z, w):
    # Hamilton xyzw -> roll, pitch, yaw (rad)
    sinr_cosp = 2.0 * (w * x + y * z)
    cosr_cosp = 1.0 - 2.0 * (x * x + y * y)
    roll = math.atan2(sinr_cosp, cosr_cosp)
    sinp = 2.0 * (w * y - z * x)
    if abs(sinp) >= 1.0:
        pitch = math.copysign(math.pi / 2.0, sinp)
    else:
        pitch = math.asin(sinp)
    siny_cosp = 2.0 * (w * z + x * y)
    cosy_cosp = 1.0 - 2.0 * (y * y + z * z)
    yaw = math.atan2(siny_cosp, cosy_cosp)
    return roll, pitch, yaw


class DriftWatcher(Node):
    def __init__(self, csv_path, log_hz, max_pos, max_speed):
        super().__init__("ov_drift_watch")
        self.csv_path = csv_path
        self.log_period = 1.0 / max(log_hz, 0.1)
        self.max_pos = max_pos
        self.max_speed = max_speed
        self.f = open(csv_path, "w", newline="")
        self.w = csv.writer(self.f)
        self.w.writerow([
            "stamp", "wall", "x", "y", "z", "qx", "qy", "qz", "qw",
            "vx", "vy", "vz", "path_len", "disp_from_start",
            "sx", "sy", "sz", "sroll", "spitch", "syaw",
        ])
        self.create_subscription(Odometry, "/ov_msckf/odomimu", self.cb, 10)
        self.t0 = None
        self.p0 = None
        self.prev_p = None
        self.path_len = 0.0
        self.last_print = 0.0
        self.last_log = 0.0
        self.last_flush = 0.0
        self.last_warn = 0.0
        self.count = 0
        self.logged = 0
        self.get_logger().info(
            f"waiting for /ov_msckf/odomimu (OpenVINS publishes after init + 1 s); "
            f"CSV {log_hz:g} Hz -> {csv_path}"
        )

    def cb(self, msg):
        p = msg.pose.pose.position
        q = msg.pose.pose.orientation
        v = msg.twist.twist.linear
        stamp = msg.header.stamp.sec + msg.header.stamp.nanosec * 1e-9
        now = time.time()

        if self.t0 is None:
            self.t0 = stamp
            self.p0 = (p.x, p.y, p.z)
            self.prev_p = self.p0
        dp = (p.x - self.prev_p[0], p.y - self.prev_p[1], p.z - self.prev_p[2])
        self.path_len += math.sqrt(dp[0] ** 2 + dp[1] ** 2 + dp[2] ** 2)
        self.prev_p = (p.x, p.y, p.z)

        disp = math.sqrt(
            (p.x - self.p0[0]) ** 2
            + (p.y - self.p0[1]) ** 2
            + (p.z - self.p0[2]) ** 2
        )
        speed = math.sqrt(v.x ** 2 + v.y ** 2 + v.z ** 2)
        self.count += 1

        # Decimate the CSV; OpenVINS odomimu runs at IMU rate.
        if now - self.last_log >= self.log_period:
            self.last_log = now
            roll, pitch, yaw = quat_to_rpy(q.x, q.y, q.z, q.w)
            cov = msg.pose.covariance
            sx = math.sqrt(max(cov[0], 0.0))
            sy = math.sqrt(max(cov[7], 0.0))
            sz = math.sqrt(max(cov[14], 0.0))
            sroll = math.sqrt(max(cov[21], 0.0))
            spitch = math.sqrt(max(cov[28], 0.0))
            syaw = math.sqrt(max(cov[35], 0.0))
            self.w.writerow([
                f"{stamp:.9f}", f"{now:.6f}",
                f"{p.x:.6f}", f"{p.y:.6f}", f"{p.z:.6f}",
                f"{q.x:.6f}", f"{q.y:.6f}", f"{q.z:.6f}", f"{q.w:.6f}",
                f"{v.x:.6f}", f"{v.y:.6f}", f"{v.z:.6f}",
                f"{self.path_len:.6f}", f"{disp:.6f}",
                f"{sx:.6f}", f"{sy:.6f}", f"{sz:.6f}",
                f"{sroll:.6f}", f"{spitch:.6f}", f"{syaw:.6f}",
            ])
            self.logged += 1
            if now - self.last_flush >= 1.0:
                self.last_flush = now
                self.f.flush()

        if now - self.last_print >= 1.0:
            self.last_print = now
            t_rel = stamp - self.t0
            self.get_logger().info(
                f"t={t_rel:6.1f}s p=({p.x:+.3f},{p.y:+.3f},{p.z:+.3f})m "
                f"disp0={disp:.3f}m path={self.path_len:.3f}m "
                f"rpy=({math.degrees(roll):+.1f},{math.degrees(pitch):+.1f},{math.degrees(yaw):+.1f})deg "
                f"v={speed:.3f}m/s "
                f"sigma_p=({sx:.3f},{sy:.3f},{sz:.3f})m "
                f"msgs={self.count} rows={self.logged}"
            )

        # Divergence watchdog: runaway pose / velocity.
        if (disp > self.max_pos or speed > self.max_speed) and now - self.last_warn >= 2.0:
            self.last_warn = now
            self.get_logger().error(
                f"DIVERGING: disp0={disp:.2f}m speed={speed:.2f}m/s p=({p.x:.2f},{p.y:.2f},{p.z:.2f}) "
                "- restart ov_msckf and re-initialize"
            )


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--csv", default="/tmp/ov_drift.csv")
    ap.add_argument("--hz", type=float, default=10.0, help="CSV logging rate (Hz), default 10")
    ap.add_argument("--max-pos", type=float, default=10.0, help="warn when |p-p0| exceeds this (m)")
    ap.add_argument("--max-speed", type=float, default=3.0, help="warn when speed exceeds this (m/s)")
    args = ap.parse_args()
    rclpy.init()
    node = DriftWatcher(args.csv, args.hz, args.max_pos, args.max_speed)
    try:
        rclpy.spin(node)
    except KeyboardInterrupt:
        pass
    finally:
        node.f.close()
        node.destroy_node()
        rclpy.shutdown()


if __name__ == "__main__":
    main()
