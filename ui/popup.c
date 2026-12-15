/* vanta-popup: small menus that open right under a bar icon.
 *   vanta-popup wifi|volume|battery|calendar|power|bluetooth|notif
 * dwlb exports VANTA_X/VANTA_Y/VANTA_OUTPUT/VANTA_BOTTOM for the click, so the
 * popup lands under the icon on the right monitor. A click outside or Esc
 * closes it; the same icon toggles it. Data is read once when it opens. */
#include <ctype.h>
#include <dirent.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "ui.h"

#define PW 340
#define PAD 18
static int y;	/* running y of the page being drawn */

enum { M_WIFI, M_VOLUME, M_BATTERY, M_CALENDAR, M_POWER, M_BT, M_NOTIF, M_SYSTEM };
static const char *mode_names[] = { "wifi", "volume", "battery", "calendar", "power", "bluetooth", "notif", "system" };

typedef struct { char name[96]; int signal; char sec[32]; bool active, known; } Net;
typedef struct { int id; char name[96]; bool def; } Sink;
typedef struct { char mac[24]; char name[80]; bool connected; int battery; char right[40]; } Dev;

static struct {
	int mode;
	char pending[512], pending_msg[96], msg[160];
	bool pending_drawn;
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
	Sink sinks[12];
	int nsinks;

	/* battery */
	int bat;
	char bat_state[32], bat_time[48];
	bool has_bat;
	int bright, bright_max;
	char bl_dir[256];
	struct { char id[16], name[64]; int pct; bool pending; } mons[6];	/* vanta-bright list */
	int nmons;
	int profile;		/* -1 none */

	/* calendar */
	int cal_y, cal_m;

	/* bluetooth */
	bool bt_on;
	Dev devs[16];
	int ndevs;

	/* system */
	char distro[96], base[96], dicon[8], kernel[96], cpu[128], gpu[128], shell[32], wm[32], pkgs[32], up[48], ram[48];
	long mem_used, mem_total, disk_used, disk_total;	/* MiB */
	int temp;		/* °C, -1 unknown */

	/* notifications */
	bool dnd;
	struct { char app[48], sum[120], body[160], when[24]; } notes[8];
	int nnotes, nmore;
} s;

static const char *profiles[] = { "power-saver", "balanced", "performance" };
static const char *profile_names[] = { "Ahorro", "Normal", "Rendimiento" };

static bool
have(const char *bin)
{
	char c[128];
	snprintf(c, sizeof c, "command -v %s >/dev/null 2>&1", bin);
	return system(c) == 0;
}

static void
run_later(const char *cmd, const char *msg)
{
	snprintf(s.pending, sizeof s.pending, "%s", cmd);
	snprintf(s.pending_msg, sizeof s.pending_msg, "%s", msg);
	s.pending_drawn = false;
}

/* single-quote for sh */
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
		char pat[128];
		snprintf(pat, sizeof pat, "%s:802-11-wireless", n->name);
		n->known = strstr(known, pat) != NULL;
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

	/* monitores externos (DDC/CI con ddcutil): uno por fila; sin ddcutil, solo el panel */
	s.nmons = 0;
	if (have("ddcutil")) {
		char *buf = malloc(4096);
		ui_run_cmd("vanta-bright list 2>/dev/null", buf, 4096);
		for (char *line = strtok(buf, "\n"); line && s.nmons < 6; line = strtok(NULL, "\n")) {
			char *f[4] = { line, NULL, NULL, NULL };
			for (int k = 1; k < 4; k++) { char *t = f[k - 1] ? strchr(f[k - 1], '\t') : NULL; if (t) { *t = 0; f[k] = t + 1; } }
			if (!f[2]) continue;
			snprintf(s.mons[s.nmons].id, sizeof s.mons[0].id, "%s", f[0]);
			if (f[3] && *f[3] && strcmp(f[0], "panel")) snprintf(s.mons[s.nmons].name, sizeof s.mons[0].name, "%s  ·  %s", f[1], f[3]);
			else snprintf(s.mons[s.nmons].name, sizeof s.mons[0].name, "%s", f[1]);
			s.mons[s.nmons].pct = atoi(f[2]);
			s.mons[s.nmons].pending = false;
			s.nmons++;
		}
		free(buf);
	}

	s.profile = -1;
	if (have("powerprofilesctl")) {
		char out[64];
		ui_run_cmd("powerprofilesctl get 2>/dev/null", out, sizeof out);
		for (int i = 0; i < 3; i++) if (!strncmp(out, profiles[i], strlen(profiles[i]))) s.profile = i;
	}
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
		char c[96];
		snprintf(c, sizeof c, "bluetoothctl info %s 2>/dev/null", mac);
		ui_run_cmd(c, buf, sizeof buf);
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
	ui_run_cmd("bluetoothctl show 2>/dev/null", out, sizeof out);
	s.bt_on = strstr(out, "Powered: yes") != NULL;
	char *buf = malloc(8192), conn[4096];
	ui_run_cmd("bluetoothctl devices Paired 2>/dev/null || bluetoothctl paired-devices 2>/dev/null", buf, 8192);
	ui_run_cmd("bluetoothctl devices Connected 2>/dev/null", conn, sizeof conn);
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
			char c[96];
			snprintf(c, sizeof c, "bluetoothctl info %s 2>/dev/null", d->mac);
			ui_run_cmd(c, info, sizeof info);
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
			snprintf(s.notes[i].app, sizeof s.notes[i].app, "%s", fld[1] ? fld[1] : "");
			snprintf(s.notes[i].sum, sizeof s.notes[i].sum, "%s", fld[2] ? fld[2] : "");
			snprintf(s.notes[i].body, sizeof s.notes[i].body, "%s", fld[3] ? fld[3] : "");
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


/* ---------------------------------------------------------------- system */

static void
os_field(const char *buf, const char *key, char *out, size_t cap)
{
	*out = 0;
	size_t kl = strlen(key);
	for (const char *l = buf; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) {
		if (strncmp(l, key, kl) || l[kl] != '=') continue;
		const char *v = l + kl + 1;
		if (*v == '"' || *v == '\'') v++;
		size_t n = strcspn(v, "\"'\n");
		snprintf(out, cap, "%.*s", (int)(n < cap ? n : cap - 1), v);
		return;
	}
}

static void
cut_suffix(char *s, const char *suf)
{
	size_t a = strlen(s), b = strlen(suf);
	if (a > b && !strcasecmp(s + a - b, suf)) s[a - b] = 0;
}

