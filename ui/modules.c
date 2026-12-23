/* vanta-modules: Vanta Modules, todo lo que se puede prender y apagar, en tarjetas
 * con su dato en vivo. Se abre desde el lanzador o con el engranaje del diagnóstico.
 * Prender y apagar lo hace vanta-module (sh); lo que tarda en leerse (red, sonido,
 * brillo, bluetooth) lo junta "vanta-module info" en segundo plano, y prender o apagar
 * también va aparte, de uno en uno: la ventana nunca se queda esperando. Cerrada no gasta nada. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "ui.h"
#include "desk.h"

#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))

#define WIN_W 1000
#define WIN_H 740
#define TOP 72
#define PAD 24
#define GAP 16
#define CARD_W 300
#define CARD_H 166
#define HEAD 40
#define COLS 3
#define INFO_EVERY 8		/* s entre lecturas de lo lento */
#define QUEUE 16

enum { M_CLOCK, M_WEATHER, M_SYSTEM, M_CALENDAR, M_MUSIC, M_NOTES, M_NETWORK, M_BATTERY, M_VOLUME, M_BLUETOOTH, M_NIGHT, M_TIMER, M_N };

/* conf: la clave que lo prende. widget: además cuenta WIDGETS (solo vive en el escritorio) */
static const struct { const char *id, *name, *conf; int def; bool widget; } info[M_N] = {
	{ "clock", "Reloj", "MODULE_CLOCK", 1, false },
	{ "weather", "Clima", "WIDGET_WEATHER", 1, true },
	{ "system", "Sistema", "WIDGET_SYSTEM", 1, true },
	{ "calendar", "Calendario", "MODULE_CALENDAR", 1, false },
	{ "music", "Música", "WIDGET_MUSIC", 1, true },
	{ "notes", "Notas", "WIDGET_NOTES", 1, true },
	{ "network", "Red", "MODULE_NETWORK", 1, false },
	{ "battery", "Batería", "MODULE_BATTERY", 1, false },
	{ "volume", "Volumen y brillo", "MODULE_VOLUME", 1, false },
	{ "bluetooth", "Bluetooth", "MODULE_BLUETOOTH", 1, false },
	{ "night", "Luz nocturna", "NIGHT_LIGHT", 0, false },
	{ "timer", "Temporizador", "MODULE_TIMER", 1, false },
};

static struct {
	int scroll, max;
	time_t now, info_at;
	struct timespec m_info, m_conf;

	Load load;
	Weather wx;
	Music mu;
	Battery bat;
	char note[3][160];
	int nnotes;

	/* red */
	char net[96];
	unsigned long long rx, tx;
	double net_t, down, up;		/* bytes/s; < 0 = todavía no se sabe */

	/* sonido y brillo */
	bool has_vol, mute, vol_drag;
	int vol;
	time_t held;			/* lo acabas de mover: lo leído antes ya no vale */
	struct { char id[16], name[64]; int pct; bool drag; } bright[6];	/* como vanta-popup */
	int nbright;

	/* bluetooth: 0 no se sabe, 1 apagado, 2 prendido, 3 no hay */
	int bt;
	char dev[2][64];
	int ndev;
	bool no_night;

	/* interruptores pedidos; el primero es el que está corriendo */
	struct { int i; bool on; } queue[QUEUE];
	int nqueue;
	UiJob job;

	/* temporizador */
	int mode;			/* 0 nada, 1 corre, 2 en pausa */
	long at, total;
	int minutes;
} s = { .down = -1, .up = -1, .minutes = 25 };

/* ------------------------------------------------------------------ */
/* datos                                                               */

static bool
is_on(int i)
{
	/* lo último que pediste manda mientras vanta-module no termina */
	for (int k = s.nqueue - 1; k >= 0; k--) if (s.queue[k].i == i) return s.queue[k].on;
	return conf_get_int(info[i].conf, info[i].def) != 0 && (!info[i].widget || conf_get_int("WIDGETS", 1));
}

static void
module_cmd(char *out, size_t cap, int k)
{
	/* con límite: un bluetoothctl sin bluetoothd dejaría la fila parada */
	snprintf(out, cap, "timeout 20 vanta-module %s %s >/dev/null 2>&1", info[s.queue[k].i].id, s.queue[k].on ? "on" : "off");
}

