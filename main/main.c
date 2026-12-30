// ============================================================================
// micro-ROS Real-Time Benchmark Firmware (ESP32-S3 + FreeRTOS)
// [ROS SETUP FROM: micro_ros_espidf_component examples (int32_publisher + custom_transport)]
// [CUSTOM]: Modular transport selection (ETH/Wi-Fi/UART), SRAM RTT buffering,
//           percentile & CSV output, FreeRTOS core/priority & CPU load testing.
// ============================================================================
#include <stdio.h>   // printf(), snprintf() for final summary & CSV dump
#include <string.h>  // memcpy(), memset() for alignment-safe payload packing
#include <stdlib.h>  // malloc(), free(), qsort() for RTT array & percentiles

#include "freertos/FreeRTOS.h"     // Core RTOS types & pdMS_TO_TICKS()
#include "freertos/task.h"         // xTaskCreatePinnedToCore(), vTaskDelay()
#include "freertos/event_groups.h" // EventGroupHandle_t to wait for Ethernet/Wi-Fi IP

#include "nvs_flash.h"   // NVS storage (required by Wi-Fi / PHY calibration)
#include "esp_timer.h"   // esp_timer_get_time(): 1 us monotonic hardware timer
#include "esp_log.h"     // ESP_LOGI / ESP_LOGE
#include "esp_rom_sys.h" // esp_rom_delay_us(): deterministic busy-spin for CPU load task

// [FROM: micro_ros_espidf_component examples]
#include <rcl/rcl.h>
#include <rcl/error_handling.h>
#include <rclc/rclc.h>
#include <rclc/executor.h>
#include <rmw_microros/rmw_microros.h>
#include <std_msgs/msg/u_int8_multi_array.h>

#include "bench_net.h"

static const char *TAG = "RT_BENCH";
// Shared with net_w5500.c / net_wifi.c to signal NET_GOT_IP_BIT
EventGroupHandle_t g_net_events = NULL;

// Experiment parameters populated from sdkconfig.h (via idf.py menuconfig)
#define WARMUP_SAMPLES   CONFIG_BENCH_WARMUP_SAMPLES
#define MEASURED_SAMPLES CONFIG_BENCH_MEASURED_SAMPLES
#define TOTAL_SAMPLES    (WARMUP_SAMPLES + MEASURED_SAMPLES)
#define PAYLOAD_BYTES    CONFIG_BENCH_PAYLOAD_BYTES
#define PERIOD_US        (1000000 / CONFIG_BENCH_RATE_HZ)

// RTT sample storage (-1 marks lost packets), latest sequence received, and stress flag
static int64_t *s_rtt_us = NULL;
static volatile uint32_t s_last_rx_seq = UINT32_MAX;
static volatile bool s_bench_running = false;

// [CUSTOM] Executor callback invoked on /rt_pong arrival: stamps t1 and stores (t1 - t0)
static void pong_callback(const void *msgin)
{
    // Stamp t1 immediately using the same ESP32-S3 clock that stamped t0 (zero drift)
    int64_t t1_us = esp_timer_get_time();
    const std_msgs__msg__UInt8MultiArray *msg = (const std_msgs__msg__UInt8MultiArray *)msgin;
    if (msg->data.size < 12) return; // Require at least [seq(4B) + t0_us(8B)]

    uint32_t seq = 0;
    int64_t t0_us = 0;
    memcpy(&seq, &msg->data.data[0], sizeof(uint32_t));
    memcpy(&t0_us, &msg->data.data[4], sizeof(int64_t));

    // Store only the first valid arrival for each sequence number
    if (seq < (uint32_t)TOTAL_SAMPLES && s_rtt_us[seq] < 0) {
        s_rtt_us[seq] = t1_us - t0_us;
        s_last_rx_seq = seq;
    }
}

// Comparator for qsort() over int64_t RTT values
static int cmp_int64(const void *a, const void *b)
{
    int64_t va = *(const int64_t *)a;
    int64_t vb = *(const int64_t *)b;
    return (va > vb) - (va < vb);
}

