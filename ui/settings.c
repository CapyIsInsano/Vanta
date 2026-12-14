/* vanta-settings: Vanta's settings window (Mod+,). Plain C on vanta-ui.
 * Everything lives in ~/.config/vanta/vanta.conf (+ keys.conf), which the
 * sh scripts read, so this program holds no state of its own. */
#include <ctype.h>
#include <dirent.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon.h>

#include "ui.h"

#define WIN_W 980
#define WIN_H 660
#define SIDE_W 228
#define CX (SIDE_W + 36)
#define CW (WIN_W - CX - 36)
#define TOP 92
#define ROW 56
#define VERSION "0.2"

enum { T_USER, T_GENERAL, T_APPS, T_KEYS, T_LOOK, T_SCREENS, T_SYSTEM, T_CREDITS, T_COUNT };
static const char *tab_icon[] = { "\U000f0004", "\U000f0493", "\U000f003b", "\U000f030c", "\U000f03d8", "\U000f0379", "\U000f0431", "\U000f02fc" };
static const char *tab_name[] = { "Usuario", "General", "Apps por defecto", "Atajos de teclado", "Apariencia e iconos", "Pantallas", "Complementos", "Créditos" };

/* ---- keybinds ---------------------------------------------------- */
#define MAX_KEYS 128
typedef struct { char combo[64]; char action[192]; } Key;

/* ---- outputs (wlr-randr) ----------------------------------------- */
#define MAX_OUT 4
#define MAX_MODES 48
typedef struct {
	char name[32], desc[96];
	bool enabled;
	char modes[MAX_MODES][40];
	int nmodes, mode;
	int scale100;		/* 100 = 1.0 */
	char x[8], y[8];
	int transform;
} Output;
static const char *transforms[] = { "normal", "90", "180", "270" };
static const char *transform_names[] = { "Normal", "90°", "180°", "270°" };

typedef struct {
	int tab;
	int scroll[T_COUNT];
	int content_h;
	char msg[160];
	time_t msg_t;

	/* user */
	char user[64], realname[128], host[64], distro[96], kernel[96], cpu[128], uptime[64], mem[64], disk[64];
	pixman_image_t *avatar;

	/* apps */
	char terminal[128], browser[128], files[128], editor[128], launcher_font[96], ui_font[96];

	/* keys */
	Key keys[MAX_KEYS];
	int nkeys;
	int capture;		/* index of key row capturing a combo, -1 none */
	bool keys_dirty;

	/* screens */
	Output out[MAX_OUT];
	int nout;

	/* look */
	char icon_themes[24][64];
	int nicons, icon_sel;

	/* system */
	char bt_mac[32];
	bool has[16];

	/* credits */
	char update_info[160];
} S;

static S s;

static void
toast(const char *fmt, const char *arg)
{
	snprintf(s.msg, sizeof s.msg, fmt, arg ? arg : "");
	s.msg_t = time(NULL);
}

static bool
have(const char *bin)
{
	char cmd[160];
	snprintf(cmd, sizeof cmd, "command -v %s >/dev/null 2>&1", bin);
	return system(cmd) == 0;
}

static void
trim(char *b)
{
	size_t l = strlen(b);
	while (l && isspace((unsigned char)b[l - 1])) b[--l] = 0;
}

/* run a command in the user's terminal and keep it open at the end */
static void
in_terminal(const char *cmd)
{
	char c[1024];
	snprintf(c, sizeof c, "%s -e sh -c '%s; printf \"\\n[Enter para cerrar] \"; read -r _'",
		 conf_get("TERMINAL", "kitty"), cmd);
	ui_spawn(c);
}

/* ------------------------------------------------------------------ */
/* data loading                                                        */

static void
load_user(void)
{
	struct passwd *pw = getpwuid(getuid());
	snprintf(s.user, sizeof s.user, "%s", pw ? pw->pw_name : "usuario");
	snprintf(s.realname, sizeof s.realname, "%s", pw && pw->pw_gecos && *pw->pw_gecos ? pw->pw_gecos : s.user);
	char *comma = strchr(s.realname, ',');
	if (comma) *comma = 0;
	gethostname(s.host, sizeof s.host);

	char line[256];
	s.distro[0] = 0;
	FILE *f = fopen("/etc/os-release", "r");
	while (f && fgets(line, sizeof line, f))
		if (!strncmp(line, "PRETTY_NAME=", 12)) {
			char *v = line + 12;
			if (*v == '"') v++;
			v[strcspn(v, "\"\n")] = 0;
			snprintf(s.distro, sizeof s.distro, "%s", v);
		}
	if (f) fclose(f);

	struct utsname u;
	if (!uname(&u)) snprintf(s.kernel, sizeof s.kernel, "%s %s", u.release, u.machine);

	s.cpu[0] = 0;
	f = fopen("/proc/cpuinfo", "r");
	while (f && fgets(line, sizeof line, f))
		if (!strncmp(line, "model name", 10)) {
			char *v = strchr(line, ':');
			if (v) { v += 2; v[strcspn(v, "\n")] = 0; snprintf(s.cpu, sizeof s.cpu, "%s", v); }
			break;
		}
	if (f) fclose(f);

	double up = 0;
	f = fopen("/proc/uptime", "r");
	if (f) { if (fscanf(f, "%lf", &up) != 1) up = 0; fclose(f); }
	int h = (int)up / 3600, m = ((int)up % 3600) / 60;
	snprintf(s.uptime, sizeof s.uptime, "%d h %d min", h, m);

	long total = 0, avail = 0;
	f = fopen("/proc/meminfo", "r");
	while (f && fgets(line, sizeof line, f)) {
		sscanf(line, "MemTotal: %ld", &total);
		sscanf(line, "MemAvailable: %ld", &avail);
	}
	if (f) fclose(f);
	snprintf(s.mem, sizeof s.mem, "%.1f / %.1f GB", (total - avail) / 1048576.0, total / 1048576.0);

	struct statvfs sv;
	const char *home = getenv("HOME");
	if (home && !statvfs(home, &sv))
		snprintf(s.disk, sizeof s.disk, "%.0f GB libres de %.0f GB",
			 (double)sv.f_bavail * sv.f_frsize / 1e9, (double)sv.f_blocks * sv.f_frsize / 1e9);

	char face[512];
	snprintf(face, sizeof face, "%s/.face", home ? home : "");
	if (!s.avatar && access(face, R_OK) == 0)
		s.avatar = ui_load_image(face, 96, 96);
}

