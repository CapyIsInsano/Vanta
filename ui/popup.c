/* vanta-popup: small menus that open right under a bar icon.
 *   vanta-popup wifi|volume|battery|calendar|power|bluetooth|notif
 * dwlb exports VANTA_X (along the bar), VANTA_Y (away from it) and VANTA_OUTPUT for
 * the click, so the popup lands next to the icon on the right monitor. A click outside or Esc
 * closes it; the same icon toggles it. Data is read once when it opens. */
#include <ctype.h>
#include <dirent.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "horizon.h"
#include "ui.h"
#include "sysmenu.h"

#define PW 380
#define PAD 18
#define BOX 14			/* margen de las cajas */
#define ROW 36			/* fila de una lista, con su separación */
#define NOTE 60
static int y;	/* running y of the page being drawn */

enum { M_WIFI, M_VOLUME, M_BATTERY, M_CALENDAR, M_POWER, M_BT, M_NOTIF, M_SYSTEM };
static const char *mode_names[] = { "wifi", "volume", "battery", "calendar", "power", "bluetooth", "notif", "system" };

typedef struct { char name[96]; int signal; char sec[32]; bool active, known; } Net;
typedef struct { int id; char name[96]; bool def; } Sink;
typedef struct { char mac[24]; char name[80]; bool connected; int battery; char right[40]; } Dev;

static struct {
	int mode;
	char pending_msg[96], msg[160];	/* pending_msg: what the job in the background is doing */
	UiJob job;
	int scroll;

	/* wifi */
	bool wifi_on;
	Net nets[32];
	int nnets;
	int pw_for;		/* index of network asking for a password, -1 none */
	char password[96];

	/* volume */
	int vol, mic;
	bool vol_mute, mic_mute;
	bool vol_drag, mic_drag;
	/* power */
	bool hold, hold_row;	/* "No apagar la pantalla": puesto, y si la fila se ve */
	char user[48], host[64];
	int uptime;		/* segundos */
	pixman_image_t *face;	/* foto de perfil, NULL = no hay */
	int face_px;		/* tamaño al que se intentó cargar, 0 = aún no */
	Sink sinks[12];
	int nsinks;

	/* battery */
	int bat;
	char bat_state[32], bat_time[48];
	bool has_bat;
	int bright, bright_max;
	char bl_dir[256];
	/* filas de brillo: la del panel sale ya; las demás, con vanta-bright list */
	struct { char id[16], name[64], out[32]; int pct; bool pending, held; } mons[6];
	int nmons;
	UiJob mon_job;		/* vanta-bright list: buscar monitores puede tardar segundos */
	int mon_state;		/* 0 nada, 1 leyendo, 2 leído y sin poner */
	bool mon_asked;		/* se busca una vez: recargar la página no repite */
	bool prof_on, prof_has[3];	/* POWER_PROFILES y los que tiene el equipo */
	int profile;		/* el activo, -1 ninguno */
	const char *prof_note;	/* qué falta para mostrar los botones */

	/* bluetooth */
	bool bt_on;
	Dev devs[16];
	int ndevs;

	/* notifications */
	bool dnd;
	struct { char app[48], sum[120], body[160], when[24]; } notes[8];
	int nnotes, nmore;
} s;

static const char *profiles[] = { "power-saver", "balanced", "performance" };
static const char *profile_names[] = { "Ahorro", "Normal", "Rendimiento" };
static const char *profile_icons[] = { "\U000f032a", "\U000f05d1", "\U000f04c5" };

static bool
have(const char *bin)
{
	char c[128];
	snprintf(c, sizeof c, "command -v %s >/dev/null 2>&1", bin);
	return system(c) == 0;
}

/* Runs it without freezing the menu; the list is read again when it ends. One at a
 * time: false = there is another one running. It reports its own failure, so closing
 * the menu before it ends does not hide it. input goes to its stdin. */
static bool
run_job(const char *cmd, const char *msg, const char *input)
{
	char full[1024];
	if (*s.pending_msg) return false;
	snprintf(full, sizeof full, "out=$({ %s; } 2>&1); rc=$?; vanta-status -r >/dev/null 2>&1; [ $rc = 0 ] && exit 0; "
		 "out=$(printf '%%s\\n' \"$out\" | head -n 1); [ -n \"$out\" ] || out='No se pudo'; "
		 "vanta-notify -u critical Vanta \"$out\" >/dev/null 2>&1; printf '%%s\\n' \"$out\"; exit 1", cmd);
	s.msg[0] = 0;
	if (!ui_job_start(&s.job, full, input)) { snprintf(s.msg, sizeof s.msg, "No se pudo"); return false; }
	snprintf(s.pending_msg, sizeof s.pending_msg, "%s", msg);
	return true;
}
static bool run_later(const char *cmd, const char *msg) { return run_job(cmd, msg, NULL); }

static int
read_int(const char *path)
{
	FILE *f = fopen(path, "r");
	int v = -1;
	if (f) { if (fscanf(f, "%d", &v) != 1) v = -1; fclose(f); }
	return v;
}

static int
parse_volume(const char *out, bool *muted)
{
	*muted = strstr(out, "MUTED") != NULL;
	const char *v = strstr(out, "Volume:");
	return v ? (int)(atof(v + 7) * 100 + 0.5) : 0;
}

/* ------------------------------------------------------------------ */
/* loading                                                             */

/* ¿hay una conexión guardada con ese nombre exacto? nmcli escapa ':' y '\\' */
static bool
known_net(const char *list, const char *name)
{
	char pat[220];
	size_t o = 0;
	for (const char *c = name; *c && o < 180; c++) {
		if (*c == ':' || *c == '\\') pat[o++] = '\\';
		pat[o++] = *c;
	}
	snprintf(pat + o, sizeof pat - o, ":802-11-wireless");
	for (const char *p = list; (p = strstr(p, pat)); p++)
		if (p == list || p[-1] == '\n') return true;	/* "casa" no es "micasa" */
	return false;
}

static void
load_wifi(void)
{
	char *buf = malloc(32768), known[8192];
	s.nnets = 0;
	ui_run_cmd("nmcli radio wifi 2>/dev/null", known, sizeof known);
	s.wifi_on = strstr(known, "enabled") != NULL;
	ui_run_cmd("nmcli -t -f NAME,TYPE con show 2>/dev/null", known, sizeof known);
	ui_run_cmd("nmcli -t -f IN-USE,SSID,SIGNAL,SECURITY dev wifi list --rescan no 2>/dev/null", buf, 32768);
	for (char *line = strtok(buf, "\n"); line && s.nnets < 32; line = strtok(NULL, "\n")) {
		/* fields separated by ':', with '\:' escaped inside the SSID */
		char f[4][96] = { "" };
		int fi = 0;
		size_t o = 0;
		for (char *c = line; *c && fi < 4; c++) {
			if (*c == '\\' && c[1]) { if (o < 95) f[fi][o++] = *++c; continue; }
			if (*c == ':') { f[fi][o] = 0; fi++; o = 0; continue; }
			if (o < 95) f[fi][o++] = *c;
		}
		if (fi < 4) f[fi][o] = 0;
		if (!*f[1]) continue;
		int sig = atoi(f[2]), dup = -1;
		for (int i = 0; i < s.nnets; i++) if (!strcmp(s.nets[i].name, f[1])) dup = i;
		Net *n = dup >= 0 ? &s.nets[dup] : &s.nets[s.nnets++];
		if (dup >= 0 && n->signal >= sig && !(f[0][0] == '*')) continue;
		snprintf(n->name, sizeof n->name, "%s", f[1]);
		n->signal = sig;
		snprintf(n->sec, sizeof n->sec, "%s", f[3]);
		n->active = n->active || f[0][0] == '*';
		n->known = known_net(known, n->name);
	}
	free(buf);
	/* active first, then by signal */
	for (int i = 0; i < s.nnets; i++)
		for (int j = i + 1; j < s.nnets; j++)
			if ((s.nets[j].active && !s.nets[i].active) ||
			    (s.nets[j].active == s.nets[i].active && s.nets[j].signal > s.nets[i].signal)) {
				Net t = s.nets[i]; s.nets[i] = s.nets[j]; s.nets[j] = t;
			}
}