static void
squeeze(char *s, const char *word)
{
	char *p;
	size_t n = strlen(word);
	while ((p = strstr(s, word))) memmove(p, p + n, strlen(p + n) + 1);
}

static long
count_dirs(const char *path, int depth)
{
	DIR *d = opendir(path);
	if (!d) return -1;
	long n = 0;
	struct dirent *e;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		if (depth > 1) {
			char p[512];
			snprintf(p, sizeof p, "%s/%s", path, e->d_name);
			long k = count_dirs(p, depth - 1);
			if (k > 0) n += k;
		} else n++;
	}
	closedir(d);
	return n;
}

/* GPU: PCI id -> nombre, en cascada (la idea viene de gpu.c de zukifetch, de Capy):
 *   1. tabla embebida (gpu_ids.h, de pci.ids: Intel, AMD/ATI, NVIDIA, 3dfx y otras, por familias; ~110 KB en disco,
 *      en RAM solo mientras está abierto el popup);
 *   2. el pci.ids del sistema, para hardware más nuevo que la tabla;
 *   3. "Fabricante (vvvv:dddd)". */
#include "gpu_ids.h"

static const char *
gpu_vendor(unsigned vid)
{
	for (size_t i = 0; i < sizeof gpu_vendors / sizeof *gpu_vendors; i++)
		if (gpu_vendors[i].vid == vid) return gpu_vendors[i].name;
	return "";
}

/* antepone el fabricante salvo que el nombre ya empiece por él */
static void
gpu_compose(const char *prefix, const char *model, char *out, size_t n)
{
	size_t pl = strlen(prefix);
	bool has = pl && !strncasecmp(model, prefix, pl) && model[pl] == ' ';
	if (!strncmp(model, "ATI ", 4)) has = true;   /* Radeon viejas: ATI, no AMD */
	if (!pl || has) snprintf(out, n, "%s", model);
	else snprintf(out, n, "%s %s", prefix, model);
}

static bool
gpu_from_pci_ids(unsigned vid, unsigned did, char *out, size_t n)
{
	static const char *paths[] = { "/usr/share/hwdata/pci.ids", "/usr/share/misc/pci.ids", "/usr/share/pci.ids",
				       "/usr/local/share/pciids/pci.ids", "/var/lib/pciutils/pci.ids" };
	for (size_t p = 0; p < sizeof paths / sizeof *paths; p++) {
		FILE *f = fopen(paths[p], "r");
		if (!f) continue;
		char line[512];
		bool in_vendor = false, found = false;
		while (fgets(line, sizeof line, f)) {
			if (line[0] == '#' || line[0] == '\n') continue;
			if (line[0] != '\t') {
				if (in_vendor) break;
				in_vendor = line[4] == ' ' && strtoul(line, NULL, 16) == vid;
				continue;
			}
			if (!in_vendor || line[1] == '\t' || strtoul(line + 1, NULL, 16) != did) continue;
			char model[256];
			snprintf(model, sizeof model, "%s", line + 7);
			model[strcspn(model, "\n")] = 0;
			char *a = strchr(model, '['), *b = a ? strchr(a + 1, ']') : NULL;
			if (a && b && b > a + 1) { *b = 0; memmove(model, a + 1, (size_t)(b - a)); }
			if (*model) { gpu_compose(gpu_vendor(vid), model, out, n); found = true; }
			break;
		}
		fclose(f);
		if (found) return true;
	}
	return false;
}

static void
gpu_name(char *out, size_t cap)
{
	*out = 0;
	unsigned vid = 0, did = 0;
	for (int i = 0; i < 8 && !vid; i++) {
		char path[96];
		snprintf(path, sizeof path, "/sys/class/drm/card%d/device/vendor", i);
		FILE *f = fopen(path, "r");
		if (!f) continue;
		if (fscanf(f, "%x", &vid) != 1) vid = 0;
		fclose(f);
		snprintf(path, sizeof path, "/sys/class/drm/card%d/device/device", i);
		if ((f = fopen(path, "r"))) { if (fscanf(f, "%x", &did) != 1) did = 0; fclose(f); }
	}
	if (!vid) return;
	for (size_t i = 0; i < sizeof gpu_ids / sizeof *gpu_ids; i++)
		if (gpu_ids[i].vid == vid && gpu_ids[i].did == did) {
			gpu_compose(gpu_vendor(vid), gpu_ids[i].name, out, cap);
			return;
		}
	if (gpu_from_pci_ids(vid, did, out, cap)) return;
	const char *v = gpu_vendor(vid);
	if (*v) snprintf(out, cap, "%s (%04x:%04x)", v, vid, did);
	else snprintf(out, cap, "GPU %04x:%04x", vid, did);
}

/* RAM: tipo y velocidad. Sin root: udev (70-memory.rules) deja lo de la DMI en
 * /run/udev/data/+dmi:id. Si no está, la tabla DMI cruda (solo legible con root). */
static void
ram_info(char *out, size_t cap)
{
	*out = 0;
	char type[16] = "";
	long speed = 0, conf = 0;
	FILE *f = fopen("/run/udev/data/+dmi:id", "r");
	if (f) {
		char line[256];
		while (fgets(line, sizeof line, f)) {
			int n; char key[64]; long v;
			if (sscanf(line, "E:MEMORY_DEVICE_%d_%63[A-Z_]=%ld", &n, key, &v) == 3) {
				if (!strcmp(key, "CONFIGURED_SPEED_MTS") && v > conf) conf = v;
				else if (!strcmp(key, "SPEED_MTS") && v > speed) speed = v;
			} else if (!*type && sscanf(line, "E:MEMORY_DEVICE_%d_TYPE=%15s", &n, type) == 2) {
				if (!strcmp(type, "Unknown") || !strcmp(type, "Other")) *type = 0;
			}
		}
		fclose(f);
	}
	if (!speed && !conf) {
		static const struct { unsigned char t; const char *n; } types[] = {
			{ 0x12, "DDR" }, { 0x13, "DDR2" }, { 0x18, "DDR3" }, { 0x1a, "DDR4" }, { 0x1b, "LPDDR" },
			{ 0x1c, "LPDDR2" }, { 0x1d, "LPDDR3" }, { 0x1e, "LPDDR4" }, { 0x22, "DDR5" }, { 0x23, "LPDDR5" },
		};
		for (int i = 0; i < 16; i++) {
			char p[64]; unsigned char b[0x24] = { 0 };
			snprintf(p, sizeof p, "/sys/firmware/dmi/entries/17-%d/raw", i);
			if (!(f = fopen(p, "rb"))) break;
			size_t n = fread(b, 1, sizeof b, f);
			fclose(f);
			if (n < 0x17 || !(b[0x0c] | b[0x0d]) || (b[0x0c] == 0xff && b[0x0d] == 0xff)) continue; /* ranura vacía */
			long sp = b[0x15] | b[0x16] << 8, cs = n >= 0x22 ? (b[0x20] | b[0x21] << 8) : 0;
			if (sp > speed) speed = sp;
			if (cs > conf) conf = cs;
			for (size_t t = 0; t < sizeof types / sizeof *types && !*type; t++)
				if (types[t].t == b[0x12]) snprintf(type, sizeof type, "%s", types[t].n);
		}
	}
	long mts = conf ? conf : speed;
	if (mts && *type) snprintf(out, cap, "%s %ld MT/s", type, mts);
	else if (mts) snprintf(out, cap, "%ld MT/s", mts);
	else if (*type) snprintf(out, cap, "%s", type);
}

