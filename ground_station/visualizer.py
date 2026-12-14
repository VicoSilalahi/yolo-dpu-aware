#!/usr/bin/env python3
"""KV260 Ground Station Visualizer (PySide6 + ICD-20 WebSocket)."""

import argparse
import os
import sys
import threading
import time

import cv2
import numpy as np

from ws_client import GroundStationWSClient


def _run_headless(host: str, port: int, out_dir: str) -> None:
    stop_evt = threading.Event()
    frames = [0]

    def on_status(s: str) -> None:
        print(f'[WS] Status: {s}')

    def on_frame(_jpeg: bytes, dets: list, stats: dict) -> None:
        frames[0] += 1
        if frames[0] % 30 == 0:
            print(
                f"[FRAME #{frames[0]}] VID={stats['video_fps']:.1f}fps "
                f"INF={stats['infer_fps']:.1f}fps BW={stats['mbps']:.2f}Mbps "
                f"GAP={stats['last_gap_ms']:.0f}ms JIT={stats['jitter_ms']:.0f}ms "
                f"Defects={len(dets)}"
            )

    def on_telemetry(msg: dict) -> None:
        d = msg.get('drone', {})
        ins = msg.get('inspection', {})
        print(
            f"[TEL] Pos=({d.get('x', 0):.1f},{d.get('y', 0):.1f},{d.get('z', 0):.1f}) "
            f"Bat={d.get('battery_pct', 0):.0f}%({d.get('battery_v', 0):.1f}V) "
            f"Dist={ins.get('facade_dist_m', 0):.2f}m [{ins.get('proximity_alert', 'UNKNOWN')}]"
        )

    def on_record(meta: dict, snap: str) -> None:
        print(
            f"[DEFECT] {meta.get('class_name')} conf={meta.get('confidence', 0):.2f} "
            f"len={meta.get('length_cm', 0):.1f}cm snap={os.path.basename(snap)}"
        )

    client = GroundStationWSClient(
        host, port, out_dir,
        on_status=on_status, on_frame=on_frame,
        on_telemetry=on_telemetry, on_record=on_record,
    )
    client.start()
    try:
        while not stop_evt.is_set():
            time.sleep(0.5)
    except KeyboardInterrupt:
        pass
    finally:
        client.stop()


