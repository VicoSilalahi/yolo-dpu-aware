#!/usr/bin/env python3
"""Plot an OpenVINS drift CSV (from ov_drift_watch.py) to a dependency-free SVG.

Usage:
  python3 plot_ov_drift.py /tmp/ov_drift.csv /tmp/ov_drift.svg
Open the resulting SVG in any browser.
"""
import csv
import math
import sys


def load(path):
    rows = []
    with open(path) as f:
        for r in csv.DictReader(f):
            try:
                rows.append({k: float(v) for k, v in r.items()})
            except (ValueError, TypeError):
                continue
    return rows


def polyline(points, x0, y0, w, h, xmin, xmax, ymin, ymax):
    if not points:
        return ""
    def sx(x):
        return x0 + (x - xmin) / (xmax - xmin or 1.0) * w
    def sy(y):
        return y0 + h - (y - ymin) / (ymax - ymin or 1.0) * h
    d = " ".join(f"{sx(x):.1f},{sy(y):.1f}" for x, y in points)
    return f'<polyline points="{d}" fill="none" stroke="#2563eb" stroke-width="1.5"/>'


def panel(title, series, xlabel, ylabel, x0, y0, w, h, colors=None):
    xs = [p[0] for _, pts in series for p in pts]
    ys = [p[1] for _, pts in series for p in pts]
    xmin, xmax = min(xs), max(xs)
    ymin, ymax = min(ys), max(ys)
    if xmax == xmin:
        xmax = xmin + 1.0
    if ymax == ymin:
        ymax = ymin + 1.0
    out = [
        f'<rect x="{x0}" y="{y0}" width="{w}" height="{h}" fill="#fafafa" stroke="#ccc"/>',
        f'<text x="{x0+w/2:.1f}" y="{y0-10}" text-anchor="middle" font-size="14" font-family="sans-serif">{title}</text>',
        f'<text x="{x0+w/2:.1f}" y="{y0+h+20}" text-anchor="middle" font-size="11" font-family="sans-serif">{xlabel}</text>',
        f'<text x="{x0-8}" y="{y0+h/2:.1f}" text-anchor="middle" font-size="11" font-family="sans-serif" transform="rotate(-90 {x0-8} {y0+h/2:.1f})">{ylabel}</text>',
        f'<text x="{x0+w}" y="{y0+h+40}" text-anchor="end" font-size="10" font-family="sans-serif">x:[{xmin:.2f},{xmax:.2f}] y:[{ymin:.2f},{ymax:.2f}]</text>',
    ]
    for i, (name, pts) in enumerate(series):
        color = (colors or ["#2563eb", "#dc2626", "#16a34a", "#9333ea"])[i % 4]
        line = polyline(pts, x0, y0, w, h, xmin, xmax, ymin, ymax)
        if line:
            out.append(line.replace("#2563eb", color))
    return "\n".join(out)


def main():
    src = sys.argv[1] if len(sys.argv) > 1 else "/tmp/ov_drift.csv"
    dst = sys.argv[2] if len(sys.argv) > 2 else "/tmp/ov_drift.svg"
    rows = load(src)
    if not rows:
        print("no rows in", src)
        sys.exit(1)
    t0 = rows[0]["stamp"]
    t = [r["stamp"] - t0 for r in rows]

    W, H = 1100, 900
    p1 = panel(
        "XY trajectory (top-down)", [("xy", [(r["x"], r["y"]) for r in rows])],
        "x [m]", "y [m]", 70, 50, 450, 350,
    )
    p2 = panel(
        "Position vs time", [
            ("x", [(t[i], rows[i]["x"]) for i in range(len(rows))]),
            ("y", [(t[i], rows[i]["y"]) for i in range(len(rows))]),
            ("z", [(t[i], rows[i]["z"]) for i in range(len(rows))]),
        ], "time [s]", "position [m]", 600, 50, 450, 350,
    )
    p3 = panel(
        "Drift indicators vs time", [
            ("disp0", [(t[i], rows[i]["disp_from_start"]) for i in range(len(rows))]),
            ("path", [(t[i], rows[i]["path_len"]) for i in range(len(rows))]),
        ], "time [s]", "distance [m]", 70, 500, 450, 330,
    )
    p4 = panel(
        "Position sigma vs time", [
            ("sx", [(t[i], rows[i]["sx"]) for i in range(len(rows))]),
            ("sy", [(t[i], rows[i]["sy"]) for i in range(len(rows))]),
            ("sz", [(t[i], rows[i]["sz"]) for i in range(len(rows))]),
        ], "time [s]", "sigma [m]", 600, 500, 450, 330,
    )
    svg = f'''<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{H}" viewBox="0 0 {W} {H}">
<rect width="100%" height="100%" fill="white"/>
<text x="550" y="25" text-anchor="middle" font-size="16" font-family="sans-serif">OpenVINS drift report ({len(rows)} samples)</text>
{p1}
{p2}
{p3}
{p4}
<text x="70" y="885" font-size="11" font-family="sans-serif">blue=x/disp0, red=y/path, green=z, purple=sz</text>
</svg>'''
    with open(dst, "w") as f:
        f.write(svg)
    print(f"wrote {dst} ({len(rows)} samples)")
    print(f"final p=({rows[-1]['x']:.3f},{rows[-1]['y']:.3f},{rows[-1]['z']:.3f}) m, "
          f"disp0={rows[-1]['disp_from_start']:.3f} m, path={rows[-1]['path_len']:.3f} m, "
          f"duration={t[-1]:.1f}s")


if __name__ == "__main__":
    main()
