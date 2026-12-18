# OpenVINS & Intel RealSense D455 Setup Guide (ROS 2 Humble on Ubuntu 22.04)

This guide documents the installation, calibration setup, and verification of ROS 2 Humble, `librealsense` (with the userspace RSUSB backend), `realsense-ros`, and OpenVINS for Visual-Inertial Odometry using an Intel RealSense D455 connected via a USB-C to USB-A 3.0+ cable.

* **Primary Environment (Verified):** Windows 11 WSL2 (Ubuntu 22.04 LTS)
* **Target Embedded Environment (Upcoming):** AMD Kria KV260 (Certified Ubuntu 22.04 LTS)

---

## 1. Install ROS 2 Humble on Ubuntu 22.04

1. **Configure UTF-8 locales and add the ROS 2 apt repository:**
```bash
sudo apt update && sudo apt install -y locales software-properties-common curl
sudo locale-gen en_US en_US.UTF-8
sudo update-locale LC_ALL=en_US.UTF-8 LANG=en_US.UTF-8
export LANG=en_US.UTF-8

sudo add-apt-repository -y universe
sudo curl -sSL https://raw.githubusercontent.com/ros/rosdistro/master/ros.key -o /usr/share/keyrings/ros-archive-keyring.gpg
echo "deb [arch=$(dpkg --print-architecture) signed-by=/usr/share/keyrings/ros-archive-keyring.gpg] http://packages.ros.org/ros2/ubuntu $(. /etc/os-release && echo $UBUNTU_CODENAME) main" | sudo tee /etc/apt/sources.list.d/ros2.list > /dev/null

```


2. **Install ROS 2 Humble Desktop and build tools:**
```bash
sudo apt update && sudo apt upgrade -y
sudo apt install -y ros-humble-desktop ros-dev-tools python3-colcon-common-extensions
echo "source /opt/ros/humble/setup.bash" >> ~/.bashrc
source ~/.bashrc

```


> **Kria KV260 Note:** Replace `ros-humble-desktop` with `ros-humble-ros-base` on the KV260 to save ~1.5 GB of storage and avoid installing X11/RViz GUI packages on the embedded board. View RViz2 remotely from a host PC over ROS 2 DDS instead.


3. **Validate the installation:**
```bash
ros2 --help

```


*Expected Output:*
```text
usage: ros2 [-h] [--use-python-default-buffering] Call `ros2 <command> -h` for more detailed usage. ...

```



---

## 2. Intel RealSense D455 USB Passthrough (WSL2 Only)

WSL2 does not natively expose host USB devices. Use `usbipd-win` on Windows to bind and attach the D455 into the WSL2 virtual machine.

> **Kria KV260 Note:** Skip `usbipd-win` entirely on the KV260. Plug the D455 directly into one of the carrier board's USB 3.0 Type-A ports (avoid unpowered USB hubs) and proceed directly to the `lsusb` verification step.

1. **Install `usbipd-win` in Windows PowerShell (Administrator):**
```powershell
winget install --interactive --exact dorssel.usbipd-win

```


2. **Identify the D455 `BUSID`:**
Plug the D455 into a SuperSpeed USB 3.0+ port (blue or labeled `SS`) and list connected USB devices in Windows PowerShell (Administrator):
```powershell
usbipd list

```


*Example Output:*
```text
Connected:
BUSID  VID:PID    DEVICE                                                        STATE
1-1    31b2:0111  KT02H20 HIFI Audio, USB Input Device                          Not shared
1-4    248a:fa02  USB Input Device                                              Not shared
1-8    8086:0b5c  Intel(R) RealSense(TM) Depth Camera 455  Depth, Intel(R) ...  Not shared
2-1    8087:0a2b  Intel(R) Wireless Bluetooth(R)                                Not shared

```


Note the `BUSID` for `Intel(R) RealSense(TM) Depth Camera 455` (e.g., `1-8`). Always use the same physical USB port so the `BUSID` remains consistent.
3. **Bind and attach the device to WSL2:**
```powershell
usbipd bind --busid <BUSID>
usbipd attach --wsl --auto-attach --busid <BUSID>

```


