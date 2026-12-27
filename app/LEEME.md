# Puente, aplicación común (en desarrollo)

Un solo programa en C++ y Qt 6 para Windows y Linux. Cada equipo puede **prestar** sus monitores, teclado, ratón, cámara y sonido, o **usar** los del otro. Sustituirá a `../arch` y `../windows` cuando los iguale; mientras, conviven.

**Hecho:** identidad, búsqueda en la red, emparejado con código, y pantallas, teclado y ratón de Windows (presta) a KDE (usa). **Falta:** sonido, cámara, portapapeles, quitar el ahorro del wifi, y los demás sistemas. El protocolo está en [PROTOCOLO.md](PROTOCOLO.md).

| Archivo | Qué hace |
|---|---|
| `src/identidad.*` | certificado propio y equipos emparejados |
| `src/enlace.*` | una conexión: saludo, emparejado y sesión |
| `src/red.*` | escucha, anuncios y la conexión en marcha |
| `src/canal.*` | conexión aparte para el vídeo de cada monitor |
| `src/sesion.*` | lo que se comparte mientras hay conexión |
| `src/captura*` | quien presta: teclado, ratón y lista de monitores (Windows) |
| `src/pantalla.*` | quien presta: descomprime con FFmpeg y pinta con OpenGL, en un hilo por monitor |
| `src/destino*` | quien usa: pantallas virtuales, vídeo, teclado y ratón (KDE) |
| `src/ventana.*` | interfaz |

## Compilar
- Linux (Qt 6.4 o posterior, OpenSSL 3 y FFmpeg; para KDE, también KPipeWire y plasma-wayland-protocols): `./instalar-kde.sh`, o solo compilar con `cmake -B ~/.cache/puente-app -G Ninja && ninja -C ~/.cache/puente-app`
- Windows (Visual Studio 2022 con C++, Qt msvc2022_64, OpenSSL 3 y FFmpeg compartido LGPL): `.\compilar.cmd <Qt> <OpenSSL> <FFmpeg> <salida>`, y `.\empaquetar.cmd` para juntar en una carpeta lo necesario para ejecutarlo.
- `puente --comprobar` dice qué puede hacer el equipo, sin conectarse.

## Probar
`QT_QPA_PLATFORM=offscreen pruebas` usa solo 127.0.0.1 y carpetas temporales. Con `PUENTE_CAPTURAS=carpeta` guarda imágenes de las ventanas. En Windows hay que añadir `-o archivo.txt,txt` para ver el resultado. `pruebas entreEquipos` empareja dos máquinas por un túnel SSH (`PUENTE_SERVIR` y `PUENTE_CONTRA`); con `PUENTE_REAL=segundos` comparte pantallas de verdad, con las ventanas fuera de la vista y sin capturar teclado ni ratón. El lado que usa puede ir dentro de `kwin_wayland --virtual`, con `KWIN_WAYLAND_NO_PERMISSION_CHECKS=1`.
