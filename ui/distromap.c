/* Mapa de distros: el árbol (arrastrar, rueda para zoom) con el camino de la tuya
 * marcado, buscador, estadísticas y una ficha por distro. Lo usan vanta-distros y el
 * menú del sistema (vanta-popup system).
 *
 * Los datos salen de distros/info/ID.txt: uno por distro en el código de Vanta, y juntos en
 * share/vanta/distros/info.txt ya instalado. Los tuyos, en ~/.config/vanta/distros/ID.txt.
 * Solo se redibuja si mueves algo. */
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "distromap.h"
#include "image.h"
#include "png.h"
#include "sysinfo.h"

#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define HEAD 28			/* franja de arriba */
#define FOOT 34
#define LIST_W 250		/* resultados de la búsqueda */
#define STATS_W 290
#define DOUBLE 400		/* ms entre los dos clics */

/* en unidades de zoom 1 */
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
enum { ACTIVE, PAUSED, DEAD, UNKNOWN };

/* los textos apuntan al archivo ya leído */
typedef struct {
	const char *id, *name, *parent, *alias, *base, *pm, *desc;
	int year, month, end, state;	/* mes: 0 = no se sabe */
	unsigned glyph;
	bool approx, end_approx;	/* año de memoria: sale con "~" */
} Distro;

typedef struct {
	Distro d;
	int up, row;
	int kin;		/* cuántas salieron de ella, contando a las hijas de sus hijas */
	int hit;		/* búsqueda: 1 = sale, 2 = es justo la que buscas */
	double x, y, end;
	int kind, ipx;
	pixman_image_t *img;	/* de ipx por ipx */
	char *file;
} Node;

typedef struct { const char *name; int n; } Count;

static struct {
	Node *nd;
	int nn, cap, me, last;		/* last = año en que termina el mapa */
	double wmax, hmax;		/* tamaño del árbol */
	double z, ox, oy;		/* pantalla = mundo * z + o */
	bool drawn, placed, down, moved, own;	/* own: tu distro no estaba en la lista */
	int px, py, hover, pick;
	int clicked_on;			/* para el doble clic */
	double clicked_at;

	char q[64];
	bool typing;
	int *list, *depth, nlist, sel, scroll;	/* resultados, en orden de familia */
	char what[96];

	bool stats;
	int state[4], total, gnus, kids_max;
	Count fam[8], pm[8];
	int nfam, npm, best_year, best_n, oldest;

	int card;			/* distro de la ficha abierta; -1 = ninguna */
	char saved[600];		/* "Guardada en …" */
} m = { .me = -1, .hover = -1, .pick = -1, .card = -1, .clicked_on = -1, .oldest = -1 };

static const uint32_t state_color[4] = { 0x4fc26bff, 0xf0c13aff, 0xe5484dff, 0x8b8d94ff };
static const char *const state_name[4] = { "Activa", "En pausa", "Muerta", "Desconocido" };
static const char *const state_many[4] = { "Activas", "En pausa", "Muertas", "Estado desconocido" };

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
/* datos                                                               */

static int
year_of(const char *s, bool *approx)
{
	*approx = *s == '~';
	int y = atoi(s + *approx);
	return y >= YEAR0 && y <= 2100 ? y : 0;
}

static int by_id(const char *id) { for (int i = 0; i < m.nn; i++) if (!strcasecmp(m.nd[i].d.id, id)) return i; return -1; }

static Node *
add(const char *id)
{
	int at = by_id(id);
	if (at < 0) {
		if (m.nn == m.cap) {
			int cap = m.cap ? m.cap * 2 : 512;
			Node *n = realloc(m.nd, (size_t)cap * sizeof *n);
			if (!n) return NULL;
			m.nd = n;
			m.cap = cap;
		}
		at = m.nn++;
	}
	m.nd[at] = (Node){ .d = { .id = id, .name = id, .parent = "gnu", .alias = "", .base = "", .pm = "", .desc = "", .state = UNKNOWN }, .up = -1 };
	return &m.nd[at];
}

/* [id] y renglones clave=valor; el archivo se queda en memoria porque de ahí son los textos */
static void
read_info(const char *path)
{
	FILE *f = fopen(path, "re");
	if (!f) return;
	struct stat st;
	char *b = !fstat(fileno(f), &st) && S_ISREG(st.st_mode) && st.st_size < 4 << 20 ? malloc((size_t)st.st_size + 1) : NULL;
	size_t l = b ? fread(b, 1, (size_t)st.st_size, f) : 0;
	fclose(f);
	if (!b) return;
	b[l] = 0;
	Node *n = NULL;
	for (char *p = b, *next; p; p = next) {
		if ((next = strchr(p, '\n'))) *next++ = 0;
		p[strcspn(p, "\r")] = 0;
		char *v = strchr(p, '=');
		if (*p == '[') {
			p[strcspn(p, "]")] = 0;
			n = p[1] ? add(p + 1) : NULL;
			continue;
		}
		if (!n || !v || *p == '#') continue;
		*v++ = 0;
		Distro *d = &n->d;
		if (!strcmp(p, "nombre") && *v) d->name = v;
		else if (!strcmp(p, "madre")) d->parent = v;
		else if (!strcmp(p, "salida")) { d->year = year_of(v, &d->approx); d->month = strchr(v, '-') ? atoi(strchr(v, '-') + 1) : 12; }
		else if (!strcmp(p, "fin")) d->end = year_of(v, &d->end_approx);
		else if (!strcmp(p, "gestor")) d->pm = v;
		else if (!strcmp(p, "utilidades")) d->base = v;
		else if (!strcmp(p, "alias")) d->alias = v;
		else if (!strcmp(p, "glifo")) d->glyph = (unsigned)strtoul(v, NULL, 16);
		else if (!strcmp(p, "descripcion")) d->desc = v;
		else if (!strcmp(p, "estado")) d->state = *v == 'a' ? ACTIVE : *v == 'p' ? PAUSED : *v == 'm' ? DEAD : UNKNOWN;
	}
}

static const char *
config_dir(void)
{
	static char p[512];
	const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
	snprintf(p, sizeof p, "%s%s/vanta/distros", x && *x ? x : h ? h : "", x && *x ? "" : "/.config");
	return p;
}

static void
read_all(void)
{
	char p[1024];
	read_info(ui_share(p, sizeof p, "distros/info.txt"));
	DIR *d = opendir(config_dir());
	for (struct dirent *e; d && (e = readdir(d));) {
		size_t l = strlen(e->d_name);
		if (l < 5 || strcmp(e->d_name + l - 4, ".txt")) continue;
		snprintf(p, sizeof p, "%s/%s", config_dir(), e->d_name);
		read_info(p);
	}
	if (d) closedir(d);
	/* las dos raíces, siempre */
	Node *n;
	if (by_id("linux") < 0 && (n = add("linux"))) { n->d.name = "Linux"; n->d.state = ACTIVE; }
	if (by_id("gnu") < 0 && (n = add("gnu"))) { n->d.name = "GNU/Linux"; n->d.state = ACTIVE; }
	for (int i = 0; i < m.nn; i++) {
		if (!strcmp(m.nd[i].d.id, "linux")) { m.nd[i].d.parent = ""; m.nd[i].d.year = YEAR0; }
		else if (!strcmp(m.nd[i].d.id, "gnu")) m.nd[i].d.parent = "linux";
	}
}

/* ------------------------------------------------------------------ */
/* árbol                                                               */

/* las dos raíces, Linux y GNU/Linux, no son distros */
static bool is_root(int i) { return m.nd[i].up < 0 || !strcmp(m.nd[i].d.id, "gnu"); }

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
	for (int i = 0; i < m.nn; i++) if (strlen(m.nd[i].d.id) == n && !strncasecmp(m.nd[i].d.id, id, n)) return i;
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
	/* en el montón y solo las suyas: la función es recursiva y con una cadena larga
	 * de madres un arreglo de m.nn en cada nivel acabaría la pila */
	int nk = 0, k = 0, next = -1;
	for (int j = 0; j < m.nn; j++) nk += m.nd[j].up == i;
	int *kids = nk ? malloc((size_t)nk * sizeof *kids) : NULL;
	for (int j = 0; j < m.nn; j++) {
		if (m.nd[j].up != i) continue;
		if (in_path(j, m.me)) { next = j; continue; }
		if (!kids) continue;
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
	free(kids);
}

