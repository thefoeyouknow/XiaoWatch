#!/usr/bin/env python3
"""
Extract and regenerate individual Font Awesome glyph files from FontAwesome.c
This script creates individual C files for each glyph that can be compiled
and included in the Arduino sketch.
"""

import os
import re

# Mapping of unicode codes to file names and glyph indices
GLYPH_MAPPING = {
    'F8D9': {'file': 'Walking.c', 'index': 1, 'name': 'walking'},
    'E554': {'file': 'ListNumeric.c', 'index': 2, 'name': 'listnumeric'},
    '23F3': {'file': 'hourglass.c', 'index': 3, 'name': 'hourglass'},
    '23F1': {'file': 'stopwatch.c', 'index': 4, 'name': 'stopwatch'},
    'F21E': {'file': 'Target.c', 'index': 5, 'name': 'target'},
    'F201': {'file': 'Heartbeat.c', 'index': 6, 'name': 'heartbeat'},
    '23F0': {'file': 'alarmclock.c', 'index': 8, 'name': 'alarm'},
}

def read_font_file(filename):
    """Read the composite font file."""
    try:
        with open(filename, 'r', encoding='utf-8', errors='ignore') as f:
            return f.read()
    except FileNotFoundError:
        print(f"ERROR: {filename} not found!")
        return None

def extract_glyph_bitmap_range(font_content, glyph_index):
    """
    Extract the bitmap data indices for a specific glyph from the glyph_dsc array.
    Returns (start_index, end_index) of the bitmap data.
    """
    # Find glyph_dsc array
    glyph_dsc_pattern = r'static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc\[\] = \{(.*?)\};'
    match = re.search(glyph_dsc_pattern, font_content, re.DOTALL)
    
    if not match:
        return None
    
    glyph_dsc_content = match.group(1)
    
    # Split by entries (each entry is a struct initialization)
    entries = re.findall(r'\{\.bitmap_index = (\d+), \.adv_w = (\d+), \.box_w = (\d+), \.box_h = (\d+), \.ofs_x = (-?\d+), \.ofs_y = (-?\d+)\}', glyph_dsc_content)
    
    if glyph_index >= len(entries):
        return None
    
    current_entry = entries[glyph_index]
    current_start = int(current_entry[0])
    
    # Find the next entry's start index to determine current end
    if glyph_index + 1 < len(entries):
        next_start = int(entries[glyph_index + 1][0])
        current_end = next_start - 1
    else:
        current_end = None  # Will need to calculate from bitmap length
    
    return current_start, current_end

def extract_bitmap_section(font_content, start_idx, end_idx):
    """Extract the bitmap bytes for a specific glyph."""
    # Find glyph_bitmap array
    bitmap_pattern = r'static LV_ATTRIBUTE_LARGE_CONST const uint8_t glyph_bitmap\[\] = \{(.*?)\};'
    match = re.search(bitmap_pattern, font_content, re.DOTALL)
    
    if not match:
        return None
    
    bitmap_content = match.group(1)
    
    # Extract all hex numbers
    hex_pattern = r'0x[0-9a-fA-F]+'
    hex_values = re.findall(hex_pattern, bitmap_content)
    
    if end_idx is None:
        end_idx = len(hex_values) - 1
    
    # Ensure indices are within bounds
    if start_idx >= len(hex_values):
        return None
    
    end_idx = min(end_idx, len(hex_values) - 1)
    
    return hex_values[start_idx:end_idx + 1]

