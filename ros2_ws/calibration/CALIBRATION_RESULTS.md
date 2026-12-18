# D455 Calibration Results (Kria KV260)

**Date:** 17 Dec 2026  
**Bag:** `calib_clean2_hdr.bag` (from `ros2_ws/calibration/calib_clean2`, header-stamped)  
**Target:** 12×9 checkerboard squares = **11×8 inner corners**, square size **7.85 cm** (0.0785 m), verified by user  
**Camera profile:** 640×480 mono8 @ ~15 Hz, IR emitter OFF  
**IMU:** ~200 Hz unified `/camera/camera/imu`

---

## 1. Camera-only calibration (`kalibr_calibrate_cameras`) — COMPLETE

Command (inside `stereolabs/kalibr:latest` Docker, mounted at `/data`):

```bash
kalibr_calibrate_cameras \
  --bag calib_clean2_hdr.bag \
  --target checkerboard.yaml \
  --models pinhole-radtan pinhole-radtan \
  --topics /camera/camera/infra1/image_rect_raw \
           /camera/camera/infra2/image_rect_raw \
  --dont-show-report
```

Corner extraction:

- cam0 (`infra1`): **805 / 907** images detected (~89%)
- cam1 (`infra2`): **794 / 907** images detected (~88%)
- 814 views processed, 104 used after final outlier filtering (373 outlier corners removed)

### Result (camchain-calib_clean2_hdr.yaml)

**cam0 (`/camera/camera/infra1/image_rect_raw`)** — pinhole-radtan

| Parameter | Value |
|---|---|
| Resolution | 640 × 480 |
| Intrinsics `[fx, fy, cx, cy]` | `[412.544878, 412.392862, 311.352724, 227.427118]` |
| Distortion `[k1, k2, p1, p2]` | `[0.05813558, -0.01683062, -0.01104585, -0.00738105]` |
| Reprojection error (mean) | `[0.000073, 0.000046] px` |
| Reprojection error (std) | `[0.177257, 0.174866] px` |

**cam1 (`/camera/camera/infra2/image_rect_raw`)** — pinhole-radtan

| Parameter | Value |
|---|---|
| Resolution | 640 × 480 |
| Intrinsics `[fx, fy, cx, cy]` | `[412.471531, 412.771490, 305.511918, 227.155812]` |
| Distortion `[k1, k2, p1, p2]` | `[0.06187804, -0.01910241, -0.01135464, -0.01103136]` |
| Reprojection error (mean) | `[0.000073, 0.000045] px` |
| Reprojection error (std) | `[0.183426, 0.181183] px` |

**Stereo transform `T_1_0` (cam1 relative to cam0):**

```text
q = [-0.00054882, -0.00716143, 0.00065585, 0.99997399]
t = [-0.09400686, -0.00016679, 0.00291015] m
```

Matrix:

```text
[[ 0.99989657,  0.00131953,  0.01432176, -0.09400686],
 [-0.00130381,  0.99999854, -0.00110700, -0.00016679],
 [-0.01432320,  0.00108821,  0.99989683,  0.00291015],
 [ 0.00000000,  0.00000000,  0.00000000,  1.00000000]]
```

Stereo baseline magnitude: **≈ 0.0940 m (9.40 cm)**.

Files:

- `results/camchain-calib_clean2_hdr.yaml`
- `results/results-cam-calib_clean2_hdr.txt`
- `results/checkerboard.yaml`

> Note: the final matplotlib report PDF step failed with `no display name and no $DISPLAY environment variable` (TkAgg backend inside the container). This happens **after** the camchain and results files are written and does not affect the calibration.

### Comparison with D455 factory calibration (read from device S/N 234222303878 via librealsense)

Factory 640×480 IR intrinsics (same for infra1/infra2, rectified/zero-distortion model, Brown-Conrady):

```text
fx = 389.605408, fy = 389.605408, cx = 320.673492, cy = 240.558304
coeffs = [0, 0, 0, 0, 0]
infra1 -> infra2: R = I, t = [-0.09500490, 0, 0] m  (baseline 9.5005 cm)
```

