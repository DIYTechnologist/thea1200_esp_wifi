#include "wifi_manager.h"
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"

static const char *TAG = "wifi";

static esp_netif_t *s_sta_netif;
static volatile bool s_got_ip;
static volatile uint32_t s_ip_addr;
static char s_ssid[33];

static void on_wifi_event(void *arg, esp_event_base_t base,
                          int32_t id, void *data)
{
    if (id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
        s_got_ip = false;
        /* Reconnect forever; the THEA1200 link stays up locally regardless. */
        ESP_LOGW(TAG, "Wi-Fi disconnected, reconnecting...");
        esp_wifi_connect();
    }
}

static void on_ip_event(void *arg, esp_event_base_t base,
                        int32_t id, void *data)
{
    if (id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = (ip_event_got_ip_t *)data;
        ESP_LOGI(TAG, "Wi-Fi got IP " IPSTR, IP2STR(&e->ip_info.ip));
        s_ip_addr = e->ip_info.ip.addr;
        s_got_ip = true;
    }
}

esp_err_t wifi_manager_start(const wifi_credentials_t *creds)
{
    if (!creds->valid) {
        ESP_LOGW(TAG, "No credentials; Wi-Fi not started (local PPP only)");
        return ESP_ERR_INVALID_STATE;
    }

    strlcpy(s_ssid, creds->ssid, sizeof(s_ssid));
    s_sta_netif = esp_netif_create_default_wifi_sta();

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, on_ip_event, NULL, NULL));

    wifi_config_t wc = { 0 };
    strncpy((char *)wc.sta.ssid, creds->ssid, sizeof(wc.sta.ssid));
    strncpy((char *)wc.sta.password, creds->password, sizeof(wc.sta.password));
    /* Open network if no password was provisioned. */
    wc.sta.threshold.authmode =
        creds->password[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_LOGI(TAG, "Wi-Fi STA started for SSID '%s'", creds->ssid);
    return ESP_OK;
}

bool wifi_manager_is_connected(void) { return s_got_ip; }

void wifi_manager_get_status(wifi_status_t *out)
{
    memset(out, 0, sizeof(*out));
    out->provisioned = s_ssid[0] != '\0';
    out->connected = s_got_ip;
    strlcpy(out->ssid, s_ssid, sizeof(out->ssid));
    if (out->connected) {
        int rssi;
        out->ip.addr = s_ip_addr;
        if (esp_wifi_sta_get_rssi(&rssi) == ESP_OK) {
            out->rssi = rssi;
        }
    }
}

esp_netif_t *wifi_manager_netif(void) { return s_sta_netif; }
