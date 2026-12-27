# Puente, aplicación común (en desarrollo)

Un solo programa en C++ y Qt 6 para Windows y Linux. Cada equipo puede **prestar** sus monitores, teclado, ratón, cámara y sonido, o **usar** los del otro. Sustituirá a `../arch` y `../windows` cuando los iguale; mientras, conviven.

**Hecho:** identidad, búsqueda en la red, emparejado con código, y todo lo de Windows (presta) a KDE (usa): pantallas, teclado, ratón, sonido, micrófono, cámara y portapapeles. **Falta:** los demás sistemas y los instaladores. El protocolo está en [PROTOCOLO.md](PROTOCOLO.md).

| Archivo | Qué hace |
|---|---|
| `src/identidad.*` | certificado propio y equipos emparejados |
| `src/enlace.*` | una conexión: saludo, emparejado y sesión |
| `src/red.*` | escucha, anuncios y la conexión en marcha |
| `src/canal.*` | conexión aparte para cada cosa que pesa |
| `src/sesion.*` | lo que se comparte mientras hay conexión |
| `src/captura*` | quien presta: teclado, ratón y lista de monitores (Windows) |
| `src/pantalla.*` | quien presta: descomprime con FFmpeg y pinta con OpenGL, en un hilo por monitor |
| `src/destino*` | quien usa: pantallas virtuales, vídeo, teclado y ratón (KDE) |
| `src/aparatos*` | sonido y cámara: los de verdad (WASAPI y Media Foundation) y los virtuales (PipeWire y v4l2loopback) |
| `src/colchon.cpp`, `src/compresor.cpp` | colchón contra los tirones del sonido; cámara a H.264 |
| `src/portapapeles.*` | texto, imágenes y archivos, hasta 100 MB |
| `src/wifi.c` | `puente-wifi`: quita el ahorro del wifi mientras se usa |
| `src/ventana.*` | interfaz |

La cámara y el micrófono solo se encienden mientras algún programa del otro equipo los usa, y la ventana lo dice. Si el micrófono no quita el eco por sí mismo, se usa el quitaecos de Windows. Los ajustes de la cámara van por D-Bus (`org.puente.Puente`, `/Camara`) con la interfaz del Puente anterior, y también con su nombre si está libre.

## Compilar
- Linux (Qt 6.4 o posterior, OpenSSL 3 y FFmpeg; para KDE, también KPipeWire, KGuiAddons y plasma-wayland-protocols; además PipeWire y libswscale): `./instalar-kde.sh`, y una vez `sudo ./instalar-sistema.sh` (cámara virtual, wifi y cortafuegos). O solo compilar con `cmake -B ~/.cache/puente-app -G Ninja && ninja -C ~/.cache/puente-app`
- Windows (Visual Studio 2022 con C++, Qt msvc2022_64, OpenSSL 3 y FFmpeg compartido LGPL): `.\compilar.cmd <Qt> <OpenSSL> <FFmpeg> <salida>`, y `.\empaquetar.cmd` para juntar en una carpeta lo necesario para ejecutarlo.
- `puente --comprobar` dice qué puede hacer el equipo, sin conectarse.

## Probar
`QT_QPA_PLATFORM=offscreen pruebas` usa solo 127.0.0.1 y carpetas temporales. Con `PUENTE_CAPTURAS=carpeta` guarda imágenes de las ventanas. En Windows hay que añadir `-o archivo.txt,txt` para ver el resultado. `pruebas entreEquipos` empareja dos máquinas por un túnel SSH (`PUENTE_SERVIR` y `PUENTE_CONTRA`); con `PUENTE_REAL=segundos` comparte pantallas de verdad, con las ventanas fuera de la vista y sin capturar teclado ni ratón; con `PUENTE_TODO=1`, además, **enciende la cámara y el micrófono y cambia el portapapeles** (lo devuelve al acabar). `PUENTE_APARATOS=camara` o `sonido` mide los aparatos de Windows sin el otro equipo. El lado que usa puede ir dentro de `kwin_wayland --virtual`, con `KWIN_WAYLAND_NO_PERMISSION_CHECKS=1`.
