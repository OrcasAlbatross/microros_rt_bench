// ============================================================================
// Standard C Libraries
// ============================================================================
#include <stdio.h>   // printf()
#include <string.h>  // memcpy(), memset() 
#include <stdlib.h>  // qsort() for median/p95/p99
#include <errno.h>   // errno, EWOULDBLOCK, EAGAIN for non-blocking socket error checks
#include <fcntl.h>   // fcntl(), O_NONBLOCK to prevent recv() from ever blocking forever

// ============================================================================
// FreeRTOS Headers [FROM: ESP-IDF & micro-ROS ESP-IDF examples]
// ============================================================================
#include "freertos/FreeRTOS.h"     // Core RTOS types and pdMS_TO_TICKS() macro
#include "freertos/task.h"         // xTaskCreatePinnedToCore(), vTaskDelay()
#include "freertos/event_groups.h" // EventGroupHandle_t to synchronize "IP ready" between tasks

// ============================================================================
// ESP-IDF Hardware & Networking Headers [FROM: esp-idf/examples/ethernet/basic, etc]
// ============================================================================
#include "nvs_flash.h"         // Non-Volatile Storage (required by ESP-IDF PHY/netif/Wi-Fi)
#include "esp_event.h"         // Event loop for ETH_EVENT and IP_EVENT callbacks
#include "esp_netif.h"         // ESP-IDF network interface abstraction sitting above LwIP
#include "esp_eth.h"           // ESP-IDF Ethernet driver + W5500 MAC/PHY factories
#include "esp_mac.h"           // esp_read_mac() to derive a unique Ethernet MAC from eFuses
#include "esp_timer.h"         // esp_timer_get_time(): 1-microsecond hardware timer
#include "esp_log.h"           // ESP_LOGI / ESP_LOGW / ESP_LOGE colored serial logging
#include "driver/gpio.h"       // gpio_install_isr_service() needed by W5500 interrupt pin
#include "driver/spi_master.h" // SPI2_HOST bus initialization for talking to the W5500 chip
#include "lwip/sockets.h"      // LwIP BSD sockets: socket(), connect(), select(), send(), recv()

// ============================================================================
// micro-ROS Headers [FROM: micro_ros_espidf_component examples]
// ============================================================================
#include <rcl/rcl.h>                          // Core ROS 2 C client library (nodes, pubs, subs)
#include <rcl/error_handling.h>               // RCL error return types
#include <rclc/rclc.h>                        // Convenience C API (rclc_support_init, etc.)
#include <rclc/executor.h>                    // Executor that dispatches incoming subscription callbacks
#include <rmw_microros/rmw_microros.h>        // rmw_uros_set_custom_transport(), rmw_uros_ping_agent()
#include <std_msgs/msg/u_int8_multi_array.h>  // Generated C struct for std_msgs/msg/UInt8MultiArray

// Tag prefix printed on ESP_LOGx() lines
static const char *TAG = "RT_ETH_BENCH";

// ============================================================================
// Hardware & Network Configuration [Check Waveshare ESP32-S3-ETH schematic]
// ============================================================================
// W5500 Ethernet controller SPI wiring on the Waveshare PCB
#define W5500_MOSI_GPIO  11  // Master Out Slave In
#define W5500_MISO_GPIO  12  // Master In Slave Out
#define W5500_SCLK_GPIO  13  // SPI Clock
#define W5500_CS_GPIO    14  // Chip Select (SCSn)
#define W5500_INT_GPIO   10  // Hardware interrupt from W5500 when RX frames arrive
#define W5500_RST_GPIO   9   // Hardware reset pin for W5500
#define W5500_SPI_MHZ    20  // SPI clock speed (20 MHz)

// Direct point-to-point Ethernet static IP config (ESP32-S3 <-> Pi 5 eth0)
#define ESP_STATIC_IP    "192.168.50.2"
#define ESP_NETMASK      "255.255.255.0"
#define ESP_GATEWAY      "192.168.50.1"
#define AGENT_IP         "192.168.50.1"  // Pi 5 static eth0 IP
#define AGENT_PORT       8888            // micro-ROS Agent UDP port

// ============================================================================
// Benchmark Parameters
// ============================================================================
#define WARMUP_SAMPLES   50              // Initial pings ignored (ARP/cache/DDS warm-up)
#define MEASURED_SAMPLES 500             // Samples included in final statistics
#define TOTAL_SAMPLES    (WARMUP_SAMPLES + MEASURED_SAMPLES)
#define PAYLOAD_BYTES    32              // Total size of UInt8MultiArray payload
#define PERIOD_US        20000           // 20,000 us = 20 ms = 50 Hz publish rate

