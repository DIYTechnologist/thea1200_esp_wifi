#pragma once
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Callback delivering bytes received on the PPP UART. Runs in the RX task. */
typedef void (*serial_rx_cb_t)(const uint8_t *data, size_t len, void *ctx);

/* Configure the PPP UART: baud from Kconfig, 8N1, hardware flow control OFF,
 * software XON/XOFF flow control ON. Installs the driver with large buffers.
 * Call once at startup. */
esp_err_t serial_transport_init(void);

/* Start the RX task; every received chunk is handed to cb(data,len,ctx). */
esp_err_t serial_transport_start(serial_rx_cb_t cb, void *ctx);

/* Write all len bytes, looping over partial writes. Returns bytes written,
 * or -1 on error. Safe to call from the lwIP/PPP output path. */
int serial_transport_write(const uint8_t *data, size_t len);

/* Phase 0 only: blocking loop echoing every received byte. Never returns. */
void serial_transport_run_echo(void);

#ifdef __cplusplus
}
#endif
