# Fase 1 — auditoria do repositório e do GitHub (3/12/2026)

Auditoria só de leitura. Nada público foi alterado. Repositório: `h1g0rl1m4/NigorOS`,
branch `main` (114 commits; 1 commit local por publicar: `6794501`, barras de título de vidro).

## 1. Git e GitHub

| Item | Estado |
|---|---|
| Branches | `main`; `backup-antes-reautor-20261202` só local (tem os commits antigos com o e-mail pessoal: **não publicar**) |
| Tags / releases | `v1.0-pap-r16` (pré-lançamento experimental, ISO r16 de 3/11, anterior a todo o redesenho) |
| Issues | nenhuma |
| Etiquetas | só as predefinidas do GitHub (bug, documentation, enhancement, ...) |
| Descrição do repositório | «Native Igor Operating System … mixing ArchLinux base and Windows interface» (inglês, desatualizada) |
| Tópicos | nenhum |
| `.github/` | não existe (sem modelos de Issue/PR, sem verificação automática) |
| Ficheiros por publicar | `docs/cybersafe/MENSAGEM-CRIADOR-2026-12-03.md` (por decidir) |

## 2. Binários versionados (o problema mais sério)

`bin/` tem 18 executáveis ELF versionados no Git. Comparados com `build/` (código atual) e
`/nigor/bin` (instalado):

| Binário em `bin/` | Fonte no repositório | Makefile | Igual ao código atual? | Igual ao instalado? |
|---|---|---|---|---|
| bar, desktop, login, menu, mixer, network, settings, switcher, wm, wobbly | sim | sim | **não** (antigos) | **não** |
| hotkeys | sim, mas **não corresponde** ao binário | não | não | sim |
| monitor | `src/monitor/monitor.cpp` | **não** | — | sim |
| calculator, picker, theme-xsettings, welcome, intro-player | **não existe** (nem no histórico nem nas cópias de 2/12) | não | — | sim |
| desktop.pre-context-menu-002, brightness.xrandr-backup | cópias de segurança antigas | — | — | — |

Consequência: quem descarrega do GitHub recebe 10 executáveis antigos que não
correspondem ao código. A fonte de verdade deve ser o código + `make`.

## 3. Documentação

| Ficheiro | Linhas | Problema |
|---|---|---|
| README.md | 109 | «Em desenvolvimento» lista coisas já feitas (Index, capa, explorador, App Center, Wine, Plymouth, vidro nos painéis); descreve o Liquid Glass antigo (lei de Snell, substituída pela receita de deslocamento por ruído); não menciona calculadora nem monitor; falta `libjpeg-turbo` nas dependências |
| ROADMAP.md | 15 | sem estados normalizados; desatualizado desde hoje (inotify, capas http, Z:, progresso já feitos) |
| CHANGELOG.md | 74 | razoável, mas mistura dezembro inteiro num só bloco |
| REDESIGN.md | 612 | histórico útil das fases de desenho (até à Fase 13); termina na refração por Snell |
| docs/historico/ISO-NOTAS-2026-11-13.md | 62 | notas de 13/11 para a ISO; parcialmente obsoletas |
| INSTALL.md, SECURITY.md, CONTRIBUTING.md | 36 / 22 / 15 | curtos; sem como testar, sem arquitetura |
| docs/RELATORIO-*, RECUPERACAO, AUTENTICACAO, MAPA-COMMITS | — | relatórios de sessão (datados): históricos, não guias |
| Não existem | — | ARCHITECTURE, BUILD, TESTING, RELEASE, PROJECT-STATUS |

## 4. Segurança e higiene do repositório

- Sem chaves privadas, tokens nem palavras-passe nos ficheiros versionados (procura por padrões).
- O e-mail pessoal não aparece nos ficheiros nem no histórico publicado.
- `.gitignore` mínimo (`build/`, `*~`, `capturas/*.tmp`); falta ignorar `*.log`, `*.part`, `*.anterior`, `*.pre-*`.
- 20 MB versionados; os maiores: emblema PNG (1,4 MB), vídeo de introdução MP4 (1,3 MB) e WEBM, e os binários.

## 5. Testes

- `make OUT=build check`: 25 conjuntos de autotestes, **0 falhas**, e correm **sem ecrã**
  (verificado com `DISPLAY` vazio). Uma verificação automática no GitHub Actions é viável
  (contentor Arch Linux, instalar dependências, `make OUT=build check`).
- Sem testes automáticos: calculadora, monitor, hotkeys, picker, welcome (sem fonte ou fora do Makefile), scripts `nigor-install`, `nigor-apps`.

## 6. ISO e instalador

- **Não há perfil archiso neste computador** e o `archiso` não está instalado: gerar a ISO
  está **BLOQUEADO** até se recuperar o perfil (ou reconstruí-lo a partir da ISO r16).
