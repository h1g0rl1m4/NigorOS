# Redesign do NigorOS — registo

> Os hashes de commit citados são os do histórico local **antes** da reescrita do autor
> para publicação (2/12/2026). Correspondência antigo → novo: `docs/historico/MAPA-COMMITS-2026-12-02.txt`.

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

**Atualização (integração CyberSafe 0.2.4-2):** a diferença era só essa entrada
(`strings` do binário vs fonte compilado: as mesmas cadeias, mais "CyberSafe Assistant"
e o self-test com 11 linhas). O fonte passa a tê-la, mais "Centro de Segurança", e o
menu volta a ser compilado (`make`, alvo `nigor-menu`). As cores continuam as antigas.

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
   que não geram os painéis atuais. Correção (Fase 1): `frontend.cpp` também o
   inclui, pelas funções de forma; só a paleta azul é que não é usada.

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

## Fase 1 — sistema de tokens (sem mudança visual)

`src/ui/appearance.h` passa a ser a fonte de verdade:

| Token | Escuro | Claro | Uso |
|---|---|---|---|
| `bg` | `#141014` | `#F8F4F6` | fundo |
| `surface` | `#24171D` | `#FFFFFF` | painel, menu, barra de título |
| `raised` | `#39232E` | `#EADFE5` | elevado / sob o cursor |
| `sunken` | `#100C10` | `#EDE4E9` | carris, campos |
| `outline` | `#3A2833` | `#B5A1AC` | contornos, separadores |
| `text` | `#F5F0F2` | `#251B20` | texto |
| `textDim` | `#A99AA1` | `#5E4E57` | texto secundário |
| `accentFill` | `#9B284D` | `#E6BDCC` | preenchimento de estado ativo |
| `accent` | `#C64A70` | `#8F294C` | a fita: foco, seleção, glifos |
| `error` | `#E4737C` | `#A51D35` | erro |
| `warn` | `#E0A96A` | `#805500` | aviso |
| `sheen` | `#4A3340` | `#FFFFFF` | fio de luz no topo (novo) |

Raio `r0 r1 r2` = 0 / 4 / 8. Espaçamento `s1…s5` = 4 / 8 / 12 / 16 / 24.

`panel()` mantém a assinatura e a ordem dos 11 valores (contrato com os painéis
de som e rede) mas é agora gerado a partir de `tokens()`. Os valores são os
mesmos de antes, por isso nada muda no ecrã.

### Contraste medido (WCAG 2.x), `nigor-settings --selftest`

| Par | Escuro: bg / surface / raised / sunken | Claro: bg / surface / raised / sunken |
|---|---|---|
| texto | 16.72 / 15.33 / 12.81 / 17.22 | 15.33 / 16.72 / 12.88 / 13.43 |
| texto secundário | 7.02 / 6.44 / 5.38 / 7.23 | 7.13 / 7.77 / 5.99 / 6.24 |
| texto sobre `accentFill` | 6.64 | 9.96 |
| erro (bg / surface / raised) | 6.32 / 5.79 / 4.84 | 6.81 / 7.43 / 5.73 |
| aviso (bg / surface / raised) | 9.02 / 8.27 / 6.91 | 5.99 / 6.53 / 5.03 |
| fita `accent` (bg / surface / raised) | 4.14 / 3.80 / 3.17 | 7.44 / 8.11 / 6.25 |

Todo o texto fica ≥ 4.5:1. **Exceção consciente:** o `accent` escuro `#C64A70`
não chega a 4.5:1, por isso é regra do sistema que ele só se usa como elemento
gráfico (fita, foco, glifo; mínimo 3:1), nunca como cor de texto corrido. O
valor não se pode mudar porque os painéis de som e rede o têm fixo. O self-test
falha se algum par descer abaixo do mínimo.

### Verificação da fase

- `make OUT=build check`: 0 falhas em todos; sem avisos novos.
- wm, desktop, login, switcher e wobbly: binários byte-idênticos aos instalados.
- Capturas no Xephyr iguais às da Fase 0, exceto o texto de CPU/RAM/relógio da barra.
- `src/ui/fluent.h` **fica**: `src/mixer/frontend.cpp` (o fonte do painel de som)
  usa as suas funções de forma (`fluent::roundedStroke`, `fluent::circle`). A
  paleta azul dentro dele não chega a nenhum binário instalado, mas o ficheiro
  não é código morto. Limpa-se quando o painel de som puder ser recompilado.
