# Kalibr Calibration + OpenVINS on Kria — Working Plan & Handoff

> **LATEST HANDOFF (17 Dec 2026):** see `ros2_ws/calibration/CALIBRATION_INFORMATION.md`.
> **CALIBRATION RESULTS:** see `ros2_ws/calibration/CALIBRATION_RESULTS.md` (camera-only complete; camera-IMU in progress).
> The previous failures were caused by the checkerboard config being wrong:
> the physical board is 12×9 squares (11×8 inner corners), not 8×6.
> A fresh camera-only calibration and then a camera-IMU calibration must be run
> with the corrected `checkerboard.yaml`.

## Goal
Rerecord a clean RealSense D455 calibration bag on the Kria KV260 (IR emitter OFF), calibrate with Kalibr in Docker Desktop, then update OpenVINS config on the Kria, rebuild `ov_msckf`, and run/verify OpenVINS.

---

## STATUS UPDATE — 16 Dec 2026 (`calib_clean` attempt)

### What happened
- Recorded `calib_clean` with updated `record_calib_bag.sh` (`640x480x15`, emitter OFF, 60 s timer).
- Bag stats: **50.54 s** data, **758** frames each of `/camera/camera/infra1/image_rect_raw` and `infra2` (640×480 mono8 @ ~15 Hz), **10114** `/camera/camera/imu` messages @ ~200 Hz.
- Local copy: `ros2_ws/calibration/calib_clean/` (ROS 2 bag) and `ros2_ws/calibration/calib_clean.bag` (ROS 1 bag via `rosbags-convert`).
- Docker/Kalibr mount: `C:\kalibr_data` (`calib_clean.bag`, `checkerboard.yaml`, `imu.yaml`).

### Camera-only calibration — SUCCESS (reusable)
Outputs in `C:\kalibr_data`:
- `camchain-calib_clean.yaml`
- `results-cam-calib_clean.txt`
- `kalibr_cam_clean.log`

Results:
- cam0 intrinsics `[401.892, 401.437, 327.972, 222.249]`, distortion `[0.024346, -0.001196, -0.011790, 0.004980]`
- cam1 intrinsics `[409.088, 408.705, 326.889, 221.230]`, distortion `[0.028474, -0.002090, -0.010904, 0.002701]`
- stereo baseline translation `[-0.098895, 0.003457, 0.017231]` m (~9.9 cm), resolution `[640, 480]`
- reprojection std ~0.18 px (cam0) / ~0.17 px (cam1)
- **Only 74 / 758 images** (cam0) and **66 / 758 images** (cam1) had detected corners during camera calibration.

