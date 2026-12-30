# Real-Time Communication with micro-ROS on Embedded Platforms (`T19-MicroROS`)

End-to-end latency, jitter, packet-loss, and scheduling evaluation of **micro-ROS (ROS 2 Jazzy / Micro-XRCE-DDS)** on an **ESP32-S3-POE-ETH-CA** (ESP-IDF v5.3 + FreeRTOS) communicating with a **Raspberry Pi 5** (Ubuntu Server 24.04 LTS + ROS 2 Jazzy) across **UART1**, **W5500 Ethernet**, and **2.4 GHz Wi-Fi**.

---

## 1. Repository Structure

```text
microros_rt_bench/
├── app-colcon.meta            # Forces RMW_UXRCE_TRANSPORT=custom & 1024 B MTU
├── CMakeLists.txt             # Top-level ESP-IDF project file
├── sdkconfig.defaults         # 16 MB flash, 3 MB app partition, 240 MHz CPU, 1 kHz FreeRTOS tick, W5500
├── main/
│   ├── CMakeLists.txt
│   ├── Kconfig.projbuild      # menuconfig options (transport, QoS, payload, rate, RTOS core/prio, load)
│   ├── bench_net.h            # Shared EventGroup & custom transport declarations
│   ├── net_w5500.c            # W5500 SPI Ethernet init + static IP (192.168.50.2/24)
│   ├── net_wifi.c             # 2.4 GHz Wi-Fi STA init + WIFI_PS_NONE / MIN_MODEM toggle
│   ├── transport_udp.c        # LwIP BSD UDP custom transport (shared by Ethernet & Wi-Fi)
│   ├── transport_uart.c       # UART1 custom transport with wait-1-byte-then-drain read optimization
│   └── main.c                 # Zero-overhead SRAM RTT benchmark, FreeRTOS load task, CSV dumper
├── rpi5_ws/
│   └── src/rt_echo/           # Minimal C++ (rclcpp) /rt_ping -> /rt_pong echo node (KeepLast(10))
├── analysis/
│   ├── capture_run.py         # Captures CSV_START..CSV_END over USB-Serial/JTAG into results/
│   ├── plot_results.py        # Computes percentiles/IQR/StdDev/IPDV and renders 6 300-DPI figures
│   ├── summary_table.{csv,md} # Aggregated metrics across all benchmark runs
│   └── plots/                 # Generated figures (fig1..fig6)
├── results/                   # Raw 2000-sample CSV datasets
└── docs/
    ├── PHASE2_ETHERNET.md     # Phase 2 bring-up runbook
    └── images/                # menuconfig screenshots
```

---

## 2. Hardware & Wiring

### Hardware Platform
* **Embedded Target:** Waveshare `ESP32-S3-POE-ETH` (`ESP32-S3R8`, Dual-Core Xtensa LX7 @ 240 MHz, 16 MB Flash, 8 MB PSRAM, W5500 Ethernet, 2.4 GHz Wi-Fi, native USB-Serial/JTAG).
* **Host Platform:** Raspberry Pi 5 (Ubuntu Server 24.04 LTS, ROS 2 Jazzy) using two 32 GB microSD cards:
  * **SD #1:** Standard Linux kernel (`6.8.0-raspi`)
  * **SD #2:** Canonical Real-Time `PREEMPT_RT` kernel (`6.8.0-raspi-realtime`)
* **Development Machine:** Windows 11 + WSL2 (Ubuntu 24.04 LTS) with `usbipd-win`.

### Physical Connections

| Transport | ESP32-S3 (`ESP32-S3-POE-ETH-CA`) | Raspberry Pi 5 / Network | Notes |
| :--- | :--- | :--- | :--- |
| **Ethernet (W5500)** | Internal SPI (`MOSI=11, MISO=12, SCLK=13, CS=14, INT=10, RST=9`) | Direct RJ45 cable to Pi 5 `eth0` | Isolated `192.168.50.0/24` subnet (`192.168.50.2` $\leftrightarrow$ `192.168.50.1:8888`) |
| **UART1 (3.3V Direct)** | `GPIO 17 (TX, Pin 34)`<br>`GPIO 18 (RX, Pin 31)`<br>`GND (Pin 33)` | `Pin 10 (GPIO 15 / RXD0)`<br>`Pin 8 (GPIO 14 / TXD0)`<br>`Pin 6 (GND)` | 3.3V logic only; keeps USB-C free for flashing & CSV capture |
| **Wi-Fi UDP** | Internal 2.4 GHz radio | Shared router (ESP32 on 2.4 GHz, Pi 5 on 5 GHz) | `WIFI_PS_NONE` vs `WIFI_PS_MIN_MODEM` |