*(Note: `usbipd bind` persists across Windows reboots, whereas `usbipd attach` must be re-run whenever you unplug the camera or reboot Windows. Using `--auto-attach` keeps the camera attached if it briefly re-enumerates; keep that PowerShell window open during your session.)*
4. **Verify USB detection inside WSL2 (or on Kria KV260):**
```bash
lsusb

```


*Expected Output:*
```text
Bus 002 Device 002: ID 8086:0b5c Intel Corp. Intel(R) RealSense(TM) Depth Camera 455

```



---

## 3. Build and Install the RealSense RSUSB Backend & ROS 2 Wrapper

### Step 3A: Build `librealsense` from Source (`-DFORCE_RSUSB_BACKEND=ON`)

Compiling `librealsense` from source with `-DFORCE_RSUSB_BACKEND=ON` is **mandatory** on WSL2 (and cannot be replaced with `apt` binaries) because the stock WSL2 kernel lacks patched UVC video and HID IMU kernel modules. The RSUSB backend routes all camera and IMU traffic through userspace `libusb`.

> **Kria KV260 Note:** Building with `-DFORCE_RSUSB_BACKEND=ON` is also required on the KV260 because Intel's prebuilt `librealsense2-dkms` kernel patches only target x86 Ubuntu kernels, not the ARM64 Xilinx kernel. On the KV260, change `-DBUILD_GRAPHICAL_EXAMPLES=true` to `-DBUILD_GRAPHICAL_EXAMPLES=false` and limit parallel jobs (`make -j2` with a 4 GB swapfile) to prevent out-of-memory errors.

1. **Install build dependencies and compile `librealsense`:**
```bash
sudo apt update && sudo apt install -y \
  libssl-dev libusb-1.0-0-dev libudev-dev pkg-config \
  libgtk-3-dev libglfw3-dev libgl1-mesa-dev libglu1-mesa-dev \
  git cmake build-essential

mkdir -p ~/libraries && cd ~/libraries
git clone https://github.com/realsenseai/librealsense.git
cd librealsense
mkdir build && cd build
cmake .. -DFORCE_RSUSB_BACKEND=ON -DCMAKE_BUILD_TYPE=Release -DBUILD_EXAMPLES=true -DBUILD_GRAPHICAL_EXAMPLES=true
make -j$(($(nproc)-1))
sudo make install
sudo ldconfig

```


2. **Install udev rules:**
```bash
cd ~/libraries/librealsense
sudo cp config/99-realsense-libusb.rules /etc/udev/rules.d/
sudo udevadm control --reload-rules && sudo udevadm trigger

```


3. **Verify SDK detection and IMU access:**
```bash
rs-enumerate-devices

```


Confirm that your D455 serial number, USB 3.2 connection, Stereo Module (`Infrared 1` and `Infrared 2` in `Y8` format), RGB Camera, and Motion Module (`BMI085` Accel and Gyro) print without errors. *(If WSL2 restricts USB node permissions after re-attaching via `usbipd`, run `sudo chmod -R 777 /dev/bus/usb`.)*

---

### Step 3B: Build `realsense-ros` from Source

Do **not** install `ros-humble-realsense2-camera` via `apt`, because `apt` pulls in `ros-humble-librealsense2` (compiled without `FORCE_RSUSB_BACKEND=ON`), which overrides `/usr/local/lib/librealsense2.so` and disables the HID IMU (`HID Motion Sensor Failure`). Build `realsense-ros` from source so it links directly against your RSUSB SDK build.

1. **Install wrapper dependencies and build in `~/ros2_ws`:**
```bash
sudo apt update && sudo apt install -y ros-humble-diagnostic-updater ros-humble-xacro

mkdir -p ~/ros2_ws/src && cd ~/ros2_ws/src
git clone https://github.com/realsenseai/realsense-ros.git -b ros2-master
cd ~/ros2_ws
colcon build --symlink-install --cmake-args -DCMAKE_BUILD_TYPE=Release
echo "source ~/ros2_ws/install/setup.bash" >> ~/.bashrc
source ~/.bashrc

```


