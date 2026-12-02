#!/bin/sh
# Ensaio P0 no Xephyr :2 (nunca na sessão viva): barra + menu + WM recuperados.
# uso: tools/ensaio-p0.sh   → imprime PASS/FALHA por teste e grava capturas/p0-*.png
set -u
R=$(cd "$(dirname "$0")/.." && pwd); B=$R/build; D=:2; W=1280; H=800
OUT=$R/capturas; mkdir -p "$OUT"
for t in clique tecla arrasta; do [ -x "$B/$t" ] || cc -O2 -o "$B/$t" "$R/tools/$t.c" -lX11 -lXtst; done
pass=0; fail=0
ok() { if [ "$1" = 0 ]; then echo "PASS  $2"; pass=$((pass+1)); else echo "FALHA $2"; fail=$((fail+1)); fi; }
prop() { xprop -root "$1" 2>/dev/null | sed -n 's/.*= //p'; }
# Só os menus deste X (:2): a sessão real pode ter um menu aberto ao mesmo tempo.
menus() { c=0; for p in $(pgrep -x nigor-menu); do tr '\0' '\n' < /proc/$p/environ 2>/dev/null | grep -qx "DISPLAY=$D" && c=$((c+1)); done; echo $c; }

CFG=$(mktemp -d); mkdir -p "$CFG/nigor"
cat > "$CFG/nigor/settings.conf" <<EOF
[appearance]
theme=dark
font_size=13
material=solid
[window_manager]
wobbly=false
[taskbar]
auto_hide=true
height=30
EOF
Xephyr $D -screen ${W}x$H -ac -nolisten tcp >/dev/null 2>&1 & XP=$!
sleep 1.2
export DISPLAY=$D XDG_CONFIG_HOME="$CFG" NIGOR_LOCAL="$R"; unset NIGOR_USER_CONF
"$B/nigor-wm" >/dev/null 2>&1 &
sleep 0.5
"$B/nigor-bar" >/dev/null 2>"$B/p0-bar.log" &
xterm -geometry 60x12+100+100 -T Ensaio -e sh -c 'sleep 120' &
sleep 2

# 1. Geometria real da barra publicada; o WM reserva-a (não os 30 px da config)
rect=$(prop _NIGOR_BAR_RECT); bh=$(echo "$rect" | awk -F', ' '{print $4}')
[ -n "$bh" ] && [ "$bh" -gt 30 ]; ok $? "_NIGOR_BAR_RECT publicado com a altura real ($rect; config 30)"

# 2. Auto-hide: com o rato longe, a barra esconde-se
"$B/clique" 640 300 >/dev/null; sleep 1.2
[ "$(prop _NIGOR_BAR_HIDDEN)" = 1 ]; ok $? "auto-hide esconde a barra com o rato longe"

# 3. Abrir o menu com a barra escondida: a reserva mostra-a e mantém-na
"$B/nigor-menu" >/dev/null 2>&1 & MP=$!
sleep 1.5
xprop -root _NIGOR_BAR_HOLD | grep -q "window id"; ok $? "menu publica _NIGOR_BAR_HOLD"
[ "$(prop _NIGOR_BAR_HIDDEN)" = 0 ]; ok $? "a barra aparece quando o menu a reserva"
sleep 1.5
[ "$(prop _NIGOR_BAR_HIDDEN)" = 0 ]; ok $? "a barra continua visível 3 s depois (menu aberto)"
scrot -o "$OUT/p0-menu-aberto.png"

# 4. Tecla Windows fecha o menu
"$B/tecla" super >/dev/null; sleep 0.8
kill -0 $MP 2>/dev/null; [ $? != 0 ]; ok $? "Super fecha o menu"
"$B/clique" 640 300 >/dev/null; sleep 1.5
[ "$(prop _NIGOR_BAR_HIDDEN)" = 1 ]; ok $? "com o menu fechado o auto-hide volta"

# 6. Redimensionar pelo anel invisível: arrastar a borda direita 120 px
WIN=$(xwininfo -name Ensaio 2>/dev/null | awk '/Window id/{print $4}')
FR=$(xwininfo -tree -id "$WIN" | awk '/Parent window id/{print $4}')
eval "$(xwininfo -id "$FR" | awk '/Absolute upper-left X/{print "FX="$4} /Absolute upper-left Y/{print "FY="$4} /Width/{print "FW="$2} /Height/{print "FH="$2}')"
"$B/arrasta" $((FX + FW + 2)) $((FY + FH / 2)) $((FX + FW + 122)) $((FY + FH / 2)); sleep 0.5
NW=$(xwininfo -id "$FR" | awk '/Width/{print $2}')
[ $((NW - FW)) -ge 100 ]; ok $? "anel de redimensionamento: largura $FW -> $NW"
"$B/arrasta" $((FX + NW + 2)) $((FY + FH + 2)) $((FX + NW + 42)) $((FY + FH + 42)); sleep 0.5
NH=$(xwininfo -id "$FR" | awk '/Height/{print $2}')
[ $((NH - FH)) -ge 30 ]; ok $? "canto inferior direito: altura $FH -> $NH"