/* de uno en uno y en orden, que cada vanta-module reescribe el conf.
 * true = terminó uno: ya se ve lo que quedó de verdad */
static bool
run_queue(void)
{
	bool done = false;
	if (s.job.pid > 0) {
		if (!ui_job_done(&s.job)) return false;
		memmove(s.queue, s.queue + 1, (size_t)--s.nqueue * sizeof *s.queue);
		conf_load();
		s.info_at = 0;
		done = true;
	}
	if (s.nqueue) {
		char c[96];
		module_cmd(c, sizeof c, 0);
		if (!ui_job_start(&s.job, c, NULL)) s.nqueue = 0;
	}
	return done;
}

/* cerrada con cambios en la fila: un sh los hace cuando acabe el que va */
static void
leave_queue(void)
{
	if (s.nqueue <= 1) return;
	char c[2048];
	int o = snprintf(c, sizeof c, "while kill -0 %d 2>/dev/null; do sleep 0.1; done", s.job.pid);
	for (int k = 1; k < s.nqueue; k++) {
		c[o++] = ';';
		module_cmd(c + o, sizeof c - (size_t)o, k);
		o += (int)strlen(c + o);
	}
	ui_spawn(c);
}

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

static const char *
run_path(const char *name)
{
	static char p[512];
	const char *rt = getenv("XDG_RUNTIME_DIR");
	snprintf(p, sizeof p, "%s/%s", rt && *rt ? rt : "/tmp", name);
	return p;
}

static void
load_info(void)
{
	if (!changed(run_path("vanta-modules.info"), &s.m_info)) return;
	FILE *f = fopen(run_path("vanta-modules.info"), "r");
	if (!f) return;
	char l[256];
	bool held = s.vol_drag || s.now - s.held < 3;
	for (int i = 0; i < s.nbright; i++) held |= s.bright[i].drag;
	int nb = 0;
	s.ndev = 0;
	*s.net = 0;
	while (fgets(l, sizeof l, f)) {
		l[strcspn(l, "\n")] = 0;
		if (!strncmp(l, "net=", 4)) snprintf(s.net, sizeof s.net, "%.90s", l + 4);
		else if (!strncmp(l, "bt=", 3)) s.bt = !strcmp(l + 3, "none") ? 3 : !strcmp(l + 3, "yes") ? 2 : 1;
		else if (!strncmp(l, "dev=", 4) && s.ndev < 2) snprintf(s.dev[s.ndev++], sizeof s.dev[0], "%.60s", l + 4);
		else if (!strcmp(l, "night=none")) s.no_night = true;
		else if (held) continue;
		else if (!strncmp(l, "vol=", 4)) {
			const char *v = strchr(l, ':');
			s.has_vol = v != NULL;
			if (v) s.vol = (int)(atof(v + 1) * 100 + 0.5);
			s.mute = strstr(l, "MUTED") != NULL;
		} else if (!strncmp(l, "bright=", 7) && nb < 6) {
			char *id = l + 7, *name = strchr(id, '\t'), *pct = name ? strchr(name + 1, '\t') : NULL;
			if (!pct) continue;
			*name++ = 0;
			*pct++ = 0;
			snprintf(s.bright[nb].id, sizeof s.bright[0].id, "%s", id);
			snprintf(s.bright[nb].name, sizeof s.bright[0].name, "%s", !strcmp(id, "panel") ? "Brillo" : name);
			s.bright[nb++].pct = atoi(pct);
		}
	}
	if (!held) s.nbright = nb;
	fclose(f);
}

static void
load_net(void)
{
	FILE *f = fopen("/proc/net/dev", "r");
	if (!f) return;
	char l[400];
	unsigned long long rx = 0, tx = 0;
	while (fgets(l, sizeof l, f)) {
		char *c = strchr(l, ':'), *n = l + strspn(l, " ");
		unsigned long long a, b;
		/* solo tarjetas de verdad (wlan0, wlp2s0, eth0, enp3s0…), no lo ni puentes ni VPN */
		if (!c || (*n != 'w' && *n != 'e')) continue;
		if (sscanf(c + 1, "%llu %*u %*u %*u %*u %*u %*u %*u %llu", &a, &b) == 2) { rx += a; tx += b; }
	}
	fclose(f);
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	double now = t.tv_sec + t.tv_nsec / 1e9, dt = now - s.net_t;
	if (s.net_t > 0 && dt < 0.5) return;
	if (s.net_t > 0 && rx >= s.rx && tx >= s.tx) {
		s.down = (double)(rx - s.rx) / dt;
		s.up = (double)(tx - s.tx) / dt;
	}
	s.rx = rx; s.tx = tx; s.net_t = now;
}

