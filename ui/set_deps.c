/* vanta-settings: pestaña Dependencias */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "set.h"

/* Dependencias: qué hay instalado. Se revisa al abrir la pestaña (PATH y
 * archivos, sin procesos; pkg-config y fc-list en un solo sh). */

enum { D_BUILD, D_NEED, D_OPT };
typedef struct {
	int kind;
	const char *name, *what;
	const char *check;	/* "bin:a|b", "pc:x", "file:a|b", "va", "font" */
	const char *gentoo;	/* paquete en Gentoo; "(GURU)" si viene de ahí */
} Dep;
static const Dep deps[] = {
	{ D_BUILD, "Compilador de C", "gcc o clang", "bin:cc|gcc|clang", "sys-devel/gcc" },
	{ D_BUILD, "make", "Compilar", "bin:make|gmake", "dev-build/make" },
	{ D_BUILD, "pkg-config", "Encontrar las librerías", "bin:pkg-config|pkgconf", "virtual/pkgconfig" },
	{ D_BUILD, "wayland", "Hablar con dwl", "pc:wayland-client", "dev-libs/wayland" },
	{ D_BUILD, "wayland-scanner", "Generar los protocolos", "pc:wayland-scanner", "dev-util/wayland-scanner" },
	{ D_BUILD, "wayland-protocols", "Protocolos (xdg, layer-shell)", "pc:wayland-protocols", "dev-libs/wayland-protocols" },
	{ D_BUILD, "libxkbcommon", "Teclado en ajustes y menús", "pc:xkbcommon", "x11-libs/libxkbcommon" },
	{ D_BUILD, "pixman", "Dibujo", "pc:pixman-1", "x11-libs/pixman" },
	{ D_BUILD, "fcft", "Texto", "pc:fcft", "media-libs/fcft" },
	{ D_NEED, "dwl", "El compositor", "bin:dwl", "gui-wm/dwl" },
	{ D_NEED, "wireplumber", "Volumen (wpctl)", "bin:wpctl", "media-video/wireplumber" },
	{ D_NEED, "swaybg", "Fondo de pantalla", "bin:swaybg", "gui-apps/swaybg" },
	{ D_NEED, "wl-clipboard", "Copiar y portapapeles", "bin:wl-copy", "gui-apps/wl-clipboard" },
	{ D_NEED, "elogind / logind", "Suspender, reiniciar y apagar", "bin:loginctl", "sys-auth/elogind" },
	{ D_NEED, "Symbols Nerd Font", "Iconos (install.sh la baja)", "font", "install.sh la baja" },
	{ D_NEED, "git", "Botón Actualizar", "bin:git", "dev-vcs/git" },
	{ D_OPT, "wtype", "Cambiar de tag con clic", "bin:wtype", "gui-apps/wtype (GURU)" },
	{ D_OPT, "NetworkManager", "Menú de Wi-Fi", "bin:nmcli", "net-misc/networkmanager" },
	{ D_OPT, "bluez", "Menú de Bluetooth", "bin:bluetoothctl", "net-wireless/bluez" },
	{ D_OPT, "mako", "Notificaciones e historial", "bin:mako", "gui-apps/mako" },
	{ D_OPT, "libnotify", "Avisos de Vanta (notify-send)", "bin:notify-send|gdbus", "x11-libs/libnotify" },
	{ D_OPT, "grim", "Capturas", "bin:grim", "gui-apps/grim" },
	{ D_OPT, "slurp", "Captura de un monitor", "bin:slurp", "gui-apps/slurp" },
	{ D_OPT, "brightnessctl", "Brillo del portátil", "bin:brightnessctl", "app-misc/brightnessctl (GURU)" },
	{ D_OPT, "ddcutil", "Brillo de monitores externos", "bin:ddcutil", "app-misc/ddcutil" },
	{ D_OPT, "power-profiles-daemon", "Perfil de energía", "bin:powerprofilesctl", "sys-power/power-profiles-daemon" },
	{ D_OPT, "D-Bus (libdbus)", "Bandeja del sistema (se compila si está)", "pc:dbus-1", "sys-apps/dbus" },
	{ D_OPT, "wlr-randr", "Pestaña Pantallas", "bin:wlr-randr", "gui-apps/wlr-randr (GURU)" },
	{ D_OPT, "wlsunset", "Luz nocturna", "bin:wlsunset", "gui-apps/wlsunset (GURU)" },
	{ D_OPT, "swayidle", "Bloqueo automático y apagado de pantalla", "bin:swayidle", "gui-apps/swayidle" },
	{ D_OPT, "swaylock", "Bloqueo de pantalla", "bin:swaylock", "gui-apps/swaylock-effects (GURU)" },
	{ D_OPT, "mpvpaper", "Fondos de video", "bin:mpvpaper", "gui-apps/mpvpaper (GURU)" },
	{ D_OPT, "ffmpeg", "Miniaturas y copia de los videos", "bin:ffmpeg", "media-video/ffmpeg" },
	{ D_OPT, "Video por hardware", "VA-API (fondos de video sin CPU)", "va", "media-libs/libva-intel-media-driver" },
	{ D_OPT, "playerctl", "Widget de música", "bin:playerctl", "media-sound/playerctl" },
	{ D_OPT, "curl", "Clima y carátulas", "bin:curl", "net-misc/curl" },
	{ D_OPT, "hwdata", "Más nombres de GPU", "file:/usr/share/hwdata/pci.ids|/usr/share/misc/pci.ids|/usr/share/pci.ids", "sys-apps/hwdata" },
};
#define NDEPS ((int)(sizeof deps / sizeof *deps))
static signed char dep_ok[NDEPS];
static bool deps_loaded, is_gentoo;

