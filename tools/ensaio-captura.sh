#!/bin/sh
# Ensaio do fluxo completo das capturas no Xephyr :4, com um D-Bus próprio (nada chega à sessão real):
# três capturas seguidas -> PNG válidos e distintos -> área de transferência (image/png, colada por
# um cliente GTK) igual ao último ficheiro -> notificações com miniatura -> clicar abre a captura certa.
# uso: dbus-run-session -- tools/ensaio-captura.sh [PASTA_SAIDA]
set -u
R=$(cd "$(dirname "$0")/.." && pwd); B=$R/build; OUT=${1:-$(mktemp -d)}
CFG=$(mktemp -d); PIC=$(mktemp -d); mkdir -p "$CFG/nigor" "$OUT"
printf '[appearance]\ntheme=dark\nmaterial=liquid\n' > "$CFG/nigor/settings.conf"
printf '[Default Applications]\nimage/png=feh.desktop\n' > "$CFG/mimeapps.list"
Xephyr :4 -screen 1280x800 -ac -nolisten tcp >/dev/null 2>&1 & XP=$!; sleep 1.2
# Um Xephyr :4 deixado por um ensaio interrompido faria este correr no ecrã errado.
kill -0 $XP 2>/dev/null || { echo "FAIL o ecrã :4 está ocupado (ensaio anterior por terminar?)"; exit 1; }
export DISPLAY=:4 XDG_CONFIG_HOME=$CFG XDG_PICTURES_DIR=$PIC XDG_CACHE_HOME=$CFG/cache NIGOR_LOCAL=$R; unset NIGOR_USER_CONF
[ -x "$B/raiz" ] || cc -O2 -o "$B/raiz" "$R/tools/raiz.c" -lX11
[ -x "$B/clique" ] || cc -O2 -o "$B/clique" "$R/tools/clique.c" -lX11 -lXtst
# Fundo de ruído: o PNG fica com vários MB e a área de transferência tem de usar INCR.
[ -f "$B/ensaio-ruido.ppm" ] || python3 -c "import os;f=open('$B/ensaio-ruido.ppm','wb');f.write(b'P6 1280 800 255\n'+os.urandom(1280*800*3))"
"$B/raiz" "$B/ensaio-ruido.ppm"
picom --config "$R/etc/nigor/picom.conf" --backend xrender >/dev/null 2>&1 & sleep 0.6
"$B/nigor-wm" >/dev/null 2>&1 & sleep 0.4
"$B/nigor-notify" >"$OUT/notify.log" 2>&1 & sleep 0.8
falhas=0
ok() { echo "PASS $1"; }
falha() { echo "FAIL $1"; falhas=$((falhas + 1)); }
for i in 1 2 3; do "$B/nigor-capture" full >>"$OUT/caminhos.txt" 2>>"$OUT/captura.log"; sleep 0.3; done
sleep 1
n=$(sort -u "$OUT/caminhos.txt" | wc -l)
[ "$n" -eq 3 ] && ok "três capturas seguidas, três ficheiros distintos" || falha "ficheiros distintos ($n)"
ultimo=$(tail -1 "$OUT/caminhos.txt")
python3 -c "from PIL import Image; im=Image.open('$ultimo'); im.verify(); print(im.size)" >/dev/null 2>&1 \
    && ok "PNG válido" || falha "PNG inválido"
# Cliente GTK independente: pede image/png à CLIPBOARD (com INCR) e compara os bytes.
python3 - "$ultimo" <<'PY' && ok "colado por GTK: image/png igual ao ficheiro" || falha "área de transferência"
import sys, gi
gi.require_version('Gtk', '3.0'); gi.require_version('Gdk', '3.0')
from gi.repository import Gtk, Gdk
cb = Gtk.Clipboard.get(Gdk.SELECTION_CLIPBOARD)
data = cb.wait_for_contents(Gdk.Atom.intern('image/png', False))
pix = cb.wait_for_image()
want = open(sys.argv[1], 'rb').read()
ok = data is not None and data.get_data() == want and pix is not None
print('bytes', len(want), 'colados', None if data is None else len(data.get_data()), 'pixbuf', pix and (pix.get_width(), pix.get_height()))
sys.exit(0 if ok else 1)
PY
scrot -o "$OUT/notificacoes.png"
# Notificações visíveis, de cima para baixo: «y xcentro y_corpo y_botão». A mais recente fica em baixo.
visiveis() { for w in $(xwininfo -root -tree | awk '/NigorNotify/{print $1}'); do
    xwininfo -id "$w" | awk '/Map State/{m=$3}/Absolute upper-left Y/{y=$4}/Absolute upper-left X/{x=$4}/Width/{wd=$2}/Height/{h=$2}
        END{if (m=="IsViewable") print y, x+wd/2, y+h/3, y+h-28}'; done | sort -n; }
[ "$(visiveis | grep -c .)" -eq 3 ] && ok "três notificações visíveis" || falha "notificações visíveis: $(visiveis | grep -c .)"
# Outra aplicação copia texto; «Copiar» na notificação de cima (1.ª captura) devolve essa imagem.
python3 -c "
import gi; gi.require_version('Gtk','3.0'); from gi.repository import Gtk, Gdk, GLib
cb = Gtk.Clipboard.get(Gdk.SELECTION_CLIPBOARD); cb.set_text('texto de outra app', -1)
GLib.timeout_add(300, Gtk.main_quit); Gtk.main()"
set -- $(visiveis | sed -n 1p)
"$B/clique" "$2" "$4"; sleep 1
python3 - "$(sed -n 1p "$OUT/caminhos.txt")" <<'PY' && ok "«Copiar» devolve a captura dessa notificação à área de transferência" || falha "botão Copiar"
import sys, gi
gi.require_version('Gtk', '3.0'); gi.require_version('Gdk', '3.0')
from gi.repository import Gtk, Gdk
d = Gtk.Clipboard.get(Gdk.SELECTION_CLIPBOARD).wait_for_contents(Gdk.Atom.intern('image/png', False))
sys.exit(0 if d is not None and d.get_data() == open(sys.argv[1], 'rb').read() else 1)
PY
# Clicar no corpo da de cima (agora a 2.ª captura) abre essa captura no visualizador.
set -- $(visiveis | sed -n 1p)
"$B/clique" "$2" "$3"; sleep 2.5
segundo=$(sed -n 2p "$OUT/caminhos.txt")
xwininfo -root -tree | grep -F "$(basename "$segundo")" | grep -qi feh \
    && ok "clicar na notificação da 2.ª captura abre a 2.ª captura" || falha "visualizador: $(xwininfo -root -tree | grep -i feh)"
scrot -o "$OUT/aberta.png"
# Quem lê o caminho por um pipe não pode ficar preso ao processo que guarda a área de transferência.
if timeout 8 sh -c "\"$B/nigor-capture\" full 2>/dev/null | tail -1" >/dev/null; then ok "ler o caminho por um pipe termina logo"
else falha "ler o caminho por um pipe ficou preso"; fi
kill $(jobs -p) 2>/dev/null; wait 2>/dev/null
rm -rf "$CFG" "$PIC"
echo "SUMMARY falhas=$falhas (capturas de ecrã em $OUT)"
[ "$falhas" -eq 0 ]
