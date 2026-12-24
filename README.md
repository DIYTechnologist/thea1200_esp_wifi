# THEA1200 Wi-Fi PPP Gateway

Give a THE A1200 (or any Amiga running MiamiDX over `serial.device`) standalone
internet access through a single ESP32 — **no FTDI adapter, no Raspberry Pi, no
Linux PPP server, and no changes to the THEA1200's firmware, kernel, or NAND.**

The Amiga talks PPP over the USB serial link exactly as it already does to a
Linux `pppd`; the ESP32 runs a lwIP PPP **server**, NATs the traffic onto its
Wi-Fi station interface, and reaches the internet.

```mermaid
flowchart TD
    subgraph AMIGA["THEA1200"]
        A["AmigaOS + MiamiDX or Roadshow"]
        B["Amiberry serial.device"]
        A --> B
    end

    subgraph ESP["ESP32"]
        C["USB-Serial Bridge"]
        D["UART0"]
        J["Native USB CDC"]
        E["lwIP PPP Server"]
        F["IPv4 NAPT"]
        G["Wi-Fi STA"]
        C --> D --> E --> F --> G
        J --> E
    end

    subgraph NETWORK["Network"]
        H["Router"]
        I(("Internet"))
        H --> I
    end

    B -->|USB| C
    B -->|USB| J
    G -->|Wi-Fi| H
```

Status: **working and verified end-to-end on real hardware** (ESP32-S3, Fedora
pppd client, and the THEA1200). See [`docs/HARDWARE-TESTS.md`](docs/HARDWARE-TESTS.md)
for captured evidence (LCP/IPCP negotiation, `10.77.0.2`/`10.77.0.1` assignment,
0% packet loss local and to the internet via NAPT).

---

## ⚠️ Read this first: USB-serial bridge compatibility

This is the single thing that determines whether a given board will work with
the THEA1200. The THEA1200's stock kernel (Linux **3.10.65**) only includes
these USB-serial drivers:

| Driver | In stock kernel? | Example chips |
|---|---|---|
| `cdc_acm` (`CONFIG_USB_ACM`) | ✅ yes | CH343, native USB CDC (S2/S3), C3 USB-Serial/JTAG |
| FTDI (`FTDI_SIO`) | ✅ yes | FT232, FT231x |
| CP210x | ❌ **no** | CP2102, CP2104 |
| CH341 | ❌ **no** | CH340 |
| PL2303 / generic | ❌ no | PL2303 |

**Consequence:** a classic ESP32-WROOM board with a **CP2102 or CH340** bridge
will work on a Linux PC (for development) but **will not enumerate on the
THEA1200 at all.** You need a board whose USB bridge presents **CDC-ACM**, or an
FTDI bridge, or an ESP32-S2/S3/C3 using its **native USB**.

The reference board for this project is an **ESP32-S3 with an onboard CH343
bridge** (shows up as `/dev/ttyACM0` = CDC-ACM). Full details and how to check
your own board in [`docs/hardware.md`](docs/hardware.md).

---

## Hardware

- **ESP32-S3** dev board with a **CDC-ACM** USB bridge (e.g. CH343) — recommended
  and the verified target. A classic ESP32 with an **FTDI** bridge also works.
- A 2.4 GHz Wi-Fi network (ESP32 is 2.4 GHz only).
- A standard USB data cable.

On the ESP32-S3 the PPP link uses **UART0** (GPIO43 TX / GPIO44 RX, wired to the
onboard bridge). Diagnostic logs are sent to the S3's separate **USB-Serial/JTAG**
peripheral so they never pollute the PPP byte stream.

## Repository layout