> **Kria KV260 Note:** Use `colcon build --parallel-workers 1 --symlink-install --cmake-args -DCMAKE_BUILD_TYPE=Release` on the KV260 to stay within its 4 GB RAM limit.


2. **Verify ROS 2 stereo IR and unified IMU topics (with IR dot projector disabled):**
In **Terminal 1**, launch the D455 node (`640x480x15` on WSL2 to reduce USB/IP contention, or `640x480x30` on native USB 3.0; `enable_sync:=true` for exact stereo frame timestamps; `unite_imu_method:=1` or `2`; and `initial_reset:=false` so WSL2 does not drop the USB/IP connection):
```bash
ros2 launch realsense2_camera rs_launch.py \
  initial_reset:=false \
  enable_sync:=true \
  enable_gyro:=true \
  enable_accel:=true \
  unite_imu_method:=1 \
  enable_infra1:=true \
  enable_infra2:=true \
  depth_module.infra_profile:=640x480x15 \
  enable_depth:=false \
  enable_color:=false

```


In **Terminal 2**, disable the active IR dot projector so projected laser dots do not corrupt KLT feature tracking, then confirm the IMU topic streams steadily:
```bash
ros2 param set /camera/camera depth_module.emitter_enabled 0
ros2 topic hz /camera/camera/imu

```


*Expected Output:*
```text
Set parameter successful
average rate: 182.018
        min: 0.000s max: 0.020s std dev: 0.00492s window: 366

```



---

## 4. Install Dependencies, Ceres Solver, and OpenVINS

### Step 4A: Install System and ROS 2 Dependencies

1. **Install Eigen3, Boost, SuiteSparse, and ROS 2 vision/TF packages:**
```bash
sudo apt update && sudo apt install -y \
  libeigen3-dev libboost-all-dev libgoogle-glog-dev libgflags-dev \
  libatlas-base-dev libsuitesparse-dev \
  ros-humble-cv-bridge ros-humble-image-transport ros-humble-tf2-ros \
  ros-humble-tf2-geometry-msgs python3-dev python3-matplotlib python3-numpy python3-psutil

```


2. **Verify `cv_bridge` installation:**
```bash
dpkg -l | grep ros-humble-cv-bridge

```



---

### Step 4B: Build Ceres Solver 2.1.0 from Source

1. **Clone, checkout tag `2.1.0`, and compile:**
```bash
cd ~/libraries
git clone https://ceres-solver.googlesource.com/ceres-solver
cd ceres-solver
git checkout tags/2.1.0
mkdir build && cd build
cmake .. -DBUILD_TESTING=OFF -DBUILD_EXAMPLES=OFF
make -j$(($(nproc)-1))
sudo make install
sudo ldconfig

```


> **Kria KV260 Note:** Ensure a 4 GB swapfile is active (`sudo swapon --show`) and limit compilation to `make -j2` on the KV260 to prevent out-of-memory errors within its 4 GB RAM limit.


2. **Verify installation:**
```bash
ls /usr/local/include/ceres/ceres.h

```



---

### Step 4C: Clone and Compile OpenVINS

1. **Ensure adequate swap space in WSL2 (prevents `ov_msckf` template compilation stalls):**
```bash
free -h
# If swap is under 4 GB, create an 8 GB swapfile:
sudo fallocate -l 8G /swapfile && sudo chmod 600 /swapfile && sudo mkswap /swapfile && sudo swapon /swapfile

```


2. **Clone `open_vins` into `~/ros2_ws/src` and compile with `MAKEFLAGS="-j1"`:**
```bash
cd ~/ros2_ws/src
git clone https://github.com/rpng/open_vins.git
cd ~/ros2_ws
MAKEFLAGS="-j1" colcon build --packages-up-to ov_msckf ov_eval --cmake-args -DCMAKE_BUILD_TYPE=Release -DENABLE_ARUCO_TAGS=OFF
source ~/.bashrc

```