static const char *
keys_path(void)
{
	static char p[512];
	snprintf(p, sizeof p, "%s", conf_path());
	char *sl = strrchr(p, '/');
	if (sl) strcpy(sl + 1, "keys.conf");
	return p;
}

static void
load_keys(void)
{
	s.nkeys = 0;
	FILE *f = fopen(keys_path(), "r");
	if (!f) {
		/* first run: let vanta-keys create it from dwl's config.h or defaults */
		if (system("vanta-keys init >/dev/null 2>&1")) {}
		f = fopen(keys_path(), "r");
	}
	char line[300];
	while (f && fgets(line, sizeof line, f) && s.nkeys < MAX_KEYS) {
		char *p = line;
		while (isspace((unsigned char)*p)) p++;
		if (!*p || *p == '#') continue;
		p[strcspn(p, "\n")] = 0;
		Key *k = &s.keys[s.nkeys];
		char *sp = p + strcspn(p, " \t");
		size_t cl = (size_t)(sp - p);
		snprintf(k->combo, sizeof k->combo, "%.*s", (int)cl, p);
		while (isspace((unsigned char)*sp)) sp++;
		snprintf(k->action, sizeof k->action, "%s", sp);
		s.nkeys++;
	}
	if (f) fclose(f);
	s.keys_dirty = false;
}

static bool
save_keys(void)
{
	char tmp[600];
	snprintf(tmp, sizeof tmp, "%s.tmp", keys_path());
	FILE *f = fopen(tmp, "w");
	if (!f) return false;
	fprintf(f, "# Vanta keybinds: COMBO ACCION [ARGS]\n"
		   "# COMBO: MOD+SHIFT+CTRL+ALT+SUPER+Tecla (MOD = el MODKEY de dwl)\n"
		   "# ACCIONES: spawn CMD, killclient, quit, focusstack +1|-1, incnmaster +1|-1,\n"
		   "#   setmfact +0.05|-0.05, zoom, view N|all, tag N|all, toggleview N, toggletag N,\n"
		   "#   setlayout tile|float|monocle, togglefloating, togglefullscreen,\n"
		   "#   focusmon left|right, tagmon left|right\n"
		   "# Generado por vanta-settings. Aplica con: vanta-keys apply\n\n");
	for (int i = 0; i < s.nkeys; i++)
		if (*s.keys[i].combo && *s.keys[i].action)
			fprintf(f, "%-24s %s\n", s.keys[i].combo, s.keys[i].action);
	fclose(f);
	rename(tmp, keys_path());
	s.keys_dirty = false;
	return true;
}

static void
load_outputs(void)
{
	s.nout = 0;
	char *buf = malloc(65536);
	if (!buf) return;
	if (ui_run_cmd("wlr-randr 2>/dev/null", buf, 65536) != 0 || !*buf) { free(buf); return; }
	Output *o = NULL;
	bool in_modes = false;
	for (char *line = strtok(buf, "\n"); line; line = strtok(NULL, "\n")) {
		if (line[0] != ' ') {
			if (s.nout >= MAX_OUT) break;
			o = &s.out[s.nout++];
			memset(o, 0, sizeof *o);
			o->scale100 = 100;
			strcpy(o->x, "0"); strcpy(o->y, "0");
			sscanf(line, "%31s", o->name);
			char *q = strchr(line, '"');
			if (q) { snprintf(o->desc, sizeof o->desc, "%s", q + 1); o->desc[strcspn(o->desc, "\"")] = 0; }
			in_modes = false;
			continue;
		}
		if (!o) continue;
		char *p = line;
		while (*p == ' ') p++;
		if (!strncmp(p, "Enabled:", 8)) { o->enabled = strstr(p, "yes") != NULL; in_modes = false; }
		else if (!strncmp(p, "Modes:", 6)) in_modes = true;
		else if (!strncmp(p, "Position:", 9)) { in_modes = false; sscanf(p + 9, " %7[^,],%7s", o->x, o->y); }
		else if (!strncmp(p, "Scale:", 6)) { in_modes = false; o->scale100 = (int)(atof(p + 6) * 100 + 0.5); }
		else if (!strncmp(p, "Transform:", 10)) {
			in_modes = false;
			for (int i = 0; i < 4; i++) if (strstr(p + 10, transforms[i])) o->transform = i;
		} else if (in_modes && isdigit((unsigned char)*p) && o->nmodes < MAX_MODES) {
			int w, h; double hz;
			if (sscanf(p, "%dx%d px, %lf Hz", &w, &h, &hz) == 3) {
				snprintf(o->modes[o->nmodes], 40, "%dx%d@%.3f", w, h, hz);
				if (strstr(p, "current")) o->mode = o->nmodes;
				o->nmodes++;
			}
		} else if (*p && !in_modes) {
			/* other properties */
		}
	}
	free(buf);
}

