#!/bin/sh
# Desfaz o ecrã de login: volta ao login de texto no tty1 + startx. Corre com sudo.
# --remover-pacotes também desinstala o LightDM.
set -eu
systemctl disable lightdm.service 2>/dev/null || true
for f in /etc/lightdm/lightdm.conf /etc/lightdm/lightdm-gtk-greeter.conf; do
    [ -e "$f.pre-nigor" ] && cp -a "$f.pre-nigor" "$f"
done
rm -f /usr/share/xsessions/nigoros.desktop /var/lib/lightdm/.config/gtk-3.0/gtk.css
[ -e /etc/X11/xorg.conf.d/00-keyboard.conf.pre-nigor ] && cp -a /etc/X11/xorg.conf.d/00-keyboard.conf.pre-nigor /etc/X11/xorg.conf.d/00-keyboard.conf || rm -f /etc/X11/xorg.conf.d/00-keyboard.conf
[ "${1:-}" = --remover-pacotes ] && pacman -Rns lightdm-gtk-greeter lightdm
echo "revertido: no próximo arranque volta o login de texto."
