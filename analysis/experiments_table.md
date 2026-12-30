# Experiment Table

All runs use **50 warm-up samples** (excluded from metrics) followed by **2,000 measured samples**, with `esp_timer_get_time()` microsecond RTT timestamping on the ESP32-S3 (`ESP32-S3-POE-ETH-CA`, 240 MHz, FreeRTOS `1000 Hz` tick).

| Experiment | Transport Protocol | Transport Settings | QoS | Payload (B) | Rate (Hz) | ESP32 Core / Prio / Load | Pi 5 Kernel / Scheduler / Load |
| :--- | :--- | :--- | :--- | :---: | :---: | :--- | :--- |
| `exp1_uart_115200` | UART1 (3.3V GPIO) | `115,200 baud`, 8N1, HDLC framing | `BEST_EFFORT` | 32 | 50 | Core 1, Prio 5, No Load | Std (`6.8-raspi`), `SCHED_OTHER`, Idle |
| `exp1_uart_921600` | UART1 (3.3V GPIO) | `921,600 baud`, 8N1, HDLC framing | `BEST_EFFORT` | 32 | 50 | Core 1, Prio 5, No Load | Std (`6.8-raspi`), `SCHED_OTHER`, Idle |
| `exp1_eth_20mhz` | Ethernet UDP (W5500) | `20 MHz` SPI, direct RJ45 (`192.168.50.x`) | `BEST_EFFORT` | 32 | 50 | Core 1, Prio 5, No Load | Std (`6.8-raspi`), `SCHED_OTHER`, Idle |
| `exp1_wifi_ps_none` | Wi-Fi UDP (2.4 GHz) | `WIFI_PS_NONE`, Router (ESP 2.4G / Pi 5G) | `BEST_EFFORT` | 32 | 50 | Core 1, Prio 5, No Load | Std (`6.8-raspi`), `SCHED_OTHER`, Idle (`wlan0` PS off) |
| `exp1_wifi_ps_min` | Wi-Fi UDP (2.4 GHz) | `WIFI_PS_MIN_MODEM`, Router | `BEST_EFFORT` | 32 | 50 | Core 1, Prio 5, No Load | Std (`6.8-raspi`), `SCHED_OTHER`, Idle (`wlan0` PS off) |
| `exp2a_eth_reliable` | Ethernet UDP (W5500) | `20 MHz` SPI, direct RJ45 | `RELIABLE` | 32 | 50 | Core 1, Prio 5, No Load | Std (`6.8-raspi`), `SCHED_OTHER`, Idle |
| `exp2a_wifi_reliable` *(+`-2`)* | Wi-Fi UDP (2.4 GHz) | `WIFI_PS_NONE`, Router | `RELIABLE` | 32 | 50 | Core 1, Prio 5, No Load | Std (`6.8-raspi`), `SCHED_OTHER`, Idle (`wlan0` PS off) |
| `exp2b_uart_921600_16B` | UART1 (3.3V GPIO) | `921,600 baud`, 8N1 | `BEST_EFFORT` | 16 | 50 | Core 1, Prio 5, No Load | Std (`6.8-raspi`), `SCHED_OTHER`, Idle |
| `exp2b_uart_921600_256B` | UART1 (3.3V GPIO) | `921,600 baud`, 8N1 | `BEST_EFFORT` | 256 | 50 | Core 1, Prio 5, No Load | Std (`6.8-raspi`), `SCHED_OTHER`, Idle |
| `exp2b_uart_921600_512B` | UART1 (3.3V GPIO) | `921,600 baud`, 8N1 | `BEST_EFFORT` | 512 | 50 | Core 1, Prio 5, No Load | Std (`6.8-raspi`), `SCHED_OTHER`, Idle |
| `exp2b_eth_16B` | Ethernet UDP (W5500) | `20 MHz` SPI, direct RJ45 | `BEST_EFFORT` | 16 | 50 | Core 1, Prio 5, No Load | Std (`6.8-raspi`), `SCHED_OTHER`, Idle |
| `exp2b_eth_256B` | Ethernet UDP (W5500) | `20 MHz` SPI, direct RJ45 | `BEST_EFFORT` | 256 | 50 | Core 1, Prio 5, No Load | Std (`6.8-raspi`), `SCHED_OTHER`, Idle |
| `exp2b_eth_512B` | Ethernet UDP (W5500) | `20 MHz` SPI, direct RJ45 | `BEST_EFFORT` | 512 | 50 | Core 1, Prio 5, No Load | Std (`6.8-raspi`), `SCHED_OTHER`, Idle |
| `exp2b_wifi_256B` *(+`-2`)* | Wi-Fi UDP (2.4 GHz) | `WIFI_PS_NONE`, Router | `BEST_EFFORT` | 256 | 50 | Core 1, Prio 5, No Load | Std (`6.8-raspi`), `SCHED_OTHER`, Idle (`wlan0` PS off) |
| `exp2b_wifi_512B` *(+`-2`)* | Wi-Fi UDP (2.4 GHz) | `WIFI_PS_NONE`, Router | `BEST_EFFORT` | 512 | 50 | Core 1, Prio 5, No Load | Std (`6.8-raspi`), `SCHED_OTHER`, Idle (`wlan0` PS off) |
| `exp2c_uart_921600_100hz` | UART1 (3.3V GPIO) | `921,600 baud`, 8N1 | `BEST_EFFORT` | 32 | 100 | Core 1, Prio 5, No Load | Std (`6.8-raspi`), `SCHED_OTHER`, Idle |
| `exp2c_uart_921600_250hz` *(+`-2,-3`)* | UART1 (3.3V GPIO) | `921,600 baud`, 8N1 | `BEST_EFFORT` | 32 | 250 | Core 1, Prio 5, No Load | Std (`6.8-raspi`), `SCHED_OTHER`, Idle |
| `exp2c_uart_921600_500hz` *(+`-2,-3`)* | UART1 (3.3V GPIO) | `921,600 baud`, 8N1 | `BEST_EFFORT` | 32 | 500 | Core 1, Prio 5, No Load | Std (`6.8-raspi`), `SCHED_OTHER`, Idle |
| `exp2c_eth_100hz` | Ethernet UDP (W5500) | `20 MHz` SPI, direct RJ45 | `BEST_EFFORT` | 32 | 100 | Core 1, Prio 5, No Load | Std (`6.8-raspi`), `SCHED_OTHER`, Idle |
| `exp2c_eth_250hz` | Ethernet UDP (W5500) | `20 MHz` SPI, direct RJ45 | `BEST_EFFORT` | 32 | 250 | Core 1, Prio 5, No Load | Std (`6.8-raspi`), `SCHED_OTHER`, Idle |
| `exp2c_eth_500hz` *(+`-2`)* | Ethernet UDP (W5500) | `20 MHz` SPI, direct RJ45 | `BEST_EFFORT` | 32 | 500 | Core 1, Prio 5, No Load | Std (`6.8-raspi`), `SCHED_OTHER`, Idle |
| `exp2c_wifi_250hz` | Wi-Fi UDP (2.4 GHz) | `WIFI_PS_NONE`, Router | `BEST_EFFORT` | 32 | 250 | Core 1, Prio 5, No Load | Std (`6.8-raspi`), `SCHED_OTHER`, Idle (`wlan0` PS off) |
| `exp3b_eth_core0` | Ethernet UDP (W5500) | `20 MHz` SPI, direct RJ45 | `BEST_EFFORT` | 32 | 50 | **Core 0** (shared w/ SPI/LwIP), Prio 5 | Std (`6.8-raspi`), `SCHED_OTHER`, Idle |
| `exp3b_eth_load_lowprio` | Ethernet UDP (W5500) | `20 MHz` SPI, direct RJ45 | `BEST_EFFORT` | 32 | 50 | Core 1, Prio 5 + **Load (Core 1, Prio 3, 2ms/5ms)** | Std (`6.8-raspi`), `SCHED_OTHER`, Idle |
| `exp3b_eth_load_highprio` | Ethernet UDP (W5500) | `20 MHz` SPI, direct RJ45 | `BEST_EFFORT` | 32 | 50 | Core 1, Prio 5 + **Load (Core 1, Prio 7, 2ms/5ms)** | Std (`6.8-raspi`), `SCHED_OTHER`, Idle |
| `exp3c_eth_40mhz` | Ethernet UDP (W5500) | **`40 MHz` SPI**, direct RJ45 | `BEST_EFFORT` | 32 | 50 | Core 1, Prio 5, No Load | Std (`6.8-raspi`), `SCHED_OTHER`, Idle |
| `exp4_std_idle` | Ethernet UDP (W5500) | `20 MHz` SPI, direct RJ45 | `BEST_EFFORT` | 32 | 250 | Core 1, Prio 5, No Load | Std (`6.8-raspi`), `SCHED_OTHER`, **Idle** |
| `exp4_std_stress_cfs` | Ethernet UDP (W5500) | `20 MHz` SPI, direct RJ45 | `BEST_EFFORT` | 32 | 250 | Core 1, Prio 5, No Load | Std (`6.8-raspi`), `SCHED_OTHER`, **`stress-ng`** (`--cpu 4 --vm 2 --io 2`) |
| `exp4_std_stress_fifo` | Ethernet UDP (W5500) | `20 MHz` SPI, direct RJ45 | `BEST_EFFORT` | 32 | 250 | Core 1, Prio 5, No Load | Std (`6.8-raspi`), **`SCHED_FIFO` (`chrt -f 80`)**, **`stress-ng`** |
| `exp4_rt_idle` | Ethernet UDP (W5500) | `20 MHz` SPI, direct RJ45 | `BEST_EFFORT` | 32 | 250 | Core 1, Prio 5, No Load | **`PREEMPT_RT` (`6.8-raspi-realtime`)**, **`SCHED_FIFO` (80)**, **Idle** |
| `exp4_rt_stress_cfs` | Ethernet UDP (W5500) | `20 MHz` SPI, direct RJ45 | `BEST_EFFORT` | 32 | 250 | Core 1, Prio 5, No Load | **`PREEMPT_RT` (`6.8-raspi-realtime`)**, `SCHED_OTHER`, **`stress-ng`** |
| `exp4_rt_stress_fifo` | Ethernet UDP (W5500) | `20 MHz` SPI, direct RJ45 | `BEST_EFFORT` | 32 | 250 | Core 1, Prio 5, No Load | **`PREEMPT_RT` (`6.8-raspi-realtime`)**, **`SCHED_FIFO` (80)**, **`stress-ng`** |
