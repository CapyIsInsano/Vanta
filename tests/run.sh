#!/bin/sh
# Pruebas de Vanta: tests/run.sh
# Solo usa una carpeta temporal propia: no toca tu config, tu sesión ni la red.
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd) || exit 1
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
trap 'exit 1' HUP INT TERM

umask 022
unset WAYLAND_DISPLAY DISPLAY DBUS_SESSION_BUS_ADDRESS MAKEFLAGS MAKELEVEL GIT_DIR GIT_WORK_TREE GIT_INDEX_FILE
export HOME="$T/home" XDG_CONFIG_HOME="$T/config" XDG_CACHE_HOME="$T/cache"
export XDG_DATA_HOME="$T/data" XDG_STATE_HOME="$T/state" XDG_RUNTIME_DIR="$T/run"
mkdir -m 700 "$HOME" "$XDG_RUNTIME_DIR" || exit 1

fallos=0
ok()      { printf 'ok      %s\n' "$1"; }
falla()   { printf 'FALLA   %s: %s\n' "$1" "$2"; fallos=$((fallos + 1)); }
omitida() { printf 'omitida %s: %s\n' "$1" "$2"; }
hay()     { command -v "$1" >/dev/null 2>&1; }
# res NOMBRE PORQUE: ok si PORQUE está vacío
res()     { if [ -z "$2" ]; then ok "$1"; else falla "$1" "$2"; fi; }
una()     { tr '\n' ' ' < "$1" | cut -c1-300; }

