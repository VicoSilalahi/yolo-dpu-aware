#!/usr/bin/env python3
"""Tiny browser MJPEG viewer for the D455 IR stereo pair + OpenVINS tracks.

Serves:
  /            HTML page with raw stereo stream + OpenVINS track overlay
  /stream      raw infra1+infra2 side-by-side MJPEG
  /tracks      OpenVINS /ov_msckf/trackhist MJPEG (when OpenVINS is running)
  /snapshot.jpg   single raw frame
  /tracks.jpg     single track-overlay frame

Run inside kv260-ros2 after sourcing ROS 2:
  source /opt/ros/humble/setup.bash
  python3 /workspace/ros2_ws/scripts/ov_camera_view.py --port 8080
Then open http://10.8.102.216:8080 (or via SSH tunnel -L 8080:localhost:8080).
"""
import argparse
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import cv2
import numpy as np
import rclpy
from rclpy.node import Node
from rclpy.qos import qos_profile_sensor_data
from sensor_msgs.msg import Image


def decode_image(msg, as_bgr=False):
    arr = np.frombuffer(msg.data, dtype=np.uint8)
    enc = msg.encoding
    if enc in ("mono8", "8UC1"):
        img = arr.reshape(msg.height, msg.width)
        if as_bgr:
            img = cv2.cvtColor(img, cv2.COLOR_GRAY2BGR)
        return img
    if enc in ("bgr8", "8UC3"):
        return arr.reshape(msg.height, msg.width, 3)
    if enc in ("rgb8",):
        img = arr.reshape(msg.height, msg.width, 3)
        return cv2.cvtColor(img, cv2.COLOR_RGB2BGR)
    return None


class CameraView(Node):
    def __init__(self):
        super().__init__("ov_camera_view")
        self.lock = threading.Lock()
        self.frames = {"infra1": None, "infra2": None, "tracks": None}
        self.stamps = {"infra1": 0.0, "infra2": 0.0, "tracks": 0.0}
        self.create_subscription(
            Image, "/camera/camera/infra1/image_rect_raw",
            lambda m: self.cb_raw("infra1", m), qos_profile_sensor_data)
        self.create_subscription(
            Image, "/camera/camera/infra2/image_rect_raw",
            lambda m: self.cb_raw("infra2", m), qos_profile_sensor_data)
        # OpenVINS annotated track image (published only when it has a subscriber)
        self.create_subscription(
            Image, "/ov_msckf/trackhist",
            self.cb_tracks, qos_profile_sensor_data)

    def cb_raw(self, name, msg):
        img = decode_image(msg, as_bgr=False)
        if img is None:
            return
        with self.lock:
            self.frames[name] = img.copy()
            self.stamps[name] = time.time()

    def cb_tracks(self, msg):
        img = decode_image(msg, as_bgr=True)
        if img is None:
            return
        with self.lock:
            self.frames["tracks"] = img.copy()
            self.stamps["tracks"] = time.time()

    def raw_jpg(self):
        with self.lock:
            a = self.frames["infra1"]
            b = self.frames["infra2"]
        if a is None and b is None:
            return None
        h = a.shape[0] if a is not None else b.shape[0]
        w = a.shape[1] if a is not None else b.shape[1]
        left = a if a is not None else np.zeros((h, w), np.uint8)
        right = b if b is not None else np.zeros((h, w), np.uint8)
        img = cv2.cvtColor(np.hstack([left, right]), cv2.COLOR_GRAY2BGR)
        cv2.putText(img, "infra1 (left)", (10, 24), cv2.FONT_HERSHEY_SIMPLEX, 0.7, (0, 255, 0), 2)
        cv2.putText(img, "infra2 (right)", (w + 10, 24), cv2.FONT_HERSHEY_SIMPLEX, 0.7, (0, 255, 0), 2)
        # Compress for the network: downscale + moderate JPEG quality.
        tw = 800
        th = max(1, int(img.shape[0] * tw / img.shape[1]))
        img = cv2.resize(img, (tw, th), interpolation=cv2.INTER_AREA)
        ok, jpg = cv2.imencode(".jpg", img, [
            int(cv2.IMWRITE_JPEG_QUALITY), 45,
            int(cv2.IMWRITE_JPEG_OPTIMIZE), 1,
        ])
        return jpg.tobytes() if ok else None

    def tracks_jpg(self):
        with self.lock:
            img = self.frames["tracks"]
            fresh = (time.time() - self.stamps["tracks"]) < 2.0
        if img is None or not fresh:
            return None
        tw = 960
        th = max(1, int(img.shape[0] * tw / img.shape[1]))
        img = cv2.resize(img, (tw, th), interpolation=cv2.INTER_AREA)
        ok, jpg = cv2.imencode(".jpg", img, [
            int(cv2.IMWRITE_JPEG_QUALITY), 55,
            int(cv2.IMWRITE_JPEG_OPTIMIZE), 1,
        ])
        return jpg.tobytes() if ok else None


