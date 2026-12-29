#!/usr/bin/env python3
# type.py pipe: simulated keyboard and mouse (needs root). Reads "type code value" lines; for tests only
import fcntl, os, struct, sys, time
pipe = sys.argv[1]
if os.path.exists(pipe): os.unlink(pipe)
os.mkfifo(pipe); os.chmod(pipe, 0o666)
def create(name, keys, axes):
    f = os.open('/dev/uinput', os.O_WRONLY | os.O_NONBLOCK)
    for e in [1] + ([2] if axes else []): fcntl.ioctl(f, 0x40045564, e)
    for k in keys: fcntl.ioctl(f, 0x40045565, k)
    for r in axes: fcntl.ioctl(f, 0x40045566, r)
    os.write(f, struct.pack('80sHHHHI', name, 3, 1, 1, 1, 0) + bytes(4 * 64 * 4))
    fcntl.ioctl(f, 0x5501)
    return f
keyboard = create(b'Test keyboard', range(1, 249), [])
mouse = create(b'Test mouse', range(272, 277), [0, 1, 8, 6])
time.sleep(1); print('ready', flush=True)
while True:
    with open(pipe) as f:
        for line in f:
            a, b, c = map(int, line.split())
            d = keyboard if a == 1 and b < 256 else mouse
            os.write(d, struct.pack('qqHHi', 0, 0, a, b, c) + struct.pack('qqHHi', 0, 0, 0, 0, 0))