*(Note: `-DENABLE_ARUCO_TAGS=OFF` avoids OpenCV 4.5 `aruco` contrib header conflicts on Ubuntu 22.04, and `MAKEFLAGS="-j1"` prevents `g++` memory exhaustion during heavy Eigen/OpenVINS template compilation on both WSL2 and the Kria KV260.)*
3. **Verify OpenVINS packages:**
```bash
ros2 pkg list | grep ov_

```


*Expected Output:*
```text
ov_core
ov_data
ov_eval
ov_init
ov_msckf

```



---

## 5. Configure and Run OpenVINS (Verified Working)

Back up the default `rs_d455` configuration directory before making edits:

```bash
cp -r ~/ros2_ws/src/open_vins/config/rs_d455 ~/ros2_ws/src/open_vins/config/rs_d455.bak

```

> **WSL2 RViz2 Note:** On Windows 11 WSL2, WSLg's virtualized D3D12 OpenGL driver can cause `rviz2` to crash with `Segmentation fault (core dumped)`. Prefix `rviz2` with `LIBGL_ALWAYS_SOFTWARE=1` to force software OpenGL rendering.

---

### Path A: Stereo Infrared + IMU (Recommended for Metric VIO)

Uses synchronized global-shutter `infra1` and `infra2` streams at `640x480` with the active IR dot projector disabled.

1. **Extract your D455 factory extrinsics and live `640x480` `camera_info`:**
* With no ROS node running, inspect `rs-enumerate-devices -c` to confirm `Extrinsic from "Infrared 1" To "Gyro"` and `Extrinsic from "Infrared 2" To "Infrared 1"`.
* Invert the translation signs for `T_cam_imu` (`p_cam = R * p_imu + t_cam_from_imu`) and match `intrinsics: [fx, fy, cx, cy]` to `ros2 topic echo /camera/camera/infra1/camera_info --once`.


