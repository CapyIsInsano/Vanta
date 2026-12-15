# Vanta

Escritorio ligerísimo para **dwl** en Gentoo (OpenRC). Todo en C o sh POSIX, sin GTK ni Qt.

## Dependencias (Gentoo)

**Obligatorias para compilar** (`install.sh` las revisa con pkg-config):

| Paquete | Para qué |
|---|---|
| `dev-libs/wayland`, `dev-util/wayland-scanner`, `dev-libs/wayland-protocols` | Wayland y sus protocolos |
| `media-libs/fcft` | Texto (barra, ajustes, menús) |
| `x11-libs/pixman` | Dibujo |
| `x11-libs/libxkbcommon` | Teclado en ajustes y menús |
| `virtual/pkgconfig`, gcc y make | Compilar |

```sh
sudo emerge -av dev-libs/wayland dev-util/wayland-scanner dev-libs/wayland-protocols media-libs/fcft x11-libs/pixman x11-libs/libxkbcommon
```

**Obligatorias para usarlo:**

| Paquete | Para qué |
|---|---|
| `gui-wm/dwl` (con savedconfig) | El compositor |
| `gui-apps/fuzzel` (GURU) | Lanzador, emojis, portapapeles, calculadora |
| `media-video/wireplumber` (wpctl, con PipeWire) | Volumen e icono de sonido |
| `gui-apps/swaybg` | Fondo de pantalla |
| `gui-apps/wl-clipboard` | Copiar emojis/capturas e historial del portapapeles |
| Symbols Nerd Font | Iconos (install.sh la descarga si falta) |

**Opcionales** (si falta alguna, solo se apaga lo suyo). Las marcadas (GURU) vienen del overlay GURU (`eselect repository enable guru`):

| Paquete | Qué activa |
|---|---|
| `gui-apps/wtype` (GURU) | Cambiar de tag con clic en la barra (dwl sin parche ipc) |
| `net-misc/networkmanager` | Menú de Wi-Fi (nmcli) y nmtui |
| `net-wireless/bluez` | Menú de Bluetooth (bluetoothctl) |
| `gui-apps/mako` + `x11-libs/libnotify` | Notificaciones y no molestar (sin libnotify usa gdbus de `dev-libs/glib`) |
| `gui-apps/grim` | Capturas (el área se elige con `vanta-snip`, propio; `gui-apps/slurp` solo para `vanta-shot output`) |
| `app-misc/brightnessctl` (GURU) | Brillo en el menú de batería y teclas de brillo |
| `sys-power/power-profiles-daemon` | Perfil de energía en el menú de batería |
| `gui-apps/wlr-randr` (GURU) | Pestaña Pantallas |
| `gui-apps/wlsunset` (GURU) | Luz nocturna |
| `gui-apps/swayidle` + `gui-apps/swaylock` | Bloqueo automático |
| `sys-devel/bc` | Calculadora del lanzador |
| `dev-vcs/git` | Botón Actualizar |
| Un tema de cursor (p. ej. `x11-themes/adwaita-icon-theme`) | Cursores en Apariencia |
| `gui-apps/swaylock` (o `gui-apps/swaylock-effects` (GURU), con reloj y desenfoque) | Bloqueo de pantalla |
| `gui-apps/mpvpaper` (GURU) | Fondos de video |
| `media-video/ffmpeg` | Miniaturas y copia optimizada de los fondos de video |
| `media-libs/libva-intel-media-driver` | Video por hardware en tu Iris Xe (fondos de video sin gastar CPU) |
| `sys-apps/hwdata` | Nombre de la GPU en la info del sistema |

## Parte 1: la barra

![barra](docs/barra-hora-y-distro.png)

Un dwlb parcheado (`bar/dwlb`, parche en `bar/dwlb-vanta.patch` sobre kolunmi/dwlb `48dbe00`):

- Flotante: separada de arriba y de los lados (`-margin TOP SIDE`).
- Redondeada (`-radius`), fondo translúcido, píldora en el tag activo y punto bajo los tags ocupados.
- Izquierda: tags, separador y título de la ventana.
- Centro: hora grande **o** el nombre de tu distro con su icono. Clic en el centro para alternar.
- Derecha: batería, volumen (clic = silenciar, rueda = subir/bajar), wifi (clic = nmtui), fecha y botón de apagado (menú con fuzzel).
- Clic en un tag cambia de tag aunque dwl no tenga el parche ipc (usa `wtype`).