// Bit 0 in FreeRTOS EventGroup signals "Ethernet IP is configured and link is up"
#define ETH_GOT_IP_BIT   BIT0
static EventGroupHandle_t s_net_events;

// ============================================================================
// SECTION 1: Custom UDP Transport Adapter for micro-ROS
// [PATTERN FROM: micro_ros_espidf_component/examples/int32_publisher_custom_transport]
// (That official example implements these 4 callbacks for UART [open, close, read, write];
//  here we implement the exact same 4 callbacks using LwIP BSD UDP sockets)
// ============================================================================

// User context struct passed to every transport callback via transport->args
typedef struct {
    const char *ip;  // Target Agent IPv4 string
    uint16_t port;   // Target Agent UDP port
    int sock;        // BSD socket file descriptor (-1 when closed)
} udp_transport_args_t;

//-----------------------------------------------------------------------------
// OPEN
// Called once by micro-ROS when initializing the transport
//-----------------------------------------------------------------------------
static bool udp_transport_open(struct uxrCustomTransport *transport)
{
    udp_transport_args_t *args = (udp_transport_args_t *)transport->args;

    // Create a UDP IPv4 socket
    args->sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (args->sock < 0) {
        ESP_LOGE(TAG, "socket() failed: errno=%d", errno);
        return false;
    }

    // Populate destination sockaddr_in structure (Pi 5 Agent IP & port)
    struct sockaddr_in server_addr = {0};
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(args->port);
    if (inet_pton(AF_INET, args->ip, &server_addr.sin_addr) <= 0) {
        close(args->sock);
        args->sock = -1;
        return false;
    }

    // For UDP, connect() doesn't do a handshake; it binds an ephemeral local port,
    // saves the remote peer so we can use send()/recv(), and filters out other IPs
    if (connect(args->sock, (struct sockaddr *)&server_addr, sizeof(server_addr)) < 0) {
        ESP_LOGE(TAG, "connect() failed: errno=%d", errno);
        close(args->sock);
        args->sock = -1;
        return false;
    }

    // Mark socket non-blocking so recv() can never stall if called spuriously
    int flags = fcntl(args->sock, F_GETFL, 0);
    fcntl(args->sock, F_SETFL, flags | O_NONBLOCK);
    return true;
}

//-----------------------------------------------------------------------------
// CLOSE
// Called by micro-ROS when tearing down the transport
//-----------------------------------------------------------------------------

static bool udp_transport_close(struct uxrCustomTransport *transport)
{
    udp_transport_args_t *args = (udp_transport_args_t *)transport->args;
    if (args->sock >= 0) {
        close(args->sock);
        args->sock = -1;
    }
    return true;
}


//-----------------------------------------------------------------------------
// WRITE
// Send 'len' bytes from 'buf' to the Agent; return bytes sent (or 0 + *err=1)
//-----------------------------------------------------------------------------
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

//-----------------------------------------------------------------------------
// READ
// Wait up to 'timeout' ms for data, read up to 'len' bytes into 'buf'
//-----------------------------------------------------------------------------
static size_t udp_transport_read(struct uxrCustomTransport *transport, uint8_t *buf, size_t len, int timeout, uint8_t *err)
{
    udp_transport_args_t *args = (udp_transport_args_t *)transport->args;

    // Prepare file descriptor set for select()
    fd_set readfds;
    FD_ZERO(&readfds);
    FD_SET(args->sock, &readfds);

    // Convert timeout (ms) into seconds + microseconds for select()
    struct timeval tv;
    tv.tv_sec = timeout / 1000;
    tv.tv_usec = (timeout % 1000) * 1000;

    // Sleep FreeRTOS task until a packet arrives OR 'timeout' expires
    int ret = select(args->sock + 1, &readfds, NULL, NULL, &tv);
    if (ret < 0) {
        *err = 1; // Socket error
        return 0;
    }
    if (ret == 0) {
        *err = 0; // Normal timeout (no data yet)—MUST leave *err = 0
        return 0;
    }

    // Data is ready in LwIP buffer: read the UDP datagram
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

// ============================================================================
// SECTION 2: W5500 Ethernet Hardware & Static IP Initialization
// [Inspired by esp-idf/examples/ethernet/basic]
// ============================================================================

// [FROM: esp-idf/examples/ethernet/basic] Runs on link-up / link-down events
static void eth_event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data)
{
    if (event_id == ETHERNET_EVENT_CONNECTED) {
        ESP_LOGI(TAG, "Ethernet Link Up");
    } else if (event_id == ETHERNET_EVENT_DISCONNECTED) {
        ESP_LOGW(TAG, "Ethernet Link Down");
        xEventGroupClearBits(s_net_events, ETH_GOT_IP_BIT); // Clear ready flag if cable unplugged
    }
}

