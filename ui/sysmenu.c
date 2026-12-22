/* vanta-popup system: tablero del equipo y, al picar la distro, el árbol de
 * distros (arrastrar, rueda para zoom) con el camino de la tuya marcado.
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

#include "image.h"
#include "sysinfo.h"
#include "sysmenu.h"
#include "distros.h"

#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define PAD 20
#define GAP 14
#define HEAD 28			/* franja del título de cada panel */
#define TICK 500		/* ms entre muestras */
#define BLINK 350		/* ms encendidos y ms apagados al llegar a 100 */
#define NS 60			/* muestras en las gráficas: 30 s */

/* mapa, en unidades de zoom 1 */
#define YEAR0 1991
#define YEAR_W 62.0
#define ROW_H 46.0
#define NODE_R 16.0
#define ELBOW 30.0		/* la rama baja a esta distancia a la izquierda del logo */
#define Z_MIN 0.03
#define Z_MAX 2.6

/* de dónde sale el logo: nada (inicial), glifo de la fuente, silueta de Vanta que
 * se tiñe con el tema, o imagen del usuario con sus colores */
enum { L_NONE, L_GLYPH, L_MASK, L_OWN };

typedef struct {
	Distro d;
	int up, row;
	bool approx;		/* año de memoria */
	double x, y, end;
	int kind, ipx;
	pixman_image_t *img;	/* de ipx por ipx */
	char *file;
} Node;

static struct {
	bool map, late, drawn;
	double next;			/* próxima muestra */
	double flip;			/* al 100 %: próximo parpadeo; 0 = no toca */
	bool blink;			/* ahora mismo apagados */
	int cpu[NS], gpu[NS], n;	/* -1 = sin dato */

	Node nd[NDISTROS + 1];
	int nn, me;
	double wmax, hmax;		/* tamaño del árbol */
	double z, ox, oy;		/* pantalla = mundo * z + o */
	bool placed, down, moved;
	int px, py, hover, pick;
} m = { .me = -1, .hover = -1, .pick = -1 };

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

/* glifo centrado por su dibujo, no por su caja de texto */
static void
glyph(Ui *ui, struct fcft_font *f, uint32_t cp, int cx, int cy, uint32_t rgba)
{
	const struct fcft_glyph *g = f ? fcft_rasterize_char_utf32(f, cp, FCFT_SUBPIXEL_NONE) : NULL;
	if (!g) return;
	char s[8];
	int n = 0;
	if (cp < 0x80) s[n++] = (char)cp;
	else if (cp < 0x800) { s[n++] = (char)(0xc0 | cp >> 6); s[n++] = (char)(0x80 | (cp & 63)); }
	else if (cp < 0x10000) { s[n++] = (char)(0xe0 | cp >> 12); s[n++] = (char)(0x80 | (cp >> 6 & 63)); s[n++] = (char)(0x80 | (cp & 63)); }
	else { s[n++] = (char)(0xf0 | cp >> 18); s[n++] = (char)(0x80 | (cp >> 12 & 63)); s[n++] = (char)(0x80 | (cp >> 6 & 63)); s[n++] = (char)(0x80 | (cp & 63)); }
	s[n] = 0;
	ui_text(ui, f, cx - g->width / 2 - g->x, cy - g->height / 2 + g->y - f->ascent, s, rgba, 0);
}

/* ¿la Nerd Font instalada trae ese logo? (las viejas no tienen los últimos) */
static bool
has_glyph(struct fcft_font *f, uint32_t cp)
{
	const struct fcft_glyph *a = fcft_rasterize_char_utf32(f, cp, FCFT_SUBPIXEL_NONE);
	const struct fcft_glyph *b = fcft_rasterize_char_utf32(f, 0x10fffd, FCFT_SUBPIXEL_NONE);	/* nadie lo usa */
	if (!a || !a->width) return false;
	if (!b || a->width != b->width || a->height != b->height) return true;
	int sa = pixman_image_get_stride(a->pix), sb = pixman_image_get_stride(b->pix);
	const char *pa = (const char *)pixman_image_get_data(a->pix), *pb = (const char *)pixman_image_get_data(b->pix);
	return sa != sb || memcmp(pa, pb, (size_t)sa * (size_t)a->height) != 0;
}

