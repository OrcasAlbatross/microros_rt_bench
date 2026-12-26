#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "driver/uart.h"
#include <uxr/client/transport.h>

#define NET_GOT_IP_BIT BIT0

extern EventGroupHandle_t g_net_events;

// Network hardware bring-up (sets NET_GOT_IP_BIT in g_net_events when IP is ready)
void net_w5500_init(void);
void net_wifi_init(void);

// Custom UDP transport callbacks for micro-ROS (shared by Ethernet & Wi-Fi)
typedef struct {
    const char *ip;
    uint16_t port;
    int sock;
} udp_transport_args_t;

bool udp_transport_open(struct uxrCustomTransport *transport);
bool udp_transport_close(struct uxrCustomTransport *transport);
size_t udp_transport_write(struct uxrCustomTransport *transport, const uint8_t *buf, size_t len, uint8_t *err);
size_t udp_transport_read(struct uxrCustomTransport *transport, uint8_t *buf, size_t len, int timeout, uint8_t *err);

// Custom UART transport callbacks for micro-ROS
typedef struct {
    uart_port_t port;
    int tx_gpio;
    int rx_gpio;
    int baud_rate;
} uart_transport_args_t;

bool uart_transport_open(struct uxrCustomTransport *transport);
bool uart_transport_close(struct uxrCustomTransport *transport);
size_t uart_transport_write(struct uxrCustomTransport *transport, const uint8_t *buf, size_t len, uint8_t *err);
size_t uart_transport_read(struct uxrCustomTransport *transport, uint8_t *buf, size_t len, int timeout, uint8_t *err);
