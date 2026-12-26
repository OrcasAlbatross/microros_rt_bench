#include "bench_net.h"
#include "driver/uart.h"
#include "driver/gpio.h"
#include "esp_log.h"

#ifdef CONFIG_BENCH_TRANSPORT_UART

static const char *TAG = "UART_TRANSPORT";

#define UART_BUF_SIZE 2048
#define UART_MIN(a, b) (((a) < (b)) ? (a) : (b))

bool uart_transport_open(struct uxrCustomTransport *transport)
{
    uart_transport_args_t *args = (uart_transport_args_t *)transport->args;

    uart_config_t uart_config = {
        .baud_rate  = args->baud_rate,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

    if (uart_driver_install(args->port, UART_BUF_SIZE, UART_BUF_SIZE, 0, NULL, 0) != ESP_OK) {
        ESP_LOGE(TAG, "uart_driver_install failed");
        return false;
    }
    if (uart_param_config(args->port, &uart_config) != ESP_OK) {
        uart_driver_delete(args->port);
        return false;
    }
    if (uart_set_pin(args->port, args->tx_gpio, args->rx_gpio,
                     UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK) {
        uart_driver_delete(args->port);
        return false;
    }

    ESP_LOGI(TAG, "UART%d open: TX=GPIO%d RX=GPIO%d @ %d baud",
             args->port, args->tx_gpio, args->rx_gpio, args->baud_rate);
    return true;
}

bool uart_transport_close(struct uxrCustomTransport *transport)
{
    uart_transport_args_t *args = (uart_transport_args_t *)transport->args;
    return uart_driver_delete(args->port) == ESP_OK;
}

size_t uart_transport_write(struct uxrCustomTransport *transport, const uint8_t *buf, size_t len, uint8_t *err)
{
    uart_transport_args_t *args = (uart_transport_args_t *)transport->args;
    int txBytes = uart_write_bytes(args->port, (const char *)buf, len);
    if (txBytes < 0) {
        *err = 1;
        return 0;
    }
    *err = 0;
    return (size_t)txBytes;
}

size_t uart_transport_read(struct uxrCustomTransport *transport, uint8_t *buf, size_t len, int timeout, uint8_t *err)
{
    uart_transport_args_t *args = (uart_transport_args_t *)transport->args;

    size_t buffered = 0;
    uart_get_buffered_data_len(args->port, &buffered);

    if (buffered == 0) {
        if (timeout <= 0) {
            *err = 0;
            return 0;
        }
        // Wait up to 'timeout' ms for at least 1 byte, then drain any extra bytes immediately
        int first = uart_read_bytes(args->port, buf, 1, pdMS_TO_TICKS(timeout));
        if (first < 0) {
            *err = 1;
            return 0;
        }
        if (first == 0) {
            *err = 0;
            return 0;
        }
        size_t total = 1;
        if (len > 1) {
            uart_get_buffered_data_len(args->port, &buffered);
            size_t more = UART_MIN(buffered, len - 1);
            if (more > 0) {
                int r = uart_read_bytes(args->port, buf + 1, more, 0);
                if (r > 0) {
                    total += (size_t)r;
                }
            }
        }
        *err = 0;
        return total;
    }

    size_t to_read = UART_MIN(buffered, len);
    int rxBytes = uart_read_bytes(args->port, buf, to_read, 0);
    if (rxBytes < 0) {
        *err = 1;
        return 0;
    }
    *err = 0;
    return (size_t)rxBytes;
}

#endif // CONFIG_BENCH_TRANSPORT_UART
