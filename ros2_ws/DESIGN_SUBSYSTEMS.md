# Desain Rinci Subsistem 3 & Subsistem 4 (ROS 2 Humble)

Dokumen ini menguraikan dekomposisi desain *top-down* untuk **Subsistem 3 (`defect_perception_node`)** dan **Subsistem 4 (`defect_fusion_storage_node`)** hingga tingkat implementasi pada `ros2_ws/`.

---

## A. Subsistem 3: Defect Detection & Segmentation (`defect_perception_node`)

### 1. Diagram Blok Level 2
```mermaid
flowchart LR
    CAM["/camera/color/image_raw<br/>(sensor_msgs/Image)"] -->|"cv::Mat bgr8"| PRE["3.1 Image Pre-Processor<br/>(Letterbox + BGR2RGB + int8)"]
    PRE -->|"int8 NHWC + LetterboxGeometry"| INF["3.2 DPU Inference & Decoder<br/>(VART/XIR + DFL + NMS + Proto)"]
    GEOM["/facade/geometry<br/>(FacadeGeometry)"] -->|"gsd_mm_per_px, tilt_angle_rad"| QUANT["3.3 Geometric Defect Quantifier<br/>(Area, Length, Orientation)"]
    INF -->|"detections (mask CV_8U, bbox)"| QUANT
    INF -->|"detections (class_id, conf, mask, bbox)"| ANN["Annotation Renderer<br/>(Mask & BBox Overlay)"]
    QUANT -->|"area_cm2, length_cm, orientation_deg, centroid_px"| PUB["/inspection/defects<br/>(DefectArray)"]
    ANN -->|"annotated_image (bgr8)"| PUB
```

### 2. Tabel Dekomposisi Fungsi (IPO)
| Sub-blok / Fungsi | Masukan (Input) | Luaran (Output) | Fungsi Utama |
| :--- | :--- | :--- | :--- |
| **3.1 Image Pre-Processor** | `cv::Mat` (`bgr8`), ukuran input DPU (`640x640`) | Buffer `int8` NHWC, `LetterboxGeometry` (`r`, `pad_x`, `pad_y`) | Melakukan *letterbox resize* (padding abu-abu `114`), konversi `BGR->RGB`, dan kuantisasi `int8` sesuai `2^fix_point`. |
| **3.2 DPU Inference & Decoder** | Buffer `int8` NHWC, model `.xmodel` (`B3136`/`B4096`), `conf_thresh`, `iou_thresh` | `std::vector<Detection>` (`class_id`, `confidence`, `bbox`, `mask` `CV_8U`) | Menjalankan `vart::Runner::execute_async` pada subgraf `DPU`, mendekode 3 stride DFL + NMS, dan merekonstruksi masker biner dari *proto tensor*. |
| **3.3 Geometric Defect Quantifier** | `mask` (`CV_8U`), `gsd_mm_per_px`, `tilt_angle_rad` | `area_cm2`, `length_cm`, `orientation_deg`, `centroid_px` | Menghitung dimensi fisik cacat dengan kompensasi sudut miring `1 / cos(tilt_angle_rad)` menggunakan momen citra dan `cv::minAreaRect`. |
| **3.4 ROS 2 Node Wrapper** | `/camera/color/image_raw`, `/facade/geometry` | `/inspection/defects` (`DefectArray`) | Memvalidasi kesegaran geometri (`geometry_timeout_ms`), memicu inferensi, merender anotasi, dan mempublikasikan `DefectArray`. |

### 3. Flowchart Eksekusi (`on_image`)
```mermaid
flowchart TD
    START(["Start: on_image"]) --> IN_IMG[/"Input: /camera/color/image_raw"/]
    IN_IMG --> CHK_GEOM{"Is /facade/geometry valid<br/>and age <= 500 ms?"}
    CHK_GEOM -- No --> DROP["Log throttled warning"]
    DROP --> END_DROP(["End: Drop frame"])
    CHK_GEOM -- Yes --> PRE["Letterbox resize + BGR2RGB + int8 quantize"]
    PRE --> DPU["Run VART execute_async + DFL/NMS/Mask decode"]
    DPU --> CHK_DET{"Detections > 0?"}
    CHK_DET -- No --> END_NO(["End: No detections"])
    CHK_DET -- Yes --> QUANT["Compute area_cm2, length_cm, orientation_deg"]
    QUANT --> DRAW["Render mask & bbox overlay on image copy"]
    DRAW --> OUT_MSG[/"Output: Publish DefectArray to /inspection/defects"/]
    OUT_MSG --> END_OK(["End"])
```