/* shell que de verdad usas: el que corre dentro de tu terminal (aunque el de
 * login sea otro). Si no hay terminal abierta, el de $SHELL. */
static void
real_shell(char *out, size_t cap)
{
	static const char *shells[] = { "zsh", "fish", "bash", "nu", "ksh", "mksh", "tcsh", "csh", "dash",
					 "elvish", "xonsh", "oil", "osh", "yash", "ion", "sh" };
	uid_t me = getuid();
	long best = -1;
	*out = 0;
	DIR *d = opendir("/proc");
	struct dirent *e;
	while (d && (e = readdir(d))) {
		if (!isdigit((unsigned char)e->d_name[0])) continue;
		char p[64], st[512];
		struct stat sb;
		snprintf(p, sizeof p, "/proc/%s", e->d_name);
		if (stat(p, &sb) || sb.st_uid != me) continue;
		snprintf(p, sizeof p, "/proc/%s/stat", e->d_name);
		FILE *f = fopen(p, "r");
		if (!f) continue;
		size_t n = fread(st, 1, sizeof st - 1, f);
		fclose(f);
		st[n] = 0;
		char *l = strchr(st, '('), *r = strrchr(st, ')');
		if (!l || !r) continue;
		char comm[32];
		snprintf(comm, sizeof comm, "%.*s", (int)(r - l - 1), l + 1);
		if (*comm == '-') memmove(comm, comm + 1, strlen(comm));	/* "-zsh" de login */
		size_t k = 0;
		while (k < sizeof shells / sizeof *shells && strcmp(comm, shells[k])) k++;
		if (k == sizeof shells / sizeof *shells) continue;
		/* campos tras ')': estado ppid pgrp sesión tty ... ; con tty = está en una terminal */
		char state; int ppid, pgrp, sess, tty;
		if (sscanf(r + 2, "%c %d %d %d %d", &state, &ppid, &pgrp, &sess, &tty) != 5 || !tty) continue;
		/* la más reciente (pid más alto) que no sea hija de otro shell */
		char pp[64], pc[32] = "";
		snprintf(pp, sizeof pp, "/proc/%d/comm", ppid);
		if ((f = fopen(pp, "r"))) { if (!fgets(pc, sizeof pc, f)) *pc = 0; fclose(f); }
		pc[strcspn(pc, "\n")] = 0;
		bool parent_shell = false;
		for (size_t j = 0; j < sizeof shells / sizeof *shells; j++) if (!strcmp(pc, shells[j])) parent_shell = true;
		long pid = atol(e->d_name);
		if (!parent_shell && pid > best) { best = pid; snprintf(out, cap, "%s", comm); }
	}
	if (d) closedir(d);
	if (!*out) {
		const char *sh = getenv("SHELL");
		snprintf(out, cap, "%s", sh && strrchr(sh, '/') ? strrchr(sh, '/') + 1 : "sh");
	}
}