static void
build_tree(void)
{
	static char own_name[64];
	time_t now = time(NULL);
	int year = localtime(&now)->tm_year + 1900, gnu;
	read_all();
	if (m.nn < 2) return;
	gnu = by_id("gnu");
	for (int i = 0; i < m.nn; i++) {
		Distro *d = &m.nd[i].d;
		if (!d->year) { d->year = year; d->approx = true; }
		m.nd[i].up = *d->parent ? find_distro(d->parent, strlen(d->parent)) : -1;
		if (m.nd[i].up < 0 && strcmp(d->id, "linux")) m.nd[i].up = gnu;
	}
	/* un archivo tuyo puede decir que dos distros son madre una de otra */
	for (int i = 0; i < m.nn; i++) {
		int n = 0;
		for (int j = i; j >= 0 && n <= m.nn; j = m.nd[j].up) n++;
		if (n > m.nn) m.nd[i].up = gnu;
	}
	/* LMDE se presenta como linuxmint, pero sale directo de Debian */
	if (!strcmp(sys.id, "linuxmint") && !strcmp(sys.like, "debian")) m.me = find_distro("lmde", 4);
	else m.me = find_distro(sys.id, strlen(sys.id));
	if (m.me < 0 || is_root(m.me)) {
		/* no está en la lista: se cuelga de su madre según ID_LIKE */
		int up = -1;
		for (const char *l = sys.like; *l && up < 0; l += strcspn(l, " "), l += strspn(l, " "))
			up = find_distro(l, strcspn(l, " "));
		ui_utf8_copy(own_name, 61, sys.name, false);
		Node *n = add(*sys.id && m.me < 0 ? sys.id : "tu-distro");
		if (!n) { m.me = gnu; return; }
		n->d.name = own_name;
		n->d.year = year;
		n->d.state = ACTIVE;
		n->up = up < 0 ? gnu : up;
		m.own = true;
		m.me = (int)(n - m.nd);
	}
	for (int i = 0; i < m.nn; i++) {
		m.last = MAX(m.last, m.nd[i].d.year);
		for (int j = m.nd[i].up; j >= 0; j = m.nd[j].up) m.nd[j].kin++;
	}
	m.last = MAX(m.last, year) + 2;
	m.list = calloc((size_t)m.nn, sizeof *m.list);
	m.depth = calloc((size_t)m.nn, sizeof *m.depth);
	row = 0;
	for (int i = 0; i < m.nn; i++) if (m.nd[i].up < 0) { place(i, false); row++; }
	m.hmax = row * ROW_H;
}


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
	ui_utf8_copy(out, cap, out, false);	/* si no cupo, sin medio carácter */
}

/* ~/.config/vanta/distros/ID.svg|png manda; luego la fuente y luego lo que trae Vanta */
static void
find_logo(Ui *ui, Node *n)
{
	char p[1024];
	for (int i = 0; i < 2 && *n->d.id && !strchr(n->d.id, '/'); i++) {
		snprintf(p, sizeof p, "%s/%s.%s", config_dir(), n->d.id, i ? "png" : "svg");
		if (!access(p, R_OK) && (n->file = strdup(p))) { n->kind = L_OWN; return; }
	}
	if (n->d.glyph && has_glyph(ui->font_icon, n->d.glyph)) { n->kind = L_GLYPH; return; }
	char name[128];
	/* las variantes de Linux From Scratch llevan el logo de LFS; SUSE Enterprise, el de SUSE */
	const char *file = strlen(n->d.id) == 4 && !strcmp(n->d.id + 1, "lfs") ? "lfs" : !strcmp(n->d.id, "sles") ? "suse" : n->d.id;
	snprintf(name, sizeof name, "distros/logos/%s.png", file);
	if (*n->d.id && !strchr(n->d.id, '/') && !access(ui_share(p, sizeof p, name), R_OK) && (n->file = strdup(p))) n->kind = L_MASK;
}

/* logo o, si no hay, la inicial */
static void
logo(Ui *ui, Node *n, int cx, int cy, int px, uint32_t c)
{
	if (n->kind >= L_MASK && (!n->img || n->ipx != ui_px(px))) {
		if (n->img) pixman_image_unref(n->img);
		n->ipx = ui_px(px);
		if (!(n->img = image_load(n->file, n->ipx))) n->kind = L_NONE;
	}
	Rect box = R(cx - px / 2, cy - px / 2, px, px);
	if (n->kind == L_OWN) ui_image(ui, n->img, box);
	else if (n->kind == L_MASK) ui_mask(ui, n->img, box, c);
	else if (n->kind == L_GLYPH) glyph(ui, font(px, 'i'), n->d.glyph, cx, cy, c);
	else glyph(ui, font(MAX(6, px * 3 / 4), 'b'), (unsigned char)(n->d.name[0] >= 'a' && n->d.name[0] <= 'z' ? n->d.name[0] - 32 : n->d.name[0]), cx, cy, c);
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
	bool finding = *m.q;
	uint32_t bg = t->bg | 0xff, line = mix(bg, t->accent, 0.42), hl = m.hover >= 0 ? m.hover : m.pick;
	int focus = (int)hl;
	/* años */
	double yw = YEAR_W * m.z;
	int step = yw > 42 ? 1 : yw > 21 ? 2 : yw > 9 ? 5 : 10;
	for (int y = YEAR0; y <= m.last; y++) {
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
		bool mine = in_path(i, m.me), self = i == m.me, hot = focus >= 0 && in_path(i, focus), off = finding && !n->hit && !hot;
		int rr = self ? MAX(rad, m.z >= 0.4 ? 13 : 5) * 5 / 4 + 1 : mine ? MAX(rad, m.z >= 0.4 ? 13 : 5) : rad;
		if (y < v.y - 60 || y > v.y + v.h + 60 || x > v.x + v.w + 60 || x < v.x - 320) continue;
		uint32_t ring = off ? mix(bg, line, 0.5) : mine ? t->accent : hot || n->hit ? other : line;
		if (n->hit == 2) ui_rect(ui, R(x - rr - 4, y - rr - 4, 2 * rr + 8, 2 * rr + 8), rr + 4, alpha(t->fg, 0x50));
		if (self && !off) {	/* halo */
			ui_rect(ui, R(x - rr - 7, y - rr - 7, 2 * rr + 14, 2 * rr + 14), rr + 7, alpha(t->accent, 0x30));
			ui_rect(ui, R(x - rr - 3, y - rr - 3, 2 * rr + 6, 2 * rr + 6), rr + 3, alpha(t->accent, 0x60));
		}
		ui_rect(ui, R(x - rr, y - rr, 2 * rr, 2 * rr), rr, ring);
		if (!self && rr > 4) { int q = mine ? 2 : 1; ui_rect(ui, R(x - rr + q, y - rr + q, 2 * (rr - q), 2 * (rr - q)), rr - q, i == m.hover ? mix(bg, t->accent, 0.3) : bg); }
		if (rr >= 5) logo(ui, n, x, y, rr * (self ? 20 : 5) / (self ? 16 : 4), off ? mix(bg, t->fg, self ? 0.5 : 0.25) : self ? t->accent_fg : mine ? t->accent : hot || n->hit ? t->fg : mix(bg, t->fg, 0.7));
		int px = mine || i == m.hover ? MAX(tpx, 12) : tpx;
		if (px < 8 || off) continue;
		px = MIN(px, 30);
		struct fcft_font *f = font(px, mine ? 'b' : 'n');
		if (!f) continue;
		/* sobre la línea si de ahí salen hijas; si no, al lado */
		int ty = n->end > n->x ? y - f->height - w : y - f->height / 2;
		int tx = x + rr + MAX(4, (int)(7 * m.z));
		if (mine && !self && m.z < 0.4) tx = x - ui_text_width(f, n->d.name);	/* de lejos se encimarían */
		ui_text(ui, f, tx, ty, n->d.name, self ? t->accent : mine || hot || n->hit ? t->fg : t->dim, 0);
	}
	/* regla de años, siempre a la vista */
	ui_clip(ui, &all);
	ui_rect(ui, R(v.x, all.y, v.w, 22), 0, alpha(t->bg, 0xa0));
	for (int y = YEAR0; y <= m.last; y++) {
		int x = SX((y - YEAR0) * YEAR_W);
		if ((y % step && step > 1) || x < v.x - 20 || x > v.x + v.w + 20) continue;
		char b[8];
		snprintf(b, sizeof b, "%d", y);
		ui_text_in(ui, ui->font_small, R(x - 24, all.y, 48, 22), b, t->dim, 0);
	}
}

