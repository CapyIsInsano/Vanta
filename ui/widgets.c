/* vanta-widgets: widgets del escritorio, debajo de las ventanas.
 *   vanta-widgets          los muestra (si ya corre, solo relee la config)
 *   vanta-widgets edit     escritorio limpio para acomodarlos
 *   vanta-widgets stop|restart
 *
 * Consumo: no guarda píxeles entre redibujos, solo repinta el widget que cambió y
 * se detiene del todo si las ventanas lo tapan por completo o la pantalla está
 * apagada. El clima, la música y las notas viven en archivos (~/.cache/vanta/widgets
 * y ~/.config/vanta/notas.txt); aquí solo se leen cuando cambian. */
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "ui.h"

#define TICK 5			/* s entre lecturas de /proc y de los archivos */
#define WEATHER_AGE 1800	/* s: el clima se vuelve a pedir pasada media hora */
#define WEATHER_RETRY 300	/* s entre intentos si falla */
#define NOTE_LINES 8
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))

enum { W_CLOCK, W_SYSTEM, W_WEATHER, W_CALENDAR, W_MUSIC, W_NOTES, W_N };

/* posición: esquina (tl tr bl br) + distancia a ella, así aguanta otra resolución */
static const struct { const char *key, *name, *pos; } info[W_N] = {
	{ "WIDGET_CLOCK", "Reloj", "tl 64 92 100 0" },
	{ "WIDGET_SYSTEM", "Sistema", "tr 36 76 100 1" },
	{ "WIDGET_WEATHER", "Clima", "tr 36 271 100 1" },
	{ "WIDGET_CALENDAR", "Calendario", "tr 36 476 100 1" },
	{ "WIDGET_MUSIC", "Música", "bl 64 56 100 1" },
	{ "WIDGET_NOTES", "Notas", "bl 520 56 100 1" },
};

typedef struct {
	bool on, right, bottom, card;
	int ox, oy, scale;	/* scale en % */
	int clear;		/* transparencia del fondo, en %: 0 = sólido, 100 = no se ve */
	Rect r;			/* dónde quedó la última vez, dentro de su monitor */
	int scr;		/* monitor donde se ve (índice en scr[]) */
	char out[64];		/* monitor elegido; vacío = el de siempre */
	bool sent;		/* editor: lo pasaste a otro monitor */
} Widget;

/* una ventana por monitor, todas en el mismo proceso */
typedef struct {
	Ui ui;
	char name[64];		/* vacío = el que elija dwl (el enfocado) */
	/* editor */
	pixman_image_t *wall;
	bool drawn, looked, was_down;
	Rect panel, tool, pos;
} Screen;
#define MAX_SCR 6
static Screen scr[MAX_SCR];
static int nscr;
static Screen *screen_of(Ui *ui) { return (Screen *)ui; }	/* ui es el primer campo */

static struct {
	Widget w[W_N];
	bool edit;
	time_t now;
	char dir[512], notes[512];

	/* sistema */
	unsigned long long cpu_busy, cpu_total;
	int cpu, ram, disk, temp;

	/* clima */
	char city[128], place[160];
	bool has_weather, is_day;
	long wtime, wtry;
	int temp_now, code;
	struct { char date[12]; int code, hi, lo; } day[4];
	int ndays;

	/* música */
	char player[96], status[16], cover[512], title[200], artist[160];
	long long len, pos;
	long pos_at;
	bool has_playerctl;
	int music_wait;
	pixman_image_t *cover_img;
	int cover_px;

	/* notas */
	char note[NOTE_LINES][160];
	int nnotes, nmore;

	struct timespec m_weather, m_music, m_notes, m_conf;

	/* daemon */
	int last_min, hover;
	time_t next, soon;
	char outs[8][64];	/* monitores conectados al arrancar */
	int nouts;
	bool told;

	/* editor */
	int sel, drag, gx, gy;	/* agarre del arrastre */
	int guide_x, guide_y;
	bool moved, save;
} s;

static volatile sig_atomic_t got_usr1, got_term;
static void on_usr1(int sig) { (void)sig; got_usr1 = 1; }
static void on_term(int sig) { (void)sig; got_term = 1; }

/* ------------------------------------------------------------------ */
/* fuentes por tamaño                                                  */

static struct { int size10; char kind; struct fcft_font *f; } fonts[32];
static int nfonts;

/* kind: n normal, l ligera, b negrita */
static struct fcft_font *
font(int size10, char kind, int scale)
{
	size10 = size10 * scale / 100;
	for (int i = 0; i < nfonts; i++)
		if (fonts[i].size10 == size10 && fonts[i].kind == kind) return fonts[i].f;
	if (nfonts == (int)(sizeof fonts / sizeof *fonts)) {
		for (int i = 0; i < nfonts; i++) fcft_destroy(fonts[i].f);
		nfonts = 0;
	}
	char spec[300];
	const char *fam = conf_get("UI_FONT", "sans");
	const char *w = kind == 'l' ? ":weight=light" : kind == 'b' ? ":weight=demibold" : "";
	snprintf(spec, sizeof spec, "%s:size=%d.%d%s,Symbols Nerd Font:size=%d.%d", *fam ? fam : "sans",
		 size10 / 10, size10 % 10, w, size10 / 10, size10 % 10);
	struct fcft_font *f = ui_load_font(spec);
	fonts[nfonts].size10 = size10;
	fonts[nfonts].kind = kind;
	fonts[nfonts++].f = f;
	return f;
}

static void
drop_fonts(void)
{
	for (int i = 0; i < nfonts; i++) if (fonts[i].f) fcft_destroy(fonts[i].f);
	nfonts = 0;
}

/* ------------------------------------------------------------------ */
/* config                                                              */

static void
parse_pos(Widget *w, const char *v)
{
	char a[4];
	int x, y, sc, card;
	if (sscanf(v, "%3s %d %d %d %d", a, &x, &y, &sc, &card) != 5 ||
	    (a[0] != 't' && a[0] != 'b') || (a[1] != 'l' && a[1] != 'r')) return;
	w->bottom = a[0] == 'b';
	w->right = a[1] == 'r';
	w->ox = x;
	w->oy = y;
	w->scale = MAX(60, MIN(200, sc));
	w->card = card != 0;
}

/* la de cada widget, o la de todos si no tiene una propia */
static int
conf_clear(int i)
{
	char k[64];
	snprintf(k, sizeof k, "%s_TRANSPARENCY", info[i].key);
	const char *v = conf_get(k, "");
	return MAX(0, MIN(100, *v ? atoi(v) : conf_get_int("WIDGETS_TRANSPARENCY", 15)));
}

static void
load_conf(void)
{
	conf_load();
	for (int i = 0; i < W_N; i++) {
		s.w[i].clear = conf_clear(i);
		char k[64];
		snprintf(k, sizeof k, "%s_POS", info[i].key);
		s.w[i].on = conf_get_int(info[i].key, 1) != 0;
		parse_pos(&s.w[i], info[i].pos);
		parse_pos(&s.w[i], conf_get(k, ""));
		snprintf(k, sizeof k, "%s_OUTPUT", info[i].key);
		snprintf(s.w[i].out, sizeof s.w[i].out, "%s", conf_get(k, ""));
	}
	if (strcmp(s.city, conf_get("WEATHER_CITY", ""))) s.wtry = 0;
	snprintf(s.city, sizeof s.city, "%s", conf_get("WEATHER_CITY", ""));
}

static void
save_conf(void)
{
	for (int i = 0; i < W_N; i++) {
		Widget *w = &s.w[i];
		char k[64], v[64];
		if (w->on != (conf_get_int(info[i].key, 1) != 0)) conf_set(info[i].key, w->on ? "1" : "0");
		snprintf(k, sizeof k, "%s_POS", info[i].key);
		snprintf(v, sizeof v, "%c%c %d %d %d %d", w->bottom ? 'b' : 't', w->right ? 'r' : 'l',
			 w->ox, w->oy, w->scale, w->card);
		if (strcmp(conf_get(k, info[i].pos), v)) conf_set(k, v);
		if (w->clear != conf_clear(i)) {
			snprintf(k, sizeof k, "%s_TRANSPARENCY", info[i].key);
			snprintf(v, sizeof v, "%d", w->clear);
			conf_set(k, v);
		}
		/* con varios monitores cada widget recuerda el suyo. Si el suyo está
		 * desconectado y no lo moviste, se queda anotado para cuando vuelva. */
		if (nscr > 1 && (w->sent || !*w->out)) {
			snprintf(k, sizeof k, "%s_OUTPUT", info[i].key);
			if (strcmp(conf_get(k, ""), scr[w->scr].name)) conf_set(k, scr[w->scr].name);
		}
	}
}

