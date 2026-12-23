/* vanta-popup system: tablero del equipo y, al picar la distro, el árbol de
 * distros (distromap.c).
 *
 * Solo trabaja mientras está abierto: una muestra cada medio segundo leyendo
 * /proc y /sys, y en el mapa ni eso (redibuja solo si mueves algo). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "distromap.h"
#include "sysinfo.h"
#include "sysmenu.h"

#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define PAD 20
#define GAP 14
#define HEAD 28			/* franja del título de cada panel */
#define TICK 500		/* ms entre muestras */
#define BLINK 350		/* ms encendidos y ms apagados al llegar a 100 */
#define NS 60			/* muestras en las gráficas: 30 s */

static struct {
	bool map, late, drawn;
	double next;			/* próxima muestra */
	double flip;			/* al 100 %: próximo parpadeo; 0 = no toca */
	bool blink;			/* ahora mismo apagados */
	int cpu[NS], gpu[NS], n;	/* -1 = sin dato */
} m;

static double
now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

#define alpha ui_alpha
#define mix ui_mix
#define font(px, kind) ui_font(px, kind)

/* ------------------------------------------------------------------ */

void
sysmenu_load(void)
{
	sys_load();
	map_load();
	m.next = now_ms() + 150;	/* la segunda muestra, pronto: ya da cargas reales */
}

/* ------------------------------------------------------------------ */
/* piezas                                                              */

static void
panel(Ui *ui, Rect r, const char *title, bool hot)
{
	const Theme *t = &ui->th;
	ui_rect(ui, r, 0, alpha(t->accent, hot ? 0x14 : 0x08));
	ui_rect(ui, R(r.x, r.y, r.w, HEAD), 0, alpha(t->accent, hot ? 0x30 : 0x1a));
	ui_rect(ui, R(r.x, r.y, 1, r.h), 0, alpha(t->accent, 0x30));
	ui_rect(ui, R(r.x + r.w - 1, r.y, 1, r.h), 0, alpha(t->accent, 0x30));
	ui_rect(ui, R(r.x, r.y + HEAD, r.w, 2), 0, alpha(t->accent, 0xa0));
	ui_rect(ui, R(r.x, r.y + r.h - 1, r.w, 1), 0, alpha(t->accent, 0xa0));
	ui_text_in(ui, ui->font_small, R(r.x + 14, r.y, r.w - 40, HEAD), title, t->accent, -1);
	if (!strcmp(title, "DIAGNÓSTICO")) return;	/* ahí va el engranaje */
	float cx = r.x + r.w - 16, cy = r.y + HEAD / 2.0f;
	ui_poly(ui, (float[]){ cx - 4, cy, cx, cy - 4, cx + 4, cy, cx, cy + 4 }, 4, alpha(t->accent, 0xc0));
}

#define SLANT 0.16f		/* inclinación "\\": arriba a la izquierda, la base a la derecha */

/* número de 7 segmentos inclinado; apagados se adivinan, como en un display de verdad */
static void
digit(Ui *ui, Rect r, int v, uint32_t on, uint32_t off)
{
	static const unsigned char seg[] = { 0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07, 0x7f, 0x6f };
	unsigned bits = v < 0 ? 0 : seg[v % 10];
	float t = r.w * 0.17f, h = t / 2, x0 = r.x + h, x1 = r.x + r.w - h, y0 = r.y + h, y1 = r.y + r.h / 2.0f, y2 = r.y + r.h - h;
	const float s[7][4] = { { x0, y0, x1, y0 }, { x1, y0, x1, y1 }, { x1, y1, x1, y2 }, { x0, y2, x1, y2 },
				{ x0, y1, x0, y2 }, { x0, y0, x0, y1 }, { x0, y1, x1, y1 } };
	for (int i = 0; i < 7; i++) {
		float ax = s[i][0], ay = s[i][1], bx = s[i][2], by = s[i][3], g = 1.2f;	/* hueco entre segmentos */
		float flat[] = { ax + g, ay, ax + g + h, ay - h, bx - g - h, ay - h, bx - g, ay, bx - g - h, ay + h, ax + g + h, ay + h };
		float tall[] = { ax, ay + g, ax + h, ay + g + h, ax + h, by - g - h, ax, by - g, ax - h, by - g - h, ax - h, ay + g + h };
		float *p = ay == by ? flat : tall;
		for (int j = 0; j < 12; j += 2) p[j] += (p[j + 1] - y1) * SLANT;
		ui_poly(ui, p, 6, bits >> i & 1 ? on : off);
	}
}

