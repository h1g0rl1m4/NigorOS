# Alterações

Formato: versões por data; cada entrada diz o que foi **testado** e como.

## [Por lançar] — dezembro de 2026

### Red Velvet 2.0

- Novo estilo tradicional e Dock em cápsula, com espaçamento ajustável e escolha ao vivo.
- Indicador de execução ligado à geometria do ícone durante a ampliação.
- Paleta global Red Velvet, ícones vetoriais nativos e partículas reutilizadas no ambiente de trabalho e bloqueio.
- Fundo dinâmico do menu Iniciar, Definições, Ficheiros e Centro de Aplicações. A lente usa XComposite, XDamage e amostragem regional. O picom conserva a composição.

### Recuperado
- Correções da barra de 18/11 que se tinham perdido: a barra não se esconde com o
  menu aberto, o emblema alterna o menu, sem bateria em secretárias, seta da bandeja.
- Ferramenta de captura de ecrã (`nigor-capture`) e respetivos atalhos.

### Novo
- Menu Iniciar com máquina de estados e instância única (Super abre e fecha; Esc,
  clique fora e abrir uma aplicação fecham). Ensaios no Xephyr: 19/19.
- O WM reserva a altura real da barra (`_NIGOR_BAR_RECT`).
- Liquid Glass com refração real (`src/ui/liquid.h`) e materiais com nome.
- Barra em pílula flutuante; Activity Bar (MPRIS).
- Ecrã de bloqueio novo (PAM inalterado): vidro, mostrar palavra-passe, Caps Lock,
  rede e bateria, partículas.
- Tokens de movimento globais (normal, reduzido, desligado); animações de janelas no picom.
- Activity Bar: capa do álbum (PNG e JPEG `file://`, descodificada fora da barra) e botão
  anterior. Ensaio no Xephyr com um leitor MPRIS de teste: anterior, play/pausa e seguinte
  chegaram ao leitor. Capas `http(s)` (ex.: Spotify) ainda não se mostram.
- Index: `nigor-index` indexa toda a pasta pessoal em segundo plano (prioridade mínima;
  0,13 s para ~44 000 entradas aqui), com pastas excluídas em `[index] exclude=`; o menu
  lê o índice e ordena os ficheiros mais perto da pasta pessoal primeiro.
- Ficheiros (`nigor-files`): separadores, barra lateral, filtro ao escrever, ocultos,
  nova pasta, copiar/cortar/colar em segundo plano, Delete envia para o Lixo (`gio trash`).
  Depois, como no Windows: seleção múltipla (Ctrl/Shift+clique, Shift+setas, Ctrl+A), menu do
  clique direito sobre itens e sobre o vazio, mudar o nome no sítio (F2, escolhe o nome sem a
  extensão), extrair (aqui ou para uma pasta; zip, 7z, tar.*, iso pelo bsdtar, rar pelo unrar),
  comprimir para ZIP, novo documento de texto, copiar caminho, abrir no terminal e
  propriedades (Alt+Enter). Ensaiado no Xephyr com o rato: extrair, F2, comprimir dois itens,
  cortar/colar para uma pasta, propriedades e enviar dois itens para o Lixo.
- Centro de Aplicações (`nigor-appcenter`): pesquisa no Arch e no Flathub; instalar e
  remover do Arch pelo `pkexec` (a palavra-passe é a confirmação); Flatpak só do utilizador.
  Instalação real não ensaiada (só os argumentos, nos testes).
- Aplicações Windows (`nigor-exe`): cada `.exe`/`.msi` num prefixo Wine próprio
  (~690 MB cada); listar e remover para o Lixo. Ensaiado com o Bloco de Notas do Wine.
- Definições: página «Pesquisa e privacidade»; Aplicações abre o Centro de Aplicações e
  mostra as aplicações Windows.
- Arranque gráfico (Plymouth, tema NigorOS) com script de instalação e reversão.
- Liquid Glass refeito com a receita do botão «Liquid Glass» (React/Tailwind) de referência:
  o filtro SVG (feTurbulence 0.05 → desfoque σ 2 → feDisplacementMap 70 → desfoque σ 4)
  e a pilha de sombras interiores do rebordo, traduzidos para C++ em `src/ui/liquid.h`.
  Substitui o rebordo de Snell. Texto continua >= 4,5:1 (medido). Construir o vidro:
  28 ms no menu (460×640) e 11 ms na barra (1920×44).
- Barra de tarefas com o material «Dock» (receita do «GlassDock»): fundo desfocado 3 px,
  ondas largas (feTurbulence 0.001/0.005, seed 17) a deslocar até 200 px, véu branco a
  25 %, fios brancos no rebordo e sombra 0 6px 6px. Tom escuro só se o texto precisar.
- Barra «Spotlight», refeita a 3/12 a partir do **código original** do componente Liquid Glass
  Spotlight Navigation (Troy Lorents / AutomateFlows, MIT): gota com a curva
  cubic-bezier(.2,.8,.2,1) em 460 ms e o achatar 1,08×0,82 → 0,97×1,06 em 520 ms, vidro
  mais claro e saturado por baixo (×1,3, ×1,7), fio, anel e traço especular; luz com fonte de
  34×3 px no rebordo, cone de ±10°/±32° e brilho de 56 px, suavizada a 70 ms, que volta à gota
  a meia força quando o rato sai. Versão anterior (feita pela descrição): uma gota de vidro que refrata o fundo como uma lupa fica sob
  a janela ativa e desliza para a nova com uma mola (estica ao andar, passa um pouco e
  assenta em < 1,5 s); um feixe de luz suave segue o ponteiro. Valores da demonstração:
  refração 18, opacidade 0,66, luz no rebordo 1, feixe 1,0.
- Liquid Glass do menu Iniciar em toda a interface (`nigor_liquid::Panel`/`WindowGlass`):
  painéis e popups (bateria, bandeja, volume/brilho, avisos, Super+V, notificações, painel
  do relógio, CyberSafe, rede, Alt+Tab, áreas de trabalho, Super+P, organizar ecrãs, teclado
  no ecrã, widgets, menu do ambiente de trabalho) e as aplicações (Definições, Ficheiros,
  Centro de Aplicações, Centro de Segurança). Popups leem o ecrã antes de abrir; janelas
  que se movem leem o papel de parede e refazem o vidro 150 ms depois de pararem. Fora:
  molduras do WM, ecrã de login e o misturador de som (binário não reconstruído aqui).

### Corrigido
- Xorg a ~97 % de CPU em repouso: o picom passa a usar o backend `glx`
  (medido: Xorg ~4 %).
- A barra não se escondia com uma janela maximizada (o anel invisível do WM era
  tomado por um popup).
- Super+setas (snap) não funcionavam com a configuração do utilizador de 18/11.
- CyberSafe: «Proteção inativa» e «Estado não verificado» em vez de textos ambíguos.

## 1.0-pap-r16-ui-candidate — 3 de novembro de 2026
ISO experimental (barra «Flow», gestor de janelas reconstruído, rede e som).
Não validada como estável.
