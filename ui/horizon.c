/* vanta-popup calendar: "Horizonte". La silueta del día es la temperatura hora por
 * hora; abajo el calendario y la rueda de días (como el tambor de un revólver).
 *
 * Los datos salen de ~/.cache/vanta/widgets/horas (lo escribe vanta-weather). Solo
 * redibuja con entrada, mientras gira la rueda, al cambiar el minuto o cuando
 * llegan datos. Los días son AAAAMMDD: se comparan y se ordenan como números. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "desk.h"
#include "horizon.h"

#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define CLAMP(v, a, b) MAX(a, MIN(v, b))
#define PAD 20
#define NDAYS 12
#define TURN 150		/* ms que tarda la rueda */
#define STALE 1800		/* s: más viejo que esto, se pide de nuevo al abrir */
#define SPREAD 8.0f		/* grados mínimos de alto: 2° no son una montaña */

#define alpha ui_alpha
#define mix ui_mix
#define font(px, kind) ui_font(px, kind)

typedef struct {
	int date, code, rise, set;	/* rise y set en minutos del día; -1 = sin dato */
	float hi, lo, rain, wind;	/* NAN = sin dato */
	float temp[24], wet[24], sky[24];	/* sky: código de cada hora */
} Day;

static struct {
	bool city, drawn, want, asked;
	char place[160], err[160];
	long at, off;				/* cuándo se pidió; desfase de la ciudad */
	float temp, feels, hum, wind;		/* ahora */
	Day day[NDAYS];
	int n;
	UiJob job;
	bool running;

	int sel;				/* día elegido; 0 = hoy */
	int cy, cm;				/* mes a la vista */
	float pos, from;			/* rueda: índice que está al centro */
	int to;
	double turn;				/* 0 = quieta */
	long minute;				/* el que está dibujado */
} h;

static double
now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

/* ------------------------------------------------------------------ */
/* datos                                                               */

/* lo que no sea un número dentro de su rango es "sin dato" */
static float
num(const char *s, float lo, float hi)
{
	char *end;
	float v = strtof(s, &end);
	return end != s && !*end && v >= lo && v <= hi ? v : NAN;
}

static int
date_key(const char *s)
{
	int y, m, d, n = 0;
	if (sscanf(s, "%4d-%2d-%2d%n", &y, &m, &d, &n) != 3 || s[n] || y < 1970 || m < 1 || m > 12 || d < 1 || d > 31)
		return 0;
	return y * 10000 + m * 100 + d;
}

static int
minutes(const char *s)
{
	int hh, mm;
	return sscanf(s, "%2d:%2d", &hh, &mm) == 2 && hh >= 0 && hh < 24 && mm >= 0 && mm < 60 ? hh * 60 + mm : -1;
}

static int
day_index(int date)
{
	for (int i = 0; i < h.n; i++) if (h.day[i].date == date) return i;
	return -1;
}

static void
place_read(void)
{
	char p[600], line[4][160] = { "" };
	desk_path(p, sizeof p, "lugar");
	FILE *f = fopen(p, "r");
	*h.place = 0;
	if (!f) return;
	for (int i = 0; i < 4 && fgets(line[i], sizeof line[i], f); i++) line[i][strcspn(line[i], "\n")] = 0;
	fclose(f);
	if (strcmp(line[0], conf_get("WEATHER_CITY", ""))) return;	/* es de otra ciudad */
	line[3][strcspn(line[3], ",")] = 0;
	ui_utf8_copy(h.place, sizeof h.place, line[3], true);
}

static void
data_read(void)
{
	h.n = 0;
	h.at = h.off = 0;
	h.temp = h.feels = h.hum = h.wind = NAN;
	place_read();
	if (!*h.place) return;
	char p[600], line[160];
	desk_path(p, sizeof p, "horas");
	FILE *f = fopen(p, "r");
	if (!f) return;
	bool skip = false;
	while (fgets(line, sizeof line, f)) {
		bool whole = strchr(line, '\n') != NULL, drop = skip || !whole;
		skip = !whole;
		if (drop) continue;	/* línea cortada o larguísima */
		char a[9][16];
		int n = sscanf(line, "%15s %15s %15s %15s %15s %15s %15s %15s %15s", a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8]);
		if (n < 2 || strlen(a[0]) != 1) continue;
		if (*a[0] == 'A' && n >= 3) {
			long at = strtol(a[1], NULL, 10), off = strtol(a[2], NULL, 10);
			if (at > 0 && off >= -86400 && off <= 86400) { h.at = at; h.off = off; }
		} else if (*a[0] == 'N' && n >= 5) {
			h.temp = num(a[1], -100, 100);
			h.feels = num(a[2], -150, 150);
			h.hum = num(a[3], 0, 100);
			h.wind = num(a[4], 0, 500);
		} else if (*a[0] == 'D' && n >= 8 && h.n < NDAYS) {
			int date = date_key(a[1]);
			if (!date || (h.n && date <= h.day[h.n - 1].date)) continue;
			Day *d = &h.day[h.n++];
			float c = num(a[2], 0, 99);
			*d = (Day){ .date = date, .code = isnan(c) ? -1 : (int)c, .hi = num(a[3], -100, 100), .lo = num(a[4], -100, 100),
				    .rise = minutes(a[5]), .set = minutes(a[6]), .rain = num(a[7], 0, 100), .wind = n >= 9 ? num(a[8], 0, 500) : NAN };
			for (int i = 0; i < 24; i++) d->temp[i] = d->wet[i] = d->sky[i] = NAN;
		} else if (*a[0] == 'H' && n >= 6) {
			int i = day_index(date_key(a[1]));
			float hour = num(a[2], 0, 23);
			if (i < 0 || isnan(hour)) continue;
			h.day[i].temp[(int)hour] = num(a[3], -100, 100);
			h.day[i].sky[(int)hour] = num(a[4], 0, 99);
			h.day[i].wet[(int)hour] = num(a[5], 0, 100);
		}
	}
	fclose(f);
}

