#!/usr/bin/env python3
# ============================================================================
# Statistical Aggregation & Figure Generator [CUSTOM]
# Reads all CSV runs in results/, computes loss/percentiles/IQR/StdDev/IPDV,
# exports analysis/summary_table.{csv,md}, and renders 6 300-DPI figures.
# ============================================================================
import os
import glob
import numpy as np
import pandas as pd
import matplotlib
matplotlib.use("Agg")  # Headless backend so plotting works inside WSL2 without X11
import matplotlib.pyplot as plt

RESULTS_DIR = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "results")
PLOTS_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "plots")
OUT_DIR = os.path.dirname(os.path.abspath(__file__))

# Global publication-style matplotlib defaults
plt.rcParams.update({
    "figure.dpi": 150,
    "savefig.dpi": 300,
    "font.size": 10,
    "axes.grid": True,
    "grid.alpha": 0.3,
    "axes.spines.top": False,
    "axes.spines.right": False,
})

# Loads a CSV run, converts valid RTTs from microseconds to ms, and computes IPDV
def load_csv(filename):
    path = os.path.join(RESULTS_DIR, filename)
    if not os.path.exists(path):
        print(f"[WARN] Missing {filename}, skipping")
        return None
    df = pd.read_csv(path)
    total = len(df)
    valid_df = df[df["rtt_us"] >= 0].copy() # Exclude -1 (lost/timed-out packets)
    valid_ms = valid_df["rtt_us"].to_numpy(dtype=float) / 1000.0

    # Consecutive-packet IPDV (RFC 3393 jitter): |RTT[i] - RTT[i-1]| where seq is consecutive
    ipdv_ms = np.array([])
    if len(valid_df) > 1:
        seqs = valid_df["seq"].to_numpy()
        rtts = valid_df["rtt_us"].to_numpy(dtype=float) / 1000.0
        consec = np.diff(seqs) == 1
        if np.any(consec):
            ipdv_ms = np.abs(np.diff(rtts))[consec]

    return {
        "file": filename,
        "total": total,
        "valid_n": len(valid_ms),
        "loss_pct": 100.0 * (total - len(valid_ms)) / total if total > 0 else 100.0,
        "ms": valid_ms,
        "ipdv_ms": ipdv_ms,
    }

# Computes summary row for summary_table.csv / summary_table.md
def compute_stats(label, data):
    ms = data["ms"]
    if len(ms) == 0:
        return None
    q25, q50, q75 = np.percentile(ms, [25, 50, 75])
    return {
        "Experiment": label,
        "File": data["file"],
        "Samples": f"{data['valid_n']}/{data['total']}",
        "Loss (%)": round(data["loss_pct"], 2),
        "Min (ms)": round(float(np.min(ms)), 3),
        "Median (ms)": round(float(q50), 3),
        "Mean (ms)": round(float(np.mean(ms)), 3),
        "p95 (ms)": round(float(np.percentile(ms, 95)), 3),
        "p99 (ms)": round(float(np.percentile(ms, 99)), 3),
        "Max (ms)": round(float(np.max(ms)), 3),
        "IQR (ms)": round(float(q75 - q25), 3),
        "StdDev (ms)": round(float(np.std(ms)), 3),
        "IPDV Mean (ms)": round(float(np.mean(data["ipdv_ms"])), 3) if len(data["ipdv_ms"]) > 0 else 0.0,
    }

# Plots an Empirical Cumulative Distribution Function step curve
def plot_ecdf(ax, vals, label, color=None, linestyle="-"):
    s = np.sort(vals)
    y = np.arange(1, len(s) + 1) / len(s)
    ax.step(s, y, where="post", label=label, color=color, linestyle=linestyle, linewidth=1.8)