// Returns a human-readable label for the active Kconfig transport
static const char *get_transport_label(void)
{
#if defined(CONFIG_BENCH_TRANSPORT_ETH)
    return "Ethernet W5500";
#elif defined(CONFIG_BENCH_TRANSPORT_WIFI)
    #ifdef CONFIG_BENCH_WIFI_DISABLE_PS
        return "Wi-Fi UDP (PS_NONE)";
    #else
        return "Wi-Fi UDP (PS_MIN_MODEM)";
    #endif
#elif defined(CONFIG_BENCH_TRANSPORT_UART)
    static char uart_label[32];
    snprintf(uart_label, sizeof(uart_label), "UART1 (%d baud)", CONFIG_BENCH_UART_BAUD);
    return uart_label;
#else
    return "Unknown";
#endif
}

// [CUSTOM] Computes summary percentiles and prints CSV_START..CSV_END AFTER run completes
static void print_results(void)
{
    int64_t *sorted = malloc(sizeof(int64_t) * MEASURED_SAMPLES);
    if (!sorted) {
        ESP_LOGE(TAG, "Failed to allocate sort buffer");
        return;
    }

    // Collect only measured samples (excluding initial WARMUP_SAMPLES)
    int n = 0;
    double sum = 0.0;
    for (int i = WARMUP_SAMPLES; i < TOTAL_SAMPLES; i++) {
        if (s_rtt_us[i] >= 0) {
            sorted[n++] = s_rtt_us[i];
            sum += (double)s_rtt_us[i];
        }
    }

    if (n == 0) {
        ESP_LOGE(TAG, "No measured samples received! Check Agent & rt_echo_node QoS.");
        free(sorted);
        return;
    }

    qsort(sorted, n, sizeof(int64_t), cmp_int64);
    int64_t min_v = sorted[0];
    int64_t med_v = sorted[n / 2];
    int64_t p95_v = sorted[(int)(0.95 * (n - 1))];
    int64_t p99_v = sorted[(int)(0.99 * (n - 1))];
    int64_t max_v = sorted[n - 1];
    double mean_v = sum / n;
    double loss_pct = 100.0 * (MEASURED_SAMPLES - n) / MEASURED_SAMPLES;

#ifdef CONFIG_BENCH_QOS_RELIABLE
    const char *qos_str = "RELIABLE";
#else
    const char *qos_str = "BEST_EFFORT";
#endif

    printf("\n=== %s | %s | %d/%d samples (%.2f%% loss) | %d B @ %d Hz | Core %d Prio %d ===\n",
           get_transport_label(), qos_str, n, MEASURED_SAMPLES, loss_pct,
           PAYLOAD_BYTES, CONFIG_BENCH_RATE_HZ, CONFIG_BENCH_TASK_CORE, CONFIG_BENCH_TASK_PRIORITY);
    printf("min: %lld us | median: %lld us | mean: %.1f us | p95: %lld us | p99: %lld us | max: %lld us\n",
           min_v, med_v, mean_v, p95_v, p99_v, max_v);

#ifdef CONFIG_BENCH_PRINT_CSV
    // Stream raw samples for capture_run.py (zero I/O overhead during the benchmark itself)
    printf("CSV_START\n");
    printf("seq,rtt_us\n");
    for (int i = WARMUP_SAMPLES; i < TOTAL_SAMPLES; i++) {
        printf("%d,%lld\n", i, s_rtt_us[i]);
    }
    printf("CSV_END\n");
#endif

    free(sorted);
}

