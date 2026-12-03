# Testes

1. Corre `make OUT=build check`. O alvo propaga os códigos de erro dos autotestes.
2. Usa `tools/ensaio-vidro.sh /tmp/nigor.png liquid premium` para uma captura em Xephyr com o perfil de vidro. O quarto argumento permite escolher o tema.
3. Na validação gráfica, testa os dois estilos da barra, auto-hide, foco, restaurar, fixar, retirar, arrastar, os quatro lados e movimento desligado.
4. Para o vidro dinâmico, põe uma janela com cores contrastantes atrás do menu. Altera-a com o menu parado. Arrasta pelo topo do menu e captura durante o movimento com o botão premido. Compara regiões iguais nas coordenadas do painel, longe do brilho do ponteiro.
5. Regista separadamente a resolução, compositor, configuração, duração e métricas nos ensaios físicos e no Xephyr. Soma `utime` e `stime` em `/proc/PID/stat` e converte pelo `CLK_TCK`. Lê RSS em `/proc/PID/status`.

Consulta a [auditoria inicial](research/red-velvet/FASE-0-AUDITORIA.md) e o [relatório da Dock](FASE2-DOCK-RELATORIO.md) para ver os resultados e as condições.
