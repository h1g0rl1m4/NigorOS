#!/bin/sh
# Desfaz tools/migrar-cybersafe-nigor.sh: volta ao cybersafe-assistant-linux-lite 0.2.4-2 e
# repõe os binários Nigor anteriores. Os dados ficam no perfil; com --repor-dados também
# repõe a cópia de segurança (a cópia atual é guardada antes em *.antes-de-repor).
# Corre como utilizador (NÃO com sudo).
set -eu
RAIZ=$(cd "$(dirname "$0")/.." && pwd)
ANTIGO=$RAIZ/build/cybersafe-rollback/cybersafe-assistant-linux-lite-0.2.4-2-x86_64.pkg.tar.zst
echo "054879a6c1277c4cabe86a12c5928116fddbb4a720004185df2faa1c61b6dc1f  $ANTIGO" | sha256sum -c -
pkill -xf '/opt/cybersafe-assistant-[a-z-]*/cybersafe-assistant-linux-lite' || true   # só a janela: o motor do serviço tem o mesmo comm
systemctl --user stop cybersafe-linux.service || true
sudo pacman -U "$ANTIGO"
for c in bar security security-center; do
    A=/nigor/bin/nigor-$c
    [ ! -e "$A.pre-cybersafe-nigor" ] || sudo cp -a "$A.pre-cybersafe-nigor" "$A"
done
if [ "${1:-}" = --repor-dados ]; then
    B=$(readlink -f "$HOME/cybersafe-backup-ultimo")
    for d in .cybersafe-linux-lite .config/cybersafe-assistant-linux-lite; do
        mv "$HOME/$d" "$HOME/$d.antes-de-repor"
        cp -a "$B/$(basename "$d")" "$HOME/$d"
    done
    echo "dados repostos de $B"
fi
systemctl --user daemon-reload
grep -q '^active=active' "$(readlink -f "$HOME/cybersafe-backup-ultimo")/estado.txt" && systemctl --user start cybersafe-linux.service
echo "Revertido: $(pacman -Q cybersafe-assistant-linux-lite)"
