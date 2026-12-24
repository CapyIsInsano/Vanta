#!/bin/sh
# Vanta installer (Gentoo, OpenRC). Idempotente: se puede correr de nuevo
# para actualizar.
set -eu

REPO_DIR=$(cd "$(dirname "$0")" && pwd)
PREFIX=${PREFIX:-/usr/local}
CONF_DIR=${XDG_CONFIG_HOME:-$HOME/.config}/vanta
PATH=$REPO_DIR/bin:$PATH   # los scripts se llaman entre sí

say() { printf '\033[1;35m::\033[0m %s\n' "$*"; }

# privilegios solo si no se puede escribir en PREFIX (así no quedan archivos
# de root en tu carpeta personal). Se mira la primera carpeta que ya exista.
writable() {
	d=$1
	while [ ! -e "$d" ]; do d=$(dirname "$d"); done
	[ -w "$d" ]
}
SUDO=
if ! writable "$PREFIX/bin" || ! writable "$PREFIX/share/vanta" || ! writable "$PREFIX/share/icons"; then
	if command -v sudo >/dev/null; then SUDO=sudo
	elif command -v doas >/dev/null; then SUDO=doas
	else
		say "No puedo escribir en $PREFIX y no encuentro sudo ni doas."
		say "Córrelo como root o elige una carpeta tuya: PREFIX=\$HOME/.local ./install.sh"
		exit 1
	fi
fi

# --- dependencias -------------------------------------------------------
missing=
for pc in wayland-client wayland-cursor wayland-protocols wayland-scanner xkbcommon fcft pixman-1; do
	pkg-config --exists "$pc" 2>/dev/null || missing="$missing $pc"
done
if [ -n "$missing" ]; then
	say "Faltan librerías:$missing"
	if command -v emerge >/dev/null; then
		say "Instálalas con: sudo emerge -av dev-libs/wayland dev-util/wayland-scanner dev-libs/wayland-protocols media-libs/fcft x11-libs/pixman x11-libs/libxkbcommon"
	else
		say "Instálalas con el gestor de paquetes de tu distro (nombres en DEPENDENCIAS.md)."
	fi
	exit 1
fi
for bin in wpctl swaybg wl-copy wlr-randr; do
	command -v "$bin" >/dev/null || say "Aviso: no encuentro '$bin' (se usa en la barra)."
done
if ! command -v wtype >/dev/null; then
	if command -v emerge >/dev/null; then
		say "Opcional: 'sudo emerge gui-apps/wtype' para cambiar de tag con clic (dwl sin parche ipc)."
	else
		say "Opcional: instala wtype para cambiar de tag con clic (dwl sin parche ipc)."
	fi
fi
opt= names=
for pair in mako:gui-apps/mako grim:gui-apps/grim slurp:gui-apps/slurp brightnessctl:app-misc/brightnessctl \
	swaylock:gui-apps/swaylock playerctl:media-sound/playerctl mpvpaper:gui-apps/mpvpaper ffmpeg:media-video/ffmpeg ddcutil:app-misc/ddcutil \
	swayidle:gui-apps/swayidle wlsunset:gui-apps/wlsunset; do
	command -v "${pair%%:*}" >/dev/null || { opt="$opt ${pair#*:}"; names="$names ${pair%%:*}"; }
done
if [ -n "$opt" ]; then
	what="Opcional (notificaciones, capturas, brillo, bloqueo y bloqueo automático, luz nocturna, widget de música, fondos de video, brillo de monitores externos)"
	if command -v emerge >/dev/null; then
		say "$what:  sudo emerge -av$opt   (lista completa y otras distros en DEPENDENCIAS.md)"
	else
		say "$what:$names   (cómo instalarlos en DEPENDENCIAS.md)"
	fi
fi

pkg-config --exists dbus-1 2>/dev/null ||
	say "Opcional: sin D-Bus (sys-apps/dbus; en otras distros, DEPENDENCIAS.md) no se compila la bandeja del sistema."

# --- barra (dwlb parcheado) --------------------------------------------
say "Compilando la barra (dwlb + parche Vanta)"
make -C "$REPO_DIR/bar/dwlb" clean >/dev/null
rm -f "$REPO_DIR/bar/dwlb/config.h"  # la config va por flags desde vanta.conf
make -C "$REPO_DIR/bar/dwlb" >/dev/null
if [ -x "$PREFIX/bin/dwlb" ] && [ ! -e "$PREFIX/bin/dwlb.orig" ]; then
	$SUDO cp "$PREFIX/bin/dwlb" "$PREFIX/bin/dwlb.orig"
	say "Tu dwlb anterior quedó en $PREFIX/bin/dwlb.orig"
fi
$SUDO make -C "$REPO_DIR/bar/dwlb" install PREFIX="$PREFIX" >/dev/null

# --- ventanas en C (ajustes y fondos) --------------------------------
say "Compilando las ventanas (ajustes, menús, módulos, portapapeles, calculadora, widgets)"
make -C "$REPO_DIR/ui" clean >/dev/null
make -C "$REPO_DIR/ui" >/dev/null
$SUDO make -C "$REPO_DIR/ui" install PREFIX="$PREFIX" >/dev/null

