#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <fcntl.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"

#include "nvs_flash.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_eth.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "lwip/sockets.h"

#include <rcl/rcl.h>
#include <rcl/error_handling.h>
#include <rclc/rclc.h>
#include <rclc/executor.h>
#include <rmw_microros/rmw_microros.h>
#include <std_msgs/msg/u_int8_multi_array.h>

static const char *TAG = "RT_ETH_BENCH";

// Verified Waveshare ESP32-S3-ETH / ESP32-S3-POE-ETH W5500 pins
#define W5500_MOSI_GPIO  11
#define W5500_MISO_GPIO  12
#define W5500_SCLK_GPIO  13
#define W5500_CS_GPIO    14
#define W5500_INT_GPIO   10
#define W5500_RST_GPIO   9
#define W5500_SPI_MHZ    20

// Network configuration (direct Ethernet cable to Raspberry Pi 5)
#define ESP_STATIC_IP    "192.168.50.2"
#define ESP_NETMASK      "255.255.255.0"
#define ESP_GATEWAY      "192.168.50.1"
#define AGENT_IP         "192.168.50.1"
#define AGENT_PORT       8888

// Benchmark parameters
#define WARMUP_SAMPLES   50
#define MEASURED_SAMPLES 500
#define TOTAL_SAMPLES    (WARMUP_SAMPLES + MEASURED_SAMPLES)
#define PAYLOAD_BYTES    32
#define PERIOD_US        20000  // 50 Hz (20 ms)

#define ETH_GOT_IP_BIT   BIT0
static EventGroupHandle_t s_net_events;

// -------------------- Custom UDP Transport --------------------
typedef struct {
    const char *ip;
    uint16_t port;
    int sock;
} udp_transport_args_t;

static bool udp_transport_open(struct uxrCustomTransport *transport)
{
    udp_transport_args_t *args = (udp_transport_args_t *)transport->args;
    args->sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (args->sock < 0) {
        ESP_LOGE(TAG, "socket() failed: errno=%d", errno);
        return false;
    }

    struct sockaddr_in server_addr = {0};
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(args->port);
    if (inet_pton(AF_INET, args->ip, &server_addr.sin_addr) <= 0) {
        close(args->sock);
        args->sock = -1;
        return false;
    }

    if (connect(args->sock, (struct sockaddr *)&server_addr, sizeof(server_addr)) < 0) {
        ESP_LOGE(TAG, "connect() failed: errno=%d", errno);
        close(args->sock);
        args->sock = -1;
        return false;
    }

    int flags = fcntl(args->sock, F_GETFL, 0);
    fcntl(args->sock, F_SETFL, flags | O_NONBLOCK);
    return true;
}

static bool udp_transport_close(struct uxrCustomTransport *transport)
{
    udp_transport_args_t *args = (udp_transport_args_t *)transport->args;
    if (args->sock >= 0) {
        close(args->sock);
        args->sock = -1;
    }
    return true;
}

static size_t udp_transport_write(struct uxrCustomTransport *transport, const uint8_t *buf, size_t len, uint8_t *err)
{
    udp_transport_args_t *args = (udp_transport_args_t *)transport->args;
    ssize_t sent = send(args->sock, buf, len, 0);
    if (sent < 0) {
        *err = 1;
        return 0;
    }
    *err = 0;
    return (size_t)sent;
}

static size_t udp_transport_read(struct uxrCustomTransport *transport, uint8_t *buf, size_t len, int timeout, uint8_t *err)
{
    udp_transport_args_t *args = (udp_transport_args_t *)transport->args;

    fd_set readfds;
    FD_ZERO(&readfds);
    FD_SET(args->sock, &readfds);

    struct timeval tv;
    tv.tv_sec = timeout / 1000;
    tv.tv_usec = (timeout % 1000) * 1000;

    int ret = select(args->sock + 1, &readfds, NULL, NULL, &tv);
    if (ret < 0) {
        *err = 1;
        return 0;
    }
    if (ret == 0) {
        *err = 0;
        return 0;
    }

    ssize_t recvd = recv(args->sock, buf, len, 0);
    if (recvd < 0) {
        if (errno == EWOULDBLOCK || errno == EAGAIN) {
            *err = 0;
            return 0;
        }
        *err = 1;
        return 0;
    }
    *err = 0;
    return (size_t)recvd;
}

