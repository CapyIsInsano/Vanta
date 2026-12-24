/* vanta-settings: Vanta's settings window (Mod+,). Plain C on vanta-ui.
 * Everything lives in ~/.config/vanta/vanta.conf (+ keys.conf), which the
 * sh scripts read, so this program holds no state of its own. */
#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <dirent.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon.h>

#include "set.h"

static const char *tab_icon[] = { "\U000f0004", "\U000f0493", "\U000f003b", "\U000f030c", "\U000f03d8", "\U000f0379", "\U000f0431", "\U000f03d7", "\U000f02fc" };
static const char *tab_name[] = { "Usuario", "General", "Apps por defecto", "Atajos de teclado", "Apariencia e iconos", "Pantallas", "Complementos", "Dependencias", "Créditos" };

S s;
int cy;

/* next index when the wheel moves over a ‹ › chooser (always in range) */
int
wheel_step(int cur, int n, int dir)
{
	if (n <= 0) return 0;
	return ((cur + (dir > 0 ? 1 : -1)) % n + n) % n;
}

void
toast(const char *fmt, const char *arg)
{
	snprintf(s.msg, sizeof s.msg, fmt, arg ? arg : "");
	ui_utf8_copy(s.msg, sizeof s.msg, s.msg, false);
	s.msg_t = time(NULL);
}

FILE *
save_open(Save *sv, const char *path, mode_t mode)
{
	if (!realpath(path, sv->real)) {
		/* aún no existe, o es un enlace a algo que no existe */
		char to[PATH_MAX];
		ssize_t l = readlink(path, to, sizeof to - 1);
		if (l < 0) snprintf(sv->real, sizeof sv->real, "%s", path);
		else {
			to[l] = 0;
			const char *sl = strrchr(path, '/');
			snprintf(sv->real, sizeof sv->real, "%.*s%s", *to == '/' || !sl ? 0 : (int)(sl - path + 1), path, to);
		}
	}
	struct stat st;
	if (!mode) mode = stat(sv->real, &st) ? 0644 : st.st_mode & 07777;
	snprintf(sv->tmp, sizeof sv->tmp, "%s.tmp.%d", sv->real, (int)getpid());
	FILE *f = fopen(sv->tmp, "w");
	if (f && fchmod(fileno(f), mode)) { fclose(f); unlink(sv->tmp); f = NULL; }
	return f;
}

/* true solo si quedó escrito entero */
bool
save_close(Save *sv, FILE *f)
{
	bool ok = !fflush(f) && !ferror(f);
	ok = !fclose(f) && ok;
	if (ok && !rename(sv->tmp, sv->real)) return true;
	unlink(sv->tmp);
	return false;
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
void
in_terminal(const char *cmd)
{
	char in[1024], q[2048], c[3072];
	snprintf(in, sizeof in, "%s; printf \"\\n[Enter para cerrar] \"; read -r _", cmd);
	ui_shq(q, sizeof q, in);
	snprintf(c, sizeof c, "%s -e sh -c %s", conf_get("TERMINAL", "kitty"), q);
	ui_spawn(c);
}

/* recorta la foto en círculo una sola vez: alfa con antialiasing (4x4 muestras
 * por píxel en el borde), premultiplicado como lo espera pixman */
static void
round_mask(pixman_image_t *img)
{
	int w = pixman_image_get_width(img), h = pixman_image_get_height(img);
	int stride = pixman_image_get_stride(img) / 4;
	uint32_t *px = pixman_image_get_data(img);
	double cx = w / 2.0, cy2 = h / 2.0, r = (w < h ? w : h) / 2.0;
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			int in = 0;
			for (int sy = 0; sy < 4; sy++)
				for (int sx = 0; sx < 4; sx++) {
					double dx = x + (sx + 0.5) / 4 - cx, dy = y + (sy + 0.5) / 4 - cy2;
					in += dx * dx + dy * dy <= r * r;
				}
			if (in == 16) continue;
			uint32_t c = px[y * stride + x];
			uint32_t a = (c >> 24) * in / 16, rr = ((c >> 16) & 0xff) * in / 16,
				 g = ((c >> 8) & 0xff) * in / 16, b = (c & 0xff) * in / 16;
			px[y * stride + x] = a << 24 | rr << 16 | g << 8 | b;
		}
}

static void
face_dir(char *out, size_t cap)
{
	snprintf(out, cap, "%s", conf_path());
	char *sl = strrchr(out, '/');
	if (sl) snprintf(sl + 1, cap - (sl + 1 - out), "face");
}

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
			char q[] = "\n\n";	/* cierre: la comilla que abrió (" o '), o el fin de línea */
			if (*v == '"' || *v == '\'') q[0] = *v++;
			v[strcspn(v, q)] = 0;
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

	/* foto: la primera imagen de ~/.config/vanta/face/ (se crea sola), si no ~/.face */
	char face[600] = "", dir[512];
	face_dir(dir, sizeof dir);
	mkdir(dir, 0755);
	DIR *d = opendir(dir);
	struct dirent *e;
	char best[256] = "";
	while (d && (e = readdir(d))) {
		const char *x = strrchr(e->d_name, '.');
		if (e->d_name[0] == '.' || !x) continue;
		if (strcasecmp(x, ".png") && strcasecmp(x, ".jpg") && strcasecmp(x, ".jpeg")) continue;
		if (!*best || strcmp(e->d_name, best) < 0) snprintf(best, sizeof best, "%s", e->d_name);
	}
	if (d) closedir(d);
	if (*best) snprintf(face, sizeof face, "%s/%s", dir, best);
	else snprintf(face, sizeof face, "%s/.face", home ? home : "");
	if (strcmp(face, s.face_path)) {
		if (s.avatar) pixman_image_unref(s.avatar);
		s.avatar = NULL;
		snprintf(s.face_path, sizeof s.face_path, "%s", face);
	}
	if (!s.avatar && access(face, R_OK) == 0 && (s.avatar = ui_load_image(face, 96, 96)))
		round_mask(s.avatar);
}

