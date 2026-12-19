# Troubleshooting

## Board doesn't appear as a serial device

- **On Fedora:** `ls /dev/ttyACM* /dev/ttyUSB*`, `lsusb`. CH343/CDC-ACM → `ttyACM*`;
  CP2102 → `ttyUSB*`; FTDI → `ttyUSB*`.
- **On the THEA1200:** only FTDI and CDC-ACM enumerate (kernel 3.10.65). A CP2102/CH340
  board will never show up there. Use a CDC-ACM (CH343) or native-USB S3/C3, and set
  `serial_port=/dev/ttyACM0` in the Amiberry/UAE config.

## PPP never negotiates (no LCP response)

Run `python3 tools/ppp_probe.py /dev/ttyACM0`. If it fails:

- **Zero bytes both directions** → UART0 not routed to the bridge pins. Ensure
  `CONFIG_THEA_UART_TX_GPIO=43` / `RX_GPIO=44` (ESP32-S3 UART0 ↔ CH343). This bit us:
  when the console is on USB-Serial/JTAG, nothing else configures UART0's pins, so
  `uart_set_pin()` must run (it does, from those Kconfig defaults).
- **`Dropping ACCM char` / `bad fcs` in device logs** → the sender isn't escaping all
  control chars before negotiation. pppd does this by default; the probe uses
  `TX_ESCAPE_ACCM=0xFFFFFFFF` pre-negotiation. Not a firmware fault.
- **Firmware crash-loop** (`rst:0xc` repeating) → read the boot log with the
  diagnostic build (below). A known cause was calling `esp_netif_ppp_set_auth(NONE)`
  with PAP/CHAP compiled out; it is not called now.

## Reading the device log (console is on USB-Serial/JTAG)

The production build keeps UART0 clean for PPP and logs to the S3 native USB port.
To read logs over the CH343 (`/dev/ttyACM0`) during bring-up, build the diagnostic
overlay (puts the console back on UART0 — never ship it):

```bash
idf.py -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.diag" reconfigure build flash
```
`sdkconfig.diag` also enables lwIP PPP debug (`CONFIG_LWIP_PPP_DEBUG_ON`), which logs
every received frame, ACCM drops, and FCS results — invaluable for framing issues.

## Garbage / `Receive serial link is not 8-bit clean` at connect

Expected transient: opening the port asserts DTR → the board auto-resets → the ROM
boot banner (7-bit text) briefly appears on UART0 before the app starts. The passive
PPP server negotiates on the next ConfReq. If it persists *after* boot, the console
is leaking to UART0 — you are running a diagnostic build; reflash production.

## Internet fails but local ping (10.77.0.1) works

- Wi-Fi not provisioned/connected: `tools/provision.py`, then power-cycle. With no
  credentials the gateway serves only the local PPP link.
- NAPT: enabled automatically on `IP_EVENT_PPP_GOT_IP`. Requires
  `CONFIG_LWIP_IP_FORWARD=y` and `CONFIG_LWIP_IPV4_NAPT=y` (set in defaults).
- DNS: MiamiDX uses its manual 1.1.1.1/1.0.0.1; the server also offers these via IPCP.

## Pages connect but hang on "waiting for response" (MTU/MSS black-hole)

TCP connects and small requests go out, but the reply never arrives, so the
browser hangs. lwIP does **not** MSS-clamp forwarded/NAT'd traffic, so a
full-size (1500-byte) reply from a remote server gets dropped on the way back
through the Wi-Fi/upstream path. Fix: cap the PPP MRU so the Amiga advertises a
smaller TCP MSS — `CONFIG_THEA_PPP_MRU` (default **1400**, set in
`main/Kconfig.projbuild`). Confirm in the boot log: `PPP server listening: ...
mru=1400`. You can also cap it on the Amiga instead (`mtu=1400` in the Roadshow
interface file). Note: `aminet.net` is HTTPS-only — AWeb has no TLS, so that
failure is the browser, not the gateway; test with `http://neverssl.com`.

## Data corruption during binary transfers

- Confirm **XON/XOFF on both ends** and that ACCM negotiated `0x000A0000` (check pppd
  debug: `asyncmap 0xa0000`). Without it, literal 0x11/0x13 in payload get eaten by
  the UART flow control.
- Check for RX overruns in the device log; raise `RX_RING_SIZE` in
  `serial_transport.c` if needed.

## Roadshow (Amiga): `ppp_dialer` fails to dial / no modem

The ESP32 is a direct PPP peer, not a modem. Roadshow must be in nullmodem mode
with no dial step. In `S:PPP-Configurations/ppp-serial` set `nullmodem=yes`,
`checkcarrier=no`, `rtscts=no`, and remove any `dialstring`/`phone`/`username`/
`password` lines. Start with `AddNetInterface PPP` then
`ppp_dialer S:PPP-Configurations/ppp-serial` (not from inside that directory).
If `speed=` is rejected, use `baud=`. Build the firmware with `make roadshow`
(XON/XOFF off) — Roadshow uses no serial flow control, so the XON/XOFF-on
(MiamiDX) build will corrupt data under load.

## Wrong USB port on an ESP32-S3 devkit

PPP is on **UART0 → CH343 bridge** (the "UART" connector, e.g. `1a86:55d3`).
The S3 **native USB** connector (`303a:1001`) is console/logs only — no PPP
there. Connect the Amiga/host PPP client to the CH343/UART port. Either port
can flash the firmware.

## pppd exits immediately in a restricted shell

Some sandboxes kill `pppd` when it manipulates modem-control lines or configures
interface addresses (`local`, explicit `local:remote` IPs). Run pppd in a normal root
shell, or use `tools/ppp_probe.py` which needs only plain serial I/O.
