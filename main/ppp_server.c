#include "ppp_server.h"
#include "sdkconfig.h"
#include "serial_transport.h"
#include <stdatomic.h>
#include <string.h>

#include "esp_netif.h"
#include "esp_netif_ppp.h"
#include "esp_netif_net_stack.h"   /* esp_netif_get_netif_impl() */
#include "esp_event.h"
#include "esp_log.h"

#include "lwip/netif.h"
#include "netif/ppp/ppp.h"         /* ppp_pcb, ppp_set_asyncmap() */

static const char *TAG = "ppp";

/* ACCM bits for XON (0x11, bit 17) and XOFF (0x13, bit 19). Requesting this in
 * our LCP ConfReq makes the peer escape these bytes when sending to us; the
 * peer's own requested ACCM is honoured automatically on our transmit side. */
#define PPP_ASYNCMAP_XONXOFF  0x000A0000u

#define NETIF_DESC_PPP "thea_ppp"

static esp_netif_t *s_ppp;
static bool         s_napt_on;
static atomic_bool  s_up;
static atomic_uint_least32_t s_rx_bytes, s_tx_bytes;

/* esp-netif -> serial (PPP output). */
static esp_err_t ppp_transmit(void *h, void *buffer, size_t len)
{
    (void)h;
    int sent = serial_transport_write((const uint8_t *)buffer, len);
    if (sent > 0) {
        atomic_fetch_add(&s_tx_bytes, (uint32_t)sent);
    }
    return ESP_OK;
}

static esp_netif_driver_ifconfig_t s_driver_cfg = {
    .handle   = (void *)1,   /* singleton driver; just needs to be non-NULL */
    .transmit = ppp_transmit,
};

/* serial -> esp-netif (PPP input). esp_netif_receive copies into a pbuf
 * synchronously, so handing it our transient RX buffer is safe. */
static void ppp_rx(const uint8_t *data, size_t len, void *ctx)
{
    (void)ctx;
    atomic_fetch_add(&s_rx_bytes, (uint32_t)len);
    if (s_ppp) {
        esp_netif_receive(s_ppp, (void *)data, len, NULL);
    }
}

static void on_ip_event(void *arg, esp_event_base_t base,
                        int32_t id, void *data)
{
    if (id == IP_EVENT_PPP_GOT_IP) {
        ip_event_got_ip_t *e = (ip_event_got_ip_t *)data;
        if (e->esp_netif != s_ppp) {
            return;
        }
        atomic_store(&s_up, true);
        ESP_LOGI(TAG, "PPP up: peer got " IPSTR, IP2STR(&e->ip_info.ip));
        /* Enable NAPT on the downstream (PPP) netif so the THEA1200's packets
         * are masqueraded out the Wi-Fi uplink. Idempotent across sessions. */
        if (!s_napt_on && esp_netif_napt_enable(s_ppp) == ESP_OK) {
            s_napt_on = true;
            ESP_LOGI(TAG, "NAPT enabled on PPP netif");
        }
    } else if (id == IP_EVENT_PPP_LOST_IP) {
        atomic_store(&s_up, false);
        ESP_LOGW(TAG, "PPP down; re-listening for peer");
        /* Re-arm the passive server for the next MiamiDX session without a
         * reboot or reflash. */
        esp_netif_action_start(s_ppp, 0, 0, 0);
        esp_netif_action_connected(s_ppp, 0, 0, 0);
    }
}

bool ppp_server_is_up(void) { return atomic_load(&s_up); }

void ppp_server_get_traffic(uint32_t *rx, uint32_t *tx)
{
    *rx = atomic_load(&s_rx_bytes);
    *tx = atomic_load(&s_tx_bytes);
}

static void parse_ip(const char *s, esp_ip4_addr_t *out)
{
    out->addr = esp_ip4addr_aton(s);
}

esp_err_t ppp_server_start(void)
{
    esp_netif_inherent_config_t base = ESP_NETIF_INHERENT_DEFAULT_PPP();
    base.if_desc = NETIF_DESC_PPP;
    /* Keep Wi-Fi STA as the default route; PPP must not outrank it. */
    base.route_prio = 10;

    esp_netif_config_t cfg = {
        .base   = &base,
        .driver = &s_driver_cfg,
        .stack  = ESP_NETIF_NETSTACK_DEFAULT_PPP,
    };

    s_ppp = esp_netif_new(&cfg);
    if (!s_ppp) {
        ESP_LOGE(TAG, "esp_netif_new(PPP) failed");
        return ESP_FAIL;
    }

    /* Server-mode IP/DNS and passive listen. */
    esp_netif_ppp_config_t pppcfg;
    ESP_ERROR_CHECK(esp_netif_ppp_get_params(s_ppp, &pppcfg));
    parse_ip(CONFIG_THEA_PPP_LOCAL_IP, &pppcfg.ppp_our_ip4_addr);
    parse_ip(CONFIG_THEA_PPP_PEER_IP,  &pppcfg.ppp_their_ip4_addr);
    parse_ip(CONFIG_THEA_PPP_DNS1,     &pppcfg.ppp_dns1_addr);
    parse_ip(CONFIG_THEA_PPP_DNS2,     &pppcfg.ppp_dns2_addr);
    pppcfg.ppp_passive = true;   /* stay silent until MiamiDX initiates */
    ESP_ERROR_CHECK(esp_netif_ppp_set_params(s_ppp, &pppcfg));

    /* No authentication: PAP/CHAP are compiled out, so the server never
     * challenges the peer. Do NOT call esp_netif_ppp_set_auth() here — it
     * aborts when no auth support is built in. (MiamiDX: Authentication = None.) */

    /* Set our requested ACCM on the pcb. The pcb exists after esp_netif_new()
     * and lwIP does not reset lcp_wantoptions at connect/reconnect, so this
     * single call holds for every session. Must precede action_start. */
    struct netif *nif = (struct netif *)esp_netif_get_netif_impl(s_ppp);
    ppp_pcb *pcb = (ppp_pcb *)nif->state;
    ppp_set_asyncmap(pcb, PPP_ASYNCMAP_XONXOFF);

    /* Cap the MRU so the peer advertises a smaller TCP MSS. lwIP does not
     * MSS-clamp NAT'd traffic, so without this a 1500-byte reply from a remote
     * server is black-holed on the way back through Wi-Fi and the browser
     * hangs on "waiting for response". */
    pcb->lcp_wantoptions.mru = CONFIG_THEA_PPP_MRU;
    esp_netif_set_mtu(s_ppp, CONFIG_THEA_PPP_MRU);  /* backstop for forwarding */

    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_PPP_GOT_IP, on_ip_event, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_PPP_LOST_IP, on_ip_event, NULL, NULL));

    /* Feed received UART bytes into PPP, then begin listening. */
    ESP_ERROR_CHECK(serial_transport_start(ppp_rx, NULL));
    esp_netif_action_start(s_ppp, 0, 0, 0);
    esp_netif_action_connected(s_ppp, 0, 0, 0);

    ESP_LOGI(TAG, "PPP server listening: %s <-> %s, asyncmap=0x%08x, mru=%d",
             CONFIG_THEA_PPP_LOCAL_IP, CONFIG_THEA_PPP_PEER_IP,
             PPP_ASYNCMAP_XONXOFF, CONFIG_THEA_PPP_MRU);
    return ESP_OK;
}