static void
gauge(Ui *ui, Rect r, const char *label, int v)
{
	const Theme *t = &ui->th;
	ui_rect(ui, r, 10, alpha(t->bg, 0x90));
	ui_border(ui, r, 10, alpha(t->accent, 0x60));
	ui_border(ui, R(r.x + 1, r.y + 1, r.w - 2, r.h - 2), 9, alpha(t->accent, 0x60));
	int dh = r.h - 100, dw = MIN(dh * 45 / 100, (r.w - 24 - (int)(dh * SLANT)) * 5 / 21);
	dh = MIN(dh, dw * 24 / 10);
	int gap = dw * 3 / 5, x = r.x + (r.w - 3 * dw - 2 * gap) / 2, y = r.y + 24;
	uint32_t on = v >= 90 ? t->warn : t->accent, off = alpha(t->accent, 0x14);
	int d[3] = { v >= 100 ? 1 : -1, v >= 10 ? v / 10 % 10 : -1, v < 0 ? -1 : v % 10 };
	for (int i = 0; i < 3; i++) digit(ui, R(x + i * (dw + gap), y, dw, dh), v >= 100 && m.blink ? -1 : d[i], on, off);
	Rect bar = R(r.x + 20, r.y + r.h - 58, r.w - 40, 8);
	ui_rect(ui, bar, 4, alpha(t->accent, 0x20));
	if (v > 0) { bar.w = MAX(8, bar.w * MIN(v, 100) / 100); ui_rect(ui, bar, 4, on); }
	ui_text_in(ui, ui->font, R(r.x, r.y + r.h - 44, r.w, 36), v < 0 ? "GPU sin lectura" : label, mix(t->accent, t->fg, 0.35), 0);
}

static void
graph(Ui *ui, Rect r, const int *v, bool dots, uint32_t from, uint32_t to)
{
	const Theme *t = &ui->th;
	ui_rect(ui, r, 0, alpha(t->bg, 0x90));
	for (int i = 1; i < 4; i++) ui_rect(ui, R(r.x + 1, r.y + r.h * i / 4, r.w - 2, 1), 0, alpha(t->accent, 0x26));
	ui_border(ui, r, 0, alpha(t->accent, 0xc0));
	float w = r.w - 14, h = r.h - 16, px = 0, py = 0;
	bool prev = false;
	for (int i = 0; i < NS; i++) {
		if (v[i] < 0 || i < NS - m.n) { prev = false; continue; }
		float x = r.x + 7 + w * i / (NS - 1), y = r.y + 8 + h * (100 - MIN(v[i], 100)) / 100;
		uint32_t c = mix(from, to, (double)i / (NS - 1));
		if (prev) ui_line(ui, px, py, x, y, dots ? 1.6f : 2, dots ? alpha(c, 0x70) : c);
		if (dots) ui_rect(ui, R((int)x - 2, (int)y - 2, 5, 5), 2, c);
		px = x; py = y;
		prev = true;
	}
}

/* fila de medidor: bloques inclinados que se encienden */
static void
meter(Ui *ui, Rect r, const char *icon, const char *label, int pct, int hot, const char *val, const BlockSeg *ram)
{
	const Theme *t = &ui->th;
	ui_text_in(ui, ui->font, R(r.x, r.y, 20, r.h), icon, t->accent, 0);
	ui_text_in(ui, ui->font_small, R(r.x + 28, r.y, 84, r.h), label, t->fg, -1);
	int vw = 112;
	Rect b = R(r.x + 114, r.y + r.h / 2 - 6, r.w - 114 - vw, 12);
	if (ram) ui_blocks(ui, b, ram, 3);
	else ui_blocks(ui, b, &(BlockSeg){ pct, pct >= hot ? t->warn : 0 }, 1);
	ui_text_in(ui, ui->font_small, R(r.x + r.w - vw + 6, r.y, vw - 6, r.h), val, t->fg, 1);
}