void
horizon_load(void)
{
	h.city = *conf_get("WEATHER_CITY", "") != 0;
	time_t now = time(NULL);
	struct tm t;
	localtime_r(&now, &t);
	h.cy = t.tm_year + 1900;
	h.cm = t.tm_mon;
	h.to = -1;
	if (!h.city) return;
	data_read();
	h.want = !h.n || now - h.at > STALE || h.at > now + 300;
}

void
horizon_size(int *w, int *hh)
{
	*w = h.city ? HORIZON_W : 320;
	*hh = h.city ? HORIZON_H : 316;
}

/* ------------------------------------------------------------------ */
/* piezas                                                              */

typedef struct {
	int sys_today, today, eff;	/* hoy según el sistema, según la ciudad, y el día que se muestra */
	float hour;			/* hora de la ciudad, con fracción */
	bool h12, light;
	struct tm tm;			/* hora del sistema */
} Now;

static int
key_of(const struct tm *t)
{
	return (t->tm_year + 1900) * 10000 + (t->tm_mon + 1) * 100 + t->tm_mday;
}

static struct tm
tm_of(int date)
{
	struct tm t = { .tm_year = date / 10000 - 1900, .tm_mon = date / 100 % 100 - 1, .tm_mday = date % 100, .tm_hour = 12, .tm_isdst = -1 };
	mktime(&t);
	return t;
}

static int
lum(uint32_t c)
{
	return (int)(c >> 24) * 3 + (int)(c >> 16 & 0xff) * 6 + (int)(c >> 8 & 0xff);
}

static Now
now_read(const Ui *ui)
{
	Now n;
	time_t t = time(NULL);
	localtime_r(&t, &n.tm);
	n.sys_today = key_of(&n.tm);
	time_t there = t + h.off;
	struct tm c;
	gmtime_r(&there, &c);
	n.today = h.n ? key_of(&c) : n.sys_today;
	n.hour = c.tm_hour + c.tm_min / 60.0f;
	n.eff = h.sel ? h.sel : n.today;
	n.h12 = strstr(conf_get("CLOCK_FMT", "%H:%M"), "%I") != NULL;
	n.light = lum(ui->th.fg) < lum(ui->th.bg);
	return n;
}

static void
hhmm(char *out, size_t cap, int min, bool h12)
{
	int hh = min / 60;
	if (h12) hh = hh % 12 ? hh % 12 : 12;
	snprintf(out, cap, "%d:%02d", hh, min % 60);
}

static void
choose(int date, const Now *n)
{
	h.sel = date == n->today && date == n->sys_today ? 0 : date;
	h.cy = date / 10000;
	h.cm = date / 100 % 100 - 1;
}

static void
go_today(const Now *n)
{
	h.sel = 0;
	h.cy = n->tm.tm_year + 1900;
	h.cm = n->tm.tm_mon;
}

static void
month_step(int d)
{
	h.cm += d;
	if (h.cm < 0) { h.cm = 11; h.cy--; }
	if (h.cm > 11) { h.cm = 0; h.cy++; }
	h.cy = CLAMP(h.cy, 1971, 2200);
}

/* texto suelto, sin tope: ui_text_in pide de más a lo ancho o pone "…" */
static void
put(Ui *ui, struct fcft_font *f, int x, int y, int hh, const char *s, uint32_t color)
{
	ui_text(ui, f, x, y + (hh - f->height) / 2, s, color, 0);
}

/* ------------------------------------------------------------------ */
/* arriba: la hora y el tiempo                                         */

