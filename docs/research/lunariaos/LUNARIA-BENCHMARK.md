# LunariaOS — benchmark de design (recolha a 2 de dezembro de 2026)

**Credibilidade.** O próprio site avisa: «*Apps and animations are simulated*»
(secções Overview e Fluidity). A FAQ diz que as pré-visualizações são simuladas e
que a beta de desenvolvimento é esperada «around early 2027». Por isso tudo o que
se segue é **demonstração visual**. Nenhuma funcionalidade foi confirmada num
sistema real, porque não há sistema público para instalar.

## Recolha

- **Página:** `https://lunariaos.com/`, renderizada pelo Chromium sem interface e
  conduzida pelo CDP (`tools/cdp-capturas.py`). Capturas por secção a
  **1920×1080** e **1366×768**, em `screenshots/site-*.png`.
- **Vídeos de demonstração:** os 11 vídeos estão em `videos/`. Extraí folhas de
  contacto (1 imagem/s) e imagens aos 1, 3, 5 e 7 s, em `screenshots/frames/`.
- **Imagens:** `Eclipse1–3.svg` e `lunaria-preview.png` (repositório
  DimensionTeam), em `assets/`.
- **Direitos:** «© 2026 LunariaOS. All rights reserved». Este material é só
  referência local: o `.gitignore` desta pasta exclui `videos/`, `assets/` e
  `screenshots/` e nada disto entra na distribuição do NigorOS.

## Secções e o que demonstram

| Secção do site | Vídeo | Funcionalidade | Classificação |
|---|---|---|---|
| Introduction | `startanimation.mp4` | Animação de apresentação | demonstrada (simulada) |
| Overview «A new, unique design» | `newuniquedsg.mp4` | Explorador e janelas com cantos grandes e superfícies claras | demonstrada (simulada) |
| Fluidity «Unmatched fluidity» | `unmatchedfluidity.mp4` | Animações; o texto promete «keep your RAM and CPU usage sane» | descrita, não verificável |
| Experience: customização | `experience2.mp4` | Ecrã de bloqueio com **7 estilos de relógio** (pequeno, grande, vertical, por extenso «thirteen forty-five», data 07/26, condensado) | demonstrada (simulada) |
| Experience: wallpapers | `experience1.mp4` | Wallpapers «que se ajustam ao ambiente do PC» | descrita, não verificável |
| Experience: animações | `experience3.mp4` | Animações de componentes | demonstrada (simulada) |
| Experience: multitarefa | `experience4.mp4` | «Manage your desktop with just a single keybind» | demonstrada (simulada) |
| Features: Index | `meetindex.mp4` | Campo «Search» que se expande numa grelha de apps com separadores (All Apps, Productivity, Developing, Multimedia, Games, Social) | demonstrada (simulada) |
| Features: Activity Bar | `multitask.mp4` (nome do ficheiro trocado no site) | Cápsulas na barra (multimédia com capa, Wi-Fi/bateria, data/hora) que se expandem num cartão com capa, título, artista, progresso 0:32/3:21 e controlos; **cor do cartão tirada da capa**; outras «atividades» (temporizador 8:42, «Connected to Pixel 10 Pro») | demonstrada (simulada) |
| Features: ecrã de bloqueio | `wallpapers.mp4` | Data e hora, avatar e nome, campo «Enter password» com olho e troca de utilizador, botões de energia e definições | demonstrada (simulada) |
| Features: Windows | `lunariawindows.mp4` | Duplo clique num `.exe`: «Package Installer — Would you like to install the application "Steam"?», «Source: Files», Install/Cancel. Site: «Wine isn't confirmed as the compatibility layer» | demonstrada (simulada); tecnologia **não confirmada pelo próprio site** |

## Animações medidas

Medição de diferença entre frames, 60 fps (`tools/medir-animacoes.py`;
resultado em `analysis/medicao-animacoes.txt`):

| Vídeo | Transições ≤ 1,5 s (mediana; mín–máx) |
|---|---|
| meetindex (Index) | 217 ms (133–800) |
| lunariawindows | 267 ms (67–967) |
| newuniquedsg | 250 ms (67–550) |
| experience1 / 3 / 4 | 433 / 350 / 383 ms |
| unmatchedfluidity | 425 ms (50–1183) |
| wallpapers (bloqueio) | 517 ms (300–1033) |
| multitask (Activity Bar) | 617 ms (233–1100) |
| experience2 (relógios) | 658 ms (450–867) |

No `script.js` do site, a curva de transição entre painéis é
`cubic-bezier(0.7, 0, 0.2, 1)` com `easeInOutCubic`.

**Aplicado ao NigorOS** (`src/ui/appearance.h`):
- rápido **140 ms**: abrir e fechar menus;
- base **220 ms**: painéis;
- lento **320 ms**: mudanças de contexto;
- curvas `easeOutCubic` a entrar, `easeInCubic` a sair e mola amortecida na lente do vidro;
- «reduzido» corta os tempos para metade, sem mola; «desligado» = 0.

## Linguagem visual observada

- Superfícies flutuantes com cantos muito arredondados (cartões, cápsulas, barra destacada da margem).
- Agrupamento em cápsulas na barra (estado do sistema, data, multimédia).
- Cartões em vidro escuro sobre fundos vivos; cor de destaque tirada do conteúdo (capa do álbum).
- Tipografia DM Sans (`fonts.googleapis.com`, `DM+Sans:wght@400;500;600;700`).

## O que o NigorOS adotou (identidade própria, Red Velvet)

| Padrão | Implementação NigorOS | Estado |
|---|---|---|
| Barra flutuante em cápsula | pílula de vidro líquido com margem e cantos de meia altura | feito |
| Activity Bar em cápsula | pílula MPRIS ao centro (título · artista, play/pausa, seguinte) | feito (sem capa nem progresso) |
| Index | pesquisa do menu: aplicações, Definições, ficheiros | parcial (sem índice em segundo plano nem separadores por categoria) |
| Bloqueio com relógio, avatar e olho | relógio, data, avatar com inicial, nome, olho (Tab), Caps Lock, rede e bateria, partículas | feito (estilos de relógio: proposto) |
| Instalar `.exe` com um diálogo | — | proposto (Wine instalado; ver relatório) |
