#!/bin/sh
# Porta-chaves do pacman permanente. A imagem live (archiso) monta um tmpfs em
# /etc/pacman.d/gnupg (etc-pacman.d-gnupg.mount) e recria as chaves a cada arranque;
# no sistema instalado essa unidade ficou, por isso as chaves desaparecem sempre.
# Corre com sudo. A unidade fica guardada em /nigor/arquivo-morto/systemd.
#   Reverter: sudo mv /nigor/arquivo-morto/systemd/etc-pacman.d-gnupg.mount /etc/systemd/system/ && sudo systemctl daemon-reload
set -eu
U=/etc/systemd/system/etc-pacman.d-gnupg.mount
if [ -e "$U" ]; then
    mkdir -p /nigor/arquivo-morto/systemd
    mv "$U" /nigor/arquivo-morto/systemd/
    systemctl daemon-reload
fi
# Os agentes gpg do pacman seguram a pasta: param antes de desmontar.
for s in gpg-agent gpg-agent-browser gpg-agent-extra gpg-agent-ssh dirmngr keyboxd; do
    systemctl stop "$s@etc-pacman.d-gnupg.socket" 2>/dev/null || true
done
gpgconf --homedir /etc/pacman.d/gnupg --kill all 2>/dev/null || true
if findmnt -n /etc/pacman.d/gnupg >/dev/null 2>&1; then
    umount /etc/pacman.d/gnupg 2>/dev/null || umount -l /etc/pacman.d/gnupg
fi
pacman-key --init
pacman-key --populate archlinux
for s in gpg-agent gpg-agent-browser gpg-agent-extra gpg-agent-ssh dirmngr keyboxd; do
    systemctl start "$s@etc-pacman.d-gnupg.socket" 2>/dev/null || true
done
echo "chaves no porta-chaves: $(pacman-key --list-keys 2>/dev/null | grep -c '^pub')"
echo "montado em memória: $(findmnt -n /etc/pacman.d/gnupg >/dev/null 2>&1 && echo sim || echo não)"