static void
clock_block(Ui *ui, const Now *n, int px)
{
	const Theme *t = &ui->th;
	char hh[8], mm[8], date[96];
	strftime(hh, sizeof hh, n->h12 ? "%I" : "%H", &n->tm);
	strftime(mm, sizeof mm, "%M", &n->tm);
	struct fcft_font *f = font(px, 'l');
	int y = 18 + px * 73 / 100 - f->ascent, x = PAD;
	x += ui_text(ui, f, x, y, hh, t->fg, 0);
	x += ui_text(ui, f, x, y, ":", t->accent, 0);
	x += ui_text(ui, f, x, y, mm, t->fg, 0);
	if (n->h12) ui_text(ui, font(14, 'n'), x + 6, 18 + px * 73 / 100 - font(14, 'n')->ascent, n->tm.tm_hour < 12 ? "am" : "pm", t->dim, 0);
	snprintf(date, sizeof date, "%s, %d de %s", days_long[n->tm.tm_wday], n->tm.tm_mday, months[n->tm.tm_mon]);
	ui_text_in(ui, font(14, 'n'), R(PAD + 2, 18 + px * 73 / 100 + 6, h.city ? ui->w / 2 - PAD : ui->w - 2 * PAD, 22), date, t->fg, -1);
}

static void
weather_block(Ui *ui, const Now *n, int px)
{
	const Theme *t = &ui->th;
	int left = PAD + ui_text_width(font(px, 'l'), "00:00") + 36, right = ui->w - PAD;
	int line = 18 + px * 73 / 100 + 6;
	int i = day_index(n->eff), code = -1;
	bool current = n->eff == n->today, day = true;
	const Day *d = i < 0 ? NULL : &h.day[i];
	char big[32] = "", name[200] = "";
	if (current) {
		if (d) {
			int min = (int)(n->hour * 60);
			day = d->rise < 0 || d->set < 0 || (min >= d->rise && min < d->set);
			/* el archivo no trae el código de "ahora": el de la hora en curso */
			float c = d->sky[CLAMP((int)n->hour, 0, 23)];
			code = isnan(c) ? d->code : (int)c;
		}
		if (!isnan(h.temp)) snprintf(big, sizeof big, "%ld°", lroundf(h.temp));
		ui_utf8_copy(name, sizeof name, h.place, false);
		long age = (long)time(NULL) - h.at;
		size_t l = strlen(name);
		if (h.n && h.at && age > 3 * 3600) {
			if (age < 48 * 3600) snprintf(name + l, sizeof name - l, "  ·  hace %ld h", age / 3600);
			else snprintf(name + l, sizeof name - l, "  ·  hace %ld días", age / 86400);
		}
	} else {
		struct tm tm = tm_of(n->eff);
		snprintf(name, sizeof name, "%s, %d de %s", days_long[tm.tm_wday], tm.tm_mday, months[tm.tm_mon]);
		if (d && !isnan(d->hi) && !isnan(d->lo)) snprintf(big, sizeof big, "%ld° / %ld°", lroundf(d->hi), lroundf(d->lo));
		if (d) code = d->code;
	}
	ui_text_in(ui, font(14, 'n'), R(left, line, right - left, 22), name, t->dim, 1);
	if (!*big) return;
	int cy = 18 + px * 73 / 200;
	struct fcft_font *fb = font(current ? px * 2 / 3 : px / 2, 'l'), *ft = font(14, 'n');
	const char *text = code < 0 ? "" : weather_text(code);
	int bw = ui_text_width(fb, big), tw = ui_text_width(ft, text), icon = code < 0 ? 0 : 52;
	/* si no cabe la descripción, se queda sin ella */
	if (bw + icon + 14 + tw > right - left) tw = 0;
	int x = right - tw;
	if (tw) put(ui, ft, x, cy - 10, 22, text, t->fg);
	x -= bw + (tw ? 14 : 0);
	put(ui, fb, x, cy - fb->height / 2, fb->height, big, t->fg);
	if (code >= 0) weather_icon(ui, x - icon, cy - 20, 100, code, day);
}

/* ------------------------------------------------------------------ */
/* la franja del día                                                   */

/* tangentes de Fritsch-Carlson: la curva no se pasa de los datos */
static void
tangents(const float *v, float *m, int a, int b)
{
	for (int i = a; i <= b; i++) {
		float l = i > a ? v[i] - v[i - 1] : v[i + 1] - v[i], r = i < b ? v[i + 1] - v[i] : l;
		m[i] = l * r <= 0 ? 0 : (l + r) / 2;
	}
	for (int i = a; i < b; i++) {
		float d = v[i + 1] - v[i];
		if (d == 0) { m[i] = m[i + 1] = 0; continue; }
		float p = m[i] / d, q = m[i + 1] / d, s = p * p + q * q;
		if (s > 9) { m[i] = 3 / sqrtf(s) * p * d; m[i + 1] = 3 / sqrtf(s) * q * d; }
	}
}

static float
curve(const float *v, const float *m, int a, int b, float x)
{
	int i = CLAMP((int)x, a, b - 1);
	float s = CLAMP(x - i, 0.0f, 1.0f), s2 = s * s, s3 = s2 * s;
	return (2 * s3 - 3 * s2 + 1) * v[i] + (s3 - 2 * s2 + s) * m[i] + (-2 * s3 + 3 * s2) * v[i + 1] + (s3 - s2) * m[i + 1];
}