/* nombre completo de la ciudad que encontró vanta-weather (línea 4 de "lugar") */
static void
load_place(void)
{
	const char *xc = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
	char p[600], l[160] = "";
	*s.city_found = 0;
	if (xc && *xc) snprintf(p, sizeof p, "%s/vanta/widgets/lugar", xc);
	else snprintf(p, sizeof p, "%s/.cache/vanta/widgets/lugar", home ? home : "");
	FILE *f = fopen(p, "r");
	if (!f) return;
	for (int i = 0; i < 4; i++) if (!fgets(l, sizeof l, f)) *l = 0;
	fclose(f);
	trim(l);
	snprintf(s.city_found, sizeof s.city_found, "%s", l);
}

/* lo guardado para un campo de texto, o su valor por defecto. Un campo solo se
 * escribe si lo que hay en él es distinto de esto */
const char *
saved(const char *key)
{
	static const char *const defs[][2] = {
		{ "TERMINAL", "kitty" }, { "BROWSER", "firefox" }, { "FILES", "pcmanfm" },
		{ "EDITOR_APP", "vanta-open terminal -e nvim" }, { "LAUNCHER_FONT", "sans:size=12" },
		{ "UI_FONT", "sans" }, { "BAR_FONT", "sans:size=11,Symbols Nerd Font:size=11" },
	};
	for (size_t i = 0; i < sizeof defs / sizeof *defs; i++)
		if (!strcmp(key, defs[i][0])) return conf_get(key, defs[i][1]);
	return conf_get(key, "");
}

static void
load_all(void)
{
	conf_load();
	load_user();
	snprintf(s.terminal, sizeof s.terminal, "%s", saved("TERMINAL"));
	snprintf(s.browser, sizeof s.browser, "%s", saved("BROWSER"));
	snprintf(s.files, sizeof s.files, "%s", saved("FILES"));
	snprintf(s.editor, sizeof s.editor, "%s", saved("EDITOR_APP"));
	snprintf(s.launcher_font, sizeof s.launcher_font, "%s", saved("LAUNCHER_FONT"));
	snprintf(s.ui_font, sizeof s.ui_font, "%s", saved("UI_FONT"));
	snprintf(s.bt_mac, sizeof s.bt_mac, "%s", saved("BT_HEADSET"));
	snprintf(s.city, sizeof s.city, "%s", saved("WEATHER_CITY"));
	load_place();
	load_keys();
	load_outputs();
	load_profile();
	load_icon_themes();
	load_themes();
	load_cursors();
	const char *bins[] = { "nmcli", "bluetoothctl", "wlsunset", "mako", "swayidle", "swaylock", "wl-paste", "git", "wlr-randr", "grim", "slurp", "vanta-tray" };
	for (int i = 0; i < 12; i++) s.has[i] = have(bins[i]);
}

void
section(Ui *ui, const char *title)
{
	cy += 8;
	ui_text(ui, ui->font_small, CX, cy, title, ui->th.accent, 0);
	cy += 24;
}

/* label on the left, returns the rect for the control on the right */
Rect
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

bool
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

