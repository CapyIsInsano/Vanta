# vanta-ui programs: vanta-wall, vanta-settings, vanta-popup, vanta-osd
PREFIX ?= /usr/local
CFLAGS ?= -O2 -pipe
CFLAGS += -Wall -Wextra -std=c11 -D_GNU_SOURCE -Wno-format-truncation
PKGS = wayland-client wayland-cursor xkbcommon fcft pixman-1
CFLAGS += $(shell pkg-config --cflags $(PKGS))
LDLIBS += $(shell pkg-config --libs $(PKGS)) -lm

WAYLAND_PROTOCOLS = $(shell pkg-config --variable=pkgdatadir wayland-protocols)
WAYLAND_SCANNER = $(shell pkg-config --variable=wayland_scanner wayland-scanner)

BINS = vanta-wall vanta-settings vanta-popup vanta-osd vanta-snip vanta-widgets vanta-menu vanta-modules vanta-clipboard vanta-calc vanta-overview vanta-distros vanta-outputs vanta-dpms vanta-snow
# la bandeja del sistema necesita libdbus-1; sin ella se omite
ifeq ($(shell pkg-config --exists dbus-1 && echo si),si)
BINS += vanta-tray vanta-tray-menu
DBUS_CFLAGS = $(shell pkg-config --cflags dbus-1)
DBUS_LIBS = $(shell pkg-config --libs dbus-1)
else
AVISO = aviso-dbus
endif
all: $(AVISO) $(BINS) distros.txt
aviso-dbus:
	@echo "aviso: falta dbus-1; se omite la bandeja del sistema (vanta-tray)" >&2

xdg-shell-protocol.h:
	$(WAYLAND_SCANNER) client-header $(WAYLAND_PROTOCOLS)/stable/xdg-shell/xdg-shell.xml $@
xdg-shell-protocol.c:
	$(WAYLAND_SCANNER) private-code $(WAYLAND_PROTOCOLS)/stable/xdg-shell/xdg-shell.xml $@
viewporter-protocol.h:
	$(WAYLAND_SCANNER) client-header $(WAYLAND_PROTOCOLS)/stable/viewporter/viewporter.xml $@
viewporter-protocol.c:
	$(WAYLAND_SCANNER) private-code $(WAYLAND_PROTOCOLS)/stable/viewporter/viewporter.xml $@
xdg-output-unstable-v1-protocol.h:
	$(WAYLAND_SCANNER) client-header $(WAYLAND_PROTOCOLS)/unstable/xdg-output/xdg-output-unstable-v1.xml $@
xdg-output-unstable-v1-protocol.c:
	$(WAYLAND_SCANNER) private-code $(WAYLAND_PROTOCOLS)/unstable/xdg-output/xdg-output-unstable-v1.xml $@
wlr-layer-shell-unstable-v1-protocol.h:
	$(WAYLAND_SCANNER) client-header wlr-layer-shell-unstable-v1.xml $@
wlr-layer-shell-unstable-v1-protocol.c:
	$(WAYLAND_SCANNER) private-code wlr-layer-shell-unstable-v1.xml $@

wlr-output-management-unstable-v1-protocol.h:
	$(WAYLAND_SCANNER) client-header wlr-output-management-unstable-v1.xml $@
wlr-output-management-unstable-v1-protocol.c:
	$(WAYLAND_SCANNER) private-code wlr-output-management-unstable-v1.xml $@

PROTO_O = xdg-shell-protocol.o wlr-layer-shell-unstable-v1-protocol.o viewporter-protocol.o xdg-output-unstable-v1-protocol.o
# forma del cursor puesta por el compositor; con wayland-protocols viejo se omite
SHAPE_XML = $(wildcard $(WAYLAND_PROTOCOLS)/staging/cursor-shape/cursor-shape-v1.xml)
ifneq ($(SHAPE_XML),)
CFLAGS += -DHAVE_CURSOR_SHAPE
PROTO_O += cursor-shape-v1-protocol.o tablet-protocol.o
ui.o draw.o controls.o util.o: cursor-shape-v1-protocol.h
endif
cursor-shape-v1-protocol.h:
	$(WAYLAND_SCANNER) client-header $(SHAPE_XML) $@
cursor-shape-v1-protocol.c:
	$(WAYLAND_SCANNER) private-code $(SHAPE_XML) $@
# cursor-shape nombra la tableta: su código hace falta para enlazar
TABLET_XML = $(firstword $(wildcard $(WAYLAND_PROTOCOLS)/stable/tablet/tablet-v2.xml \
	$(WAYLAND_PROTOCOLS)/unstable/tablet/tablet-unstable-v2.xml))
tablet-protocol.c:
	$(WAYLAND_SCANNER) private-code $(TABLET_XML) $@

# la biblioteca de las ventanas (ui.h); ui_priv.h es solo para estos cinco
UI_O = ui.o draw.o controls.o conf.o util.o
ui.o draw.o controls.o util.o: ui_priv.h ui.h wlr-layer-shell-unstable-v1-protocol.h viewporter-protocol.h xdg-output-unstable-v1-protocol.h
ui.o: xdg-shell-protocol.h
conf.o: ui.h
util.o: stb_image.h
wall.o: wall.c ui.h
SET_O = settings.o set_screens.o set_keys.o set_look.o set_deps.o set_credits.o
$(SET_O): set.h ui.h
set_credits.o: image.h

