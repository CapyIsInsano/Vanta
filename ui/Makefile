# vanta-ui programs: vanta-wall, vanta-settings, vanta-popup, vanta-osd
PREFIX ?= /usr/local
CFLAGS ?= -O2 -pipe
CFLAGS += -Wall -Wextra -std=c11 -D_GNU_SOURCE -Wno-format-truncation
PKGS = wayland-client wayland-cursor xkbcommon fcft pixman-1
CFLAGS += $(shell pkg-config --cflags $(PKGS))
LDLIBS += $(shell pkg-config --libs $(PKGS)) -lm

WAYLAND_PROTOCOLS = $(shell pkg-config --variable=pkgdatadir wayland-protocols)
WAYLAND_SCANNER = $(shell pkg-config --variable=wayland_scanner wayland-scanner)

BINS = vanta-wall vanta-settings vanta-popup vanta-osd vanta-snip vanta-widgets
all: $(BINS)

xdg-shell-protocol.h:
	$(WAYLAND_SCANNER) client-header $(WAYLAND_PROTOCOLS)/stable/xdg-shell/xdg-shell.xml $@
xdg-shell-protocol.c:
	$(WAYLAND_SCANNER) private-code $(WAYLAND_PROTOCOLS)/stable/xdg-shell/xdg-shell.xml $@
viewporter-protocol.h:
	$(WAYLAND_SCANNER) client-header $(WAYLAND_PROTOCOLS)/stable/viewporter/viewporter.xml $@
viewporter-protocol.c:
	$(WAYLAND_SCANNER) private-code $(WAYLAND_PROTOCOLS)/stable/viewporter/viewporter.xml $@
wlr-layer-shell-unstable-v1-protocol.h:
	$(WAYLAND_SCANNER) client-header wlr-layer-shell-unstable-v1.xml $@
wlr-layer-shell-unstable-v1-protocol.c:
	$(WAYLAND_SCANNER) private-code wlr-layer-shell-unstable-v1.xml $@

PROTO_O = xdg-shell-protocol.o wlr-layer-shell-unstable-v1-protocol.o viewporter-protocol.o
ui.o: ui.c ui.h stb_image.h wlr-layer-shell-unstable-v1-protocol.h xdg-shell-protocol.h viewporter-protocol.h
wall.o: wall.c ui.h
settings.o: settings.c ui.h

vanta-wall: wall.o ui.o $(PROTO_O)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
vanta-settings: settings.o ui.o $(PROTO_O)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
vanta-popup: popup.o ui.o $(PROTO_O)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
popup.o: popup.c ui.h gpu_ids.h
vanta-osd: osd.o ui.o $(PROTO_O)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
osd.o: osd.c ui.h
vanta-snip: snip.o ui.o $(PROTO_O)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
snip.o: snip.c ui.h

vanta-widgets: widgets.o ui.o $(PROTO_O)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
widgets.o: widgets.c ui.h

install: all
	install -D -m0755 -t $(DESTDIR)$(PREFIX)/bin $(BINS)

clean:
	rm -f $(BINS) *.o *-protocol.[ch]

.PHONY: all install clean
