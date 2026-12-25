# Hardware & bridge compatibility

## The compatibility rule that drives board choice

The THEA1200 runs a stock Linux **3.10.65** kernel. Its USB-serial support
(from `amiberry-ref/kernel-3.10.65.config`):

| Driver | Config | Status |
|---|---|---|
| FTDI | `CONFIG_USB_SERIAL_FTDI_SIO` | **=y** (originally verified path) |
| CDC-ACM | `CONFIG_USB_ACM` | **=y** |
| CP210x (CP2102) | `CONFIG_USB_SERIAL_CP210X` | **not set** |
| CH341 | `CONFIG_USB_SERIAL_CH341` | **not set** |
| PL2303 / generic | — | not set |

**Consequence:** a board whose USB bridge is a **CP2102 or CH340** will enumerate
on a modern Fedora host but will **not** appear as a serial device on the
THEA1200. Only **FTDI** or a chip that presents a **CDC-ACM** interface works on
the Amiga. The kernel and NAND must not be modified, so the board is chosen to
fit the kernel — not the other way round.

```mermaid
flowchart TD
    Q["What exposes the board's USB?"] --> CDC["Native USB-Serial/JTAG<br/>(303a:1001)"]
    Q --> CH343["CH343 bridge<br/>(1a86:55d3)"]
    Q --> FTDI["FTDI bridge<br/>(0403:xxxx)"]
    Q --> CP["CP2102 / CH340<br/>(10c4 / 1a86:7523)"]
    CDC --> OK1["✅ CDC-ACM → works<br/>build: make usbcdc"]
    CH343 --> OK2["✅ CDC-ACM → works<br/>build: make flash / roadshow"]
    FTDI --> OK3["✅ FTDI driver → works<br/>build: make flash / roadshow"]
    CP --> NO["❌ no kernel driver<br/>Fedora dev only, not THEA1200"]
```

## Boards that work on the THEA1200

- **ESP32-S3 with a CDC-ACM onboard bridge** (e.g. WCH **CH343**, VID:PID
  `1a86:55d3`) → `/dev/ttyACM0`. The ESP32 side is plain UART0; the bridge
  presents CDC-ACM to USB. Build with `make flash` (MiamiDX) or `make roadshow`.
- **ESP32-S3/S2 native USB or ESP32-C3 USB-Serial/JTAG** (`303a:1001`) →
  CDC-ACM, **bridge-free**. Build with `make usbcdc` (implemented; the
  `serial_transport_usb.c` backend). Best option: no bridge, no 115200 ceiling,
  no reset-on-open.
- Any board with an **onboard FTDI** bridge.

## M5Stack StopWatch: on-screen status

The [M5Stack StopWatch](https://docs.m5stack.com/en/core/StopWatch) (C152) is an
ESP32-S3 with a 1.75" round AMOLED. Its USB port is the chip's native USB
(`303a:1001`), so there is no bridge chip and PPP uses the `usbcdc` transport:

```bash
make stopwatch PORT=/dev/ttyACM0     # native USB + status screen
make provision PORT=/dev/ttyACM0     # Wi-Fi credentials, as for any other board
```

> **Status (25 December 2026): works on a real THEA1200 with firmware 1.0.5.** The
> StopWatch appears as `/dev/ttyACM0`, MiamiDX connects, and MiamiPing gets
> replies from `10.77.0.1`, `1.1.1.1` and `aminet.net`. Roadshow and sustained
> transfers haven't been tested with this board.

The screen shows Wi-Fi state, SSID, IP address and signal; the USB/PPP state and
the Amiga's address; current download/upload rate; and uptime. It dims after 60
seconds without a state change (`THEA_DISPLAY_DIM_SECONDS`); either front button
wakes it. The layout moves a few pixels each minute to limit burn-in.

- Switch the StopWatch on and plug it in before starting Workbench, and leave it
  plugged in while Workbench is running.
- The display code only reads status. If the screen fails to start, the gateway
  carries on without it.
- The board support package and LVGL are downloaded only for this build
  (`main/idf_component.yml`); other builds are unaffected.
- This replaces M5Stack's factory firmware. To be able to go back, save it first:
  `esptool.py --port /dev/ttyACM0 read_flash 0 0x1000000 stopwatch-factory.bin`

## Boards for development only (Fedora)

A CP2102/CH340 ESP32 works fine for Phases 0–2 against Fedora (which has the
cp210x/ch341 drivers) but cannot complete Phase 3 on the THEA1200.

## Wiring / transport

Two S3 devkit USB-C ports are easy to confuse — they both enumerate as
`/dev/ttyACM*`, but carry different things depending on the build:

| Build | PPP goes over | Console goes to |
|---|---|---|
| `make flash` / `roadshow` (UART) | UART0 → onboard bridge "UART" port (`1a86:55d3`) | native USB-Serial/JTAG (`303a:1001`) |
| `make usbcdc` (native USB) | native USB "USB" port (`303a:1001`) | UART0 (GPIO43/44) |

- **UART transport:** PPP on UART0 (GPIO43 TX / GPIO44 RX), explicitly routed via
  `uart_set_pin` — required, because with the console on USB-Serial/JTAG nothing
  else configures UART0's pins. Default baud 115200 (runtime-settable via NVS).
- **Native-USB transport:** PPP on the USB-Serial/JTAG peripheral; console moved
  to UART0 so no diagnostic text ever enters the PPP stream.

Plug the THEA1200 into whichever port matches the build.

## Auto-reset circuit (DTR/RTS)

USB-serial bridges drive **DTR/RTS → EN/IO0** for auto-download/reset. When the
host (pppd, or the THEA1200 opening `serial.device`) asserts DTR, the board may
reset. This firmware tolerates that:

- The PPP server starts in **passive/listen** mode, so after a reset it waits
  silently for MiamiDX's LCP ConfReq and negotiates cleanly.
- Early ROM boot bytes may briefly appear on UART0 at power-on; MiamiDX
  reconnects on the next session. This is expected and non-fatal.

Do **not** burn eFuses or make irreversible changes to work around auto-reset.
If a particular board resets disruptively on every port open, a hardware mod
(cut/strap the DTR/RTS auto-reset line, or add a cap on EN) is the documented
remedy — but try the passive-listen behaviour first.

The **native-USB transport (`make usbcdc`) sidesteps this entirely**: opening
the USB-Serial/JTAG CDC does not reset the running app, and no ROM boot bytes
reach the PPP stream (they go to the UART0 console instead).

## Chip identification (how the board in use was confirmed)

```bash
esptool.py --port /dev/ttyACM0 chip_id    # → ESP32-S3
lsusb | grep -iE "1a86|10c4|0403|303a"     # bridge VID:PID
ls -l /dev/serial/by-id/                   # ttyACM* = CDC-ACM (good); ttyUSB* = vendor driver
```
