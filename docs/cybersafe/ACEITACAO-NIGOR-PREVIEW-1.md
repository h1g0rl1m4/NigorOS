# Aceitação — CyberSafe Nigor OS Edition Preview 1 (relatório final)

Data: 2026-11-16. Máquina: NigorOS físico (Arch, X11). Pacote `cybersafe-assistant-nigor 0.2.4-2`,
SHA-256 `8a72c418448a9f2c0cb16da8ea26583ef7c76cd2b315696e2e1c40b1203e025d` (verificado).

## Migração
- Backup: `~/cybersafe-backup-20261116-181252` (perfil + configuração + manifesto SHA-256 por ficheiro).
- Rollback: `tools/reverter-cybersafe-nigor.sh` (pacote linux-lite 0.2.4-2 da release preview.2, hash verificado).
- Integridade: todos os ficheiros do perfil idênticos depois do `pacman -U` (antes de qualquer arranque).
- `pacman -Qkk`: 220 ficheiros, 9 «alterados» = só permissões de diretórios do sistema (ver erro 1).
- Histórico (5 entradas) e quarentena (2 itens antigos) presentes depois da migração.

## Testes
| # | Teste | Resultado |
|---|---|---|
| 1 | Abre sem pedir conta | **APROVADO** depois de `chmod 755 /opt` (antes falhava, ver erro 1) |
| 2 | Login como opção | **APROVADO** — botão «Iniciar sessão» e cartão «Sessão» visíveis no painel local |
| 3 | Lembrar-me / logout | «Lembrar-me» **APROVADO** depois de instalar `gnome-keyring` (o Nigor não tinha Secret Service): `auth-session.bin` gravado, sessão recuperada ao reiniciar a app. Logout **APROVADO**: `auth-session.bin` apagado, a app volta e reabre no painel local com «Iniciar sessão». Recuperação após novo login do Nigor por testar (teste 12) |
| 4 | Barra e Security Center ligados à edição Nigor | **APROVADO** — Centro mostra o mesmo que `cybersafe-nigor-status` (4 motores, «Proteção com limitações», alertas, «Atualizado (0.2.4-2)»); estado «indisponível» com serviço parado não repetido nesta ronda |
| 5 | Quatro motores ativos | **APROVADO** (clamav, yara, hashDb, native = active) |
| 6 | EICAR em tempo real | **APROVADO** — detetado e em quarentena em 23 s |
| 7 | Desempenho 100–200 benignos | **PARCIAL** — ver abaixo |
| 8 | Quarentena/restauro em USB | **FALHOU** — pen SanDisk (vfat) montada em `/run/media/nigor/…`: tempo real não vigia a pen (EICAR 60 s sem deteção); análise manual (`scan --consent`) deteta, mas `quarantine.failed` com `reason: protected-path`. Restauro não testável (erro 10) |
| 9 | Proteção com a interface fechada | **APROVADO** — só com o serviço systemd, EICAR em quarentena em 12–24 s |
| 10 | Notificações e polkit gráfico | notificação **APROVADA** («Ameaça detetada», até 60 s depois: intervalo de consulta da barra); polkit **APROVADO** — botão «Ligar firewall…» do Centro abre a janela gráfica do polkit-gnome; autorização dada às 19:02:19 e `pkexec` executado como root |
| 11 | Atualizador no canal certo | **APROVADO** — `edition: nigor`, `ed25519-verified`, `up-to-date`, nada forçado |
| 12 | Reinício de sessão | **APROVADO** — reinício completo da máquina às 22:38; `cybersafe-linux.service` ativo às 22:39:12 sem intervenção, 0 reinícios, 4 motores ativos, «Proteção em tempo real ativa»; barra, notificações, polkit, porta-chaves (desbloqueado) e firewall de pé. «Lembrar-me» após reinício **não testado**: não havia sessão guardada antes de reiniciar |

## Desempenho (teste 7)
| | Antes (linux-lite) | Agora (Nigor) |
|---|---|---|
| Tempo por ficheiro | ~7,6 s | ~0,9 s (100 ficheiros em ~90 s) |
| 200 ficheiros + medição agressiva | fila encravava | 493 s, fila no máximo (64) |
| RAM (serviço + app + clamscan) | ~410 MB em repouso | pico 2,2 GB durante análise |
| CPU | — | ~120 % (um núcleo de clamscan + serviço) |