# 7. Maximizar respeita a altura real da barra (barra visível sem auto-hide)
sed -i 's/auto_hide=true/auto_hide=false/' "$CFG/nigor/settings.conf"; pkill -HUP -f "$B/nigor-bar"; sleep 1.2
"$B/nigor-wm" --msg snap U >/dev/null 2>&1; sleep 0.8
bh=$(prop _NIGOR_BAR_RECT | awk -F', ' '{print $4}')
eval "$(xwininfo -id "$FR" | awk '/Absolute upper-left Y/{print "MY="$4} /Height/{print "MH="$2}')"
[ $((MY + MH)) -le $((H - bh)) ]; ok $? "maximizada acaba acima da barra ($((MY + MH)) <= $((H - bh)))"
scrot -o "$OUT/p0-maximizada.png"

# 7b. Com a janela maximizada (o anel do WM passa por baixo da barra) o auto-hide funciona
sed -i 's/auto_hide=false/auto_hide=true/' "$CFG/nigor/settings.conf"; pkill -HUP -f "$B/nigor-bar"; sleep 1
"$B/clique" 640 300 >/dev/null; sleep 1.5
[ "$(prop _NIGOR_BAR_HIDDEN)" = 1 ]; ok $? "auto-hide com uma janela maximizada (anel InputOnly ignorado)"
sed -i 's/auto_hide=true/auto_hide=false/' "$CFG/nigor/settings.conf"; pkill -HUP -f "$B/nigor-bar"; sleep 1

# 8. Bandeja sem ícones: o painel abre com a frase
"$B/nigor-tray" >/dev/null 2>&1 & sleep 0.6
"$B/nigor-tray" --anchor 1180 $((H - bh)) 20 "$bh" bottom >/dev/null 2>&1; sleep 0.6
TW=$(xwininfo -root -tree | awk '/nigor-tray|Bandeja/{print $0}' | grep -o '[0-9]*x[0-9]*+' | head -1)
xwininfo -root -tree | grep -q "220x48"; ok $? "bandeja vazia abre um painel 220x48 ($TW)"
scrot -o "$OUT/p0-bandeja-vazia.png"

# 9. Emblema alterna (barra fixa): abre e, ao clicar de novo, fecha
"$B/clique" 20 $((H - bh / 2)) >/dev/null; sleep 1.5
[ "$(menus)" -ge 1 ]; m1=$?
"$B/clique" 20 $((H - bh / 2)) >/dev/null; sleep 1
[ "$(menus)" -ge 1 ]; m2=$?
[ $m1 = 0 ] && [ $m2 != 0 ]; ok $? "emblema: 1.º clique abre o menu ($m1), 2.º fecha ($m2)"
for p in $(pgrep -x nigor-menu); do tr '\0' '\n' < /proc/$p/environ 2>/dev/null | grep -qx "DISPLAY=$D" && kill $p; done

# 10. Máquina de estados: uma só instância, toggle, estado publicado
st() { xprop -root _NIGOR_MENU_STATE 2>/dev/null | sed -n 's/.*= //p'; }
n() { menus; }
"$B/nigor-menu" >/dev/null 2>&1 & sleep 1.2
[ "$(st)" = 2 ] && [ "$(n)" = 1 ]; ok $? "menu aberto: _NIGOR_MENU_STATE=2 (OPEN) e uma instância"
"$B/nigor-menu" >/dev/null 2>&1; sleep 0.8
[ "$(n)" = 0 ] && [ -z "$(st)" ]; ok $? "segunda instância fecha o menu (toggle) e o estado volta a CLOSED"
for i in 1 2 3 4 5 6; do "$B/nigor-menu" >/dev/null 2>&1 & done; sleep 1.5
[ "$(n)" -le 1 ]; ok $? "6 arranques seguidos (repetição de tecla): $(n) instância(s), nunca mais de uma"
for p in $(pgrep -x nigor-menu); do tr '\0' '\n' < /proc/$p/environ 2>/dev/null | grep -qx "DISPLAY=$D" && kill $p; done; sleep 0.5
"$B/nigor-menu" >/dev/null 2>&1 & sleep 1.2
"$B/tecla" Escape >/dev/null; sleep 0.8
[ "$(n)" = 0 ]; ok $? "Esc fecha o menu"
"$B/nigor-menu" >/dev/null 2>&1 & sleep 1.2
"$B/clique" 1000 200 >/dev/null; sleep 0.8
[ "$(n)" = 0 ]; ok $? "clique fora fecha o menu"
"$B/nigor-menu" >/dev/null 2>&1 & sleep 1.2
"$B/tecla" x t e r m Return >/dev/null; sleep 1.5
[ "$(n)" = 0 ] && [ -z "$(st)" ]; ok $? "abrir uma aplicação pela pesquisa fecha o menu"
scrot -o "$OUT/p0-depois-de-abrir-app.png"

echo "ensaio P0: $pass PASS, $fail FALHA"
kill $XP 2>/dev/null; wait 2>/dev/null; rm -rf "$CFG"
