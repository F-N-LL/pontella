#!/bin/bash
# Tras cambiar textos: 1) ejecutarlo, 2) traducir lo que quede «unfinished» en pontella_en.ts, 3) ejecutarlo otra vez. Necesita qt6-tools.
# El .qm se guarda en el repositorio para que compilar no pida más herramientas.
set -e; cd "$(dirname "$0")"
Q=${QT_TOOLS:-$(command -v qtpaths6 >/dev/null && qtpaths6 --query QT_INSTALL_BINS || echo /usr/lib/qt6/bin)}
"$Q/lupdate" ../src -no-obsolete -locations none -source-language es -target-language en_US -ts pontella_en.ts
"$Q/lrelease" pontella_en.ts -qm pontella_en.qm
if grep -q 'type="unfinished"' pontella_en.ts; then echo "Quedan textos sin traducir."; exit 1; fi
