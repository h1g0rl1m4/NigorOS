# Integração CyberSafe Linux 0.2.4-2 no NigorOS — relatório técnico

Data: 2026-11-14 · Máquina: NigorOS 1.0 (Arch, kernel 7.3.4, x86_64, sessão X11) ·
Pacote: `cybersafe-assistant-linux-lite 0.2.4-2` (release `linux-v0.2.4-arch-preview.2`,
commit `ea0acba05efac2ff8aaf02bdc52666561a6cbfc1`).

Capturas: `capturas/cybersafe-0.2.4-2/`. Ensaios gráficos num X aninhado (Xephyr :2)
com o serviço CyberSafe **real**; a sessão viva não foi tocada.

## A. Funcionalidades concluídas

| | Onde | O quê |
|---|---|---|
| Pacote 0.2.4-2 | sistema | Descarregado só da release oficial; SHA-256 `054879a6…dc1f` confere com o pedido, com `SHA256SUMS.txt` e com o `digest` da API GitHub; metadados verificados (x86_64, sem script de instalação, sem conflitos). Instalado com `sudo pacman -U` (autorização normal). Perfil copiado antes para `~/.local/share/nigor-backups/` (700/600). |
| Adaptador oficial | `third_party/cybersafe/` | Cópia sem alterações de `/usr/share/cybersafe-assistant-linux-lite/nigor-integration/` (idêntica ao tarball da release). `test_adapter`: **OK (0 falhas)**. |
| Barra | `src/bar/taskbar.cpp` | Botão CyberSafe **com estado**: `cybersafe::AsyncPoller` a 60 s numa thread, só na barra principal; ponto vermelho (sem resposta/crítico), âmbar (proteção incompleta), sem ponto antes da 1.ª leitura ou com proteção completa. A thread só levanta uma bandeira; a barra nunca espera. |
| Painel rápido | `src/security/security_panel.cpp` (`nigor-security`) | Reescrito sobre `AsyncPoller` + `latest()` (10 s com o painel aberto), `engineText()`, `scanText()`, `Client::openApp()`, `refreshNow()`. Mostra estado geral, serviço, monitorização, 4 motores, última análise, alertas (com âmbito), CPU/RAM, atualizações (cache de 6 h). Botões: Abrir o Centro de Segurança, Atualizar, Abrir CyberSafe. |
| Regras partilhadas | `src/security/security_common.h` | Texto PT-PT e regras Nigor: «Proteção completa» só com `fullyProtected()`; motor desconhecido nunca é ativo; inconclusivo/falhas/ameaças nunca são limpos. |
| Centro de Segurança | `src/security/security_center.cpp` (`nigor-security-center`) | Adaptado da referência, com as 6 secções. Tema = tokens de `appearance.h` (`nigorTheme()`), segue mudança de tema em direto; texto Nigor (Xft com recuo bitmap); duplo buffer; uma só instância (2.º arranque traz a janela à frente); Scanner com Ficheiro…/Pasta… (zenity), validação do caminho e confirmação explícita; Atualizações com verificar/descarregar/instalar; `NotificationSink` ligado ao `nigor-toast`; ao fechar não deixa processos. |
| Menu | `src/menu/menu.cpp` (`nigor-menu`) | O fonte passa a reproduzir o binário (faltava a entrada «CyberSafe Assistant») e ganha «Centro de Segurança»; ícone de escudo novo (`ember::icon` 8). |
| Definições | `src/settings/settings.cpp` | Página «Segurança» com «Centro de Segurança → Abrir». |
| Instalação | `tools/instalar-cybersafe.sh`, `tools/reverter-cybersafe.sh` | Instala barra, painel, Centro, Definições, menu e a entrada `.desktop` (ícone da janela na barra); guarda `.pre-cybersafe`. |

Não foi criado nenhum daemon, nenhum serviço persistente, nenhuma chave, nenhuma regra YARA.
O serviço `cybersafe-linux.service` foi **arrancado só para os ensaios e parado no fim** (continua `disabled`).

## B. Ficheiros modificados (repositório `~/nigor-redesign`)

- `third_party/cybersafe/**` — adaptador, referência, testes e docs do CyberSafe (cópia).
- `src/security/security_common.h` — novo: regras/texto partilhados, cache das atualizações, lançamento destacado.
- `src/security/security_panel.cpp` — painel sobre o adaptador oficial (antes: processo filho + JSON próprio).
- `src/security/security_center.cpp` — novo: Centro de Segurança.
- `src/bar/taskbar.cpp` — estado no botão CyberSafe.
- `src/menu/menu.cpp` — duas entradas; self-test atualizado (12 linhas).
- `src/settings/settings.cpp` — página Segurança.
- `src/ui/ember.h` — ícone de escudo (índice 8, fora do `% 8`, não mexe nos antigos).
- `share/applications/nigor-security-center.desktop` — nome/ícone da janela (`StartupWMClass=NigorSecurityCenter`).
- `Makefile` — alvos `nigor-security-center` e `nigor-menu`; `-Ithird_party/cybersafe/include -pthread`.
- `tools/instalar.sh` (componentes `security-center`, `menu`), `tools/instalar-cybersafe.sh`, `tools/reverter-cybersafe.sh`.
- `docs/cybersafe/RELATORIO-INTEGRACAO-0.2.4-2.md`, `docs/cybersafe/MENSAGEM-AUTOR-0.2.4-2.md`.

