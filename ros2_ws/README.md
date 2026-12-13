# ROS 2 Humble Inspection Workspace (`ros2_ws`)

This workspace implements Subsystem 3 (`defect_perception_node`), Subsystem 4 (`defect_fusion_storage_node`), and shared messages (`inspection_interfaces`) for concrete facade inspection on the **AMD Kria KV260** running **Ubuntu 22.04 LTS** with **Vitis AI 3.5**.

---

## 1. Architecture Overview
- **PC (`x86_64`):** Quantize and compile `.xmodel` files using **Vitis AI 3.5** (`xilinx/vitis-ai-pytorch-cpu:latest`).
- **Kria KV260 (`arm64`, Ubuntu 22.04):** Runs `kv260-ros2:humble` (`arm64v8/ros:humble-ros-base-jammy` + Vitis AI 3.5 `arm64` runtime `.deb`s: `libunilog`, `libxir`, `libtarget-factory`, `libvart`).
- **DPU Overlays Supported:** Both `B3136` (`kv260-smartcam`) and `B4096` (`kv260-benchmark-b4096`).

---

## 2. Fresh Kria KV260 Ubuntu 22.04 LTS Setup (Host OS)

On a freshly flashed **Ubuntu 22.04 LTS for Kria KV260** SD card, keep the host minimal (no ROS 2 or Vitis AI needed on the host itself):

```bash
# 1. Update apt and install Kria hardware config + DPU firmware + Docker
sudo apt update && sudo apt upgrade -y
sudo snap install xlnx-config --classic --channel=2.x
sudo xlnx-config.sysinit
sudo apt install -y docker.io git xlnx-firmware-kv260-smartcam xlnx-firmware-kv260-benchmark-b4096

# 2. Allow your user to run Docker without sudo (log out and back in after)
sudo usermod -aG docker $USER
```

Verify available DPU overlays:
```bash
sudo xmutil listapps
```
You should see `kv260-smartcam` (`B3136`) and/or `kv260-benchmark-b4096` (`B4096`).

---

## 3. Build the `kv260-ros2:humble` Docker Image (on KV260)

Ubuntu 22.04 Kria apt feeds default to Vitis AI 2.5, so we install the **Vitis AI 3.5 `arm64` Jammy runtime `.deb`s** directly inside the ROS 2 Humble container:

1. Clone this repo on the KV260 and switch to `feat/ros2-subsystems`:
   ```bash
   git clone <your-repo-url> && cd yolo-dpu-aware
   git checkout feat/ros2-subsystems
   ```
2. Download and extract the Vitis AI 3.5 `arm64` runtime `.deb` packages (`libunilog`, `libxir`, `libtarget-factory`, `libvart`) into `ros2_ws/docker/vitis_ai_debs/`:
   ```bash
   mkdir -p ~/vai35_tmp && cd ~/vai35_tmp
   wget -O vitis-ai-runtime-3.5.0.tar.gz \
     "https://www.xilinx.com/bin/public/openDownload?filename=vitis-ai-runtime-3.5.0.tar.gz"
   tar -xzvf vitis-ai-runtime-3.5.0.tar.gz

   mkdir -p ~/yolo-dpu-aware/ros2_ws/docker/vitis_ai_debs
   # Convert the aarch64 .rpm packages to .deb using alien:
   sudo apt install -y alien
   cd ~/yolo-dpu-aware/ros2_ws/docker/vitis_ai_debs
   sudo alien -d ~/vai35_tmp/vitis-ai-runtime-3.5.0/2023.1/aarch64/centos/*.rpm
   ```
   *(If `openDownload` requires a browser login, download `vitis-ai-runtime-3.5.0.tar.gz` on your PC and `scp` it to the KV260.)*
3. Build the `kv260-ros2:humble` image:
   ```bash
   cd ros2_ws/docker
   docker build -f Dockerfile.kv260-ros2 -t kv260-ros2:humble .
   ```

---

## 4. Load the DPU Overlay, Build In-Situ & Launch

1. From the repo root, load the target DPU overlay (`b3136` or `b4096`) and start the container:
   ```bash
   ./ros2_ws/docker/bringup_ros2.sh b3136   # loads kv260-smartcam (B3136)
   # or:
   ./ros2_ws/docker/bringup_ros2.sh b4096   # loads kv260-benchmark-b4096 (B4096)
   ```
2. Inside the container (`/workspace/ros2_ws`), verify the DPU is visible:
   ```bash
   xdputil query
   ```
3. Build all three ROS 2 packages with VART/XIR enabled:
   ```bash
   source /opt/ros/humble/setup.bash
   colcon build --cmake-args -DENABLE_DPU=ON
   source install/setup.bash
   ```
4. Launch the inspection pipeline:
   ```bash
   ros2 launch defect_perception_node inspection_pipeline.launch.py dpu_arch:=b3136
   # or for B4096:
   ros2 launch defect_perception_node inspection_pipeline.launch.py dpu_arch:=b4096
   ```

---

## 5. `x86_64` Laptop Development & Unit Tests (`ENABLE_DPU=OFF`)

```bash
cd ros2_ws
source /opt/ros/humble/setup.bash
colcon build --cmake-args -DENABLE_DPU=OFF
colcon test --packages-select defect_perception_node defect_fusion_storage_node
colcon test-result --verbose
```

For bench testing without Subsystem 1 & 2 nodes:
```bash
source install/setup.bash
ros2 launch defect_perception_node inspection_pipeline.launch.py mock_geometry:=true
```
