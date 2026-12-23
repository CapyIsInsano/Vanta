#!/bin/sh
# Ejemplo de ~/.config/dwl/autostart.sh con Vanta (dwl -s ~/.config/dwl/autostart.sh).
# Si ya tienes uno, solo necesitas las dos líneas de Vanta: vanta-autostart y, al
# final, exec vanta-bar.

# para que los portales y las notificaciones encuentren la sesión
command -v dbus-update-activation-environment >/dev/null 2>&1 &&
	dbus-update-activation-environment WAYLAND_DISPLAY XDG_CURRENT_DESKTOP

# Audio: si tu sistema no arranca pipewire por su cuenta, hazlo aquí. En Gentoo con OpenRC:
#   gentoo-pipewire-launcher &

# pantallas (lo guardado en Ajustes > Pantallas), fondo, portapapeles y complementos
vanta-autostart

# barra + estado (al final: dwlb lee el estado de dwl por stdin)
exec vanta-bar