static void
spec(Ui *ui, Rect r, const char *label, const char *val)
{
	ui_text_in(ui, ui->font_small, R(r.x, r.y, 92, r.h), label, ui->th.dim, -1);
	ui_text_in(ui, ui->font_small, R(r.x + 96, r.y, r.w - 96, r.h), val, ui->th.fg, -1);
}

/* ------------------------------------------------------------------ */
/* tablero                                                             */

/* tres tonos del acento: en uso el más vivo, caché más oscura, confirmada más todavía */
static void
ram_legend(Ui *ui, int x, int y, int w, const BlockSeg *seg)
{
	struct { const char *s; long mb; } v[] = { { "en uso", sys.mem_used }, { "caché", sys.mem_cache }, { "confirmada", sys.mem_commit } };
	for (int i = 0; i < 3; i++) {
		char b[48];
		snprintf(b, sizeof b, "%s %.1f", v[i].s, v[i].mb / 1024.0);
		int tw = ui_text_width(ui->font_small, b);
		if (tw + 13 > w) return;
		ui_rect(ui, R(x, y + 5, 8, 8), 2, seg[i].color);
		ui_text_in(ui, ui->font_small, R(x + 13, y, tw + 8, 18), b, ui->th.dim, -1);
		x += tw + 27;
		w -= tw + 27;
	}
}

static void
diagnostics(Ui *ui, Rect r)
{
	const Theme *t = &ui->th;
	panel(ui, r, "DIAGNÓSTICO", false);
	Rect gear = R(r.x + r.w - 32, r.y, 32, HEAD);
	bool gh = ui_hover(ui, gear);
	if (gh) ui_rect(ui, gear, 0, alpha(t->accent, 0x40));
	ui_text_in(ui, ui->font, gear, "\U000f0493", gh ? t->fg : t->accent, 0);
	if (gh) ui_text_in(ui, ui->font_small, R(gear.x - 210, gear.y, 204, HEAD), "Vanta Modules", t->fg, 1);
	if (gh && ui->clicked) { ui_spawn("vanta-modules"); ui_quit(ui); return; }
	struct { const char *icon, *label; int pct, hot; char val[48]; } g[5];
	int n = 0;
	if (sys.cpu_temp >= 0) {
		g[n].icon = "\U000f050f"; g[n].label = "Temp. CPU"; g[n].pct = sys.cpu_temp; g[n].hot = 85;
		snprintf(g[n++].val, sizeof g[0].val, "%d °C", sys.cpu_temp);
	}
	if (sys.gpu_temp >= 0) {
		g[n].icon = "\U000f08ae"; g[n].label = "Temp. GPU"; g[n].pct = sys.gpu_temp; g[n].hot = 85;
		snprintf(g[n++].val, sizeof g[0].val, "%d °C", sys.gpu_temp);
	}
	if (sys.watts >= 0) {
		g[n].icon = "\U000f140b"; g[n].label = sys.watts_cpu ? "Energía CPU" : "Energía"; g[n].pct = (int)(sys.watts * 100 / (sys.watts_cpu ? 150 : 60)); g[n].hot = 90;
		snprintf(g[n++].val, sizeof g[0].val, "%.1f W", sys.watts);
	}
	int ram = n;
	long mt = MAX(1, sys.mem_total);
	int up = (int)(sys.mem_used * 100 / mt), cp = (int)((sys.mem_used + sys.mem_cache) * 100 / mt);
	BlockSeg seg[3] = {
		{ up, up >= 90 ? t->warn : t->accent },
		{ cp, mix(t->bg, t->accent, 0.60) },
		{ (int)MIN(100, cp + MAX(0, sys.mem_commit - sys.mem_used) * 100 / mt), mix(t->bg, t->accent, 0.34) },
	};
	g[n].icon = "\U000f035b"; g[n].label = "Memoria"; g[n].pct = sys.mem_total ? (int)(sys.mem_used * 100 / sys.mem_total) : 0; g[n].hot = 90;
	snprintf(g[n++].val, sizeof g[0].val, "%.1f / %.1f GB", sys.mem_used / 1024.0, sys.mem_total / 1024.0);
	g[n].icon = "\U000f02ca"; g[n].label = "Disco"; g[n].pct = sys.disk_total ? (int)(sys.disk_used * 100 / sys.disk_total) : 0; g[n].hot = 92;
	snprintf(g[n++].val, sizeof g[0].val, "%.0f / %.0f GB", sys.disk_used / 1024.0, sys.disk_total / 1024.0);

	struct { const char *label; char val[160]; } s[8];
	int k = 0;
	s[k].label = "Kernel"; snprintf(s[k++].val, sizeof s[0].val, "%s", sys.kernel);
	s[k].label = "Procesador"; snprintf(s[k++].val, sizeof s[0].val, "%s  ·  %d hilos", *sys.cpu ? sys.cpu : "?", sys.threads);
	s[k].label = "Socket"; snprintf(s[k++].val, sizeof s[0].val, "%s", *sys.socket ? sys.socket : "No lo reconozco (CPU_SOCKET en vanta.conf)");
	s[k].label = "RAM"; snprintf(s[k++].val, sizeof s[0].val, "%s", *sys.ram ? sys.ram : "Tipo y velocidad: sin dato de udev");
	if (*sys.gpu) { s[k].label = "Gráficos"; snprintf(s[k++].val, sizeof s[0].val, "%s", sys.gpu); }
	char pk[40] = "";
	if (sys.pkgs > 0) snprintf(pk, sizeof pk, "  ·  %ld paquetes", sys.pkgs);
	s[k].label = "Sesión"; snprintf(s[k++].val, sizeof s[0].val, "%s%s%s%s", sys.wm, *sys.shell ? "  ·  " : "", sys.shell, pk);
	s[k].label = "Encendida";
	long mi = sys.uptime / 60;
	if (mi >= 1440) snprintf(s[k++].val, sizeof s[0].val, "%ld d %ld h", mi / 1440, mi % 1440 / 60);
	else snprintf(s[k++].val, sizeof s[0].val, "%ld h %ld min", mi / 60, mi % 60);

	int y = r.y + HEAD + 10, free = r.h - HEAD - 10 - 8 - 13 - 18, mh = MIN(26, free / (n + k) + 2), sh = MIN(24, (free - n * mh) / k);
	int x = r.x + 14, w = r.w - 28;
	for (int i = 0; i < n; i++, y += mh) {
		meter(ui, R(x, y, w, mh), g[i].icon, g[i].label, g[i].pct, g[i].hot, g[i].val, i == ram ? seg : NULL);
		if (i == ram) { ram_legend(ui, x + 114, y + mh - 2, w - 114, seg); y += 18; }
	}
	y += 6;
	ui_rect(ui, R(x, y, w, 1), 0, alpha(t->accent, 0x40));
	y += 7;
	for (int i = 0; i < k; i++, y += sh) spec(ui, R(x, y, w, sh), s[i].label, s[i].val);
}

