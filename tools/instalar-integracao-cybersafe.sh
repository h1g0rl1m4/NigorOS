#!/bin/sh
# Instala o painel, o Centro de Segurança e o launcher após atualizar o pacote CyberSafe.
set -eu
raiz=$(cd "$(dirname "$0")/.." && pwd)
[ "$(id -u)" -eq 0 ] || { echo "Executa este instalador num terminal administrativo." >&2; exit 1; }
pacote=$(pacman -Q cybersafe-assistant-nigor) || exit 1
versao=${pacote#* }
[ "$(vercmp "$versao" 0.2.4-5)" -ge 0 ] || {
    echo "Atualiza primeiro o CyberSafe Nigor. Está instalado $versao e é necessário 0.2.4-5 ou posterior." >&2
    exit 1
}
for f in build/nigor-security build/nigor-security-center bin/nigor-exe; do
    [ -x "$raiz/$f" ] || { echo "Falta o executável $f." >&2; exit 1; }
done
for f in build/nigor-security build/nigor-security-center bin/nigor-exe; do
    alvo=/nigor/bin/${f##*/}
    if ! cmp -s "$raiz/$f" "$alvo"; then
        install -m 755 -o root -g root -b -S .pre-cybersafe-0245 "$raiz/$f" "$alvo"
    fi
    cmp "$raiz/$f" "$alvo"
done
echo "Integração instalada. As cópias anteriores têm o sufixo .pre-cybersafe-0245."