static void
load_volume(void)
{
	char out[256];
	ui_run_cmd("wpctl get-volume @DEFAULT_AUDIO_SINK@ 2>/dev/null", out, sizeof out);
	s.vol = parse_volume(out, &s.vol_mute);
	ui_run_cmd("wpctl get-volume @DEFAULT_AUDIO_SOURCE@ 2>/dev/null", out, sizeof out);
	s.mic = parse_volume(out, &s.mic_mute);

	char *buf = malloc(32768);
	s.nsinks = 0;
	ui_run_cmd("wpctl status 2>/dev/null", buf, 32768);
	bool audio = false, sinks = false;
	for (char *line = strtok(buf, "\n"); line; line = strtok(NULL, "\n")) {
		if (!strncmp(line, "Audio", 5)) { audio = true; continue; }
		if (!strncmp(line, "Video", 5) || !strncmp(line, "Settings", 8)) audio = false;
		if (!audio) continue;
		if (strstr(line, "├─") || strstr(line, "└─")) { sinks = strstr(line, "Sinks:") != NULL; continue; }
		if (!sinks || s.nsinks >= 12) continue;
		char *p = line;
		bool def = false;
		while (*p && !isdigit((unsigned char)*p)) { if (*p == '*') def = true; p++; }
		if (!*p) continue;
		Sink *k = &s.sinks[s.nsinks];
		k->id = atoi(p);
		char *dot = strchr(p, '.');
		if (!dot) continue;
		dot++;
		while (*dot == ' ') dot++;
		char *br = strstr(dot, " [");
		size_t l = br ? (size_t)(br - dot) : strlen(dot);
		while (l && dot[l - 1] == ' ') l--;
		snprintf(k->name, sizeof k->name, "%.*s", (int)l, dot);
		k->def = def;
		s.nsinks++;
	}
	free(buf);
}

/* solo los perfiles que este equipo ofrece: muchos no traen "performance" */
static void
load_profiles(void)
{
	s.profile = -1;
	s.prof_note = NULL;
	memset(s.prof_has, 0, sizeof s.prof_has);
	s.prof_on = conf_get_int("POWER_PROFILES", 1);
	if (!s.prof_on) return;
	if (!have("powerprofilesctl")) { s.prof_note = "Falta powerprofilesctl (power-profiles-daemon)"; return; }
	char out[2048];
	bool any = false;
	ui_run_cmd("timeout 2 powerprofilesctl list 2>/dev/null", out, sizeof out);
	/* "* balanced:" o "  power-saver:"; lo demás va más adentro */
	for (char *line = strtok(out, "\n"); line; line = strtok(NULL, "\n"))
		for (int i = 0; i < 3 && strlen(line) > 2; i++) {
			size_t l = strlen(profiles[i]);
			if (strncmp(line + 2, profiles[i], l) || strcmp(line + 2 + l, ":")) continue;
			s.prof_has[i] = any = true;
			if (*line == '*') s.profile = i;
		}
	if (!any) s.prof_note = "power-profiles-daemon no contesta";
}

