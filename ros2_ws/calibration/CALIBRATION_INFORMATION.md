# Kalibr / D455 / Kria calibration — full process & handoff information

> **Results log:** `ros2_ws/calibration/CALIBRATION_RESULTS.md` (camera-only calibration complete 17 Dec 2026; camera-IMU calibration in progress).

**Last updated:** 17 Dec 2026, ~00:08 WSL time  
**Current state:** fresh **camera-only** Kalibr calibration is running in the background on the corrected board config. IMU-camera calibration has **not** been rerun yet with the corrected target.

---

## 1. Goal

Produce a valid **RealSense D455 stereo camera + IMU** Kalibr calibration, then update the OpenVINS `ov_msckf` config on the Kria KV260 and verify OpenVINS.

Target end state:

- valid `camchain-imucam-*.yaml` from Kalibr
- updated Kria file:
  `src/open_vins/config/rs_d455/kalibr_imucam_chain.yaml`
- rebuilt and verified `ov_msckf`

---

## 2. THE ROOT CAUSE (most important finding)

The previous failures were **not** caused by the bag, IMU, timing, or Kria. They were caused by using the **wrong checkerboard definition**:

- **Old/wrong config:** `targetCols: 8`, `targetRows: 6`, square size `0.0785 m`
- **Actual physical board:** **12 × 9 squares** ⇒ **11 × 8 inner corners**
  - top-left square: **white**
  - top-right square: **black**
  - bottom-right square: **black**
  - bottom-left square: **white**

Kalibr uses OpenCV 3.3.1 `cv::findChessboardCorners` with the exact requested pattern size. With `(8,6)` it found corners in only:

- `calib_clean`: 74 / 758 images (cam0), 66 / 758 (cam1)
- `calib_clean2` (header-stamped bag): **18 / 907** (cam0), **20 / 907** (cam1)

With the corrected `(11,8)` pattern, the same OpenCV 3.3.1 classic detector immediately finds the board. Test on extracted frames:

```text
f0.png  (8,6)  False   (11,8) True
f8.png  (8,6)  False   (11,8) True
```

The fresh camera-only run currently in progress already reports:

```text
Extracted corners for 805 images (of 907 images)      # cam0
Extracted corners for 794 images (of 907 images)      # cam1
starting calibration...
  reprojection error: [-0.000188, -0.000043] +- [0.198675, 0.168895]
  reprojection error: [-0.000136, -0.000046] +- [0.194891, 0.175158]
  ...
```

So **805/907 ≈ 89% (cam0)** and **794/907 ≈ 88% (cam1)** detection after fixing the target config, versus 18/907 and 20/907 before. This is the fix. At handoff time the optimization was running with sub-pixel reprojection residuals (~0.17–0.20 px std).

### Config files already changed

`/mnt/c/kalibr_data/checkerboard.yaml` and `ros2_ws/calibration/checkerboard.yaml` now contain:

```yaml
# Physical board: 12 x 9 squares => 11 x 8 inner corners
# Top-left square white, top-right black, bottom-right black, bottom-left white
target_type: 'checkerboard'
targetCols: 11
targetRows: 8
rowSpacingMeters: 0.0785
colSpacingMeters: 0.0785
```

Old wrong file backed up at:

```text
/mnt/c/kalibr_data/checkerboard.yaml.wrong8x6.bak
```

**Square size confirmed by user (17 Dec 2026):** **7.85 cm × 7.85 cm = 0.0785 m** (measured). So `rowSpacingMeters: 0.0785` and `colSpacingMeters: 0.0785` are correct.

---

## 3. Current running job (at handoff time)

A background camera-only calibration is running:

```bash
/tmp/opencode/run_cam_clean2.sh
```

Log:

```text
/mnt/c/kalibr_data/kalibr_cam_clean2_fixed.log
```

Process:

```text
PID 28382  bash /tmp/opencode/run_cam_clean2.sh
```

The command inside the script:

