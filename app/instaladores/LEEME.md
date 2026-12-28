# Instaladores de Puente

| Archivo | Qué hace |
|---|---|
| `hacer-instalador.cmd`, `puente.iss` | Windows, con Inno Setup 6.3 o posterior |
| `hacer-deb.sh` | Ubuntu y Debian: `.deb` |
| `PKGBUILD`, `puente.install` | Arch |
| `montar.sh` | los archivos del paquete, comunes a Linux |
| `sistema.sh` | `puente-sistema`: permisos, cámara virtual y cortafuegos al instalar y al quitar (lo que hace `../instalar-sistema.sh` a mano) |
| `camara.c`, `70-puente-camara.rules` | `puente-camara`: anuncia la cámara virtual a PipeWire |
| `licencias/` | las de las bibliotecas que van en el instalador de Windows |

## Hacerlos
- **Windows:** `.\hacer-instalador.cmd <Qt> <OpenSSL> <FFmpeg> <compilado> <salida>`, después de `..\compilar.cmd`. El instalador no va firmado: SmartScreen avisará.
- **Ubuntu:** `./hacer-deb.sh [salida]`, una vez en cada versión (el paquete de 24.04 no vale en 26.04). Hace falta lo que dice `../LEEME.md` para compilar. En 26.04, para que Plasma pueda usar, también `extra-cmake-modules libkpipewire-dev libkf6guiaddons-dev plasma-wayland-protocols`. Se instala con `sudo apt install ./puente_*.deb`.
- **Arch:** `BUILDDIR=/tmp/puente makepkg -s`, y `sudo pacman -U puente-*.pkg.tar.zst`. La cámara virtual es opcional: `v4l2loopback-dkms` y las cabeceras del núcleo.

Quien ya usara `../instalar.sh` debe borrar antes `~/.local/bin/puente` y `~/.local/share/applications/org.puente.Puente.desktop`: tapan a los del paquete, y KWin no le daría permiso.

## Lo que hay que saber
- **Cortafuegos.** Windows: puerto 47810 solo en redes privadas; si la red está marcada como pública, no conectará. Linux: solo si ufw está activo, y solo para las redes conectadas al instalar; en otra red, `sudo /usr/lib/puente/puente-sistema poner`. Con otro cortafuegos hay que abrirlo a mano.
- **Cámara virtual.** Para anunciarla hay que escribir en un archivo del núcleo que solo puede tocar root. El paquete se lo permite al grupo `video`, y `puente-camara` lleva ese grupo. No admite argumentos, solo toca la cámara de Puente y solo obedece a quien ya puede usarla (el usuario que está sentado delante). Nadie tiene que entrar en ningún grupo.
- **Al desinstalar** en Windows se pregunta si borrar la identidad y los equipos emparejados. En Linux se quedan en `~/.config/puente-app`.
- **Pantallas virtuales en Windows:** las pone [Virtual Display Driver](https://github.com/VirtualDrivers/Virtual-Display-Driver) 26.12.3 (MIT, firmado por SignPath), que va tal cual en `controlador/`: si cambia un solo byte, su firma deja de valer. El servicio `PuentePantallas` crea los monitores al conectar y los quita al soltar. Al desinstalar se quita el servicio; el controlador se queda en el almacén de Windows, sin hacer nada, por si lo usa otro programa.
