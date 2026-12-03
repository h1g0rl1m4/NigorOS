# Referências do NigorOS — investigação técnica (2 de dezembro de 2026)

**Arquitetura do NigorOS:** C++20 com Xlib, Xft e XRender, sem toolkit. Há um
compositor, o **picom** v13, e um efeito próprio de arrasto em OpenGL
(`nigor-wobbly`). Cada componente é um processo pequeno: barra, menu, WM,
painéis, notificações, bloqueio. As animações estão em código C++ em cada
componente (tokens em `src/ui/appearance.h`); o picom anima a abertura e o fecho
das janelas.

Daí resulta a regra de compatibilidade: **nada de React, Tailwind, GSAP,
Three.js ou WebGL dentro da interface nativa.** Das bibliotecas web aproveita-se a
técnica (a matemática), reimplementada em C++, ou só a ideia de design.

### Método

- **Licença, atividade, linguagem:** API pública do GitHub (`api.github.com/repos/...`),
  2/12/2026. As licenças «NOASSERTION» foram lidas no próprio ficheiro `LICENSE`.
- **Técnica dos repositórios de Liquid Glass:** clone superficial e procura no código
  (`feDisplacementMap`, `backdrop-filter`, WebGL/GLSL, Snell/IOR, Fresnel, dispersão, SDF).
- **Sites:** lidos com um leitor web; a página da Apple foi lida no navegador integrado
  (é desenhada por JavaScript). Os que falharam estão marcados e **não foram analisados**.

### Classificação

| Classe | Significado |
|---|---|
| IMPLEMENTAR | Aplicação concreta no NigorOS |
| ADAPTAR | Aproveitar a técnica com implementação própria |
| INSPIRAÇÃO | Só ideias de design |
| NÃO UTILIZAR | Sem valor suficiente ou incompatível |

## 1. Liquid Glass e efeitos

