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

#include "ui.h"

#define FIELD 1024	/* campos de texto: lo mismo que ConfEntry.val en ui.c, para no recortar */
#define WIN_W 980
#define WIN_H 660
#define SIDE_W 228
#define CX (SIDE_W + 36)
#define CW (WIN_W - CX - 36)
#define TOP 92
#define ROW 56
#define VERSION "0.8.1"
#define VERSION_NAME "Ramas"

enum { T_USER, T_GENERAL, T_APPS, T_KEYS, T_LOOK, T_SCREENS, T_SYSTEM, T_DEPS, T_CREDITS, T_COUNT };
static const char *tab_icon[] = { "\U000f0004", "\U000f0493", "\U000f003b", "\U000f030c", "\U000f03d8", "\U000f0379", "\U000f0431", "\U000f03d7", "\U000f02fc" };
static const char *tab_name[] = { "Usuario", "General", "Apps por defecto", "Atajos de teclado", "Apariencia e iconos", "Pantallas", "Complementos", "Dependencias", "Créditos" };

/* ---- keybinds ---------------------------------------------------- */
#define MAX_KEYS 128
typedef struct { char combo[64]; char action[2048]; } Key;	/* los spawn pueden ser largos */

/* ---- outputs (wlr-randr) ----------------------------------------- */
#define MAX_OUT 4
#define MAX_MODES 48
#define OUTPUT_CHARS "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-"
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
	char face_path[600];

	/* apps */
	char terminal[FIELD], browser[FIELD], files[FIELD], editor[FIELD], launcher_font[FIELD], ui_font[FIELD];

	/* keys */
	Key keys[MAX_KEYS];
	int nkeys;
	char keys_mark[64];	/* "# vanta-extras vN": sin ella vanta-dwl repone los atajos que borraste */
	int capture;		/* index of key row capturing a combo, -1 none */
	char *keys_raw;		/* líneas que no caben arriba: se guardan tal cual */
	bool keys_dirty, keys_failed;

	/* screens */
	Output out[MAX_OUT];
	int nout;
	bool has_profile;	/* estos monitores ya tienen perfil (vanta-monitors) */
	/* aplicado y sin confirmar: cómo guardarlo, cómo deshacerlo y hasta cuándo (0 = nada) */
	char scr_keep[2048], scr_back[2048];
	long scr_until;
	bool scr_move;		/* se apagó el monitor de esta ventana: hay que preguntar en otro */

	/* look */
	char icon_themes[24][64];
	int nicons, icon_sel;
	struct { char name[24]; uint32_t c[6]; } themes[12];	/* bg fg dim accent accent_fg warn */
	int nthemes;
	char cust[6][12];
	char cursors[32][64], cursor_dir[32][160];
	int ncursors, cursor_sel, cursor_shown;
	pixman_image_t *cursor_img[4];

	/* system */
	char bt_mac[FIELD];
	char city[FIELD], city_found[160];	/* clima: lo escrito y lo que encontró el servicio */
	bool has[16];
	UiJob city_job, deps_job;	/* igual que "Buscar": cada uno el suyo, pueden coincidir */
	bool city_busy, deps_busy;
	char city_q[FIELD];	/* la ciudad que se está buscando */

	/* credits */
	char update_info[160];
	UiJob update_job;	/* "Buscar": la red no congela la ventana */
	bool updating;
} S;

static S s;

/* next index when the wheel moves over a ‹ › chooser (always in range) */
static int
wheel_step(int cur, int n, int dir)
{
	if (n <= 0) return 0;
	return ((cur + (dir > 0 ? 1 : -1)) % n + n) % n;
}

static void
toast(const char *fmt, const char *arg)
{
	snprintf(s.msg, sizeof s.msg, fmt, arg ? arg : "");
	ui_utf8_copy(s.msg, sizeof s.msg, s.msg, false);
	s.msg_t = time(NULL);
}

/* Guardar sin dejar a medias: temporal junto al destino y rename. Si el destino
 * es un enlace (dotfiles) se escribe el archivo al que apunta, sin romperlo.
 * mode 0 = el que ya tenía */
typedef struct { char real[PATH_MAX], tmp[PATH_MAX + 16]; } Save;

static FILE *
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
static bool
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
static void
in_terminal(const char *cmd)
{
	char in[1024], q[2048], c[3072];
	snprintf(in, sizeof in, "%s; printf \"\\n[Enter para cerrar] \"; read -r _", cmd);
	ui_shq(q, sizeof q, in);
	snprintf(c, sizeof c, "%s -e sh -c %s", conf_get("TERMINAL", "kitty"), q);
	ui_spawn(c);
}

/* ------------------------------------------------------------------ */
/* data loading                                                        */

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

static const char *
keys_path(void)
{
	static char p[512];
	snprintf(p, sizeof p, "%s", conf_path());
	char *sl = strrchr(p, '/');
	if (sl) strcpy(sl + 1, "keys.conf");
	return p;
}

/* lo que no cabe (o sobra) no se recorta: la línea se guarda como estaba */
static void
keep_line(const char *line)
{
	size_t a = s.keys_raw ? strlen(s.keys_raw) : 0, b = strlen(line);
	char *p = realloc(s.keys_raw, a + b + 2);
	if (!p) return;
	memcpy(p + a, line, b);
	strcpy(p + a + b, "\n");
	s.keys_raw = p;
}

static void
load_keys(void)
{
	s.nkeys = 0;
	*s.keys_mark = 0;
	free(s.keys_raw);
	s.keys_raw = NULL;
	FILE *f = fopen(keys_path(), "r");
	if (!f) {
		/* first run: let vanta-dwl create it from dwl's config.h or defaults */
		if (system("vanta-dwl init >/dev/null 2>&1")) {}
		f = fopen(keys_path(), "r");
	}
	char *line = NULL;
	size_t cap = 0;
	while (f && getline(&line, &cap, f) >= 0) {
		line[strcspn(line, "\n")] = 0;
		char *p = line;
		while (isspace((unsigned char)*p)) p++;
		if (!strncmp(p, "# vanta-extras", 14)) snprintf(s.keys_mark, sizeof s.keys_mark, "%s", p);
		if (!*p || *p == '#') continue;
		char *sp = p + strcspn(p, " \t");
		size_t cl = (size_t)(sp - p);
		while (isspace((unsigned char)*sp)) sp++;
		if (s.nkeys >= MAX_KEYS || cl >= sizeof s.keys[0].combo || !*sp || strlen(sp) >= sizeof s.keys[0].action) {
			keep_line(line);
			continue;
		}
		Key *k = &s.keys[s.nkeys++];
		snprintf(k->combo, sizeof k->combo, "%.*s", (int)cl, p);
		strcpy(k->action, sp);
	}
	free(line);
	if (f) fclose(f);
	s.keys_dirty = false;
}