vanta-wall: wall.o $(UI_O) $(PROTO_O)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
vanta-settings: $(SET_O) image.o $(UI_O) $(PROTO_O)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
vanta-popup: popup.o sysmenu.o horizon.o events.o desk.o distromap.o png.o sysinfo.o image.o $(UI_O) $(PROTO_O)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
popup.o: popup.c ui.h sysmenu.h horizon.h
horizon.o: horizon.c horizon.h desk.h events.h ui.h
events.o: events.c events.h
sysmenu.o: sysmenu.c sysmenu.h distromap.h sysinfo.h ui.h
vanta-distros: distros.o distromap.o png.o sysinfo.o image.o $(UI_O) $(PROTO_O)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
distros.o: distros.c distromap.h sysinfo.h ui.h
distromap.o: distromap.c distromap.h image.h png.h sysinfo.h ui.h
png.o: png.c png.h
# las fichas de distros/info, juntas: así se abre un archivo y no cientos
distros.txt: $(wildcard ../distros/info/*.txt)
	cat ../distros/info/*.txt > $@
sysinfo.o: sysinfo.c sysinfo.h ui.h gpu_ids.h
vanta-osd: osd.o $(UI_O) $(PROTO_O)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
osd.o: osd.c ui.h
vanta-snip: snip.o $(UI_O) $(PROTO_O)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
snip.o: snip.c ui.h

vanta-widgets: widgets.o desk.o $(UI_O) $(PROTO_O)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
widgets.o: widgets.c desk.h ui.h
vanta-modules: modules.o desk.o $(UI_O) $(PROTO_O)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
modules.o: modules.c desk.h ui.h
vanta-clipboard: clip.o desk.o $(UI_O) $(PROTO_O)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
clip.o: clip.c desk.h ui.h
vanta-calc: calculator.o calc.o $(UI_O) $(PROTO_O)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
calculator.o: calculator.c calc.h ui.h
desk.o: desk.c desk.h ui.h

vanta-overview: overview.o apps.o image.o $(UI_O) $(PROTO_O)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
overview.o: overview.c apps.h ui.h
vanta-menu: menu.o apps.o image.o calc.o $(UI_O) $(PROTO_O)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
menu.o: menu.c apps.h calc.h ui.h
apps.o: apps.c apps.h image.h ui.h
image.o: image.c image.h stb_image.h nanosvg.h nanosvgrast.h
calc.o: calc.c calc.h

# vigía de monitores: sin ui.c, solo wayland-client (se queda toda la sesión)
vanta-outputs: LDLIBS = $(shell pkg-config --libs wayland-client)
vanta-outputs: outputs.o wlr-output-management-unstable-v1-protocol.o
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
outputs.o: outputs.c wlr-output-management-unstable-v1-protocol.h

# apaga o enciende las pantallas (vanta-idle): sin ui.c, solo wayland-client
wlr-output-power-management-unstable-v1-protocol.h:
	$(WAYLAND_SCANNER) client-header wlr-output-power-management-unstable-v1.xml $@
wlr-output-power-management-unstable-v1-protocol.c:
	$(WAYLAND_SCANNER) private-code wlr-output-power-management-unstable-v1.xml $@
vanta-dpms: LDLIBS = $(shell pkg-config --libs wayland-client)
vanta-dpms: dpms.o wlr-output-power-management-unstable-v1-protocol.o
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
dpms.o: dpms.c wlr-output-power-management-unstable-v1-protocol.h

# vanta-tray: demonio sin ui.c ni Wayland; su menú usa la biblioteca de ventanas
tray.o traymenu.o: CFLAGS += $(DBUS_CFLAGS)
tray.o: tray.c tray.h glyphs.h
traymenu.o: traymenu.c tray.h ui.h
vanta-tray: LDLIBS = $(DBUS_LIBS)
vanta-tray: tray.o
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
vanta-tray-menu: LDLIBS += $(DBUS_LIBS)
vanta-tray-menu: traymenu.o $(UI_O) $(PROTO_O)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

# nieve del tema navidad: sin ui.c (util.o solo por ui_shq, que usa conf.c)
vanta-snow: snow.o conf.o util.o xdg-shell-protocol.o wlr-layer-shell-unstable-v1-protocol.o viewporter-protocol.o
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
snow.o: snow.c ui.h wlr-layer-shell-unstable-v1-protocol.h viewporter-protocol.h

install: all
	install -D -m0755 -t "$(DESTDIR)$(PREFIX)/bin" $(BINS)
	install -D -m0644 distros.txt "$(DESTDIR)$(PREFIX)/share/vanta/distros/info.txt"
	install -D -m0644 -t "$(DESTDIR)$(PREFIX)/share/vanta/distros/logos" ../distros/logos/*.png

clean:
	rm -f $(BINS) vanta-tray vanta-tray-menu distros.txt *.o *-protocol.[ch]

.PHONY: all install clean