static void
open_map(Ui *ui)
{
	m.map = true;
	ui->clicked = false;
	ui->dirty = true;
}

static void
dashboard(Ui *ui)
{
	const Theme *t = &ui->th;
	int W = ui->w - 2 * PAD, H = ui->h - 2 * PAD;
	int top = (H - GAP) * 45 / 100, bot = H - GAP - top, lw = (W - GAP) * 42 / 100, dh = 98;

	Rect r = R(PAD, PAD, lw, top - GAP - dh);
	panel(ui, r, "GPU", false);
	Rect in = R(r.x + 12, r.y + HEAD + 12, r.w - 24, r.h - HEAD - 24);
	graph(ui, in, m.gpu, true, t->dim, sys.gpu_load >= 90 ? t->warn : t->accent);
	if (sys.gpu_load < 0) ui_text_in(ui, ui->font_small, in, "Esta GPU no dice su carga", t->dim, 0);

	/* la distro: abre el mapa */
	r = R(PAD, PAD + top - dh, lw, dh);
	bool hot = ui_hover(ui, r);
	panel(ui, r, "DISTRO", hot);
	int cy = r.y + HEAD + (dh - HEAD) / 2 + 1;
	map_my_logo(ui, r.x + 40, cy, 42, t->accent);
	char fam[256];
	map_my_family(fam, sizeof fam);
	int tw = r.w - 78 - 44;
	ui_text(ui, font(22, 'b'), r.x + 76, cy - 25, sys.os, t->fg, tw);
	ui_text(ui, ui->font_small, r.x + 76, cy + 6, fam, t->dim, tw);
	ui_text_in(ui, ui->font_icon, R(r.x + r.w - 42, r.y + HEAD, 30, dh - HEAD), "\U000f0645", hot ? t->accent : t->dim, 0);
	if ((hot && ui->clicked) || ui->key == XKB_KEY_Return || ui->key == XKB_KEY_m) { open_map(ui); return; }

	r = R(PAD + lw + GAP, PAD, W - lw - GAP, top);
	panel(ui, r, "SISTEMA", false);
	int gw = (r.w - 3 * 18) / 2;
	gauge(ui, R(r.x + 18, r.y + HEAD + 20, gw, r.h - HEAD - 38), "CPU", sys.cpu_load);
	gauge(ui, R(r.x + 36 + gw, r.y + HEAD + 20, gw, r.h - HEAD - 38), "GPU", sys.gpu_load);

	int bl = (W - GAP) * 53 / 100;
	diagnostics(ui, R(PAD, PAD + top + GAP, bl, bot));

	r = R(PAD + bl + GAP, PAD + top + GAP, W - bl - GAP, bot);
	panel(ui, r, "SEÑAL DEL CPU", false);
	graph(ui, R(r.x + 14, r.y + HEAD + 14, r.w - 28, r.h - HEAD - 28 - 74), m.cpu, false, mix(t->bg, t->accent, 0.45), mix(t->accent, t->warn, 0.6));
	static const char *wd[] = { "DOM", "LUN", "MAR", "MIÉ", "JUE", "VIE", "SÁB" };
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	char b[64], d[32];
	if (!strftime(b, sizeof b, conf_get("CLOCK_FMT", "%H:%M"), &tm))	/* no cabe: b quedaría sin escribir */
		strftime(b, sizeof b, "%H:%M", &tm);
	ui_text_in(ui, font(28, 'n'), R(r.x, r.y + r.h - 78, r.w, 40), b, t->fg, 0);
	strftime(d, sizeof d, "%Y-%m-%d", &tm);
	int a = ui_text_width(ui->font, wd[tm.tm_wday]), c = ui_text_width(ui->font, d), x = r.x + (r.w - a - c - 12) / 2;
	ui_text(ui, ui->font, x, r.y + r.h - 36, wd[tm.tm_wday], t->dim, 0);
	ui_text(ui, ui->font, x + a + 12, r.y + r.h - 36, d, mix(t->accent, t->fg, 0.3), 0);
}

