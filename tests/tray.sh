#!/bin/sh
# Pruebas de la bandeja (vanta-tray), en un bus D-Bus propio: tu sesión no se toca.
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd) || exit 1
omitida() { printf 'omitida %s: %s\n' "$1" "$2"; }
command -v dbus-run-session >/dev/null 2>&1 || { omitida "vanta-tray" "no hay dbus-run-session"; exit 0; }
command -v cc >/dev/null 2>&1 || { omitida "vanta-tray" "no hay cc"; exit 0; }
pkg-config --exists dbus-1 2>/dev/null || { omitida "vanta-tray" "no hay dbus-1"; exit 0; }

if [ "${1:-}" != dentro ]; then
	T=$(mktemp -d) || exit 1
	trap 'rm -rf "$T"' EXIT
	trap 'exit 1' HUP INT TERM
	for x in "vanta-tray $ROOT/ui/tray.c" "tray_item $ROOT/tests/tray_item.c"; do
		# shellcheck disable=SC2046
		cc -std=c11 -Wall -Wextra -Werror -D_GNU_SOURCE -I"$ROOT/ui" $(pkg-config --cflags dbus-1) \
			-o "$T/${x%% *}" "${x#* }" $(pkg-config --libs dbus-1) > "$T/err" 2>&1 ||
			{ printf 'FALLA   %s: compila sin advertencias: %s\n' "${x%% *}" "$(grep -m3 -E 'error|warning' "$T/err" | tr '\n' ' ')"; exit 1; }
	done
	mkdir -m 700 "$T/run" "$T/home"
	T=$T HOME=$T/home XDG_CONFIG_HOME=$T/config XDG_RUNTIME_DIR=$T/run \
		dbus-run-session -- sh "$0" dentro
	exit
fi

fallos=0
res() { if [ -z "$2" ]; then printf 'ok      %s\n' "$1"; else printf 'FALLA   %s: %s\n' "$1" "$2"; fallos=$((fallos + 1)); fi; }
ST=$XDG_RUNTIME_DIR/vanta-tray REG=$T/registro
: > "$REG"
# refresco, menú y barra de mentira: solo apuntan lo que les piden
for x in vanta-status vanta-tray-menu dwlb vanta-popup vanta-notify; do
	printf '#!/bin/sh\necho "%s $*" >> "%s"\n' "$x" "$REG" > "$T/$x"; chmod +x "$T/$x"
done
PATH=$T:$PATH
pids=
trap 'vanta-tray quit 2>/dev/null; for p in $pids; do kill $p 2>/dev/null; done' EXIT
# espera ORDEN...: hasta 4 s a que se cumpla
espera() { n=0; until "$@" 2>/dev/null; do n=$((n+1)); [ $n -lt 80 ] || return 1; sleep 0.05; done; }
hay_linea() { grep -q -- "$1" "$ST"; }
no_linea() { ! grep -q -- "$1" "$ST"; }
dicho() { grep -q -- "$1" "$2"; }
filas() { [ "$(wc -l < "$ST")" = "$1" ]; }
num() { sed -n "s/^\([0-9]*\) .* $1\$/\1/p" "$ST"; }
item() { log=$1; shift; "$T/tray_item" "$@" > "$T/$log" & ult=$!; pids="$pids $ult"; }

vanta-tray start
m=; [ -f "$ST" ] || m="no dejó el archivo de estado al volver de start"
case $(ls -l "$ST") in -rw-------*) ;; *) m="$m; permisos: $(ls -l "$ST")" ;; esac
"$T/vanta-tray" & p=$!; espera sh -c "! kill -0 $p" || m="$m; arrancó una segunda"
res "vanta-tray: arranca una sola vez y deja el estado con permisos 600" "$m"

m=
item a steam Steam; A=$ult
espera hay_linea ' Steam$' || m="por nombre no aparece"
item b -p /org/ayatana/NotificationItem/nm -a nm-applet Redes; B=$ult
espera hay_linea ' Redes$' || m="$m; por ruta no aparece"
hay_linea "$(printf '^[0-9]* \363\260\223\223 Active Steam')" || m="$m; glifo o formato: $(cat "$ST")"
res "vanta-tray: registro por nombre de bus y por ruta de objeto" "$m"

m=
kill -USR1 $A; espera hay_linea 'NeedsAttention Steam$' || m="no marca NeedsAttention"
kill -USR2 $A; espera no_linea ' Steam$' || m="$m; enseña un Passive"
kill -USR1 $A; espera hay_linea ' Steam$' || m="$m; no vuelve"
res "vanta-tray: NewStatus (atención y Passive)" "$m"

m=
vanta-tray activate "$(num Steam)"; espera dicho '^Activate$' "$T/a" || m="no llegó Activate"
vanta-tray secondary "$(num Steam)"; espera dicho '^SecondaryActivate$' "$T/a" || m="$m; no llegó SecondaryActivate"
vanta-tray activate "$(num Redes)"; espera dicho "^vanta-tray-menu $(num Redes)\$" "$REG" || m="$m; sin Activate no abre el menú"
vanta-tray activate 999 && m="$m; aceptó un número que no existe"
res "vanta-tray: activate y secondary" "$m"