// [CUSTOM: Exp 3B] Optional competing FreeRTOS task to test priority preemption
#ifdef CONFIG_BENCH_LOAD_ENABLE
static void cpu_load_task(void *arg)
{
    while (!s_bench_running) {
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    ESP_LOGI(TAG, "CPU load task active on Core %d (prio %d, %d us spin / %d ms sleep)",
             CONFIG_BENCH_LOAD_CORE, CONFIG_BENCH_LOAD_PRIORITY,
             CONFIG_BENCH_LOAD_BUSY_US, CONFIG_BENCH_LOAD_SLEEP_MS);

    while (s_bench_running) {
        esp_rom_delay_us(CONFIG_BENCH_LOAD_BUSY_US); // Holds CPU without yielding
        vTaskDelay(pdMS_TO_TICKS(CONFIG_BENCH_LOAD_SLEEP_MS));
    }
    vTaskDelete(NULL);
}
#endif

// Main micro-ROS benchmark FreeRTOS task
static void bench_task(void *arg)
{
    // Allocate RTT buffer once before real-time loop; -1 marks missing/lost packets
    s_rtt_us = malloc(sizeof(int64_t) * TOTAL_SAMPLES);
    if (!s_rtt_us) {
        ESP_LOGE(TAG, "Failed to allocate RTT array");
        vTaskDelete(NULL);
        return;
    }
    for (int i = 0; i < TOTAL_SAMPLES; i++) {
        s_rtt_us[i] = -1;
    }

    // [FROM: micro-ROS custom_transport pattern] Register selected transport callbacks
#if defined(CONFIG_BENCH_TRANSPORT_UART)
    static uart_transport_args_t uart_args = {
        .port      = UART_NUM_1,
        .tx_gpio   = CONFIG_BENCH_UART_TX_GPIO,
        .rx_gpio   = CONFIG_BENCH_UART_RX_GPIO,
        .baud_rate = CONFIG_BENCH_UART_BAUD,
    };

    rmw_uros_set_custom_transport(
        true, // Serial streams require HDLC-style framing
        &uart_args,
        uart_transport_open,
        uart_transport_close,
        uart_transport_write,
        uart_transport_read);

    ESP_LOGI(TAG, "Pinging micro-ROS agent over %s...", get_transport_label());
#else
    ESP_LOGI(TAG, "Waiting for network IP (%s)...", get_transport_label());
    xEventGroupWaitBits(g_net_events, NET_GOT_IP_BIT, pdFALSE, pdTRUE, portMAX_DELAY);

    static udp_transport_args_t udp_args = {
        .ip   = CONFIG_BENCH_AGENT_IP,
        .port = CONFIG_BENCH_AGENT_PORT,
        .sock = -1,
    };

    rmw_uros_set_custom_transport(
        false, // UDP preserves datagram boundaries (no stream framing needed)
        &udp_args,
        udp_transport_open,
        udp_transport_close,
        udp_transport_write,
        udp_transport_read);

    ESP_LOGI(TAG, "Pinging micro-ROS agent at %s:%d...", CONFIG_BENCH_AGENT_IP, CONFIG_BENCH_AGENT_PORT);
#endif

    // Wait until Pi 5 micro-ROS Agent replies to XRCE ping
    while (rmw_uros_ping_agent(500, 1) != RMW_RET_OK) {
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    ESP_LOGI(TAG, "Agent reachable! Initializing ROS 2 node...");

    // [FROM: micro-ROS int32_publisher / subscriber examples] Init RCL, node, pub, sub
    rcl_allocator_t allocator = rcl_get_default_allocator();
    rclc_support_t support;
    rclc_support_init(&support, 0, NULL, &allocator);

    rcl_node_t node;
    rclc_node_init_default(&node, "esp32_rt_bench", "", &support);

    rcl_publisher_t pub;
    rcl_subscription_t sub;
#ifdef CONFIG_BENCH_QOS_RELIABLE
    // RELIABLE QoS uses XRCE-DDS heartbeats & ACKNACKs
    rclc_publisher_init_default(
        &pub, &node,
        ROSIDL_GET_MSG_TYPE_SUPPORT(std_msgs, msg, UInt8MultiArray),
        "/rt_ping");
    rclc_subscription_init_default(
        &sub, &node,
        ROSIDL_GET_MSG_TYPE_SUPPORT(std_msgs, msg, UInt8MultiArray),
        "/rt_pong");
#else
    // BEST_EFFORT QoS (fire-and-forget, lowest jitter)
    rclc_publisher_init_best_effort(
        &pub, &node,
        ROSIDL_GET_MSG_TYPE_SUPPORT(std_msgs, msg, UInt8MultiArray),
        "/rt_ping");
    rclc_subscription_init_best_effort(
        &sub, &node,
        ROSIDL_GET_MSG_TYPE_SUPPORT(std_msgs, msg, UInt8MultiArray),
        "/rt_pong");
#endif

    // [CUSTOM] Static payload buffers (micro-ROS disables dynamic malloc in rcutils)
    static uint8_t tx_buf[512];
    static uint8_t rx_buf[512];
    memset(tx_buf, 0xAA, sizeof(tx_buf));

    std_msgs__msg__UInt8MultiArray pub_msg;
    std_msgs__msg__UInt8MultiArray sub_msg;
    std_msgs__msg__UInt8MultiArray__init(&pub_msg);
    std_msgs__msg__UInt8MultiArray__init(&sub_msg);

    pub_msg.data.data = tx_buf;
    pub_msg.data.capacity = sizeof(tx_buf);
    pub_msg.data.size = PAYLOAD_BYTES;

    sub_msg.data.data = rx_buf;
    sub_msg.data.capacity = sizeof(rx_buf);
    sub_msg.data.size = 0;

    // [FROM: micro-ROS executor example] Attach /rt_pong callback
    rclc_executor_t executor;
    rclc_executor_init(&executor, &support.context, 1, &allocator);
    rclc_executor_add_subscription(&executor, &sub, &sub_msg, &pong_callback, ON_NEW_DATA);

    // Allow FastDDS discovery between Agent and Pi 5 rt_echo_node to settle
    vTaskDelay(pdMS_TO_TICKS(1000));
    ESP_LOGI(TAG, "Starting %d warmup + %d measured pings (%s)...",
             WARMUP_SAMPLES, MEASURED_SAMPLES, get_transport_label());

    // [CUSTOM] Periodic Ping-Pong Benchmark Loop
    s_bench_running = true;
    int64_t next_tick_us = esp_timer_get_time();

    for (uint32_t seq = 0; seq < (uint32_t)TOTAL_SAMPLES; seq++) {
        // Pack [seq (4B), t0_us (8B)] immediately before publish
        int64_t t0_us = esp_timer_get_time();
        memcpy(&tx_buf[0], &seq, sizeof(uint32_t));
        memcpy(&tx_buf[4], &t0_us, sizeof(int64_t));

        rcl_publish(&pub, &pub_msg, NULL);

        next_tick_us += PERIOD_US;
        int64_t now = esp_timer_get_time();
        if (next_tick_us < now - PERIOD_US) {
            next_tick_us = now; // Prevent burst catch-up after long stall
        }

        // Spin executor until next period; sleep once current seq echo returns
        while (esp_timer_get_time() < next_tick_us) {
            int64_t rem_us = next_tick_us - esp_timer_get_time();
            int wait_ms = (rem_us > 1000) ? 1 : 0;
            rclc_executor_spin_some(&executor, RCL_MS_TO_NS(wait_ms));
            if (s_last_rx_seq == seq) {
                int64_t sleep_ms = (next_tick_us - esp_timer_get_time()) / 1000;
                if (sleep_ms > 1) {
                    vTaskDelay(pdMS_TO_TICKS(sleep_ms - 1));
                }
            }
        }
    }

    // Drain any late in-flight packets (100 ms window)
    for (int i = 0; i < 20; i++) {
        rclc_executor_spin_some(&executor, RCL_MS_TO_NS(5));
    }
    s_bench_running = false;

    // [CUSTOM] Cleanly delete XRCE-DDS session so the Agent drops proxy endpoints
    rclc_executor_fini(&executor);
    rcl_ret_t rc;
    rc = rcl_publisher_fini(&pub, &node); (void)rc;
    rc = rcl_subscription_fini(&sub, &node); (void)rc;
    rc = rcl_node_fini(&node); (void)rc;
    rclc_support_fini(&support);

    print_results();
    free(s_rtt_us);

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

void app_main(void)
{
    // [FROM: standard ESP-IDF examples] Initialize Non-Volatile Storage
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    // Initialize selected network interface (UART requires no pre-init here)
#if defined(CONFIG_BENCH_TRANSPORT_ETH)
    net_w5500_init();
#elif defined(CONFIG_BENCH_TRANSPORT_WIFI)
    net_wifi_init();
#endif

    // Optional competing FreeRTOS task for priority/preemption tests
#ifdef CONFIG_BENCH_LOAD_ENABLE
    xTaskCreatePinnedToCore(cpu_load_task, "cpu_load", 2048, NULL,
                            CONFIG_BENCH_LOAD_PRIORITY, NULL, CONFIG_BENCH_LOAD_CORE);
#endif

    // Spawn micro-ROS benchmark task with 8 KB stack & configurable core/priority
    xTaskCreatePinnedToCore(bench_task, "bench_task", 8192, NULL,
                            CONFIG_BENCH_TASK_PRIORITY, NULL, CONFIG_BENCH_TASK_CORE);
}
