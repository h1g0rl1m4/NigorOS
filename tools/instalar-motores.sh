#!/bin/sh
# Motores do CyberSafe: ClamAV + YARA, assinaturas ClamAV e o agente polkit
# gráfico (sem ele o pkexec dos botões «Instalar» do CyberSafe falha sem aviso).
# Corre com sudo. Antes disto o porta-chaves tem de estar em disco (corrigir-keyring.sh).
#   Reverter: sudo systemctl disable --now clamav-freshclam-once.timer && sudo pacman -Rns clamav yara polkit-gnome
set -eu
[ "$(id -u)" = 0 ] || { echo "corre com sudo"; exit 1; }
if findmnt -n /etc/pacman.d/gnupg >/dev/null 2>&1; then
    echo "o porta-chaves ainda está em memória: corre primeiro tools/corrigir-keyring.sh"; exit 1
fi
systemctl daemon-reload   # esquece a unidade tmpfs do live que ficou carregada
pacman -S --needed --noconfirm clamav yara polkit-gnome
# A primeira descarga das bases é grande (~ 300 MB) e leva uns minutos.
echo "a descarregar as bases ClamAV (freshclam)…"
freshclam
# Atualização diária leve (timer) em vez do daemon freshclam sempre ligado.
systemctl enable --now clamav-freshclam-once.timer
echo "---"
echo "clamscan: $(clamscan --version 2>/dev/null || echo FALTA)"
echo "yara:     $(yara --version 2>/dev/null || echo FALTA)"
echo "bases:    $(ls /var/lib/clamav/*.c[lv]d 2>/dev/null | wc -l) ficheiros em /var/lib/clamav"
echo "timer:    $(systemctl is-enabled clamav-freshclam-once.timer)"
echo "polkit:   $([ -x /usr/lib/polkit-gnome/polkit-gnome-authentication-agent-1 ] && echo ok || echo FALTA)"