/* true si el archivo cambió desde la última vez (o apareció / desapareció) */
static bool
changed(const char *path, struct timespec *last)
{
	struct stat st;
	struct timespec m = { 0, 1 };
	if (!stat(path, &st)) m = st.st_mtim;
	if (m.tv_sec == last->tv_sec && m.tv_nsec == last->tv_nsec) return false;
	*last = m;
	return true;
}

/* ------------------------------------------------------------------ */
/* datos                                                               */

static bool
load_system(void)
{
	int cpu = s.cpu, ram = s.ram, disk = s.disk, temp = -1;
	FILE *f = fopen("/proc/stat", "r");
	if (f) {
		unsigned long long v[8] = { 0 }, tot = 0;
		if (fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
			   v, v + 1, v + 2, v + 3, v + 4, v + 5, v + 6, v + 7) == 8) {
			for (int i = 0; i < 8; i++) tot += v[i];
			unsigned long long busy = tot - v[3] - v[4];
			if (tot > s.cpu_total && busy >= s.cpu_busy)
				cpu = (int)((busy - s.cpu_busy) * 100 / (tot - s.cpu_total));
			s.cpu_busy = busy;
			s.cpu_total = tot;
		}
		fclose(f);
	}
	if ((f = fopen("/proc/meminfo", "r"))) {
		char line[128];
		long tot = 0, avail = 0;
		while (fgets(line, sizeof line, f)) {
			if (sscanf(line, "MemTotal: %ld", &tot) == 1) continue;
			if (sscanf(line, "MemAvailable: %ld", &avail) == 1) break;
		}
		fclose(f);
		if (tot > 0) ram = (int)((tot - avail) * 100 / tot);
	}
	struct statvfs vf;
	if (!statvfs("/", &vf) && vf.f_blocks)
		disk = (int)(100 - (double)vf.f_bavail * 100 / vf.f_blocks);
	static char zone[96];		/* se busca una vez */
	static bool looked;
	if (!looked) {
		looked = true;
		ui_cpu_temp_path(zone, sizeof zone);
	}
	if (*zone && (f = fopen(zone, "r"))) {
		int v;
		if (fscanf(f, "%d", &v) == 1) temp = v / 1000;
		fclose(f);
	}
	bool ch = cpu != s.cpu || ram != s.ram || disk != s.disk || temp != s.temp;
	s.cpu = cpu; s.ram = ram; s.disk = disk; s.temp = temp;
	return ch;
}

static bool
load_weather(void)
{
	char p[600], line[256];
	snprintf(p, sizeof p, "%s/clima", s.dir);
	if (!changed(p, &s.m_weather)) return false;
	s.has_weather = false;
	s.ndays = 0;
	s.wtime = 0;
	FILE *f = fopen(p, "r");
	if (!f) return true;
	if (fgets(line, sizeof line, f)) {
		line[strcspn(line, "\n")] = 0;
		snprintf(s.place, sizeof s.place, "%.150s", line);
	}
	double t;
	int day;
	if (fgets(line, sizeof line, f) && sscanf(line, "%ld %lf %d %d", &s.wtime, &t, &s.code, &day) == 4) {
		s.temp_now = (int)lround(t);
		s.is_day = day;
		s.has_weather = true;
	}
	while (s.ndays < 4 && fgets(line, sizeof line, f)) {
		double hi, lo;
		if (sscanf(line, "%11s %d %lf %lf", s.day[s.ndays].date, &s.day[s.ndays].code, &hi, &lo) != 4) break;
		s.day[s.ndays].hi = (int)lround(hi);
		s.day[s.ndays].lo = (int)lround(lo);
		s.ndays++;
	}
	fclose(f);
	return true;
}

static void
get_line(FILE *f, char *out, size_t cap)
{
	char *l = NULL;
	size_t n = 0;
	*out = 0;
	if (getline(&l, &n, f) > 0) {
		l[strcspn(l, "\r\n")] = 0;
		snprintf(out, cap, "%s", l);
		/* no cortar un carácter utf-8 a la mitad */
		size_t k = strlen(out);
		if (k == cap - 1) {
			while (k && ((unsigned char)out[k - 1] & 0xc0) == 0x80) k--;
			if (k) out[k - 1] = 0;
		}
	}
	free(l);
}

static bool
load_music(void)
{
	char p[600], n[32], old[512];
	snprintf(p, sizeof p, "%s/musica", s.dir);
	if (!changed(p, &s.m_music)) return false;
	snprintf(old, sizeof old, "%s", s.cover);
	*s.player = *s.status = *s.cover = *s.title = *s.artist = 0;
	s.len = s.pos = 0;
	FILE *f = fopen(p, "r");
	if (f) {
		get_line(f, s.player, sizeof s.player);
		get_line(f, s.status, sizeof s.status);
		get_line(f, n, sizeof n); s.len = atoll(n);
		get_line(f, n, sizeof n); s.pos = atoll(n);
		get_line(f, n, sizeof n); s.pos_at = atol(n);
		get_line(f, s.cover, sizeof s.cover);
		get_line(f, s.title, sizeof s.title);
		get_line(f, s.artist, sizeof s.artist);
		fclose(f);
	}
	if (strcmp(old, s.cover)) {
		if (s.cover_img) pixman_image_unref(s.cover_img);
		s.cover_img = NULL;
		s.cover_px = 0;
	}
	return true;
}

static bool
load_notes(void)
{
	if (!changed(s.notes, &s.m_notes)) return false;
	s.nnotes = s.nmore = 0;
	FILE *f = fopen(s.notes, "r");
	if (!f) return true;
	char line[160];
	while (!feof(f) && s.nnotes + s.nmore < 999) {
		get_line(f, line, sizeof line);
		for (char *c = line; *c; c++) if (*c == '\t') *c = ' ';
		if (!line[strspn(line, " ")]) continue;
		if (s.nnotes < NOTE_LINES) snprintf(s.note[s.nnotes++], sizeof s.note[0], "%s", line);
		else s.nmore++;
	}
	fclose(f);
	return true;
}

/* ------------------------------------------------------------------ */
/* dibujo. Cada widget pinta en su rect; k() escala medidas.           */

static int scale_now = 100;
static int k(int v) { return (v * scale_now + (v >= 0 ? 50 : -50)) / 100; }

static uint32_t alpha(uint32_t c, int a) { return (c & ~0xffu) | (uint32_t)a; }

static void
card(Ui *ui, Rect r, int clear)
{
	int a = 255 - clear * 255 / 100;
	ui_rect(ui, r, k(16), alpha(ui->th.bg, a));
	ui_border(ui, r, k(16), alpha(ui->th.accent, MIN(0x44, a)));
}

/* texto con sombra suave si no lleva tarjeta: se lee sobre cualquier fondo. Con un
 * tema claro el texto oscuro se pierde en los fondos, así que va claro con sombra oscura. */
static int
text(Ui *ui, struct fcft_font *f, int x, int y, const char *t, uint32_t c, int maxw, bool shadow)
{
	if (shadow) {
		int d = MAX(1, k(1));
		uint32_t sh = ui->th.bg;
		if (((ui->th.fg >> 24) + (ui->th.fg >> 16 & 0xff) + (ui->th.fg >> 8 & 0xff)) < 384) {
			sh = ui->th.fg;
			if (c == ui->th.fg || c == ui->th.dim) c = ui->th.bg | 0xff;
		}
		ui_text(ui, f, x + d, y + d, t, alpha(sh, 0x90), maxw);
	}
	return ui_text(ui, f, x, y, t, c, maxw);
}

static const char *days_long[] = { "domingo", "lunes", "martes", "miércoles", "jueves", "viernes", "sábado" };
static const char *days_short[] = { "dom", "lun", "mar", "mié", "jue", "vie", "sáb" };
static const char *months[] = { "enero", "febrero", "marzo", "abril", "mayo", "junio", "julio",
				"agosto", "septiembre", "octubre", "noviembre", "diciembre" };

