# NigorOS — o que levar para a próxima ISO

Alterações feitas em 2026-11-13 diretamente em `/nigor`. Tudo o que está listado
já está no sítio; esta nota serve para não se perder nada ao gerar a ISO.

## Antes de gerar a ISO

1. `make check` em `/nigor` — recompila `nigor-wm`, `nigor-desktop`, `nigor-login`,
   `nigor-switcher`, `nigor-bar`, `nigor-settings` e `nigor-wobbly` a partir do fonte
   e corre os self-tests.
2. `make limpar` — apaga as cópias de segurança `*~` de `bin/` e `etc/nigor/`.
   Só depois de confirmar numa sessão real que as alterações funcionam.
3. Copiar `/nigor` inteiro para o `airootfs` do perfil da ISO.

## Pacotes de que estas alterações dependem

Todos já eram usados pelo sistema; confirmar que estão na lista de pacotes da ISO:
`libx11`, `libxext`, `libxrandr`, `libxrender`, `pam`, `libnm`, `libpulse`, `zlib`,
`xorg-xsetroot` (cursor), `picom` (miniaturas do Alt+Tab e janelas gelatina),
`libxcomposite` e `libglvnd`/`mesa` (janelas gelatina), `gcc` e `make` só para compilar.

## Ficheiros alterados

| Ficheiro | Alteração |
|---|---|
| `bin/nigor-usb-mount` | pens montadas sempre com `nosuid,nodev` |
| `bin/nigor-wallpaper-init` | wallpaper por defeito é `default.png` (era `.jpg`, que não existe) |
| `bin/nigor-install` | recusa passwords com caracteres fora de ASCII (o login gráfico não os aceita) |
| `bin/nigor-session-start` | define o cursor de seta no fundo do ecrã (`xsetroot -cursor_name left_ptr`); arranca o `nigor-wobbly` |
| `etc/nigor/shortcuts.conf` | `alt+Tab` e `shift+alt+Tab` chamam o `nigor-switcher` |
| `src/login/main.cpp` | utilizador por defeito `nigor` |
| `src/desktop/desktop.cpp` | abrir/eliminar ícones sem passar o nome do ficheiro pela shell |
| `src/wm/wm.cpp` | sem barra de título em apps que trazem a sua; anel invisível de redimensionar; janelas sobem quando a barra aparece; arrastar janela maximizada repõe o tamanho |
| `src/bar/taskbar.cpp` | auto-ocultar: aparece só no último pixel, esconde em 150 ms |
| `src/switcher/switcher.cpp` | **novo** — Alt+Tab com miniaturas (`bin/nigor-switcher`) |
| `src/wobbly/wobbly.cpp` | **novo** — janelas gelatina ao arrastar (`bin/nigor-wobbly`), desligado por omissão |
| `src/settings/settings.cpp` | interruptor "Janelas gelatina (wobbly)" em Definições > Janelas |
| `etc/nigor/settings.conf` | nova chave `[window_manager] wobbly=false` |
| `Makefile` | **novo** — compila os sete componentes acima |

## Por resolver

- `bin/nigor-hotkeys` não pode ser recompilado: `src/hotkeys/hotkeys.cpp` é uma
  reconstrução sem a captura de ecrã por região que o binário tem.
- Sem fonte: `nigor-calculator`, `nigor-picker`, `nigor-welcome`,
  `nigor-intro-player`, `nigor-theme-xsettings`.
- `/nigor` não tem controlo de versões (`git init` recomendado).
- A cópia em `~/NigorOS-publicacao/conteudo` é anterior a estas alterações.

## 2026-11-16 — segurança, notificações e sistema instalado

- **Pacotes a acrescentar à lista da ISO:** `libnotify` (notify-send), `polkit-gnome`,
  `nftables` (já vem com o Arch base), `systemd-libs` (sd-bus do `nigor-notify`).
- **Não incluir** o CyberSafe, o ClamAV nem o YARA: são opcionais (ver
  `docs/cybersafe/DISTRIBUICAO.md`). A integração Nigor esconde-se sem o pacote.
- **Retirar do sistema instalado as sobras da ISO live:** a unidade
  `etc-pacman.d-gnupg.mount` (tmpfs no porta-chaves do pacman — partia todas as
  instalações; ver `tools/corrigir-keyring.sh`) e o `livecd-alsa-unmuter.service`.
  O `nigor-install` deve apagá-los no alvo e correr `pacman-key --init` +
  `--populate archlinux` no disco.
- Novos: `nigor-notify` (arranca no `nigor-session-start`), `nigor-osd`,
  `nigor-firewall` (desligada por omissão).