// [FROM: esp-idf/examples/ethernet/basic] Fires once netif has an IP ready (DHCP or static)
static void got_ip_event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data)
{
    ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
    ESP_LOGI(TAG, "Ethernet IP Ready: " IPSTR, IP2STR(&event->ip_info.ip));
    xEventGroupSetBits(s_net_events, ETH_GOT_IP_BIT); // Unblock bench_task waiting for network
}

static void init_w5500_ethernet(void)
{
    // Create the FreeRTOS EventGroup used to signal IP readiness
    s_net_events = xEventGroupCreate();

    // [FROM: esp-idf/examples/ethernet/basic] Initialize TCP/IP stack & default event loop task
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    // Create a default Ethernet network interface (netif)
    esp_netif_config_t netif_cfg = ESP_NETIF_DEFAULT_ETH();
    esp_netif_t *eth_netif = esp_netif_new(&netif_cfg);

    // Install GPIO ISR service (required so W5500 INT pin can trigger interrupts)
    ESP_ERROR_CHECK(gpio_install_isr_service(0));

    // Configure SPI2 bus pins connecting ESP32-S3 to W5500
    spi_bus_config_t buscfg = {
        .miso_io_num = W5500_MISO_GPIO,
        .mosi_io_num = W5500_MOSI_GPIO,
        .sclk_io_num = W5500_SCLK_GPIO,
        .quadwp_io_num = -1, // Not using Quad SPI
        .quadhd_io_num = -1,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &buscfg, SPI_DMA_CH_AUTO));

    // Configure SPI slave device parameters for W5500 (SPI Mode 0, 20 MHz, CS pin)
    spi_device_interface_config_t spi_devcfg = {
        .mode = 0,
        .clock_speed_hz = W5500_SPI_MHZ * 1000 * 1000,
        .spics_io_num = W5500_CS_GPIO,
        .queue_size = 20,
    };

    // Build W5500 driver config (interrupt-driven via W5500_INT_GPIO)
    eth_w5500_config_t w5500_config = ETH_W5500_DEFAULT_CONFIG(SPI2_HOST, &spi_devcfg);
    w5500_config.int_gpio_num = W5500_INT_GPIO;

    // Default MAC & PHY configs + assign W5500 hardware reset pin
    eth_mac_config_t mac_config = ETH_MAC_DEFAULT_CONFIG();
    eth_phy_config_t phy_config = ETH_PHY_DEFAULT_CONFIG();
    phy_config.reset_gpio_num = W5500_RST_GPIO;

    // Instantiate W5500 MAC and internal PHY objects, then install Ethernet driver
    esp_eth_mac_t *mac = esp_eth_mac_new_w5500(&w5500_config, &mac_config);
    esp_eth_phy_t *phy = esp_eth_phy_new_w5500(&phy_config);

    esp_eth_handle_t eth_handle = NULL;
    esp_eth_config_t eth_config = ETH_DEFAULT_CONFIG(mac, phy);
    ESP_ERROR_CHECK(esp_eth_driver_install(&eth_config, &eth_handle));

    // W5500 has no factory EEPROM MAC, so read ESP32-S3's burned-in Ethernet MAC & program it
    uint8_t mac_addr[ETH_ADDR_LEN];
    ESP_ERROR_CHECK(esp_read_mac(mac_addr, ESP_MAC_ETH));
    ESP_ERROR_CHECK(esp_eth_ioctl(eth_handle, ETH_CMD_S_MAC_ADDR, mac_addr));

    // Glue the Ethernet driver handle to the LwIP netif and register event callbacks
    ESP_ERROR_CHECK(esp_netif_attach(eth_netif, esp_eth_new_netif_glue(eth_handle)));
    ESP_ERROR_CHECK(esp_event_handler_register(ETH_EVENT, ESP_EVENT_ANY_ID, &eth_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, &got_ip_event_handler, NULL));

    // [Static IP instead of DHCP] Stop DHCP client (ignore if already stopped)
    esp_err_t ret = esp_netif_dhcpc_stop(eth_netif);
    if (ret != ESP_OK && ret != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) {
        ESP_ERROR_CHECK(ret);
    }
    // Apply 192.168.50.2 / 255.255.255.0 / gw 192.168.50.1
    esp_netif_ip_info_t ip_info = {0};
    esp_netif_str_to_ip4(ESP_STATIC_IP, &ip_info.ip);
    esp_netif_str_to_ip4(ESP_NETMASK, &ip_info.netmask);
    esp_netif_str_to_ip4(ESP_GATEWAY, &ip_info.gw);
    ESP_ERROR_CHECK(esp_netif_set_ip_info(eth_netif, &ip_info));

    // Start the Ethernet state machine (triggers link negotiation & IP_EVENT_ETH_GOT_IP)
    ESP_ERROR_CHECK(esp_eth_start(eth_handle));
}

