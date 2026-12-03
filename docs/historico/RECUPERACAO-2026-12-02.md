# Recuperação da barra de tarefas e do gestor de janelas — 2 de dezembro de 2026

> Os hashes de commit citados são os do histórico local **antes** da reescrita do autor
> para publicação (2/12/2026). Correspondência antigo → novo: `docs/historico/MAPA-COMMITS-2026-12-02.txt`.

Investigação feita só com leitura (nenhum histórico alterado, nenhum `reset`,
`cherry-pick` ou `push`). As alterações recuperadas foram reaplicadas à mão no
repositório de trabalho `~/nigor-redesign` (por fazer commit, por instrução).

## 1. Onde se procurou

| Local | Estado |
|---|---|
| `/home/<utilizador antigo>/`, `…/nigor-flow/`, `…/.local/state/nigor/` | **não existem** (esse utilizador não existe neste sistema; `/home/nigor` foi criado a 23/10) |
| `/nigor/iso-build/`, `/nigor/.agents/` | **não existem** |
| `/nigor/` | não é repositório Git; tem `src/` (fontes instalados), `bin/*.pre-*` (binários anteriores) e `arquivo-morto/` (wm-sync antigo) |
| `~/.local/state/nigor/` | só estado de execução (tema, áudio, browser); nada de código |
| `~/.agents`, `~/.maestri`, `~/.codex/sessions` | sem referências a `freeze-v6`, `RESIZE-004`, `7f45a45c99dc2862`, `FEATURE-SMART-TASKBAR` |
| `~/NigorOS-publicacao/conteudo` | Git: 1 commit (`b3c0a86 Initial NigorOS source release`), branch `main`, sem stashes, tags nem worktrees extra; 6 ficheiros modificados por fazer commit + `src/capture/` |
| `https://github.com/h1g0rl1m4/NigorOS.git` | `git ls-remote` sem nenhuma referência: **o repositório remoto está vazio** (nada foi publicado) |
| `~/nigor-redesign` | Git do redesign (`d3bbf1b` = estado de /nigor a 14/11) |
| `~/.local/bin/` | binários de 18/11 (execuções 5–6) que **nunca chegaram a `/nigor/bin`** |
| `~/Downloads/NIGOROS_PAP_1_0.iso` | versão `1.0-pap-r16-ui-candidate`, rootfs de 3/11; `/nigor` extraído para `build/iso-r16/` (só leitura) |

Pesquisa em todo o disco (`find /` e `grep -r` em `/home/nigor` e `/nigor`) por
`freeze-v6`, `RESIZE-004`, `7f45a45c99dc2862`, `TASK-RECOVERY-WM`,
`FEATURE-SMART-TASKBAR`: **só aparecem no pedido desta sessão**. Não há outro
disco nem partição (`lsblk`: um NVMe com EFI + raiz).

## 2. O que desapareceu e porquê

A 18/11 uma sessão (relatório em `~/NigorOS-publicacao/conteudo/AUDITORIA.md`)
corrigiu a barra **no fonte instalado** (`/nigor/src/bar/taskbar.cpp`), partindo
do commit `bec76bd` do redesign, e instalou-a às 15:18. Em paralelo o redesign
continuou noutro fonte. A 23/11 a instalação da fase «baterias» do redesign
substituiu `/nigor/bin/nigor-bar` por uma barra **sem** essas correções:

| Binário | Data | sha256 (16) | `_NIGOR_BAR_HOLD` |
|---|---|---|---|
| `/nigor/bin/nigor-bar.pre-power` | 18/11 15:18 | `4fdded6d4ab55829` | sim |
| `/nigor/bin/nigor-bar.pre-vidro` (fase baterias) | 23/11 14:39 | `9a72fbb31941bdf6` | **não** |
| `/nigor/bin/nigor-bar` (antes desta sessão) | 2/12 08:47 | `93e10715f11dc4df` | **não** |