```bash
docker run --rm -v /mnt/c/kalibr_data:/data -w /data \
  stereolabs/kalibr:latest bash -c \
  "kalibr_calibrate_cameras \
     --bag calib_clean2_hdr.bag \
     --target checkerboard.yaml \
     --models pinhole-radtan pinhole-radtan \
     --topics /camera/camera/infra1/image_rect_raw \
              /camera/camera/infra2/image_rect_raw \
     --dont-show-report 2>&1 | tee kalibr_cam_clean2_fixed.log"
```

Wait for it to finish; **do not start a second camera calibration concurrently**. Check with:

```bash
ps -p 28382 -o pid,etime,stat,cmd
grep -a "Extracted corners" /mnt/c/kalibr_data/kalibr_cam_clean2_fixed.log
tail -c 1200 /mnt/c/kalibr_data/kalibr_cam_clean2_fixed.log
```

Expected outputs in `/mnt/c/kalibr_data/`:

- `calib_clean2_hdr-camchain.yaml` (or similar name based on the bag)
- `calib_clean2_hdr-results-cam.txt`
- report PDF
- `kalibr_cam_clean2_fixed.log`

**Do not reuse** `/mnt/c/kalibr_data/camchain-calib_clean.yaml`; it came from the wrong 8×6 board config and old sparse detections.

---

## 4. Data / bags

Main bag used for the corrected run:

```text
/mnt/c/kalibr_data/calib_clean2_hdr.bag      # ROS 1 bag, header-stamped, 562,426,973 bytes
```

Source ROS 2 bag in repo:

```text
ros2_ws/calibration/calib_clean2/
```

Recorded stats for `calib_clean2`:

- 60.49 s
- 907 stereo frames per IR camera
- 640×480 mono8 @ ~15 Hz
- 12,109 IMU messages @ ~200 Hz
- no dropped frames / no gaps
- IMU gyro max ~3.27 rad/s; last ~2 s was faster (~1.72 rad/s mean) but that is not the root cause
- IR emitter OFF

Header-timestamp rebag was used so Kalibr sees `header.stamp`, not ROS bag receipt time:

```text
/tmp/opencode/rebag_hdr.py
```

Local conversion pipeline used by `/tmp/opencode/run_clean2.sh`:

```bash
rm -rf /tmp/opencode/calib_clean2_hdr
python3 /tmp/opencode/rebag_hdr.py \
  ros2_ws/calibration/calib_clean2 \
  /tmp/opencode/calib_clean2_hdr
rosbags-convert \
  --src /tmp/opencode/calib_clean2_hdr \
  --dst /mnt/c/kalibr_data/calib_clean2_hdr.bag
```

Other bags:

- `calib_clean` — 758 stereo frames, 50.5 s, old failed attempt
- `calib_clean_hdr.bag` — header-stamped version of `calib_clean`
- `calib.bag`, `calib_bag`, `calib_bag2` — older artifacts, not usable / not relevant

---

## 5. Previous failures (for context)

### Failed `calib_clean` IMU-camera run

- with wrong 8×6 target
- 74/66 detections
- time shift init went from `-0.5048 s` to `-5.4224 s`
- 3240/10114 IMU samples skipped as out-of-bounds
- optimization failed: `Spline Coefficient Buffer Exceeded`
- header-stamp rebag produced byte-identical residuals, proving Kalibr was already effectively using header stamps / timing was not the root cause

### Failed `calib_clean2` IMU-camera run (log exists)

Log:

```text
/mnt/c/kalibr_data/kalibr_imucam_clean2_hdr.log
```

Command used:

```bash
kalibr_calibrate_imu_camera \
  --bag calib_clean2_hdr.bag \
  --cam camchain-calib_clean.yaml \
  --imu imu.yaml \
  --target checkerboard.yaml \
  --dont-show-report
```

With the wrong target this run only extracted:

```text
18 images (cam0)
20 images (cam1)
```

and failed:

- time-shift init: `-0.4897 s`, then `+0.8695 s`
- before optimization:
  - reprojection cam0 mean **44.61 px** (median 15.34, std 80.04)
  - reprojection cam1 mean **146.86 px** (median 95.84, std 138.36)
  - gyro error mean **0.896 rad/s**