# --- a) sintaxis -----------------------------------------------------------
sintaxis() { # NOMBRE ORDEN...
	nombre=$1; shift
	hay "$1" || { omitida "$nombre" "no hay $1"; return; }
	mal=
	for f in "$ROOT"/bin/* "$ROOT/install.sh" "$ROOT/dwl/autostart.sh"; do
		"$@" "$f" > "$T/err" 2>&1 || mal="$mal ${f#"$ROOT"/} ($(una "$T/err"))"
	done
	res "$nombre" "$mal"
}
sintaxis "sintaxis: sh -n" sh -n
sintaxis "sintaxis: dash -n" dash -n
sintaxis "sintaxis: shellcheck (errores)" shellcheck -s sh -S error

# --- b) vanta-conf ---------------------------------------------------------
C=$XDG_CONFIG_HOME/vanta/vanta.conf
vconf() { sh "$ROOT/bin/vanta-conf" "$@"; }
# lo que ve un script que hace ". vanta.conf"; la x conserva los saltos finales
leer() { (cd "$T" && . "$C" && eval "printf '%sx' \"\$$1\""); }
nueva() {
	rm -rf "$XDG_CONFIG_HOME"
	mkdir -p "${C%/*}"
	printf '# mi config\nCOLOR=rojo          # el color\nOTRA=1\n' > "$C"
}

nueva; chmod 660 "$C"	# con umask 022, una copia sin -p lo dejaría en 640
vconf set COLOR azul 2> "$T/err"
# el comentario queda alineado en la columna 24
printf '# mi config\n%-24s# el color\nOTRA=1\n' COLOR=azul > "$T/want"
m=
cmp -s "$C" "$T/want" || m="el archivo quedó: $(una "$C") $(una "$T/err")"
case $(ls -l "$C") in -rw-rw----*) ;; *) m="$m cambiaron los permisos" ;; esac
res "vanta-conf: cambia un valor y conserva comentario y permisos" "$m"

nueva
vconf set NUEVA hola 2> "$T/err"
printf '# mi config\nCOLOR=rojo          # el color\nOTRA=1\nNUEVA=hola\n' > "$T/want"
m=; cmp -s "$C" "$T/want" || m="el archivo quedó: $(una "$C") $(una "$T/err")"
res "vanta-conf: agrega una clave nueva" "$m"

# valores raros: nombre en r_N, valor en v_N
NL='
'
v_1='con  espacios ';			r_1='espacios'
v_2="it's 'simple'";			r_2='comillas simples'
v_3='dice "hola"';			r_3='comillas dobles'
v_4='$HOME $(touch PWN) ${x}';		r_4='signo $'
v_5='`touch PWN`';			r_5='acento grave'
v_6='a\b \n \\ fin\';			r_6='barra invertida'
v_7='antes # despues';			r_7='almohadilla'
v_8="'; touch PWN; '";			r_8='intento de inyección'
v_9='';					r_9='vacío'
RAROS='1 2 3 4 5 6 7 8 9'

nueva; rm -f "$T/PWN"
m=
for i in $RAROS; do
	eval "v=\$v_$i r=\$r_$i"
	# sobre una línea con comentario, y otra vez encima de lo ya entrecomillado
	vconf set COLOR "$v" 2> "$T/err" || m="$m [$r: no guardó]"
	vconf set COLOR "$v" 2>> "$T/err"
	[ "$(leer COLOR 2>> "$T/err")" = "${v}x" ] || m="$m [$r: se lee distinto]"
	grep -q '# el color$' "$C" || m="$m [$r: perdió el comentario]"
	[ "$(wc -l < "$C")" -eq 3 ] || m="$m [$r: cambió el número de líneas]"
	vconf set COLOR rojo
	[ "$(leer COLOR 2>> "$T/err")" = rojox ] || m="$m [$r: no se puede reemplazar]"
done
[ -e "$T/PWN" ] && m="$m [se ejecutó código del valor]"
res "vanta-conf: valores raros se leen idénticos y no ejecutan nada" "$m"

nueva
vconf set COLOR "una${NL}dos" 2> "$T/err"
m=; [ "$(leer COLOR 2>> "$T/err")" = "una dosx" ] || m="el archivo quedó: $(una "$C") $(una "$T/err")"
res "vanta-conf: un salto de línea pasa a espacio" "$m"

nueva
mkdir -p "$T/dotfiles"; mv "$C" "$T/dotfiles/vanta.conf"; ln -s "$T/dotfiles/vanta.conf" "$C"
vconf set COLOR azul 2> "$T/err"
m=
[ -L "$C" ] || m="el enlace se volvió un archivo"
grep -q '^COLOR=azul ' "$T/dotfiles/vanta.conf" || m="$m no cambió el archivo real $(una "$T/err")"
res "vanta-conf: conserva el enlace simbólico" "$m"

nueva; cp "$C" "$T/want"
m=
for k in 'a-b' '1a' '' 'a b' 'a=b' 'a;touch PWN'; do
	vconf set "$k" x 2>/dev/null && m="$m [aceptó '$k']"
	vconf set COLOR azul "$k" x 2>/dev/null && m="$m [aceptó '$k' tras una válida]"
	cmp -s "$C" "$T/want" || { m="$m [tocó el archivo con '$k']"; cp "$T/want" "$C"; }
done
res "vanta-conf: rechaza claves raras sin tocar el archivo" "$m"

# escritor PREFIJO ORDEN...: 50 escrituras seguidas, cada una con su clave
escritor() {
	p=$1; shift
	n=1
	while [ $n -le 50 ]; do
		"$@" "$p$n" "$n" || echo "$p$n" >> "$T/sin_guardar"
		n=$((n + 1))
	done
}
# comprueba lo que dejaron los dos escritores A y B
revisar() {
	m=
	perdidas=0
	n=1
	while [ $n -le 50 ]; do
		for p in A B; do [ "$(grep -cx "$p$n=$n" "$C")" = 1 ] || perdidas=$((perdidas + 1)); done
		n=$((n + 1))
	done
	[ $perdidas = 0 ] || m="se perdieron o duplicaron $perdidas de 100 cambios"
	[ "$(wc -l < "$C")" -eq 103 ] || m="$m; el archivo tiene $(wc -l < "$C") líneas y no 103"
	head -n 3 "$C" | cmp -s - "$T/want" || m="$m; se dañó lo que había"
	[ -e "$T/sin_guardar" ] && m="$m; hubo escrituras con error"
	[ "$(ls -A "${C%/*}")" = vanta.conf ] || m="$m; quedaron temporales: $(ls -A "${C%/*}" | tr '\n' ' ')"
	res "$1" "$m"
}
if hay flock; then
	nueva; cp "$C" "$T/want"; rm -f "$T/sin_guardar"
	escritor A vconf set 2>/dev/null &
	escritor B vconf set 2>/dev/null &
	wait
	revisar "vanta-conf: dos escritores a la vez (50 + 50)"
else
	omitida "vanta-conf: dos escritores a la vez" "no hay flock, así que no hay candado"
fi

# --- c) conf_set (conf.c) frente a vanta-conf --------------------------------
PKGS='wayland-client wayland-cursor xkbcommon fcft pixman-1'
CSET=$T/conf_set
cconf() { "$CSET" "$@"; }
falta=
for x in cc make pkg-config; do hay $x || falta="$falta $x"; done
[ -n "$falta" ] || pkg-config --exists $PKGS wayland-protocols wayland-scanner 2>/dev/null || falta=" librerías de ui.c ($PKGS y protocolos)"
if [ -n "$falta" ]; then
	omitida "conf_set de C frente a vanta-conf" "falta:$falta"
else
	cp -R "$ROOT/ui" "$T/ui"
	rm -f "$T"/ui/*.o "$T"/ui/*-protocol.[ch]
	protos='xdg-shell-protocol.o wlr-layer-shell-unstable-v1-protocol.o viewporter-protocol.o xdg-output-unstable-v1-protocol.o'
	[ -e "$(pkg-config --variable=pkgdatadir wayland-protocols)/staging/cursor-shape/cursor-shape-v1.xml" ] &&
		protos="$protos cursor-shape-v1-protocol.o tablet-protocol.o"	# como en ui/Makefile
	lib='ui.o draw.o controls.o conf.o util.o'
	if ! { CFLAGS=-O0 make -s -C "$T/ui" $lib $protos &&
		(cd "$T/ui" && cc -std=c11 -D_GNU_SOURCE -I. $(pkg-config --cflags $PKGS) -o "$CSET" \
			"$ROOT/tests/conf_set.c" $lib $protos $(pkg-config --libs $PKGS) -lm); } > "$T/err" 2>&1; then
		falla "conf_set de C: compilar" "$(grep -m3 -i 'error' "$T/err" | tr '\n' ' ')"
	else
		# mismo archivo de partida para los dos; COMENTADA = valor sobre línea con comentario
		comparar() { # VALOR
			nueva; vconf set COLOR "$1" NUEVA "$1" && cp "$C" "$T/de_sh"
			nueva; cconf COLOR "$1" NUEVA "$1"
			cmp -s "$C" "$T/de_sh"
		}
		m=
		for i in $RAROS; do
			eval "v=\$v_$i r=\$r_$i"
			comparar "$v" || m="$m [$r: C=$(una "$C") sh=$(una "$T/de_sh")]"
		done
		comparar 'sencillo' || m="$m [valor sencillo]"
		comparar 'un valor bastante largo que pasa de la columna del comentario' || m="$m [valor largo]"
		res "conf_set de C escribe lo mismo que vanta-conf (valores raros)" "$m"

		CR=$(printf '\r')
		m=
		comparar "una${NL}dos" || m="$m [\\n]"
		comparar "una${CR}${NL}dos" || m="$m [\\r\\n]"
		comparar "${NL}una${CR}${NL}${NL}dos${CR}tres${NL}" || m="$m [varios seguidos y en los extremos]"
		# y que la escritura siguiente no deje restos
		cconf COLOR "a${NL}b"; cconf COLOR limpio
		{ [ "$(wc -l < "$C")" -eq 4 ] && [ "$(leer COLOR 2>/dev/null)" = limpiox ]; } || m="$m [el archivo queda roto al reescribir]"
		res "conf_set de C escribe lo mismo que vanta-conf (saltos de línea)" "$m"

		largo=
		n=0
		while [ $n -lt 50 ]; do largo="$largo it's #$n de una lista; "; n=$((n + 1)); done
		largo="$largo${largo%% de*}"	# ~1100 con comillas y almohadillas
		largo="$largo$(printf '%0400d' 0)"
		m=
		comparar "$largo" || m="$m [escribe distinto]"
		cconf COLOR "$largo"; [ "$(leer COLOR 2>/dev/null)" = "${largo}x" ] || m="$m [se guarda recortado]"
		# reemplazar un valor largo: sus '#' no son el comentario
		cconf COLOR corto
		grep -qx "$(printf '%-24s%s' COLOR=corto '# el color')" "$C" || m="$m [al reemplazarlo queda: $(grep '^COLOR=' "$C" | cut -c1-80)]"
		res "conf_set de C guarda entero un valor largo (${#largo} caracteres)" "$m"

		# lectura: n caracteres iguales
		rep() { printf "%${1}s" '' | tr ' ' a; }
		lee() { "$CSET" -g "$1"; }
		nueva
		# tras 511 bytes empieza " OTRA=9": partida la línea, parecería otra clave
		printf "LARGA='%s OTRA=9'\n# %s OTRA=9\nFIN=si\n" "$(rep 504)" "$(rep 509)" >> "$C"
		m=
		[ "$(lee OTRA)" = 1 ] || m="OTRA se lee '$(lee OTRA)' y no 1"
		[ "$(lee FIN)" = si ] || m="$m; se perdió la línea siguiente"
		res "conf_load: una línea larga no se parte en claves falsas" "$m"

		nueva; v="$(rep 450) $(rep 450)"
		printf "LARGA='%s'   # nota\n" "$v" >> "$C"
		m=; [ "$(lee LARGA)" = "$v" ] || m="de ${#v} caracteres se leen $(($(lee LARGA | wc -c) - 1))"
		res "conf_get: un valor de ~900 caracteres se lee entero" "$m"

		nueva
		printf 'JUSTA=%s\nPASADA=corta\nPASADA=%s\nENORME=%s\nFIN=si\n' "$(rep 1023)" "$(rep 1024)" "$(rep 5000)" >> "$C"
		m=
		[ "$(lee JUSTA)" = "$(rep 1023)" ] || m="$m [1023 no se lee entero]"
		[ "$(lee PASADA)" = '(defecto)' ] || m="$m [1024: se entrega $(($(lee PASADA | wc -c) - 1)) caracteres]"
		[ "$(lee ENORME)" = '(defecto)' ] || m="$m [5000: se entrega $(($(lee ENORME | wc -c) - 1)) caracteres]"
		[ "$(lee FIN)" = si ] || m="$m [se perdió la línea siguiente]"
		res "conf_get: un valor que no cabe da el defecto, nunca la mitad" "$m"

		if hay flock; then
			nueva; cp "$C" "$T/want"; rm -f "$T/sin_guardar"
			escritor A vconf set 2>/dev/null &
			escritor B cconf 2>/dev/null &
			wait
			revisar "vanta-conf y conf_set de C a la vez (50 + 50)"
		else
			omitida "vanta-conf y conf_set de C a la vez" "no hay flock"
		fi
	fi
fi

# --- d) calculadora --------------------------------------------------------
if ! hay cc; then
	omitida "calc" "no hay cc"
elif ! cc -std=c11 -Wall -Wextra -Werror -D_GNU_SOURCE -I"$ROOT/ui" -o "$T/calc_test" \
	"$ROOT/tests/calc_test.c" "$ROOT/ui/calc.c" -lm > "$T/err" 2>&1; then
	falla "calc: compila sin advertencias" "$(grep -m3 -E 'error|warning' "$T/err" | tr '\n' ' ')"
else
	"$T/calc_test" > "$T/calc.out"; rc=$?
	cat "$T/calc.out"
	n=$(grep -c '^FALLA' "$T/calc.out")
	fallos=$((fallos + n))
	[ $rc = 0 ] || [ "$n" -gt 0 ] || falla "calc" "el programa de pruebas terminó con código $rc"
fi

# --- d2) eventos del calendario --------------------------------------------
if ! hay cc; then
	omitida "eventos" "no hay cc"
elif ! cc -std=c11 -Wall -Wextra -Werror -D_GNU_SOURCE -I"$ROOT/ui" -o "$T/events_test" \
	"$ROOT/tests/events_test.c" "$ROOT/ui/events.c" > "$T/err" 2>&1; then
	falla "eventos: compila sin advertencias" "$(grep -m3 -E 'error|warning' "$T/err" | tr '\n' ' ')"
else
	mkdir "$T/eventos"
	"$T/events_test" "$T/eventos" > "$T/events.out"; rc=$?
	cat "$T/events.out"
	n=$(grep -c '^FALLA' "$T/events.out")
	fallos=$((fallos + n))
	[ $rc = 0 ] || [ "$n" -gt 0 ] || falla "eventos" "el programa de pruebas terminó con código $rc"
fi

# --- e) vanta-update -------------------------------------------------------
if ! hay git; then
	omitida "vanta-update" "no hay git"
else
	export GIT_CONFIG_NOSYSTEM=1 GIT_CONFIG_GLOBAL=/dev/null GIT_ALLOW_PROTOCOL=file GIT_TERMINAL_PROMPT=0
	export GIT_AUTHOR_NAME=prueba GIT_AUTHOR_EMAIL=prueba@localhost GIT_COMMITTER_NAME=prueba GIT_COMMITTER_EMAIL=prueba@localhost
	O=$T/origen D=$T/clon
	publicar() { # VERSION
		echo "$1" > "$O/version"
		git -C "$O" add -A && git -C "$O" commit -qm "v$1"
	}
	git init -q "$O"
	cat > "$O/install.sh" <<'FIN'
#!/bin/sh
[ -e "$HOME/romper" ] && exit 7
cat version >> "$HOME/instalado"
FIN
	chmod +x "$O/install.sh"
	publicar 1
	nueva
	printf 'VANTA_REPO=file://%s\nVANTA_DIR=%s\n' "$O" "$D" >> "$C"
	upd() { sh "$ROOT/bin/vanta-update" "$@" > "$T/out" 2>&1; rc=$?; }
	instalado() { tr '\n' ' ' < "$HOME/instalado" 2>/dev/null; }
	espera() { # CODIGO TEXTO INSTALADO PASO
		[ $rc = "$1" ] || m="$m [$4: código $rc y no $1]"
		grep -q "$2" "$T/out" || m="$m [$4: no dice '$2', dice: $(una "$T/out")]"
		[ "$(instalado)" = "$3" ] || m="$m [$4: instalado '$(instalado)' y no '$3']"
	}

	m=; upd; espera 0 'Clonando' '1 ' 'primera vez'
	res "vanta-update: clona e instala la primera vez" "$m"

	m=
	upd; espera 0 'ya está al día' '1 ' 'actualizar'
	upd check; espera 0 'Vanta está al día' '1 ' 'check'
	res "vanta-update: al día no reinstala" "$m"

	m=; publicar 2
	antes=$(git -C "$D" rev-parse HEAD)
	upd check; espera 0 'Hay 1 cambio' '1 ' 'check'
	[ "$(git -C "$D" rev-parse HEAD)" = "$antes" ] || m="$m [check movió el repositorio]"
	res "vanta-update: check avisa sin tocar nada" "$m"

	m=; upd; espera 0 'Listo' '1 2 ' 'actualizar'
	res "vanta-update: con cambios, los trae e instala" "$m"

	m=; publicar 3; : > "$HOME/romper"
	upd; espera 1 'La instalación falló' '1 2 ' 'install.sh falla'
	upd check; espera 0 'no se terminó de instalar' '1 2 ' 'check tras fallar'
	res "vanta-update: si install.sh falla sale con 1 y lo recuerda" "$m"

	m=; rm -f "$HOME/romper"
	upd; espera 0 'la repito' '1 2 3 ' 'reintento'
	upd; espera 0 'ya está al día' '1 2 3 ' 'después'
	res "vanta-update: la siguiente vez reintenta la instalación" "$m"

	m=; git -C "$D" branch -q --unset-upstream
	upd; espera 1 'No puedo saber' '1 2 3 ' 'sin upstream'
	grep -q 'al día' "$T/out" && m="$m [dice que está al día]"
	upd check; espera 1 'No puedo saber' '1 2 3 ' 'check sin upstream'
	res "vanta-update: sin upstream lo dice y sale con error" "$m"
fi

# --- f) fichas de distros --------------------------------------------------
LC_ALL=C awk '
	function err(s) { print s; bad++ }
	FNR == 1 { id = "" }
	/^\[.*\]/ { id = substr($0, 2, index($0, "]") - 2); if (id in ids) err(id ": repetida"); ids[id] = 1; next }
	id != "" && /^[a-z_]+=/ { k = substr($0, 1, index($0, "=") - 1); d[id, k] = substr($0, index($0, "=") + 1) }
	END {
		for (i in ids) {
			total++
			split("nombre salida estado descripcion", need, " ")
			for (n = 1; n <= 4; n++) if (d[i, need[n]] == "") err(i ": falta " need[n])
			e = d[i, "estado"]
			if (e != "" && e !~ /^(activa|muerta|pausada|desconocido)$/) err(i ": estado no válido: " e)
			s = d[i, "salida"]; sub(/^~/, "", s)
			if (s != "" && s !~ /^[0-9][0-9][0-9][0-9](-(0[1-9]|1[0-2]))?$/) err(i ": salida no válida: " d[i, "salida"])
			p = d[i, "madre"]
			if (p == "") { if (i != "linux") err(i ": no tiene madre"); continue }
			if (!(p in ids)) { err(i ": la madre " p " no existe"); continue }
			ps = d[p, "salida"]; sub(/^~/, "", ps)
			# con un año sin mes solo se comparan los años
			len = length(s) < length(ps) ? length(s) : length(ps)
			if (len >= 4 && substr(s, 1, len) < substr(ps, 1, len)) err(i ": sale (" d[i, "salida"] ") antes que su madre " p " (" d[p, "salida"] ")")
			split("", seen)
			for (x = i; x != "" && (x in ids); x = d[x, "madre"]) {
				if (x in seen) { err(i ": ciclo de madres"); break }
				seen[x] = 1
			}
		}
		if (!("linux" in ids)) err("falta la ficha linux")
		exit bad > 0
	}
' "$ROOT"/distros/info/*.txt > "$T/err" 2>&1
rc=$?
m=; [ $rc = 0 ] || m="$(wc -l < "$T/err") problema(s): $(sort "$T/err" | head -n 5 | tr '\n' ';')"
res "distros: fichas completas y árbol coherente" "$m"

# --- g) enlaces del README -------------------------------------------------
m=
grep -oE '\]\([^) ]+|(src|href)="[^"]+' "$ROOT/README.md" | sed 's/^](//; s/^[a-z]*="//; s/#.*//' | sort -u > "$T/enlaces"
while IFS= read -r l; do
	case $l in ''|*://*|mailto:*) continue ;; esac
	[ -e "$ROOT/$l" ] || m="$m $l"
done < "$T/enlaces"
[ -s "$T/enlaces" ] || m="no encontré ningún enlace"
res "README.md: los archivos enlazados existen" "${m:+no existen:$m}"

# --- h) scripts con órdenes falsas ----------------------------------------
# Todo lo que podría tocar la sesión (bloquear, suspender, sudo, brillo…) es de mentira.
F=$T/falsos
REG=$T/registro
mkdir -p "$F"
falso() { # NOMBRE CUERPO
	printf '#!/bin/sh\n%s\n' "$2" > "$F/$1"; chmod +x "$F/$1"
}
for x in systemctl loginctl pkill swayidle brightnessctl wtype wl-copy vanta-notify vanta-popup vanta-osd vanta-wallpaper vanta-dpms vanta-weather; do
	falso "$x" "echo \"$x \$*\" >> '$REG'"
done
falso wlr-randr ':'
falso emerge 'exit 1'
falso sudo 'exec "$@"'
falso doas 'exec "$@"'
con() { PATH="$F:$PATH" "$@"; }
dicho() { grep -q -- "$1" "$REG" 2>/dev/null; }
limpio() { : > "$REG"; }
nueva

# vanta-power
falso vanta-lock 'exit 1'
limpio; con sh "$ROOT/bin/vanta-power" suspend > /dev/null 2>&1; rc=$?
m=
[ $rc = 1 ] || m="código $rc"
dicho 'ctl suspend' && m="$m; suspendió sin bloquear"
dicho 'vanta-notify -u critical' || m="$m; no avisó"
res "vanta-power: si no puede bloquear, no suspende" "$m"
falso vanta-lock ':'
limpio; con sh "$ROOT/bin/vanta-power" suspend > /dev/null 2>&1
m=; dicho 'ctl suspend' || m="no suspendió"
res "vanta-power: con la pantalla bloqueada, suspende" "$m"

m=
limpio; con sh "$ROOT/bin/vanta-power" > /dev/null 2>&1
dicho '^vanta-popup power$' || m="sin argumentos no abrió vanta-popup power"
dicho '^systemctl\|^loginctl\|^pkill' && m="$m; hizo algo sin preguntar"
for par in 'poweroff:ctl poweroff' 'reboot:ctl reboot' 'logout:pkill .*dwl'; do
	limpio; con sh "$ROOT/bin/vanta-power" "${par%:*}" > /dev/null 2>&1
	dicho "${par#*:}" || m="$m; ${par%:*} no hizo nada"
	dicho 'vanta-popup' && m="$m; ${par%:*} preguntó"
done
res "vanta-power: sin argumentos abre el menú; las órdenes directas no preguntan" "$m"

# vanta-idle
idle() { con sh "$ROOT/bin/vanta-idle" "$@" > "$T/out" 2>&1; rc=$?; }
ajustes() { nueva; printf '%s\n' "$@" >> "$C"; limpio; }
m=
for par in ':600' '0:600' 'abc:600' '-3:600' '5:300' '08:480'; do
	ajustes AUTO_LOCK=1 "LOCK_MINUTES=${par%:*}"; idle
	dicho "timeout ${par#*:} vanta-idle fire lock" || m="$m [LOCK_MINUTES='${par%:*}']"
done
res "vanta-idle: un LOCK_MINUTES inválido usa 10 minutos" "$m"
m=
for par in ':300' '0:300' 'abc:300' '-3:300' '1234567:300' '2:120' '09:540'; do
	ajustes SCREEN_OFF=1 "SCREEN_OFF_MINUTES=${par%:*}"; idle
	dicho "timeout ${par#*:} vanta-idle fire off" || m="$m [SCREEN_OFF_MINUTES='${par%:*}']"
done
res "vanta-idle: un SCREEN_OFF_MINUTES inválido usa 5 minutos" "$m"

m=
ajustes SCREEN_OFF=1; idle
dicho 'timeout 300 vanta-idle fire off resume vanta-dpms on after-resume vanta-dpms on$' || m="órdenes: $(una "$REG")"
dicho 'fire lock\|before-sleep' && m="$m; bloquea sin AUTO_LOCK"
res "vanta-idle: solo apagar la pantalla" "$m"
m=
ajustes AUTO_LOCK=1 SCREEN_OFF=1; idle
dicho '^swayidle -w timeout 600 vanta-idle fire lock before-sleep vanta-lock timeout 300 vanta-idle fire off resume vanta-dpms on after-resume vanta-dpms on$' || m="órdenes: $(una "$REG")"
res "vanta-idle: bloqueo y pantalla a la vez" "$m"
m=
ajustes; idle	# un conf de antes, sin las claves nuevas
[ $rc = 0 ] || m="código $rc: $(una "$T/out")"
dicho '^pkill -x .*swayidle' || m="$m; no paró el que corría"
dicho '^vanta-dpms on' || m="$m; pudo dejar la pantalla apagada"
dicho '^swayidle' && m="$m; arrancó swayidle"
res "vanta-idle: sin nada activado, para swayidle y sale bien" "$m"

m=
rm -f "$XDG_RUNTIME_DIR/vanta-hold"
ajustes AUTO_LOCK=1 SCREEN_OFF=1
dispara() { limpio; idle fire lock; idle fire off; }
dispara; { dicho '^vanta-dpms off' && ! dicho 'vanta-popup'; } || m="sin pausa no apagó"
idle hold on; [ -e "$XDG_RUNTIME_DIR/vanta-hold" ] || m="$m; hold on no creó el archivo"
idle hold status; [ "$(cat "$T/out")" = on ] || m="$m; status no dice on"
falso vanta-lock "echo vanta-lock >> '$REG'"
dispara; dicho 'vanta-lock\|vanta-dpms' && m="$m; en pausa actuó: $(una "$REG")"
limpio; idle; dicho 'before-sleep vanta-lock' || m="$m; en pausa ya no bloquea al suspender"
idle hold toggle; [ -e "$XDG_RUNTIME_DIR/vanta-hold" ] && m="$m; toggle no lo quitó"
dispara; { dicho '^vanta-lock' && dicho '^vanta-dpms off'; } || m="$m; al quitar la pausa no actuó"
idle hold toggle; [ -e "$XDG_RUNTIME_DIR/vanta-hold" ] || m="$m; toggle no lo puso"
idle hold off; idle hold status; [ "$(cat "$T/out")" = off ] || m="$m; status no dice off"
idle hold quizas; [ $rc = 1 ] || m="$m; aceptó 'hold quizas'"
limpio; idle cualquiera; { [ $rc = 1 ] && ! dicho swayidle; } || m="$m; un argumento raro arrancó swayidle"
falso vanta-lock ':'
res "vanta-idle: en pausa no bloquea ni apaga, pero sí antes de suspender" "$m"

# vanta-bright, con un monitor DDC de mentira
falso ddcutil "case \"\$*\" in
	detect*) cat '$T/detect' 2>/dev/null ;;
	*getvcp*) [ -e '$T/sin_ddc' ] && exit 1; echo \"VCP 10 C \$(cat '$T/cur') \$(cat '$T/max')\" ;;
	*setvcp*) echo \"ddcutil \$*\" >> '$REG' ;;
