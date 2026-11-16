# CyberSafe 0.2.4-2 como antivírus do NigorOS — avaliação

Data: 2026-11-16 · Motores: ClamAV 1.5.4 (bases de hoje), YARA 4.5.8, HashDB, motor nativo C++
Método: testes reais com o ficheiro EICAR (padrão de teste inofensivo) + leitura do código do
serviço (`app.asar`, `@cybersafe/service`, `@cybersafe/core`, `@cybersafe/native-windows`).

## Veredicto curto

**Deteta e isola bem, mas ainda não é um antivírus de confiança para o dia a dia.** A análise a
pedido e a deteção em `~/Downloads` funcionam. A proteção em tempo real é lenta demais sob
carga, vê poucas pastas, não impede a execução e falha a quarentena fora do disco principal.
Parte disto resolve-se do lado Nigor; o resto é trabalho do autor.

## O que funciona (testado)

| Função | Resultado |
|---|---|
| 4 motores ativos | ✅ clamav, yara, hashDb e native `active` (depois de reabrir a app) |
| Análise a pedido (`cybersafe-nigor-status scan --consent`) | ✅ 2 ficheiros, EICAR detetado (hash + YARA + ClamAV), ficheiro limpo passou |
| Tempo real em `~/Downloads` | ✅ EICAR detetado e **isolado sozinho em < 1 s** (fila vazia) |
| Tempo real em `~/Desktop` | ✅ detetado e isolado, mas só ~4 min depois (fila cheia, ver 1) |
| Tempo real em `/tmp` | ⚠️ detetado (3 ficheiros), **quarentena falhou** nos 3 (ver 2) |
| Quarentena no disco principal | ✅ movido para `~/.cybersafe-linux-lite/quarantine`, permissões `000`, manifesto com SHA-256 |
| Histórico e registo de eventos | ✅ `history.jsonl`, `security-events.log` |
| Bases ClamAV atualizadas | ✅ `freshclam` + timer diário |
| Canal de atualizações da app | ✅ manifesto assinado Ed25519 (testado antes) |
| Integração Nigor (barra, painel, Centro, Definições) | ✅ (testado antes) |

## O que falha ou falta

### Bloqueadores (o autor tem de corrigir)

1. **Tempo real usa um `clamscan` por ficheiro: 7,6 s cada.** Cada análise volta a carregar
   3,3 milhões de assinaturas. A fila corre um ficheiro de cada vez e sem limite de tempo.
   Teste: ao extrair 317 ficheiros para `/tmp`, a fila ficou ~40 min atrasada. Três EICAR
   (`/tmp`, `/tmp/sub`, `~/Desktop`) ficaram por analisar até ela esvaziar.
   Medido: os EICAR escritos entre as 12:14 e as 12:16 só foram analisados às 12:19:54,
   logo depois de a extração ter sido apagada (até ~5 min sem proteção efetiva).
   Um `git clone`, um `unzip` ou instalar um jogo deixa o sistema sem proteção real durante
   esse tempo. Correção: usar o `clamd` (`clamdscan --fdpass`, base carregada uma vez) quando
   existir, e pôr um limite de tempo por trabalho na `RealtimeFileQueue`.
2. **A quarentena falha fora do disco de `$HOME`.** `QuarantineManager.quarantine()` usa
   `fs.rename`, que dá `EXDEV` entre sistemas de ficheiros. Teste: EICAR em `/tmp` (tmpfs)
   → `quarantine.failed`, ficheiro ficou no sítio. Afeta `/tmp`, pens USB e outras partições.
   Correção: copiar → `fsync` → confirmar SHA-256 → apagar o original.
3. **Não impede a execução.** A vigilância é `fs.watch` (inotify): só reage *depois* de o
   ficheiro ser escrito, e ainda espera 3 s de quietude. Um ficheiro descarregado e executado
   logo a seguir corre antes da análise. Bloquear na abertura exige `fanotify` com
   permissões de root (um serviço de sistema, não de utilizador).
4. **Monitor de processos só existe para Windows** (`wmic`, padrões PowerShell/cmd). Em
   Linux não há deteção por comportamento (mineradores, shells reversas, persistência).
5. **Regras YARA quase sem conteúdo para Linux.** Corpus: 1 família de produção (WannaCry,
   18 regras, malware de Windows), 157 regras de referência (packers/cripto, informativas)
   e 2 de teste. Base de hashes: 3 entradas. Não há regras para Mirai, XorDDoS, mineradores,
   webshells ou rootkits Linux. Quase toda a deteção real vem do ClamAV.
6. **O serviço só deteta motores ao arrancar** (visto ao instalar o ClamAV/YARA).

### Do lado NigorOS (posso tratar)

7. **Pastas vigiadas são poucas e pensadas para Windows:** `~/Downloads`, `~/Desktop`,
   `~/Documents` (não existe aqui) e `/tmp`. Ficam de fora `~/.local/bin`, `~/.config/autostart`,
   `~/.bashrc`/`~/.profile` (persistência), `~/Games` e pens em `/run/media`.
   As pastas são fixas no código; precisa de opção no CyberSafe para o Nigor as acrescentar.
8. **Sem servidor de notificações.** O NigorOS não tem nenhum no D-Bus
   (`org.freedesktop.Notifications`). O alerta da deteção deu `notification-delivery failed`:
   **o utilizador não é avisado** quando um vírus é encontrado. Solução Nigor: servidor de
   notificações no estilo Nigor (ou o `dunst` com tema Nigor).
9. **Sem arranque automático.** Não há autostart e a unidade `cybersafe-linux.service`
   está desativada. A proteção só existe com a app aberta. Solução Nigor: arrancar o
   serviço no login (unidade de utilizador ou `nigor-session-start`).
10. **Firewall desligada.** `nftables` instalado mas inativo; o CyberSafe só lê o estado e
    nem isso consegue (`permission-denied`). Solução Nigor: ativar `nftables` com regras de
    secretária (entrada bloqueada, saída livre).
11. **Corre como utilizador.** Não analisa nem protege ficheiros de sistema, de root ou de
    outros utilizadores. Para um utilizador de secretária chega na maior parte dos casos.

## Não verifiquei

- Análises agendadas e proteção de USB em pens reais (precisam da app/hardware).
- Restaurar/apagar da quarentena pela interface da app.
- Comportamento com a app fechada depois de reiniciar.