- `nigor-install` 0.2.0 existe («candidato P0», com proteção da origem live). Por testar numa VM.

## 7. Tabela de funcionalidades (estado real)

| Funcionalidade | Código | Testes | Estado real | Trabalho |
|---|---|---|---|---|
| Barra de tarefas + Activity Bar (capa local/http, anterior/seguinte) | src/bar, src/ui/mpris.h | 85 autotestes; Xephyr | CONCLUÍDO (falta progresso e volume) | progresso, volume na pílula |
| Menu Iniciar + pesquisa | src/menu | 26; Xephyr | CONCLUÍDO | — |
| Index (inotify) | bin/nigor-index, src/index | 3+3; teste real | CONCLUÍDO | pesquisa no conteúdo: PENDENTE |
| Gestor de janelas (snap, áreas, ecrã inteiro, títulos de vidro) | src/wm | autotestes; Xephyr | NECESSITA DE VALIDAÇÃO (títulos de vidro só no próximo login) | sessão real |
| Liquid Glass (menu, barra, painéis, apps) | src/ui/liquid.h | autotestes; Xephyr | CONCLUÍDO em Xephyr; NECESSITA DE VALIDAÇÃO na sessão real (bandeja/Super+V após login) | — |
| Ficheiros | src/files | 27; Xephyr com rato | CONCLUÍDO (menu, F2, extrair, ZIP, Ctrl+Z, arrastar, progresso, cancelar) | vista dividida, pré-visualização: PENDENTE |
| Centro de Aplicações | src/appcenter | 7 (argumentos) | NECESSITA DE VALIDAÇÃO (nenhuma instalação real testada) | testar instalar/remover numa VM |
| Aplicações Windows (nigor-exe) | bin/nigor-exe | 5; Bloco de Notas real | CONCLUÍDO (sem Z:, D: = pasta do programa) | MSI real por testar |
| Definições | src/settings | autotestes | NECESSITA DE VALIDAÇÃO (cada opção) | reorganizar categorias; barra de título interna |
| Som (mixer) | src/mixer | reconstrução igual ao binário | NECESSITA DE VALIDAÇÃO (reprodução prolongada) | Fase 4 |
| Rede | src/network | — | NECESSITA DE VALIDAÇÃO (Wi-Fi real) | Fase 4 |
| Calculadora | só binário | nenhum | BLOQUEADO (fonte perdida) | decidir: manter binário ou reescrever |
| Monitor do sistema | src/monitor (fora do Makefile) | nenhum | NECESSITA DE VALIDAÇÃO | ligar ao Makefile, testar |
| Plymouth | tools/instalar-plymouth.sh | edições validadas em cópias | NECESSITA DE VALIDAÇÃO (arranque real) | reiniciar com autorização |
| Ecrã de bloqueio | src/lock | autotestes | NECESSITA DE VALIDAÇÃO (PAM com palavra-passe real) | — |
| CyberSafe | third_party + src/security | 26+12 | CONCLUÍDO (estado honesto); proteção do próprio CyberSafe é limitada | do criador |
| ISO | — | — | BLOQUEADO (sem perfil archiso) | recuperar/reconstruir perfil |
| Instalador | bin/nigor-install | — | NECESSITA DE VALIDAÇÃO (VM) | Fase 5 |
| Atualizações automáticas | — | — | PENDENTE | Fase 6 |
| Login (greeter GTK) | lightdm-gtk-greeter + src/login (não usado?) | — | NECESSITA DE VALIDAÇÃO | confirmar se src/login está em uso |

## 8. Plano de organização (Fase 1)

**Local (sem publicar):**
1. README reescrito com o estado real, capturas reais novas, dependências corretas.
2. ROADMAP com estados normalizados (a tabela da secção 7).
3. Documentação: `docs/ARCHITECTURE.md`, `docs/BUILD.md`, `docs/TESTING.md`, `docs/RELEASE.md`,
   `docs/PROJECT-STATUS.md`; mover INSTALL/SECURITY para `docs/` só se não partir ligações;
   relatórios de sessão para `docs/historico/`.
4. `.gitignore` completo.
5. Tirar do Git os 10 binários antigos com fonte (continuam em `/nigor` e são gerados por `make`)
   e as 2 cópias de segurança. Manter, assinalados, os 6 binários sem fonte (calculadora, ...).
6. `.github/`: modelos de Issue (erro, melhoria), modelo de PR, e um workflow leve que compila
   e corre `make OUT=build check` num contentor Arch.

**Público (precisa de autorização):**
7. Push dos commits para `main`.
8. Criar as etiquetas por área e prioridade (core, desktop, ui-ux, ..., P0–P3).
9. Criar Issues para cada tarefa PENDENTE / NECESSITA DE VALIDAÇÃO / BLOQUEADO da secção 7.
10. Atualizar a descrição e os tópicos do repositório (em português).
