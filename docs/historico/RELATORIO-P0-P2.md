# NigorOS — funcionalidades «como o Windows» (P0 a P2)

Data: 2026-11-16 · Repositório `~/nigor-redesign` · tudo instalado em `/nigor`, com cópias e
scripts para reverter. Todos os self-tests passam (`make OUT=build check`: 17 conjuntos, 0 falhas).

## Resumo

| Fase | Funcionalidade | Atalho / onde | Estado |
|---|---|---|---|
| P0 | Snap de janelas | Super+setas, arrastar às bordas/cantos | instalado · ativo no próximo login |
| P0 | Painel do relógio (controlos, notificações, calendário) | clicar no relógio da barra | instalado · ativo |
| P0 | Ecrã de bloqueio | Super+L, menu › Energia | instalado · ativo |
| P0 | Menu Energia (Bloquear, Suspender, Reiniciar, Desligar) | menu Iniciar | instalado · ativo |
| P0 | Perfil do utilizador no menu | rodapé do menu | já existia |
| P1 | Pesquisa global (aplicações, definições, ficheiros) | menu Iniciar | instalado · ativo |
| P1 | Histórico da área de transferência | Super+V | instalado · ativo |
| P1 | Gestor de tarefas | Ctrl+Shift+Esc → CyberSafe | usa o do CyberSafe (sem duplicar) |
| P1 | Definições: Som, Rede e Wi-Fi, Bluetooth, Contas, Aplicações, Atualizações | Definições | instalado · ativo |
| P1 | «Abrir com» (programas por omissão) | Definições › Aplicações | instalado · ativo |
| P1 | Gestor de aplicações (terminal) | Definições › Aplicações | instalado · ativo |
| P2 | Alto contraste e letra até 20 px | Definições › Acessibilidade | instalado · barra/janelas no próximo login |
| P2 | Teclado no ecrã | Ctrl+Super+O | instalado · ativo |
| P2 | Widgets do ambiente de trabalho | canto superior direito | instalado · ativo |

Atalho que mudou: **trocar de área de trabalho passou a Ctrl+Super+←/→** (como no Windows);
Super+←/→ ficou para o Snap.

## P0 — essencial

**Snap de janelas** (`nigor-wm`)
- Super+← / Super+→: metade do ecrã; a seta contrária devolve o tamanho livre.
- Super+↑ numa metade: quarto de cima; Super+↓: quarto de baixo. Super+↑ numa janela livre maximiza;
  Super+↓ restaura e, a seguir, minimiza.
- Arrastar a janela até à borda esquerda/direita: metade; aos cantos: quarto; ao topo: maximizar.
  Puxá-la de lá devolve o tamanho original, debaixo do rato.
- Funciona em cada ecrã (incluindo o HDMI) e respeita a barra.

**Painel do relógio** (`nigor-notify --painel`)
- Mosaicos: Wi-Fi (liga/desliga), Silenciar (não incomodar), Definições.
- Barras de volume e de brilho (clicar define o valor).
- Histórico das notificações (até 50, «Limpar»); com Silenciar, os avisos vão só para o histórico,
  exceto os críticos.
- Calendário do mês com o dia de hoje marcado e setas para mudar de mês.
- Fecha ao clicar fora ou com Esc.

**Ecrã de bloqueio** (`nigor-lock`)
- Hora grande, data, nome do utilizador e campo da palavra-passe (verificada por PAM, serviço
  `nigor-lock`).
- Só diz que bloqueou depois de agarrar teclado e rato; se não conseguir, recusa (e não suspende).
- Cobre todos os ecrãs; a palavra-passe é apagada da memória logo após a verificação.
- Enquanto está bloqueado, nenhuma notificação aparece por cima.

**Menu Iniciar › Energia** (`nigor-menu`)
- Um só botão abre: Bloquear, Suspender (bloqueia e suspende), Reiniciar e Desligar (estes dois pedem
  confirmação).

## P1 — experiência completa

**Pesquisa global** (`nigor-menu`)
- O mesmo campo encontra aplicações, páginas das Definições (por palavras do dia a dia: «volume»,
  «senha», «hdmi», «wifi»…) e ficheiros/pastas pessoais (até 8, a partir de 2 letras).