// ============================================================================
// SECTION 3: RTT Measurement State, Callback & Statistics [CUSTOM]
// ============================================================================
static int64_t s_rtt_us[TOTAL_SAMPLES];           // Pre-allocated SRAM array (-1 = lost/missing)
static uint32_t s_received_count = 0;             // Total echoed packets received
static volatile uint32_t s_last_rx_seq = UINT32_MAX; // Written in callback, read in bench loop

// Called by rclc_executor whenever an echoed message arrives on /rt_pong
static void pong_callback(const void *msgin)
{
    // Stamp t1 FIRST (highest accuracy before touching payload bytes)
    int64_t t1_us = esp_timer_get_time();

    const std_msgs__msg__UInt8MultiArray *msg = (const std_msgs__msg__UInt8MultiArray *)msgin;
    if (msg->data.size < 12) return; // Ignore malformed packets shorter than [seq(4) + t0(8)]

    // Unpack sequence number and original send timestamp using memcpy (alignment-safe)
    uint32_t seq = 0;
    int64_t t0_us = 0;
    memcpy(&seq, &msg->data.data[0], sizeof(uint32_t));
    memcpy(&t0_us, &msg->data.data[4], sizeof(int64_t));

    // Record RTT once per sequence number (both clocks are ESP32-S3's own esp_timer to avoid drift)
    if (seq < TOTAL_SAMPLES && s_rtt_us[seq] < 0) {
        s_rtt_us[seq] = t1_us - t0_us;
        s_received_count++;
        s_last_rx_seq = seq;
    }
}

// Comparator for qsort() on int64_t arrays
static int cmp_int64(const void *a, const void *b)
{
    int64_t va = *(const int64_t *)a;
    int64_t vb = *(const int64_t *)b;
    return (va > vb) - (va < vb);
}

