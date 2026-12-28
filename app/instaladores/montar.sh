#!/bin/bash
# Pone en <destino> los archivos del paquete de Linux. Uso: montar.sh <compilado> <destino>. Lo usan hacer-deb.sh y PKGBUILD.
set -e; cd "$(dirname "$0")"
P="$2/usr/lib/puente"
install -Dm755 "$1/puente" "$2/usr/bin/puente"
install -d "$P"
read -ra C <<< "${CFLAGS:--O2} -Wall ${LDFLAGS:-}"
"${CC:-cc}" "${C[@]}" -o "$P/puente-wifi" ../src/wifi.c
"${CC:-cc}" "${C[@]}" -o "$P/puente-dosctrl" ../src/dosctrl.c
"${CC:-cc}" "${C[@]}" -o "$P/puente-camara" camara.c
install -m755 sistema.sh "$P/puente-sistema"
echo 'options v4l2loopback devices=1 video_nr=10 card_label="Puente" exclusive_caps=1' > "$P/modprobe.conf"
echo v4l2loopback > "$P/modules-load.conf"
chmod 644 "$P"/*.conf
install -Dm644 70-puente-camara.rules "$2/usr/lib/udev/rules.d/70-puente-camara.rules"
install -Dm644 org.puente.Puente.desktop "$2/usr/share/applications/org.puente.Puente.desktop"
install -Dm644 puente.png "$2/usr/share/icons/hicolor/256x256/apps/org.puente.Puente.png"