static void
load_icon_themes(void)
{
	s.nicons = 0;
	const char *home = getenv("HOME");
	char dirs[3][512];
	snprintf(dirs[0], 512, "%s/.local/share/icons", home ? home : "");
	snprintf(dirs[1], 512, "%s/.icons", home ? home : "");
	snprintf(dirs[2], 512, "/usr/share/icons");
	const char *cur = conf_get("ICON_THEME", "");
	s.icon_sel = 0;
	strcpy(s.icon_themes[s.nicons++], "(del sistema)");
	for (int d = 0; d < 3; d++) {
		DIR *dir = opendir(dirs[d]);
		struct dirent *e;
		while (dir && (e = readdir(dir)) && s.nicons < 24) {
			if (e->d_name[0] == '.' || !strcmp(e->d_name, "default") || !strcmp(e->d_name, "hicolor")) continue;
			char p[1024];
			/* icon themes have more than a cursors/ dir */
			snprintf(p, sizeof p, "%s/%s/index.theme", dirs[d], e->d_name);
			if (access(p, R_OK)) continue;
			snprintf(p, sizeof p, "%s/%s/cursors", dirs[d], e->d_name);
			struct stat st;
			char p2[1024];
			snprintf(p2, sizeof p2, "%s/%s/scalable", dirs[d], e->d_name);
			char p3[1024];
			snprintf(p3, sizeof p3, "%s/%s/48x48", dirs[d], e->d_name);
			if (!stat(p, &st) && stat(p2, &st) && stat(p3, &st)) {
				/* only cursors: still allow if it has other dirs, skip pure cursor themes */
				DIR *sub;
				snprintf(p, sizeof p, "%s/%s", dirs[d], e->d_name);
				sub = opendir(p);
				int n = 0;
				struct dirent *se;
				while (sub && (se = readdir(sub))) if (se->d_name[0] != '.') n++;
				if (sub) closedir(sub);
				if (n <= 2) continue;
			}
			bool dup = false;
			for (int i = 0; i < s.nicons; i++) if (!strcmp(s.icon_themes[i], e->d_name)) dup = true;
			if (dup) continue;
			snprintf(s.icon_themes[s.nicons], 64, "%s", e->d_name);
			if (!strcmp(e->d_name, cur)) s.icon_sel = s.nicons;
			s.nicons++;
		}
		if (dir) closedir(dir);
	}
}

static void
load_all(void)
{
	conf_load();
	load_user();
	snprintf(s.terminal, sizeof s.terminal, "%s", conf_get("TERMINAL", "kitty"));
	snprintf(s.browser, sizeof s.browser, "%s", conf_get("BROWSER", "firefox"));
	snprintf(s.files, sizeof s.files, "%s", conf_get("FILES", "pcmanfm"));
	snprintf(s.editor, sizeof s.editor, "%s", conf_get("EDITOR_APP", "kitty -e nvim"));
	snprintf(s.launcher_font, sizeof s.launcher_font, "%s", conf_get("LAUNCHER_FONT", "sans:size=12"));
	snprintf(s.ui_font, sizeof s.ui_font, "%s", conf_get("UI_FONT", "sans"));
	snprintf(s.bt_mac, sizeof s.bt_mac, "%s", conf_get("BT_HEADSET", ""));
	load_keys();
	load_outputs();
	load_icon_themes();
	const char *bins[] = { "nmcli", "bluetoothctl", "wlsunset", "mako", "swayidle", "swaylock", "wl-paste", "git", "wlr-randr" };
	for (int i = 0; i < 9; i++) s.has[i] = have(bins[i]);
}
enum { H_NMCLI, H_BT, H_SUNSET, H_MAKO, H_IDLE, H_LOCK, H_WLPASTE, H_GIT, H_RANDR };

/* ------------------------------------------------------------------ */
/* layout helpers                                                      */

static int cy;	/* running y inside the scrolled content */

static void
section(Ui *ui, const char *title)
{
	cy += 8;
	ui_text(ui, ui->font_small, CX, cy, title, ui->th.accent, 0);
	cy += 24;
}

/* label on the left, returns the rect for the control on the right */
static Rect
row(Ui *ui, const char *label, const char *desc)
{
	Rect r = R(CX, cy, CW, ROW);
	if (desc && *desc) {
		ui_text(ui, ui->font, CX + 4, cy + 8, label, ui->th.fg, CW - 380);
		ui_text(ui, ui->font_small, CX + 4, cy + 30, desc, ui->th.dim, CW - 380);
	} else {
		ui_text_in(ui, ui->font, R(CX + 4, cy, CW - 380, ROW), label, ui->th.fg, -1);
	}
	ui_rect(ui, R(CX, cy + ROW - 1, CW, 1), 0, 0xffffff0d);
	cy += ROW;
	return R(r.x + r.w - 370, r.y + 10, 370, ROW - 20);
}

static bool
conf_toggle(Ui *ui, const char *label, const char *desc, const char *key, int def)
{
	Rect c = row(ui, label, desc);
	bool v = conf_get_int(key, def) != 0;
	if (ui_toggle(ui, c, &v)) { conf_set(key, v ? "1" : "0"); return true; }
	return false;
}

static bool
conf_stepper(Ui *ui, const char *label, const char *desc, const char *key, int def, int min, int max, int step)
{
	Rect c = row(ui, label, desc);
	int v = conf_get_int(key, def);
	if (ui_stepper(ui, c, &v, min, max, step)) {
		char b[16];
		snprintf(b, sizeof b, "%d", v);
		conf_set(key, b);
		return true;
	}
	return false;
}

static bool
conf_choice(Ui *ui, const char *label, const char *desc, const char *key, const char **vals, const char **names, int n)
{
	Rect c = row(ui, label, desc);
	const char *cur = conf_get(key, vals[0]);
	int sel = 0;
	for (int i = 0; i < n; i++) if (!strcmp(cur, vals[i])) sel = i;
	if (ui_choice(ui, c, names, n, &sel)) { conf_set(key, vals[sel]); return true; }
	return false;
}

static void
conf_input(Ui *ui, const char *label, const char *desc, const char *key, char *buf, size_t cap)
{
	Rect c = row(ui, label, desc);
	if (ui_input(ui, c, buf, cap, "") && ui->focus == 0) {
		conf_set(key, buf);
		toast("Guardado: %s", label);
	}
}

/* ------------------------------------------------------------------ */
/* pages                                                               */