static bool
any_file(const char *list)
{
	char buf[512];
	snprintf(buf, sizeof buf, "%s", list);
	for (char *t = strtok(buf, "|"); t; t = strtok(NULL, "|"))
		if (!access(t, R_OK)) return true;
	return false;
}

/* ID=gentoo o funtoo, o gentoo entre las palabras de ID_LIKE; con o sin comillas */
static bool
gentoo_release(const char *path)
{
	FILE *f = fopen(path, "r");
	char line[256];
	bool yes = false;
	while (f && !yes && fgets(line, sizeof line, f)) {
		bool like = !strncmp(line, "ID_LIKE=", 8);
		if (!like && strncmp(line, "ID=", 3)) continue;
		for (char *t = strtok(strchr(line, '=') + 1, " \t\r\n\"'"); t && !yes; t = strtok(NULL, " \t\r\n\"'"))
			yes = !strcmp(t, "gentoo") || (!like && !strcmp(t, "funtoo"));
	}
	if (f) fclose(f);
	return yes;
}

static void
load_deps(void)
{
	char sh[1024] = "";
	size_t o = 0;
	if (s.deps_busy) return;
	for (int i = 0; i < NDEPS; i++) {
		const char *c = deps[i].check;
		dep_ok[i] = !strncmp(c, "pc:", 3) || !strcmp(c, "font") ? -1 : 0;	/* -1 = revisando */
		if (!strncmp(c, "bin:", 4)) {
			char b[128];
			snprintf(b, sizeof b, "%s", c + 4);
			for (char *t = strtok(b, "|"); t && !dep_ok[i]; t = strtok(NULL, "|")) dep_ok[i] = in_path(t);
		} else if (!strncmp(c, "file:", 5)) dep_ok[i] = any_file(c + 5);
		else if (!strcmp(c, "va")) {
			static const char *dirs[] = { "/usr/lib64/dri", "/usr/lib/dri", "/usr/lib/x86_64-linux-gnu/dri", "/run/opengl-driver/lib/dri" };
			for (size_t d = 0; d < sizeof dirs / sizeof *dirs && !dep_ok[i]; d++) {
				DIR *dir = opendir(dirs[d]);
				struct dirent *e;
				while (dir && (e = readdir(dir))) if (strstr(e->d_name, "_drv_video.so")) { dep_ok[i] = 1; break; }
				if (dir) closedir(dir);
			}
		} else if (!strncmp(c, "pc:", 3))
			o += (size_t)snprintf(sh + o, sizeof sh - o, "pkg-config --exists %s 2>/dev/null && echo 'pc:%s';", c + 3, c + 3);
	}
	snprintf(sh + o, sizeof sh - o, "fc-list 2>/dev/null | grep -q 'Symbols Nerd Font' && echo font; :");
	/* pkg-config y fc-list tardan: en segundo plano */
	s.deps_busy = ui_job_start(&s.deps_job, sh, NULL);
	for (int i = 0; !s.deps_busy && i < NDEPS; i++) if (dep_ok[i] < 0) dep_ok[i] = 0;
	is_gentoo = gentoo_release("/etc/os-release");
	deps_loaded = true;
}

void
deps_done(void)
{
	for (int i = 0; i < NDEPS; i++) {
		const char *c = deps[i].check;
		if (!strncmp(c, "pc:", 3) || !strcmp(c, "font")) {
			char line[64];
			snprintf(line, sizeof line, "%s\n", c);
			dep_ok[i] = strstr(s.deps_job.out, line) != NULL;
		}
	}
}

