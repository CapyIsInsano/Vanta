/* vanta-overview: vista de escritorios (Mod+Tab). La abre dwl (vanta_overview en
 * /etc/vanta/look.h, lo genera vanta-dwl): por stdin llegan los monitores y las
 * ventanas, y por stdout sale a cuál ir ("go MONITOR TAG VENTANA").
 *   M  nombre  x  y  w  h  tags_visibles  enfocado
 *   C  ventana  monitor  tags  flotante  completa  enfocada  x  y  w  h  app_id  título
 * Cada escritorio es una tarjeta con sus ventanas en el lugar que ocupan. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/param.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "apps.h"
#include "ui.h"

#define MAXMON 8
#define MAXWIN 256
#define MAXAPP 64
#define TAGS 9
#define GAP 22
#define LABEL 34		/* franja con el número y los nombres, arriba de cada tarjeta */
#define TITLE 34		/* nombre del monitor, si hay más de uno */

typedef struct { char id[128], name[128]; pixman_image_t *img; int px; char icon[256]; } AppInfo;
typedef struct { char name[64]; Rect r; unsigned tags; bool focused; } Mon;
typedef struct { char ptr[24]; int mon; unsigned tags; bool floating, full, focused; Rect r; AppInfo *app; char title[208]; } Win;
typedef struct { int mon, tag, n; Rect r; } Card;	/* tag desde 0; n = ventanas */

static Mon mon[MAXMON];
static Win win[MAXWIN];
static AppInfo app[MAXAPP];
static Card card[MAXMON * TAGS];
static int nmon, nwin, napp, ncard;
static int sel, lastx = -9, lasty = -9;
static bool laid;
static char answer[160];

/* ------------------------------------------------------------------ */

static AppInfo *
app_of(const char *id)
{
	for (int i = 0; i < napp; i++) if (!strcmp(app[i].id, id)) return &app[i];
	if (napp == MAXAPP) return &app[MAXAPP - 1];
	AppInfo *a = &app[napp++];
	snprintf(a->id, sizeof a->id, "%s", id);
	if (!app_lookup(id, a->name, a->icon)) {
		/* sin .desktop: org.foo.Cosa -> Cosa */
		char s[128], *dot;
		snprintf(s, sizeof s, "%s", *id ? id : "Ventana");
		if ((dot = strrchr(s, '.')) && (!strcasecmp(dot, ".client") || !strcasecmp(dot, ".desktop"))) *dot = 0;
		dot = strrchr(s, '.');
		snprintf(a->name, sizeof a->name, "%s", dot && dot[1] ? dot + 1 : s);
		if (*a->name >= 'a' && *a->name <= 'z') *a->name -= 32;
		snprintf(a->icon, sizeof a->icon, "%s", id);
	}
	return a;
}

/* corta en tabuladores; los campos vacíos cuentan */
static int
split(char *s, char **f, int max)
{
	int n = 0;
	s[strcspn(s, "\n")] = 0;
	while (n < max) {
		f[n++] = s;
		if (!(s = strchr(s, '\t'))) break;
		*s++ = 0;
	}
	return n;
}

static void
read_state(void)
{
	char line[1024], *f[14];
	while (fgets(line, sizeof line, stdin)) {
		int n = split(line, f, 13);
		if (*f[0] == 'M' && n >= 8 && nmon < MAXMON) {
			Mon *m = &mon[nmon++];
			snprintf(m->name, sizeof m->name, "%s", f[1]);
			m->r = R(atoi(f[2]), atoi(f[3]), MAX(1, atoi(f[4])), MAX(1, atoi(f[5])));
			m->tags = (unsigned)strtoul(f[6], NULL, 10);
			m->focused = atoi(f[7]);
		} else if (*f[0] == 'C' && n >= 13 && nwin < MAXWIN) {
			Win *w = &win[nwin];
			int k = 0;
			while (k < nmon && strcmp(mon[k].name, f[2])) k++;
			if (k == nmon) continue;
			snprintf(w->ptr, sizeof w->ptr, "%s", f[1]);
			w->mon = k;
			w->tags = (unsigned)strtoul(f[3], NULL, 10);
			w->floating = atoi(f[4]); w->full = atoi(f[5]); w->focused = atoi(f[6]);
			w->r = R(atoi(f[7]) - mon[k].r.x, atoi(f[8]) - mon[k].r.y, atoi(f[9]), atoi(f[10]));
			w->app = app_of(f[11]);
			snprintf(w->title, sizeof w->title, "%s", f[12]);
			nwin++;
		}
	}
}

