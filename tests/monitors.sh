#!/bin/sh
# Pruebas de vanta-monitors: tests/monitors.sh
# Con un wlr-randr de mentira en una carpeta temporal: no toca tus pantallas.
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd) || exit 1
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
trap 'exit 1' HUP INT TERM

unset WAYLAND_DISPLAY DISPLAY
export HOME="$T/home" XDG_CONFIG_HOME="$T/config" XDG_RUNTIME_DIR="$T/run" T
mkdir -p "$HOME" "$XDG_RUNTIME_DIR" "$T/bin" || exit 1
C=$XDG_CONFIG_HOME/vanta
mkdir -p "$C" || exit 1

fallos=0
ok()    { printf 'ok      %s\n' "$1"; }
falla() { printf 'FALLA   %s: %s\n' "$1" "$2"; fallos=$((fallos + 1)); }
# res NOMBRE PORQUE: ok si PORQUE está vacío
res()   { if [ -z "$2" ]; then ok "$1"; else falla "$1" "$2"; fi; }

# sin argumentos enseña $T/salidas; con ellos anota la orden, un argumento por palabra
cat > "$T/bin/wlr-randr" <<'FIN'
#!/bin/sh
[ $# -eq 0 ] && exec cat "$T/salidas"
echo "$*" >> "$T/ordenes"
FIN
chmod +x "$T/bin/wlr-randr"
export PATH="$T/bin:$PATH"

# salida NOMBRE DESC on|off [X Y ESCALA GIRO]
salida() {
	printf '%s "%s (%s)"\n  Make: x\n' "$1" "$2" "$1"
	if [ "$3" = on ]; then echo '  Enabled: yes'; else echo '  Enabled: no'; fi
	echo '  Modes:'
	if [ "$3" = on ]; then
		echo '    1920x1080 px, 60.000000 Hz (preferred, current)'
		echo '    1280x720 px, 59.940000 Hz'
		printf '  Position: %s,%s\n  Transform: %s\n  Scale: %s\n' "${4:-0}" "${5:-0}" "${7:-normal}" "${6:-1.000000}"
	else
		echo '    1920x1080 px, 60.000000 Hz (preferred)'
	fi
}
portatil() { salida eDP-1 'Panel interno' "$@"; }
dell()     { salida DP-1 'Dell U2720Q ABC123' "$@"; }
otro()     { salida DP-1 'LG 27GL850 ZZZ999' "$@"; }
monitors() { : > "$T/ordenes"; sh "$ROOT/bin/vanta-monitors" "$@" > "$T/out" 2>&1; rc=$?; }
ordenes()  { cat "$T/ordenes"; }
perfil()   { echo "$C"/monitors/*; }
# esperar CODIGO ORDEN_ESPERADA ("" = no se llamó a wlr-randr para cambiar nada)
esperar() {
	m=
	[ "$rc" = "$1" ] || m="salió con $rc y no $1 ($(tr '\n' ' ' < "$T/out"))"
	[ "$(ordenes)" = "$2" ] || m="$m órdenes: [$(ordenes)]"
}
limpio() { rm -rf "$C/monitors" "$C/vanta.conf" "$T/PWN"; }

# --- guardar y aplicar ------------------------------------------------------
{ portatil on 0 0; dell on 1920 -200 1.500000 90; } > "$T/salidas"
monitors save; esperar 0 ''
[ -f "$(perfil)" ] || m="$m no hay un archivo de perfil"
res "guardar: crea un perfil sin tocar las pantallas" "$m"
monitors status; esperar 0 ''; res "status: esta combinación tiene perfil" "$m"
monitors apply; esperar 0 ''; res "aplicar: si ya está así no llama a wlr-randr" "$m"

QUIERO='--output DP-1 --on --mode 1920x1080@60.000Hz --pos 1920,-200 --scale 1.500000 --transform 90 --output eDP-1 --on --mode 1920x1080@60.000Hz --pos 0,0 --scale 1.000000 --transform normal'
{ portatil on 0 0; dell on 0 0; } > "$T/salidas"
monitors apply; esperar 0 "$QUIERO"; res "aplicar: todo en una sola orden" "$m"
{ dell on 0 0; portatil on 0 0; } > "$T/salidas"
monitors apply; esperar 0 "$QUIERO"; res "aplicar: otro orden de salidas, mismo perfil" "$m"

{ portatil on 0 0; dell off; } > "$T/salidas"
monitors apply --hotplug; esperar 0 "$QUIERO"; res "aplicar: enciende la que el perfil quiere encendida" "$m"

# --- apagado guardado -------------------------------------------------------
limpio
{ portatil off; dell on 0 0; } > "$T/salidas"
monitors save
{ portatil on 0 0; dell on 0 0; } > "$T/salidas"
monitors apply; esperar 0 '--output DP-1 --on --mode 1920x1080@60.000Hz --pos 0,0 --scale 1.000000 --transform normal --output eDP-1 --off'
res "aplicar: recuerda cuál estaba apagada" "$m"

# --- mismo puerto, otro monitor --------------------------------------------
{ portatil on 0 0; otro on 1920 0; } > "$T/salidas"
monitors apply; esperar 1 ''; res "otro monitor en el mismo puerto: es otra combinación" "$m"
monitors status; esperar 1 ''; res "status: sin perfil" "$m"

# --- sin perfil -------------------------------------------------------------
limpio
{ portatil on 0 0; dell off; } > "$T/salidas"
monitors apply --hotplug; esperar 1 ''; res "sin perfil y con algo encendido: no toca nada" "$m"
{ portatil off; dell off; } > "$T/salidas"
monitors apply; esperar 1 ''; res "sin perfil al entrar: deja que mande monitors.sh" "$m"
monitors apply --hotplug; esperar 0 '--output DP-1 --on --preferred --output eDP-1 --on --preferred'
res "sin perfil y todo apagado: enciende en el modo preferido" "$m"
monitors save; esperar 1 ''; res "guardar: no guarda un perfil con todo apagado" "$m"

# --- perfiles que no se deben aplicar ---------------------------------------
# roto NOMBRE SED: estropea un perfil bueno y comprueba que no se usa
roto() {
	limpio
	{ portatil on 0 0; dell on 1920 0; } > "$T/salidas"
	monitors save
	f=$(perfil); sed "$2" "$f" > "$f.x" && mv "$f.x" "$f"
	{ portatil on 0 0; dell on 0 0; } > "$T/salidas"
	monitors apply; esperar 1 ''
	[ -e "$T/PWN" ] && m="$m ¡se ejecutó algo del perfil!"
	res "$1" "$m"
}
tab=$(printf '\t')
roto "perfil que lo apaga todo: no se aplica" "s/^\\(out$tab[^$tab]*\\)$tab.*/\\1${tab}off/"
roto "perfil dañado: sin cabecera" '1d'
roto "perfil dañado: cortado" '$d'
roto "perfil dañado: basura al final" '$a\
basura'
roto "perfil de otra combinación (choque de cksum)" 's/ABC123/XXXXXX/'
roto "inyección en la posición" "s/1920${tab}0/\$(touch \$T\\/PWN)${tab}0/"
roto "inyección en el modo" "s/1920x1080@60.000/1x1;touch \$T\\/PWN/"
roto "inyección en la escala" 's/1\.000000/1`touch $T\/PWN`/'
roto "inyección en el giro" 's/normal/normal --off/'
roto "inyección en el nombre" "s/^out${tab}DP-1/out${tab}DP-1 --off/"
roto "escala cero" 's/1\.000000/0/'

{ portatil off; dell off; } > "$T/salidas"
limpio; { portatil on 0 0; dell on 0 0; } > "$T/salidas"; monitors save
f=$(perfil); sed '1d' "$f" > "$f.x" && mv "$f.x" "$f"
{ portatil off; dell off; } > "$T/salidas"
monitors apply --hotplug; esperar 0 '--output DP-1 --on --preferred --output eDP-1 --on --preferred'
res "perfil dañado y todo apagado: enciende igual" "$m"

# --- olvidar ----------------------------------------------------------------
limpio
{ portatil on 0 0; } > "$T/salidas"
monitors save; monitors forget; esperar 0 ''
[ -e "$(perfil)" ] && m="$m el perfil sigue ahí"
res "olvidar: borra el perfil de esta combinación" "$m"

# --- desactivado ------------------------------------------------------------
limpio
{ portatil on 0 0; dell on 1920 0; } > "$T/salidas"
monitors save
echo 'MONITOR_PROFILES=0' > "$C/vanta.conf"
{ portatil on 0 0; dell on 0 0; } > "$T/salidas"
monitors apply; esperar 3 ''; res "MONITOR_PROFILES=0: no aplica" "$m"
{ portatil off; dell off; } > "$T/salidas"
monitors apply --hotplug; esperar 3 ''; res "MONITOR_PROFILES=0: tampoco al conectar" "$m"
rm -rf "$C/monitors"
{ portatil on 0 0; } > "$T/salidas"
monitors save; esperar 3 ''; [ -d "$C/monitors" ] && m="$m guardó un perfil"
res "MONITOR_PROFILES=0: no guarda" "$m"

# --- sin wlr-randr ----------------------------------------------------------
limpio
mkdir "$T/pocos"
for p in sh sed awk sort cut cksum tr cat timeout; do
	b=$(command -v "$p") && ln -s "$b" "$T/pocos/$p"
done
PATH="$T/pocos" "$T/pocos/sh" "$ROOT/bin/vanta-monitors" apply > "$T/out" 2>&1; rc=$?
m=; [ "$rc" = 2 ] && [ ! -s "$T/out" ] || m="salió con $rc: $(cat "$T/out")"
res "sin wlr-randr: callado y con código 2" "$m"

[ "$fallos" = 0 ] || { echo "$fallos prueba(s) fallaron"; exit 1; }
echo "Todo bien."
