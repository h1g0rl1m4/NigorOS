# Red Velvet 2.0 — Implementação e validação

3 de dezembro de 2026. A [auditoria inicial](FASE-0-AUDITORIA.md) identifica a origem da captura desatualizada e documenta a linha de base. A [direção visual](FASE-1-DIRECAO.md) reúne as referências e as escolhas de desenho.

## Identidade, partículas e ícones

- Os tokens de `appearance.h` usam a paleta Obsidian, Velvet e Red Glow. O Xft usa Noto Sans com alternativa do sistema. O bloqueio usa Noto Sans Mono para o relógio. O motor de autenticação PAM permanece o existente.
- A Dock e o bloqueio usam o PNG aprovado do emblema. O N desenhado no código foi removido. Quando o ficheiro falha, o botão Iniciar mantém uma etiqueta ou glifo funcional. A representação da conta usa uma silhueta neutra. Esta fase preservou o original opaco e o derivado transparente existente.
- O Red Ember System partilha um campo nativo entre o ambiente de trabalho e o bloqueio. Atualiza só as regiões dos pontos, limita a densidade e deixa livre a zona dos ícones e do texto. Desativa em movimento reduzido e no perfil Desempenho. É configurável nas Definições. [Ambiente de trabalho](validacao/red-ember-desktop.png) · [Bloqueio](validacao/red-ember-bloqueio.png)
- Há nove novos SVGs para Bloco de Notas, Ficheiros, pasta, documento, Lixeira, Calculadora, Monitor, Definições e Centro de Aplicações. Há versões óticas para 16 e 20 px. Foram validados 72 PNGs a 16, 20, 24, 32, 48, 64, 128 e 256 px. A calculadora existente recebe apenas um novo ícone. [Comparação dos recursos atuais](auditoria/recursos-atuais.png) · [Novos ícones lado a lado](auditoria/recursos-red-velvet.png)
- O símbolo da bateria distingue carga normal, fraca, crítica, cheia e carregamento, com brilho breve durante o carregamento. Quando a bateria está ausente, o símbolo fica oculto. Os estados foram exercitados com uma árvore sysfs de ensaio.

## Vidro e barra

A amostra usa os pixmaps XComposite das janelas que estão abaixo do painel. XDamage e as alterações de geometria invalidam o fundo. A leitura é regional, a meia resolução, com uma cadência máxima de uma amostra a cada 42 ms. A lente mantém o bisel com refração e dispersão, desfoque e contraste adaptativo. O picom conserva a apresentação. As Definições suportam os materiais Liquid Clear, Regular e Thick e preferências por componente para o menu, as Definições, os Ficheiros e o Centro de Aplicações.

A barra tem dois estilos. A cápsula concentra a luz no rebordo. A tradicional ocupa a borda inteira e usa um vidro escuro e mais opaco. A ampliação e o indicador de execução usam a mesma geometria. Os testes confirmaram a alternância na mesma janela, a persistência após reiniciar a barra, o lançamento, a minimização e o restauro. Os ensaios de arrastar e largar cobriram fixação a partir do menu e aceitação ou rejeição de um ficheiro por MIME. [Cápsula](validacao/dock-capsula.png) · [Barra tradicional](validacao/barra-tradicional.png)

## Ensaio do vidro durante o movimento

| Ensaio em Xephyr | Resultado |
|---|---:|
| Antes, mudança de cor na janela atrás do menu | 0 de 167 320 píxeis interiores alterados |
| Depois, mesma mudança com o menu parado | 151 674 de 167 320 píxeis interiores alterados |
| Depois, duas posições com o botão ainda premido e picom/XRender | 87 917 de 167 320 píxeis interiores alterados |
| Definições paradas, com alteração da janela por trás | 419 264 píxeis interiores alterados |
| Ficheiros parado, com alteração da janela por trás | 512 402 píxeis interiores alterados |
| Centro de Aplicações parado, com alteração da janela por trás | 474 262 píxeis interiores alterados |
| Picom/GLX, amostra direta do pixmap Composite do menu durante o arrastamento | 130 906 píxeis alterados |
| Red Ember no ambiente de trabalho, duas amostras afastadas 1 s | 772 píxeis alterados com movimento normal, 0 com movimento reduzido |
| Red Ember no bloqueio isolado, duas amostras afastadas 0,8 s | 789 píxeis alterados |

No ensaio XRender, as posições durante o arrasto foram `(80, 99)` e `(200, 104)`. O botão esquerdo estava premido em ambas. [Primeira posição](validacao/vidro-arrasto-a.png) · [Segunda posição](validacao/vidro-arrasto-b.png)