static void
info_card(Ui *ui, Rect r, const char *icon, const char *title, const char *value)
{
	ui_rect(ui, r, 12, ui->th.card);
	ui_text(ui, ui->font_icon, r.x + 16, r.y + 16, icon, ui->th.accent, 0);
	ui_text(ui, ui->font_small, r.x + 48, r.y + 14, title, ui->th.dim, r.w - 60);
	ui_text(ui, ui->font, r.x + 48, r.y + 34, value, ui->th.fg, r.w - 60);
}

static void
page_user(Ui *ui)
{
	Rect av = R(CX, cy, 96, 96);
	if (s.avatar) {
		ui_image(ui, s.avatar, av);
		for (int i = 0; i < 3; i++) ui_border(ui, R(av.x - i, av.y - i, av.w + 2 * i, av.h + 2 * i), 48 + i, ui->th.bg | 0xff);
	} else {
		ui_rect(ui, av, 48, ui->th.accent);
		char ini[8] = { (char)toupper((unsigned char)s.realname[0]), 0 };
		ui_text_in(ui, ui->font_big, av, ini, ui->th.accent_fg, 0);
	}
	ui_text(ui, ui->font_big, CX + 120, cy + 18, s.realname, ui->th.fg, CW - 130);
	char uh[160];
	snprintf(uh, sizeof uh, "%s@%s", s.user, s.host);
	ui_text(ui, ui->font, CX + 120, cy + 52, uh, ui->th.dim, CW - 130);
	cy += 124;

	int cw = (CW - 16) / 2;
	info_card(ui, R(CX, cy, cw, 66), "\U000f033d", "Sistema", s.distro);
	info_card(ui, R(CX + cw + 16, cy, cw, 66), "", "Kernel", s.kernel);
	cy += 80;
	info_card(ui, R(CX, cy, cw, 66), "\U000f0ee0", "Procesador", s.cpu);
	info_card(ui, R(CX + cw + 16, cy, cw, 66), "\U000f035b", "Memoria en uso", s.mem);
	cy += 80;
	info_card(ui, R(CX, cy, cw, 66), "\U000f02ca", "Disco (home)", s.disk);
	info_card(ui, R(CX + cw + 16, cy, cw, 66), "\U000f0954", "Encendido hace", s.uptime);
	cy += 84;
	ui_text(ui, ui->font_small, CX, cy, "Pon una imagen en ~/.face para usarla como foto de perfil.", ui->th.dim, 0);
	cy += 24;
}

static void
page_general(Ui *ui)
{
	static const char *cv[] = { "clock", "distro", "none" }, *cn[] = { "Hora", "Distro", "Nada" };
	static const char *fv[] = { "%H:%M", "%I:%M %p" }, *fn[] = { "24 h", "12 h" };
	static const char *mv[] = { "alt", "super" }, *mn[] = { "Alt", "Super" };
	section(ui, "BARRA");
	if (conf_choice(ui, "Centro de la barra", "Hora grande o nombre de tu distro", "BAR_CENTER", cv, cn, 3))
		ui_spawn("vanta-status -r");
	if (conf_choice(ui, "Formato de hora", NULL, "CLOCK_FMT", fv, fn, 2))
		ui_spawn("vanta-status -r");
	{
		Rect c = row(ui, "Barra abajo", "Se mueve al instante");
		bool v = conf_get_int("BAR_BOTTOM", 0);
		if (ui_toggle(ui, c, &v)) {
			conf_set("BAR_BOTTOM", v ? "1" : "0");
			ui_spawn(v ? "dwlb -set-bottom all" : "dwlb -set-top all");
		}
	}
	conf_toggle(ui, "Ocultar tags vacíos", "Al volver a entrar a la sesión", "BAR_HIDE_VACANT", 1);
	conf_stepper(ui, "Separación de arriba", "Píxeles (al volver a entrar)", "BAR_MARGIN_TOP", 8, 0, 60, 2);
	conf_stepper(ui, "Separación de los lados", "Píxeles (al volver a entrar)", "BAR_MARGIN_SIDE", 10, 0, 200, 2);
	conf_stepper(ui, "Redondeo", "Radio de las esquinas", "BAR_RADIUS", 12, 0, 30, 1);
	conf_stepper(ui, "Líneas del centro", "Largo en píxeles, 0 = sin líneas", "BAR_CENTER_LINES", 140, 0, 400, 20);
	section(ui, "ESTADO");
	conf_stepper(ui, "Refresco", "Segundos entre actualizaciones", "STATUS_INTERVAL", 5, 1, 60, 1);
	conf_toggle(ui, "Nombre de la red wifi", "Cuesta un nmcli cada 30 s", "WIFI_SSID", 0);
	section(ui, "TECLADO");
	conf_choice(ui, "Tecla MOD", "Debe ser la misma que en el config.h de dwl", "MODKEY", mv, mn, 2);
}

static void
page_apps(Ui *ui)
{
	section(ui, "APLICACIONES");
	conf_input(ui, "Terminal", "Comando (Mod+Enter)", "TERMINAL", s.terminal, sizeof s.terminal);
	conf_input(ui, "Navegador", "Comando para vanta-open browser", "BROWSER", s.browser, sizeof s.browser);
	conf_input(ui, "Archivos", "Gestor de archivos", "FILES", s.files, sizeof s.files);
	conf_input(ui, "Editor", "Comando para vanta-open editor", "EDITOR_APP", s.editor, sizeof s.editor);
	section(ui, "LANZADOR");
	conf_input(ui, "Fuente del lanzador", "Formato fontconfig", "LAUNCHER_FONT", s.launcher_font, sizeof s.launcher_font);
	{
		Rect c = row(ui, "Probar lanzador", "Mod+P · emojis, portapapeles y calculadora salen como apps");
		if (ui_button(ui, R(c.x + c.w - 120, c.y + 2, 120, 32), "Abrir", false)) ui_spawn("vanta-launcher");
	}
	cy += 10;
	ui_text(ui, ui->font_small, CX, cy, "Usa vanta-open terminal|browser|files|editor en tus atajos para abrir estas apps.", ui->th.dim, 0);
	cy += 24;
}

