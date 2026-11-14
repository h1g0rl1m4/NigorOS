# CyberSafe no NigorOS — relatório do primeiro teste

Data do ensaio: 2026-11-14. Ensaio feito numa máquina NigorOS real (não numa VM),
por decisão do responsável do NigorOS. Nada foi alterado no sistema durante o
ensaio: não foram instalados pacotes, não foi iniciada nem ativada a unidade
systemd e não foi ligada a monitorização.

**Conclusão curta:** o pacote instala, a aplicação abre, a API responde e o
cliente de integração funciona. **O CyberSafe não está a proteger este
computador:** a monitorização está desligada e dois dos quatro motores
(ClamAV e YARA) estão indisponíveis porque os pacotes não estão instalados.
Por isso todas as análises terminam como inconclusivas.

## Modelo de resultados

```text
Pacote/commit e SHA-256:   cybersafe-assistant-linux-lite 0.2.4-1, fontes c6727d75;
                           SHA-256 26dcf4a1…8e9d verificado OK no download (sha256sum -c)
Versão do Nigor / base Arch: NigorOS 1.0 PAP, base Arch Linux (pacman, systemd)
Kernel (uname -r):         7.3.4-arch1-1
Arquitetura, CPU, RAM, GPU: x86_64, AMD Ryzen 7 5825U, 14 GiB, AMD Radeon (Barcelo)
Ambiente gráfico / shell:  ambiente próprio do NigorOS (nigor-wm, nigor-bar,
                           nigor-desktop), C++20/Xlib, sem GNOME/KDE; bash
X11 ou Wayland:            X11 (Xorg); o diagnóstico CyberSafe deteta "x11"
Instalação e pacman -Qkk:  PASS (ver nota 1)
Arranque e login:          PASS — a aplicação abre com sandbox ativa
                           (--enable-sandbox, chrome-sandbox sem setuid, via
                           user namespaces); conta local já existente
Dashboard, histórico, PC Center: NÃO TESTADO na UI neste ensaio
Serviço manual, reinício, reabertura: NÃO TESTADO (ver nota 2)
Painel e diagnóstico do firewall: diagnose PASS; painel (zenity) não aberto;
                           firewalld unavailable, ufw unavailable,
                           nftables permission-denied
Scanner benigno:           1 ficheiro / 0 falhas / 1 inconclusivo / 23 ms
                           (motivo: engine-failed em clamav e yara)
Estado e mensagens de cada motor: ver tabela abaixo
Processos e métricas:      PASS — processes devolve 360 processos, servedFrom
                           "cache", com enumeratedAt; métricas CPU 16 % RAM 45 %
Encerramento e preservação dos dados: NÃO TESTADO
Erro exato e passos:       ver secções "Motores" e "Pontos para o CyberSafe"
Logs/capturas revistos:    sim; este relatório não inclui credenciais, JWT,
                           pasta secrets, base de dados nem endereços de rede
```

**Nota 1.** `pacman -Qkk` dá "9 altered files". São todos diretórios do
sistema (`/usr`, `/usr/bin`, `/usr/share`, `/opt`…) que no NigorOS têm
permissões 775 em vez de 755. É uma questão do NigorOS, não do pacote.

**Nota 2.** A unidade `cybersafe-linux.service` está `disabled` e `inactive`.
O serviço que responde é o que a aplicação gráfica arranca. Iniciar a unidade
não foi feito por ser uma alteração ao sistema; fica para quando for autorizado.

## Estado devolvido por `cybersafe-nigor-status`

| Campo | Valor |
|---|---|
| `serviceRunning` | `true` (serviço da aplicação aberta) |
| `protection` | `status: critical`, `enabled: false` |
| `engines.clamav` | `unavailable` |
| `engines.yara` | `error` |
| `engines.hashDb` | `active` |
| `engines.native` | `active` |
| `alerts` | vazio |
| API `/health` | `status: ok`, `databaseReady: true` |

## Motores: porque o ClamAV e o YARA estão indisponíveis

- **ClamAV** — o pacote `clamav` não está instalado. O CyberSafe tenta correr
  `freshclam` para obter as bases e falha com `spawn freshclam ENOENT`
  (16 tentativas, em cooldown). Sem `clamscan` nem bases, o motor fica
  `unavailable`. `cybersafe-linux-diagnose` confirma `commandsPresent: false`.
