# Vanta

Escritorio ligerísimo para **dwl**. Todo en C o sh POSIX, sin GTK ni Qt. Se hace y se prueba en Gentoo (OpenRC); en otras distros mira [DEPENDENCIAS.md](DEPENDENCIAS.md).

## Dependencias

Resumen: para compilar, wayland, wayland-protocols, libxkbcommon, pixman y fcft; para usarlo, dwl,
wireplumber, swaybg y wl-clipboard. Todo lo demás es opcional y, si falta, solo se apaga lo suyo.

**La guía paso a paso por distro está en [DEPENDENCIAS.md](DEPENDENCIAS.md):** apt, dnf, pacman, zypper,
portage, xbps, apk, nix, guix, Paludis y CRUX. También explica cómo compilar lo que tu distro no tenga.

## Parte 1: la barra

![barra](docs/barra-hora-y-distro.png)

Un dwlb parcheado (`bar/dwlb`, parche en `bar/dwlb-vanta.patch` sobre kolunmi/dwlb `48dbe00`):

- Flotante: separada de arriba y de los lados (`-margin TOP SIDE`).
- Redondeada (`-radius`), fondo translúcido, píldora en el tag activo y punto bajo los tags ocupados.
- Izquierda: tags, separador e icono + nombre de la app enfocada.
- Centro: hora grande **o** el nombre de tu distro con su icono. Clic = calendario o info del sistema; clic derecho = alternar.
- Derecha: notificaciones, batería, volumen, bluetooth, wifi, fecha y apagado. Cada icono abre su menú justo debajo (ver [Parte 3](#parte-3-v03-menús-temas-notificaciones)); en volumen la rueda sube y baja.
- Clic en un tag cambia de tag aunque dwl no tenga el parche ipc (usa `wtype`).

Consumo medido: dwlb ~8.7 MB RSS (casi todo son fuentes), `vanta-status` ~2 MB. El script de estado solo hace 2 forks por vuelta y solo redibuja si algo cambió.

### Instalar

```sh
git clone https://github.com/CapyIsInsano/Vanta.git ~/.local/share/vanta
cd ~/.local/share/vanta && ./install.sh
```

Luego en `~/.config/dwl/autostart.sh` usa `vanta-autostart` y termina con `exec vanta-bar`
(ejemplo completo en `dwl/autostart.sh`), y corre `vanta-dwl apply` para los atajos, bordes y gaps
(incluye las teclas de volumen, brillo e Impr). Fuera de Gentoo, mira el [Paso 0 de DEPENDENCIAS.md](DEPENDENCIAS.md#paso-0-dwl-y-los-atajos).
`dwl/config.h.snippet` es de la v0.1 y ya no hace falta.

### Configurar

Todo está en `~/.config/vanta/vanta.conf` (hora o distro en el centro, márgenes, radio, colores, fuentes, MODKEY).
Los cambios de la parte de estado se aplican solos; los de aspecto de la barra al reiniciar la sesión.

### Comandos

| Comando | Qué hace |
|---|---|
| `vanta-bar` | Lanza la barra con tu config (va al final de autostart) |
| `vanta-status -r` | Refresca la barra al instante |
| `vanta-action vol-up\|vol-down\|mute\|wifi\|center\|tag N` | Acciones de la barra y teclas |
| `vanta-power` | Menú de apagado (Mod+Shift+Esc); el icono de la barra usa `vanta-popup power` |

## Parte 2: lanzador, fondos y ajustes

| Tecla | Qué abre | Hecho con | RAM |
|---|---|---|---|
| Mod+P | Lanzador: apps con icono ordenadas por uso, buscador, y como "apps" extra Emojis, Portapapeles, Calculadora, Fondos, Ajustes | C propio (`vanta-menu`) | solo abierto |
| Mod+Shift+E / Mod+Shift+V | Emojis / historial del portapapeles | `vanta-menu` + sh (`vanta-clip`) | solo abierto |
| Mod+W | Selector de wallpaper con miniaturas (en caché) | C propio (`vanta-wall`) | ~15 MB abierto, 0 cerrado |
| Mod+, | Ajustes con pestañas | C propio (`vanta-settings`) | ~15 MB abierto, 0 cerrado |

Los programas en C comparten `ui/` (≈1400 líneas): layer-shell + pixman + fcft + xkbcommon,
las mismas librerías que ya usa la barra. Sin GTK ni Qt. Solo redibujan cuando mueves el mouse o tecleas.

**Pestañas de Ajustes:** Usuario (tu info, foto de `~/.config/vanta/face/`), General (barra y estado), Apps por defecto,
Atajos de teclado (editar, grabar combinación, reordenar, borrar), Apariencia e iconos (acento, opacidad,
tema de iconos, fuentes, fondo), Pantallas (resolución, Hz, escala, posición, rotación con wlr-randr),
Complementos (wifi, bluetooth y audífonos, portapapeles, luz nocturna, notificaciones, bloqueo automático)
y Créditos con el botón **Actualizar** (git pull de este repo + `install.sh`).

### Atajos

dwl compila sus atajos, así que Vanta los guarda en `~/.config/vanta/keys.conf` (formato `COMBO ACCION ARGS`) y
`vanta-dwl apply` (antes `vanta-keys`, que sigue funcionando) los convierte a C en `/etc/vanta/keys.h`, engancha tu savedconfig una sola vez
(deja copia `.vanta-bak` y comenta las líneas que pasan a keys.conf) y corre `sudo emerge -1 gui-wm/dwl`.
La primera vez importa los atajos que ya tienes en tu `config.h`. Los `TAGKEYS` (Mod+1..9) y Ctrl+Alt+F1..F12 se quedan en config.h.
Como Mod+, era "monitor anterior" en dwl, ese atajo y su par pasan a Mod+← y Mod+→.

### Comandos nuevos

| Comando | Qué hace |
|---|---|
| `vanta-launcher [apps\|emoji\|clip\|calc\|run]` | Lanzador y sus modos |
| `vanta-clip daemon\|pick\|clear` | Historial del portapapeles (texto, 50 entradas) |
| `vanta-wallpaper set RUTA\|restore\|random\|pick` | Fondo con swaybg, recordado en vanta.conf |
| `vanta-dwl init\|defaults\|header\|patched\|apply` | Atajos, MODKEY, bordes y gaps de dwl |
| `vanta-settings [pestaña]` | Ajustes |
| `vanta-open terminal\|browser\|files\|editor` | Abre tu app por defecto |
| `vanta-update [check]` | Actualiza desde GitHub |
| `vanta-autostart` | Arranca lo que activaste en Complementos |
| `vanta-popup wifi\|volume\|battery\|bluetooth\|calendar\|power\|notif\|system` | Menús de la barra (`system` = info del sistema) |
| `vanta-theme list\|set\|custom\|apply` | Temas |
| `vanta-notify [-u nivel] TÍTULO [TEXTO]` / `daemon` / `mute on\|off\|toggle` | Notificaciones |
| `vanta-shot area\|full\|output` | Capturas (`vanta-snip` elige el área) |
| `vanta-cursor list\|set TEMA` | Cursor de dwl |
| `vanta-lock` | Bloquear la pantalla |
| `vanta-osd volume\|brightness` | Aviso de volumen/brillo |
| `vanta-snip` | Elegir un área de la pantalla (lo usa `vanta-shot`) |
| `vanta-bright list\|set ID %\|up\|down` | Brillo por monitor (portátil con brightnessctl, externos con ddcutil) |
| `vanta-notify history\|clear` | Historial de notificaciones |
| `vanta-widgets [edit\|stop\|restart]` | Widgets del escritorio y su editor |
| `vanta-weather set "Ciudad"\|update` | Clima del widget |
| `vanta-wallpaper install DIR\|dir` | Copia fondos sin duplicar / imprime tu carpeta Wallpapers |
| `vanta-idle` | Bloqueo automático con swayidle |

## Parte 3 (v0.3): menús, temas, notificaciones

**Menús bajo cada icono.** Clic en un icono de la barra y sale un menú pegado justo debajo (no al centro),
se cierra con clic afuera, Esc, o con el mismo icono. Es un solo programa en C (`vanta-popup`, ~10 MB mientras está abierto, 0 cerrado):

| Icono | Clic izquierdo | Otros |
|---|---|---|
| Campana | Historial, no molestar, limpiar | solo si NOTIFICATIONS=1 |
| Batería | Batería, brillo (brightnessctl), perfil de energía (powerprofilesctl) | |
| Volumen | Salida y micrófono con barras, elegir salida | clic der. = silenciar, rueda = volumen |
| Bluetooth | Encender, conectar dispositivos emparejados | icono nuevo, lee /sys (0 forks) |
| Wi-Fi | Redes, conectar (pide contraseña ahí mismo), apagar, nmtui | clic der. = encender/apagar |
| Fecha / hora grande | Calendario | clic der. en el centro = hora ↔ distro |
| Apagar | Bloquear, cerrar sesión, suspender, reiniciar, apagar (con confirmación) | |

La barra le pasa al menú dónde se hizo clic (`VANTA_X`, `VANTA_Y`, `VANTA_OUTPUT`), así que funciona en cada monitor.

**Ventanas con bordes y separación.** `BORDER_PX`, `GAP_INNER`, `GAP_OUTER`, `GAPS_SINGLE` en vanta.conf (o Ajustes > General).
Sin parches a dwl: `vanta-dwl apply` genera `/etc/vanta/look.h` con un `tile`/`monocle` con gaps y los colores del tema,
y recompila. Sin esquinas redondeadas a propósito (eso pide SceneFX, que es pesado).

**MODKEY Alt/Super arreglado.** El selector de Ajustes ahora sí cambia el `MODKEY` de dwl (`#define MODKEY VANTA_MODKEY`),
y al grabar un atajo la tecla elegida se guarda como `MOD` y la otra como `ALT+`/`SUPER+`.

**Temas.** `vanta-theme set vanta|violeta|noche|catppuccin|nord|gruvbox|rosa|bosque|claro` o `vanta-theme custom FONDO TEXTO TENUE ACENTO`.
Cambia al instante la barra, mako, el lanzador y las ventanas de Vanta; los bordes de ventana necesitan `vanta-dwl apply`.

**Notificaciones.** `vanta-notify daemon` arranca mako con los colores del tema; `vanta-notify mute toggle` (Mod+Shift+N)
o la campana activan no molestar. Vanta avisa por ahí cuando algo falla (compilar dwl, conectar wifi, capturas).

**Capturas (opcionales).** Con `SCREENSHOTS=1`: Impr = elegir área, Shift+Impr = pantalla completa (desde 0.4.2). Se guardan en
`~/Pictures/Screenshots` y se copian al portapapeles. Si no las activas, las teclas no hacen nada.

**Cursores.** Ajustes > Apariencia lista los temas de cursor con vista previa. `vanta-cursor set TEMA` escribe
`~/.config/vanta/env` y agrega una línea a `~/.config/dwl/session.sh` (con copia `.vanta-bak`) para que solo dwl lo use;
Niri no se entera. Vale al volver a entrar. dwl fija el tamaño en 24.

Si ya tenías keys.conf, `vanta-dwl init` le agrega una sola vez los atajos nuevos (Impr, Shift+Impr, Mod+Shift+N) si están libres.

## 0.3.1

- La barra muestra la app enfocada como **icono + nombre** ("Zen Browser", "LibreWolf") en vez del título entero de la ventana.
  El nombre sale del `.desktop` de la app (por `app_id`, archivo `org.algo.App.desktop` o `StartupWMClass`) y el icono
  del PNG de tu tema de iconos o hicolor. Si no hay PNG usa un icono de Nerd Font; si no hay `.desktop`, arregla el `app_id`
  (`org.kde.dolphin` → "Dolphin"). Se resuelve una vez por app y queda en caché, así que cambiar de pestaña ya ni redibuja la barra.
  `BAR_TITLE=title` (o Ajustes > General > Ventana enfocada) vuelve al título completo.

## 0.4

- **Separación y bordes con una sola ventana.** Antes `GAPS_SMART=1` (por defecto) los quitaba con una ventana;
  ahora la opción es `GAPS_SINGLE=1` (Ajustes > General > "Separación con una sola ventana"). Pide Aplicar en Atajos.
- **Clic en la distro** (centro de la barra en modo distro): nombre con su apellido correcto (`Gentoo GNU/Linux`,
  `Alpine BusyBox/Linux`, según si el sistema usa glibc), de qué distro deriva o si es madre, y RAM, disco /, CPU con
  temperatura, GPU, kernel, sesión, paquetes instalados y tiempo encendida. Todo leído de /proc y /sys al abrir,
  sin procesos extra. Clic derecho sigue alternando hora/distro.
- **Foto de perfil** desde `~/.config/vanta/face/` (se crea sola; se usa la primera png/jpg). Botón "Abrir carpeta" en Usuario.
- **Fondos de video** (`.mp4 .webm .mkv .mov .gif`) con mpvpaper: decodificación por hardware, pausa automática cuando
  las ventanas tapan el fondo, copia optimizada (sin audio, a la altura de tu pantalla, máx. 30 fps) hecha una vez en
  segundo plano, y fotograma fijo con batería (`VIDEO_ON_BATTERY`). El selector muestra miniatura con ▶.
  Ojo: con ventanas transparentes el fondo se sigue viendo, así que no se pausa.
- **Bloqueo de pantalla**: `vanta-lock` (Mod+Ctrl+L, menú de apagado, bloqueo automático y antes de suspender) con
  tu fondo y los colores del tema; con swaylock-effects añade reloj y desenfoque.
- **OSD**: barrita de volumen y brillo al usar las teclas (`vanta-osd`, una sola instancia, se cierra a los 1.5 s,
  no toma el teclado ni el ratón). `OSD=0` lo apaga.
- **Ocultar la barra**: Mod+B (las ventanas usan ese espacio). Mic mute en XF86AudioMicMute.
- **Esquinas redondeadas de ventanas: no incluidas.** dwl 0.7 dibuja con el renderer de wlroots, que no redondea;
  hace falta parchear dwl con SceneFX (`gui-libs/scenefx`, GURU), que cambia el renderer y sube el consumo.

## 0.4.1

- La GPU de la info del sistema sale con nombre ("Intel Iris Xe Graphics") aunque no tengas `sys-apps/hwdata`:
  tabla embebida de GPUs Intel/AMD/NVIDIA (`ui/gpu_ids.h`, ~2400 modelos), luego el `pci.ids` del sistema y al final
  "Intel (8086:xxxx)". Idea del gpu.c de zukifetch. Para regenerar la tabla: `tools/gen_gpu_ids.py pci.ids > ui/gpu_ids.h`.

## 0.4.2

- **Capturas**: Impr ya no captura todo de golpe: oscurece la pantalla, arrastras un recuadro (puedes rehacerlo) y
  **Espacio** o Enter captura; sin recuadro, Espacio captura el monitor entero; Esc cancela. Es `vanta-snip`, propio
  (vanta-ui), vive solo mientras eliges. Shift+Impr captura todo. Tu keys.conf se actualiza solo al correr `vanta-dwl init/apply`.
- **Foto de perfil** recortada en círculo de verdad (con antialiasing), sin esquinas.

## 0.4.3

- Ajustes: el scroll ya funciona en cualquier pestaña desde que abres el menú (antes la columna derecha de Apariencia/Pantallas ignoraba la rueda). Scroll suave con touchpad y teclas RePág/AvPág/Inicio/Fin.
- Selectores ‹ › (iconos, cursor, resolución): la rueda podía dar un índice negativo y crashear; arreglado.
- Valores con espacios o comillas (tema de cursor, rutas de fondo) ya no rompen vanta.conf ni ~/.config/vanta/env.
- El daemon de notificaciones arranca en segundo plano (no retrasa el autostart).
- dwlb: la caché de iconos de apps ya no libera un icono que la barra está mostrando.

## 0.5

- **Brillo por monitor.** El menú de batería tiene una barra por pantalla: la del portátil y cada monitor externo
  por DDC/CI (`ddcutil`, opcional; ver [DEPENDENCIAS.md](DEPENDENCIAS.md#brillo-de-monitores-externos-ddcutil)).
  Las teclas de brillo cambian el monitor enfocado. `ddcutil` solo corre al buscar monitores (una vez por sesión)
  y al soltar la barra; las teclas seguidas se juntan en una sola orden al monitor.
- **Historial de notificaciones.** mako avisa a `vanta-notify log` de cada notificación (también en no molestar) y queda
  en `~/.local/state/vanta/notifications` (últimas 100). La campana muestra las 6 más nuevas con app, hora y texto,
  y se marca cuando hay nuevas sin ver. "Borrar historial" lo vacía.
- **Batería baja.** Aviso al bajar de `BAT_LOW` (15 % por defecto, Ajustes > Complementos) y otro crítico al 5 % que se ve
  aunque estés en no molestar. Uno por nivel cada vez que se descarga.
- **Batería de dispositivos Bluetooth** en su menú (audífonos, mouse, controles), del kernel o de BlueZ.
- **Info del sistema:** tipo y velocidad de la RAM (de udev, sin root) y el shell que de verdad usas en tu terminal
  (antes salía el de login, `$SHELL`).
- **Tabla de GPUs por familias:** Intel, AMD/ATI, NVIDIA, 3dfx y otras (Matrox, S3, VIA, virtuales…), cada una de la
  más antigua a la más nueva, con las Radeon viejas como "ATI".
- **Apps por defecto:** botones con las apps que tienes instaladas (PCManFM, Thunar, foot, kitty…). Las de terminal
  (nvim, yazi) siguen a tu terminal.
- **Arreglos:** Mod+Shift+Enter abría siempre kitty (ahora usa `vanta-open terminal`); el cursor elegido no se veía en
  dwl porque dwl carga el tema "default" (ahora usa el de Vanta sin tocar `~/.icons/default`). Los dos piden
  **Atajos > Aplicar una vez** y volver a entrar.

## 0.5.1

- **Ajustes > Dependencias:** lista todo lo que usa Vanta (para compilar, obligatorio y opcional) con qué hace cada cosa
  y si la tienes instalada. En Gentoo muestra el paquete (y si es de GURU) y "Copiar emerge" copia el comando con lo que
  falta; en otras distros copia la lista. Se revisa al abrir la pestaña: busca en PATH y archivos, sin procesos salvo
  un `pkg-config`/`fc-list` juntos.

## 0.6

![widgets](docs/widgets.png)

- **Widgets en el escritorio** (`vanta-widgets`, C propio): reloj, sistema, clima, calendario, música y notas. Siempre
  visibles, debajo de las ventanas, con los colores del tema (cambian al instante al cambiar de tema).
  Se activan o apagan en Ajustes > Complementos, juntos o uno por uno; con todos apagados no queda ningún proceso.
- **Editar widgets** (Ajustes > Complementos, o "Editar widgets" en el lanzador): cierra Ajustes y abre un escritorio limpio.
  Arrastra para acomodar (se pegan a los bordes y entre ellos; con Shift no), clic para elegir uno y cambiarle el tamaño,
  quitarle la tarjeta o quitarlo; los quitados se agregan desde arriba.
- **Datos en disco:** el clima, la canción y la carátula se guardan en `~/.cache/vanta/widgets` y las notas en
  `~/.config/vanta/notas.txt` (clic en el widget abre tu editor). CPU, RAM, disco y temperatura se leen de /proc y /sys cada 5 s.
  Solo se repinta lo que cambió, y si una ventana los tapa por completo se detienen.
- **Clima:** escribe tu ciudad en Ajustes > Complementos > Ubicación ("Ciudad" o "Ciudad, País"). Sale de
  [Open-Meteo](https://open-meteo.com/) (gratis para uso no comercial, sin cuenta), cada 30 min. Solo se manda esa ciudad y
  sus coordenadas; sin ciudad no se consulta nada.
- **Música:** usa `playerctl` (opcional, `media-sound/playerctl`).
- **Tema `vanta`:** negro, rojo oscuro y rojo; es el nuevo por defecto. Si seguías en `violeta` (el de fábrica anterior),
  `install.sh` te cambia una sola vez; `vanta-theme set violeta` lo regresa. Los bordes de ventana piden Atajos > Aplicar.
- **Fondos incluidos** (`wallpapers/`): se copian a la carpeta Wallpapers (o wallpapers) de tus imágenes. Si ya tienes la
  misma imagen, aunque tenga otro nombre, no se copia, y nunca se reemplaza un archivo tuyo. Si borras uno, no regresa.

## 0.6.1

- **Widgets en varios monitores:** cada widget puede ir en el monitor que quieras. "Editar widgets" se abre en todos a la vez:
  arrastra un widget de uno a otro, o elígelo y usa el botón "A HDMI-A-1" (el siguiente monitor). "Todos aquí" los junta en ese.
- Si desconectas un monitor, sus widgets se pasan al otro y regresan solos cuando lo vuelves a conectar.
- En `vanta.conf`: `WIDGET_CLOCK_OUTPUT=HDMI-A-1` (igual con SYSTEM, WEATHER, CALENDAR, MUSIC y NOTES). `WIDGETS_OUTPUT` es el
  monitor de los que no tienen uno propio.
- Sigue siendo un solo proceso. Cada monitor extra con widgets suma su imagen en RAM (unos 8 MB en 1920x1080); sin widgets, nada.

## 0.7: rediseño, parte 1

![menú del sistema](docs/v07-sistema.png)

- **Menú del sistema nuevo** (clic en la distro de la barra, o `vanta-popup system`): gráfica de GPU, tu distro, CPU y GPU en
  números de siete segmentos, señal del CPU con reloj y un diagnóstico con temperatura, energía, memoria, disco, kernel,
  procesador, **socket**, RAM (generación, velocidad y módulos), gráficos, sesión y tiempo encendida.
  Mide cada medio segundo leyendo /proc y /sys, solo mientras está abierto.
- **Socket del CPU:** el dato exacto del firmware pide root, así que se deduce de la familia y modelo del procesador. Si no lo
  reconoce o se equivoca, escríbelo en `vanta.conf`: `CPU_SOCKET='AM4'`.
- **Mapa de distros** (clic en tu distro dentro del menú):

  ![mapa](docs/v07-mapa.png)

  arrastra para moverte, rueda para acercarte, clic en cualquiera para ver de dónde sale. La tuya va marcada con todo su camino
  (Debian → Ubuntu → Linux Mint). Esc o Volver regresa al menú. Teclado: flechas, `+`, `-`, Inicio. Si tu distro no está en la
  lista se cuelga de su madre según `ID_LIKE`. Las que no tienen logo en la Symbols Nerd Font salen con su inicial.
- **Lanzador nuevo** (`vanta-menu`, C propio):

  ![lanzador](docs/v07-lanzador.png)

  ya no usa `fuzzel` ni `bc` (puedes desinstalarlos). Busca sin acentos por nombre, descripción, palabras clave y comando;
  si escribes una cuenta (`200+16%`, `sqrt(2)*5`) da el resultado y Enter lo copia. Conserva los usos que tenía fuzzel.
  Emojis, portapapeles, calculadora, ejecutar y el menú de apagado usan la misma ventana.
  Teclas: flechas o Tab, RePág/AvPág, Ctrl+U borra, Ctrl+V pega, Esc o la misma tecla cierra.
- **Arreglos:** `vanta-dwl apply` se cortaba sin avisar si no había atajos nuevos que agregar; los atajos de Vanta que borrabas en
  Ajustes volvían; temperatura en CPUs AMD; una red guardada "micasa" hacía pasar por conocida a "casa"; las ventanas de Vanta
  podían quedarse gastando CPU con dibujos muy seguidos; ajustes lanzaba `nmcli` y `bluetoothctl` en cada redibujo; soltar la
  captura en otro monitor rompía la selección; `STATUS_INTERVAL=0` tumbaba la barra de estado; una optimización de video
  interrumpida bloqueaba las siguientes.

## 0.7.1

- **Transparencia de los widgets:** Ajustes > Complementos > Transparencia del fondo la cambia en todos a la vez; en "Editar
  widgets" eliges uno y tiene su propia barra. En `vanta.conf`: `WIDGETS_TRANSPARENCY` y `WIDGET_CLOCK_TRANSPARENCY` (igual con
  los demás). Pasando de 50 % el texto lleva sombra para que se lea sobre la imagen.
- **CPU y GPU** en el menú del sistema: números inclinados, y parpadean mientras estén al 100 %.

## Licencia

Las imágenes de `wallpapers/` son de sus autores y no están bajo la GPL. Datos del clima: Open-Meteo.com (CC BY 4.0).

`bar/dwlb` es GPL-3.0 (de kolunmi/dwlb). `ui/stb_image.h` y `bar/dwlb/stb_image.h` son dominio público (Sean Barrett). `ui/gpu_ids.h` sale de la base pci.ids (BSD-3-Clause o GPL-2.0+). `ui/nanosvg.h` y `ui/nanosvgrast.h` son zlib (Mikko Mononen, ver `ui/LICENSE.nanosvg`). Los años y parentescos del mapa salen en su mayoría de [Linux Distribution Timeline](https://github.com/FabioLolix/LinuxTimeline). Los logos son de sus proyectos. El resto del repo también se distribuye como GPL-3.0.