// -------------------- W5500 Ethernet Init --------------------
static void eth_event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data)
{
    if (event_id == ETHERNET_EVENT_CONNECTED) {
        ESP_LOGI(TAG, "Ethernet Link Up");
    } else if (event_id == ETHERNET_EVENT_DISCONNECTED) {
        ESP_LOGW(TAG, "Ethernet Link Down");
        xEventGroupClearBits(s_net_events, ETH_GOT_IP_BIT);
    }
}

static void got_ip_event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data)
{
    ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
    ESP_LOGI(TAG, "Ethernet IP Ready: " IPSTR, IP2STR(&event->ip_info.ip));
    xEventGroupSetBits(s_net_events, ETH_GOT_IP_BIT);
}

static void init_w5500_ethernet(void)
{
    s_net_events = xEventGroupCreate();

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    esp_netif_config_t netif_cfg = ESP_NETIF_DEFAULT_ETH();
    esp_netif_t *eth_netif = esp_netif_new(&netif_cfg);

    ESP_ERROR_CHECK(gpio_install_isr_service(0));

    spi_bus_config_t buscfg = {
        .miso_io_num = W5500_MISO_GPIO,
        .mosi_io_num = W5500_MOSI_GPIO,
        .sclk_io_num = W5500_SCLK_GPIO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &buscfg, SPI_DMA_CH_AUTO));

    spi_device_interface_config_t spi_devcfg = {
        .mode = 0,
        .clock_speed_hz = W5500_SPI_MHZ * 1000 * 1000,
        .spics_io_num = W5500_CS_GPIO,
        .queue_size = 20,
    };

    eth_w5500_config_t w5500_config = ETH_W5500_DEFAULT_CONFIG(SPI2_HOST, &spi_devcfg);
    w5500_config.int_gpio_num = W5500_INT_GPIO;

    eth_mac_config_t mac_config = ETH_MAC_DEFAULT_CONFIG();
    eth_phy_config_t phy_config = ETH_PHY_DEFAULT_CONFIG();
    phy_config.reset_gpio_num = W5500_RST_GPIO;

    esp_eth_mac_t *mac = esp_eth_mac_new_w5500(&w5500_config, &mac_config);
    esp_eth_phy_t *phy = esp_eth_phy_new_w5500(&phy_config);

    esp_eth_handle_t eth_handle = NULL;
    esp_eth_config_t eth_config = ETH_DEFAULT_CONFIG(mac, phy);
    ESP_ERROR_CHECK(esp_eth_driver_install(&eth_config, &eth_handle));

    uint8_t mac_addr[ETH_ADDR_LEN];
    ESP_ERROR_CHECK(esp_read_mac(mac_addr, ESP_MAC_ETH));
    ESP_ERROR_CHECK(esp_eth_ioctl(eth_handle, ETH_CMD_S_MAC_ADDR, mac_addr));

    ESP_ERROR_CHECK(esp_netif_attach(eth_netif, esp_eth_new_netif_glue(eth_handle)));
    ESP_ERROR_CHECK(esp_event_handler_register(ETH_EVENT, ESP_EVENT_ANY_ID, &eth_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, &got_ip_event_handler, NULL));

    esp_err_t ret = esp_netif_dhcpc_stop(eth_netif);
    if (ret != ESP_OK && ret != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) {
        ESP_ERROR_CHECK(ret);
    }
    esp_netif_ip_info_t ip_info = {0};
    esp_netif_str_to_ip4(ESP_STATIC_IP, &ip_info.ip);
    esp_netif_str_to_ip4(ESP_NETMASK, &ip_info.netmask);
    esp_netif_str_to_ip4(ESP_GATEWAY, &ip_info.gw);
    ESP_ERROR_CHECK(esp_netif_set_ip_info(eth_netif, &ip_info));

    ESP_ERROR_CHECK(esp_eth_start(eth_handle));
}

// -------------------- RTT Measurement State --------------------
static int64_t s_rtt_us[TOTAL_SAMPLES];
static uint32_t s_received_count = 0;
static volatile uint32_t s_last_rx_seq = UINT32_MAX;

static void pong_callback(const void *msgin)
{
    int64_t t1_us = esp_timer_get_time();
    const std_msgs__msg__UInt8MultiArray *msg = (const std_msgs__msg__UInt8MultiArray *)msgin;
    if (msg->data.size < 12) return;

    uint32_t seq = 0;
    int64_t t0_us = 0;
    memcpy(&seq, &msg->data.data[0], sizeof(uint32_t));
    memcpy(&t0_us, &msg->data.data[4], sizeof(int64_t));

    if (seq < TOTAL_SAMPLES && s_rtt_us[seq] < 0) {
        s_rtt_us[seq] = t1_us - t0_us;
        s_received_count++;
        s_last_rx_seq = seq;
    }
}