static void
clock_strings(char *hh, char *mm, char *ap, char *date, size_t cap)
{
	struct tm tm;
	localtime_r(&s.now, &tm);
	bool h12 = strstr(conf_get("CLOCK_FMT", "%H:%M"), "%I") != NULL;
	strftime(hh, 8, h12 ? "%I" : "%H", &tm);
	strftime(mm, 8, "%M", &tm);
	snprintf(ap, 8, "%s", !h12 ? "" : tm.tm_hour < 12 ? "am" : "pm");
	snprintf(date, cap, "%s, %d de %s", days_long[tm.tm_wday], tm.tm_mday, months[tm.tm_mon]);
}

static void
draw_clock(Ui *ui, Rect r, bool has_card, bool shadow)
{
	char hh[8], mm[8], ap[8], date[64];
	clock_strings(hh, mm, ap, date, sizeof date);
	int pad = has_card ? k(20) : 0;
	struct fcft_font *f = font(1000, 'l', scale_now), *fd = font(200, 'n', scale_now);
	/* el alto de línea de una fuente grande trae mucho aire: se recorta */
	int y = r.y + (has_card ? k(8) : 0) - (f->ascent - k(118)), x = r.x + pad;
	x += text(ui, f, x, y, hh, ui->th.fg, 0, shadow);
	x += text(ui, f, x, y, ":", ui->th.accent, 0, shadow);
	x += text(ui, f, x, y, mm, ui->th.fg, 0, shadow);
	if (*ap) text(ui, fd, x + k(8), r.y + k(92), ap, ui->th.dim, 0, shadow);
	text(ui, fd, r.x + pad + k(2), r.y + k(156), date, ui->th.fg, 0, shadow);
}

static void
bar(Ui *ui, Rect r, int pct, uint32_t c)
{
	pct = MAX(0, MIN(100, pct));
	ui_rect(ui, r, r.h / 2, alpha(ui->th.accent, 0x33));
	r.w = r.w * pct / 100;
	if (r.w >= r.h) ui_rect(ui, r, r.h / 2, c);
}

static void
title(Ui *ui, Rect r, const char *t, const char *right)
{
	struct fcft_font *f = font(105, 'b', scale_now), *fs = font(90, 'n', scale_now);
	int w = ui_text(ui, f, r.x + k(20), r.y + k(18), t, ui->th.accent, 0);
	if (right && *right)
		ui_text_in(ui, fs, R(r.x + k(36) + w, r.y + k(16), r.w - w - k(56), k(20)), right, ui->th.dim, 1);
}

static void
draw_system(Ui *ui, Rect r)
{
	title(ui, r, "Sistema", NULL);
	const char *lab[] = { "CPU", "RAM", "Disco", "Temp" };
	int v[] = { s.cpu, s.ram, s.disk, s.temp }, hot[] = { 90, 90, 92, 85 };
	struct fcft_font *f = font(110, 'n', scale_now);
	for (int i = 0; i < 4; i++) {
		char b[16];
		int y = r.y + k(62 + i * 28);
		if (i == 3 && v[i] < 0) snprintf(b, sizeof b, "—");
		else snprintf(b, sizeof b, i == 3 ? "%d °C" : "%d%%", v[i]);
		ui_text_in(ui, f, R(r.x + k(20), y - k(14), k(64), k(28)), lab[i], ui->th.fg, -1);
		bar(ui, R(r.x + k(86), y - k(3), k(200), MAX(3, k(5))), v[i], v[i] >= hot[i] ? ui->th.warn : ui->th.accent);
		ui_text_in(ui, f, R(r.x + r.w - k(84), y - k(14), k(64), k(28)), b, ui->th.dim, 1);
	}
}

static const char *
weather_text(int c)
{
	switch (c) {
	case 0: return "Despejado";
	case 1: return "Casi despejado";
	case 2: return "Parcialmente nublado";
	case 3: return "Nublado";
	case 45: case 48: return "Niebla";
	case 51: case 53: case 55: return "Llovizna";
	case 56: case 57: case 66: case 67: return "Lluvia helada";
	case 61: return "Lluvia ligera";
	case 63: return "Lluvia";
	case 65: return "Lluvia fuerte";
	case 71: case 73: case 75: case 77: return "Nieve";
	case 80: case 81: return "Chubascos";
	case 82: return "Chubascos fuertes";
	case 85: case 86: return "Chubascos de nieve";
	case 95: case 97: return "Tormenta";
	case 96: case 99: return "Tormenta con granizo";
	}
	return "Clima";
}

static void
weather_icon(Ui *ui, int x, int y, int c, bool day)
{
	const Theme *t = &ui->th;
	bool rain = (c >= 51 && c <= 67) || (c >= 80 && c <= 82), snow = (c >= 71 && c <= 77) || c == 85 || c == 86;
	bool storm = c >= 95, fog = c == 45 || c == 48, cloud = c >= 2;
	if (c <= 2) {
		Rect sun = c == 2 ? R(x + k(16), y, k(24), k(24)) : R(x + k(6), y + k(4), k(30), k(30));
		ui_rect(ui, sun, sun.w / 2, t->accent);
		if (!day)	/* luna: un mordisco del color de la tarjeta */
			ui_rect(ui, R(sun.x + sun.w / 3, sun.y - sun.w / 8, sun.w * 5 / 6, sun.w * 5 / 6), sun.w / 2, t->bg | 0xff);
	}
	if (cloud) {
		int cy = y + ((rain || snow || storm || fog) ? k(4) : k(12));
		uint32_t col = t->fg | 0xff;
		ui_rect(ui, R(x + k(8), cy, k(22), k(22)), k(11), col);
		ui_rect(ui, R(x, cy + k(7), k(18), k(17)), k(8), col);
		ui_rect(ui, R(x + k(20), cy + k(6), k(20), k(18)), k(9), col);
		ui_rect(ui, R(x + k(8), cy + k(12), k(24), k(12)), k(3), col);
		for (int i = 0; i < 3; i++) {
			int dx = x + k(9 + i * 11), dy = cy + k(28);
			if (storm && i == 1) ui_rect(ui, R(dx - k(1), dy - k(2), k(5), k(12)), 1, t->warn);
			else if (rain || storm) ui_rect(ui, R(dx, dy, MAX(2, k(3)), k(8)), k(1), t->accent);
			else if (snow) ui_rect(ui, R(dx, dy + k(i % 2 ? 4 : 0), k(5), k(5)), k(2), col);
		}
		if (fog) for (int i = 0; i < 2; i++) ui_rect(ui, R(x + k(2 + i * 4), cy + k(28 + i * 6), k(32), MAX(2, k(3))), k(1), t->dim);
	}
}

static void
draw_weather(Ui *ui, Rect r)
{
	struct fcft_font *f = font(110, 'n', scale_now);
	char right[200] = "";
	if (s.has_weather) {
		long age = (long)s.now - s.wtime;
		snprintf(right, sizeof right, "%.*s", (int)strcspn(s.place, ","), s.place);
		if (age > 3 * 3600) {	/* sin conexión hace rato: que se note */
			size_t l = strlen(right);
			if (age < 48 * 3600) snprintf(right + l, sizeof right - l, "  ·  hace %ld h", age / 3600);
			else snprintf(right + l, sizeof right - l, "  ·  hace %ld días", age / 86400);
		}
	}
	title(ui, r, "Clima", right);
	if (!*s.city || !s.has_weather) {
		Rect b = R(r.x + k(20), r.y + k(60), r.w - k(40), k(28));
		ui_text_in(ui, f, b, *s.city ? "Buscando el clima…" : "Falta tu ciudad", ui->th.fg, 0);
		b.y += k(28);
		ui_text_in(ui, font(95, 'n', scale_now), b, *s.city ? s.city : "Ajustes > Complementos > Ubicación", ui->th.dim, 0);
		return;
	}
	weather_icon(ui, r.x + k(26), r.y + k(56), s.code, s.is_day);
	char b[48];
	snprintf(b, sizeof b, "%d°", s.temp_now);
	int w = ui_text(ui, font(330, 'l', scale_now), r.x + k(90), r.y + k(48), b, ui->th.fg, 0);
	/* descripción en una o dos líneas */
	const char *d = weather_text(s.code), *sp = strchr(d, ' ');
	int dx = r.x + k(90) + w + k(18), dw = r.x + r.w - k(16) - dx;
	if (ui_text_width(f, d) > dw && sp) {
		snprintf(b, sizeof b, "%.*s", (int)(sp - d), d);
		ui_text(ui, f, dx, r.y + k(56), b, ui->th.dim, dw);
		ui_text(ui, f, dx, r.y + k(75), sp + 1, ui->th.dim, dw);
	} else ui_text(ui, f, dx, r.y + k(66), d, ui->th.dim, dw);

	ui_rect(ui, R(r.x + k(20), r.y + k(116), r.w - k(40), 1), 0, alpha(ui->th.accent, 0x33));
	/* los tres días que siguen a hoy, aunque el archivo sea de ayer */
	char today[24];
	struct tm tm;
	localtime_r(&s.now, &tm);
	strftime(today, sizeof today, "%Y-%m-%d", &tm);
	int col = 0, cw = (r.w - k(40)) / 3;
	for (int i = 0; i < s.ndays && col < 3; i++) {
		struct tm dt = { 0 };
		if (strcmp(s.day[i].date, today) <= 0) continue;
		if (sscanf(s.day[i].date, "%d-%d-%d", &dt.tm_year, &dt.tm_mon, &dt.tm_mday) != 3) continue;
		dt.tm_year -= 1900; dt.tm_mon--; dt.tm_hour = 12; dt.tm_isdst = -1;
		mktime(&dt);
		Rect c = R(r.x + k(20) + col * cw, r.y + k(127), cw, k(22));
		ui_text_in(ui, f, c, days_short[dt.tm_wday], ui->th.dim, 0);
		snprintf(b, sizeof b, "%d° / %d°", s.day[i].hi, s.day[i].lo);
		c.y += k(22);
		ui_text_in(ui, f, c, b, ui->th.fg, 0);
		col++;
	}
}