```
thea1200-wifi/
  Makefile                 # convenience wrapper over idf.py + tools
  CMakeLists.txt           # ESP-IDF project
  sdkconfig.defaults       # base config (console on JTAG, PPP server, NAPT)
  sdkconfig.roadshow       # overlay: UART XON/XOFF off (Roadshow)
  sdkconfig.usbcdc         # overlay: PPP over native USB; console on UART0
  sdkconfig.stopwatch      # overlay: M5Stack StopWatch status screen (on top of usbcdc)
  sdkconfig.diag           # overlay: console + PPP debug on UART0 (bring-up)
  sdkconfig.echo           # overlay: Phase-0 serial echo test
  partitions.csv           # nvs @ 0x9000, factory app @ 0x10000
  main/                    # firmware
    main.c                 #   app entry / mode select / wiring
    serial_transport.[ch]  #   UART0 transport: 8N1, HW-flow off, SW XON/XOFF
    serial_transport_usb.c #   native USB-Serial/JTAG transport (bridge-free)
    ppp_server.[ch]        #   lwIP PPPoS server, ACCM, NAPT, reconnect
    wifi_manager.[ch]      #   Wi-Fi STA + auto-reconnect
    configuration.[ch]     #   Wi-Fi credentials from NVS
    status_display.[ch]    #   optional on-screen status (M5Stack StopWatch)
    Kconfig.projbuild      #   project options (IPs, baud, pins, echo mode)
  tools/
    provision.py           # flash Wi-Fi creds into NVS (never into firmware/git)
    ppp_probe.py           # verify the PPP server (LCP) without pppd
    test_ppp.sh            # full Fedora pppd client test (reversible routing)
    test_serial.py         # Phase-0 bridge echo test
  tests/
    test_ppp_framing.py    # host-only unit tests (PPP FCS / HDLC framing)
  docs/
    hardware.md  architecture.md  testing.md  troubleshooting.md  HARDWARE-TESTS.md
  wifi_credentials.csv.example
```

## Prerequisites: ESP-IDF

This project is built with **ESP-IDF v6.0.1** (native build system).

```bash
mkdir -p ~/esp && cd ~/esp
git clone -b v6.0.1 --recursive https://github.com/espressif/esp-idf.git
cd esp-idf && ./install.sh esp32s3
```

Then, **in every shell** where you build/flash:

```bash
. ~/esp/esp-idf/export.sh
```

> Note: ESP-IDF's installer needs Python 3.9–3.13. If your system Python is
> newer (e.g. 3.15), create a 3.13 venv (`uv venv --python 3.13 …`) and point the
> installer at it via `IDF_PYTHON=/path/to/py313 ./install.sh esp32s3`.

## Quick start

```bash
cd thea1200-wifi
. ~/esp/esp-idf/export.sh          # once per shell

make set-target                    # esp32s3 (override: TARGET=esp32c3 ...)
make build                         # build production firmware
make flash PORT=/dev/ttyACM0       # flash app (does not touch Wi-Fi creds)

cp wifi_credentials.csv.example wifi_credentials.csv
$EDITOR wifi_credentials.csv       # put in your SSID + password (git-ignored)
make provision PORT=/dev/ttyACM0   # write creds into NVS only

make probe PORT=/dev/ttyACM0       # confirm the PPP server answers (LCP)
```

Run `make help` for all targets.

## Firmware variants

Two PPP transports and three flow-control/console presets, each a `make` target
(driven by `sdkconfig.*` overlays — no manual menuconfig needed):

