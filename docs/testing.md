# Testing procedures

All commands assume ESP-IDF is sourced and the board is on `/dev/ttyACM0`
(adjust as needed). `BRIDGE` here is the onboard CH343 (CDC-ACM).

## Host-only unit tests (no hardware)

```bash
python3 tests/test_ppp_framing.py      # PPP FCS-16, HDLC escape/unescape, LCP frame
```

## Phase 0 — bridge echo test

1. Build with echo-test mode:
   ```bash
   idf.py menuconfig   # THEA1200 Wi-Fi Gateway → "Phase 0: serial echo-test mode" = y
   idf.py build && idf.py -p /dev/ttyACM0 flash
   ```
2. Host check:
   ```bash
   python3 tools/test_serial.py /dev/ttyACM0
   ```
   Note: the firmware enables UART XON/XOFF, so the `xon-xoff` raw-echo case is
   expected to drop 0x11/0x13 (the UART consumes them). That is correct flow-control
   behaviour, not a transport fault.
3. On the THEA1200 with NComm (Device `serial.device`, Unit 0, 115200 8N1, local echo
   off): typed characters echo back. Confirms the THEA1200 enumerates the bridge as
   `/dev/ttyACM*` (CDC-ACM) and Amiberry opens it.

Disable echo-test and rebuild before PPP testing.

## Phase 2 — PPP server validation

### Option A: LCP probe (works even where pppd is restricted)

```bash
python3 tools/ppp_probe.py /dev/ttyACM0
```
Expected: `PASS` with `LCP Conf-Ack` and `LCP Conf-Req` frames from the ESP32.
This confirms transport, HDLC framing/FCS, and ACCM(0x000A0000) escaping on real
hardware. It does not drive IPCP to completion — use pppd for that.

### Option B: full Fedora pppd client

The ESP32 is the server (10.77.0.1); it assigns the peer 10.77.0.2 via IPCP, so the
client does not specify addresses:

```bash
sudo tools/test_ppp.sh /dev/ttyACM0            # local link up + ping 10.77.0.1
sudo tools/test_ppp.sh /dev/ttyACM0 1.1.1.1    # also route one target over PPP
```
Or directly:
```bash
sudo pppd /dev/ttyACM0 115200 noauth xonxoff passive nodetach debug \
  nodefaultroute noipv6 novj noccp local
ip addr show ppp0        # expect peer 10.77.0.2, gateway 10.77.0.1
ping -c5 -I ppp0 10.77.0.1
```
Do not add `defaultroute`; keep Fedora's own internet path intact.

## Phase 3 — THEA1200 / MiamiDX

Set Amiberry/UAE `serial_port=/dev/ttyACM0` (CDC-ACM; the stock kernel has no
CP210x/CH341 driver — see `docs/hardware.md`). Keep the proven MiamiDX config:

| Setting | Value |
|---|---|
| Device / Unit | serial.device / 0 |
| Baud / format | 115200 / 8N1 |
| Flow control | **XON/XOFF** |
| Modem type | Nullmodem |
| Protocol / Auth | PPP / None |
| IP assignment | PPP negotiation (peer = 10.77.0.2) |
| MTU | 1500 |
| DNS | 1.1.1.1 / 1.0.0.1 |

Select Online, then:
```
MiamiPing 10.77.0.1     # local link
MiamiPing 1.1.1.1       # internet via NAPT
MiamiPing aminet.net    # DNS + internet
```
Also test a sustained binary transfer and payloads containing 0x11/0x13, and
verify reconnection after disconnect and after ESP32 power-cycle.

### Roadshow instead of MiamiDX

Roadshow uses no serial flow control, so flash the XON/XOFF-off build first:
`make roadshow`. Then use the nullmodem interface config (no dialing) documented
in the README's "Roadshow (direct/nullmodem)" section and start with
`ppp_dialer S:PPP-Configurations/ppp-serial`. Connect the Amiga to the CH343/UART
port (not the S3 native-USB port, which is console only).

## Provisioning Wi-Fi

```bash
python3 tools/provision.py --port /dev/ttyACM0 --ssid "YourSSID"
```
Credentials go only into the NVS partition; the app firmware is untouched.