/* ------------------------------------------------------------------ */
/* buscador                                                            */

/* minúsculas y sin acentos (los del español y sus vecinos) */
static void
fold(const char *s, char *out, size_t cap)
{
	static const char lat[] = "aaaaaaaceeeeiiiidnooooo*ouuuuypsaaaaaaaceeeeiiiidnooooo/ouuuuypy";
	size_t o = 0;
	for (const unsigned char *p = (const unsigned char *)s; *p && o + 1 < cap; p++) {
		if (*p == 0xc3 && p[1] >= 0x80 && p[1] < 0xc0) out[o++] = lat[*++p - 0x80];
		else if (*p >= 'A' && *p <= 'Z') out[o++] = (char)(*p + 32);
		else out[o++] = (char)*p;
	}
	out[o] = 0;
}

static bool
one_of(const char *w, const char *list)
{
	size_t n = strlen(w);
	for (const char *p = list; (p = strstr(p, w)); p += n)
		if ((p == list || p[-1] == ' ') && (!p[n] || p[n] == ' ')) return true;
	return false;
}

/* ¿w es uno de sus gestores? "pacman, pamac" */
static bool
has_pm(const Distro *d, const char *w)
{
	char b[128];
	fold(d->pm, b, sizeof b);
	size_t n = strlen(w);
	for (char *p = b; *p; p += strcspn(p, ","), p += strspn(p, ", "))
		if (strcspn(p, ",") == n && !strncmp(p, w, n)) return true;
	return false;
}

/* el nombre completo, sin contar "Linux" ni "OS" al final: Arch, Arch Linux, arch */
static bool
is_named(int i, const char *w)
{
	const Distro *d = &m.nd[i].d;
	char b[128];
	fold(d->name, b, sizeof b);
	if (!strcmp(b, w) || is_id(d, w, strlen(w))) return true;
	size_t l = strlen(b), n = strlen(w);
	return n < l && !strncmp(b, w, n) && (!strcmp(b + n, " linux") || !strcmp(b + n, " os") || !strncmp(b + n, " (", 2));
}

static void
walk(int i, int depth)
{
	if (m.nlist == m.nn) return;
	if (m.nd[i].hit) {
		m.list[m.nlist] = i;
		m.depth[m.nlist++] = depth++;
	}
	for (int j = 0; j < m.nn; j++) if (m.nd[j].up == i) walk(j, depth);
}

static bool
under(int i, int root) { return in_path(root, i); }

/* Lo que escribes, palabra por palabra: un año, un estado o un gestor filtran; lo demás
 * es un nombre. Si es justo el de una distro sale con toda su familia. */
static void
search(void)
{
	char q[80], word[12][80], name[80] = "", pm[80] = "";
	int nw = 0, y0 = 0, y1 = 0, state = -1;
	bool alone = false, died = false, family = false;
	fold(m.q, q, sizeof q);
	m.nlist = m.sel = m.scroll = 0;
	*m.what = 0;
	for (int i = 0; i < m.nn; i++) m.nd[i].hit = 0;
	for (char *p = strtok(q, " "); p && nw < 12; p = strtok(NULL, " ")) snprintf(word[nw++], sizeof *word, "%s", p);
	if (!nw) return;

	/* "red hat" o "void" son nombres antes que otra cosa */
	char all[80] = "";
	for (int i = 0; i < nw; i++) snprintf(all + strlen(all), sizeof all - strlen(all), "%s%s", i ? " " : "", word[i]);
	bool whole = false;
	for (int i = 0; i < m.nn && !whole; i++) whole = is_named(i, all);
	for (int i = 0; i < nw && !whole; i++) {
		const char *w = word[i];
		int a = 0, b = 0, used = 0;
		size_t l = strlen(w);
		if (one_of(w, "activa activas activo activos viva vivas vivo vivos active alive")) state = ACTIVE;
		else if (one_of(w, "pausa pausada pausadas pausado pausados paused")) state = PAUSED;
		else if (one_of(w, "muerta muertas muerto muertos descontinuada descontinuadas dead discontinued")) state = DEAD;
		else if (one_of(w, "murio murieron termino terminaron")) { state = DEAD; died = true; }
		else if (one_of(w, "desconocido desconocidos desconocida desconocidas unknown")) state = UNKNOWN;
		else if (one_of(w, "independiente independientes")) alone = true;
		else if (l == 4 && sscanf(w, "%4d%n", &a, &used) == 1 && used == 4 && a >= 1900) y0 = y1 = a;
		else if (l == 9 && sscanf(w, "%4d-%4d%n", &a, &b, &used) == 2 && used == 9) { y0 = MIN(a, b); y1 = MAX(a, b); }
		else if (nw > 1 && one_of(w, "de del la las el los con que en y distro distros familia derivada derivadas derivado derivados basada basadas estado gestor paquetes ano sigue siguen usa usan")) continue;
		else {
			bool isname = false, ispm = false;
			for (int j = 0; j < m.nn; j++) { isname |= is_named(j, w); ispm |= has_pm(&m.nd[j].d, w); }
			if (ispm && !isname && !*pm) snprintf(pm, sizeof pm, "%s", w);
			else snprintf(name + strlen(name), sizeof name - strlen(name), "%s%s", *name ? " " : "", w);
		}
	}
	if (whole) snprintf(name, sizeof name, "%s", all);

	/* el nombre: exacto con su familia (y quien lo use de gestor); si no, los que lo contienen;
	 * si tampoco, por sus utilidades o su descripción */
	int exact = -1;
	if (*name) {
		for (int i = 0; i < m.nn; i++) if (is_named(i, name)) { m.nd[i].hit = 2; if (exact < 0 || m.nd[i].kin > m.nd[exact].kin) exact = i; }
		for (int i = 0; i < m.nn && exact >= 0; i++) {
			if (m.nd[i].hit) continue;
			for (int j = m.nd[i].up; j >= 0 && !m.nd[i].hit; j = m.nd[j].up) if (m.nd[j].hit == 2) m.nd[i].hit = 1;
			if (has_pm(&m.nd[i].d, name)) m.nd[i].hit = 1;
		}
		for (int how = 0, n = 0; how < 3 && exact < 0 && !n; how++) for (int i = 0; i < m.nn; i++) {
			char b[600], copy[80];
			fold(!how ? m.nd[i].d.name : how == 1 ? userland(i) : m.nd[i].d.desc, b, sizeof b);
			snprintf(copy, sizeof copy, "%s", name);
			bool ok = !is_root(i);
			for (char *w = strtok(copy, " "); w; w = strtok(NULL, " ")) ok = ok && (strstr(b, w) || (!how && strstr(m.nd[i].d.id, w)));
			if (ok) { m.nd[i].hit = 1; n++; }
		}
		family = exact >= 0 && m.nd[exact].kin;
	} else for (int i = 0; i < m.nn; i++) m.nd[i].hit = !is_root(i);

	bool filter = state >= 0 || y0 || *pm || alone;
	for (int i = 0; i < m.nn; i++) {
		Node *n = &m.nd[i];
		int y = died ? n->d.end : n->d.year;
		if ((filter && is_root(i)) || (state >= 0 && n->d.state != state) || (y0 && (y < y0 || y > y1)) ||
		    (*pm && !has_pm(&n->d, pm)) || (alone && !(n->up >= 0 && is_root(n->up)))) n->hit = 0;
	}
	/* primero la buscada y abajo su familia; el resto, en el orden del árbol */
	if (exact >= 0) walk(exact, 0);
	if (exact >= 0 && m.nlist) {
		int had = m.nlist;
		for (int i = 0; i < m.nn; i++) if (m.nd[i].hit && !under(i, exact)) { m.list[m.nlist] = i; m.depth[m.nlist++] = 0; }
		family = family && had > 1;
	} else for (int i = 0; i < m.nn; i++) if (m.nd[i].up < 0) walk(i, 0);

	int kin = m.nlist - 1;
	if (!m.nlist) snprintf(m.what, sizeof m.what, "Sin resultados");
	else if (family && !filter && m.nd[exact].hit) {
		char name[41];
		ui_utf8_copy(name, sizeof name, m.nd[exact].d.name, false);
		snprintf(m.what, sizeof m.what, "%s y %d más de su familia", name, kin);
	}
	else snprintf(m.what, sizeof m.what, m.nlist == 1 ? "1 distro" : "%d distros", m.nlist);
}