static int cmp_int64(const void *a, const void *b)
{
    int64_t va = *(const int64_t *)a;
    int64_t vb = *(const int64_t *)b;
    return (va > vb) - (va < vb);
}

static void print_summary(void)
{
    static int64_t sorted[MEASURED_SAMPLES];
    int n = 0;
    double sum = 0.0;

    for (int i = WARMUP_SAMPLES; i < TOTAL_SAMPLES; i++) {
        if (s_rtt_us[i] >= 0) {
            sorted[n++] = s_rtt_us[i];
            sum += (double)s_rtt_us[i];
        }
    }

    if (n == 0) {
        ESP_LOGE(TAG, "No measured samples received! Is rt_echo_node running on Pi 5?");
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

    printf("\n=== Ethernet W5500 RTT Results (%d/%d samples, %.2f%% loss, %d B @ %d Hz) ===\n",
           n, MEASURED_SAMPLES, loss_pct, PAYLOAD_BYTES, 1000000 / PERIOD_US);
    printf("min: %lld us | median: %lld us | mean: %.1f us | p95: %lld us | p99: %lld us | max: %lld us\n",
           min_v, med_v, mean_v, p95_v, p99_v, max_v);
}

static void bench_task(void *arg)
{
    ESP_LOGI(TAG, "Waiting for Ethernet IP...");
    xEventGroupWaitBits(s_net_events, ETH_GOT_IP_BIT, pdFALSE, pdTRUE, portMAX_DELAY);

    static udp_transport_args_t udp_args = {
        .ip = AGENT_IP,
        .port = AGENT_PORT,
        .sock = -1,
    };

    rmw_uros_set_custom_transport(
        false, // UDP is packet-framed already
        &udp_args,
        udp_transport_open,
        udp_transport_close,
        udp_transport_write,
        udp_transport_read);

    ESP_LOGI(TAG, "Pinging micro-ROS agent at %s:%d...", AGENT_IP, AGENT_PORT);
    while (rmw_uros_ping_agent(500, 1) != RMW_RET_OK) {
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    ESP_LOGI(TAG, "Agent reachable! Initializing ROS 2 node...");

    rcl_allocator_t allocator = rcl_get_default_allocator();
    rclc_support_t support;
    rclc_support_init(&support, 0, NULL, &allocator);

    rcl_node_t node;
    rclc_node_init_default(&node, "esp32_rt_bench", "", &support);

    rcl_publisher_t pub;
    rclc_publisher_init_best_effort(
        &pub, &node,
        ROSIDL_GET_MSG_TYPE_SUPPORT(std_msgs, msg, UInt8MultiArray),
        "/rt_ping");

    rcl_subscription_t sub;
    rclc_subscription_init_best_effort(
        &sub, &node,
        ROSIDL_GET_MSG_TYPE_SUPPORT(std_msgs, msg, UInt8MultiArray),
        "/rt_pong");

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

    rclc_executor_t executor;
    rclc_executor_init(&executor, &support.context, 1, &allocator);
    rclc_executor_add_subscription(&executor, &sub, &sub_msg, &pong_callback, ON_NEW_DATA);

    for (int i = 0; i < TOTAL_SAMPLES; i++) {
        s_rtt_us[i] = -1;
    }

    // Small settle delay for DDS discovery between Agent and Pi 5 rt_echo_node
    vTaskDelay(pdMS_TO_TICKS(1000));
    ESP_LOGI(TAG, "Starting %d warmup + %d measured pings...", WARMUP_SAMPLES, MEASURED_SAMPLES);

    int64_t next_tick_us = esp_timer_get_time();
    for (uint32_t seq = 0; seq < TOTAL_SAMPLES; seq++) {
        int64_t t0_us = esp_timer_get_time();
        memcpy(&tx_buf[0], &seq, sizeof(uint32_t));
        memcpy(&tx_buf[4], &t0_us, sizeof(int64_t));

        rcl_publish(&pub, &pub_msg, NULL);

        next_tick_us += PERIOD_US;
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

    // Drain any late trailing pong
    for (int i = 0; i < 20; i++) {
        rclc_executor_spin_some(&executor, RCL_MS_TO_NS(5));
    }

    print_summary();

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

void app_main(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    init_w5500_ethernet();
    xTaskCreatePinnedToCore(bench_task, "bench_task", 8192, NULL, 5, NULL, 1);
}