### 4. Interface Control & Data Convention
| Topik | Tipe Pesan | Arah | QoS | Format & Konvensi |
| :--- | :--- | :--- | :--- | :--- |
| `/camera/color/image_raw` | `sensor_msgs/msg/Image` | Sub | `SensorDataQoS` | `bgr8`, `header.stamp` & `frame_id` dipertahankan ke output. |
| `/facade/geometry` | `inspection_interfaces/msg/FacadeGeometry` | Sub | `QoS(10)` | `gsd_mm_per_px`, `tilt_angle_rad`, `is_valid`; ditolak jika usia > `500 ms`. |
| `/inspection/defects` | `inspection_interfaces/msg/DefectArray` | Pub | `QoS(10)` | `annotated_image` (`bgr8`), `detections[]` dengan `mask` (`mono8`). |

### 5. Keputusan Desain dan Pemilihan Komponen/Algoritma
- **Agnotik Arsitektur DPU (`B3136` vs `B4096`)**: `DpuEngine` menginspeksi subgraf `device == "DPU"` dan tensor I/O secara dinamis melalui XIR saat startup, sehingga kode C++ yang sama berjalan pada overlay `kv260-smartcam` (`B3136`) maupun `kv260-benchmark-b4096` (`B4096`).
- **Stub Fallback (`ENABLE_DPU=OFF`)**: Mengisolasi dependensi VART/XIR di `dpu_engine.cpp` agar pengembangan dan pengujian unit (`colcon test`) tetap berjalan di laptop `x86_64` tanpa SDK FPGA.
- **Kompensasi Sudut Miring**: Menggunakan `std::max(std::cos(tilt_angle_rad), 0.1f)` pada penyebut `area_cm2` dan `length_cm` untuk mencegah pembagian nol pada sudut ekstrem.

---

## B. Subsistem 4: Data Fusion, Deduplication & Storage (`defect_fusion_storage_node`)

### 1. Diagram Blok Level 2
```mermaid
flowchart LR
    DEF["/inspection/defects<br/>(DefectArray)"] -->|"centroid_px, metrics, annotated_image"| BINDER["4.1 Spatiotemporal Record Binder<br/>(Pinhole + TF2 Transform)"]
    CAMINFO["/camera/color/camera_info<br/>(CameraInfo)"] -->|"fx, fy, cx, cy"| BINDER
    GEOM["/facade/geometry<br/>(FacadeGeometry)"] -->|"distance_m"| BINDER
    TF["TF2 Buffer"] -->|"Transform (camera -> building_frame)"| BINDER
    BINDER -->|"position_3d, class_id, confidence"| DEDUP["4.2 3D Spatial Deduplicator<br/>(Radius <= 0.30 m + Hysteresis)"]
    DEDUP -->|"defect_uuid, is_update, suppress"| STORE["4.3 Persistent Store-and-Forward<br/>(SQLite3 WAL + JPEG Snapshot)"]
    STORE -->|"DefectRecord (UUID, 3D pos, jpeg_bytes)"| PUB["/inspection/records<br/>(DefectRecord)"]
    ACK["/inspection/ack<br/>(std_msgs/String)"] -->|"defect_uuid (mark SENT)"| STORE
```

