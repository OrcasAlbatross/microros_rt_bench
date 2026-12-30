#!/usr/bin/env python3
# ============================================================================
# Serial CSV Capture Utility [CUSTOM]
# Listens on the ESP32-S3 USB-Serial/JTAG port (/dev/ttyACM0), echoes live
# boot/summary logs to stdout, and extracts lines between CSV_START and CSV_END
# into a clean CSV file without adding any logging overhead during measurement.
# ============================================================================
import argparse
import os
import sys
import time
import serial  # pyserial (preinstalled in ESP-IDF's Python environment)

def main():
    parser = argparse.ArgumentParser(description="Capture micro-ROS benchmark CSV from ESP32-S3")
    parser.add_argument("output_csv", help="Path to output CSV file (e.g., results/exp1_uart_921600.csv)")
    parser.add_argument("-p", "--port", default="/dev/ttyACM0", help="Serial port (default: /dev/ttyACM0)")
    parser.add_argument("-b", "--baud", type=int, default=115200, help="Monitor baud (default: 115200)")
    parser.add_argument("--reset", action="store_true", help="Pulse RTS to reset ESP32-S3 automatically")
    args = parser.parse_args()

    # Ensure output directory (e.g., results/) exists
    os.makedirs(os.path.dirname(os.path.abspath(args.output_csv)), exist_ok=True)

    with serial.Serial(args.port, args.baud, timeout=1.0) as ser:
        # Optional hardware reset pulse via USB-Serial/JTAG RTS line
        if args.reset:
            ser.dtr = False
            ser.rts = True
            time.sleep(0.1)
            ser.rts = False

        print(f"[capture] Listening on {args.port} -> {args.output_csv} (press RESET on ESP32 if needed)")
        capturing = False
        rows = []

        while True:
            raw = ser.readline()
            if not raw:
                continue
            line = raw.decode("utf-8", errors="replace").rstrip("\r\n")

            # State machine: buffer lines only between CSV_START and CSV_END markers
            if line == "CSV_START":
                capturing = True
                rows = []
                print("[capture] Receiving CSV data...")
                continue
            elif line == "CSV_END":
                with open(args.output_csv, "w", encoding="utf-8") as f:
                    f.write("\n".join(rows) + "\n")
                print(f"[capture] Saved {max(0, len(rows) - 1)} samples to {args.output_csv}")
                break

            if capturing:
                rows.append(line)
            else:
                print(line)

if __name__ == "__main__":
    main()
