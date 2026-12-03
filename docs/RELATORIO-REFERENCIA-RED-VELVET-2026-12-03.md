# NigorOS real contra as referências Red Velvet — 3 de dezembro de 2026

As referências são as oito imagens de `capturas/conceito-red-velvet` (fontes em `docs/conceito-red-velvet`).
Cada componente foi comparado no Xephyr a 1920×1080, com o mesmo fundo das referências
(`docs/conceito-red-velvet/00-fundo.html`) e o ensaio `tools/ensaio-referencia.sh`. As comparações
«antes» e «depois» estão em `capturas/comparacao-referencia`.

Os testes deste relatório foram **simulados no Xephyr**, salvo onde se diz «sessão real».

## Correções críticas

### Barra de tarefas que desaparecia
- **Causa:** `src/ui/dynamic_glass.h` chamava `XDamageSubtract` sobre o Damage de uma janela já destruída. O servidor apaga esse Damage sozinho. O `BadDamage` resultante passava ao tratador de erros por omissão do Xlib, que terminava a barra, e a sessão não a voltava a arrancar. O registo `/tmp/nigor-bar.log` mostrava exatamente esse erro.
- **Correção:**
  - os Damage passam a ser pedidos em retângulos em bruto, sem `XDamageSubtract`;
  - o Damage de uma janela destruída é esquecido no `DestroyNotify`;
  - o tratador de erros da barra regista o erro e continua.
- **Componentes beneficiados:** a correção está no ficheiro partilhado, por isso vale para dez componentes (barra, menu, Definições, Ficheiros e outros).
- **Teste:** `tools/ensaio-barra-damage.sh` cria janelas por baixo das cápsulas e destrói-as com eventos ainda em voo. Antes da correção a barra caiu 3 vezes em 3; depois ficou viva em todas as repetições.
- **Sessão real:** a barra corrigida está a correr a partir de `~/.cache/nigor/nigor-bar-corrigida`.

### Capturas, notificações e área de transferência
- **Causas:**
  - a cópia dependia do `xclip`, que não está instalado, e só era feita com `NIGOR_CAPTURE_COPY`;
  - a notificação não tinha a ação «default», e o servidor ignorava o clique no corpo de qualquer notificação com botões;
  - o servidor nunca mostrava imagens;
  - duas capturas no mesmo segundo escreviam por cima uma da outra.
- **Correção:**
  - um processo próprio do `nigor-capture` fica dono de `CLIPBOARD` e serve `TARGETS`, `TIMESTAMP` e `image/png`, com INCR para imagens grandes, até outra aplicação copiar;
  - a notificação mostra a miniatura e tem as ações «Abrir» e «Copiar»;
  - clicar abre a captura certa com a aplicação associada (`xdg-open`);
  - os nomes dos ficheiros nunca se sobrepõem.
- **Teste:** `tools/ensaio-captura.sh`, com um D-Bus próprio, passa sem falhas:
  - três capturas seguidas dão três PNG válidos e distintos;
  - um cliente GTK cola `image/png` igual ao ficheiro, byte a byte, com 3,2 MB por INCR;
  - «Copiar» devolve a imagem certa;
  - clicar na segunda notificação abre a segunda captura.

## Interfaces aproximadas das referências

| Referência | Implementado | Diferenças que ficam e porquê |
|---|---|---|
| 3 Dock | separadores, lixeira fixada, emblema maior, pontos com halo, estado mais baixo e alinhado pela base, hora a negrito e data, escudo e bateria Red Velvet, padrões 90/52/compacto | a gota de vidro sob a aplicação ativa (o efeito Spotlight pedido antes) mantém-se |
| 4 Barra tradicional | alinhada ao início por omissão, caixa «Pesquisar» que abre o menu | ícones maiores; sem sino de notificações |
| 2 Menu Iniciar | ao centro (840×800), pesquisa em pílula, categorias reais, 12 fixadas 6×2, recentes reais, rodapé com avatar e três botões, letra 15/13 | a categoria «Mais» dos recentes não existe |
| 5 Definições | 1520×820 ao centro, menu lateral com o utilizador, bloco do tema com pré-visualização, cartões em duas colunas com segmentos, amostras, passos e interruptores | barra de título do gestor de janelas mais baixa; o mesmo ícone em todas as linhas |
| 6 Ficheiros | 1620×920 ao centro, grelha por omissão, pré-visualização com propriedades, secção «Locais» e espaço livre | sem miniaturas de PNG maiores do que 1024 px (limite do descodificador partilhado) |
| 7 Centro de controlo | dois painéis flutuantes, notificações agrupadas, calendário, Wi-Fi, Bluetooth, Não incomodar, Avião, Ecrã, Acessível, Bloquear, volume, brilho, bateria real | sem modo de energia (não há `powerprofilesctl`); vidro mais escuro |
| 8 Bloqueio | relógio fino a 18 % do ecrã, avatar com a inicial, campo em pílula com botão, estado em baixo à esquerda, fundo menos escurecido | sem botões de energia nem multimédia no bloqueio |
| 1 Área de trabalho | papel de parede, Dock e estado como na referência | os ícones e os widgets são conteúdo do utilizador e do `nigor-widgets` |

## Ficheiros alterados
- **Código:** `src/ui/dynamic_glass.h`, `src/ui/icon_image.h`, `src/bar/taskbar.cpp`, `src/bar/dock.h`, `src/capture/capture.cpp`, `src/notify/notify.cpp`, `src/menu/menu.cpp`, `src/settings/settings.cpp`, `src/files/files.cpp`, `src/lock/lock.cpp`.
- **Configuração e atalhos:** `share/applications/nigor-trash.desktop`, `etc/nigor/settings.conf`, `etc/nigor/picom.conf`.
- **Ferramentas:** `tools/ensaio-referencia.sh`, `tools/ensaio-captura.sh`, `tools/ensaio-barra-damage.sh`, `tools/tormenta-damage.c`, `tools/instalar-correcoes-barra-captura.sh`.

## Testes
- `make OUT=build check`: 25 conjuntos, 0 falhas.
- Ensaios no Xephyr: os descritos acima.

## Pendente
- **Instalação em `/nigor/bin`:** o `sudo` deste login pede a palavra-passe. Corre `sudo tools/instalar-correcoes-barra-captura.sh` num terminal. O script instala os programas, o `settings.conf` do sistema e o atalho da lixeira, todos com cópia `.anterior`, e reinicia a barra e as notificações.
- **Verificação na sessão real depois de instalar:** capturas com Print, colagem numa aplicação e o aspeto em GLX.