# Figure 1: Baseline comparison across UART1 (115.2k, 921.6k), Ethernet W5500, and Wi-Fi
def fig1_transports():
    items = [
        ("UART1\n115.2k", "exp1_uart_115200.csv", "#7f8c8d"),
        ("UART1\n921.6k", "exp1_uart_921600.csv", "#2980b9"),
        ("Ethernet\nW5500", "exp1_eth_20mhz.csv", "#27ae60"),
        ("Wi-Fi\n(PS_NONE)", "exp1_wifi_ps_none.csv", "#e67e22"),
    ]
    loaded = [(lbl, load_csv(fn), col) for lbl, fn, col in items]
    loaded = [(lbl, d, col) for lbl, d, col in loaded if d is not None]
    if not loaded:
        return

    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(12, 4.8))

    bp = ax1.boxplot([d["ms"] for _, d, _ in loaded],
                     patch_artist=True, showfliers=True,
                     flierprops=dict(marker=".", markersize=3, alpha=0.35))
    for patch, (_, _, col) in zip(bp["boxes"], loaded):
        patch.set_facecolor(col)
        patch.set_alpha(0.65)
    for median in bp["medians"]:
        median.set_color("black")
        median.set_linewidth(1.8)
    ax1.set_xticks(range(1, len(loaded) + 1))
    ax1.set_xticklabels([lbl for lbl, _, _ in loaded])
    ax1.set_yscale("log")
    ax1.set_ylabel("Round-Trip Time (ms, log scale)")
    ax1.set_title("Exp 1: RTT Distribution by Transport (50 Hz, 32 B)")

    for lbl, d, col in loaded:
        plot_ecdf(ax2, d["ms"], lbl.replace("\n", " "), color=col)
    ax2.set_xscale("log")
    ax2.set_xlabel("Round-Trip Time (ms, log scale)")
    ax2.set_ylabel("Cumulative Probability (CDF)")
    ax2.set_title("Exp 1: Empirical CDF (Tail Latency Comparison)")
    ax2.axhline(0.95, color="gray", linestyle=":", linewidth=1, label="p95")
    ax2.axhline(0.99, color="black", linestyle="--", linewidth=1, label="p99")
    ax2.legend(loc="lower right", fontsize=8)

    fig.tight_layout()
    fig.savefig(os.path.join(PLOTS_DIR, "fig1_exp1_transports.png"))
    plt.close(fig)

# Figure 2: BEST_EFFORT vs RELIABLE QoS across wired Ethernet and wireless Wi-Fi
def fig2_qos():
    items = [
        ("ETH\nBEST_EFFORT", "exp1_eth_20mhz.csv", "#27ae60"),
        ("ETH\nRELIABLE", "exp2a_eth_reliable.csv", "#1e8449"),
        ("Wi-Fi\nBEST_EFFORT", "exp1_wifi_ps_none.csv", "#e67e22"),
        ("Wi-Fi\nRELIABLE", "exp2a_wifi_reliable.csv", "#d35400"),
    ]
    loaded = [(lbl, load_csv(fn), col) for lbl, fn, col in items]
    loaded = [(lbl, d, col) for lbl, d, col in loaded if d is not None]
    if not loaded:
        return

    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(12, 4.8))

    x = np.arange(len(loaded))
    medians = [np.median(d["ms"]) for _, d, _ in loaded]
    p95s = [np.percentile(d["ms"], 95) for _, d, _ in loaded]
    p99s = [np.percentile(d["ms"], 99) for _, d, _ in loaded]

    w = 0.25
    ax1.bar(x - w, medians, w, label="Median", color="#3498db")
    ax1.bar(x, p95s, w, label="p95", color="#f39c12")
    ax1.bar(x + w, p99s, w, label="p99", color="#c0392b")
    ax1.set_xticks(x)
    ax1.set_xticklabels([lbl for lbl, _, _ in loaded])
    ax1.set_ylabel("Round-Trip Time (ms)")
    ax1.set_title("Exp 2A: BEST_EFFORT vs RELIABLE QoS (50 Hz, 32 B)")
    ax1.legend()

    for lbl, d, col in loaded:
        ls = "--" if "RELIABLE" in lbl else "-"
        plot_ecdf(ax2, d["ms"], lbl.replace("\n", " "), color=col, linestyle=ls)
    ax2.set_xscale("log")
    ax2.set_xlabel("Round-Trip Time (ms, log scale)")
    ax2.set_ylabel("CDF")
    ax2.set_title("Exp 2A: Head-of-Line Blocking Tail in RELIABLE Mode")
    ax2.legend(loc="lower right", fontsize=8)

    fig.tight_layout()
    fig.savefig(os.path.join(PLOTS_DIR, "fig2_exp2a_qos.png"))
    plt.close(fig)