| Referência | O que faz / tecnologia | Refração verdadeira? (prova no código) | Licença · atividade | Aplicação no NigorOS | Classe |
|---|---|---|---|---|---|
| [liquidglass.dev](https://liquidglass.dev/) | Componentes web (barra, dock, toasts, switches, lente); SVG `feDisplacementMap`, sem dependências | Sim (deslocamento SVG do fundo) | MIT (página) | Ideias de microinteração: polegar do switch que «achata» ao premir, toast que cai com mola | INSPIRAÇÃO |
| [gentpan/liquidglass](https://github.com/gentpan/liquidglass) | Web components refrativos; deslocamento SVG + `backdrop-filter`, WebGL como alternativa | **Sim**: `ior: 1.5`, atributos `refraction/bezel/curvature/chroma/specular` | MIT · 11/11/2026 | Confirmou os parâmetros do `liquid.h` (IOR 1,5, rebordo, curvatura, croma, especular) | ADAPTAR |
| [nordify/css-liquid-glass](https://github.com/nordify/css-liquid-glass) | Refração da página viva com filtro SVG de deslocamento | **Sim**: `const IOR = 1.5`, «Snell's law; null means total internal reflection», Fresnel | MIT · 9/11/2026 | Tratamento da reflexão interna total: o `liquid.h` limita o raio rasante (`t ≥ 0,25 px`) | ADAPTAR |
| [Neeeek/liquid-glass-studio](https://github.com/Neeeek/liquid-glass-studio) | Estúdio para afinar o efeito; presets «Apple (subtle)»: refração 0,4, desfoque 2, aberração 0,15, rebordo 13 | Sim (deslocamento + aberração cromática); sem Snell explícito | MIT · 23/6/2026 | Presets nomeados por material, como os `Material::*` do `liquid.h` | INSPIRAÇÃO |
| [archisvaze/liquid-glass](https://github.com/archisvaze/liquid-glass) | Demo iOS 26 em HTML; shader com `uIOR` | Sim (shader com IOR ajustável) | MIT · 10/11/2026 | Só demonstração | INSPIRAÇÃO |
| [tomagranate/liquid-glass](https://github.com/tomagranate/liquid-glass) | Efeito com um único `feDisplacementMap` | **Não lê o fundo**: o README diz «nothing is sampled from underneath the glass» (deforma o próprio conteúdo); WebGL só para canvas/vídeo | MIT · 30/8/2026 | Contraexemplo: é o que **não** queremos (deformar texto e ícones) | NÃO UTILIZAR |
| [VII-Cae/hyalite](https://github.com/VII-Cae/hyalite--liquid-glass) | Mapas de lente por SDF + deslocamento SVG + `backdrop-filter`; «Refraction profile (Snell's law): a slab of thickness T0 under a bevel» | **Sim, a mais completa**: SDF, Snell, dispersão por canal, Fresnel | MIT · 11/9/2026 | Mesma arquitetura do `liquid.h`: SDF do retângulo arredondado → normal → Snell → desvio, dispersão R/B | ADAPTAR (feito) |
| [micku7zu/vanilla-tilt.js](https://github.com/micku7zu/vanilla-tilt.js) | Inclinação 3D suave pelo ponteiro (JS) | — | MIT · 1/3/2024 (sem commits há 21 meses) | Brilho do rebordo que segue o ponteiro (feito no menu e na barra); inclinação 3D de cartões fica proposta | ADAPTAR (parcial) |
| [tsparticles/tsparticles](https://github.com/tsparticles/tsparticles) | Motor de partículas TypeScript | — | MIT · 2/12/2026 | A ideia de partículas discretas com densidade configurável; feito em C++ (bloqueio, 22 pontos, 15 fps, <0,1 % CPU) | ADAPTAR (feito) |
| [Codrops/FullscreenClipEffect](https://github.com/Codrops/FullscreenClipEffect) | Animações `clip-path` de imagem para grelha | — | MIT · 14/3/2023 | Transição «abrir em ecrã inteiro a partir do cartão» para a vista geral | INSPIRAÇÃO |
| [pbakaus/impeccable](https://github.com/pbakaus/impeccable) | «Design vocabulary for your coding agent» (crítica, polimento) | — | Apache-2.0 · 2/12/2026 | CLI instalada em `~/.impeccable`, **não existe como skill nesta sessão**; não foi usada | INSPIRAÇÃO |

**Conclusão técnica.** Só há refração verdadeira quando o **fundo real** é lido e
deslocado pela normal da superfície: SDF → normal → lei de Snell → mapa de
deslocamento. `backdrop-filter` sozinho só desfoca, não refrata (MDN: só blur,
brightness, contrast, drop-shadow, grayscale, hue-rotate, invert, opacity, sepia,
saturate). No NigorOS o shader de janela do picom **não lê o fundo** (picom.app:
a única textura é `tex`, a da própria janela; o `xrender` nem suporta shaders).
Por isso a implementação é própria, em CPU: `src/ui/liquid.h` captura o fundo
(ecrã ou papel de parede) e aplica SDF + Snell + dispersão + Fresnel + luz.

## 2. Componentes, interface e animações

| Referência | Lido? | O que é | Detalhe útil | Licença | Classe |
|---|---|---|---|---|---|
| [ui.21st.dev](https://ui.21st.dev/) | quase vazio (JS) | Página de criador do 21st | — | não indicada | NÃO UTILIZAR (sem conteúdo lido) |
| [rareui.com](https://www.rareui.com/) | **falhou: HTTP 429** | — | não analisado | — | — |
| [atroposjs.com](https://atroposjs.com/) | sim | Parallax 3D ao passar o rato, 2 KB | Cartões em camadas (fundo, logótipo, fita) que se movem a velocidades diferentes | MIT | INSPIRAÇÃO (cartões da vista geral) |
| [swiperjs.com](https://www.swiperjs.com/) | **falhou: DNS (ENOTFOUND)** | — | não analisado | — | — |
| [gsap.com](https://gsap.com/) | sim | Biblioteca JS de animação (ScrollTrigger, Flip, CustomEase) | Curvas personalizadas; «Flip» (animar entre dois estados de layout) | página: «All rights reserved» | INSPIRAÇÃO (curvas próprias em `appearance.h`) |
| [particles.js.org](https://particles.js.org/) | sim | Documentação do tsParticles | Efeitos pesados só com Start/Pause explícitos | MIT | ADAPTAR (pausar partículas quando não visíveis) |
| [threejs.org](https://threejs.org/) | sim | WebGL 3D | — | não indicada na página | NÃO UTILIZAR (nativo usa OpenGL direto, como o `nigor-wobbly`) |
| [reactbits.dev](https://www.reactbits.dev/) | sim (curto) | Componentes React animados | Sem números | não indicada | INSPIRAÇÃO |
| [magicui.design](https://magicui.design/) | sim | 150+ componentes React/Tailwind/Motion | Sem números | «free and open-source» (licença sem nome) | INSPIRAÇÃO |
| [ui.aceternity.com](https://ui.aceternity.com/) | sim | 118+ componentes, «accessible micro-interactions» | Sem números | «Free for any React or Next.js project» | INSPIRAÇÃO |
| [motion-primitives.com](https://motion-primitives.com/) | **falhou: HTTP 403** | — | não analisado | — | — |
| [Apple HIG — Materials](https://developer.apple.com/design/human-interface-guidelines/materials) | sim (navegador integrado) | Regras do Liquid Glass | Vidro só na camada funcional; *regular* para texto, *clear* sobre media com escurecimento de 35 % se o fundo for claro; materiais espessos = mais contraste; sliders/toggles ganham vidro só quando ativos | — | **IMPLEMENTAR** (mapa de materiais) |
| [web.dev — Web Vitals](https://web.dev/articles/vitals) | sim | Limites de experiência | INP ≤ 200 ms (resposta a interação); LCP ≤ 2,5 s; CLS ≤ 0,1 | — | **IMPLEMENTAR** como meta: menu responde < 200 ms |
| [MDN backdrop-filter](https://developer.mozilla.org/en-US/docs/Web/CSS/Reference/Properties/backdrop-filter) | sim | Filtros sobre o fundo | Não refrata (só filtros de cor/desfoque; `url()` para SVG) | CC | Prova de que blur ≠ refração |
| [MDN View Transitions](https://developer.mozilla.org/en-US/docs/Web/API/View_Transition_API/Using) | sim | Transições entre estados | Instantâneo antigo/novo com cross-fade; exemplos 0,4–0,5 s; saltada se a página estiver escondida | CC | ADAPTAR (transições de página nas Definições: proposta) |
| [vercel-labs/web-interface-guidelines](https://github.com/vercel-labs/web-interface-guidelines) | sim | Regras de interface | Alvo ≥ 24 px (44 px tátil); foco visível e nunca tapado; animar só posição/opacidade; respeitar «reduzir movimento»; indicador de carregamento só após 150–300 ms e visível ≥ 300–500 ms | MIT · 5/10/2026 | **IMPLEMENTAR** (regras aplicadas: movimento reduzido, animações só de posição e lente) |

## 3. Multimédia

| Referência | Tecnologia | Licença · atividade | O que ensina / fornece | Classe |
|---|---|---|---|---|
| [jellyfin/jellyfin](https://github.com/jellyfin/jellyfin) | Servidor C# | GPL-2.0 · 1/12/2026 | Servidor de biblioteca multimédia; **não entra no sistema base** (serviço pesado) | INSPIRAÇÃO (organização de biblioteca) |
| [jellyfin/jellyfin-web](https://github.com/jellyfin/jellyfin-web) | Cliente web JS | GPL-2.0 · 2/12/2026 | Grelhas de capas, «continuar a ver», pré-visualizações | INSPIRAÇÃO |
| [Stremio/stremio-web](https://github.com/Stremio/stremio-web) | TypeScript | GPL-2.0 · 2/12/2026 | Catálogos por add-ons, navegação por cartões | INSPIRAÇÃO |
| [Stremio/stremio-addon-sdk](https://github.com/Stremio/stremio-addon-sdk) | Node.js | MIT · 1/11/2026 | Modelo de catálogos por extensões | NÃO UTILIZAR (sistema base) |
| [seerr-team/seerr](https://github.com/seerr-team/seerr) | TypeScript | MIT · 2/12/2026 | Pedidos de conteúdo para Jellyfin/Plex | NÃO UTILIZAR |
| [videojs/video.js](https://github.com/videojs/video.js) | TS (v10) | LICENSE: «Copyright 2025-present Video.js contributors» (Apache-2.0 no ficheiro) · 2/12/2026 | Controlos de reprodução acessíveis | INSPIRAÇÃO (controlos da Activity Bar) |
| [video-dev/hls.js](https://github.com/video-dev/hls.js) | TS (MSE) | LICENSE: Dailymotion (Apache-2.0) · 2/12/2026 | HLS no navegador; no nativo o FFmpeg/mpv já tratam HLS | NÃO UTILIZAR |
| [shaka-project/shaka-player](https://github.com/shaka-project/shaka-player) | JS | Apache-2.0 · 2/12/2026 | DASH/HLS no navegador | NÃO UTILIZAR |
| [Dash-Industry-Forum/dash.js](https://github.com/Dash-Industry-Forum/dash.js) | JS | BSD (LICENSE.md) · 2/12/2026 | Cliente DASH de referência | NÃO UTILIZAR |
| [muxinc/media-chrome](https://github.com/muxinc/media-chrome) | Web components | MIT · 12/11/2026 | Barra de controlos composta por peças (play, tempo, volume) | INSPIRAÇÃO |
| [sampotts/plyr](https://github.com/sampotts/plyr) | JS | MIT · **descontinuado** (só correções de segurança) | — | NÃO UTILIZAR |
| [vidstack/player](https://github.com/vidstack/player) | TS | MIT · **descontinuado** (só segurança até 01/2028) | — | NÃO UTILIZAR |
| [FFmpeg/FFmpeg](https://github.com/FFmpeg/FFmpeg) | C | LGPL/GPL (LICENSE.md) · 2/12/2026 | **Já instalado** e já usado nos ensaios (capturas, medição das animações); base certa para miniaturas de vídeo no explorador | **IMPLEMENTAR** (miniaturas: proposta) |
| [n0rtx/CinemaCatalog](https://github.com/n0rtx/CinemaCatalog) | C# | MIT · 5/9/2026 · 1 estrela | Catálogo simples | NÃO UTILIZAR |
| [iamnabink/Freeplix](https://github.com/iamnabink/Freeplix) | Flutter/Dart | MIT · 29/11/2026 · 5 estrelas | Descoberta de filmes | INSPIRAÇÃO |

**Decisão:** nenhum servidor ou aplicação de streaming entra no sistema base. A
reprodução nativa existe (mpv/FFmpeg instalados); a Activity Bar controla qualquer
leitor por MPRIS. Uma futura aplicação multimédia nativa usaria FFmpeg (libav*)
para miniaturas e a organização em grelha de capas do Jellyfin como inspiração.

## 4. Skills e metodologias

| Skill | Disponível nesta sessão? | Uso |
|---|---|---|
| Impeccable | **Não** como skill (CLI em `~/.impeccable`) | não usada |
| Apple Design Principles | **Não** | não usada; a página HIG «Materials» foi lida diretamente |
| UI/UX Pro Max | Sim (`ui-ux-pro-max:*`) | não consultada nesta passagem |
| Frontend Design | **Não** | — |
| Humanizer | **Não** | — |
| Writing Plans | Sim (`superpowers:writing-plans`) | não consultada (o plano está na lista de tarefas) |
| Verification Before Completion | Sim | **consultada e aplicada**: nenhuma conclusão sem prova (testes, medições) |
| Frontend Motion 3D | **Não** | — |
| liquid-glass-web | **Não existe** (só o repositório gentpan/liquidglass, analisado acima) | — |

## 5. Outras referências desta sessão

| Referência | Resultado |
|---|---|
| LunariaOS (site, 11 vídeos, imagem do repositório) | ver `docs/research/lunariaos/LUNARIA-BENCHMARK.md`; durações medidas das animações |
| Windows 11 (barra, Snipping Tool, bloqueio) | lidas; regras de auto-ocultar, «mostrar ambiente de trabalho», modos de captura |
| COSMIC / Pop!_OS | lidas; launcher com prefixos (`=` calculadora, `find`), Super+setas, sobreposição de áreas de trabalho |
| KDE Discover / Dolphin | lidas; separadores, vista dividida, painel de informação, lixo com limite |
| picom.app | lida; animações nativas (usadas), shaders só no glx e sem acesso ao fundo |
| WineHQ | **falhou: HTTP 403** |
| Bottles / base de dados | **só o título** (JS); não analisado |
| Arch Wiki (Plymouth, Display manager) | **bloqueado** por proteção anti-bot (Anubis), que não foi contornada |
| Claude Code — permissões | lidas; proposta em `docs/historico/AUTENTICACAO-2026-12-02.md` |

## 6. Prioridades e o que foi implementado

| Prioridade | Melhoria | Origem | Estado |
|---|---|---|---|
| 1 | Tecla Super / menu / barra: máquina de estados, instância única, toggle | Windows 11, missão | **Implementado e ensaiado** (18/18 no Xephyr) |
| 2 | Barra não se esconde com o menu, aparece quando o menu abre | recuperação 18/11 | **Implementado e ensaiado** |
| 3 | Refração real (SDF + Snell + dispersão + Fresnel) | hyalite, gentpan, nordify | **Implementado** (`liquid.h`, testes de física) |
| 4 | Materiais com nome (Clear/Regular/Thick/Control/Notification) | Apple HIG | **Implementado** (barra Clear, menu Regular, bloqueio Thick) |
| 5 | Tokens de movimento + «reduzir movimento»/desligar | Vercel, web.dev, LunariaOS medido | **Implementado** (`appearance.h`; menu e bloqueio respeitam) |
| 6 | Animações de janelas pelo compositor (sem 2.º compositor) | picom.app | **Configurado** (picom `appear/disappear`), validado sem erros |
| 7 | Partículas discretas, pausadas com movimento reduzido | tsParticles | **Implementado** no ecrã de bloqueio |
| 8 | Brilho que segue o ponteiro | vanilla-tilt | **Implementado** (menu, barra) |
| 9 | Cartões com profundidade/parallax na vista geral e Alt+Tab | Atropos, Codrops | Proposto |
| 10 | Transições de página nas Definições | MDN View Transitions | Proposto |
| 11 | Miniaturas de vídeo no explorador (FFmpeg) | FFmpeg | Proposto |
