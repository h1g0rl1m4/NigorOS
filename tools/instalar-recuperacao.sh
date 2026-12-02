#!/bin/sh
# Instala em /nigor a recuperação de 2/12 e as melhorias da mesma sessão. Corre com sudo.
#   binários: barra, menu, WM, bandeja, captura, segurança, definições, bloqueio
#   configuração: picom (glx + animações), settings.conf (material liquid), atalhos
#   arranque: nigor-session-start (picom com glx e recurso ao xrender)
#   fontes: os destes componentes vão para /nigor/src (o /nigor/src/bar antigo fica guardado)
# Guarda a versão anterior de cada ficheiro em <ficheiro>.pre-recuperacao (só na 1.ª vez).
# Reverter: sudo tools/reverter-recuperacao.sh
# O WM e o picom novos entram no próximo login; a barra e a bandeja reiniciam-se com
# tools/aplicar-sessao.sh (sem sudo).
set -eu
RAIZ=$(cd "$(dirname "$0")/.." && pwd)
guarda() { [ -e "$1.pre-recuperacao" ] || [ ! -e "$1" ] || cp -a "$1" "$1.pre-recuperacao"; }
for c in bar menu wm tray capture security security-center settings lock; do
    [ -x "$RAIZ/build/nigor-$c" ] || { echo "falta build/nigor-$c (make OUT=build)" >&2; exit 1; }
done
for c in bar menu wm tray capture security security-center settings lock; do
    guarda "/nigor/bin/nigor-$c"
    install -m 755 "$RAIZ/build/nigor-$c" "/nigor/bin/nigor-$c"
done
for f in picom.conf settings.conf shortcuts.conf; do
    guarda "/nigor/etc/nigor/$f"
    install -m 644 "$RAIZ/etc/nigor/$f" "/nigor/etc/nigor/$f"
done
guarda /nigor/bin/nigor-session-start
install -m 755 "$RAIZ/bin/nigor-session-start" /nigor/bin/nigor-session-start
for d in bar menu wm tray capture security settings lock ui; do
    mkdir -p "/nigor/src/$d"
    for f in "$RAIZ/src/$d"/*; do
        [ -f "$f" ] || continue
        guarda "/nigor/src/$d/$(basename "$f")"
        install -m 644 "$f" "/nigor/src/$d/$(basename "$f")"
    done
done
guarda /nigor/Makefile
install -m 644 "$RAIZ/Makefile" /nigor/Makefile
chown -R root:root /nigor/src /nigor/Makefile
echo "instalado. Anterior em *.pre-recuperacao."
echo "Agora, sem sudo: $RAIZ/tools/aplicar-sessao.sh"