void
conf_input(Ui *ui, const char *label, const char *desc, const char *key, char *buf, size_t cap)
{
	Rect c = row(ui, label, desc);
	if (ui_input(ui, c, buf, cap, "") && ui->focus == 0 && strcmp(buf, saved(key))) {
		conf_set(key, buf);
		toast("Guardado: %s", label);
	}
}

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
		ui_image(ui, s.avatar, av);	/* ya viene recortada en círculo */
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
	ui_text_in(ui, ui->font_small, R(CX, cy, CW - 180, 34),
		   "Foto de perfil: pon una imagen (png o jpg) en ~/.config/vanta/face", ui->th.dim, -1);
	if (ui_button(ui, R(CX + CW - 170, cy, 170, 34), "Abrir carpeta", false)) {
		char dir[512], q[2100], cmd[2200];
		face_dir(dir, sizeof dir);
		ui_shq(q, sizeof q, dir);
		snprintf(cmd, sizeof cmd, "vanta-open files %s", q);
		ui_spawn(cmd);
	}
	cy += 44;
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
		static const char *pv[] = { "top", "bottom", "left", "right" }, *pn[] = { "Arriba", "Abajo", "Izquierda", "Derecha" };
		int p = ui_bar_edge(), was = p;
		Rect c = row(ui, "Posición de la barra", "Se mueve al instante");
		if (ui_choice(ui, c, pn, 4, &p) && p != was) {
			char cmd[200];
			conf_set("BAR_POSITION", pv[p]);
			snprintf(cmd, sizeof cmd, "dwlb -set-pos all %s; vanta-status -r; vanta-theme apply >/dev/null 2>&1; exec vanta-widgets", pv[p]);
			ui_spawn(cmd);
		}
	}
	{
		static const char *tv[] = { "app", "title" }, *tn[] = { "App", "Título completo" };
		conf_choice(ui, "Ventana enfocada", "Icono + nombre, o el título entero (al volver a entrar)", "BAR_TITLE", tv, tn, 2);
	}
	conf_toggle(ui, "Ocultar tags vacíos", "Al volver a entrar a la sesión", "BAR_HIDE_VACANT", 1);
	conf_stepper(ui, "Separación del borde", "Píxeles (al volver a entrar)", "BAR_MARGIN_TOP", 8, 0, 60, 2);
	conf_stepper(ui, "Separación de las puntas", "Píxeles (al volver a entrar)", "BAR_MARGIN_SIDE", 10, 0, 200, 2);
	conf_stepper(ui, "Redondeo", "Radio de las esquinas", "BAR_RADIUS", 12, 0, 30, 1);
	conf_stepper(ui, "Líneas del centro", "Largo en píxeles, 0 = sin líneas", "BAR_CENTER_LINES", 140, 0, 400, 20);
	section(ui, "ESTADO");
	conf_stepper(ui, "Refresco", "Segundos entre actualizaciones", "STATUS_INTERVAL", 5, 1, 60, 1);
	conf_toggle(ui, "Nombre de la red wifi", "Cuesta un nmcli cada 30 s", "WIFI_SSID", 0);
	section(ui, "VENTANAS Y TECLADO");
	if (conf_choice(ui, "Tecla MOD", "Alt o Super (Windows). Se aplica con Atajos > Aplicar", "MODKEY", mv, mn, 2))
		toast("Ve a Atajos de teclado y pulsa Aplicar para recompilar dwl con la nueva tecla%s", "");
	conf_stepper(ui, "Borde de ventanas", "Píxeles (Atajos > Aplicar)", "BORDER_PX", 2, 0, 10, 1);
	conf_stepper(ui, "Separación entre ventanas", "Gaps en píxeles (Atajos > Aplicar)", "GAP_INNER", 8, 0, 60, 2);
	conf_stepper(ui, "Separación con el borde", "Píxeles (Atajos > Aplicar)", "GAP_OUTER", 10, 0, 80, 2);
	conf_toggle(ui, "Separación con una sola ventana", "Al aplicar en Atajos", "GAPS_SINGLE", 1);
}

/* apps conocidas por categoría; solo se muestran las instaladas (se busca en PATH una vez) */
typedef struct { const char *label, *bin, *cmd; bool term; } AppPick;
static const AppPick pick_term[] = {
	{ "foot", "foot", "foot", false }, { "kitty", "kitty", "kitty", false }, { "Alacritty", "alacritty", "alacritty", false },
	{ "WezTerm", "wezterm", "wezterm", false }, { "Ghostty", "ghostty", "ghostty", false }, { "st", "st", "st", false },
	{ "xfce4-terminal", "xfce4-terminal", "xfce4-terminal", false }, { "Konsole", "konsole", "konsole", false }, { NULL, NULL, NULL, false } };
static const AppPick pick_browser[] = {
	{ "Firefox", "firefox", "firefox", false }, { "Zen", "zen-browser", "zen-browser", false }, { "Zen", "zen", "zen", false },
	{ "LibreWolf", "librewolf", "librewolf", false }, { "Chromium", "chromium", "chromium", false },
	{ "Chromium", "chromium-browser", "chromium-browser", false }, { "Brave", "brave", "brave", false },
	{ "Brave", "brave-browser", "brave-browser", false }, { "Chrome", "google-chrome-stable", "google-chrome-stable", false },
	{ "qutebrowser", "qutebrowser", "qutebrowser", false }, { "Falkon", "falkon", "falkon", false }, { NULL, NULL, NULL, false } };
static const AppPick pick_files[] = {
	{ "PCManFM", "pcmanfm", "pcmanfm", false }, { "PCManFM-Qt", "pcmanfm-qt", "pcmanfm-qt", false }, { "Thunar", "thunar", "thunar", false },
	{ "Nautilus", "nautilus", "nautilus", false }, { "Nemo", "nemo", "nemo", false }, { "Dolphin", "dolphin", "dolphin", false },
	{ "Caja", "caja", "caja", false }, { "yazi", "yazi", "yazi", true }, { "lf", "lf", "lf", true },
	{ "ranger", "ranger", "ranger", true }, { NULL, NULL, NULL, false } };
static const AppPick pick_editor[] = {
	{ "Neovim", "nvim", "nvim", true }, { "Vim", "vim", "vim", true }, { "Helix", "hx", "hx", true },
	{ "micro", "micro", "micro", true }, { "Mousepad", "mousepad", "mousepad", false }, { "Gedit", "gedit", "gedit", false },
	{ "Kate", "kate", "kate", false }, { "VS Code", "code", "code", false }, { "VSCodium", "codium", "codium", false },
	{ "Zed", "zeditor", "zeditor", false }, { NULL, NULL, NULL, false } };

bool
in_path(const char *bin)
{
	const char *path = getenv("PATH");
	if (!path) path = "/usr/local/bin:/usr/bin:/bin";
	char dir[512];
	while (*path) {
		size_t n = strcspn(path, ":");
		snprintf(dir, sizeof dir, "%.*s/%s", (int)n, path, bin);
		if (n && !access(dir, X_OK)) return true;
		path += n + (path[n] == ':');
	}
	return false;
}