/* texto centrado en cx, sin salirse de la tarjeta, con un fondo que lo despega */
static void
tag(Ui *ui, struct fcft_font *f, Rect in, float cx, int y, const char *s, uint32_t color, bool back)
{
	int w = ui_text_width(f, s);
	int x = CLAMP((int)(cx - w / 2.0f), in.x + 4, in.x + in.w - w - 4);
	if (back) ui_rect(ui, R(x - 4, y, w + 8, 16), 5, alpha(ui->th.bg, 0xc0));
	put(ui, f, x, y, 16, s, color);
}

typedef struct { float x; char s[12]; uint32_t color; } Tick;

/* la fila de horas: entran por importancia y el que choque se queda fuera */
static void
axis(Ui *ui, Rect r, int y, const Tick *k, int n)
{
	int used[12][2], nu = 0;
	struct fcft_font *f = font(11, 'n');
	for (int i = 0; i < n && nu < 12; i++) {
		int w = ui_text_width(f, k[i].s);
		int x = CLAMP((int)(k[i].x - w / 2.0f), r.x + 5, r.x + r.w - w - 5);
		bool hit = false;
		for (int j = 0; j < nu; j++) hit |= x < used[j][1] + 7 && x + w + 7 > used[j][0];
		if (hit) continue;
		used[nu][0] = x;
		used[nu++][1] = x + w;
		put(ui, f, x, y, 18, k[i].s, k[i].color);
	}
}

