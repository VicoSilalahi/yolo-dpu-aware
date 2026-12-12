# ROS 2 Humble Inspection Workspace (`ros2_ws`)

This workspace implements Subsystem 3 (`defect_perception_node`), Subsystem 4 (`defect_fusion_storage_node`), and shared messages (`inspection_interfaces`) for concrete facade inspection on the **AMD Kria KV260** running **Ubuntu 22.04 LTS** with **Vitis AI 3.5**.

---

## 1. Architecture Overview
- **PC (`x86_64`):** Quantize and compile `.xmodel` files using **Vitis AI 3.5** (`xilinx/vitis-ai-pytorch-cpu:latest`).
- **Kria KV260 (`arm64`, Ubuntu 22.04):** Runs `kv260-ros2:humble` (`arm64v8/ros:humble-ros-base-jammy` + Vitis AI 3.5 `arm64` runtime `.deb`s: `libunilog`, `libxir`, `libtarget-factory`, `libvart`).
- **DPU Overlays Supported:** Both `B3136` (`kv260-smartcam`) and `B4096` (`kv260-benchmark-b4096`).

---

## 2. KV260 Ubuntu 22.04 + Vitis AI 3.5 Deployment

### Step 1: Build the `kv260-ros2:humble` Docker Image (on KV260)
Place your Vitis AI 3.5 `arm64` Jammy runtime `.deb` packages (`libunilog`, `libxir`, `libtarget-factory`, `libvart`) in `ros2_ws/docker/vitis_ai_debs/`, then build:
```bash
cd ros2_ws/docker
docker build -f Dockerfile.kv260-ros2 -t kv260-ros2:humble .
```

### Step 2: Load the DPU Overlay & Start the Container
```bash
./ros2_ws/docker/bringup_ros2.sh b3136   # loads kv260-smartcam (B3136)
# or:
./ros2_ws/docker/bringup_ros2.sh b4096   # loads kv260-benchmark-b4096 (B4096)
```

### Step 3: Build In-Situ & Launch
Inside the container (`/workspace/ros2_ws`):
```bash
source /opt/ros/humble/setup.bash
colcon build --cmake-args -DENABLE_DPU=ON
source install/setup.bash

ros2 launch defect_perception_node inspection_pipeline.launch.py dpu_arch:=b3136
# or for B4096 / custom model:
ros2 launch defect_perception_node inspection_pipeline.launch.py dpu_arch:=b4096
```

---

## 3. `x86_64` Laptop Development & Unit Tests (`ENABLE_DPU=OFF`)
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
