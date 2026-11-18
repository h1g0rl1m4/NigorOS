#!/bin/sh
# Instala o LightDM com o tema NigorOS, SEM o ativar no arranque (ver tools/ativar-login.sh).
# Corre com sudo.   Reverter: sudo tools/reverter-login.sh
set -eu
RAIZ=$(cd "$(dirname "$0")/.." && pwd)
pacman -S --needed lightdm lightdm-gtk-greeter
guardar() { [ ! -e "$1" ] || [ -e "$1.pre-nigor" ] || cp -a "$1" "$1.pre-nigor"; }
guardar /etc/lightdm/lightdm.conf
guardar /etc/lightdm/lightdm-gtk-greeter.conf
install -m644 "$RAIZ/etc/lightdm/lightdm.conf" /etc/lightdm/lightdm.conf
install -m644 "$RAIZ/etc/lightdm/lightdm-gtk-greeter.conf" /etc/lightdm/lightdm-gtk-greeter.conf
install -d -o lightdm -g lightdm -m755 /var/lib/lightdm/.config /var/lib/lightdm/.config/gtk-3.0
install -m644 -o lightdm -g lightdm "$RAIZ/etc/lightdm/greeter-gtk.css" /var/lib/lightdm/.config/gtk-3.0/gtk.css
install -D -m644 "$RAIZ/share/xsessions/nigoros.desktop" /usr/share/xsessions/nigoros.desktop
install -m755 -o root -g root "$RAIZ/bin/nigor-xsession" /nigor/bin/nigor-xsession
guardar /etc/X11/xorg.conf.d/00-keyboard.conf
install -m644 "$RAIZ/etc/X11/xorg.conf.d/00-keyboard.conf" /etc/X11/xorg.conf.d/00-keyboard.conf
echo "instalado (não ativado). Ensaiar: lightdm --test-mode -d   Ativar: sudo tools/ativar-login.sh"