static void
load_notes(void)
{
	char p[600], l[160];
	snprintf(p, sizeof p, "%s", conf_path());
	char *sl = strrchr(p, '/');
	if (sl) snprintf(sl + 1, sizeof p - (size_t)(sl + 1 - p), "notas.txt");
	s.nnotes = 0;
	FILE *f = fopen(p, "r");
	if (!f) return;
	while (s.nnotes < 3 && fgets(l, sizeof l, f)) {
		l[strcspn(l, "\r\n")] = 0;
		if (l[strspn(l, " \t")]) snprintf(s.note[s.nnotes++], sizeof s.note[0], "%s", l);
	}
	fclose(f);
}

static void
load_timer(void)
{
	char mode[16];
	s.mode = 0;
	FILE *f = fopen(run_path("vanta-timer"), "r");
	if (!f) return;
	if (fscanf(f, "%15s %ld %ld", mode, &s.at, &s.total) == 3) s.mode = !strcmp(mode, "run") ? 1 : !strcmp(mode, "pause") ? 2 : 0;
	if (s.mode == 1 && s.at <= s.now) s.mode = 0;
	fclose(f);
}

static void
load_all(void)
{
	s.now = time(NULL);
	if (changed(conf_path(), &s.m_conf)) conf_load();
	load_read(&s.load);
	weather_read(&s.wx);
	music_read(&s.mu);
	ui_battery(&s.bat);
	load_net();
	load_notes();
	load_timer();
	load_info();
	if (s.now - s.info_at >= INFO_EVERY) {
		s.info_at = s.now;
		ui_spawn("exec vanta-module info >/dev/null 2>&1");
	}
}

/* ------------------------------------------------------------------ */
/* tarjetas. r = el cuerpo, sin la franja del título                    */

static void
big(Ui *ui, Rect r, int x, const char *t) { ui_text_in(ui, ui_font(46, 'l'), R(r.x + x, r.y + 20, r.w - x, 50), t, ui->th.fg, -1); }

static void
line(Ui *ui, Rect r, int y, const char *t, uint32_t c) { ui_text_in(ui, ui->font, R(r.x, r.y + y, r.w, 24), t, c, -1); }

static void
c_clock(Ui *ui, Rect r)
{
	struct tm tm;
	char b[64];
	localtime_r(&s.now, &tm);
	if (!strftime(b, sizeof b, conf_get("CLOCK_FMT", "%H:%M"), &tm))	/* no cabe: b quedaría sin escribir */
		strftime(b, sizeof b, "%H:%M", &tm);
	big(ui, r, 0, b);
	snprintf(b, sizeof b, "%s, %d de %s", days_long[tm.tm_wday], tm.tm_mday, months[tm.tm_mon]);
	line(ui, r, 78, b, ui->th.dim);
}

static bool
small_button(Ui *ui, Rect r, const char *t, bool primary)
{
	bool h = ui_hover(ui, r);
	ui_rect(ui, r, 0, primary ? ui->th.accent : ui_alpha(ui->th.accent, h ? 0x50 : 0x26));
	if (primary && h) ui_rect(ui, r, 0, 0xffffff22);
	ui_text_in(ui, ui->font, r, t, primary ? ui->th.accent_fg : ui->th.fg, 0);
	return h && ui->clicked;
}

static void
c_weather(Ui *ui, Rect r)
{
	char b[48];
	if (!*conf_get("WEATHER_CITY", "")) {
		line(ui, r, 26, "Falta tu ciudad", ui->th.fg);
		if (small_button(ui, R(r.x, r.y + 62, 130, 30), "Elegir ciudad", false)) ui_spawn("exec vanta-settings Complementos");
		return;
	}
	if (!s.wx.ok) { line(ui, r, 50, "Buscando el clima…", ui->th.dim); return; }
	weather_icon(ui, r.x + 6, r.y + 28, 100, s.wx.code, s.wx.is_day);
	snprintf(b, sizeof b, "%d°", s.wx.temp);
	big(ui, r, 70, b);
	line(ui, r, 78, weather_text(s.wx.code), ui->th.dim);
}