static void
load_system(void)
{
	char buf[4096] = "", name[96], id[32], like[64];
	FILE *f = fopen("/etc/os-release", "r");
	if (!f) f = fopen("/usr/lib/os-release", "r");
	if (f) { size_t n = fread(buf, 1, sizeof buf - 1, f); buf[n] = 0; fclose(f); }
	os_field(buf, "NAME", name, sizeof name);
	os_field(buf, "ID", id, sizeof id);
	os_field(buf, "ID_LIKE", like, sizeof like);
	if (!*name) snprintf(name, sizeof name, "Linux");
	cut_suffix(name, " GNU/Linux"); cut_suffix(name, " Linux"); cut_suffix(name, "/Linux");
	/* GNU userland = glibc; without it: BusyBox/Linux or plain Linux */
	char libc[64] = "";
	confstr(_CS_GNU_LIBC_VERSION, libc, sizeof libc);
	struct stat st;
	char sh[256] = "";
	ssize_t sl = readlink("/bin/sh", sh, sizeof sh - 1);
	if (sl > 0) sh[sl] = 0;
	if (*libc) snprintf(s.distro, sizeof s.distro, "%s GNU/Linux", name);
	else if (strstr(sh, "busybox") || !stat("/bin/busybox", &st)) snprintf(s.distro, sizeof s.distro, "%s BusyBox/Linux", name);
	else snprintf(s.distro, sizeof s.distro, "%s Linux", name);
	if (*like) {
		char first[32];
		snprintf(first, sizeof first, "%.*s", (int)strcspn(like, " "), like);
		if (*first) first[0] = toupper((unsigned char)first[0]);
		snprintf(s.base, sizeof s.base, "Basada en %s", first);
	} else snprintf(s.base, sizeof s.base, "Distribución madre (no deriva de otra)");
	static const struct { const char *id, *g; } icons[] = {
		{ "gentoo", "" }, { "arch", "" }, { "debian", "" }, { "ubuntu", "" },
		{ "fedora", "" }, { "void", "" }, { "nixos", "" }, { "alpine", "" },
		{ "opensuse", "" }, { "linuxmint", "" }, { "manjaro", "" },
	};
	snprintf(s.dicon, sizeof s.dicon, "");
	for (size_t i = 0; i < sizeof icons / sizeof *icons; i++)
		if (!strncmp(id, icons[i].id, strlen(icons[i].id))) snprintf(s.dicon, sizeof s.dicon, "%s", icons[i].g);

	struct utsname u;
	if (!uname(&u)) snprintf(s.kernel, sizeof s.kernel, "%s", u.release);

	/* cpu: "11th Gen Intel(R) Core(TM) i5-1135G7 @ 2.40GHz" -> "Intel Core i5-1135G7" */
	*s.cpu = 0;
	int cores = 0;
	if ((f = fopen("/proc/cpuinfo", "r"))) {
		char line[256];
		while (fgets(line, sizeof line, f)) {
			if (!strncmp(line, "processor", 9)) cores++;
			else if (!*s.cpu && !strncmp(line, "model name", 10)) {
				char *v = strchr(line, ':');
				if (v) snprintf(s.cpu, sizeof s.cpu, "%s", v + 2);
			}
		}
		fclose(f);
	}
	s.cpu[strcspn(s.cpu, "\n")] = 0;
	squeeze(s.cpu, "(R)"); squeeze(s.cpu, "(TM)"); squeeze(s.cpu, " CPU");
	char *at = strstr(s.cpu, " @"); if (at) *at = 0;
	char *gen = strstr(s.cpu, "Gen "); if (gen && gen - s.cpu < 6) memmove(s.cpu, gen + 4, strlen(gen + 4) + 1);
	char *pc = strstr(s.cpu, " with "); if (pc) *pc = 0;	/* AMD "... with Radeon Graphics" */
	if (cores) { size_t l = strlen(s.cpu); snprintf(s.cpu + l, sizeof s.cpu - l, "  ·  %d hilos", cores); }

	gpu_name(s.gpu, sizeof s.gpu);

	long tot = 0, avail = 0;
	if ((f = fopen("/proc/meminfo", "r"))) {
		char line[128];
		while (fgets(line, sizeof line, f)) {
			sscanf(line, "MemTotal: %ld", &tot);
			sscanf(line, "MemAvailable: %ld", &avail);
		}
		fclose(f);
	}
	s.mem_total = tot / 1024; s.mem_used = (tot - avail) / 1024;
	struct statvfs vf;
	if (!statvfs("/", &vf)) {
		s.disk_total = (long)((double)vf.f_blocks * vf.f_frsize / 1048576);
		s.disk_used = s.disk_total - (long)((double)vf.f_bavail * vf.f_frsize / 1048576);
	}

	s.temp = -1;
	for (int i = 0; i < 16; i++) {
		char p[96], t[32] = "";
		snprintf(p, sizeof p, "/sys/class/thermal/thermal_zone%d/type", i);
		if (!(f = fopen(p, "r"))) break;
		if (!fgets(t, sizeof t, f)) *t = 0;
		fclose(f);
		if (strncmp(t, "x86_pkg_temp", 12) && strncmp(t, "k10temp", 7) && strncmp(t, "acpitz", 6)) continue;
		snprintf(p, sizeof p, "/sys/class/thermal/thermal_zone%d/temp", i);
		if ((f = fopen(p, "r"))) { int v; if (fscanf(f, "%d", &v) == 1) s.temp = v / 1000; fclose(f); }
		if (!strncmp(t, "x86", 3) || !strncmp(t, "k10", 3)) break;
	}

	long pk = count_dirs("/var/db/pkg", 2);		/* Gentoo */
	if (pk < 0) pk = count_dirs("/var/lib/pacman/local", 1);
	if (pk < 0 && (f = fopen("/var/lib/dpkg/status", "r"))) {
		char line[256]; pk = 0;
		while (fgets(line, sizeof line, f)) if (!strncmp(line, "Package:", 8)) pk++;
		fclose(f);
	}
	if (pk > 0) snprintf(s.pkgs, sizeof s.pkgs, "%ld", pk); else *s.pkgs = 0;

	double upt = 0;
	if ((f = fopen("/proc/uptime", "r"))) { if (fscanf(f, "%lf", &upt) != 1) upt = 0; fclose(f); }
	long m = (long)upt / 60;
	if (m >= 1440) snprintf(s.up, sizeof s.up, "%ld d %ld h", m / 1440, m % 1440 / 60);
	else snprintf(s.up, sizeof s.up, "%ld h %ld min", m / 60, m % 60);
	real_shell(s.shell, sizeof s.shell);
	ram_info(s.ram, sizeof s.ram);
	const char *wm = getenv("XDG_CURRENT_DESKTOP");
	snprintf(s.wm, sizeof s.wm, "%s", wm && *wm ? wm : "dwl");
}

static void
info_row(Ui *ui, const char *icon, const char *label, const char *value, long used, long total)
{
	ui_text(ui, ui->font_icon, PAD, y + 2, icon, ui->th.accent, 0);
	ui_text(ui, ui->font_small, PAD + 30, y, label, ui->th.dim, 0);
	ui_text(ui, ui->font, PAD + 30, y + 16, value, ui->th.fg, ui->w - PAD * 2 - 30);
	y += 42;
	if (total > 0) {
		Rect bar = R(PAD + 30, y - 2, ui->w - 2 * PAD - 30, 5);
		ui_rect(ui, bar, 2, ui->th.line);
		long pct = used * 100 / total;
		bar.w = (int)(bar.w * used / total);
		ui_rect(ui, bar, 2, pct >= 90 ? ui->th.warn : ui->th.accent);
		y += 12;
	}
}

static void
page_system(Ui *ui)
{
	ui_text(ui, ui->font_icon, PAD, y + 4, s.dicon, ui->th.accent, 0);
	ui_text(ui, ui->font_big, PAD + 32, y - 2, s.distro, ui->th.fg, ui->w - PAD * 2 - 32);
	y += 32;
	ui_text(ui, ui->font_small, PAD + 32, y, s.base, ui->th.dim, 0);
	y += 30;
	ui_rect(ui, R(PAD, y, ui->w - 2 * PAD, 1), 0, ui->th.line);
	y += 12;
	char v[160];
	snprintf(v, sizeof v, "%.1f de %.1f GB%s%s", s.mem_used / 1024.0, s.mem_total / 1024.0, *s.ram ? "  ·  " : "", s.ram);
	info_row(ui, "\U000f035b", "Memoria RAM", v, s.mem_used, s.mem_total);
	snprintf(v, sizeof v, "%.0f de %.0f GB usados", s.disk_used / 1024.0, s.disk_total / 1024.0);
	info_row(ui, "\U000f02ca", "Disco (/)", v, s.disk_used, s.disk_total);
	if (s.temp >= 0) snprintf(v, sizeof v, "%s  ·  %d °C", s.cpu, s.temp);
	else snprintf(v, sizeof v, "%s", s.cpu);
	info_row(ui, "\U000f061a", "Procesador", v, 0, 0);
	if (*s.gpu) info_row(ui, "\U000f08ae", "Gráficos", s.gpu, 0, 0);
	info_row(ui, "", "Kernel", s.kernel, 0, 0);
	snprintf(v, sizeof v, "%s  ·  %s%s%s", s.wm, s.shell, *s.pkgs ? "  ·  " : "", *s.pkgs ? s.pkgs : "");
	if (*s.pkgs) { size_t l = strlen(v); snprintf(v + l, sizeof v - l, " paquetes"); }
	info_row(ui, "\U000f0379", "Sesión", v, 0, 0);
	info_row(ui, "\U000f0954", "Encendida hace", s.up, 0, 0);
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
	case M_SYSTEM: load_system(); break;
	}
}