/* los que tienen algo o están a la vista, y el primero vacío por si quieres uno limpio */
static void
make_cards(void)
{
	for (int m = 0; m < nmon; m++) {
		bool spare = false;
		for (int t = 0; t < TAGS; t++) {
			int n = 0;
			for (int i = 0; i < nwin; i++) n += win[i].mon == m && (win[i].tags >> t & 1);
			bool now = mon[m].tags >> t & 1;
			if (!n && !now && spare) continue;
			if (!n) spare = true;
			if (now && mon[m].focused && !(ncard && card[sel].mon == m && (mon[m].tags >> card[sel].tag & 1))) sel = ncard;
			card[ncard++] = (Card){ m, t, n, { 0 } };
		}
	}
}

/* las tarjetas más grandes que quepan, un monitor debajo del otro */
static int
place(Ui *ui, int w, bool commit)
{
	int y = 0, head = nmon > 1 ? TITLE : 0, W = ui->w - 2 * 48;
	for (int m = 0, first = 0; m < nmon; m++) {
		int n = 0;
		while (first + n < ncard && card[first + n].mon == m) n++;
		int h = w * mon[m].r.h / mon[m].r.w, cw = w;
		if (h > w * 3 / 4) { h = w * 3 / 4; cw = h * mon[m].r.w / mon[m].r.h; }	/* monitor parado */
		int cols = MAX(1, MIN(n, (W + GAP) / (cw + GAP)));
		y += head;
		for (int i = 0; i < n; i++) {
			int row = i / cols, in = MIN(cols, n - row * cols), x0 = (ui->w - in * cw - (in - 1) * GAP) / 2;
			if (commit) card[first + i].r = R(x0 + i % cols * (cw + GAP), y + row * (h + LABEL + GAP) + LABEL, cw, h);
		}
		y += (n + cols - 1) / cols * (h + LABEL + GAP) + (m < nmon - 1 ? 10 : -GAP);
		first += n;
	}
	return y;
}

static void
layout(Ui *ui)
{
	int w = MIN(520, ui->w - 2 * 48), room = ui->h - 2 * 40 - 40;
	while (w > 90 && place(ui, w, false) > room) w -= 6;
	int used = place(ui, w, true), off = 40 + (room - used) / 2;
	for (int i = 0; i < ncard; i++) card[i].r.y += off;
}

/* dónde se dibuja cada ventana. Si se tapan (monocle), en cuadrícula: así se ven todas */
static int
windows(const Card *c, const Win **out, Rect *r, int max)
{
	int n = 0;
	const Mon *m = &mon[c->mon];
	bool covered = false;
	for (int pass = 0; pass < 2; pass++)	/* las flotantes, encima */
		for (int i = 0; i < nwin && n < max; i++)
			if (win[i].mon == c->mon && (win[i].tags >> c->tag & 1) && win[i].floating == pass) out[n++] = &win[i];
	for (int i = 0; i < n; i++) {
		Rect a = out[i]->full ? R(0, 0, m->r.w, m->r.h) : out[i]->r;
		int x0 = MAX(0, a.x), y0 = MAX(0, a.y), x1 = MIN(m->r.w, a.x + a.w), y1 = MIN(m->r.h, a.y + a.h);
		if (x1 - x0 < 20 || y1 - y0 < 20) { covered = true; continue; }
		r[i] = R(x0 * c->r.w / m->r.w, y0 * c->r.h / m->r.h, (x1 - x0) * c->r.w / m->r.w, (y1 - y0) * c->r.h / m->r.h);
		for (int j = 0; j < i && !covered; j++) {
			int ox = MIN(r[i].x + r[i].w, r[j].x + r[j].w) - MAX(r[i].x, r[j].x), oy = MIN(r[i].y + r[i].h, r[j].y + r[j].h) - MAX(r[i].y, r[j].y);
			covered = ox > 0 && oy > 0 && (long)ox * oy * 10 > (long)r[j].w * r[j].h * 8;
		}
	}
	if (covered) {
		int cols = 1;
		while (cols * cols < n) cols++;
		int rows = (n + cols - 1) / cols, p = 6, h = (c->r.h - p * (rows + 1)) / rows;
		for (int i = 0; i < n; i++) {
			int in = i / cols == rows - 1 ? n - (rows - 1) * cols : cols, w = (c->r.w - p * (in + 1)) / in;
			r[i] = R(p + i % cols * (w + p), p + i / cols * (h + p), w, h);
		}
	}
	for (int i = 0; i < n; i++) { r[i].x += c->r.x; r[i].y += c->r.y; }
	return n;
}

