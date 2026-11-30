#!/usr/bin/env python3
"""
flash_zephyr.py - Buttonless UF2 flasher for XiaoWatch Zephyr firmware.

Triggers 1200-baud auto-DFU over USB CDC ACM (VID 0x2886), waits for the
XIAO-SENSE / XIAO-BOOT UF2 drive to mount, and copies zephyr.uf2 to it.
Works on Windows with zero extra Python packages (uses .NET SerialPort fallback).
"""
import os
import shutil
import string
import subprocess
import sys
import time

try:
    import serial
    import serial.tools.list_ports
except ImportError:
    serial = None


def find_xiao_uf2_drive():
    for letter in string.ascii_uppercase:
        drive = letter + ":\\"
        info = os.path.join(drive, "INFO_UF2.TXT")
        if os.path.exists(info):
            try:
                with open(info, "r") as f:
                    txt = f.read()
                if any(k in txt for k in ("XIAO", "nRF52840", "Seeed")):
                    return drive
            except OSError:
                pass
    return None


def trigger_1200_dfu_powershell():
    ps = (
        "$devs = Get-PnpDevice -PresentOnly -Class Ports -Status OK | "
        "Where-Object { $_.InstanceId -match 'VID_2886' }; "
        "foreach ($d in $devs) { "
        "  if ($d.FriendlyName -match '(COM\\d+)') { "
        "    $com = $Matches[1]; "
        "    Write-Output \"[Flash] Found XiaoWatch on $com ($($d.InstanceId))\"; "
        "    if ($d.InstanceId -match 'PID_0045') { exit 0 } "
        "    Write-Output \"[Flash] Sending 1200-baud DFU touch to $com...\"; "
        "    try { "
        "      $p = New-Object System.IO.Ports.SerialPort $com,1200,None,8,one; "
        "      $p.DtrEnable = $false; $p.Open(); Start-Sleep -Milliseconds 60; $p.Close(); "
        "    } catch { } "
        "    exit 0; "
        "  } "
        "} "
        "exit 1"
    )
    res = subprocess.run(["powershell", "-NoProfile", "-Command", ps],
                         capture_output=True, text=True)
    if res.stdout.strip():
        print(res.stdout.strip())
    return res.returncode == 0


def trigger_1200_dfu():
    if serial is not None:
        for p in serial.tools.list_ports.comports():
            if p.vid == 0x2886:
                print("[Flash] Found XiaoWatch on %s (VID=0x%04X, PID=0x%04X)" % (p.device, p.vid, p.pid))
                if p.pid == 0x0045:
                    print("[Flash] Already in UF2 bootloader.")
                    return True
                print("[Flash] Sending 1200-baud DFU touch...")
                try:
                    with serial.Serial(p.device, 1200) as ser:
                        ser.dtr = False
                        time.sleep(0.06)
                except Exception as e:
                    print("[Flash] Serial touch note: %s" % e)
                return True
        print("[Flash] No XiaoWatch COM port found (VID 0x2886).")
        return False
    return trigger_1200_dfu_powershell()


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    uf2_path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(root, "zephyr.uf2")
    if not os.path.isfile(uf2_path):
        print("[Error] UF2 file not found: %s" % uf2_path)
        sys.exit(1)

    drive = find_xiao_uf2_drive()
    if not drive:
        trigger_1200_dfu()
        print("[Flash] Waiting for XIAO UF2 drive...")
        for _ in range(25):
            time.sleep(0.4)
            drive = find_xiao_uf2_drive()
            if drive:
                break

    if not drive:
        print("[Error] XIAO UF2 drive did not mount. Hold 'DFU' in Settings or double-tap reset.")
        sys.exit(1)

    size = os.path.getsize(uf2_path)
    dest = os.path.join(drive, os.path.basename(uf2_path))
    print("[Flash] Copying %s (%d bytes) -> %s" % (os.path.basename(uf2_path), size, drive))
    shutil.copyfile(uf2_path, dest)
    print("[Flash] Done! XiaoWatch is rebooting into new firmware.")


if __name__ == "__main__":
    main()
