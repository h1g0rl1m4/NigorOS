#!/bin/sh
# Ensaio das teclas do xterm (Ctrl+C / Ctrl+V) num Xephyr :2, com os recursos
# que o nigor-theme-sync gera. Precisa de build/ (make OUT=build) e de tools/tecla.c
# e tools/clique.c compilados para build/tecla e build/clique.
set -u
RAIZ=$(cd "$(dirname "$0")/.." && pwd)
B=$RAIZ/build
T=$(mktemp -d)
trap 'kill $XT $XP 2>/dev/null; rm -rf "$T"' EXIT

# Recursos gerados pelo nigor-theme-sync, com o aviso apontado para build/.
mkdir -p "$T/cfg/nigor" "$T/state"
printf '[appearance]\ntheme=dark\naccent_color=#722f37\n' > "$T/cfg/nigor/settings.conf"
NIGOR_LOCAL=$RAIZ XDG_STATE_HOME=$T/state XDG_CONFIG_HOME=$T/cfg NIGOR_THEME_HELPER=/nao-existe \
    sh "$RAIZ/bin/nigor-theme-sync" apply >/dev/null 2>&1
sed "s|$RAIZ/bin/nigor-toast|$B/nigor-toast|" "$T/state/nigor/theme.Xresources" > "$T/xt.res"

# Programa alvo: regista as linhas lidas e cada SIGINT.
cat > "$T/alvo.sh" <<'ALVO'
#!/bin/sh
echo "ola mundo"
trap 'echo INT >> "$1"' INT
while :; do if read -r l; then echo "LINHA:$l" >> "$1"; fi; done
ALVO
chmod +x "$T/alvo.sh"
LOG=$T/log; : > "$LOG"

Xephyr :2 -screen 1280x800 -ac -nolisten tcp >/dev/null 2>&1 & XP=$!
sleep 1.2
export DISPLAY=:2
XENVIRONMENT=$T/xt.res xterm -geometry 60x10+0+0 -fa Monospace -fs 12 -e "$T/alvo.sh" "$LOG" & XT=$!
sleep 1.5
"$B/clique" 200 100; sleep 0.2
falhas=0
verifica() { if [ "$1" = "$2" ]; then echo "OK   $3"; else echo "FAIL $3 (obtido: $1)"; falhas=$((falhas + 1)); fi; }

"$B/tecla" a Return; sleep 0.3
verifica "$(cat "$LOG")" "LINHA:a" "escrever normalmente"
: > "$LOG"; "$B/tecla" ctrl+c; sleep 0.7
verifica "$(xwininfo -root -tree | grep -c 'NigorOS - aviso')" 1 "um Ctrl+C mostra o aviso"
verifica "$(grep -c INT "$LOG")" 0 "um Ctrl+C não interrompe"
"$B/tecla" ctrl+c; sleep 0.4
verifica "$(grep -c INT "$LOG")" 1 "o segundo Ctrl+C interrompe"
: > "$LOG"; "$B/tecla" ctrl+c x ctrl+c y Return; sleep 0.4
verifica "$(grep -c INT "$LOG")" 0 "outra tecla pelo meio cancela o segundo"
: > "$LOG"; for i in 1 2 3; do "$B/clique" 40 8; done; sleep 0.3
"$B/tecla" ctrl+c; sleep 0.3; "$B/tecla" ctrl+v Return; sleep 0.5
verifica "$(head -1 "$LOG")" "LINHA:ola mundo" "copiar a linha e colar com Ctrl+V"
echo "ensaio do terminal: $falhas falhas"
exit $falhas
