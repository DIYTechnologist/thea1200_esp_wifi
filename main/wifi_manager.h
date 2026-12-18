#pragma once
#include "esp_err.h"
#include "esp_netif.h"
#include "configuration.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Bring up Wi-Fi as a station using the given credentials and keep it
 * connected (automatic reconnect on disconnect). Must be called after
 * esp_netif_init() and the default event loop are up. */
esp_err_t wifi_manager_start(const wifi_credentials_t *creds);

/* True once the STA has an IPv4 address (upstream is usable). */
bool wifi_manager_is_connected(void);

/* The STA esp-netif (upstream / default route), or NULL before start. */
esp_netif_t *wifi_manager_netif(void);

#ifdef __cplusplus
}
#endif
