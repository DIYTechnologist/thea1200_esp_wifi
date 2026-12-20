#include "configuration.h"
#include "sdkconfig.h"
#include <string.h>
#include <inttypes.h>
#include "nvs.h"
#include "esp_log.h"

static const char *TAG = "config";

uint32_t configuration_load_baud(void)
{
#ifdef CONFIG_THEA_UART_BAUD
    uint32_t baud = CONFIG_THEA_UART_BAUD;   /* compile-time default */
#else
    uint32_t baud = 115200;                  /* USB transport build; unused */
#endif
    nvs_handle_t h;
    if (nvs_open("cfg", NVS_READONLY, &h) == ESP_OK) {
        uint32_t v;
        if (nvs_get_u32(h, "baud", &v) == ESP_OK && v > 0) {
            baud = v;
        }
        nvs_close(h);
    }
    ESP_LOGI(TAG, "PPP baud: %" PRIu32, baud);
    return baud;
}

esp_err_t configuration_load_wifi(wifi_credentials_t *out)
{
    memset(out, 0, sizeof(*out));

    nvs_handle_t h;
    esp_err_t err = nvs_open("wifi", NVS_READONLY, &h);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGW(TAG, "No 'wifi' NVS namespace — run tools/provision.py");
        return ESP_OK; /* not provisioned; out->valid stays false */
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_open failed: %s", esp_err_to_name(err));
        return err;
    }

    size_t ssid_len = sizeof(out->ssid);
    err = nvs_get_str(h, "ssid", out->ssid, &ssid_len);
    if (err == ESP_OK && out->ssid[0] != '\0') {
        size_t pass_len = sizeof(out->password);
        /* Password may legitimately be absent (open network). */
        if (nvs_get_str(h, "pass", out->password, &pass_len) != ESP_OK) {
            out->password[0] = '\0';
        }
        out->valid = true;
        /* Never log the password or even its length. */
        ESP_LOGI(TAG, "Loaded Wi-Fi credentials for SSID '%s'", out->ssid);
    } else {
        ESP_LOGW(TAG, "No SSID in NVS — run tools/provision.py");
    }

    nvs_close(h);
    return ESP_OK;
}
