# NigorOS — compila os componentes cujo código-fonte foi verificado contra o
# binário instalado. Uso, a partir de /nigor (ou da cópia que vai para a ISO):
#   make            compila para bin/
#   make check      corre os self-tests (não abrem janelas)
#   make limpar     apaga as cópias de segurança (*~) antes de gerar a ISO
# Os restantes binários de bin/ (hotkeys, ...)
# NÃO são reconstruídos aqui: o fonte de alguns não corresponde ao binário.
CXX      ?= g++
CXXFLAGS ?= -std=c++20 -O2 -Wall -Wextra
OUT      ?= bin
X11      := -lX11 -lXext -lXrandr
# Texto (src/ui/text.h): Xft com recuo automático para fontes bitmap.
XFT_C    := $(shell pkg-config --cflags xft)
XFT_L    := $(shell pkg-config --libs xft)
UI       := $(wildcard src/ui/*.h)
NET      := src/network/net_client.cpp src/network/nm_adapter.cpp
# CyberSafe: adaptador oficial e proveniência em third_party/cybersafe.
CYBERSAFE := -Ithird_party/cybersafe/include -pthread
SEC_DEPS  := src/security/security_common.h third_party/cybersafe/include/cybersafe/nigor.hpp
BINS     := $(addprefix $(OUT)/nigor-,wm desktop login switcher bar settings wobbly network security security-center menu toast tray display osd notify lock clip teclado widgets power capture files appcenter mixer index-watch)

all: $(BINS)

$(OUT)/nigor-wm: src/wm/wm.cpp $(UI)
	$(CXX) $(CXXFLAGS) -Isrc/ui $(XFT_C) $< -o $@ $(X11) -lXfixes $(XFT_L)
$(OUT)/nigor-desktop: src/desktop/desktop.cpp $(UI)
	$(CXX) $(CXXFLAGS) -Isrc/ui $(XFT_C) $< -o $@ $(X11) $(XFT_L) -lXrender -lz
$(OUT)/nigor-login: src/login/main.cpp src/ui/appearance.h
	$(CXX) $(CXXFLAGS) -Isrc/ui $< -o $@ -lX11 -lpam
$(OUT)/nigor-switcher: src/switcher/switcher.cpp $(UI)
	$(CXX) $(CXXFLAGS) -Isrc/ui $(XFT_C) $< -o $@ $(X11) -lXrender $(XFT_L) -lXcomposite -lXdamage
$(OUT)/nigor-settings: src/settings/settings.cpp $(UI)
	$(CXX) $(CXXFLAGS) -Isrc/ui $(XFT_C) $< -o $@ $(X11) $(XFT_L) -lXrender -lXcomposite -lXdamage
$(OUT)/nigor-wobbly: src/wobbly/wobbly.cpp src/ui/appearance.h
	$(CXX) $(CXXFLAGS) -Isrc/ui $< -o $@ -lX11 -lXext -lXcomposite -lGL
$(OUT)/nigor-bar: src/bar/taskbar.cpp src/bar/dock.h $(NET) $(UI) $(wildcard src/network/*.h) $(SEC_DEPS)
	$(CXX) $(CXXFLAGS) -Isrc/ui -Isrc/network $(CYBERSAFE) $(XFT_C) $$(pkg-config --cflags libnm libpulse gio-2.0) \
	    src/bar/taskbar.cpp $(NET) -o $@ $$(pkg-config --libs libnm libpulse gio-2.0 zlib libsystemd libturbojpeg) $(X11) -lXrender $(XFT_L) -lXcomposite -lXdamage
# Painel de rede: o fonte reproduz o binário de 30/10 em texto e comportamento
# (não byte a byte: as opções de compilação originais não são conhecidas).
$(OUT)/nigor-network: src/network/network_panel.cpp $(NET) $(UI) $(wildcard src/network/*.h)
	$(CXX) $(CXXFLAGS) -Isrc/ui -Isrc/network $(XFT_C) $$(pkg-config --cflags libnm) \
	    src/network/network_panel.cpp $(NET) -o $@ $$(pkg-config --libs libnm zlib) $(X11) $(XFT_L) -lXcomposite -lXdamage -lXrender
# Painel CyberSafe da barra (cybersafe::AsyncPoller sobre cybersafe-nigor-status).
$(OUT)/nigor-security: src/security/security_panel.cpp $(SEC_DEPS) $(UI)
	$(CXX) $(CXXFLAGS) -Isrc/ui $(CYBERSAFE) $(XFT_C) $< -o $@ $(X11) $(XFT_L) -lXcomposite -lXdamage -lXrender
# Centro de Segurança (adaptado de third_party/cybersafe/reference/security_center.cpp).
$(OUT)/nigor-security-center: src/security/security_center.cpp $(SEC_DEPS) $(UI)
	$(CXX) $(CXXFLAGS) -Isrc/ui $(CYBERSAFE) $(XFT_C) $< -o $@ $(X11) $(XFT_L) -lz -lXcomposite -lXdamage -lXrender
# Aviso curto (usado pelo Ctrl+C do terminal).
$(OUT)/nigor-toast: src/toast/toast.cpp $(UI)
	$(CXX) $(CXXFLAGS) -Isrc/ui $(XFT_C) $< -o $@ $(X11) $(XFT_L) -lXcomposite -lXdamage -lXrender
# Indicador de volume/brilho das teclas do teclado.
$(OUT)/nigor-osd: src/osd/osd.cpp $(UI)
	$(CXX) $(CXXFLAGS) -Isrc/ui $(XFT_C) $< -o $@ $(X11) $(XFT_L) -lXcomposite -lXdamage -lXrender
# Servidor de notificações (org.freedesktop.Notifications, sd-bus).
$(OUT)/nigor-notify: src/notify/notify.cpp $(UI)
	$(CXX) $(CXXFLAGS) -Isrc/ui $(XFT_C) $< -o $@ $(X11) $(XFT_L) $$(pkg-config --libs libsystemd) -lXcomposite -lXdamage -lXrender -lz
# Ecrã de bloqueio (PAM).
$(OUT)/nigor-lock: src/lock/lock.cpp $(UI)
	$(CXX) $(CXXFLAGS) -Isrc/ui $(XFT_C) $< -o $@ $(X11) $(XFT_L) -lpam -lXrender -lz
# Histórico da área de transferência (Super+V).
$(OUT)/nigor-clip: src/clip/clip.cpp $(UI)
	$(CXX) $(CXXFLAGS) -Isrc/ui $(XFT_C) $< -o $@ $(X11) -lXfixes $(XFT_L) -lXcomposite -lXdamage -lXrender
# Teclado no ecrã (acessibilidade, XTest).
$(OUT)/nigor-teclado: src/teclado/teclado.cpp $(UI)
	$(CXX) $(CXXFLAGS) -Isrc/ui $(XFT_C) $< -o $@ $(X11) -lXtst $(XFT_L)
# Widgets do ambiente de trabalho.
$(OUT)/nigor-widgets: src/widgets/widgets.cpp $(UI)
	$(CXX) $(CXXFLAGS) -Isrc/ui $(XFT_C) $< -o $@ $(X11) $(XFT_L)
# Bandeja de sistema (programas em segundo plano, protocolo XEmbed).
$(OUT)/nigor-tray: src/tray/tray.cpp $(UI)
	$(CXX) $(CXXFLAGS) -Isrc/ui $(XFT_C) $< -o $@ $(X11) $(XFT_L) -lXcomposite -lXdamage -lXrender
# Baterias: portátil e dispositivos sem fios (painel da barra e avisos).
$(OUT)/nigor-power: src/power/power.cpp $(UI)
	$(CXX) $(CXXFLAGS) -Isrc/ui $(XFT_C) $< -o $@ $(X11) $(XFT_L) -lXcomposite -lXdamage -lXrender
# Menu Iniciar (pesquisa, fixados, todas as aplicações; ícones de src/ui/icon_image.h).
$(OUT)/nigor-menu: src/menu/menu.cpp $(UI)
	$(CXX) $(CXXFLAGS) -Isrc/ui $(XFT_C) $< -o $@ $(X11) $(XFT_L) -lz -lXrender -lXcomposite -lXdamage
# nigor-hotkeys continua fora: o binário instalado (16/10) tem o despachante de
# capturas (_NIGOR_SCREENSHOT_*) que o fonte não tem; reconstruí-lo seria perder isso.
# Captura de ecrã (sobreposição, seleção ajustável, editor; PNG escrito pelo
# próprio binário). Recuperado de 18/11 (só existia no repositório de publicação).
$(OUT)/nigor-capture: src/capture/capture.cpp
	$(CXX) $(CXXFLAGS) -pthread $< -o $@ $(X11) -lz
# Explorador de ficheiros (separadores, lixo via gio, copiar/colar com cp/mv sem shell).
$(OUT)/nigor-files: src/files/files.cpp $(UI)
	$(CXX) $(CXXFLAGS) -Isrc/ui $(XFT_C) $< -o $@ $(X11) $(XFT_L) -lXrender -lXcomposite -lXdamage -lz
# Centro de Aplicações (pacman via pkexec + Flatpak do utilizador; pesquisa em fios).
$(OUT)/nigor-appcenter: src/appcenter/appcenter.cpp $(UI)
	$(CXX) $(CXXFLAGS) -pthread -Isrc/ui $(XFT_C) $< -o $@ $(X11) $(XFT_L) -lXrender -lXcomposite -lXdamage
# Painel de som (Mixer Flow). Reconstruído a partir de src/mixer/frontend.cpp: o resultado é
# igual píxel a píxel ao binário de 30/10 (ensaio --demo no Xephyr, 2/12).
$(OUT)/nigor-mixer: src/mixer/frontend.cpp $(wildcard src/mixer/*.h) $(UI)
	$(CXX) $(CXXFLAGS) -Isrc/ui -Isrc/mixer $(XFT_C) $$(pkg-config --cflags libpulse) $< -o $@ $(XFT_L) $$(pkg-config --libs libpulse) -lX11 -lXext -lXrandr -lXcomposite -lXdamage -lXrender
# Index em tempo real: inotify sobre a pasta pessoal, refaz o índice 2 s depois de mudar.
$(OUT)/nigor-index-watch: src/index/watch.cpp
	$(CXX) $(CXXFLAGS) $< -o $@
# Modos do segundo ecrã (aplica com o xrandr).
$(OUT)/nigor-display: src/display/display.cpp $(UI)
	$(CXX) $(CXXFLAGS) -Isrc/ui $(XFT_C) $< -o $@ $(X11) $(XFT_L)

# Devolve o erro do autoteste mesmo quando só se mostra a última linha.
check: private SHELL := /bin/bash
check: private .SHELLFLAGS := -o pipefail -c
check: all
	$(OUT)/nigor-wm --selftest | tail -1
	$(OUT)/nigor-switcher --selftest | tail -1
	$(OUT)/nigor-bar --selftest | tail -1
	$(OUT)/nigor-wobbly --selftest | tail -1
	NIGOR_SETTINGS_TEST=1 $(OUT)/nigor-settings --selftest | tail -1
	$(OUT)/nigor-security --selftest | tail -1
	$(OUT)/nigor-security-center --selftest | tail -1
	$(OUT)/nigor-menu --selftest | tail -1
	$(OUT)/nigor-tray --selftest | tail -1
	$(OUT)/nigor-display --selftest | tail -1
	$(OUT)/nigor-osd --selftest | tail -1
	$(OUT)/nigor-notify --selftest | tail -1
	$(OUT)/nigor-lock --selftest | tail -1
	$(OUT)/nigor-clip --selftest | tail -1
	$(OUT)/nigor-teclado --selftest | tail -1
	$(OUT)/nigor-widgets --selftest | tail -1
	$(OUT)/nigor-power --selftest | tail -1
	bin/nigor-theme-sync --selftest | tail -1
	bin/nigor-user-dirs --selftest | tail -1
	bin/nigor-index --selftest | tail -1
	bin/nigor-exe --selftest | tail -1
	$(OUT)/nigor-capture --selftest | tail -1
	$(OUT)/nigor-files --selftest | tail -1
	$(OUT)/nigor-index-watch --selftest | tail -1
	$(OUT)/nigor-appcenter --selftest | tail -1

limpar:
	rm -f bin/*~ etc/nigor/*~

.PHONY: all check limpar
