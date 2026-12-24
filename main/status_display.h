#pragma once
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Start the on-screen gateway status (Wi-Fi, PPP link, traffic) if a display
 * is enabled in Kconfig; otherwise a no-op returning ESP_OK. Read-only: it
 * polls wifi_manager and ppp_server and never affects the PPP path. Call after
 * both have been started. An error means "no screen", not "no gateway". */
esp_err_t status_display_start(void);

#ifdef __cplusplus
}
#endif