static int
cal_weeks(int *first, int *ndays, struct tm *now)
{
	localtime_r(&s.now, now);
	struct tm a = { .tm_year = now->tm_year, .tm_mon = now->tm_mon, .tm_mday = 1, .tm_hour = 12, .tm_isdst = -1 };
	mktime(&a);
	*first = (a.tm_wday + 6) % 7;	/* lunes = 0 */
	struct tm e = { .tm_year = now->tm_year, .tm_mon = now->tm_mon + 1, .tm_mday = 0, .tm_hour = 12, .tm_isdst = -1 };
	mktime(&e);
	*ndays = e.tm_mday;
	return (*first + *ndays + 6) / 7;
}

static void
draw_calendar(Ui *ui, Rect r)
{
	int first, nd;
	struct tm now;
	cal_weeks(&first, &nd, &now);
	char b[64];
	snprintf(b, sizeof b, "%s %d", months[now.tm_mon], now.tm_year + 1900);
	b[0] = (char)(b[0] - 'a' + 'A');
	title(ui, r, b, NULL);
	struct fcft_font *f = font(110, 'n', scale_now), *fb = font(110, 'b', scale_now);
	static const char *wd[] = { "L", "M", "X", "J", "V", "S", "D" };
	int cw = (r.w - k(40)) / 7;
	for (int i = 0; i < 7; i++)
		ui_text_in(ui, f, R(r.x + k(20) + i * cw, r.y + k(46), cw, k(30)), wd[i], ui->th.dim, 0);
	for (int d = 1; d <= nd; d++) {
		int c = first + d - 1;
		Rect q = R(r.x + k(20) + (c % 7) * cw, r.y + k(78 + (c / 7) * 32), cw, k(30));
		bool today = d == now.tm_mday;
		if (today) ui_rect(ui, R(q.x + (cw - k(32)) / 2, q.y + k(2), k(32), k(26)), k(7), ui->th.accent);
		snprintf(b, sizeof b, "%d", d);
		ui_text_in(ui, today ? fb : f, q, b, today ? ui->th.accent_fg : ui->th.fg, 0);
	}
}

static Rect
music_btn(Rect r, int i) { return R(r.x + r.w - k(120) + i * k(34), r.y + k(48), k(34), k(34)); }

static int
music_pct(void)
{
	if (s.len <= 0) return 0;
	long long p = s.pos + (!strcmp(s.status, "Playing") ? ((long long)s.now - s.pos_at) * 1000000LL : 0);
	return (int)MAX(0, MIN(100, p * 100 / s.len));
}

static void
round_corners(pixman_image_t *img, int rad)
{
	int w = pixman_image_get_width(img), h = pixman_image_get_height(img), st = pixman_image_get_stride(img) / 4;
	uint32_t *px = pixman_image_get_data(img);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			float dx = x < rad ? rad - x - 0.5f : x >= w - rad ? x + 0.5f - (w - rad) : 0;
			float dy = y < rad ? rad - y - 0.5f : y >= h - rad ? y + 0.5f - (h - rad) : 0;
			if (dx <= 0 || dy <= 0) continue;
			float c = rad + 0.5f - sqrtf(dx * dx + dy * dy);
			c = c < 0 ? 0 : c > 1 ? 1 : c;
			uint32_t p = px[y * st + x], o = 0;
			for (int sh = 0; sh < 32; sh += 8) o |= (uint32_t)(((p >> sh) & 0xff) * c) << sh;
			px[y * st + x] = o;
		}
}

static void
draw_music(Ui *ui, Rect r)
{
	Rect cv = R(r.x + k(20), r.y + k(19), k(92), k(92));
	bool any = *s.title || *s.player;
	if (*s.cover && s.cover_px != cv.w) {
		if (s.cover_img) pixman_image_unref(s.cover_img);
		struct stat st;
		s.cover_img = !stat(s.cover, &st) && S_ISREG(st.st_mode) && st.st_size > 0 ? ui_load_image(s.cover, cv.w, cv.w) : NULL;
		if (s.cover_img) round_corners(s.cover_img, k(12));
		s.cover_px = cv.w;
		malloc_trim(0);
	}
	if (s.cover_img) ui_image(ui, s.cover_img, cv);
	else {
		ui_rect(ui, cv, k(12), alpha(ui->th.accent, any ? 0xff : 0x33));
		ui_text_in(ui, font(260, 'n', scale_now), cv, "\U000f075a", any ? ui->th.accent_fg : ui->th.accent, 0);
	}
	int x = r.x + k(130), w = r.w - k(130) - k(130);
	if (!any) {
		ui_text(ui, font(125, 'n', scale_now), x, r.y + k(40), s.has_playerctl ? "Nada sonando" : "Falta playerctl",
			ui->th.fg, r.w - k(150));
		ui_text(ui, font(105, 'n', scale_now), x, r.y + k(66), s.has_playerctl ? "Aquí sale tu música" : "media-sound/playerctl",
			ui->th.dim, r.w - k(150));
		return;
	}
	ui_text(ui, font(135, 'n', scale_now), x, r.y + k(33), *s.title ? s.title : s.player, ui->th.fg, w);
	ui_text(ui, font(110, 'n', scale_now), x, r.y + k(60), s.artist, ui->th.dim, w);
	if (s.len > 0) bar(ui, R(x, r.y + k(93), w, MAX(3, k(5))), music_pct(), ui->th.accent);
	const char *g[] = { "\U000f04ae", !strcmp(s.status, "Playing") ? "\U000f03e4" : "\U000f040a", "\U000f04ad" };
	for (int i = 0; i < 3; i++) {
		Rect b = music_btn(r, i);
		if (s.hover == i + 1) ui_rect(ui, b, k(9), alpha(ui->th.accent, 0x44));
		ui_text_in(ui, font(160, 'n', scale_now), b, g[i], ui->th.fg, 0);
	}
}

static void
draw_notes(Ui *ui, Rect r)
{
	char more[32] = "";
	if (s.nmore) snprintf(more, sizeof more, "+%d", s.nmore);
	title(ui, r, "Notas", more);
	struct fcft_font *f = font(110, 'n', scale_now);
	if (s.hover == 10) ui_border(ui, r, k(16), alpha(ui->th.accent, 0x99));
	if (!s.nnotes) ui_text(ui, f, r.x + k(20), r.y + k(50), "Clic para escribir", ui->th.dim, r.w - k(40));
	for (int i = 0; i < s.nnotes; i++)
		ui_text(ui, f, r.x + k(20), r.y + k(50 + i * 24), s.note[i], ui->th.fg, r.w - k(40));
}

