# Dependencias de Vanta, distro por distro

Vanta se hace y se prueba en **Gentoo con OpenRC**, pero solo usa cosas que cualquier distro con Wayland tiene:
C (wayland, pixman, fcft, xkbcommon) y scripts `sh` POSIX. En esta guía está cada paso para las familias
más comunes y también para las más raras.

> Los nombres de paquete cambian con el tiempo. Si alguno no aparece, búscalo con el buscador de tu distro
> (`apt search`, `dnf search`, `pacman -Ss`, `xbps-query -Rs`, `apk search`, `cave search`, `prt-get search`…).
> Si de plano no existe, en [Compilar desde el código](#compilar-desde-el-código) está cómo compilarlo.
> **(✗)** quiere decir que tu distro no lo empaqueta (o no lo encontré) y que tienes que compilarlo.

## Índice

- [Qué hace falta y para qué](#qué-hace-falta-y-para-qué)
- [Paso 0: dwl y los atajos (léelo si no usas Gentoo)](#paso-0-dwl-y-los-atajos)
- Comunes: [Debian / Ubuntu / Mint (apt)](#debian--ubuntu--mint-apt) · [Fedora (dnf)](#fedora-dnf) ·
  [Arch / Artix / EndeavourOS (pacman)](#arch--artix--endeavouros-pacman) · [openSUSE Tumbleweed (zypper)](#opensuse-tumbleweed-zypper)
- Menos comunes: [Gentoo / Funtoo (portage)](#gentoo--funtoo-portage) · [Void (xbps)](#void-linux-xbps) ·
  [Alpine / postmarketOS (apk)](#alpine--postmarketos-apk)
- Raras: [NixOS (nix)](#nixos-nix) · [Guix System (guix)](#guix-system-guix) ·
  [Exherbo (Paludis / cave)](#exherbo-paludis--cave) · [CRUX (pkgadd / prt-get)](#crux-pkgadd--prt-get)
- [Compilar desde el código](#compilar-desde-el-código)
- [Después de instalar](#después-de-instalar)

## Qué hace falta y para qué

**Para compilar** (sin esto `install.sh` se detiene): compilador de C y `make`, `pkg-config`, wayland (con
`wayland-scanner`), wayland-protocols, libxkbcommon, pixman, fcft. Además `fontconfig` (`fc-list`) y `curl`,
que `install.sh` usa para bajar la Symbols Nerd Font si no la tienes, y `git`, que usa el botón Actualizar.

**Para usarlo:**

| Programa | Para qué |
|---|---|
| dwl | El compositor |
| fuzzel | Lanzador, emojis, portapapeles, calculadora, menú de apagado |
| wireplumber (`wpctl`) + PipeWire | Volumen |
| swaybg | Fondo de pantalla |
| wl-clipboard | Copiar emojis y capturas, historial del portapapeles |
| elogind o systemd-logind (`loginctl`) | Suspender, reiniciar y apagar sin root |
| Symbols Nerd Font | Iconos (install.sh la baja si falta) |

**Opcionales** (si falta alguno, solo se apaga lo suyo):

| Programa | Qué activa |
|---|---|
| wtype | Cambiar de tag con clic en la barra |
| NetworkManager (`nmcli`) | Menú de Wi-Fi |
| bluez (`bluetoothctl`) | Menú de Bluetooth |
| mako + libnotify (`notify-send`) | Notificaciones y no molestar |
| grim (+ slurp) | Capturas (slurp solo para `vanta-shot output`) |
| brightnessctl | Brillo de la pantalla del portátil |
| ddcutil | Brillo de monitores externos por DDC/CI (cargar `i2c-dev` y estar en el grupo `i2c`) |
| power-profiles-daemon | Perfil de energía |
| wlr-randr | Pestaña Pantallas y capturas en varios monitores |
| wlsunset | Luz nocturna |
| swayidle | Bloqueo automático |
| swaylock o swaylock-effects | Bloqueo de pantalla (effects trae reloj y desenfoque) |
| mpvpaper + ffmpeg | Fondos de video y sus miniaturas |
| Driver VA-API (`intel-media-driver` en Intel nuevas, `mesa` en AMD) | Video por hardware sin gastar CPU |
| playerctl | Widget de música |
| curl | Clima (Open-Meteo) y carátulas |
| bc | Calculadora del lanzador |
| hwdata / pci.ids | Más nombres de GPU (ya trae una tabla propia) |

## Paso 0: dwl y los atajos

dwl se configura en C. `vanta-dwl apply` mete los atajos, bordes, gaps y colores en tu `config.h` y vuelve a compilar dwl.

- **Gentoo:** funciona solo, porque usa `/etc/portage/savedconfig/gui-wm/dwl-*` y `emerge`.
- **Otras distros:** por ahora `vanta-dwl apply` solo sabe recompilar con `emerge`. Compila dwl tú mismo y engancha tu `config.h` así:

```sh
git clone https://codeberg.org/dwl/dwl.git ~/src/dwl
cd ~/src/dwl && git checkout v0.7      # v0.7 = wlroots 0.18; si tu distro trae wlroots 0.19, usa main
cp config.def.h config.h
DWL_SAVEDCONFIG=$HOME/src/dwl/config.h vanta-dwl apply   # engancha config.h; el "emerge" del final va a fallar, ignóralo
make && sudo make install
```

Cada vez que cambies atajos o bordes desde Ajustes, repite las dos últimas líneas. Para compilar dwl te hacen falta
además **wlroots** (versión 0.18 para dwl 0.7) y **libinput**, y si quieres apps de X también xwayland y libxcb.
Si tu distro empaqueta dwl, puedes instalarlo para probar Vanta, pero sin compilarlo no vas a poder cambiar los atajos.

---

## Debian / Ubuntu / Mint (apt)

Funciona en Debian 13 (trixie) o más nuevo, y en Ubuntu 24.04 o más nuevo. Las versiones viejas no traen fcft o wlroots 0.18.

1. Compilar:
   ```sh
   sudo apt update
   sudo apt install build-essential pkgconf libwayland-dev libwayland-bin wayland-protocols \
     libxkbcommon-dev libpixman-1-dev libfcft-dev fontconfig curl git
   ```
2. dwl (ver [Paso 0](#paso-0-dwl-y-los-atajos)):
   ```sh
   sudo apt install libwlroots-0.18-dev libinput-dev xwayland
   ```
3. Para usarlo:
   ```sh
   sudo apt install fuzzel wireplumber pipewire-pulse swaybg wl-clipboard
   ```
4. Opcionales:
   ```sh
   sudo apt install wtype network-manager bluez mako-notifier libnotify-bin grim slurp brightnessctl \
     power-profiles-daemon wlr-randr wlsunset swayidle swaylock ffmpeg intel-media-va-driver bc pci.ids ddcutil playerctl
   ```
   - mpvpaper: búscalo con `apt search mpvpaper`; si no aparece **(✗)**, [compílalo](#compilar-desde-el-código).
   - swaylock-effects **(✗)**: usa swaylock normal (sin reloj ni desenfoque).
   - En Debian, el driver completo de Intel es `intel-media-va-driver-non-free` (repo non-free).

## Fedora (dnf)

1. Compilar:
   ```sh
   sudo dnf install gcc make pkgconf-pkg-config wayland-devel wayland-protocols-devel \
     libxkbcommon-devel pixman-devel fcft-devel fontconfig curl git
   ```
2. dwl: `sudo dnf install wlroots-devel libinput-devel xorg-x11-server-Xwayland`. Fíjate en la versión de wlroots, que puede ser 0.19 (en ese caso compila dwl desde `main`).
3. Para usarlo: `sudo dnf install fuzzel wireplumber swaybg wl-clipboard`
4. Opcionales:
   ```sh
   sudo dnf install wtype NetworkManager bluez mako libnotify grim slurp brightnessctl \
     power-profiles-daemon wlr-randr wlsunset swayidle swaylock bc hwdata ddcutil playerctl
   ```
   - `power-profiles-daemon` en Fedora 41 o más nuevo se llama `tuned-ppd` (el comando `powerprofilesctl` es el mismo).
   - ffmpeg y el driver de video por hardware vienen de RPM Fusion:
     `sudo dnf install ffmpeg intel-media-driver` (con RPM Fusion free y nonfree activados). Sin RPM Fusion, `ffmpeg-free` sirve para las miniaturas.
   - mpvpaper y swaylock-effects **(✗)** en los repos oficiales: búscalos en COPR (`dnf copr search mpvpaper`) o [compílalos](#compilar-desde-el-código).

## Arch / Artix / EndeavourOS (pacman)

1. Compilar:
   ```sh
   sudo pacman -S --needed base-devel wayland wayland-protocols libxkbcommon pixman fcft fontconfig curl git
   ```
2. dwl: `sudo pacman -S --needed wlroots0.18 libinput xorg-xwayland` (o `dwl` desde el AUR, que ya se compila por ti; ahí edita el `config.h` del PKGBUILD).
3. Para usarlo: `sudo pacman -S --needed fuzzel wireplumber pipewire-pulse swaybg wl-clipboard`
4. Opcionales:
   ```sh
   sudo pacman -S --needed wtype networkmanager bluez bluez-utils mako libnotify grim slurp brightnessctl \
     power-profiles-daemon wlr-randr wlsunset swayidle swaylock ffmpeg intel-media-driver bc hwdata ttf-nerd-fonts-symbols ddcutil playerctl
   ```
   - Desde el AUR (con `yay` o `paru`): `yay -S mpvpaper swaylock-effects`
   - **Artix** (sin systemd): instala también los servicios de tu init, por ejemplo `networkmanager-openrc bluez-openrc` (o `-runit`, `-s6`, `-dinit`), y `elogind`.

## openSUSE Tumbleweed (zypper)

1. Compilar:
   ```sh
   sudo zypper in gcc make pkgconf wayland-devel wayland-protocols-devel libxkbcommon-devel \
     pixman-devel fcft-devel fontconfig curl git
   ```
2. dwl: `sudo zypper in wlroots-devel libinput-devel xwayland` (revisa la versión de wlroots, igual que en Fedora).
3. Para usarlo: `sudo zypper in fuzzel wireplumber swaybg wl-clipboard`
4. Opcionales:
   ```sh
   sudo zypper in wtype NetworkManager bluez mako libnotify-tools grim slurp brightnessctl \
     power-profiles-daemon wlr-randr wlsunset swayidle swaylock bc hwdata ffmpeg intel-media-driver ddcutil playerctl
   ```
   - El ffmpeg completo y los codecs vienen del repo Packman.
   - mpvpaper y swaylock-effects: búscalos en OBS (software.opensuse.org) o [compílalos](#compilar-desde-el-código).

## Gentoo / Funtoo (portage)

Es la distro donde se prueba Vanta. Los paquetes marcados **(GURU)** vienen del overlay GURU:

```sh
sudo emerge -av app-eselect/eselect-repository
sudo eselect repository enable guru && sudo emaint sync -r guru
```

1. Compilar:
   ```sh
   sudo emerge -av dev-libs/wayland dev-util/wayland-scanner dev-libs/wayland-protocols \
     media-libs/fcft x11-libs/pixman x11-libs/libxkbcommon media-libs/fontconfig net-misc/curl dev-vcs/git
   ```
2. dwl con savedconfig (`vanta-dwl apply` hace el resto solo):
   ```sh
   echo 'gui-wm/dwl savedconfig X' | sudo tee /etc/portage/package.use/dwl
   sudo emerge -av gui-wm/dwl
   ```
3. Para usarlo:
   ```sh
   sudo emerge -av gui-apps/fuzzel media-video/wireplumber gui-apps/swaybg gui-apps/wl-clipboard sys-auth/elogind
   ```
   (`fuzzel` es GURU. Con systemd no hace falta elogind.)
4. Opcionales:
   ```sh
   sudo emerge -av gui-apps/wtype net-misc/networkmanager net-wireless/bluez gui-apps/mako x11-libs/libnotify \
     gui-apps/grim gui-apps/slurp app-misc/brightnessctl sys-power/power-profiles-daemon gui-apps/wlr-randr \
     gui-apps/wlsunset gui-apps/swayidle gui-apps/swaylock gui-apps/mpvpaper media-video/ffmpeg \
     media-libs/libva-intel-media-driver sys-devel/bc sys-apps/hwdata app-misc/ddcutil media-sound/playerctl
   ```
   - Son GURU: `wtype`, `brightnessctl`, `wlr-randr`, `wlsunset`, `mpvpaper` y `swaylock-effects` (este último en lugar de `swaylock`, para tener reloj y desenfoque).
   - Para mpvpaper: `media-video/mpv` con USE `libmpv`.
   - Con OpenRC: `sudo rc-update add NetworkManager default && sudo rc-update add bluetooth default`.

## Void Linux (xbps)

1. Compilar:
   ```sh
   sudo xbps-install -S base-devel pkg-config wayland-devel wayland-protocols libxkbcommon-devel \
     pixman-devel fcft-devel fontconfig curl git
   ```
2. dwl: `sudo xbps-install wlroots0.18-devel libinput-devel xorg-server-xwayland` (si no aparece con ese nombre, `xbps-query -Rs wlroots`).
3. Para usarlo:
   ```sh
   sudo xbps-install fuzzel pipewire wireplumber swaybg wl-clipboard elogind
   ```
4. Opcionales:
   ```sh
   sudo xbps-install wtype NetworkManager bluez mako libnotify grim slurp brightnessctl power-profiles-daemon \
     wlr-randr wlsunset swayidle swaylock mpvpaper ffmpeg intel-media-driver bc hwids nerd-fonts-symbols-ttf ddcutil playerctl
   ```
   - `intel-media-driver` está en el repo nonfree: `sudo xbps-install void-repo-nonfree` primero.
   - Servicios (runit): `sudo ln -s /etc/sv/{dbus,elogind,NetworkManager,bluetoothd} /var/service/`
   - En Void PipeWire no arranca solo: lánzalo desde `~/.config/dwl/autostart.sh` (`pipewire &`).

## Alpine / postmarketOS (apk)

Alpine usa musl y BusyBox, así que la info del sistema va a decir "Alpine BusyBox/Linux". Activa el repo `community`.

1. Compilar:
   ```sh
   doas apk add build-base pkgconf wayland-dev wayland-protocols libxkbcommon-dev pixman-dev fcft-dev \
     fontconfig curl git doas-sudo-shim
   ```
   (`install.sh` llama a `sudo`; `doas-sudo-shim` lo redirige a `doas`.)
2. dwl: `doas apk add dwl` sirve para probar; para los atajos compílalo ([Paso 0](#paso-0-dwl-y-los-atajos)) con `wlroots-dev libinput-dev xwayland`.
3. Para usarlo:
   ```sh
   doas apk add fuzzel pipewire wireplumber swaybg wl-clipboard elogind dbus
   ```
4. Opcionales:
   ```sh
   doas apk add wtype networkmanager networkmanager-cli bluez mako libnotify grim slurp brightnessctl \
     power-profiles-daemon wlr-randr wlsunset swayidle swaylock-effects mpvpaper ffmpeg intel-media-driver bc hwdata-pci ddcutil playerctl
   ```
   - Servicios (OpenRC): `doas rc-update add dbus && doas rc-update add elogind && doas rc-update add networkmanager && doas rc-update add bluetooth`
   - Si algún script falla con las herramientas de BusyBox, instala las de GNU: `doas apk add coreutils gawk`.

## NixOS (nix)

En NixOS nada vive en `/usr`, así que se hace en dos partes.

1. Programas para usarlo, en `/etc/nixos/configuration.nix`:
   ```nix
   environment.systemPackages = with pkgs; [
     fuzzel wireplumber swaybg wl-clipboard git
     wtype mako libnotify grim slurp brightnessctl wlr-randr wlsunset swayidle swaylock-effects
     mpvpaper ffmpeg bc hwdata ddcutil playerctl
   ];
   hardware.i2c.enable = true;            # ddcutil: brillo de monitores externos (y agrega tu usuario al grupo i2c)
   fonts.packages = [ pkgs.nerd-fonts.symbols-only ];
   services.pipewire = { enable = true; wireplumber.enable = true; };
   networking.networkmanager.enable = true;
   hardware.bluetooth.enable = true;
   services.power-profiles-daemon.enable = true;
   hardware.graphics.extraPackages = [ pkgs.intel-media-driver ];
   security.pam.services.swaylock = {};   # sin esto swaylock no acepta tu contraseña
   ```
   y `sudo nixos-rebuild switch`.
2. Compilar Vanta dentro de un shell con las librerías, instalándolo en tu home:
   ```sh
   nix-shell -p gcc gnumake pkg-config wayland wayland-scanner wayland-protocols libxkbcommon pixman fcft fontconfig curl \
     --run 'PREFIX=$HOME/.local ./install.sh'
   ```
   Agrega `~/.local/bin` a tu PATH. Repite esto después de cada Actualizar.
3. dwl: `pkgs.dwl` acepta un `config.h` propio (`pkgs.dwl.override { configH = ./config.h; }`). Genera el tuyo con `DWL_SAVEDCONFIG=./config.h vanta-dwl apply` y luego `nixos-rebuild switch`.

## Guix System (guix)

1. Para usarlo:
   ```sh
   guix install dwl fuzzel wireplumber swaybg wl-clipboard git \
     wtype mako libnotify grim slurp brightnessctl wlr-randr wlsunset swayidle swaylock ffmpeg bc font-nerd-fonts
   ```
   (Si `font-nerd-fonts` no aparece, install.sh baja la Symbols Nerd Font sola.)
2. Compilar Vanta en un entorno con las librerías:
   ```sh
   guix shell gcc-toolchain make pkg-config wayland wayland-protocols libxkbcommon pixman fcft fontconfig curl \
     -- sh -c 'PREFIX=$HOME/.local ./install.sh'
   ```
3. En tu `config.scm` del sistema: `network-manager-service-type`, `bluetooth-service-type`, `elogind-service-type`, y para que
   swaylock funcione `(service screen-locker-service-type (screen-locker-configuration (name "swaylock") (program (file-append swaylock "/bin/swaylock")) (using-pam? #t) (using-setuid? #f)))`.
   Luego `sudo guix system reconfigure /etc/config.scm`.
4. mpvpaper, swaylock-effects y el driver de Intel **(✗)** no están en Guix (el driver no es libre): [compila mpvpaper](#compilar-desde-el-código) si quieres fondos de video.
5. dwl: para los atajos, compílalo dentro de `guix shell wlroots libinput ...` ([Paso 0](#paso-0-dwl-y-los-atajos)).

## Exherbo (Paludis / cave)

Exherbo tiene pocos paquetes de Wayland, así que vas a compilar varios. Los nombres de abajo son de memoria: confírmalos con `cave search`.

1. Compilar:
   ```sh
   cave resolve -x sys-libs/wayland sys-libs/wayland-protocols x11-libs/libxkbcommon x11-libs/pixman \
     media-libs/fontconfig net-misc/curl dev-scm/git
   ```
   - fcft **(✗)**: [compílalo](#compilar-desde-el-código) (necesita `tllist`, freetype y fontconfig).
2. Para usarlo: `cave resolve -x media-sound/wireplumber` y lo que encuentres de `fuzzel`, `swaybg`, `wl-clipboard`; lo que no esté, compílalo.
3. Opcionales: `cave search` cada uno de la tabla de arriba; lo normal es que estén NetworkManager, bluez, ffmpeg, bc y libnotify y que falten los de Wayland.
4. Exherbo usa systemd, así que `loginctl` ya viene.

## CRUX (pkgadd / prt-get)

En CRUX `pkgadd` instala paquetes ya hechos y `prt-get` compila los ports y resuelve dependencias. Activa los repos `opt`, `xorg` y `contrib` en `/etc/prt-get.conf`.

1. Compilar:
   ```sh
   sudo prt-get depinst wayland wayland-protocols libxkbcommon pixman fontconfig curl git
   sudo prt-get depinst fcft          # si no existe el port: compílalo (abajo)
   ```
2. Para usarlo: `sudo prt-get depinst pipewire wireplumber swaybg wl-clipboard fuzzel` y también `elogind` o `seatd` (CRUX no trae logind).
3. Opcionales: `prt-get search NOMBRE` para cada uno de la tabla. Lo que no tenga port, compílalo y regístralo:
   ```sh
   # dentro de un port propio con su Pkgfile:
   pkgmk -d && sudo pkgadd NOMBRE#VERSION.pkg.tar.gz
   ```
4. Sin `loginctl` (si usas seatd), los botones de suspender y apagar del menú no funcionan, pero el resto sí.

---

## Compilar desde el código

Para lo que tu distro no tenga. Todo se instala en `/usr/local`.

| Programa | Repo | Cómo |
|---|---|---|
| fcft | codeberg.org/dnkl/fcft | `meson setup build --buildtype=release && ninja -C build && sudo ninja -C build install` (pide tllist, freetype, fontconfig, pixman, harfbuzz opcional) |
| fuzzel | codeberg.org/dnkl/fuzzel | igual que fcft (pide fcft, cairo o solo pixman) |
| wtype | github.com/atx/wtype | meson + ninja |
| wlr-randr | gitlab.freedesktop.org/emersion/wlr-randr | meson + ninja |
| wlsunset | git.sr.ht/~kennylevinsen/wlsunset | meson + ninja |
| mpvpaper | github.com/GhostNaN/mpvpaper | meson + ninja (pide libmpv y wlroots) |
| swaylock-effects | github.com/jirutka/swaylock-effects | meson + ninja (pide pam o shadow, cairo) |
| brightnessctl | github.com/Hummer12007/brightnessctl | `make && sudo make install` |
| dwl | codeberg.org/dwl/dwl | ver [Paso 0](#paso-0-dwl-y-los-atajos) |

## Brillo de monitores externos (ddcutil)

Los monitores externos cambian el brillo por DDC/CI. Con `ddcutil` instalado, Vanta los encuentra solo. Para que funcione sin root:

```sh
echo i2c-dev | sudo tee /etc/modules-load.d/i2c-dev.conf   # OpenRC en Gentoo: agrega "i2c-dev" a modules= en /etc/conf.d/modules
sudo modprobe i2c-dev
sudo groupadd -f i2c && sudo usermod -aG i2c "$USER"        # y una regla udev: KERNEL=="i2c-[0-9]*", GROUP="i2c", MODE="0660"
```

Vuelve a entrar y prueba con `ddcutil detect`. También tienes que activar DDC/CI en el menú del monitor (en los MSI suele venir activado).

## Después de instalar

```sh
git clone https://github.com/CapyIsInsano/Vanta.git ~/.local/share/vanta
cd ~/.local/share/vanta && ./install.sh
```

`install.sh` te avisa de lo que falte. Luego sigue las instrucciones de **Instalar** en el [README](README.md#instalar).