As execuções 5 e 6 dessa sessão ficaram só em `~/.local/bin` (o `sudo` falhou) e
perderam-se no login seguinte, como o próprio relatório avisava. Duas delas nem
fonte têm.

## 3. Classificação

| Funcionalidade | Origem | Hash (sha256, 16) | Ficheiros | Estado | Testes | Decisão |
|---|---|---|---|---|---|---|
| Barra não se esconde com menu/painel aberto (`_NIGOR_BAR_HOLD` + popup encostado) | `/nigor/src/bar/taskbar.cpp` 18/11 15:40 | `2280f10858ddf331` | `src/bar/taskbar.cpp` | VALIDATED a 18/11 (teste instrumentado no relatório), depois SUPERSEDED por engano | `--selftest` 66/0; ensaio Xephyr (abaixo) | **Reaplicado** (fusão a 3 vias com base `bec76bd`) |
| Emblema alterna o menu (abre/fecha) | idem | idem | `src/bar/taskbar.cpp` | VALIDATED 18/11 | ensaio Xephyr | **Reaplicado** |
| `_NIGOR_BAR_SHOW` (pedido para mostrar a barra) | idem | idem | `src/bar/taskbar.cpp` | VALIDATED 18/11 | — | **Reaplicado**; a barra também se mostra quando um popup a reserva |
| Sem bateria em torres (`chassis_type`) | idem | idem | `src/bar/taskbar.cpp` | VALIDATED 18/11 | selftest novo (3, 7 = secretária; 10 = portátil) | **Reaplicado** |
| Seta da bandeja sempre visível | idem | idem | `src/bar/taskbar.cpp` | VALIDATED 18/11 | — | **Reaplicado** |
| Qualquer popup override-redirect encostado à barra trava o auto-hide (bandeja, relógio…) | `~/.local/bin/nigor-bar` 18/11 16:25 | `af1283901fe00e6e` | — | IMPLEMENTED_NOT_VALIDATED; **fonte MISSING** | — | **Reimplementado** a partir da descrição (execução 6) |
| Geometria real da barra publicada (`_NIGOR_BAR_RECT`) | `~/NigorOS-publicacao/conteudo/src/bar/taskbar.cpp` | `5a512d1c95b1…` | `src/bar/taskbar.cpp`, `src/menu/menu.cpp`, `src/wm/wm.cpp` | IMPLEMENTED_NOT_VALIDATED | ensaio Xephyr | **Reaplicado** na barra e no menu; **novo** no WM (área útil pela altura real) |
| Menu fecha com a tecla Windows, reserva a barra, devolve o foco | `…/conteudo/src/menu/menu.cpp` 18/11 16:07 | `928ec691fbb44e1a` | `src/menu/menu.cpp` | VALIDATED 18/11 (evento sintético) | ensaio Xephyr | **Reaplicado** à mão (o menu atual é outra linhagem) |
| Super alterna o menu (`nigor-hotkeys`) | `…/conteudo/src/hotkeys/hotkeys.cpp` 15:45 | `730b2e9dadc6ff73` | `src/hotkeys/hotkeys.cpp` | EXPERIMENTAL | — | Fonte fundido, **não instalado**: o `nigor-hotkeys` instalado (16/10, `f66bf145fa370998`) tem o despachante de capturas `_NIGOR_SCREENSHOT_*` e a ação `lock` que **nenhum fonte tem** (MISSING); reconstruir perdia-os. O efeito equivalente fica no menu (fecha com Super) e na barra (mostra-se com a reserva) |
| Ferramenta de captura (sobreposição, 8 pegas, editor, PNG próprio) | `…/conteudo/src/capture/capture.cpp` 15:39 | `12399c64333139d0` | `src/capture/capture.cpp` (novo no repo) | VALIDATED 18/11 (relatório) | selftest 8/0 | **Recuperado** para o repositório e o Makefile; a versão com a correção do Esc só estava em `~/.local/bin` |
| Atalhos Print / Super+Shift+S/W → `nigor-capture` | `/nigor/etc/nigor/shortcuts.conf` | — | `etc/nigor/shortcuts.conf` | VALIDATED (instalado) | — | **Trazido** para o repositório (instalar o do repo apagava-os) |
| Bandeja vazia mostra «Sem ícones na bandeja» | `~/.local/bin/nigor-tray` 16:05 | `fb644e5be8b8ad63` | `src/tray/tray.cpp` | IMPLEMENTED_NOT_VALIDATED; **fonte MISSING** | selftest | **Reimplementado** |
| Rodapé «Edição Red Velvet» nas Definições | `…/conteudo/src/settings/settings.cpp` | `0e47f9a9…` | — | SUPERSEDED | — | O redesign já trocou o rodapé (fase 5) |
| Barra Flow de 30/10 (ISO r16) | `build/iso-r16/root/nigor/bin/nigor-bar` | `b79d53a60b1793f7` (= `/nigor/bin/nigor-bar~`) | — | SUPERSEDED | comparação de símbolos | Nenhuma função dela falta na barra atual |
| WM de 30/10 (ISO r16) | `build/iso-r16/…/nigor-wm` | `b0dfc097aa84a700` | — | SUPERSEDED | comparação de símbolos | Nenhuma função falta no WM atual (28 contra 57 símbolos) |
| Taskbar Flow **v6** (`freeze-v6-20261022T225834Z`) | — | — | — | **MISSING** | — | Anterior à instalação deste sistema (23/10); não existe neste disco nem no remoto. A r16 (30/10) é a descendente mais antiga encontrada |
| Redimensionamento em 8 zonas (anel transparente) | `src/wm/wm.cpp` atual | `8df96acba31a…` | `Frame::grip`, `resizeEdgesAt` | IMPLEMENTED_NOT_VALIDATED em X11 real até hoje | selftest (8 casos de zona) + ensaio Xephyr | **Presente**; ensaiado nesta sessão |
| Artefacto `7f45a45c99dc2862` (`TASK-RECOVERY-WM-RESIZE-004`) | — | — | — | **MISSING** | — | Não encontrado; o código de 8 zonas acima é o que existe |
| `TASK-0033/0030/0028/0011/0012/0035` | `src/wm/wm.cpp` | — | clamp, cascade, reflow em mudança de ecrã, `_NET_WM_STATE`, `_MOTIF_WM_HINTS` | IMPLEMENTED (sem os IDs no código) | selftest do WM | Presentes; nenhum ID de tarefa nos comentários |
| `FEATURE-SMART-TASKBAR-002` | — | — | — | PLANNED | — | Sem código. A pista «30 px contra 42 px / `gBar.minHeight`» confirmou-se: o WM reservava `[taskbar] height` e a barra desenha `max(height, minHeight)`; corrigido com `_NIGOR_BAR_RECT` |
| `readStruts` | — | — | — | MISSING | — | Não existe em nenhuma versão encontrada; o WM passa a ler a altura real da barra |

## 4. Defeito ativo encontrado na configuração do utilizador

`~/.config/nigor/shortcuts.conf` (18/11) liga `super+Left/Right/Up/Down` a
`/nigor/bin/nigor-wm snap L` — **sem `--msg`**. O ficheiro do utilizador tem
prioridade, por isso o snap pelo teclado não funcionava (o comando tenta
arrancar um segundo gestor de janelas). As linhas de captura apontam para
`~/.local/bin/nigor-capture`. Corrigido na instalação (com cópia de segurança).

## 5. Fusão aplicada

- Barra: `git merge-file` (ours = redesign atual, base = `bec76bd` = `taskbar.cpp.pre-freebuff-20261118-151401`,
  theirs = `/nigor/src/bar/taskbar.cpp`): 1 conflito (clique no emblema vs. Activity Bar), resolvido à mão.
- Hotkeys: `git merge-file` sem conflitos (mantém `data.l[0] = 2` do redesign).
- Menu, WM, bandeja: à mão (linhagens diferentes).