Consumo medido: dwlb ~8.7 MB RSS (casi todo son fuentes), `vanta-status` ~2 MB. El script de estado solo hace 2 forks por vuelta y solo redibuja si algo cambió.

### Instalar

```sh
git clone https://github.com/CapyIsInsano/Vanta.git ~/.local/share/vanta
cd ~/.local/share/vanta && ./install.sh
```

Luego en `~/.config/dwl/autostart.sh` usa `vanta-autostart` y termina con `exec vanta-bar`
(ejemplo completo en `dwl/autostart.sh`), y corre `vanta-keys apply` para los atajos. Para que las teclas de volumen refresquen la barra al instante, mira `dwl/config.h.snippet`.

### Configurar

Todo está en `~/.config/vanta/vanta.conf` (hora o distro en el centro, márgenes, radio, colores, fuentes, MODKEY).
Los cambios de la parte de estado se aplican solos; los de aspecto de la barra al reiniciar la sesión.

### Comandos

| Comando | Qué hace |
|---|---|
| `vanta-bar` | Lanza la barra con tu config (va al final de autostart) |
| `vanta-status -r` | Refresca la barra al instante |
| `vanta-action vol-up\|vol-down\|mute\|wifi\|center\|tag N` | Acciones de la barra y teclas |
| `vanta-power` | Menú de bloquear / cerrar sesión / suspender / reiniciar / apagar |

## Parte 2: lanzador, fondos y ajustes

| Tecla | Qué abre | Hecho con | RAM |
|---|---|---|---|
| Mod+P | Lanzador: apps con icono ordenadas por uso, buscador, y como "apps" extra Emojis, Portapapeles, Calculadora, Fondos, Ajustes | fuzzel + sh | solo abierto |
| Mod+Shift+E / Mod+Shift+V | Emojis / historial del portapapeles | fuzzel + sh (`vanta-clip`) | solo abierto |
| Mod+W | Selector de wallpaper con miniaturas (en caché) | C propio (`vanta-wall`) | ~15 MB abierto, 0 cerrado |
| Mod+, | Ajustes con pestañas | C propio (`vanta-settings`) | ~15 MB abierto, 0 cerrado |

Las dos ventanas en C comparten `ui/` (≈1000 líneas): layer-shell + pixman + fcft + xkbcommon,
las mismas librerías que ya usa la barra. Sin GTK ni Qt. Solo redibujan cuando mueves el mouse o tecleas.

**Pestañas de Ajustes:** Usuario (tu info, foto de `~/.face`), General (barra y estado), Apps por defecto,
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
| `vanta-popup wifi\|volume\|battery\|bluetooth\|calendar\|power\|notif` | Menús de la barra |
| `vanta-theme list\|set\|custom\|apply` | Temas |
| `vanta-notify [-u nivel] TÍTULO [TEXTO]` / `daemon` / `mute on\|off\|toggle` | Notificaciones |
| `vanta-shot area\|full\|output` | Capturas (`vanta-snip` elige el área) |
| `vanta-cursor list\|set TEMA` | Cursor de dwl |
| `vanta-lock` | Bloquear la pantalla |
| `vanta-osd volume\|brightness` | Aviso de volumen/brillo |
| `vanta-popup system` | Info del sistema |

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

**Temas.** `vanta-theme set violeta|noche|catppuccin|nord|gruvbox|rosa|bosque|claro` o `vanta-theme custom FONDO TEXTO TENUE ACENTO`.
Cambia al instante la barra, mako, el lanzador y las ventanas de Vanta; los bordes de ventana necesitan `vanta-dwl apply`.

**Notificaciones.** `vanta-notify daemon` arranca mako con los colores del tema; `vanta-notify mute toggle` (Mod+Shift+N)
o la campana activan no molestar. Vanta avisa por ahí cuando algo falla (compilar dwl, conectar wifi, capturas).

**Capturas (opcionales).** Con `SCREENSHOTS=1`: Impr = pantalla completa, Shift+Impr = área. Se guardan en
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

## Licencia

`bar/dwlb` es GPL-3.0 (de kolunmi/dwlb). `ui/stb_image.h` y `bar/dwlb/stb_image.h` son dominio público. `ui/gpu_ids.h` sale de la base pci.ids (BSD-3-Clause o GPL-2.0+) (Sean Barrett). El resto del repo también se distribuye como GPL-3.0.
