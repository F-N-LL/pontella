# Puente, aplicación común (en desarrollo)

Un solo programa en C++ y Qt 6 para Windows y Linux. Cada equipo puede **prestar** sus monitores, teclado, ratón, cámara y sonido, o **usar** los del otro. Sustituirá a `../arch` y `../windows` cuando los iguale; mientras, conviven.

**Hecho:** identidad, búsqueda en la red, emparejado con código y conexión con papeles. Todavía no se comparte nada. El protocolo está en [PROTOCOLO.md](PROTOCOLO.md).

| Archivo | Qué hace |
|---|---|
| `src/identidad.*` | certificado propio y equipos emparejados |
| `src/enlace.*` | una conexión: saludo, emparejado y sesión |
| `src/red.*` | escucha, anuncios y la conexión en marcha |
| `src/ventana.*` | interfaz |

## Compilar
- Linux (Qt 6.4 o posterior y OpenSSL 3): `cmake -B ~/.cache/puente-app -G Ninja && ninja -C ~/.cache/puente-app`
- Windows (Visual Studio 2022 con C++, Qt msvc2022_64 y OpenSSL 3): `.\compilar.cmd <Qt> <OpenSSL> <salida>`. Para ejecutarlo, las carpetas `bin` de Qt y OpenSSL tienen que estar en el `PATH`.

## Probar
`QT_QPA_PLATFORM=offscreen pruebas` usa solo 127.0.0.1 y carpetas temporales. Con `PUENTE_CAPTURAS=carpeta` guarda imágenes de las ventanas. En Windows hay que añadir `-o archivo.txt,txt` para ver el resultado. `pruebas entreEquipos` empareja dos máquinas por un túnel SSH (`PUENTE_SERVIR` y `PUENTE_CONTRA`).