static void
strip(Ui *ui, const Now *n, Rect r)
{
	const Theme *t = &ui->th;
	ui_rect(ui, r, 12, alpha(t->fg, n->light ? 0x05 : 0x04));
	int di = day_index(n->eff), a = -1, b = -1;
	const Day *d = di < 0 ? NULL : &h.day[di];
	float v[25], m[25];
	if (d) {
		for (int i = 0; i < 24; i++) {
			v[i] = d->temp[i];
			if (!isnan(v[i])) { if (a < 0) a = i; b = i; }
		}
		/* la medianoche que cierra el día es la primera hora del siguiente */
		v[24] = NAN;
		if (b == 23) {
			const Day *next = di + 1 < h.n ? d + 1 : NULL;
			v[24] = next && !isnan(next->temp[0]) ? next->temp[0] : v[23];
			b = 24;
		}
	}
	if (a < 0 || b <= a) {
		const char *s = h.n ? "Sin pronóstico para ese día" : h.running || h.want ? "Buscando el clima…"
				: *h.err ? h.err : "Sin datos del clima todavía";
		ui_text_in(ui, font(13, 'n'), R(r.x + 12, r.y, r.w - 24, r.h), s, t->dim, 0);
		ui_border(ui, r, 12, alpha(t->accent, 0x30));
		return;
	}
	for (int i = a + 1, last = a; i <= b; i++) {	/* huecos en medio: en línea recta */
		if (isnan(v[i])) continue;
		for (int j = last + 1; j < i; j++) v[j] = v[last] + (v[i] - v[last]) * (j - last) / (i - last);
		last = i;
	}

	float x0 = r.x + 14, w = r.w - 28;
	int top = r.y + (r.h < 100 ? 20 : 24), base = r.y + r.h - (r.h < 100 ? 20 : 22);
	/* de noche, el fondo más apagado (en tema claro, más oscuro) */
	if (d->rise >= 0 && d->set > d->rise) {
		int xr = (int)(x0 + w * d->rise / 1440), xs = (int)(x0 + w * d->set / 1440);
		Rect part[2] = { n->light ? R(r.x, r.y, xr - r.x, r.h) : R(xr, r.y, xs - xr, r.h),
				 n->light ? R(xs, r.y, r.x + r.w - xs, r.h) : R(0, 0, 0, 0) };
		for (int i = 0; i < 2; i++) {
			ui_clip(ui, &part[i]);
			ui_rect(ui, r, 12, alpha(t->fg, n->light ? 0x10 : 0x0a));
			ui_clip(ui, NULL);
		}
	}

	float lo = v[a], hi = v[a];
	int ilo = a, ihi = a;
	for (int i = a; i <= MIN(b, 23); i++) {
		if (!isnan(d->temp[i]) && v[i] < lo) lo = v[ilo = i];
		if (!isnan(d->temp[i]) && v[i] > hi) hi = v[ihi = i];
	}
	float bot = fminf(lo, fminf(v[a], v[b])), peak = fmaxf(hi, v[b]);
	if (peak - bot < SPREAD) { float c = (peak + bot) / 2; bot = c - SPREAD / 2; peak = c + SPREAD / 2; }
	float foot = MAX(8, (base - top) / 5);
#define YOF(temp) (base - foot - ((temp) - bot) / (peak - bot) * (base - foot - top))
#define XOF(hour) (x0 + w * (hour) / 24)
	tangents(v, m, a, b);

	/* cuánto de la curva ya pasó */
	float past = n->eff < n->today ? r.x + r.w : n->eff > n->today ? r.x : XOF(n->hour);
	uint32_t ground = mix(t->bg | 0xff, t->fg | 0xff, 0.04);
	for (int px = (int)ceilf(XOF(a)); px < (int)XOF(b); px++) {
		int y = (int)lroundf(YOF(curve(v, m, a, b, (px + 0.5f - x0) * 24 / w)));
		ui_rect(ui, R(px, y, 1, base - y), 0, alpha(t->accent, px < past ? 0xa0 : 0x1a));
	}
	float px = XOF(a), py = YOF(v[a]);
	for (float x = px + 3; px < XOF(b); x += 3) {
		float nx = fminf(x, XOF(b)), ny = YOF(curve(v, m, a, b, (nx - x0) * 24 / w));
		ui_line(ui, px, py, nx, ny, 2.2f, nx <= past + 1 ? mix(t->accent, t->fg, 0.3) : mix(ground, t->accent, 0.55));
		px = nx; py = ny;
	}
	ui_rect(ui, R(x0, base, w, 1), 0, alpha(t->accent, 0x50));

	bool marker = n->eff == n->today && n->hour >= a && n->hour <= b;
	float nx = XOF(n->hour), ny = 0;
	if (marker) {
		ny = YOF(curve(v, m, a, b, n->hour));
		ui_rect(ui, R((int)nx, top - 6, 1, base - top + 6), 0, alpha(t->fg, 0x60));
		ui_rect(ui, R((int)nx - 5, (int)ny - 5, 11, 11), 6, t->bg | 0xff);
		ui_rect(ui, R((int)nx - 3, (int)ny - 3, 7, 7), 4, t->fg);
	}
	/* máxima y mínima; la mínima cede si chocan o si el día es plano */
	struct fcft_font *fs = font(11, 'n');
	char s[64];
	float hx = XOF(ihi), lx = XOF(ilo);
	int hy = (int)YOF(v[ihi]) - 20, ly = (int)YOF(v[ilo]) - 20;
	snprintf(s, sizeof s, "%ld°", lroundf(v[ihi]));
	tag(ui, fs, r, hx, hy, s, t->fg, true);
	if (lroundf(v[ilo]) != lroundf(v[ihi]) && (fabsf(hx - lx) > 34 || abs(hy - ly) > 18)) {
		snprintf(s, sizeof s, "%ld°", lroundf(v[ilo]));
		tag(ui, fs, r, lx, ly, s, t->dim, true);
	}

	Tick k[8];
	int nk = 0;
	if (marker) k[nk++] = (Tick){ nx, "ahora", t->fg };
	for (int i = 0; i < 2; i++) {
		int min = i ? d->set : d->rise;
		if (min < 0) continue;
		char c[8];
		hhmm(c, sizeof c, min, n->h12);
		k[nk] = (Tick){ x0 + w * min / 1440, "", t->accent };
		snprintf(k[nk++].s, sizeof k->s, "%s%s", i ? "↓" : "↑", c);
	}
	static const int hours[] = { 0, 24, 12, 6, 18 };
	for (int i = 0; i < 5; i++) {
		k[nk] = (Tick){ XOF(hours[i]), "", t->dim };
		snprintf(k[nk++].s, sizeof k->s, "%d", hours[i]);
	}
	axis(ui, r, base + 2, k, nk);

	/* bajo el puntero */
	if (ui_hover(ui, r)) {
		int hr = CLAMP((int)lroundf((ui->mx - x0) * 24 / w), a, MIN(b, 23));
		if (!isnan(d->temp[hr])) {
			float x = XOF(hr), y = YOF(v[hr]);
			ui_rect(ui, R((int)x, top - 2, 1, base - top + 2), 0, alpha(t->fg, 0xa0));
			ui_rect(ui, R((int)x - 3, (int)y - 3, 7, 7), 4, t->fg);
			char c[8];
			hhmm(c, sizeof c, hr * 60, n->h12);
			int l = snprintf(s, sizeof s, "%s%s  ·  %ld°", c, !n->h12 ? "" : hr < 12 ? " am" : " pm", lroundf(v[hr]));
			if (!isnan(d->wet[hr])) snprintf(s + l, sizeof s - l, "  ·  lluvia %ld %%", lroundf(d->wet[hr]));
			struct fcft_font *f = font(12, 'n');
			int tw = ui_text_width(f, s) + 20;
			Rect p = R(CLAMP((int)x - tw / 2, r.x + 4, r.x + r.w - tw - 4), r.y + 4, tw, 22);
			ui_rect(ui, p, 7, t->bg | 0xff);
			ui_border(ui, p, 7, alpha(t->accent, 0x90));
			ui_text_in(ui, f, p, s, t->fg, 0);
		}
	}
	ui_border(ui, r, 12, alpha(t->accent, 0x30));
#undef XOF
#undef YOF
}