| Parameter | Factory | Calibrated cam0 | Calibrated cam1 | Delta vs factory |
|---|---|---|---|---|
| fx | 389.605 | 412.545 | 412.472 | **+22.9 px (+5.9%)** |
| fy | 389.605 | 412.393 | 412.771 | **+22.9 px (+5.9%)** |
| cx | 320.673 | 311.353 | 305.512 | -9.3 / -15.2 px (-2.9% / -4.7%) |
| cy | 240.558 | 227.427 | 227.156 | -13.1 / -13.4 px (-5.5%) |
| k1 | 0 | 0.0581 | 0.0619 | nonzero |
| k2 | 0 | -0.0168 | -0.0191 | nonzero |
| p1 | 0 | -0.0110 | -0.0114 | nonzero |
| p2 | 0 | -0.0074 | -0.0110 | nonzero |
| Baseline | 9.5005 cm | 9.4052 cm | — | **-0.95 mm (-1.00%)** |
| Relative rotation | identity | ~0.83° about y | — | — |

Interpretation: the `image_rect_raw` topic is not fully distortion-free; the calibrated pinhole-radtan model absorbs the residual lens distortion and shifts focal/principal point relative to factory values. Using the factory numbers directly would be off by ~6% in focal length and ~13 px in cy.

The old stale OpenVINS `kalibr_imucam_chain.yaml` was **not** D455 factory calibration either: it had
`intrinsics: [649.34235, 649.34235, 641.12250, 360.93051]`, `resolution: [1280, 720]`, zero distortion.
Halved to 640×480 that would be `[324.67, 324.67, 320.56, 180.47]`, far from both factory and calibrated values.

---

## 2. Camera-IMU calibration (`kalibr_calibrate_imu_camera`) — COMPLETE

Run 17 Dec 2026 with the fresh `camchain-calib_clean2_hdr.yaml`, corrected `checkerboard.yaml`, and `imu.yaml`:

```bash
kalibr_calibrate_imu_camera \
  --bag calib_clean2_hdr.bag \
  --cam camchain-calib_clean2_hdr.yaml \
  --imu imu.yaml \
  --target checkerboard.yaml \
  --dont-show-report
```

Corner/IMU extraction:

- cam0: 805 camera error terms; cam1: 794 camera error terms
- 12,079 of 12,109 accelerometer and gyroscope error terms added (30 out-of-bounds skipped)

### Final residuals

| Residual | Before opt | After opt |
|---|---|---|
| Reprojection cam0 | 1.017 px mean / 1.124 std | **0.266 px mean / 0.256 std** |
| Reprojection cam1 | 1.472 px mean / 1.924 std | **0.279 px mean / 0.251 std** |
| Gyro error | 0.166 rad/s mean | **0.00367 rad/s mean** |
| Accel error | 0.368 m/s² mean | **0.0224 m/s² mean** |

### Camera-IMU extrinsics (`T_cam_imu`, IMU → camera)

**cam0:**

```text
[[ 0.99998805, -0.00017273,  0.00488671,  0.04174170],
 [ 0.00007864,  0.99981476,  0.01924689,  0.00951203],
 [-0.00488913, -0.01924627,  0.99980282,  0.04998781],
 [ 0.00000000,  0.00000000,  0.00000000,  1.00000000]]
timeshift_cam_imu = -0.001729216 s
```

**cam1:**

```text
[[ 0.99981470,  0.00087093,  0.01923054, -0.05154102],
 [-0.00121974,  0.99983483,  0.01813371,  0.00923546],
 [-0.01921157, -0.01815380,  0.99965062,  0.05230528],
 [ 0.00000000,  0.00000000,  0.00000000,  1.00000000]]
timeshift_cam_imu = -0.001664398 s
```

Baseline norm: 0.0940520 m (9.4052 cm)  
Gravity vector in target coords: `[-9.767832, 0.081742, -0.866713] m/s²`

Output files:

- `/mnt/c/kalibr_data/camchain-imucam-calib_clean2_hdr.yaml`
- `/mnt/c/kalibr_data/imu-calib_clean2_hdr.yaml`
- `/mnt/c/kalibr_data/results-imucam-calib_clean2_hdr.txt`
- repo copies under `results/`

> The final matplotlib report PDF again failed with `no display name...` **after** all result files were written; harmless.

Kria hardware check (17 Dec 2026): `/camera/camera/imu` publishes at **~200.1 Hz** with healthy values (`linear_acceleration ≈ [-0.13, 0.34, 9.84] m/s²`, small angular velocity). So IMU delivery to ROS 2 works.

---

## 3. OpenVINS status on Kria — 1x replay verified stable after runtime patch + tuning