- Ordem: aplicações, depois definições, depois ficheiros. A pasta pessoal só é lida quando se começa a
  escrever; os nomes de ficheiros nunca passam pela shell.

**Histórico da área de transferência** (`nigor-clip`, Super+V)
- Guarda até 25 textos copiados, só em memória (nada vai para disco).
- Ignora o que os gestores de palavras-passe marcam como segredo.
- Escolher uma entrada (rato ou setas + Enter) põe-na pronta a colar com Ctrl+V.

**Gestor de tarefas**: o CyberSafe já o tem; Ctrl+Shift+Esc abre o CyberSafe (não foi duplicado).

**Definições** (`nigor-settings`, 13 páginas)
- Som: saída, volume, microfone, misturador.
- Rede e Wi-Fi: ligação atual, estado do Wi-Fi, painel de redes.
- Bluetooth: estado e gestor de dispositivos (blueman).
- Contas: nome, utilizador, se é administrador; mudar palavra-passe e nome.
- Aplicações: contagem de pacotes e flatpaks, gestor de aplicações (`nigor-apps`: procurar, instalar,
  remover, atualizar) e «Abrir com» para navegador, pastas, imagens, PDF, texto, vídeo e música
  (aplica-se logo, via xdg-mime).
- Atualizações: quantas há, data da última, botão «Atualizar agora».
- `nigor-settings --pagina NOME` abre direto numa página (usado pela pesquisa).

## P2 — acessibilidade e identidade

**Acessibilidade** (página nova nas Definições)
- Tema «contraste»: preto e branco puros com a fita em rosa vivo, em todos os componentes recompilados.
- Tamanho da letra até 20 px (antes 16) em todos os componentes recompilados.
- Teclado no ecrã (`nigor-teclado`, Ctrl+Super+O): layout português, Maiúsc./Ctrl/Alt de um toque,
  escreve na janela ativa sem lhe tirar o foco.

**Widgets** (`nigor-widgets`)
- Cartão no canto superior direito: hora, data, CPU, memória, disco livre e bateria.
- Fica por cima do fundo e por baixo das janelas; liga/desliga em Definições › Área de trabalho.

## Também feito nesta fase de trabalho

- Notificações nativas (`nigor-notify`, org.freedesktop.Notifications) e alertas do CyberSafe.
- Firewall nftables com consentimento (`nigor-firewall`, desligada por omissão).
- Indicador de volume e brilho nas teclas (`nigor-osd`).
- Logótipo próprio do Centro de Segurança.

## Testes feitos

- Self-tests automáticos de todos os componentes (lógica do Snap, calendário, histórico, pesquisa,
  aspas da shell, edição da palavra-passe, layout do teclado, leitura de CPU…).
- Ecrã de teste (Xephyr): Snap por teclado e por arrasto, painel com «Silenciar», bloqueio, menu
  Energia, pesquisa «doc», Super+V de ponta a ponta (incluindo o segredo ignorado), Definições,
  alto contraste, teclado a escrever num terminal, widgets por baixo de uma janela.
- Testes com ferramentas falsas (`nmcli`, `pactl`) para não mexer na rede/som reais.

## Por verificar na sessão real

- Snap (depois de reiniciar a sessão).
- Desbloquear com a palavra-passe verdadeira (não foram testadas palavras-passe erradas, por causa do
  bloqueio temporário de conta do pam_faillock).
- Mosaico do Wi-Fi do painel; botões das Definições que abrem terminais; «Abrir com».
- «ç» e acentos no teclado no ecrã com o layout português.
- Alto contraste na barra e nas janelas (depois de reiniciar a sessão).

## Ficou de fora (de propósito)

- Explorador de ficheiros próprio (o PCManFM já cobre o essencial).
- Loja de aplicações gráfica (há o gestor no terminal).
- Meteorologia nos widgets (enviaria a localização a um serviço externo).
- Alto contraste nos painéis antigos sem código recompilável (som, rede, atalhos).

## Reverter

| Fase | Comando |
|---|---|
| P0 | `sudo tools/reverter-fase-windows.sh` (cópias `.pre-windows`) |
| P1 | `sudo tools/reverter-fase-p1.sh` (cópias `.pre-p1`) |
| P2 | `sudo tools/reverter-fase-p2.sh` (cópias `.pre-p2`) |