static void
format_combo(Ui *ui, char *out, size_t cap)
{
	char name[64];
	uint32_t k = ui->key;
	if (k >= 'A' && k <= 'Z') k = k - 'A' + 'a';
	xkb_keysym_get_name(k, name, sizeof name);
	snprintf(out, cap, "%s%s%s%s%s",
		 (ui->mods & UI_MOD_SUPER) || (ui->mods & UI_MOD_ALT) ? "MOD+" : "",
		 ui->mods & UI_MOD_SHIFT ? "SHIFT+" : "",
		 ui->mods & UI_MOD_CTRL ? "CTRL+" : "",
		 (ui->mods & UI_MOD_SUPER) && (ui->mods & UI_MOD_ALT) ? "ALT+" : "",
		 name);
}

static bool
is_modifier(uint32_t k)
{
	return (k >= XKB_KEY_Shift_L && k <= XKB_KEY_Hyper_R) || k == XKB_KEY_ISO_Level3_Shift;
}

static void
page_keys(Ui *ui)
{
	/* capture a combo for row s.capture */
	if (s.capture >= 0 && ui->key && !is_modifier(ui->key)) {
		if (ui->key == XKB_KEY_Escape && !ui->mods) s.capture = -1;
		else {
			format_combo(ui, s.keys[s.capture].combo, sizeof s.keys[0].combo);
			s.keys_dirty = true;
			s.capture = -1;
		}
		ui->key = 0;
	}

	ui_text(ui, ui->font_small, CX, cy, "Clic en la combinación para grabar otra. Aplicar recompila dwl (sus atajos van compilados).", ui->th.dim, CW);
	cy += 30;
	int del = -1, up = -1, down = -1;
	for (int i = 0; i < s.nkeys; i++) {
		Key *k = &s.keys[i];
		Rect chip = R(CX, cy + 6, 190, 34);
		bool h = ui_hover(ui, chip);
		ui_rect(ui, chip, 8, s.capture == i ? ui->th.accent : (h ? ui->th.line : ui->th.card));
		ui_text_in(ui, ui->font, R(chip.x + 10, chip.y, chip.w - 20, chip.h),
			   s.capture == i ? "pulsa la combinación…" : k->combo,
			   s.capture == i ? ui->th.accent_fg : ui->th.fg, -1);
		if (h && ui->clicked) { s.capture = s.capture == i ? -1 : i; ui->clicked = false; }

		if (ui_input(ui, R(CX + 202, cy + 6, CW - 202 - 118, 34), k->action, sizeof k->action, "acción, p. ej. spawn kitty"))
			s.keys_dirty = true;
		int bx = CX + CW - 110;
		if (ui_button(ui, R(bx, cy + 6, 34, 34), "\U000f005d", false)) up = i;
		if (ui_button(ui, R(bx + 38, cy + 6, 34, 34), "\U000f0045", false)) down = i;
		if (ui_button(ui, R(bx + 76, cy + 6, 34, 34), "\U000f0156", false)) del = i;
		cy += 44;
	}
	if (up > 0) { Key t = s.keys[up]; s.keys[up] = s.keys[up - 1]; s.keys[up - 1] = t; s.keys_dirty = true; }
	if (down >= 0 && down < s.nkeys - 1) { Key t = s.keys[down]; s.keys[down] = s.keys[down + 1]; s.keys[down + 1] = t; s.keys_dirty = true; }
	if (del >= 0) { memmove(&s.keys[del], &s.keys[del + 1], sizeof(Key) * (s.nkeys - del - 1)); s.nkeys--; s.keys_dirty = true; }
	cy += 10;
	if (ui_button(ui, R(CX, cy, 130, 34), "+ Añadir", false) && s.nkeys < MAX_KEYS) {
		memset(&s.keys[s.nkeys], 0, sizeof(Key));
		s.capture = s.nkeys++;
		s.keys_dirty = true;
	}
	if (ui_button(ui, R(CX + 140, cy, 170, 34), "Restaurar defecto", false)) {
		if (system("vanta-keys defaults >/dev/null 2>&1")) {}
		load_keys();
		toast("Atajos restaurados%s", "");
	}
	if (ui_button(ui, R(CX + CW - 300, cy, 140, 34), "Guardar", false)) {
		save_keys();
		toast("Guardado en %s", keys_path());
	}
	if (ui_button(ui, R(CX + CW - 150, cy, 150, 34), "Aplicar", true)) {
		save_keys();
		in_terminal("vanta-keys apply");
		toast("Recompilando dwl en la terminal; los atajos nuevos valen al reiniciar la sesión%s", "");
	}
	cy += 50;
}

