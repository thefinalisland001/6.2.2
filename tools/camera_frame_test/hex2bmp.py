#!/usr/bin/env python3
"""从串口日志文件中提取 hex 帧数据，转为 BMP"""

import sys, struct, re, os

WIDTH, HEIGHT = 640, 480
FRAME_BYTES = WIDTH * HEIGHT * 2       # 614400 bytes RGB565
FRAME_HEX = FRAME_BYTES * 2            # 1228800 hex chars

def hex_to_bmp(hex_str: str, out_path: str):
    raw = bytes.fromhex(hex_str)
    row_padded = (WIDTH * 3 + 3) & ~3
    pad = row_padded - WIDTH * 3
    filesize = 54 + row_padded * HEIGHT

    with open(out_path, 'wb') as f:
        f.write(b'BM')
        f.write(struct.pack('<I', filesize))
        f.write(b'\x00\x00\x00\x00')
        f.write(struct.pack('<I', 54))
        f.write(struct.pack('<I', 40))
        f.write(struct.pack('<i', WIDTH))
        f.write(struct.pack('<i', -HEIGHT))
        f.write(struct.pack('<H', 1))
        f.write(struct.pack('<H', 24))
        f.write(struct.pack('<I', 0))
        f.write(struct.pack('<I', row_padded * HEIGHT))
        f.write(struct.pack('<i', 2835))
        f.write(struct.pack('<i', 2835))
        f.write(struct.pack('<I', 0))
        f.write(struct.pack('<I', 0))

        for y in range(HEIGHT):
            row = bytearray()
            for x in range(WIDTH):
                off = (y * WIDTH + x) * 2
                lo, hi = raw[off], raw[off + 1]
                rgb565 = (hi << 8) | lo
                r = (rgb565 >> 11) & 0x1F
                g = (rgb565 >> 5) & 0x3F
                b = rgb565 & 0x1F
                row.append((b * 255 + 15) // 31)
                row.append((g * 255 + 31) // 63)
                row.append((r * 255 + 15) // 31)
            f.write(row)
            if pad:
                f.write(b'\x00' * pad)

    print(f"Saved: {out_path} ({filesize} bytes)")


def main():
    if len(sys.argv) < 2:
        print("Usage: python hex2bmp.py <serial_log.txt> [output.bmp]")
        print("  Reads a text file, extracts hex chars between FRAME_START/FRAME_END")
        print("  or if no markers, extracts all hex chars from the file.")
        sys.exit(1)

    in_path = sys.argv[1]
    out_path = sys.argv[2] if len(sys.argv) > 2 else in_path.replace('.txt', '.bmp')

    with open(in_path, 'r', encoding='utf-8', errors='replace') as f:
        text = f.read()

    # 提取最后一帧: 最后一个 FRAME_START → 紧接着的 FRAME_END
    start = text.rfind('<<<FRAME_START>>>')
    if start >= 0:
        end = text.find('<<<FRAME_END>>>', start)
        if end > start:
            text = text[start:end]
            print(f"Last frame at pos {start}..{end}, segment length={end-start}")

    # 提取所有 hex 字符
    hex_chars = re.findall(r'[0-9A-Fa-f]', text)
    hex_str = ''.join(hex_chars)

    if len(hex_str) < FRAME_HEX:
        print(f"WARNING: only {len(hex_str)} hex chars (need {FRAME_HEX})")
        if len(hex_str) < 100:
            print("ERROR: not enough hex data found")
            sys.exit(1)
    elif len(hex_str) > FRAME_HEX:
        print(f"Trimming from {len(hex_str)} to {FRAME_HEX} hex chars")
        hex_str = hex_str[:FRAME_HEX]

    hex_to_bmp(hex_str, out_path)

if __name__ == '__main__':
    main()
