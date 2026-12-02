<p align="center">
  <img src="share/branding/nigor-emblem-official.png" alt="Emblema do NigorOS" width="120">
</p>

<h1 align="center">NigorOS</h1>

<p align="center"><b>Um ambiente de trabalho próprio para Linux, leve e coerente — identidade Red Velvet.</b></p>

O NigorOS é uma distribuição baseada em Arch Linux com um ambiente de trabalho
escrito de raiz em **C++20 sobre X11** (Xlib, Xft, XRender), sem GTK nem Qt
na interface do sistema. Barra de tarefas, menu Iniciar, gestor de janelas,
painéis, notificações, ecrã de bloqueio e definições são programas pequenos
que partilham um único sistema de design (`src/ui/`).

> **Estado:** em desenvolvimento ativo. Não há versão estável. A ISO disponível
> é **experimental** e anterior às últimas melhorias (ver [Lançamentos](#lançamentos)).

## Capturas (reais, do código deste repositório)

| | |
|---|---|
| ![Liquid Glass com refração](capturas/liquid-grelha.png) | ![Ecrã de bloqueio](capturas/bloqueio-novo.png) |
| Menu e barra em Liquid Glass: o vidro refrata o fundo (a grelha dobra nos rebordos) | Ecrã de bloqueio: vidro espesso, estado real de rede e bateria |
| ![Menu aberto](capturas/p0-menu-aberto.png) | ![Bandeja](capturas/p0-bandeja-vazia.png) |
| Menu Iniciar aberto (a barra aparece e mantém-se) | Bandeja do sistema |

As capturas são de sessões de ensaio (Xephyr) com os binários compilados deste repositório.

## O que já funciona

- **Barra de tarefas**: janelas abertas com ícones, pré-visualizações, auto-ocultar,
  relógio, rede, som, bateria (só em portáteis), bandeja XEmbed, CyberSafe, vários monitores.
- **Activity Bar**: o que está a tocar (MPRIS), com play/pausa e seguinte.
- **Menu Iniciar**: fixados, todas as aplicações, pesquisa de aplicações, definições
  e ficheiros. Tecla Super abre e fecha. Uma só instância, com máquina de estados
  `CLOSED/OPENING/OPEN/CLOSING`. Fecha com Esc, clique fora ou ao abrir uma aplicação.
- **Gestor de janelas**: molduras próprias, redimensionamento em 8 zonas,
  snap como no Windows (Super+setas), áreas de trabalho, ecrã inteiro automático
  para jogos.
- **Liquid Glass**: refração real do fundo (perfil squircle, lei de Snell n = 1,5,
  dispersão cromática, Fresnel). Materiais `Clear`, `Regular`, `Thick`, `Control`,
  `Notification`. Opacidade calculada para o texto manter contraste ≥ 4,5:1.
- **Ecrã de bloqueio**: autenticação PAM, papel de parede desfocado, mostrar ou
  ocultar a palavra-passe, aviso de Caps Lock, partículas discretas.
- **Captura de ecrã** (`Print`, `Super+Shift+S`): região, janela, ecrã inteiro e editor.
- **Definições**: tema, cor, letra, material, perfil gráfico, acessibilidade (contraste).
- **Movimento**: tokens globais; modos normal, reduzido e desligado.
- **Desempenho**: compositor picom com backend `glx`. Medido: Xorg ~4 % de CPU em
  repouso, barra ~26 MB de RAM.

## Em desenvolvimento (ainda não disponível)

Pesquisa com indexação em segundo plano · capa do álbum e progresso na Activity Bar ·
explorador de ficheiros próprio (hoje: PCManFM) · centro de aplicações gráfico
(hoje: `nigor-apps` em terminal) · aplicações Windows com um clique (Wine) ·
arranque gráfico (Plymouth) · vidro nas notificações e controlos rápidos.
Ver [ROADMAP.md](ROADMAP.md).

## Tecnologias

C++20, Xlib, Xft, XRender, XShape, XComposite (efeito de arrasto em OpenGL),
PAM, sd-bus (MPRIS e notificações), libpulse, libnm. Compositor: picom.
Sem dependências web na interface nativa.

## Requisitos

Os requisitos mínimos **ainda não foram medidos** de forma sistemática.
Desenvolvido e testado num portátil x86_64 com GPU AMD (Xorg + modesetting/glamor),
com ecrãs de 1920×1080 e 2560×1440. O compositor precisa de OpenGL 3.3 para o
backend `glx`; sem isso, usa `xrender`.

## Instalação e ISO

Ver [INSTALL.md](INSTALL.md). As ISOs são publicadas em **Releases**, nunca no
repositório. Cada lançamento traz a soma SHA-256.

## Compilar

```bash
make OUT=build          # compila os componentes para build/
make OUT=build check    # autotestes (sem janelas)
```

Dependências de compilação (Arch): `base-devel libx11 libxft libxrender libxext libxrandr
libxfixes libxcomposite libxtst pam libpulse networkmanager systemd zlib`.

## Lançamentos

| Versão | Data | Estado |
|---|---|---|
| 1.0-pap-r16-ui-candidate | 3/11/2026 | experimental; anterior ao redesign de novembro/dezembro |

## Contribuir e segurança

[CONTRIBUTING.md](CONTRIBUTING.md) · [SECURITY.md](SECURITY.md) · [CHANGELOG.md](CHANGELOG.md)

## Componentes de terceiros

- **CyberSafe Assistant** (edição Nigor), MIT, de
  [MatrixChill/cybersafe-assistant](https://github.com/MatrixChill/cybersafe-assistant).
  O motor de segurança é do seu autor; o NigorOS só integra o estado.
- O vidro líquido foi escrito de raiz. As técnicas de referência estão em
  [`docs/RESEARCH-REFERENCES-NIGOROS.md`](docs/RESEARCH-REFERENCES-NIGOROS.md).

## Licença

NigorOS é software livre sob a **GNU General Public License v3.0** ([LICENSE](LICENSE)).
O código do CyberSafe em `third_party/cybersafe` mantém a sua licença MIT
([third_party/cybersafe/LICENSE](third_party/cybersafe/LICENSE)).