static void
page_look(Ui *ui)
{
	static const uint32_t accents[] = { 0xb4a2f0ff, 0x89b4faff, 0x94e2d5ff, 0xa6e3a1ff, 0xf9e2afff, 0xfab387ff, 0xf38ba8ff, 0xf5c2e7ff };
	section(ui, "COLOR DE ACENTO");
	{
		uint32_t cur = ui_hex(conf_get("BAR_ACCENT", "b4a2f0"), 0xb4a2f0ff);
		int x = CX + 4;
		for (int i = 0; i < 8; i++) {
			if (ui_swatch(ui, R(x, cy + 8, 34, 34), accents[i], (cur | 0xff) == accents[i])) {
				char hex[8];
				snprintf(hex, sizeof hex, "%06x", accents[i] >> 8);
				conf_set("BAR_ACCENT", hex);
				ui->th.accent = accents[i];
				toast("Acento cambiado (la barra lo toma al volver a entrar)%s", "");
			}
			x += 48;
		}
		cy += 60;
	}
	section(ui, "TRANSPARENCIA");
	{
		Rect c = row(ui, "Opacidad de la barra", "0–255 (al volver a entrar)");
		const char *bg = conf_get("BAR_BG", "13111ce6");
		int a = strlen(bg) == 8 ? (int)strtol(bg + 6, NULL, 16) : 255;
		if (ui_stepper(ui, c, &a, 60, 255, 10)) {
			char nb[12];
			snprintf(nb, sizeof nb, "%.6s%02x", bg, a);
			conf_set("BAR_BG", nb);
		}
	}
	section(ui, "ICONOS Y FUENTES");
	{
		Rect c = row(ui, "Tema de iconos", "Lanzador y apps de Vanta");
		Rect l = R(c.x, c.y + 2, 34, 32), m = R(c.x + 40, c.y, c.w - 80, 36), rr = R(c.x + c.w - 34, c.y + 2, 34, 32);
		int old = s.icon_sel;
		if (ui_button(ui, l, "‹", false)) s.icon_sel = (s.icon_sel + s.nicons - 1) % s.nicons;
		if (ui_button(ui, rr, "›", false)) s.icon_sel = (s.icon_sel + 1) % s.nicons;
		if (ui_hover(ui, m) && ui->scroll) s.icon_sel = (s.icon_sel + s.nicons + ui->scroll) % s.nicons;
		ui_rect(ui, m, 8, ui->th.card);
		ui_text_in(ui, ui->font, m, s.icon_themes[s.icon_sel], ui->th.fg, 0);
		if (old != s.icon_sel) conf_set("ICON_THEME", s.icon_sel ? s.icon_themes[s.icon_sel] : "");
	}
	conf_input(ui, "Fuente de las ventanas", "Familia (ajustes y fondos)", "UI_FONT", s.ui_font, sizeof s.ui_font);
	{
		static char bar_font[128];
		if (!*bar_font) snprintf(bar_font, sizeof bar_font, "%s", conf_get("BAR_FONT", "sans:size=11,Symbols Nerd Font:size=11"));
		conf_input(ui, "Fuente de la barra", "fontconfig, con el fallback de iconos", "BAR_FONT", bar_font, sizeof bar_font);
	}
	section(ui, "FONDO");
	{
		Rect c = row(ui, "Fondo de pantalla", conf_get("WALLPAPER", "(ninguno)"));
		if (ui_button(ui, R(c.x + c.w - 150, c.y + 2, 150, 32), "Elegir… (Mod+W)", false)) ui_spawn("vanta-wall");
	}
}

static void
apply_outputs(void)
{
	char cmd[2048] = "wlr-randr";
	for (int i = 0; i < s.nout; i++) {
		Output *o = &s.out[i];
		char part[256];
		if (!o->enabled) {
			snprintf(part, sizeof part, " --output %s --off", o->name);
		} else {
			snprintf(part, sizeof part, " --output %s --on --mode %sHz --pos %s,%s --scale %.2f --transform %s",
				 o->name, o->nmodes ? o->modes[o->mode] : "", o->x, o->y, o->scale100 / 100.0, transforms[o->transform]);
			if (!o->nmodes) { char *m = strstr(part, " --mode Hz"); if (m) memmove(m, m + 10, strlen(m + 10) + 1); }
		}
		strncat(cmd, part, sizeof cmd - strlen(cmd) - 1);
	}
	if (system(cmd) != 0) { toast("wlr-randr falló%s", ""); return; }
	/* persist for autostart */
	char path[600];
	snprintf(path, sizeof path, "%s", conf_path());
	char *sl = strrchr(path, '/');
	if (sl) strcpy(sl + 1, "monitors.sh");
	FILE *f = fopen(path, "w");
	if (f) {
		fprintf(f, "#!/bin/sh\n# generado por vanta-settings; lo ejecuta autostart.sh\n%s\n", cmd);
		fclose(f);
		chmod(path, 0755);
	}
	toast("Pantallas aplicadas y guardadas en monitors.sh%s", "");
}

static void
page_screens(Ui *ui)
{
	if (!s.has[H_RANDR]) {
		ui_text(ui, ui->font, CX, cy, "Instala wlr-randr (gui-apps/wlr-randr) para configurar pantallas.", ui->th.warn, 0);
		cy += 30;
		return;
	}
	if (!s.nout) { ui_text(ui, ui->font, CX, cy, "No encontré pantallas.", ui->th.dim, 0); cy += 30; }
	for (int i = 0; i < s.nout; i++) {
		Output *o = &s.out[i];
		char t[160];
		snprintf(t, sizeof t, "%s  ·  %s", o->name, o->desc);
		section(ui, t);
		{
			Rect c = row(ui, "Encendida", NULL);
			ui_toggle(ui, c, &o->enabled);
		}
		{
			Rect c = row(ui, "Resolución y frecuencia", NULL);
			Rect l = R(c.x, c.y + 2, 34, 32), m = R(c.x + 40, c.y, c.w - 80, 36), rr = R(c.x + c.w - 34, c.y + 2, 34, 32);
			if (o->nmodes) {
				if (ui_button(ui, l, "‹", false)) o->mode = (o->mode + o->nmodes - 1) % o->nmodes;
				if (ui_button(ui, rr, "›", false)) o->mode = (o->mode + 1) % o->nmodes;
				if (ui_hover(ui, m) && ui->scroll) o->mode = (o->mode + o->nmodes + ui->scroll) % o->nmodes;
				ui_rect(ui, m, 8, ui->th.card);
				char mm[48];
				snprintf(mm, sizeof mm, "%s Hz", o->modes[o->mode]);
				char *at = strchr(mm, '@');
				if (at) *at = ' ';
				ui_text_in(ui, ui->font, m, mm, ui->th.fg, 0);
			}
		}
		{
			Rect c = row(ui, "Escala", "En %");
			ui_stepper(ui, c, &o->scale100, 50, 300, 25);
		}
		{
			Rect c = row(ui, "Posición", "x, y en píxeles");
			ui_input(ui, R(c.x + c.w - 210, c.y, 100, 36), o->x, sizeof o->x, "x");
			ui_input(ui, R(c.x + c.w - 100, c.y, 100, 36), o->y, sizeof o->y, "y");
		}
		{
			Rect c = row(ui, "Rotación", NULL);
			ui_choice(ui, c, transform_names, 4, &o->transform);
		}
	}
	cy += 12;
	if (ui_button(ui, R(CX + CW - 150, cy, 150, 34), "Aplicar", true)) apply_outputs();
	if (ui_button(ui, R(CX + CW - 300, cy, 140, 34), "Recargar", false)) load_outputs();
	cy += 50;
	ui_text(ui, ui->font_small, CX, cy, "En autostart.sh cambia tu línea de wlr-randr por: ~/.config/vanta/monitors.sh", ui->th.dim, 0);
	cy += 24;
}