static void
widget_size(int i, int *w, int *h)
{
	scale_now = s.w[i].scale;
	switch (i) {
	case W_CLOCK: {
		char hh[8], mm[8], ap[8], date[64], t[24];
		clock_strings(hh, mm, ap, date, sizeof date);
		int pad = s.w[i].card ? k(40) : 0;
		/* ancho fijo con dígitos anchos: no baila cada minuto */
		snprintf(t, sizeof t, "00:00");
		*w = ui_text_width(font(1000, 'l', scale_now), t);
		if (*ap) *w += k(44);
		*w = MAX(*w, ui_text_width(font(200, 'n', scale_now), date) + k(4)) + pad;
		*h = k(s.w[i].card ? 206 : 194);
		break;
	}
	case W_SYSTEM: *w = k(370); *h = k(179); break;
	case W_WEATHER: *w = k(370); *h = k(189); break;
	case W_CALENDAR: {
		int a, b;
		struct tm tm;
		*w = k(370);
		*h = k(94 + 32 * cal_weeks(&a, &b, &tm));
		break;
	}
	case W_MUSIC: *w = k(430); *h = k(130); break;
	default: *w = k(330); *h = k(58 + 24 * MAX(3, s.nnotes)); break;
	}
}

static void
layout(Ui *ui)
{
	int me = (int)(screen_of(ui) - scr);
	for (int i = 0; i < W_N; i++) {
		Widget *w = &s.w[i];
		if (w->on && w->scr != me) continue;
		if (!w->on) { w->r = R(0, 0, 0, 0); continue; }
		int ww, hh;
		widget_size(i, &ww, &hh);
		int x = w->right ? ui->w - w->ox - ww : w->ox, y = w->bottom ? ui->h - w->oy - hh : w->oy;
		x = MAX(0, MIN(x, ui->w - ww));
		y = MAX(0, MIN(y, ui->h - hh));
		w->r = R(x, y, ww, hh);
	}
}

static void
draw(Ui *ui, int i)
{
	Widget *w = &s.w[i];
	if (!w->on || &scr[w->scr] != screen_of(ui)) return;
	scale_now = w->scale;
	if (w->card) card(ui, w->r, w->clear);
	/* con poco fondo, o sin él, el texto lleva sombra para que se lea sobre la imagen */
	bool solid = w->card && w->clear <= 50;
	if (!solid && i != W_CLOCK) ui->shadow = alpha(ui->th.bg, 0x90);
	switch (i) {
	case W_CLOCK: draw_clock(ui, w->r, w->card, !solid); break;
	case W_SYSTEM: draw_system(ui, w->r); break;
	case W_WEATHER: draw_weather(ui, w->r); break;
	case W_CALENDAR: draw_calendar(ui, w->r); break;
	case W_MUSIC: draw_music(ui, w->r); break;
	case W_NOTES: draw_notes(ui, w->r); break;
	}
	ui->shadow = 0;
}

/* ------------------------------------------------------------------ */
/* daemon                                                              */

static bool
any_on(void)
{
	if (!conf_get_int("WIDGETS", 1)) return false;
	for (int i = 0; i < W_N; i++) if (s.w[i].on) return true;
	return false;
}

/* qué botón hay bajo el ratón: 1..3 música, 10 notas */
static int
hit(void)
{
	Widget *m = &s.w[W_MUSIC], *n = &s.w[W_NOTES];
	if (m->on && *s.player) {
		scale_now = m->scale;
		for (int i = 0; i < 3; i++) if (ui_hover(&scr[m->scr].ui, music_btn(m->r, i))) return i + 1;
	}
	return n->on && ui_hover(&scr[n->scr].ui, n->r) ? 10 : 0;
}

static void
shq(char *out, size_t cap, const char *in)
{
	size_t o = 0;
	out[o++] = '\'';
	for (; *in && o + 6 < cap; in++) {
		if (*in == '\'') { memcpy(out + o, "'\\''", 4); o += 4; }
		else out[o++] = *in;
	}
	out[o++] = '\'';
	out[o] = 0;
}

static void
click(int h)
{
	char q[1200], cmd[1400];
	if (h == 10) {
		int fd = open(s.notes, O_CREAT | O_WRONLY | O_CLOEXEC, 0644);
		if (fd >= 0) close(fd);
		shq(q, sizeof q, s.notes);
		snprintf(cmd, sizeof cmd, "exec vanta-open editor %s", q);
		ui_spawn(cmd);
	} else if (h) {
		static const char *c[] = { "previous", "play-pause", "next" };
		shq(q, sizeof q, s.player);
		snprintf(cmd, sizeof cmd, "exec vanta-widget-music %s %s", c[h - 1], q);
		ui_spawn(cmd);
		s.soon = time(NULL) + 1;
	}
}

static void
daemon_frame(Ui *ui, void *data)
{
	(void)data;
	layout(ui);
	Rect in[4];
	int n = 0;
	int me = (int)(screen_of(ui) - scr);
	if (s.w[W_MUSIC].on && s.w[W_MUSIC].scr == me && *s.player) {
		scale_now = s.w[W_MUSIC].scale;
		for (int i = 0; i < 3; i++) in[n++] = music_btn(s.w[W_MUSIC].r, i);
	}
	if (s.w[W_NOTES].on && s.w[W_NOTES].scr == me) in[n++] = s.w[W_NOTES].r;
	ui_input_rects(ui, in, n);	/* el resto del escritorio no recibe clics */
	for (int i = 0; i < W_N; i++) draw(ui, i);
}

static void
refresh(int i)
{
	Ui *ui = &scr[s.w[i].scr].ui;
	/* si cambia de tamaño (notas, mes de 6 semanas) hay que repintar también lo viejo */
	Rect old = s.w[i].r;
	layout(ui);
	Rect r = s.w[i].r;
	if (memcmp(&old, &r, sizeof r)) ui_damage(ui, old);
	ui_damage(ui, r);
}

static const char *
pid_path(bool edit)
{
	static char p[512];
	const char *rt = getenv("XDG_RUNTIME_DIR");
	if (rt && *rt) snprintf(p, sizeof p, "%s/vanta-widgets%s.pid", rt, edit ? "-edit" : "");
	else snprintf(p, sizeof p, "%s/.pid%s", s.dir, edit ? "-edit" : "");
	return p;
}

static const char *
where_path(void)
{
	static char p[512];
	const char *rt = getenv("XDG_RUNTIME_DIR");
	snprintf(p, sizeof p, "%s/vanta-widgets.output", rt && *rt ? rt : s.dir);
	return p;
}

static void
restart(void)	/* main vuelve a empezar con los monitores que haya */
{
	scr[0].ui.closed = true;
	ui_quit(&scr[0].ui);
}

/* cada widget en su monitor; true si todos caben en las ventanas que ya hay */
static bool
connected(const char *name)
{
	for (int i = 0; i < s.nouts; i++) if (*name && !strcmp(s.outs[i], name)) return true;
	return false;
}

static bool
assign(bool create)
{
	const char *def = conf_get("WIDGETS_OUTPUT", "");
	if (!connected(def)) def = "";
	bool used[MAX_SCR] = { false };
	for (int i = 0; i < W_N; i++) {
		Widget *w = &s.w[i];
		if (!w->on && !s.edit) continue;
		const char *want = connected(w->out) ? w->out : def;
		int k = 0;
		while (k < nscr && strcmp(scr[k].name, want)) k++;
		if (k == nscr) {
			if (!create || nscr == MAX_SCR) { if (!create) return false; k = 0; }
			else snprintf(scr[nscr++].name, sizeof scr[0].name, "%s", want);
		}
		w->scr = k;
		used[k] = true;
	}
	for (int i = 0; i < nscr; i++) if (!used[i] && !s.edit) return false;	/* sobra una ventana */
	return true;
}

