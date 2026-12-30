// ============================================================================
// Custom LwIP BSD UDP Transport for micro-ROS
// [PATTERN FROM: micro_ros_espidf_component/examples/int32_publisher_custom_transport]
// Adapted from serial to POSIX/LwIP UDP sockets so both Ethernet (W5500) and
// Wi-Fi STA share the exact same micro-ROS transport layer.
// ============================================================================
#include "bench_net.h"
#include <errno.h>        // errno, EWOULDBLOCK, EAGAIN
#include <fcntl.h>        // fcntl(), O_NONBLOCK
#include "esp_log.h"      // ESP_LOGE()
#include "lwip/sockets.h" // socket(), connect(), select(), send(), recv(), close()

static const char *TAG = "UDP_TRANSPORT";

// Opens a connected, non-blocking UDP socket toward the Pi 5 micro-ROS Agent
bool udp_transport_open(struct uxrCustomTransport *transport)
{
    udp_transport_args_t *args = (udp_transport_args_t *)transport->args;
    // Create IPv4 UDP datagram socket
    args->sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (args->sock < 0) {
        ESP_LOGE(TAG, "socket() failed: errno=%d", errno);
        return false;
    }

    // Build Agent IPv4 + port destination address
    struct sockaddr_in server_addr = {0};
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(args->port);
    if (inet_pton(AF_INET, args->ip, &server_addr.sin_addr) <= 0) {
        close(args->sock);
        args->sock = -1;
        return false;
    }

    // UDP connect() binds an ephemeral local port and restricts socket I/O to the Agent peer
    if (connect(args->sock, (struct sockaddr *)&server_addr, sizeof(server_addr)) < 0) {
        ESP_LOGE(TAG, "connect() failed: errno=%d", errno);
        close(args->sock);
        args->sock = -1;
        return false;
    }

    // Non-blocking flag guarantees recv() can never stall if called unexpectedly
    int flags = fcntl(args->sock, F_GETFL, 0);
    fcntl(args->sock, F_SETFL, flags | O_NONBLOCK);
    return true;
}

// Closes the UDP socket cleanly when micro-ROS tears down the session
bool udp_transport_close(struct uxrCustomTransport *transport)
{
    udp_transport_args_t *args = (udp_transport_args_t *)transport->args;
    if (args->sock >= 0) {
        close(args->sock);
        args->sock = -1;
    }
    return true;
}

// Sends one XRCE-DDS packet over UDP (framing=false means 1 write = 1 UDP datagram)
size_t udp_transport_write(struct uxrCustomTransport *transport, const uint8_t *buf, size_t len, uint8_t *err)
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

// Waits up to 'timeout' ms via select() for an incoming UDP datagram and reads it
size_t udp_transport_read(struct uxrCustomTransport *transport, uint8_t *buf, size_t len, int timeout, uint8_t *err)
{
    udp_transport_args_t *args = (udp_transport_args_t *)transport->args;

    // Register socket in read file-descriptor set for select()
    fd_set readfds;
    FD_ZERO(&readfds);
    FD_SET(args->sock, &readfds);

    // Convert millisecond timeout into seconds + microseconds
    struct timeval tv;
    tv.tv_sec = timeout / 1000;
    tv.tv_usec = (timeout % 1000) * 1000;

    // Task sleeps in FreeRTOS until packet arrives or timeout elapses
    int ret = select(args->sock + 1, &readfds, NULL, NULL, &tv);
    if (ret < 0) {
        *err = 1;
        return 0;
    }
    if (ret == 0) {
        // Timeout with no data is normal during polling: MUST keep *err = 0
        *err = 0;
        return 0;
    }

    // Read available datagram from LwIP receive mailbox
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
