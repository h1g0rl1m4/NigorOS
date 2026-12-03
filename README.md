<p align="center">
  <img src="share/branding/nigor-emblem-official.png" alt="Emblema do NigorOS" width="120">
</p>

<h1 align="center">NigorOS</h1>

<p align="center"><b>Uma distribuição Arch Linux com um ambiente de trabalho próprio, leve e coerente — identidade Red Velvet.</b></p>

> **Estado:** em desenvolvimento ativo, **sem versão estável**. A única ISO publicada
> (`1.0-pap-r16`, 3/11/2026) é experimental e **anterior** a quase tudo o que está descrito
> aqui. Ver [Estado do projeto](docs/PROJECT-STATUS.md).

## O que é

O NigorOS é uma distribuição baseada em Arch Linux com um ambiente gráfico escrito de raiz
em **C++20 sobre X11** (Xlib, Xft, XRender), sem GTK nem Qt na interface do sistema. Barra
de tarefas, menu Iniciar, gestor de janelas, painéis, notificações, ecrã de bloqueio,
Definições, explorador de ficheiros e centro de aplicações são programas pequenos e
independentes que partilham um sistema de design comum (`src/ui/`).

**Visão:** a leveza e o controlo do Linux com uma interface familiar, moderna e consistente
em todas as aplicações do sistema, e um consumo baixo de recursos.

## Capturas (reais, compiladas deste repositório)

| | |
|---|---|
| ![Sessão com menu e Activity Bar](capturas/readme/sessao.png) | ![Ficheiros com menu de contexto](capturas/readme/ficheiros.png) |
| Menu Iniciar e barra em Liquid Glass (lente), Activity Bar a tocar | Ficheiros: menu do clique direito sobre um ZIP |
| ![Centro de Aplicações](capturas/readme/aplicacoes.png) | ![Misturador de som](capturas/readme/som.png) |
| Centro de Aplicações (Arch e Flathub) | Misturador de som (modo demonstração) |

As capturas são de sessões de ensaio no Xephyr, com uma pasta pessoal de demonstração.

## Principais características

O estado de cada item está em [docs/PROJECT-STATUS.md](docs/PROJECT-STATUS.md). Aqui fica só
o que **funciona e foi ensaiado** (autotestes e Xephyr; parte também na sessão real):

- **Barra de tarefas** — janelas com ícones e pré-visualizações, auto-ocultar, relógio,
  rede, som, bateria, bandeja XEmbed, CyberSafe. Gota de vidro sob a janela ativa e luz que
  segue o ponteiro (Spotlight).
- **Activity Bar** — o que está a tocar (MPRIS): capa (local e da internet), anterior,
  play/pausa, seguinte.
- **Menu Iniciar e pesquisa (Index)** — aplicações, definições e ficheiros de toda a pasta
  pessoal; o índice atualiza-se sozinho (inotify).
- **Gestor de janelas** — molduras próprias, redimensionar em 8 zonas, snap (Super+setas),
  áreas de trabalho, ecrã inteiro para jogos, barras de título de vidro.
- **Liquid Glass** — lente limpa: refração só no bisel (perfil squircle, lei de Snell),
  dispersão de cor e brilho especular no rebordo; o tom só escurece o necessário para o
  texto manter contraste ≥ 4,5:1. Em toda a interface (barra, menu, painéis, notificações,
  aplicações). Ver as limitações.
- **Ficheiros** (`nigor-files`) — separadores, menu do clique direito, seleção múltipla,
  F2 no sítio, extrair (zip, 7z, tar.*, iso; rar pelo `unrar`), comprimir para ZIP,
  Ctrl+Z, «Abrir com…», arrastar para pastas e para outras aplicações, barra de progresso
  com cancelar.
- **Centro de Aplicações** (`nigor-appcenter`) — pesquisa no Arch e no Flathub.
- **Aplicações Windows** (`nigor-exe`) — cada `.exe`/`.msi` num prefixo Wine próprio, sem o
  disco `Z:` (o sistema não fica visível ao programa).
- **Ecrã de bloqueio**, **captura de ecrã** (região, janela, ecrã inteiro e editor),
  **notificações**, **Alt+Tab**, **misturador de som**, **painel de rede**, **Definições**.

## Arquitetura (resumo)

Cada componente é um executável X11 independente. Comunicam por **propriedades e seleções
X11** (átomos `_NIGOR_*`), por **D-Bus** (MPRIS, notificações, NetworkManager, PulseAudio) e
pelo ficheiro de definições `settings.conf` (com o aviso de alteração `_NIGOR_SETTINGS_CHANGED`).
O compositor é o **picom** (backend `glx`, com recurso a `xrender`). Detalhes em
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Tecnologias

C++20 · Xlib, Xft, XRender, XShape, Xrandr, XComposite · PAM · sd-bus · libpulse · libnm ·
zlib · libjpeg-turbo · picom. Scripts de sistema em POSIX sh. Sem dependências web na interface.

## Estrutura