---

## 3. Prerequisites & Installation

### A. Raspberry Pi 5 Setup (Ubuntu Server 24.04 LTS + ROS 2 Jazzy)

> **Note:** Raspberry Pi 5 requires **Ubuntu 24.04 LTS + ROS 2 Jazzy** (Ubuntu 22.04 does not support Pi 5 out of the box).

1. **Enable `noble-updates` (required for matching `-dev` packages like `liblz4-dev`) & install ROS 2 Jazzy:**
   ```bash
   sudo sed -i 's/^Suites: noble$/Suites: noble noble-updates noble-backports/' /etc/apt/sources.list.d/ubuntu.sources
   sudo apt update && sudo apt upgrade -y
   sudo apt install -y locales software-properties-common curl git stress-ng rt-tests
   sudo locale-gen en_US en_US.UTF-8
   sudo update-locale LC_ALL=en_US.UTF-8 LANG=en_US.UTF-8

   sudo add-apt-repository universe -y
   sudo curl -sSL https://raw.githubusercontent.com/ros/rosdistro/master/ros.key -o /usr/share/keyrings/ros-archive-keyring.gpg
   echo "deb [arch=$(dpkg --print-architecture) signed-by=/usr/share/keyrings/ros-archive-keyring.gpg] http://packages.ros.org/ros2/ubuntu $(. /etc/os-release && echo $UBUNTU_CODENAME) main" | sudo tee /etc/apt/sources.list.d/ros2.list > /dev/null

   sudo apt update
   sudo apt install -y ros-jazzy-ros-base ros-dev-tools python3-colcon-common-extensions python3-rosdep
   sudo rosdep init || true
   rosdep update
   sudo usermod -aG dialout $USER
   echo "source /opt/ros/jazzy/setup.bash" >> ~/.bashrc
   source ~/.bashrc
   ```

2. **Build `micro-ros-agent`:**
   ```bash
   mkdir -p ~/microros_ws/src && cd ~/microros_ws
   git clone -b jazzy https://github.com/micro-ROS/micro_ros_setup.git src/micro_ros_setup
   rosdep install --from-paths src --ignore-src -y
   colcon build && source install/local_setup.bash
   ros2 run micro_ros_setup create_agent_ws.sh
   ros2 run micro_ros_setup build_agent.sh
   echo "source ~/microros_ws/install/local_setup.bash" >> ~/.bashrc
   ```

3. **Build the `rt_echo` C++ node:**
   ```bash
   mkdir -p ~/bench_ws/src
   cp -r /path/to/microros_rt_bench/rpi5_ws/src/rt_echo ~/bench_ws/src/
   cd ~/bench_ws
   colcon build --cmake-args -DCMAKE_BUILD_TYPE=Release
   echo "source ~/bench_ws/install/setup.bash" >> ~/.bashrc
   ```

4. **Configure Networking (`/etc/netplan/50-cloud-init.yaml`):**
   Set static IP `192.168.50.1/24` on `eth0` and configure `wlan0` with `regulatory-domain: "ES"` (`sudo netplan apply`).

5. **Free `/dev/ttyAMA0` for UART1 & Benchmark Hygiene:**
   ```bash
   # Stop login prompt & kernel console from occupying /dev/ttyAMA0
   sudo systemctl stop serial-getty@ttyAMA0.service
   sudo systemctl disable serial-getty@ttyAMA0.service
   sudo systemctl mask serial-getty@ttyAMA0.service
   sudo sed -i 's/console=serial0,115200 //' /boot/firmware/cmdline.txt

   # Disable background auto-updates during latency measurements
   sudo systemctl disable --now unattended-upgrades
   sudo reboot
   ```
   *(For Wi-Fi benchmarks, also disable Pi 5 Wi-Fi power saving after boot: `sudo iw dev wlan0 set power_save off`.)*