static int
daemon_idle(Ui *u0, void *data)
{
	(void)data;
	if (got_term) { ui_quit(u0); return 0; }
	s.now = time(NULL);
	if (got_usr1) { got_usr1 = 0; s.next = 0; s.m_conf.tv_nsec = -1; }

	int h = hit();
	bool clicked = false, waiting = true;
	for (int i = 0; i < nscr; i++) {
		clicked |= scr[i].ui.clicked;
		scr[i].ui.clicked = false;
		waiting &= ui_waiting(&scr[i].ui);
	}
	if (clicked) click(h);
	if (h != s.hover) {
		int o = s.hover;
		s.hover = h;
		if ((o && o < 10) || (h && h < 10)) refresh(W_MUSIC);
		if (o == 10 || h == 10) refresh(W_NOTES);
	}

	/* todo tapado o pantallas apagadas: nada que hacer */
	if (s.next && waiting) return -1;
	if (s.now < s.next && !(s.soon && s.now >= s.soon)) {
		time_t t = s.soon ? MIN(s.soon, s.next) : s.next;
		return (int)(t - s.now) * 1000;
	}
	bool full = !s.next;
	s.soon = 0;

	if (changed(conf_path(), &s.m_conf)) {
		char *fam = strdup(conf_get("UI_FONT", "sans"));
		load_conf();
		for (int i = 0; i < nscr; i++) ui_theme_reload(&scr[i].ui);
		if (strcmp(fam, conf_get("UI_FONT", "sans"))) drop_fonts();
		free(fam);
		if (!any_on()) { ui_quit(u0); return 0; }
		if (!assign(false)) { restart(); return 0; }
		full = true;
	}
	/* se conectó un monitor donde va algún widget */
	for (int i = 0; ui_output_name(u0, i); i++) {
		const char *n = ui_output_name(u0, i);
		if (!*n || connected(n)) continue;
		bool wanted = !strcmp(conf_get("WIDGETS_OUTPUT", ""), n);
		for (int j = 0; j < W_N; j++) wanted |= s.w[j].on && !strcmp(s.w[j].out, n);
		if (wanted) { restart(); return 0; }
	}
	/* deja anotado en qué monitor cayó lo que no tiene uno fijo (lo lee el editor) */
	for (int i = 0; i < nscr && !s.told; i++)
		if (!*scr[i].name && ui_output(&scr[i].ui)) {
			FILE *f = fopen(where_path(), "w");
			if (f) { fprintf(f, "%s\n", ui_output(&scr[i].ui)); fclose(f); }
			s.told = true;
		}

	if (s.w[W_SYSTEM].on && load_system() && !full) refresh(W_SYSTEM);
	if (s.w[W_NOTES].on && load_notes() && !full) refresh(W_NOTES);
	if (s.w[W_WEATHER].on) {
		if (load_weather() && !full) refresh(W_WEATHER);
		if (*s.city && s.now - s.wtime > WEATHER_AGE && s.now - s.wtry > WEATHER_RETRY) {
			s.wtry = s.now;
			ui_spawn("exec vanta-weather update >/dev/null 2>&1");
		}
	}
	if (s.w[W_MUSIC].on) {
		bool playing = !strcmp(s.status, "Playing");
		if ((load_music() || playing) && !full) refresh(W_MUSIC);
		/* sonando: cada 5 s; en silencio: cada 15 */
		if (s.has_playerctl && --s.music_wait <= 0) {
			s.music_wait = !strcmp(s.status, "Playing") ? 1 : 3;
			ui_spawn("exec vanta-widget-music");
		}
	}
	int min = (int)(s.now / 60);
	if (min != s.last_min) {
		bool newday = false;
		static int yday = -1;
		struct tm tm;
		localtime_r(&s.now, &tm);
		if (tm.tm_yday != yday) { newday = yday >= 0; yday = tm.tm_yday; }
		s.last_min = min;
		if (newday) full = true;
		else if (s.w[W_CLOCK].on && !full) refresh(W_CLOCK);
	}
	if (full) {
		for (int i = 0; i < nscr; i++) ui_damage(&scr[i].ui, R(0, 0, scr[i].ui.w, scr[i].ui.h));
	}
	/* siguiente vuelta: en 5 s, o justo al cambiar el minuto */
	s.next = s.now + TICK;
	if (s.next / 60 != s.now / 60) s.next = (s.now / 60 + 1) * 60;
	return (int)(s.next - s.now) * 1000;
}

/* ------------------------------------------------------------------ */
/* editor                                                              */

static void
set_pos(Ui *ui, Widget *w, int x, int y)
{
	x = MAX(0, MIN(x, ui->w - w->r.w));
	y = MAX(0, MIN(y, ui->h - w->r.h));
	w->right = x + w->r.w / 2 > ui->w / 2;
	w->bottom = y + w->r.h / 2 > ui->h / 2;
	w->ox = w->right ? ui->w - x - w->r.w : x;
	w->oy = w->bottom ? ui->h - y - w->r.h : y;
	w->r.x = x;
	w->r.y = y;
}

/* imán: pega el borde o el centro a otro widget, al centro de la pantalla o al
 * margen (36 px) si queda a menos de 8 px. Devuelve la posición y la guía. */
static int
snap(int v, int size, int total, int self, bool vertical, int *guide)
{
	int best = 9, out = v;
	*guide = -1;
	int t[4 + 2 * W_N], n = 0;
	t[n++] = 36;
	t[n++] = total - 36;
	for (int i = 0; i < W_N; i++) {
		if (i == self || !s.w[i].on || s.w[i].scr != s.w[self].scr) continue;
		Rect r = s.w[i].r;
		t[n++] = vertical ? r.y : r.x;
		t[n++] = vertical ? r.y + r.h : r.x + r.w;
	}
	for (int i = 0; i < n; i++)
		for (int e = 0; e < 2; e++) {
			int d = abs(v + (e ? size : 0) - t[i]);
			if (d < best) { best = d; out = t[i] - (e ? size : 0); *guide = t[i]; }
		}
	int d = abs(v + size / 2 - total / 2);
	if (d < best) { out = total / 2 - size / 2; *guide = total / 2; }
	return out;
}

static void
redraw_all(void)
{
	for (int i = 0; i < nscr; i++) scr[i].ui.dirty = true;
}

/* pasa un widget a otro monitor */
static void
send_to(int i, int k)
{
	if (s.w[i].scr == k) return;
	s.w[i].scr = k;
	s.w[i].sent = true;
	redraw_all();
}

static void
reset_layout(int k)
{
	for (int i = 0; i < W_N; i++) {
		s.w[i].on = true;
		parse_pos(&s.w[i], info[i].pos);
		send_to(i, k);
		s.w[i].clear = MAX(0, MIN(100, conf_get_int("WIDGETS_TRANSPARENCY", 15)));
	}
	s.sel = -1;
	redraw_all();
}

static void
edit_panel(Ui *ui)
{
	const Theme *t = &ui->th;
	Screen *sc = screen_of(ui);
	int hidden = 0, cw = 0, me = (int)(sc - scr);
	for (int i = 0; i < W_N; i++) if (!s.w[i].on) { hidden++; cw += ui_text_width(ui->font, info[i].name) + 52; }
	int bw = nscr > 1 ? 120 : 0;
	Rect p = R(0, 18, 24 + 210 + bw + 120 + 100 + 100 + 40, hidden ? 104 : 58);
	if (hidden && cw + 110 > p.w) p.w = cw + 110;
	p.x = (ui->w - p.w) / 2;
	sc->panel = p;
	ui_rect(ui, p, 14, t->bg | 0xff);
	ui_border(ui, p, 14, alpha(t->accent, 0x88));
	int tw = ui_text(ui, ui->font, p.x + 20, p.y + 12 + (34 - ui->font->height) / 2, "Editar widgets", t->fg, 0);
	if (nscr > 1) ui_text_in(ui, ui->font_small, R(p.x + 32 + tw, p.y + 12, 100, 34), sc->name, t->dim, -1);
	int x = p.x + p.w - 16 - 100;
	if (ui_button(ui, R(x, p.y + 12, 100, 34), "Guardar", true)) { s.save = true; ui_quit(ui); }
	x -= 108;
	if (ui_button(ui, R(x, p.y + 12, 100, 34), "Cancelar", false)) ui_quit(ui);
	x -= 128;
	if (ui_button(ui, R(x, p.y + 12, 120, 34), "Restablecer", false)) reset_layout(me);
	if (nscr > 1) {
		x -= 120;
		if (ui_button(ui, R(x, p.y + 12, 112, 34), "Todos aquí", false))
			for (int i = 0; i < W_N; i++) send_to(i, me);
	}
	if (!hidden) return;
	ui_text_in(ui, ui->font_small, R(p.x + 20, p.y + 58, 60, 32), "Agregar:", t->dim, -1);
	x = p.x + 90;
	for (int i = 0; i < W_N; i++) {
		if (s.w[i].on) continue;
		char b[48];
		snprintf(b, sizeof b, "+ %s", info[i].name);
		int w = ui_text_width(ui->font, b) + 24;
		if (ui_button(ui, R(x, p.y + 58, w, 32), b, false)) {
			s.w[i].on = true;
			send_to(i, me);		/* aparece en el monitor donde le diste clic */
			s.sel = i;
			redraw_all();
		}
		x += w + 8;
	}
}

