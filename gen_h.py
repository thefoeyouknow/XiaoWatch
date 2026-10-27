with open('s140.bin', 'rb') as f:
    data = f.read()
with open('src/sd_data.h', 'w') as f:
    f.write('const uint8_t sd_data[] PROGMEM = {\n')
    for i, b in enumerate(data):
        f.write(f'0x{b:02x}, ')
        if (i+1) % 16 == 0:
            f.write('\n')
    f.write('\n};\n')
    f.write(f'const uint32_t sd_data_len = {len(data)};\n')
