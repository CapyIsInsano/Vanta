# De dónde salen los datos y los logos

## Datos (`info/`)

Un archivo por distro: `nombre`, `madre` (la distro en la que se basa), `salida`, `fin`, `estado` (activa, pausada, muerta o desconocido), `gestor`, `utilidades` (si no son las de GNU), `alias`, `glifo` (en Symbols Nerd Font) y `descripcion`. Un `~` antes del año quiere decir que es aproximado.

La madre es la distro de la que salió o en la que se basa hoy; inspirarse en otra no cuenta (Guix en Nix, Arch en CRUX).

- Años y parentescos: [Linux Distribution Timeline](https://github.com/FabioLolix/LinuxTimeline), Wikipedia y las páginas de cada proyecto.
- Estado, revisado en diciembre de 2026: [Distroware](https://gitlab.com/distroware/distroware.gitlab.io), Wikipedia, DistroWatch y la fecha del último cambio en el repositorio o las descargas de cada proyecto. "Pausada" es sin novedades en unos dos años y sin final anunciado; "desconocido", que no se pudo confirmar.
- Las descripciones y los gestores están escritos para Vanta y pueden tener errores: corrígelos sin pena.

## Logos (`logos/`)

Convertidos a una silueta de un color para que sigan el tema. Cada logo y nombre es de su proyecto; aquí solo identifican a la distro en el mapa.

- **Papirus** (GPL-3.0): absolute, altlinux, antix, archbang, backbox, blackarch, bodhi, bunsenlabs, calculate, crux, kaos, knoppix, linuxlite, openmandriva, pclinuxos, pureos, q4os, rosa, ubuntustudio
- **Simple Icons** (CC0): lineage, proxmox, suse, tuxedo
- **Dashboard Icons**: armbian, chimera, endless, flatcar, ol
- **Quickemu Icons**: ubuntukylin
- **distro-grub-themes**: lfs, siduction, silverblue, ultramarine
- **Repositorio o paquete de cada proyecto**: bazzite, clear-linux-os, edubuntu, gobolinux, grml, rhino, slax, slitaz, whonix

Agregados en la 0.8.1:

- **Numix Circle** (GPL-3.0): anduinos, antergos, aryalinux, bluestar, chakra, eurolinux, exherbo, feren, funtoo, korora, netrunner, nitrux, parsix, peppermint, porteus, quirky, reborn, redcore, salix, scientific, sparky, ubuntu-gnome, ubuntu-unity, voyager, zenwalk
- **Papirus** (GPL-3.0): archman, pisi
- **Simple Icons** (CC0): gnu, grapheneos, omarchy, openmediavault, osmc, sailfishos, talos
- **Dashboard Icons**: azurelinux, calyxos, dietpi, eos, iodeos, libreelec, minios, rockstor, truenas, volumio, wolfi, xcp-ng, yunohost
- **homelab-svg-assets**: vyos
- **Quickemu Icons**: batocera, centos-stream
- **Font Logos**: gnomeos, kde-linux, loc-os
- **distro-grub-themes**: bedrock
- **Kora** (GPL-3.0): aerynos
- **docker-library/docs**: amzn, photon
- **openSUSE/artwork**: opensuse-aeon, opensuse-kalpa, opensuse-microos
- **miethe/logos**: bottlerocket, tizen
- **Repositorio de cada proyecto**: aurora, blendos, bluefin, chimeraos, fedora-asahi-remix, glaucus, macaroni, massos, mocaccino, t2, ublue
- **Redibujados a partir del arte ASCII de fastfetch** (MIT): alter, athena, blag, blankon, carbs, clearos, drauger, droidian, elive, emmabuntus, finnix, frugalware, gnewsense, kinoite, kiss, langitketujuh, lede, linspire, lliurex, minimal, miraclelinux, nebios, nutyx, obarun, openkylin, openmamba, oreon, pardus, pentoo, pikaos, refracta, regataos, slackel, sourcemage, ubuntu-touch, univention, venom, ximper

Las variantes de Linux From Scratch usan el logo de LFS, y sles el de SUSE.

Las demás salen con su inicial, porque no encontré su logo en una fuente abierta o no se entendía en chiquito: por ejemplo dsl, geckolinux, kanotix, sls y tinycore. Para ponerlo tú: `~/.config/vanta/distros/ID.svg` o `ID.png`.
