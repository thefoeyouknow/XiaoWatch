#!/usr/bin/env python3
"""
make_ota_zip.py - Pure-Python Nordic Legacy DFU .zip packager for Adafruit nRF52 Bootloader.

Generates xiaowatch_ota.zip from Zephyr's zephyr.bin (zero external dependencies):
  - Computes CRC-16-CCITT (init 0xFFFF, poly 0x1021) matching Nordic nRF5 SDK crc16_compute()
  - Writes zephyr.dat init packet (device_type, device_rev, app_version, sd_req[], crc16)
  - Writes manifest.json (format-version 0.5, dfu_version 0.5)
  - Bundles manifest.json + zephyr.bin + zephyr.dat into xiaowatch_ota.zip

Usage:
  py -3 scripts/make_ota_zip.py
  py -3 scripts/make_ota_zip.py --bin zephyr/build/zephyr/zephyr.bin --out xiaowatch_ota.zip --sd-req 0x0123
"""
import argparse
import json
import os
import struct
import zipfile


def crc16_ccitt(data: bytes, init: int = 0xFFFF) -> int:
    """Nordic nRF5 SDK crc16_compute() (bit-wise nibble/byte form matching bootloader)."""
    crc = init
    for byte in data:
        crc = ((crc >> 8) & 0xFF) | ((crc << 8) & 0xFFFF)
        crc ^= byte
        crc ^= (crc & 0xFF) >> 4
        crc ^= (crc << 12) & 0xFFFF
        crc ^= ((crc & 0xFF) << 5) & 0xFFFF
    return crc & 0xFFFF


def parse_sd_req(text: str) -> list[int]:
    out = []
    for part in text.split(","):
        p = part.strip()
        if not p:
            continue
        out.append(int(p, 0) & 0xFFFF)
    if not out:
        raise ValueError("At least one --sd-req value is required")
    return out


def build_init_packet(
    crc16: int,
    sd_req: list[int],
    device_type: int = 0x0052,
    device_rev: int = 0xFFFF,
    app_version: int = 0xFFFFFFFF,
) -> bytes:
    header = struct.pack("<HHIH", device_type, device_rev, app_version, len(sd_req))
    reqs = b"".join(struct.pack("<H", r) for r in sd_req)
    crc = struct.pack("<H", crc16)
    return header + reqs + crc


def main() -> int:
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    parser = argparse.ArgumentParser(description="Build Nordic Legacy DFU .zip for XiaoWatch BLE OTA")
    parser.add_argument(
        "--bin",
        default=os.path.join(root, "zephyr", "build", "zephyr", "zephyr.bin"),
        help="Input Zephyr application binary (default: zephyr/build/zephyr/zephyr.bin)",
    )
    parser.add_argument(
        "--out",
        default=os.path.join(root, "xiaowatch_ota.zip"),
        help="Output DFU zip archive path (default: xiaowatch_ota.zip)",
    )
    parser.add_argument(
        "--sd-req",
        default="0x0123,0x0100,0x00B6,0xFFFE",
        help="Comma-separated SoftDevice FWID(s) (default: 0x0123,0x0100,0x00B6,0xFFFE covering S140 7.3/7.0/6.1 + wildcard)",
    )
    parser.add_argument("--device-type", default="0x0052", help="Init packet device_type (default: 0x0052 required by Adafruit_nRF52_Bootloader)")
    parser.add_argument("--device-rev", default="0xFFFF", help="Init packet device_rev (default: 0xFFFF wildcard)")
    parser.add_argument("--app-version", default="0xFFFFFFFF", help="Init packet app_version (default: 0xFFFFFFFF wildcard)")
    args = parser.parse_args()

    if not os.path.isfile(args.bin):
        print(f"[Error] Binary not found: {args.bin}")
        return 1

    with open(args.bin, "rb") as f:
        fw_bytes = f.read()

    sd_req = parse_sd_req(args.sd_req)
    device_type = int(args.device_type, 0) & 0xFFFF
    device_rev = int(args.device_rev, 0) & 0xFFFF
    app_version = int(args.app_version, 0) & 0xFFFFFFFF

    crc = crc16_ccitt(fw_bytes)
    dat_bytes = build_init_packet(crc, sd_req, device_type, device_rev, app_version)

    manifest = {
        "manifest": {
            "format-version": 0.5,
            "dfu_version": 0.5,
            "application": {
                "bin_file": "zephyr.bin",
                "dat_file": "zephyr.dat",
                "init_packet_data": {
                    "application_version": app_version,
                    "device_revision": device_rev,
                    "device_type": device_type,
                    "firmware_crc16": crc,
                    "softdevice_req": sd_req,
                },
            },
        }
    }

    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    with zipfile.ZipFile(args.out, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        zf.writestr("manifest.json", json.dumps(manifest, indent=2) + "\n")
        zf.writestr("zephyr.bin", fw_bytes)
        zf.writestr("zephyr.dat", dat_bytes)

    print(
        f"[OTA] Created {args.out} ({os.path.getsize(args.out)} bytes) | "
        f"bin={len(fw_bytes)} B | dat={len(dat_bytes)} B | crc16=0x{crc:04X} | "
        f"sd_req={[hex(x) for x in sd_req]}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