/* ------------------------------------------------------------------ */
/* árbol                                                               */

static bool
is_id(const Distro *d, const char *id, size_t n)
{
	if (!n) return false;
	if (strlen(d->id) == n && !strncasecmp(d->id, id, n)) return true;
	for (const char *p = d->alias; *p; p += strcspn(p, "|"), p += *p == '|')
		if (strcspn(p, "|") == n && !strncasecmp(p, id, n)) return true;
	return false;
}

static int
find_distro(const char *id, size_t n)
{
	for (int i = 0; i < m.nn; i++) if (is_id(&m.nd[i].d, id, n)) return i;
	return -1;
}

static bool
in_path(int i, int of)
{
	for (; of >= 0; of = m.nd[of].up) if (of == i) return true;
	return false;
}

static int row;

static void
set_row(int i)
{
	m.nd[i].row = row;
	m.nd[i].y = row++ * ROW_H;
}

/* una fila por distro; las hijas más nuevas van pegadas a la madre, así las ramas
 * de las viejas bajan por la izquierda sin cruzar a nadie. En el camino de tu
 * distro, la que sigue va del lado contrario a sus hermanas: queda junto a su
 * madre y el camino entero cabe a la vista aunque Debian tenga 60 hijas */
static void
place(int i, bool up)
{
	Node *n = &m.nd[i];
	n->x = (n->d.year - YEAR0) * YEAR_W;
	if (n->up >= 0) n->x = MAX(n->x, m.nd[n->up].x + ELBOW + NODE_R + 14);
	n->end = n->x;
	m.wmax = MAX(m.wmax, n->x);
	int kids[NDISTROS + 1], k = 0, next = -1;
	for (int j = 0; j < m.nn; j++) {
		if (m.nd[j].up != i) continue;
		if (in_path(j, m.me)) { next = j; continue; }
		int at = k++;
		for (; at > 0 && m.nd[kids[at - 1]].d.year < m.nd[j].d.year; at--) kids[at] = kids[at - 1];
		kids[at] = j;
	}
	if (next >= 0 && !up) place(next, true);
	if (up) for (int j = k - 1; j >= 0; j--) place(kids[j], false);
	set_row(i);
	if (!up) for (int j = 0; j < k; j++) place(kids[j], false);
	if (next >= 0 && up) place(next, false);
	if (next >= 0) n->end = m.nd[next].x - ELBOW;
	for (int j = 0; j < k; j++) n->end = MAX(n->end, m.nd[kids[j]].x - ELBOW);
}

static void
build_tree(void)
{
	static char own_name[64];
	for (m.nn = 0; m.nn < NDISTROS; m.nn++) {
		m.nd[m.nn].d = distros[m.nn];
		if ((m.nd[m.nn].approx = distros[m.nn].year < 0)) m.nd[m.nn].d.year = (short)-distros[m.nn].year;
		m.nd[m.nn].up = *distros[m.nn].parent ? find_distro(distros[m.nn].parent, strlen(distros[m.nn].parent)) : -1;
	}
	/* LMDE se presenta como linuxmint, pero sale directo de Debian */
	if (!strcmp(sys.id, "linuxmint") && !strcmp(sys.like, "debian")) m.me = find_distro("lmde", 4);
	else m.me = find_distro(sys.id, strlen(sys.id));
	if (m.me < 0) {
		/* no está en la lista: se cuelga de su madre según ID_LIKE */
		time_t t = time(NULL);
		Node *n = &m.nd[m.nn];
		snprintf(own_name, sizeof own_name, "%.60s", sys.name);
		n->d = (Distro){ sys.id, own_name, "", (short)(localtime(&t)->tm_year + 1900), 0, "", "" };
		n->up = -1;
		for (const char *l = sys.like; *l && n->up < 0; l += strcspn(l, " "), l += strspn(l, " "))
			n->up = find_distro(l, strcspn(l, " "));
		if (n->up < 0) n->up = find_distro("gnu", 3);
		m.me = m.nn++;
	}
	row = 0;
	for (int i = 0; i < m.nn; i++) if (m.nd[i].up < 0) { place(i, false); row++; }
	m.hmax = row * ROW_H;
}