static bool
cmd_ok(const char *cmd)
{
	return system(cmd) == 0;
}

static void
sys_row(Ui *ui, const char *label, const char *desc, bool available, const char *probe,
	const char *on, const char *off, const char *conf_key, int def)
{
	Rect c = row(ui, label, available ? desc : "No instalado");
	if (!available) return;
	bool v = conf_key ? conf_get_int(conf_key, def) != 0 : cmd_ok(probe);
	if (ui_toggle(ui, c, &v)) {
		ui_spawn(v ? on : off);
		if (conf_key) conf_set(conf_key, v ? "1" : "0");
	}
}

static void
page_system(Ui *ui)
{
	section(ui, "CONEXIONES");
	sys_row(ui, "Wi-Fi", "nmcli radio wifi", s.has[H_NMCLI],
		"nmcli radio wifi | grep -q enabled", "nmcli radio wifi on", "nmcli radio wifi off", NULL, 0);
	{
		Rect c = row(ui, "Redes", "Elegir red en nmtui");
		if (ui_button(ui, R(c.x + c.w - 120, c.y + 2, 120, 32), "Abrir", false)) in_terminal("nmtui");
	}
	sys_row(ui, "Bluetooth", "bluetoothctl power", s.has[H_BT],
		"bluetoothctl show | grep -q 'Powered: yes'", "bluetoothctl power on", "bluetoothctl power off", NULL, 0);
	if (s.has[H_BT]) {
		Rect c = row(ui, "Audífonos", "MAC para conectar con un clic");
		if (ui_input(ui, R(c.x, c.y, c.w - 130, 36), s.bt_mac, sizeof s.bt_mac, "AA:BB:CC:DD:EE:FF") && !ui->focus)
			conf_set("BT_HEADSET", s.bt_mac);
		if (ui_button(ui, R(c.x + c.w - 120, c.y + 2, 120, 32), "Conectar", false) && *s.bt_mac) {
			char cmd[128];
			snprintf(cmd, sizeof cmd, "bluetoothctl connect %s", s.bt_mac);
			ui_spawn(cmd);
			toast("Conectando %s…", s.bt_mac);
		}
	}
	section(ui, "ESCRITORIO");
	sys_row(ui, "Historial del portapapeles", "vanta-clip (sh, solo texto)", s.has[H_WLPASTE],
		NULL, "vanta-clip daemon", "pkill -f 'wl-paste --type text --watch vanta-clip'", "CLIP_HISTORY", 1);
	sys_row(ui, "Luz nocturna", "wlsunset", s.has[H_SUNSET],
		NULL, "wlsunset -t 4000 -T 6500 -l 0 -L 0", "pkill -x wlsunset", "NIGHT_LIGHT", 0);
	sys_row(ui, "Notificaciones", "mako", s.has[H_MAKO], NULL, "mako", "pkill -x mako", "NOTIFICATIONS", 0);
	sys_row(ui, "Bloqueo automático", "swayidle + swaylock", s.has[H_IDLE] && s.has[H_LOCK],
		NULL, "vanta-idle", "pkill -x swayidle", "AUTO_LOCK", 0);
	conf_stepper(ui, "Minutos para bloquear", NULL, "LOCK_MINUTES", 10, 1, 120, 1);
	ui_text(ui, ui->font_small, CX, cy + 6, "Lo que actives aquí arranca solo con la sesión (vanta-autostart).", ui->th.dim, 0);
	cy += 30;
}

static void
page_credits(Ui *ui)
{
	cy += 6;
	ui_text(ui, ui->font_big, CX, cy, "Vanta " VERSION, ui->th.fg, 0);
	ui_text(ui, ui->font, CX, cy + 32, "Escritorio ligerísimo para dwl, hecho para Gentoo.", ui->th.dim, 0);
	cy += 74;
	section(ui, "HECHO POR");
	ui_text(ui, ui->font, CX + 4, cy, "Capy  ·  github.com/CapyIsInsano/Vanta", ui->th.fg, 0);
	cy += 34;
	section(ui, "GRACIAS A");
	const char *credits[] = {
		"dwl  ·  el compositor (GPL-3.0)",
		"dwlb de kolunmi  ·  base de la barra (GPL-3.0)",
		"fcft y fuzzel de dnkl  ·  texto y lanzador (MIT)",
		"pixman  ·  dibujo",
		"stb_image de Sean Barrett  ·  imágenes (dominio público)",
		"Nerd Fonts  ·  iconos",
		"swaybg, wlr-randr, wl-clipboard, wtype",
	};
	for (size_t i = 0; i < sizeof credits / sizeof *credits; i++) {
		ui_text(ui, ui->font, CX + 4, cy, credits[i], ui->th.fg, CW);
		cy += 26;
	}
	cy += 10;
	section(ui, "ACTUALIZACIONES");
	{
		Rect c = row(ui, "Repositorio", *s.update_info ? s.update_info : conf_get("VANTA_DIR", "~/.local/share/vanta"));
		if (ui_button(ui, R(c.x + c.w - 300, c.y + 2, 140, 32), "Buscar", false)) {
			char out[160];
			ui_run_cmd("vanta-update check 2>&1 | tail -n 1", out, sizeof out);
			trim(out);
			snprintf(s.update_info, sizeof s.update_info, "%s", *out ? out : "Sin respuesta");
		}
		if (ui_button(ui, R(c.x + c.w - 150, c.y + 2, 150, 32), "Actualizar", true))
			in_terminal("vanta-update");
	}
}

