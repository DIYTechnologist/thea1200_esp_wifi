#include "sdkconfig.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "esp_netif.h"
#include "esp_event.h"

#include "configuration.h"
#include "serial_transport.h"
#include "wifi_manager.h"
#include "ppp_server.h"
#include "status_display.h"

static const char *TAG = "main";

void app_main(void)
{
    /* NVS holds Wi-Fi credentials (provisioned via tools/provision.py). */
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    uint32_t baud = configuration_load_baud();

#if CONFIG_THEA_ECHO_TEST
    /* Phase 0: prove the transport end to end before any PPP. */
    ESP_LOGI(TAG, "Phase 0 ECHO-TEST build");
    ESP_ERROR_CHECK(serial_transport_init(baud));
    serial_transport_run_echo();   /* never returns */
#else
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    wifi_credentials_t creds;
    configuration_load_wifi(&creds);
    if (creds.valid) {
        wifi_manager_start(&creds);   /* failures are logged internally */
    } else {
        ESP_LOGW(TAG, "No Wi-Fi credentials — serving local PPP only. "
                      "Provision with tools/provision.py");
    }

    /* Transport must be up before the PPP server attaches its RX task. */
    ESP_ERROR_CHECK(serial_transport_init(baud));
    ESP_ERROR_CHECK(ppp_server_start());

    /* Last, and never fatal: the gateway must work without its screen. */
    if (status_display_start() != ESP_OK) {
        ESP_LOGW(TAG, "Status display unavailable; continuing without it");
    }

    ESP_LOGI(TAG, "THEA1200 Wi-Fi gateway running");
#endif
}