static void
go(Ui *ui, int m, int tag, const char *ptr)
{
	snprintf(answer, sizeof answer, "go %s %d %s\n", mon[m].name, tag + 1, ptr);
	ui_quit(ui);
}

/* la tarjeta más cercana en esa dirección */
static void
step(int dx, int dy)
{
	Rect a = card[sel].r;
	long best = -1;
	int to = sel;
	for (int i = 0; i < ncard; i++) {
		Rect b = card[i].r;
		long x = b.x + b.w / 2 - a.x - a.w / 2, y = b.y + b.h / 2 - a.y - a.h / 2;
		if (i == sel || (dx ? x * dx <= a.w / 3 : y * dy <= a.h / 3)) continue;
		if (dx && labs(y) > a.h / 2) continue;
		long d = dx ? labs(x) + 3 * labs(y) : 3 * labs(y) + labs(x);
		if (best < 0 || d < best) { best = d; to = i; }
	}
	sel = to;
}

static void
draw_window(Ui *ui, const Win *w, Rect r, bool hot, bool corner)
{
	const Theme *t = &ui->th;
	r = R(r.x + 2, r.y + 2, r.w - 4, r.h - 4);
	if (r.w < 6 || r.h < 6) return;
	ui_rect(ui, r, 7, ui_mix(t->bg, hot ? t->accent : t->fg, hot ? 0.30 : 0.10));
	ui_border(ui, r, 7, hot ? t->accent : ui_alpha(w->focused ? t->accent : t->line, 0xa0));
	int fh = ui->font_small->height, px = MIN(56, MIN(r.w - 8, r.h - 8));
	bool name = r.h >= 40 + fh + 14 && r.w >= 70;
	if (name) px = MIN(px, r.h - fh - 22);
	px = px / 8 * 8;
	/* con otra encima del centro, el icono se va a la esquina de arriba */
	if (corner) { px = MIN(px, 24); name = false; }
	int cx = corner ? r.x + 8 + px / 2 : r.x + r.w / 2, y = corner ? r.y + 8 : r.y + (r.h - px - (name ? fh + 8 : 0)) / 2;
	AppInfo *a = w->app;
	if (px >= 8) {
		if (a->px != ui_px(px)) {	/* varias tarjetas del mismo tamaño comparten el icono ya cargado */
			if (a->img) pixman_image_unref(a->img);
			a->img = icon_load(a->icon, ui_px(px));
			a->px = ui_px(px);
		}
		if (a->img) ui_image(ui, a->img, R(cx - px / 2, y, px, px));
		else {
			char s[2] = { a->name[0] & 0x80 ? '?' : a->name[0], 0 };
			ui_rect(ui, R(cx - px / 2, y, px, px), px / 4, ui_alpha(t->accent, 0x40));
			ui_text_in(ui, ui_font(MAX(8, px / 2), 'b'), R(cx - px / 2, y, px, px), s, t->accent, 0);
		}
	}
	if (corner && r.w > 90) ui_text(ui, ui->font_small, cx + px / 2 + 8, y + (px - fh) / 2, a->name, t->fg, r.w - px - 28);
	if (name) ui_text_in(ui, ui->font_small, R(r.x + 6, y + px + 6, r.w - 12, fh + 2), a->name, t->fg, 0);
}