/* ------------------------------------------------------------------ */

void
sysmenu_frame(Ui *ui)
{
	m.drawn = true;
	if (m.map) {
		if (map_frame(ui, R(PAD, PAD, ui->w - 2 * PAD, ui->h - 2 * PAD), false)) return;
		m.map = false;
		m.n = 0;	/* mientras veías el mapa no se midió: la gráfica empieza de nuevo */
		m.next = 0;
		ui->clicked = false;
		ui->dirty = true;
		return;
	}
	if (ui->key == XKB_KEY_Escape) ui_quit(ui);
	else dashboard(ui);
}

int
sysmenu_idle(Ui *ui)
{
	if (!m.drawn) return -1;	/* primero que se vea */
	if (!m.late) {
		m.late = true;
		sys_late();
		ui->dirty = true;
	}
	if (m.map) return -1;
	double now = now_ms();
	if (now >= m.next) {
		sys_sample();
		memmove(m.cpu, m.cpu + 1, sizeof m.cpu - sizeof *m.cpu);
		memmove(m.gpu, m.gpu + 1, sizeof m.gpu - sizeof *m.gpu);
		m.cpu[NS - 1] = sys.cpu_load;
		m.gpu[NS - 1] = sys.gpu_load;
		if (m.n < NS) m.n++;
		m.next = now + TICK;
		ui->dirty = true;
	}
	/* al tope los números parpadean */
	if (sys.cpu_load < 100 && sys.gpu_load < 100) { m.flip = 0; m.blink = false; }
	else if (now >= m.flip) {
		m.blink = m.flip && !m.blink;
		m.flip = now + BLINK;
		ui->dirty = true;
	}
	return (int)ceil((m.flip ? MIN(m.next, m.flip) : m.next) - now);
}
