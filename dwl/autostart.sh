#!/bin/sh
# Ejemplo de ~/.config/dwl/autostart.sh con Vanta.
# Es tu autostart de antes con tres cambios: monitores, fondo y barra
# pasan a Vanta (vanta-autostart y vanta-bar).

dbus-update-activation-environment WAYLAND_DISPLAY XDG_CURRENT_DESKTOP

# monitores: si todavía no guardaste nada en Ajustes > Pantallas, usa esto
[ -x "$HOME/.config/vanta/monitors.sh" ] ||
	wlr-randr --output HDMI-A-1 --mode 1920x1080@199.997Hz --pos 0,0 \
	          --output eDP-1 --pos 1920,194

# audio por runit de usuario (igual que antes)
pkill -HUP -x -u "$USER" runsvdir
pkill -x -u "$USER" pipewire; pkill -x -u "$USER" wireplumber
runsvdir "$HOME/.config/service-dwl" &

# fondo, portapapeles, monitores guardados y complementos activados en Ajustes
vanta-autostart

( sleep 10; pkill -f xdg-desktop-portal-kde; pkill -f xdg-desktop-portal-gnome ) &

# barra + estado (al final: dwlb lee el estado de dwl por stdin)
exec vanta-bar
