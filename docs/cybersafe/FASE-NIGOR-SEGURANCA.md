# Fase Nigor da segurança — relatório para o autor do CyberSafe

Data: 2026-11-16 · Repositório: `~/nigor-redesign` (commits `ac9cc8a`, `b95df2d` e seguinte)
Âmbito: só o lado NigorOS. Não foi feito scanner, quarentena, motor nem atualizador.
A proteção preventiva não foi ativada e não houve regras privilegiadas do kernel.

## 1. Notificações nativas — `nigor-notify` (novo)

Servidor `org.freedesktop.Notifications` em C++/Xlib + sd-bus, para **todo** o NigorOS
(libnotify, `notify-send`, GLib, Electron).

- Avisos no estilo Nigor no canto inferior direito, por cima da barra (usa `_NET_WORKAREA`).
- Pilha até 4; os seguintes esperam e o tempo só conta quando aparecem.
- Críticos não expiram; normais 6 s, ou o tempo pedido pela app.
- Clicar devolve a ação `default` (`ActionInvoked`) e fecha; ✕ só fecha (`NotificationClosed` 2).
- Repetições iguais em 5 s fundem-se (o mesmo alerta por dois caminhos não aparece a dobrar).
- Marcação simples (`<b>`, `&amp;`…) é limpa; anuncia `body`, `actions`, `persistence`.
- Se já houver outro servidor no bus, sai sem o substituir. ~14 MB, 0 % CPU em repouso.
- Arranca no `nigor-session-start` antes das aplicações.

**Ligação aos eventos do CyberSafe** (`security_common.h`): os alertas novos do contrato
(`threat.detected`, `quarantine.failed`, `quarantine.added`, `process.blocked`) passam a
notificação; clicar abre o Centro de Segurança. Os textos vão como argumentos e nunca são
interpretados pela shell (testado com `$(...)` no corpo). Os alertas antigos não se repetem.
Com a janela da app CyberSafe aberta, é ela que avisa e o NigorOS não repete.

## 2. Barra e Centro de Segurança

- Barra: novo estado **«desligado»**, um anel apagado quando o serviço não corre (app
  fechada). Distingue-se do ponto vermelho, que fica para problemas reais. Nunca mostra
  «protegido» nesse caso.
- Barra e Centro: notificações em vez do aviso curto `nigor-toast`.
- Centro: o conteúdo tem scroll com a roda do rato, e as Definições já não ficam cortadas.
- Painel e Centro: o texto de «serviço sem resposta» aponta para o novo controlo nas Definições.

## 3. Serviço `cybersafe-linux.service` com autorização explícita

Centro › Definições › **Proteção em segundo plano**:

- Mostra o estado: arranca ou não ao iniciar sessão, se corre agora, e se o serviço
  está a correr dentro da app aberta.
- «Ligar ao iniciar sessão…» pede confirmação e faz `systemctl --user enable --now`.
  Também há «Desligar ao iniciar sessão» e «Iniciar agora» (só até ao fim da sessão).
- Diz claramente que só protege **depois do login**.

Comportamento verificado com o pacote real (os testes temporários foram repostos):

- Unidade a arrancar com a app aberta: o serviço novo vê o socket ocupado e sai com 0
  («Outra instância já ativa no pipe»). Não há conflito.
- Unidade sozinha (app fechada): liga a proteção conforme a última escolha
  (`protection-intent`). Os 4 motores ficam ativos depois de alguns segundos, com ~280 MB.

## 4. Polkit

- Faltava o `polkit-gnome`: o `pkexec` dos botões da app falhava sem mostrar o pedido de
  palavra-passe. Agora está instalado e o `nigor-session-start` arranca-o.
- `pkcheck`: a sessão (startx, logind `Type=tty`, `Active=yes`) é reconhecida, e o
  `pkexec` exige palavra-passe de administrador (`auth_admin`, utilizador em `wheel`).
- Apps Nigor que pedem autorização: o Centro (atualizar o CyberSafe, via xterm + pkexec) e
  a firewall (pkexec direto). O instalador da ISO usa `sudo` no terminal, como deve.
- **Falta testar com uma pessoa:** o pedido de palavra-passe real por cima das janelas
  Nigor. Um bom teste é o botão da firewall.

## 5. Firewall nftables — `nigor-firewall` (novo), desligada por omissão

- `estado` (JSON, sem privilégios) e `perfil` (mostra as regras): só leem.
- `ativar` e `desativar` exigem root (pkexec), e no Centro só depois de clicar e confirmar.
- `ativar` valida o perfil com `nft -c` antes de tocar em `/etc/nftables.conf` e guarda o
  ficheiro anterior em `.pre-nigor`.
- Perfil de secretária: entradas não pedidas bloqueadas, saídas livres, encaminhamento
  bloqueado. ICMP e DHCPv6 passam. O SSH só fica aberto se o `sshd` estiver ativado.
- Testado em **namespaces de rede isolados** (sem root, sem tocar na rede real):
  entrada bloqueada (sem firewall entrava, prova de controlo), saída, resposta, ping e
  tráfego local a funcionar.

