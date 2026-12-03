# Compilar no Arch

A lista de dependências atual está no [README](../README.md#compilar). O compilador deve suportar C++20. Instala as dependências no Arch com o gestor de pacotes habitual. A regeneração dos PNGs de ícones precisa de `rsvg-convert` do pacote `librsvg`.

```bash
make -j"$(nproc)" OUT=build
make OUT=build check
```

O build escreve em `build/`. Os binários e preferências em uso pertencem à instalação local. A [instalação a partir do código](../INSTALL.md#4-a-partir-do-código-num-arch-existente) aplica os ficheiros com cópia da versão anterior.
