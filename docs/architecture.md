# Architecture

## Components

| Module | Responsibility |
|---|---|
| `main.c` | Init NVS/netif/event loop; select echo-test vs gateway; wire modules |
| `configuration.c` | Load Wi-Fi credentials from NVS (never logged) |
| `serial_transport.c` | UART0 driver: 115200 8N1, HW flow off, **SW XON/XOFF on**; RX task; write; echo mode |
| `wifi_manager.c` | Wi-Fi STA, auto-reconnect, upstream/default route |
| `ppp_server.c` | lwIP PPPoS **server** via esp_netif; ACCM; NAPT; reconnect |

The serial transport is deliberately isolated from PPP so a native-USB-CDC
backend (ESP32-S3/S2/C3) can replace UART0 later without touching PPP/NAPT.

## PPP server

Built on `esp_netif` PPP (lwIP PPPoS) in **server** mode:

- `esp_netif_ppp_set_params()` with `ppp_our_ip4_addr=10.77.0.1`,
  `ppp_their_ip4_addr=10.77.0.2`, DNS 1.1.1.1/1.0.0.1, and `ppp_passive=true`.
  Passive means the ESP32 stays silent until MiamiDX sends the first LCP
  ConfReq — correct for a device that may auto-reset when the port opens.
- `esp_netif_ppp_set_auth(NETIF_PPP_AUTHTYPE_NONE)` — no authentication.
- A custom I/O driver: `transmit` writes PPP output to UART0; a UART RX task
  feeds received bytes to `esp_netif_receive()`.
- IPv6 is not enabled on the PPP netif; VJ/CCP are disabled in `sdkconfig`.

### Why a raw `ppp_set_asyncmap` call is needed

`esp_netif`'s PPP config exposes IP/DNS/passive but **not** the LCP asyncmap.
lwIP's default asyncmap is `0` (ask the peer to escape nothing). We reach the
`ppp_pcb` through the public `esp_netif_get_netif_impl()` (the lwIP `struct
netif`, whose `->state` is the pcb) and call:

```c
ppp_set_asyncmap(pcb, 0x000A0000);   /* escape 0x11 (XON) and 0x13 (XOFF) */
```

This is done **after** `esp_netif_new()` (pcb exists) and **before**
`esp_netif_action_start()` (which calls `ppp_listen`). lwIP does not reset
`lcp_wantoptions` on connect, so the value holds across every reconnect without
re-applying it.

## XON/XOFF ↔ ACCM: the critical interaction

The USB-serial link uses **software** flow control (the proven MiamiDX setting).
Two independent mechanisms must agree:

1. **UART driver** — `uart_set_sw_flow_ctrl(UART0, true, XON_THRESH, XOFF_THRESH)`
   and `uart_set_hw_flow_ctrl(DISABLE)`. The UART hardware *consumes* received
   `0x11`/`0x13` as flow signals (they never reach the RX data stream) and
   *inserts* them into its TX stream as needed.
2. **PPP ACCM** — `asyncmap 0x000A0000` makes both ends send `0x11`/`0x13`
   only as 2-byte escape sequences, never as literal payload bytes.

Direction by direction:

- **ESP32 → Amiga (TX):** lwIP escapes per the peer's requested ACCM
  (`pppos out_accm`), set automatically from MiamiDX's LCP ConfReq (`xonxoff`
  requests `0xa0000`). Automatic; no code.
- **Amiga → ESP32 (RX):** the Amiga escapes per **our** requested asyncmap.
  If we left it at 0, the Amiga would send raw `0x11`/`0x13` that the UART would
  eat as flow control → corrupted frames. Hence `ppp_set_asyncmap(0x000A0000)`.

`0x000A0000` = bit 17 (char `0x11`) + bit 19 (char `0x13`) — the same value
Fedora's working `asyncmap 0xa0000` logs showed.

## Routing & NAPT

- Wi-Fi STA gets its address via DHCP and is the **default route** (its
  `route_prio` outranks the PPP netif, whose `route_prio` is lowered to 10).
- On `IP_EVENT_PPP_GOT_IP`, `esp_netif_napt_enable(ppp_netif)` enables NAPT on
  the **downstream** (PPP) interface — matching the ESP-IDF `softap_sta`
  convention — so the THEA1200's packets are masqueraded onto the Wi-Fi uplink.
  Requires `CONFIG_LWIP_IP_FORWARD=y` and `CONFIG_LWIP_IPV4_NAPT=y`.
- The PPP subnet (`10.77.0.0/30` effectively) is separate from the Wi-Fi LAN.
- No inbound port-mapping is configured; the gateway exposes no services.

## Reconnection

`IP_EVENT_PPP_LOST_IP` re-arms the passive listener
(`esp_netif_action_start`/`connected`) so a new MiamiDX session connects without
rebooting or reflashing the ESP32. The asyncmap and server config persist on the
reused pcb.