- optimization `J=1.13499e+10`, regressions at iter 0/1, J exploded to `1.18e18` / `3.41e25`, then:
  `Spline Coefficient Buffer Exceeded` / `Optimization failed!`

This is expected given only 18/20 frames and a stale camchain. The corrected target should fix it.

### IMU config

`/mnt/c/kalibr_data/imu.yaml` has been updated to D455 noise values:

```yaml
rostopic: /camera/camera/imu
update_rate: 200.0
accelerometer_noise_density: 0.00207649074
accelerometer_random_walk: 0.00041327852
gyroscope_noise_density: 0.00020544166
gyroscope_random_walk: 0.00001110622
```

Generic backup:

```text
/mnt/c/kalibr_data/imu.yaml.generic.bak
```

---

## 6. Next steps, in order

### Step A — finish camera-only calibration

Wait for PID 28382 / the Docker run to finish. Verify in the log:

- cam0 detections should stay around ~805/907
- cam1 detections should also be high (expected similar, likely >700)
- calibration should finish without exceptions
- reprojection std should be small (subpixel-ish; previous bad run was ~0.17–0.18 px even with sparse data)
- confirm output camchain file name and inspect intrinsics:
  - expected resolution `[640, 480]`
  - principal point near `(320, 240)`
  - reasonable focal lengths for D455 IR at 640×480
- inspect the new stereo baseline. Old wrong-config baseline was `~0.0989 m`; with the corrected board it may change. If square size is wrong, baseline scales.

### Step B — rerun camera-IMU calibration with corrected target + fresh camchain

Use the new camchain, **not** `camchain-calib_clean.yaml`.

Example (replace the camchain filename with the actual fresh output):

```bash
docker run --rm -v /mnt/c/kalibr_data:/data -w /data \
  stereolabs/kalibr:latest bash -c \
  "kalibr_calibrate_imu_camera \
     --bag calib_clean2_hdr.bag \
     --cam calib_clean2_hdr-camchain.yaml \
     --imu imu.yaml \
     --target checkerboard.yaml \
     --dont-show-report 2>&1 | tee kalibr_imucam_clean2_fixed.log"
```

Check for:

- high corner counts (should now be hundreds of frames, not 18/20)
- time shift near 0 (or plausible small value)
- cam0/cam1 reprojection residuals small (ideally ~1 px or less)
- gyro/accel residuals reasonable
- optimization completes; output e.g. `camchain-imucam-calib_clean2_hdr.yaml`

If it still fails, do **not** assume the bag is bad again. First inspect:

- number of extracted corners per camera
- time-shift initialization
- orientation prior matrix
- whether the new camchain has sensible intrinsics/baseline
- whether square size / board orientation is correct

### Step C — update OpenVINS on Kria

Kria access:

- SSH: `ubuntu@10.8.102.216`
- password: `tigaempat`
- host key: `SHA256:UcksWByM+8x9i+z16xWEV/l3QxC8lUzOpBDhvxQ97tk`
- use OpenSSH (`ssh ubuntu@10.8.102.216`, `scp ... ubuntu@10.8.102.216:...`); works from Windows 10/11 PowerShell and WSL
- container: `kv260-ros2`
- host repo: `/home/ubuntu/yolo-dpu-aware`
- container mount: `/workspace`

Target config file:

```text
src/open_vins/config/rs_d455/kalibr_imucam_chain.yaml
```

Currently stale / bogus (do not trust):

```yaml
intrinsics: [649.34235, 649.34235, 641.12250, 360.93051]
resolution: [1280, 720]
distortion: all zero
```

Replace with Kalibr output from the new `camchain-imucam-*.yaml`:

- `T_cam_imu`
- `intrinsics`
- `distortion_coeffs`
- `distortion_model: radtan`
- `resolution: [640, 480]`
- `rostopic`
- `timeshift_cam_imu`
- `cam_overlaps`

IMU file already has correct D455 noise values:

```text
src/open_vins/config/rs_d455/kalibr_imu_chain.yaml
```

Check the OpenVINS estimator config topics (should be `/camera/camera/infra1/image_rect_raw`, `/camera/camera/infra2/image_rect_raw`, `/camera/camera/imu`) and rebuild `ov_msckf` in `kv260-ros2`. Then run and verify topics / TF.