## Erros para o autor do CyberSafe
1. **Entrada sem conta falha se `/opt` for 775.** `readManagedMarker()` exige todos os diretórios até `/`
   sem escrita de grupo. No Nigor `/opt`, `/usr`, `/usr/bin`, `/usr/share` estão 775 root:root. A verificação é
   correta; falta um diagnóstico (`cybersafe-linux-diagnose` não avisa) — a app cai em login sem explicar.
   Do lado Nigor: corrigido com `chmod 755 /opt` (autorizado). `/usr`, `/usr/bin` e `/usr/share` continuam 775.
2. **Fila do tempo real satura com 100 ficheiros.** Limite 64; evento `queue-overflow-outcome` com
   `coverageState: unrecovered` («sem cobertura confirmada», 37 análises por concluir) numa cópia de 100 ficheiros
   de texto (3,5 MB). Os contadores `rejectedAttempts` são cumulativos entre episódios.
3. **Cada execução de processo entra na mesma fila** (`/usr/bin/sleep` analisado repetidamente, sem cache por hash),
   competindo com os ficheiros escritos.
4. `alerts[].id` e `scanId` vêm `null`; `latestScan` não reflete deteções do tempo real.
5. `clamscan` continua a usar ~1 GB e um núcleo depois de a fila esvaziar.
6. Unidade descrita como «Linux Lite»; binário e ícone continuam `cybersafe-assistant-linux-lite`.
7. **A app ignora SIGTERM** (fica viva sem janela) e o motor do serviço tem o mesmo nome de processo
   (`cybersafe-assis`) que a janela: um `pkill` pelo nome derruba o serviço, que sai com código 0 e não é
   reiniciado pelo systemd (`Restart=on-failure`).
8. O painel da app mostra «Cobertura do tempo real não confirmada» depois da saturação (coerente com o erro 2).
9. O painel mostra «Filtro WFP do CyberSafe: unavailable — filtro WFP inativo» no Linux (termo do Windows).

## Alterações feitas no Nigor nesta aceitação
- `chmod 755 /opt` (era 775).
- `gnome-keyring 51.1` + `gcr` + `gcr-4` instalados; ativação por D-Bus/socket systemd, sem alterar `nigor-session-start`.
  Sem `pam_gnome_keyring`: o porta-chaves pede a senha na primeira utilização de cada sessão. Falta incluir na ISO.
10. **Quarentena recusada em qualquer pen montada da forma normal.** `LINUX_PROTECTED_ROOTS` inclui `/run`, e o
    Arch/udisks monta os discos amovíveis em `/run/media/<utilizador>/<etiqueta>`. Resultado: ameaça detetada na pen,
    ficheiro fica no sítio («Isolamento recusado por caminho protegido»). Sugestão: excluir `/run/media/<uid>` (e
    `/media`, `/mnt`) da proteção. Além disso os discos amovíveis não entram nas raízes do tempo real (`rootCount: 4`).
- Erro do Nigor encontrado e corrigido: `nigor-firewall estado` devolvia sempre `inactive` (o `nftables.service` do
  Arch é oneshot), e o Centro mostrava «Desligada» com as regras carregadas desde o arranque.

## Depois do reinício (22:38)
- Serviço: arranca sozinho ~28 s depois do boot; `engine.health`: «Pasta não vigiada: /home/nigor/Documents (Path does not exist)».
- Consumo em repouso: ~215 MB (serviço + motor) sem análise; ~1,2 GB e ~100 % de um núcleo sempre que corre um `clamscan`.
- Em 37 min sem atividade do utilizador: 68 análises de executáveis de processos (chromium ×22, claude-desktop ×22,
  electron ×14), cada uma com um `clamscan` de ~1 GB — os mesmos binários, sem cache por hash (erros 3 e 5).

## Resumo
Aprovados: 1, 2, 3 (exceto persistência após reinício), 4, 5, 6, 9, 10, 11, 12. Parcial: 7. Falhado: 8.
Para o autor do CyberSafe, por prioridade: erro 10 (quarentena em `/run/media`), erro 2 (fila satura com 100 ficheiros),
erros 3/5 (reanálise de processos e custo do `clamscan`), erro 1 (diagnóstico de `/opt`), erro 7 (SIGTERM e nome do processo).