6. **(Optional — Experiment 4) Enable `PREEMPT_RT` on SD #2:**
   Using a free personal [Ubuntu Pro](https://ubuntu.com/pro/dashboard) token (**always pass `--variant=raspi`**):
   ```bash
   sudo apt install -y ubuntu-pro-client
   sudo pro attach <YOUR_TOKEN>
   sudo pro enable realtime-kernel --variant=raspi
   sudo reboot
   # Verify: uname -a -> ... raspi-realtime ... #1 SMP PREEMPT_RT
   ```

---

### B. Development Host Setup (Windows 11 + WSL2 Ubuntu 24.04)

1. **Install `usbipd-win` (Windows PowerShell):**
   ```powershell
   winget install --interactive --exact dorssel.usbipd-win
   ```

2. **Install ESP-IDF v5.3 & `micro-ROS` Python dependencies (WSL2):**
   ```bash
   sudo apt update && sudo apt install -y git wget flex bison gperf python3 python3-pip python3-venv \
     cmake ninja-build ccache libffi-dev libssl-dev dfu-util libusb-1.0-0 build-essential \
     python3-matplotlib python3-pandas python3-numpy

   mkdir -p ~/esp && cd ~/esp
   git clone -b release/v5.3 --recursive https://github.com/espressif/esp-idf.git
   cd ~/esp/esp-idf && ./install.sh esp32s3

   echo "alias get_idf='. \$HOME/esp/esp-idf/export.sh'" >> ~/.bashrc
   source ~/.bashrc && get_idf
   pip install catkin_pkg lark-parser colcon-common-extensions "empy==3.3.4"
   sudo usermod -aG dialout $USER
   ```

3. **Clone this repo & `micro_ros_espidf_component` (`components/` is git-ignored):**
   ```bash
   mkdir -p ~/projects && cd ~/projects
   git clone <YOUR_REPO_URL> microros_rt_bench
   cd microros_rt_bench
   mkdir -p components
   git clone -b jazzy https://github.com/micro-ROS/micro_ros_espidf_component.git components/micro_ros_espidf_component
   ```

---

## 4. Configuration, Compilation & Flashing

### `menuconfig` Options
Open the benchmark configuration menu inside WSL2:
```bash
cd ~/projects/microros_rt_bench
get_idf
idf.py set-target esp32s3   # Only needed on first build / clean checkout
idf.py menuconfig
```
Navigate to **`micro-ROS RT Benchmark Config`** to select the transport, Agent IP, QoS, payload size, publish rate, sample count, FreeRTOS core/priority, and optional competing CPU load task. *(Note: `sdkconfig` is git-ignored so Wi-Fi credentials are never committed; remember to update `micro-ROS Agent IPv4` when switching between Ethernet `192.168.50.1` and Wi-Fi).*

| Main Menu | Experiment Parameters | CPU Stress Task |
| :---: | :---: | :---: |
| ![Main Menu](docs/images/menuconfig_main.png) | ![Experiment Parameters](docs/images/menuconfig_params.png) | ![CPU Stress Task](docs/images/menuconfig_load.png) |

### Build & Flash
1. **Build firmware (WSL2):**
   ```bash
   idf.py build
   ```
   *(The first build compiles `libmicroros.a` using `app-colcon.meta`—subsequent edits to `main/` or `menuconfig` take ~3–5 seconds).*

2. **Attach ESP32-S3 USB-C port to WSL2 (Admin PowerShell):**
   ```powershell
   usbipd list
   usbipd bind --busid <BUSID>          # Once per port
   usbipd attach --wsl --busid <BUSID>  # Or add --auto-attach
   ```

3. **Flash (WSL2):**
   ```bash
   idf.py -p /dev/ttyACM0 flash
   ```

---

## 5. Execution & Data Collection

### Step 1: Start Host Stack on Raspberry Pi 5
Always exit `micro_ros_agent` with **`Ctrl+C`** (never `Ctrl+Z`) when switching transports or baud rates.

```bash
# Terminal 1 — Choose matching Agent transport:
ros2 run micro_ros_agent micro_ros_agent udp4 --port 8888               # Ethernet or Wi-Fi
ros2 run micro_ros_agent micro_ros_agent serial --dev /dev/ttyAMA0 -b 921600  # UART1 (or 115200)

# Terminal 2 — Choose matching QoS:
ros2 run rt_echo rt_echo_node                                           # BEST_EFFORT
ros2 run rt_echo rt_echo_node --ros-args -p reliable:=true              # RELIABLE
```

*(Optional Experiment 4 host load + `SCHED_FIFO` elevation)*:
```bash
stress-ng --cpu 4 --vm 2 --vm-bytes 256M --io 2
sudo chrt -a -f -p 80 $(pgrep -x micro_ros_agent)
sudo chrt -a -f -p 80 $(pgrep -x rt_echo_node)
```

### Step 2: Capture CSV on WSL2
```bash
python3 analysis/capture_run.py results/<experiment_name>.csv --reset
```
The ESP32-S3 buffers all RTT samples in SRAM (zero logging overhead during measurement) and streams `CSV_START ... CSV_END` once complete. *(To watch raw serial output manually, use `idf.py -p /dev/ttyACM0 monitor` and exit with `Ctrl+]`).*

### Step 3: Generate Summary Tables & Figures
```bash
python3 analysis/plot_results.py
```
Outputs `analysis/summary_table.csv`, `analysis/summary_table.md`, and 6 figures under `analysis/plots/`.

---

## 6. Key Findings Preview

Full metrics for all 40+ runs are available in [`analysis/summary_table.md`](analysis/summary_table.md).

| Exp 1: Baseline Transport Comparison (50 Hz, 32 B) | Exp 4: Standard Linux vs `PREEMPT_RT` (`stress-ng`) |
| :---: | :---: |
| ![Exp 1 Transports](analysis/plots/fig1_exp1_transports.png) | ![Exp 4 PREEMPT_RT](analysis/plots/fig6_exp4_preempt_rt.png) |

* **Small-Packet Winner:** Direct 3.3V **UART1 @ 921600 baud** (`2.516 ms` median, `0.008 ms` IPDV jitter) slightly outperformed **W5500 Ethernet** (`2.706 ms` median, `0.016 ms` IPDV) on 32 B payloads due to zero IP/LwIP/SPI overhead.
* **Payload Crossover (`512 B`):** **Ethernet (`3.354 ms`)** outperformed **UART1 921.6k (`12.950 ms`)** by **3.86×** as UART hit linear baud-rate serialization limits.
* **Rate Saturation (`500 Hz`):** Full-duplex UART1 pipelined `500 Hz` at `2.56 ms` median, whereas W5500 Ethernet hit LwIP/RX bufferbloat (`24.6 ms` median, `46%` loss).
* **Wireless & QoS:** `WIFI_PS_MIN_MODEM` introduced `236.5 ms` tail spikes vs `63.4 ms` (`WIFI_PS_NONE`); `RELIABLE` QoS doubled wired Ethernet latency (`2.71 ms` $\rightarrow$ `5.44 ms`) and triggered Head-of-Line blocking tails up to `201 ms` on Wi-Fi.
* **FreeRTOS Preemption:** Pinning `bench_task` to Core 0 added `+522 µs`; a Priority-7 load task (`2 ms` spin) shifted Ethernet `p95` by `+1.98 ms`.
* **Linux `PREEMPT_RT` + `SCHED_FIFO`:** `PREEMPT_RT` reduced worst-case kernel wakeup latency (`cyclictest`) **8×** (`1016 µs` $\rightarrow$ `127 µs`), while `SCHED_FIFO` (`chrt -f 80`) eliminated `14–17%` host packet loss under `stress-ng`.

---

## 7. Troubleshooting

* **`/dev/ttyACM0` missing in WSL2 after `usbipd` says already attached:** Run `usbipd detach --busid <BUSID>` followed by `usbipd attach --wsl --auto-attach --busid <BUSID>` in Admin PowerShell.
* **Duplicate `/rt_pong` packets & ICMP unreachable floods:** Restart `micro_ros_agent` cleanly with `Ctrl+C` (if a previous run was interrupted before `fini()`, stale agent proxy endpoints linger until restart).
* **Stuck on `Pinging micro-ROS agent...`:** Check `menuconfig` $\rightarrow$ `micro-ROS Agent IPv4` (switching from Wi-Fi back to Ethernet leaves the old Wi-Fi IP saved in `sdkconfig`).