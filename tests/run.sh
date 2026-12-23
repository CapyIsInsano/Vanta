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

# --- c) conf_set (ui.c) frente a vanta-conf --------------------------------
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
	if ! { CFLAGS=-O0 make -s -C "$T/ui" ui.o $protos &&
		(cd "$T/ui" && cc -std=c11 -D_GNU_SOURCE -I. $(pkg-config --cflags $PKGS) -o "$CSET" \
			"$ROOT/tests/conf_set.c" ui.o $protos $(pkg-config --libs $PKGS) -lm); } > "$T/err" 2>&1; then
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

echo
[ $fallos = 0 ] || { echo "$fallos prueba(s) fallaron"; exit 1; }
echo "Todo bien"
