// ============================================================================
// Wi-Fi 2.4 GHz Station Bring-Up & Power-Save Toggle
// [FROM: esp-idf/examples/wifi/getting_started/station]
// [CUSTOM]: Configurable WIFI_PS_NONE vs WIFI_PS_MIN_MODEM toggle (Exp 3A)
//           and EventGroup integration via g_net_events.
// ============================================================================
#include "bench_net.h"
#include <string.h>
#include "esp_wifi.h"  // esp_wifi_init(), esp_wifi_set_ps(), WIFI_MODE_STA
#include "esp_event.h" // WIFI_EVENT, IP_EVENT_STA_GOT_IP
#include "esp_netif.h" // esp_netif_create_default_wifi_sta()
#include "esp_log.h"

#ifdef CONFIG_BENCH_TRANSPORT_WIFI

static const char *TAG = "NET_WIFI";

// [FROM: esp-idf/examples/wifi/getting_started/station] Connects, auto-reconnects, and signals IP
static void wifi_event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data)
{
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        ESP_LOGW(TAG, "Wi-Fi disconnected, reconnecting...");
        xEventGroupClearBits(g_net_events, NET_GOT_IP_BIT);
        esp_wifi_connect();
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        ESP_LOGI(TAG, "Wi-Fi IP Ready: " IPSTR, IP2STR(&event->ip_info.ip));
        xEventGroupSetBits(g_net_events, NET_GOT_IP_BIT);
    }
}

// Initializes Wi-Fi STA interface, associates via DHCP, and configures Power Save mode
void net_wifi_init(void)
{
    g_net_events = xEventGroupCreate();

    // [FROM: esp-idf/examples/wifi/getting_started/station] Init TCP/IP & default Wi-Fi STA netif
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL));

    // Populate SSID/password from git-ignored sdkconfig (set via idf.py menuconfig)
    wifi_config_t wifi_config = {0};
    strncpy((char *)wifi_config.sta.ssid, CONFIG_BENCH_WIFI_SSID, sizeof(wifi_config.sta.ssid) - 1);
    strncpy((char *)wifi_config.sta.password, CONFIG_BENCH_WIFI_PASSWORD, sizeof(wifi_config.sta.password) - 1);
    wifi_config.sta.threshold.authmode = (strlen(CONFIG_BENCH_WIFI_PASSWORD) > 0)
                                            ? WIFI_AUTH_WPA2_PSK
                                            : WIFI_AUTH_OPEN;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    // [CUSTOM: Exp 3A] Toggle 802.11 modem sleep (WIFI_PS_MIN_MODEM causes tail spikes in ms range)
#ifdef CONFIG_BENCH_WIFI_DISABLE_PS
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
    ESP_LOGI(TAG, "Wi-Fi Power Save: DISABLED (WIFI_PS_NONE)");
#else
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_MIN_MODEM));
    ESP_LOGI(TAG, "Wi-Fi Power Save: ENABLED (WIFI_PS_MIN_MODEM)");
#endif
}

#endif // CONFIG_BENCH_TRANSPORT_WIFI
