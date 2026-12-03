# Red Velvet 2.0 — Fase 0

3 de dezembro de 2026. A auditoria distingue a sessão instalada da árvore de desenvolvimento. O ensaio do vidro usou um Xephyr :2, 1280 × 800, com picom/XRender. [Capturas e recursos atuais](auditoria/)

## Falha reproduzida no vidro

Uma janela de ensaio por baixo do menu mudou do bordô `(94, 15, 56)` para o verde `(18, 105, 88)`. O píxel testemunha fora do menu mudou. Compararam-se os mesmos 167 320 píxeis de uma região interior. Mudaram **0** após a alteração da janela de fundo. Ao mover o menu de `(8, 96)` para `(400, 110)` por X11, compararam-se os mesmos píxeis em coordenadas relativas ao painel. Voltaram a mudar **0**. [Fundo inicial](auditoria/vidro-antes.png) · [Fundo alterado](auditoria/vidro-fundo-mudou.png) · [Menu deslocado](auditoria/vidro-menu-movido.png)

| Componente | Processo atual | Consequência |
|---|---|---|
| Menu Iniciar | Captura a raiz uma vez antes de mapear. Mover ou iluminar a lente continua a pintar a captura inicial. | Vidro congelado ao deslocar o painel e ao mudar uma janela por baixo. O menu base é um popup `override_redirect`. |
| Definições, Ficheiros, Centro de Aplicações, Centro de Segurança e Mixer | `WindowGlass.moved` agenda a próxima captura para 150 ms depois do último `ConfigureNotify`. `due` usa o papel de parede. | A lente segue a janela com os píxeis antigos durante o movimento. Mesmo depois de atualizar, a amostra contém apenas o wallpaper. |
| Dock e molduras | Leem `_XROOTPMAP_ID` e mantêm o vidro em cache. | Refração do papel de parede sem acesso ao conteúdo das aplicações sob a barra. |
| Notificações, Alt+Tab, calendário, rede, widgets, OSD e painéis afins | Usam `Panel` ou o material X11 conforme o componente. `Panel` pode capturar antes de mapear. | O estado varia por consumidor. A revisão global exige ensaios individuais. |
| Picom | GLX por defeito na sessão, com XRender como fallback. Processa a região danificada e o desfoque. | O desfoque do compositor pode seguir a cena. O shader configurável do picom recebe a textura da própria janela. |
| Wobbly | Lê um pixmap de janela XComposite para o efeito de movimento. | A infraestrutura já sabe aceder a janelas redirecionadas. O Wobbly não fornece uma textura do fundo anterior a cada vidro. |