| Target | Transport | For |
|---|---|---|
| `make flash` | UART0 via bridge, **XON/XOFF on** | MiamiDX (the proven default) |
| `make roadshow` | UART0 via bridge, **XON/XOFF off** | Roadshow (no serial flow control) |
| `make usbcdc` | **Native USB-Serial/JTAG** (bridge-free) | S2/S3/C3 boards wired to native USB |
| `make stopwatch` | Native USB-Serial/JTAG | [M5Stack StopWatch](docs/hardware.md#m5stack-stopwatch-on-screen-status), with status on its screen |
| `make echo` | current transport, echo loop | Phase-0 bridge test |
| `make diag` | UART0 console + lwIP PPP debug | bring-up logging |

**Native USB (`make usbcdc`)** runs PPP directly over the chip's USB (CDC-ACM),
so there's no bridge chip, no 115200 ceiling, no XON/XOFF, and no DTR
reset-on-open — and the PPP stream is clean from boot because the console moves
to UART0. The THEA1200 accepts it via `cdc_acm` (`/dev/ttyACM0`). Use this when
the board exposes the ESP32's native USB (`303a:1001`) rather than a bridge.

## Wi-Fi provisioning (credentials stay off git and out of the firmware)

Credentials are written only to the ESP32's **NVS partition** — never compiled
into the image, never printed to logs, never committed. `wifi_credentials.csv`
is git-ignored.

```bash
# from the git-ignored file:
make provision

# or interactively (password prompt is hidden):
python3 tools/provision.py --port /dev/ttyACM0 --ssid "YourSSID"
```

Re-provisioning never requires reflashing the application. To wipe everything
including credentials: `make erase`.

**Runtime baud** (UART transport only) is provisioned the same way — stored in
NVS so it's changeable without reflashing. It's bundled with the Wi-Fi write
(flashing NVS replaces the whole partition, so set both together):

```bash
make provision PPP_BAUD=230400
# or: python3 tools/provision.py --port /dev/ttyACM0 --from-file wifi_credentials.csv --ppp-baud 230400
```
Omit it to use the compile-time default (`CONFIG_THEA_UART_BAUD`, 115200). The
native-USB transport ignores baud.

## THEA1200 / MiamiDX configuration

Point Amiberry/UAE at the bridge and keep the proven MiamiDX settings.

Amiberry/UAE:
```
serial_port=/dev/ttyACM0      # CDC-ACM; NOT ttyUSB (stock kernel has no CP210x/CH341)
serial_hardware_ctsrts=false
serial_translate=false
```

MiamiDX:

| Setting | Value |
|---|---|
| Device / Unit | `serial.device` / 0 |
| Baud / format | 115200 / 8N1 |
| Flow control | **XON/XOFF** |
| Modem type | Nullmodem |
| Protocol / Auth | PPP / None |
| IP assignment | PPP negotiation (peer becomes 10.77.0.2) |
| MTU | 1500 |
| Primary / Secondary DNS | 1.1.1.1 / 1.0.0.1 |

Select **Online**, then test:
```
MiamiPing 10.77.0.1      # the ESP32 gateway (local PPP link)
MiamiPing 1.1.1.1        # the internet, via Wi-Fi NAPT
MiamiPing aminet.net     # DNS + internet
```

> **Flow control must match on both ends.** MiamiDX uses **XON/XOFF** — build the
> default firmware (`make flash`), which enables UART XON/XOFF and requests PPP
> ACCM `0x000A0000`. If the two ends disagree, binary payloads corrupt. See
> [`docs/architecture.md`](docs/architecture.md).

### Roadshow (direct/nullmodem)

Roadshow's serial PPP uses **no flow control**, so build the firmware with
XON/XOFF **off**:

```bash
make roadshow          # same source, CONFIG_THEA_UART_SW_FLOWCTRL=n
```

`DEVS:NetInterfaces/PPP`:
```
device=ppp-serial.device
requiresinitdelay=no
```
`S:PPP-Configurations/ppp-serial`:
```
interface=ppp
device=serial.device
unit=0
speed=115200           # use "baud=115200" if your version rejects "speed"
rtscts=no
checkcarrier=no
nullmodem=yes
```
No `dialstring`/`phone`/`username`/`password` lines — those make `ppp_dialer`
try to dial a modem (your ESP32 is a direct peer, so that fails). Start with:
```
AddNetInterface PPP
ppp_dialer S:PPP-Configurations/ppp-serial
```

> **Two USB ports on an S3 devkit:** PPP runs on **UART0 → the CH343 bridge**
> (the "UART" connector; enumerates like `1a86:55d3`). The S3 **native USB** port
> (`303a:1001`) carries only the diagnostic console. Connect the Amiga to the
> **CH343/UART** port; either port can be used to flash.

## Testing

| What | Command | Hardware? |
|---|---|---|
| Host unit tests (PPP FCS/framing) | `make test` | no |
| Phase 0 — bridge echo | `make echo` then `make serial-test` | board |
| PPP server liveness (LCP) | `make probe` | board |
| Full PPP client (pppd) + internet | `make ppp-test PING_IP=1.1.1.1` | board + Wi-Fi |
| THEA1200 end-to-end | MiamiPing (above) | THEA1200 |

`make ppp-test` runs `pppd` (needs `sudo`, and a normal — not sandboxed — shell).
It brings up `ppp0` (10.77.0.2 ↔ 10.77.0.1), pings the gateway, then routes only
`PING_IP` over `ppp0` to prove NAPT to the internet. It adds nothing permanent —
the host route is removed on exit and your normal default route is untouched.

Full procedures: [`docs/testing.md`](docs/testing.md).

## Diagnostics

Production keeps UART0 clean and logs to the S3 USB-Serial/JTAG port. During
bring-up you can instead route the console (and lwIP PPP debug) to UART0 so it's
readable over the bridge:

```bash
make diag          # flashes the diagnostic build — do NOT leave this on for real use
```

Then read it (e.g. `idf.py -p /dev/ttyACM0 monitor`, or raw `cat`). Re-flash the
production build with `make flash` when done.

## Configuration options

`make menuconfig` → **THEA1200 Wi-Fi Gateway**:

- `THEA_ECHO_TEST` — Phase-0 echo mode
- `THEA_UART_NUM` / `THEA_UART_BAUD` — PPP UART (default 0 / 115200)
- `THEA_UART_TX_GPIO` / `THEA_UART_RX_GPIO` — default 43 / 44 (S3 UART0 → CH343)
- `THEA_PPP_LOCAL_IP` / `THEA_PPP_PEER_IP` — default 10.77.0.1 / 10.77.0.2
- `THEA_PPP_DNS1` / `THEA_PPP_DNS2` — DNS offered to the peer (1.1.1.1 / 1.0.0.1)
- `THEA_DISPLAY_M5STACK_STOPWATCH` — status screen on the M5Stack StopWatch (default off)
- `THEA_DISPLAY_DIM_SECONDS` — dim that screen when idle (default 60, 0 = never)

## How it works

- **PPP server:** lwIP PPPoS via `esp_netif` in server mode (`ppp_passive`),
  fixed addresses, no auth, no IPv6/VJ/CCP. ACCM `0x000A0000` is set directly on
  the `ppp_pcb` (persists across reconnects).
- **Routing:** Wi-Fi STA stays the default route; `esp_netif_napt_enable()` on the
  PPP netif masquerades the Amiga's traffic onto Wi-Fi.
- **Transport is isolated** from PPP so a native-USB-CDC backend (S2/S3/C3) can be
  added later without touching the PPP/NAPT code.

Details and the exact ESP-IDF APIs used: [`docs/architecture.md`](docs/architecture.md).
Problems? [`docs/troubleshooting.md`](docs/troubleshooting.md).

## Porting to other ESP32 variants

The transport is isolated from the PPP/NAPT core (`serial_transport.c` for
UART, `serial_transport_usb.c` for native USB), selected by Kconfig. The native
USB-Serial/JTAG backend (`make usbcdc`) already covers ESP32-S3/S2/C3 boards
wired to native USB. `idf.py set-target esp32c3` (etc.) then build as usual.

## Licence & credits

Project firmware is original and provided under the MIT licence (see `LICENSE`).
It builds on **ESP-IDF**, **lwIP** (PPP/PPPoS, NAPT), and `esp_netif`, which retain
their own licences; no upstream source is modified — flow control and ACCM are
configured through public APIs. Inspired by the architecture of
[KevinPequad/esp32-usb-wifi-ppp](https://github.com/KevinPequad/esp32-usb-wifi-ppp)
and Espressif's `eppp_link` / `ppp_connect` examples.
