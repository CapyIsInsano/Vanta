# Vanta

Escritorio ligerísimo para **dwl** en Gentoo (OpenRC). Todo en C o sh POSIX, sin GTK ni Qt.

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
`vanta-keys apply` los convierte a C en `/etc/vanta/keys.h`, engancha tu savedconfig una sola vez
(deja copia `.vanta-bak` y comenta las líneas que pasan a keys.conf) y corre `sudo emerge -1 gui-wm/dwl`.
La primera vez importa los atajos que ya tienes en tu `config.h`. Los `TAGKEYS` (Mod+1..9) y Ctrl+Alt+F1..F12 se quedan en config.h.
Como Mod+, era "monitor anterior" en dwl, ese atajo y su par pasan a Mod+← y Mod+→.

### Comandos nuevos

| Comando | Qué hace |
|---|---|
| `vanta-launcher [apps\|emoji\|clip\|calc\|run]` | Lanzador y sus modos |
| `vanta-clip daemon\|pick\|clear` | Historial del portapapeles (texto, 50 entradas) |
| `vanta-wallpaper set RUTA\|restore\|random\|pick` | Fondo con swaybg, recordado en vanta.conf |
| `vanta-keys init\|defaults\|header\|apply` | Atajos de dwl desde keys.conf |
| `vanta-settings [pestaña]` | Ajustes |
| `vanta-open terminal\|browser\|files\|editor` | Abre tu app por defecto |
| `vanta-update [check]` | Actualiza desde GitHub |
| `vanta-autostart` | Arranca lo que activaste en Complementos |

## Licencia

`bar/dwlb` es GPL-3.0 (de kolunmi/dwlb). `ui/stb_image.h` es dominio público (Sean Barrett). El resto del repo también se distribuye como GPL-3.0.
