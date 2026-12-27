#!/bin/bash
# Enseña la cámara del PC en una ventana, como en un espejo. Al cerrarla, la cámara se apaga.
if ! v4l2-ctl -d /dev/video10 --all 2>/dev/null | grep -q "Video Capture"; then
  notify-send -a Cámara -i camera-web "La cámara no está conectada" "Abre Puente en el PC y pulsa Conectar."; exit 1
fi
exec ffplay -v error -f v4l2 -fflags nobuffer -flags low_delay -framedrop -vf hflip -window_title Cámara -x 960 -y 540 /dev/video10