/* que se vean todos los resultados; si son muchos, el primero */
static void
show_hits(Rect v)
{
	if (!m.nlist) return;
	double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
	for (int i = 0; i < m.nlist; i++) {
		const Node *n = &m.nd[m.list[i]];
		x0 = MIN(x0, n->x); x1 = MAX(x1, n->x); y0 = MIN(y0, n->y); y1 = MAX(y1, n->y);
	}
	double z = MIN(MIN((v.w - 80) / (x1 - x0 + 170), (v.h - 90) / (y1 - y0 + 60)), 1);
	if (z < 0.33) { center_on(v, m.list[0], 0.8); m.ox -= v.w * 0.33; return; }
	m.z = z;
	m.ox = v.x + v.w / 2.0 - ((x0 + x1) / 2 + 50) * z;
	m.oy = v.y + v.h / 2.0 + 10 - (y0 + y1) / 2 * z;
}

static void
find(Ui *ui, const char *q)
{
	if (q != m.q) snprintf(m.q, sizeof m.q, "%s", q);
	search();
	m.pick = m.nlist ? m.list[0] : -1;
	m.placed = false;	/* la vista se acomoda al dibujar, ya con su tamaño */
	ui->dirty = true;
}

/* ------------------------------------------------------------------ */
/* estadísticas                                                        */

static int by_count(const void *a, const void *b) { return ((const Count *)b)->n - ((const Count *)a)->n; }

static int
top(Count *c, int n, Count *out, int max)
{
	qsort(c, (size_t)n, sizeof *c, by_count);
	n = MIN(n, max);
	memcpy(out, c, (size_t)n * sizeof *c);
	return n;
}

static void
count_all(void)
{
	Count *c = calloc((size_t)m.nn + 1, sizeof *c);
	int *born = calloc((size_t)m.last + 1, sizeof *born), nc = 0;
	if (!c || !born) { free(c); free(born); return; }
	for (int i = 0; i < m.nn; i++) {
		const Node *n = &m.nd[i];
		if (is_root(i) || (m.own && i == m.me)) continue;
		m.total++;
		m.state[n->d.state]++;
		m.gnus += gnu(i);
		if (++born[n->d.year] > m.best_n) { m.best_n = born[n->d.year]; m.best_year = n->d.year; }
		if (n->d.state == ACTIVE && (m.oldest < 0 || n->d.year * 12 + n->d.month < m.nd[m.oldest].d.year * 12 + m.nd[m.oldest].d.month)) m.oldest = i;
		if (!is_root(n->up)) continue;
		/* cabeza de familia. SLS solo tuvo a Slackware y Jurix a SUSE: cuentan ellas */
		int head = i;
		for (int only = 0; only >= 0;) {
			int kids = 0;
			only = -1;
			for (int j = 0; j < m.nn; j++) if (m.nd[j].up == head) { kids++; only = j; }
			if (kids != 1 || !m.nd[only].kin) break;
			head = only;
		}
		c[nc++] = (Count){ m.nd[head].d.name, n->kin + 1 };
	}
	m.nfam = top(c, nc, m.fam, 6);
	nc = 0;
	for (int i = 0; i < m.nn; i++) {	/* gestores: el primero que nombra cada una */
		const char *p = m.nd[i].d.pm;
		size_t l = strcspn(p, ",");
		if (!l || is_root(i) || (m.own && i == m.me) || one_of("ninguno", p) || !strncmp(p, "a mano", 6) || !strncmp(p, "im", 2)) continue;
		int k = 0;
		while (k < nc && (strcspn(c[k].name, ",") != l || strncmp(c[k].name, p, l))) k++;
		if (k == nc) c[nc++] = (Count){ p, 0 };
		c[k].n++;
	}
	m.npm = top(c, nc, m.pm, 6);
	free(c);
	free(born);
}

/* barra de 4 colores: verde activas, amarillo en pausa, rojo muertas, gris desconocido */
static void
state_bar(Ui *ui, Rect r)
{
	int x = r.x, sum = 0;
	for (int i = 0; i < 4 && m.total; i++) {
		sum += m.state[i];
		int to = r.x + r.w * sum / m.total;
		if (to - x > 2) ui_rect(ui, R(x, r.y, to - x - (i < 3 ? 2 : 0), r.h), 3, state_color[i]);
		x = to;
	}
}

static bool
stat_row(Ui *ui, Rect r, const char *l, size_t ln, int n, int of, uint32_t dot, bool link)
{
	const Theme *t = &ui->th;
	char b[96];
	bool h = link && ui_hover(ui, r);
	if (h) ui_rect(ui, R(r.x - 6, r.y, r.w + 12, r.h), 5, alpha(t->accent, 0x30));
	int x = r.x;
	if (dot) { ui_rect(ui, R(x, r.y + r.h / 2 - 4, 8, 8), 4, dot); x += 16; }
	else {	/* barrita de fondo, contra la más grande */
		int w = of ? (r.w - 150) * n / of : 0;
		ui_rect(ui, R(r.x + 110, r.y + r.h / 2 - 3, MAX(w, 3), 6), 3, alpha(t->accent, h ? 0xe0 : 0x90));
	}
	snprintf(b, sizeof b, "%.*s", (int)MIN(ln, sizeof b - 1), l);
	ui_utf8_copy(b, sizeof b, b, false);	/* el corte es por bytes */
	ui_text(ui, ui->font_small, x, r.y + (r.h - ui->font_small->height) / 2, b, t->fg, dot ? r.w - 100 : 104);
	if (dot) snprintf(b, sizeof b, "%d  ·  %d %%", n, of ? (n * 100 + of / 2) / of : 0);
	else snprintf(b, sizeof b, "%d", n);
	ui_text_in(ui, ui->font_small, r, b, t->dim, 1);
	return h && ui->clicked;
}

