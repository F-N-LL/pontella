#!/bin/bash
# pontella-sistema poner|quitar: lo que el paquete no puede llevar como simples archivos. Lo llama el gestor de paquetes, con root.
# Se puede repetir: hace falta si v4l2loopback se instala después que Pontella, o para abrir el cortafuegos en otra red.
D=/usr/lib/pontella G=/var/lib/pontella
M=/etc/modprobe.d/pontella.conf L=/etc/modules-load.d/pontella.conf
[ "$(id -u)" = 0 ] || { echo "Hay que ejecutarlo con sudo."; exit 1; }
activo() { command -v ufw >/dev/null && LC_ALL=C ufw status 2>/dev/null | grep -q '^Status: active'; }
redes() { ip -o -4 route show scope link | awk '$1 ~ /^(10|192\.168|172\.(1[6-9]|2[0-9]|3[01]))\./ && $3 !~ /^(docker|virbr|veth|br-|tun|wg)/ {print $1}' | sort -u; }
# Solo se quitan los enlaces de este paquete, no lo que haya escrito otro
quitar_camara() { local f; for f in "$M" "$L"; do [[ $(readlink "$f") = "$D"/* ]] && rm -f "$f"; done; }

case "$1" in
poner)
  setcap cap_net_admin=ep $D/pontella-wifi || echo "Pontella: no se podrá quitar el ahorro del wifi."
  { chgrp input $D/pontella-dosctrl && chmod 2755 $D/pontella-dosctrl; } || echo "Pontella: no habrá paso con los dos Ctrl."
  { chgrp video $D/pontella-camara && chmod 2755 $D/pontella-camara; } || echo "Pontella: la cámara virtual no se podrá anunciar."
  udevadm control --reload 2>/dev/null

  # v4l2loopback solo admite una configuración: si ya la tiene otro programa (el Puente anterior, OBS), no se pisa
  otra=$(grep -ls '^options v4l2loopback' /etc/modprobe.d/*.conf /usr/lib/modprobe.d/*.conf | grep -vx "$M")
  if [ -n "$otra" ]; then quitar_camara; echo "Pontella: la cámara virtual ya está configurada en $otra: se deja como está."
  # Al instalarlos juntos, el módulo puede estar descargado y aún sin compilar
  elif ! compgen -G '/usr/src/v4l2loopback-*' >/dev/null && ! modinfo v4l2loopback >/dev/null 2>&1; then
    quitar_camara; echo "Pontella: sin cámara virtual. Para tenerla, instala v4l2loopback-dkms y ejecuta: sudo $D/pontella-sistema poner"
  else
    [ -e "$M" ] || ln -sf $D/modprobe.conf "$M"
    [ -e "$L" ] || ln -sf $D/modules-load.conf "$L"
    if [ -d /sys/module/v4l2loopback ]; then udevadm trigger --action=change /sys/devices/virtual/video4linux/* 2>/dev/null
    elif ! modprobe v4l2loopback 2>/dev/null; then echo "Pontella: la cámara virtual estará lista al reiniciar. Si no aparece y el equipo tiene Secure Boot, hay que firmar el módulo."; fi
  fi

  # Se apunta lo que se abre, para quitar justo eso aunque la red haya cambiado
  if activo; then
    mkdir -p $G; touch $G/ufw
    for r in $(redes); do
      for p in tcp udp; do ufw allow from "$r" to any port 47810 proto $p comment Pontella >/dev/null; done
      grep -qxF "$r" $G/ufw || echo "$r" >> $G/ufw
    done
  fi ;;
quitar)
  quitar_camara
  if [ -f $G/ufw ] && command -v ufw >/dev/null; then
    while read -r r; do for p in tcp udp; do ufw delete allow from "$r" to any port 47810 proto $p >/dev/null </dev/null; done; done < $G/ufw
  fi
  rm -rf $G ;;
*) echo "Uso: pontella-sistema poner|quitar"; exit 2 ;;
esac
exit 0 # nada de esto debe impedir que Pontella se instale o se quite