/* nombre, bloques, valor */
static void
meter(Ui *ui, Rect r, int y, const char *label, int pct, bool hot, const char *val)
{
	ui_text_in(ui, ui->font, R(r.x, y, 66, 24), label, ui->th.dim, -1);
	ui_blocks(ui, R(r.x + 70, y + 7, r.w - 70 - 52, 10), &(BlockSeg){ pct, hot ? ui->th.warn : 0 }, 1);
	ui_text_in(ui, ui->font, R(r.x + r.w - 50, y, 50, 24), val, ui->th.fg, 1);
}

static void
c_system(Ui *ui, Rect r)
{
	const char *lab[] = { "CPU", "RAM", "Disco" };
	int v[] = { s.load.cpu, s.load.ram, s.load.disk };
	for (int i = 0; i < 3; i++) {
		char b[16];
		snprintf(b, sizeof b, "%d %%", v[i]);
		meter(ui, r, r.y + 22 + i * 28, lab[i], v[i], v[i] >= 90, b);
	}
}

static void
c_calendar(Ui *ui, Rect r)
{
	static const char *wd[] = { "L", "M", "X", "J", "V", "S", "D" };
	struct tm now, d;
	localtime_r(&s.now, &now);
	int cw = r.w / 7, today = (now.tm_wday + 6) % 7;
	for (int i = 0; i < 7; i++) {
		char b[8];
		d = now;
		d.tm_mday += i - today;
		d.tm_hour = 12;
		d.tm_isdst = -1;
		mktime(&d);
		snprintf(b, sizeof b, "%d", d.tm_mday);
		Rect q = R(r.x + i * cw, r.y + 62, cw, 26);
		ui_text_in(ui, ui->font, R(q.x, r.y + 32, cw, 24), wd[i], ui->th.dim, 0);
		if (i == today) ui_rect(ui, q, 0, ui->th.accent);
		ui_text_in(ui, ui->font, q, b, i == today ? ui->th.accent_fg : ui->th.fg, 0);
	}
}

static void
c_music(Ui *ui, Rect r)
{
	if (!*s.mu.player) { line(ui, r, 50, "Nada sonando", ui->th.dim); return; }
	static const char *cmd[] = { "previous", "play-pause", "next" };
	const char *g[] = { "\U000f04ae", music_playing(&s.mu) ? "\U000f03e4" : "\U000f040a", "\U000f04ad" };
	int tw = r.w - 100;
	ui_text_in(ui, ui_font(17, 'n'), R(r.x, r.y + 24, tw, 26), *s.mu.title ? s.mu.title : s.mu.player, ui->th.fg, -1);
	ui_text_in(ui, ui->font, R(r.x, r.y + 52, tw, 24), s.mu.artist, ui->th.dim, -1);
	for (int i = 0; i < 3; i++) {
		Rect b = R(r.x + r.w - 96 + i * 32, r.y + 34, 32, 32);
		bool h = ui_hover(ui, b);
		if (h) ui_rect(ui, b, 0, ui_alpha(ui->th.accent, 0x44));
		ui_text_in(ui, ui->font_icon, b, g[i], ui->th.fg, 0);
		if (!h || !ui->clicked) continue;
		char q[300], c[360];
		ui_shq(q, sizeof q, s.mu.player);
		snprintf(c, sizeof c, "exec vanta-widget-music %s %s", cmd[i], q);
		ui_spawn(c);
	}
	if (s.mu.len > 0) ui_blocks(ui, R(r.x, r.y + 88, r.w, 10), &(BlockSeg){ music_pct(&s.mu, s.now), 0 }, 1);
}

static void
c_notes(Ui *ui, Rect r)
{
	if (!s.nnotes) line(ui, r, 50, "Clic para escribir", ui->th.dim);
	for (int i = 0; i < s.nnotes; i++) ui_text_in(ui, ui->font, R(r.x, r.y + 24 + i * 27, r.w, 24), s.note[i], ui->th.fg, -1);
	if (ui_hover(ui, r) && ui->clicked) {
		/* el mismo archivo que abre el widget; que exista antes de abrirlo */
		ui_spawn("f=${XDG_CONFIG_HOME:-$HOME/.config}/vanta/notas.txt; [ -e \"$f\" ] || (umask 077; : > \"$f\"); exec vanta-open editor \"$f\"");
	}
}

