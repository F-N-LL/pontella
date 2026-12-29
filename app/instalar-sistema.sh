#!/bin/bash
# Linux, with sudo, once: what Pontella cannot do as a regular user. Usage: sudo ./instalar-sistema.sh [quitar]
#  - the virtual camera (v4l2loopback, /dev/video10)
#  - pontella-wifi, which disables Wi-Fi power saving while in use and does nothing else
#  - pontella-dosctrl, which reports pressing both Ctrl keys together to switch to the other computer, and local mouse/keyboard activity; nothing else
#  - port 47810 in ufw, only for the local network and only if ufw is active
set -e; cd "$(dirname "$0")"
[ "$(id -u)" = 0 ] && [ -n "$SUDO_USER" ] || { echo "Hay que ejecutarlo con sudo desde tu usuario."; exit 1; }
M=/etc/modprobe.d/pontella.conf L=/etc/modules-load.d/pontella.conf U=/etc/udev/rules.d/70-pontella.rules W=/usr/local/bin/pontella-wifi C=/usr/local/bin/pontella-dosctrl
activo() { command -v ufw >/dev/null && ufw status | grep -q '^Status: active\|^Estado: activo'; }
redes() { ip -o -4 route show scope link | awk '$1 ~ /^(10|192\.168|172\.(1[6-9]|2[0-9]|3[01]))\./ && $3 !~ /^(docker|virbr|veth|br-|tun|wg)/ {print $1}' | sort -u; }

if [ "$1" = quitar ]; then
  rm -f "$M" "$L" "$U" "$W" "$C"
  if activo; then for r in $(redes); do for p in tcp udp; do ufw delete allow from "$r" to any port 47810 proto $p; done; done; fi
  echo "Quitado. La cámara virtual desaparece al reiniciar; el paquete v4l2loopback se queda, por si lo usa otro programa."
  exit
fi

if command -v pacman >/dev/null; then
  # The module is built for each installed kernel: its headers are required
  mapfile -t c < <(for k in /usr/lib/modules/*/pkgbase; do echo "$(cat "$k")-headers"; done)
  pacman -S --needed --noconfirm v4l2loopback-dkms gcc "${c[@]}"
elif command -v apt-get >/dev/null; then
  apt-get install -y v4l2loopback-dkms gcc libc6-dev libcap2-bin "linux-headers-$(uname -r)"
else echo "Instala a mano v4l2loopback y gcc, y vuelve a ejecutarlo."; modinfo v4l2loopback >/dev/null; fi

T=$(mktemp); trap 'rm -f "$T"' EXIT
gcc -O2 -Wall -o "$T" src/wifi.c
install -m755 "$T" "$W"; setcap cap_net_admin=ep "$W"
gcc -O2 -Wall -o "$T" src/dosctrl.c
install -m2755 -g input "$T" "$C"

# If another program already configured it (earlier Puente, OBS), don't overwrite it: only one configuration is supported
otra=$(grep -ls '^options v4l2loopback' /etc/modprobe.d/*.conf | grep -v "^$M$" || true)
if [ -n "$otra" ]; then echo "La cámara virtual ya está configurada en $otra: se deja como está."
else
  echo 'options v4l2loopback devices=1 video_nr=10 card_label="Pontella" exclusive_caps=1' > "$M"
  echo v4l2loopback > "$L"
  # To announce the camera to PipeWire once frames start arriving, the user must be able to write to its uevent
  echo "ACTION!=\"remove\", SUBSYSTEM==\"video4linux\", KERNEL==\"video10\", RUN+=\"$(command -v chown) $SUDO_USER /sys%p/uevent\"" > "$U"
  udevadm control --reload
  if [ -d /sys/module/v4l2loopback ]; then echo "La cámara virtual estará lista al reiniciar."
  else modprobe v4l2loopback || echo "La cámara virtual no arranca. Si el equipo tiene Secure Boot, hay que firmar el módulo; si se acaba de actualizar el núcleo, reiniciar."; fi
fi

if activo; then for r in $(redes); do for p in tcp udp; do ufw allow from "$r" to any port 47810 proto $p comment Pontella; done; done; fi
echo "Listo."