# Figure 3: Payload size scaling (16 B - 512 B) showing the UART vs Ethernet crossover
def fig3_payload():
    series = {
        "UART1 (921.6k)": ("#2980b9", [
            (16, "exp2b_uart_921600_16B.csv"),
            (32, "exp1_uart_921600.csv"),
            (256, "exp2b_uart_921600_256B.csv"),
            (512, "exp2b_uart_921600_512B.csv"),
        ]),
        "Ethernet (W5500)": ("#27ae60", [
            (16, "exp2b_eth_16B.csv"),
            (32, "exp1_eth_20mhz.csv"),
            (256, "exp2b_eth_256B.csv"),
            (512, "exp2b_eth_512B.csv"),
        ]),
        "Wi-Fi (PS_NONE)": ("#e67e22", [
            (32, "exp1_wifi_ps_none.csv"),
            (256, "exp2b_wifi_256B.csv"),
            (512, "exp2b_wifi_512B.csv"),
        ]),
    }

    fig, ax = plt.subplots(figsize=(8.5, 4.8))
    for name, (col, pts) in series.items():
        xs, meds, p05s, p95s = [], [], [], []
        for sz, fn in pts:
            d = load_csv(fn)
            if d is None or len(d["ms"]) == 0:
                continue
            xs.append(sz)
            meds.append(np.median(d["ms"]))
            p05s.append(np.percentile(d["ms"], 5))
            p95s.append(np.percentile(d["ms"], 95))
        if xs:
            ax.plot(xs, meds, marker="o", linewidth=2, color=col, label=f"{name} (median)")
            ax.fill_between(xs, p05s, p95s, color=col, alpha=0.15, label=f"{name} (p5–p95)")

    ax.set_xticks([16, 32, 256, 512])
    ax.set_xlabel("Payload Size (Bytes)")
    ax.set_ylabel("Round-Trip Time (ms)")
    ax.set_title("Exp 2B: Payload Size Scaling (50 Hz, BEST_EFFORT)")
    ax.legend(fontsize=8, ncol=2)

    fig.tight_layout()
    fig.savefig(os.path.join(PLOTS_DIR, "fig3_exp2b_payload.png"))
    plt.close(fig)

# Figure 4: Publish rate sweep (50 Hz - 500 Hz) showing Ethernet 500 Hz bufferbloat & loss
def fig4_rate():
    series = {
        "UART1 (921.6k)": ("#2980b9", [
            (50, "exp1_uart_921600.csv"),
            (100, "exp2c_uart_921600_100hz.csv"),
            (250, "exp2c_uart_921600_250hz.csv"),
            (500, "exp2c_uart_921600_500hz.csv"),
        ]),
        "Ethernet (W5500)": ("#27ae60", [
            (50, "exp1_eth_20mhz.csv"),
            (100, "exp2c_eth_100hz.csv"),
            (250, "exp2c_eth_250hz.csv"),
            (500, "exp2c_eth_500hz.csv"),
        ]),
        "Wi-Fi (PS_NONE)": ("#e67e22", [
            (50, "exp1_wifi_ps_none.csv"),
            (250, "exp2c_wifi_250hz.csv"),
        ]),
    }

    fig, (ax1, ax2) = plt.subplots(2, 1, figsize=(8.5, 6.4), sharex=True)
    for name, (col, pts) in series.items():
        xs, meds, p95s, losses = [], [], [], []
        for hz, fn in pts:
            d = load_csv(fn)
            if d is None or len(d["ms"]) == 0:
                continue
            xs.append(hz)
            meds.append(np.median(d["ms"]))
            p95s.append(np.percentile(d["ms"], 95))
            losses.append(d["loss_pct"])
        if xs:
            ax1.plot(xs, meds, marker="o", linewidth=2, color=col, label=f"{name} median")
            ax1.plot(xs, p95s, marker="^", linestyle="--", linewidth=1.2, color=col, alpha=0.8, label=f"{name} p95")
            ax2.plot(xs, losses, marker="s", linewidth=2, color=col, label=name)

    ax1.set_ylabel("Round-Trip Time (ms)")
    ax1.set_title("Exp 2C: Publish Rate Stress & Saturation Knee (32 B, BEST_EFFORT)")
    ax1.legend(fontsize=8, ncol=2)

    ax2.set_xticks([50, 100, 250, 500])
    ax2.set_xlabel("Publish Rate (Hz)")
    ax2.set_ylabel("Packet Loss (%)")
    ax2.set_ylim(-2, 55)
    ax2.legend(fontsize=8)

    fig.tight_layout()
    fig.savefig(os.path.join(PLOTS_DIR, "fig4_exp2c_rate.png"))
    plt.close(fig)