static void
load_battery(void)
{
	s.has_bat = false;
	DIR *d = opendir("/sys/class/power_supply");
	struct dirent *e;
	while (d && (e = readdir(d))) {
		if (strncmp(e->d_name, "BAT", 3)) continue;
		char p[300], st[32] = "";
		snprintf(p, sizeof p, "/sys/class/power_supply/%s/capacity", e->d_name);
		s.bat = read_int(p);
		snprintf(p, sizeof p, "/sys/class/power_supply/%s/status", e->d_name);
		FILE *f = fopen(p, "r");
		if (f) { if (fgets(st, sizeof st, f)) st[strcspn(st, "\n")] = 0; fclose(f); }
		snprintf(s.bat_state, sizeof s.bat_state, "%s",
			 !strcmp(st, "Charging") ? "Cargando" : !strcmp(st, "Discharging") ? "Con batería" :
			 !strcmp(st, "Full") ? "Llena" : "Conectada");
		/* time left from energy or charge counters */
		long now, rate, full;
		snprintf(p, sizeof p, "/sys/class/power_supply/%s/energy_now", e->d_name);
		now = read_int(p);
		snprintf(p, sizeof p, "/sys/class/power_supply/%s/power_now", e->d_name);
		rate = read_int(p);
		snprintf(p, sizeof p, "/sys/class/power_supply/%s/energy_full", e->d_name);
		full = read_int(p);
		if (now < 0) {
			snprintf(p, sizeof p, "/sys/class/power_supply/%s/charge_now", e->d_name);
			now = read_int(p);
			snprintf(p, sizeof p, "/sys/class/power_supply/%s/current_now", e->d_name);
			rate = read_int(p);
			snprintf(p, sizeof p, "/sys/class/power_supply/%s/charge_full", e->d_name);
			full = read_int(p);
		}
		s.bat_time[0] = 0;
		if (rate > 0 && now >= 0) {
			double h = !strcmp(st, "Charging") ? (double)(full - now) / rate : (double)now / rate;
			if (h > 0 && h < 48)
				snprintf(s.bat_time, sizeof s.bat_time, "%d h %02d min %s", (int)h, (int)((h - (int)h) * 60),
					 !strcmp(st, "Charging") ? "para llenarse" : "restantes");
		}
		s.has_bat = true;
		break;
	}
	if (d) closedir(d);

	s.bright_max = 0;
	d = opendir("/sys/class/backlight");
	while (d && (e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		snprintf(s.bl_dir, sizeof s.bl_dir, "/sys/class/backlight/%s", e->d_name);
		char p[300];
		snprintf(p, sizeof p, "%s/max_brightness", s.bl_dir);
		s.bright_max = read_int(p);
		snprintf(p, sizeof p, "%s/brightness", s.bl_dir);
		int b = read_int(p);
		s.bright = s.bright_max > 0 ? b * 100 / s.bright_max : 0;
		break;
	}
	if (d) closedir(d);

	if (!s.nmons && s.bright_max > 0) {	/* la fila del panel no espera a la lista */
		snprintf(s.mons[0].id, sizeof s.mons[0].id, "panel");
		snprintf(s.mons[0].name, sizeof s.mons[0].name, "Pantalla del portátil");
		s.nmons = 1;
	}
	for (int i = 0; i < s.nmons; i++)
		if (!strcmp(s.mons[i].id, "panel") && !s.mons[i].held) s.mons[i].pct = s.bright;

	/* monitores externos (DDC/CI con ddcutil): uno por fila; sin ddcutil, solo el panel.
	 * En segundo plano: las filas salen cuando llega la lista (idle) */
	if (!s.mon_asked && have("ddcutil") && ui_job_start(&s.mon_job, "exec vanta-bright list 2>/dev/null", NULL)) {
		s.mon_asked = true;
		s.mon_state = 1;
	}

	load_profiles();
}

/* sustituye las filas; si no llegó nada, se queda la del panel */
static void
read_mons(char *out)
{
	int n = 0;
	for (char *line = strtok(out, "\n"); line && n < 6; line = strtok(NULL, "\n")) {
		char *f[4] = { line, NULL, NULL, NULL };
		for (int k = 1; k < 4; k++) { char *t = f[k - 1] ? strchr(f[k - 1], '\t') : NULL; if (t) { *t = 0; f[k] = t + 1; } }
		if (!f[2]) continue;
		snprintf(s.mons[n].id, sizeof s.mons[0].id, "%s", f[0]);
		snprintf(s.mons[n].name, sizeof s.mons[0].name, "%s", f[1]);
		snprintf(s.mons[n].out, sizeof s.mons[0].out, "%s", f[3] ? f[3] : "");
		/* el panel pudo moverse con el deslizador mientras tanto */
		s.mons[n].pct = !strcmp(f[0], "panel") && s.bright_max > 0 ? s.bright : atoi(f[2]);
		s.mons[n].pending = s.mons[n].held = false;
		s.nmons = ++n;
	}
}

/* bluetoothctl info de un aparato, con límite: bluetoothd puede no contestar, y entre
 * todos no se le espera más de segundo y medio (más el último) */
static long bt_waited;	/* ms */

static void
bt_info(const char *mac, char *out, size_t cap)
{
	*out = 0;
	if (bt_waited >= 1500) return;
	char c[128], q[80];
	ui_shq(q, sizeof q, mac);
	snprintf(c, sizeof c, "timeout 1 bluetoothctl info %s 2>/dev/null", q);
	struct timespec a, b;
	clock_gettime(CLOCK_MONOTONIC, &a);
	ui_run_cmd(c, out, cap);
	clock_gettime(CLOCK_MONOTONIC, &b);
	bt_waited += (b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000;
}

/* batería de un dispositivo bluetooth (audífonos, mouse, control…), -1 si no la reporta.
 * 1) el kernel la publica para mouse/teclados/controles en /sys/class/power_supply (0 procesos);
 * 2) si no, BlueZ (Battery1) en "bluetoothctl info": "Battery Percentage: 0x5a (90)". */
static int
bt_battery(const char *mac, const char *info)
{
	char low[24];
	size_t i;
	for (i = 0; mac[i] && i < sizeof low - 1; i++) low[i] = (char)tolower((unsigned char)mac[i]);
	low[i] = 0;
	DIR *dir = opendir("/sys/class/power_supply");
	struct dirent *e;
	int pct = -1;
	while (dir && (e = readdir(dir)) && pct < 0) {
		char name[256];
		snprintf(name, sizeof name, "%s", e->d_name);
		for (char *c = name; *c; c++) *c = (char)tolower((unsigned char)*c);
		if (!strstr(name, low)) continue;
		char p[512];
		snprintf(p, sizeof p, "/sys/class/power_supply/%s/capacity", e->d_name);
		FILE *f = fopen(p, "r");
		if (f) { if (fscanf(f, "%d", &pct) != 1) pct = -1; fclose(f); }
	}
	if (dir) closedir(dir);
	if (pct >= 0) return pct;
	char buf[2048];
	if (!info) {
		bt_info(mac, buf, sizeof buf);
		info = buf;
	}
	const char *b = strstr(info, "Battery Percentage:");
	if (b && (b = strchr(b, '('))) pct = atoi(b + 1);
	return pct >= 0 && pct <= 100 ? pct : -1;
}

static void
load_bt(void)
{
	char out[4096];
	bt_waited = 0;
	ui_run_cmd("timeout 2 bluetoothctl show 2>/dev/null", out, sizeof out);
	s.bt_on = strstr(out, "Powered: yes") != NULL;
	char *buf = malloc(8192), conn[4096];
	ui_run_cmd("timeout 2 bluetoothctl devices Paired 2>/dev/null || timeout 2 bluetoothctl paired-devices 2>/dev/null", buf, 8192);
	ui_run_cmd("timeout 2 bluetoothctl devices Connected 2>/dev/null", conn, sizeof conn);
	bool conn_cmd = strstr(conn, "Device") || !*conn;
	s.ndevs = 0;
	for (char *line = strtok(buf, "\n"); line && s.ndevs < 16; line = strtok(NULL, "\n")) {
		if (strncmp(line, "Device ", 7)) continue;
		Dev *d = &s.devs[s.ndevs];
		snprintf(d->mac, sizeof d->mac, "%.17s", line + 7);
		snprintf(d->name, sizeof d->name, "%s", strlen(line) > 25 ? line + 25 : d->mac);
		d->battery = -1;
		char info[2048] = "";
		if (conn_cmd) d->connected = strstr(conn, d->mac) != NULL;
		else {
			bt_info(d->mac, info, sizeof info);
			d->connected = strstr(info, "Connected: yes") != NULL;
		}
		if (d->connected) d->battery = bt_battery(d->mac, *info ? info : NULL);
		if (!d->connected) *d->right = 0;
		else if (d->battery >= 0) snprintf(d->right, sizeof d->right, "%d%%  ·  conectado", d->battery);
		else snprintf(d->right, sizeof d->right, "conectado");
		s.ndevs++;
	}
	free(buf);
}

static void
hist_path(char *out, size_t cap, const char *suffix)
{
	const char *st = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
	if (st && *st) snprintf(out, cap, "%s/vanta/notifications%s", st, suffix);
	else snprintf(out, cap, "%s/.local/state/vanta/notifications%s", home ? home : "/tmp", suffix);
}

static void
ago(time_t t, char *out, size_t cap)
{
	long d = (long)(time(NULL) - t);
	if (d < 60) snprintf(out, cap, "ahora");
	else if (d < 3600) snprintf(out, cap, "hace %ld min", d / 60);
	else if (d < 86400) snprintf(out, cap, "hace %ld h", d / 3600);
	else { struct tm tm; localtime_r(&t, &tm); strftime(out, cap, "%d/%m %H:%M", &tm); }
}

/* historial propio (vanta-notify log, lo llama mako en cada notificación):
 * una línea por notificación "epoch<TAB>app<TAB>resumen<TAB>cuerpo", la más nueva al final */
static void
load_notif(void)
{
	char out[256], path[512];
	ui_run_cmd("makoctl mode 2>/dev/null", out, sizeof out);
	s.dnd = strstr(out, "do-not-disturb") != NULL;
	s.nnotes = s.nmore = 0;
	hist_path(path, sizeof path, "");
	FILE *f = fopen(path, "r");
	if (f) {
		/* anillo con las últimas 8 */
		char line[1024];
		int total = 0;
		while (fgets(line, sizeof line, f)) {
			if (!strchr(line, '\t')) continue;
			line[strcspn(line, "\n")] = 0;
			int i = total % 8;
			char *fld[4] = { line, NULL, NULL, NULL };
			for (int k = 1; k < 4; k++) {
				char *t = fld[k - 1] ? strchr(fld[k - 1], '\t') : NULL;
				if (t) { *t = 0; fld[k] = t + 1; }
			}
			ago((time_t)atol(fld[0]), s.notes[i].when, sizeof s.notes[i].when);
			ui_utf8_copy(s.notes[i].app, sizeof s.notes[i].app, fld[1] ? fld[1] : "", true);
			ui_utf8_copy(s.notes[i].sum, sizeof s.notes[i].sum, fld[2] ? fld[2] : "", true);
			ui_utf8_copy(s.notes[i].body, sizeof s.notes[i].body, fld[3] ? fld[3] : "", true);
			total++;
		}
		fclose(f);
		/* de la más nueva a la más vieja */
		int n = total < 6 ? total : 6;
		__typeof__(s.notes[0]) tmp[8];
		for (int k = 0; k < n; k++) tmp[k] = s.notes[(total - 1 - k) % 8];
		memcpy(s.notes, tmp, sizeof tmp[0] * (size_t)n);
		s.nnotes = n;
		s.nmore = total - n;
	}
	/* abrir el menú = visto: la campana de la barra deja de marcar nuevas */
	hist_path(path, sizeof path, ".seen");
	if ((f = fopen(path, "w"))) fclose(f);
	ui_spawn("vanta-status -r");
}


static void
load(void)
{
	switch (s.mode) {
	case M_WIFI: load_wifi(); break;
	case M_VOLUME: load_volume(); break;
	case M_BATTERY: load_battery(); break;
	case M_BT: load_bt(); break;
	case M_NOTIF: load_notif(); break;
	case M_SYSTEM: sysmenu_load(); break;
	case M_CALENDAR: horizon_load(); break;
	case M_POWER: {
		const char *rt = getenv("XDG_RUNTIME_DIR");
		char p[300];
		snprintf(p, sizeof p, "%s/vanta-hold", rt ? rt : "");
		s.hold = rt && !access(p, F_OK);
		s.hold_row = conf_get_int("AUTO_LOCK", 0) || conf_get_int("SCREEN_OFF", 0);
		struct passwd *u = getpwuid(getuid());
		ui_utf8_copy(s.user, sizeof s.user, u ? u->pw_name : "?", true);
		if (gethostname(s.host, sizeof s.host - 1)) s.host[0] = 0;
		s.uptime = read_int("/proc/uptime");
		break;
	}
	}
}

/* ------------------------------------------------------------------ */
/* drawing                                                             */

/* y: declared at the top */

/* cuadro de botón: relleno del color si está puesto, si no apenas teñido */
static void
tile(Ui *ui, Rect r, uint32_t c, bool on, bool hot)
{
	ui_rect(ui, r, 0, on ? c : ui_alpha(c, hot ? 0x30 : 0x10));
	ui_border(ui, r, 0, ui_alpha(c, on || hot ? 0xc0 : 0x60));
}

static bool
button(Ui *ui, Rect r, const char *label, bool on)
{
	bool h = ui_hover(ui, r);
	tile(ui, r, ui->th.accent, on, h);
	ui_text_in(ui, ui->font, r, label, on ? ui->th.accent_fg : ui->th.fg, 0);
	return h && ui->clicked;
}

/* interruptor cuadrado, a la derecha de r; el clic vale en todo r */
static bool
toggle(Ui *ui, Rect r, bool *v)
{
	Rect t = R(r.x + r.w - 44, r.y + (r.h - 22) / 2, 44, 22);
	bool hit = ui_hover(ui, r) && ui->clicked;
	if (hit) *v = !*v;
	tile(ui, t, ui->th.accent, *v, ui_hover(ui, r));
	ui_rect(ui, R(*v ? t.x + t.w - 19 : t.x + 3, t.y + 3, 16, 16), 0, *v ? ui->th.accent_fg : ui->th.dim);
	return hit;
}

static void
header(Ui *ui, const char *icon, const char *title, bool *v)
{
	ui_text(ui, ui->font_icon, PAD, y + 2, icon, ui->th.accent, 0);
	ui_text(ui, ui->font_big, PAD + 30, y - 2, title, ui->th.fg, ui->w - 120);
	if (v) toggle(ui, R(ui->w - BOX - 50, y, 50, 26), v);
	y += 44;
}

/* caja con título en y; deja y debajo de ella */
static Rect
box(Ui *ui, const char *title, int h, const char *side)
{
	Rect r = R(BOX, y, ui->w - 2 * BOX, h);
	ui_panel(ui, r, title, false, side);
	y += h + 10;
	return r;
}

/* fila de lista dentro de una caja */
static bool
row(Ui *ui, const char *icon, const char *label, const char *right, bool active)
{
	Rect r = R(BOX + 8, y, ui->w - 2 * BOX - 16, ROW - 2);
	bool h = ui_hover(ui, r);
	if (active || h) ui_rect(ui, r, 0, ui_alpha(ui->th.accent, active ? 0x2c : 0x18));
	if (active) ui_rect(ui, R(r.x, r.y, 3, r.h), 0, ui->th.accent);
	if (icon) ui_text_in(ui, ui->font_icon, R(r.x + 8, r.y, 22, r.h), icon, active ? ui->th.accent : ui->th.dim, 0);
	int rw = right && *right ? ui_text_width(ui->font_small, right) + 8 : 0;
	ui_text_in(ui, ui->font, R(r.x + 38, r.y, r.w - 46 - rw, r.h), label, ui->th.fg, -1);
	if (rw) ui_text_in(ui, ui->font_small, R(r.x + r.w - rw - 8, r.y, rw, r.h), right, ui->th.dim, 1);
	y += ROW;
	return h && ui->clicked;
}

/* línea suelta dentro de una lista vacía */
static void
empty_row(Ui *ui, const char *text)
{
	ui_text_in(ui, ui->font, R(BOX + 8, y, ui->w - 2 * BOX - 16, ROW - 2), text, ui->th.dim, 0);
	y += ROW;
}

static const char *
wifi_icon(int sig)
{
	return sig >= 70 ? "\U000f0928" : sig >= 50 ? "\U000f0925" : sig >= 30 ? "\U000f0922" : "\U000f091f";
}

static int
wifi_shown(void)
{
	return !s.wifi_on ? 0 : s.nnets < 7 ? s.nnets : 7;
}

static int
wifi_h(void)
{
	int n = wifi_shown();
	return UI_HEAD + 16 + (n ? n : 1) * ROW + (s.pw_for >= 0 && s.pw_for < n ? 42 : 0);
}

static void
page_wifi(Ui *ui)
{
	bool on = s.wifi_on;
	header(ui, "\U000f05a9", "Wi-Fi", &on);
	if (on != s.wifi_on && run_later(on ? "nmcli radio wifi on" : "nmcli radio wifi off", on ? "Encendiendo…" : "Apagando…"))
		s.wifi_on = on;
	Rect b = box(ui, "REDES", wifi_h(), NULL);
	int next = y, n_shown = wifi_shown(), pw_was = s.pw_for;
	y = b.y + UI_HEAD + 8;
	if (!n_shown) empty_row(ui, s.wifi_on ? "No hay redes a la vista" : "Wi-Fi apagado");
	for (int i = 0; i < n_shown; i++) {
		Net *n = &s.nets[i];
		char right[48];
		snprintf(right, sizeof right, "%s%s", n->active ? "conectada" : "", !n->active && *n->sec && strcmp(n->sec, "--") ? "\U000f033e" : "");
		if (row(ui, wifi_icon(n->signal), n->name, right, n->active || s.pw_for == i)) {
			char q[256], cmd[512];
			ui_shq(q, sizeof q, n->name);
			if (n->active) {
				snprintf(cmd, sizeof cmd, "nmcli con down id %s", q);
				run_later(cmd, "Desconectando…");
			} else if (n->known) {
				snprintf(cmd, sizeof cmd, "nmcli con up id %s", q);
				run_later(cmd, "Conectando…");
			} else if (!*n->sec || !strcmp(n->sec, "--")) {
				snprintf(cmd, sizeof cmd, "nmcli dev wifi connect %s", q);
				run_later(cmd, "Conectando…");
			} else if (strstr(n->sec, "802.1X")) {	/* de empresa: pide usuario, certificado… */
				snprintf(cmd, sizeof cmd, "%s -e nmtui", conf_get("TERMINAL", "kitty"));
				ui_spawn(cmd);
				ui_quit(ui);
			} else {
				s.pw_for = i;
				explicit_bzero(s.password, sizeof s.password);
				ui->focus = 0;
			}
		}
		if (s.pw_for == i) {
			Rect in = R(BOX + 8, y + 2, ui->w - 2 * BOX - 16 - 100, 34);
			/* ui_password es redondeado: se recortan sus puntas y los bordes van aparte */
			Rect mid = R(in.x, in.y + 6, in.w, in.h - 12);
			ui_rect(ui, R(in.x, in.y, in.w, 6), 0, ui->th.card);
			ui_rect(ui, R(in.x, mid.y + mid.h, in.w, 6), 0, ui->th.card);
			ui_clip(ui, &mid);
			bool enter = ui_password(ui, R(in.x, in.y - 2, in.w, in.h + 4), s.password, sizeof s.password, "contraseña")
				     && ui->key == XKB_KEY_Return;
			ui_clip(ui, NULL);
			if (!ui->focus && !enter && !*s.password) {	/* focus it right away */
				ui->focus = ui->next_id;
				ui->dirty = true;
			}
			ui_border(ui, in, 0, ui_alpha(ui->th.accent, ui->focus == ui->next_id ? 0xff : 0x60));
			if (button(ui, R(in.x + in.w + 8, in.y, 92, 34), "Conectar", true) || enter) {
				/* la contraseña va por stdin: como argumento la vería cualquiera
				 * en la lista de procesos. La pregunta de nmcli sale por stdout. */
				char q[256], cmd[400], pw[sizeof s.password + 1];
				ui_shq(q, sizeof q, n->name);
				snprintf(cmd, sizeof cmd, "nmcli -w 45 --ask dev wifi connect %s 2>&1 >/dev/null", q);
				snprintf(pw, sizeof pw, "%s\n", s.password);
				if (run_job(cmd, "Conectando…", pw)) {
					explicit_bzero(s.password, sizeof s.password);
					s.pw_for = -1;
				}
				explicit_bzero(pw, sizeof pw);
			}
			y += 42;
		}
	}
	if (s.pw_for != pw_was) ui->dirty = true;	/* la caja cambia de alto */
	y = next;
	int bw = (ui->w - 2 * BOX - 8) / 2;
	if (button(ui, R(BOX, y, bw, 32), "Buscar redes", false))
		run_later("nmcli dev wifi rescan; sleep 2", "Buscando redes…");
	if (button(ui, R(BOX + bw + 8, y, bw, 32), "Más opciones", false)) {
		char c[256];
		snprintf(c, sizeof c, "%s -e nmtui", conf_get("TERMINAL", "kitty"));
		ui_spawn(c);
		ui_quit(ui);
	}
	y += 42;
}

/* bloques inclinados que se arrastran, como en modules.c, desde x y con el
 * porcentaje pegado a right (0 = sin él); true mientras cambia */
static bool
meter(Ui *ui, int x, int w, int right, int *v, int min, bool muted, bool *held)
{
	Rect b = R(x, y + 2, w / 9 * 9, 26);	/* bloques enteros: el final es 100 */
	Rect hit = R(b.x - 8, y - 4, b.w + 16, 38);
	int old = *v;
	if (ui->pressed && ui_hover(ui, hit)) *held = true;
	if (*held && (ui->mdown || ui->clicked)) {
		int n = (ui->mx - b.x) * 100 / b.w;
		*v = n < min ? min : n > 100 ? 100 : n;
	} else if (ui_hover(ui, hit) && ui->scroll) {
		int n = *v - 5 * ui->scroll;
		*v = n < min ? min : n > 100 ? 100 : n;
	}
	if (!ui->mdown) *held = false;
	ui_blocks(ui, R(b.x, y + 10, b.w, 10), &(BlockSeg){ *v, muted ? ui_alpha(ui->th.dim, 0x90) : 0 }, 1);
	if (right) {
		char t[8];
		snprintf(t, sizeof t, "%d%%", *v);
		ui_text_in(ui, ui->font_small, R(right - 40, y, 40, 30), t, muted ? ui->th.dim : ui->th.fg, 1);
	}
	return *v != old;
}

/* tres cifras de 7 segmentos y "%"; las de delante, apagadas */
static void
percent(Ui *ui, int x, int top, int v, int dw, int h, int gap, int px, uint32_t on)
{
	int d[3] = { v >= 100 ? v / 100 % 10 : -1, v >= 10 ? v / 10 % 10 : -1, v < 0 ? -1 : v % 10 };
	for (int i = 0; i < 3; i++) ui_digit(ui, R(x + i * (dw + gap), top, dw, h), d[i], on, ui_alpha(ui->th.accent, 0x14));
	ui_text(ui, ui_font(px, 'n'), x + 3 * (dw + gap), top + h - ui_font(px, 'n')->height, "%", on, 0);
}

#define CHAN_H (UI_HEAD + 64)

/* caja de una salida o entrada de sonido; 1 = silenciar, 2 = volumen cambiado */
static int
channel(Ui *ui, const char *title, const char *icon, int *v, bool muted, bool *held)
{
	Rect r = box(ui, title, CHAN_H, muted ? "silenciado" : NULL);
	int next = y, got = 0, top = r.y + UI_HEAD;
	Rect m = R(r.x + 10, top + 10, 44, 44);
	bool h = ui_hover(ui, m);
	tile(ui, m, ui->th.accent, muted, h);
	ui_text_in(ui, ui_font(22, 'i'), m, icon, muted ? ui->th.accent_fg : ui->th.accent, 0);
	if (h && ui->clicked) got = 1;
	y = top + 17;
	if (meter(ui, r.x + 66, 180, 0, v, 0, muted, held)) got |= 2;
	percent(ui, r.x + r.w - 86, top + 16, *v, 16, 32, 5, 15, muted ? ui_alpha(ui->th.dim, 0x90) : ui->th.accent);
	y = next;
	return got;
}

static int
sinks_h(void)
{
	return s.nsinks > 1 ? UI_HEAD + 16 + (s.nsinks < 5 ? s.nsinks : 5) * ROW : 0;
}

static void
page_volume(Ui *ui)
{
	header(ui, "\U000f057e", "Sonido", NULL);
	char c[160];
	int got = channel(ui, "SALIDA", s.vol_mute ? "\U000f0581" : "\U000f057e", &s.vol, s.vol_mute, &s.vol_drag);
	if (got & 1) {
		ui_spawn("vanta-action mute");
		s.vol_mute = !s.vol_mute;
		ui->dirty = true;
	}
	if (got & 2) {
		snprintf(c, sizeof c, "wpctl set-volume @DEFAULT_AUDIO_SINK@ %d%% && vanta-status -r", s.vol);
		ui_spawn_last(0, c);
	}
	got = channel(ui, "MICRÓFONO", s.mic_mute ? "\U000f036d" : "\U000f036c", &s.mic, s.mic_mute, &s.mic_drag);
	if (got & 1) {
		ui_spawn("wpctl set-mute @DEFAULT_AUDIO_SOURCE@ toggle");
		s.mic_mute = !s.mic_mute;
		ui->dirty = true;
	}
	if (got & 2) {
		snprintf(c, sizeof c, "wpctl set-volume @DEFAULT_AUDIO_SOURCE@ %d%%", s.mic);
		ui_spawn_last(1, c);
	}
	if (!sinks_h()) return;
	Rect b = box(ui, "DISPOSITIVO", sinks_h(), NULL);
	int next = y;
	y = b.y + UI_HEAD + 8;
	for (int i = 0; i < s.nsinks && i < 5; i++)
		if (row(ui, s.sinks[i].def ? "\U000f0134" : "\U000f0130", s.sinks[i].name, NULL, s.sinks[i].def)) {
			snprintf(c, sizeof c, "wpctl set-default %d", s.sinks[i].id);
			run_later(c, "Cambiando salida…");
		}
	y = next;
}

/* Energía: cajas como las de Diagnóstico. Los altos sirven también para main() */
#define BAT_H 116
#define BRI_ROW 50

static int
bright_h(void)
{
	int n = s.nmons ? s.nmons : s.mon_state ? 1 : 0;	/* 1: "Buscando monitores…" */
	return n ? UI_HEAD + 12 + n * BRI_ROW : 0;
}

static int
profile_h(void)
{
	return !s.prof_on ? 0 : s.prof_note ? UI_HEAD + 44 : UI_HEAD + 78;
}

static void
battery_box(Ui *ui, Rect r)
{
	const Theme *t = &ui->th;
	ui_panel(ui, r, "BATERÍA", false, NULL);
	bool low = s.bat >= 0 && s.bat < 15;
	uint32_t on = low ? t->warn : t->accent;
	int v = s.bat > 100 ? 100 : s.bat, x = r.x + 16 + 3 * 30, top = r.y + UI_HEAD + 12;
	percent(ui, r.x + 16, top, v, 22, 40, 8, 20, on);
	int tx = x + 32, tw = r.x + r.w - 12 - tx;
	ui_text_in(ui, ui->font, R(tx, top, tw, *s.bat_time ? 22 : 40), s.bat_state, t->fg, 1);
	if (*s.bat_time) ui_text_in(ui, ui->font_small, R(tx, top + 22, tw, 18), s.bat_time, t->dim, 1);
	ui_blocks(ui, R(r.x + 14, top + 52, (r.w - 28) / 9 * 9, 10), &(BlockSeg){ v, low ? t->warn : 0 }, 1);
}

static void
bright_box(Ui *ui, Rect r)
{
	const Theme *t = &ui->th;
	ui_panel(ui, r, "BRILLO", false, NULL);
	y = r.y + UI_HEAD + 8;
	if (!s.nmons) {
		ui_text_in(ui, ui->font_small, R(r.x, y, r.w, BRI_ROW), "Buscando monitores…", t->dim, 0);
		return;
	}
	for (int i = 0; i < s.nmons; i++) {
		int ry = r.y + UI_HEAD + 8 + i * BRI_ROW, x = r.x + 38, w = r.w - 48;
		bool panel = !strcmp(s.mons[i].id, "panel");
		ui_text_in(ui, ui->font_icon, R(r.x + 10, ry, 22, 18), panel ? "\U000f0322" : "\U000f0379", t->accent, 0);
		/* el nombre cede sitio a la salida */
		int ow = *s.mons[i].out ? ui_text_width(ui->font_small, s.mons[i].out) + 10 : 0;
		int nw = ui_text(ui, ui->font_small, x, ry + (18 - ui->font_small->height) / 2, s.mons[i].name, t->fg, w - ow);
		ui_text(ui, ui->font_small, x + nw + 10, ry + (18 - ui->font_small->height) / 2, s.mons[i].out, t->dim, 0);
		y = ry + 14;
		if (meter(ui, x, r.w - 94, r.x + r.w - 10, &s.mons[i].pct, 1, false, &s.mons[i].held))
			s.mons[i].pending = true;
		/* el panel es instantáneo; DDC es lento: se manda al soltar */
		if (s.mons[i].pending && (panel || !ui->mdown)) {
			char c[96], q[80];
			if (panel) {
				s.bright = s.mons[i].pct;
				snprintf(c, sizeof c, "brightnessctl -q set %d%%", s.mons[i].pct);
			} else {
				ui_shq(q, sizeof q, s.mons[i].id);
				snprintf(c, sizeof c, "vanta-bright set %s %d", q, s.mons[i].pct);
			}
			ui_spawn_last(i & 3, c);	/* una fila, un turno: gana lo último */
			s.mons[i].pending = false;
		}
	}
}

static void
profile_box(Ui *ui, Rect r)
{
	const Theme *t = &ui->th;
	ui_panel(ui, r, "PERFIL", false, NULL);
	if (s.prof_note) {
		ui_text_in(ui, ui->font_small, R(r.x + 10, r.y + UI_HEAD + 2, r.w - 20, r.h - UI_HEAD - 2), s.prof_note, t->dim, 0);
		return;
	}
	int n = s.prof_has[0] + s.prof_has[1] + s.prof_has[2], bw = (r.w - 24 - (n - 1) * 8) / n;
	for (int i = 0, x = r.x + 12; i < 3; i++) {
		if (!s.prof_has[i]) continue;
		Rect b = R(x, r.y + UI_HEAD + 12, bw, 56);
		bool act = s.profile == i, hot = ui_hover(ui, b);
		tile(ui, b, t->accent, act, hot);
		ui_text_in(ui, ui_font(22, 'i'), R(b.x, b.y + 6, b.w, 26), profile_icons[i], act ? t->accent_fg : t->accent, 0);
		ui_text_in(ui, ui->font_small, R(b.x, b.y + 32, b.w, 18), profile_names[i], act ? t->accent_fg : t->fg, 0);
		if (hot && ui->clicked && !act) {
			char c[96];
			snprintf(c, sizeof c, "powerprofilesctl set %s", profiles[i]);
			/* se marca ya; al terminar se vuelve a leer y queda el que de verdad esté */
			if (run_later(c, "Cambiando perfil…")) { s.profile = i; ui->dirty = true; }
		}
		x += bw + 8;
	}
}

static void
page_battery(Ui *ui)
{
	header(ui, "\U000f0079", "Energía", NULL);
	int w = ui->w - 2 * BOX, top = y, h;
	if (s.has_bat) {
		battery_box(ui, R(BOX, top, w, BAT_H));
		top += BAT_H + 10;
	}
	if ((h = bright_h())) {
		bright_box(ui, R(BOX, top, w, h));
		top += h + 10;
	}
	if ((h = profile_h())) {
		profile_box(ui, R(BOX, top, w, h));
		top += h + 10;
	}
	y = top;
	if (!s.has_bat && !bright_h() && !s.prof_on) {
		ui_text(ui, ui->font, PAD, y, "Sin batería ni brillo que controlar", ui->th.dim, 0);
		y += 30;
	}
}

/* Apagado: caja de la sesión, rejilla de botones y la de la pantalla */
#define SES_H (UI_HEAD + 60)
#define ACT_H (UI_HEAD + 204)
#define HOLD_H (UI_HEAD + 52)
#define POWER_TOP 16

/* sitio de cada botón: 0-2 arriba, 3-4 abajo, 5 la fila de la pantalla */
static Rect
power_rect(Ui *ui, int i)
{
	int x = BOX + 8, w = ui->w - 2 * x, top = POWER_TOP + SES_H + 10 + UI_HEAD + 10;
	if (i < 3) return R(x + i * ((w - 16) / 3 + 8), top, (w - 16) / 3, 80);
	if (i < 5) return R(x + (i - 3) * ((w - 8) / 2 + 8), top + 88, (w - 8) / 2, 96);
	return R(x, POWER_TOP + SES_H + 10 + ACT_H + 10 + UI_HEAD + 8, w, ROW);
}

/* texto que se lee encima de c: el fondo o la letra del tema, el que más contraste */
static uint32_t
ink(const Theme *t, uint32_t c)
{
	if (c == t->accent) return t->accent_fg;
#define LUM(v) ((int)(((v) >> 24) * 3 + (((v) >> 16) & 0xff) * 6 + (((v) >> 8) & 0xff)))
	return (abs(LUM(c) - LUM(t->bg)) > abs(LUM(c) - LUM(t->fg)) ? t->bg : t->fg) | 0xff;
}

#define FACE 38

/* usuario, equipo y cuánto lleva encendido (h:mm) */
static void
session_box(Ui *ui)
{
	const Theme *t = &ui->th;
	Rect r = box(ui, "SESIÓN", SES_H, NULL);
	int top = r.y + UI_HEAD, right = r.x + r.w - 14;
	if (s.uptime >= 0) {
		int hours = s.uptime / 3600, min = s.uptime / 60 % 60, n = 1;
		for (int v = hours; v >= 10; v /= 10) n++;
		int x = right - (n + 2) * 17 - 8, at = x;
		uint32_t off = ui_alpha(t->accent, 0x14);
		for (int i = n - 1, v = hours; i >= 0; i--, v /= 10)
			ui_digit(ui, R(x + i * 17, top + 10, 13, 26), v % 10, t->accent, off);
		x += n * 17;
		ui_rect(ui, R(x + 2, top + 18, 3, 3), 0, t->accent);
		ui_rect(ui, R(x + 1, top + 27, 3, 3), 0, t->accent);
		x += 8;
		ui_digit(ui, R(x, top + 10, 13, 26), min / 10, t->accent, off);
		ui_digit(ui, R(x + 17, top + 10, 13, 26), min % 10, t->accent, off);
		ui_text_in(ui, ui->font_small, R(right - 100, top + 39, 100, 16), "encendido", t->dim, 1);
		right = at < right - 80 ? at : right - 80;
	}
	int tx = r.x + 58, tw = right - 12 - tx;
	char host[80] = "";
	if (*s.host) snprintf(host, sizeof host, "en %s", s.host);
	/* aquí y no en load(): la escala HiDPI no se sabe hasta que hay ventana */
	if (s.face_px != ui_px(FACE)) {
		char p[600];
		ui_face_path(p, sizeof p);
		if (s.face) pixman_image_unref(s.face);
		s.face = ui_load_face(p, s.face_px = ui_px(FACE));
	}
	if (s.face) {
		int fy = top + (r.h - UI_HEAD - FACE) / 2;
		ui_image(ui, s.face, R(r.x + 11, fy, FACE, FACE));
		ui_border(ui, R(r.x + 10, fy - 1, FACE + 2, FACE + 2), FACE / 2 + 1, t->accent);
	} else
		ui_text_in(ui, ui_font(30, 'i'), R(r.x + 12, top + 2, 34, r.h - UI_HEAD - 2), "\U000f0004", t->accent, 0);
	ui_text_in(ui, ui->font_big, R(tx, top + 10, tw, 26), s.user, t->fg, -1);
	ui_text_in(ui, ui->font_small, R(tx, top + 36, tw, 18), host, t->dim, -1);
}

static void
page_power(Ui *ui)
{
	static const struct { const char *icon, *label, *cmd; } items[] = {
		{ "\U000f033e", "Bloquear", "vanta-lock" },
		{ "\U000f0904", "Suspender", "vanta-power suspend" },
		{ "\U000f0343", "Cerrar sesión", "vanta-power logout" },
		{ "\U000f0709", "Reiniciar", "vanta-power reboot" },
		{ "\U000f0425", "Apagar", "vanta-power poweroff" },
	};
	/* a dónde lleva cada flecha, sin y con la fila de la pantalla */
	static const signed char right[] = { 1, 2, 0, 4, 3, 5 }, left[] = { 2, 0, 1, 4, 3, 5 },
		down[2][6] = { { 3, 3, 4, 0, 2 }, { 3, 3, 4, 5, 5, 0 } },
		up[2][6] = { { 3, 3, 4, 0, 2 }, { 5, 5, 5, 0, 2, 3 } };
	/* sel: botón marcado (-1 = ninguno: se abrió con el ratón); 5 = la de no apagar */
	static int confirm = -1, sel = -2, px = -1, py = -1;
	static bool by_key;	/* cómo se pidió la confirmación */
	static struct timespec enter_at;
	const Theme *t = &ui->th;
	int n = s.hold_row ? 6 : 5, act = -1;
	if (sel == -2) sel = getenv("VANTA_X") ? -1 : 0;

	/* el ratón marca solo si se mueve: al abrirse centrado bajo el puntero no
	 * le quita la marca al teclado */
	if (ui->mx != px || ui->my != py) {
		if (px >= 0 && py >= 0)
			for (int i = 0; i < n; i++)
				if (ui_hover(ui, power_rect(ui, i))) sel = i;
		px = ui->mx;
		py = ui->my;
	}
	uint32_t k = ui->key;
	bool fwd = k == XKB_KEY_Down || k == XKB_KEY_Right || k == XKB_KEY_Tab;
	bool back = k == XKB_KEY_Up || k == XKB_KEY_Left || k == XKB_KEY_ISO_Left_Tab;
	if (sel < 0 && (fwd || back)) sel = fwd ? 0 : n - 1;
	else if (k == XKB_KEY_Tab) sel = (sel + 1) % n;
	else if (k == XKB_KEY_ISO_Left_Tab) sel = (sel + n - 1) % n;
	else if (k == XKB_KEY_Right) sel = right[sel];
	else if (k == XKB_KEY_Left) sel = left[sel];
	else if (k == XKB_KEY_Down) sel = down[s.hold_row][sel];
	else if (k == XKB_KEY_Up) sel = up[s.hold_row][sel];
	if (k == XKB_KEY_Return || k == XKB_KEY_KP_Enter) {
		/* ui.c repite las teclas y no dice cuál es repetida: un Intro pegado al
		 * anterior no cuenta (dwl repite a los 600 ms y luego sin parar) */
		struct timespec now;
		clock_gettime(CLOCK_MONOTONIC, &now);
		long ms = (now.tv_sec - enter_at.tv_sec) * 1000 + (now.tv_nsec - enter_at.tv_nsec) / 1000000;
		enter_at = now;
		if (ms > 800 && sel >= 0) { act = sel; by_key = true; }
	}
	for (int i = 0; i < n; i++)
		if (ui->clicked && ui_hover(ui, power_rect(ui, i))) { act = sel = i; by_key = false; }
	if (confirm >= 0 && sel != confirm) confirm = -1;

	/* se decide antes de dibujar: la confirmación sale en este mismo cuadro */
	if (act >= 0 && act != confirm) confirm = -1;
	if (act == 5) {
		s.hold = !s.hold;
		ui_spawn(s.hold ? "exec vanta-idle hold on" : "exec vanta-idle hold off");
	} else if (act >= 2 && confirm != act) {	/* logout/reboot/poweroff ask once */
		confirm = act;
	} else if (act >= 0) {
		ui_spawn(items[act].cmd);
		ui_quit(ui);
	}

	session_box(ui);
	box(ui, "ENERGÍA", ACT_H, NULL);
	for (int i = 0; i < 5; i++) {
		Rect r = power_rect(ui, i);
		uint32_t c = i == 4 ? t->warn : t->accent, fg = t->fg, icon = c;
		bool ask = confirm == i, mark = sel == i;
		/* los de abajo pesan más, y Apagar lleva su color */
		ui_rect(ui, r, 0, ask ? c : ui_alpha(c, mark ? 0x48 : i >= 3 ? 0x20 : 0x10));
		ui_border(ui, r, 0, ui_alpha(c, mark ? 0xff : i >= 3 ? 0x90 : 0x60));
		if (mark) ui_border(ui, R(r.x + 1, r.y + 1, r.w - 2, r.h - 2), 0, c);
		if (ask) fg = icon = ink(t, c);
		int top = r.y + (r.h - 80) / 2;
		ui_text_in(ui, ui_font(i >= 3 ? 36 : 28, 'i'), ask ? R(r.x, top + 6, r.w, 28) : R(r.x, top + 8, r.w, 42),
			   items[i].icon, icon, 0);
		ui_text_in(ui, ask ? ui_font(16, 'b') : ui->font, R(r.x + 2, top + (ask ? 36 : 52), r.w - 4, 20),
			   ask ? "¿Seguro?" : items[i].label, fg, 0);
		if (ask)
			ui_text_in(ui, ui->font_small, R(r.x + 2, top + 56, r.w - 4, 18),
				   by_key ? "Intro otra vez" : "Clic otra vez", fg, 0);
	}
	if (!s.hold_row) return;
	box(ui, "PANTALLA", HOLD_H, NULL);
	int next = y;
	y = power_rect(ui, 5).y;
	bool v = s.hold, clicked = ui->clicked;
	row(ui, "\U000f0176", "No apagar la pantalla", NULL, sel == 5);
	ui->clicked = false;	/* solo el dibujo: el clic ya está contado */
	Rect r = power_rect(ui, 5);
	toggle(ui, R(r.x, r.y, r.w - 8, ROW - 2), &v);
	ui->clicked = clicked;
	y = next;
}

static int
bt_h(void)
{
	return UI_HEAD + 16 + (s.ndevs ? s.ndevs < 7 ? s.ndevs : 7 : 1) * ROW;
}

static void
page_bt(Ui *ui)
{
	bool on = s.bt_on;
	header(ui, "\U000f00af", "Bluetooth", &on);
	if (on != s.bt_on && run_later(on ? "bluetoothctl power on" : "bluetoothctl power off", on ? "Encendiendo…" : "Apagando…"))
		s.bt_on = on;
	Rect b = box(ui, "DISPOSITIVOS", bt_h(), NULL);
	int next = y;
	y = b.y + UI_HEAD + 8;
	if (!s.ndevs) empty_row(ui, "Sin dispositivos emparejados");
	for (int i = 0; i < s.ndevs && i < 7; i++) {
		Dev *d = &s.devs[i];
		if (row(ui, d->connected ? "\U000f00b1" : "\U000f00af", d->name, d->right, d->connected)) {
			char c[128];
			char q[80];
			ui_shq(q, sizeof q, d->mac);
			snprintf(c, sizeof c, "bluetoothctl %s %s", d->connected ? "disconnect" : "connect", q);
			run_later(c, d->connected ? "Desconectando…" : "Conectando…");
		}
	}
	y = next;
	if (button(ui, R(BOX, y, ui->w - 2 * BOX, 32), "Emparejar nuevo (bluetoothctl)", false)) {
		char c[256];
		snprintf(c, sizeof c, "%s -e bluetoothctl", conf_get("TERMINAL", "kitty"));
		ui_spawn(c);
		ui_quit(ui);
	}
	y += 42;
}

/* el botón de borrar va arriba: con la pantalla baja se cortan los avisos, no él */
#define MODE_H (UI_HEAD + 88)

static int
notes_h(void)
{
	return UI_HEAD + 16 + (s.nnotes ? s.nnotes * NOTE - 4 : ROW) + (s.nmore ? 24 : 0);
}

static void
page_notif(Ui *ui)
{
	bool dnd = s.dnd;
	header(ui, "\U000f009a", "Notificaciones", NULL);
	Rect b = box(ui, "AVISOS", MODE_H, NULL);
	int next = y;
	y = b.y + UI_HEAD + 8;
	row(ui, dnd ? "\U000f009b" : "\U000f009a", "No molestar", NULL, dnd);
	if (toggle(ui, R(b.x + 8, b.y + UI_HEAD + 8, b.w - 24, ROW - 2), &dnd)) {
		s.dnd = dnd;
		conf_set("NOTIFY_MUTE", dnd ? "1" : "0");
		ui_spawn(dnd ? "makoctl mode -a do-not-disturb; vanta-status -r" : "makoctl mode -r do-not-disturb; vanta-status -r");
		ui->dirty = true;
	}
	if (button(ui, R(b.x + 8, y + 4, b.w - 16, 32), "Borrar historial", false)) {
		ui_spawn("vanta-notify clear");
		s.nnotes = s.nmore = 0;
		ui->dirty = true;
	}
	y = next;
	b = box(ui, "HISTORIAL", notes_h(), NULL);
	next = y;
	y = b.y + UI_HEAD + 8;
	if (!s.nnotes) empty_row(ui, "Sin notificaciones");
	for (int i = 0; i < s.nnotes; i++) {
		Rect r = R(b.x + 8, y, b.w - 16, NOTE - 4);
		int tx = r.x + 12, tw = r.w - 20;
		ui_rect(ui, r, 0, ui_alpha(ui->th.accent, 0x14));
		ui_rect(ui, R(r.x, r.y, 3, r.h), 0, ui_alpha(ui->th.accent, 0xa0));
		int ww = ui_text_width(ui->font_small, s.notes[i].when);
		ui_text(ui, ui->font_small, tx, y + 2, *s.notes[i].app ? s.notes[i].app : "Notificación", ui->th.accent, tw - ww - 12);
		ui_text(ui, ui->font_small, tx + tw - ww, y + 2, s.notes[i].when, ui->th.dim, 0);
		ui_text(ui, ui->font, tx, y + 19, s.notes[i].sum, ui->th.fg, tw);
		if (*s.notes[i].body) ui_text(ui, ui->font_small, tx, y + 37, s.notes[i].body, ui->th.dim, tw);
		y += NOTE;
	}
	if (s.nmore > 0) {
		char m[64];
		snprintf(m, sizeof m, "y %d más  ·  vanta-notify history", s.nmore);
		if (s.nnotes) y -= 4;
		ui_text_in(ui, ui->font_small, R(b.x, y + 4, b.w, 20), m, ui->th.dim, 0);
	}
	y = next;
}

static int content_h;	/* 0 = aún no se ha dibujado: vale el alto de main() */

static void
frame(Ui *ui, void *data)
{
	(void)data;
	if (s.mode == M_SYSTEM) { sysmenu_frame(ui); return; }
	if (s.mode == M_CALENDAR) { horizon_frame(ui); return; }
	if (ui->key == XKB_KEY_Escape && !ui->focus) { ui_quit(ui); return; }
	y = PAD + 2;
	switch (s.mode) {
	case M_WIFI: page_wifi(ui); break;
	case M_VOLUME: page_volume(ui); break;
	case M_BATTERY: page_battery(ui); break;
	case M_POWER: y = POWER_TOP; page_power(ui); break;
	case M_BT: page_bt(ui); break;
	case M_NOTIF: page_notif(ui); break;
	}
	/* en Energía no: el botón ya queda marcado y así la ventana no salta */
	bool toast = *s.pending_msg && s.mode != M_BATTERY;
	if (toast) {
		Rect r = R(10, ui->h - 44, ui->w - 20, 34);
		ui_rect(ui, r, 0, ui->th.fg | 0xff);
		ui_text_in(ui, ui->font_small, r, s.pending_msg, ui->th.bg | 0xff, 0);
	} else if (*s.msg) {
		ui_text_in(ui, ui->font_small, R(PAD, ui->h - 30, ui->w - 2 * PAD, 20), s.msg, ui->th.dim, 0);
	}
	content_h = y + (*s.msg ? 30 : 0) + (toast ? 44 : 0) + 6;
	if (content_h < 90) content_h = 90;
}

static int
idle(Ui *ui, void *data)
{
	(void)data;
	if (s.mode == M_SYSTEM) return sysmenu_idle(ui);
	if (s.mode == M_CALENDAR) return horizon_idle(ui);
	/* fit the height to what was drawn (the start size is only a guess) */
	if (content_h && (content_h > ui->h + 2 || content_h < ui->h - 2))
		ui_resize(ui, ui->w, content_h);
	if (*s.pending_msg) {
		if (!ui_job_done(&s.job)) return 60;
		s.job.out[strcspn(s.job.out, "\n")] = 0;
		s.msg[0] = s.pending_msg[0] = 0;
		if (s.job.rc) snprintf(s.msg, sizeof s.msg, "%s", *s.job.out ? s.job.out : "No se pudo");
		s.pw_for = -1;		/* la lista cambia de orden: la contraseña iría a otra red */
		load();
		ui->dirty = true;
	}
	if (s.mon_state == 1 && ui_job_done(&s.mon_job)) s.mon_state = 2;
	/* las filas no se mueven bajo el ratón: si arrastras, se espera a que sueltes */
	if (s.mon_state == 2 && !ui->mdown && !ui->clicked) {
		read_mons(s.mon_job.out);
		s.mon_state = 0;
		ui->dirty = true;
	}
	return s.mon_state ? 60 : -1;
}

int
main(int argc, char **argv)
{
	s.mode = -1;
	for (int i = 0; argc > 1 && i < (int)(sizeof mode_names / sizeof *mode_names); i++)
		if (!strcmp(argv[1], mode_names[i])) s.mode = i;
	if (s.mode < 0) {
		fprintf(stderr, "uso: vanta-popup wifi|volume|battery|calendar|power|bluetooth|notif|system\n");
		return 1;
	}
	/* the same icon closes it; another icon swaps it */
	char prev[16] = "";
	FILE *pf;
	char path[256];
	const char *rt = getenv("XDG_RUNTIME_DIR");
	snprintf(path, sizeof path, "%s/vanta-popup.mode", rt ? rt : "/tmp");
	if ((pf = fopen(path, "r"))) { if (fgets(prev, sizeof prev, pf)) prev[strcspn(prev, "\n")] = 0; fclose(pf); }
	if (ui_toggle_instance("vanta-popup") && !strcmp(prev, argv[1]))
		return 0;
	if ((pf = fopen(path, "w"))) { fprintf(pf, "%s\n", argv[1]); fclose(pf); }

	conf_load();
	s.pw_for = -1;
	load();

	/* cada página sabe sus altos: 64 de cabecera, las cajas con su separación y 6 al final */
	int h = 200, w = PW;
	switch (s.mode) {
	case M_WIFI: h = 64 + wifi_h() + 10 + 42 + 6; break;
	case M_VOLUME: h = 64 + 2 * (CHAN_H + 10) + (sinks_h() ? sinks_h() + 10 : 0) + 6; break;
	case M_BATTERY:
		h = 64 + (s.has_bat ? BAT_H + 10 : 0) + (bright_h() ? bright_h() + 10 : 0) + (profile_h() ? profile_h() + 10 : 0) + 6;
		if (!s.has_bat && !bright_h() && !s.prof_on) h += 30;
		break;
	case M_CALENDAR: horizon_size(&w, &h); break;
	case M_SYSTEM: w = SYSMENU_W; h = SYSMENU_H; break;
	case M_POWER: h = POWER_TOP + SES_H + 10 + ACT_H + 10 + (s.hold_row ? HOLD_H + 10 : 0) + 6; break;
	case M_BT: h = 64 + bt_h() + 10 + 42 + 6; break;
	case M_NOTIF: h = 64 + MODE_H + 10 + notes_h() + 10 + 6; break;
	}
	if (h < 140) h = 140;

	const char *ex = getenv("VANTA_X");
	UiAnchor at = {
		.x = ex ? atoi(ex) : -1,
		.y = getenv("VANTA_Y") ? atoi(getenv("VANTA_Y")) : ui_bar_space() + 4,
		.edge = ui_bar_edge(),
		.margin = getenv("VANTA_MARGIN") ? atoi(getenv("VANTA_MARGIN")) : 10,
		.output = getenv("VANTA_OUTPUT"),
		.close_outside = true,
	};
	if (!ex) {
		/* opened from a key: top right, under the bar; the power menu, centred */
		at.x = s.mode == M_POWER ? -1 : 100000;
	}
	Ui ui;
	if (ui_init_at(&ui, "vanta-popup", w, h, &at) < 0)
		return 1;
	ui_run(&ui, frame, idle, NULL);
	explicit_bzero(s.password, sizeof s.password);	/* cerrado sin conectar */
	ui_finish(&ui);
	unlink(path);
	return 0;
}
