#!/usr/bin/env python3
"""
Restore individual Font Awesome glyph C files from FontAwesome.c composite file.
This script extracts specific glyphs and creates individual header files that can
be used in the Arduino sketch, or it can regenerate them using the LVGL Font Converter.
"""

import os
import subprocess
import sys

# Font Awesome glyphs mapping: Unicode code point -> file name
GLYPHS = {
    'F8D9': 'Walking.c',        # Walking icon
    'E554': 'ListNumeric.c',    # Numbered list
    '23F3': 'hourglass.c',      # Hourglass
    '23F1': 'stopwatch.c',      # Stopwatch
    'F21E': 'Target.c',         # Bullseye/Target
    'F201': 'Heartbeat.c',      # Heart
    '23F0': 'alarmclock.c',     # Alarm Clock
}

def check_font_converter():
    """Check if lv_font_conv tool is installed."""
    try:
        result = subprocess.run(['lv_font_conv', '--help'], 
                              capture_output=True, timeout=5)
        return result.returncode == 0
    except (FileNotFoundError, subprocess.TimeoutExpired):
        return False

def regenerate_with_lv_font_conv():
    """Regenerate individual glyph files using lv_font_conv tool."""
    ttf_path = "fa-solid-900.ttf"
    
    if not os.path.exists(ttf_path):
        print(f"ERROR: {ttf_path} not found!")
        return False
    
    if not check_font_converter():
        print("ERROR: lv_font_conv not installed. Install with: npm install -g lv_font_tool")
        return False
    
    print("Regenerating individual glyph files using lv_font_conv...")
    
    for unicode_code, filename in GLYPHS.items():
        cmd = [
            'lv_font_conv',
            '--font', ttf_path,
            '--symbols', unicode_code,
            '--size', '48',
            '--bpp', '4',
            '--no-compress',
            '--stride', '1',
            '--align', '1',
            '--format', 'lvgl',
            '--output', filename
        ]
        
        try:
            result = subprocess.run(cmd, capture_output=True, text=True, timeout=30)
            if result.returncode == 0:
                print(f"✓ Created {filename} (glyph {unicode_code})")
            else:
                print(f"✗ Failed to create {filename}: {result.stderr}")
                return False
        except subprocess.TimeoutExpired:
            print(f"✗ Timeout creating {filename}")
            return False
    
    return True

def create_minimal_glyph_files():
    """
    Create minimal individual glyph files for testing.
    These are placeholder files that contain the glyph structure.
    For production, use the LVGL Font Converter online tool.
    """
    print("\n" + "="*70)
    print("RESTORATION GUIDE: Individual Font Awesome Glyph Files")
    print("="*70)
    
    ttf_path = "fa-solid-900.ttf"
    
    if not os.path.exists(ttf_path):
        print(f"\nERROR: {ttf_path} not found in {os.getcwd()}")
        print("\nTo restore the glyph files, you need to use the LVGL Font Converter.")
        return False
    
    print(f"\nFound Font Awesome TTF: {ttf_path}")
    print("\nTo recreate the missing glyph files, use the LVGL Font Converter:")
    print("\n1. Online Tool (Easiest):")
    print("   - Visit: https://lvgl.io/tools/fontconverter")
    print("   - Upload Font: fa-solid-900.ttf")
    print("   - Set Size: 48 px")
    print("   - Set Bpp: 4-bit")
    print("   - Set Options: No compression, Stride 1, Align 1")
    
    print("\n2. For each glyph file, generate separately:")
    print("   (Or generate all at once with comma-separated symbols)\n")
    
    for unicode_code, filename in GLYPHS.items():
        print(f"   • {filename.ljust(20)} → Symbol: U+{unicode_code}")
    
    print("\n3. Download and save each generated C file to this folder")
    print("   OR use Command-line tool (if installed):")
    print("   npm install -g lv_font_tool")
    
    print("\n4. Alternative: Use command batch script below:")
    
    batch_cmd = (
        "For each glyph, run:\n"
        "lv_font_conv --font fa-solid-900.ttf --symbols <UNICODE> --size 48 --bpp 4 "
        "--no-compress --stride 1 --align 1 --format lvgl --output <FILENAME>"
    )
    print(f"   {batch_cmd}\n")
    
    return False

def verify_existing_files():
    """Check which glyph files already exist."""
    existing = []
    missing = []
    
    for unicode_code, filename in GLYPHS.items():
        if os.path.exists(filename):
            size = os.path.getsize(filename)
            existing.append((filename, unicode_code, size))
        else:
            missing.append((filename, unicode_code))
    
    return existing, missing

def main():
    print("XiaoWatch Font Awesome Glyph File Restoration Utility\n")
    
    existing, missing = verify_existing_files()
    
    print("Status of glyph files:")
    print("-" * 70)
    
    if existing:
        print(f"\n✓ Found {len(existing)} existing glyph file(s):")
        for filename, code, size in existing:
            print(f"  • {filename.ljust(20)} (U+{code}) - {size} bytes")
    
    if missing:
        print(f"\n✗ Missing {len(missing)} glyph file(s):")
        for filename, code in missing:
            print(f"  • {filename.ljust(20)} (U+{code})")
    
    print("\n" + "="*70)
    print("RESTORATION OPTIONS")
    print("="*70)
    
    # Try to regenerate with lv_font_conv if available
    if check_font_converter():
        print("\n✓ lv_font_conv tool detected!")
        print("Attempting to regenerate missing glyph files...\n")
        
        if regenerate_with_lv_font_conv():
            print("\n" + "="*70)
            print("✓ SUCCESS: All glyph files regenerated!")
            print("="*70)
            return True
    
    # Fall back to guidance
    print("\nMethod 1: Using LVGL Font Converter Online (RECOMMENDED)")
    print("-" * 70)
    create_minimal_glyph_files()
    
    print("\nMethod 2: Using Command-Line Tool")
    print("-" * 70)
    print("npm install -g lv_font_tool")
    print("Then run this script again.\n")
    
    print("Method 3: Manual Extraction from FontAwesome.c")
    print("-" * 70)
    print("The FontAwesome.c file contains all glyphs. You can extract individual")
    print("glyphs by copying the relevant glyph_bitmap and font structure for each.")
    print("See the inline comments in FontAwesome.c for the converter command used.\n")
    
    return False

if __name__ == "__main__":
    success = main()
    sys.exit(0 if success else 1)
