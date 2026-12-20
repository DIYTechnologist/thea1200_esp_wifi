#!/usr/bin/env python3
"""
Securely provision Wi-Fi credentials into the ESP32's NVS partition.

Design goal (per project requirements): credentials must never be committed to
version control, baked into the firmware image, or printed to logs. This tool
keeps them entirely offline:

  1. You provide SSID + password locally (prompted, or via a gitignored CSV).
  2. We generate a standalone NVS partition image containing namespace "wifi"
     with keys "ssid" and "pass".
  3. We flash ONLY that NVS partition with esptool — the application firmware
     is untouched, so re-provisioning never requires a full reflash.

The firmware reads wifi/ssid and wifi/pass from NVS at boot. If they are
absent, Wi-Fi stays down (no insecure fallback, no default network).

Usage:
    # interactive (password not echoed, not stored in shell history):
    python3 provision.py --port /dev/ttyUSB0 --ssid MyNetwork

    # non-interactive from a LOCAL, GITIGNORED file (ssid,password per line):
    python3 provision.py --port /dev/ttyUSB0 --from-file wifi_credentials.csv

Requires: ESP-IDF sourced (IDF_PATH set) for nvs_partition_gen.py, and esptool.
NVS partition offset/size must match partitions.csv (defaults: 0x9000 / 0x6000).
"""
import argparse
import getpass
import os
import subprocess
import sys
import tempfile


def find_nvs_gen():
    idf = os.environ.get("IDF_PATH") or os.path.expanduser("~/esp/esp-idf")
    path = os.path.join(idf, "components", "nvs_flash", "nvs_partition_generator",
                        "nvs_partition_gen.py")
    if not os.path.isfile(path):
        sys.exit(f"nvs_partition_gen.py not found at {path}. "
                 "Source ESP-IDF or set IDF_PATH.")
    return path


def read_creds(args):
    if args.from_file:
        with open(args.from_file) as f:
            lines = [l.rstrip("\n") for l in f if l.strip() and not l.lstrip().startswith("#")]
        if not lines:
            sys.exit(f"{args.from_file} is empty")
        if "," in lines[0]:
            # One line: "ssid,password" (comma in the password is fine).
            ssid, password = lines[0].split(",", 1)
        else:
            # Two lines: ssid on the first, password on the second (handles
            # commas in either field).
            ssid = lines[0]
            password = lines[1] if len(lines) > 1 else ""
        return ssid.strip(), password
    ssid = args.ssid or input("Wi-Fi SSID: ").strip()
    password = getpass.getpass("Wi-Fi password (hidden): ")
    return ssid, password


def main():
    ap = argparse.ArgumentParser(description="Flash Wi-Fi credentials to ESP32 NVS")
    ap.add_argument("--port", required=True, help="serial device, e.g. /dev/ttyUSB0")
    ap.add_argument("--ssid", help="Wi-Fi SSID (password prompted securely)")
    ap.add_argument("--from-file", help="local gitignored CSV: ssid,password")
    ap.add_argument("--ppp-baud", type=int,
                    help="PPP UART baud to store in NVS (cfg/baud); omit to keep firmware default")
    ap.add_argument("--baud", type=int, default=460800,
                    help="esptool flashing baud (not the PPP baud)")
    ap.add_argument("--offset", default="0x9000", help="NVS partition offset")
    ap.add_argument("--size", default="0x6000", help="NVS partition size")
    args = ap.parse_args()

    nvs_gen = find_nvs_gen()
    ssid, password = read_creds(args)
    if not ssid:
        sys.exit("Empty SSID.")

    size_int = int(args.size, 0)

    with tempfile.TemporaryDirectory() as tmp:
        csv_path = os.path.join(tmp, "nvs.csv")
        bin_path = os.path.join(tmp, "nvs.bin")
        # NVS CSV format: key,type,encoding,value
        with open(csv_path, "w") as f:
            f.write("key,type,encoding,value\n")
            f.write("wifi,namespace,,\n")
            f.write(f"ssid,data,string,{ssid}\n")
            f.write(f"pass,data,string,{password}\n")
            # Flashing the NVS image replaces the whole partition, so write all
            # settings together. cfg/baud is optional (UART transport only).
            if args.ppp_baud:
                f.write("cfg,namespace,,\n")
                f.write(f"baud,data,u32,{args.ppp_baud}\n")

        print(f"Generating NVS image (size {args.size})...")
        subprocess.run(
            [sys.executable, nvs_gen, "generate", csv_path, bin_path, hex(size_int)],
            check=True,
        )

        print(f"Flashing NVS to {args.port} at offset {args.offset}...")
        subprocess.run(
            ["esptool.py", "--port", args.port, "--baud", str(args.baud),
             "write_flash", args.offset, bin_path],
            check=True,
        )

    # Never print the password; confirm only the SSID (and baud if set).
    extra = f", PPP baud {args.ppp_baud}" if args.ppp_baud else ""
    print(f"Provisioned SSID '{ssid}'{extra}. Power-cycle the ESP32 to connect.")


if __name__ == "__main__":
    main()