- Nada instalado em `/nigor`. Os componentes ainda não leem `tokens()`: isso
  acontece na fase de cada um.

## Fase 2 — tipografia (Xft com recuo bitmap)

Novo `src/ui/text.h` (`nigor_text`): `open / close / width / draw / fit /
metrics / baseline`. Abre `sans` em Xft ao tamanho pedido (a mesma família que
os painéis de som e rede já usam); se o Xft não devolver fonte, ou com
`NIGOR_TEXT=bitmap`, cai sozinho para `ember::font` (bitmap) e desenha como
antes. A cor é o foreground do GC, por isso substitui `XDrawString` no sítio.

Migrados: barra, janelas (WM), Definições, switcher, desktop. Login fica para
a fase dele; menu, monitor e restantes não são recompiláveis.

O que muda para o utilizador:

- Texto suave em vez de bitmap, igual ao dos painéis de som e rede.
- Títulos com acentos passam a sair certos (UTF-8). Títulos antigos em Latin-1
  são convertidos; no recuo bitmap, o que não cabe em Latin-1 sai `?`.
- Títulos longos são cortados por carácter inteiro e levam `...`.

O que não muda: lógica de foco, eventos, geometria e configuração. No WM só
mudaram `applyWmFont`, as métricas da barra de título e o desenho do título.

Nova dependência de execução destes cinco binários: `libXft` (já instalada; é
a mesma dos painéis). O Makefile usa `pkg-config xft`. **Para a ISO:** garantir
os pacotes `libxft` e uma fonte sans (hoje resolve para Noto Sans).

### Verificação da fase

- `make OUT=build check`: 0 falhas; sem avisos novos. Dois testes novos no
  switcher para a conversão Latin-1 -> UTF-8.
- Xephyr com Xft: `capturas/fase2-*.png`.
- Xephyr com `NIGOR_TEXT=bitmap`: `capturas/fase2bitmap-*.png`, igual às
  capturas "antes" (as Definições no tema claro só diferem no relógio).
- Não ensaiado: um sistema sem nenhuma fonte instalada (o recuo foi forçado
  pela variável, não pela falta real de fontes).
- Nada instalado em `/nigor`.

## Fase 3 — barra de tarefas

Só desenho, em `src/bar/taskbar.cpp`. Lógica, auto-ocultar, ícones, rede e som
ficaram intocados. O ficheiro vivo `/nigor/src/bar/taskbar.cpp` tinha o mesmo
hash da Fase 0 antes de começar (nenhuma outra sessão o alterou).

- **Paleta**: as duas cópias da carga de cores e as constantes `kBar*`
  (violeta do `ember.h`, mais `#e88ea6` e `#d16a86`) foram substituídas por uma
  função `applyPalette()` que lê `tokens()`. Não sobra nenhuma cor fixa no
  ficheiro (o único hex é um valor de teste do leitor de XPM).
- **Laca**: fundo `bg`; no topo, 1 px de `outline` e logo abaixo 1 px de
  `sheen` (a luz que vem de cima).
- **Emblema**: assenta diretamente na laca, sem a caixa com contorno, e passa a
  estar centrado na altura da barra.
- **Botões de janela**: sem caixa em repouso. Sob o cursor ou ativa: superfície
  `raised` com raio `r1` e fio `sheen` no topo.
- **A fita**: a janela ativa leva uma faixa de 3 px na base da barra. O corpo é
  o `accent_color` do utilizador (por omissão `accentFill`) e o fio de cima é
  `accent`. É o único carmesim na barra.
- **Tooltip**: contorno `outline`, superfície `raised`, fio `sheen`; cantos
  retos (a janela não é recortada, os cantos redondos mostravam o fundo).

Não feito nesta fase: o movimento da fita (deslizar 120 ms entre botões). A
barra não tem temporizador de animação e acrescentá-lo mexe no ciclo de
eventos; fica como proposta separada.