// Compute and print summary statistics AFTER all pings complete (so as to avoid overhead during test)
static void print_summary(void)
{
    static int64_t sorted[MEASURED_SAMPLES];
    int n = 0;
    double sum = 0.0;

    // Skip WARMUP_SAMPLES; copy valid measured RTTs into sorted[]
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

// ============================================================================
// SECTION 4: Main micro-ROS Benchmark Task
// [ROS SETUP FROM: micro_ros_espidf_component/examples/int32_publisher + custom_transport]
// [NOT THE TIMED LOOP]
// ============================================================================
static void bench_task(void *arg)
{
    // Block cleanly (0% CPU) until init_w5500_ethernet() sets ETH_GOT_IP_BIT
    ESP_LOGI(TAG, "Waiting for Ethernet IP...");
    xEventGroupWaitBits(s_net_events, ETH_GOT_IP_BIT, pdFALSE, pdTRUE, portMAX_DELAY);

    // Transport arguments passed to our 4 UDP callbacks
    static udp_transport_args_t udp_args = {
        .ip = AGENT_IP,
        .port = AGENT_PORT,
        .sock = -1,
    };

    // [FROM: micro-ROS custom_transport example] Register our UDP callbacks
    rmw_uros_set_custom_transport(
        false, // false = packet-based (UDP preserves message boundaries; serial/USB need true)
        &udp_args,
        udp_transport_open,
        udp_transport_close,
        udp_transport_write,
        udp_transport_read);

    // Poll until the Pi 5 micro-ROS Agent responds (500 ms timeout, 1 attempt per loop)
    ESP_LOGI(TAG, "Pinging micro-ROS agent at %s:%d...", AGENT_IP, AGENT_PORT);
    while (rmw_uros_ping_agent(500, 1) != RMW_RET_OK) {
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    ESP_LOGI(TAG, "Agent reachable! Initializing ROS 2 node...");

    // [FROM: micro-ROS int32_publisher example] Initialize RCL context and node
    rcl_allocator_t allocator = rcl_get_default_allocator();
    rclc_support_t support;
    rclc_support_init(&support, 0, NULL, &allocator);

    rcl_node_t node;
    rclc_node_init_default(&node, "esp32_rt_bench", "", &support);

    // Create BEST_EFFORT publisher on /rt_ping and subscription on /rt_pong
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

    // [CUSTOM] Static buffers for UInt8MultiArray (required because micro-ROS disables malloc)
    static uint8_t tx_buf[512];
    static uint8_t rx_buf[512];
    memset(tx_buf, 0xAA, sizeof(tx_buf)); // Deterministic padding bytes beyond header

    std_msgs__msg__UInt8MultiArray pub_msg;
    std_msgs__msg__UInt8MultiArray sub_msg;
    std_msgs__msg__UInt8MultiArray__init(&pub_msg);
    std_msgs__msg__UInt8MultiArray__init(&sub_msg);

    pub_msg.data.data = tx_buf;
    pub_msg.data.capacity = sizeof(tx_buf);
    pub_msg.data.size = PAYLOAD_BYTES; // Exact payload length sent over XRCE-DDS

    sub_msg.data.data = rx_buf;
    sub_msg.data.capacity = sizeof(rx_buf);
    sub_msg.data.size = 0;

    // [FROM: micro-ROS subscriber/executor pattern] 1 handle = 1 subscription
    rclc_executor_t executor;
    rclc_executor_init(&executor, &support.context, 1, &allocator);
    rclc_executor_add_subscription(&executor, &sub, &sub_msg, &pong_callback, ON_NEW_DATA);

    // Initialize all sample slots to -1 (marks lost packets if never overwritten)
    for (int i = 0; i < TOTAL_SAMPLES; i++) {
        s_rtt_us[i] = -1;
    }

    // Give the Pi 5 Agent <-> rt_echo_node 1 second to complete DDS topic discovery
    vTaskDelay(pdMS_TO_TICKS(1000));
    ESP_LOGI(TAG, "Starting %d warmup + %d measured pings...", WARMUP_SAMPLES, MEASURED_SAMPLES);

    // [CUSTOM] Periodic Ping-Pong Benchmark Loop (50 Hz)
    int64_t next_tick_us = esp_timer_get_time();
    for (uint32_t seq = 0; seq < TOTAL_SAMPLES; seq++) {
        // Pack [seq, t0_us] right before publishing
        int64_t t0_us = esp_timer_get_time();
        memcpy(&tx_buf[0], &seq, sizeof(uint32_t));
        memcpy(&tx_buf[4], &t0_us, sizeof(int64_t));

        rcl_publish(&pub, &pub_msg, NULL);

        // Wait until next 20 ms period while spinning executor to catch the incoming pong
        next_tick_us += PERIOD_US;
        while (esp_timer_get_time() < next_tick_us) {
            int64_t rem_us = next_tick_us - esp_timer_get_time();
            int wait_ms = (rem_us > 1000) ? 1 : 0; // Block up to 1 ms in select(), or poll if <1 ms left
            rclc_executor_spin_some(&executor, RCL_MS_TO_NS(wait_ms));

            // Once this packet's pong arrives, sleep cleanly until ~1 ms before next period
            if (s_last_rx_seq == seq) {
                int64_t sleep_ms = (next_tick_us - esp_timer_get_time()) / 1000;
                if (sleep_ms > 1) {
                    vTaskDelay(pdMS_TO_TICKS(sleep_ms - 1));
                }
            }
        }
    }

    // Brief drain window in case the last packet is still in flight
    for (int i = 0; i < 20; i++) {
        rclc_executor_spin_some(&executor, RCL_MS_TO_NS(5));
    }

    print_summary();

    // Park task cleanly (app_main tasks must never return in FreeRTOS)
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

// ============================================================================
// SECTION 5: Entry Point
// [FROM: micro_ros_espidf_component examples + Core 1 pinning]
// ============================================================================
void app_main(void)
{
    // [FROM: any ESP-IDF example] Initialize NVS flash (erasing if format changed)
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    // Bring up W5500 Ethernet hardware + LwIP network interface
    init_w5500_ethernet();

    // Spawn micro-ROS task with 8 KB stack, priority 5, pinned to Core 1
    // (isolating it from Core 0 where Ethernet SPI/LwIP interrupts run)
    xTaskCreatePinnedToCore(bench_task, "bench_task", 8192, NULL, 5, NULL, 1);
}
