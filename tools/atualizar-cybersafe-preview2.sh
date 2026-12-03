#!/bin/bash
# Atualização manual da pré-release. Executar na sessão habitual, num terminal local.
set -euo pipefail
raiz=$(cd "$(dirname "$0")/.." && pwd)
dados=${1:-"$HOME/Downloads/CyberSafe-Nigor-Preview-2"}
nome=cybersafe-assistant-nigor-0.2.4-5-x86_64.pkg.tar.zst
sha=f3e7d8df42eb8d8f014e8800de1ea30d9732e964282e48fc76973e4bdc45decc
anterior="$raiz/build/cybersafe-nigor/cybersafe-assistant-nigor-0.2.4-2-x86_64.pkg.tar.zst"
sha_anterior=8a72c418448a9f2c0cb16da8ea26583ef7c76cd2b315696e2e1c40b1203e025d

[[ $EUID -ne 0 ]] || { echo "Executa como utilizador da sessão." >&2; exit 1; }
[[ $(pacman -Q cybersafe-assistant-nigor) == 'cybersafe-assistant-nigor 0.2.4-2' ]] || {
    echo "Este procedimento destina-se à atualização da versão Nigor 0.2.4-2." >&2
    exit 1
}
printf '%s  %s\n' "$sha" "$dados/$nome" "$sha_anterior" "$anterior" | sha256sum -c -
test -x "$raiz/build/nigor-security" && test -x "$raiz/build/nigor-security-center"
sudo -v

temporario=$(sudo mktemp -d /var/tmp/cybersafe-preview2.XXXXXXXX)
retomar=()
finalizar() {
    local resultado=$?
    if (( ${#retomar[@]} )); then
        systemctl --user daemon-reload || resultado=1
        systemctl --user start "${retomar[@]}" || resultado=1
    fi
    sudo rm -f -- "$temporario/$nome" || resultado=1
    sudo rmdir -- "$temporario" || resultado=1
    return "$resultado"
}
trap finalizar EXIT

sudo install -m 600 -- "$dados/$nome" "$temporario/$nome"
printf '%s  %s\n' "$sha" "$temporario/$nome" | sudo sha256sum -c -

for unidade in cybersafe-clamd.service cybersafe-linux.service; do
    if systemctl --user is-active --quiet "$unidade"; then retomar+=("$unidade"); fi
done
systemctl --user stop cybersafe-linux.service cybersafe-clamd.service

backup=$(sudo mktemp -d "$HOME/cybersafe-backup-pre-preview2.XXXXXXXX")
for perfil in "$HOME/.cybersafe-linux-lite" "${XDG_CONFIG_HOME:-$HOME/.config}/cybersafe-assistant-linux-lite"; do
    if [[ -d $perfil ]]; then sudo cp -a -- "$perfil" "$backup/"; fi
done
printf 'Cópia de segurança do perfil em %s\n' "$backup"

sudo pacman -U -- "$temporario/$nome"
sudo "$raiz/tools/instalar-integracao-cybersafe.sh"
pacman -Q cybersafe-assistant-nigor
