#!/usr/bin/env python3
"""
Inspect Font Awesome OTF file to verify Unicode glyphs exist.
"""

import os
from pathlib import Path

try:
    from fontTools.ttLib import TTFont
    from fontTools.misc.psCharStrings import T2CharString
except ImportError:
    print("Error: fontTools not installed. Install with: pip install fonttools")
    exit(1)

# Target glyphs to check
TARGET_GLYPHS = {
    0xF8D9: "Walking (F8D9)",
    0xE554: "ListNumeric (E554)", 
    0x23F3: "Hourglass (23F3)",
    0x23F1: "Stopwatch (23F1)",
    0xF21E: "Bullseye (F21E)",
    0xF201: "Heartbeat (F201)",
    0x23F0: "AlarmClock (23F0)",
}

font_path = Path("Font Awesome 7 Free-Solid-900.otf")

if not font_path.exists():
    print(f"Error: Font file not found: {font_path}")
    exit(1)

print(f"Inspecting: {font_path}")
print(f"File size: {font_path.stat().st_size / 1024:.1f} KB")
print()

try:
    font = TTFont(str(font_path))
    
    # Get character map
    print("=== CHARACTER MAP (CMAP) ===")
    cmap_table = font['cmap']
    
    print(f"Available CMaps: {len(cmap_table.tables)} tables")
    
    # Try to find the best cmap
    best_cmap = None
    for table in cmap_table.tables:
        print(f"  Table: platform={table.platformID}, encoding={table.platEncID}, format={table.format}")
        if best_cmap is None:
            best_cmap = table.cmap
    
    if not best_cmap:
        print("Error: No cmap found")
        exit(1)
    
    print()
    print("=== CHECKING TARGET GLYPHS ===")
    
    all_found = True
    for unicode_val, glyph_name in TARGET_GLYPHS.items():
        hex_str = f"U+{unicode_val:04X}"
        if unicode_val in best_cmap:
            glyph_id = best_cmap[unicode_val]
            print(f"✓ {hex_str} ({glyph_name}): Found → glyph '{glyph_id}'")
        else:
            print(f"✗ {hex_str} ({glyph_name}): NOT FOUND")
            all_found = False
    
    print()
    print("=== ALL GLYPHS IN FONT ===")
    print(f"Total glyphs: {len(best_cmap)}")
    
    # Show some sample glyphs
    print("\nFirst 30 glyphs:")
    count = 0
    for unicode_val in sorted(best_cmap.keys())[:30]:
        glyph_id = best_cmap[unicode_val]
        if unicode_val < 0x10000:
            print(f"  U+{unicode_val:04X}: {glyph_id}")
        else:
            print(f"  U+{unicode_val:05X}: {glyph_id}")
        count += 1
    
    print()
    if all_found:
        print("✓✓✓ SUCCESS: All target glyphs found in font!")
    else:
        print("✗✗✗ PROBLEM: Some target glyphs not found in font")
        print("\nThis means the LVGL Font Converter can't extract them because")
        print("they don't exist in the Font Awesome OTF file you're using.")
        print("\nTry downloading the official Font Awesome fonts from:")
        print("  https://github.com/FortAwesome/Font-Awesome/releases")

except Exception as e:
    print(f"Error reading font: {e}")
    import traceback
    traceback.print_exc()
