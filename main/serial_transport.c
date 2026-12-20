#include "sdkconfig.h"
#if CONFIG_THEA_TRANSPORT_UART   /* UART0-via-bridge transport (this file) */

#include "serial_transport.h"
#include "driver/uart.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include <string.h>

static const char *TAG = "serial";

#define PPP_UART        (CONFIG_THEA_UART_NUM)
#define RX_RING_SIZE    4096
#define TX_RING_SIZE    4096
#define RX_CHUNK        512

/* Hardware-assisted XON/XOFF thresholds, in bytes of the 128-byte RX FIFO.
 * Send XOFF when the FIFO fills past XOFF_THRESH; send XON once it drains
 * below XON_THRESH. Leaving headroom below 128 avoids FIFO overrun before the
 * peer reacts to XOFF. */
#define XOFF_THRESH     100
#define XON_THRESH      20

static serial_rx_cb_t s_cb;
static void          *s_cb_ctx;

esp_err_t serial_transport_init(uint32_t baud)
{
    const uart_config_t cfg = {
        .baud_rate  = (int)baud,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,   /* no RTS/CTS */
        .source_clk = UART_SCLK_DEFAULT,
    };

    ESP_ERROR_CHECK(uart_driver_install(PPP_UART, RX_RING_SIZE, TX_RING_SIZE,
                                        0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(PPP_UART, &cfg));

#if (CONFIG_THEA_UART_TX_GPIO >= 0) && (CONFIG_THEA_UART_RX_GPIO >= 0)
    ESP_ERROR_CHECK(uart_set_pin(PPP_UART, CONFIG_THEA_UART_TX_GPIO,
                                 CONFIG_THEA_UART_RX_GPIO,
                                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
#endif

    /* Hardware RTS/CTS is always off. Software XON/XOFF is enabled for MiamiDX
     * (CONFIG_THEA_UART_SW_FLOWCTRL=y): the UART then consumes received
     * 0x11/0x13 as flow signals and auto-inserts them on TX — which is why PPP
     * must escape 0x11/0x13 via ACCM so they never occur as literal payload.
     * For Roadshow (no flow control) disable it, or the injected XON/XOFF bytes
     * corrupt the no-flow-control peer. */
    ESP_ERROR_CHECK(uart_set_hw_flow_ctrl(PPP_UART, UART_HW_FLOWCTRL_DISABLE, 0));
#if CONFIG_THEA_UART_SW_FLOWCTRL
    ESP_ERROR_CHECK(uart_set_sw_flow_ctrl(PPP_UART, true, XON_THRESH, XOFF_THRESH));
    const char *flow = "SW XON/XOFF ON";
#else
    ESP_ERROR_CHECK(uart_set_sw_flow_ctrl(PPP_UART, false, 0, 0));
    const char *flow = "flow control OFF";
#endif
    ESP_LOGI(TAG, "UART%d up: %u 8N1, HW flow OFF, %s",
             PPP_UART, (unsigned)baud, flow);
    return ESP_OK;
}

int serial_transport_write(const uint8_t *data, size_t len)
{
    /* uart_write_bytes copies all bytes into the TX ring, blocking while the
     * peer holds us off with XOFF, so a single call covers the whole frame. */
    int w = uart_write_bytes(PPP_UART, (const char *)data, len);
    if (w < 0) {
        ESP_LOGE(TAG, "uart_write_bytes failed");
    }
    return w;
}

static void rx_task(void *arg)
{
    uint8_t *buf = malloc(RX_CHUNK);
    if (!buf) {
        ESP_LOGE(TAG, "RX buffer alloc failed");
        vTaskDelete(NULL);
        return;
    }
    for (;;) {
        int n = uart_read_bytes(PPP_UART, buf, RX_CHUNK, pdMS_TO_TICKS(20));
        if (n > 0 && s_cb) {
            s_cb(buf, (size_t)n, s_cb_ctx);
        }
    }
}

esp_err_t serial_transport_start(serial_rx_cb_t cb, void *ctx)
{
    s_cb = cb;
    s_cb_ctx = ctx;
    /* Priority above default so PPP RX keeps up at 115200 without overruns. */
    if (xTaskCreate(rx_task, "ppp_uart_rx", 4096, NULL, 10, NULL) != pdPASS) {
        return ESP_FAIL;
    }
    return ESP_OK;
}

void serial_transport_run_echo(void)
{
    uint8_t *buf = malloc(RX_CHUNK);
    if (!buf) {
        ESP_LOGE(TAG, "echo buffer alloc failed");
        return;
    }
    ESP_LOGI(TAG, "ECHO-TEST mode: echoing UART%d bytes", PPP_UART);
    for (;;) {
        int n = uart_read_bytes(PPP_UART, buf, RX_CHUNK, pdMS_TO_TICKS(100));
        if (n > 0) {
            uart_write_bytes(PPP_UART, (const char *)buf, n);
        }
    }
}

#endif /* CONFIG_THEA_TRANSPORT_UART */