static void
rate(double v, char *out, size_t cap)
{
	if (v < 0) snprintf(out, cap, "…");
	else if (v < 1e6) snprintf(out, cap, "%.0f kB/s", v / 1e3);
	else snprintf(out, cap, "%.1f MB/s", v / 1e6);
}

static void
c_network(Ui *ui, Rect r)
{
	char b[32];
	Rect n = R(r.x, r.y + 20, r.w, 28);
	bool h = ui_hover(ui, n);
	ui_text_in(ui, ui_font(18, 'n'), n, *s.net ? s.net : "Sin conexión", h ? ui->th.accent : ui->th.fg, -1);
	ui_text_in(ui, ui->font_icon, n, "\U000f0142", h ? ui->th.accent : ui->th.dim, 1);
	if (h && ui->clicked) ui_spawn("exec vanta-popup wifi");
	rate(s.down, b, sizeof b);
	line(ui, r, 54, "Bajada", ui->th.dim);
	ui_text_in(ui, ui->font, R(r.x, r.y + 54, r.w, 24), b, ui->th.fg, 1);
	rate(s.up, b, sizeof b);
	line(ui, r, 82, "Subida", ui->th.dim);
	ui_text_in(ui, ui->font, R(r.x, r.y + 82, r.w, 24), b, ui->th.fg, 1);
}

static void
c_battery(Ui *ui, Rect r)
{
	char b[64];
	if (s.bat.present) snprintf(b, sizeof b, "%d %%", s.bat.pct);
	else snprintf(b, sizeof b, "AC");
	big(ui, r, 0, b);
	if (s.bat.present) battery_icon(ui, R(r.x + r.w - 64, r.y + 28, 64, 34), &s.bat);
	battery_text(&s.bat, b, sizeof b);
	line(ui, r, 78, s.bat.present ? b : "Conectada a la corriente", ui->th.dim);
}

/* medidor que se arrastra; true mientras cambia */
static bool
drag(Ui *ui, Rect r, int y, const char *label, int *v, int min, bool dim, bool *held)
{
	Rect b = R(r.x + 70, y, r.w - 70 - 52, 24);
	int old = *v;
	char t[16];
	if (ui->pressed && ui_hover(ui, b)) *held = true;
	if (*held && (ui->mdown || ui->clicked)) *v = MAX(min, MIN(100, (ui->mx - b.x) * 100 / b.w));
	else if (ui_hover(ui, R(r.x, y, r.w, 24)) && ui->scroll) { *v = MAX(min, MIN(100, *v - 5 * ui->scroll)); ui->scroll = 0; ui->scroll_px = 0; }
	snprintf(t, sizeof t, "%d %%", *v);
	ui_text_in(ui, ui->font, R(r.x, y, 66, 24), label, ui->th.dim, -1);
	ui_blocks(ui, R(b.x, y + 7, b.w, 10), &(BlockSeg){ *v, dim ? ui_alpha(ui->th.dim, 0x90) : 0 }, 1);
	ui_text_in(ui, ui->font, R(r.x + r.w - 50, y, 50, 24), t, dim ? ui->th.dim : ui->th.fg, 1);
	return *v != old;
}

