# Architecture

```mermaid
flowchart LR
    A["THEA1200<br/>AmigaOS + MiamiDX / Roadshow"] --> B["Amiberry<br/>serial.device"]
    B --> C{"PPP transport<br/>(Kconfig)"}
    C -->|UART build| D["Onboard bridge<br/>CH343 / FTDI"]
    C -->|USB build| E["Native USB<br/>USB-Serial/JTAG"]
    D --> F["ESP32 UART0<br/>serial_transport.c"]
    E --> G["ESP32 native USB<br/>serial_transport_usb.c"]
    F --> H["lwIP PPPoS server<br/>ppp_server.c<br/>10.77.0.1 ↔ 10.77.0.2"]
    G --> H
    H --> I["IPv4 forward + NAPT"]
    I --> J["Wi-Fi STA<br/>wifi_manager.c"]
    J --> K(["Router / Internet"])
```

## Components

| Module | Responsibility |
|---|---|
| `main.c` | Init NVS/netif/event loop; select echo-test vs gateway; wire modules |
| `configuration.c` | Load Wi-Fi credentials and PPP baud from NVS (never logged) |
| `serial_transport.c` | **UART0** backend: 8N1, HW flow off, SW XON/XOFF (optional); RX task; echo |
| `serial_transport_usb.c` | **Native USB-Serial/JTAG** backend: CDC-ACM; RX task; echo |
| `wifi_manager.c` | Wi-Fi STA, auto-reconnect, upstream/default route |
| `ppp_server.c` | lwIP PPPoS **server** via esp_netif; ACCM; MRU clamp; NAPT; reconnect |

## Transports

The transport is isolated behind one interface (`serial_transport.h`:
`init(baud)/start(cb)/write/run_echo`), with two backends selected by the
Kconfig choice `THEA_TRANSPORT`; only the chosen file compiles (each is wrapped
in `#if`):

- **`THEA_TRANSPORT_UART`** (`serial_transport.c`) — PPP on UART0 via an onboard
  USB-serial bridge (CH343/CP2102/FTDI). Baud is the runtime value from NVS
  (`cfg/baud`, default `CONFIG_THEA_UART_BAUD`); SW XON/XOFF is on for MiamiDX,
  off for Roadshow (`CONFIG_THEA_UART_SW_FLOWCTRL`). Console goes to the native
  USB-Serial/JTAG.
- **`THEA_TRANSPORT_USB_SERIAL_JTAG`** (`serial_transport_usb.c`) — PPP directly
  over the chip's native USB (CDC-ACM), bridge-free. No baud/flow-control/ACCM
  concerns (USB is transparent and self-flow-controlled) and no DTR
  reset-on-open. The console is moved to UART0 so it never shares the peripheral
  with PPP. THEA1200-compatible via `cdc_acm`.

The PPP/Wi-Fi/NAPT core is identical for both; only `serial_transport_*`
differs.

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

```mermaid
sequenceDiagram
    participant A as Amiga (MiamiDX/Roadshow)
    participant E as ESP32 (passive server)
    Note over E: boot → ppp_listen(), stays silent
    A->>E: LCP Configure-Request
    E->>A: LCP Configure-Ack
    E->>A: LCP Configure-Request (asyncmap 0xA0000, MRU 1400)
    A->>E: LCP Configure-Ack
    A->>E: IPCP Configure-Request
    E->>A: IPCP Configure-Ack (peer = 10.77.0.2)
    E->>A: IPCP Configure-Request (addr 10.77.0.1)
    A->>E: IPCP Configure-Ack
    Note over E: IP_EVENT_PPP_GOT_IP → enable NAPT
    A-->>E: data (NAT'd to Wi-Fi uplink)
```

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

## XON/XOFF ↔ ACCM: the critical interaction (UART transport only)

Over the **UART transport** with MiamiDX the link uses **software** flow control.
(Roadshow uses none → build with `CONFIG_THEA_UART_SW_FLOWCTRL=n`; the native-USB
transport needs none of this — USB is byte-transparent and self-flow-controlled.)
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

## MRU / TCP-MSS clamp

lwIP does **not** MSS-clamp forwarded/NAT'd traffic, so a full-size (1500-byte)
reply from a remote server can be black-holed on the return path through Wi-Fi
(browsers then hang on "waiting for response"). The firmware caps the PPP MRU
(`CONFIG_THEA_PPP_MRU`, default **1400**) on the same pcb:

```c
pcb->lcp_wantoptions.mru = CONFIG_THEA_PPP_MRU;  /* peer's TCP MSS follows */
esp_netif_set_mtu(ppp_netif, CONFIG_THEA_PPP_MRU);
```

The Amiga derives its advertised TCP MSS from the link MTU, so remote servers
then send segments small enough to survive the path.

## Baud (runtime-configurable)

For the UART transport, the baud rate is read from NVS (`cfg/baud`) at boot by
`configuration_load_baud()`, falling back to `CONFIG_THEA_UART_BAUD`. It is
provisioned with `tools/provision.py --ppp-baud` so it can change without
reflashing — the same NVS-only mechanism as the Wi-Fi credentials.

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
