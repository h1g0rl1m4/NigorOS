# NigorOS — informação técnica para a integração do CyberSafe

Documento para o responsável do CyberSafe. Descreve a arquitetura real do
ambiente gráfico do NigorOS e o que já foi integrado. Não contém credenciais,
dados pessoais nem configuração privada.

## Respostas às perguntas

| Pergunta | Resposta |
|---|---|
| Linguagem e framework do Security Center | Ainda **não existe** um Nigor Security Center. O ambiente gráfico é C++20 sobre Xlib, sem toolkit (nada de GTK/Qt/Electron), com Xft/fontconfig para o texto. |
| Sistema de módulos | Não há. Cada componente é um executável próprio em `/nigor/bin`, que partilha só cabeçalhos de desenho (`src/ui/*.h`). |
| Barra e notificações | A barra é o `nigor-bar` (abaixo). **Não existe sistema de notificações** no NigorOS; terá de ser criado. |
| Ficheiros a partilhar | Os relevantes estão listados neste documento; podem ser enviados os de `src/ui/`, `src/security/` e os excertos da barra indicados. |

## Arquitetura do ambiente gráfico

- **Base:** Arch Linux, X11 (Xorg). Sem Wayland.
- **Sessão:** `nigor-login` (greeter PAM, como root) arranca `nigor-session-start`
  como utilizador. Este aplica o tema, inicia o compositor `picom`
  (backend xrender) e depois, por esta ordem: `nigor-wallpaper-init`,
  `nigor-desktop`, `nigor-wm`, `nigor-bar` e `nigor-hotkeys`. A barra e os atalhos
  podem correr como unidades systemd de utilizador (`nigor-bar.service`) ou ser
  lançados diretamente.
- **Componentes:** todos em C++20, um processo cada:
  `nigor-wm` (gestor de janelas, EWMH), `nigor-bar` (barra), `nigor-desktop`
  (ícones e fundo), `nigor-switcher` (Alt+Tab), `nigor-settings` (Definições),
  `nigor-mixer` (painel de som), `nigor-network` (painel de rede) e, a partir
  desta integração, `nigor-security` (painel CyberSafe).
- **Configuração:** ficheiros INI em camadas — `/nigor/etc/nigor/settings.conf`
  (sistema, só leitura) e `~/.config/nigor/settings.conf` (utilizador). Lidos
  com `nigor_appearance::setting(secção, chave)`. Mudanças ao vivo são avisadas
  pela propriedade `_NIGOR_SETTINGS_CHANGED` na janela raiz.

## A barra (`nigor-bar`, `src/bar/taskbar.cpp`)

- Janela do tipo dock em baixo (ou em cima), com auto-ocultar opcional.
- À esquerda o emblema (abre o menu); ao centro um botão por janela; à direita,
  por ordem: leituras de sistema, **CyberSafe**, rede, som e relógio.
- Os ícones da direita são áreas clicáveis (`HitBox`). Um clique lança o painel
  correspondente como **processo separado**, sem shell, com a geometria do botão:

  ```text
  /nigor/bin/nigor-security --anchor X Y LARGURA ALTURA bottom|top
  ```

  O painel usa essas coordenadas para se colocar 8 px acima do botão, dentro da
  área útil do monitor (`src/ui/mixer_anchor.h`). Um segundo clique fecha-o.
- A barra **nunca bloqueia** à espera de um painel nem de um serviço: não faz
  consultas ao CyberSafe. Mostra só o ícone oficial
  (`/usr/share/icons/hicolor/256x256/apps/cybersafe-assistant-linux-lite.png`),
  e só quando o cliente `cybersafe-nigor-status` e o painel estão instalados.

## Código de referência

- **Painel de rede** — `src/network/network_panel.cpp`, `ui_layout.h`,
  `ui_client.h`: o exemplo mais completo (plano de layout puro e testável,
  lista com scroll, foco por teclado, consulta assíncrona ao NetworkManager).
- **Painel de som** — `src/mixer/frontend.cpp`.
- **Painel CyberSafe** — `src/security/security_panel.cpp` (abaixo). É o mais
  curto e o melhor ponto de partida para o Security Center.

## Aparência (`src/ui/appearance.h`)

Uma só fonte de verdade para cores, raios e espaçamentos ("Seda sobre laca"):

| Token | Escuro | Claro | Uso |
|---|---|---|---|
| `bg` | `#141014` | `#F8F4F6` | fundo |
| `surface` | `#24171D` | `#FFFFFF` | painéis |
| `raised` | `#39232E` | `#EADFE5` | elevado, sob o cursor |
| `sunken` | `#100C10` | `#EDE4E9` | campos |
| `outline` | `#3A2833` | `#B5A1AC` | contornos, separadores |
| `text` | `#F5F0F2` | `#251B20` | texto |
| `textDim` | `#A99AA1` | `#5E4E57` | texto secundário |
| `accentFill` | `#9B284D` | `#E6BDCC` | botão principal, estado ativo |
| `accent` | `#C64A70` | `#8F294C` | a "fita": foco, seleção (não é cor de texto) |
| `error` | `#E4737C` | `#A51D35` | erro |
| `warn` | `#E0A96A` | `#805500` | aviso |

