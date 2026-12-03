# NigorOS — relatório de 2 de dezembro de 2026

> Os hashes de commit citados são os do histórico local **antes** da reescrita do autor
> para publicação (2/12/2026). Correspondência antigo → novo: `docs/historico/MAPA-COMMITS-2026-12-02.txt`.

Missões: recuperação Git, LunariaOS, «NigorOS Next Level» e referências. Tudo o que
está **CONCLUÍDA** tem prova nesta sessão (testes, medições, capturas). Não houve
commits (por instrução); as alterações estão na árvore de trabalho de
`~/nigor-redesign` e instaladas em `/nigor` com cópias `*.pre-recuperacao`.

## Estado por tarefa

| Tarefa | Estado | Prova |
|---|---|---|
| Recuperação Git: barra 18/11, menu, captura, bandeja, atalhos | **CONCLUÍDA** | `docs/historico/RECUPERACAO-2026-12-02.md`; fusão a 3 vias; instalados (`cmp` = build) |
| Taskbar Flow v6 (`freeze-v6-…`) e artefacto `7f45a45c99dc2862` | **BLOQUEADA** (não existem neste disco nem no remoto) | `find`/`grep` em todo o disco; `git ls-remote` vazio |
| Tecla Super / menu / barra (máquina de estados, instância única, toggle) | **CONCLUÍDA** | Xephyr 19/19; sessão real: Super abre (estado 2, barra visível), Super/Esc/clique fora fecham |
| Barra esconde-se com janela maximizada (defeito encontrado na sessão real) | **CONCLUÍDA** | causa: anel InputOnly do WM; ensaio novo PASS; sessão real `_NIGOR_BAR_HIDDEN=1` |
| WM: área útil pela altura real da barra (`_NIGOR_BAR_RECT`) | **CONCLUÍDA** (entra no próximo login) | Xephyr: maximizada termina em 768 = 800 − 32 |
| Redimensionamento em 8 zonas | **CONCLUÍDA** | Xephyr: borda +120 px, canto +40 px |
| CPU do Xorg a ~97 % | **CONCLUÍDA** | causa: picom `xrender`; 3 alternâncias: xrender 97 % / glx 4 %; sessão real agora Xorg 4 %, picom 2 % |
| Liquid Glass com refração real (SDF + Snell + dispersão + Fresnel) | **CONCLUÍDA** | `src/ui/liquid.h`; testes de física; `capturas/liquid-grelha.png` (grelha dobra nos rebordos) |
| Materiais com nome (Clear/Regular/Thick/Control/Notification) | **PARCIAL** | usados na barra, menu, bloqueio; notificações/controlos rápidos ainda não |
| Animações globais (tokens, reduzido/desligado) | **PARCIAL** | menu (abrir/fechar) e bloqueio; janelas pelo picom (`appear/disappear`, validado sem erros); WM/painéis restantes não |
| Partículas | **CONCLUÍDA** no bloqueio | < 0,1 % CPU em 10 s (Xephyr), param com «reduzir movimento» |
| Ecrã de bloqueio (visual; PAM intacto) | **CONCLUÍDA** (visual) / **NÃO TESTADA** (autenticação real) | `capturas/bloqueio-*.png`; selftest 8/0 |
| Login (LightDM, tema NigorOS) | **NÃO TESTADA** nesta sessão | sem alterações |
| CyberSafe: auditoria e estado honesto | **CONCLUÍDA** (auditoria) | `docs/cybersafe/AUDITORIA-2026-12-02.md`; mensagem ao criador preparada, **não enviada** (falta contacto) |
| Pedidos de palavra-passe | **CONCLUÍDA** (diagnóstico) / **PENDENTE** (decisão tua) | `docs/historico/AUTENTICACAO-2026-12-02.md` |
| Atalhos do utilizador (snap sem `--msg`) | **CONCLUÍDA** | `~/.config/nigor/shortcuts.conf` corrigido, cópia `.pre-recuperacao` |
| Investigação LunariaOS (capturas 1920×1080/1366×768, vídeos, medição) | **CONCLUÍDA** | `docs/research/lunariaos/` |
| Referências (Apple, Windows, COSMIC, KDE, picom, 42 refs) | **CONCLUÍDA** (com falhas registadas) | `docs/RESEARCH-REFERENCES-NIGOROS.md` |
| Index com indexação em segundo plano | **PENDENTE** | a pesquisa atual lê a pasta pessoal a pedido |
| Activity Bar: capa, anterior, progresso, volume | **PENDENTE** | existe play/pausa + seguinte |
| Explorador de ficheiros completo | **PENDENTE** | PCManFM 1.4.0 é o explorador atual (`xdg-mime` → `pcmanfm.desktop`) |
| Centro de aplicações gráfico | **PENDENTE** | `nigor-apps` é um gestor de terminal (pacman + flatpak) |
| Wine/Bottles, instalar `.exe` | **PENDENTE** | Wine 11.22 instalado; sem winetricks; Bottles não instalado; WineHQ (403) e Bottles (JS) não leram |
| Arranque gráfico (Plymouth) | **BLOQUEADA** | Plymouth não instalado; exige hook no mkinitcpio + `splash` na linha do kernel (bootloader) → precisa da tua autorização; Arch Wiki bloqueada por anti-bot |
| Definições completas (todas as páginas, confirmação real) | **PENDENTE** | só o material e o perfil gráfico foram acrescentados |
| Cartões 3D / parallax na vista geral | **PENDENTE** | proposto (Atropos) |

## Instalado em `/nigor` (com cópias `*.pre-recuperacao`)

Binários: `nigor-bar`, `nigor-menu`, `nigor-wm`, `nigor-tray`, `nigor-capture`,
`nigor-security`, `nigor-security-center`, `nigor-settings`, `nigor-lock`.
Configuração: `picom.conf`, `settings.conf`, `shortcuts.conf`; arranque:
`nigor-session-start`. Fontes em `/nigor/src`. Reverter: `sudo tools/reverter-recuperacao.sh`.

## Recursos (medidos)

| Medição | Antes | Depois |
|---|---|---|
| Xorg em repouso (sessão real) | 97 % de um núcleo (picom xrender) | **4 %** (picom glx) |
| picom (sessão real) | 0 % CPU · ~5 MB | 2 % CPU · 117 MB (glx usa memória de GPU/driver) |
| nigor-bar (sessão real) | — | 1,2 % CPU · 26 MB |
| Menu: construir o vidro / redesenhar | — | 48–83 ms / 2,9–4,3 ms (Xorg real) |
| Bloqueio com partículas | — | < 0,1 % CPU · 21 MB (Xephyr) |

## Problemas conhecidos

- O WM novo e o picom com glx só entram por completo **no próximo login**.
- `nigor-hotkeys` não é reconstruído: o fonte não tem o despachante de capturas do binário instalado.
- Na sessão real, o 1.º desenho de uma janela grande pode esperar 265–900 ms pelo servidor (medido antes da mudança para glx; não remedido depois).
