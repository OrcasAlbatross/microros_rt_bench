// ============================================================================
// Shared Network & Transport Interface Header
// Declares the FreeRTOS network-ready EventGroup and the custom transport
// callbacks shared across main.c, net_*.c, and transport_*.c.
// ============================================================================
#pragma once

#include <stdbool.h>                 // bool return type for open/close transport callbacks
#include <stddef.h>                  // size_t for write/read byte counts
#include <stdint.h>                  // uint8_t, uint16_t buffer and port types
#include "freertos/FreeRTOS.h"     // RTOS base types
#include "freertos/event_groups.h" // EventGroupHandle_t for task synchronization
#include "driver/uart.h"           // uart_port_t enum for UART1 transport args
#include <uxr/client/transport.h>  // struct uxrCustomTransport [FROM: micro-ROS]

// Bit 0 signals that LwIP netif has a valid IPv4 address (Ethernet or Wi-Fi)
#define NET_GOT_IP_BIT BIT0

// Global EventGroup defined in main.c and signaled by net_w5500.c / net_wifi.c
extern EventGroupHandle_t g_net_events;

// Hardware & TCP/IP bring-up entry points (each sets NET_GOT_IP_BIT when ready)
void net_w5500_init(void);
void net_wifi_init(void);

// Context passed via transport->args to the 4 UDP socket callbacks
typedef struct {
    const char *ip; // Raspberry Pi 5 micro-ROS Agent IPv4 address
    uint16_t port;  // Agent UDP port (default 8888)
    int sock;       // LwIP BSD socket descriptor (-1 when closed)
} udp_transport_args_t;

// Custom UDP transport callbacks [PATTERN FROM: micro-ROS custom_transport example]
bool udp_transport_open(struct uxrCustomTransport *transport);
bool udp_transport_close(struct uxrCustomTransport *transport);
size_t udp_transport_write(struct uxrCustomTransport *transport, const uint8_t *buf, size_t len, uint8_t *err);
size_t udp_transport_read(struct uxrCustomTransport *transport, uint8_t *buf, size_t len, int timeout, uint8_t *err);

// Context passed via transport->args to the 4 UART serial callbacks
typedef struct {
    uart_port_t port; // ESP32 UART peripheral (UART_NUM_1)
    int tx_gpio;      // TX pin connected to Pi 5 RX (GPIO 17)
    int rx_gpio;      // RX pin connected to Pi 5 TX (GPIO 18)
    int baud_rate;    // Configured baud rate (e.g., 115200 or 921600)
} uart_transport_args_t;

// Custom UART transport callbacks [PATTERN FROM: micro-ROS esp32_serial_transport.c]
bool uart_transport_open(struct uxrCustomTransport *transport);
bool uart_transport_close(struct uxrCustomTransport *transport);
size_t uart_transport_write(struct uxrCustomTransport *transport, const uint8_t *buf, size_t len, uint8_t *err);
size_t uart_transport_read(struct uxrCustomTransport *transport, uint8_t *buf, size_t len, int timeout, uint8_t *err);