## C. Testes

Compilação: `make OUT=build check` — todos os componentes sem avisos novos (só os de
`shared_ptr` já existentes em `net_client.cpp`). Self-tests: wm, switcher, bar 42/0,
wobbly, settings 0 falhas, security 19/0, security-center 12/0, menu 10/0, tray, display, theme-sync 12/0.

Medições reais com o serviço ativo (motores: ClamAV e YARA **não instalados**):

| Ensaio | Resultado |
|---|---|
| `cybersafe-nigor-status` | 1,7 s; `serviceRunning: true`, `protection: critical/enabled:false`, ClamAV/YARA `unavailable/not-installed`, HashDB e C++ `active` |
| Análise benigna pelo cliente (4 ficheiros criados para o ensaio) | aceite (`scanId`), concluída em ≈0,5 s: **4 analisados, 0 falhas, 4 inconclusivos, 0 ameaças** |
| A mesma análise pela interface do Centro | igual; aparece como «Concluída com ficheiros inconclusivos», nunca como limpa |
| `cybersafe-linux-update check` (canal real, só leitura) | 0,5 s; `up-to-date`, 0.2.4-2, `signature: ed25519-verified` |
| Serviço parado | cliente falha em ≈5,5 s (exit 1); painel/Centro dizem «indisponível», «não se assume proteção» |

Aceitação (fase 8):

| # | Teste | Estado |
|---|---|---|
| 1 | Nigor arranca normalmente | **NÃO TESTADO** — exige novo login depois de instalar |
| 2 | Barra funcional | OK no Xephyr (self-test 42/0; ícones, relógio, som, rede) |
| 3 | Painéis existentes sem regressões | OK por construção (som/rede não foram alterados); sessão real por testar |
| 4 | Painel CyberSafe abre e fecha | OK (clique abre, 2.º clique/Esc/✕ fecha) |
| 5 | Centro abre pela barra | OK (painel → «Abrir o Centro de Segurança») |
| 6 | Centro abre pelo menu | Entrada presente e certa no Xephyr; o clique real **NÃO TESTADO** (precisa do binário instalado) |
| 7 | Definições abrem o Centro | Página e botão presentes no Xephyr; o clique real **NÃO TESTADO** (idem) |
| 8 | Estados = JSON | OK (painel e Centro comparados com `cybersafe-nigor-status`) |
| 9 | Serviço offline identificado | OK |
| 10 | Barra não congela em timeouts | OK: cliente falso que nunca responde → «não respondeu a tempo» aos 8 s; o painel fecha em 0,11 s durante a espera; a barra consulta numa thread |
| 11 | ClamAV/YARA com o estado real | OK («Não instalado», motivo `not-installed`) |
| 12 | Scanner analisa ficheiros benignos | OK |
| 13 | Histórico correto | OK (5 entradas, horas locais, contagens) |
| 14 | Atualizações consultam o canal assinado | OK (canal real, só leitura) |
| 15 | Botão de atualização pede autorização | Percurso ensaiado com atualizador **simulado** (sem versão superior publicada): confirmar → terminal com o pedido → recusa («a versão instalada não mudou») e sucesso simulado. Polkit real **NÃO TESTADO** (não há versão nova; não se reinstala a mesma) |
| 16 | Preferências e dados preservados | OK: perfil CyberSafe intacto (cópia antes), `settings.conf` não tocado |
| 17 | Fechar e reabrir sem erros | OK (instância única; reabrir traz à frente) |
| 18 | Sem processos/recursos esquecidos | OK: ao fechar, zenity/consultas do grupo terminam; a instalação corre noutra sessão e nunca é cortada |

## D. Problemas do CyberSafe (para o autor; passos reproduzíveis)

1. **Códigos de saída do cliente diferentes do CONTRATO.** O contrato diz `2` para pedido recusado; na prática sai `1` («serviço indisponível») e só escreve «Não foi possível concluir a operação CyberSafe.»:
   `cybersafe-nigor-status scan relativo` · `cybersafe-nigor-status scan --consent /nao/existe` ·
   `ln -s /etc/hostname /tmp/l; cybersafe-nigor-status scan --consent /tmp/l` ·
   `cybersafe-nigor-status cancel --consent 'x;rm'` · `cybersafe-nigor-status cancel ID` (sem `--consent`) →
   todos `exit=1`. Também `XDG_CONFIG_HOME=/tmp/vazio cybersafe-nigor-status` → «Credencial CyberSafe indisponível ou inválida.» com `exit=1`.
   Efeito: o adaptador mostra «Serviço indisponível» para um caminho mal escrito. O Nigor valida o caminho antes de pedir, mas a credencial em falta continua a parecer «offline».