# Figure 5: Exp 3A (Wi-Fi power save) + Exp 3B/3C (ESP32 FreeRTOS core/prio & SPI speed)
def fig5_exp3_tuning():
    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(13, 4.8))

    w_none = load_csv("exp1_wifi_ps_none.csv")
    w_min = load_csv("exp1_wifi_ps_min.csv")
    if w_none and w_min:
        plot_ecdf(ax1, w_none["ms"], f"PS_NONE (max {np.max(w_none['ms']):.1f} ms)", color="#27ae60")
        plot_ecdf(ax1, w_min["ms"], f"PS_MIN_MODEM (max {np.max(w_min['ms']):.1f} ms)", color="#c0392b", linestyle="--")
        ax1.set_xscale("log")
        ax1.set_xlabel("Round-Trip Time (ms, log scale)")
        ax1.set_ylabel("CDF")
        ax1.set_title("Exp 3A: Wi-Fi Power Save Tail Latency Impact")
        ax1.legend(loc="lower right", fontsize=8)

    eth_items = [
        ("Core 1\n20MHz", "exp1_eth_20mhz.csv"),
        ("Core 1\n40MHz", "exp3c_eth_40mhz.csv"),
        ("Core 0\nShared", "exp3b_eth_core0.csv"),
        ("Core 1\nLoad P3", "exp3b_eth_load_lowprio.csv"),
        ("Core 1\nLoad P7", "exp3b_eth_load_highprio.csv"),
    ]
    loaded = [(lbl, load_csv(fn)) for lbl, fn in eth_items]
    loaded = [(lbl, d) for lbl, d in loaded if d is not None]
    if loaded:
        x = np.arange(len(loaded))
        w = 0.25
        ax2.bar(x - w, [np.median(d["ms"]) for _, d in loaded], w, label="Median", color="#3498db")
        ax2.bar(x, [np.percentile(d["ms"], 95) for _, d in loaded], w, label="p95", color="#f39c12")
        ax2.bar(x + w, [np.percentile(d["ms"], 99) for _, d in loaded], w, label="p99", color="#c0392b")
        ax2.set_xticks(x)
        ax2.set_xticklabels([lbl for lbl, _ in loaded])
        ax2.set_ylabel("Round-Trip Time (ms)")
        ax2.set_title("Exp 3B & 3C: FreeRTOS Core/Priority & SPI Speed (Ethernet)")
        ax2.legend(fontsize=8)

    fig.tight_layout()
    fig.savefig(os.path.join(PLOTS_DIR, "fig5_exp3_rtos_wifi.png"))
    plt.close(fig)