/* las dos raíces, Linux y GNU/Linux, no son distros */
static bool is_root(int i) { return m.nd[i].up < 0 || !strcmp(m.nd[i].d.id, "gnu"); }

/* qué utilidades usa: lo dice ella o la primera de sus madres que lo diga */
static const char *
userland(int i)
{
	for (; i >= 0; i = m.nd[i].up) if (*m.nd[i].d.base) return is_root(i) && m.nd[i].up >= 0 ? "" : m.nd[i].d.base;
	return "";
}

/* ¿cuelga de la rama GNU/Linux? */
static bool
gnu(int i)
{
	for (; i >= 0; i = m.nd[i].up) if (!strcmp(m.nd[i].d.id, "gnu")) return true;
	return false;
}

/* "Debian → Ubuntu → Linux Mint" */
static void
lineage(int i, char *out, size_t cap)
{
	int st[16], n = 0;
	for (; i >= 0 && n < 16 && (!n || !is_root(i)); i = m.nd[i].up) st[n++] = i;
	size_t o = 0;
	*out = 0;
	while (n-- > 0 && o < cap)
		o += (size_t)snprintf(out + o, cap - o, "%s%s", o ? "  →  " : "", m.nd[st[n]].d.name);
}

void
sysmenu_load(void)
{
	sys_load();
	build_tree();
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

/* ~/.config/vanta/distros/ID.svg|png manda; luego la fuente y luego lo que trae Vanta */
static void
find_logo(Ui *ui, Node *n)
{
	char p[1024];
	const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
	for (int i = 0; i < 2 && *n->d.id && !strchr(n->d.id, '/'); i++) {
		snprintf(p, sizeof p, "%s%s/vanta/distros/%s.%s", x && *x ? x : h ? h : "", x && *x ? "" : "/.config", n->d.id, i ? "png" : "svg");
		if (!access(p, R_OK) && (n->file = strdup(p))) { n->kind = L_OWN; return; }
	}
	if (n->d.glyph && has_glyph(ui->font_icon, n->d.glyph)) { n->kind = L_GLYPH; return; }
	char name[128];
	/* las variantes de Linux From Scratch llevan el logo de LFS; SUSE Enterprise, el de SUSE */
	const char *file = strlen(n->d.id) == 4 && !strcmp(n->d.id + 1, "lfs") ? "lfs" : !strcmp(n->d.id, "sles") ? "suse" : n->d.id;
	snprintf(name, sizeof name, "distros/%s.png", file);
	if (*n->d.id && !strchr(n->d.id, '/') && !access(ui_share(p, sizeof p, name), R_OK) && (n->file = strdup(p))) n->kind = L_MASK;
}

/* logo o, si no hay, la inicial */
static void
logo(Ui *ui, Node *n, int cx, int cy, int px, uint32_t c)
{
	if (n->kind >= L_MASK && (!n->img || n->ipx != px)) {
		if (n->img) pixman_image_unref(n->img);
		n->ipx = px;
		if (!(n->img = image_load(n->file, px))) n->kind = L_NONE;
	}
	Rect box = R(cx - px / 2, cy - px / 2, px, px);
	if (n->kind == L_OWN) ui_image(ui, n->img, box);
	else if (n->kind == L_MASK) ui_mask(ui, n->img, box, c);
	else if (n->kind == L_GLYPH) glyph(ui, font(px, 'i'), n->d.glyph, cx, cy, c);
	else glyph(ui, font(MAX(6, px * 3 / 4), 'b'), (unsigned char)(n->d.name[0] >= 'a' && n->d.name[0] <= 'z' ? n->d.name[0] - 32 : n->d.name[0]), cx, cy, c);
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
	m.down = m.moved = false;
	m.hover = m.pick = -1;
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
	Node *me = &m.nd[m.me];
	bool hot = ui_hover(ui, r);
	panel(ui, r, "DISTRO", hot);
	int cy = r.y + HEAD + (dh - HEAD) / 2 + 1;
	logo(ui, me, r.x + 40, cy, 42, t->accent);
	char fam[256];
	if (!is_root(me->up)) lineage(m.me, fam, sizeof fam);
	else snprintf(fam, sizeof fam, "No sale de ninguna otra");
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
	strftime(b, sizeof b, conf_get("CLOCK_FMT", "%H:%M"), &tm);
	ui_text_in(ui, font(28, 'n'), R(r.x, r.y + r.h - 78, r.w, 40), b, t->fg, 0);
	strftime(d, sizeof d, "%Y-%m-%d", &tm);
	int a = ui_text_width(ui->font, wd[tm.tm_wday]), c = ui_text_width(ui->font, d), x = r.x + (r.w - a - c - 12) / 2;
	ui_text(ui, ui->font, x, r.y + r.h - 36, wd[tm.tm_wday], t->dim, 0);
	ui_text(ui, ui->font, x + a + 12, r.y + r.h - 36, d, mix(t->accent, t->fg, 0.3), 0);
}

/* ------------------------------------------------------------------ */
/* mapa                                                                */

static int SX(double x) { return (int)lround(x * m.z + m.ox); }
static int SY(double y) { return (int)lround(y * m.z + m.oy); }

static void
center_on(Rect v, int i, double z)
{
	m.z = z;
	m.ox = v.x + v.w * 0.55 - m.nd[i].x * z;
	m.oy = v.y + v.h * 0.5 - m.nd[i].y * z;
}

/* que se vea todo el camino de tu distro si cabe a un tamaño legible */
static void
show_mine(Rect v)
{
	double x0 = m.nd[m.me].x, y0 = m.nd[m.me].y, x1 = x0, y1 = y0;
	double z = 9;
	for (int i = m.me; i >= 0; i = m.nd[i].up) {
		double l = MIN(x0, m.nd[i].x), u = MIN(y0, m.nd[i].y), r = MAX(x1, m.nd[i].x), d = MAX(y1, m.nd[i].y);
		double nz = MIN((v.w - 120) / (r - l + 160), (v.h - 90) / (d - u + 60));
		if (is_root(i) && i != m.me && nz < 0.55) break;	/* las raíces solo si caben sin alejarse */
		x0 = l; y0 = u; x1 = r; y1 = d; z = nz;
	}
	/* con sus hijas, si no hay que alejarse mucho para que quepan */
	double hx = x1, hy = y1, ly = y0;
	for (int i = 0; i < m.nn; i++) {
		if (!in_path(m.me, i)) continue;
		hx = MAX(hx, m.nd[i].x); hy = MAX(hy, m.nd[i].y); ly = MIN(ly, m.nd[i].y);
	}
	double hz = MIN((v.w - 120) / (hx - x0 + 160), (v.h - 90) / (hy - ly + 60));
	if (hz >= 0.5 && (hx > x1 || hy > y1 || ly < y0)) { z = hz; x1 = hx; y1 = hy; y0 = ly; }
	if (z < 0.4) { center_on(v, m.me, 0.9); return; }
	m.z = MIN(z, 1.15);
	m.ox = v.x + v.w / 2.0 - ((x0 + x1) / 2 + 40) * m.z;
	m.oy = v.y + v.h / 2.0 - (y0 + y1) / 2 * m.z;
}

static void
zoom_at(double f, double x, double y)
{
	double z = MAX(Z_MIN, MIN(Z_MAX, m.z * f));
	m.ox = x - (x - m.ox) * z / m.z;
	m.oy = y - (y - m.oy) * z / m.z;
	m.z = z;
}

static void
hseg(Ui *ui, int x0, int x1, int y, int w, uint32_t c) { if (x1 > x0) ui_rect(ui, R(x0, y - w / 2, x1 - x0, w), 0, c); }

/* de la línea de la madre a la hija: baja y dobla con curva */
static void
branch(Ui *ui, Rect v, const Node *p, const Node *n, int w, uint32_t c, bool along)
{
	int bx = SX(n->x - ELBOW), py = SY(p->y), ny = SY(n->y), nx = SX(n->x);
	if (along) hseg(ui, SX(p->x), bx + (w + 1) / 2, py, w, c);	/* tramo sobre la línea de la madre */
	int dir = ny < py ? -1 : 1, top = MIN(ny, py), low = MAX(ny, py);
	if (low < v.y || top > v.y + v.h || bx > v.x + v.w || nx < v.x) return;
	int r = MIN((int)(12 * m.z), low - top);
	ui_rect(ui, R(bx - w / 2, dir > 0 ? top : top + r, w, low - r - top), 0, c);
	if (r > 2) {
		float ax = bx - w / 2 + w / 2.0f, cx = ax + r, cy = ny - dir * r, px = ax, qy = cy;
		for (int i = 1; i <= 6; i++) {
			float a = (float)(M_PI / 2 * i / 6), x = cx - r * cosf(a), y = cy + dir * r * sinf(a) - w / 2 + w / 2.0f;
			ui_line(ui, px, qy, x, y, w, c);
			px = x; qy = y;
		}
	}
	hseg(ui, bx + MAX(r, 0), nx, ny, w, c);
}

static void
draw_tree(Ui *ui, Rect all)
{
	Rect v = R(all.x, all.y + 22, all.w, all.h - 22);
	ui_clip(ui, &v);
	const Theme *t = &ui->th;
	uint32_t bg = t->bg | 0xff, line = mix(bg, t->accent, 0.42), hl = m.hover >= 0 ? m.hover : m.pick;
	int focus = (int)hl;
	/* años */
	double yw = YEAR_W * m.z;
	int step = yw > 42 ? 1 : yw > 21 ? 2 : yw > 9 ? 5 : 10;
	for (int y = YEAR0; y <= 2028; y++) {
		int x = SX((y - YEAR0) * YEAR_W);
		if ((y % step && step > 1) || x < v.x || x > v.x + v.w) continue;
		ui_rect(ui, R(x, v.y, 1, v.h), 0, alpha(t->accent, 0x16));
	}
	/* ramas; las marcadas al final, encima de todo */
	int w = m.z < 0.4 ? 1 : 2;
	for (int i = 0; i < m.nn; i++) {
		const Node *n = &m.nd[i];
		int y = SY(n->y);
		if (n->end > n->x && y > v.y - 4 && y < v.y + v.h + 4) hseg(ui, SX(n->x), SX(n->end) + 1, y, w, line);
		if (n->up >= 0) branch(ui, v, &m.nd[n->up], n, w, line, false);
	}
	uint32_t other = mix(bg, t->fg, 0.75);
	for (int i = focus; i >= 0; i = m.nd[i].up)
		if (m.nd[i].up >= 0) branch(ui, v, &m.nd[m.nd[i].up], &m.nd[i], w, other, true);
	for (int i = m.me; i >= 0; i = m.nd[i].up)
		if (m.nd[i].up >= 0) branch(ui, v, &m.nd[m.nd[i].up], &m.nd[i], w + 2, t->accent, true);

	/* de medio lejos los logos no encogen tanto como el mapa, mientras quepan en su fila */
	double rowh = ROW_H * m.z;
	int rad = MAX(2, (int)MAX(NODE_R * m.z, MIN(10, rowh * 0.42)));
	int tpx = rowh < 15 ? 0 : (int)MAX(13 * m.z, 11);
	for (int i = 0; i < m.nn; i++) {
		Node *n = &m.nd[i];
		int x = SX(n->x), y = SY(n->y);
		bool mine = in_path(i, m.me), self = i == m.me, hot = focus >= 0 && in_path(i, focus);
		int rr = self ? MAX(rad, m.z >= 0.4 ? 13 : 5) * 5 / 4 + 1 : mine ? MAX(rad, m.z >= 0.4 ? 13 : 5) : rad;
		if (y < v.y - 60 || y > v.y + v.h + 60 || x > v.x + v.w + 60 || x < v.x - 320) continue;
		uint32_t ring = mine ? t->accent : hot ? other : line;
		if (self) {	/* halo */
			ui_rect(ui, R(x - rr - 7, y - rr - 7, 2 * rr + 14, 2 * rr + 14), rr + 7, alpha(t->accent, 0x30));
			ui_rect(ui, R(x - rr - 3, y - rr - 3, 2 * rr + 6, 2 * rr + 6), rr + 3, alpha(t->accent, 0x60));
		}
		ui_rect(ui, R(x - rr, y - rr, 2 * rr, 2 * rr), rr, ring);
		if (!self && rr > 4) { int q = mine ? 2 : 1; ui_rect(ui, R(x - rr + q, y - rr + q, 2 * (rr - q), 2 * (rr - q)), rr - q, i == m.hover ? mix(bg, t->accent, 0.3) : bg); }
		if (rr >= 5) logo(ui, n, x, y, rr * (self ? 20 : 5) / (self ? 16 : 4), self ? t->accent_fg : mine ? t->accent : hot ? t->fg : mix(bg, t->fg, 0.7));
		int px = mine || i == m.hover ? MAX(tpx, 12) : tpx;
		if (px < 8) continue;
		px = MIN(px, 30);
		struct fcft_font *f = font(px, mine ? 'b' : 'n');
		if (!f) continue;
		/* sobre la línea si de ahí salen hijas; si no, al lado */
		int ty = n->end > n->x ? y - f->height - w : y - f->height / 2;
		int tx = x + rr + MAX(4, (int)(7 * m.z));
		if (mine && !self && m.z < 0.4) tx = x - ui_text_width(f, n->d.name);	/* de lejos se encimarían */
		ui_text(ui, f, tx, ty, n->d.name, self ? t->accent : mine || hot ? t->fg : t->dim, 0);
	}
	/* regla de años, siempre a la vista */
	ui_clip(ui, &all);
	ui_rect(ui, R(v.x, all.y, v.w, 22), 0, alpha(t->bg, 0xa0));
	for (int y = YEAR0; y <= 2028; y += 1) {
		int x = SX((y - YEAR0) * YEAR_W);
		if ((y % step && step > 1) || x < v.x - 20 || x > v.x + v.w + 20) continue;
		char b[8];
		snprintf(b, sizeof b, "%d", y);
		ui_text_in(ui, ui->font_small, R(x - 24, all.y, 48, 22), b, t->dim, 0);
	}
}

static void
map_view(Ui *ui)
{
	const Theme *t = &ui->th;
	Rect r = R(PAD, PAD, ui->w - 2 * PAD, ui->h - 2 * PAD);
	panel(ui, r, "", false);
	ui_text_in(ui, ui->font_small, R(r.x + 104, r.y, 300, HEAD), "MAPA DE DISTROS", t->accent, -1);
	Rect v = R(r.x + 1, r.y + HEAD + 2, r.w - 2, r.h - HEAD - 2 - 34);
	if (!m.placed) { show_mine(v); m.placed = true; }

	/* botones de la franja */
	struct { const char *s; int w; } bt[] = { { "‹ Volver", 84 }, { "−", 28 }, { "+", 28 }, { "Mi distro", 82 }, { "Todo", 52 } };
	int act = -1, x = r.x + r.w - 32;
	for (int i = 4; i >= 0; i--) {
		Rect b;
		if (i) { x -= bt[i].w; b = R(x, r.y, bt[i].w, HEAD); x -= 4; }
		else b = R(r.x, r.y, bt[0].w, HEAD);
		bool h = ui_hover(ui, b);
		if (h) ui_rect(ui, b, 0, alpha(t->accent, 0x40));
		ui_text_in(ui, ui->font_small, b, bt[i].s, h ? t->fg : mix(t->accent, t->fg, 0.4), 0);
		if (h && ui->clicked) act = i;
	}
	double cx = v.x + v.w / 2.0, cy = v.y + v.h / 2.0;
	switch (ui->key) {
	case XKB_KEY_Left: m.ox += 60; break;
	case XKB_KEY_Right: m.ox -= 60; break;
	case XKB_KEY_Up: m.oy += 60; break;
	case XKB_KEY_Down: m.oy -= 60; break;
	case XKB_KEY_plus: case XKB_KEY_equal: case XKB_KEY_KP_Add: act = 2; break;
	case XKB_KEY_minus: case XKB_KEY_KP_Subtract: act = 1; break;
	case XKB_KEY_Home: case XKB_KEY_0: act = 3; break;
	}
	if (act == 0) { m.map = false; m.n = 0; m.next = 0; ui->clicked = false; ui->dirty = true; return; }
	if (act == 1) zoom_at(1 / 1.25, cx, cy);
	if (act == 2) zoom_at(1.25, cx, cy);
	if (act == 3) { show_mine(v); m.pick = -1; }
	if (act == 4) {
		m.z = MAX(Z_MIN, MIN((v.w - 60) / (m.wmax + 160), (v.h - 44) / m.hmax));
		m.ox = v.x + (v.w - m.wmax * m.z) / 2 - 10;
		m.oy = v.y + 36;
	}

	/* ratón: arrastrar mueve, la rueda acerca hacia el puntero */
	bool in = ui_hover(ui, v), out = ui->mx == -1 && ui->my == -1;
	if (ui->mdown && !m.down && in) { m.down = true; m.moved = false; m.px = ui->mx; m.py = ui->my; }
	if (m.down && !out) {
		int dx = ui->mx - m.px, dy = ui->my - m.py;
		if (m.moved || abs(dx) + abs(dy) > 4) {
			m.moved = true;
			m.ox += dx; m.oy += dy;
			m.px = ui->mx; m.py = ui->my;
		}
	}
	if (ui->scroll_px && in) zoom_at(exp(-ui->scroll_px * 0.0125), ui->mx, ui->my);
	/* que el árbol no se pierda de vista */
	m.ox = MAX(v.x + 80 - (m.wmax + 120) * m.z, MIN(m.ox, v.x + v.w - 80));
	m.oy = MAX(v.y + 60 - m.hmax * m.z, MIN(m.oy, v.y + v.h - 60));

	m.hover = -1;
	double hr = MAX(NODE_R * m.z + 3, MIN(11, ROW_H * m.z / 2 + 1));
	for (int i = 0; i < m.nn && in && !m.moved; i++) {
		double dx = ui->mx - SX(m.nd[i].x), dy = ui->my - SY(m.nd[i].y);
		if (dx * dx + dy * dy <= hr * hr) { m.hover = i; break; }
	}
	if (ui->clicked && in && !m.moved) m.pick = m.hover == m.pick ? -1 : m.hover;
	if (!ui->mdown) m.down = m.moved = false;

	draw_tree(ui, v);
	ui_clip(ui, NULL);

	/* pie: de quién hablamos y de dónde viene */
	Rect f = R(r.x + 14, r.y + r.h - 34, r.w - 28, 34);
	ui_rect(ui, R(r.x, f.y, r.w, 1), 0, alpha(t->accent, 0x40));
	int who = m.hover >= 0 ? m.hover : m.pick >= 0 ? m.pick : m.me;
	char b[480], l[300], yr[16];
	const char *tools = userland(who);
	bool g = gnu(who);
	lineage(who, l, sizeof l);
	snprintf(yr, sizeof yr, "%s%d", m.nd[who].approx ? "~" : "", m.nd[who].d.year);
	if (who == m.me && m.me >= NDISTROS) snprintf(b, sizeof b, "Tu distro  ·  %s", l);
	else if (is_root(who)) snprintf(b, sizeof b, "%s  ·  %s", l, m.nd[who].d.base);
	else snprintf(b, sizeof b, "%s%s  ·  %s  ·  %s%s%s", who == m.me ? "Tu distro  ·  " : "", l, yr,
		      g ? "GNU/Linux" : "Linux con ", g && *tools ? ", " : "", tools);
	const char *help = "arrastra  ·  rueda: zoom  ·  Esc: volver";
	int hw = ui_text_width(ui->font_small, help);
	ui_text_in(ui, ui->font, R(f.x, f.y, f.w - hw - 20, f.h), b, who == m.me ? t->accent : t->fg, -1);
	ui_text_in(ui, ui->font_small, f, help, t->dim, 1);
}

/* ------------------------------------------------------------------ */

void
sysmenu_frame(Ui *ui)
{
	if (!m.drawn) {
		for (int i = 0; i < m.nn; i++) find_logo(ui, &m.nd[i]);
		m.drawn = true;
	}
	if (ui->key == XKB_KEY_Escape || (m.map && ui->key == XKB_KEY_BackSpace)) {
		if (!m.map) { ui_quit(ui); return; }
		m.map = false;
		m.n = 0;	/* mientras veías el mapa no se midió: la gráfica empieza de nuevo */
		m.next = 0;
	}
	if (m.map) map_view(ui);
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
