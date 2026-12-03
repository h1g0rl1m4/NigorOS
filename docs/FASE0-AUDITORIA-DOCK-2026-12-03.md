# Fase 0 — Auditoria para o redesign (Dock, Liquid Glass, centralização)

Data: 3 de dezembro de 2026 · Branch `main` · Ponto de recuperação: etiqueta local `antes-redesign-dock` (commit `a4d30db`).
Só leitura: nenhum ficheiro de código foi alterado nesta fase.

## 1. Mapa do que existe

| Área | Onde | O que já faz | O que falta para o pedido |
|---|---|---|---|
| Barra de tarefas | `src/bar/taskbar.cpp` (2 903 linhas, processo `nigor-bar`) | Pílula Liquid Glass (material Spotlight), emblema, uma célula por **aplicação** (janelas agrupadas), indicador de ativa, pré-visualização das janelas ao fim de ~350 ms (miniatura lida ao picom, título, ✕ fechar, «minimizada» quando não há imagem), cápsula de multimédia (MPRIS, capa), relógio, som, rede, bateria, bandeja, CPU/RAM, ocultação automática, barra própria em cada ecrã secundário. Posição: em baixo ou em cima | Aplicações **fixadas** (não existem), ordem por arrasto, **ampliação**, alinhamento esquerda/centro/direita, posições laterais (vertical), largura adaptada ao conteúdo, **menu de contexto** (não há clique direito nas células), tooltip próprio (o nome só aparece no cartão de pré-visualização), largar ficheiros num ícone |
| Gestor de janelas | `src/wm/wm.cpp` (`nigor-wm`) | Molduras com barra de título de vidro, maximizar/minimizar/restaurar, **Snap** (metades, quartos, maximizar; Super+setas e arrastar para a borda), áreas de trabalho dinâmicas, mover janela entre áreas, reorganização ao mudar de ecrã, reserva de espaço da barra (lê `_NIGOR_BAR_RECT`) | Reservar espaço para uma Dock lateral; animações de abrir/fechar/minimizar (hoje só os desvanecimentos do picom); opção para desligar o Snap; «guardar a última posição das janelas» |
| Compositor | picom (sistema), `etc/nigor/picom.conf` | Backend **xrender**, sombras, desvanecimentos, desfoque gaussiano, `use-damage` | Nada a criar. Regra: nenhum segundo compositor |
| Liquid Glass | `src/ui/liquid.h` (826 linhas) + `glass.h` | Materiais `Clear/Regular/Thick/Control/Notification/Dock`, lente à Apple (bisel 10–22 px, Snell, dispersão), gota/luz Spotlight, tom mínimo com contraste ≥ 4,5:1, cálculo só quando o fundo muda (não a cada fotograma) | Intensidade global (discreto/equilibrado/intenso), material **por componente**, adaptação ao papel de parede (hoje o tom só garante contraste) |
| Sistema de temas | `src/ui/appearance.h` | Tokens únicos (cores, raios, espaçamentos), tema escuro/claro/contraste, cor de destaque, aviso a todos os componentes por `_NIGOR_SETTINGS_CHANGED` (sem reinício, exceto a barra ao trocar vidro↔sólido) | Tokens de animação (durações, curvas), material elevado/destaque como nomes explícitos |
| Definições | `src/settings/settings.cpp` (`nigor-settings`) | Páginas com escolhas, interruptores, passos; grava só no ficheiro do utilizador (`~/.config/nigor/settings.conf`), atómico. «Personalização» já tem Material (`liquid/frosted/clear/adaptive/solid`) e Perfil gráfico (`premium/equilibrado/desempenho`). «Barra de tarefas» tem posição, altura, relógio, segundos, CPU, RAM, nome, ocultar | Secção Dock completa, Organização do ambiente de trabalho, movimento reduzido, botão «restaurar padrão», pré-visualização ao vivo |
| Menu de aplicações | `src/menu/menu.cpp` (`nigor-menu`) | Pesquisa enquanto se escreve (usa o Index — não há segundo indexador), 9 fixados **fixos no código**, todas as aplicações (.desktop com ícones reais), teclado, Escape, animação de entrada de 24 px. Abre **no canto inferior esquerdo**, por cima da barra | Abrir ao centro (opção), categorias, recentes, fixados editáveis, arrastar para a Dock, menu de contexto, ordenação |
| Alt+Tab e visão geral | `src/switcher/switcher.cpp` (`nigor-switcher`) | Alt+Tab ao centro com miniaturas (picom), horizontal ou vertical; Super+Tab mostra as áreas de trabalho | Agrupar por aplicação na visão geral; animação de entrada; posição tradicional como opção |
| Notificações e centro de controlo | `src/notify/notify.cpp` (`nigor-notify`) | Servidor freedesktop, cartões no canto inferior direito, até 4, ações, críticas não expiram, fusão de repetidos, **Não incomodar**. Clique no relógio abre o painel: Wi-Fi, Não incomodar, Definições, volume, brilho, histórico, calendário | Posição configurável (centro superior, cantos), agrupar por aplicação, limpar todas; centro de controlo separado do histórico com Bluetooth, saída de áudio, modo escuro, acessibilidade |
| Atalhos | `src/hotkeys/hotkeys.cpp` + `etc/nigor/shortcuts.conf` | Super (menu), Super+E, Super+I, Alt+Tab, Super+Tab, Super+D, Super+setas, Ctrl+Super+setas, Super+L, Super+V, capturas | Atalhos para centro de controlo e mostrar/ocultar a barra; página nas Definições (hoje só se edita o ficheiro) |
| Acessibilidade | tema `contraste`, perfil `desempenho`, teclado no ecrã | Alto contraste; o perfil `desempenho` desliga vidro e animações | Opção própria de movimento (normal/reduzido/desligado), separada do perfil gráfico |