/* ------------------------------------------------------------------ */
/* drawing                                                             */

/* y: declared at the top */

static void
header(Ui *ui, const char *icon, const char *title, bool *toggle)
{
	ui_text(ui, ui->font_icon, PAD, y + 2, icon, ui->th.accent, 0);
	ui_text(ui, ui->font_big, PAD + 30, y - 2, title, ui->th.fg, ui->w - 120);
	if (toggle) ui_toggle(ui, R(ui->w - PAD - 60, y, 60, 26), toggle);
	y += 44;
}

static bool
list_row(Ui *ui, const char *icon, const char *label, const char *right, bool active)
{
	Rect r = R(PAD - 8, y, ui->w - 2 * PAD + 16, 38);
	bool h = ui_hover(ui, r);
	if (active) ui_rect(ui, r, 9, ui->th.card);
	else if (h) ui_rect(ui, r, 9, ui->th.panel);
	if (icon) ui_text_in(ui, ui->font_icon, R(r.x + 8, r.y, 22, r.h), icon, active ? ui->th.accent : ui->th.dim, 0);
	int rw = right ? ui_text_width(ui->font_small, right) + 8 : 0;
	ui_text_in(ui, ui->font, R(r.x + 38, r.y, r.w - 46 - rw, r.h), label, ui->th.fg, -1);
	if (right) ui_text_in(ui, ui->font_small, R(r.x + r.w - rw - 8, r.y, rw, r.h), right, ui->th.dim, 1);
	y += 40;
	return h && ui->clicked;
}

static const char *
wifi_icon(int sig)
{
	return sig >= 70 ? "\U000f0928" : sig >= 50 ? "\U000f0925" : sig >= 30 ? "\U000f0922" : "\U000f091f";
}

static void
page_wifi(Ui *ui)
{
	bool on = s.wifi_on;
	header(ui, "\U000f05a9", "Wi-Fi", &on);
	if (on != s.wifi_on) {
		s.wifi_on = on;
		run_later(on ? "nmcli radio wifi on" : "nmcli radio wifi off", on ? "Encendiendo…" : "Apagando…");
	}
	if (!s.wifi_on) {
		ui_text(ui, ui->font, PAD, y, "Wi-Fi apagado", ui->th.dim, 0);
		y += 30;
	} else if (!s.nnets) {
		ui_text(ui, ui->font, PAD, y, "No hay redes a la vista", ui->th.dim, 0);
		y += 30;
	}
	int shown = 0;
	for (int i = 0; s.wifi_on && i < s.nnets && shown < 7; i++, shown++) {
		Net *n = &s.nets[i];
		char right[48];
		snprintf(right, sizeof right, "%s%s", n->active ? "conectada" : "", !n->active && *n->sec && strcmp(n->sec, "--") ? "\U000f033e" : "");
		if (list_row(ui, wifi_icon(n->signal), n->name, right, n->active)) {
			char q[256], cmd[512];
			shq(q, sizeof q, n->name);
			if (n->active) {
				snprintf(cmd, sizeof cmd, "nmcli con down id %s", q);
				run_later(cmd, "Desconectando…");
			} else if (n->known) {
				snprintf(cmd, sizeof cmd, "nmcli con up id %s", q);
				run_later(cmd, "Conectando…");
			} else if (!*n->sec || !strcmp(n->sec, "--")) {
				snprintf(cmd, sizeof cmd, "nmcli dev wifi connect %s", q);
				run_later(cmd, "Conectando…");
			} else {
				s.pw_for = i;
				s.password[0] = 0;
				ui->focus = 0;
			}
		}
		if (s.pw_for == i) {
			Rect in = R(PAD, y, ui->w - 2 * PAD - 100, 34);
			bool enter = ui_input(ui, in, s.password, sizeof s.password, "contraseña") && ui->key == XKB_KEY_Return;
			if (!ui->focus && !enter && !*s.password) ui->focus = ui->next_id;	/* focus it right away */
			if (ui_button(ui, R(ui->w - PAD - 92, y, 92, 34), "Conectar", true) || enter) {
				char q[256], pw[256], cmd[700];
				shq(q, sizeof q, n->name);
				shq(pw, sizeof pw, s.password);
				snprintf(cmd, sizeof cmd, "nmcli dev wifi connect %s password %s", q, pw);
				run_later(cmd, "Conectando…");
				s.pw_for = -1;
			}
			y += 44;
		}
	}
	y += 6;
	int bw = (ui->w - 2 * PAD - 8) / 2;
	if (ui_button(ui, R(PAD, y, bw, 32), "Buscar redes", false))
		run_later("nmcli dev wifi rescan; sleep 2", "Buscando redes…");
	if (ui_button(ui, R(PAD + bw + 8, y, bw, 32), "Más opciones", false)) {
		char c[256];
		snprintf(c, sizeof c, "%s -e nmtui", conf_get("TERMINAL", "kitty"));
		ui_spawn(c);
		ui_quit(ui);
	}
	y += 44;
}