static void
frame(Ui *ui, void *data)
{
	(void)data;
	const Theme *t = &ui->th;
	if (!laid) { layout(ui); laid = true; }

	bool enter = false;
	switch (ui->key) {
	case XKB_KEY_Escape: ui_quit(ui); return;
	case XKB_KEY_Left: step(-1, 0); break;
	case XKB_KEY_Right: step(1, 0); break;
	case XKB_KEY_Up: step(0, -1); break;
	case XKB_KEY_Down: step(0, 1); break;
	case XKB_KEY_Tab: sel = (sel + 1) % ncard; break;
	case XKB_KEY_ISO_Left_Tab: sel = (sel + ncard - 1) % ncard; break;
	case XKB_KEY_Return: case XKB_KEY_KP_Enter: case XKB_KEY_space: enter = true; break;
	default:
		if (ui->text[0] >= '1' && ui->text[0] <= '0' + TAGS && !ui->text[1]) { go(ui, card[sel].mon, ui->text[0] - '1', "0"); return; }
	}

	ui_rect(ui, R(0, 0, ui->w, ui->h), 0, ui_alpha(t->bg, 0xd8));
	bool moved = ui->mx >= 0 && (ui->mx != lastx || ui->my != lasty);
	bool first = lastx == -9;	/* el puntero que ya estaba ahí no elige */
	if (moved) { lastx = ui->mx; lasty = ui->my; }
	const char *hot_title = NULL;
	bool hit = false;
	for (int i = 0; i < ncard; i++) {
		Card *c = &card[i];
		Rect whole = R(c->r.x, c->r.y - LABEL, c->r.w, c->r.h + LABEL);
		bool over = ui_hover(ui, whole);
		if (over && moved && !first) { if (sel != i) ui->dirty = true; sel = i; }
		if (nmon > 1 && (!i || card[i - 1].mon != c->mon))
			ui_text_in(ui, ui->font, R(0, c->r.y - LABEL - TITLE, ui->w, TITLE), mon[c->mon].name, t->dim, 0);

		bool now = mon[c->mon].tags >> c->tag & 1, on = i == sel;
		ui_rect(ui, c->r, 12, ui_mix(t->bg, t->accent, on ? 0.16 : 0.05));
		ui_border(ui, c->r, 12, on ? t->accent : ui_alpha(now ? t->accent : t->line, now ? 0x90 : 0x70));
		if (on) ui_border(ui, R(c->r.x - 1, c->r.y - 1, c->r.w + 2, c->r.h + 2), 13, t->accent);

		/* número, y qué hay */
		char num[4] = { (char)('1' + c->tag), 0 };
		Rect b = R(c->r.x, c->r.y - LABEL + 3, 24, 24);
		ui_rect(ui, b, 7, now ? t->accent : ui_alpha(t->accent, 0x28));
		ui_text_in(ui, ui->font_small, b, num, now ? t->accent_fg : t->fg, 0);

		const Win *w[32];
		Rect r[32];
		int n = windows(c, w, r, 32);
		char names[256] = "";
		for (int j = 0; j < n; j++) {
			bool rep = false;
			for (int k = 0; k < j; k++) rep |= w[k]->app == w[j]->app;
			size_t l = strlen(names);
			if (!rep && l < sizeof names - 1) snprintf(names + l, sizeof names - l, "%s%s", l ? ", " : "", w[j]->app->name);
		}
		ui_text(ui, ui->font_small, b.x + 33, b.y + (b.h - ui->font_small->height) / 2, n ? names : "Vacío", n ? (on ? t->fg : t->dim) : t->dim, c->r.w - 36);
		int hot = -1;
		for (int j = 0; j < n && over; j++) if (ui_hover(ui, r[j])) hot = j;
		for (int j = 0; j < n; j++) {
			bool corner = false;
			int mx = r[j].x + r[j].w / 2, my = r[j].y + r[j].h / 2;
			for (int k = j + 1; k < n; k++) corner |= mx >= r[k].x && mx < r[k].x + r[k].w && my >= r[k].y && my < r[k].y + r[k].h;
			draw_window(ui, w[j], r[j], j == hot, corner);
		}
		if (hot >= 0) hot_title = w[hot]->title;
		if (over && ui->clicked) { hit = true; go(ui, c->mon, c->tag, hot >= 0 ? w[hot]->ptr : "0"); }
	}
	if (enter) go(ui, card[sel].mon, card[sel].tag, "0");
	else if (ui->clicked && !hit) ui_quit(ui);
	ui_text_in(ui, ui->font_small, R(60, ui->h - 58, ui->w - 120, 30), hot_title && *hot_title ? hot_title :
		   "Clic, flechas y Enter o el número para ir  ·  Esc: cerrar", hot_title ? t->fg : t->dim, 0);
}

int
main(void)
{
	if (isatty(0)) {
		fputs("vanta-overview la abre dwl con Mod+Tab (vanta-dwl apply la instala)\n", stderr);
		return 1;
	}
	read_state();
	make_cards();
	if (!ncard) return 1;
	UiAnchor at = { .x = -1, .fullscreen = true };
	for (int i = 0; i < nmon; i++) if (mon[i].focused) at.output = mon[i].name;
	Ui ui;
	if (ui_init_at(&ui, "vanta-overview", 0, 0, &at) < 0) return 1;
	ui_run(&ui, frame, NULL, NULL);
	ui_finish(&ui);		/* primero suelta el teclado; después dwl enfoca la ventana */
	fputs(answer, stdout);
	return 0;
}
