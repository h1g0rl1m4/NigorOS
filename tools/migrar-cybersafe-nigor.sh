#!/bin/sh
# Migra o CyberSafe da edição Linux genérica (cybersafe-assistant-linux-lite) para a
# Nigor OS Edition Preview 1 (cybersafe-assistant-nigor 0.2.4-2), preservando o perfil.
# Corre como o utilizador (NÃO com sudo); pede a senha só para o pacman e para /nigor.
#   tools/migrar-cybersafe-nigor.sh       Reverter: tools/reverter-cybersafe-nigor.sh
set -eu
RAIZ=$(cd "$(dirname "$0")/.." && pwd)
NOVO=$RAIZ/build/cybersafe-nigor/cybersafe-assistant-nigor-0.2.4-2-x86_64.pkg.tar.zst
NOVO_SHA=8a72c418448a9f2c0cb16da8ea26583ef7c76cd2b315696e2e1c40b1203e025d
ANTIGO=$RAIZ/build/cybersafe-rollback/cybersafe-assistant-linux-lite-0.2.4-2-x86_64.pkg.tar.zst
ANTIGO_SHA=054879a6c1277c4cabe86a12c5928116fddbb4a720004185df2faa1c61b6dc1f
PERFIL=$HOME/.cybersafe-linux-lite
CONFIG=$HOME/.config/cybersafe-assistant-linux-lite
BACKUP=$HOME/cybersafe-backup-$(date +%Y%m%d-%H%M%S)
[ "$(id -u)" -ne 0 ] || { echo "Corre como utilizador, não com sudo." >&2; exit 1; }

echo "1/7 Verificar pacotes"
echo "$NOVO_SHA  $NOVO" | sha256sum -c -
echo "$ANTIGO_SHA  $ANTIGO" | sha256sum -c -   # rollback tem de existir antes de mexer

echo "2/7 Fechar app e parar serviço"
ESTADO_EN=$(systemctl --user is-enabled cybersafe-linux.service 2>/dev/null || true)
ESTADO_AC=$(systemctl --user is-active cybersafe-linux.service 2>/dev/null || true)
pkill -xf '/opt/cybersafe-assistant-[a-z-]*/cybersafe-assistant-linux-lite' || true   # só a janela: o motor do serviço tem o mesmo comm
systemctl --user stop cybersafe-linux.service || true
sleep 2

echo "3/7 Cópia de segurança em $BACKUP"
mkdir -m 700 "$BACKUP"
# a quarentena é 000 (ilegível de propósito): copia como root, preservando dono e modos
sudo cp -a "$PERFIL" "$CONFIG" "$BACKUP/"
printf 'enabled=%s\nactive=%s\npacote=%s\n' "$ESTADO_EN" "$ESTADO_AC" "$(pacman -Q cybersafe-assistant-linux-lite)" > "$BACKUP/estado.txt"
( cd "$HOME" && find .cybersafe-linux-lite .config/cybersafe-assistant-linux-lite -type f -print0 | sort -z | sudo xargs -0 sha256sum ) > "$BACKUP/manifesto.sha256"
ln -sfn "$BACKUP" "$HOME/cybersafe-backup-ultimo"

echo "4/7 Instalar a edição Nigor (confirma a remoção do linux-lite)"
sudo pacman -U "$NOVO"
pacman -Qkk cybersafe-assistant-nigor | tail -1

echo "5/7 Integridade dos dados (antes de qualquer arranque)"
( cd "$HOME" && sudo sha256sum --quiet -c "$BACKUP/manifesto.sha256" ) && echo "dados idênticos" || echo "AVISO: ficheiros diferentes (ver acima)"

echo "6/7 Componentes Nigor ligados à edição Nigor"
for c in bar security security-center; do
    A=/nigor/bin/nigor-$c
    [ -e "$A.pre-cybersafe-nigor" ] || sudo cp -a "$A" "$A.pre-cybersafe-nigor"
    sudo "$RAIZ/tools/instalar.sh" "$c"
done

echo "7/7 Repor o serviço como estava ($ESTADO_EN / $ESTADO_AC)"
systemctl --user daemon-reload
[ "$ESTADO_AC" != active ] || systemctl --user start cybersafe-linux.service
cybersafe-linux-diagnose || true
cybersafe-nigor-status | tail -c 400; echo
cybersafe-nigor-update check || true
echo "Concluído. Backup: $BACKUP. Barra nova: pkill -x nigor-bar; /nigor/bin/nigor-bar &"