static bool
save_keys(void)
{
	Save sv;
	FILE *f = save_open(&sv, keys_path(), 0);
	if (!f) return false;
	fprintf(f, "# Vanta keybinds: COMBO ACCION [ARGS]\n"
		   "# COMBO: MOD+SHIFT+CTRL+ALT+SUPER+Tecla (MOD = el MODKEY de dwl)\n"
		   "# ACCIONES: spawn CMD, killclient, quit, focusstack +1|-1, incnmaster +1|-1,\n"
		   "#   setmfact +0.05|-0.05, zoom, view N|all, tag N|all, toggleview N, toggletag N,\n"
		   "#   setlayout tile|float|monocle, togglefloating, togglefullscreen,\n"
		   "#   focusmon left|right, tagmon left|right, overview\n"
		   "# Generado por vanta-settings. Aplica con: vanta-dwl apply\n%s\n\n", s.keys_mark);
	for (int i = 0; i < s.nkeys; i++)
		if (*s.keys[i].combo && *s.keys[i].action)
			fprintf(f, "%-24s %s\n", s.keys[i].combo, s.keys[i].action);
	if (s.keys_raw) fputs(s.keys_raw, f);
	if (!save_close(&sv, f)) return false;	/* disco lleno: se queda el archivo de antes */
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
			/* el nombre acaba en órdenes y en monitors.sh: si es raro, se ignora
			 * la salida entera (o = NULL salta sus líneas) */
			char name[64] = "";
			o = NULL;
			in_modes = false;
			sscanf(line, "%63s", name);
			if (!*name || strlen(name) >= sizeof s.out[0].name || name[strspn(name, OUTPUT_CHARS)]) continue;
			if (s.nout >= MAX_OUT) break;
			o = &s.out[s.nout++];
			memset(o, 0, sizeof *o);
			o->scale100 = 100;
			strcpy(o->x, "0"); strcpy(o->y, "0");
			strcpy(o->name, name);
			char *q = strchr(line, '"');
			if (q) {
				snprintf(o->desc, sizeof o->desc, "%s", q + 1);
				o->desc[strcspn(o->desc, "\"")] = 0;
				ui_utf8_copy(o->desc, sizeof o->desc, o->desc, false);
			}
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
load_profile(void)
{
	s.has_profile = system("vanta-monitors status >/dev/null 2>&1") == 0;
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
load_themes(void)
{
	static const char *keys[6] = { "BAR_BG", "BAR_FG", "BAR_DIM", "BAR_ACCENT", "BAR_ACCENT_FG", "BAR_WARN" };
	static const char *defs[6] = { "0d0a0be6", "f3e9e7", "a88b89", "d9303a", "ffffff", "f2a65a" };
	char *buf = malloc(4096);
	s.nthemes = 0;
	if (buf && ui_run_cmd("vanta-theme list -v 2>/dev/null", buf, 4096) == 0) {
		for (char *l = strtok(buf, "\n"); l && s.nthemes < 12; l = strtok(NULL, "\n")) {
			char n[24], h[6][12];
			if (sscanf(l, "%23s %11s %11s %11s %11s %11s %11s", n, h[0], h[1], h[2], h[3], h[4], h[5]) != 7) continue;
			snprintf(s.themes[s.nthemes].name, sizeof s.themes[0].name, "%s", n);
			for (int i = 0; i < 6; i++) s.themes[s.nthemes].c[i] = ui_hex(h[i], 0xff);
			s.nthemes++;
		}
	}
	free(buf);
	for (int i = 0; i < 6; i++) snprintf(s.cust[i], sizeof s.cust[i], "%s", conf_get(keys[i], defs[i]));
}

static void
load_cursor_preview(void)
{
	static const char *names[4][2] = { { "left_ptr", "default" }, { "hand2", "pointer" },
					   { "xterm", "text" }, { "watch", "wait" } };
	/* animated ones (watch) carry many frames; the first is enough */
	for (int i = 0; i < 4; i++) {
		if (s.cursor_img[i]) pixman_image_unref(s.cursor_img[i]);
		s.cursor_img[i] = NULL;
		if (!s.ncursors) continue;
		for (int j = 0; j < 2 && !s.cursor_img[i]; j++) {
			char p[300];
			snprintf(p, sizeof p, "%s/cursors/%s", s.cursor_dir[s.cursor_sel], names[i][j]);
			s.cursor_img[i] = ui_load_xcursor(p, 48);
		}
	}
	s.cursor_shown = s.cursor_sel;
}

static void
load_cursors(void)
{
	const char *home = getenv("HOME");
	char dirs[3][256];
	snprintf(dirs[0], 256, "%s/.local/share/icons", home ? home : "");
	snprintf(dirs[1], 256, "%s/.icons", home ? home : "");
	snprintf(dirs[2], 256, "/usr/share/icons");
	const char *cur = conf_get("CURSOR_THEME", "");
	s.ncursors = s.cursor_sel = 0;
	for (int d = 0; d < 3; d++) {
		DIR *dir = opendir(dirs[d]);
		struct dirent *e;
		while (dir && (e = readdir(dir)) && s.ncursors < 32) {
			if (e->d_name[0] == '.' || !strcmp(e->d_name, "default")) continue;
			char p[600];
			struct stat st;
			snprintf(p, sizeof p, "%s/%s/cursors", dirs[d], e->d_name);
			if (stat(p, &st) || !S_ISDIR(st.st_mode)) continue;
			bool dup = false;
			for (int i = 0; i < s.ncursors; i++) if (!strcmp(s.cursors[i], e->d_name)) dup = true;
			if (dup) continue;
			snprintf(s.cursors[s.ncursors], 64, "%s", e->d_name);
			snprintf(s.cursor_dir[s.ncursors], 160, "%s/%s", dirs[d], e->d_name);
			if (!strcmp(e->d_name, cur)) s.cursor_sel = s.ncursors;
			s.ncursors++;
		}
		if (dir) closedir(dir);
	}
	s.cursor_shown = -1;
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
static const char *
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
	const char *bins[] = { "nmcli", "bluetoothctl", "wlsunset", "mako", "swayidle", "swaylock", "wl-paste", "git", "wlr-randr", "grim", "slurp" };
	for (int i = 0; i < 11; i++) s.has[i] = have(bins[i]);
}
enum { H_NMCLI, H_BT, H_SUNSET, H_MAKO, H_IDLE, H_LOCK, H_WLPASTE, H_GIT, H_RANDR, H_GRIM, H_SLURP };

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
	if (ui_input(ui, c, buf, cap, "") && ui->focus == 0 && strcmp(buf, saved(key))) {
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

static bool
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

/* MOD is whatever MODKEY is (Alt or Super); the other one is written out */
static void
format_combo(Ui *ui, char *out, size_t cap)
{
	char name[64];
	uint32_t k = ui->key;
	if (k >= 'A' && k <= 'Z') k = k - 'A' + 'a';
	xkb_keysym_get_name(k, name, sizeof name);
	bool super_mod = !strcmp(conf_get("MODKEY", "alt"), "super");
	bool alt = ui->mods & UI_MOD_ALT, sup = ui->mods & UI_MOD_SUPER;
	bool mod = super_mod ? sup : alt;
	snprintf(out, cap, "%s%s%s%s%s",
		 mod ? "MOD+" : "",
		 ui->mods & UI_MOD_SHIFT ? "SHIFT+" : "",
		 ui->mods & UI_MOD_CTRL ? "CTRL+" : "",
		 super_mod && alt ? "ALT+" : "",
		 !super_mod && sup ? "SUPER+" : "");
	size_t l = strlen(out);
	snprintf(out + l, cap - l, "%s", name);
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
		if (system("vanta-dwl defaults >/dev/null 2>&1")) {}
		load_keys();
		toast("Atajos restaurados%s", "");
	}
	if (ui_button(ui, R(CX + CW - 300, cy, 140, 34), "Guardar", false)) {
		if (save_keys()) toast("Guardado en %s", keys_path());
		else toast("No pude guardar %s", keys_path());
	}
	if (ui_button(ui, R(CX + CW - 150, cy, 150, 34), "Aplicar", true)) {
		if (save_keys()) {
			in_terminal("vanta-dwl apply");
			toast("Recompilando dwl en la terminal; los atajos nuevos valen al reiniciar la sesión%s", "");
		} else toast("No pude guardar los atajos: no aplico%s", "");
	}
	cy += 50;
}

static void
page_look(Ui *ui)
{
	section(ui, "TEMA");
	{
		const char *cur = conf_get("THEME", "vanta");
		int cols = 4, gap = 12, w = (CW - gap * (cols - 1)) / cols, h = 62;
		for (int i = 0; i < s.nthemes; i++) {
			Rect r = R(CX + (i % cols) * (w + gap), cy + (i / cols) * (h + gap), w, h);
			uint32_t *c = s.themes[i].c;
			bool sel = !strcmp(cur, s.themes[i].name);
			ui_rect(ui, r, 12, (c[0] & ~0xffu) | 0xff);
			ui_border(ui, r, 12, sel ? ui->th.accent : (ui_hover(ui, r) ? ui->th.dim : ui->th.line));
			if (sel) ui_border(ui, R(r.x + 1, r.y + 1, r.w - 2, r.h - 2), 11, ui->th.accent);
			ui_text(ui, ui->font, r.x + 14, r.y + 10, s.themes[i].name, c[1], w - 20);
			int dx = r.x + 14;
			const int dots[4] = { 3, 1, 2, 5 };
			for (int k = 0; k < 4; k++, dx += 20) ui_rect(ui, R(dx, r.y + 38, 14, 14), 7, c[dots[k]]);
			if (ui_hover(ui, r) && ui->clicked && !sel) {
				char q[128], cmd[180];
				ui_shq(q, sizeof q, s.themes[i].name);
				snprintf(cmd, sizeof cmd, "vanta-theme set %s >/dev/null 2>&1", q);
				if (system(cmd) == 0) {
					conf_load();
					ui_theme_reload(ui);
					load_themes();
					toast("Tema %s aplicado (bordes de ventana: Aplicar en Atajos)", s.themes[i].name);
				} else toast("No se pudo aplicar el tema%s", "");
			}
		}
		cy += ((s.nthemes + cols - 1) / cols) * (h + gap) + 4;
	}
	section(ui, "PERSONALIZADO");
	{
		static const char *labels[6] = { "Fondo", "Texto", "Tenue", "Acento", "Texto sobre acento", "Avisos" };
		int w = (CW - 16) / 2;
		for (int i = 0; i < 6; i++) {
			int x = CX + (i % 2) * (w + 16), yy = cy + (i / 2) * 50;
			ui_swatch(ui, R(x + 2, yy + 6, 28, 28), (ui_hex(s.cust[i], 0x808080ff) & ~0xffu) | 0xff, false);
			ui_border(ui, R(x + 2, yy + 6, 28, 28), 14, ui->th.line);
			ui_text_in(ui, ui->font_small, R(x + 40, yy, 130, 40), labels[i], ui->th.dim, -1);
			ui_input(ui, R(x + w - 140, yy + 2, 140, 36), s.cust[i], sizeof s.cust[i], "rrggbb");
		}
		cy += 150;
		if (ui_button(ui, R(CX + CW - 200, cy, 200, 34), "Aplicar colores", true)) {
			/* only hex digits reach the shell */
			char hx[6][12], cmd[200];
			for (int i = 0; i < 6; i++) {
				int n = 0;
				for (const char *q = s.cust[i]; *q && n < 10; q++) if (isxdigit((unsigned char)*q)) hx[i][n++] = *q;
				hx[i][n] = 0;
			}
			snprintf(cmd, sizeof cmd, "vanta-theme custom '%s' '%s' '%s' '%s' '%s' '%s' 2>&1",
				 hx[0], hx[1], hx[2], hx[3], hx[4], hx[5]);
			char out[200];
			if (ui_run_cmd(cmd, out, sizeof out) == 0) {
				conf_load();
				ui_theme_reload(ui);
				toast("Colores aplicados%s", "");
			} else {
				out[strcspn(out, "\n")] = 0;
				toast("%s", out);
			}
		}
		ui_text_in(ui, ui->font_small, R(CX + 4, cy, CW - 220, 34), "Hex RRGGBB; el fondo acepta alfa (RRGGBBAA).", ui->th.dim, -1);
		cy += 50;
	}
	section(ui, "TRANSPARENCIA");
	{
		Rect c = row(ui, "Opacidad de la barra", "0–255, se ve al instante");
		const char *bg = conf_get("BAR_BG", "0d0a0be6");
		int a = strlen(bg) == 8 ? (int)strtol(bg + 6, NULL, 16) : 255;
		if (ui_stepper(ui, c, &a, 60, 255, 10)) {
			char nb[12];
			snprintf(nb, sizeof nb, "%.6s%02x", bg, a);
			conf_set("BAR_BG", nb);
			ui_spawn("vanta-theme apply");
		}
	}
	section(ui, "ICONOS Y FUENTES");
	{
		Rect c = row(ui, "Tema de iconos", "Lanzador y apps de Vanta");
		Rect l = R(c.x, c.y + 2, 34, 32), m = R(c.x + 40, c.y, c.w - 80, 36), rr = R(c.x + c.w - 34, c.y + 2, 34, 32);
		int old = s.icon_sel;
		if (ui_button(ui, l, "‹", false)) s.icon_sel = (s.icon_sel + s.nicons - 1) % s.nicons;
		if (ui_button(ui, rr, "›", false)) s.icon_sel = (s.icon_sel + 1) % s.nicons;
		if (ui_hover(ui, m) && ui->scroll) { s.icon_sel = wheel_step(s.icon_sel, s.nicons, ui->scroll); ui->scroll = 0; ui->scroll_px = 0; }
		ui_rect(ui, m, 8, ui->th.card);
		ui_text_in(ui, ui->font, m, s.icon_themes[s.icon_sel], ui->th.fg, 0);
		if (old != s.icon_sel) conf_set("ICON_THEME", s.icon_sel ? s.icon_themes[s.icon_sel] : "");
	}
	conf_input(ui, "Fuente de las ventanas", "Familia (ajustes y fondos)", "UI_FONT", s.ui_font, sizeof s.ui_font);
	{
		static char bar_font[FIELD];
		if (!*bar_font) snprintf(bar_font, sizeof bar_font, "%s", saved("BAR_FONT"));
		conf_input(ui, "Fuente de la barra", "fontconfig, con el fallback de iconos", "BAR_FONT", bar_font, sizeof bar_font);
	}
	section(ui, "CURSOR DEL RATÓN");
	if (!s.ncursors) {
		ui_text(ui, ui->font_small, CX + 4, cy, "No hay temas de cursor (busca x11-themes/* o ponlos en ~/.icons)", ui->th.dim, 0);
		cy += 30;
	} else {
		if (s.cursor_shown != s.cursor_sel) load_cursor_preview();
		Rect c = row(ui, "Tema del cursor", "Solo en dwl; vale al volver a entrar");
		Rect l = R(c.x, c.y + 2, 34, 32), m = R(c.x + 40, c.y, c.w - 80, 36), rr = R(c.x + c.w - 34, c.y + 2, 34, 32);
		if (ui_button(ui, l, "‹", false)) s.cursor_sel = (s.cursor_sel + s.ncursors - 1) % s.ncursors;
		if (ui_button(ui, rr, "›", false)) s.cursor_sel = (s.cursor_sel + 1) % s.ncursors;
		if (ui_hover(ui, m) && ui->scroll) { s.cursor_sel = wheel_step(s.cursor_sel, s.ncursors, ui->scroll); ui->scroll = 0; ui->scroll_px = 0; }
		ui_rect(ui, m, 8, ui->th.card);
		ui_text_in(ui, ui->font, m, s.cursors[s.cursor_sel], ui->th.fg, 0);
		/* preview: arrow, hand, text, busy on a light and a dark tile */
		Rect pv = R(CX, cy + 6, CW, 76);
		ui_rect(ui, pv, 12, ui->th.panel);
		static const char *cap[4] = { "normal", "enlace", "texto", "ocupado" };
		int tw = (CW - 190) / 4;
		for (int i = 0; i < 4; i++) {
			Rect t = R(CX + 12 + i * tw, pv.y + 8, tw - 12, 60);
			ui_rect(ui, R(t.x, t.y, 56, 60), 10, (i % 2) ? 0xf2f0f6ff : 0x2a2733ff);
			if (s.cursor_img[i]) ui_image(ui, s.cursor_img[i], R(t.x + 10, t.y + 12, 36, 36));
			else ui_text_in(ui, ui->font, R(t.x, t.y, 56, 60), "?", 0x8f89a8ff, 0);
			ui_text_in(ui, ui->font_small, R(t.x + 62, t.y, tw - 66, 60), cap[i], ui->th.dim, -1);
		}
		bool applied = !strcmp(conf_get("CURSOR_THEME", ""), s.cursors[s.cursor_sel]);
		if (ui_button(ui, R(CX + CW - 160, pv.y + 21, 146, 34), applied ? "En uso" : "Usar este", !applied) && !applied) {
			char cmd[160], out[300];
			snprintf(cmd, sizeof cmd, "vanta-cursor set '%s' 2>&1 | tail -n 1", s.cursors[s.cursor_sel]);
			if (strchr(s.cursors[s.cursor_sel], '\'')) toast("Nombre de tema raro%s", "");
			else if (ui_run_cmd(cmd, out, sizeof out) == 0) {
				conf_load();
				out[strcspn(out, "\n")] = 0;
				toast("%s", out);
			}
		}
		cy += 92;
	}
	section(ui, "FONDO");
	{
		Rect c = row(ui, "Fondo de pantalla", conf_get("WALLPAPER", "(ninguno)"));
		if (ui_button(ui, R(c.x + c.w - 150, c.y + 2, 150, 32), "Elegir… (Mod+W)", false)) ui_spawn("vanta-wall");
	}
}

#define SCR_SECS 15

static long
mono(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec;
}

static volatile sig_atomic_t got_term;
static void on_term(int sig) { (void)sig; got_term = 1; }

/* s.out -> orden de wlr-randr */
static void
outputs_cmd(char *cmd, size_t cap)
{
	snprintf(cmd, cap, "wlr-randr");
	for (int i = 0; i < s.nout; i++) {
		Output *o = &s.out[i];
		char part[256];
		if (!o->enabled) {
			snprintf(part, sizeof part, " --output %s --off", o->name);
		} else {
			snprintf(part, sizeof part, " --output %s --on --mode %sHz --pos %d,%d --scale %.2f --transform %s",
				 o->name, o->nmodes ? o->modes[o->mode] : "", atoi(o->x), atoi(o->y), o->scale100 / 100.0, transforms[o->transform]);
			if (!o->nmodes) { char *m = strstr(part, " --mode Hz"); if (m) memmove(m, m + 10, strlen(m + 10) + 1); }
		}
		strncat(cmd, part, cap - strlen(cmd) - 1);
	}
}

/* Aplica y pregunta. Si la pantalla se queda en negro nadie contesta, y a los
 * SCR_SECS segundos vuelve sola a como estaba. */
static void
apply_outputs(Ui *ui)
{
	static Output want[MAX_OUT];
	int on = 0, n = s.nout;
	for (int i = 0; i < s.nout; i++) on += s.out[i].enabled;
	if (!on) { toast("Deja al menos una pantalla encendida%s", ""); return; }	/* si no, te quedas a oscuras */
	outputs_cmd(s.scr_keep, sizeof s.scr_keep);
	memcpy(want, s.out, sizeof want);
	load_outputs();		/* cómo está ahora de verdad */
	bool ok = s.nout > 0;
	if (ok) outputs_cmd(s.scr_back, sizeof s.scr_back);
	memcpy(s.out, want, sizeof want);	/* lo que pediste sigue en la página */
	s.nout = n;
	if (!ok) { toast("wlr-randr falló%s", ""); return; }
	if (system(s.scr_keep) != 0) {
		if (system(s.scr_back)) {}
		toast("wlr-randr falló%s", "");
		return;
	}
	signal(SIGTERM, on_term);
	s.scr_until = mono() + SCR_SECS;
	const char *here = ui_output(ui);	/* dwl no cierra la ventana: se queda donde no se ve */
	for (int i = 0; here && i < s.nout; i++)
		if (!strcmp(s.out[i].name, here) && !s.out[i].enabled) { s.scr_move = true; ui_quit(ui); }
}

static void
keep_outputs(void)
{
	s.scr_until = 0;
	/* persist for autostart */
	char path[600];
	snprintf(path, sizeof path, "%s", conf_path());
	char *sl = strrchr(path, '/');
	if (sl) strcpy(sl + 1, "monitors.sh");
	Save sv;
	FILE *f = save_open(&sv, path, 0755);
	bool sh = false;
	if (f) {
		fprintf(f, "#!/bin/sh\n# generado por vanta-settings; lo ejecuta autostart.sh\n%s\n", s.scr_keep);
		sh = save_close(&sv, f);
	}
	/* y como perfil de estos monitores */
	bool want = conf_get_int("MONITOR_PROFILES", 1) != 0;
	bool prof = want && system("vanta-monitors save >/dev/null 2>&1") == 0;
	load_profile();
	toast(sh && prof ? "Guardado para estos monitores%s" :
	      prof ? "Guardé el perfil, pero no monitors.sh%s" :
	      sh && want ? "Guardé monitors.sh, pero no el perfil%s" :
	      sh ? "Pantallas guardadas en monitors.sh%s" : "No pude guardar las pantallas%s", "");
}

static void
undo_outputs(void)
{
	s.scr_until = 0;
	if (system(s.scr_back)) {}
	load_outputs();
	toast("Pantallas como estaban%s", "");
}

/* lo único que se ve mientras no contestes */
static void
confirm_outputs(Ui *ui)
{
	long left = s.scr_until - mono();
	int w = 420, x = (ui->w - w) / 2, y0 = ui->h / 2 - 80;
	char b[96];
	if (left <= 0 || ui->key == XKB_KEY_Escape) { undo_outputs(); ui->dirty = true; return; }
	if (ui->key == XKB_KEY_Return || ui->key == XKB_KEY_KP_Enter) { keep_outputs(); ui->dirty = true; return; }
	ui_text_in(ui, ui->font_big, R(x, y0, w, 34), "¿Conservar estos cambios?", ui->th.fg, 0);
	snprintf(b, sizeof b, "Si no contestas, vuelve a como estaba en %ld s", left);
	ui_text_in(ui, ui->font, R(x, y0 + 44, w, 24), b, ui->th.dim, 0);
	if (ui_button(ui, R(x, y0 + 92, w / 2 - 6, 40), "Volver a como estaba", false)) { undo_outputs(); ui->dirty = true; }
	else if (ui_button(ui, R(x + w / 2 + 6, y0 + 92, w / 2 - 6, 40), "Conservar", true)) { keep_outputs(); ui->dirty = true; }
}

/* tamaño que ocupa en el escritorio: resolución entre escala, girada si toca */
static Rect
out_rect(Ui *ui, const Output *o)
{
	Rect r = { atoi(o->x), atoi(o->y), 0, 0 };
	if (!o->nmodes || sscanf(o->modes[o->mode], "%dx%d", &r.w, &r.h) != 2) {	/* sin lista de modos: lo que diga el compositor */
		const char *n;
		r.w = 1920; r.h = 1080;
		for (int i = 0; (n = ui_output_name(ui, i)); i++)
			if (!strcmp(n, o->name)) { Rect q = ui_output_rect(ui, i); if (q.w > 0 && q.h > 0) { r.w = q.w; r.h = q.h; } return r; }
		return r;
	}
	if (o->transform & 1) { int t = r.w; r.w = r.h; r.h = t; }
	r.w = r.w * 100 / MAX(1, o->scale100);
	r.h = r.h * 100 / MAX(1, o->scale100);
	return r;
}

static bool
crosses(Rect a, Rect b)
{
	return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

/* el sitio válido más cercano a donde lo sueltas: pegado a otro monitor, sin
 * encimarse, y alineado si queda a menos de "near" */
static Rect
snap(Rect me, const Rect *o, int n, int near)
{
	Rect best = me;
	double bd = -1;
	for (int i = 0; i < n; i++) for (int side = 0; side < 4; side++) {
		Rect c = me;
		bool v = side < 2;	/* a los lados: se desliza en vertical */
		if (side == 0) c.x = o[i].x - me.w;
		if (side == 1) c.x = o[i].x + o[i].w;
		if (side == 2) c.y = o[i].y - me.h;
		if (side == 3) c.y = o[i].y + o[i].h;
		int *p = v ? &c.y : &c.x, len = v ? me.h : me.w, a = v ? o[i].y : o[i].x, al = v ? o[i].h : o[i].w;
		*p = MAX(a - len + 100, MIN(*p, a + al - 100));	/* que el ratón pueda pasar */
		int line[3] = { a, a + al - len, a + (al - len) / 2 };
		for (int k = 0; k < 3; k++) if (abs(*p - line[k]) <= near) { *p = line[k]; break; }
		bool hit = false;
		for (int k = 0; k < n; k++) hit |= crosses(c, o[k]);
		double d = hypot(c.x - me.x, c.y - me.y);
		if (!hit && (bd < 0 || d < bd)) { bd = d; best = c; }
	}
	return best;
}

/* que la esquina de arriba a la izquierda del conjunto sea 0,0 */
static void
normalize(void)
{
	int mx = INT_MAX, my = INT_MAX;
	for (int i = 0; i < s.nout; i++) if (s.out[i].enabled) { mx = MIN(mx, atoi(s.out[i].x)); my = MIN(my, atoi(s.out[i].y)); }
	for (int i = 0; i < s.nout; i++) if (s.out[i].enabled) {
		snprintf(s.out[i].x, sizeof s.out[i].x, "%d", atoi(s.out[i].x) - mx);
		snprintf(s.out[i].y, sizeof s.out[i].y, "%d", atoi(s.out[i].y) - my);
	}
}

/* los monitores a escala: se arrastran para acomodarlos */
static void
screens_map(Ui *ui)
{
	static int held = -1, gx, gy;		/* agarrado, y de dónde */
	static double k, ox, oy;		/* escritorio * k + o = ventana; quieto mientras arrastras */
	const Theme *t = &ui->th;
	Rect box = R(CX, cy, CW, 236), r[MAX_OUT];
	ui_rect(ui, box, 10, ui_alpha(t->accent, 0x0c));
	ui_border(ui, box, 10, ui_alpha(t->accent, 0x40));
	int x0 = INT_MAX, y0 = INT_MAX, x1 = INT_MIN, y1 = INT_MIN, on = 0;
	for (int i = 0; i < s.nout; i++) {
		r[i] = out_rect(ui, &s.out[i]);
		if (!s.out[i].enabled) continue;
		on++;
		x0 = MIN(x0, r[i].x); y0 = MIN(y0, r[i].y);
		x1 = MAX(x1, r[i].x + r[i].w); y1 = MAX(y1, r[i].y + r[i].h);
	}
	cy += box.h + 8;
	if (held >= 0 && (held >= s.nout || !s.out[held].enabled)) held = -1;
	if (!on) return;
	if (held < 0) {
		/* con sitio alrededor para poder soltarlos a cualquier lado */
		k = MIN((box.w - 60.0) / ((x1 - x0) * 1.35), (box.h - 40.0) / ((y1 - y0) * 1.35));
		ox = box.x + (box.w - (x1 - x0) * k) / 2 - x0 * k;
		oy = box.y + (box.h - (y1 - y0) * k) / 2 - y0 * k;
	}
#define M(q) R((int)(ox + (q).x * k), (int)(oy + (q).y * k), (int)((q).w * k), (int)((q).h * k))
	if (ui->pressed && on > 1 && ui_hover(ui, box)) for (int i = 0; i < s.nout; i++)
		if (s.out[i].enabled && ui_hover(ui, M(r[i]))) { held = i; gx = ui->mx; gy = ui->my; }

	Rect to = { 0, 0, 0, 0 };
	if (held >= 0) {
		Rect o[MAX_OUT];
		int n = 0;
		for (int i = 0; i < s.nout; i++) if (i != held && s.out[i].enabled) o[n++] = r[i];
		bool moved = abs(ui->mx - gx) + abs(ui->my - gy) > 4;
		if (moved && ui->mx > -1) { r[held].x += (int)((ui->mx - gx) / k); r[held].y += (int)((ui->my - gy) / k); }
		to = moved ? snap(r[held], o, n, (int)(12 / k)) : r[held];
		if (!ui->mdown) {
			if (moved) {
				snprintf(s.out[held].x, sizeof s.out[held].x, "%d", to.x);
				snprintf(s.out[held].y, sizeof s.out[held].y, "%d", to.y);
				normalize();
				toast("Pulsa Aplicar para usar esta posición%s", "");
			}
			held = -1;
			ui->dirty = true;	/* a dibujar ya en su sitio */
			for (int i = 0; i < s.nout; i++) r[i] = out_rect(ui, &s.out[i]);
		}
	}
	/* lo que se salga del cuadro no tapa el resto de la página */
	Rect view = R(SIDE_W, TOP, ui->w - SIDE_W, ui->h - TOP - 16), cut = box;
	cut.y = MAX(box.y, view.y);
	cut.h = MAX(0, MIN(box.y + box.h, view.y + view.h) - cut.y);
	ui_clip(ui, &cut);
	if (held >= 0) ui_rect(ui, M(to), 6, ui_alpha(t->accent, 0x30));	/* dónde va a quedar */
	for (int pass = 0; pass < 2; pass++) for (int i = 0; i < s.nout; i++) {
		if (!s.out[i].enabled || (i == held) != pass) continue;	/* el agarrado, encima */
		Rect q = M(r[i]);
		q.w -= 2; q.h -= 2;
		bool h = i == held || (held < 0 && ui_hover(ui, q) && on > 1);
		ui_rect(ui, q, 6, ui_alpha(ui_mix(t->bg, t->accent, h ? 0.42 : 0.24), i == held ? 0xd8 : 0xff));
		ui_border(ui, q, 6, h ? t->accent : ui_alpha(t->accent, 0xa0));
		char b[48];
		Rect p = i == held ? to : r[i];
		int mid = q.y + q.h / 2;
		ui_text_in(ui, ui->font, R(q.x + 4, mid - 28, q.w - 8, 22), s.out[i].name, t->fg, 0);
		snprintf(b, sizeof b, "%d × %d", r[i].w, r[i].h);
		ui_text_in(ui, ui->font_small, R(q.x + 4, mid - 7, q.w - 8, 18), b, t->dim, 0);
		snprintf(b, sizeof b, "%d, %d", p.x, p.y);
		ui_text_in(ui, ui->font_small, R(q.x + 4, mid + 11, q.w - 8, 18), b, h ? t->accent : t->dim, 0);
	}
#undef M
	ui_clip(ui, &view);
	ui_text(ui, ui->font_small, CX, cy, on > 1 ? "Arrástralos para acomodarlos como están en tu escritorio y pulsa Aplicar." : "Con otra pantalla conectada, aquí se acomodan arrastrando.", t->dim, CW - 170);
	cy += 26;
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
	if (s.nout) {
		if (ui_button(ui, R(CX + CW - 150, cy + 240, 150, 30), "Aplicar", true)) apply_outputs(ui);
		screens_map(ui);
		cy += 8;
	}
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
				if (ui_hover(ui, m) && ui->scroll && o->nmodes) { o->mode = wheel_step(o->mode, o->nmodes, ui->scroll); ui->scroll = 0; ui->scroll_px = 0; }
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
	if (ui_button(ui, R(CX + CW - 150, cy, 150, 34), "Aplicar", true)) apply_outputs(ui);
	if (ui_button(ui, R(CX + CW - 300, cy, 140, 34), "Recargar", false)) { load_outputs(); load_profile(); }
	cy += 50;
	section(ui, "PERFILES");
	conf_toggle(ui, "Recordar por monitores", "Se aplica al conectar o desconectar", "MONITOR_PROFILES", 1);
	{
		Rect c = row(ui, "Estos monitores", s.has_profile ? "Tienen un perfil guardado" : "Sin perfil: Aplicar y Conservar");
		if (s.has_profile && ui_button(ui, R(c.x + c.w - 120, c.y + 2, 120, 32), "Olvidar", false)) {
			if (system("vanta-monitors forget >/dev/null 2>&1")) toast("No pude olvidarlo%s", "");
			load_profile();
			ui->dirty = true;
		}
	}
	cy += 12;
	ui_text(ui, ui->font_small, CX, cy, "Si tu autostart.sh llama a wlr-randr, quítalo: vanta-autostart ya acomoda las pantallas.", ui->th.dim, CW);
	cy += 24;
}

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
		NULL, "vanta-idle", "pkill -x swayidle", "AUTO_LOCK", 0);
	conf_stepper(ui, "Minutos para bloquear", NULL, "LOCK_MINUTES", 10, 1, 120, 1);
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
	ui_text(ui, ui->font_small, CX, cy + 6, "Lo que actives aquí arranca solo con la sesión (vanta-autostart).", ui->th.dim, 0);
	cy += 30;
}

/* ------------------------------------------------------------------ */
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
	{ D_OPT, "wlr-randr", "Pestaña Pantallas", "bin:wlr-randr", "gui-apps/wlr-randr (GURU)" },
	{ D_OPT, "wlsunset", "Luz nocturna", "bin:wlsunset", "gui-apps/wlsunset (GURU)" },
	{ D_OPT, "swayidle", "Bloqueo automático", "bin:swayidle", "gui-apps/swayidle" },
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
	char osr[2048] = "";
	FILE *f = fopen("/etc/os-release", "r");
	if (f) { size_t n = fread(osr, 1, sizeof osr - 1, f); osr[n] = 0; fclose(f); }
	is_gentoo = strstr(osr, "\nID=gentoo") || !strncmp(osr, "ID=gentoo", 9) || strstr(osr, "ID_LIKE=gentoo") || strstr(osr, "ID=funtoo");
	deps_loaded = true;
}

