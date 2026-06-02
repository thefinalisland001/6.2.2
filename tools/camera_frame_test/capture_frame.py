#!/usr/bin/env python3
"""从串口抓取 ESP32-S3 摄像头 hex 帧数据，保存为 BMP"""

import argparse, struct, sys
try:
    import serial
except ImportError:
    print("pip install pyserial"); sys.exit(1)

WIDTH, HEIGHT = 640, 480
FRAME_HEX_SIZE = WIDTH * HEIGHT * 2 * 2  # RGB565 → hex: 2 chars/byte

def hex_to_rgb565_bmp(hex_str: str, path: str):
    """hex string → RGB565 → 24-bit BMP"""
    raw = bytes.fromhex(hex_str)
    row_padded = (WIDTH * 3 + 3) & ~3
    pad = row_padded - WIDTH * 3
    filesize = 54 + row_padded * HEIGHT

    with open(path, 'wb') as f:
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

    print(f"Saved: {path} ({filesize} bytes)")

def main():
    p = argparse.ArgumentParser()
    p.add_argument("port", default="COM12", nargs="?")
    p.add_argument("-o", "--output", default="frame.bmp")
    args = p.parse_args()

    ser = serial.Serial(args.port, 115200, timeout=None)
    print(f"Listening on {args.port} @ 115200...")
    print(">> 按一下 ESP32 复位键 <<")
    print()

    # 收集所有 hex 字符（跳过换行和日志）
    marker_start = b"<<<FRAME_START>>>"
    marker_end = b"<<<FRAME_END>>>"
    hex_chars = []
    in_frame = False
    buf = b""

    while True:
        ch = ser.read(1)
        buf += ch

        if not in_frame:
            if marker_start in buf:
                in_frame = True
                idx = buf.index(marker_start) + len(marker_start)
                buf = buf[idx:]  # keep anything after marker
                print(">>> FRAME_START found! Reading hex data...")
            elif len(buf) > 8192:
                buf = buf[-4096:]
            # 打印日志行
            if ch == b'\n' and not in_frame:
                try:
                    line = buf.split(b'\n')[-2].decode('utf-8', errors='replace').strip()
                    if line:
                        print(f"  {line}")
                except: pass
        else:
            # 收集 hex 字符 (只收 0-9 A-F a-f)
            if ch in b'0123456789ABCDEFabcdef':
                hex_chars.append(chr(ch[0]))
            if marker_end in buf:
                in_frame = False
                break

    ser.close()
    hex_str = ''.join(hex_chars)
    print(f"Hex chars collected: {len(hex_str)} (expected {FRAME_HEX_SIZE})")

    if len(hex_str) < FRAME_HEX_SIZE:
        print(f"WARNING: Only {len(hex_str)}/{FRAME_HEX_SIZE} hex chars, truncating...")
        hex_str = hex_str[:FRAME_HEX_SIZE]

    hex_to_rgb565_bmp(hex_str, args.output)
    print("Done!")

if __name__ == "__main__":
    main()