esac"
brillo() { con sh "$ROOT/bin/vanta-bright" "$@"; }
monitor() { # ACTUAL MAXIMO
	echo "$1" > "$T/cur"; echo "$2" > "$T/max"
	rm -rf "$XDG_RUNTIME_DIR"/vanta-ddc* "$XDG_RUNTIME_DIR"/vanta-bright*
	printf '1\tDP-1\tFalso\n' > "$XDG_RUNTIME_DIR/vanta-ddc"
	limpio; rm -f "$T/sin_ddc"
}
guardado() { awk -F '\t' '$1 == 1 { print $2 }' "$XDG_RUNTIME_DIR/vanta-ddc-values" 2>/dev/null; }
nueva; echo OSD=0 >> "$C"
monitor 0 100
m=; brillo list 2>/dev/null | grep -q "^ddc:1	Falso	0	DP-1$" || m="el monitor no sale en list"
res "vanta-bright: un brillo de 0 sigue en la lista" "$m"
m=
for par in '5 0' 'x 100' '5 x'; do
	monitor ${par% *} ${par#* }
	brillo list > "$T/out" 2> "$T/err"
	grep -q '^ddc:' "$T/out" && m="$m [aceptó '$par']"
	[ -s "$T/err" ] && m="$m [$par: $(una "$T/err")]"
done
res "vanta-bright: descarta lecturas sin números o con máximo 0" "$m"
monitor 70 100; : > "$T/sin_ddc"
brillo up ddc:1 > /dev/null 2>&1
sleep 0.3
m=; [ -z "$(guardado)" ] || m="guardó $(guardado)"
dicho setvcp && m="$m; cambió el monitor"
res "vanta-bright: sin poder leer el brillo, up no inventa uno" "$m"
if hay flock; then
	m=
	for vuelta in 1 2 3; do
		monitor 0 100; brillo list > /dev/null 2>&1
		for n in 1 2 3 4 5 6 7 8 9 10 11 12; do brillo up ddc:1 > /dev/null 2>&1 & done
		wait
		sleep 0.5
		[ "$(guardado)" = 60 ] || m="$m [vuelta $vuelta: quedó en $(guardado) y no en 60]"
		[ "$(grep setvcp "$REG" | tail -n 1 | awk '{ print $NF }')" = 60 ] || m="$m [vuelta $vuelta: el monitor no terminó en 60]"
	done
	res "vanta-bright: teclas a la vez no pierden pasos" "$m"
else
	omitida "vanta-bright: teclas a la vez" "no hay flock"
fi

# la salida real de un portátil con un monitor: el panel sale como "Invalid display"
monitor 40 100
printf '%s\n' 'Display 1' '   I2C bus:          /dev/i2c-12' '   DRM connector:    card0-HDMI-A-1' \
	'   drm_connector_id: 614' '   Monitor:          MSI:MAG 274F:CE4H045401137' '' 'Invalid display' \
	'   I2C bus:          /dev/i2c-16' '   DRM connector:    card0-eDP-1' '   drm_connector_id: 592' \
	'   Monitor:          BOE::' > "$T/detect"
tab=$(printf '\t') bueno="1${tab}HDMI-A-1${tab}MAG 274F"
m=
brillo detect > "$T/out" 2> "$T/err"
[ "$(cat "$T/out")" = "$bueno" ] || m="detect dio: $(una "$T/out") $(una "$T/err")"
# la caché mala de antes, con un valor guardado de cuando apuntaba a otro monitor
printf '1\teDP-1\tBOE::\n' > "$XDG_RUNTIME_DIR/vanta-ddc"
printf '1\t90\t100\n' > "$XDG_RUNTIME_DIR/vanta-ddc-values"
brillo list 2>/dev/null | grep '^ddc:' > "$T/out"
[ "$(cat "$T/out")" = "ddc:1${tab}MAG 274F${tab}40${tab}HDMI-A-1" ] || m="$m; list con la caché vieja dio: $(una "$T/out")"
echo HDMI-A-1 > "$XDG_RUNTIME_DIR/vanta-selmon"
brillo up > /dev/null 2>&1; sleep 0.3
[ "$(guardado)" = 45 ] || m="$m; la tecla no fue al monitor enfocado"
rm -f "$XDG_RUNTIME_DIR/vanta-selmon" "$T/detect"
res "vanta-bright: el panel inválido no le quita el sitio al monitor externo" "$m"

# vanta-launcher
P="$T/pre fijo"
mkdir -p "$P/bin" "$P/share/vanta" "$T/enlace"
cp "$ROOT/bin/vanta-launcher" "$P/bin/"; chmod +x "$P/bin/vanta-launcher"
echo 'x prueba' > "$P/share/vanta/emoji.txt"
ln -s "$P/bin/vanta-launcher" "$T/enlace/vanta-launcher"
falso vanta-menu "cat > '$T/menu'; exit 1"
m=
for l in "$P/bin/vanta-launcher" "$T/enlace/vanta-launcher"; do
	rm -f "$T/menu"; con "$l" emoji > /dev/null 2>&1
	grep -q prueba "$T/menu" 2>/dev/null || m="$m [$l no encontró la lista]"
done
mkdir -p "$T/otra"; echo 'y otra' > "$T/otra/emoji.txt"
VANTA_SHARE="$T/otra" con "$P/bin/vanta-launcher" emoji > /dev/null 2>&1
grep -q otra "$T/menu" 2>/dev/null || m="$m [no respeta VANTA_SHARE]"
res "vanta-launcher: busca los emojis junto al programa (enlace y espacios)" "$m"
limpio; VANTA_SHARE="$T/nada" con "$P/bin/vanta-launcher" emoji > /dev/null 2>&1
m=; dicho 'vanta-notify' || m="no avisó"
res "vanta-launcher: avisa si no hay lista de emojis" "$m"

# vanta-dwl: /etc/vanta se cambia por una carpeta temporal en una copia del script
SYS="$T/etc/vanta" DW="$T/dwl"
sed "s|^SYS_DIR=/etc/vanta\$|SYS_DIR=$SYS|" "$ROOT/bin/vanta-dwl" > "$T/vanta-dwl"
dwl_nuevo() {
	nueva; echo "DWL_SRC=$DW" >> "$C"
	rm -rf "$SYS" "$DW" "$T/romper" "$T/sin_install"; mkdir -p "$DW" "$T/etc"
	cat > "$DW/config.def.h" <<'FIN'
static const unsigned int borderpx = 1;
#define MODKEY WLR_MODIFIER_ALT
static const Key keys[] = {
	{ MODKEY, XKB_KEY_j, mifuncion, {.v = &algo} },
	{ MODKEY|MIMOD, XKB_KEY_k, mifuncion, {.v = &algo} },
	{ MODKEY, XKB_KEY_F12, mifuncion, {.v = &algo} },
};
FIN
	printf 'all:\n\t@test ! -e %s\nclean:\ninstall:\n\t@test ! -e %s\n' "$T/romper" "$T/sin_install" > "$DW/Makefile"
}
dwlv() { con sh "$T/vanta-dwl" "$@" > "$T/out" 2>&1; rc=$?; }
if ! grep -q "^SYS_DIR=$SYS\$" "$T/vanta-dwl" || ! hay make; then
	omitida "vanta-dwl" "no hay make o cambió la línea SYS_DIR"
elif [ "$(id -u)" = 0 ]; then
	omitida "vanta-dwl" "no se prueba como root"
else
	dwl_nuevo; : > "$T/romper"
	dwlv apply
	m=; [ $rc = 1 ] || m="código $rc: $(una "$T/out")"
	[ -e "$SYS" ] && m="$m; quedó $(ls "$SYS" | tr '\n' ' ')en SYS_DIR"
	[ -e "$DW/config.h" ] && m="$m; quedó config.h"
	[ -s "$XDG_CONFIG_HOME/vanta/keys.conf" ] || m="$m; se perdió tu keys.conf"
	res "vanta-dwl: si no compila y no había nada, lo quita" "$m"

	dwl_nuevo; : > "$T/romper"
	mkdir -p "$SYS"; for x in keys.h look.h keys.conf; do echo "# viejo $x" > "$SYS/$x"; done
	cp "$DW/config.def.h" "$DW/config.h"; echo '/* mio */' >> "$DW/config.h"; cp "$DW/config.h" "$T/want"
	dwlv apply
	m=; [ $rc = 1 ] || m="código $rc"
	for x in keys.h look.h keys.conf; do [ "$(cat "$SYS/$x")" = "# viejo $x" ] || m="$m; $x no volvió"; done
	cmp -s "$DW/config.h" "$T/want" || m="$m; config.h no volvió"
	res "vanta-dwl: si no compila, vuelve a lo de antes" "$m"

	rm -f "$T/romper"; dwlv apply
	m=; [ $rc = 0 ] || m="código $rc: $(una "$T/out")"
	grep -q /etc/vanta/keys.h "$DW/config.h" || m="$m; no enganchó config.h"
	[ "$(cat "$SYS/keys.h")" != '# viejo keys.h' ] || m="$m; no instaló keys.h"
	res "vanta-dwl: si compila, deja la configuración nueva" "$m"

	: > "$T/sin_install"; echo "viejo" > "$SYS/keys.h"; dwlv apply
	m=; [ $rc = 1 ] || m="código $rc"
	[ "$(cat "$SYS/keys.h")" != viejo ] || m="$m; restauró después de compilar bien"
	res "vanta-dwl: si compila pero no instala, no restaura" "$m"

	dwl_nuevo
	mkdir -p "$SYS"; echo viejo > "$SYS/keys.h"
	real=$(command -v install)
	falso install "case \"\$*\" in *look.h*) exit 1 ;; esac; exec '$real' \"\$@\""
	dwlv apply
	rm -f "$F/install"
	m=; [ $rc != 0 ] || m="no falló"
	[ "$(cat "$SYS/keys.h")" = viejo ] || m="$m; keys.h no volvió"
	[ -e "$SYS/look.h" ] && m="$m; quedó look.h"
	[ -e "$DW/config.h" ] && m="$m; quedó config.h"
	res "vanta-dwl: si falla un install intermedio, vuelve a lo de antes" "$m"

	dwl_nuevo; cp "$DW/config.def.h" "$DW/config.h"
	printf 'MOD+j focusstack +1\nMOD+k focusstack -1\n' > "$XDG_CONFIG_HOME/vanta/keys.conf"
	dwlv patched
	m=; grep -q '^// VANTA.*XKB_KEY_j' "$T/out" || m="el MOD+j quedó duplicado"
	grep -q '^	{ MODKEY|MIMOD' "$T/out" || m="$m; quitó un atajo con otro modificador"
	grep -q '^	{ MODKEY, XKB_KEY_F12' "$T/out" || m="$m; quitó un atajo que no está en keys.conf"
	res "vanta-dwl: un atajo de keys.conf no queda duplicado en config.h" "$m"
fi

# vanta-status -r
if [ -r /proc/self/cmdline ]; then
	printf '#!/bin/sh\ntrap '\'': > "$1"; exit'\'' USR1\n: > "$1.listo"\nn=0\nwhile [ $n -lt 100 ]; do sleep 0.1; n=$((n+1)); done\n' > "$T/otro-programa"
	senal() { # GUION MARCA
		rm -f "$2" "$2.listo"
		sh "$1" "$2" > /dev/null 2>&1 & hijo=$!
		n=0; while [ ! -e "$2.listo" ] && [ $n -lt 50 ]; do sleep 0.1; n=$((n+1)); done
		echo $hijo > "$XDG_RUNTIME_DIR/vanta-status.pid"
		sh "$ROOT/bin/vanta-status" -r
		sleep 0.5
	}
	# la barra de verdad corre sin argumentos
	printf '#!/bin/sh\ntrap '\'': > "%s"; exit'\'' USR1\n: > "%s.listo"\nn=0\nwhile [ $n -lt 100 ]; do sleep 0.1; n=$((n+1)); done\n' "$T/marca" "$T/marca" > "$T/vanta-status"
	m=
	senal "$T/otro-programa" "$T/ajeno"
	[ -e "$T/ajeno" ] && m="mandó USR1 a un proceso ajeno"
	kill $hijo 2>/dev/null; wait $hijo 2>/dev/null
	rm -f "$T/marca" "$T/marca.listo"
	sh "$T/vanta-status" > /dev/null 2>&1 & hijo=$!
	n=0; while [ ! -e "$T/marca.listo" ] && [ $n -lt 50 ]; do sleep 0.1; n=$((n+1)); done
	echo $hijo > "$XDG_RUNTIME_DIR/vanta-status.pid"
	sh "$ROOT/bin/vanta-status" -r
	sleep 0.5
	[ -e "$T/marca" ] || m="$m; no refrescó la barra"
	kill $hijo 2>/dev/null; wait $hijo 2>/dev/null
	res "vanta-status -r: solo avisa a la barra" "$m"
else
	omitida "vanta-status -r" "no hay /proc"
fi

# bucle de vanta-status: PATH con lo justo, sin wpctl
mkdir -p "$T/solo"
for x in date sleep rm cat; do ln -s "$(command -v $x)" "$T/solo/$x"; done
for x in vanta-notify vanta-popup vanta-wallpaper; do cp "$F/$x" "$T/solo/"; done
printf '#!/bin/sh\necho "dwlb $*" >> "%s"\n' "$REG" > "$T/solo/dwlb"; chmod +x "$T/solo/dwlb"
nueva; printf 'STATUS_INTERVAL=1\nMODULE_NETWORK=0\n' >> "$C"
mkdir -p "$XDG_STATE_HOME/vanta"; echo aviso > "$XDG_STATE_HOME/vanta/notifications"
rm -f "$XDG_STATE_HOME/vanta/notifications.seen" "$XDG_RUNTIME_DIR/vanta-status.pid"
: > "$XDG_RUNTIME_DIR/wayland-prueba"; limpio
SH=$(command -v sh)
WAYLAND_DISPLAY=wayland-prueba PATH="$T/solo" "$SH" "$ROOT/bin/vanta-status" > /dev/null 2>&1 & hijo=$!
sleep 1.5
m=
kill -0 $hijo 2>/dev/null || m="salió con el compositor vivo"
rm -f "$XDG_RUNTIME_DIR/wayland-prueba"
n=0; while kill -0 $hijo 2>/dev/null && [ $n -lt 40 ]; do sleep 0.1; n=$((n+1)); done
kill -0 $hijo 2>/dev/null && { m="$m; sigue corriendo sin compositor"; kill $hijo; }
wait $hijo 2>/dev/null
[ -e "$XDG_RUNTIME_DIR/vanta-status.pid" ] && m="$m; dejó el archivo del pid"
res "vanta-status: termina cuando muere el compositor" "$m"
m=; dicho '󰂞' || m="el historial sin ver no se marca"
res "vanta-status: avisos sin .seen cuentan como nuevos" "$m"
m=; dicho 'vanta-popup volume' && m="muestra el volumen sin wpctl"
res "vanta-status: sin wpctl no hay icono de volumen" "$m"

# vanta-status: "No apagar" y aviso de lluvia, con el bucle de verdad
for x in vanta-weather; do cp "$F/$x" "$T/solo/"; done
H=$XDG_CACHE_HOME/vanta/widgets/horas
mkdir -p "${H%/*}"
# una vuelta de la barra: hasta que manda el centro
barra() {
	limpio; : > "$XDG_RUNTIME_DIR/wayland-prueba"
	WAYLAND_DISPLAY=wayland-prueba PATH="$T/solo" "$SH" "$ROOT/bin/vanta-status" > /dev/null 2>&1 & hijo=$!
	n=0; while ! dicho 'dwlb -center' && [ $n -lt 40 ]; do sleep 0.1; n=$((n+1)); done
	sleep 0.1
	kill $hijo 2>/dev/null; wait $hijo 2>/dev/null
}
conf_barra() { ajustes STATUS_INTERVAL=1 MODULE_NETWORK=0 "$@"; }
cafe=$(printf '\363\260\205\266') gota=$(printf '\363\260\226\227')
m=
: > "$XDG_RUNTIME_DIR/vanta-hold"
conf_barra SCREEN_OFF=1; barra
dicho "\^lm(vanta-idle hold off).*$cafe.*vanta-popup notif" || m="no sale el icono antes de la campana"
conf_barra; barra; dicho "$cafe" && m="$m; sale sin nada activado"
rm -f "$XDG_RUNTIME_DIR/vanta-hold"
conf_barra AUTO_LOCK=1; barra; dicho "$cafe" && m="$m; sale sin la pausa"
res "vanta-status: icono de no apagar la pantalla" "$m"

m=
ahora=$(date +%s) OFF=19800	# UTC+5:30, para que se note si no se suma
# horas HACE_SEGUNDOS "DENTRO_DE_H:LLUVIA"...
horas() {
	printf 'A %s %s\nN 20 20 50 3\n' $(( ahora - $1 )) $OFF > "$H"; shift
	for par in "$@"; do
		printf 'H %s 20 3 %s\n' "$(date -u -d "@$(( ahora + OFF + ${par%:*} * 3600 ))" '+%Y-%m-%d %H')" "${par#*:}" >> "$H"
	done
}
hh() { x=$(date -u -d "@$(( ahora + OFF + $1 * 3600 ))" +%H); echo "${x#0}"; }
lluvia() { conf_barra RAIN_ALERT=1 WEATHER_CITY=Lima CLOCK_FMT=RELOJ "$@"; barra; }
horas 60 -1:90 0:10 1:49 2:50 3:99; lluvia
dicho "RELOJ  $gota $(hh 2) h^rm" || m="$m [en 2 h: $(grep center "$REG")]"
dicho 'vanta-weather' && m="$m [pidió datos estando frescos]"
horas 60 0:80 1:90; lluvia; dicho "RELOJ  $gota^rm" || m="$m [ahora: $(grep center "$REG")]"
horas 60 0:10 3:40 4:100; lluvia; dicho "$gota" && m="$m [avisó de algo lejano o poco probable]"
horas 60 1:90; conf_barra WEATHER_CITY=Lima; barra; dicho "$gota" && m="$m [avisó sin RAIN_ALERT]"
horas 60 1:90; conf_barra RAIN_ALERT=1; barra; dicho "$gota" && m="$m [avisó sin ciudad]"
horas 60 '1:90^lm(x)' 2:x; lluvia; dicho "$gota\|lm(x)" && m="$m [aceptó un porcentaje raro]"
printf 'A $(x) 0\n' > "$H"; lluvia; dicho "$gota" && m="$m [aceptó una cabecera rara]"
horas 60 1:90; lluvia BAR_POSITION=left; grep -q "^$gota" "$REG" || m="$m [barra vertical: $(una "$REG")]"
horas 3000 1:90; lluvia; { dicho "$gota" && dicho '^vanta-weather update'; } || m="$m [50 min: no avisó o no actualizó]"
horas 14400 1:90; lluvia; { ! dicho "$gota" && dicho '^vanta-weather update'; } || m="$m [4 h: usó datos viejos o no actualizó]"
rm -f "$H"; lluvia; dicho '^vanta-weather update' || m="$m [sin archivo no actualizó]"
res "vanta-status: aviso de lluvia en la hora de la ciudad" "$m"

# vanta-open
m=
nueva; echo "TERMINAL='no-existe-esta-terminal -x'" >> "$C"
limpio; con sh "$ROOT/bin/vanta-open" terminal > /dev/null 2>&1
dicho 'vanta-notify' || m="no avisó"
falso mi-term "echo \"mi-term \$*\" >> '$REG'"
nueva; echo "TERMINAL='A=1 mi-term --uno'" >> "$C"
limpio; con sh "$ROOT/bin/vanta-open" terminal dos > /dev/null 2>&1
dicho '^mi-term --uno dos$' || m="$m; no respeta los argumentos"
res "vanta-open: avisa si la terminal no existe y acepta argumentos" "$m"

# install.sh: solo el bloque de la fuente, con curl y tar de mentira
{ echo 'set -eu'; echo 'say() { echo "$*"; }'; sed -n '/^if ! fc-list/,/^fi$/p' "$ROOT/install.sh"; echo 'echo SIGUE'; } > "$T/fuente.sh"
falso fc-list ':'
falso curl ':'
falso fc-cache 'exit 1'
m=
for x in 'exit 1' ':'; do	# falla tar; falla cp (tar no sacó nada)
	falso tar "$x"
	mkdir -p "$T/tmpf"
	TMPDIR="$T/tmpf" con sh "$T/fuente.sh" > "$T/out" 2>&1
	grep -q SIGUE "$T/out" || m="$m [tar '$x': se abortó]"
	[ -z "$(ls -A "$T/tmpf")" ] || m="$m [tar '$x': dejó el temporal]"
	rm -rf "$T/tmpf"
done
res "install.sh: si falla la fuente de iconos, avisa y sigue" "$m"

# --- i) bandeja ------------------------------------------------------------
sh "$ROOT/tests/tray.sh" || falla "tests/tray.sh" "terminó con error"

# vanta-theme season: el tema navidad en diciembre (fecha de mentira)
for x in dwlb vanta-status vanta-snow makoctl; do falso "$x" ':'; done
falso pgrep 'exit 1'
falso sleep ':'		# el aviso espera a mako
SF=$XDG_STATE_HOME/vanta/navidad
tema() { PATH="$F:$ROOT/bin:$PATH" sh "$ROOT/bin/vanta-theme" "$@" > "$T/out" 2>&1; }
dia() { VANTA_DATE=$1 tema season || m="$m [$1: $(una "$T/out")]"; }
es() { [ "$(lee THEME)" = "$1" ] || m="$m [$2: THEME=$(lee THEME)]"; }
colores() { for k in THEME BAR_BG BAR_FG BAR_DIM BAR_ACCENT BAR_ACCENT_FG BAR_WARN BAR_LINE; do printf '%s ' "$(lee $k)"; done; }
de_cero() { # un tema propio, con alfa y línea
	nueva; limpio; rm -f "$SF"
	echo "THEME=custom BAR_BG=11223344 BAR_FG=aabbcc BAR_DIM=778899 BAR_ACCENT=ff8800 BAR_ACCENT_FG=000000 BAR_WARN=ffee00 BAR_LINE=334455" | tr ' ' '\n' >> "$C"
	antes=$(colores)
}

m=; de_cero
dia 2026-11-30; es custom noviembre
dia 2026-12-01; es navidad diciembre
dia 2026-12-02; dia 2026-12-31; es navidad "segunda entrada"
command sleep 1
[ "$(grep -c '^vanta-notify ' "$REG")" = 1 ] || m="$m [avisos: $(grep -c '^vanta-notify ' "$REG")]"
grep -q '^# mi config' "$C" && grep -q '^COLOR=rojo          # el color' "$C" || m="$m [se perdió algo del conf]"
dia 2027-01-01
[ "$(colores)" = "$antes" ] || m="$m [enero: $(colores)]"
res "navidad: se pone una vez en diciembre y en enero vuelve tu tema tal cual" "$m"

m=; de_cero
dia 2026-12-10
tema set nord || m="$m [set: $(una "$T/out")]"
dia 2026-12-11; es nord "no se repone"
dia 2027-01-02; es nord enero
dia 2027-12-01; es navidad "al año siguiente"
dia 2028-01-01; es nord "vuelve al elegido"
res "navidad: si eliges otro en diciembre se respeta ese año" "$m"

m=; de_cero
dia 2026-12-10; tema set navidad; dia 2027-01-01; es navidad "puesto a mano"
tema set navidad; dia 2027-06-01; es navidad junio
de_cero; VANTA_DATE=2026-12-05 tema set bosque; dia 2026-12-06; es bosque "elegido antes de ponerse"
res "navidad: elegido a mano no se quita" "$m"

m=; de_cero; echo NAVIDAD_AUTO=0 >> "$C"
dia 2026-12-01; es custom apagado
[ "$(colores)" = "$antes" ] || m="$m [cambió colores]"
dicho '^vanta-notify ' && m="$m [avisó]"
vconf set NAVIDAD_AUTO 1; dia 2026-12-02; es navidad "encendido después"
vconf set NAVIDAD_AUTO 0; dia 2026-12-03; es navidad "apagar no cambia el puesto"
dia 2027-01-01; es custom "vuelve aunque esté apagado"
res "navidad: con el interruptor apagado no se pone" "$m"

m=; de_cero
dia 2026-12-15; dia 2027-03-10
[ "$(colores)" = "$antes" ] || m="$m [marzo: $(colores)]"
dia 2027-12-01; es navidad "dic 2027"
de_cero; dia 2026-12-15; dia 2027-12-20; es navidad "apagado todo un año"
dia 2028-01-05
[ "$(colores)" = "$antes" ] || m="$m [tras un año: $(colores)]"
res "navidad: equipo apagado al cambiar de mes o de año" "$m"

m=; de_cero
dia 2026-12-15; vconf set BAR_ACCENT 123456; dia 2027-01-01
es navidad "colores tocados a mano"; [ "$(lee BAR_ACCENT)" = 123456 ] || m="$m [se perdió el acento]"
de_cero; dia 2026-12-15; vconf set BAR_BG 0b1a1299; dia 2027-01-01; es custom "solo la opacidad"
res "navidad: lo editado a mano no se pierde" "$m"

# el fondo de navidad, con el vanta-wallpaper de verdad y un swaybg de mentira
cp "$F/vanta-wallpaper" "$T/wallpaper.falso"
falso vanta-wallpaper "echo \"vanta-wallpaper \$*\" >> '$REG'; exec sh '$ROOT/bin/vanta-wallpaper' \"\$@\""
falso swaybg ':'
falso mpvpaper ':'
W="$HOME/Pictures/Wallpapers"
NAV="$W/vanta-navidad2.png" MIO="$W/mi \"fondo\" de it's  .png"
con_fondo() { # tema propio y un fondo tuyo
	de_cero; rm -rf "$W"; mkdir -p "$W"
	: > "$NAV"; : > "$MIO"; : > "$W/otro.png"; : > "$W/vanta-rojo.png"
	vconf set WALLPAPER "$MIO" WALL_MODE fit; limpio
}
vivo() { WAYLAND_DISPLAY=prueba tema "$@" || m="$m [$*: $(una "$T/out")]"; }
vdia() { VANTA_DATE=$1 vivo season; }
fondo() { [ "$(leer WALLPAPER)" = "${1}x" ] || m="$m [$2: WALLPAPER=$(lee WALLPAPER)]"; }
puestos() { grep -c '^vanta-wallpaper set ' "$REG"; }

m=; con_fondo
vdia 2026-12-01; fondo "$NAV" diciembre
vdia 2026-12-02; [ "$(puestos)" = 1 ] || m="$m [se puso $(puestos) veces]"
vdia 2027-01-01; fondo "$MIO" enero
[ "$(lee WALL_MODE)" = fit ] || m="$m [cambió el modo: $(lee WALL_MODE)]"
res "navidad: pone su fondo y en enero vuelve el tuyo (ruta con espacios y comillas)" "$m"

m=; con_fondo
VANTA_DATE=2026-12-01 vivo season start; fondo "$NAV" "al entrar"
VANTA_DATE=2027-01-01 vivo season start; fondo "$MIO" "al entrar en enero"
[ "$(puestos)" = 0 ] || m="$m [al entrar lo pintó, y luego restore otra vez]"
res "navidad: al entrar solo anota el fondo (lo pinta restore)" "$m"

m=; con_fondo
vdia 2026-12-01; vconf set WALLPAPER "$W/otro.png"; vdia 2027-01-01; fondo "$W/otro.png" enero
es custom enero
res "navidad: si cambiaste el fondo se respeta" "$m"

m=; con_fondo; rm "$NAV"
vdia 2026-12-01; es navidad "sin archivo"; fondo "$MIO" "sin archivo"
vdia 2027-01-01; fondo "$MIO" "sin archivo, enero"
con_fondo; : > "$W/vanta-vanta-navidad2.png"
vdia 2026-12-01; fondo "$W/vanta-vanta-navidad2.png" "choque de nombre"
res "navidad: sin su archivo no toca el fondo" "$m"

m=; con_fondo
vdia 2026-12-01; VANTA_DATE=2026-12-10 vivo set nord; fondo "$MIO" "otro tema"
con_fondo; vdia 2026-12-01; VANTA_DATE=2026-12-10 vivo custom 111111 eeeeee 888888 ff0000; fondo "$MIO" personalizado
con_fondo; vdia 2026-12-01; vconf set THEME nord; vdia 2026-12-02; fondo "$MIO" "tema a mano en el conf"
res "navidad: al elegir otro tema en diciembre vuelve tu fondo" "$m"

m=; con_fondo
VANTA_DATE=2026-12-10 vivo set navidad; fondo "$MIO" "elegido a mano"
con_fondo; vdia 2026-12-01; VANTA_DATE=2026-12-10 vivo set navidad; fondo "$NAV" fijada
vdia 2027-01-01; fondo "$NAV" "fijada, enero"; es navidad enero
res "navidad: a mano no cambia el fondo; fijarla lo deja puesto" "$m"

m=; con_fondo
vdia 2026-12-01; rm "$MIO"; vdia 2027-01-01; fondo "$W/vanta-rojo.png" "el tuyo ya no existe"
con_fondo; rm "$W/vanta-rojo.png"; vdia 2026-12-01; rm "$MIO"; vdia 2027-01-01; fondo "$NAV" "no hay a cuál volver"
con_fondo; vconf set WALLPAPER ""; vdia 2026-12-01; fondo "$NAV" "sin fondo antes"
vdia 2027-01-01; fondo "" "vuelve a vacío"
res "navidad: fondo anterior borrado o vacío" "$m"

m=; con_fondo
vdia 2026-12-01; head -n 11 "$SF" > "$SF.v" && mv "$SF.v" "$SF"	# estado sin los campos del fondo
vdia 2027-01-01; es custom "estado viejo"; fondo "$NAV" "estado viejo"
[ "$(colores)" = "$antes" ] || m="$m [colores: $(colores)]"
res "navidad: un estado sin los campos del fondo no rompe nada" "$m"
cp "$T/wallpaper.falso" "$F/vanta-wallpaper"
rm -f "$F/swaybg" "$F/mpvpaper"

m=; rm -rf "$W"; mkdir -p "$W"; nueva
sh -c 'PATH="$1:$PATH" exec sh "$1/vanta-wallpaper" install "$2"' x "$ROOT/bin" "$ROOT/wallpapers" > "$T/out" 2>&1 || m="$(una "$T/out")"
[ "$(lee WALLPAPER)" = "$W/vanta-rojo.png" ] || m="$m [WALLPAPER=$(lee WALLPAPER)]"
res "fondos: el de fábrica es vanta-rojo.png" "$m"
rm -f "$F/sleep" "$F/pgrep" "$F/dwlb" "$F/vanta-status" "$F/vanta-snow" "$F/makoctl"

# --- j) monitores ----------------------------------------------------------
if [ -f "$ROOT/tests/monitors.sh" ]; then
	sh "$ROOT/tests/monitors.sh" || falla "tests/monitors.sh" "terminó con error"
fi

echo
[ $fallos = 0 ] || { echo "$fallos prueba(s) fallaron"; exit 1; }
echo "Todo bien"