static void
stats_panel(Ui *ui, Rect r)
{
	const Theme *t = &ui->th;
	const char *go = NULL;
	char b[160];
	if (!m.total) count_all();
	ui_rect(ui, r, 0, mix(t->bg, t->accent, 0.05));
	ui_rect(ui, R(r.x, r.y, 1, r.h), 0, alpha(t->accent, 0x40));
	int x = r.x + 16, w = r.w - 32, y = r.y + 12, rh = MIN(23, (r.h - 230) / 16);
	rh = MAX(rh, 17);
	snprintf(b, sizeof b, "%d", m.total);
	int bw = ui_text(ui, font(34, 'b'), x, y, b, t->fg, 0);
	ui_text(ui, ui->font_small, x + bw + 10, y + 5, "distros registradas", t->fg, 0);
	snprintf(b, sizeof b, "%d GNU/Linux  ·  %d sin GNU", m.gnus, m.total - m.gnus);
	ui_text(ui, ui->font_small, x + bw + 10, y + 23, b, t->dim, w - bw - 10);
	y += 54;
	state_bar(ui, R(x, y, w, 12));
	y += 20;
	static const char *const q[4] = { "activas", "pausadas", "muertas", "desconocidas" };
	for (int i = 0; i < 4; i++, y += rh)
		if (stat_row(ui, R(x, y, w, rh), state_many[i], 40, m.state[i], m.total, state_color[i], true)) go = q[i];
	y += 8;
	ui_text(ui, ui->font_small, x, y, "FAMILIAS PRINCIPALES", t->accent, 0);
	y += 21;
	for (int i = 0; i < m.nfam; i++, y += rh)
		if (stat_row(ui, R(x, y, w, rh), m.fam[i].name, 60, m.fam[i].n, m.fam[0].n, 0, true)) go = m.fam[i].name;
	y += 8;
	ui_text(ui, ui->font_small, x, y, "GESTORES MÁS USADOS", t->accent, 0);
	y += 21;
	static char pm[64];
	for (int i = 0; i < m.npm; i++, y += rh) {
		size_t l = strcspn(m.pm[i].name, ",");
		if (y + rh > r.y + r.h) break;
		if (stat_row(ui, R(x, y, w, rh), m.pm[i].name, l, m.pm[i].n, m.pm[0].n, 0, true)) { snprintf(pm, sizeof pm, "%.*s", (int)MIN(l, 60), m.pm[i].name); ui_utf8_copy(pm, sizeof pm, pm, false); go = pm; }
	}
	if (y + 46 <= r.y + r.h && m.oldest >= 0) {
		y += 8;
		snprintf(b, sizeof b, "Año con más distros nuevas: %d (%d)", m.best_year, m.best_n);
		ui_text(ui, ui->font_small, x, y, b, t->dim, w);
		snprintf(b, sizeof b, "La más antigua que sigue viva: %s", m.nd[m.oldest].d.name);
		ui_text(ui, ui->font_small, x, y + 18, b, t->dim, w);
	}
	if (go) { ui->clicked = false; find(ui, go); }
}

/* ------------------------------------------------------------------ */
/* ficha                                                               */

/* texto en varios renglones; con draw = false solo los cuenta */
static int
paragraph(Ui *ui, struct fcft_font *f, int x, int y, int w, int max, const char *s, uint32_t c)
{
	char line[256] = "";
	int n = 0;
	while (*s && n < max) {
		size_t l = strcspn(s, " "), have = strlen(line);
		char next[256];
		snprintf(next, sizeof next, "%s%s%.*s", line, have ? " " : "", (int)MIN(l, 120), s);
		ui_utf8_copy(next, sizeof next, next, false);	/* una palabra larguísima: sin medio carácter */
		if (have && ui_text_width(f, next) > w) {
			if (n == max - 1) { ui_text(ui, f, x, y + n * (f->height + 2), s - have - 1, c, w); return max; }
			ui_text(ui, f, x, y + n++ * (f->height + 2), line, c, 0);
			*line = 0;
			continue;
		}
		memcpy(line, next, sizeof line);
		s += l;
		s += strspn(s, " ");
	}
	if (*line && n < max) ui_text(ui, f, x, y + n++ * (f->height + 2), line, c, w);
	return n;
}

typedef struct { int i, k; } CardJob;	/* k = escala: 1 en la ventana, 2 en el archivo */
#define CARD_W 680
#define CARD_H 384

static void
draw_card(Ui *ui, Rect r, int i, int k)
{
	const Theme *t = &ui->th;
	Node *n = &m.nd[i];
	const Distro *d = &n->d;
	uint32_t bg = t->bg | 0xff, side = mix(bg, t->accent, 0.16);
	struct fcft_font *fb = font(28 * k, 'b'), *f = font(15 * k, 'n'), *fs = font(13 * k, 'n');
	char b[200];
	if (!fb || !f || !fs) return;
	ui_rect(ui, r, k > 1 ? 0 : 12, mix(bg, t->accent, 0.05));
	Rect l = R(r.x, r.y, 200 * k, r.h);
	ui_rect(ui, l, k > 1 ? 0 : 12, side);
	if (k == 1) ui_rect(ui, R(l.x + l.w - 12, l.y, 12, l.h), 0, side);
	ui_rect(ui, R(l.x + l.w, l.y, 2 * k, l.h), 0, t->accent);

	int cx = l.x + l.w / 2;
	ui_rect(ui, R(cx - 68 * k, r.y + 66 * k, 136 * k, 136 * k), 68 * k, mix(bg, t->accent, 0.06));
	ui_border(ui, R(cx - 68 * k, r.y + 66 * k, 136 * k, 136 * k), 68 * k, alpha(t->accent, 0x90));
	/* aparte del que usa el mapa, que se guarda a otro tamaño */
	Node big = *n;
	big.img = NULL;
	big.ipx = 0;
	logo(ui, &big, cx, r.y + 134 * k, 84 * k, t->accent);
	if (big.img) pixman_image_unref(big.img);
	int sw = ui_text_width(f, state_name[d->state]) + 40 * k;
	Rect pill = R(cx - sw / 2, r.y + 226 * k, sw, 30 * k);
	ui_rect(ui, pill, 15 * k, mix(bg, state_color[d->state], 0.22));
	ui_rect(ui, R(pill.x + 12 * k, pill.y + 11 * k, 8 * k, 8 * k), 4 * k, state_color[d->state]);
	ui_text_in(ui, f, R(pill.x + 26 * k, pill.y, pill.w - 26 * k, pill.h), state_name[d->state], t->fg, -1);
	ui_text_in(ui, fs, R(l.x, r.y + r.h - 40 * k, l.w, 20 * k), "Vanta", alpha(t->fg, 0x70), 0);

	int x = l.x + l.w + 26 * k, w = r.x + r.w - 24 * k - x, y = r.y + 22 * k;
	bool lone = n->up < 0 || is_root(n->up), root = is_root(i);
	ui_text(ui, fb, x, y, d->name, t->fg, w);
	y += fb->height + 1 * k;
	const char *tools = userland(i);
	ui_text(ui, fs, x, y, root ? "La raíz del mapa" : gnu(i) ? "GNU/Linux" : "Linux sin GNU", t->accent, w);
	y += fs->height + 9 * k;
	paragraph(ui, f, x, y, w, 4, *d->desc ? d->desc : "Sin descripción todavía.", mix(bg, t->fg, 0.88));

	/* datos, en dos columnas */
	struct { const char *k; char v[200]; } g[7];
	time_t now = time(NULL);
	int year = localtime(&now)->tm_year + 1900, age = d->state == DEAD && d->end ? d->end - d->year : year - d->year;
	bool unborn = m.own && i == m.me;
	g[0].k = "Año de salida";
	snprintf(g[0].v, sizeof g->v, unborn ? "Sin datos" : "%s%d", d->approx ? "~" : "", d->year);
	g[1].k = d->state == DEAD ? "Descontinuada" : "Edad";
	if (d->state != DEAD) snprintf(g[1].v, sizeof g->v, unborn ? "Sin datos" : age < 1 ? "Menos de un año" : age == 1 ? "1 año" : "%d años", age);
	else if (!d->end) snprintf(g[1].v, sizeof g->v, "Sin fecha exacta");
	else snprintf(g[1].v, sizeof g->v, age < 1 ? "%s%d" : age == 1 ? "%s%d (duró 1 año)" : "%s%d (duró %d años)", d->end_approx ? "~" : "", d->end, age);
	g[2].k = "Origen";
	snprintf(g[2].v, sizeof g->v, "%s%s", root ? "Es la raíz" : lone ? "Independiente" : "Basada en ", root || lone ? "" : m.nd[n->up].d.name);
	g[3].k = "Gestor de paquetes";
	snprintf(g[3].v, sizeof g->v, "%s", *d->pm ? d->pm : root ? "Cada distro el suyo" : "Sin datos");
	if (*g[3].v >= 'a' && *g[3].v <= 'z' && (!strcmp(d->pm, "ninguno") || !strcmp(d->pm, "a mano"))) *g[3].v -= 32;
	int kids = 0;
	size_t o = 0;
	for (int j = 0; j < m.nn; j++) kids += m.nd[j].up == i;
	g[4].k = "Derivadas";
	if (!n->kin) snprintf(g[4].v, sizeof g->v, "Ninguna");
	else if (kids <= 2) {
		*g[4].v = 0;
		for (int j = 0; j < m.nn && o < sizeof g->v; j++) if (m.nd[j].up == i) o += (size_t)snprintf(g[4].v + o, sizeof g->v - o, "%s%s", o ? ", " : "", m.nd[j].d.name);
	} else snprintf(g[4].v, sizeof g->v, "%d directas, %d en total", kids, n->kin - (n->up < 0));	/* GNU/Linux no cuenta */
	g[5].k = "Utilidades";
	snprintf(b, sizeof b, "%s", root ? "Las que ponga cada distro" : *tools ? tools : gnu(i) ? "GNU" : "Propias");
	snprintf(g[5].v, sizeof g->v, "%s", b);
	if (*g[5].v >= 'a' && *g[5].v <= 'z') *g[5].v -= 32;
	g[6].k = "Linaje";
	lineage(i, g[6].v, sizeof g->v);
	int gy = r.y + r.h - 192 * k, cw = w / 2;
	ui_rect(ui, R(x, gy - 10 * k, w, 1 * k), 0, alpha(t->accent, 0x50));
	for (int j = 0; j < 7; j++) {
		int gx = x + j % 2 * cw, yy = gy + j / 2 * 45 * k;
		ui_text(ui, fs, gx, yy, g[j].k, t->dim, cw - 10 * k);
		ui_text(ui, ui_text_width(f, g[j].v) > (j == 6 ? w : cw - 10 * k) ? fs : f, gx, yy + fs->height + 1 * k, g[j].v, t->fg, j == 6 ? w : cw - 10 * k);
	}
	if (k == 1) ui_border(ui, r, 12, alpha(t->accent, 0xa0));
}