O Ficheiros e o Centro de Aplicações filtram os eventos de geometria pela sua própria janela. A subscrição às alterações na raiz também entrega eventos de outras janelas, que na primeira integração podiam alterar as dimensões internas da aplicação e impedir a pintura do vidro.

Em GLX, a captura da raiz ficou desatualizada até para a janela de teste fora do menu. A leitura direta dos pixmaps Composite confirmou que a origem e o menu foram atualizados. A apresentação final em GLX no ecrã físico continua por verificar. Sem compositor, a barra foi validada nas quatro bordas com superfície opaca.

## Desempenho

Medição de `/proc` em Xephyr 1280 × 800, com picom/XRender. O fundo animado foi gerado por uma janela X11 de ensaio. A CPU indicada é a de um núcleo.

| Menu | Duração | CPU | RSS |
|---|---:|---:|---:|
| Parado | 6,00 s | 0,00 % | 16 384 kB |
| Com fundo animado | 7,92 s | 6,32 % | 16 384 kB |

Em duas amostras de 10 s, o processo do ambiente de trabalho usou 0,10 % de CPU e 13 348 kB de RSS com o Red Ember ativo. Com movimento reduzido, registou 0,00 % de CPU à resolução da medição e 13 396 kB de RSS. A comparação de imagens nesse ensaio detetou 641 píxeis animados com o efeito ativo e zero com movimento reduzido. Estes valores medem o processo do ambiente de trabalho. A latência de apresentação e os FPS no ecrã físico continuam por medir.

A bateria de build passou 25 conjuntos de autotestes, todos com zero falhas.

## Aplicação local na primeira fase

Os ícones e os atalhos de Ficheiros e Centro de Aplicações foram instalados na conta. A instalação de binários e da configuração em `/nigor` está bloqueada por `NoNewPrivs=1` no executor. O procedimento com cópias anteriores está no [guia de instalação](../../../INSTALL.md).

Faltam a validação da instalação gráfica física, a verificação de dois monitores físicos, a extensão do vidro dinâmico aos restantes painéis, a revisão dos ícones secundários e a validação do ecrã de arranque. A leitura das janelas abaixo do painel ainda não reproduz todos os efeitos pós-composição do picom, como sombras externas ou a opacidade adicional de uma regra do compositor.

## Validação posterior na sessão física

- Os binários atualizados foram instalados em `/nigor` com cópias anteriores. No ecrã eDP de 1920 × 1080 e picom/GLX verificou-se a alternância entre Dock e barra tradicional na mesma janela. O ensaio repôs a preferência de origem.
- A alteração de cor numa janela de teste por trás da Dock mudou 5 581 píxeis no pixmap Composite da barra e 5 349 numa região de 150 × 45 do ecrã físico. O novo motor ignora danos quando a região da janela de fundo fica completamente fora do painel.
- Numa amostra de 10 s da sessão física em uso, com GLX, a barra registou 3,60 % de um núcleo e 26 676 kB de RSS. O Xorg registou 4,70 % e o picom 0,60 % de um núcleo. A amostra inclui a restante atividade da sessão. Os FPS e a latência de apresentação continuam por medir.
- No Xephyr, a amostra dos pixmaps Composite confirmou a atualização no som e na rede, na visão geral, nas notificações e no centro de controlo, na bandeja e no histórico da área de transferência, nas baterias, no indicador de brilho, nos avisos breves e nos dois painéis de segurança. Alt+Tab abriu o alternador e mudou o foco ao largar Alt.
- Super+E abriu o Ficheiros na sessão física. A extração do RAR de teste do libarchive passou pelo menu de contexto e o conteúdo foi conferido byte a byte. [Arquivo de teste do libarchive](https://github.com/libarchive/libarchive/blob/master/libarchive/test/test_read_format_rar.rar.uu)
- Terminal, Navegador do NigorOS e Centro de Segurança receberam ícones próprios, com 24 exportações e versões óticas para 16 e 20 px. [Comparação dos ícones](validacao/icones-adicionais.png)
- O sistema confirmou o arranque e fecho do serviço Plymouth neste boot. A apresentação da animação continua por observar. O ensaio interativo do PAM terminou por limite de espera. A saída HDMI estava desligada. As decorações de janela e o greeter LightDM continuam fora do caminho de amostragem contínua. A substituição da bandeja, do servidor de notificações e do histórico em memória fica para a próxima sessão gráfica.
