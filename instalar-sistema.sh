#!/bin/bash
# Root setup for Puente: virtual camera, Wi-Fi power saving and port open to the home network only. Usage: sudo ./instalar-sistema.sh
set -e; R=$(cd "$(dirname "$0")" && pwd)
pacman -S --needed --noconfirm v4l2loopback-dkms kpipewire libpipewire
echo 'options v4l2loopback devices=1 video_nr=10 card_label="HD 2MP WEBCAM (PC)" exclusive_caps=1' > /etc/modprobe.d/tahoe-puente.conf; echo v4l2loopback > /etc/modules-load.d/tahoe-puente.conf
echo "ACTION!=\"remove\", SUBSYSTEM==\"video4linux\", KERNEL==\"video10\", RUN+=\"/usr/bin/chown $(stat -c %U "$R") /sys%p/uevent\"" > /etc/udev/rules.d/70-tahoe-puente.rules; udevadm control --reload; udevadm trigger --action=change /sys/devices/virtual/video4linux/video10 || true
cc -O2 -Wall -o /usr/local/bin/tahoe-wifi.n "$R/arch/wifi.c"; setcap cap_net_admin=ep /usr/local/bin/tahoe-wifi.n; mv -f /usr/local/bin/tahoe-wifi{.n,}
ufw allow from 192.168.0.0/24 to any port 47800 proto tcp comment 'Puente (monitores del PC)'
