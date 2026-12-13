# W5500 Ethernet micro-ROS RTT Benchmark

Baseline end-to-end Round-Trip Time (RTT) test between an **ESP32-S3-POE-ETH-CA** (ESP-IDF v5.3 + FreeRTOS + micro-ROS) and a **Raspberry Pi 5** (Ubuntu Server 24.04 LTS + ROS 2 Jazzy) over a direct Ethernet cable.

---

## 1. Hardware & Network Setup

* **Direct Ethernet Link:** Connect an RJ45 cable directly between the `ESP32-S3-POE-ETH-CA` and the Raspberry Pi 5 `eth0` port.
* **Static IPs (Isolated `192.168.50.0/24` subnet):**
  * **Raspberry Pi 5 (`eth0`):** `192.168.50.1/24` (configured in `/etc/netplan/50-cloud-init.yaml`)
  * **ESP32-S3 (`W5500`):** `192.168.50.2/24`, Gateway `192.168.50.1`
  * **micro-ROS Agent UDP Port:** `8888`
* **W5500 SPI Pins (`ESP32-S3-ETH`):**
  * `MOSI`: GPIO 11 | `MISO`: GPIO 12 | `SCLK`: GPIO 13 | `CS`: GPIO 14 | `INT`: GPIO 10 | `RST`: GPIO 9

---

## 2. Raspberry Pi 5: Build & Launch Host Stack

### Build `rt_echo` (only needed once or after editing `rt_echo_node.cpp`)
```bash
cd ~/bench_ws
colcon build --cmake-args -DCMAKE_BUILD_TYPE=Release
source install/setup.bash
```

### Run Host Terminals (Pi 5)
> **Important:** Always restart `micro_ros_agent` cleanly (`Ctrl+C`, never `Ctrl+Z`) between ESP32 resets so stale zombie sessions do not duplicate `/rt_pong` packets.

**Terminal 1 — micro-ROS Agent:**
```bash
ros2 run micro_ros_agent micro_ros_agent udp4 --port 8888
```

**Terminal 2 — ROS 2 C++ Echo Node:**
```bash
# Default BEST_EFFORT QoS:
ros2 run rt_echo rt_echo_node

# (Optional) RELIABLE QoS:
# ros2 run rt_echo rt_echo_node --ros-args -p reliable:=true
```

**Terminal 3 (Optional) — Verify clean Ethernet traffic:**
```bash
sudo tcpdump -i eth0 host 192.168.50.2
```

---

## 3. Windows 11 + WSL2: Build, Flash & Monitor ESP32-S3

### Attach USB-C port to WSL2 (Windows PowerShell as Admin)
```powershell
usbipd list
usbipd bind --busid <BUSID>               # Only needed once per USB port
usbipd attach --wsl --busid <BUSID>       # Or add --auto-attach and leave window open
```

### Build Firmware (WSL2)
```bash
cd ~/projects/microros_rt_bench
get_idf
```

* **Normal rebuild (after editing `main/main.c` or `sdkconfig.defaults`):**
  ```bash
  idf.py build
  ```
* **Full clean rebuild (only needed if `app-colcon.meta` changed):**
  ```bash
  idf.py clean-microros
  idf.py fullclean
  rm -f sdkconfig
  idf.py set-target esp32s3
  idf.py build
  ```

### Flash & Read Results (WSL2)
```bash
ls /dev/ttyACM*
idf.py -p /dev/ttyACM0 flash monitor
```
* **Exit monitor:** Press **`Ctrl + ]`** (or `Ctrl + T` then `Ctrl + H` for help menu).

---

## 4. Expected Output

After ~15 seconds (1 s DDS settle + 50 warm-up + 500 measured pings @ 50 Hz, 32 B payload), the ESP32-S3 serial monitor prints:
```text
=== Ethernet W5500 RTT Results (500/500 samples, 0.00% loss, 32 B @ 50 Hz) ===
min: 2710 us | median: 2767 us | mean: 2801.8 us | p95: 3226 us | p99: 3256 us | max: 3436 us
```