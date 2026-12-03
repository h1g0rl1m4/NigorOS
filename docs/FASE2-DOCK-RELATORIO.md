# Dock em duas cápsulas

3 de dezembro de 2026

A Dock do NigorOS tem uma cápsula de aplicações e outra de estado, com Liquid Glass, num processo X11 por monitor. A janela recortada com XShape deixa passar cliques no intervalo. O gestor de janelas usa a orientação e a espessura publicadas pela Dock para calcular a área útil.

## Implementado

- Dock nas quatro bordas, com alinhamento ao início, centro ou fim. As posições laterais usam ícones direitos e controlos de estado em coluna.
- Aplicações fixadas persistentes em `$XDG_CONFIG_HOME/nigor/dock.list` ou `~/.config/nigor/dock.list`. As janelas são agrupadas pela associação ao ficheiro `.desktop`, com recurso a `WM_CLASS`. A Dock tem uma lista adicional para ícones que já não cabem.
- Lançamento de aplicações fechadas pelo ficheiro `.desktop`, foco, minimização, restauro e alternância configurável dentro do grupo. Há um indicador de lançamento com limite de dez segundos.
- Ampliação com vizinhos, ícone central ancorado, nome sob o ponteiro, pré-visualização e indicador carmesim. O movimento reduzido diminui a ampliação. Sem compositor, a ampliação fica limitada a 1,15×.
- Menu de contexto, reordenação persistente, fixação por arrastamento do menu Iniciar e receção de ficheiros por XDND com validação do tipo MIME.
- Página **Dock** nas Definições, com posição, alinhamento, tamanho, ampliação, vizinhos, velocidade, nome, pré-visualizações e ação na aplicação ativa. A opção de movimento reutiliza a preferência global.

## Autotestes

`make OUT=build check` executou 25 conjuntos com zero falhas. A barra fez 103 verificações. A compilação emite avisos de descontinuação em `src/network/net_client.cpp` já presentes antes da alteração.

## Xephyr :2

- Com picom/XRender, verificaram-se as cápsulas, o menu de contexto, a remoção e gravação de uma aplicação fixada, a reordenação e a reserva EWMH à esquerda.
- Sem compositor, verificaram-se as quatro posições e reservas EWMH, o perfil sólido, a revelação automática na borda e a manutenção da Dock enquanto o menu Iniciar estava aberto.
- Verificaram-se o lançamento pelo ícone do XTerm, a minimização e o restauro em `WM_STATE`. O nome e a pré-visualização também foram abertos durante os ensaios.
- Uma aplicação de teste foi arrastada a partir do menu Iniciar. Por XDND, recebeu um ficheiro `text/plain` e rejeitou um PNG.
- As capturas estão em [capturas/dock-fase2](../capturas/dock-fase2/). O padrão de cores do ensaio serve para tornar visível a refração.

A medição do processo `nigor-bar` usou os contadores de CPU e RSS de `/proc`, num ecrã de 1280 × 800, com Liquid Glass, picom/XRender e XTerm aberto. O ponteiro percorreu 150 px à razão de um evento a cada 16 ms. A animação em curso é desenhada a intervalos mínimos de 40 ms.

| Ensaio | Duração | CPU de um núcleo | RSS |
|---|---:|---:|---:|
| Repouso | 10,00 s | 0,00 % | 25 684 kB |
| Varrimento da Dock | 9,97 s | 6,92 % | 25 684 kB |

Os valores da auditoria da Fase 0 foram recolhidos na sessão física a 1920 × 1080. A comparação direta com o Xephyr exigiria repetir a medição nas mesmas condições.

## Instalação e pendentes

A compilação está pronta. O terminal de execução tem `NoNewPrivs=1` e o `sudo` recusou executar o instalador. A inspeção de `/nigor/bin/nigor-bar` confirmou que a sessão física ainda usa a versão anterior.

Ficaram por verificar dois monitores físicos, a medição da nova Dock na sessão física e o arrastamento a partir de aplicações além do emissor XDND de teste. Na lateral, as ações multimédia estão disponíveis como botões compactos, sem a capa e o título da versão horizontal. A transição da largura total da cápsula e os materiais por componente pertencem aos pontos ainda pendentes do desenho.