## 6. Desempenho

Ver `DESEMPENHO-REFERENCIA.md` e `tools/medir-desempenho.sh`.

- Nigor ~94 MB e CyberSafe ~410 MB.
- A janela Electron gasta **~19 % de CPU parada em segundo plano**.
- `clamscan`: 7,9 s e 977 MB por ficheiro.
- Arranque: o ambiente gráfico fica pronto em 2,2 s de espaço de utilizador.
- 0 falhas.

## 7. Distribuição opcional

Ver `DISTRIBUICAO.md`. A ISO não traz o CyberSafe nem os motores. Sem o pacote:

- a barra não mostra o ícone;
- o menu esconde «CyberSafe» e «Centro de Segurança» (e qualquer fixado não instalado);
- as Definições não mostram a página «Segurança».

Há instruções de instalação e de remoção.

## Ficheiros

| Ficheiro | O quê |
|---|---|
| `src/notify/notify.cpp` | **novo** — servidor de notificações (14 testes) |
| `src/security/security_common.h` | alertas → notificação, estado «desligado», unidade systemd |
| `src/security/security_center.cpp` | Definições: serviço e firewall com confirmação; scroll; notificações |
| `src/security/security_panel.cpp` | texto do estado desligado; +6 testes do modelo |
| `src/bar/taskbar.cpp` | anel «desligado»; alertas → notificação |
| `src/menu/menu.cpp`, `src/settings/settings.cpp` | CyberSafe opcional |
| `bin/nigor-firewall` | **novo** — perfil e controlo nftables |
| `bin/nigor-session-start` | arranca o `nigor-notify` |
| `tools/medir-desempenho.sh` | **novo** — referência RAM/CPU/arranque/estabilidade |
| `tools/instalar-fase-seguranca.sh`, `tools/reverter-fase-seguranca.sh` | instalação com cópias `.pre-seguranca` |
| `Makefile`, `tools/instalar.sh`, `docs/historico/ISO-NOTAS-2026-11-13.md` | alvos e notas |
| `docs/cybersafe/*.md` | este relatório, desempenho, distribuição |

## Testes

- `make OUT=build check`: todos os self-tests passam:
  - wm, switcher e barra (46);
  - wobbly e definições;
  - painel (25) e Centro (12);
  - menu (17), tray e display;
  - osd (9), notify (14) e theme-sync (12).
- `nigor-notify` no Xephyr com bus D-Bus privado:
  - servidor e capacidades;
  - pilha com repetição fundida e limite de 4;
  - ação por clique e ✕ sem ação;
  - expiração e recusa de um segundo servidor.
- Comando de alerta: clicar abre o Centro (falso Centro de teste) e não há injeção pela shell.
- Centro no Xephyr:
  - Definições com o estado real da unidade;
  - confirmação e cancelamento do serviço e da firewall;
  - scroll até ao fim.
- Firewall em namespaces de rede: 4 casos e um teste de controlo.
- Unidade systemd real: instância única e serviço sozinho (repostos no fim).

## O que precisamos do vosso lado

1. **Que eventos é que a janela Electron notifica?** Hoje, com ela aberta, o NigorOS cala-se
   para não duplicar. Melhor seria uma opção para o anfitrião ficar com as notificações
   (`--no-native-notifications` ou uma definição), ou uma regra documentada.
2. **Alertas com mais contexto no contrato.** Hoje só vêm `type`, `severity` e `timestamp`.
   Nome do ficheiro, ação tomada (isolado ou não) e `scanId` permitiriam escrever
   «eicar.com isolado» em vez de um texto genérico.
3. **Eventos em tempo real** (socket ou D-Bus). A barra consulta a cada 60 s, por isso um
   aviso pode chegar até 1 min depois da deteção.
4. **Voltar a detetar os motores sem reiniciar o serviço** (por exemplo, no «Atualizar»).
5. **Pastas vigiadas configuráveis.** O NigorOS acrescentaria `~/.local/bin`,
   `~/.config/autostart` e `/run/media`.
6. **CPU da janela em segundo plano** (~19 %): parar animações e redesenhos com a janela
   escondida ou minimizada.
7. **Primeiro uso do serviço sem a app.** `run-service.mjs` sai com 78 se a app nunca foi
   aberta (falta a credencial). Isto deve ficar documentado; o NigorOS pode avisar no Centro.
8. **Firewall:** o `firewall.mjs` tenta ler o nftables e recebe `permission-denied`. Pode
   ler `nigor-firewall estado` (JSON v1, sem privilégios) quando existir.
9. **Repositório pacman assinado**, para a ISO poder oferecer o CyberSafe como opção do
   instalador.

## O que ficou por verificar

- Pedido de palavra-passe real do polkit numa sessão Nigor (precisa de uma pessoa).
- Os componentes novos numa sessão real: falta instalar com
  `sudo tools/instalar-fase-seguranca.sh` e voltar a iniciar sessão.
- A ligação de alertas com a app fechada e um alerta real: depende da proteção em
  segundo plano estar ligada pelo utilizador.