### Step D — update documentation

After calibration finishes, update:

```text
ros2_ws/calibration/KALIBR_PLAN.md
ros2_ws/calibration/CALIBRATION_INFORMATION.md
```

with the final camchain values, IMU-camera results, and OpenVINS verification.

---

## 7. Environment / commands cheat sheet

### Local repo

```text
/home/vicosilalahi/programming/yolo-dpu-aware
```

### Kalibr Docker mount

```text
/mnt/c/kalibr_data  (Windows: C:\kalibr_data)
```

### Kalibr image

```text
stereolabs/kalibr:latest
```

### Kria recording script

Local and Kria copy:

```text
ros2_ws/scripts/record_calib_bag.sh
/home/ubuntu/yolo-dpu-aware/ros2_ws/scripts/record_calib_bag.sh
```

Kria copy md5 at last upload:

```text
398dc422cd1734f792c517feec3da46f
```

It:

- starts container `kv260-ros2` if needed
- compiles/runs `set_emitter 0` to keep IR emitter OFF
- uses `640x480x15`
- records IR + IMU
- has a 3 s initial HOLD STILL period in the cue schedule
- default duration can be overridden: `record_calib_bag.sh <name> <seconds>`

### Useful log commands

```bash
grep -a "Extracted corners" /mnt/c/kalibr_data/kalibr_cam_clean2_fixed.log
grep -nEi "Extracted corners|Time shift|Orientation prior|Gyro bias|Reprojection error|Gyroscope error|Accelerometer error|Optimization failed|Exception" \
  /mnt/c/kalibr_data/kalibr_imucam_clean2_fixed.log
```

### `rosbags` gotchas

- use `rosbags-convert --src <dir> --dst <bag>` (not positional)
- local WSL lacks `zstd`, has `gzip`
- `rosbags` Writer needs `version=9` in this environment
- ROS 2 `Reader` connection may lack `offered_qos_profiles`

---

## 8. Files that already exist / do not delete

In `/mnt/c/kalibr_data/`:

- `calib_clean2_hdr.bag` — good header-stamped ROS 1 bag for the corrected run
- `checkerboard.yaml` — now corrected to 11×8
- `checkerboard.yaml.wrong8x6.bak` — old wrong config
- `imu.yaml` — D455 noise values
- `imu.yaml.generic.bak`
- `camchain-calib_clean.yaml` — old/stale camchain from wrong board; do **not** reuse
- `kalibr_cam_clean2_fixed.log` — current camera-only run log
- `kalibr_imucam_clean2_hdr.log` — failed IMU-camera run with wrong board
- `kalibr_cam_clean.log`, `kalibr_imucam_clean.log`, `kalibr_imucam_clean_hdr.log` — older history
- `calib_clean.bag`, `calib_clean_hdr.bag`, `calib.bag` — older bags

In repo:

- `ros2_ws/calibration/checkerboard.yaml` — corrected
- `ros2_ws/calibration/calib_clean2/` — local ROS 2 bag
- `ros2_ws/calibration/KALIBR_PLAN.md` — long historical plan
- `ros2_ws/calibration/CALIB_MOTION_PLAN.md` — motion instructions
- `ros2_ws/calibration/CALIBRATION_INFORMATION.md` — this file
- `ros2_ws/scripts/record_calib_bag.sh`
- `ros2_ws/scripts/set_emitter.cpp`
- `ros2_ws/scripts/run_openvins_tmux.sh`

Note: `git status` shows `ros2_ws/calibration/` and the scripts as untracked/new. Do not clean them up without asking.

---

## 9. Short version for the next agent

1. The board is **11×8 inner corners**, not 8×6. That was the failure.
2. A fresh camera-only calibration is running now; wait for it and verify cam1 detection count.
3. Then run `kalibr_calibrate_imu_camera` with the **new** camchain and corrected `checkerboard.yaml`.
4. If successful, update Kria `kalibr_imucam_chain.yaml`, rebuild `ov_msckf`, verify.
5. Confirm the physical square size is really `0.0785 m` before trusting metric translations.
