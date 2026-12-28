#!/usr/bin/env python3
# teclea.py tubería: teclado y ratón simulados (hace falta root). Lee líneas «tipo código valor»; solo para las pruebas
import fcntl, os, struct, sys, time
t = sys.argv[1]
if os.path.exists(t): os.unlink(t)
os.mkfifo(t); os.chmod(t, 0o666)
def crear(nombre, teclas, ejes):
    f = os.open('/dev/uinput', os.O_WRONLY | os.O_NONBLOCK)
    for e in [1] + ([2] if ejes else []): fcntl.ioctl(f, 0x40045564, e)
    for k in teclas: fcntl.ioctl(f, 0x40045565, k)
    for r in ejes: fcntl.ioctl(f, 0x40045566, r)
    os.write(f, struct.pack('80sHHHHI', nombre, 3, 1, 1, 1, 0) + bytes(4 * 64 * 4))
    fcntl.ioctl(f, 0x5501)
    return f
teclado = crear(b'Teclado de prueba', range(1, 249), [])
raton = crear(b'Raton de prueba', range(272, 277), [0, 1, 8, 6])
time.sleep(1); print('listo', flush=True)
while True:
    with open(t) as f:
        for l in f:
            a, b, c = map(int, l.split())
            d = teclado if a == 1 and b < 256 else raton
            os.write(d, struct.pack('qqHHi', 0, 0, a, b, c) + struct.pack('qqHHi', 0, 0, 0, 0, 0))