static void
card_file(Ui *ui, void *data)
{
	CardJob *j = data;
	draw_card(ui, R(0, 0, ui->w, ui->h), j->i, j->k);
}

/* la carpeta de descargas: la de xdg-user-dirs o la primera que exista */
static void
downloads(char *out, size_t cap)
{
	const char *h = getenv("HOME"), *x = getenv("XDG_CONFIG_HOME");
	char p[1024];
	struct stat st;
	if (!h || !*h) h = "/tmp";
	snprintf(p, sizeof p, "%s%s/user-dirs.dirs", x && *x ? x : h, x && *x ? "" : "/.config");
	FILE *f = fopen(p, "re");
	*out = 0;
	while (f && fgets(p, sizeof p, f)) {
		if (strncmp(p, "XDG_DOWNLOAD_DIR=\"", 18)) continue;
		char *v = p + 18;
		v[strcspn(v, "\"\n")] = 0;
		size_t l = strlen(v);
		if (l && v[l - 1] == '/') v[l - 1] = 0;
		if (!strncmp(v, "$HOME/", 6)) snprintf(out, cap, "%s/%s", h, v + 6);	/* "$HOME" a secas = desactivada */
		else if (*v == '/' && v[1]) snprintf(out, cap, "%s", v);
	}
	if (f) fclose(f);
	if (*out && strcmp(out, h) && !stat(out, &st) && S_ISDIR(st.st_mode)) return;
	static const char *const names[] = { "Downloads", "Descargas", "downloads", "descargas", "Download", "Baixades", "Téléchargements" };
	for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
		snprintf(out, cap, "%s/%s", h, names[i]);
		if (!stat(out, &st) && S_ISDIR(st.st_mode)) return;
	}
	snprintf(out, cap, "%s/Downloads", h);
	mkdir(out, 0755);
}

/* "Obtener ficha": Descargas/Vanta/ID.png, con los colores del tema */
static void
save_card(Ui *ui, int i)
{
	char dir[700], path[900];
	const char *h = getenv("HOME");
	downloads(dir, sizeof dir - 8);
	strcat(dir, "/Vanta");
	mkdir(dir, 0755);
	snprintf(path, sizeof path, "%s/%s.png", dir, m.nd[i].d.id);
	for (char *c = path + strlen(dir) + 1; *c; c++) if (*c == '/') *c = '-';
	CardJob j = { i, 2 };
	pixman_image_t *img = pixman_image_create_bits(PIXMAN_a8r8g8b8, CARD_W * j.k, CARD_H * j.k, NULL, CARD_W * j.k * 4);
	bool ok = img && ui_draw_to(ui, img, card_file, &j) &&
		png_write(path, pixman_image_get_data(img), CARD_W * j.k, CARD_H * j.k);
	if (img) pixman_image_unref(img);
	size_t l = h ? strlen(h) : 0;
	bool home = l && !strncmp(path, h, l) && path[l] == '/';
	if (ok) snprintf(m.saved, sizeof m.saved, "Guardada en %s%.500s", home ? "~" : "", path + (home ? l : 0));
	else snprintf(m.saved, sizeof m.saved, "No se pudo guardar en %.500s", dir);
}

static void
open_card(Ui *ui, int i)
{
	m.card = i;
	m.pick = i;
	*m.saved = 0;
	m.typing = false;
	ui->clicked = false;
	ui->key = 0;
	ui->dirty = true;
}

static void
card_view(Ui *ui, Rect all)
{
	const Theme *t = &ui->th;
	Rect r = R(all.x + (all.w - CARD_W) / 2, all.y + (all.h - CARD_H - 58) / 2, CARD_W, CARD_H);
	ui_rect(ui, all, 0, alpha(t->bg, 0xb8));
	draw_card(ui, r, m.card, 1);
	int y = r.y + r.h + 12;
	ui_rect(ui, R(r.x, y, r.w, 46), 12, mix(t->bg, t->accent, 0.10));
	Rect get = R(r.x + r.w - 150, y + 7, 142, 32), fam = R(get.x - 128, get.y, 120, 32), out = R(fam.x - 88, get.y, 80, 32);
	bool kin = m.nd[m.card].kin > 0;
	if (!kin) out.x = fam.x + fam.w - out.w;
	ui_text_in(ui, ui->font_small, R(r.x + 16, y, out.x - r.x - 24, 46), *m.saved ? m.saved : "Se guarda en Descargas/Vanta", *m.saved ? t->fg : t->dim, -1);
	if (ui_button(ui, get, "Obtener ficha", true)) { save_card(ui, m.card); ui->dirty = true; return; }
	if (kin && ui_button(ui, fam, "Ver familia", false)) {
		char id[64];
		snprintf(id, sizeof id, "%.60s", m.nd[m.card].d.id);
		m.card = -1;
		ui->clicked = false;
		find(ui, id);
		return;
	}
	bool away = ui->clicked && !ui_hover(ui, r) && !ui_hover(ui, R(r.x, y, r.w, 46));
	if (ui_button(ui, out, "Cerrar", false) || away || ui->key == XKB_KEY_Escape) { m.card = -1; ui->clicked = false; ui->dirty = true; }
	else if (ui->key == XKB_KEY_Return || ui->key == XKB_KEY_KP_Enter) { save_card(ui, m.card); ui->dirty = true; }
}

/* ------------------------------------------------------------------ */
/* ventana                                                             */

