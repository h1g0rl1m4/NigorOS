# Redesign do NigorOS — Dock, materiais e centralização (Fase 1)

Data: 3 de dezembro de 2026 · Base: auditoria em `docs/FASE0-AUDITORIA-DOCK-2026-12-03.md`.
Esta especificação detalha a **Dock (Fase 2)** e a **personalização (Fase 3)**. As fases 4 a 6 (painéis, integração, testes globais) ficam aqui só em linhas gerais e terão especificação própria quando lá chegarmos.

Legenda: **[utilizador]** = decidido pelo utilizador · **[minha decisão]** = escolha minha, que podes corrigir.

## 1. Intenção
Um ambiente centrado, flutuante e leve, com a identidade Red Velvet. O utilizador controla a experiência: centrado ou tradicional, com vidro ou sólido, com aplicações fixadas ou com uma barra só dinâmica.

**Objetivos:** Dock adaptável com fixar, ordenar e ampliar · vidro configurável por componente · posição de cada painel configurável · movimento reduzido.
**Fora do âmbito:** segundo compositor, segunda barra, segundo indexador, segundo sistema de temas, ISO, push.
**Seria um fracasso mesmo a funcionar:** se a barra passar a gastar CPU visivelmente enquanto o rato se move, se o vidro tornar o texto ilegível, se os atalhos existentes deixarem de funcionar, ou se o sistema sem compositor ficar transparente por acidente.

## 2. Abordagens consideradas
| Abordagem | Vantagem | Custo | Escolha |
|---|---|---|---|
| **A. Evoluir o `nigor-bar` para duas cápsulas** (aplicações ao centro e estado do sistema no canto), com a lógica nova num módulo puro `src/bar/dock.h` | Reaproveita os ícones, o agrupamento, as pré-visualizações, o vidro, a reserva de espaço e as barras secundárias. Um só processo | O `taskbar.cpp` precisa de ser repartido com cuidado | **Escolhida [utilizador: duas cápsulas]** |
| B. Novo processo `nigor-dock` ao lado da barra | Código novo e limpo | Duplica a lista de janelas, os ícones e a reserva de espaço, o que o pedido proíbe | Rejeitada |
| C. Uma só cápsula com aplicações e estado | Mais compacta | O centro desloca-se quando o relógio ou a bandeja mudam de largura (contraria a 3.2) | Rejeitada [utilizador] |

## 3. Disposição

```
 Inferior (padrão), alinhamento ao centro:

                 ╭──────────────────────────────────────╮          ╭───────────────────╮
                 │ ◆ │ 📁 🌐 ⌨ ⚙ │ 🎵 📝            │          │ ▸ 🔊 📶 🔋 14:32  │
                 ╰──────────────────────────────────────╯          ╰───────────────────╯
                   ▲    fixadas      ▲ abertas não fixadas                estado do sistema
                 menu            •  indicador carmesim sob as abertas
                                   ━  traço mais longo na ativa
```

