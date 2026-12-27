#!/bin/bash
# Lado Arch, como usuario: compila e instala el servicio. Lo que necesita root está en instalar-sistema.sh
set -e; cd "$(dirname "$0")"
[ -f ~/.config/tahoe/puente/arch.key ] || ./certificados.sh
cmake -S arch -B ~/.cache/tahoe-puente -G Ninja >/dev/null; ninja -C ~/.cache/tahoe-puente >/dev/null
install -Dm755 ~/.cache/tahoe-puente/tahoe-puente ~/.local/bin/tahoe-puente.n; mv -f ~/.local/bin/tahoe-puente{.n,}
# KWin solo deja crear pantallas y mover el ratón a los programas que lo declaran aquí
sed "s|/home/edu|$HOME|" arch/org.tahoe.puente.desktop > ~/.local/share/applications/org.tahoe.puente.desktop
# El menú solo relee las aplicaciones si cambia la carpeta (no basta con reescribir un archivo) y hay una caché por entorno: se rehace la de la sesión
touch ~/.local/share/applications; systemd-run -q --user --wait --collect kbuildsycoca6 2>/dev/null || true
cat > ~/.config/systemd/user/tahoe-puente.service <<S
[Unit]
Description=Puente: monitores, teclado, ratón y cámara del PC
PartOf=graphical-session.target
After=graphical-session.target
[Service]
ExecStart=%h/.local/bin/tahoe-puente
Restart=on-failure
RestartSec=3
[Install]
WantedBy=graphical-session.target
S
# La aplicación Cámara de arch-tahoe usa la cámara del PC mientras esté conectado
mkdir -p ~/.config/tahoe; echo org.tahoe.Puente > ~/.config/tahoe/camara-externa
systemctl --user daemon-reload; systemctl --user enable -q tahoe-puente; systemctl --user restart tahoe-puente
# Programa de Windows
if command -v go >/dev/null; then (cd windows; GOOS=windows CGO_ENABLED=0 go build -trimpath -ldflags "-H windowsgui -s -w" -o ~/.cache/tahoe-puente/Puente.exe .); fi