### 2. Tabel Dekomposisi Fungsi (IPO)
| Sub-blok / Fungsi | Masukan (Input) | Luaran (Output) | Fungsi Utama |
| :--- | :--- | :--- | :--- |
| **4.1 Spatiotemporal Record Binder** | `centroid_px` `(u, v)`, `distance_m`, `CameraIntrinsics`, `TF2` | `geometry_msgs::msg::Point` di `building_frame` | Memproyeksikan piksel 2D ke koordinat kamera 3D (`X=(u-cx)*Z/fx`, `Y=(v-cy)*Z/fy`, `Z=distance_m`) lalu mentransformasikan ke `building_frame` via `TF2`. |
| **4.2 3D Spatial Deduplicator** | `class_id`, `confidence`, `position_3d` | `DeduplicationResult` (`suppress`, `is_update`, `defect_uuid`) | Mencocokkan titik 3D terhadap riwayat kelas yang sama dalam radius `<= 0.30 m`; menekan duplikat kecuali `conf > existing + 0.10`. |
| **4.3 Persistent Store-and-Forward** | `DefectRecord`, `annotated_image`, `/inspection/ack` | File `.jpg` (`quality=85`), baris SQLite3 (`PENDING`/`SENT`), `/inspection/records` | Menyimpan snapshot JPEG ke disk, melakukan *upsert* ke SQLite3 (`WAL`), mempublikasikan `DefectRecord`, dan mengirim ulang `PENDING` secara periodik. |

### 3. Flowchart Eksekusi (`on_defects`)
```mermaid
flowchart TD
    START(["Start: on_defects"]) --> IN_DEF[/"Input: /inspection/defects"/]
    IN_DEF --> CHK_IN{"CameraInfo & distance_m<br/>available?"}
    CHK_IN -- No --> WAIT["Log throttled warning"]
    WAIT --> END_WAIT(["End: Skip frame"])
    CHK_IN -- Yes --> LOOP{"More detections<br/>in array?"}
    LOOP -- No --> END_OK(["End"])
    LOOP -- Yes --> BIND["Back-project (u, v, Z) + TF2 transform"]
    BIND --> CHK_TF{"TF2 lookup<br/>succeeded?"}
    CHK_TF -- No --> LOOP
    CHK_TF -- Yes --> DEDUP["Evaluate 3D radius <= 0.30 m & hysteresis"]
    DEDUP --> CHK_SUP{"suppress == true?"}
    CHK_SUP -- Yes --> LOOP
    CHK_SUP -- No --> SAVE["Write JPEG snapshot + Upsert SQLite3 (PENDING)"]
    SAVE --> OUT_REC[/"Output: Publish DefectRecord to /inspection/records"/]
    OUT_REC --> LOOP
```

### 4. Interface Control & Data Convention
| Topik | Tipe Pesan | Arah | QoS | Format & Konvensi |
| :--- | :--- | :--- | :--- | :--- |
| `/inspection/defects` | `inspection_interfaces/msg/DefectArray` | Sub | `QoS(10)` | Membawa `centroid_px`, metrik fisik, dan `annotated_image`. |
| `/camera/color/camera_info` | `sensor_msgs/msg/CameraInfo` | Sub | `QoS(10)` | Matriks intrinsik `K` (`fx=k[0]`, `fy=k[4]`, `cx=k[2]`, `cy=k[5]`). |
| `/facade/geometry` | `inspection_interfaces/msg/FacadeGeometry` | Sub | `QoS(10)` | Menyediakan `distance_m` saat `is_valid == true`. |
| `/inspection/ack` | `std_msgs/msg/String` | Sub | `QoS(10)` | Berisi `defect_uuid` untuk menandai record menjadi `SENT`. |
| `/inspection/records` | `inspection_interfaces/msg/DefectRecord` | Pub | `QoS(10)` | Berisi `defect_uuid` (UUIDv4), `is_update`, `position_3d`, `snapshot_path`, `jpeg_bytes`. |

### 5. Keputusan Desain dan Pemilihan Komponen/Algoritma
- **TF2 Fallback (`TimePointZero`)**: `RecordBinder` mencoba `lookupTransform` pada `DefectArray.header.stamp` (timeout `50 ms`), dan jika gagal ekstrapolasi, melakukan fallback ke `tf2::TimePointZero` agar deteksi tidak terbuang saat *publisher* TF sedikit tertinggal.
- **Deduplikasi 3D + Confidence Hysteresis**: Menggunakan radius Euclidean 3D (`0.30 m`) daripada *tracking* 2D (*ByteTrack*) karena kamera bergerak relatif terhadap fasad; *hysteresis* `+0.10` mencegah pembaruan berulang akibat fluktuasi skor kecil.
- **SQLite3 `WAL` + `NORMAL`**: Dipilih untuk ketahanan data *store-and-forward* tanpa memerlukan server basis data eksternal pada Kria KV260.
