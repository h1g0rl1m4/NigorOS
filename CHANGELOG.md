# Alterações

Formato: versões por data; cada entrada diz o que foi **testado** e como.

## [Por lançar] — dezembro de 2026

### Recuperado
- Correções da barra de 18/11 que se tinham perdido: a barra não se esconde com o
  menu aberto, o emblema alterna o menu, sem bateria em secretárias, seta da bandeja.
- Ferramenta de captura de ecrã (`nigor-capture`) e respetivos atalhos.

### Novo
- Menu Iniciar com máquina de estados e instância única (Super abre e fecha; Esc,
  clique fora e abrir uma aplicação fecham). Ensaios no Xephyr: 19/19.
- O WM reserva a altura real da barra (`_NIGOR_BAR_RECT`).
- Liquid Glass com refração real (`src/ui/liquid.h`) e materiais com nome.
- Barra em pílula flutuante; Activity Bar (MPRIS).
- Ecrã de bloqueio novo (PAM inalterado): vidro, mostrar palavra-passe, Caps Lock,
  rede e bateria, partículas.
- Tokens de movimento globais (normal, reduzido, desligado); animações de janelas no picom.

### Corrigido
- Xorg a ~97 % de CPU em repouso: o picom passa a usar o backend `glx`
  (medido: Xorg ~4 %).
- A barra não se escondia com uma janela maximizada (o anel invisível do WM era
  tomado por um popup).
- Super+setas (snap) não funcionavam com a configuração do utilizador de 18/11.
- CyberSafe: «Proteção inativa» e «Estado não verificado» em vez de textos ambíguos.

## 1.0-pap-r16-ui-candidate — 3 de novembro de 2026
ISO experimental (barra «Flow», gestor de janelas reconstruído, rede e som).
Não validada como estável.