- **YARA** — o pacote `yara` não está instalado (`commandsPresent: false`). Além
  disso, a transferência das regras falhou com `io-error` numa regra do
  repositório Yara-Rules (16 tentativas, em cooldown). Só existe a regra local de
  recurso (`default.yar`), que segundo o guia é um canário de teste.
- **HashDB** e **motor C++** — ativos.

## Porque os 98 ficheiros ficaram inconclusivos

A análise de 2026-11-14 00:27 (98 ficheiros) registou:

- 97 inconclusivos por `engine-failed` — o ClamAV e o YARA falharam em cada um;
- 1 inconclusivo por `coverage-incomplete`;
- 0 falhas, 0 ameaças.

O comportamento está correto: sem os dois motores de assinaturas, o CyberSafe
recusa-se a declarar os ficheiros limpos. Inconclusivo não é seguro. A análise
benigna do guia repetiu o mesmo resultado (1 ficheiro, 1 inconclusivo,
`engine-failed` em clamav e yara).

## Correções recomendadas (não aplicadas, precisam de autorização)

1. Atualizar o sistema antes de instalar pacotes (há 9 atualizações pendentes;
   não usar `pacman -Sy` isolado):
   `sudo pacman -Syu`
2. Instalar os motores dos repositórios oficiais (extra):
   `sudo pacman -S --needed clamav yara` — clamav 1.5.4 (~184 MiB), yara 4.5.8.
3. Deixar o próprio CyberSafe correr o `freshclam` com a sua configuração
   (`~/.cybersafe-linux-lite/definitions/clamav/freshclam.conf`) quando o
   cooldown terminar, ou pedir a atualização na aplicação. Não correr dois
   atualizadores sobre a mesma base.
4. Reabrir a aplicação e confirmar que `engines.clamav` e `engines.yara`
   passam a `active`, e repetir a análise benigna: só aí se espera um
   resultado concluído e não inconclusivo.
5. A monitorização (`protection.enabled`) só deve ser ligada pelo utilizador,
   na aplicação, depois dos passos acima.

## Comportamento do cliente (relevante para a integração)

- `stdout` traz só JSON; as linhas `[ServiceClient] …` vão para `stderr`.
- Código de saída: 0 em sucesso, 1 em recusa ou erro.
- Tempo de resposta: ~250 ms com o serviço ativo; **~5,2 s** quando não
  consegue ligar (5 tentativas antes de desistir).
- `scan --consent /caminho/absoluto` devolve `{"accepted":true,"scanId":…}`.
  Sem `--consent` ou com caminho relativo, recusa com uma mensagem genérica
  em texto e saída 1.
- `cancel --consent ID` com um ID inexistente devolve `{"success":false}`.

## Pontos para o CyberSafe

1. **Permissões dos dados.** `~/.cybersafe-linux-lite` está 755 e
   `cybersafe.db`, `scans.jsonl`, `history.jsonl` e os registos estão 644;
   o socket `engine.sock` está 755. Outros utilizadores locais conseguem ler o
   histórico de análises e a base de dados. A unidade systemd usa
   `UMask=0077`, mas quando é a aplicação a criar os ficheiros não se aplica.
   Recomenda-se 700/600 no diretório e nos ficheiros.
2. **Ícone na barra de tarefas.** O `.desktop` do pacote não tem
   `StartupWMClass=CyberSafe` (a versão anterior tinha) e a janela não define
   `_NET_WM_ICON`. Barras que procuram o ícone pela classe da janela não o
   encontram. No NigorOS foi contornado com uma cópia local do `.desktop`.
3. **Erros do cliente em JSON.** As recusas e falhas saem como texto genérico
   em português. Para a integração seria útil um objeto JSON no `stdout`, por
   exemplo `{"version":1,"error":"service-unavailable"|"consent-required"|
   "path-not-absolute"|…}`, mantendo o código de saída.
4. **Tempo de falha.** Com o serviço parado o cliente demora ~5 s a desistir.
   Uma opção `--timeout MS` (ou uma falha rápida quando o socket não existe)
   permitiria indicadores mais responsivos.
5. **Motivo do inconclusivo no estado.** `latestScan` traz a contagem de
   inconclusivos mas não o motivo; `scans.jsonl` tem `inconclusiveByReason` e
   `inconclusiveByEngine`. Expor isso no JSON do cliente deixaria a interface
   explicar "motores indisponíveis" sem ler ficheiros internos.
6. **Regras YARA.** A transferência falha com `io-error` numa regra concreta
   (`RANSOM_MS17-010_Wannacrypt.yar`); vale a pena ver se uma regra que falha
   bloqueia o conjunto inteiro.