Raios 0 / 4 / 8 px; espaçamentos 4 / 8 / 12 / 16 / 24 px. Todo o texto tem
contraste ≥ 4,5:1 nos dois temas. O tema escolhe-se em
`[appearance] theme=dark|light`. O texto é desenhado por `src/ui/text.h`
(Xft, UTF-8, com recurso a fontes bitmap). Não há azul, verde nem cinzentos
neutros: a identidade é preto-ameixa e carmesim.

## Compilar, instalar e iniciar

- `make` na raiz compila os componentes para `bin/`; `make check` corre os
  testes de cada um (`--selftest`, sem janelas). Dependências: `libx11`,
  `libxext`, `libxrandr`, `libxft`, `libxrender`, `libxcomposite`, `libnm`,
  `libpulse`, `zlib`, `pam`.
- Instalação: copiar o executável para `/nigor/bin/` (pertence a root). Os
  componentes novos entram em uso no login seguinte; os painéis, no clique
  seguinte.
- A futura ISO usa o mesmo `Makefile` (notas em `/nigor/docs/historico/ISO-NOTAS-2026-11-13.md`).

## O que já foi integrado

- **`nigor-security`** (`src/security/security_panel.cpp`, ~750 linhas):
  painel aberto pelo ícone CyberSafe da barra. Mostra estado do serviço,
  monitorização, os quatro motores, última análise, alertas recentes e
  métricas, e tem os botões "Atualizar" e "Abrir CyberSafe".
- Usa **só** o cliente oficial `cybersafe-nigor-status`, num processo filho com
  limite de 15 s, a cada 5 s enquanto o painel está aberto. Não lê credenciais,
  base de dados nem sockets do CyberSafe.
- **Nunca diz "protegido".** Com a monitorização desligada diz "O CyberSafe não
  está a proteger este computador"; com motores em falta diz "proteção
  incompleta"; no melhor caso diz "Monitorização ligada" e cita o estado que o
  CyberSafe indica.
- Estados de erro: cliente ausente, serviço sem resposta (saída ≠ 0 ou
  demasiado lento) e JSON ilegível ou de versão diferente de 1.
- O modelo (leitura do JSON e resumo) é puro e tem 22 verificações em
  `nigor-security --selftest`.

## Contrato usado (versão 1)

Campos lidos de `cybersafe-nigor-status`: `version`, `serviceRunning`,
`protection.enabled`, `protection.status`, `engines.{clamav,yara,hashDb,native}`,
`latestScan.{status,endedAt,filesAnalyzed,filesFailed,filesInconclusive,threatsFound}`,
`alerts[]` e `metrics.{cpuPercent,ramPercent}`. Valores de estado conhecidos
são traduzidos (`active` → "ativo", `unavailable` → "indisponível",
`critical` → "crítico"…); os desconhecidos aparecem tal como vêm.

## O que falta do lado do CyberSafe

1. **Formato dos alertas.** `alerts` veio sempre vazio; o painel usa o primeiro
   de `message`, `title`, `description` ou `type`. Precisamos do esquema
   (texto, gravidade, data, identificador) para os mostrar bem e, mais tarde,
   como notificações.
2. **Erros em JSON** com motivo (`service-unavailable`, `credential-missing`,
   `consent-required`, `path-not-absolute`…). Hoje todas as falhas dão o mesmo
   texto e saída 1; por exemplo, sem a credencial (outro `XDG_CONFIG_HOME`) o
   painel só pode dizer "sem resposta".
3. **Falha rápida** quando o serviço não existe (hoje ~5 s) ou uma opção
   `--timeout`.
4. **Motivo dos inconclusivos** em `latestScan` (`inconclusiveByReason`,
   `inconclusiveByEngine`), para a interface explicar "motores indisponíveis"
   sem ler ficheiros internos.
5. **Mensagens por motor** (porque está indisponível e como corrigir), para o
   painel poder guiar o utilizador.
6. **Permissões** de `~/.cybersafe-linux-lite` (hoje 755/644, legível por outros
   utilizadores) e `StartupWMClass=CyberSafe` no `.desktop` — detalhes no
   relatório do primeiro teste.
7. **Análise e cancelamento** (`scan --consent`, `cancel --consent`) ficam para
   a próxima fase: precisam de um seletor de ficheiros e de um ecrã de
   confirmação, que o NigorOS ainda não tem.

## Onde criar o Nigor Security Center

`src/security/` já existe com o painel. O Security Center completo pode crescer
aí como `nigor-security-center`, reaproveitando o modelo (`Reading`, `parse`,
`summarize`) do painel — de preferência movendo-o para um cabeçalho
`src/security/cybersafe_model.h` — e abrindo-se a partir do botão
"Abrir CyberSafe" ou de uma entrada própria no menu e nas Definições.
