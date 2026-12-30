// ============================================================================
// W5500 SPI Ethernet Bring-Up & Static IP Configuration
// [FROM: esp-idf/examples/ethernet/basic (W5500 SPI Ethernet branch)]
// [CUSTOM]: Waveshare ESP32-S3-ETH schematic GPIO mapping + static IP override
//           (192.168.50.2/24) for isolated direct-cable benchmarking.
// ============================================================================
#include "bench_net.h"
#include <string.h>
#include "esp_event.h"         // ETH_EVENT, IP_EVENT_ETH_GOT_IP
#include "esp_netif.h"         // esp_netif_t, static IP & DHCP client control
#include "esp_eth.h"           // esp_eth_mac_new_w5500(), esp_eth_phy_new_w5500()
#include "esp_mac.h"           // esp_read_mac()
#include "esp_log.h"
#include "driver/gpio.h"       // gpio_install_isr_service()
#include "driver/spi_master.h" // SPI2_HOST bus initialization

#ifdef CONFIG_BENCH_TRANSPORT_ETH

static const char *TAG = "NET_W5500";

// Waveshare ESP32-S3-ETH / ESP32-S3-POE-ETH W5500 SPI pinout
#define W5500_MOSI_GPIO  11
#define W5500_MISO_GPIO  12
#define W5500_SCLK_GPIO  13
#define W5500_CS_GPIO    14
#define W5500_INT_GPIO   10
#define W5500_RST_GPIO   9

// [FROM: esp-idf/examples/ethernet/basic] Physical Ethernet link state callback
static void eth_event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data)
{
    if (event_id == ETHERNET_EVENT_CONNECTED) {
        ESP_LOGI(TAG, "Ethernet Link Up");
    } else if (event_id == ETHERNET_EVENT_DISCONNECTED) {
        ESP_LOGW(TAG, "Ethernet Link Down");
        xEventGroupClearBits(g_net_events, NET_GOT_IP_BIT);
    }
}

// [FROM: esp-idf/examples/ethernet/basic] IP-ready callback; unblocks bench_task
static void got_ip_event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data)
{
    ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
    ESP_LOGI(TAG, "Ethernet IP Ready: " IPSTR, IP2STR(&event->ip_info.ip));
    xEventGroupSetBits(g_net_events, NET_GOT_IP_BIT);
}

// Initializes SPI2, W5500 MAC/PHY, LwIP netif, static IP, and starts Ethernet
void net_w5500_init(void)
{
    g_net_events = xEventGroupCreate();

    // [FROM: esp-idf/examples/ethernet/basic] Core TCP/IP & default event loop
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    esp_netif_config_t netif_cfg = ESP_NETIF_DEFAULT_ETH();
    esp_netif_t *eth_netif = esp_netif_new(&netif_cfg);

    // GPIO ISR service is required for W5500 hardware interrupt (INTn on GPIO 10)
    ESP_ERROR_CHECK(gpio_install_isr_service(0));

    // Configure SPI2 bus with DMA enabled
    spi_bus_config_t buscfg = {
        .miso_io_num = W5500_MISO_GPIO,
        .mosi_io_num = W5500_MOSI_GPIO,
        .sclk_io_num = W5500_SCLK_GPIO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &buscfg, SPI_DMA_CH_AUTO));

    // Configure W5500 SPI device (Mode 0, 20 or 40 MHz from menuconfig, CS on GPIO 14)
    spi_device_interface_config_t spi_devcfg = {
        .mode = 0,
        .clock_speed_hz = CONFIG_BENCH_ETH_SPI_MHZ * 1000 * 1000,
        .spics_io_num = W5500_CS_GPIO,
        .queue_size = 20,
    };

    // Instantiate W5500 MAC and internal PHY drivers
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

    // W5500 lacks burned-in EEPROM MAC; program ESP32-S3's factory eFuse Ethernet MAC
    uint8_t mac_addr[ETH_ADDR_LEN];
    ESP_ERROR_CHECK(esp_read_mac(mac_addr, ESP_MAC_ETH));
    ESP_ERROR_CHECK(esp_eth_ioctl(eth_handle, ETH_CMD_S_MAC_ADDR, mac_addr));

    // Attach Ethernet driver to LwIP netif and register link/IP event handlers
    ESP_ERROR_CHECK(esp_netif_attach(eth_netif, esp_eth_new_netif_glue(eth_handle)));
    ESP_ERROR_CHECK(esp_event_handler_register(ETH_EVENT, ESP_EVENT_ANY_ID, &eth_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, &got_ip_event_handler, NULL));

    // [CUSTOM: Static IP override] Stop DHCP client (ignoring if already stopped)
    esp_err_t ret = esp_netif_dhcpc_stop(eth_netif);
    if (ret != ESP_OK && ret != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) {
        ESP_ERROR_CHECK(ret);
    }
    esp_netif_ip_info_t ip_info = {0};
    esp_netif_str_to_ip4(CONFIG_BENCH_ETH_IP, &ip_info.ip);
    esp_netif_str_to_ip4(CONFIG_BENCH_ETH_NETMASK, &ip_info.netmask);
    esp_netif_str_to_ip4(CONFIG_BENCH_ETH_GATEWAY, &ip_info.gw);
    ESP_ERROR_CHECK(esp_netif_set_ip_info(eth_netif, &ip_info));

    // Start Ethernet link negotiation
    ESP_ERROR_CHECK(esp_eth_start(eth_handle));
}

#endif // CONFIG_BENCH_TRANSPORT_ETH