static void
page_volume(Ui *ui)
{
	header(ui, "\U000f057e", "Sonido", NULL);
	char c[160];
	ui_text(ui, ui->font_small, PAD, y, "SALIDA", ui->th.accent, 0);
	y += 20;
	if (ui_button(ui, R(PAD, y, 34, 30), s.vol_mute ? "\U000f0581" : "\U000f057e", s.vol_mute)) {
		ui_spawn("vanta-action mute");
		s.vol_mute = !s.vol_mute;
	}
	if (ui_slider(ui, R(PAD + 50, y + 2, ui->w - 2 * PAD - 100, 26), &s.vol, 0, 100)) {
		snprintf(c, sizeof c, "wpctl set-volume @DEFAULT_AUDIO_SINK@ %d%% && vanta-status -r", s.vol);
		ui_spawn(c);
	}
	snprintf(c, sizeof c, "%d%%", s.vol);
	ui_text_in(ui, ui->font_small, R(ui->w - PAD - 40, y, 40, 30), c, ui->th.dim, 1);
	y += 44;
	ui_text(ui, ui->font_small, PAD, y, "MICRÓFONO", ui->th.accent, 0);
	y += 20;
	if (ui_button(ui, R(PAD, y, 34, 30), s.mic_mute ? "\U000f036d" : "\U000f036c", s.mic_mute)) {
		ui_spawn("wpctl set-mute @DEFAULT_AUDIO_SOURCE@ toggle");
		s.mic_mute = !s.mic_mute;
	}
	if (ui_slider(ui, R(PAD + 50, y + 2, ui->w - 2 * PAD - 100, 26), &s.mic, 0, 100)) {
		snprintf(c, sizeof c, "wpctl set-volume @DEFAULT_AUDIO_SOURCE@ %d%%", s.mic);
		ui_spawn(c);
	}
	snprintf(c, sizeof c, "%d%%", s.mic);
	ui_text_in(ui, ui->font_small, R(ui->w - PAD - 40, y, 40, 30), c, ui->th.dim, 1);
	y += 46;
	if (s.nsinks > 1) {
		ui_text(ui, ui->font_small, PAD, y, "DISPOSITIVO DE SALIDA", ui->th.accent, 0);
		y += 22;
		for (int i = 0; i < s.nsinks && i < 5; i++)
			if (list_row(ui, s.sinks[i].def ? "\U000f0134" : "\U000f0130", s.sinks[i].name, NULL, s.sinks[i].def)) {
				snprintf(c, sizeof c, "wpctl set-default %d", s.sinks[i].id);
				run_later(c, "Cambiando salida…");
			}
	}
	y += 4;
}

static void
page_battery(Ui *ui)
{
	header(ui, "\U000f0079", "Energía", NULL);
	if (s.has_bat) {
		char b[32];
		snprintf(b, sizeof b, "%d%%", s.bat);
		ui_text(ui, ui->font_big, PAD, y, b, ui->th.fg, 0);
		ui_text(ui, ui->font, PAD + 80, y + 2, s.bat_state, ui->th.fg, 0);
		y += 30;
		Rect bar = R(PAD, y, ui->w - 2 * PAD, 8);
		ui_rect(ui, bar, 4, ui->th.line);
		ui_rect(ui, R(bar.x, bar.y, bar.w * (s.bat < 0 ? 0 : s.bat) / 100, 8), 4, s.bat < 15 ? ui->th.warn : ui->th.accent);
		y += 18;
		if (*s.bat_time) { ui_text(ui, ui->font_small, PAD, y, s.bat_time, ui->th.dim, 0); y += 22; }
		y += 8;
	}
	if (s.nmons > 0) {
		ui_text(ui, ui->font_small, PAD, y, "BRILLO", ui->th.accent, 0);
		y += 20;
		for (int i = 0; i < s.nmons; i++) {
			if (s.nmons > 1) { ui_text(ui, ui->font_small, PAD + 44, y, s.mons[i].name, ui->th.dim, ui->w - 2 * PAD - 60); y += 20; }
			ui_text_in(ui, ui->font_icon, R(PAD, y, 30, 30), strcmp(s.mons[i].id, "panel") ? "\U000f0379" : "\U000f00df", ui->th.dim, 0);
			if (ui_slider(ui, R(PAD + 44, y + 2, ui->w - 2 * PAD - 94, 26), &s.mons[i].pct, 1, 100)) {
				if (!strcmp(s.mons[i].id, "panel")) {
					char c[96];
					snprintf(c, sizeof c, "brightnessctl -q set %d%%", s.mons[i].pct);
					ui_spawn(c);
				} else s.mons[i].pending = true;	/* DDC es lento: se manda al soltar */
			}
			if (s.mons[i].pending && !ui->mdown) {
				char c[96];
				snprintf(c, sizeof c, "vanta-bright set %s %d", s.mons[i].id, s.mons[i].pct);
				ui_spawn(c);
				s.mons[i].pending = false;
			}
			char b[16];
			snprintf(b, sizeof b, "%d%%", s.mons[i].pct);
			ui_text_in(ui, ui->font_small, R(ui->w - PAD - 40, y, 40, 30), b, ui->th.dim, 1);
			y += 44;
		}
	} else if (s.bright_max > 0) {
		ui_text(ui, ui->font_small, PAD, y, "BRILLO", ui->th.accent, 0);
		y += 20;
		ui_text_in(ui, ui->font_icon, R(PAD, y, 30, 30), "\U000f00df", ui->th.dim, 0);
		if (ui_slider(ui, R(PAD + 44, y + 2, ui->w - 2 * PAD - 94, 26), &s.bright, 1, 100)) {
			char c[96];
			snprintf(c, sizeof c, "brightnessctl -q set %d%%", s.bright);
			ui_spawn(c);
		}
		char b[16];
		snprintf(b, sizeof b, "%d%%", s.bright);
		ui_text_in(ui, ui->font_small, R(ui->w - PAD - 40, y, 40, 30), b, ui->th.dim, 1);
		y += 44;
	}
	if (s.profile >= 0) {
		ui_text(ui, ui->font_small, PAD, y, "PERFIL", ui->th.accent, 0);
		y += 18;
		if (ui_choice(ui, R(PAD, y, ui->w - 2 * PAD, 40), profile_names, 3, &s.profile)) {
			char c[96];
			snprintf(c, sizeof c, "powerprofilesctl set %s", profiles[s.profile]);
			ui_spawn(c);
		}
		y += 50;
	}
	if (!s.has_bat && s.bright_max <= 0 && !s.nmons && s.profile < 0) {
		ui_text(ui, ui->font, PAD, y, "Sin batería ni brillo que controlar", ui->th.dim, 0);
		y += 30;
	}
}