/* ------------------------------------------------------------------ */

static void
frame(Ui *ui, void *data)
{
	(void)data;
	const Theme *t = &ui->th;

	if (ui->key == XKB_KEY_Escape && ui->focus == 0 && s.capture < 0) { ui_quit(ui); return; }
	if (ui->focus == 0 && s.capture < 0 && (ui->mods & UI_MOD_CTRL)) {
		if (ui->key == XKB_KEY_Page_Down || ui->key == XKB_KEY_Tab) s.tab = (s.tab + 1) % T_COUNT;
		if (ui->key == XKB_KEY_Page_Up || ui->key == XKB_KEY_ISO_Left_Tab) s.tab = (s.tab + T_COUNT - 1) % T_COUNT;
	}

	/* sidebar */
	ui_rect(ui, R(0, 0, SIDE_W, ui->h), 16, t->panel);
	ui_text(ui, ui->font_big, 26, 26, "Ajustes", t->fg, 0);
	ui_text(ui, ui->font_small, 26, 56, "Vanta " VERSION, t->dim, 0);
	for (int i = 0; i < T_COUNT; i++) {
		Rect r = R(12, 92 + i * 44, SIDE_W - 24, 38);
		bool h = ui_hover(ui, r);
		if (h && ui->clicked) { s.tab = i; ui->focus = 0; s.capture = -1; if (i == T_USER) load_user(); }
		if (s.tab == i) ui_rect(ui, r, 9, t->accent);
		else if (h) ui_rect(ui, r, 9, t->card);
		uint32_t c = s.tab == i ? t->accent_fg : t->fg;
		ui_text_in(ui, ui->font_icon, R(r.x + 12, r.y, 22, r.h), tab_icon[i], s.tab == i ? t->accent_fg : t->accent, 0);
		ui_text_in(ui, ui->font, R(r.x + 46, r.y, r.w - 52, r.h), tab_name[i], c, -1);
	}
	if (ui_button(ui, R(16, ui->h - 58, SIDE_W - 32, 38), "\U000f06b0  Actualizar Vanta", false)) {
		s.tab = T_CREDITS;
		in_terminal("vanta-update");
	}

	/* header */
	ui_text(ui, ui->font_big, CX, 30, tab_name[s.tab], t->fg, 0);
	if (ui_button(ui, R(ui->w - 52, 22, 32, 32), "\U000f0156", false)) { ui_quit(ui); return; }

	/* content */
	int view_h = ui->h - TOP - 16;
	Rect view = R(SIDE_W, TOP, ui->w - SIDE_W, view_h);
	int *sc = &s.scroll[s.tab];
	if (ui->scroll && ui_hover(ui, view) && !(s.tab == T_SCREENS && ui->mx > CX + CW - 370) &&
	    !(s.tab == T_LOOK && ui->mx > CX + CW - 370)) {
		*sc += ui->scroll * 48;
		ui->scroll = 0;
	}
	int max = s.content_h > view_h ? s.content_h - view_h : 0;
	if (*sc > max) *sc = max;
	if (*sc < 0) *sc = 0;

	ui_clip(ui, &view);
	/* hide clicks outside the visible content */
	bool in_view = ui_hover(ui, view);
	bool clicked = ui->clicked;
	if (!in_view) ui->clicked = false;
	cy = TOP - *sc;
	int start = cy;
	switch (s.tab) {
	case T_USER: page_user(ui); break;
	case T_GENERAL: page_general(ui); break;
	case T_APPS: page_apps(ui); break;
	case T_KEYS: page_keys(ui); break;
	case T_LOOK: page_look(ui); break;
	case T_SCREENS: page_screens(ui); break;
	case T_SYSTEM: page_system(ui); break;
	case T_CREDITS: page_credits(ui); break;
	}
	ui->clicked = clicked;
	s.content_h = cy - start + 12;
	ui_clip(ui, NULL);

	if (max > 0) {
		int bh = view_h * view_h / s.content_h;
		int by = TOP + (view_h - bh) * *sc / max;
		ui_rect(ui, R(ui->w - 10, by, 4, bh), 2, t->line);
	}

	/* toast */
	if (*s.msg && time(NULL) - s.msg_t < 5) {
		int w = ui_text_width(ui->font_small, s.msg) + 28;
		Rect r = R(CX + (CW - w) / 2, ui->h - 46, w, 32);
		ui_rect(ui, r, 16, t->card | 0xff);
		ui_rect(ui, r, 16, 0x00000080);
		ui_border(ui, r, 16, t->line);
		ui_text_in(ui, ui->font_small, r, s.msg, t->fg, 0);
	}
	if (s.keys_dirty && s.tab != T_KEYS) {
		save_keys();
		toast("Atajos guardados (usa Aplicar para recompilar dwl)%s", "");
	}
}

/* wake up when the toast has to disappear */
static int
idle(Ui *ui, void *data)
{
	(void)data;
	if (!*s.msg) return -1;
	long left = 5 - (long)(time(NULL) - s.msg_t);
	if (left <= 0) { s.msg[0] = 0; ui->dirty = true; return -1; }
	return (int)(left * 1000);
}

int
main(int argc, char **argv)
{
	if (ui_toggle_instance("vanta-settings"))
		return 0;
	Ui ui;
	if (ui_init(&ui, "vanta-settings", WIN_W, WIN_H) < 0)
		return 1;
	s.capture = -1;
	load_all();
	if (argc > 1) {
		for (int i = 0; i < T_COUNT; i++)
			if (!strncasecmp(argv[1], tab_name[i], strlen(argv[1]))) s.tab = i;
		if (isdigit((unsigned char)argv[1][0])) s.tab = atoi(argv[1]) % T_COUNT;
	}
	ui_run(&ui, frame, idle, NULL);
	if (s.keys_dirty) save_keys();
	ui_finish(&ui);
	return 0;
}