def create_individual_glyph_file(font_content, unicode_code, glyph_info):
    """
    Create an individual glyph C file from the composite font.
    """
    filename = glyph_info['file']
    glyph_index = glyph_info['index']
    glyph_name = glyph_info['name']
    
    # Extract glyph descriptor
    bitmap_range = extract_glyph_bitmap_range(font_content, glyph_index)
    if not bitmap_range:
        print(f"ERROR: Could not extract bitmap range for {filename}")
        return False
    
    start_idx, end_idx = bitmap_range
    bitmap_data = extract_bitmap_section(font_content, start_idx, end_idx)
    
    if not bitmap_data:
        print(f"ERROR: Could not extract bitmap data for {filename}")
        return False
    
    # Extract glyph descriptor info
    glyph_dsc_pattern = r'static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc\[\] = \{(.*?)\};'
    match = re.search(glyph_dsc_pattern, font_content, re.DOTALL)
    
    if not match:
        return False
    
    glyph_dsc_content = match.group(1)
    entries = re.findall(
        r'\{\.bitmap_index = (\d+), \.adv_w = (\d+), \.box_w = (\d+), \.box_h = (\d+), \.ofs_x = (-?\d+), \.ofs_y = (-?\d+)\}',
        glyph_dsc_content
    )
    
    if glyph_index >= len(entries):
        return False
    
    entry = entries[glyph_index]
    adv_w = entry[1]
    box_w = entry[2]
    box_h = entry[3]
    ofs_x = entry[4]
    ofs_y = entry[5]
    
    # Format bitmap data with proper indentation
    bitmap_str = ', '.join(bitmap_data)
    # Add line breaks every 16 values for readability
    lines = []
    for i in range(0, len(bitmap_data), 16):
        chunk = ', '.join(bitmap_data[i:i+16]) + ','
        lines.append('    ' + chunk)
    bitmap_formatted = '\n'.join(lines[:-1]) + '\n    ' + lines[-1].rstrip(',')
    
    # Create the C file content
    guard_name = filename.replace('.', '_').upper()
    
    c_content = f"""/*******************************************************************************
 * Size: 48 px
 * Bpp: 4
 * Glyph: U+{unicode_code} ({glyph_name.upper()})
 * This file was auto-extracted from FontAwesome.c
 ******************************************************************************/

#ifdef __has_include
    #if __has_include("lvgl.h")
        #ifndef LV_LVGL_H_INCLUDE_SIMPLE
            #define LV_LVGL_H_INCLUDE_SIMPLE
        #endif
    #endif
#endif

#ifdef LV_LVGL_H_INCLUDE_SIMPLE
    #include "lvgl.h"
#else
    #include "lvgl/lvgl.h"
#endif


#ifndef {guard_name}
#define {guard_name} 1
#endif

#if {guard_name}

/*-----------------
 *    BITMAPS
 *----------------*/

/*Store the image of the glyph*/
static LV_ATTRIBUTE_LARGE_CONST const uint8_t glyph_bitmap[] = {{
{bitmap_formatted}
}};

/*---------------------
 *  GLYPH DESCRIPTION
 *--------------------*/

static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc[] = {{
    {{.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0}} /* id = 0 reserved */,
    {{.bitmap_index = 0, .adv_w = {adv_w}, .box_w = {box_w}, .box_h = {box_h}, .ofs_x = {ofs_x}, .ofs_y = {ofs_y}}}
}};

/*---------------------
 *  CHARACTER MAPPING
 *--------------------*/

static const uint16_t unicode_list_0[] = {{
    0x0
}};

/*Collect the unicode lists and glyph_id offsets*/
static const lv_font_fmt_txt_cmap_t cmaps[] =
{{
    {{
        .range_start = 48, .range_length = 1, .glyph_id_start = 1,
        .unicode_list = unicode_list_0, .glyph_id_ofs_list = NULL, .list_length = 1, .type = LV_FONT_FMT_TXT_CMAP_SPARSE_TINY
    }}
}};

/*--------------------
 *  ALL CUSTOM DATA
 *--------------------*/

#if LVGL_VERSION_MAJOR == 8
/*Store all the custom data of the font*/
static lv_font_fmt_txt_glyph_cache_t cache;
#endif

#if LVGL_VERSION_MAJOR >= 8
static const lv_font_fmt_txt_dsc_t font_dsc = {{
#else
static lv_font_fmt_txt_dsc_t font_dsc = {{
#endif
    .glyph_bitmap = glyph_bitmap,
    .glyph_dsc = glyph_dsc,
    .cmaps = cmaps,
    .kern_dsc = NULL,
    .kern_scale = 0,
    .cmap_num = 1,
    .bpp = 4,
    .kern_classes = 0,
    .bitmap_format = 0,
#if LVGL_VERSION_MAJOR == 8
    .cache = &cache
#endif

}};

/*-----------------
 *  PUBLIC FONT
 *----------------*/

/*Initialize a public general font descriptor*/
#if LVGL_VERSION_MAJOR >= 8
const lv_font_t {glyph_name} = {{
#else
lv_font_t {glyph_name} = {{
#endif
    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,    /*Function pointer to get glyph's data*/
    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,    /*Function pointer to get glyph's bitmap*/
    .line_height = 43,          /*The maximum line height required by the font*/
    .base_line = 3,             /*Baseline measured from the bottom of the line*/
#if !(LVGL_VERSION_MAJOR == 6 && LVGL_VERSION_MINOR == 0)
    .subpx = LV_FONT_SUBPX_NONE,
#endif
#if LV_VERSION_CHECK(7, 4, 0) || LVGL_VERSION_MAJOR >= 8
    .underline_position = 0,
    .underline_thickness = 0,
#endif
    .static_bitmap = 0,
    .dsc = &font_dsc,          /*The custom font data. Will be accessed by `get_glyph_bitmap/dsc` */
#if LV_VERSION_CHECK(8, 2, 0) || LVGL_VERSION_MAJOR >= 9
    .fallback = NULL,
#endif
    .user_data = NULL,
}};

#endif /*#if {guard_name}*/
"""
    
    try:
        with open(filename, 'w', encoding='utf-8') as f:
            f.write(c_content)
        return True
    except Exception as e:
        print(f"ERROR: Failed to write {filename}: {e}")
        return False

def main():
    print("="*70)
    print("Font Awesome Glyph File Extractor")
    print("="*70)
    print("\nExtracting individual glyphs from FontAwesome.c...\n")
    
    font_content = read_font_file('FontAwesome.c')
    if not font_content:
        return False
    
    success_count = 0
    fail_count = 0
    
    for unicode_code, glyph_info in sorted(GLYPH_MAPPING.items()):
        filename = glyph_info['file']
        
        print(f"Creating {filename.ljust(20)} (U+{unicode_code})...", end=' ')
        
        if create_individual_glyph_file(font_content, unicode_code, glyph_info):
            file_size = os.path.getsize(filename)
            print(f"✓ ({file_size} bytes)")
            success_count += 1
        else:
            print("✗ FAILED")
            fail_count += 1
    
    print("\n" + "="*70)
    print(f"RESULTS: {success_count} created, {fail_count} failed")
    print("="*70)
    
    if success_count == len(GLYPH_MAPPING):
        print("\n✓ SUCCESS: All glyph files have been created!")
        print("\nFiles created:")
        for unicode_code, glyph_info in sorted(GLYPH_MAPPING.items()):
            print(f"  • {glyph_info['file'].ljust(20)} → U+{unicode_code}")
        return True
    else:
        print(f"\n⚠ WARNING: {fail_count} file(s) failed to create.")
        return False

if __name__ == "__main__":
    import sys
    success = main()
    sys.exit(0 if success else 1)