2. **Configure `kalibr_imu_chain.yaml` (`/camera/camera/imu` at `200.0` Hz):**
*(Note: OpenCV's YAML 1.0 parser requires sequence items under nested keys to be indented by 2 spaces.)*
```bash
cat << 'EOF' > ~/ros2_ws/src/open_vins/config/rs_d455/kalibr_imu_chain.yaml
%YAML:1.0

imu0:
  T_i_b:
    - [1.0, 0.0, 0.0, 0.0]
    - [0.0, 1.0, 0.0, 0.0]
    - [0.0, 0.0, 1.0, 0.0]
    - [0.0, 0.0, 0.0, 1.0]
  accelerometer_noise_density: 0.00207649074
  accelerometer_random_walk: 0.00041327852
  gyroscope_noise_density: 0.00020544166
  gyroscope_random_walk: 0.00001110622
  rostopic: /camera/camera/imu
  time_offset: 0.0
  update_rate: 200.0
  model: "kalibr"
  Tw:
    - [1.0, 0.0, 0.0]
    - [0.0, 1.0, 0.0]
    - [0.0, 0.0, 1.0]
  R_IMUtoGYRO:
    - [1.0, 0.0, 0.0]
    - [0.0, 1.0, 0.0]
    - [0.0, 0.0, 1.0]
  Ta:
    - [1.0, 0.0, 0.0]
    - [0.0, 1.0, 0.0]
    - [0.0, 0.0, 1.0]
  R_IMUtoACC:
    - [1.0, 0.0, 0.0]
    - [0.0, 1.0, 0.0]
    - [0.0, 0.0, 1.0]
  Tg:
    - [0.0, 0.0, 0.0]
    - [0.0, 0.0, 0.0]
    - [0.0, 0.0, 0.0]
EOF

```


3. **Configure `kalibr_imucam_chain.yaml` (`cam0` = `infra1`, `cam1` = `infra2`) and set `max_cameras: 2`:**
```bash
cat << 'EOF' > ~/ros2_ws/src/open_vins/config/rs_d455/kalibr_imucam_chain.yaml
%YAML:1.0

cam0:
  T_cam_imu:
    - [1.0, 0.0, 0.0, 0.0302200000733137]
    - [0.0, 1.0, 0.0, -0.00740000000223517]
    - [0.0, 0.0, 1.0, -0.0160199999809265]
    - [0.0, 0.0, 0.0, 1.0]
  cam_overlaps: [1]
  camera_model: pinhole
  distortion_coeffs: [0.0, 0.0, 0.0, 0.0]
  distortion_model: radtan
  intrinsics: [389.60540771484375, 389.60540771484375, 320.6734924316406, 240.5583038330078]
  resolution: [640, 480]
  rostopic: /camera/camera/infra1/image_rect_raw
  timeshift_cam_imu: 0.0

cam1:
  T_cam_imu:
    - [1.0, 0.0, 0.0, -0.0647849012166262]
    - [0.0, 1.0, 0.0, -0.00740000000223517]
    - [0.0, 0.0, 1.0, -0.0160199999809265]
    - [0.0, 0.0, 0.0, 1.0]
  cam_overlaps: [0]
  camera_model: pinhole
  distortion_coeffs: [0.0, 0.0, 0.0, 0.0]
  distortion_model: radtan
  intrinsics: [389.60540771484375, 389.60540771484375, 320.6734924316406, 240.5583038330078]
  resolution: [640, 480]
  rostopic: /camera/camera/infra2/image_rect_raw
  timeshift_cam_imu: 0.0
EOF

sed -i 's/^max_cameras: 1/max_cameras: 2/' ~/ros2_ws/src/open_vins/config/rs_d455/estimator_config.yaml
cd ~/ros2_ws && colcon build --packages-select ov_msckf && source ~/.bashrc

```


4. **Launch Stereo IR VIO across three terminals:**
* **Terminal 1 (RealSense D455 Stereo IR + IMU):**
```bash
ros2 launch realsense2_camera rs_launch.py \
  initial_reset:=false \
  enable_sync:=true \
  enable_gyro:=true \
  enable_accel:=true \
  unite_imu_method:=1 \
  enable_infra1:=true \
  enable_infra2:=true \
  depth_module.infra_profile:=640x480x15 \
  enable_depth:=false \
  enable_color:=false

```


* **Terminal 2 (Disable IR Emitter + Start OpenVINS):**
```bash
ros2 param set /camera/camera depth_module.emitter_enabled 0
ros2 launch ov_msckf subscribe.launch.py config:=rs_d455

```


*Initialization Procedure:* Hold the D455 stationary facing a textured scene for 2.0 seconds so visual disparity stays below `10.0 px`, then pick up and move the camera smoothly to trigger the accelerometer excitation threshold (`1.50 m/s^2`). OpenVINS prints `[init]: successful initialization` and begins publishing live 6-DOF pose and feature tracks.
* **Terminal 3 (RViz2 Visualization):**
```bash
LIBGL_ALWAYS_SOFTWARE=1 rviz2 -d ~/ros2_ws/src/open_vins/ov_msckf/launch/display_ros2.rviz

```





---

### Path B: Monocular RGB or Single Left IR + IMU (Single-Camera Baseline)

Uses a single camera stream (`cam0` only, `max_cameras: 1`) fused with the BMI085 IMU. Useful for comparing monocular scale recovery against stereo metric scale, or when minimizing USB bandwidth. *(Note: Monocular VIO requires translating the camera smoothly after stationary gravity alignment to triangulate initial feature depth.)*

1. **Create a dedicated `rs_d455_mono` config directory from the backup:**
```bash
cp -r ~/ros2_ws/src/open_vins/config/rs_d455.bak ~/ros2_ws/src/open_vins/config/rs_d455_mono
cp ~/ros2_ws/src/open_vins/config/rs_d455/kalibr_imu_chain.yaml ~/ros2_ws/src/open_vins/config/rs_d455_mono/kalibr_imu_chain.yaml

```


2. **Choose either Option B1 (Monocular RGB) or Option B2 (Single Left IR):**
* **Option B1 — Monocular RGB (`/camera/camera/color/image_raw` at `848x480`):**
Update `rostopic` in `~/ros2_ws/src/open_vins/config/rs_d455_mono/kalibr_imucam_chain.yaml` from `/d455/color/image_raw` to `/camera/camera/color/image_raw` (keep `max_cameras: 1` in `estimator_config.yaml`):
```bash
sed -i 's|/d455/color/image_raw|/camera/camera/color/image_raw|' ~/ros2_ws/src/open_vins/config/rs_d455_mono/kalibr_imucam_chain.yaml
cd ~/ros2_ws && colcon build --packages-select ov_msckf && source ~/.bashrc

```


Launch **Terminal 1** (Color + IMU only, IR/Depth off):
```bash
ros2 launch realsense2_camera rs_launch.py \
  initial_reset:=false \
  enable_sync:=true \
  enable_gyro:=true \
  enable_accel:=true \
  unite_imu_method:=1 \
  enable_color:=true \
  rgb_camera.color_profile:=848x480x15 \
  enable_infra1:=false \
  enable_infra2:=false \
  enable_depth:=false

```


* **Option B2 — Single Left IR (`/camera/camera/infra1/image_rect_raw` at `640x480`):**
Write a single-camera `kalibr_imucam_chain.yaml` using `cam0` only (`cam_overlaps: []`) and keep `max_cameras: 1`:
```bash
cat << 'EOF' > ~/ros2_ws/src/open_vins/config/rs_d455_mono/kalibr_imucam_chain.yaml
%YAML:1.0

cam0:
  T_cam_imu:
    - [1.0, 0.0, 0.0, 0.0302200000733137]
    - [0.0, 1.0, 0.0, -0.00740000000223517]
    - [0.0, 0.0, 1.0, -0.0160199999809265]
    - [0.0, 0.0, 0.0, 1.0]
  cam_overlaps: []
  camera_model: pinhole
  distortion_coeffs: [0.0, 0.0, 0.0, 0.0]
  distortion_model: radtan
  intrinsics: [389.60540771484375, 389.60540771484375, 320.6734924316406, 240.5583038330078]
  resolution: [640, 480]
  rostopic: /camera/camera/infra1/image_rect_raw
  timeshift_cam_imu: 0.0
EOF

cd ~/ros2_ws && colcon build --packages-select ov_msckf && source ~/.bashrc

```


Launch **Terminal 1** (Left IR + IMU only, emitter disabled in Terminal 2):
```bash
ros2 launch realsense2_camera rs_launch.py \
  initial_reset:=false \
  enable_sync:=true \
  enable_gyro:=true \
  enable_accel:=true \
  unite_imu_method:=1 \
  enable_infra1:=true \
  depth_module.infra_profile:=640x480x15 \
  enable_infra2:=false \
  enable_depth:=false \
  enable_color:=false

```




3. **Launch OpenVINS (Monocular) and RViz2:**
* **Terminal 2:** *(If using Option B2 Single Left IR, run `ros2 param set /camera/camera depth_module.emitter_enabled 0` first.)*
```bash
ros2 launch ov_msckf subscribe.launch.py config:=rs_d455_mono

```


* **Terminal 3:**
```bash
LIBGL_ALWAYS_SOFTWARE=1 rviz2 -d ~/ros2_ws/src/open_vins/ov_msckf/launch/display_ros2.rviz

```

## 6. Formal Sensor Calibration via Kalibr (Optional — For Sub-5 cm Precision)

Once your live D455 stereo IR VIO is running with factory extrinsics, replace the factory zeroed distortion coefficients (`[0, 0, 0, 0]`) and online timeshift estimation with a formal offline **Kalibr** calibration.

> **Physical Target Requirement:** Print the `6x6` AprilGrid on **matte A4 or A3 paper** at **100% scale** (disable "Fit to Page") and mount it flat on a rigid board (acrylic, clipboard, or thick flat cardboard). **Do not use a phone or tablet screen**—smartphone OLED/LCD backlights emit only visible light (400–700 nm) with zero ~850 nm near-infrared output, appearing as a blank reflective rectangle in `infra1` and `infra2`.

1. **Install `rosbags` in Native Ubuntu Python and Pull the Kalibr Docker Image:**
Avoid hitting Windows `pyenv-win` shims on WSL2 by installing `python3-pip` and `rosbags` via Ubuntu's native `/usr/bin/python3`:
```bash
mkdir -p ~/kalibr_ws && cd ~/kalibr_ws
sudo apt update && sudo apt install -y python3-pip
/usr/bin/python3 -m pip install --user rosbags
echo 'export PATH="$HOME/.local/bin:$PATH"' >> ~/.bashrc && source ~/.bashrc
docker pull stereolabs/kalibr:latest

```


*(On Ubuntu 24.04, append `--break-system-packages` to `pip install --user` or use `pipx install rosbags` if `pip` reports an externally managed environment.)*
2. **Create the AprilGrid Target and D455 IMU Noise YAMLs:**
Measure the exact printed black-square side length with a ruler or calipers and update `tagSize` accordingly:
```bash
cat << 'EOF' > ~/kalibr_ws/april_6x6.yaml
target_type: 'aprilgrid'
tagCols: 6
tagRows: 6
tagSize: 0.024      # Measured printed black-square side length in meters (e.g., 24 mm)
tagSpacing: 0.3     # Standard Kalibr AprilGrid gap-to-tag ratio
EOF

cat << 'EOF' > ~/kalibr_ws/imu_d455.yaml
rostopic: /camera/camera/imu
update_rate: 200.0
accelerometer_noise_density: 0.00207649074
accelerometer_random_walk: 0.00041327852
gyroscope_noise_density: 0.00020544166
gyroscope_random_walk: 0.00001110622
EOF

```


3. **Record the Two ROS 2 Calibration Bags (`cam_calib` & `imucam_calib`):**
Launch `realsense2_camera` at `640x480` (`15 Hz` or `30 Hz`) with `unite_imu_method:=2` and disable the IR emitter (`ros2 param set /camera/camera depth_module.emitter_enabled 0`):
* **Bag 1 — Stereo Camera Intrinsics (~60 seconds):** Move the rigid AprilGrid smoothly across the center, edges, and all four corners of both `infra1` and `infra2` at near (~0.4 m) and far (~1.2 m) distances with zero motion blur:
```bash
cd ~/kalibr_ws
ros2 bag record -o cam_calib_ros2 \
  /camera/camera/infra1/image_rect_raw \
  /camera/camera/infra2/image_rect_raw

```


* **Bag 2 — 6-DOF Camera-IMU Extrinsics & Time Offset (~60–90 seconds):** Prop the AprilGrid upright in even lighting (avoid direct window glare) and smoothly excite **all 6 degrees of freedom** (roll, pitch, yaw, and X/Y/Z translations) while keeping the board visible in both cameras:
```bash
cd ~/kalibr_ws
ros2 bag record -o imucam_calib_ros2 \
  /camera/camera/infra1/image_rect_raw \
  /camera/camera/infra2/image_rect_raw \
  /camera/camera/imu

```




4. **Convert Both Bags to ROS 1 `.bag` Format and Run Kalibr in Docker:**
```bash
cd ~/kalibr_ws
rosbags-convert --src cam_calib_ros2 --dst cam_calib.bag
rosbags-convert --src imucam_calib_ros2 --dst imucam_calib.bag

docker run -it --rm -v ~/kalibr_ws:/data stereolabs/kalibr:latest bash -c "
  cd /data &&
  kalibr_calibrate_cameras --bag cam_calib.bag --target april_6x6.yaml --models pinhole-radtan pinhole-radtan --topics /camera/camera/infra1/image_rect_raw /camera/camera/infra2/image_rect_raw --dont-show-report &&
  kalibr_calibrate_imu_camera --bag imucam_calib.bag --cam cam_calib-camchain.yaml --imu imu_d455.yaml --target april_6x6.yaml --dont-show-report
"

```


Inspect `cam_calib-report-cam.pdf` and `imucam_calib-report-imucam.pdf` to verify that reprojection errors stay below `0.20–0.25 px`.
5. **Apply the Calibrated Parameters to OpenVINS and Rebuild:**
Copy the `cam0` and `cam1` blocks (`T_cam_imu`, `intrinsics`, `distortion_coeffs`, and `timeshift_cam_imu`) from `~/kalibr_ws/imucam_calib-camchain-imucam.yaml` into `~/ros2_ws/src/open_vins/config/rs_d455/kalibr_imucam_chain.yaml`, then tighten the noise thresholds in `estimator_config.yaml`:
```bash
sed -i 's/^up_msckf_sigma_px: .*/up_msckf_sigma_px: 1.5/' ~/ros2_ws/src/open_vins/config/rs_d455/estimator_config.yaml
sed -i 's/^up_slam_sigma_px: .*/up_slam_sigma_px: 1.5/' ~/ros2_ws/src/open_vins/config/rs_d455/estimator_config.yaml
sed -i 's/^up_msckf_chi2_multipler: .*/up_msckf_chi2_multipler: 2.0/' ~/ros2_ws/src/open_vins/config/rs_d455/estimator_config.yaml
sed -i 's/^up_slam_chi2_multipler: .*/up_slam_chi2_multipler: 2.0/' ~/ros2_ws/src/open_vins/config/rs_d455/estimator_config.yaml
sed -i 's/^calib_cam_timeoffset: .*/calib_cam_timeoffset: false/' ~/ros2_ws/src/open_vins/config/rs_d455/estimator_config.yaml

cd ~/ros2_ws && colcon build --packages-select ov_msckf && source ~/.bashrc

```



---

## 7. Troubleshooting Notes (Bring-Up Log)

* **OpenCV YAML Parsing Crash (`Incorrect indentation`):** OpenCV's `cv::FileStorage` parser rejects unindented `- [...]` sequence lines inside nested YAML blocks. Always indent matrix rows by 2 spaces under their parent key (`T_i_b:`, `T_cam_imu:`, `Tw:`, etc.) and rebuild `ov_msckf` so updated configs copy into `install/`.
* **RViz2 `Frame [global] does not exist` & Blank Feed:** OpenVINS only broadcasts the `global` TF frame and `/ov_msckf/trackhist` images *after* initialization succeeds. With static initialization (`init_dyn_use: false`), hold the camera still for 2.0 seconds facing a textured view (`disparity < 10.0 px`), then lift/move it to exceed `init_imu_thresh: 1.50 m/s^2` (`failed static init: no accel jerk detected` in `verbosity:=DEBUG` means it is simply waiting for that initial motion).
* **WSLg RViz2 Segmentation Fault:** WSL2's D3D12 OpenGL acceleration can segfault `rviz2`. Launch with `LIBGL_ALWAYS_SOFTWARE=1`.
* **WSL2 `usbipd` HID Motion Stalls (~7.3 s gaps):** Under WSL2 USB/IP virtualization, the BMI085 HID motion interface can periodically stall for ~7.3 s (causing inertial dead-reckoning drift during the gap) or fail to reopen after node restarts. Lowering `infra_profile` to `640x480x15`, passing `enable_sync:=true`, and physically re-plugging / re-attaching via `usbipd` if `/camera/camera/gyro/sample` stops publishing resolves the lockup. Native USB 3.0 on the Kria KV260 eliminates the `usbipd` virtualization layer.