# Camera Motion Plan — 60 s Kalibr Camera-IMU Recording

**Key point:** the checkerboard stays **stationary** (mounted / leaning on a stand).
You hold and move the **D455 camera + IMU together** in front of it. This is required for
`kalibr_calibrate_imu_camera`; moving only the board cannot estimate camera-IMU extrinsics.

The camera-only calibration from `calib_clean.bag` is already valid and will be reused.
The next recording is for the IMU-camera step only.

## Setup

- Place the checkerboard fixed and flat against something stable, roughly at chest height.
- Stand facing the board, holding the D455 by its edges (do not cover the IR windows or touch the lenses).
- Start with the camera ~1.0 m from the board (a bit farther than before, to leave room for rotations without losing the board).
- Keep the entire board visible in **both** `infra1` and `infra2` views at all times.
- Watch the USB cable — do not pull or unplug it while moving.
- IR projector stays OFF (script handles it); room lights on is fine.

## 60-Second Camera Motion Sequence

Start moving when `[CALIB 00s]` appears in the terminal.

| Time | Focus | Camera Motion | Distance to board | Notes |
|---|---|---|---|---|
| 0–8 s | Settle | Gently shift the camera left/right ±15 cm and up/down ±8 cm; keep board centered | ~1.0 m | Board stays parallel to sensor |
| 8–18 s | Depth (Z) | Move camera smoothly toward board (~0.7 m) and back out (~1.2 m), return ~1.0 m | 0.7–1.2 m | Keep board parallel, centered, fully visible |
| 18–26 s | Roll + sway | Rotate camera around its optical axis (like a steering wheel) ±20–25°, with small left/right drift | ~1.0–1.1 m | Board stays whole in both views |
| 26–34 s | Pitch | Tilt camera up/down ±15–20° (or move in a small vertical arc while keeping board centered); slight up/down translation | ~1.0–1.1 m | Avoid losing the board out of frame |
| 34–42 s | Yaw | Rotate camera left/right ±20–25° (arc around the board center), keeping board near center | ~1.0–1.1 m | Use translation along arc so board stays visible |
| 42–50 s | View coverage | Aim so the board sits in upper-left → upper-right → lower-right → lower-left → center | ~1.0–1.2 m | Entire board still inside frame; no extreme edges |
| 50–60 s | Combined | Slow figure-eight camera motion with small roll/pitch/yaw and near/far 0.8–1.2 m; finish centered at ~1.0 m and hold still last 2 s | 0.8–1.2 m | Smooth continuous motion |

## Motion Rules

- **Move the camera, not the checkerboard.**
- Smooth and slow: aim for < ~25°/s rotation and ~0.3–0.4 m/s translation.
- No fast jerks, shaking, or sudden stops — motion blur and jolts hurt IMU-camera time-offset estimation.
- Every 2–4 s should be a new camera pose; don't hold one pose longer than ~2 s.
- IMU excitation needs **actual rotations of the D455** around all three axes (roll, pitch, yaw).
- At ~1.0 m the 55 cm-tall board leaves margin in the ~58° vertical IR FOV; stay there during rotations. Move closer only while parallel.
- Keep the entire board visible in both `infra1` and `infra2`. If it starts leaving the frame, ease back / re-center smoothly.
- Keep the cable slack enough to move the camera without tugging the Kria.

## Quick Voice-Cue Version (also printed by `record_calib_bag.sh`)

- `00 s`: center sway
- `08 s`: depth in/out (camera 0.7 → 1.2 → 1.0 m)
- `18 s`: roll left/right
- `26 s`: pitch up/down
- `34 s`: yaw left/right (arc around board)
- `42 s`: board to four view corners, then center
- `50 s`: smooth figure-eight, finish center and hold still
- `60 s`: STOP
