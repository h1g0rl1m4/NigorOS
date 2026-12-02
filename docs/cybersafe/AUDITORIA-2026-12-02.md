# CyberSafe no NigorOS — auditoria de 2 de dezembro de 2026

O CyberSafe é da responsabilidade do seu criador. Esta auditoria só leu o estado
do componente e verificou a **integração** do NigorOS. Não se alterou o motor, as
regras, as assinaturas, a quarentena nem a proteção. Não se usou malware nem
ficheiros de teste: o procedimento EICAR não está documentado pelo criador para
esta edição, por isso a deteção ficou **NÃO VERIFICADA** nesta auditoria.

## Identificação

| Campo | Valor (fonte) |
|---|---|
| Pacote | `cybersafe-assistant-nigor 0.2.4-2` (`pacman -Qi`) |
| Descrição | «CyberSafe Assistant Nigor OS Edition with optional account (experimental)» |
| Repositório | https://github.com/MatrixChill/cybersafe-assistant (`URL` do pacote) |
| Licença | MIT — «Copyright (c) 2026 Caio Amorim» (`/usr/share/licenses/cybersafe-assistant-nigor/LICENSE`) |
| Empacotador | «Unknown Packager» (sem contacto no pacote) |
| Compilado / instalado | 16/11/2026 16:50 / 16/11/2026 18:14 UTC |

Titular dos direitos segundo a licença do pacote: Caio Amorim; conta GitHub
`MatrixChill`. O contacto direto não está nos metadados: **indica-me o canal**
antes de qualquer envio.

## Estado real (provas)

Comando oficial `cybersafe-nigor-status` (14:4x, 2/12):

```
serviceRunning: true
protection: {status: "degraded", enabled: true}
monitoring: {mode: "post-write", preventionConfirmed: false, queueDepth: 1, rootCount: 5}
engines: {clamav: "degraded", yara: "active", hashDb: "active", native: "active"}
engineReasons: {clamav: null, ...}
latestScan: 2026-11-16T18:47:01Z (1 ficheiro, 1 ameaça)
```

| Verificação | Resultado | Classificação |
|---|---|---|
| Serviço ativo | `cybersafe-linux.service` (utilizador) ativo desde o arranque; responde pelo pipe | VERIFICADO |
| Arranque automático | unidade `enabled` (`default.target`) | VERIFICADO |
| Interface recebe o estado real | a barra e o painel leem `cybersafe-nigor-status` (sem cache inventada); o estado mostrado = «Proteção com limitações», ponto âmbar | VERIFICADO |
| Proteção em tempo real | modo `post-write` com `preventionConfirmed: false`: deteta depois da escrita, **não impede** a execução | VERIFICADO (é deteção, não prevenção) |
| Motor ClamAV | `degraded`, **sem razão** (`engineReasons.clamav = null`) | VERIFICADO (falta explicação) |
| clamd persistente | `cybersafe-clamd.service` **inativo** (estático, nunca ativado) | VERIFICADO |
| Custo do ClamAV | sem clamd, cada ficheiro escrito lança um `clamscan` que carrega a base inteira: medido **~1 GB de RSS e ~99–120 % de CPU** por invocação, repetidamente durante compilações | VERIFICADO |
| Assinaturas ClamAV | `daily.cvd` (versão 28185) de **16/11/2026**: 16 dias sem atualização | VERIFICADO |
| Verificação de atualizações | `cybersafe-nigor-update-check.timer` **desativado** (preset: enabled) | VERIFICADO |
| Análises | última análise a 16/11; nenhuma análise agendada visível | VERIFICADO |
| Registos | `~/.cybersafe-linux-lite/error.log` tem só arranques e paragens; as paragens dizem «EXPECTED DEV SHUTDOWN (dev runner)» numa instalação de produção | VERIFICADO |
| Deteção de uma ameaça | sem procedimento de teste documentado | **NÃO VERIFICADO** |
| Quarentena | pasta existe (`quarantine/`, 0700); funcionamento não exercitado | NÃO VERIFICADO |

## Integração NigorOS (da nossa responsabilidade)

- «Proteção completa» só aparece quando `cybersafe::fullyProtected()` é verdadeiro:
  prevenção confirmada + serviço + monitorização + os 4 motores ativos. Hoje
  **não aparece**, corretamente.
- Alterado nesta sessão (só texto, testes 26/0 e 12/0):
  - serviço parado → «**Proteção inativa**» (era «Serviço CyberSafe parado»);
  - sem resposta a tempo ou estado sem valor conhecido → «**Estado não verificado**».
- A barra pausa as análises do CyberSafe com jogos em ecrã inteiro (já existia).

## Contexto já comunicado pelo criador

`third_party/cybersafe/docs/MENSAGEM.md` (16/11/2026) regista que o criador:
- tratou o recarregamento do ClamAV por ficheiro e tornou o perfil **clamd opcional,
  não ativado automaticamente** (ocupa RAM); sem ele, o custo é o medido acima;
- **não anuncia proteção integral**: a prevenção só funcionou numa prova isolada e
  não está ativa no produto (coerente com `preventionConfirmed: false`);
- publicou a **Preview 3 (`0.2.4-3`)**; aqui está instalada a `0.2.4-2`.

Por isso os pontos 1, 2 e 4 da mensagem abaixo devem ser lidos como pedidos de
decisão conjunta (ativar o clamd no NigorOS? atualizar para a 0.2.4-3?), não como
defeitos desconhecidos do criador.

## Riscos

1. **Falsa sensação de proteção pela interface do próprio CyberSafe**: «enabled: true»
   com `preventionConfirmed: false` e ClamAV degradado. O NigorOS não mostra
   «Protegido», mas a app do CyberSafe pode mostrar.
2. **Assinaturas com 16 dias** e verificação de atualizações desligada.
3. **Desempenho**: `clamscan` por ficheiro escrito (≈1 GB e um núcleo inteiro por
   chamada) durante trabalho normal (compilações, downloads).

## Mensagem preparada para o criador (não enviada)

> Olá. Integro o CyberSafe Assistant (edição Nigor 0.2.4-2) no NigorOS e fiz uma
> auditoria só de leitura. Encontrei:
> 1. `engines.clamav = "degraded"` com `engineReasons.clamav = null`: a interface
>    não consegue explicar porquê. Parece estar ligado a `cybersafe-clamd.service`
>    nunca estar ativo.
> 2. Sem clamd, cada ficheiro da monitorização `post-write` lança um `clamscan` que
>    carrega a base inteira (~1 GB de RSS, ~100 % de um núcleo por chamada). Em
>    compilações isto repete-se continuamente. Usar o clamd (clamdscan) ou agrupar a
>    fila resolveria.
> 3. As assinaturas (`daily.cvd` 28185) são de 16/11 e o timer
>    `cybersafe-nigor-update-check.timer` está desativado.
> 4. `preventionConfirmed: false` com `protection.enabled: true`: sugiro que a
>    interface diga explicitamente «deteção após escrita, sem bloqueio».
> 5. Os registos de produção dizem «EXPECTED DEV SHUTDOWN (dev runner)».
> 6. Existe um procedimento oficial (por exemplo EICAR) para validar a deteção
>    nesta edição? Gostaria de o usar nos testes de integração.
> Posso enviar os comandos e as saídas completas. Obrigado.