Capturas: `capturas/barra-{dark,light}-antes-depois.png` (em cima a Fase 2, em
baixo a Fase 3, ampliado 3x) e `capturas/fase3-{dark,light}-sessao.png`.

Verificação: `make OUT=build check` 0 falhas (barra: 39 checks), sem avisos novos.
Não ensaiado no Xephyr: tooltip, estado sob o cursor, auto-ocultar, barra no topo.

Instalar (depois de aprovado): `sudo ~/nigor-redesign/tools/instalar.sh bar`
Reverter: `sudo cp -a /nigor/bin/nigor-bar.pre-redesign /nigor/bin/nigor-bar`

## Fase 4 — janelas (WM)

Só desenho, em `src/wm/wm.cpp`: as cores carregadas em `loadWmConfig` /
`applyWmConfig` e o corpo de `drawFrameTitle`. Foco, eventos, EWMH, geometria
e redimensionamento ficaram intocados (33 linhas novas, 21 removidas).

- **Paleta**: tokens em vez do violeta do `ember.h` e dos hex soltos
  (`#d16a86`, `#4a2732`, `#F1D4DD`…). Não sobra nenhuma cor fixa no ficheiro.
- **Degrau de tom**: a barra de título da janela ativa é `surface`; as
  inativas recuam para `bg`, com texto e glifos em `textDim`.
- **A fita**: a janela ativa leva 3 px no topo da barra de título. Corpo na cor
  `active_border_color` do utilizador (por omissão `accentFill`), fio de cima
  em `accent`. As inativas levam só o fio `sheen`.
- **Botões**: só glifos, sem a caixa arredondada atrás de cada um. O fechar
  leva `accent` na janela ativa.
- **Separador** entre barra de título e conteúdo: `outline`.
- As chaves `active_border_color` e `inactive_border_color` continuam a mandar
  na moldura. A borda inativa cinzento-azulada que ainda se vê nas capturas é o
  valor por omissão `#596273` de `settings.conf`; muda na fase das Definições.

Capturas: `capturas/janelas-{dark,light}-antes-depois.png` (esquerda antes,
direita depois) e `capturas/fase4-{dark,light}-sessao.png`.

Verificação: `make OUT=build check` 0 falhas, sem avisos novos.
Não ensaiado no Xephyr: janelas maximizadas, borda 0, apps com barra própria,
redimensionar e arrastar com o binário novo (a lógica não mudou, mas não foi
exercitada à mão).

Instalar (depois de aprovado): `sudo ~/nigor-redesign/tools/instalar.sh wm`
Reverter: `sudo cp -a /nigor/bin/nigor-wm.pre-redesign /nigor/bin/nigor-wm`
Se a sessão não arrancar após instalar: Ctrl+Alt+F2, entrar, correr o comando
de reverter e reiniciar.

## Fase 5 — Definições

`src/settings/settings.cpp` (só desenho e texto) e `etc/nigor/settings.conf`
(três valores por omissão). O modelo de configuração, a gravação e a zona
clicável de cada opção não mudaram; os self-tests de clique continuam a passar.

- **Paleta**: tokens em vez dos neutros azulados (`#f5f6f8`, `#e6eaf0`,
  `#b8c0cc`, `#4b5363`, `#0e1016`) e do violeta do `ember.h`; a carga de cores
  duplicada passou para uma função `loadPalette()`.
- **Navegação**: página ativa um degrau acima (`raised`) com a fita à esquerda
  (corpo na cor de destaque do utilizador, fio `accent`).
- **Opções**: lista plana com separadores `outline`, em vez de um cartão
  arredondado por opção. Controlos com raio `r1`.
- **Toggle**: ligado = cor de destaque com botão claro; desligado = `outline`
  com botão `textDim`. Rótulo "Ligado" / "Desligado".
- **Mensagens de estado**: sucesso em `text`, erro em `error`. Antes usavam a
  cor de destaque como cor de texto, o que com `#722f37` no escuro era ilegível.
- **Lema** à direita sem caixa; a fita sublinha o título da página.
- **Seletor de cores**: as 30 cores oferecidas passam a ser a família da marca
  (preto-ameixa → rosa-pálido, vinhos, carmesins) em vez de azul-ardósia e
  cinzentos frios. São valores que o utilizador escolhe, não cores da interface.
