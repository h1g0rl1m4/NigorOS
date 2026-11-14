# Redesign do NigorOS — registo

Cópia de trabalho: `~/nigor-redesign` (git). Árvore viva: `/nigor` (não é
alterada até cada fase ser aprovada). Backup: `/nigor.backup-20261114-fase0`.

## Direção: "Seda sobre laca"

- Superfícies de laca mate preto-ameixa, opacas; profundidade por degraus de tom.
- Uma só luz, de cima: fio de 1 px claro no topo e escuro na base das
  superfícies elevadas.
- O carmesim é a fita: faixa de 3 px que marca só estado (janela ativa, item
  selecionado, foco, toggle ligado). Nunca preenche blocos.
- Raio 0 / 4 / 8. Espaçamento 4 / 8 / 12 / 16 / 24.
- Movimento: só a fita desliza, 120 ms, desligável (`[appearance] motion`).

## Fase 0 — auditoria (estado de 2026-11-14)

### Linha de base

`make OUT=build check`: wm 0 falhas, switcher 0 falhas, bar 39 checks / 0
falhas, wobbly 0 falhas, settings 0 falhas. 2 avisos do compilador já
existentes (ambos em cabeçalhos da libstdc++, `shared_ptr_atomic.h`).

Binários compilados da cópia contra os instalados: wm, desktop, login,
switcher, settings e wobbly são byte-idênticos. A barra difere (já diferia
antes do redesign; os self-tests passam).

### Menu: fica de fora

`src/menu/menu.cpp` **não reproduz** `/nigor/bin/nigor-menu`: o binário
instalado tem uma entrada "CyberSafe Assistant" que o fonte não tem, e o
tamanho difere (73112 contra 71984 bytes). Recompilar apagaria essa entrada.
O menu mantém as cores atuais até existir o fonte certo.

### Paletas em uso (a quebra de identidade)

| # | Origem | Tom | Onde aparece |
|---|---|---|---|
| 1 | `appearance.h` `panel()` | ameixa/carmesim (oficial) | painéis de som e rede |
| 2 | `ember.h` | violeta-acinzentado `#15131c` `#211d29` `#302735` `#80708b` | tema escuro de barra, janelas, menu, switcher, desktop, definições |
| 3 | hex repetidos à mão | tema claro `#F8F4F6` `#EADFE5` `#8F294C` `#5E4E57` `#251B20` | `taskbar.cpp`, `wm.cpp`, `menu.cpp`, `switcher.cpp`, `desktop.cpp` |
| 4 | hex próprios | azul-acinzentado | login, definições, desktop, monitor, `settings.conf` |

Quebras, por gravidade:

1. Barra/janelas/menu (violeta) ao lado dos painéis de som e rede (ameixa):
   duas famílias de cor no mesmo ecrã.
2. Login em azul-acinzentado (`#0f131a` `#161b25` `#1f2632` `#2a3341`
   `#7b8798` `#9aa7b8` `#eaf0f7`): o primeiro ecrã não tem a paleta da marca.
3. Definições com neutros azulados (`#0e1016` `#4b5363` `#b8c0cc` `#e6eaf0`
   `#f5f6f8`) — 31 cores fixas no ficheiro.
4. Desktop com ciano `#4fb0c6`, verde `#66bb6a` e `#2a3341`.
5. Valores por omissão de `settings.conf`: `#171923` (fundo), `#596273`
   (borda inativa).
6. Monitor (`#14161f` `#232839`) — não recompilável; fica como limitação.
7. `fluent.h` (azul `#4cc2ff`, cinzentos Win11): **não está em nenhum binário
   instalado**. Só é incluído por `mixer.cpp` e `network.cpp`, fontes antigas
   que não geram os painéis atuais. É código morto, a apagar.

### Cores fixas por ficheiro

| Ficheiro | hex distintos | usa `ember::` | usa `panel()` | texto |
|---|---|---|---|---|
| `src/bar/taskbar.cpp` | 10 | sim | não | bitmap |
| `src/wm/wm.cpp` | 8 | sim | não | bitmap |
| `src/desktop/desktop.cpp` | 10 | sim | não | bitmap |
| `src/login/main.cpp` | 10 | não | não | bitmap |
| `src/switcher/switcher.cpp` | 6 | sim | não | bitmap |
| `src/settings/settings.cpp` | 31 | sim | não | bitmap |
| `src/menu/menu.cpp` (fora) | 6 | sim | não | bitmap |
| `src/mixer/frontend.cpp` (fora) | 0 | — | sim | Xft |
| `src/network/network_panel.cpp` (fora) | 0 | — | sim | Xft |

Raio: `ember::rounded()` com valores soltos por chamada (sem escala).
Fontes: `ember::font()` — helvetica bitmap, senão misc-fixed, senão `fixed`;
só 1 byte por glifo (títulos com acentos UTF-8 saem errados).
Configuração: `appearance.h` só lê `appearance/theme`; cada componente tem o
seu leitor para o resto.

## Reversão

Nada foi instalado ainda. Repor tudo: `sudo cp -a /nigor.backup-20261114-fase0/. /nigor/`.

## Capturas "antes" (Xephyr :2, 1280x800)

`tools/ensaio.sh antes` → `capturas/antes-{dark,light}-{sessao,definicoes}.png`.
O ensaio usa uma configuração isolada (`XDG_CONFIG_HOME` temporário,
`NIGOR_LOCAL` = cópia de trabalho); não toca na sessão viva.

O que as capturas mostram além do inventário:

- Fundo do ensaio em azul-ardósia `#171923`: é a cor de recurso de
  `settings.conf` (o wallpaper é posto por `nigor-wallpaper`, que o ensaio não
  corre). Quem arrancar sem wallpaper vê azul.
- Borda da janela inativa em cinzento-azulado (`#596273`).
- Definições no tema claro: fundo e controlos cinzento-azulados, sem tom vinho.
- Voz: as Definições estão em português do Brasil e sem acentos ("Definicoes",
  "Personalizacao", "Seu espaco, seu jeito", "Alteracoes salvas"). A identidade
  pede português de Portugal; corrige-se na fase das Definições, junto com o Xft.
- Login e painéis de som/rede: capturas ficam para as respetivas fases (o login
  agarra o teclado e precisa de um ensaio próprio).
