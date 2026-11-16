#!/bin/bash
# Referência de desempenho do NigorOS, com e sem o CyberSafe. Só lê; não muda nada.
# uso: tools/medir-desempenho.sh [SEGUNDOS_DE_AMOSTRA=30] [--clamscan]   (imprime Markdown)
#
# Memória: PSS (a parte justa de cada processo nas páginas partilhadas; somas não contam a
# mesma página duas vezes). CPU: média no intervalo, em % de um núcleo.
set -u
SECS=${1:-30}
CLAM=0; [ "${2:-}" = --clamscan ] && CLAM=1
HZ=$(getconf CLK_TCK)

grupo() {   # pid → grupo
    local cmd; cmd=$( { tr '\0' ' ' < /proc/$1/cmdline; } 2>/dev/null) || return 1
    [ -n "$cmd" ] || return 1
    case "$cmd" in
        */cybersafe-assistant-linux-lite*service/dist/index.js*|*run-service.mjs*|*watcher-child.js*) echo "CyberSafe · serviço" ;;
        */cybersafe-assistant-linux-lite*api/dist/index.js*) echo "CyberSafe · API local" ;;
        */cybersafe-assistant-linux-lite*nigor-client.js*) echo "CyberSafe · cliente de estado" ;;
        */opt/cybersafe-assistant-linux-lite/*) echo "CyberSafe · janela (Electron)" ;;
        */usr/bin/clamscan*|*clamd*) echo "CyberSafe · ClamAV" ;;
        /nigor/bin/nigor-*) local b=${cmd%% *}; echo "Nigor · ${b##*/}" ;;
        *picom*) echo "Compositor (picom)" ;;
        */Xorg*|*Xorg\ *) echo "Servidor X (Xorg)" ;;
        *polkit-gnome*) echo "Agente polkit" ;;
        *) return 1 ;;
    esac
}
pss() { awk '/^Pss:/{print $2}' /proc/$1/smaps_rollup 2>/dev/null || echo 0; }
ticks() { awk '{print $14+$15}' /proc/$1/stat 2>/dev/null || echo 0; }

declare -A G T0 P
for d in /proc/[0-9]*; do
    p=${d#/proc/}
    g=$(grupo "$p") || continue
    G[$p]=$g; T0[$p]=$(ticks "$p"); P[$p]=$(pss "$p")
done
sleep "$SECS"
declare -A MEM CPU N
for p in "${!G[@]}"; do
    [ -d /proc/$p ] || continue
    g=${G[$p]}
    MEM[$g]=$(( ${MEM[$g]:-0} + ${P[$p]:-0} ))
    CPU[$g]=$(( ${CPU[$g]:-0} + $(ticks "$p") - ${T0[$p]} ))
    N[$g]=$(( ${N[$g]:-0} + 1 ))
done

echo "## Medição $(date '+%Y-%m-%d %H:%M') · amostra de ${SECS} s · ligado há $(uptime -p | sed 's/^up //')"
echo
echo "| Grupo | Processos | Memória (PSS) | CPU média |"
echo "|---|---:|---:|---:|"
tn=0; tc=0; cn=0; cc=0
mapfile -t GRUPOS < <(printf '%s\n' "${!MEM[@]}" | sort)
for g in "${GRUPOS[@]}"; do
    m=${MEM[$g]}; c=${CPU[$g]}
    printf '| %s | %d | %.1f MB | %.1f %% |\n' "$g" "${N[$g]}" "$(echo "$m/1024" | bc -l)" "$(echo "$c*100/$HZ/$SECS" | bc -l)"
    case "$g" in CyberSafe*) cn=$((cn+m)); cc=$((cc+c)) ;; *) tn=$((tn+m)); tc=$((tc+c)) ;; esac
done
printf '| **Ambiente Nigor (sem CyberSafe)** | | **%.1f MB** | **%.1f %%** |\n' "$(echo "$tn/1024" | bc -l)" "$(echo "$tc*100/$HZ/$SECS" | bc -l)"
printf '| **CyberSafe (tudo)** | | **%.1f MB** | **%.1f %%** |\n' "$(echo "$cn/1024" | bc -l)" "$(echo "$cc*100/$HZ/$SECS" | bc -l)"
echo
awk '/MemTotal/{t=$2}/MemAvailable/{a=$2}END{printf "Sistema: %.1f GB de RAM, %.1f GB em uso (%.0f %%).\n", t/1048576, (t-a)/1048576, (t-a)*100/t}' /proc/meminfo
echo
echo "### Arranque"
echo
echo '```'
systemd-analyze 2>&1 | head -2
systemd-analyze blame --no-pager 2>/dev/null | head -3
echo '```'
LOG=${XDG_STATE_HOME:-$HOME/.local/state}/nigor/browser-startup.log
if [ -r "$LOG" ]; then
    ini=$(grep 'event=session_start' "$LOG" | tail -1 | cut -d' ' -f1)
    fim=$(awk -v i="$ini" '$1>=i && /session_waiting_for_children/{print $1; exit}' "$LOG")
    [ -n "$ini" ] && [ -n "$fim" ] && echo "Sessão Nigor: $(( $(date -d "$fim" +%s) - $(date -d "$ini" +%s) )) s do arranque da sessão até todos os componentes lançados ($ini)."
fi
echo
echo "### Estabilidade"
echo
echo "- Falhas registadas (coredumps) desde o arranque: $(coredumpctl list --since "$(uptime -s)" --no-pager 2>/dev/null | grep -c '^ *[A-Z][a-z][a-z] ' || true)"
for c in nigor-wm nigor-bar nigor-desktop nigor-hotkeys nigor-notify; do
    p=$(pgrep -o -x "$c") && echo "- $c: a correr há $(ps -o etime= -p "$p" | tr -d ' ')" || echo "- $c: não está a correr"
done
if [ $CLAM = 1 ] && [ -x /usr/bin/clamscan ]; then
    echo
    echo "### Custo de uma análise ClamAV (um ficheiro pequeno, como o tempo real faz hoje)"
    f=$(mktemp); echo ola > "$f"
    python3 -I -c '
import resource, subprocess, sys, time
t = time.time(); subprocess.run(["/usr/bin/clamscan", "--no-summary", sys.argv[1]], stdout=subprocess.DEVNULL)
print("- %.1f s e %.0f MB de pico de memória por ficheiro" % (time.time() - t, resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss / 1024))' "$f"
    rm -f "$f"
fi
