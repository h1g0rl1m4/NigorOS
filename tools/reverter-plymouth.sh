#!/bin/sh
# Desfaz tools/instalar-plymouth.sh: repõe mkinitcpio.conf e grub, refaz o initramfs e o grub.cfg.
# O pacote plymouth e o tema ficam instalados (inofensivos sem o hook e sem «splash»).
#   sudo tools/reverter-plymouth.sh
set -eu
[ "$(id -u)" = 0 ] || { echo "corre com sudo" >&2; exit 1; }
for f in /etc/mkinitcpio.conf /etc/default/grub; do
    [ -e "$f.pre-plymouth" ] && cp -a "$f.pre-plymouth" "$f" && echo "reposto $f"
done
mkinitcpio -P
grub-mkconfig -o /boot/grub/grub.cfg
echo "Revertido: o próximo arranque volta a mostrar as mensagens de texto."
