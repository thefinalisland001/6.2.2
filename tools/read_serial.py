import serial
import time

s = serial.Serial('COM9', 115200, timeout=0.1)
# Wait a moment for the chip to boot after hard reset
time.sleep(1.0)

print("Reading...", flush=True)
deadline = time.time() + 15
while time.time() < deadline:
    data = s.read(4096)
    if data:
        print(data.decode(errors='replace'), end='', flush=True)
    else:
        time.sleep(0.05)
s.close()
print("\nDone.")
