import os
import sys
import time
import shutil
import string
import serial
import serial.tools.list_ports
import subprocess

def get_xiao_drive():
    for letter in string.ascii_uppercase:
        drive = letter + ":\\"
        info_file = os.path.join(drive, "INFO_UF2.TXT")
        if os.path.exists(info_file):
            try:
                with open(info_file, "r") as f:
                    content = f.read()
                    if "XIAO" in content or "nRF52840" in content or "Seeed" in content:
                        return drive
            except Exception:
                pass
    return None

def trigger_1200bps():
    ports = serial.tools.list_ports.comports()
    for p in ports:
        if p.vid == 0x2886:
            print(f"[Upload] Found Xiao on {p.device} (VID: {p.vid:#06x}, PID: {p.pid:#06x})")
            if p.pid == 0x0045:
                print("[Upload] Device is already in bootloader mode.")
                return True
            print("[Upload] Triggering bootloader via DFU command and 1200-baud touch...")
            try:
                # 1. Send DFU command at 115200
                with serial.Serial(p.device, 115200, timeout=0.2) as ser:
                    ser.write(b"DFU\r\n")
                    ser.flush()
                time.sleep(0.5)
            except Exception:
                pass
            try:
                # 2. 1200-baud touch
                with serial.Serial(p.device, 1200) as ser:
                    ser.dtr = False
                time.sleep(1.0)
            except Exception:
                pass
            return True
    return False

def convert_to_uf2(build_dir, uf2_path):
    script_dir = os.path.dirname(os.path.abspath(__file__))
    local_uf2 = os.path.join(script_dir, "uf2conv.py")
    pico_uf2 = r"C:\Users\MikeS\.platformio\packages\framework-arduinopico\tools\uf2conv.py"
    
    uf2conv_tool = local_uf2 if os.path.exists(local_uf2) else pico_uf2
    if not os.path.exists(uf2conv_tool):
        print(f"[Error] uf2conv tool not found at {uf2conv_tool}")
        return False
        
    elf_path = os.path.join(build_dir, "firmware.elf")
    hex_path = os.path.join(build_dir, "firmware.hex")
    bin_path = os.path.join(build_dir, "firmware.bin")
    
    # Always generate fresh firmware.hex from firmware.elf with exact 0x27000 VMA
    if os.path.exists(elf_path):
        objcopy_paths = [
            r"C:\Users\MikeS\.platformio\packages\toolchain-gccarmnoneeabi@1.70201.0\bin\arm-none-eabi-objcopy.exe",
            r"C:\Users\MikeS\.platformio\packages\toolchain-gccarmnoneeabi\bin\arm-none-eabi-objcopy.exe",
            "arm-none-eabi-objcopy"
        ]
        for objcopy in objcopy_paths:
            if os.path.exists(objcopy) or objcopy == "arm-none-eabi-objcopy":
                try:
                    subprocess.run([objcopy, "-O", "ihex", elf_path, hex_path], check=True)
                    break
                except Exception:
                    pass

    if os.path.exists(hex_path):
        cmd = [sys.executable, uf2conv_tool, hex_path, "-c", "-f", "0xada52840", "-o", uf2_path]
    elif os.path.exists(bin_path):
        # 0x27000 is the exact SoftDevice S140 v7 application offset on Xiao nRF52840 Sense
        cmd = [sys.executable, uf2conv_tool, bin_path, "-b", "0x27000", "-c", "-f", "0xada52840", "-o", uf2_path]
    else:
        print(f"[Error] Neither firmware.hex nor firmware.bin found in {build_dir}")
        return False

    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode == 0:
        return True
    print(f"[Upload] UF2 conversion error: {res.stderr}")
    return False

def main():
    uf2_only = "--uf2-only" in sys.argv
    args = [a for a in sys.argv[1:] if a != "--uf2-only"]
    arg = args[0] if len(args) > 0 else os.path.join(".pio", "build", "xiaoblesense_adafruit")
    build_dir = os.path.dirname(arg) if os.path.isfile(arg) else arg
    uf2_path = os.path.join(build_dir, "firmware.uf2")
    
    print("[Upload] Converting firmware to UF2 format...")
    if not convert_to_uf2(build_dir, uf2_path):
        print("[Error] Failed to convert firmware to UF2.")
        sys.exit(1)
        
    # Always export XiaoWatch.uf2 directly in project root
    project_root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    root_uf2 = os.path.join(project_root, "XiaoWatch.uf2")
    shutil.copyfile(uf2_path, root_uf2)
    print(f"[UF2] Successfully created: {root_uf2} ({os.path.getsize(root_uf2):,} bytes)")
    
    if uf2_only:
        print("[UF2] Done (--uf2-only requested).")
        sys.exit(0)

    drive = get_xiao_drive()
    if not drive:
        trigger_1200bps()
        print("[Upload] Waiting for XIAO-SENSE drive to mount...")
        for _ in range(20):
            time.sleep(0.5)
            drive = get_xiao_drive()
            if drive:
                break
                
    if not drive:
        print("[Info] XIAO-SENSE drive not mounted automatically.")
        print(f"[Ready] Standalone UF2 is ready at: {root_uf2}")
        print("[Tip] Double-tap the Xiao reset button to mount XIAO-SENSE drive, then drag and drop XiaoWatch.uf2 onto it.")
        sys.exit(0)
        
    print(f"[Upload] XIAO-SENSE mounted at {drive}")
    print(f"[Upload] Flashing firmware.uf2 ({os.path.getsize(uf2_path):,} bytes)...")
    dest = os.path.join(drive, "firmware.uf2")
    shutil.copyfile(uf2_path, dest)
    print("[Upload] Success! Firmware flashed. Watch is restarting.")
    sys.exit(0)

if __name__ == "__main__":
    main()