class Handler(BaseHTTPRequestHandler):
    node = None

    def log_message(self, *args):
        pass

    def _send_jpg(self, jpg):
        self.send_response(200)
        self.send_header("Content-Type", "image/jpeg")
        self.send_header("Content-Length", str(len(jpg)))
        self.end_headers()
        self.wfile.write(jpg)

    def _stream(self, getter, sleep_s=0.1):
        self.send_response(200)
        self.send_header("Content-Type", "multipart/x-mixed-replace; boundary=frame")
        self.end_headers()
        try:
            while True:
                jpg = getter()
                if jpg is None:
                    time.sleep(0.1)
                    continue
                self.wfile.write(b"--frame\r\nContent-Type: image/jpeg\r\n")
                self.wfile.write(f"Content-Length: {len(jpg)}\r\n\r\n".encode())
                self.wfile.write(jpg)
                self.wfile.write(b"\r\n")
                self.wfile.flush()
                time.sleep(sleep_s)
        except (BrokenPipeError, ConnectionResetError):
            pass

    def do_GET(self):
        p = self.path.split("?")[0].rstrip("/")
        if p in ("", "/index.html"):
            html = b"""<!doctype html><html><head><title>D455 IR + OpenVINS tracks</title></head>
<body style="margin:0;background:#111;color:#ddd;font-family:sans-serif;text-align:center">
<div style="padding:6px;font-size:14px">Raw stereo (left: infra1, right: infra2)</div>
<img src="/stream" style="width:100%;max-width:1280px;height:auto;display:block;margin:0 auto">
<div style="padding:6px;font-size:14px">OpenVINS tracked features (trackhist) &mdash; appears after OpenVINS starts</div>
<img src="/tracks" style="width:100%;max-width:960px;height:auto;display:block;margin:0 auto">
</body></html>"""
            self.send_response(200)
            self.send_header("Content-Type", "text/html")
            self.send_header("Content-Length", str(len(html)))
            self.end_headers()
            self.wfile.write(html)
        elif p == "/stream":
            self._stream(self.node.raw_jpg)
        elif p == "/tracks":
            self._stream(self.node.tracks_jpg)
        elif p == "/snapshot.jpg":
            jpg = self.node.raw_jpg()
            if jpg is None:
                self.send_error(503, "no frames yet")
            else:
                self._send_jpg(jpg)
        elif p == "/tracks.jpg":
            jpg = self.node.tracks_jpg()
            if jpg is None:
                self.send_error(503, "no recent trackhist frame (is OpenVINS running/initialized?)")
            else:
                self._send_jpg(jpg)
        else:
            self.send_error(404)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--host", default="0.0.0.0")
    args = ap.parse_args()
    rclpy.init()
    node = CameraView()
    Handler.node = node
    server = ThreadingHTTPServer((args.host, args.port), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    print(f"Camera view: http://<kria-ip>:{args.port}  (/stream, /tracks, /snapshot.jpg, /tracks.jpg)", flush=True)
    try:
        rclpy.spin(node)
    except KeyboardInterrupt:
        pass
    finally:
        server.shutdown()
        node.destroy_node()
        rclpy.shutdown()


if __name__ == "__main__":
    main()