void
page_deps(Ui *ui)
{
	if (!deps_loaded) load_deps();
	int miss[3] = { 0 };
	for (int i = 0; i < NDEPS; i++) if (!dep_ok[i]) miss[deps[i].kind]++;
	char sum[160];
	if (s.deps_busy)
		snprintf(sum, sizeof sum, "Revisando…");
	else if (!miss[D_BUILD] && !miss[D_NEED])
		snprintf(sum, sizeof sum, "Tienes todo lo obligatorio. Opcionales que faltan: %d (solo se apaga lo suyo).", miss[D_OPT]);
	else
		snprintf(sum, sizeof sum, "Faltan %d obligatoria%s y %d opcional%s.", miss[D_BUILD] + miss[D_NEED],
			 miss[D_BUILD] + miss[D_NEED] == 1 ? "" : "s", miss[D_OPT], miss[D_OPT] == 1 ? "" : "es");
	/* fila de 32, igual que los botones: la página empieza en TOP y lo de arriba se recorta */
	ui_text_in(ui, ui->font, R(CX, cy, CW - 330, 32), sum, miss[D_BUILD] + miss[D_NEED] ? ui->th.warn : ui->th.fg, -1);
	if (ui_button(ui, R(CX + CW - 150, cy, 150, 32), "Revisar de nuevo", false)) load_deps();
	if (!s.deps_busy && miss[0] + miss[1] + miss[2] &&
	    ui_button(ui, R(CX + CW - 320, cy, 160, 32), is_gentoo ? "Copiar emerge" : "Copiar lista", true)) {
		/* lo que falta, para pegarlo en la terminal */
		char cmd[2048];
		size_t o = (size_t)snprintf(cmd, sizeof cmd, "printf '%%s' '%s", is_gentoo ? "sudo emerge -av" : "Falta:");
		for (int i = 0; i < NDEPS && o < sizeof cmd - 64; i++) {
			if (dep_ok[i] || !strcmp(deps[i].check, "font")) continue;
			char pkg[96];
			snprintf(pkg, sizeof pkg, "%s", is_gentoo ? deps[i].gentoo : deps[i].name);
			char *g = strstr(pkg, " (GURU)"); if (g) *g = 0;
			for (char *c = pkg; *c; c++) if (*c == '\'') *c = ' ';
			o += (size_t)snprintf(cmd + o, sizeof cmd - o, " %s", pkg);
		}
		snprintf(cmd + o, sizeof cmd - o, "' | wl-copy");
		ui_spawn(cmd);
		toast("Copiado%s", is_gentoo ? ": pégalo en la terminal" : "");
	}
	cy += 38;
	ui_text(ui, ui->font_small, CX, cy, is_gentoo ? "Los marcados (GURU) vienen de ese overlay. Guía para otras distros: DEPENDENCIAS.md"
						      : "Cómo instalarlas en tu distro: DEPENDENCIAS.md (en la carpeta de Vanta)", ui->th.dim, 0);
	cy += 18;
	static const char *titles[] = { "PARA COMPILAR (OBLIGATORIAS)", "PARA USARLO (OBLIGATORIAS)", "OPCIONALES" };
	for (int k = D_BUILD; k <= D_OPT; k++) {
		section(ui, titles[k]);
		for (int i = 0; i < NDEPS; i++) {
			if (deps[i].kind != k) continue;
			bool wait = dep_ok[i] < 0, ok = dep_ok[i] > 0;
			uint32_t col = ok ? ui->th.accent : k == D_OPT || wait ? ui->th.dim : ui->th.warn;
			ui_text_in(ui, ui->font_icon, R(CX + 4, cy, 24, 40), wait ? "…" : ok ? "\U000f012c" : "\U000f0156", col, 0);
			ui_text(ui, ui->font, CX + 36, cy + 2, deps[i].name, ok ? ui->th.fg : col, 260);
			ui_text(ui, ui->font_small, CX + 36, cy + 22, deps[i].what, ui->th.dim, 300);
			const char *st = wait ? "revisando…" : ok ? "instalada" : k == D_OPT ? "no instalada" : "falta";
			int sw = ui_text_width(ui->font_small, st);
			ui_text(ui, ui->font_small, CX + CW - sw - 8, cy + 4, st, ok ? ui->th.dim : col, 0);
			if (!ok && !wait && is_gentoo) {
				const char *pk = deps[i].gentoo;
				int pw = ui_text_width(ui->font_small, pk);
				ui_text(ui, ui->font_small, CX + CW - pw - 8, cy + 22, pk, ui->th.dim, 0);
			}
			ui_rect(ui, R(CX, cy + 43, CW, 1), 0, 0xffffff0d);
			cy += 44;
		}
	}
	cy += 10;
}