/* ------------------------------------------------------------------ */
/* calendario                                                          */

static bool
arrow(Ui *ui, Rect r, const char *s)
{
	bool hot = ui_hover(ui, r);
	if (hot) ui_rect(ui, r, 7, ui->th.card);
	ui_text_in(ui, font(17, 'n'), r, s, hot ? ui->th.accent : ui->th.dim, 0);
	return hot && ui->clicked;
}

static void
calendar(Ui *ui, Now *n, Rect r)
{
	const Theme *t = &ui->th;
	int th = r.h < 150 ? 20 : 24, wh = r.h < 150 ? 14 : 18;	/* título y fila L M X… */
	int rows = th + wh + 2;
	int cw = r.w / 7, rh = CLAMP((r.h - rows) / 6, 11, 23), x0 = r.x + (r.w - cw * 7) / 2;
	int px = rh >= 20 ? 13 : rh >= 16 ? 12 : 10;
	Rect title = R(r.x + 34, r.y, r.w - 68, th);
	if (arrow(ui, R(x0 + (cw - 26) / 2, r.y, 26, th), "‹")) { month_step(-1); ui->dirty = true; }
	if (arrow(ui, R(x0 + cw * 6 + (cw - 26) / 2, r.y, 26, th), "›")) { month_step(1); ui->dirty = true; }
	if (ui_hover(ui, title) && ui->clicked) { go_today(n); ui->dirty = true; }
	char s[64];
	snprintf(s, sizeof s, "%s %d", months[h.cm], h.cy);
	s[0] = (char)(s[0] - 'a' + 'A');
	ui_text_in(ui, font(14, 'b'), title, s, t->accent, 0);
	static const char *wd[] = { "L", "M", "X", "J", "V", "S", "D" };
	for (int i = 0; i < 7; i++) ui_text_in(ui, font(11, 'n'), R(x0 + i * cw, r.y + th + 2, cw, wh), wd[i], t->dim, 0);

	struct tm first = tm_of(h.cy * 10000 + (h.cm + 1) * 100 + 1);
	struct tm last = { .tm_year = h.cy - 1900, .tm_mon = h.cm + 1, .tm_mday = 0, .tm_hour = 12, .tm_isdst = -1 };
	mktime(&last);
	int off = (first.tm_wday + 6) % 7;
	for (int d = 1; d <= last.tm_mday; d++) {
		int c = off + d - 1, date = h.cy * 10000 + (h.cm + 1) * 100 + d;
		Rect q = R(x0 + (c % 7) * cw, r.y + rows + (c / 7) * rh, cw, rh);
		int bw = MIN(cw - 4, rh + 8);
		Rect mark = R(q.x + (cw - bw) / 2, q.y, bw, rh - 1);
		bool today = date == n->sys_today, hot = ui_hover(ui, q);
		if (hot && ui->clicked) { choose(date, n); ui->dirty = true; }
		if (today) ui_rect(ui, mark, 6, t->accent);
		else if (hot) ui_rect(ui, mark, 6, t->card);
		if (h.sel == date) ui_border(ui, mark, 6, today ? t->fg : t->accent);
		snprintf(s, sizeof s, "%d", d);
		ui_text_in(ui, font(px, today ? 'b' : 'n'), q, s, today ? t->accent_fg : c % 7 >= 5 ? t->dim : t->fg, 0);
	}
}

/* ------------------------------------------------------------------ */
/* la rueda                                                            */

/* gira hacia el día elegido; sin datos de ese día se queda donde está */
static void
wheel_aim(const Now *n)
{
	if (!h.n) { h.to = -1; h.turn = 0; return; }
	int i = day_index(n->eff);
	if (h.to < 0 || h.to >= h.n) {	/* la primera vez, sin girar */
		if (i < 0) for (i = h.n - 1; i > 0 && h.day[i].date > n->today; i--);
		h.to = i;
		h.pos = i;
		h.turn = 0;
	} else if (i >= 0 && i != h.to) {
		h.from = h.pos;
		h.to = i;
		h.turn = now_ms();
	}
	if (h.turn) {
		float k = (float)((now_ms() - h.turn) / TURN);
		if (k >= 1) { h.pos = h.to; h.turn = 0; }
		else h.pos = h.from + (h.to - h.from) * (1 - (1 - k) * (1 - k) * (1 - k));
	}
}

/* alto de cada fila según su distancia al centro: 0, 1 y 2 o más */
static float
by_distance(float a, float v0, float v1, float v2)
{
	return a < 1 ? v0 + (v1 - v0) * a : v1 + (v2 - v1) * MIN(a - 1, 1.0f);
}

