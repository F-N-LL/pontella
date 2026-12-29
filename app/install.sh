#!/bin/bash
# KDE or GNOME, as a regular user: builds and installs Pontella in ~/.local. Needs no root and doesn't touch the earlier Puente.
set -e; cd "$(dirname "$0")"
S=${XDG_CACHE_HOME:-$HOME/.cache}/pontella
cmake -S . -B "$S" -G Ninja >/dev/null; ninja -C "$S" pontella >/dev/null
install -Dm755 "$S/pontella" ~/.local/bin/pontella.n; mv -f ~/.local/bin/pontella{.n,}
for n in 16 24 32 48 256; do install -Dm644 icons/pontella-$n.png "${XDG_DATA_HOME:-$HOME/.local/share}/icons/hicolor/${n}x$n/apps/io.github.paell0.Pontella.png"; done
# KWin only lets the executable listed here create displays and move the pointer
D=${XDG_DATA_HOME:-$HOME/.local/share}/applications; mkdir -p "$D"
cat > "$D/io.github.paell0.Pontella.desktop" <<A
[Desktop Entry]
Type=Application
Name=Pontella
Comment=Use the monitors, keyboard and mouse of another computer
Comment[es]=Usa los monitores, el teclado y el ratón de otro equipo
Exec=$HOME/.local/bin/pontella
Icon=io.github.paell0.Pontella
Categories=Network;
X-KDE-Wayland-Interfaces=zkde_screencast_unstable_v1,org_kde_kwin_fake_input,ext_data_control_manager_v1
A
# The menu and KWin reload the list using the session cache
touch "$D"; command -v kbuildsycoca6 >/dev/null && systemd-run -q --user --wait --collect kbuildsycoca6 2>/dev/null || true
echo "Installed. Open it from the applications menu."