/* barra del widget elegido: tamaño, tarjeta, monitor, quitar */
static void
edit_tool(Ui *ui)
{
	Screen *sc = screen_of(ui);
	sc->tool = R(0, 0, 0, 0);
	if (s.sel < 0 || !s.w[s.sel].on || s.moved || &scr[s.w[s.sel].scr] != sc) return;
	Widget *w = &s.w[s.sel];
	const Theme *t = &ui->th;
	/* con dos monitores o más, botón para mandarlo al siguiente */
	int to = (w->scr + 1) % nscr, bw = 0;
	char dest[80];
	snprintf(dest, sizeof dest, "A %s", scr[to].name);
	if (nscr > 1) bw = ui_text_width(ui->font, dest) + 24;
	Rect p = R(0, w->r.y + w->r.h + 10, (w->card ? 702 : 392) + (bw ? bw + 8 : 0), 50);
	p.x = w->r.x + (w->r.w - p.w) / 2;
	if (p.y + p.h > ui->h - 8) p.y = w->r.y - p.h - 10;
	if (p.y < 8) p.y = w->r.y + 8;		/* widget tan alto como la pantalla */
	p.x = MAX(8, MIN(p.x, ui->w - p.w - 8));
	sc->tool = p;
	ui_rect(ui, p, 12, t->bg | 0xff);
	ui_border(ui, p, 12, alpha(t->accent, 0x88));
	int y = p.y + 9, x = p.x + 10, old = w->scale;
	if (ui_button(ui, R(x, y, 32, 32), "−", false)) w->scale = MAX(60, w->scale - 10);
	char b[16];
	snprintf(b, sizeof b, "%d%%", w->scale);
	ui_text_in(ui, ui->font, R(x + 32, y, 56, 32), b, t->fg, 0);
	if (ui_button(ui, R(x + 88, y, 32, 32), "+", false)) w->scale = MIN(200, w->scale + 10);
	if (w->scale != old) ui->dirty = true;
	ui_text_in(ui, ui->font, R(x + 136, y, 60, 32), "Tarjeta", t->fg, -1);
	if (ui_toggle(ui, R(x + 192, y, 60, 32), &w->card)) ui->dirty = true;
	if (w->card) {
		int v = w->clear;
		ui_text_in(ui, ui->font, R(x + 268, y, 100, 32), "Transparencia", t->fg, -1);
		ui_slider(ui, R(x + 374, y, 130, 32), &v, 0, 100);
		v = (v + 2) / 5 * 5;
		if (v != w->clear) { w->clear = v; ui->dirty = true; }
		snprintf(b, sizeof b, "%d%%", v);
		ui_text_in(ui, ui->font, R(x + 518, y, 50, 32), b, t->fg, 1);
	}
	if (bw && ui_button(ui, R(p.x + p.w - 108 - bw, y, bw, 32), dest, false)) send_to(s.sel, to);
	if (ui_button(ui, R(p.x + p.w - 100, y, 90, 32), "Quitar", false)) { w->on = false; s.sel = -1; redraw_all(); }
}

static void
edit_frame(Ui *ui, void *data)
{
	(void)data;
	const Theme *t = &ui->th;
	s.now = time(NULL);
	Screen *sc = screen_of(ui);
	int me = (int)(sc - scr);
	sc->drawn = true;
	if (sc->wall) ui_image(ui, sc->wall, R(0, 0, ui->w, ui->h));
	else ui_rect(ui, R(0, 0, ui->w, ui->h), 0, t->bg | 0xff);
	layout(ui);

	if (s.sel >= 0 && s.w[s.sel].on) {
		Widget *w = &s.w[s.sel];
		int st = ui->mods & UI_MOD_SHIFT ? 1 : 8, dx = 0, dy = 0;
		if (ui->key == XKB_KEY_Left) dx = -st;
		else if (ui->key == XKB_KEY_Right) dx = st;
		else if (ui->key == XKB_KEY_Up) dy = -st;
		else if (ui->key == XKB_KEY_Down) dy = st;
		else if (ui->key == XKB_KEY_Delete || ui->key == XKB_KEY_BackSpace) { w->on = false; s.sel = -1; }
		if (dx || dy) set_pos(&scr[w->scr].ui, w, w->r.x + dx, w->r.y + dy);
		if (ui->key) redraw_all();	/* el teclado llega a un solo monitor */
	}
	if (ui->key == XKB_KEY_Escape) { ui_quit(ui); return; }
	if (ui->key == XKB_KEY_Return || ui->key == XKB_KEY_KP_Enter) { s.save = true; ui_quit(ui); return; }

	/* ratón: los paneles van primero, luego el widget de más arriba */
	bool on_ui = ui_hover(ui, sc->panel) || ui_hover(ui, sc->tool);
	bool press = (ui->mdown && !sc->was_down) || (ui->clicked && !sc->was_down);
	int over = -1, old_sel = s.sel;
	for (int i = 0; i < W_N; i++) if (s.w[i].on && s.w[i].scr == me && ui_hover(ui, s.w[i].r)) over = i;
	if (press && !on_ui) {
		s.sel = s.drag = over;
		if (over >= 0) { s.gx = ui->mx - s.w[over].r.x; s.gy = ui->my - s.w[over].r.y; }
		if (s.sel != old_sel) redraw_all();
	}
	if (ui->mdown || ui->clicked || sc->was_down) s.guide_x = s.guide_y = -1;
	/* al soltar sobre otro monitor llega junto "el ratón salió" (-1,-1): esa no es una posición */
	bool left = ui->mx == -1 && ui->my == -1;
	if (s.drag >= 0 && s.w[s.drag].on && !left && (ui->mdown || ui->clicked)) {
		/* mientras arrastras, el ratón sigue llegando a este monitor aunque ya
		 * esté sobre otro: se busca en cuál cae y el widget se pasa ahí */
		Widget *w = &s.w[s.drag];
		int gx = sc->pos.x + ui->mx, gy = sc->pos.y + ui->my, k = w->scr;
		for (int i = 0; i < nscr; i++) {
			Rect o = scr[i].pos;
			if (gx >= o.x && gx < o.x + o.w && gy >= o.y && gy < o.y + o.h) k = i;
		}
		Ui *dst = &scr[k].ui;
		int x = gx - scr[k].pos.x - s.gx, y = gy - scr[k].pos.y - s.gy;
		if (s.moved || k != w->scr || abs(x - w->r.x) + abs(y - w->r.y) > 3) {
			s.moved = true;
			send_to(s.drag, k);
			if (!(ui->mods & UI_MOD_SHIFT)) {
				x = snap(x, w->r.w, dst->w, s.drag, false, &s.guide_x);
				y = snap(y, w->r.h, dst->h, s.drag, true, &s.guide_y);
			}
			set_pos(dst, w, x, y);
			dst->dirty = true;
		}
	}
	if (!ui->mdown && (sc->was_down || ui->clicked)) {	/* soltaste */
		if (s.drag >= 0) redraw_all();
		s.drag = -1;
		s.moved = false;
		s.guide_x = s.guide_y = -1;
	}
	sc->was_down = ui->mdown;

	for (int i = 0; i < W_N; i++) {
		if (!s.w[i].on || s.w[i].scr != me) continue;
		draw(ui, i);
		Rect r = s.w[i].r, o = R(r.x - 4, r.y - 4, r.w + 8, r.h + 8);
		if (i == s.sel) {
			ui_border(ui, o, 18, t->accent);
			ui_border(ui, R(o.x + 1, o.y + 1, o.w - 2, o.h - 2), 17, t->accent);
		} else ui_border(ui, o, 18, alpha(t->fg, i == over && !on_ui ? 0xaa : 0x44));
	}
	bool guides = s.drag >= 0 && s.w[s.drag].scr == me;
	if (guides && s.guide_x >= 0) ui_rect(ui, R(s.guide_x, 0, 1, ui->h), 0, t->accent);
	if (guides && s.guide_y >= 0) ui_rect(ui, R(0, s.guide_y, ui->w, 1), 0, t->accent);
	edit_tool(ui);
	edit_panel(ui);
	const char *hint = nscr > 1 ? "Arrastra para acomodar, también de un monitor a otro  ·  flechas mueven  ·  Supr quita  ·  Enter guarda  ·  Esc cancela" :
		"Arrastra para acomodar  ·  clic para elegir  ·  flechas mueven  ·  Supr quita  ·  Enter guarda  ·  Esc cancela";
	int hw = ui_text_width(ui->font_small, hint) + 28;
	if (s.drag < 0) {
		Rect h = R((ui->w - hw) / 2, ui->h - 36, hw, 26);
		ui_rect(ui, h, 13, alpha(t->bg, 0xd8));
		ui_text_in(ui, ui->font_small, h, hint, t->dim, 0);
	}
}

