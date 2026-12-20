# Hardware test record

Records which tests have been verified against real hardware output vs. still
pending. No test is marked PASS without captured device output.

Board under test: **ESP32-S3** (QFN56 rev v0.2, 8MB PSRAM), onboard **CH343**
bridge → `/dev/ttyACM0` (CDC-ACM). Host: Fedora 45, ESP-IDF v6.0.1.

## Verified (with captured evidence) — 2026-12-18

| # | Test | Result | Evidence |
|---|------|--------|----------|
| 1 | Builds against ESP-IDF v6.0.1, target esp32s3 | **PASS** | `Project build complete`, `thea1200_wifi.bin` (812 KB) |
| 2 | Flash + boot on real ESP32-S3 | **PASS** | esptool `Hash of data verified`; ROM+2nd-stage boot log captured |
| 3 | App boots without crash; PPP server starts | **PASS** | log: `ppp: PPP server listening: 10.77.0.1 <-> 10.77.0.2, asyncmap=0x000a0000` |
| 4 | UART0 ↔ CH343 bidirectional byte transport | **PASS** | probe RX/TX non-zero after pin-routing fix |
| 5 | Bidirectional LCP negotiation over the link | **PASS** | `tools/ppp_probe.py` → `LCP Conf-Ack` + `LCP Conf-Req` from device; `PASS` |
| 6 | ACCM 0x000A0000 advertised and accepted | **PASS** | device ACKs our ConfReq carrying `asyncmap 0x000A0000`; device requests `asyncmap 0xa0000` |
| 7 | Host framing/FCS unit tests | **PASS** | `tests/test_ppp_framing.py` → 4/4 (incl. RFC FCS residual 0xF0B8) |
| 8 | Full LCP+IPCP with Fedora pppd client | **PASS** | pppd log: `local IP 10.77.0.2 / remote IP 10.77.0.1`; VJ rejected (`novj`); `ip-up status=0x0`; `Sent 6588 / received 420 bytes` |
| 9 | Graceful PPP teardown / reconnect-ready | **PASS** | on Ctrl-C: `LCP TermReq → rcvd LCP TermAck → Connection terminated` |
| 10 | Wi-Fi STA associates + DHCP from NVS creds | **PASS** | log: `connected with skynet, WPA2-PSK`; `sta ip: 192.168.2.53`; `Wi-Fi got IP` |
| 11 | NVS credential provisioning (provision.py) | **PASS** | `Wrote 24576 bytes at 0x9000`, `Hash of data verified`, creds read back at boot |
| 12 | Local PPP ping (data path) | **PASS** | `ping 10.77.0.1`: 5/5, 0% loss, avg 32.6 ms |
| 13 | **Internet via NAPT end-to-end** | **PASS** | `ping 1.1.1.1` routed over ppp0: 5/5, 0% loss, avg 59.4 ms, ttl=56 (Fedora→PPP→ESP32→NAPT→Wi-Fi→internet) |
| 14 | THEA1200 / MiamiDX end-to-end | **PASS (operator-confirmed)** | Operator reported all MiamiPing tests successful on the THEA1200 (2026-12-18); raw MiamiDX output not captured in this record |
| 15 | Roadshow (XON/XOFF-off) + MRU clamp | **PASS (operator-confirmed)** | Operator reached the web through Roadshow after `make roadshow` + MRU 1400; HTTPS (aminet) blocked by AWeb's lack of TLS, not the gateway |
| 16 | Native USB-Serial/JTAG transport (`make usbcdc`) | **PASS** | On a second ESP32-S3 (native-USB only): `tools/ppp_probe.py` over `/dev/ttyACM0` → `LCP Conf-Ack` + `Conf-Req` (with MRU option); console confirmed moved to UART0 |

### Bugs found via hardware output (fixed)

- **Crash loop:** `esp_netif_ppp_set_auth(…, NETIF_PPP_AUTHTYPE_NONE, …)` aborts
  when PAP/CHAP are compiled out (`No authorisation enabled in menuconfig`). Fix:
  do not call it; no-auth = don't configure auth.
- **No UART I/O in production:** UART0 pins were never routed because the console
  is on USB-Serial/JTAG. Fix: route GPIO43/44 via `uart_set_pin` (Kconfig defaults).

## Pending (require further hardware / setup)

| # | Test | Blocker / note |
|---|------|----------------|
| P1 | DNS resolution (operator-confirmed via `MiamiPing aminet.net`) | Reported working; not separately captured here. Same NAPT path as the verified ICMP. |
| P2 | Sustained binary transfer; payloads with 0x11/0x13 | Recommend measuring throughput + packet loss under a large file transfer, not just the UART rate. |
| P3 | Reconnect after ESP32 power-cycle on THEA1200 | Passive re-listen + graceful teardown verified (#9); confirm a full power-cycle on the THEA1200. |
| P4 | Long-run stability (RSSI −79 dBm on the test network) | Weak signal risks drops under load; retest closer to the AP / with a better antenna. |

## How to reproduce the verified tests

```bash
. $HOME/esp/esp-idf/export.sh
cd thea1200-wifi
idf.py set-target esp32s3 && idf.py build          # test 1
idf.py -p /dev/ttyACM0 flash                       # test 2
python3 tools/ppp_probe.py /dev/ttyACM0            # tests 3-6 (PASS)
python3 tests/test_ppp_framing.py                  # test 7
```