# --- scripts ------------------------------------------------------------
say "Instalando scripts en $PREFIX/bin"
for f in "$REPO_DIR"/bin/*; do
	$SUDO install -m 0755 "$f" "$PREFIX/bin/"
done

$SUDO install -D -m 0644 "$REPO_DIR/share/emoji.txt" "$PREFIX/share/vanta/emoji.txt"
$SUDO install -D -m 0644 -t "$PREFIX/share/vanta" "$REPO_DIR/CHANGELOG.md"
$SUDO install -D -m 0644 -t "$PREFIX/share/vanta/logo" "$REPO_DIR"/share/logo/*.png
# icono «vanta» del lanzador (hicolor: lo ve cualquier tema de iconos)
$SUDO install -D -m 0644 "$REPO_DIR/share/logo/icono.png" "$PREFIX/share/icons/hicolor/512x512/apps/vanta.png"
# hasta la 0.8.1 los logos iban sueltos aquí; ahora los instala ui/Makefile en distros/logos
$SUDO rm -f "$PREFIX"/share/vanta/distros/*.png
# nombre viejo de vanta-dwl (0.2)
$SUDO rm -f "$PREFIX/bin/vanta-keys"

# entradas del lanzador (solo se ven en dwl: OnlyShowIn=dwl)
APPS=${XDG_DATA_HOME:-$HOME/.local/share}/applications
mkdir -p "$APPS"
cp "$REPO_DIR"/applications/vanta-*.desktop "$APPS/"

# --- config -------------------------------------------------------------
mkdir -p "$CONF_DIR"
if [ ! -e "$CONF_DIR/vanta.conf" ]; then
	cp "$REPO_DIR/config/vanta.conf" "$CONF_DIR/vanta.conf"
	say "Config creada: $CONF_DIR/vanta.conf"
else
	say "Config existente respetada: $CONF_DIR/vanta.conf"
	# 0.6: el tema por defecto pasa de violeta a vanta. Solo una vez (BAR_LINE no
	# existía antes) y solo si seguías con el de fábrica.
	if ! grep -q '^BAR_LINE=' "$CONF_DIR/vanta.conf" && grep -Eq "^THEME='?violeta" "$CONF_DIR/vanta.conf"; then
		"$REPO_DIR/bin/vanta-theme" set vanta >/dev/null 2>&1 || true
		say "Tema nuevo: vanta (para volver: vanta-theme set violeta)"
	fi
fi

# fondos incluidos -> carpeta Wallpapers de tus imágenes (no duplica ni pisa nada)
"$REPO_DIR/bin/vanta-wallpaper" install "$REPO_DIR/wallpapers" || say "Aviso: no pude copiar los fondos."

# --- iconos (Symbols Nerd Font, ~2 MB, solo glifos) ---------------------
if ! fc-list 2>/dev/null | grep -q 'Symbols Nerd Font'; then
	say "Descargando Symbols Nerd Font"
	fdir=${XDG_DATA_HOME:-$HOME/.local/share}/fonts
	# si algo falla aquí, se avisa y la instalación sigue
	if ! tmp=$(mktemp -d); then
		say "No pude crear un temporal; los iconos se verán como cuadros."
	else
		if ! curl -fsSL -o "$tmp/s.tar.xz" \
			https://github.com/ryanoasis/nerd-fonts/releases/latest/download/NerdFontsSymbolsOnly.tar.xz; then
			say "No pude descargarla; los iconos se verán como cuadros."
		elif ! { mkdir -p "$fdir" && tar -xJf "$tmp/s.tar.xz" -C "$tmp" && cp "$tmp"/SymbolsNerdFont*.ttf "$fdir/"; }; then
			say "No pude instalarla; los iconos se verán como cuadros."
		elif ! fc-cache -f "$fdir" >/dev/null; then
			say "Aviso: fc-cache falló; puede que los iconos salgan al volver a entrar."
		fi
		rm -rf "$tmp"
	fi
fi

# historial, ubicación y notas: privados (los de versiones viejas quedaron abiertos).
# Los enlaces (dotfiles) no se tocan.
for d in "${XDG_STATE_HOME:-$HOME/.local/state}/vanta" "${XDG_CACHE_HOME:-$HOME/.cache}/vanta/widgets"; do
	if [ -d "$d" ] && [ ! -L "$d" ]; then chmod 700 "$d" || say "Aviso: no pude cerrar $d"; fi
done
if [ -f "$CONF_DIR/notas.txt" ] && [ ! -L "$CONF_DIR/notas.txt" ]; then
	chmod 600 "$CONF_DIR/notas.txt" || say "Aviso: no pude cerrar $CONF_DIR/notas.txt"
fi

# distros tuyas para el mapa: ID.txt con sus datos, ID.svg o ID.png con su logo
mkdir -p "$CONF_DIR/distros"

# foto de perfil: ~/.config/vanta/face/ (si ya tenías ~/.face, se copia ahí)
mkdir -p "$CONF_DIR/face"
if [ -r "$HOME/.face" ] && [ -z "$(ls -A "$CONF_DIR/face" 2>/dev/null)" ]; then
	cp "$HOME/.face" "$CONF_DIR/face/face.png" 2>/dev/null || true
fi

# atajos: importa los de tu config.h de dwl a keys.conf (no toca config.h)
vanta-dwl init || true
# colores del tema a mako/barra si ya hay sesión corriendo
[ -n "${WAYLAND_DISPLAY:-}" ] && vanta-theme apply >/dev/null 2>&1 || true
# widgets: si ya corrían, se reinician con la versión nueva
if [ -n "${WAYLAND_DISPLAY:-}" ] && [ "${XDG_CURRENT_DESKTOP:-}" = dwl ]; then
	vanta-widgets restart >/dev/null 2>&1 &
fi

say "Listo. Pasos que faltan (una sola vez):"
say "  1) ~/.config/dwl/autostart.sh: usa vanta-autostart y exec vanta-bar (ejemplo en $REPO_DIR/dwl/autostart.sh)"
say "  2) Atajos, MODKEY, bordes y separación de ventanas: vanta-dwl apply  (o Ajustes > Atajos > Aplicar); recompila dwl"
say "  3) Cierra sesión y entra de nuevo a dwl"