static void
c_volume(Ui *ui, Rect r)
{
	/* caben 4 filas: con más monitores de la cuenta, el resto se resume en la última */
	int shown = s.nbright, vol = s.has_vol ? 1 : 0;
	if (vol + shown > 4) shown = 3 - vol;
	int rows = vol + shown + (shown < s.nbright), y = r.y + (r.h - rows * 28) / 2;
	char c[96];
	if (!rows) { line(ui, r, 50, s.m_info.tv_nsec > 1 ? "Sin control de sonido ni brillo" : "…", ui->th.dim); return; }
	if (s.has_vol) {
		if (drag(ui, r, y, s.mute ? "Mudo" : "Sonido", &s.vol, 0, s.mute, &s.vol_drag)) {
			s.held = s.now;
			snprintf(c, sizeof c, "wpctl set-volume @DEFAULT_AUDIO_SINK@ %d%%; exec vanta-status -r", s.vol);
			ui_spawn_last(0, c);
		}
		if (ui_hover(ui, R(r.x, y, 66, 24)) && ui->clicked) {
			s.mute = !s.mute;
			s.held = s.now;
			ui_spawn("wpctl set-mute @DEFAULT_AUDIO_SINK@ toggle; exec vanta-status -r");
		}
		if (!ui->mdown) s.vol_drag = false;
		y += 28;
	}
	for (int i = 0; i < shown; i++, y += 28) {
		static int sent[6] = { -1, -1, -1, -1, -1, -1 };
		bool ch = drag(ui, r, y, s.bright[i].name, &s.bright[i].pct, 1, false, &s.bright[i].drag);
		if (ch) s.held = s.now;
		/* un monitor externo tarda en obedecer: se le manda al soltar */
		if ((s.bright[i].drag || ch) && !ui->mdown && sent[i] != s.bright[i].pct) {
			char q[40];
			sent[i] = s.bright[i].pct;
			ui_shq(q, sizeof q, s.bright[i].id);
			snprintf(c, sizeof c, "exec vanta-bright set %s %d", q, s.bright[i].pct);
			ui_spawn(c);
		}
		if (!ui->mdown) s.bright[i].drag = false;
	}
	if (shown < s.nbright) {
		Rect m = R(r.x, y, r.w, 24);
		bool h = ui_hover(ui, m);
		snprintf(c, sizeof c, "+%d monitores más", s.nbright - shown);
		ui_text_in(ui, ui->font, m, c, h ? ui->th.accent : ui->th.dim, -1);
		ui_text_in(ui, ui->font_icon, m, "\U000f0142", h ? ui->th.accent : ui->th.dim, 1);
		if (h && ui->clicked) ui_spawn("exec vanta-popup battery");
	}
}

static void
c_bluetooth(Ui *ui, Rect r)
{
	if (s.bt == 3) { line(ui, r, 50, "Falta bluez", ui->th.dim); return; }
	Rect n = R(r.x, r.y + 20, r.w, 28);
	bool h = ui_hover(ui, n);
	ui_text_in(ui, ui_font(18, 'n'), n, s.ndev ? s.dev[0] : s.bt == 0 ? "…" : s.bt == 1 ? "La antena está apagada" : "Nada conectado",
		   h ? ui->th.accent : ui->th.fg, -1);
	ui_text_in(ui, ui->font_icon, n, "\U000f0142", h ? ui->th.accent : ui->th.dim, 1);
	line(ui, r, 54, s.ndev > 1 ? s.dev[1] : s.ndev ? "Conectado" : "Clic para ver tus dispositivos", ui->th.dim);
	if (h && ui->clicked) ui_spawn("exec vanta-popup bluetooth");
}

static void
c_night(Ui *ui, Rect r)
{
	big(ui, r, 0, "4000 K");
	line(ui, r, 78, s.no_night ? "Falta wlsunset" : "Pantalla cálida, descansa la vista", s.no_night ? ui->th.warn : ui->th.dim);
}

static void
c_timer(Ui *ui, Rect r)
{
	char b[32];
	if (s.mode) {
		long left = s.mode == 1 ? s.at - s.now : s.at;
		if (left >= 3600) snprintf(b, sizeof b, "%ld:%02ld:%02ld", left / 3600, left / 60 % 60, left % 60);
		else snprintf(b, sizeof b, "%02ld:%02ld", left / 60, left % 60);
		big(ui, r, 0, b);
		if (small_button(ui, R(r.x + r.w - 88, r.y + 20, 88, 28), s.mode == 1 ? "Pausa" : "Seguir", s.mode == 2)) ui_spawn("exec vanta-timer toggle");
		if (small_button(ui, R(r.x + r.w - 88, r.y + 54, 88, 28), "Quitar", false)) { ui_spawn("exec vanta-timer stop"); s.mode = 0; }
		ui_blocks(ui, R(r.x, r.y + 96, r.w, 10), &(BlockSeg){ s.total > 0 ? (int)((s.total - left) * 100 / s.total) : 0, 0 }, 1);
		return;
	}
	int st = s.minutes >= 60 ? 15 : s.minutes >= 5 ? 5 : 1, dn = s.minutes > 60 ? 15 : s.minutes > 5 ? 5 : 1, d = 0;
	snprintf(b, sizeof b, "%d min", s.minutes);
	if (small_button(ui, R(r.x, r.y + 26, 34, 34), "−", false)) d = -dn;
	ui_text_in(ui, ui_font(26, 'l'), R(r.x + 34, r.y + 26, r.w - 68, 34), b, ui->th.fg, 0);
	if (small_button(ui, R(r.x + r.w - 34, r.y + 26, 34, 34), "+", false)) d = st;
	if (ui_hover(ui, R(r.x, r.y + 20, r.w, 46)) && ui->scroll) { d = ui->scroll > 0 ? -dn : st; ui->scroll = 0; ui->scroll_px = 0; }
	if (d) { s.minutes = MAX(1, MIN(600, s.minutes + d)); ui->dirty = true; }
	if (small_button(ui, R(r.x, r.y + 76, r.w, 32), "Empezar", true)) {
		char c[48];
		snprintf(c, sizeof c, "exec vanta-timer %d", s.minutes);
		ui_spawn(c);
		s.mode = 1;
		s.total = s.minutes * 60;
		s.at = s.now + s.total;
	}
}

