#!/bin/sh
set -eu
raiz=$(cd "$(dirname "$0")/.." && pwd)
modo=${1:---utilizador}
case "$modo" in
    --utilizador)
        dados=${XDG_DATA_HOME:-"$HOME/.local/share"}
        atalhos=$dados/applications
        ;;
    --sistema)
        if [ "$(id -u)" -ne 0 ]; then
            echo "A instalação em /nigor requer um terminal com privilégios administrativos." >&2
            exit 1
        fi
        dados=/nigor/share
        atalhos=/usr/local/share/applications
        for componente in bar wm menu settings appcenter files desktop lock; do
            test -x "$raiz/build/nigor-$componente" || exit 1
        done
        ;;
    *)
        echo "uso: $0 [--utilizador|--sistema]" >&2
        exit 2
        ;;
esac
copia() {
    origem=$1
    alvo=$2
    if ! cmp -s "$origem" "$alvo"; then
        install -D -m 644 -b -S .pre-red-velvet "$origem" "$alvo"
    fi
}
for imagem in "$raiz"/share/icons/hicolor/*/apps/nigor-*; do
    case "$imagem" in *.png|*.svg) ;; *) continue ;; esac
    nome=$(basename "$imagem")
    case "$nome" in *-small.svg) nome=${nome%-small.svg} ;; *) nome=${nome%.*} ;; esac
    [ -f "$raiz/share/icons/hicolor/scalable/apps/$nome.svg" ] || continue
    rel=${imagem#"$raiz"/share/}
    copia "$imagem" "$dados/$rel"
done
for id in nigor-files nigor-appcenter; do
    alvo=$atalhos/$id.desktop
    if [ "$modo" = --sistema ] || [ ! -e "$alvo" ]; then
        copia "$raiz/share/applications/$id.desktop" "$alvo"
    fi
done
if [ "$modo" = --sistema ]; then
    for componente in bar wm menu settings appcenter files desktop lock; do
        "$raiz/tools/instalar.sh" "$componente"
    done
    copia "$raiz/etc/nigor/settings.conf" /nigor/etc/nigor/settings.conf
    copia "$raiz/etc/nigor/picom.conf" /nigor/etc/nigor/picom.conf
fi
printf '%s\n' "Recursos Red Velvet em $dados/icons/hicolor."
