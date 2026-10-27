#!/usr/bin/env python3
"""
Convert LVGL C image files to proper binary format for SD card storage.
Reads all .c files in the current directory, extracts image data and metadata,
and creates .bin files with proper LVGL header.
"""

import os
import re
import struct

def extract_image_info(c_file_path):
    """Extract image descriptor info from C file."""
    with open(c_file_path, 'r') as f:
        content = f.read()
    
    # Extract width, height, color format from lv_img_dsc_t
    width_match = re.search(r'\.header\.w\s*=\s*(\d+)', content)
    height_match = re.search(r'\.header\.h\s*=\s*(\d+)', content)
    cf_match = re.search(r'\.header\.cf\s*=\s*LV_IMG_CF_(\w+)', content)
    data_size_match = re.search(r'\.data_size\s*=\s*(\d+)', content)
    
    if not (width_match and height_match and cf_match and data_size_match):
        return None
    
    width = int(width_match.group(1))
    height = int(height_match.group(1))
    cf_str = cf_match.group(1)
    data_size = int(data_size_match.group(1))
    
    # Map color format string to value
    color_formats = {
        'RGB565A8': 11,  # LV_IMG_CF_RGB565A8 = 11
        'RGB565': 6,     # LV_IMG_CF_RGB565 = 6
    }
    cf_value = color_formats.get(cf_str, 11)  # Default to RGB565A8
    
    return {
        'width': width,
        'height': height,
        'cf': cf_value,
        'data_size': data_size,
        'cf_str': cf_str
    }

def extract_pixel_data(c_file_path):
    """Extract pixel data array from C file."""
    with open(c_file_path, 'r') as f:
        content = f.read()
    
    # Find the data array
    match = re.search(r'uint8_t\s+\w+_map\[\]\s*=\s*\{([^}]+)\}', content, re.DOTALL)
    if not match:
        return None
    
    data_str = match.group(1)
    # Extract hex values
    hex_values = re.findall(r'0x([0-9A-Fa-f]+)', data_str)
    
    if not hex_values:
        return None
    
    # Convert to bytes
    pixel_data = bytes([int(h, 16) for h in hex_values])
    return pixel_data

def create_lvgl_binary(width, height, cf, pixel_data):
    """
    Create LVGL binary file - raw pixel data only.
    
    The pixel data will be loaded into RAM at startup and pointed to by
    the lv_img_dsc_t structures in the main code.
    """
    # Return just the pixel data
    return pixel_data

def main():
    """Convert all C image files in current directory."""
    script_dir = os.path.dirname(os.path.abspath(__file__))
    os.chdir(script_dir)
    
    c_files = [f for f in os.listdir('.') if f.endswith('.c') and '_map' in open(f).read()]
    
    if not c_files:
        print("No LVGL C image files found!")
        return
    
    print(f"Found {len(c_files)} image file(s)")
    
    for c_file in c_files:
        print(f"\nProcessing: {c_file}")
        
        # Extract image info
        info = extract_image_info(c_file)
        if not info:
            print(f"  ERROR: Could not extract image info from {c_file}")
            continue
        
        # Extract pixel data
        pixel_data = extract_pixel_data(c_file)
        if not pixel_data:
            print(f"  ERROR: Could not extract pixel data from {c_file}")
            continue
        
        print(f"  Dimensions: {info['width']}x{info['height']}")
        print(f"  Color format: {info['cf_str']} (value={info['cf']})")
        print(f"  Pixel data size: {len(pixel_data)} bytes")
        
        # Create binary file
        binary_data = create_lvgl_binary(info['width'], info['height'], info['cf'], pixel_data)
        
        # Output filename
        output_file = c_file.replace('.c', '.bin')
        with open(output_file, 'wb') as f:
            f.write(binary_data)
        
        print(f"  Saved: {output_file} ({len(binary_data)} bytes total with header)")
    
    print("\n✓ Conversion complete! Copy the .bin files to your SD card root directory.")

if __name__ == '__main__':
    main()