static void
page_calendar(Ui *ui)
{
	static const char *months[] = { "Enero", "Febrero", "Marzo", "Abril", "Mayo", "Junio", "Julio",
		"Agosto", "Septiembre", "Octubre", "Noviembre", "Diciembre" };
	static const char *days[] = { "lu", "ma", "mi", "ju", "vi", "sá", "do" };
	time_t now = time(NULL);
	struct tm t = *localtime(&now);
	char big[64];
	strftime(big, sizeof big, "%H:%M", &t);
	ui_text(ui, ui->font_big, PAD, y - 4, big, ui->th.fg, 0);
	char sub[96];
	static const char *wd[] = { "domingo", "lunes", "martes", "miércoles", "jueves", "viernes", "sábado" };
	snprintf(sub, sizeof sub, "%s %d de %s de %d", wd[t.tm_wday], t.tm_mday, months[t.tm_mon], t.tm_year + 1900);
	ui_text(ui, ui->font_small, PAD, y + 26, sub, ui->th.dim, 0);
	y += 56;

	if (ui->key == XKB_KEY_Left) { if (--s.cal_m < 0) { s.cal_m = 11; s.cal_y--; } }
	if (ui->key == XKB_KEY_Right) { if (++s.cal_m > 11) { s.cal_m = 0; s.cal_y++; } }
	if (ui_button(ui, R(PAD, y, 30, 30), "‹", false)) { if (--s.cal_m < 0) { s.cal_m = 11; s.cal_y--; } }
	if (ui_button(ui, R(ui->w - PAD - 30, y, 30, 30), "›", false)) { if (++s.cal_m > 11) { s.cal_m = 0; s.cal_y++; } }
	char title[48];
	snprintf(title, sizeof title, "%s %d", months[s.cal_m], s.cal_y);
	if (ui_hover(ui, R(PAD + 40, y, ui->w - 2 * PAD - 80, 30)) && ui->clicked) { s.cal_m = t.tm_mon; s.cal_y = t.tm_year + 1900; }
	ui_text_in(ui, ui->font, R(PAD + 40, y, ui->w - 2 * PAD - 80, 30), title, ui->th.fg, 0);
	y += 40;

	int cw = (ui->w - 2 * PAD) / 7;
	for (int i = 0; i < 7; i++)
		ui_text_in(ui, ui->font_small, R(PAD + i * cw, y, cw, 20), days[i], ui->th.dim, 0);
	y += 26;
	struct tm first = { .tm_year = s.cal_y - 1900, .tm_mon = s.cal_m, .tm_mday = 1, .tm_hour = 12 };
	mktime(&first);
	int off = (first.tm_wday + 6) % 7;
	struct tm last = { .tm_year = s.cal_y - 1900, .tm_mon = s.cal_m + 1, .tm_mday = 0, .tm_hour = 12 };
	mktime(&last);
	int ndays = last.tm_mday;
	for (int d = 1; d <= ndays; d++) {
		int cell = off + d - 1;
		Rect r = R(PAD + (cell % 7) * cw, y + (cell / 7) * 34, cw, 30);
		bool today = d == t.tm_mday && s.cal_m == t.tm_mon && s.cal_y == t.tm_year + 1900;
		char n[4];
		snprintf(n, sizeof n, "%d", d);
		if (today) ui_rect(ui, R(r.x + (r.w - 30) / 2, r.y, 30, 30), 15, ui->th.accent);
		ui_text_in(ui, ui->font, r, n, today ? ui->th.accent_fg : (cell % 7 >= 5 ? ui->th.dim : ui->th.fg), 0);
	}
	y += ((off + ndays + 6) / 7) * 34 + 6;
}

static void
page_power(Ui *ui)
{
	static const struct { const char *icon, *label, *cmd; } items[] = {
		{ "\U000f033e", "Bloquear", "vanta-lock" },
		{ "\U000f0343", "Cerrar sesión", "pkill -x -u \"$USER\" dwl" },
		{ "\U000f0904", "Suspender", "vanta-lock; sleep 0.4; loginctl suspend" },
		{ "\U000f0709", "Reiniciar", "loginctl reboot" },
		{ "\U000f0425", "Apagar", "loginctl poweroff" },
	};
	static int confirm = -1;
	for (int i = 0; i < 5; i++) {
		const char *label = confirm == i ? "¿Seguro? Clic otra vez" : items[i].label;
		if (list_row(ui, items[i].icon, label, NULL, confirm == i)) {
			if (i >= 3 && confirm != i) { confirm = i; continue; }	/* reboot/poweroff ask once */
			ui_spawn(items[i].cmd);
			ui_quit(ui);
		}
	}
	y += 4;
}

static void
page_bt(Ui *ui)
{
	bool on = s.bt_on;
	header(ui, "\U000f00af", "Bluetooth", &on);
	if (on != s.bt_on) {
		s.bt_on = on;
		run_later(on ? "bluetoothctl power on" : "bluetoothctl power off", on ? "Encendiendo…" : "Apagando…");
	}
	if (!s.ndevs) { ui_text(ui, ui->font, PAD, y, "Sin dispositivos emparejados", ui->th.dim, 0); y += 30; }
	for (int i = 0; i < s.ndevs && i < 7; i++) {
		Dev *d = &s.devs[i];
		if (list_row(ui, d->connected ? "\U000f00b1" : "\U000f00af", d->name, *d->right ? d->right : NULL, d->connected)) {
			char c[128];
			snprintf(c, sizeof c, "bluetoothctl %s %s", d->connected ? "disconnect" : "connect", d->mac);
			run_later(c, d->connected ? "Desconectando…" : "Conectando…");
		}
	}
	y += 6;
	if (ui_button(ui, R(PAD, y, ui->w - 2 * PAD, 32), "Emparejar nuevo (bluetoothctl)", false)) {
		char c[256];
		snprintf(c, sizeof c, "%s -e bluetoothctl", conf_get("TERMINAL", "kitty"));
		ui_spawn(c);
		ui_quit(ui);
	}
	y += 44;
}