- Calibrated `kalibr_imucam_chain.yaml` installed in source + install copies (hash `3e8b1dbe…`, backups `*.bak_stale1280x720`); OpenVINS loads calibrated intrinsics/extrinsics/timeshift correctly.
- Root cause of the "rocket ship" divergence was **runtime timing**, not calibration: `run_subscribe_msckf.cpp` forced `use_multi_threading_subs = true`, creating a detached camera-processing thread that raced with IMU feeding on a CPU-tight KV260; camera processing ~30–70 ms/frame vs 66.7 ms budget at 15 Hz caused lag up to ~0.67 s and state corruption.
- Source patch built on Kria (21 min): `use_multi_threading_subs = false` + IMU QoS `keep_last(1000)`. Front-end tuned in `estimator_config.yaml` (source + install, backup `*.bak_default_perf`, copy `results/estimator_config_tuned_kv260.yaml`): `max_clones 9`, `max_slam 25`, `max_slam_in_update 10`, `max_msckf_in_update 20`, `num_pts 150`, `grid 4×4`, `num_opencv_threads 2`.
- Verified on **full 1x replay** of `/workspace/calib_clean2` (60.49 s, 907 stereo pairs): all 907/907 frames processed, init identical/successful, pose bounded (`p` span `0.437×0.371×0.146 m`, path 3.53 m, final `|p| = 0.122 m`), timing p50 **46.5 ms** / p95 **60.9 ms** (within 66.7 ms budget), lag p50 12 ms / p95 60 ms, zero warnings/errors. Reliable 6-DOF pose achieved; no divergence.
- Live handheld run later diverged to km after a motion burst when a full-rate watcher hogged CPU and the 15 Hz queue of 10 frames filled (behind hit 0.68 s); frame drops broke tracks and visual updates stopped (per-frame cost fell to ~22 ms, biases froze) -> IMU dead-reckoning runaway. Not calibration.
- `ov_drift_watch.py` fixed to low-CPU operation: 10 Hz CSV (was 160 Hz full flush, ~56% CPU), 1 flush/s, `DIVERGING` warning on `|p-p0| > 10 m` or speed > 3 m/s.
- Aggressive tuned2 config (`max_clones 8, max_slam 20, max_slam_in_update 8, max_msckf_in_update 15, num_pts 120`) passed 1x replay (total p50 40.8 ms / p95 54.7 ms, behind p50 11 ms / p95 20 ms, final `|p| = 0.116 m`) but was **reverted to tuned1 on 17 Dec** after the next live run blew up immediately. That run's log showed no CPU/lag issue (total p50 33 ms, behind <= 5 cs) but the camera was moving during the 2 s static-init window (init disparity jumped 0.13→16 px), giving a bad initial attitude/velocity -> frozen biases, `p = 121 m` in ~20 s. Current/final config restored from `*.bak_tuned1`: `max_clones 9, max_slam 25, max_slam_in_update 10, max_msckf_in_update 20, num_pts 150, grid 4x4, num_opencv_threads 2`; local copy `results/estimator_config_tuned_kv260.yaml` is tuned1.
- Live rule: hold the camera completely still 2–3 s during init (checkerboard whole in both IR views), one short brisk jerk, wait for `[init]: successful initialization`, then move smoothly. Avoid CPU-heavy subscribers during runs.
- Live diagnostics: `ros2_ws/scripts/ov_camera_view.py` serves raw stereo + OpenVINS `/ov_msckf/trackhist` feature overlay at `http://10.8.102.216:8080` (compressed ~0.4 MB/s); `ov_drift_watch.py` (10 Hz CSV + divergence warning); `plot_ov_drift.py` (CSV -> SVG).
- Live camera settings match calibration: 640x480x15 IR, sync on, emitter off, gyro 200 Hz / accel 100 Hz defaults, `unite_imu_method=2`. D455 at 640x480 supports only 5/15/30/60/90 fps — no 10 Hz profile; 5 Hz is the only lower-FPS fallback with no recalibration needed.
- Live stack moved to **640x480x5** (200 ms/frame budget, calibration unchanged; verified 5.001 Hz infra, 200.1 Hz IMU) after OpenVINS workspace was trimmed by ~1.15 GB (removed `ov_data`, `ov_eval`, non-`rs_d455` configs, test binaries, debug symbols, old logs; kept `build/`, `.git`, calibrated config). `ov_camera_view.py` stopped (high CPU; restart only for viewing).
- Full evidence, failure-mode analysis, viewer/diagnostic scripts, OpenSSH command lists and live runbook in `ros2_ws/README_OPENVINS.md` §7.7–7.8 and §4.6; calibration access notes updated to `ssh`/`scp` in `CALIBRATION_INFORMATION.md` and `KALIBR_PLAN.md`.
