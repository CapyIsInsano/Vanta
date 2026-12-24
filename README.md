<div align="center">

<img src="share/logo/icono.png" alt="Logo de Vanta" width="180">

# Vanta

**Escritorio ultraligero para dwl. Todo en C y sh, sin GTK ni Qt.**

Versión 0.9.1 · *Nochebuena* · [Cambios](CHANGELOG.md) · [Dependencias](DEPENDENCIAS.md)

![escritorio](docs/escritorio.png)

</div>

Vanta le pone a [dwl](https://codeberg.org/dwl/dwl) lo que le falta para el día a día: barra, menús, lanzador, widgets, ajustes, notificaciones, temas y capturas. Cada pieza es un programa pequeño que se abre cuando lo pides y al cerrarlo no deja nada corriendo.

Se hace y se prueba en Gentoo con OpenRC. En otras distros no está probado. Además, para los atajos hay que indicarle dónde está el código de dwl. La guía está en [DEPENDENCIAS.md](DEPENDENCIAS.md).

## Instalar

```sh
git clone https://github.com/CapyIsInsano/Vanta.git ~/.local/share/vanta
cd ~/.local/share/vanta && ./install.sh
```

Después, una sola vez:

1. En `~/.config/dwl/autostart.sh` llama a `vanta-autostart` y termina con `exec vanta-bar`. Hay un ejemplo en [`dwl/autostart.sh`](dwl/autostart.sh).
2. Corre `vanta-dwl apply`: pone los atajos, los bordes y la separación de ventanas, y recompila dwl.
3. Cierra sesión y vuelve a entrar.

Para actualizar, usa el botón **Actualizar Vanta** de Ajustes o corre `vanta-update`. Tu configuración se respeta.

**Hace falta:** wayland, wayland-protocols, libxkbcommon, pixman y fcft para compilar; dwl, wireplumber, swaybg y wl-clipboard para usarlo. Lo demás es opcional y, si falta, solo se apaga lo suyo.

## Qué trae

### Barra

![barra](docs/barra.png)

Flotante y redondeada, con tus tags, la app enfocada, la hora o tu distro al centro y el estado a la derecha. Puede ir **arriba, abajo, a la izquierda o a la derecha** (Ajustes > General) y se mueve al instante. Cada icono abre su menú:

| Dónde | Clic | Clic derecho o rueda |
|---|---|---|
| Centro | Horizonte (día, calendario y clima), o el menú del sistema si está tu distro | Cambia entre hora y distro |
| Programas en segundo plano (Steam, Discord…) | Abre el programa; con más de 5, el icono de más abre la lista | Su menú · rueda (clic medio): acción secundaria |
| Campana | Historial, no molestar | |
| Temporizador | Vanta Modules | |
| Batería | Brillo de cada monitor, perfil de energía | |
| Volumen | Salida, micrófono y dispositivos | Silenciar · rueda: volumen |
| Bluetooth | Prender y conectar | |
| Red | Redes wifi, contraseña ahí mismo | Prender o apagar |
| Apagado | Bloquear, salir, suspender, reiniciar, apagar, no apagar la pantalla | |

### Horizonte

![horizonte](docs/v09-horizonte.png)

Clic en la hora. La franja es tu día: la silueta es la temperatura, lo que ya pasó va relleno y la noche se ve más oscura. Pasa el puntero para ver cada hora. Elige un día en el calendario o gira la lista (clic, rueda o flechas) y todo cambia a ese día.

Los datos se piden solo al abrirlo, si tienen más de media hora. Sin ciudad quedan la hora, el calendario y los eventos, y no se consulta nada. En Ajustes > Complementos puedes activar un **aviso de lluvia** junto a la hora.

**Eventos:** el calendario trae festivos y fechas especiales (se quitan en Ajustes > Complementos). Con **+ Agregar** pones los tuyos, con icono, color y repetición; clic en uno para cambiarlo o borrarlo. Están en `~/.config/vanta/eventos.txt`, uno por línea:

```
# fecha     repite  icono   color   título
2026-12-31  año     fiesta  f2c14e  Cena de fin de año
2027-01-04  semana  libro   tema    Clase de inglés
```

*Repite* es `una`, `semana`, `mes` o `año`; el color, `RRGGBB` o `tema`; el icono, uno del editor o cualquier símbolo que pegues.

### Vista de escritorios

![escritorios](docs/v081-escritorios.png)

**Mod+Tab** muestra todos tus escritorios, en todos los monitores, con las apps de cada uno en el lugar que ocupan. Clic en una ventana para ir directo a ella; también sirven las flechas y Enter, o el número del escritorio. Otra vez Mod+Tab, o Esc, la cierra.

No queda nada corriendo: dwl le pasa la lista de ventanas al abrirla. Por eso muestra iconos y nombres, no una imagen en vivo.

### Vanta Modules

![módulos](docs/v08-modulos.png)

Todo lo que se puede prender y apagar, en un solo lugar y con su dato en vivo. Apagar un módulo quita **todo** lo suyo: el icono de la barra, su menú y su widget. Se abre desde el lanzador o con el engranaje del diagnóstico. Desde la terminal: `vanta-module network off`.

Apagar *Red* la esconde, pero no te desconecta. Apagar *Volumen y brillo* no afecta a las teclas. Apagar *Bluetooth* sí apaga la antena.

### Menú del sistema

![sistema](docs/v08-sistema.png)

Clic en tu distro. Mide el CPU y la GPU en vivo y da un diagnóstico del equipo. La barra de memoria tiene tres tonos: lo que está **en uso**, lo que es **caché** (se libera sola) y lo **confirmado** a los programas.

### Mapa de distros

Se abre desde el lanzador, o con otro clic en tu distro dentro del menú del sistema. El camino de la tuya sale marcado:

![mapa](docs/v081-mapa.png)

Son 365 distros. De "Linux" salen dos ramas: las **GNU/Linux** y las que usan el kernel con **otras utilidades** (Chimera, Alpine, KISS, Android). Abajo dice cuáles usa la tuya. Un `~` antes del año quiere decir que es aproximado.

**Busca** con solo escribir: `gentoo`, `debian` (la remarca y abajo salen todas sus derivadas), `2002`, `1993-1996`, `pacman`, `muertas`, o varias cosas a la vez, como `arch muertas`.

![buscador](docs/v081-buscador.png)

**Estadísticas** abre los totales: activas en verde, en pausa en amarillo, muertas en rojo y desconocidas en gris. En pausa quiere decir que no encontré novedades en unos dos años y nadie anunció su final; desconocida, que no pude confirmarlo.

**Doble clic** en una distro abre su ficha. *Obtener ficha* la guarda como PNG en la carpeta `Vanta` de tus descargas, con los colores de tu tema:

![ficha](docs/v081-ficha.png)

Los datos están en [`distros/info`](distros/info), un archivo de texto por distro. Para corregir una o agregar la tuya, pon un `ID.txt` igual en `~/.config/vanta/distros/`. Si le falta su logo o quieres otro, guarda `ID.svg` o `ID.png` en esa misma carpeta (el ID es el de `/etc/os-release`, por ejemplo `gentoo.svg`). Los tuyos salen con sus propios colores.

### Portapapeles

![portapapeles](docs/v08-portapapeles.png)

Las últimas 50 copias de texto, con buscador y vista previa. Enter copia y cierra, Supr borra y las flechas mueven. La ventana se agarra del encabezado y se arrastra. Lo que un gestor de contraseñas marca como sensible no se guarda.

### Calculadora

![calculadora](docs/v08-calculadora.png)

Básica o científica (Tab cambia), con historial: clic en un resultado para usarlo, o en una cuenta para corregirla. Entiende cosas como `200+16%`, `2π`, `3(4+1)`, `17 mod 5` y `√(2)`. También se arrastra. El lanzador sigue resolviendo cuentas rápidas.

### Lanzador

![lanzador](docs/v07-lanzador.png)

Apps con icono, las que más usas primero. Busca sin acentos por nombre, descripción y comando. También abre emojis, portapapeles, fondos, ajustes y el menú de apagado.

### Widgets

![widgets](docs/widgets.png)

Reloj, sistema, clima, calendario, música, notas y batería (en una PC de torre solo dice AC). Van debajo de las ventanas y con los colores del tema. **Editar widgets** abre un escritorio limpio para acomodarlos, cambiarles el tamaño y la transparencia, o pasarlos a otro monitor.

El clima sale de [Open-Meteo](https://open-meteo.com/) y solo se manda la ciudad que escribas; sin ciudad no se consulta nada.

### Ajustes

![pantallas](docs/v08-pantallas.png)

Nueve pestañas: usuario, general, apps por defecto, atajos, apariencia, pantallas (los monitores se acomodan **arrastrándolos**), complementos, dependencias y créditos, con los cambios de cada versión.

**Perfiles de monitores:** al conservar los cambios en Pantallas, Vanta recuerda el acomodo de ese conjunto de monitores (el del escritorio con la tele, el portátil solo…) y lo aplica solo al entrar y al conectar o desconectar. Se apaga ahí mismo o con `MONITOR_PROFILES=0`. No hace falta llamar a `wlr-randr` desde tu `autostart.sh`.

### Y además

- **Temas:** vanta, violeta, noche, catppuccin, nord, gruvbox, rosa, bosque, claro y navidad, o los colores que quieras. Cambian todo al instante.
- **Navidad:** el tema navidad pone foquitos en la barra, nieve en el escritorio (se detiene con batería) y en el lanzador. En diciembre se pone solo, con su propio fondo, y en enero vuelven tu tema y tu fondo; si eliges otro, se respeta. Se apaga en Ajustes > Apariencia.
- **Notificaciones** con historial y no molestar, y avisos de batería baja.
- **Fondos** de imagen y de video, con once incluidos.
- **Capturas** de un área o de toda la pantalla, **bloqueo** y **brillo** también en monitores externos.
- **Temporizador:** `vanta-timer 25`, o desde Vanta Modules.

## Atajos

| Tecla | Qué hace |
|---|---|
| Mod+P | Lanzador |
| Mod+Tab | Vista de escritorios |
| Mod+Shift+Tab | Escritorio anterior |
| Mod+, | Ajustes |
| Mod+W | Fondos |
| Mod+Shift+V | Portapapeles |
| Mod+Shift+E | Emojis |
| Mod+Shift+Enter | Terminal |
| Mod+Shift+N | No molestar |
| Mod+B | Esconder la barra |
| Mod+Ctrl+L | Bloquear |
| Mod+Shift+Esc | Menú de apagado |
| Impr / Shift+Impr | Captura de un área / de todo (si las activas) |

Mod es Alt o Super (Ajustes > General). Se cambian en Ajustes > Atajos de teclado. dwl los lleva compilados, así que Vanta los guarda en `~/.config/vanta/keys.conf` y `vanta-dwl apply` lo recompila; la primera vez deja una copia de tu configuración en `.vanta-bak`.

## Configurar

Todo está en `~/.config/vanta/vanta.conf`, con un comentario en cada línea. Ajustes escribe en ese mismo archivo, así que puedes usar cualquiera de los dos.

<details>
<summary><b>Todos los comandos</b></summary>

| Comando | Qué hace |
|---|---|
| `vanta-bar` | Lanza la barra (va al final del autostart) |
| `vanta-autostart` | Arranca lo que activaste en Complementos |
| `vanta-settings [pestaña]` | Ajustes |
| `vanta-modules` | Vanta Modules |
| `vanta-module list` · `vanta-module NOMBRE on\|off\|toggle` | Lo mismo desde la terminal |
| `vanta-launcher [apps\|emoji\|clip\|calc\|run]` | Lanzador y sus modos |
| `vanta-clipboard` · `vanta-clip clear` | Portapapeles · vaciarlo |
| `vanta-calc` | Calculadora |
| `vanta-distros` | Mapa de distros |
| `vanta-timer MINUTOS\|toggle\|stop\|status` | Temporizador (`90s` para segundos) |
| `vanta-popup wifi\|volume\|battery\|bluetooth\|calendar\|power\|notif\|system` | Menús de la barra |
| `vanta-tray [start\|quit\|activate N\|secondary N\|menu N]` | Bandeja del sistema: los programas en segundo plano, en la barra |
| `vanta-widgets [edit\|stop\|restart]` | Widgets y su editor |
| `vanta-weather set "Ciudad"\|update` | Clima |
| `vanta-theme list\|set TEMA\|custom …\|apply\|season` | Temas (`season`: el de Navidad en diciembre) |
| `vanta-wallpaper set RUTA\|random\|pick\|restore\|install DIR` | Fondos |
| `vanta-notify [-u nivel] TÍTULO [TEXTO]` · `mute toggle` · `history` · `clear` | Notificaciones |
| `vanta-bright list\|set ID %\|up\|down` | Brillo por monitor |
| `vanta-monitors apply\|save\|forget\|status` | Perfil de los monitores conectados |
| `vanta-shot area\|full\|output` | Capturas |
| `vanta-lock` · `vanta-idle` | Bloquear · bloqueo y apagado de pantalla automáticos |
| `vanta-idle hold on\|off\|toggle\|status` | No apagar la pantalla, en esta sesión |
| `vanta-dpms on\|off` | Encender o apagar las pantallas |
| `vanta-power [lock\|logout\|suspend\|reboot\|poweroff]` | Menú de energía, o directo |
| `vanta-night on\|off` | Luz nocturna, según el sol de tu ciudad |
| `vanta-conf set CLAVE VALOR…` | Cambia `vanta.conf` sin abrirlo |
| `vanta-cursor list\|set TEMA` | Cursor de dwl |
| `vanta-open terminal\|browser\|files\|editor` | Tu app por defecto |
| `vanta-dwl init\|apply` | Atajos, bordes y separación de dwl |
| `vanta-action vol-up\|vol-down\|mute\|bright-up\|bright-down\|bar…` | Acciones de las teclas |
| `vanta-status -r` | Refresca la barra |
| `vanta-update [check]` | Actualiza desde GitHub |

</details>

<details>
<summary><b>Cómo está hecho</b></summary>

- `bar/dwlb`: [dwlb](https://github.com/kolunmi/dwlb) con los cambios de Vanta (`bar/dwlb-vanta.patch`, sobre el commit `48dbe00`); los iconos los lee con el mismo código que el lanzador, el de `ui/`. Por eso el parche no basta en un dwlb suelto: también necesita la carpeta `ui/` de este repo. El estado se lo pasa `vanta-status`, un script de sh que solo redibuja si algo cambió.
- `ui/`: las ventanas. Comparten una biblioteca pequeña (`ui.h`) sobre wlr-layer-shell, pixman, fcft y xkbcommon. Solo se redibuja cuando mueves el mouse, tecleas o cambia un dato.
- `bin/`: scripts de sh POSIX.
- `tests/run.sh`: pruebas rápidas en una carpeta temporal. No tocan tu config ni tu sesión.
- Los menús, el lanzador y los ajustes no dejan procesos al cerrarse. Siempre abiertos quedan la barra, su script y, si los usas, la bandeja (`vanta-tray`, dormida en el bus) y los widgets.
- Las ventanas de dwl no llevan esquinas redondeadas a propósito: haría falta SceneFX, que cambia el motor de dibujo y pesa más.

</details>

## Créditos y licencia

GPL-3.0, igual que dwlb. Lo que viene de otros:

- [dwlb](https://github.com/kolunmi/dwlb) de kolunmi (GPL-3.0), base de la barra.
- [stb_image](https://github.com/nothings/stb) de Sean Barrett (dominio público) y [NanoSVG](https://github.com/memononen/nanosvg) de Mikko Mononen (zlib).
- Logos: [Font Logos](https://github.com/Lukas-W/font-logos) y Nerd Fonts, [Papirus](https://github.com/PapirusDevelopmentTeam/papirus-icon-theme) (GPL-3.0), [Simple Icons](https://github.com/simple-icons/simple-icons) (CC0), [Dashboard Icons](https://github.com/homarr-labs/dashboard-icons), [Quickemu Icons](https://github.com/quickemu-project/quickemu-icons), [distro-grub-themes](https://github.com/AdisonCavani/distro-grub-themes), [Numix Circle](https://github.com/numixproject/numix-icon-theme-circle) (GPL-3.0), [Kora](https://github.com/bikass/kora), [homelab-svg-assets](https://github.com/loganmarchione/homelab-svg-assets), el arte ASCII de [fastfetch](https://github.com/fastfetch-cli/fastfetch) (MIT) y los repositorios de Bazzite, Edubuntu, GoboLinux, Grml, Rhino, Slax, SliTaz, Whonix y Clear Linux. Cada logo y nombre es de su proyecto; el detalle está en [`distros/FUENTES.md`](distros/FUENTES.md).
- El árbol de distros sale en su mayoría de [Linux Distribution Timeline](https://github.com/FabioLolix/LinuxTimeline). El estado, de [Distroware](https://gitlab.com/distroware/distroware.gitlab.io), Wikipedia, DistroWatch y la fecha del último cambio en cada proyecto.
- Clima: Open-Meteo.com (CC BY 4.0).

Hecho por [Capy](https://github.com/CapyIsInsano), el autor de Vanta:

- La tabla de GPUs (`ui/gpu_ids.h`): la selección, el orden por familias y años y el programa que la arma (`tools/gen_gpu_ids.py`). Los identificadores y nombres comerciales los toma de [pci.ids](https://pci-ids.ucw.cz) (BSD-3-Clause o GPL-2.0+).
- Logo y fondos: el logo de Vanta y los `vanta-*` de `wallpapers/` los hizo [Capy](https://github.com/CapyIsInsano), el autor de Vanta. Los otros tres salieron de [wallhaven.cc](https://wallhaven.cc), son de sus autores y no están bajo la GPL.
