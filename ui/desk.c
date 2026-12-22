#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <time.h>

#include "desk.h"

#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))

const char *const days_long[] = { "domingo", "lunes", "martes", "miércoles", "jueves", "viernes", "sábado" };
const char *const days_short[] = { "dom", "lun", "mar", "mié", "jue", "vie", "sáb" };
const char *const months[] = { "enero", "febrero", "marzo", "abril", "mayo", "junio", "julio",
				"agosto", "septiembre", "octubre", "noviembre", "diciembre" };

void
desk_path(char *out, size_t cap, const char *tail)
{
	const char *xc = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
	if (xc && *xc) snprintf(out, cap, "%s/vanta/widgets%s%s", xc, *tail ? "/" : "", tail);
	else snprintf(out, cap, "%s/.cache/vanta/widgets%s%s", home ? home : "/tmp", *tail ? "/" : "", tail);
}

bool
load_read(Load *l)
{
	int cpu = l->cpu, ram = l->ram, disk = l->disk, temp = -1;
	FILE *f = fopen("/proc/stat", "r");
	if (f) {
		unsigned long long v[8] = { 0 }, tot = 0;
		if (fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
			   v, v + 1, v + 2, v + 3, v + 4, v + 5, v + 6, v + 7) == 8) {
			for (int i = 0; i < 8; i++) tot += v[i];
			unsigned long long busy = tot - v[3] - v[4];
			if (tot > l->total && busy >= l->busy)
				cpu = (int)((busy - l->busy) * 100 / (tot - l->total));
			l->busy = busy;
			l->total = tot;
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
	bool ch = cpu != l->cpu || ram != l->ram || disk != l->disk || temp != l->temp;
	l->cpu = cpu; l->ram = ram; l->disk = disk; l->temp = temp;
	return ch;
}

void
weather_read(Weather *w)
{
	char p[600], line[256];
	*w = (Weather){ 0 };
	desk_path(p, sizeof p, "clima");
	FILE *f = fopen(p, "r");
	if (!f) return;
	if (fgets(line, sizeof line, f)) {
		line[strcspn(line, "\n")] = 0;
		snprintf(w->place, sizeof w->place, "%.150s", line);
	}
	double t;
	int day;
	if (fgets(line, sizeof line, f) && sscanf(line, "%ld %lf %d %d", &w->at, &t, &w->code, &day) == 4) {
		w->temp = (int)lround(t);
		w->is_day = day;
		w->ok = true;
	}
	while (w->ndays < 4 && fgets(line, sizeof line, f)) {
		double hi, lo;
		if (sscanf(line, "%11s %d %lf %lf", w->day[w->ndays].date, &w->day[w->ndays].code, &hi, &lo) != 4) break;
		w->day[w->ndays].hi = (int)lround(hi);
		w->day[w->ndays].lo = (int)lround(lo);
		w->ndays++;
	}
	fclose(f);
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

void
music_read(Music *m)
{
	char p[600], n[32];
	*m = (Music){ 0 };
	desk_path(p, sizeof p, "musica");
	FILE *f = fopen(p, "r");
	if (!f) return;
	get_line(f, m->player, sizeof m->player);
	get_line(f, m->status, sizeof m->status);
	get_line(f, n, sizeof n); m->len = atoll(n);
	get_line(f, n, sizeof n); m->pos = atoll(n);
	get_line(f, n, sizeof n); m->pos_at = atol(n);
	get_line(f, m->cover, sizeof m->cover);
	get_line(f, m->title, sizeof m->title);
	get_line(f, m->artist, sizeof m->artist);
	fclose(f);
}

bool music_playing(const Music *m) { return !strcmp(m->status, "Playing"); }

int
music_pct(const Music *m, time_t now)
{
	if (m->len <= 0) return 0;
	long long p = m->pos + (music_playing(m) ? ((long long)now - m->pos_at) * 1000000LL : 0);
	return (int)MAX(0, MIN(100, p * 100 / m->len));
}

/* ------------------------------------------------------------------ */

const char *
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

static int scale_now;
static int k(int v) { return (v * scale_now + (v >= 0 ? 50 : -50)) / 100; }

void
weather_icon(Ui *ui, int x, int y, int scale, int c, bool day)
{
	scale_now = scale;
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

void
battery_text(const Battery *b, char *out, size_t cap)
{
	if (!b->present) snprintf(out, cap, "Corriente");
	else if (b->full) snprintf(out, cap, "Llena");
	else if (b->minutes >= 60) snprintf(out, cap, "%ld h %02ld min %s", b->minutes / 60, b->minutes % 60, b->charging ? "para llenarse" : "restantes");
	else if (b->minutes >= 0) snprintf(out, cap, "%ld min %s", b->minutes, b->charging ? "para llenarse" : "restantes");
	else snprintf(out, cap, "%s", b->charging ? "Cargando" : b->plugged ? "Conectada" : "Con batería");
}

void
battery_icon(Ui *ui, Rect r, const Battery *b)
{
	const Theme *t = &ui->th;
	int line = MAX(2, r.h / 14), nub = MAX(3, r.w / 14), rad = r.h / 5;
	Rect body = R(r.x, r.y, r.w - nub, r.h);
	uint32_t c = b->pct <= 15 && !b->charging ? t->warn : t->accent;
	for (int i = 0; i < line; i++)
		ui_border(ui, R(body.x + i, body.y + i, body.w - 2 * i, body.h - 2 * i), rad - i, t->fg | 0xff);
	ui_rect(ui, R(body.x + body.w, r.y + r.h / 3, nub, r.h - 2 * (r.h / 3)), nub / 3, t->fg | 0xff);
	Rect in = R(body.x + 2 * line, body.y + 2 * line, body.w - 4 * line, body.h - 4 * line);
	in.w = MAX(b->pct > 0 ? 3 : 0, in.w * b->pct / 100);
	ui_rect(ui, in, MIN(rad / 2, in.w / 2), c);
	if (!b->charging) return;
	/* rayo: dos triángulos con un borde del color del fondo para que se lea a cualquier nivel */
	float cx = body.x + body.w / 2.0f, cy = r.y + r.h / 2.0f, h = r.h * 0.34f;
	for (int i = 1; i >= 0; i--) {
		float g = i * 1.8f, H = h + g * 1.6f, w = h * 0.62f + g;
		uint32_t col = i ? t->bg | 0xff : t->fg | 0xff;
		ui_poly(ui, (float[]){ cx + w * 0.45f, cy - H, cx + g * 0.5f, cy + g, cx - w, cy + H * 0.16f + g * 0.5f }, 3, col);
		ui_poly(ui, (float[]){ cx - w * 0.45f, cy + H, cx - g * 0.5f, cy - g, cx + w, cy - H * 0.16f - g * 0.5f }, 3, col);
	}
}