static void
results(Ui *ui, Rect r)
{
	const Theme *t = &ui->th;
	const int rh = 28;
	ui_rect(ui, r, 0, mix(t->bg, t->accent, 0.05));
	ui_rect(ui, R(r.x + r.w - 1, r.y, 1, r.h), 0, alpha(t->accent, 0x40));
	ui_text_in(ui, ui->font_small, R(r.x + 14, r.y, r.w - 24, 30), m.what, m.nlist ? t->accent : t->dim, -1);
	if (!m.nlist) {
		static const char *const tip[] = { "Prueba con:", "gentoo", "debian", "2002", "pacman", "muertas", "arch activas" };
		for (int i = 0; i < 7; i++) {
			Rect b = R(r.x + 14, r.y + 34 + i * 24, r.w - 28, 22);
			bool h = i && ui_hover(ui, b);
			ui_text_in(ui, ui->font_small, b, tip[i], h ? t->fg : i ? t->accent : t->dim, -1);
			if (h && ui->clicked) { ui->clicked = false; find(ui, tip[i]); return; }
		}
		return;
	}
	Rect in = R(r.x, r.y + 30, r.w - 1, r.h - 30);
	int max = MAX(0, m.nlist * rh - in.h + 6);
	if (ui_hover(ui, in)) m.scroll += (int)ui->scroll_px;
	m.scroll = MAX(0, MIN(m.scroll, max));
	ui_clip(ui, &in);
	for (int k = m.scroll / rh; k < m.nlist && k * rh - m.scroll < in.h; k++) {
		int i = m.list[k], y = in.y + k * rh - m.scroll, x = r.x + 10 + MIN(m.depth[k], 5) * 12;
		Node *n = &m.nd[i];
		Rect b = R(r.x + 4, y, r.w - 14, rh);
		bool h = ui_hover(ui, b) && ui_hover(ui, in), best = n->hit == 2;
		if (best) ui_rect(ui, b, 6, alpha(t->accent, 0x58));
		else if (h || i == m.pick) ui_rect(ui, b, 6, alpha(t->accent, h ? 0x30 : 0x20));
		if (i == m.pick) ui_border(ui, b, 6, alpha(t->accent, 0xb0));
		logo(ui, n, x + 9, y + rh / 2, 16, best || h ? t->fg : mix(t->bg, t->fg, 0.75));
		char yr[16];
		snprintf(yr, sizeof yr, "%s%d", n->d.approx ? "~" : "", n->d.year);
		ui_text(ui, best ? font(14, 'b') : ui->font_small, x + 24, y + (rh - ui->font_small->height) / 2, n->d.name, best || h ? t->fg : mix(t->bg, t->fg, 0.8), b.x + b.w - 62 - x - 24);
		ui_text_in(ui, ui->font_small, R(b.x, y, b.w - 20, rh), yr, t->dim, 1);
		ui_rect(ui, R(b.x + b.w - 14, y + rh / 2 - 4, 8, 8), 4, state_color[n->d.state]);
		if (h && ui->clicked) {
			double now = now_ms();
			bool twice = m.clicked_on == i && now - m.clicked_at < DOUBLE;
			m.clicked_on = i;
			m.clicked_at = now;
			m.sel = k;
			m.pick = i;
			m.placed = false;
			ui->dirty = true;
			if (twice) { ui_clip(ui, NULL); open_card(ui, i); return; }
			ui->clicked = false;
		}
	}
	if (max) ui_rect(ui, R(r.x + r.w - 6, in.y + in.h * m.scroll / (max + in.h), 3, MAX(20, in.h * in.h / (max + in.h))), 1, alpha(t->accent, 0x90));
	ui_clip(ui, NULL);
}

static void
pick_result(int d, int rows)
{
	if (!m.nlist) return;
	m.sel = MAX(0, MIN(m.nlist - 1, m.sel + d));
	m.pick = m.list[m.sel];
	m.placed = false;
	if (m.sel * 28 < m.scroll) m.scroll = m.sel * 28;
	if ((m.sel + 1) * 28 > m.scroll + rows) m.scroll = (m.sel + 1) * 28 - rows;
}

static void
clear_search(Ui *ui)
{
	*m.q = 0;
	m.typing = false;
	search();
	ui->dirty = true;
}

/* escribir en cualquier lado del mapa ya busca */
static void
typing(Ui *ui)
{
	bool plain = !(ui->mods & (UI_MOD_CTRL | UI_MOD_ALT | UI_MOD_SUPER));
	size_t l = strlen(m.q);
	if (ui->key == XKB_KEY_f && ui->mods & UI_MOD_CTRL) { m.typing = true; ui->key = 0; return; }
	if (!m.typing && (!ui->text[0] || strchr(" +-=0", ui->text[0]))) return;
	if (ui->key == XKB_KEY_BackSpace && l) {
		while (l && (m.q[l - 1] & 0xc0) == 0x80) l--;
		if (l) l--;
		if (ui->mods & UI_MOD_CTRL) l = 0;
		m.q[l] = 0;
	} else if (plain && (unsigned char)ui->text[0] >= 32 && ui->text[0] != 127 && l + strlen(ui->text) < sizeof m.q) {
		strcat(m.q, ui->text);
		m.typing = true;
	} else return;
	ui->key = 0;
	ui->text[0] = 0;
	find(ui, m.q);
}