| Pasta | Conteúdo |
|---|---|
| `src/` | código de cada componente (`src/bar`, `src/menu`, `src/wm`, …) e o sistema de design (`src/ui`) |
| `bin/` | scripts do sistema e os executáveis **sem fonte no repositório** (ver o estado) |
| `etc/nigor/` | configuração por omissão (`settings.conf`, `shortcuts.conf`, `picom.conf`) |
| `share/` | marca, papéis de parede, atalhos `.desktop` |
| `tools/` | instalar/reverter por fases, ensaios no Xephyr, medições |
| `third_party/cybersafe/` | adaptador do CyberSafe (MIT, do seu autor) |
| `docs/` | arquitetura, compilação, testes, lançamentos, estado; `docs/historico/` tem relatórios antigos |
| `capturas/` | capturas reais usadas na documentação |

## Requisitos de hardware

**Ainda não medidos** de forma sistemática. Desenvolvido num portátil x86_64 com GPU AMD,
ecrãs de 1920×1080 e 2560×1440. Medido em repouso na sessão real (3/12/2026): os componentes
do NigorOS somam cerca de 180 MB de RAM; o Xorg cerca de 110 MB e o picom cerca de 130 MB
(a maior parte são bibliotecas gráficas partilhadas). O backend `glx` do picom pede
OpenGL 3.3; sem isso, usa `xrender`.

## Compilar

```bash
make OUT=build          # compila tudo para build/
make OUT=build check    # autotestes (não abrem janelas)
```

Dependências (Arch): `base-devel libx11 libxft libxrender libxext libxrandr libxfixes
libxcomposite libxdamage libxtst pam libpulse libnm systemd-libs zlib libjpeg-turbo libarchive`.
Pormenores em [docs/BUILD.md](docs/BUILD.md).

## Testes

`make OUT=build check` corre 25 conjuntos de autotestes, sem ecrã. Os ensaios visuais correm
num Xephyr (`tools/ensaio-vidro.sh`). O guia [docs/TESTING.md](docs/TESTING.md) distingue o
que foi ensaiado onde (autotestes, Xephyr, sessão real, máquina virtual, ISO).

## Instalar e experimentar

- **Numa instalação NigorOS existente:** `sudo tools/instalar.sh COMPONENTE` (guarda a versão
  anterior em `*.anterior`). Ver [INSTALL.md](INSTALL.md).
- **ISO:** só a `1.0-pap-r16` experimental, em
  [Releases](https://github.com/h1g0rl1m4/NigorOS/releases). Uma ISO nova está planeada
  (ver [docs/RELEASE.md](docs/RELEASE.md)).

## Limitações conhecidas

- O menu Iniciar atualiza o Liquid Glass durante o movimento e quando o fundo muda.
  Definições, Ficheiros e Centro de Aplicações partilham esse caminho. A barra e outras
  superfícies ainda usam o papel de parede ou uma amostra na abertura, conforme o componente.
- A Dock dispõe de um estilo em cápsula e de uma barra tradicional. Os dois usam as mesmas
  aplicações e preferências, com intensidade de vidro e ampliação adequadas a cada estilo.
- Executáveis sem código-fonte no repositório: calculadora, `nigor-picker`,
  `nigor-theme-xsettings`, `nigor-welcome`, `nigor-intro-player`. O `nigor-hotkeys` tem
  fonte, mas o binário em uso tem funções que o fonte não tem.
- Por validar: instalações reais pelo Centro de Aplicações, som em uso prolongado, Wi-Fi
  real, arranque com Plymouth, instalador numa máquina virtual.

## Documentação

[Arquitetura](docs/ARCHITECTURE.md) · [Compilar](docs/BUILD.md) · [Testes](docs/TESTING.md) ·
[Lançamentos](docs/RELEASE.md) · [Estado](docs/PROJECT-STATUS.md) · [Roteiro](ROADMAP.md) ·
[Alterações](CHANGELOG.md) · [Instalar](INSTALL.md) · [Contribuir](CONTRIBUTING.md) ·
[Segurança](SECURITY.md) · [Histórico do redesenho](REDESIGN.md) · [Validação Red Velvet](docs/research/red-velvet/RESULTADOS.md)

## Componentes de terceiros

- **CyberSafe Assistant** (edição Nigor), MIT, de
  [MatrixChill/cybersafe-assistant](https://github.com/MatrixChill/cybersafe-assistant). O
  motor de segurança é do seu autor; o NigorOS só mostra o estado que ele confirma.
- **Spotlight** (gota e luz da barra): traduzido para C++ a partir do componente «Liquid Glass
  Spotlight Navigation» de Troy Lorents / AutomateFlows (MIT).
- Referências do vidro: [docs/RESEARCH-REFERENCES-NIGOROS.md](docs/RESEARCH-REFERENCES-NIGOROS.md).

## Licença

NigorOS é software livre sob a **GNU General Public License v3.0** ([LICENSE](LICENSE)).
O código em `third_party/cybersafe` mantém a sua licença MIT.
