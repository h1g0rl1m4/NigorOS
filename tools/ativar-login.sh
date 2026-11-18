#!/bin/sh
# Liga o ecrã de login do LightDM no arranque. Corre com sudo.
# Se algo falhar: Ctrl+Alt+F2, entrar em texto e  sudo systemctl disable lightdm
set -eu
systemctl enable lightdm.service
systemctl is-enabled lightdm.service
echo "ativo a partir do próximo arranque."