static void (*const body[M_N])(Ui *, Rect) = {
	c_clock, c_weather, c_system, c_calendar, c_music, c_notes, c_network, c_battery, c_volume, c_bluetooth, c_night, c_timer,
};

static void
card(Ui *ui, Rect r, int i)
{
	const Theme *t = &ui->th;
	bool on = is_on(i);
	int f = on ? 1 : 3;		/* apagada: todo más tenue */
	ui_rect(ui, r, 0, ui_alpha(t->accent, 0x0a / f));
	ui_rect(ui, R(r.x, r.y, r.w, HEAD), 0, ui_alpha(t->accent, 0x28 / f));
	ui_border(ui, r, 0, ui_alpha(t->accent, 0x30 / f));
	ui_rect(ui, R(r.x, r.y + HEAD - 1, r.w, 2), 0, ui_alpha(t->accent, 0xa0 / f));
	ui_rect(ui, R(r.x, r.y + r.h - 1, r.w, 1), 0, ui_alpha(t->accent, 0xc0 / f));
	ui_text_in(ui, ui->font, R(r.x + 15, r.y, r.w - 80, HEAD), info[i].name, on ? t->accent : ui_mix(t->bg, t->accent, 0.55), -1);

	Rect sw = R(r.x + r.w - 15 - 38, r.y + (HEAD - 18) / 2, 38, 18);
	bool h = ui_hover(ui, R(sw.x - 10, r.y, sw.w + 20, HEAD));
	ui_rect(ui, sw, 0, ui_alpha(t->accent, on ? 0x60 : 0x10));
	ui_border(ui, sw, 0, ui_alpha(on ? t->accent : t->dim, h ? 0xff : on ? 0xd0 : 0x70));
	ui_rect(ui, on ? R(sw.x + 20, sw.y + 3, 15, 12) : R(sw.x + 3, sw.y + 3, 15, 12), 0, on ? ui_mix(t->accent, t->fg, 0.2) : ui_alpha(t->dim, 0x90));
	if (h && ui->clicked && s.nqueue < QUEUE) {
		s.queue[s.nqueue].i = i;
		s.queue[s.nqueue++].on = !on;
		if (s.nqueue == 1) run_queue();
		if (i == M_TIMER && on) s.mode = 0;
		on = !on;
		ui->clicked = false;
		ui->dirty = true;
	}
	Rect b = R(r.x + 16, r.y + HEAD, r.w - 32, r.h - HEAD);
	if (on) body[i](ui, b);
	else ui_text_in(ui, ui->font, b, "Apagado", ui_alpha(t->dim, 0x90), -1);
}

/* ------------------------------------------------------------------ */

