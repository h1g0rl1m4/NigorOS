# Contribuir

Obrigado pelo interesse no NigorOS.

- **Problemas e sugestões:** abre uma *issue* com o que esperavas, o que aconteceu,
  os passos para reproduzir e, se possível, uma captura.
- **Código:** C++20 sobre Xlib/Xft/XRender, sem toolkits na interface do sistema.
  Cores, raios, espaçamentos, materiais e movimento vêm de `src/ui/`
  (`appearance.h`, `glass.h`, `liquid.h`); não uses valores soltos.
- **Antes de propor uma alteração:** `make OUT=build check` sem falhas. Para mudanças
  visuais, ensaia num X aninhado (Xephyr), nunca na tua sessão (ver `tools/ensaio-*.sh`),
  e junta capturas.
- **Texto da interface:** português de Portugal.
- **Desempenho:** mede antes e depois (`tools/medir-vidro.sh`); efeitos novos têm de
  respeitar o perfil «desempenho» e o «reduzir movimento».