bool
map_frame(Ui *ui, Rect r, bool app)
{
	const Theme *t = &ui->th;
	if (!m.nn || m.me < 0) return false;
	if (!m.drawn) {
		for (int i = 0; i < m.nn; i++) find_logo(ui, &m.nd[i]);
		m.drawn = true;
	}
	/* con la ficha abierta, lo de atrás se ve pero no responde */
	Ui was = *ui;
	bool had = m.card >= 0;
	if (had) {
		ui->mx = ui->my = -1;
		ui->clicked = ui->mdown = ui->pressed = false;
		ui->key = 0;
		ui->text[0] = 0;
		ui->scroll = 0;
		ui->scroll_px = 0;
	}
	typing(ui);
	if (ui->key == XKB_KEY_Escape) {
		if (*m.q || m.typing) clear_search(ui);
		else if (m.stats) m.stats = false;
		else return false;
		ui->key = 0;
	}

	ui_rect(ui, r, 0, alpha(t->accent, 0x08));
	ui_rect(ui, R(r.x, r.y, r.w, HEAD), 0, alpha(t->accent, 0x1a));
	ui_rect(ui, R(r.x, r.y, 1, r.h), 0, alpha(t->accent, 0x30));
	ui_rect(ui, R(r.x + r.w - 1, r.y, 1, r.h), 0, alpha(t->accent, 0x30));
	ui_rect(ui, R(r.x, r.y + HEAD, r.w, 2), 0, alpha(t->accent, 0xa0));
	ui_rect(ui, R(r.x, r.y + r.h - 1, r.w, 1), 0, alpha(t->accent, 0xa0));

	/* franja: título, buscador y botones */
	enum { OUT, LESS, MORE, MINE, ALL, STATS, NBT };
	static const struct { const char *s; int w; } bt[NBT] = { { "‹ Volver", 80 }, { "−", 28 }, { "+", 28 }, { "Mi distro", 78 }, { "Todo", 50 }, { "Estadísticas", 98 } };
	int act = -1, x = r.x + r.w - (app ? HEAD + 4 : 4);
	for (int i = STATS; i >= OUT; i--) {
		Rect b;
		if (i) { x -= bt[i].w; b = R(x, r.y, bt[i].w, HEAD); x -= 2; }
		else if (app) continue;
		else b = R(r.x, r.y, bt[i].w, HEAD);
		bool h = ui_hover(ui, b), on = i == STATS && m.stats;
		if (h || on) ui_rect(ui, b, 0, alpha(t->accent, h ? 0x50 : 0x38));
		ui_text_in(ui, ui->font_small, b, bt[i].s, h || on ? t->fg : mix(t->accent, t->fg, 0.4), 0);
		if (h && ui->clicked) act = i;
	}
	if (app) {	/* la X, en la orilla derecha */
		Rect b = R(r.x + r.w - HEAD, r.y, HEAD, HEAD);
		bool h = ui_hover(ui, b);
		if (h) ui_rect(ui, b, 0, alpha(t->accent, 0x50));
		ui_text_in(ui, ui->font_icon, b, "\U000f0156", h ? t->fg : t->dim, 0);
		if (h && ui->clicked) return false;
	}
	int tx = r.x + (app ? 14 : 92);
	const char *title = app ? "MAPA DE DISTROS" : "DISTROS";
	int tw = ui_text_width(ui->font_small, title);
	ui_text_in(ui, ui->font_small, R(tx, r.y, tw + 10, HEAD), title, t->accent, -1);
	Rect s = R(tx + tw + 18, r.y + 3, MIN(330, x - tx - tw - 30), HEAD - 6), sx = R(s.x + s.w - 22, s.y, 22, s.h);
	if (app) ui_move_handle(ui, R(r.x - 12, r.y - 12, s.x - r.x + 8, HEAD + 12));
	bool over = ui_hover(ui, s);
	ui_rect(ui, s, 6, mix(t->bg, t->accent, m.typing ? 0.14 : over ? 0.10 : 0.04));
	ui_border(ui, s, 6, alpha(t->accent, m.typing ? 0xc0 : 0x50));
	ui_text_in(ui, font(15, 'i'), R(s.x + 4, s.y, 22, s.h), "\U000f0349", t->dim, 0);
	if (*m.q) {
		const char *q = m.q;
		while (ui_text_width(ui->font_small, q) > s.w - 60 && *q) { q++; while ((*q & 0xc0) == 0x80) q++; }
		int w = ui_text(ui, ui->font_small, s.x + 28, s.y + (s.h - ui->font_small->height) / 2, q, t->fg, 0);
		if (m.typing) ui_rect(ui, R(s.x + 29 + w, s.y + 4, 1, s.h - 8), 0, t->accent);
		ui_text_in(ui, font(14, 'i'), sx, "\U000f0156", ui_hover(ui, sx) ? t->fg : t->dim, 0);
	} else {
		ui_text_in(ui, ui->font_small, R(s.x + 28, s.y, s.w - 32, s.h), "Nombre, familia, año, estado o gestor", t->dim, -1);
		if (m.typing) ui_rect(ui, R(s.x + 27, s.y + 4, 1, s.h - 8), 0, t->accent);
	}
	if (ui->clicked && over) {
		if (*m.q && ui_hover(ui, sx)) clear_search(ui);
		m.typing = true;
		ui->clicked = false;
		ui->dirty = true;
	}

	if (act == OUT) return false;
	if (act == STATS) { m.stats = !m.stats; ui->clicked = false; ui->dirty = true; }
	Rect v = R(r.x + 1, r.y + HEAD + 2, r.w - 2, r.h - HEAD - 2 - FOOT);
	bool finding = *m.q;
	Rect list = R(v.x, v.y, LIST_W, v.h), st = R(v.x + v.w - STATS_W, v.y, STATS_W, v.h);
	if (finding) { v.x += LIST_W; v.w -= LIST_W; }
	if (m.stats) v.w -= STATS_W;

	switch (ui->key) {
	case XKB_KEY_Left: m.ox += 60; break;
	case XKB_KEY_Right: m.ox -= 60; break;
	case XKB_KEY_Up: if (finding) pick_result(-1, list.h - 36); else m.oy += 60; break;
	case XKB_KEY_Down: if (finding) pick_result(1, list.h - 36); else m.oy -= 60; break;
	case XKB_KEY_plus: case XKB_KEY_equal: case XKB_KEY_KP_Add: act = MORE; break;
	case XKB_KEY_minus: case XKB_KEY_KP_Subtract: act = LESS; break;
	case XKB_KEY_Home: case XKB_KEY_0: act = MINE; break;
	case XKB_KEY_BackSpace: if (!m.typing && !finding && !app) return false; break;
	case XKB_KEY_Return: case XKB_KEY_KP_Enter: open_card(ui, m.pick >= 0 ? m.pick : m.me); break;
	}
	if (finding) results(ui, list);
	if (m.stats) stats_panel(ui, st);
	if (ui->clicked && !ui_hover(ui, list) && !ui_hover(ui, s)) m.typing = false;

	if (!m.placed) {
		if (!*m.q) show_mine(v);
		else if (m.sel || (m.pick >= 0 && m.nlist && m.pick != m.list[0])) center_on(v, m.pick, MAX(m.z, 0.6));
		else show_hits(v);
		m.placed = true;
	}
	double cx = v.x + v.w / 2.0, cy = v.y + v.h / 2.0;
	if (act == LESS) zoom_at(1 / 1.25, cx, cy);
	if (act == MORE) zoom_at(1.25, cx, cy);
	if (act == MINE) { show_mine(v); m.pick = -1; }
	if (act == ALL) {
		m.z = MAX(Z_MIN, MIN((v.w - 60) / (m.wmax + 160), (v.h - 44) / m.hmax));
		m.ox = v.x + (v.w - m.wmax * m.z) / 2 - 10;
		m.oy = v.y + 36;
	}

	/* ratón: arrastrar mueve, la rueda acerca hacia el puntero */
	bool in = ui_hover(ui, v), out = ui->mx == -1 && ui->my == -1;
	if (ui->mdown && !m.down && in && ui->pressed) { m.down = true; m.moved = false; m.px = ui->mx; m.py = ui->my; }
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
	if (ui->clicked && in && !m.moved) {
		double now = now_ms();
		if (m.hover >= 0 && m.clicked_on == m.hover && now - m.clicked_at < DOUBLE) open_card(ui, m.hover);
		else m.pick = m.hover == m.pick ? -1 : m.hover;
		m.clicked_on = m.hover;
		m.clicked_at = now;
	}
	if (!ui->mdown) m.down = m.moved = false;

	draw_tree(ui, v);
	ui_clip(ui, NULL);

	/* pie: de quién hablamos y de dónde viene */
	Rect f = R(r.x + 14, r.y + r.h - FOOT, r.w - 28, FOOT);
	ui_rect(ui, R(r.x, f.y, r.w, 1), 0, alpha(t->accent, 0x40));
	int who = m.hover >= 0 ? m.hover : m.pick >= 0 ? m.pick : m.me;
	const Distro *d = &m.nd[who].d;
	char b[480], l[300], yr[16];
	const char *tools = userland(who);
	bool g = gnu(who);
	lineage(who, l, sizeof l);
	snprintf(yr, sizeof yr, "%s%d", d->approx ? "~" : "", d->year);
	if (who == m.me && m.own) snprintf(b, sizeof b, "Tu distro  ·  %s", l);
	else if (is_root(who)) snprintf(b, sizeof b, "%s  ·  %s", l, d->base);
	else snprintf(b, sizeof b, "%s%s  ·  %s  ·  %s%s%s", who == m.me ? "Tu distro  ·  " : "", l, yr,
		      g ? "GNU/Linux" : "Linux con ", g && *tools ? ", " : "", tools);
	const char *help = finding ? "Enter o doble clic: ficha  ·  Esc: quitar búsqueda" : "doble clic: ficha  ·  escribe para buscar  ·  Esc: salir";
	int hw = ui_text_width(ui->font_small, help);
	ui_rect(ui, R(f.x, f.y + FOOT / 2 - 4, 8, 8), 4, state_color[d->state]);
	ui_text_in(ui, ui->font, R(f.x + 16, f.y, f.w - hw - 36, f.h), b, who == m.me ? t->accent : t->fg, -1);
	ui_text_in(ui, ui->font_small, f, help, t->dim, 1);

	if (m.card >= 0) {
		if (had) { ui->mx = was.mx; ui->my = was.my; ui->clicked = was.clicked; ui->mdown = was.mdown; ui->key = was.key; }
		card_view(ui, R(r.x, r.y, r.w, r.h));
	}
	return true;
}

void
map_load(void)
{
	build_tree();
}

void
map_my_logo(Ui *ui, int cx, int cy, int px, uint32_t c)
{
	if (m.me < 0) return;
	static bool found;
	if (!found && !m.drawn) find_logo(ui, &m.nd[m.me]);
	found = true;
	logo(ui, &m.nd[m.me], cx, cy, px, c);
}

void
map_my_family(char *out, size_t cap)
{
	*out = 0;
	if (m.me < 0) return;
	if (!is_root(m.nd[m.me].up)) lineage(m.me, out, cap);
	else snprintf(out, cap, "No sale de ninguna otra");
}