- **Cápsula de aplicações** [utilizador]: emblema (abre o menu) · pesquisa (opcional) · fixadas · separador · abertas não fixadas · lixeira (opcional). A largura vem do conteúdo.
- **Cápsula de estado** [utilizador]: bandeja (recolhida em ▸), cápsula de multimédia (opcional), som, rede, bateria, relógio (clique abre o painel atual). Fica no canto final: à direita em baixo; em baixo quando a Dock está na lateral.
- **Centro verdadeiro:** a cápsula de aplicações centra-se no ecrã inteiro, não no espaço que sobra à esquerda da cápsula de estado. Se as duas se tocarem, a de aplicações desliza para o lado até haver 12 px de folga, e só nesse caso deixa o centro [minha decisão].
- **Posições:** inferior (padrão), esquerda, direita, e também topo (já existe e mantém-se) [minha decisão]. Nas laterais tudo roda: os ícones ficam em coluna e o estado fica no fundo da coluna.
- **Alinhamento:** centro, início ou fim, aplicado ao conjunto de ícones.
- **Medidas padrão** [minha decisão]: ícone de 40 px (de 28 a 64), espaço de 8 px, margem interior de 8 px, 10 px da borda do ecrã, raio igual a metade da altura, e largura máxima de 90 % do ecrã.
- **Excesso de ícones:** primeiro os ícones encolhem até 28 px. Se mesmo assim não couberem, o último lugar passa a um botão «»», que abre uma lista com as aplicações escondidas [minha decisão; o pedido deixa escolher entre deslizar e uma área secundária].
- **Reserva de espaço:** a Dock publica `_NET_WM_STRUT_PARTIAL` no lado onde está e alarga `_NIGOR_BAR_RECT` para incluir a orientação. O `nigor-wm` passa a reservar também a esquerda e a direita (hoje só reserva em cima e em baixo), e as janelas maximizadas não ficam por baixo da Dock [minha decisão].
- **Ocultar automaticamente:** as duas cápsulas escondem-se e aparecem juntas. Em ecrã inteiro escondem-se, salvo se a opção disser o contrário.
- **Ecrãs secundários:** com «todos os monitores», cada ecrã tem as duas cápsulas, como hoje tem uma barra. Com «só o principal», os outros ecrãs não têm nada.
- **Mudança de largura:** animada em 180 ms. Durante a animação desenha-se o vidro antigo esticado e a lente só é recalculada no fim.

## 4. Dados e persistência
- **Fixadas:** `~/.config/nigor/dock.list`, um id `.desktop` por linha, pela ordem. É um ficheiro próprio porque o `nigor-settings` reescreve o `settings.conf` inteiro, e escreverem os dois no mesmo ficheiro dava corridas. A gravação é atómica (ficheiro temporário e depois `rename`) [minha decisão].
- **Fixadas iniciais** (sem ficheiro) [minha decisão]: Ficheiros, Navegador, Terminal, Centro de Aplicações, Definições.
- **Ligar uma janela a uma aplicação**, por esta ordem: `StartupWMClass` do `.desktop`, nome do `.desktop`, programa do `Exec`, e por fim `WM_CLASS` sem distinguir maiúsculas. Uma janela sem `.desktop` correspondente aparece como aberta não fixada, com o ícone da janela.
- **Instalada, fixada e em execução são três coisas diferentes:** o menu lista as instaladas, o `dock.list` guarda as fixadas e `_NET_CLIENT_LIST` dá as que estão em execução. Uma fixada fechada mostra só o ícone. Uma aberta não fixada desaparece quando a última janela fecha.
- **Opções:** secção `[dock]` do `settings.conf`, lidas com `nigor_appearance::setting` e aplicadas ao vivo com `_NIGOR_SETTINGS_CHANGED`, como hoje.

## 5. Ampliação
- **Escala** de cada ícone pela distância *d* do centro do ícone ao rato: `s = 1 + (máx − 1) · cos²(π·d / (2·R))` para *d* < *R*, senão 1. *R* = 2,5 ícones com vizinhos ligados (o vizinho direto fica perto de 60 % e o segundo perto de 20 %) e 0,5 ícone com vizinhos desligados.
- **Padrão** [minha decisão]: máximo 1,6×, transição de 160 ms com a curva `cubic-bezier(.2,.8,.2,1)`. O mínimo é 1,2× e o máximo 2,0×.
- **Sem saltos:** os ícones ampliados afastam-se para os lados de forma simétrica, à volta da posição do rato. O ícone sob o rato continua sob o rato e o centro do conjunto não se mexe. **O fundo de vidro não muda de largura** durante a ampliação: os ícones das pontas podem passar ligeiramente para fora da cápsula (como no macOS).
- **Cliques:** o teste de clique usa as posições desenhadas, o que se vê. Como a posição do ícone sob o rato não muda, o clique cai sempre onde o utilizador aponta.
- **Camada própria:** a janela da Dock é mais alta (ou mais larga, nas laterais) do que a cápsula, com uma margem para o crescimento. A zona sensível ao rato é recortada à cápsula com XShape (input), por isso essa margem não rouba cliques às janelas por baixo.
- **Desempenho:** o vidro da cápsula fica guardado em pixmap. Mover o rato só volta a compor os ícones por cima, com ícones pré-escalados em passos de 2 px. Há no máximo um desenho por cada 16 ms e nenhum quando o rato está parado. Medição obrigatória antes e depois (secção 9).
- **Sem compositor (sem ARGB):** a margem não pode ser transparente. A ampliação fica limitada ao que cabe dentro da cápsula (≤ 1,15×), e as Definições dizem «ampliação completa precisa do compositor» [minha decisão].