static void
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

static void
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
	ui_text(ui, ui->font, CX, cy, sum, miss[D_BUILD] + miss[D_NEED] ? ui->th.warn : ui->th.fg, CW - 330);
	if (ui_button(ui, R(CX + CW - 150, cy - 6, 150, 32), "Revisar de nuevo", false)) load_deps();
	if (!s.deps_busy && miss[0] + miss[1] + miss[2] &&
	    ui_button(ui, R(CX + CW - 320, cy - 6, 160, 32), is_gentoo ? "Copiar emerge" : "Copiar lista", true)) {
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
	cy += 30;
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

/* texto en varios renglones, cortado por palabras; devuelve la altura */
static int
paragraph(Ui *ui, struct fcft_font *f, int x, int y, int w, const char *txt, uint32_t c)
{
	int y0 = y;
	while (*txt) {
		char l[512];
		size_t n = 0, fit = 0;
		for (;;) {	/* de palabra en palabra hasta que no quepa */
			size_t e = n + strspn(txt + n, " ");
			e += strcspn(txt + e, " ");
			if (e == n || e >= sizeof l) break;
			memcpy(l, txt, e);
			l[e] = 0;
			if (fit && ui_text_width(f, l) > w) break;
			n = fit = e;
		}
		if (!fit) {	/* una palabra enorme: se parte sin romper un carácter */
			ui_utf8_copy(l, sizeof l, txt, false);
			if (!(fit = strlen(l))) break;
		} else {
			memcpy(l, txt, fit);
			l[fit] = 0;
		}
		ui_text(ui, f, x, y, l, c, 0);
		y += f->height + 3;
		txt += fit;
		txt += strspn(txt, " ");
	}
	return y - y0;
}

/* CHANGELOG.md, instalado en share/vanta: "## 0.8 · Nombre (fecha)" y renglones "- " */
static void
changelog(Ui *ui)
{
	enum { MAX_VER = 48 };
	static char *txt;
	static bool tried, open[MAX_VER] = { true };
	const Theme *t = &ui->th;
	if (!tried) {
		char p[600];
		tried = true;
		FILE *f = fopen(ui_share(p, sizeof p, "CHANGELOG.md"), "r");
		if (f && (txt = calloc(1, 65536))) {
			size_t n = fread(txt, 1, 65535, f), o = 0;
			for (size_t i = 0; i < n; i++) if (txt[i] != '`' && txt[i] != '*') txt[o++] = txt[i];	/* sin marcas de Markdown */
			txt[o] = 0;
		}
		if (f) fclose(f);
	}
	section(ui, "CAMBIOS");
	if (!txt) { ui_text(ui, ui->font_small, CX + 4, cy, "No encontré CHANGELOG.md. Corre ./install.sh otra vez.", t->dim, 0); cy += 28; return; }
	int v = -1;
	for (const char *l = txt; *l; l += strcspn(l, "\n"), l += *l == '\n') {
		char b[1024];
		snprintf(b, sizeof b, "%.*s", (int)strcspn(l, "\n"), l);
		ui_utf8_copy(b, sizeof b, b, false);
		if (!strncmp(b, "## ", 3)) {
			if (++v == MAX_VER) break;
			char *date = strrchr(b, '('), *name = strstr(b, " · ");
			if (date) { date[-1] = 0; date++; date[strcspn(date, ")")] = 0; }
			if (name) { *name = 0; name += strlen(" · "); }
			Rect r = R(CX, cy, CW, 40);
			bool h = ui_hover(ui, r);
			if (h) ui_rect(ui, r, 8, t->card);
			if (h && ui->clicked) { open[v] = !open[v]; ui->clicked = false; ui->dirty = true; }
			ui_text_in(ui, ui->font_icon, R(r.x + 4, r.y, 22, r.h), open[v] ? "\U000f0140" : "\U000f0142", t->dim, 0);
			ui_text_in(ui, ui->font, R(r.x + 34, r.y, 60, r.h), b + 3, t->accent, -1);
			ui_text_in(ui, ui->font, R(r.x + 94, r.y, 300, r.h), name ? name : "", t->fg, -1);
			if (!strcmp(b + 3, VERSION)) ui_text_in(ui, ui->font_small, R(r.x + r.w - 260, r.y, 140, r.h), "la que tienes", t->accent, 1);
			ui_text_in(ui, ui->font_small, R(r.x + r.w - 110, r.y, 100, r.h), date ? date : "", t->dim, 1);
			cy += r.h;
		} else if (v >= 0 && open[v] && !strncmp(b, "- ", 2)) {
			ui_rect(ui, R(CX + 40, cy + 8, 5, 5), 2, t->accent);
			cy += paragraph(ui, ui->font, CX + 56, cy, CW - 70, b + 2, ui_mix(t->bg, t->fg, 0.85)) + 7;
		}
	}
	cy += 8;
}

static void
page_credits(Ui *ui)
{
	cy += 6;
	ui_text(ui, ui->font_big, CX, cy, "Vanta " VERSION "  ·  " VERSION_NAME, ui->th.fg, 0);
	ui_text(ui, ui->font, CX, cy + 32, "Escritorio ligerísimo para dwl, hecho para Gentoo.", ui->th.dim, 0);
	cy += 74;
	section(ui, "ACTUALIZACIONES");
	{
		Rect c = row(ui, "Repositorio", *s.update_info ? s.update_info : conf_get("VANTA_DIR", "~/.local/share/vanta"));
		if (ui_button(ui, R(c.x + c.w - 300, c.y + 2, 140, 32), s.updating ? "Buscando…" : "Buscar", false) && !s.updating) {
			s.updating = ui_job_start(&s.update_job, "vanta-update check 2>&1 | tail -n 1", NULL);
			snprintf(s.update_info, sizeof s.update_info, "%s", s.updating ? "Buscando…" : "No se pudo");
			ui->dirty = true;
		}
		if (ui_button(ui, R(c.x + c.w - 150, c.y + 2, 150, 32), "Actualizar", true))
			in_terminal("vanta-update");
	}
	cy += 8;
	changelog(ui);
	section(ui, "HECHO POR");
	ui_text(ui, ui->font, CX + 4, cy, "Capy  ·  github.com/CapyIsInsano/Vanta", ui->th.fg, 0);
	cy += 34;
	section(ui, "GRACIAS A");
	const char *credits[] = {
		"dwl  ·  el compositor (GPL-3.0)",
		"dwlb de kolunmi  ·  base de la barra (GPL-3.0)",
		"fcft de dnkl  ·  texto (MIT)",
		"pixman  ·  dibujo",
		"stb_image de Sean Barrett  ·  imágenes (dominio público)",
		"NanoSVG de Mikko Mononen  ·  iconos SVG (zlib)",
		"Nerd Fonts y Font Logos  ·  iconos y logos de distros",
		"Papirus, Numix y Kora (GPL-3.0), Simple Icons (CC0), fastfetch (MIT) y más  ·  logos de distros",
		"Linux Distribution Timeline y Distroware de Fabio Loli  ·  datos de las distros",
		"Open-Meteo.com  ·  datos del clima (CC BY 4.0)",
		"swaybg, wlr-randr, wl-clipboard, wtype",
	};
	for (size_t i = 0; i < sizeof credits / sizeof *credits; i++) {
		ui_text(ui, ui->font, CX + 4, cy, credits[i], ui->th.fg, CW);
		cy += 26;
	}
	cy += 10;
}

/* ------------------------------------------------------------------ */

static void
frame(Ui *ui, void *data)
{
	(void)data;
	const Theme *t = &ui->th;

	if (s.scr_until) { confirm_outputs(ui); return; }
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
		int bh = view_h * view_h / s.content_h;
		int by = TOP + (view_h - bh) * *sc / max;
		ui_rect(ui, R(ui->w - 10, by, 4, bh), 2, t->line);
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
