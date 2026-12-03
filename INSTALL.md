# Instalação

> A ISO disponível é **experimental**. Experimenta primeiro numa máquina virtual ou
> numa sessão live; faz cópia de segurança dos teus dados antes de instalar.

## 1. Descarregar e verificar

1. Em **Releases**, descarrega o ficheiro `.iso` e o `SHA256SUMS`.
2. Verifica a integridade:
   ```bash
   sha256sum -c SHA256SUMS
   ```
   Tem de dizer `OK`. Se não disser, não uses o ficheiro.

## 2. Criar a pen USB

Linux (substitui `/dev/sdX` pelo dispositivo da pen; **apaga tudo o que lá estiver**):
```bash
sudo dd if=NigorOS.iso of=/dev/sdX bs=4M status=progress oflag=sync
```
No Windows: Rufus ou balenaEtcher, em modo imagem DD.

## 3. Arrancar e instalar

1. Arranca pela pen (UEFI). Entra na sessão live do NigorOS.
2. Usa o atalho **Instalar** no ambiente de trabalho e segue os passos.

O instalador da ISO experimental **não foi re-testado** em dezembro de 2026.

## 4. A partir do código (num Arch existente)

```bash
make OUT=build && make OUT=build check
```
Os componentes instalam-se em `/nigor` (ver `tools/instalar-recuperacao.sh`, que
guarda as versões anteriores em `*.pre-recuperacao` e tem `tools/reverter-recuperacao.sh`).


Para aplicar os binários e os recursos Red Velvet já compilados, usa um terminal com autenticação administrativa.

```bash
sudo ./tools/instalar-red-velvet.sh --sistema
```

O instalador preserva o binário substituído em `.anterior` e os recursos substituídos em `.pre-red-velvet`. A versão nova dos componentes de sessão entra no próximo login. Para instalar só os recursos gráficos na conta atual, usa `./tools/instalar-red-velvet.sh --utilizador`.