## 6. Interação
| Ação | Resultado |
|---|---|
| Clique numa aplicação fechada | Abre-a (o `Exec` do `.desktop`), com o indicador a pulsar até aparecer a janela (máximo 10 s) |
| Clique numa minimizada | Restaura a janela |
| Clique noutra aplicação aberta | Traz a janela mais recente à frente |
| Clique na aplicação ativa | Configurável: **minimizar** (padrão), não fazer nada, ou alternar entre as janelas do grupo |
| Rato parado 400 ms | Tooltip com o nome, por cima do ícone ampliado. Não aparece se o rato se mover a mais de 600 px/s |
| Rato parado 700 ms numa aplicação com janelas | A pré-visualização atual (cartões, título, ✕, janela ativa destacada) substitui o tooltip. Pode ser desligada |
| Clique direito | Menu de contexto (abaixo), perto do ícone e nunca ao centro |
| Arrastar um ícone mais de 6 px | Reordena. Arrastar uma aberta não fixada para a zona das fixadas fixa-a. A ordem grava-se ao largar |
| Arrastar do menu de aplicações para a Dock | Fixa a aplicação na posição onde se larga |
| Largar ficheiros num ícone (XDND) | Abre a aplicação com esses ficheiros se o `.desktop` aceitar o tipo (`MimeType`); se não aceitar, o ícone não reage |

**Menu de contexto** (só aparece o que funciona): Abrir (quando está fechada) · Nova janela (quando o `.desktop` tem a ação `new-window` ou aceita ser lançado de novo) · Mostrar todas as janelas (com 2 ou mais) · Fixar / Retirar da Dock · Fechar janela (com 1) · Fechar todas as janelas (com 2 ou mais). «Manter na barra» e «Sair da aplicação» juntam-se a «Fixar» e a «Fechar todas», porque no X11 fazem o mesmo [minha decisão].

**Indicadores:** um ponto carmesim de 4 px por cada aplicação aberta; um traço de 14×3 px na ativa. Aparecem e desaparecem com uma transição de 120 ms.

## 7. Materiais, centralização e movimento (Fase 3)
**Materiais** (os nomes são os do pedido; por baixo usa-se o `liquid.h` atual):
- `[appearance] material` já existe e passa a ser o material global. Valores: `liquid` (Liquid Glass), `frosted` (vidro escuro), `solid` (sólido). `clear` e `adaptive` continuam aceites e são tratados como `liquid` e `frosted` [minha decisão].
- `[appearance] glass_intensity = discreto | equilibrado | intenso`, com `equilibrado` por omissão. O nível muda o véu, o desfoque e o brilho do rebordo, e o tom mínimo de 4,5:1 mantém-se sempre.
- `[materials] <componente> = auto | liquid | frosted | solid` para: dock, status, menu, control, notifications, switcher, overview, context, calendar, osd, settings, files_header. Com `auto` aplica-se a tabela 5.5 do pedido.
- **Adaptação ao fundo:** a luminosidade e a tonalidade média do papel de parede atrás de cada painel são calculadas só quando o papel de parede, o painel ou o material mudam, nunca de forma contínua. Sobre fundo claro o tom sobe; sobre fundo escuro o brilho do rebordo sobe.
- **Sem vidro:** com `solid`, todos os componentes usam a superfície opaca dos tokens. Sem compositor, `frosted` passa a `solid`, para que nada fique transparente por acidente.