m=
kill $A; espera no_linea ' Steam$' || m="sigue tras cerrarse (por nombre)"
kill $B; espera no_linea ' Redes$' || m="$m; sigue tras cerrarse (por ruta)"
res "vanta-tray: quita los programas que se cierran" "$m"

# un programa colgado no congela a los demás
item h -c colgado Colgado; H=$ult
item c spotify Spotify; C=$ult
m=; espera hay_linea ' Spotify$' || m="el colgado lo dejó parado"
res "vanta-tray: un programa que no contesta no lo congela" "$m"
kill $H $C; espera filas 0

# título e id hostiles
mal='x)^lm(rm -rf ~)' nl=$(printf 'uno\n99 X Active dos\ttres')
item d "$mal" "$mal"
item e "$nl" "$nl"
m=; espera filas 2 || m="líneas: $(cat "$ST")"
grep -qv '^[0-9]* [^ ()^]* Active ' "$ST" && m="$m; línea rara: $(cat "$ST")"
grep -q '^99 ' "$ST" && m="$m; un salto de línea coló una fila"
res "vanta-tray: título con órdenes y saltos de línea" "$m"

# y la barra: solo números y glifos
barra() {
	: > "$REG"; : > "$XDG_RUNTIME_DIR/wayland-prueba"
	mkdir -p "$XDG_CONFIG_HOME/vanta"
	printf 'STATUS_INTERVAL=1\nMODULE_NETWORK=0\nMODULE_VOLUME=0\n%s\n' "$1" > "$XDG_CONFIG_HOME/vanta/vanta.conf"
	rm -f "$T/vanta-status"	# aquí la de verdad no
	WAYLAND_DISPLAY=wayland-prueba sh "$ROOT/bin/vanta-status" > /dev/null 2>&1 & s=$!
	espera dicho 'dwlb -center' "$REG"
	kill $s 2>/dev/null; wait $s 2>/dev/null
}
barra ''
m=
grep -q 'rm -rf\|lm(x\|dos' "$REG" && m="texto ajeno en la barra: $(cat "$REG")"
[ "$(grep -o 'vanta-tray activate [0-9]*' "$REG" | wc -l)" = 2 ] || m="$m; no salen los dos: $(cat "$REG")"
res "vanta-status: a la barra no llega texto ajeno" "$m"

# un archivo de estado retocado tampoco cuela órdenes
cp "$ST" "$T/estado"
printf '1;x G Active t\n2 ^lm(malo) Active t\n3 a)b Active t\n$(malo) G Active t\n4 G Active ^lm(malo)\n' > "$ST"
barra ''
m=; grep -q 'malo\|1;x\|a)b' "$REG" && m="$(cat "$REG")"
dicho 'vanta-tray menu 4)G^rm' "$REG" || m="$m; perdió la línea buena"
res "vanta-status: descarta líneas que no son número y glifo" "$m"
cp "$T/estado" "$ST"

printf '#!/bin/sh\necho "vanta-status $*" >> "%s"\n' "$REG" > "$T/vanta-status"; chmod +x "$T/vanta-status"
for i in 1 2 3 4 5; do item "n$i" "app$i" "App $i"; done
espera filas 7
cp "$ST" "$T/estado"
barra ''
m=
[ "$(grep -o 'vanta-tray activate' "$REG" | wc -l)" = 5 ] || m="no son 5: $(cat "$REG")"
dicho 'vanta-tray menu 0' "$REG" || m="$m; sin glifo de más"
barra BAR_POSITION=left
[ "$(grep -c 'vanta-tray' "$REG")" -ge 6 ] || m="$m; vertical: no van en líneas aparte"
barra TRAY=0; dicho 'vanta-tray' "$REG" && m="$m; con TRAY=0 siguen"
res "vanta-status: máximo 5 y glifo de más, también en vertical" "$m"

printf '#!/bin/sh\necho "vanta-status $*" >> "%s"\n' "$REG" > "$T/vanta-status"; chmod +x "$T/vanta-status"
m=
: > "$REG"
vanta-tray quit; espera [ ! -e "$ST" ] || m="quit no borró el estado"
espera dicho '^vanta-status -r' "$REG" || m="$m; no refrescó la barra"
res "vanta-tray quit: desaparecen los iconos" "$m"

for p in $pids; do kill $p 2>/dev/null; done
# con otro watcher en el bus: solo host; si se va, ocupa su lugar
# un elemento que se quedó sin watcher y otro que hace de watcher con él en la lista
item g zen Navegador; G=$ult; sleep 0.3
item w -w "org.kde.StatusNotifierItem-$G-1"; W=$ult; sleep 0.3
vanta-tray start
m=; espera hay_linea ' Navegador$' || m="no toma la lista del otro watcher"
kill $W; wait $W 2>/dev/null
item i kitty Terminal
espera hay_linea ' Terminal$' || m="$m; no ocupó su lugar al irse"
res "vanta-tray: convive con otro watcher y lo releva" "$m"

# se cierra el bus: fuera (dbus-run-session lo mata al salir de aquí)
[ $fallos = 0 ]