/* fila de botones con las apps instaladas de esa categoría; clic = usarla */
static void
app_picks(Ui *ui, const AppPick *list, bool *have, const char *key, char *buf, size_t cap)
{
	int x = CX + 4, shown = 0;
	const char *last = NULL;
	for (int i = 0; list[i].label; i++) {
		if (!have[i] || (last && !strcmp(last, list[i].label))) continue;	/* Zen/zen-browser: uno */
		last = list[i].label;
		char cmd[256];
		/* las de terminal van por vanta-open: siguen a la terminal aunque la cambies */
		if (list[i].term) snprintf(cmd, sizeof cmd, "vanta-open terminal -e %s", list[i].cmd);
		else snprintf(cmd, sizeof cmd, "%s", list[i].cmd);
		int w = ui_text_width(ui->font_small, list[i].label) + 26;
		if (x + w > CX + CW) break;
		bool cur = !strcmp(buf, cmd);
		if (ui_button(ui, R(x, cy, w, 28), list[i].label, cur) && !cur) {
			snprintf(buf, cap, "%s", cmd);
			conf_set(key, buf);
			toast("Guardado: %s", list[i].label);
		}
		x += w + 8;
		shown++;
	}
	if (shown) cy += 40;
}

static void
page_apps(Ui *ui)
{
	static bool scanned, h_term[16], h_browser[16], h_files[16], h_editor[16];
	if (!scanned) {
		scanned = true;
		for (int i = 0; pick_term[i].label; i++) h_term[i] = in_path(pick_term[i].bin);
		for (int i = 0; pick_browser[i].label; i++) h_browser[i] = in_path(pick_browser[i].bin);
		for (int i = 0; pick_files[i].label; i++) h_files[i] = in_path(pick_files[i].bin);
		for (int i = 0; pick_editor[i].label; i++) h_editor[i] = in_path(pick_editor[i].bin);
	}
	section(ui, "APLICACIONES");
	ui_text(ui, ui->font_small, CX, cy, "Escribe el comando o elige una de las que tienes instaladas.", ui->th.dim, 0);
	cy += 24;
	conf_input(ui, "Terminal", "Mod+Shift+Enter y vanta-open terminal", "TERMINAL", s.terminal, sizeof s.terminal);
	app_picks(ui, pick_term, h_term, "TERMINAL", s.terminal, sizeof s.terminal);
	conf_input(ui, "Navegador", "vanta-open browser", "BROWSER", s.browser, sizeof s.browser);
	app_picks(ui, pick_browser, h_browser, "BROWSER", s.browser, sizeof s.browser);
	conf_input(ui, "Archivos", "Gestor de archivos (vanta-open files)", "FILES", s.files, sizeof s.files);
	app_picks(ui, pick_files, h_files, "FILES", s.files, sizeof s.files);
	conf_input(ui, "Editor", "vanta-open editor", "EDITOR_APP", s.editor, sizeof s.editor);
	app_picks(ui, pick_editor, h_editor, "EDITOR_APP", s.editor, sizeof s.editor);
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

static volatile sig_atomic_t got_term;
void on_term(int sig) { (void)sig; got_term = 1; }

/* wifi / bluetooth encendidos: se pregunta una vez cada 5 s como mucho, no en
 * cada redibujo (son procesos: nmcli y bluetoothctl), y sin esperarlos: la
 * respuesta llega en idle() */
typedef struct { const char *cmd; time_t at; bool ok, known, running, stale; UiJob job; } Probe;
static Probe probes[4];

static Probe *
cmd_ok(const char *cmd)
{
	int i = 0;
	while (i < 3 && probes[i].cmd && probes[i].cmd != cmd) i++;
	Probe *p = &probes[i];
	if (!p->running && (p->cmd != cmd || time(NULL) - p->at >= 5)) {
		p->cmd = cmd;
		p->at = time(NULL);
		p->stale = false;
		p->running = ui_job_start(&p->job, cmd, NULL);
	}
	return p;
}

/* true mientras quede alguna pregunta en el aire */
static bool
probes_poll(Ui *ui)
{
	bool busy = false;
	for (int i = 0; i < 4; i++) {
		Probe *p = &probes[i];
		if (!p->running) continue;
		if (!ui_job_done(&p->job)) { busy = true; continue; }
		p->running = false;
		if (p->stale) continue;	/* lo cambiaste mientras tanto */
		p->ok = p->job.rc == 0;
		p->known = true;
		ui->dirty = true;
	}
	return busy;
}

static void
sys_row(Ui *ui, const char *label, const char *desc, bool available, const char *probe,
	const char *on, const char *off, const char *conf_key, int def)
{
	Rect c = row(ui, label, available ? desc : "No instalado");
	if (!available) return;
	Probe *live = conf_key ? NULL : cmd_ok(probe);
	if (live && !live->known) return;	/* aún no contesta */
	bool v = live ? live->ok : conf_get_int(conf_key, def) != 0;
	if (ui_toggle(ui, c, &v)) {
		if (live) { live->ok = v; live->at = time(NULL); live->stale = live->running; }
		if (conf_key) conf_set(conf_key, v ? "1" : "0");	/* antes: lo que arranca lee la config */
		ui_spawn(v ? on : off);
	}
}

/* guarda la ciudad y la busca: usa la red, así que en segundo plano (idle
 * recoge la respuesta). Los widgets se reinician desde la misma orden, aunque
 * cierres Ajustes antes */
static void
apply_city(void)
{
	char q[4 * FIELD], cmd[4 * FIELD + 128];
	if (s.city_busy) return;
	trim(s.city);
	ui_shq(q, sizeof q, s.city);
	snprintf(cmd, sizeof cmd, "vanta-weather set %s 2>&1; r=$?; vanta-widgets </dev/null >/dev/null 2>&1 & exit $r", q);
	snprintf(s.city_q, sizeof s.city_q, "%s", s.city);
	s.city_busy = ui_job_start(&s.city_job, cmd, NULL);
	if (!s.city_busy) toast("No se pudo%s", "");
}

static void
city_done(void)
{
	conf_load();
	load_place();
	trim(s.city_job.out);
	int rc = s.city_job.rc;
	toast(rc ? "%s" : *s.city_q ? "Clima de %s" : "Clima apagado%s", rc ? s.city_job.out : s.city_q);
}

static void
page_widgets(Ui *ui)
{
	/* module: el que además lo apaga todo en Vanta Modules */
	static const struct { const char *key, *name, *module; } w[] = {
		{ "WIDGET_CLOCK", "Reloj", "MODULE_CLOCK" }, { "WIDGET_SYSTEM", "Sistema", NULL }, { "WIDGET_WEATHER", "Clima", NULL },
		{ "WIDGET_CALENDAR", "Calendario", "MODULE_CALENDAR" }, { "WIDGET_MUSIC", "Música", NULL }, { "WIDGET_NOTES", "Notas", NULL },
		{ "WIDGET_BATTERY", "Batería", "MODULE_BATTERY" } };
	const int nw = sizeof w / sizeof *w;
	section(ui, "VANTA MODULES");
	{
		Rect c = row(ui, "Vanta Modules", "Prender o apagar por completo reloj, red, batería, sonido…");
		if (ui_button(ui, R(c.x + c.w - 120, c.y + 2, 120, 32), "Abrir", true)) ui_spawn("vanta-modules");
	}
	section(ui, "WIDGETS");
	if (conf_toggle(ui, "Widgets en el escritorio", "Siempre visibles, debajo de las ventanas", "WIDGETS", 1))
		ui_spawn("exec vanta-widgets");
	if (conf_get_int("WIDGETS", 1)) {
		int gap = 6, bw = (CW - (nw - 1) * gap) / nw;
		for (int i = 0; i < nw; i++) {
			bool on = conf_get_int(w[i].key, 1) != 0 && (!w[i].module || conf_get_int(w[i].module, 1));
			if (ui_button(ui, R(CX + i * (bw + gap), cy + 10, bw, 34), w[i].name, on)) {
				conf_set(w[i].key, on ? "0" : "1");
				if (!on && w[i].module && !conf_get_int(w[i].module, 1)) {
					conf_set(w[i].module, "1");
					ui_spawn("vanta-status -r");
				}
				ui_spawn("exec vanta-widgets");
			}
		}
		cy += 54;
		ui_rect(ui, R(CX, cy - 1, CW, 1), 0, 0xffffff0d);

		/* se guarda al soltar, no en cada pixel */
		static int v = -1;
		static bool mine;
		Rect c = row(ui, "Transparencia del fondo", "De todos a la vez; en Editar widgets va uno por uno");
		if (v < 0 || !mine) v = MAX(0, MIN(100, conf_get_int("WIDGETS_TRANSPARENCY", 15)));
		if (ui_slider(ui, R(c.x + 60, c.y, c.w - 130, 36), &v, 0, 100)) mine = true;
		v = (v + 2) / 5 * 5;
		char b[16];
		snprintf(b, sizeof b, "%d%%", v);
		ui_text_in(ui, ui->font, R(c.x + c.w - 54, c.y, 50, 36), b, ui->th.fg, 1);
		if (mine && !ui->mdown) {
			mine = false;
			snprintf(b, sizeof b, "%d", v);
			conf_set("WIDGETS_TRANSPARENCY", b);
			for (int i = 0; i < nw; i++) {
				char k[64];
				snprintf(k, sizeof k, "%s_TRANSPARENCY", w[i].key);
				if (*conf_get(k, "")) conf_set(k, "");
			}
			ui_spawn("exec vanta-widgets");
		}
	}
	{
		Rect c = row(ui, "Acomodar widgets", "Cierra Ajustes y abre un escritorio limpio");
		if (ui_button(ui, R(c.x + c.w - 150, c.y + 2, 150, 32), "Editar widgets", true)) {
			ui_spawn("exec vanta-widgets edit");
			ui_quit(ui);
		}
	}
	{
		Rect c = row(ui, "Ubicación", *s.city_found ? s.city_found : "Tu ciudad, para el clima (Ciudad, País)");
		bool enter = ui_input(ui, R(c.x, c.y, c.w - 100, 36), s.city, sizeof s.city, "Ciudad, País") && !ui->focus
			     && (ui->key == XKB_KEY_Return || ui->key == XKB_KEY_KP_Enter);
		if (enter) ui->key = 0;
		/* Intro sin cambios no busca ni guarda; el botón sí, para reintentar */
		if (ui_button(ui, R(c.x + c.w - 90, c.y + 2, 90, 32), s.city_busy ? "Buscando…" : "Buscar", false)
		    || (enter && strcmp(s.city, saved("WEATHER_CITY")))) {
			ui->key = 0;
			apply_city();
		}
	}
	if (conf_toggle(ui, "Aviso de lluvia", "Junto a la hora, si va a llover pronto", "RAIN_ALERT", 0))
		ui_spawn("vanta-status -r");
	conf_toggle(ui, "Fechas incluidas", "Festivos y fechas en el calendario", "CALENDAR_EVENTS", 1);
}

/* swayidle relee la config al reiniciarse. La orden espera medio segundo: los
 * clics seguidos se juntan en uno (ui_spawn_last), y vanta-idle va con & porque
 * no termina y dejaría ocupado el turno */
static void
idle_stepper(Ui *ui, const char *label, const char *key, int def, const char *enabled)
{
	if (conf_stepper(ui, label, NULL, key, def, 1, 120, 1) && conf_get_int(enabled, 0))
		ui_spawn_last(3, "sleep 0.5; vanta-idle </dev/null >/dev/null 2>&1 &");
}

static void
page_system(Ui *ui)
{
	page_widgets(ui);
	section(ui, "CONEXIONES");
	sys_row(ui, "Wi-Fi", "nmcli radio wifi", s.has[H_NMCLI],
		"timeout 3 nmcli radio wifi | grep -q enabled", "nmcli radio wifi on", "nmcli radio wifi off", NULL, 0);
	{
		Rect c = row(ui, "Redes", "Elegir red en nmtui");
		if (ui_button(ui, R(c.x + c.w - 120, c.y + 2, 120, 32), "Abrir", false)) in_terminal("nmtui");
	}
	sys_row(ui, "Bluetooth", "bluetoothctl power", s.has[H_BT],
		"timeout 3 bluetoothctl show | grep -q 'Powered: yes'", "bluetoothctl power on", "bluetoothctl power off", NULL, 0);
	if (s.has[H_BT]) {
		Rect c = row(ui, "Audífonos", "MAC para conectar con un clic");
		if (ui_input(ui, R(c.x, c.y, c.w - 130, 36), s.bt_mac, sizeof s.bt_mac, "AA:BB:CC:DD:EE:FF") && !ui->focus
		    && strcmp(s.bt_mac, saved("BT_HEADSET")))
			conf_set("BT_HEADSET", s.bt_mac);
		if (ui_button(ui, R(c.x + c.w - 120, c.y + 2, 120, 32), "Conectar", false) && *s.bt_mac) {
			char q[4 * FIELD + 8], cmd[sizeof q + 32];
			ui_shq(q, sizeof q, s.bt_mac);
			snprintf(cmd, sizeof cmd, "bluetoothctl connect %s", q);
			ui_spawn(cmd);
			toast("Conectando %s…", s.bt_mac);
		}
	}
	section(ui, "ESCRITORIO");
	sys_row(ui, "Bandeja del sistema", "Programas en segundo plano, en la barra (Steam, Discord…)", s.has[H_TRAY],
		NULL, "vanta-tray start </dev/null >/dev/null 2>&1", "vanta-tray quit", "TRAY", 1);
	sys_row(ui, "Historial del portapapeles", "vanta-clip (sh, solo texto)", s.has[H_WLPASTE],
		NULL, "vanta-clip daemon", "pkill -f 'wl-paste --type text --watch vanta-clip'", "CLIP_HISTORY", 1);
	sys_row(ui, "Luz nocturna", *s.city_found ? "Según el sol de tu ciudad" : "De 20:00 a 7:00; con tu ciudad en Ubicación, según el sol", s.has[H_SUNSET],
		NULL, "vanta-night on", "vanta-night off", "NIGHT_LIGHT", 0);
	sys_row(ui, "Notificaciones", "mako, con los colores del tema", s.has[H_MAKO], NULL,
		"vanta-notify daemon", "pkill -x mako", "NOTIFICATIONS", 1);
	if (s.has[H_MAKO] && conf_get_int("NOTIFICATIONS", 1))
		sys_row(ui, "No molestar", "Silencia todo (también en la campana de la barra)", true, NULL,
			"vanta-notify mute on", "vanta-notify mute off", "NOTIFY_MUTE", 0);
	sys_row(ui, "Capturas de pantalla", "Impr: elegir área y Espacio · Shift+Impr: todo (grim)",
		s.has[H_GRIM], NULL, "true", "true", "SCREENSHOTS", 0);
	sys_row(ui, "Bloqueo automático", "swayidle + swaylock", s.has[H_IDLE] && s.has[H_LOCK],
		NULL, "vanta-idle", "vanta-idle", "AUTO_LOCK", 0);
	idle_stepper(ui, "Minutos para bloquear", "LOCK_MINUTES", 10, "AUTO_LOCK");
	sys_row(ui, "Apagar la pantalla", "swayidle · tras un rato sin tocar nada", s.has[H_IDLE],
		NULL, "vanta-idle", "vanta-idle", "SCREEN_OFF", 0);
	idle_stepper(ui, "Minutos para apagarla", "SCREEN_OFF_MINUTES", 5, "SCREEN_OFF");
	{
		Rect c = row(ui, "Bloquear ahora", "Mod+Ctrl+L · swaylock con los colores del tema");
		if (ui_button(ui, R(c.x + c.w - 120, c.y + 2, 120, 32), "Bloquear", false)) ui_spawn("vanta-lock");
	}
	conf_toggle(ui, "Aviso de volumen y brillo", "Barrita al usar las teclas (vanta-osd, solo vive 1.5 s)", "OSD", 1);
	{
		static const char *vv[] = { "still", "play" }, *vn[] = { "Imagen fija", "Video" };
		conf_choice(ui, "Fondo de video con batería", "Imagen fija ahorra batería", "VIDEO_ON_BATTERY", vv, vn, 2);
	}
	{
		if (!*conf_get("BAT_LOW", "")) conf_set("BAT_LOW", "15");	/* conf de antes de la 0.5 */
		static const char *bv[] = { "0", "10", "15", "20", "30" }, *bn[] = { "No", "10%", "15%", "20%", "30%" };
		conf_choice(ui, "Aviso de batería baja", "Notificación al bajar de ese nivel y otra crítica al 5% (esa sale aunque estés en no molestar)", "BAT_LOW", bv, bn, 5);
	}
	conf_toggle(ui, "Perfiles de energía", "Botones en el menú de batería", "POWER_PROFILES", 1);
	ui_text(ui, ui->font_small, CX, cy + 6, "Lo que actives aquí arranca solo con la sesión (vanta-autostart).", ui->th.dim, 0);
	cy += 30;
}

/* barra de la página: 4 px a la vista, 16 px pegados al borde para agarrarla */
#define BAR_ZONE R(ui->w - 16, TOP, 16, ui->h - TOP - 16)
static struct { bool held; int tab, y, sc; } bar;	/* y, sc: de dónde se agarró */

static int
bar_height(int view_h)
{
	return MIN(view_h, MAX(28, view_h * view_h / s.content_h));
}

/* antes de dibujar la página; true = el botón es de la barra y de nadie más */
static bool
bar_drag(Ui *ui)
{
	int view_h = ui->h - TOP - 16;
	int max = s.content_h > view_h ? s.content_h - view_h : 0;
	bool was = bar.held;
	if (ui->pressed) bar.held = false;
	if (ui->pressed && max > 0 && ui_hover(ui, BAR_ZONE)) {
		int bh = bar_height(view_h), sc = MAX(0, MIN(s.scroll[s.tab], max));
		int by = TOP + (view_h - bh) * sc / max;
		if (ui->my < by || ui->my >= by + bh)	/* en el carril: la barra va al puntero */
			sc = (ui->my - TOP - bh / 2) * max / MAX(1, view_h - bh);
		bar.held = true;
		bar.tab = s.tab;
		bar.y = ui->my;
		bar.sc = sc;
	}
	bool mine = was || bar.held;
	if (bar.tab != s.tab || !max) bar.tab = -1;	/* ya no mueve nada, pero sigue hasta soltar */
	if (bar.held && bar.tab >= 0 && (ui->mx != -1 || ui->my != -1)) {	/* -1,-1: el puntero se fue */
		int sc = bar.sc + (ui->my - bar.y) * max / MAX(1, view_h - bar_height(view_h));
		s.scroll[s.tab] = MAX(0, MIN(sc, max));
	}
	if (!ui->mdown) bar.held = false;
	return mine;
}

static void
frame(Ui *ui, void *data)
{
	(void)data;
	const Theme *t = &ui->th;

	if (s.scr_until) { bar.held = false; confirm_outputs(ui); return; }
	if (ui->key == XKB_KEY_Escape && ui->focus == 0 && s.capture < 0) { ui_quit(ui); return; }
	if (ui->focus == 0 && s.capture < 0 && (ui->mods & UI_MOD_CTRL)) {
		if (ui->key == XKB_KEY_Page_Down || ui->key == XKB_KEY_Tab) s.tab = (s.tab + 1) % T_COUNT;
		if (ui->key == XKB_KEY_Page_Up || ui->key == XKB_KEY_ISO_Left_Tab) s.tab = (s.tab + T_COUNT - 1) % T_COUNT;
	}

	/* mientras se arrastra la barra (y al soltarla) nada más ve el botón */
	bool mdown = ui->mdown;
	if (bar_drag(ui)) ui->clicked = ui->pressed = ui->mdown = false;

	/* sidebar */
	ui_rect(ui, R(0, 0, SIDE_W, ui->h), 16, t->panel);
	ui_text(ui, ui->font_big, 26, 26, "Ajustes", t->fg, 0);
	ui_text(ui, ui->font_small, 26, 56, "Vanta " VERSION, t->dim, 0);
	for (int i = 0; i < T_COUNT; i++) {
		Rect r = R(12, 92 + i * 44, SIDE_W - 24, 38);
		bool h = ui_hover(ui, r);
		if (h && ui->clicked) { s.tab = i; ui->dirty = true; ui->focus = 0; s.capture = -1; if (i == T_USER) load_user(); }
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
	ui_move_handle(ui, R(0, 0, ui->w - 60, TOP - 12));	/* de arriba se agarra la ventana */

	/* content */
	int view_h = ui->h - TOP - 16;
	Rect view = R(SIDE_W, TOP, ui->w - SIDE_W, view_h);
	int *sc = &s.scroll[s.tab];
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
	case T_DEPS: page_deps(ui); break;
	case T_CREDITS: page_credits(ui); break;
	}
	ui->clicked = clicked;
	ui->mdown = mdown;	/* lo mantiene pt_button: se devuelve */
	s.content_h = cy - start + 12;
	ui_clip(ui, NULL);

	/* page scroll goes last: a widget under the pointer that uses the wheel
	 * (icon/cursor theme, resolution) already took it; anywhere else scrolls.
	 * Smooth: follows the real distance (touchpad), ~48 px per wheel notch. */
	if ((ui->scroll || ui->scroll_px) && ui_hover(ui, view)) {
		max = s.content_h > view_h ? s.content_h - view_h : 0;
		int old = *sc;
		*sc += (int)(ui->scroll_px * 3.2);
		if (*sc > max) *sc = max;
		if (*sc < 0) *sc = 0;
		if (*sc != old) ui->dirty = true;	/* redraw with the new offset */
		ui->scroll = 0;
		ui->scroll_px = 0;
	}
	if (ui->key && !ui->focus && s.capture < 0) {
		int step = 0;
		if (ui->key == XKB_KEY_Page_Down) step = view_h - 60;
		else if (ui->key == XKB_KEY_Page_Up) step = -(view_h - 60);
		else if (ui->key == XKB_KEY_Home) step = -*sc;
		else if (ui->key == XKB_KEY_End) step = max;
		if (step) {
			max = s.content_h > view_h ? s.content_h - view_h : 0;
			*sc += step;
			if (*sc > max) *sc = max;
			if (*sc < 0) *sc = 0;
			ui->dirty = true;
		}
	}

	if (max > 0) {
		int bh = bar_height(view_h);
		int by = TOP + (view_h - bh) * *sc / max;
		ui_rect(ui, R(ui->w - 10, by, 4, bh), 2, bar.held || ui_hover(ui, BAR_ZONE) ? t->accent : t->line);
	}

	/* toast */
	if (*s.msg && time(NULL) - s.msg_t < 5) {
		int w = ui_text_width(ui->font_small, s.msg) + 28;
		Rect r = R(CX + (CW - w) / 2, ui->h - 46, w, 32);
		/* inverted colors: readable on dark and light themes */
		ui_rect(ui, r, 16, t->fg | 0xff);
		ui_text_in(ui, ui->font_small, r, s.msg, t->bg | 0xff, 0);
	}
	/* al salir de la pestaña se guardan; si falla, no se reintenta en cada dibujo */
	if (s.tab == T_KEYS) s.keys_failed = false;
	else if (s.keys_dirty && !s.keys_failed) {
		s.keys_failed = !save_keys();
		toast(s.keys_failed ? "No pude guardar los atajos%s" : "Atajos guardados (usa Aplicar para recompilar dwl)%s", "");
		ui->dirty = true;
	}
}

/* wake up when the toast has to disappear */
static int
idle(Ui *ui, void *data)
{
	(void)data;
	if (got_term) { ui_quit(ui); return 0; }
	if (s.scr_until) { ui->dirty = true; if (mono() >= s.scr_until) undo_outputs(); return 500; }
	bool busy = probes_poll(ui);
	if (s.updating) {
		if (!ui_job_done(&s.update_job)) busy = true;
		else {
			s.updating = false;
			trim(s.update_job.out);
			ui_utf8_copy(s.update_info, sizeof s.update_info,
				     *s.update_job.out ? s.update_job.out : "Sin respuesta", false);
			ui->dirty = true;
		}
	}
	if (s.city_busy) {
		if (!ui_job_done(&s.city_job)) busy = true;
		else { s.city_busy = false; city_done(); ui->dirty = true; }
	}
	if (s.deps_busy) {
		if (!ui_job_done(&s.deps_job)) busy = true;
		else { s.deps_busy = false; deps_done(); ui->dirty = true; }
	}
	int wait = -1;
	if (*s.msg) {
		long left = 5 - (long)(time(NULL) - s.msg_t);
		if (left <= 0) { s.msg[0] = 0; ui->dirty = true; }
		else wait = (int)(left * 1000);
	}
	return busy && (wait < 0 || wait > 60) ? 60 : wait;
}

int
main(int argc, char **argv)
{
	if (ui_toggle_instance("vanta-settings"))
		return 0;
	/* viene de otra ventana de Ajustes que se quedó sin monitor a media pregunta */
	const char *keep = getenv("VANTA_SCR_KEEP"), *back = getenv("VANTA_SCR_BACK"), *until = getenv("VANTA_SCR_UNTIL");
	if (keep && back && until) {
		signal(SIGTERM, on_term);
		snprintf(s.scr_keep, sizeof s.scr_keep, "%s", keep);
		snprintf(s.scr_back, sizeof s.scr_back, "%s", back);
		s.scr_until = atol(until);
		unsetenv("VANTA_SCR_KEEP"); unsetenv("VANTA_SCR_BACK"); unsetenv("VANTA_SCR_UNTIL");
	}
	Ui ui;
	UiAnchor at = { .x = -1, .movable = true };
	if (ui_init_at(&ui, "vanta-settings", WIN_W, WIN_H, &at) < 0) {
		if (s.scr_until && system(s.scr_back)) {}
		return 1;
	}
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
	if (s.scr_until && (ui.closed || s.scr_move) && !got_term) {
		/* Ajustes se quedó sin monitor: se pregunta en otro */
		char exe[600], b[24];
		ssize_t l = readlink("/proc/self/exe", exe, sizeof exe - 1);
		snprintf(b, sizeof b, "%ld", s.scr_until);
		setenv("VANTA_SCR_KEEP", s.scr_keep, 1);
		setenv("VANTA_SCR_BACK", s.scr_back, 1);
		setenv("VANTA_SCR_UNTIL", b, 1);
		if (l > 0) { exe[l] = 0; execl(exe, "vanta-settings", "Pantallas", (char *)NULL); }
	}
	if (s.scr_until && system(s.scr_back)) {}	/* se cerró sin contestar */
	return 0;
}
