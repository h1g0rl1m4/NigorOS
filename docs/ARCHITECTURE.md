# Arquitetura do NigorOS

Os componentes C++20 ligam-se ao mesmo servidor X11. O gestor de janelas publica a área útil e as janelas ativas por EWMH. A barra usa esses dados para reagrupar aplicações e reserva a borda através de struts. As Definições guardam as preferências e emitem `_NIGOR_SETTINGS_CHANGED` na raiz. A Dock mantém as aplicações fixadas num ficheiro próprio, `dock.list`.

As cores e o movimento partem de [appearance.h](../src/ui/appearance.h). [text.h](../src/ui/text.h) abre Noto Sans via Xft, com alternativa bitmap. Os ícones Red Velvet têm SVG de origem em [share/icons](../share/icons/) e PNGs por tamanho para o descodificador nativo.

O picom continua responsável pela composição da sessão. O caminho dinâmico em [dynamic_glass.h](../src/ui/dynamic_glass.h) usa XComposite para ler pixmaps existentes e XDamage para saber quando a cena muda. XRender combina uma região auxiliar abaixo do painel, a meia resolução. A lente em C++ aplica desfoque, deslocamento e contraste nessa amostra. Sem compositor, a lente acompanha a geometria sobre o papel de parede. [Auditoria e decisões do vidro](research/red-velvet/FASE-0-AUDITORIA.md)