## 2. O que funciona e foi verificado antes desta fase
Os 25 conjuntos de testes (`make OUT=build check`) passam, com 0 falhas, a 3/12 depois do último commit. A barra instalada é igual ao build (`cmp`).

## 3. Consumo atual (base para comparar no fim)
Medido na sessão real, 1920×1080, 10 s em repouso, via `/proc/<pid>/stat`:

| Processo | CPU (um núcleo) | Memória (RSS) |
|---|---|---|
| nigor-bar | 0,8 % | 25 MB |
| picom | 3,8 % | 137 MB |
| nigor-wm | 0,1 % | 11 MB |
| nigor-notify | 0 % | 14 MB |
| nigor-desktop | 0 % | 11 MB |

## 4. O que pode ser reutilizado (e não deve ser refeito)
- Agrupamento por aplicação, ícones (`glyphForWindow`, cache de ícones), pré-visualizações e o fecho pelo ✕: são a base da Dock.
- `liquid.h`: o material `Dock` + `spot` é o fundo da cápsula; o vidro só é recalculado quando o fundo ou o tamanho mudam.
- `appearance.h`: a configuração em camadas e o aviso `_NIGOR_SETTINGS_CHANGED` servem para todas as novas opções.
- O Snap e as áreas de trabalho do WM já cobrem a maior parte da secção 11.
- O Index já serve a pesquisa do menu.

## 5. Riscos e limites técnicos encontrados
1. **Ampliação sem compositor.** Os ícones ampliados têm de sair por cima da cápsula. Com o picom há transparência (janela ARGB mais alta que a cápsula, com a zona de clique recortada por XShape). Sem compositor não há transparência: a ampliação tem de ficar dentro da altura da cápsula ou ser desligada.
2. **Dock lateral** obriga o WM a reservar espaço à esquerda ou à direita (hoje só reserva em baixo e em cima).
3. **Mudar a largura da barra** muda a zona onde o vidro é calculado; tem de ser animado sem recalcular a lente a cada passo (recalcular só no fim, desenhar a moldura esticada durante a transição).
4. **Ficheiro de 2 903 linhas.** A Dock deve entrar como módulo próprio (`src/bar/dock.h`, lógica pura testável) em vez de crescer o `taskbar.cpp`.
5. **Ecrã de login:** sem compositor, sem vidro real (já conhecido).

## 6. Próxima fase
Fase 1 (especificação visual e técnica), depois de o utilizador escolher a disposição da Dock (ver a proposta na conversa).