static void
wheel(Ui *ui, Now *n, Rect r)
{
	const Theme *t = &ui->th;
	if (!h.n) {
		ui_text_in(ui, font(12, 'n'), r, h.running || h.want ? "Buscando los días…" : "Sin días que mostrar", t->dim, 0);
		return;
	}
	float z = fminf(1.0f, r.h / 128.0f), cy = r.y + r.h / 2.0f;
	float h0 = 32 * z, h1 = 25 * z, h2 = 21 * z;
	float mn = 200, mx = -200;
	for (int i = 0; i < h.n; i++) {
		if (!isnan(h.day[i].lo)) mn = fminf(mn, h.day[i].lo);
		if (!isnan(h.day[i].hi)) mx = fmaxf(mx, h.day[i].hi);
	}
	bool mine = day_index(n->eff) >= 0;
	/* la recámara: fija al centro, lo que gira son los días */
	Rect mid = R(r.x, (int)(cy - h0 / 2), r.w, (int)h0);
	ui_rect(ui, mid, 9, mine ? alpha(t->accent, 0x18) : t->panel);
	ui_border(ui, mid, 9, alpha(t->accent, mine ? 0x60 : 0x28));

	int clicked = -1;
	for (int i = 0; i < h.n; i++) {
		float off = i - h.pos, a = fabsf(off);
		if (a >= 2.6f) continue;
		float y = a < 1 ? a * (h0 + h1) / 2 : a < 2 ? (h0 + h1) / 2 + (a - 1) * (h1 + h2) / 2 : (h0 + h1) / 2 + (h1 + h2) / 2 + (a - 2) * h2;
		y = cy + (off < 0 ? -y : y);
		float rh = by_distance(a, h0, h1, h2);
		Rect q = R(r.x, (int)lroundf(y - rh / 2), r.w, (int)lroundf(rh));
		bool hot = ui_hover(ui, q) && ui_hover(ui, r);
		if (hot && ui->clicked) clicked = i;
		if (hot && a > 0.5f) ui_rect(ui, q, 8, t->card);
		int al = (int)by_distance(a, 255, 180, 115);
		if (a > 2) al = (int)(115 * (2.6f - a) / 0.6f);
		bool sel = mine && h.day[i].date == n->eff;
		const Day *d = &h.day[i];
		int px = (int)lroundf(by_distance(a, 16, 13, 11) * fminf(1.0f, z + 0.1f));
		struct fcft_font *f = font(px, sel ? 'b' : 'n');
		struct tm tm = tm_of(d->date), ref = tm_of(n->today), back = ref;
		back.tm_mday--;
		mktime(&back);
		const char *name = d->date == n->today ? "hoy" : d->date == key_of(&back) ? "ayer" : days_short[tm.tm_wday];
		ui_clip(ui, &r);
		ui_text_in(ui, f, R(q.x + 12, q.y, 44, q.h), name, alpha(sel ? t->accent : t->fg, al), -1);
		char s[32];
		if (isnan(d->hi) || isnan(d->lo)) snprintf(s, sizeof s, "—");
		else snprintf(s, sizeof s, "%ld° / %ld°", lroundf(d->hi), lroundf(d->lo));
		ui_text_in(ui, f, R(q.x + q.w - 110, q.y, 100, q.h), s, alpha(sel ? t->fg : t->fg, al), 1);
		int bh = (int)lroundf(by_distance(a, 12, 8, 7) * z);
		Rect bar = R(q.x + 60, (int)lroundf(y - bh / 2.0f), (q.w - 60 - 104) / 9 * 9, bh);
		if (!isnan(d->hi) && mx > mn && bar.w > 17 && a < 2.3f)
			ui_blocks(ui, bar, &(BlockSeg){ (int)(15 + 85 * (d->hi - mn) / (mx - mn)), alpha(t->accent, al) }, 1);
		ui_clip(ui, NULL);
	}
	if (clicked >= 0) { choose(h.day[clicked].date, n); ui->dirty = true; }
}

static void
details(Ui *ui, const Now *n, Rect r)
{
	int i = day_index(n->eff);
	bool current = n->eff == n->today;
	const Day *d = i < 0 ? NULL : &h.day[i];
	struct { const char *label; char val[24]; } it[4] = { { "Viento", "" }, { "Humedad", "" }, { "Lluvia", "" }, { "Sensación", "" } };
	float wind = current ? h.wind : d ? d->wind : NAN;
	if (!isnan(wind)) snprintf(it[0].val, sizeof it[0].val, "%ld km/h", lroundf(wind));
	if (current && !isnan(h.hum)) snprintf(it[1].val, sizeof it[1].val, "%ld %%", lroundf(h.hum));
	if (d && !isnan(d->rain)) snprintf(it[2].val, sizeof it[2].val, "%ld %%", lroundf(d->rain));
	if (current && !isnan(h.feels)) snprintf(it[3].val, sizeof it[3].val, "%ld°", lroundf(h.feels));
	struct fcft_font *f = font(12, 'n');
	int k = 0;
	for (int j = 0; j < 4; j++) {
		if (!*it[j].val) continue;
		Rect c = R(r.x + 12 + (k % 2) * (r.w / 2), r.y + (k / 2) * (r.h / 2), r.w / 2 - 12, r.h / 2);
		int lw = ui_text_width(f, it[j].label) + 7;
		ui_text_in(ui, f, c, it[j].label, ui->th.dim, -1);
		ui_text_in(ui, f, R(c.x + lw, c.y, c.w - lw, c.h), it[j].val, ui->th.fg, -1);
		k++;
	}
}