# Figure 6: Exp 4A (cyclictest kernel wakeup) + Exp 4B (Pi 5 scheduling under stress-ng)
def fig6_exp4_preempt_rt():
    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(13.5, 5.0))

    # Left: hardcoded cyclictest measurements recorded under identical stress-ng load
    cores = np.arange(4)
    std_avg = [12, 23, 23, 28]
    std_max = [602, 901, 220, 1016]
    rt_avg = [10, 14, 14, 15]
    rt_max = [98, 127, 102, 117]

    w = 0.35
    b1 = ax1.bar(cores - w/2, std_max, w, label="Standard Linux (Max)", color="#e74c3c", alpha=0.85)
    b2 = ax1.bar(cores + w/2, rt_max, w, label="PREEMPT_RT (Max)", color="#27ae60", alpha=0.85)
    ax1.bar(cores - w/2, std_avg, w, label="Standard Linux (Avg)", color="#7f8c8d", alpha=0.8)
    ax1.bar(cores + w/2, rt_avg, w, label="PREEMPT_RT (Avg)", color="#2ecc71", alpha=0.9)

    for bar in b1:
        h = bar.get_height()
        ax1.text(bar.get_x() + bar.get_width()/2, h + 15, f"{h}", ha="center", va="bottom", fontsize=8)
    for bar in b2:
        h = bar.get_height()
        ax1.text(bar.get_x() + bar.get_width()/2, h + 15, f"{h}", ha="center", va="bottom", fontsize=8)

    ax1.set_xticks(cores)
    ax1.set_xticklabels([f"Core {c}" for c in cores])
    ax1.set_ylabel("Thread Wakeup Latency (us)")
    ax1.set_ylim(0, 1150)
    ax1.set_title("Exp 4A: Pi 5 Kernel Wakeup Latency (cyclictest + stress-ng)")
    ax1.legend(fontsize=8)

    # Right: micro-ROS 250 Hz Ethernet RTT across host configurations
    items = [
        ("Std\nIdle", "exp4_std_idle.csv"),
        ("Std Stress\n(CFS)", "exp4_std_stress_cfs.csv"),
        ("Std Stress\n(FIFO 80)", "exp4_std_stress_fifo.csv"),
        ("RT\nIdle", "exp4_rt_idle.csv"),
        ("RT Stress\n(CFS)", "exp4_rt_stress_cfs.csv"),
        ("RT Stress\n(FIFO 80)", "exp4_rt_stress_fifo.csv"),
    ]
    loaded = [(lbl, load_csv(fn)) for lbl, fn in items]
    loaded = [(lbl, d) for lbl, d in loaded if d is not None]

    if loaded:
        x = np.arange(len(loaded))
        w = 0.25
        medians = [np.median(d["ms"]) for _, d in loaded]
        p95s = [np.percentile(d["ms"], 95) for _, d in loaded]
        p99s = [np.percentile(d["ms"], 99) for _, d in loaded]

        ax2.bar(x - w, medians, w, label="Median", color="#3498db")
        ax2.bar(x, p95s, w, label="p95", color="#f39c12")
        ax2.bar(x + w, p99s, w, label="p99", color="#c0392b")

        for i, (_, d) in enumerate(loaded):
            top = max(medians[i], p95s[i], p99s[i])
            loss_lbl = f"{d['loss_pct']:.1f}%\nloss" if d["loss_pct"] > 0 else "0%\nloss"
            col = "#c0392b" if d["loss_pct"] > 0 else "#27ae60"
            ax2.text(i, top + 0.25, loss_lbl, ha="center", va="bottom", fontsize=7.5, fontweight="bold", color=col)

        ax2.set_xticks(x)
        ax2.set_xticklabels([lbl for lbl, _ in loaded], fontsize=8.5)
        ax2.set_ylabel("Round-Trip Time (ms)")
        ax2.set_ylim(0, max(p99s) * 1.18)
        ax2.set_title("Exp 4B: Host Scheduling Impact (Ethernet 250 Hz, 32 B)")
        ax2.legend(fontsize=8)

    fig.tight_layout()
    fig.savefig(os.path.join(PLOTS_DIR, "fig6_exp4_preempt_rt.png"))
    plt.close(fig)

# Exports full summary statistics across all results/*.csv files
def export_summary_table():
    rows = []
    for path in sorted(glob.glob(os.path.join(RESULTS_DIR, "*.csv"))):
        fn = os.path.basename(path)
        if fn.startswith("test_"):
            continue
        d = load_csv(fn)
        if d:
            st = compute_stats(fn.replace(".csv", ""), d)
            if st:
                rows.append(st)

    df = pd.DataFrame(rows)
    csv_out = os.path.join(OUT_DIR, "summary_table.csv")
    md_out = os.path.join(OUT_DIR, "summary_table.md")
    df.to_csv(csv_out, index=False)

    with open(md_out, "w", encoding="utf-8") as f:
        f.write("# Phase 4 & 5 Summary Statistics (ms)\n\n")
        headers = list(df.columns)
        f.write("| " + " | ".join(headers) + " |\n")
        f.write("| " + " | ".join(["---"] * len(headers)) + " |\n")
        for _, row in df.iterrows():
            f.write("| " + " | ".join(str(row[h]) for h in headers) + " |\n")

    print(f"Exported summary -> {csv_out} & {md_out}")
    print(df.to_string(index=False))

def main():
    os.makedirs(PLOTS_DIR, exist_ok=True)
    export_summary_table()
    fig1_transports()
    fig2_qos()
    fig3_payload()
    fig4_rate()
    fig5_exp3_tuning()
    fig6_exp4_preempt_rt()
    print(f"\nAll plots saved in {PLOTS_DIR}/")

if __name__ == "__main__":
    main()