2. **Exemplo de `INTEGRACAO.md` pode dizer «Protegido» sem proteção.** `fullyProtected(s) ? "Protegido" : toText(s.protection)` — com `protection.status = safe` e monitorização desligada ou um motor em falta, `toText(Safe)` devolve «Protegido». O Nigor usa título próprio («Proteção incompleta»); sugestão: `toText(Safe)` → «Seguro (segundo o serviço)» ou corrigir o exemplo.
3. **`cybersafe-linux-update` com comando desconhecido** (`cybersafe-linux-update --help`) faz a consulta de rede e sai `0` com o estado; o `unknown-command` só é alcançado depois da consulta e do `download`/`install` (linha 238 de `updater.mjs`).
4. **`download` sem progresso.** O CLI não liga `onProgress`; o Nigor só consegue mostrar o tempo decorrido. Sugestão: linhas JSON de progresso em stderr.
5. **`install --consent` exige um agente polkit.** Sem agente gráfico (o NigorOS não tem) o `pkexec` só funciona com um terminal. O Nigor corre o comando oficial num `xterm`; seria útil o atualizador detetar a falta de agente e devolver `reason: "no-polkit-agent"`.
6. **Referência `security_center.cpp`:** `path_`, `update_` e `updateBusy_` escritos pelos trabalhadores e lidos no desenho sem mutex; desenho direto na janela a cada volta (pisca); `XftColorAllocName` em cada chamada; `workers_` cresce e o destrutor faz `join` — fechar a janela com o zenity aberto bloqueia até o diálogo fechar; teclado em Latin-1; `WM_CLASS` «CyberSafe» igual ao `StartupWMClass` da app Electron (as barras atribuem a janela à app). Tudo corrigido na versão Nigor.
7. Comentário de `runProcess` diz «ambiente mínimo»; `execv` herda o ambiente todo (só documentação).
8. Com o serviço parado, o cliente tenta 5 vezes (`[ServiceClient] Pipe not ready, retrying (n/30)` em stderr) e demora ≈5,5 s a falhar; um teste rápido do socket antes das tentativas tornaria o «offline» imediato.
9. Conhecidos e respeitados: histórico sem `scanId`; alertas só da sessão do serviço.

## E. Problemas do NigorOS

- **Sem agente polkit gráfico na sessão** → `pkexec` a partir da interface não funciona; contornado com terminal. Futuro: arrancar um agente em `nigor-session-start`.
- **Sem centro de notificações** → alertas novos só como `nigor-toast` enquanto o Centro está aberto (preparado via `NotificationSink`).
- O menu continua com fontes bitmap Latin-1 e as cores antigas (fora do redesign).
- `pacman -Qkk` marca 9 diretórios com permissões 775 da base Nigor (não é do CyberSafe).
- O painel tem ≈750 px de altura: em ecrãs com menos de 800 px pode ficar cortado.
- Caminhos com acentos só pelo Ficheiro…/Pasta… (o campo de texto aceita ASCII).

## F. Pendências

- **Implementado e ensaiado:** adaptador, painel, estado na barra, Centro (6 secções), Scanner, histórico, atualizações (canal real em leitura + percurso simulado), menu, Definições, timeouts, offline.
- **Parcial:** instalação de atualização com polkit real (só simulada); notificações (só toast).
- **Por fazer pelo utilizador (precisa de autorização):** instalar a integração (`sudo tools/instalar-cybersafe.sh`); instalar ClamAV/YARA (`cybersafe-linux-diagnose --install clamav yara --consent` e `sudo freshclam`) — bloqueado nesta sessão, por isso os motores continuam «Não instalado» e as análises inconclusivas; decidir se ativa o serviço (`systemctl --user enable --now cybersafe-linux.service`).
- **Não testado:** sessão real (testes 1, 6, 7 e o 3 em sessão), polkit real, monitorização ligada.

## G. Reproduzir e reverter

```bash
cd ~/nigor-redesign
make OUT=build check
sudo tools/instalar-cybersafe.sh        # depois: terminar sessão e voltar a entrar
```

Reverter a integração (repõe `.pre-cybersafe`, retira o Centro e o `.desktop`):

```bash
sudo ~/nigor-redesign/tools/reverter-cybersafe.sh
```

Voltar ao CyberSafe 0.2.4-1 (continua na release `linux-v0.2.4-arch-preview.1`, SHA-256 `26dcf4a1…6db8e9d`):
`sudo pacman -U cybersafe-assistant-linux-lite-0.2.4-1-x86_64.pkg.tar.zst`. Perfil de antes:
`~/.local/share/nigor-backups/cybersafe-perfil-pre-0.2.4-2.tgz`.

## H. Mensagem para o responsável do CyberSafe

Ver `docs/cybersafe/MENSAGEM-AUTOR-0.2.4-2.md`.