/* ------------------------------------------------------------------ */

void
horizon_frame(Ui *ui)
{
	const Theme *t = &ui->th;
	h.drawn = true;
	h.minute = time(NULL) / 60;
	if (ui->key == XKB_KEY_Escape) { ui_quit(ui); return; }
	Now n = now_read(ui);
	if (ui->key == XKB_KEY_Home) go_today(&n);
	if (ui->key == XKB_KEY_Left) month_step(-1);
	if (ui->key == XKB_KEY_Right) month_step(1);
	int step = ui->key == XKB_KEY_Up ? -1 : ui->key == XKB_KEY_Down ? 1 : 0;

	int px = !h.city ? (ui->h >= 300 ? 52 : 38) : ui->h >= 440 ? 60 : ui->h >= 360 ? 48 : 38;
	int head = 18 + px * 73 / 100 + 6 + 22 + 8;
	n = now_read(ui);

	if (!h.city) {
		clock_block(ui, &n, px);
		ui_rect(ui, R(PAD, head, ui->w - 2 * PAD, 1), 0, alpha(t->accent, 0x30));
		calendar(ui, &n, R(PAD, head + 8, ui->w - 2 * PAD, ui->h - head - 8 - 36));
		ui_text_in(ui, font(11, 'n'), R(10, ui->h - 30, ui->w - 20, 18), "Clima: elige tu ciudad en Ajustes > Complementos", t->dim, 0);
		return;
	}

	/* en pantallas chicas la franja cede primero y los márgenes se juntan */
	int gap = ui->h >= 360 ? 12 : 8, foot = ui->h >= 360 ? 14 : 8;
	int sh = CLAMP(ui->h - head - gap - foot - 186, 68, 150);
	Rect s = R(PAD, head, ui->w - 2 * PAD, sh);
	Rect low = R(PAD, s.y + s.h + gap, ui->w - 2 * PAD, ui->h - s.y - s.h - gap - foot);
	int calw = MIN(280, (low.w - 25) / 2);
	Rect right = R(low.x + calw + 25, low.y, low.w - calw - 25, low.h);
	int dh = low.h >= 150 ? 36 : 30;
	Rect wh = R(right.x, right.y, right.w, right.h - dh - 6);

	/* rueda del ratón, touchpad (ui->scroll ya junta sus pasos) y flechas */
	if (ui_hover(ui, wh)) step += ui->scroll;
	if (step && h.n) {
		int i = day_index(n.eff);
		if (i < 0) i = h.to;
		i = CLAMP(i + CLAMP(step, -h.n, h.n), 0, h.n - 1);
		choose(h.day[i].date, &n);
		n = now_read(ui);
	}
	calendar(ui, &n, R(low.x, low.y, calw, low.h));
	n = now_read(ui);	/* el clic del calendario ya cuenta en lo demás */
	ui_rect(ui, R(low.x + calw + 12, low.y + 6, 1, low.h - 12), 0, alpha(t->accent, 0x30));
	wheel_aim(&n);
	wheel(ui, &n, wh);
	n = now_read(ui);
	wheel_aim(&n);
	clock_block(ui, &n, px);
	weather_block(ui, &n, px);
	strip(ui, &n, s);
	details(ui, &n, R(right.x, wh.y + wh.h + 6, right.w, dh));
}

int
horizon_idle(Ui *ui)
{
	if (!h.drawn) return -1;	/* primero que se vea */
	if (h.want && !h.asked) {	/* un intento por apertura, sin esperarlo */
		h.asked = true;
		h.running = ui_job_start(&h.job, "exec vanta-weather update 2>/dev/null", NULL);
		h.want = false;
		ui->dirty = true;
	}
	int ms = (int)(60 - time(NULL) % 60) * 1000;
	if (h.running) {
		if (ui_job_done(&h.job)) {
			h.running = false;
			h.job.out[strcspn(h.job.out, "\n")] = 0;
			if (h.job.rc) ui_utf8_copy(h.err, sizeof h.err, h.job.rc == 127 ? "" : h.job.out, true);
			data_read();
			h.to = -1;		/* los días pudieron cambiar de sitio: sin girar */
			ui->dirty = true;
		} else ms = MIN(ms, 100);
	}
	if (time(NULL) / 60 != h.minute) ui->dirty = true;
	if (h.turn) { ui->dirty = true; return 15; }
	return ms;
}