def _run_gui(host: str, port: int, out_dir: str) -> None:
    from PySide6.QtCore import Qt, Signal, QObject
    from PySide6.QtGui import QColor, QImage, QPainter, QPen, QPixmap
    from PySide6.QtWidgets import (
        QApplication,
        QCheckBox,
        QFormLayout,
        QGroupBox,
        QHBoxLayout,
        QHeaderView,
        QLabel,
        QLineEdit,
        QMainWindow,
        QProgressBar,
        QPushButton,
        QSpinBox,
        QSplitter,
        QTableWidget,
        QTableWidgetItem,
        QVBoxLayout,
        QWidget,
    )

    class Signals(QObject):
        status = Signal(str)
        frame = Signal(bytes, list, dict)
        telemetry = Signal(dict)
        record = Signal(dict, str)

    class FrameTimeSparkline(QWidget):
        def __init__(self) -> None:
            super().__init__()
            self._gaps: list[float] = []
            self.setMinimumHeight(64)

        def set_gaps(self, gaps: list[float]) -> None:
            self._gaps = list(gaps)
            self.update()

        def paintEvent(self, _event) -> None:
            p = QPainter(self)
            p.fillRect(self.rect(), QColor('#12161c'))
            if len(self._gaps) < 2:
                return
            w, h = self.width(), self.height()
            max_g = max(100.0, max(self._gaps))
            p.setPen(QPen(QColor('#2c3440'), 1, Qt.DashLine))
            y_33 = int(h - (33.3 / max_g) * (h - 8) - 4)
            p.drawLine(0, y_33, w, y_33)
            p.setPen(QPen(QColor('#38bdf8'), 2))
            step = w / max(1, len(self._gaps) - 1)
            for i in range(1, len(self._gaps)):
                x1, x2 = int((i - 1) * step), int(i * step)
                y1 = int(h - (self._gaps[i - 1] / max_g) * (h - 8) - 4)
                y2 = int(h - (self._gaps[i] / max_g) * (h - 8) - 4)
                p.drawLine(x1, y1, x2, y2)

    class GroundStationWindow(QMainWindow):
        def __init__(self) -> None:
            super().__init__()
            self.setWindowTitle('KV260 Drone Inspection Ground Station')
            self.resize(1280, 820)
            self._signals = Signals()
            self._client: GroundStationWSClient | None = None
            self._last_bgr: np.ndarray | None = None

            self._signals.status.connect(self._on_status)
            self._signals.frame.connect(self._on_frame)
            self._signals.telemetry.connect(self._on_telemetry)
            self._signals.record.connect(self._on_record)

            root = QWidget()
            self.setCentralWidget(root)
            main_lay = QVBoxLayout(root)

            # Top Connection Bar
            top = QHBoxLayout()
            self._host_in = QLineEdit(host)
            self._host_in.setFixedWidth(160)
            self._port_in = QSpinBox()
            self._port_in.setRange(1, 65535)
            self._port_in.setValue(port)
            self._conn_btn = QPushButton('Disconnect')
            self._conn_btn.clicked.connect(self._toggle_conn)
            self._status_lbl = QLabel('CONNECTING')
            self._status_lbl.setStyleSheet('font-weight: bold; padding: 4px 8px;')
            self._bbox_chk = QCheckBox('Show BBoxes')
            self._bbox_chk.setChecked(True)
            self._snap_btn = QPushButton('Save Snapshot')
            self._snap_btn.clicked.connect(self._save_snapshot)

            top.addWidget(QLabel('Host:'))
            top.addWidget(self._host_in)
            top.addWidget(QLabel('Port:'))
            top.addWidget(self._port_in)
            top.addWidget(self._conn_btn)
            top.addWidget(self._status_lbl)
            top.addStretch()
            top.addWidget(self._bbox_chk)
            top.addWidget(self._snap_btn)
            main_lay.addLayout(top)

            # Middle Splitter: Video (left) + Telemetry/Diagnostics (right)
            mid_split = QSplitter(Qt.Horizontal)

            self._video_lbl = QLabel('Waiting for video stream...')
            self._video_lbl.setAlignment(Qt.AlignCenter)
            self._video_lbl.setMinimumSize(640, 420)
            self._video_lbl.setStyleSheet('background-color: #0d1117; color: #8b949e; border: 1px solid #30363d;')
            mid_split.addWidget(self._video_lbl)

            right_w = QWidget()
            right_lay = QVBoxLayout(right_w)
            right_lay.setContentsMargins(4, 0, 0, 0)

            # Frame Time & Link Diagnostics
            diag_grp = QGroupBox('Frame Time & Link Diagnostics')
            diag_lay = QVBoxLayout(diag_grp)
            diag_form = QFormLayout()
            self._lbl_vfps = QLabel('0.0 fps')
            self._lbl_ifps = QLabel('0.0 fps')
            self._lbl_bw = QLabel('0.00 Mbps')
            self._lbl_gap = QLabel('0.0 ms')
            self._lbl_jit = QLabel('0.0 ms')
            self._lbl_freeze = QLabel('OK (0 freezes)')
            diag_form.addRow('Video FPS:', self._lbl_vfps)
            diag_form.addRow('Infer FPS:', self._lbl_ifps)
            diag_form.addRow('Bandwidth:', self._lbl_bw)
            diag_form.addRow('Frame Gap:', self._lbl_gap)
            diag_form.addRow('Jitter (EMA):', self._lbl_jit)
            diag_form.addRow('Link Health:', self._lbl_freeze)
            diag_lay.addLayout(diag_form)
            self._spark = FrameTimeSparkline()
            diag_lay.addWidget(self._spark)
            right_lay.addWidget(diag_grp)

            # Drone & Inspection Telemetry
            tel_grp = QGroupBox('Drone & Inspection Telemetry')
            tel_form = QFormLayout(tel_grp)
            self._lbl_gps = QLabel('0.00000, 0.00000 (0.0 m)')
            self._lbl_local = QLabel('X: 0.0  Y: 0.0  Z: 0.0 m')
            self._lbl_yaw = QLabel('0.0°')
            self._bat_bar = QProgressBar()
            self._bat_bar.setRange(0, 100)
            self._lbl_bat_v = QLabel('0.00 V')
            self._lbl_facade = QLabel('0.00 m  |  Tilt: 0.0°  |  GSD: 0.00 mm/px')
            self._lbl_prox = QLabel('UNKNOWN')
            self._lbl_prox.setStyleSheet('font-weight: bold;')
            tel_form.addRow('GPS (Lat,Lon,Alt):', self._lbl_gps)
            tel_form.addRow('Local Pos:', self._lbl_local)
            tel_form.addRow('Heading (Yaw):', self._lbl_yaw)
            tel_form.addRow('Battery %:', self._bat_bar)
            tel_form.addRow('Battery Voltage:', self._lbl_bat_v)
            tel_form.addRow('Facade:', self._lbl_facade)
            tel_form.addRow('Proximity Alert:', self._lbl_prox)
            right_lay.addWidget(tel_grp)
            right_lay.addStretch()

            mid_split.addWidget(right_w)
            mid_split.setSizes([820, 440])

            # Bottom Splitter: Defect Log Table + Snapshot Preview
            bot_split = QSplitter(Qt.Horizontal)
            self._table = QTableWidget(0, 6)
            self._table.setHorizontalHeaderLabels(['Time', 'Class', 'Conf', 'Length (cm)', 'Area (cm²)', 'UUID'])
            self._table.horizontalHeader().setSectionResizeMode(QHeaderView.Stretch)
            self._table.setSelectionBehavior(QTableWidget.SelectRows)
            self._table.itemSelectionChanged.connect(self._on_row_selected)
            bot_split.addWidget(self._table)

            self._snap_preview = QLabel('Select a defect to preview snapshot')
            self._snap_preview.setAlignment(Qt.AlignCenter)
            self._snap_preview.setMinimumWidth(280)
            self._snap_preview.setStyleSheet('background-color: #0d1117; color: #8b949e; border: 1px solid #30363d;')
            bot_split.addWidget(self._snap_preview)
            bot_split.setSizes([920, 340])

            v_split = QSplitter(Qt.Vertical)
            v_split.addWidget(mid_split)
            v_split.addWidget(bot_split)
            v_split.setSizes([560, 220])
            main_lay.addWidget(v_split)

            self._connect()

        def _connect(self) -> None:
            if self._client:
                self._client.stop()
            self._client = GroundStationWSClient(
                self._host_in.text().strip(),
                int(self._port_in.value()),
                out_dir,
                on_status=self._signals.status.emit,
                on_frame=self._signals.frame.emit,
                on_telemetry=self._signals.telemetry.emit,
                on_record=self._signals.record.emit,
            )
            self._client.start()
            self._conn_btn.setText('Disconnect')

        def _toggle_conn(self) -> None:
            if self._client is not None:
                self._client.stop()
                self._client = None
                self._conn_btn.setText('Connect')
                self._on_status('DISCONNECTED')
            else:
                self._connect()

        def _on_status(self, s: str) -> None:
            self._status_lbl.setText(s)
            color = '#22c55e' if s == 'CONNECTED' else ('#f59e0b' if 'CONNECT' in s else '#ef4444')
            self._status_lbl.setStyleSheet(f'font-weight: bold; color: {color}; padding: 4px 8px;')

        def _on_frame(self, jpeg: bytes, dets: list, stats: dict) -> None:
            img = cv2.imdecode(np.frombuffer(jpeg, dtype=np.uint8), cv2.IMREAD_COLOR)
            if img is None:
                return
            self._last_bgr = img.copy()
            if self._bbox_chk.isChecked():
                h, w = img.shape[:2]
                sx, sy = w / 640.0, h / 480.0
                for d in dets:
                    x1, y1, x2, y2 = d.get('bbox_xyxy', [0, 0, 0, 0])
                    p1, p2 = (int(x1 * sx), int(y1 * sy)), (int(x2 * sx), int(y2 * sy))
                    cv2.rectangle(img, p1, p2, (0, 0, 255), 2)
                    lbl = f"{d.get('class_name')} {d.get('confidence', 0):.2f} L={d.get('length_cm', 0):.1f}cm"
                    cv2.putText(img, lbl, (p1[0], max(16, p1[1] - 6)), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 255), 1)

            rgb = cv2.cvtColor(img, cv2.COLOR_BGR2RGB)
            qimg = QImage(rgb.data, rgb.shape[1], rgb.shape[0], rgb.strides[0], QImage.Format_RGB888)
            pix = QPixmap.fromImage(qimg).scaled(
                self._video_lbl.size(), Qt.KeepAspectRatio, Qt.SmoothTransformation
            )
            self._video_lbl.setPixmap(pix)

            self._lbl_vfps.setText(f"{stats.get('video_fps', 0.0):.1f} fps")
            self._lbl_ifps.setText(f"{stats.get('infer_fps', 0.0):.1f} fps")
            self._lbl_bw.setText(f"{stats.get('mbps', 0.0):.2f} Mbps")
            self._lbl_gap.setText(f"{stats.get('last_gap_ms', 0.0):.1f} ms")
            self._lbl_jit.setText(f"{stats.get('jitter_ms', 0.0):.1f} ms")
            freeze = stats.get('net_freeze', False)
            fc = stats.get('freeze_count', 0)
            self._lbl_freeze.setText(f"{'FREEZE' if freeze else 'OK'} ({fc} freezes)")
            self._lbl_freeze.setStyleSheet(f"color: {'#ef4444' if freeze else '#22c55e'}; font-weight: bold;")
            self._spark.set_gaps(list(stats.get('gap_history', [])))

        def _on_telemetry(self, msg: dict) -> None:
            d = msg.get('drone', {})
            ins = msg.get('inspection', {})
            self._lbl_gps.setText(f"{d.get('lat', 0):.6f}, {d.get('lon', 0):.6f} ({d.get('alt_m', 0):.1f} m)")
            self._lbl_local.setText(f"X: {d.get('x', 0):.2f}  Y: {d.get('y', 0):.2f}  Z: {d.get('z', 0):.2f} m")
            self._lbl_yaw.setText(f"{d.get('yaw_deg', 0):.1f}°")
            pct = int(round(d.get('battery_pct', 0)))
            self._bat_bar.setValue(max(0, min(100, pct)))
            self._lbl_bat_v.setText(f"{d.get('battery_v', 0):.2f} V")
            self._lbl_facade.setText(
                f"{ins.get('facade_dist_m', 0):.2f} m  |  Tilt: {ins.get('tilt_deg', 0):.1f}°  |  "
                f"GSD: {ins.get('gsd_mm_px', 0):.2f} mm/px"
            )
            alert = ins.get('proximity_alert', 'UNKNOWN')
            self._lbl_prox.setText(alert)
            c = {'SAFE': '#22c55e', 'WARN': '#f59e0b', 'CRITICAL': '#ef4444'}.get(alert, '#9ca3af')
            self._lbl_prox.setStyleSheet(f'font-weight: bold; color: {c};')

        def _on_record(self, meta: dict, snap_path: str) -> None:
            row = 0
            self._table.insertRow(row)
            t_str = time.strftime('%H:%M:%S')
            vals = [
                t_str,
                str(meta.get('class_name', '')),
                f"{meta.get('confidence', 0):.2f}",
                f"{meta.get('length_cm', 0):.1f}",
                f"{meta.get('area_cm2', 0):.1f}",
                str(meta.get('defect_uuid', ''))[:12],
            ]
            for col, val in enumerate(vals):
                item = QTableWidgetItem(val)
                if col == 0:
                    item.setData(Qt.UserRole, snap_path)
                self._table.setItem(row, col, item)

        def _on_row_selected(self) -> None:
            rows = self._table.selectionModel().selectedRows()
            if not rows:
                return
            snap = self._table.item(rows[0].row(), 0).data(Qt.UserRole)
            if snap and os.path.exists(snap):
                pix = QPixmap(snap).scaled(
                    self._snap_preview.size(), Qt.KeepAspectRatio, Qt.SmoothTransformation
                )
                self._snap_preview.setPixmap(pix)

        def _save_snapshot(self) -> None:
            if self._last_bgr is None:
                return
            os.makedirs(out_dir, exist_ok=True)
            path = os.path.join(out_dir, f'manual_{int(time.time())}.jpg')
            cv2.imwrite(path, self._last_bgr)

        def closeEvent(self, event) -> None:
            if self._client:
                self._client.stop()
            super().closeEvent(event)

    app = QApplication(sys.argv)
    app.setStyle('Fusion')
    win = GroundStationWindow()
    win.show()
    sys.exit(app.exec())


def main() -> None:
    ap = argparse.ArgumentParser(description='KV260 Ground Station Visualizer')
    ap.add_argument('--host', default='100.125.199.11', help='KV260 IP (Tailscale or LAN)')
    ap.add_argument('--ws-port', type=int, default=8765)
    ap.add_argument('--out-dir', default='ground_station/received_defects')
    ap.add_argument('--headless', action='store_true', help='Disable GUI window')
    args = ap.parse_args()

    if args.headless:
        _run_headless(args.host, args.ws_port, args.out_dir)
    else:
        _run_gui(args.host, args.ws_port, args.out_dir)


if __name__ == '__main__':
    main()