- **Voz**: tudo em português de Portugal e com acentos ("Definições",
  "Personalização", "Área de trabalho", "ecrã", "píxeis", "Guardado e
  aplicado", "O teu espaço, à tua maneira"…). O título da janela passou a
  "Definições do NigorOS"; nenhum outro componente depende do título antigo.
- **`settings.conf` do sistema**: `fallback_color` e `desktop_background`
  `#171923` → `#141014`; `inactive_border_color` `#596273` → `#3A2833`. As
  chaves e o formato são os mesmos. Quem já tem estes valores gravados na
  camada do utilizador mantém os seus.

Ferramenta nova de ensaio: `tools/clique.c` (XTest) para o `ensaio.sh` abrir a
página "Janelas" no Xephyr.

Capturas: `capturas/definicoes-{dark,light}-antes-depois.png` e
`capturas/fase5-{dark,light}-definicoes-janelas.png`.

Verificação: `make OUT=build check` 0 falhas, sem avisos novos.
Não ensaiado no Xephyr: toggle no estado ligado, seletor de cores aberto,
mensagens de estado, gravação de uma alteração.

Reparado nas capturas e por tratar: no tema claro o altifalante da barra quase
não se vê (o glifo é claro sobre fundo claro). Já era assim antes do redesign.

Instalar (depois de aprovado): `sudo ~/nigor-redesign/tools/instalar.sh settings`
e, para os valores por omissão,
`sudo install -b -S .pre-redesign -m 644 ~/nigor-redesign/etc/nigor/settings.conf /nigor/etc/nigor/settings.conf`
Reverter: `sudo cp -a /nigor/bin/nigor-settings.pre-redesign /nigor/bin/nigor-settings`
e `sudo cp -a /nigor/etc/nigor/settings.conf.pre-redesign /nigor/etc/nigor/settings.conf`

## Fase 6 — switcher (Alt+Tab) e desktop

Só desenho, em `src/switcher/switcher.cpp` e `src/desktop/desktop.cpp`.
Seleção, teclado, arrastar ícones, abrir e eliminar ficaram intocados.

**Switcher**
- Paleta dos tokens; painel de laca com contorno `outline`, fio `sheen` e raio `r2`.
- A janela escolhida sobe um degrau (`raised`, raio `r1`) e leva a fita na
  base, em vez do anel de 3 px à volta do cartão. Corpo da fita = cor de
  destaque do utilizador (como na barra), fio `accent`.
- Fundo das miniaturas: `sunken`.

**Desktop**
- Valores por omissão de fundo, etiqueta e destaque vêm dos tokens (as chaves
  do utilizador continuam a mandar).
- Glifos de tipo de ficheiro sem verde `#66bb6a`, ciano `#4fb0c6` nem
  castanhos: usam a cor da etiqueta e o par da fita (`accent` + destaque).
- Azulejo atrás do glifo: uma camada só, raio `r2`, fio `sheen`. Escolhe a
  laca (escura ou clara) que mais contrasta com a cor da etiqueta — com a
  etiqueta branca habitual fica escuro nos dois temas. Antes, no tema claro, o
  glifo branco ficava sobre rosa-pálido e mal se via.
- Ícone escolhido: `raised` com a fita na base, em vez do anel de destaque.
- Grelha e contorno do menu de contexto em `outline`; menu em `surface`/`text`.
- As cargas de cor duplicadas passaram para `loadColors()`.

`tools/ensaio.sh` passou a capturar o switcher (`--dump`).

Capturas: `capturas/switcher-fase6.png` (escuro em cima, claro em baixo),
`capturas/desktop-antes-depois.png` (feita antes da correção do azulejo no tema
claro; o estado final vê-se em `capturas/fase6-light-sessao.png`).

Verificação: `make OUT=build check` 0 falhas, sem avisos novos.
Não ensaiado no Xephyr: ícone escolhido, glifos de pasta/imagem/arquivo (o
ensaio só tem a Lixeira), menu de contexto, grelha, switcher com janela
minimizada.

Instalar: `sudo ~/nigor-redesign/tools/instalar.sh switcher` e
`sudo ~/nigor-redesign/tools/instalar.sh desktop`
Reverter: `sudo cp -a /nigor/bin/nigor-switcher.pre-redesign /nigor/bin/nigor-switcher`
e `sudo cp -a /nigor/bin/nigor-desktop.pre-redesign /nigor/bin/nigor-desktop`
(o switcher foi criado nesta sessão; o `.pre-redesign` dele é a versão de 13 de novembro).

## Fase 7 — login

`src/login/main.cpp`: só as constantes de cor, a faixa no topo do cartão e o
cursor. Nenhuma linha de PAM, de arranque da sessão, de Xauthority ou de
tratamento da palavra-passe foi alterada (`git diff` da fase: 0 linhas com
pam/setuid/exec/fork/password/xauth).

- **Paleta**: o azul-ardósia "Flow" (`#0f131a` `#161b25` `#1f2632` `#2a3341`
  `#7b8798` `#9aa7b8` `#eaf0f7`) deu lugar aos tokens escuros, lidos de
  `appearance.h` (constantes; o greeter continua a não ler configuração de
  ninguém). Campos em `sunken`, contornos em `outline`, erro em `error`.
- **A fita** no topo do cartão: corpo `accentFill`, fio `accent`, e o fio
  `sheen` por baixo. O campo ativo tem contorno duplo em `accent` (foco visível).
- **Cursor**: seta (`left_ptr`) sobre o fundo, em vez do "X" do servidor.
- **Fontes**: ficam bitmap de propósito. O greeter corre como root antes da
  sessão; não se lhe acrescenta Xft/fontconfig. O binário continua a depender
  só de libX11 e libpam.
- Não tem tema claro (já não tinha).

Captura: `capturas/login-antes-depois.png` (desenhado no Xephyr com
`tools/euid0.c`, um shim só de ensaio que faz o processo passar a verificação
de root para desenhar; não dá privilégio e nunca é instalado).

Verificação: compila sem avisos; `make OUT=build check` 0 falhas.
**Não ensaiado:** autenticação e arranque de sessão com o binário novo. Isso
exige root; no Xephyr só foi verificado o desenho, sem escrever nos campos.

Instalar (só depois de confirmar que Ctrl+Alt+F2 dá um terminal de texto):
`sudo ~/nigor-redesign/tools/instalar.sh login`
Reverter, a partir do TTY se o ecrã de login falhar:
`sudo cp -a /nigor/bin/nigor-login.pre-redesign /nigor/bin/nigor-login` e reiniciar.

## Painel de rede — espaçamentos e scroll

Pedido: organizar o painel sem mudar funcionalidade. `src/network/ui_layout.h`
e `src/network/network_panel.cpp`; ligação à rede, modelo e ações intocados.

O fonte reproduz o binário instalado (de 30 de outubro) em todo o texto e
comportamento visível, mas não byte a byte: as opções de compilação originais
não são conhecidas. Passou a ter alvo no Makefile (`nigor-network`).

Causas e correções:

1. **Linhas umas sobre as outras.** As alturas dos blocos eram calculadas com o
   tamanho nominal da letra (16), mas uma linha de Noto Sans a 16 px ocupa ~22.
   As métricas passam a usar as alturas reais das fontes abertas; título,
   subtítulo e percentagem alinham pelas linhas de base reais.
2. **Texto por cima do rodapé.** O recorte da lista só se aplicava às formas;
   o texto (Xft) não era recortado. Acrescentado `XftDrawSetClipRectangles`.
3. **Scroll morto.** `plan_.scrollOffset = scroll_ = clampScroll(plan_)`
   limitava o valor antigo (zero) e deitava fora o pedido: nem a roda nem o
   Page Down rolavam. Além disso, cada atualização da rede refazia o plano e
   repunha a lista no topo. Ambos corrigidos em `applyScroll()` / `rebuild()`.
4. Cabeçalho colado ao bloco de estado: passou a ter folga; o bloco de estado
   cresce uma linha quando há evidência e detalhe ao mesmo tempo.
5. Botões "Desligar"/"Esquecer" com a altura do cartão inteiro: têm agora
   altura de botão, centrados. "Procurar" e o interruptor tinham a zona de
   clique 6 px ao lado do desenho; usam agora a mesma largura.
6. O aviso era desenhado duas vezes (rodapé e fundo da lista): fica só no rodapé.
7. A mensagem de erro da palavra-passe ganhou a sua linha.

Ensaio no Xephyr (`--live-readonly`, letra 16, 21 redes): a roda rola (0 -> 180),
a posição mantém-se após 3 s de atualizações, chega ao fim (1041) e volta a 0.
Captura: `capturas/rede-antes-depois.png` (antes; depois no topo; a meio; no fim).

Não ensaiado: ligar/desligar/esquecer uma rede, o pedido de palavra-passe e o
aviso de erro (o ensaio foi só de leitura), Page Down, e o painel aberto a
partir da barra na sessão real.

Por tratar (é dado, não espaçamento): o cartão do cabo mostra o caminho D-Bus
do dispositivo (`/org/freedesktop/NetworkManager/Devi...`) em vez do nome.

Instalar: `sudo ~/nigor-redesign/tools/instalar.sh network`
Reverter: `sudo cp -a /nigor/bin/nigor-network.pre-redesign /nigor/bin/nigor-network`

## Fase 8 — material de vidro (Liquid Glass)

Novo `src/ui/glass.h` (`nigor_glass`). Vidro real: janela ARGB de 32 bits com o
tom `bg` a um alfa < 1; o picom desfoca o que está por trás das janelas com
`_NIGOR_GLASS = 2` (regra nova no fim de `etc/nigor/picom.conf`, desfoque
gaussiano 13/6 só nessas janelas). Nada é desfocado ou translúcido sem essa marca.

Configuração (`[appearance]`, também nas Definições › Personalização):

| `material` | alfa (escuro / claro) | desfoque |
|---|---|---|
| `frosted` (omissão) | 0,90 / 0,90 | sim |
| `clear` | 0,85 / 0,81 | sim |
| `adaptive` | medido sobre o papel de parede por baixo, mínimo 0,40 | sim |
| `solid` | 1 (superfície clássica) | não |

| `graphics` | efeito |
|---|---|
| `premium` (omissão) | o material escolhido |
| `equilibrado` | sem desfoque, alfa ≥ 0,94 |
| `desempenho` | sólido |

O alfa não é escolhido a olho: é o menor que mantém `text` e `textDim` a
≥ 4,5:1 sobre qualquer fundo de preto a branco (Clear) ou sobre as cores
amostradas de `_XROOTPMAP_ID` na zona da superfície (Adaptive). Os valores da
tabela são os que o `nigor-settings --selftest` imprime. Sem compositor
(`_NET_WM_CM_S0` sem dono) ou no tema `contraste`, a superfície é sólida.

`text.h` ganhou `nigor_text::target(visual, colormap)` para o Xft desenhar em
superfícies de 32 bits.

## Fase 9 — barra de tarefas em vidro

`src/bar/taskbar.cpp`: a barra, a pré-visualização das janelas e a lista de
grupo partilham o GC, por isso usam todas a mesma superfície (`gSurf`).
Ícones compostos com alfa pré-multiplicado (sem quadrado opaco à volta).
Trocar entre vidro e sólido nas Definições reinicia a barra (`execv` de
`/proc/self/exe`): o visual de uma janela X não muda depois de criada.

Medição (Xephyr 1920x1080, picom xrender, barra com segundos — um redesenho
por segundo —, 20 s, % de um núcleo):

| modo | Xephyr | picom | nigor-bar |
|---|---:|---:|---:|
| solid | 0,05 % | 0,00 % | 0,10 % |
| frosted + equilibrado (sem desfoque) | 0,05 % | 0,05 % | 0,15 % |
| frosted + premium (desfoque) | 4,35 % | 0,05 % | 0,15 % |

O desfoque do backend xrender é feito pelo servidor X (no Xephyr, em CPU).
Num Xorg com glamor o custo será outro; não foi medido na sessão real.

Instalar: `bin/nigor-bar`, `bin/nigor-settings`, `etc/nigor/picom.conf`,
`etc/nigor/settings.conf`, e reiniciar o picom.

## Fase 10 — menu Iniciar e pesquisa (Super+Espaço) em vidro

`src/menu/menu.cpp`: a janela usa `nigor_glass::surface` (o Adaptive mede o
papel de parede no canto onde o menu abre); o fundo e o rodapé passam a ser o
vidro com o tom e o alfa da barra; os ícones compõem-se com alfa. Cartões,
campo de pesquisa e botões continuam opacos (`raised`/`sunken`).

A pesquisa universal já existia e está ligada a Super+Espaço em
`etc/nigor/shortcuts.conf` (`super+space=menu`): aplicações, páginas das
Definições e ficheiros da pasta pessoal (a partir de 2 letras, no máximo 8).
O texto do campo passou a dizê-lo. Não há calculadora nem pesquisa na web.

Ensaio: Xephyr com picom, `nigor-menu --probe`, Frosted e Solid lado a lado.

## Fase 11 — Activity Bar (MPRIS)

Novo `src/ui/mpris.h` (`nigor_mpris`) e uma pílula ao centro da barra com o
que está a tocar: glifo de estado (pausa quando toca, triângulo quando está em
pausa), «título · artista» e ⏭. Clique na pílula = `PlayPause`; no ⏭ = `Next`.

- Leitura: um fio com a sua própria ligação sd-bus (sessão) chama `ListNames`,
  `PlaybackStatus` e `Metadata` uma vez por segundo, com limite de 300 ms por
  chamada. A barra só copia o resultado; um leitor pendurado não a bloqueia.
- Escolha: o leitor a tocar ganha ao que está em pausa; parado ou sem título
  não aparece. A pílula encolhe entre as janelas e as leituras da direita e
  desaparece quando não cabem ~6 letras.
- A barra passa a ligar à `libsystemd` (já usada pelo `nigor-notify`).

Ensaio no Xephyr com um leitor MPRIS mínimo (Gio, só de ensaio): a tocar →
clique → em pausa → ⏭ → segunda faixa; o leitor registou `PlayPause` e `Next`.
Medição (Xephyr 1920x1080, vidro, 30 s): `nigor-bar` 0,13 % de um núcleo sem
leitor e 0,13 % com leitor (a resolução da medida é 0,03 %).

Não feito: anterior, barra de progresso, capa do álbum, escolher entre vários
leitores, ouvir `PropertiesChanged` em vez de sondar.

## Fase 12 — vidro mais visível

O vidro das fases 8–10 mal se via: o alfa garantia texto **e** texto secundário
a 4,5:1 sobre branco, o que dava 0,85–0,90. Agora:

- O alfa segue só o texto principal. O texto secundário passa a ser o
  `textDim` do tema, aproximado do `text` apenas o necessário para continuar a
  ≥ 4,5:1 sobre o mesmo vidro (`nigor_glass::legibleDim`). A regra de
  acessibilidade mantém-se para todo o texto.
- Alfas (`nigor-settings --selftest`), escuro / claro: Frosted 0,75 / 0,75,
  Clear 0,61 / 0,55, Adaptive medido com mínimo de 0,35.
- Rebordo especular (`nigor_glass::rim`): 1 px de luz no rebordo e um degradê
  que se apaga, na barra (topo, ou base se a barra estiver em cima) e no menu
  (logo abaixo da fita).
- Desfoque do picom: gaussiano 21/10 (era 13/6).

Medição (`tools/medir-vidro.sh`, Xephyr 1920x1080, barra com segundos, 20 s,
% de um núcleo):

| modo | Xephyr | picom | nigor-bar |
|---|---:|---:|---:|
| solid | 0,05 | 0,05 | 0,15 |
| frosted + equilibrado | 0,05 | 0,00 | 0,10 |
| frosted + premium | 7,90 | 0,00 | 0,10 |
| frosted + premium, menu aberto | 9,30 | 0,10 | 0,15 |

O desfoque 21/10 custa cerca do dobro do 13/6 (4,35 %) no Xephyr. Na sessão
real (Xorg), o custo não foi medido.

Ferramentas de ensaio: `tools/ensaio-vidro.sh`, `tools/medir-vidro.sh`,
`tools/raiz.c` (fundo do root com `_XROOTPMAP_ID`; no Xephyr o feh não a
publica) e `tools/leitor-mpris.py` (leitor MPRIS de ensaio).
Capturas: `capturas/vidro2-frosted-clear.png`.

## Fase 13 — Liquid Glass com refração real

Pesquisa: técnicas de kube.io («Liquid Glass in the browser») e aave.com
(«Building glass for the web»): perfil de rebordo squircle, lei de Snell,
franja cromática e luz especular dependente da normal. Do LunariaOS vi a
imagem de apresentação do repositório (barra flutuante arredondada, cartões e
janelas de cantos grandes). O próprio site avisa que as pré-visualizações são
simuladas.

Novo `src/ui/liquid.h` (`nigor_liquid`). Não é transparência: o programa lê
os píxeis que estão por trás da superfície e pinta-os como uma lâmina de vidro.

- **Fundo:** o menu copia o ecrã (`XCopyArea` com `IncludeInferiors`) antes de
  se mapear; com o picom, vêm também as janelas. A barra usa o papel de parede
  (`_XROOTPMAP_ID`) e refaz-se quando ele muda.
- **Desfoque:** 3 caixas separáveis (≈ gaussiano, raio 10) e saturação × 1,45.
- **Refração:** perfil do rebordo h(x) = (1 − (1 − x)⁴)^¼. Um raio vertical
  dobra pela lei de Snell (n = 1,5) e desvia-se espessura·tan(θ₁ − θ₂) para
  dentro (espessura 22 px, rebordo 20 px). A franja cromática desloca o vermelho
  e o azul ±12 % do desvio.
- **Luz:** especular no rebordo virado para a luz (−60°), com reflexo a 35 %
  no lado oposto, aresta sempre acesa (Fresnel 0,18) e um brilho gaussiano
  (σ = 70 px) que segue o ponteiro no perfil premium.
- **Legibilidade:** o tom tem o menor alfa (mínimo 0,25) que mantém o texto
  a ≥ 4,5:1 sobre as cores que lá estão de facto (amostras do fundo desfocado).
  O texto secundário ajusta-se com `legibleDim`.
- **Barra:** pílula flutuante (margem `barH/9`, cantos de meia altura). A
  janela ativa passa a um traço curto sob o ícone, dentro do vidro.
- **Menu:** cantos de 18 px com alfa (ARGB) quando há compositor e máscara
  sem ele. Abre a subir 24 px em 260 ms, com a lente a assentar como uma mola.
- `[appearance] material=liquid` é o novo valor por omissão. Funciona sem
  compositor; para o picom é opaco (`_NIGOR_GLASS = 3`, sem desfoque dele).

Medições:

| o quê | onde | valor |
|---|---|---|
| construir o vidro do menu (460×640) | Xephyr | 31–49 ms |
| construir o vidro do menu (508×640) | Xorg real | 48–83 ms |
| redesenho do menu em vidro / sólido | Xephyr | 2,1–2,2 ms / 0,3 ms |
| redesenho do menu em vidro | Xorg real | 2,9–4,3 ms |
| barra liquid, 1 redesenho/s, 20 s | Xephyr | Xephyr 0,10 %, nigor-bar 0,35–0,40 % |
| barra frosted (desfoque do picom), 20 s | Xephyr | Xephyr 8,10 %, nigor-bar 0,10 % |

Não resolvido: na sessão real, o 1.º desenho após abrir esperou 265–900 ms
pelo servidor. Reproduzi o mesmo com um programa de 20 linhas sem nada do
NigorOS (`XPutImage` de 508×640 com uma janela mapeada). Nessa altura, o fio
principal do Xorg estava a ~100 % em repouso e o `clamscan` do CyberSafe a
~120 %. A abertura animada sofre com isso: no Xephyr fez 2–3 frames em vez
de ~16. Não medi o Xorg sem essa carga.

Fora desta fase: partículas, cartões 3D, vidro nos painéis de som, rede e
notificações, e reler o fundo do menu quando o ecrã muda (hoje passa a sólido).