### IMU data — VALID (correcting earlier mistake)
- Verified with `rosbags` (WSL) in `ros2_ws/calibration/calib_clean`:
  - gyro norm mean ~0.59 rad/s, max **~5.97 rad/s**; ~50% of samples > 0.3 rad/s; strongest motion t≈10–20 s (mean gyro norm ~1.6 rad/s, max ~5.97 rad/s)
  - accel norm varies around gravity (axis means ~[-0.73, -9.42, 1.84] m/s²; std ~0.7–1.5 m/s²); real motion present
  - IMU quaternion is `[0,0,0,0]` in all messages (RealSense doesn't provide orientation fused output; Kalibr uses gyro + accel only)
- **My earlier claim that the camera was stationary was WRONG.** That came from a bad manual SQLite/CDR parser that misaligned float64 fields and printed fake `gyro=[-1,0,0]`, `accel=[0,0,0]`. Use `rosbags` or the verified parser, not the ad-hoc struct parser.
- User confirmed: the checkerboard stayed stationary; the D455 camera (with IMU) was what moved. This is the correct setup for camera-IMU calibration.

### Camera-IMU calibration — FAILED (current bag not yet successfully calibrated)
Command run:
```powershell
docker run --rm -v C:\kalibr_data:/data -w /data stereolabs/kalibr:latest kalibr_calibrate_imu_camera --bag calib_clean.bag --cam camchain-calib_clean.yaml --imu imu.yaml --target checkerboard.yaml --dont-show-report
```
Log: `C:\kalibr_data\kalibr_imucam_clean.log`. Exit code 1.

Log facts:
- extracted corners: **74 / 758** images cam0, **66 / 758** images cam1
- `Time offset padding: 0.030000`
- time-shift init iter 1: **-0.504756 s**; iter 2: **-5.422377 s** (`t_imu = t_cam + shift`) — clearly wrong given clock alignment
- before optimization:
  - Reprojection error cam0 mean **0.924 px**, std 1.132 (ok)
  - Reprojection error cam1 mean **74.14 px**, std 65.85 (huge)
  - Gyroscope error mean **0.869 rad/s**, std 1.178
  - Accelerometer error mean **5.587 m/s²**, std 3.849
  - 6874 / 10114 IMU measurements added (3240 skipped as out-of-bounds because of bad time shift)
- optimization failed at `[0.0]`: `Spline Coefficient Buffer Exceeded. Set larger buffer margins!`
  - assert `_bufferTmin <= _time.toScalar() < _bufferTmax` at boundary

### Timing observations (likely contributing factor)
Measured with `rosbags` (bag receive timestamps vs sensor header stamps):
- **Camera** (`infra1`): `bag_time - header_time` median ~13 ms, min ~-4 ms, max ~56 ms (first frames worst)
- **Camera** (`infra2`): median ~12 ms, max ~45 ms
- **IMU**: mean ~5.4 ms, min ~-17 ms, max ~25.6 ms; bag dt median ~7.3 ms (header dt ~5 ms)
- stereo header stamps are identical for all 758 pairs (0 ms diff), but **bag timestamps** for same stereo pair differ by mean ~1 ms, max ~15.5 ms
- Both header streams live in the same epoch/range (camera header 1797433760.789→3811.304, IMU header 1797433760.833→3811.373).
- Kalibr reads bag timestamps (receive times after `rosbags-convert`), not the sensor header stamps; variable 5–50 ms latencies plus fast motion can corrupt camera-IMU time alignment and stereo consistency.
- `imu.yaml` currently uses generic noise values (`acc 0.01`, `acc walk 0.001`, `gyro 0.001`, `gyro walk 0.0001`). D455/OpenVINS config has `acc noise 0.00207649074`, `acc walk 0.00041327852`, `gyro noise 0.00020544166`, `gyro walk 0.00001110622` — update `imu.yaml` before next run (weighting only, not the primary failure).

### Leading fix hypothesis (try current bag first — no rerecord yet)
1. **Rebag using header stamps as bag timestamps**:
   - Rewrite ROS 2 `calib_clean` so every message's bag timestamp = `header.stamp` (for images and IMU), then `rosbags-convert` to ROS 1 `.bag` (`calib_clean_hdr.bag`).
   - Rerun `kalibr_calibrate_imu_camera` with same `camchain-calib_clean.yaml`; camera calibration does not need rerun.
   - Check whether time-shift init is now near 0 and whether cam1 reprojection error drops.
2. If still bad, the likely second issue is **sparse detection / motion too fast**:
   - only 74/66 frames detected out of 758; gyro max ~6 rad/s is very fast (~340°/s)
   - likely severe motion blur and/or board leaving the frame
   - Next recording (`calib_clean2`): checkerboard **stationary** at ~1.0 m; D455 moved together with IMU; move much slower/smoother (<~15–20°/s, <0.2–0.3 m/s), keep entire board in both IR views all the time; aim for >300 detected frames per camera. Updated `CALIB_MOTION_PLAN.md` and `record_calib_bag.sh` cue text describe moving the camera, not the board.

### PowerShell / OpenCode environment check (why quoting was annoying)
- **Current session is Windows-native OpenCode**, not WSL:
  - Windows process `opencode.exe` PID 19608: `C:\Users\ASUS\AppData\Local\nvm\v24.18.1\node_modules\@opencode\cli\bin\opencode.exe`
  - Windows service PID 9692: `opencode.exe serve --service`
  - `where.exe opencode` → `C:\nvm4w\nodejs\opencode.cmd` / `.ps1` / `opencode`
  - `WSL_DISTRO_NAME` empty; shell is PowerShell (`pwsh`); cwd is `C:\Users\ASUS\AppData\Local\Temp\opencode`; repo is accessed over UNC `\\wsl.localhost\Ubuntu-22.04\...`
- **WSL Ubuntu 22.04 currently has NO Linux-native OpenCode installed**:
  - `command -v opencode` inside WSL → `/mnt/c/nvm4w/nodejs/opencode` — that's the Windows npm installation exposed through `/mnt/c` (a POSIX npm shim that expects Windows node; not a native Linux binary)
  - `~/.opencode/bin` and `~/.local/bin` contain no `opencode` binary (only `agy`, python helper shims, `rosbags-convert`, `websockets`)
  - no native Linux `node`, `npm`, `bun`, or `opencode` on WSL PATH (node/npm only via `/mnt/c/nvm4w/nodejs` Windows interop)
  - WSL does have `/usr/bin/docker` working (Docker 29.10.2; `docker ps` works via Docker Desktop WSL integration), native `python3`, `pip3`, `ssh`, `scp`, `rsync`, `git`; `rosbags-convert` in `~/.local/bin`; no `sshpass` (use interactive password prompt or an SSH key).
- Would native WSL OpenCode help? **Yes for shell quoting/CRLF**: commands would run in bash with `/home/vicosilalahi/programming/yolo-dpu-aware` directly, avoiding PowerShell/WSL quoting and `$var`/`\r` issues. To do that, install a Linux-native OpenCode inside WSL (e.g. official Linux installer or Linux Node + npm install), then launch from the WSL repo path; keep using Docker Desktop integration. Until then, avoid inline WSL `$var` commands by writing LF scripts to disk and running them with `wsl bash /mnt/c/.../script.sh` (this worked reliably).
- WSL shell startup check: `~/.bashrc` / `~/.profile` / `/etc/profile.d` contain **no `sudo`/`ln` commands**; .bashrc only adds `/opt/nvim-linux-x86_64/bin` to PATH and sources `/opt/ros/humble/setup.bash` + `~/ros2_ws/install/setup.bash`. A non-interactive `wsl bash -lic 'echo LOGIN_STARTUP_OK'` completes without any password prompt. User-local nvim symlink created without sudo: `~/.local/bin/nvim -> /opt/nvim-linux-x86_64/bin/nvim` (user-owned, in PATH). No native Linux `curl` check pending if OpenCode installer is attempted.
- Recommended `~/.bashrc` additions for native WSL OpenCode (once Linux binary is installed at `~/.opencode/bin/opencode`): prepend `$HOME/.opencode/bin` to PATH (so it shadows the Windows `/mnt/c/nvm4w/nodejs/opencode` shim); keep `~/.local/bin` prepended for user tools. If native OpenCode is not installed yet, install it from inside WSL with the official Linux installer first.

### Current files/scripts
- `ros2_ws/scripts/record_calib_bag.sh`: timer cues aligned to `All requested topics are subscribed`, duration default 45/arg, profile default `640x480x15`, emitter-off via `set_emitter.cpp`, cue text now assumes moving camera/stationary checkerboard; uploaded to Kria and syntax-checked.
- `ros2_ws/scripts/set_emitter.cpp`: librealsense helper setting `RS2_OPTION_EMITTER_ENABLED=0`; compiled inside container at `/tmp/set_emitter`.
- `ros2_ws/scripts/run_openvins_tmux.sh`: runs `set_emitter 0` before RealSense; removed unsupported `depth_module.emitter_enabled`; launches `640x480x15` IR+color+IMU.
- `ros2_ws/calibration/KALIBR_PLAN.md` (this file): history + latest status.
- `ros2_ws/calibration/CALIB_MOTION_PLAN.md`: 60 s camera-motion plan (board stationary, camera+IMU moved).
- Kria host repo: `/home/ubuntu/yolo-dpu-aware`; container mount `/workspace`; container `kv260-ros2`.
- Kalibr image `stereolabs/kalibr:latest` installed and must be kept; `C:\kalibr_data` has bags and outputs.

### Immediate next steps
1. Try header-timestamp rebag and rerun `kalibr_calibrate_imu_camera` on `calib_clean` (fastest, no rerecord).
2. If it still fails, rerecord `calib_clean2` with much slower/smoother D455 motion and denser target detections (stationary board, moving camera+IMU).
3. Update `C:\kalibr_data\imu.yaml` with D455 noise values before rerun.
4. After good `camchain-imucam.yaml`: update Kria `src/open_vins/config/rs_d455/kalibr_imucam_chain.yaml`, rebuild/run `ov_msckf`, verify topics/logs.

---

## Original plan (kept for history — see STATUS UPDATE above)

## Environment / Access
- Local repo (WSL UNC): `\\wsl.localhost\Ubuntu-22.04\home\vicosilalahi\programming\yolo-dpu-aware`
- Windows temp work dir: `C:\Users\ASUS\AppData\Local\Temp\opencode`
- Docker Desktop data mount: `C:\kalibr_data`
- Kalibr image: `stereolabs/kalibr:latest` — **already pulled and must be kept installed**.
- Kria SSH: `ubuntu@10.8.102.216`, password `tigaempat`
  - Host key: `SHA256:UcksWByM+8x9i+z16xWEV/l3QxC8lUzOpBDhvxQ97tk`
  - Tools: OpenSSH (`ssh`, `scp`) — available in Windows 10/11 PowerShell and WSL
- Kria container: `kv260-ros2` (currently Up)
- Kria repo host path: `/home/ubuntu/yolo-dpu-aware`
- Container mount: host `/home/ubuntu/yolo-dpu-aware` -> container `/workspace`

## What was found
- Existing `ros2_ws/calibration/calib_bag2` (and copied `calib.bag`):
  - 474 stereo frames each, 424x240 mono8 @15 Hz, 6328 IMU msgs @200 Hz, ~31.5 s.
  - **IR dot projector was ON** in every frame.
  - OpenCV detected checkerboard in only ~26/474 (infra1) and ~31/474 (infra2).
  - Kalibr detected corners in only **4/474** and **3/474** frames and failed:
    - `Cameras are not connected through mutual observations...`
    - `KeyError: 'Attribute does not exist'` in `graph.plotGraph()`.
  - **Old bag is unusable — must rerecord cleanly.**
- `ros2_ws/calibration/calib_bag` is corrupt: missing `metadata.yaml`, SQLite reports `database disk image is malformed`.
- Root cause of dots: installed `realsense2_camera` v4.59.2 in the Kria container does **not** support `depth_module.emitter_enabled` (logs warning `Parameter ... is not supported` / `Failed to get parameters`).
- Fix verified: helper uses librealsense directly to set `RS2_OPTION_EMITTER_ENABLED = 0`; the setting persists after starting `realsense2_camera_node`; captured test frame has **no dot pattern**.

## Scripts already fixed (local repo + uploaded to Kria)
Local: `ros2_ws/scripts/`; Kria: `/home/ubuntu/yolo-dpu-aware/ros2_ws/scripts/`
- `set_emitter.cpp` (new): sets IR emitter off via `librealsense2`.
- `record_calib_bag.sh` (updated):
  - default `INFRA_PROFILE=640x480x15` (matches OpenVINS / README)
  - compiles `/tmp/set_emitter` inside container if missing and runs `/tmp/set_emitter 0` before launching camera
  - removed unsupported `depth_module.emitter_enabled:=0`
  - added `initial_reset:=false`, `enable_sync:=true`
  - removed `docker exec -it` (SSH/non-TTY safe)
  - handles `timeout --signal=INT` return code `124` without failing script
  - removes existing bag dir before recording
  - accepts `[output_name] [duration_seconds]`
  - smoke tested with 5 s bag; valid `metadata.yaml` created; test bag removed.
- `run_openvins_tmux.sh` (updated):
  - compiles/runs `/tmp/set_emitter 0` before starting tmux/RealSense
  - removed unsupported emitter launch arg
  - still launches `640x480x15` IR + color + IMU, OpenVINS, perception, Foxglove.

## Current Kria OpenVINS config (stale, needs replacing)
- `src/open_vins/config/rs_d455/kalibr_imucam_chain.yaml` currently has stale bogus values:
  - `intrinsics: [649.34235, 649.34235, 641.12250, 360.93051]`
  - `resolution: [1280, 720]`
  - distortion all zero
- `src/open_vins/config/rs_d455/kalibr_imu_chain.yaml` already has correct D455 IMU noise params:
  - `accelerometer_noise_density: 0.00207649074`
  - `accelerometer_random_walk: 0.00041327852`
  - `gyroscope_noise_density: 0.00020544166`
  - `gyroscope_random_walk: 0.00001110622`
  - `update_rate: 200.0`, `rostopic: /camera/camera/imu`

## Target config
`ros2_ws/calibration/checkerboard.yaml`:
- `target_type: checkerboard`
- `targetCols: 8`, `targetRows: 6` (inner corners)
- `rowSpacingMeters: 0.0785`, `colSpacingMeters: 0.0785`

`ros2_ws/calibration/imu.yaml`:
- `rostopic: /camera/camera/imu`, `update_rate: 200.0`

## Original Next Steps (historical — superseded by STATUS UPDATE above)
1. **Ask user to be ready**: board visible in both IR cameras, reply **“go”**.
2. **Trigger 60 s recording on Kria** (NOTE: actual camera-IMU setup requires **moving the camera + IMU together with a stationary checkerboard**, not moving the board; see `CALIB_MOTION_PLAN.md`):
   ```bash
   ssh ubuntu@10.8.102.216 "bash /home/ubuntu/yolo-dpu-aware/ros2_ws/scripts/record_calib_bag.sh calib_clean 60"
   ```
   User moves checkerboard smoothly across center/edges/corners, near/far, roll/pitch/yaw, keeping board in both views.
   Host result: `/home/ubuntu/yolo-dpu-aware/calib_clean` (container `/workspace/calib_clean`).
3. **Copy new bag to local** (e.g. via `scp` to temp then into repo `ros2_ws/calibration/calib_clean`).
4. **Convert ROS 2 bag to ROS 1 `.bag`**:
   - WSL has `rosbags-convert` (`~/.local/bin/rosbags-convert`), previously used; alternatively convert via Python/rosbags.
   - `rosbags-convert --src calib_clean --dst calib_clean.bag`
   - Copy `calib_clean.bag`, `checkerboard.yaml`, `imu.yaml` to `C:\kalibr_data`.
5. **Kalibr camera calibration in Docker Desktop**:
   ```powershell
   docker run --rm -v C:\kalibr_data:/data stereolabs/kalibr:latest bash -c "cd /data && kalibr_calibrate_cameras --bag calib_clean.bag --target checkerboard.yaml --models pinhole-radtan pinhole-radtan --topics /camera/camera/infra1/image_rect_raw /camera/camera/infra2/image_rect_raw --dont-show-report"
   ```
   Verify enough detections and reasonable reprojection error. Outputs in `C:\kalibr_data` (e.g. `calib_clean-camchain.yaml`, report PDF).
6. **Kalibr camera-IMU calibration**:
   ```powershell
   docker run --rm -v C:\kalibr_data:/data stereolabs/kalibr:latest bash -c "cd /data && kalibr_calibrate_imu_camera --bag calib_clean.bag --cam calib_clean-camchain.yaml --imu imu.yaml --target checkerboard.yaml --dont-show-report"
   ```
   Expected output: `calib_clean-camchain-imucam.yaml` + report.
7. **Update Kria OpenVINS config**:
   - Copy/transform Kalibr `cam0`/`cam1` fields into `/workspace/ros2_ws/src/open_vins/config/rs_d455/kalibr_imucam_chain.yaml`:
     - `T_cam_imu`, `intrinsics`, `distortion_coeffs`, `distortion_model: radtan`, `resolution` (should be `[640, 480]`), `rostopic`, `timeshift_cam_imu`, `cam_overlaps`.
   - Keep `%YAML:1.0` and 2-space sequence indentation expected by OpenCV/OpenVINS.
   - Check `estimator_config.yaml` (`calib_cam_timeoffset` maybe false) and make sure camera topic names match.
   - Config files are root-owned on host; edit via `docker exec ...` as root or `sudo`.
8. **Rebuild `ov_msckf` on Kria**:
   ```bash
   docker exec kv260-ros2 bash -lc 'source /opt/ros/humble/setup.bash && cd /workspace/ros2_ws && colcon build --packages-select ov_msckf --cmake-args -DCMAKE_BUILD_TYPE=Release -DENABLE_ARUCO_TAGS=OFF -DBoost_DIR=/usr/lib/aarch64-linux-gnu/cmake/Boost-1.74.0'
   ```
9. **Run/verify OpenVINS on Kria**:
   - Kill old tmux session if any: `docker exec kv260-ros2 tmux kill-session -t openvins || true`
   - Start `run_openvins_tmux.sh` (use detached/pseudo-TTY; script ends with `tmux attach`).
   - Check topics `/camera/camera/infra1/image_rect_raw`, `infra2`, `/camera/camera/imu` publishing; check OpenVINS log in tmux; confirm `/ov_msckf/...` and TF.
   - Note: `source setup.bash` prints harmless warning about missing `ov_eval/share/ov_eval/local_setup.bash` if `ov_eval` not built; watch for real errors.

## Useful notes
- `docker images` output can be slow while pulls run; image pull completed and image is present now.
- `ros2 bag record` output bag is written root-owned under `/workspace`; copy/remove via `docker exec` if permissions block host user.
- If new clean bag still gives poor Kalibr coverage, adjust recording: more initial stationary position, slower smooth motion, ensure both IR views contain entire board, longer duration.