static void
frame(Ui *ui, void *data)
{
	(void)data;
	const Theme *t = &ui->th;
	if (ui->key == XKB_KEY_Escape) { ui_quit(ui); return; }

	/* encabezado: de aquí se agarra la ventana */
	ui_text_in(ui, ui_font(30, 'i'), R(PAD, 0, 32, TOP), "\U000f0493", t->accent, 0);
	ui_text_in(ui, ui_font(21, 'b'), R(PAD + 44, 0, 300, TOP), "Vanta Modules", t->fg, -1);
	Rect x = R(ui->w - PAD - 30, (TOP - 30) / 2, 30, 30);
	bool xh = ui_hover(ui, x);
	if (xh) ui_rect(ui, x, 6, ui_alpha(t->accent, 0x44));
	ui_text_in(ui, ui->font_icon, x, "\U000f0156", xh ? t->fg : t->dim, 0);
	if (xh && ui->clicked) { ui_quit(ui); return; }
	if (!xh) ui_move_handle(ui, R(0, 0, ui->w, TOP));
	int on = 0;
	for (int i = 0; i < M_N; i++) on += is_on(i);
	char b[48];
	snprintf(b, sizeof b, on == 1 ? "%d de %d prendido" : "%d de %d prendidos", on, M_N);
	ui_text_in(ui, ui->font, R(ui->w - 340, 0, 340 - PAD - 44, TOP), b, t->dim, 1);
	ui_rect(ui, R(0, TOP, ui->w, 1), 0, ui_alpha(t->accent, 0x40));

	/* rejilla */
	Rect view = R(1, TOP + 1, ui->w - 2, ui->h - TOP - 2);
	int rows = (M_N + COLS - 1) / COLS, tall = 2 * PAD - 8 + rows * CARD_H + (rows - 1) * GAP;
	s.max = MAX(0, tall - view.h);
	int mx = ui->mx;
	if (!ui_hover(ui, view)) ui->mx = -1000;	/* lo que asoma bajo el encabezado no recibe clics */
	ui_clip(ui, &view);
	for (int i = 0; i < M_N; i++) {
		Rect r = R(PAD + i % COLS * (CARD_W + GAP), view.y + PAD - 4 + i / COLS * (CARD_H + GAP) - s.scroll, CARD_W, CARD_H);
		if (r.y < view.y + view.h && r.y + r.h > view.y) card(ui, r, i);
	}
	ui_clip(ui, NULL);
	ui->mx = mx;

	/* la rueda sobre un medidor ya la usó él; en lo demás, desliza */
	int old = s.scroll, step = 0;
	if (ui->key == XKB_KEY_Page_Down) step = view.h - 60;
	else if (ui->key == XKB_KEY_Page_Up) step = 60 - view.h;
	else if (ui->key == XKB_KEY_Down) step = 60;
	else if (ui->key == XKB_KEY_Up) step = -60;
	else if (ui->key == XKB_KEY_Home) step = -s.scroll;
	else if (ui->key == XKB_KEY_End) step = s.max;
	s.scroll += step + (int)(ui->scroll_px * 3.2);

	/* barra de desplazamiento, también se arrastra */
	if (s.max > 0) {
		static bool held;
		Rect tr = R(ui->w - 23, view.y + PAD - 4, 6, view.h - 2 * PAD + 8);
		int bh = tr.h * view.h / tall;
		if (ui->pressed && ui_hover(ui, R(tr.x - 8, tr.y, tr.w + 16, tr.h))) held = true;
		if (!ui->mdown) held = false;
		if (held) s.scroll = (ui->my - tr.y - bh / 2) * s.max / MAX(1, tr.h - bh);
		s.scroll = MAX(0, MIN(s.scroll, s.max));
		ui_rect(ui, tr, 0, ui_alpha(t->accent, 0x30));
		ui_rect(ui, R(tr.x, tr.y + (tr.h - bh) * s.scroll / s.max, tr.w, bh), 0, t->accent);
	}
	s.scroll = MAX(0, MIN(s.scroll, s.max));
	if (s.scroll != old) ui->dirty = true;
}

static int
idle(Ui *ui, void *data)
{
	(void)data;
	static time_t last;
	if (run_queue()) ui->dirty = true;
	time_t now = time(NULL);
	if (now != last) {
		last = now;
		load_all();
		ui_theme_reload(ui);	/* por si cambias de tema con la ventana abierta */
		ui->dirty = true;
	}
	struct timespec t;
	clock_gettime(CLOCK_REALTIME, &t);
	int ms = (int)((1000000000L - t.tv_nsec) / 1000000) + 1;
	return s.job.pid > 0 ? MIN(ms, 40) : ms;
}

int
main(void)
{
	if (ui_toggle_instance("vanta-modules")) return 0;
	conf_load();
	s.m_conf.tv_nsec = -1;
	s.load.temp = -1;
	load_all();
	Ui ui;
	UiAnchor at = { .x = -1, .movable = true };
	if (ui_init_at(&ui, "vanta-modules", WIN_W, WIN_H, &at) < 0) return 1;
	ui_run(&ui, frame, idle, NULL);
	ui_finish(&ui);
	leave_queue();
	return 0;
}
