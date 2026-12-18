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

## Boards that work on the THEA1200

- **ESP32-S3 with a CDC-ACM onboard bridge** (e.g. WCH **CH343**, VID:PID
  `1a86:55d3`) → appears as `/dev/ttyACM0`. **This is the target of this
  firmware.** The ESP32 side is plain UART0; the bridge presents CDC-ACM to USB.
- **ESP32-S3/S2 native USB (TinyUSB CDC)** or **ESP32-C3 USB-Serial/JTAG** →
  also CDC-ACM. A future transport backend (Phase 5); not needed for 115200.
- Any board with an **onboard FTDI** bridge.

## Boards for development only (Fedora)

A CP2102/CH340 ESP32 works fine for Phases 0–2 against Fedora (which has the
cp210x/ch341 drivers) but cannot complete Phase 3 on the THEA1200.

## Wiring / transport

- PPP runs on **UART0** at 115200 8N1. On the S3 devkit UART0 is the connector
  wired to the onboard CDC bridge — the port the THEA1200 plugs into.
- Logs/console are routed to the S3 **USB-Serial/JTAG** peripheral
  (`CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y`) so no diagnostic text ever enters the
  PPP byte stream.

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

## Chip identification (how the board in use was confirmed)

```bash
esptool.py --port /dev/ttyACM0 chip_id    # → ESP32-S3
lsusb | grep -iE "1a86|10c4|0403|303a"     # bridge VID:PID
ls -l /dev/serial/by-id/                   # ttyACM* = CDC-ACM (good); ttyUSB* = vendor driver
```
