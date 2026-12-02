#!/bin/sh
# Arranque gráfico do NigorOS (Plymouth): fundo vinho-escuro com o emblema ao centro até ao login.
# Corre com sudo:  sudo tools/instalar-plymouth.sh
# Cópias: /etc/mkinitcpio.conf.pre-plymouth e /etc/default/grub.pre-plymouth.
# Reverter: sudo tools/reverter-plymouth.sh
# Emergência sem reverter: no menu do GRUB, «e» e apagar «splash» da linha linux (ou Esc
# durante o arranque para ver as mensagens). A imagem «fallback» do initramfs fica intacta.
set -eu
[ "$(id -u)" = 0 ] || { echo "corre com sudo" >&2; exit 1; }
RAIZ=$(cd "$(dirname "$0")/.." && pwd)
TEMA=/usr/share/plymouth/themes/nigoros
EMBLEMA=/nigor/share/branding/nigor-emblem.png

pacman -S --needed --noconfirm plymouth

# Tema: o «spinner» do Plymouth com as cores e o emblema do NigorOS.
mkdir -p "$TEMA"
cp -a /usr/share/plymouth/themes/spinner/. "$TEMA/"
rm -f "$TEMA/spinner.plymouth"
if [ -r "$EMBLEMA" ]; then
    ffmpeg -loglevel error -y -i "$EMBLEMA" -vf "scale=160:-1" "$TEMA/watermark.png"
fi
cat > "$TEMA/nigoros.plymouth" <<EOF
[Plymouth Theme]
Name=NigorOS
Description=Arranque do NigorOS: emblema ao centro sobre o vinho-escuro
ModuleName=two-step

[two-step]
Font=Cantarell 12
TitleFont=Cantarell Light 30
ImageDir=$TEMA
DialogHorizontalAlignment=.5
DialogVerticalAlignment=.382
TitleHorizontalAlignment=.5
TitleVerticalAlignment=.382
HorizontalAlignment=.5
VerticalAlignment=.75
WatermarkHorizontalAlignment=.5
WatermarkVerticalAlignment=.45
Transition=none
TransitionDuration=0.0
BackgroundStartColor=0x141014
BackgroundEndColor=0x141014
ProgressBarBackgroundColor=0x39232e
ProgressBarForegroundColor=0xc64a70
MessageBelowAnimation=true

[boot-up]
UseEndAnimation=false

[shutdown]
UseEndAnimation=false

[reboot]
UseEndAnimation=false

[updates]
SuppressMessages=true
ProgressBarShowPercentComplete=true
UseProgressBar=true
Title=A instalar atualizações...
SubTitle=Não desligue o computador

[system-upgrade]
SuppressMessages=true
ProgressBarShowPercentComplete=true
UseProgressBar=true
Title=A atualizar o sistema...
SubTitle=Não desligue o computador

[firmware-upgrade]
SuppressMessages=true
ProgressBarShowPercentComplete=true
UseProgressBar=true
Title=A atualizar o firmware...
SubTitle=Não desligue o computador
EOF

# initramfs: hook plymouth logo a seguir ao systemd (antes de autodetect).
[ -e /etc/mkinitcpio.conf.pre-plymouth ] || cp -a /etc/mkinitcpio.conf /etc/mkinitcpio.conf.pre-plymouth
grep -Eq '^HOOKS=.*\bplymouth\b' /etc/mkinitcpio.conf || sed -i -E 's/^(HOOKS=\(.*\bsystemd\b)/\1 plymouth/' /etc/mkinitcpio.conf
grep -Eq '^HOOKS=.*\bplymouth\b' /etc/mkinitcpio.conf || { echo "não consegui pôr o hook plymouth; nada mudou no arranque" >&2; exit 1; }

# GRUB: «splash» na linha do kernel (o «quiet» já lá está).
[ -e /etc/default/grub.pre-plymouth ] || cp -a /etc/default/grub /etc/default/grub.pre-plymouth
grep -Eq '^GRUB_CMDLINE_LINUX_DEFAULT=.*\bsplash\b' /etc/default/grub || \
    sed -i -E 's/^(GRUB_CMDLINE_LINUX_DEFAULT="[^"]*)"/\1 splash"/' /etc/default/grub

plymouth-set-default-theme nigoros
mkinitcpio -P
grub-mkconfig -o /boot/grub/grub.cfg

echo
echo "Verificação:"
grep -E '^HOOKS' /etc/mkinitcpio.conf
grep -E '^GRUB_CMDLINE_LINUX_DEFAULT' /etc/default/grub
echo "tema: $(plymouth-set-default-theme)"
lsinitcpio /boot/initramfs-linux.img | grep -q plymouthd && echo "initramfs: plymouth incluído" || echo "AVISO: plymouth não está no initramfs"
grep -q 'splash' /boot/grub/grub.cfg && echo "grub.cfg: splash presente" || echo "AVISO: splash não está no grub.cfg"
echo "Instalado. Vê-se no próximo arranque. Reverter: sudo $RAIZ/tools/reverter-plymouth.sh"
