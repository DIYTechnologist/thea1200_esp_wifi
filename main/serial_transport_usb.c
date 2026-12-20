#include "sdkconfig.h"
#if CONFIG_THEA_TRANSPORT_USB_SERIAL_JTAG  /* native USB-Serial/JTAG transport */

#include "serial_transport.h"
#include "driver/usb_serial_jtag.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include <stdlib.h>

static const char *TAG = "serial";

#define RX_RING_SIZE  2048
#define TX_RING_SIZE  2048
#define RX_CHUNK      512

static serial_rx_cb_t s_cb;
static void          *s_cb_ctx;

esp_err_t serial_transport_init(uint32_t baud)
{
    (void)baud;  /* USB CDC has no baud rate / flow control — all transparent */

    usb_serial_jtag_driver_config_t cfg = {
        .tx_buffer_size = TX_RING_SIZE,
        .rx_buffer_size = RX_RING_SIZE,
    };
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&cfg));
    ESP_LOGI(TAG, "USB-Serial/JTAG up (native USB CDC, bridge-free)");
    return ESP_OK;
}

int serial_transport_write(const uint8_t *data, size_t len)
{
    /* Write the whole frame, looping over partial writes while the host drains
     * the CDC endpoint. */
    size_t off = 0;
    while (off < len) {
        int w = usb_serial_jtag_write_bytes(data + off, len - off,
                                            pdMS_TO_TICKS(1000));
        if (w <= 0) {
            ESP_LOGE(TAG, "usb_serial_jtag_write_bytes stalled");
            return off ? (int)off : -1;
        }
        off += (size_t)w;
    }
    return (int)off;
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
        int n = usb_serial_jtag_read_bytes(buf, RX_CHUNK, pdMS_TO_TICKS(20));
        if (n > 0 && s_cb) {
            s_cb(buf, (size_t)n, s_cb_ctx);
        }
    }
}

esp_err_t serial_transport_start(serial_rx_cb_t cb, void *ctx)
{
    s_cb = cb;
    s_cb_ctx = ctx;
    if (xTaskCreate(rx_task, "ppp_usb_rx", 4096, NULL, 10, NULL) != pdPASS) {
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
    ESP_LOGI(TAG, "ECHO-TEST mode: echoing USB-Serial/JTAG bytes");
    for (;;) {
        int n = usb_serial_jtag_read_bytes(buf, RX_CHUNK, pdMS_TO_TICKS(100));
        if (n > 0) {
            usb_serial_jtag_write_bytes(buf, (size_t)n, pdMS_TO_TICKS(100));
        }
    }
}

#endif /* CONFIG_THEA_TRANSPORT_USB_SERIAL_JTAG */
