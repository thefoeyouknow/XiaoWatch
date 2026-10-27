#!/usr/bin/env python3
"""
build_zephyr.py - Build and Flash XiaoWatch for Zephyr OS

Workflow:
1. Executes 'west build -b seeed_xiao_ble zephyr'
2. Converts the resulting zephyr.hex/zephyr.bin to zephyr.uf2 (family 0xADA52840)
3. Detects connected Seeed XIAO bootloader drive and flashes automatically
"""

import os
import sys
import subprocess
import shutil

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
PROJECT_DIR = os.path.abspath(os.path.join(SCRIPT_DIR, ".."))
ZEPHYR_APP_DIR = os.path.join(PROJECT_DIR, "zephyr")
BUILD_DIR = os.path.join(ZEPHYR_APP_DIR, "build")
UF2CONV = os.path.join(SCRIPT_DIR, "uf2conv.py")
UPLOAD_XIAO = os.path.join(SCRIPT_DIR, "upload_xiao.py")

BOARD_TARGET = sys.argv[1] if len(sys.argv) > 1 else "seeed_xiao_ble"

def main():
    print(f"==================================================")
    print(f" XiaoWatch Zephyr OS Build & Flash Pipeline")
    print(f" Target Board: {BOARD_TARGET}")
    print(f" App Path:     {ZEPHYR_APP_DIR}")
    print(f"==================================================")

    # 1. Run west build
    cmd = ["west", "build", "-b", BOARD_TARGET, ZEPHYR_APP_DIR, "-d", BUILD_DIR]
    print(f"\n[1/3] Building with west: {' '.join(cmd)}")
    try:
        res = subprocess.run(cmd, check=True)
    except FileNotFoundError:
        print("[Error] 'west' command not found in PATH.")
        print("Please ensure your Zephyr environment is activated.")
        return 1
    except subprocess.CalledProcessError as e:
        print(f"[Error] Build failed with exit code {e.returncode}")
        return e.returncode

    # 2. Check for output zephyr.hex or zephyr.bin
    hex_path = os.path.join(BUILD_DIR, "zephyr", "zephyr.hex")
    bin_path = os.path.join(BUILD_DIR, "zephyr", "zephyr.bin")
    uf2_path = os.path.join(BUILD_DIR, "zephyr", "zephyr.uf2")

    target_binary = hex_path if os.path.exists(hex_path) else bin_path
    if not os.path.exists(target_binary):
        print(f"[Error] Build output not found in {BUILD_DIR}")
        return 1

    print(f"\n[2/3] Converting {os.path.basename(target_binary)} to UF2...")
    conv_cmd = [
        sys.executable,
        UF2CONV,
        target_binary,
        "-c",
        "-f", "0xADA52840",  # Nordic nRF52840 family
        "-o", uf2_path
    ]
    subprocess.run(conv_cmd, check=True)
    print(f"UF2 Generated: {uf2_path} ({os.path.getsize(uf2_path)} bytes)")

    # 3. Flash to Xiao via upload_xiao.py
    print(f"\n[3/3] Looking for connected Xiao nRF52840...")
    sys.path.insert(0, SCRIPT_DIR)
    import upload_xiao
    drive = upload_xiao.get_xiao_drive()
    if not drive:
        print("Xiao bootloader drive not found. Attempting 1200-bps touch...")
        upload_xiao.trigger_1200bps()
        import time
        for _ in range(10):
            time.sleep(0.5)
            drive = upload_xiao.get_xiao_drive()
            if drive:
                break

    if drive:
        print(f"Flashing to Xiao drive: {drive}")
        dest = os.path.join(drive, "CURRENT.UF2")
        shutil.copyfile(uf2_path, dest)
        print("Success! Firmware flashed. XiaoWatch is rebooting.")
    else:
        print("\nNote: Xiao drive not detected. You can manually drag and drop:")
        print(f"  {uf2_path}")
        print("into your XIAO-BOOT volume.")

    return 0

if __name__ == "__main__":
    sys.exit(main())
