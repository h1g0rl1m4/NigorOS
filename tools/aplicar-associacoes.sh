#!/bin/sh
# Sem sudo: as pastas abrem no Ficheiros do NigorOS e os .exe no nigor-exe (um prefixo Wine cada).
# Guarda as escolhas anteriores em ~/.local/state/nigor/associacoes.antes.
#   tools/aplicar-associacoes.sh             aplica
#   tools/aplicar-associacoes.sh --reverter  repõe as anteriores
set -eu
ESTADO="${XDG_STATE_HOME:-$HOME/.local/state}/nigor/associacoes.antes"
TIPOS="inode/directory:nigor-files.desktop application/vnd.microsoft.portable-executable:nigor-exe.desktop application/x-ms-dos-executable:nigor-exe.desktop application/x-msdownload:nigor-exe.desktop application/x-msi:nigor-exe.desktop"
if [ "${1:-}" = --reverter ]; then
    [ -r "$ESTADO" ] || { echo "nada a repor" >&2; exit 1; }
    while IFS=' ' read -r tipo antes; do
        [ -n "$antes" ] && xdg-mime default "$antes" "$tipo" && echo "$tipo -> $antes"
    done < "$ESTADO"
    exit 0
fi
mkdir -p "$(dirname "$ESTADO")"
[ -e "$ESTADO" ] || for par in $TIPOS; do
    tipo=${par%%:*}; printf '%s %s\n' "$tipo" "$(xdg-mime query default "$tipo" 2>/dev/null)"
done > "$ESTADO"
for par in $TIPOS; do
    tipo=${par%%:*}; app=${par#*:}
    xdg-mime default "$app" "$tipo"
    echo "$tipo -> $(xdg-mime query default "$tipo")"
done
