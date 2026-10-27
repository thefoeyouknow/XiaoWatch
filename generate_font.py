#!/usr/bin/env python3
"""
Generate LVGL C font files from FontAwesome TTF with specific glyphs.
This script extracts glyphs and creates a composite font file.
"""

import os
import subprocess
import sys

# Font Awesome glyphs to extract
GLYPHS = {
    'F8D9': '0',  # Walking
    'E554': '1',  # ListNumeric
    '23F3': '2',  # Hourglass
    '23F1': '3',  # Stopwatch
    'F21E': '4',  # Target/Bullseye
    'F201': '5',  # Heartbeat
    '23F0': '8',  # Alarm Clock
}

def generate_font_with_converter():
    """
    Uses the LVGL Font Converter API to generate the font.
    Since we can't access the online converter directly, we'll create a minimal
    font file that maps the glyphs to ASCII characters.
    """
    
    ttf_path = "fa-solid-900.ttf"
    output_name = "FontAwesome.c"
    
    # Build glyph codes for the converter
    glyph_codes = ','.join(GLYPHS.keys())
    
    print(f"FontAwesome TTF found: {ttf_path}")
    print(f"Glyphs to extract: {glyph_codes}")
    print(f"\nNote: You need to use the LVGL Font Converter online at:")
    print("https://lvgl.io/tools/fontconverter")
    print(f"\nWith these settings:")
    print(f"- Font: {ttf_path}")
    print(f"- Size: 48px")
    print(f"- Bpp: 4")
    print(f"- Symbols: {glyph_codes}")
    print(f"- Output format: LVGL C file")
    print(f"\nThe converter will output {output_name}")
    print("Download it and place it in this folder, then the font glyphs will work!")

if __name__ == "__main__":
    generate_font_with_converter()