static void
page_notif(Ui *ui)
{
	bool dnd = s.dnd;
	header(ui, "\U000f009a", "Notificaciones", NULL);
	Rect r = R(PAD, y, ui->w - 2 * PAD, 30);
	ui_text_in(ui, ui->font, r, "No molestar", ui->th.fg, -1);
	if (ui_toggle(ui, r, &dnd)) {
		s.dnd = dnd;
		conf_set("NOTIFY_MUTE", dnd ? "1" : "0");
		ui_spawn(dnd ? "makoctl mode -a do-not-disturb; vanta-status -r" : "makoctl mode -r do-not-disturb; vanta-status -r");
	}
	y += 42;
	if (!s.nnotes) { ui_text(ui, ui->font, PAD, y, "Sin notificaciones", ui->th.dim, 0); y += 30; }
	int tw = ui->w - 2 * PAD;
	for (int i = 0; i < s.nnotes; i++) {
		Rect r = R(PAD - 8, y, tw + 16, 66);
		ui_rect(ui, r, 10, ui->th.card);
		int ww = ui_text_width(ui->font_small, s.notes[i].when);
		ui_text(ui, ui->font_small, PAD + 4, y + 6, *s.notes[i].app ? s.notes[i].app : "Notificación", ui->th.accent, tw - ww - 16);
		ui_text(ui, ui->font_small, PAD + tw - ww - 4, y + 6, s.notes[i].when, ui->th.dim, 0);
		ui_text(ui, ui->font, PAD + 4, y + 24, s.notes[i].sum, ui->th.fg, tw - 8);
		if (*s.notes[i].body) ui_text(ui, ui->font_small, PAD + 4, y + 46, s.notes[i].body, ui->th.dim, tw - 8);
		y += 72;
	}
	if (s.nmore > 0) {
		char m[64];
		snprintf(m, sizeof m, "y %d más  ·  vanta-notify history", s.nmore);
		ui_text(ui, ui->font_small, PAD, y, m, ui->th.dim, 0);
		y += 22;
	}
	y += 6;
	if (ui_button(ui, R(PAD, y, ui->w - 2 * PAD, 32), "Borrar historial", false)) {
		ui_spawn("vanta-notify clear");
		s.nnotes = s.nmore = 0;
	}
	y += 44;
}

static int content_h = 200;

static void
frame(Ui *ui, void *data)
{
	(void)data;
	if (ui->key == XKB_KEY_Escape && !ui->focus) { ui_quit(ui); return; }
	y = PAD + 2;
	switch (s.mode) {
	case M_WIFI: page_wifi(ui); break;
	case M_VOLUME: page_volume(ui); break;
	case M_BATTERY: page_battery(ui); break;
	case M_CALENDAR: page_calendar(ui); break;
	case M_POWER: y = 10; page_power(ui); break;
	case M_BT: page_bt(ui); break;
	case M_NOTIF: page_notif(ui); break;
	case M_SYSTEM: page_system(ui); break;
	}
	if (*s.pending) {
		Rect r = R(10, ui->h - 44, ui->w - 20, 34);
		ui_rect(ui, r, 10, ui->th.fg | 0xff);
		ui_text_in(ui, ui->font_small, r, s.pending_msg, ui->th.bg | 0xff, 0);
		s.pending_drawn = true;
	} else if (*s.msg) {
		ui_text_in(ui, ui->font_small, R(PAD, ui->h - 30, ui->w - 2 * PAD, 20), s.msg, ui->th.dim, 0);
	}
	content_h = y + (*s.msg ? 30 : 0) + (*s.pending ? 44 : 0) + 6;
	if (content_h < 90) content_h = 90;
}

static int
idle(Ui *ui, void *data)
{
	(void)data;
	/* fit the height to what was drawn (the start size is only a guess) */
	if (content_h > ui->h + 2 || content_h < ui->h - 2)
		ui_resize(ui, ui->w, content_h);
	if (*s.pending && s.pending_drawn) {
		char out[512], cmd[600];
		snprintf(cmd, sizeof cmd, "%s 2>&1", s.pending);
		int rc = ui_run_cmd(cmd, out, sizeof out);
		out[strcspn(out, "\n")] = 0;
		s.msg[0] = 0;
		if (rc != 0) {
			snprintf(s.msg, sizeof s.msg, "%s", *out ? out : "No se pudo");
			char n[700], q[400];
			shq(q, sizeof q, s.msg);
			snprintf(n, sizeof n, "vanta-notify -u critical 'Vanta' %s", q);
			ui_spawn(n);
		}
		s.pending[0] = 0;
		load();
		ui_spawn("vanta-status -r");
		ui->dirty = true;
	}
	/* the calendar clock ticks once a minute */
	if (s.mode == M_CALENDAR) {
		time_t now = time(NULL);
		static time_t last;
		if (last && now / 60 != last / 60) ui->dirty = true;
		last = now;
		return (int)(60 - now % 60) * 1000;
	}
	return *s.pending ? 0 : -1;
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
	time_t now = time(NULL);
	struct tm t = *localtime(&now);
	s.cal_y = t.tm_year + 1900;
	s.cal_m = t.tm_mon;
	load();

	/* height per page: measured by a dry layout would need a surface, so estimate */
	int h = 200, w = PW;
	switch (s.mode) {
	case M_WIFI: { int n = s.wifi_on ? (s.nnets < 7 ? s.nnets : 7) : 0; h = 62 + (n ? n * 40 : 30) + 50 + 44 + 40; break; }
	case M_VOLUME: h = 62 + 64 + 66 + (s.nsinks > 1 ? 22 + (s.nsinks < 5 ? s.nsinks : 5) * 40 : 0) + 50; break;
	case M_BATTERY: h = 62 + (s.has_bat ? 86 : 0) + (s.nmons ? 20 + s.nmons * (s.nmons > 1 ? 64 : 44) : s.bright_max > 0 ? 64 : 0) + (s.profile >= 0 ? 68 : 0) + 44; break;
	case M_CALENDAR: w = 320; h = 360; break;
	case M_SYSTEM: w = 380; h = 440; break;
	case M_POWER: w = 240; h = 5 * 40 + 24; break;
	case M_BT: h = 62 + (s.ndevs ? (s.ndevs < 7 ? s.ndevs : 7) * 40 : 30) + 50 + 44; break;
	case M_NOTIF: w = 380; h = 62 + 42 + (s.nnotes ? s.nnotes * 72 : 30) + (s.nmore ? 22 : 0) + 50 + 10; break;
	}
	if (h < 140) h = 140;

	const char *ex = getenv("VANTA_X");
	UiAnchor at = {
		.x = ex ? atoi(ex) : -1,
		.y = getenv("VANTA_Y") ? atoi(getenv("VANTA_Y")) : 48,
		.bottom = getenv("VANTA_BOTTOM") && !strcmp(getenv("VANTA_BOTTOM"), "1"),
		.margin = getenv("VANTA_MARGIN") ? atoi(getenv("VANTA_MARGIN")) : 10,
		.output = getenv("VANTA_OUTPUT"),
		.close_outside = true,
	};
	if (!ex) {
		/* opened from a key: top right, under the bar */
		at.x = 100000;
	}
	Ui ui;
	if (ui_init_at(&ui, "vanta-popup", w, h, &at) < 0)
		return 1;
	ui_run(&ui, frame, idle, NULL);
	ui_finish(&ui);
	unlink(path);
	return 0;
}
