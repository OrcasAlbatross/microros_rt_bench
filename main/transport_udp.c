#include "bench_net.h"
#include <errno.h>
#include <fcntl.h>
#include "esp_log.h"
#include "lwip/sockets.h"

static const char *TAG = "UDP_TRANSPORT";

bool udp_transport_open(struct uxrCustomTransport *transport)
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

bool udp_transport_close(struct uxrCustomTransport *transport)
{
    udp_transport_args_t *args = (udp_transport_args_t *)transport->args;
    if (args->sock >= 0) {
        close(args->sock);
        args->sock = -1;
    }
    return true;
}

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

size_t udp_transport_read(struct uxrCustomTransport *transport, uint8_t *buf, size_t len, int timeout, uint8_t *err)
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
