#pragma once
#include "esp_err.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Wi-Fi credentials loaded from NVS (namespace "wifi", keys "ssid"/"pass").
 * Provisioned out-of-band by tools/provision.py so they never live in the
 * firmware image, the source tree, or any log. */
typedef struct {
    char ssid[33];      /* 32 chars + NUL */
    char password[64];  /* 63 chars + NUL (WPA2 max) */
    bool valid;         /* true only if a non-empty SSID was found */
} wifi_credentials_t;

/* Load Wi-Fi credentials from NVS. Returns ESP_OK and sets out->valid=true when
 * an SSID is present; ESP_OK with out->valid=false when none is provisioned
 * (not an error — the gateway can still serve the local PPP link). */
esp_err_t configuration_load_wifi(wifi_credentials_t *out);

#ifdef __cplusplus
}
#endif