**Centralização** `[layout]`: `centered = true|false` muda tudo de uma vez, e cada painel pode ainda ter a sua escolha: `menu`, `search`, `control` = `center | anchor` · `notifications` = `top-center | top-right | top-left` · `switcher` = `center | classic` · `settings` = `center | last` · `dialogs` = `center | parent` · `remember_windows = true|false`. Os menus de contexto ficam sempre perto do rato. As janelas normais seguem as regras atuais do gestor de janelas (cascata).

**Movimento** `[accessibility] motion = normal | reduced | off`. Tokens novos no `appearance.h`: curto 120 ms, normal 180 ms, longo 280 ms, curva de saída `(.2,.8,.2,1)`, curva de entrada `(.4,0,1,1)`, mola só em `normal`. Com `reduced`, a ampliação fica no máximo em 1,2× e sem vizinhos, os deslocamentos são de 30 %, não há mola e só se usam desvanecimentos. Com `off` as transições são instantâneas. O `graphics=desempenho` passa a implicar `motion=off` e `material=solid`.

## 8. Definições
- Página nova **Dock**, que substitui a atual «Barra de tarefas» (as chaves antigas continuam a ser lidas):
  - **Organização:** posição, alinhamento, ocultar automaticamente, monitores (principal ou todos), mostrar abertas, mostrar fixadas, separador, indicadores, relógio, área de notificações, lixeira, pesquisa.
  - **Aparência:** material da Dock, tamanho dos ícones, espaçamento, raio, sombra, estilo do indicador.
  - **Interação:** ampliação, intensidade, velocidade, vizinhos, pré-visualização, tooltip, clique na aplicação ativa.
  - **Comportamento:** atraso para ocultar, atraso para mostrar, mostrar ao aproximar o rato, ecrã inteiro (esconder ou manter).
- A pré-visualização é a própria Dock: cada mudança aplica-se ao vivo [minha decisão; evita uma segunda Dock desenhada dentro das Definições].
- Botão **Repor padrão**: retira a secção `[dock]` do ficheiro do utilizador e mantém `dock.list`.
- Também novas: páginas «Organização do ambiente de trabalho» e «Materiais», e «Movimento» dentro de Acessibilidade.

## 9. Desempenho e critérios de teste
- **Lógica pura no `dock.h` com testes no `--selftest`:** largura e centro (centro verdadeiro com a cápsula de estado presente e encostada), escala da ampliação (máximo sob o rato, vizinhos a decair, 1 fora de *R*, simetria), ícone sob o rato estável durante a ampliação, reordenação, leitura e gravação do `dock.list`, ligação janela → `.desktop`, menu de contexto por capacidades, excesso de ícones, posições laterais.
- **No Xephyr (simulado):** fixar, retirar, reordenar, clicar em cada estado, tooltip, pré-visualização, menu de contexto, XDND, com vidro e sem vidro, sem compositor, e com `motion` em `reduced` e em `off`.
- **Na sessão real (depois de instalar):** os mesmos passos à mão, mais a medição.
- **Limites de consumo:** em repouso, a barra ≤ 1 % de CPU (hoje 0,8 %); a mover o rato sobre a Dock, ≤ 8 % de um núcleo; a memória sobe no máximo 10 MB.
- **Regras:** os 25 conjuntos de testes continuam a passar e os atalhos atuais continuam iguais.

## 10. Ordem de construção
1. **Fase 2a:** repartir o `taskbar.cpp` em duas cápsulas, sem funcionalidades novas e com o resultado igual ao atual na cápsula de estado.
2. **Fase 2b:** `dock.h` com fixadas, ligação às janelas, alinhamento e posições.
3. **Fase 2c:** ampliação, tooltip, indicadores.
4. **Fase 2d:** menu de contexto, arrastar, XDND, arrastar a partir do menu.
5. **Fase 3:** Definições, materiais, centralização, movimento.
6. **Fases 4–6:** cada uma com especificação própria.

Cada passo termina com testes, um commit local e um relatório, sem push.

## 11. O que fica para quem constrói
Os nomes internos, o passo exato dos ícones pré-escalados, o desenho do botão «»», a curva exata do pulsar ao abrir uma aplicação e o recorte XShape nas laterais.