static void
load_wall(Screen *sc)
{
	/* mismo tamaño que otro monitor: se comparte */
	for (int i = 0; i < nscr; i++)
		if (scr[i].wall && scr[i].ui.w == sc->ui.w && scr[i].ui.h == sc->ui.h) {
			sc->wall = pixman_image_ref(scr[i].wall);
			return;
		}
	const char *w = conf_get("WALLPAPER", ""), *home = getenv("HOME");
	char p[600], out[600], q[1300], cmd[1400];
	if (w[0] == '~' && home) snprintf(p, sizeof p, "%s%s", home, w + 1);
	else if (!strncmp(w, "$HOME", 5) && home) snprintf(p, sizeof p, "%s%s", home, w + 5);
	else snprintf(p, sizeof p, "%s", w);
	if (*p && !(sc->wall = ui_load_image(p, sc->ui.w, sc->ui.h))) {	/* video: un fotograma */
		shq(q, sizeof q, p);
		snprintf(cmd, sizeof cmd, "vanta-wallpaper still %s 2>/dev/null", q);
		if (!ui_run_cmd(cmd, out, sizeof out)) {
			out[strcspn(out, "\n")] = 0;
			sc->wall = *out ? ui_load_image(out, sc->ui.w, sc->ui.h) : NULL;
		}
	}
	malloc_trim(0);
}

static int
edit_idle(Ui *u0, void *data)
{
	(void)data;
	if (got_term) ui_quit(u0);
	for (int i = 0; i < nscr; i++) {	/* tras el primer cuadro: ya se sabe el tamaño real */
		if (scr[i].looked || !scr[i].drawn) continue;
		scr[i].looked = true;
		load_wall(&scr[i]);
		if (scr[i].wall) scr[i].ui.dirty = true;
		return 0;
	}
	return -1;
}

/* ------------------------------------------------------------------ */

/* pid del daemon si corre (el candado se suelta solo cuando muere), 0 si no;
 * con take, si no corre se queda con el candado */
static int
daemon_pid(bool take)
{
	int fd = open(pid_path(s.edit), O_RDWR | O_CREAT | O_CLOEXEC, 0600), pid = 0;
	if (fd < 0) return 0;
	if (flock(fd, LOCK_EX | LOCK_NB) == 0) {
		if (!take) { close(fd); return 0; }
		if (ftruncate(fd, 0) == 0) dprintf(fd, "%d\n", (int)getpid());
		return 0;	/* fd queda abierto a propósito */
	}
	char b[32] = "";
	if (read(fd, b, sizeof b - 1) > 0) pid = atoi(b);
	close(fd);
	return pid;
}

static void
nap(int ms)
{
	struct timespec t = { ms / 1000, (long)(ms % 1000) * 1000000L };
	nanosleep(&t, NULL);
}

static void
sig(int n, void (*fn)(int))
{
	struct sigaction sa = { .sa_handler = fn };	/* sin SA_RESTART: despierta al poll */
	sigaction(n, &sa, NULL);
}

int
main(int argc, char **argv)
{
	const char *cmd = argc > 1 ? argv[1] : "", *home = getenv("HOME"), *xc = getenv("XDG_CACHE_HOME");
	if (xc && *xc) snprintf(s.dir, sizeof s.dir, "%s/vanta/widgets", xc);
	else snprintf(s.dir, sizeof s.dir, "%s/.cache/vanta/widgets", home ? home : "/tmp");
	char mk[600], q[540];
	shq(q, sizeof q, s.dir);
	snprintf(mk, sizeof mk, "mkdir -p %s", q);
	if (access(s.dir, W_OK) && system(mk)) {}
	snprintf(s.notes, sizeof s.notes, "%s", conf_path());
	char *sl = strrchr(s.notes, '/');
	if (sl) snprintf(sl + 1, sizeof s.notes - (size_t)(sl + 1 - s.notes), "notas.txt");

	s.edit = !strcmp(cmd, "edit");
	if (*cmd && !s.edit && strcmp(cmd, "stop") && strcmp(cmd, "restart")) {
		fprintf(stderr, "uso: vanta-widgets [edit|stop|restart]\n");
		return 1;
	}
	if (!strcmp(cmd, "stop") || !strcmp(cmd, "restart")) {
		int pid = daemon_pid(false);
		if (pid > 0) kill(pid, SIGTERM);
		if (!strcmp(cmd, "stop")) return 0;
		for (int i = 0; i < 30 && daemon_pid(false); i++) nap(100);
	}
	sig(SIGUSR1, on_usr1);
	sig(SIGTERM, on_term);
	sig(SIGINT, on_term);

	load_conf();
	if (!s.edit) {
		if (!any_on()) {	/* apagados: que se cierre el que corra y no quede nada en RAM */
			int pid = daemon_pid(false);
			if (pid > 0) kill(pid, SIGTERM);
			return 0;
		}
		int pid = daemon_pid(true);
		if (pid > 0) { kill(pid, SIGUSR1); return 0; }
	} else if (daemon_pid(true)) return 0;	/* el editor ya está abierto */

	s.now = time(NULL);
	s.sel = s.drag = s.guide_x = s.guide_y = -1;
	s.temp = -1;
	s.m_weather.tv_nsec = s.m_music.tv_nsec = s.m_notes.tv_nsec = s.m_conf.tv_nsec = -1;
	s.has_playerctl = system("command -v playerctl >/dev/null 2>&1") == 0;
	/* sin ningún monitor (tapa cerrada, todo apagado) se espera; sin dwl, se sale */
	while ((s.nouts = ui_list_outputs(s.outs, 8)) == 0 && !s.edit && !got_term) nap(2000);
	if (s.nouts <= 0) return s.nouts < 0;
	load_system();
	nap(120);		/* dos muestras para que la CPU no salga en 0 */
	load_system();
	load_weather();
	load_music();
	load_notes();
	changed(conf_path(), &s.m_conf);

	if (s.edit) {
		/* un escritorio limpio en cada monitor; los widgets sin monitor fijo van donde
		 * los tiene ahora el daemon */
		char cur[64] = "";
		FILE *f = fopen(where_path(), "r");
		if (f) { if (fgets(cur, sizeof cur, f)) cur[strcspn(cur, "\n")] = 0; fclose(f); }
		for (nscr = 0; nscr < s.nouts && nscr < MAX_SCR; nscr++)
			snprintf(scr[nscr].name, sizeof scr[0].name, "%s", s.outs[nscr]);
		const char *def = conf_get("WIDGETS_OUTPUT", "");
		if (!connected(def)) def = connected(cur) ? cur : scr[0].name;
		for (int i = 0; i < W_N; i++) {
			const char *want = connected(s.w[i].out) ? s.w[i].out : def;
			for (int k = 0; k < nscr; k++) if (!strcmp(scr[k].name, want)) s.w[i].scr = k;
		}
	} else assign(true);

	Ui *uis[MAX_SCR];
	for (int i = 0; i < nscr; i++) {
		UiAnchor at = { .x = -1, .fullscreen = true, .desktop = !s.edit, .output = *scr[i].name ? scr[i].name : NULL };
		if (ui_init_at(&scr[i].ui, s.edit ? "vanta-widgets-edit" : "vanta-widgets", 640, 480, &at) < 0) return 1;
		uis[i] = &scr[i].ui;
		for (int k = 0; ui_output_name(uis[i], k); k++)
			if (!strcmp(ui_output_name(uis[i], k), scr[i].name)) scr[i].pos = ui_output_rect(uis[i], k);
	}
	ui_run_many(uis, nscr, s.edit ? edit_frame : daemon_frame, s.edit ? edit_idle : daemon_idle, NULL);

	bool again = false;
	for (int i = 0; i < nscr; i++) again |= scr[i].ui.closed;
	if (s.edit && s.save) {
		save_conf();
		if (!conf_get_int("WIDGETS", 1)) conf_set("WIDGETS", "1");
	}
	for (int i = 0; i < nscr; i++) ui_finish(&scr[i].ui);
	if (s.edit) {
		if (s.save) ui_spawn("exec vanta-widgets");
		return 0;
	}
	if (again && !got_term) {
		/* cambió algún monitor: empieza de nuevo con los que haya */
		nap(500);
		execlp("vanta-widgets", "vanta-widgets", (char *)NULL);
	}
	return 0;
}