A causa está no ciclo de captura e invalidação. A lente já calcula desvio ótico, dispersão, rebordo e contraste. Repetir `XGetImage` sobre a raiz com o menu visível pode voltar a ler o próprio menu. Para o primeiro ensaio de refração dinâmica, a menor alteração proposta é amostrar apenas janelas redirecionadas abaixo do painel numa região limitada, usando a pilha X11 e XDamage. O picom conserva a composição no ecrã. Se essa amostra ficar inconsistente com a composição real, a alternativa é um ponto de integração na composição do picom que exponha a região anterior ao desenho do painel. [Código do menu](../../../src/menu/menu.cpp) · [Motor do vidro](../../../src/ui/liquid.h) · [XComposite](https://xorg.freedesktop.org/archive/X11R7.5/doc/man/man3/Xcomposite.3.html) · [Shader do Picom](https://picom.app/picom.1.html#_shader_interface)

## Marca e ícones

O original usado no README é um PNG opaco de 1254 × 1254, `nigor-emblem-official.png` (SHA-256 começa por `0e7a04d034ead6e3`). A Dock usa o derivado oficial de 250 × 256, com 7 000 píxeis totalmente transparentes, `nigor-emblem.png` (`0a604e5824e2e2c6`). Há um derivado de 62 × 64 (`7b3b2eda4f460a90`). Os três ficheiros coincidem com os presentes em `/nigor/share/branding`. O original de segurança é outro recurso. A origem vetorial da marca principal continua por localizar. [Recursos atuais a cinco tamanhos](auditoria/recursos-atuais.png)

| Uso | Estado atual |
|---|---|
| Botão Iniciar | Emblema PNG oficial. Existe uma alternativa desenhada com três traços em forma de N se o ficheiro falhar. |
| Definições | Usam esse N desenhado no rodapé. Este é um incumprimento direto da regra da marca. |
| Menu, bloqueio, identificação, arranque e segurança | O menu tem glifos geométricos de aplicação. O Plymouth aponta para o PNG oficial. O Centro de Segurança tem um recurso próprio. A utilização da marca nos restantes pontos e o Plymouth em arranque físico precisam de validação gráfica. |
| Bloco de Notas | A entrada **Editor** abre L3afpad. O menu Iniciar pode usar um glifo geométrico e o tema tem o ícone upstream `l3afpad`. |
| Ficheiros | O `.desktop` usa o nome genérico `system-file-manager`. Na sessão, o hicolor pessoal contém um PNG para esse nome. A família de pastas, MIME e Lixeira ainda vem de papéis diferentes. |
| Bateria | Desenho procedural na Dock horizontal com terminal, percentagem e símbolo de carregamento. Na lateral é percentagem. O código de leituras e alertas de 10% e 5% é independente do desenho. |
| Definições, Terminal, navegador, Calculadora, Monitor, App Center e Segurança | Misturam ícones locais, ícones upstream e glifos geométricos. A calculadora existente está em `/nigor/bin/nigor-calculator`. O App Center usa `system-software-install`. |
| Rede, Wi-Fi, Bluetooth, áudio, brilho, energia, atualizações, captura, bloqueio, relógio e calendário | Rede e áudio têm vetores Flow convertidos em grelhas raster. Os outros variam entre glifos de ação, ícones de tema e desenho local. A família de ícones precisa de separar símbolos funcionais dos ícones de aplicação. |

O leitor nativo resolve `_NET_WM_ICON` ou o ícone do `.desktop`. A descodificação usa PNG e XPM, pelo que a integração de arte SVG deve prever PNGs de distribuição ou um descodificador medido. Para 16 e 20 px, convém testar símbolos de poucos traços e versões óticas antes de gerar os tamanhos restantes. [Leitor de ícones](../../../src/ui/icon_image.h) · [Especificação Freedesktop](https://specifications.freedesktop.org/icon-theme/latest/) · [Linguagem de ícones Lucide](https://lucide.dev/contribute/icons/design-principles)

## Tokens, tipografia e partículas

- `appearance.h` já centraliza os temas escuro, claro e alto contraste. O escuro tem fundo `#141014`, painel elevado `#39232E` e acento `#C64A70`. A cor do acento pode ainda ser substituída nas Definições. Há componentes com paletas próprias e vetores com cores incorporadas que precisam de convergir para os mesmos papéis sem perder contraste.
- As medições da proposta dão **8,25:1** para Muted Rose sobre Velvet Surface, **6,15:1** para Soft White sobre Nigor Red e **6,30:1** para Red Glow sobre Obsidian. Soft White sobre Crimson dá **4,22:1**, e Nigor Red sobre Obsidian dá **2,76:1**. O primeiro par fica abaixo de 4,5:1 para texto pequeno, e o segundo abaixo de 3:1 para limites de controlos. São cores de realce que exigem uso contextual.
- `text.h` usa Xft com `sans` e fallback bitmap. Nesta máquina, Fontconfig resolve `sans` para Noto Sans Regular e declara suporte para português. As buscas por Inter, Manrope, IBM Plex Sans e Geist devolveram fallback Noto Sans. As buscas pelos dois monos propostos devolveram Noto Sans Mono. A comparação dessas famílias exigirá fontes instaladas ou amostras equivalentes. O sistema usa tamanho e negrito em chamadas diferentes, com hierarquia incompleta.
- O ecrã de bloqueio já usa um buffer estático e restaura apenas as zonas das partículas. Há 22 partículas com cadência de 66 ms, fora da zona de autenticação e desativadas em movimento reduzido. O ambiente de trabalho usa a rotina de wallpaper atual. A auditoria encontrou no bloqueio a implementação reutilizável para o Red Ember System, com medição de densidade e pausa em cada consumidor. [Tokens atuais](../../../src/ui/appearance.h) · [Xft](../../../src/ui/text.h) · [Partículas no bloqueio](../../../src/lock/lock.cpp)

## Linha de base de desempenho

Amostra de 10,011 s por `/proc`, na sessão física com os binários instalados e sem introduzir eventos de teste. CPU como fração de um núcleo. RSS inclui memória partilhada. O menu estava fechado nesta amostra.

| Processo | CPU | RSS |
|---|---:|---:|
| Xorg | 3,00 % | 131 484 kB |
| Picom | 0,30 % | 138 488 kB |
| Nigor Bar | 1,50 % | 25 584 kB |
| Nigor Wobbly | 0,00 % | 5 932 kB |
| Nigor Desktop | 0,00 % | 11 436 kB |

A instalação usa Xorg 21.1.26 e picom 13. A latência, os FPS e as partículas em execução ainda exigem ensaios controlados. O teste de aceitação do vidro deve medir, com o mesmo fundo e resolução, a mudança visível durante o arrastamento e após danos de janelas abaixo. Cada configuração deve deixar de renderizar quando o conteúdo estabiliza.

## Prioridade após esta auditoria

Aprovar o caminho do fundo dinâmico primeiro no menu, com amostra isolada e validação por XDamage. Preparar fontes e ícones como recursos auditáveis, usar o emblema oficial em todos os pontos de marca e reutilizar os papéis de cor existentes. Medir a transição inicial de cada efeito em Xephyr antes de o estender aos outros componentes.
