/* vanta-menu: el lanzador de Vanta. Abre, eliges y se va: cerrado no ocupa nada.
 *   vanta-menu apps      aplicaciones con icono, las que más usas primero;
 *                        si escribes una cuenta (12*3) da el resultado
 *   vanta-menu calc      calculadora con historial; Enter copia
 *   vanta-menu run       ejecutar un comando
 *   vanta-menu dmenu     líneas por stdin, la elegida por stdout
 *       --prompt ICONO  --placeholder TEXTO  --lines N  --width PX
 *       --index         imprime la posición (0 = primera) en vez del texto
 *       --glyph         la primera palabra de cada línea es su icono
 * Primero pinta la ventana y después carga los iconos, y solo los que se ven. */
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "apps.h"
#include "calc.h"
#include "ui.h"

#define PAD 20
#define SEARCH_H 46
#define ROW 52
#define ICON 32
#define TOP (PAD + SEARCH_H + 10)
#define BOT 12

enum { APPS, CALC, RUN, DMENU };

typedef struct {
	char *text;		/* lo que se ve */
	char *hay, *more;	/* sin acentos ni mayúsculas: nombre, y descripción + palabras clave + comando */
	char glyph[16];
	App *app;
	pixman_image_t *img;
	bool tried;
	int score;
} Item;

static Item *it;
static int nit, cit;
static int *view, nview;	/* índices que coinciden, en orden */
static int sel, top, rows = 7, picked = -1;
static bool typed_pick;		/* Enter sobre lo escrito, no sobre una fila */
static int mode;
static bool opt_index, opt_glyph;
static char query[512], result[64];
static const char *prompt = "\U000f0349", *hint = "Buscar…";
static struct fcft_font *font, *tile;
static int lastx = -1, lasty = -1;

/* ------------------------------------------------------------------ */

/* minúsculas y sin acentos, para que "calculo" encuentre "Cálculo" */
static char *
fold(const char *s)
{
	static const char *map = "aaaaaaaceeeeiiiidnooooo*ouuuuypsaaaaaaaceeeeiiiidnooooo/ouuuuypy";
	size_t n = strlen(s);
	char *o = malloc(n + 1), *p = o;
	if (!o) return NULL;
	for (const unsigned char *u = (const unsigned char *)s; *u; u++) {
		if (*u == 0xc3 && u[1] >= 0x80 && u[1] <= 0xbf) { *p++ = map[u[1] - 0x80]; u++; }
		else *p++ = (char)(*u < 0x80 ? tolower(*u) : *u);
	}
	*p = 0;
	return o;
}

static Item *
push(const char *text)
{
	if (nit == cit) {
		Item *n = realloc(it, (size_t)(cit + 256) * sizeof *it);
		int *v = realloc(view, (size_t)(cit + 256) * sizeof *view);
		if (n) it = n;
		if (v) view = v;
		if (!n || !v) return NULL;
		cit += 256;
	}
	Item *i = &it[nit];
	*i = (Item){ .text = strdup(text) };
	if (!i->text) return NULL;
	nit++;
	return i;
}

/* una palabra contra un texto ya normalizado: 0 = no está */
static int
match(const char *hay, const char *w, size_t n)
{
	int best = 0;
	for (const char *p = hay; (p = strstr(p, w)); p++) {
		int s = p == hay ? 100 : !isalnum((unsigned char)p[-1]) ? 80 : 50;
		if (s == 100 && (!p[n] || p[n] == ' ')) s = 110;
		best = MAX(best, s);
		if (s >= 100) break;
	}
	return best;
}

/* letras salteadas en orden ("frfx" -> firefox) */
static int
loose(const char *hay, const char *w)
{
	const char *p = hay;
	if (*p != *w) return 0;
	for (; *w; w++) {
		if (!(p = strchr(p, *w))) return 0;
		p++;
	}
	return 15;
}

static int
score(const Item *i, char words[][64], int n)
{
	int total = 0;
	for (int k = 0; k < n; k++) {
		size_t l = strlen(words[k]);
		int s = match(i->hay, words[k], l);
		if (!s && i->more) s = match(i->more, words[k], l) * 3 / 10;
		if (!s && mode == APPS && l > 2) s = loose(i->hay, words[k]);
		if (!s) return 0;
		total += s;
	}
	return total + 1;
}

static int
cmp(const void *a, const void *b)
{
	int ia = *(const int *)a, ib = *(const int *)b;
	const Item *x = &it[ia], *y = &it[ib];
	if (x->score != y->score) return y->score - x->score;
	if (mode == APPS && x->app->uses != y->app->uses) return y->app->uses - x->app->uses;
	int c = mode == APPS || mode == RUN ? strcmp(x->hay, y->hay) : 0;
	return c ? c : ia - ib;
}

static void
filter(void)
{
	char words[8][64], *f = fold(query);
	int n = 0;
	for (char *w = f ? strtok(f, " ") : NULL; w && n < 8; w = strtok(NULL, " ")) snprintf(words[n++], 64, "%s", w);
	free(f);
	nview = 0;
	*result = 0;
	if (mode == CALC || mode == APPS) {
		bool op = false;
		if (!calc(query, result, sizeof result, &op) || (!op && mode == APPS)) *result = 0;
	}
	if (mode != CALC)
		for (int i = 0; i < nit; i++) {
			it[i].score = n ? score(&it[i], words, n) : 1;
			/* lo que más usas sube, sin pasar por encima de una coincidencia mejor */
			if (it[i].score && n && it[i].app) it[i].score += MIN(it[i].app->uses, 15);
			if (it[i].score) view[nview++] = i;
		}
	else for (int i = nit - 1; i >= 0; i--) view[nview++] = i;	/* lo último, arriba */
	if (n || mode == APPS || mode == RUN) if (mode != CALC && nview) qsort(view, (size_t)nview, sizeof *view, cmp);
	sel = top = 0;
}

/* la primera fila puede ser un resultado o el comando tal cual */
static int extra(void) { return *result || (mode == RUN && *query); }
static int total(void) { return nview + extra(); }

/* ------------------------------------------------------------------ */

static void
load_run(void)
{
	const char *p = getenv("PATH");
	for (; p && *p; p += strcspn(p, ":"), p += *p == ':') {
		char dir[1024], f[1400];
		snprintf(dir, sizeof dir, "%.*s", (int)strcspn(p, ":"), p);
		DIR *d = opendir(dir);
		struct dirent *e;
		while (d && (e = readdir(d))) {
			if (*e->d_name == '.' || e->d_type == DT_DIR) continue;
			snprintf(f, sizeof f, "%s/%s", dir, e->d_name);
			if (access(f, X_OK)) continue;
			push(e->d_name);
		}
		if (d) closedir(d);
	}
}

static int by_text(const void *a, const void *b) { return strcmp(((const Item *)a)->text, ((const Item *)b)->text); }

static void
load(void)
{
	if (mode == APPS) {
		App *a;
		int n = apps_load(&a);
		for (int i = 0; i < n; i++) {
			Item *t = push(a[i].name);
			if (!t) break;
			t->app = &a[i];
			char more[1024];
			snprintf(more, sizeof more, "%s %s %s", a[i].generic ? a[i].generic : "", a[i].keywords ? a[i].keywords : "", a[i].exec);
			t->more = fold(more);
		}
	} else if (mode == RUN) {
		load_run();
		if (nit) qsort(it, (size_t)nit, sizeof *it, by_text);
		int k = 0;
		for (int i = 0; i < nit; i++) {
			if (k && !strcmp(it[k - 1].text, it[i].text)) { free(it[i].text); continue; }
			it[k++] = it[i];
		}
		nit = k;
	} else if (mode == DMENU) {
		char *l = NULL;
		size_t cap = 0;
		ssize_t n;
		while ((n = getline(&l, &cap, stdin)) >= 0) {
			while (n && (l[n - 1] == '\n' || l[n - 1] == '\r')) l[--n] = 0;
			Item *t = push(l);
			if (!t) break;
			size_t g = strcspn(t->text, " ");
			if (opt_glyph && t->text[g] && g < sizeof t->glyph) snprintf(t->glyph, sizeof t->glyph, "%.*s", (int)g, t->text);
		}
		free(l);
	}
	for (int i = 0; i < nit; i++) if (!(it[i].hay = fold(it[i].text))) it[i].hay = strdup("");
	if (!nit && !(view = malloc(sizeof *view))) exit(1);
	filter();
}

/* ------------------------------------------------------------------ */

static uint32_t alpha(uint32_t c, int a) { return (c & ~0xffu) | (uint32_t)a; }

static void
type(Ui *ui)
{
	size_t l = strlen(query);
	bool ctrl = ui->mods & UI_MOD_CTRL, ch = false;
	if (ui->key == XKB_KEY_BackSpace && l) {
		if (ctrl) { while (l && query[l - 1] == ' ') l--; while (l && query[l - 1] != ' ') l--; }
		else { while (l && (query[l - 1] & 0xc0) == 0x80) l--; if (l) l--; }
		query[l] = 0;
		ch = true;
	} else if (ctrl && ui->key == XKB_KEY_u) { ch = l; *query = 0; }
	else if (ctrl && ui->key == XKB_KEY_w) {
		while (l && query[l - 1] == ' ') l--;
		while (l && query[l - 1] != ' ') l--;
		query[l] = 0;
		ch = true;
	} else if (ctrl && ui->key == XKB_KEY_v) {
		char b[256];
		ui_run_cmd("wl-paste -n 2>/dev/null | head -c 200", b, sizeof b);
		for (char *p = b; *p; p++) if ((unsigned char)*p < 0x20) *p = ' ';
		if (*b && l + strlen(b) < sizeof query) { strcat(query, b); ch = true; }
	} else if (*ui->text && !(ui->mods & (UI_MOD_CTRL | UI_MOD_ALT | UI_MOD_SUPER)) && l + strlen(ui->text) < sizeof query) {
		strcat(query, ui->text);
		ch = true;
	}
	if (ch) filter();
}

static void
accept(Ui *ui, int row)
{
	int x = extra();
	if (row < x) typed_pick = true;
	else if (row - x < nview) picked = view[row - x];
	else if (mode == DMENU && !opt_index && *query) typed_pick = true;
	else return;
	if (mode == CALC && typed_pick) {
		/* sigue abierta: la cuenta pasa al historial y el resultado se copia */
		char b[640];
		snprintf(b, sizeof b, "%s  =  %s", query, result);
		Item *i = push(b);
		if (i) i->hay = strdup("");
		snprintf(b, sizeof b, "printf %%s '%s' | wl-copy", result);
		ui_spawn(b);
		snprintf(query, sizeof query, "%s", result);
		filter();
		typed_pick = false;
		ui->dirty = true;
		return;
	}
	ui_quit(ui);
}

static void
draw_icon(Ui *ui, const Item *i, int x, int y, bool on)
{
	const Theme *t = &ui->th;
	Rect r = R(x, y, ICON, ICON);
	if (*i->glyph) { ui_text_in(ui, tile, R(x - 8, y, ICON + 16, ICON), i->glyph, on ? t->accent : t->fg, 0); return; }
	if (i->img) { ui_image(ui, i->img, r); return; }
	if (!i->tried) return;	/* todavía viene en camino */
	/* sin icono: su inicial */
	char c[8] = "";
	size_t n = 1;
	while (n < 5 && (i->text[n] & 0xc0) == 0x80) n++;
	snprintf(c, sizeof c, "%.*s", (int)n, i->text);
	if (n == 1) c[0] = (char)toupper((unsigned char)c[0]);
	ui_rect(ui, r, 8, alpha(t->accent, 0x30));
	ui_text_in(ui, tile, r, c, t->accent, 0);
}

static void
frame(Ui *ui, void *data)
{
	(void)data;
	const Theme *t = &ui->th;
	rows = MAX(1, (ui->h - TOP - BOT) / ROW);
	int n = total(), page = rows;

	if (ui->key == XKB_KEY_Escape) { ui_quit(ui); return; }
	bool ctrl = ui->mods & UI_MOD_CTRL;
	int move = 0;
	switch (ui->key) {
	case XKB_KEY_Up: case XKB_KEY_KP_Up: case XKB_KEY_ISO_Left_Tab: move = -1; break;
	case XKB_KEY_Down: case XKB_KEY_KP_Down: move = 1; break;
	case XKB_KEY_Page_Up: case XKB_KEY_KP_Page_Up: move = -page; break;
	case XKB_KEY_Page_Down: case XKB_KEY_KP_Page_Down: move = page; break;
	case XKB_KEY_Home: move = -n; break;
	case XKB_KEY_End: move = n; break;
	case XKB_KEY_p: case XKB_KEY_k: if (ctrl) move = -1; break;
	case XKB_KEY_n: case XKB_KEY_j: if (ctrl) move = 1; break;
	case XKB_KEY_Tab:
		/* en "ejecutar", Tab completa; en lo demás, baja */
		if (mode == RUN && nview) {
			snprintf(query, sizeof query, "%s", it[view[MAX(0, sel - extra())]].text);
			filter();
			n = total();
		} else move = 1;
		break;
	}
	if (move) {
		/* de uno en uno da la vuelta; por páginas, se detiene en la orilla */
		sel = n ? abs(move) == 1 ? (sel + move + n) % n : MAX(0, MIN(n - 1, sel + move)) : 0;
	} else {
		type(ui);
		n = total();
	}
	if (move || sel < top || sel >= top + rows) {
		if (sel < top) top = sel;
		if (sel >= top + rows) top = sel - rows + 1;
	}

	int x = PAD, w = ui->w - 2 * PAD;
	Rect list = R(x, TOP, w, rows * ROW);
	bool in = ui_hover(ui, list);
	if (ui->scroll) {
		top = MAX(0, MIN(top + ui->scroll, MAX(0, n - rows)));
		sel = MAX(top, MIN(sel, top + rows - 1));
	}
	/* el puntero elige solo si se movió: si no, al abrir encima taparía al primero */
	bool moved = ui->mx != lastx || ui->my != lasty;
	int over = in ? top + (ui->my - list.y) / ROW : -1;
	if (over >= n) over = -1;
	if (over >= 0 && ((moved && lastx != -1) || ui->scroll || ui->clicked)) sel = over;
	lastx = ui->mx;
	lasty = ui->my;
	sel = MAX(0, MIN(sel, n - 1));
	if (ui->key == XKB_KEY_Return || ui->key == XKB_KEY_KP_Enter) { accept(ui, sel); n = total(); }
	else if (ui->clicked && over >= 0) { accept(ui, over); n = total(); }

	ui_border(ui, R(0, 0, ui->w, ui->h), 16, alpha(t->accent, 0x90));

	/* búsqueda */
	Rect s = R(x, PAD, w, SEARCH_H);
	ui_rect(ui, s, 10, alpha(t->fg, 0x0e));
	ui_text_in(ui, ui->font_icon, R(s.x + 6, s.y, 36, s.h), prompt, *query ? t->accent : t->dim, 0);
	Rect in_r = R(s.x + 48, s.y, s.w - 62, s.h);
	int cw = 0;
	if (*query) {
		const char *q = query;	/* si no cabe, se ve el final */
		while (*q && ui_text_width(font, q) > in_r.w - 6) { q++; while ((*q & 0xc0) == 0x80) q++; }
		cw = ui_text(ui, font, in_r.x, s.y + (s.h - font->height) / 2, q, t->fg, 0) + 2;
	} else ui_text_in(ui, font, R(in_r.x + 5, in_r.y, in_r.w, in_r.h), hint, t->dim, -1);
	ui_rect(ui, R(in_r.x + cw, s.y + 12, 2, s.h - 24), 1, t->accent);

	/* filas */
	for (int k = 0; k < rows && top + k < n; k++) {
		int at = top + k, xr = extra();
		bool on = at == sel;
		Rect r = R(x, TOP + k * ROW, w, ROW);
		if (on) ui_rect(ui, R(r.x, r.y + 2, r.w, r.h - 4), 10, alpha(t->accent, 0x14));
		Rect tr = R(r.x + 62, r.y, r.w - 78, r.h);
		uint32_t c = on ? t->accent : t->fg;
		if (at < xr) {
			char b[600];
			bool res = *result;
			snprintf(b, sizeof b, res ? "= %s" : "%s", res ? result : query);
			ui_text_in(ui, ui->font_big, R(r.x + 8, r.y, 40, r.h), res ? "\U000f00ec" : "\U000f018d", on ? t->accent : t->dim, 0);
			ui_text_in(ui, font, tr, b, c, -1);
			ui_text_in(ui, ui->font_small, tr, res ? "Enter copia" : "Enter ejecuta", t->dim, 1);
			continue;
		}
		const Item *i = &it[view[at - xr]];
		bool icon = i->app || *i->glyph;
		if (icon) draw_icon(ui, i, r.x + 14, r.y + (ROW - ICON) / 2, on);
		const char *txt = i->text;
		if (*i->glyph) { txt += strlen(i->glyph); txt += strspn(txt, " "); }
		ui_text_in(ui, font, icon ? tr : R(r.x + 16, r.y, r.w - 32, r.h), txt, c, -1);
	}
	if (!n && (mode != CALC || *query)) ui_text_in(ui, font, R(list.x, list.y, list.w, MIN(list.h, ROW * 2)),
		mode == CALC ? "Sigue escribiendo la cuenta…" : *query ? "Nada con ese nombre" : "Vacío", t->dim, 0);
	else if (!n) ui_text_in(ui, font, R(list.x, list.y, list.w, MIN(list.h, ROW * 2)), "200+16%   ·   sqrt(2)*5   ·   20% de 350", t->dim, 0);
	if (n > rows) {
		int h = MAX(24, list.h * rows / n);
		ui_rect(ui, R(ui->w - 10, list.y + (list.h - h) * top / (n - rows), 3, h), 1, alpha(t->accent, 0x90));
	}
}

/* iconos de lo que está a la vista, unos cuantos por vuelta para no frenar el teclado */
static int
idle(Ui *ui, void *data)
{
	(void)data;
	if (mode != APPS) return -1;
	static bool shown;
	if (!shown) { shown = true; return 0; }	/* primero la ventana */
	int x = extra(), done = 0;
	for (int k = MAX(top, x); k < MIN(top + rows, total()); k++) {
		Item *i = &it[view[k - x]];
		if (i->tried) continue;
		if (done++ == 4) return 0;
		i->tried = true;
		i->img = icon_load(i->app->icon, ICON);
		ui->dirty = true;
	}
	return -1;
}

int
main(int argc, char **argv)
{
	static const char *names[] = { "apps", "calc", "run", "dmenu" };
	int lines = 0, width = 640;
	mode = argc < 2 ? APPS : -1;
	for (int i = 0; argc > 1 && i < 4; i++) if (!strcmp(argv[1], names[i])) mode = i;
	if (mode < 0) {
		fprintf(stderr, "uso: vanta-menu [apps|calc|run|dmenu [--index] [--glyph] [--prompt ICONO] [--placeholder TEXTO] [--lines N] [--width PX]]\n");
		return 2;
	}
	if (mode == CALC) { prompt = "\U000f00ec"; hint = "Calcular…"; }
	if (mode == RUN) { prompt = "\U000f018d"; hint = "Ejecutar…"; }
	for (int i = 2; i < argc; i++) {
		bool v = i + 1 < argc;
		if (!strcmp(argv[i], "--index")) opt_index = true;
		else if (!strcmp(argv[i], "--glyph")) opt_glyph = true;
		else if (!strcmp(argv[i], "--prompt") && v) { prompt = argv[++i]; prompt += strspn(prompt, " "); }
		else if (!strcmp(argv[i], "--placeholder") && v) hint = argv[++i];
		else if (!strcmp(argv[i], "--lines") && v) lines = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--width") && v) { int px = atoi(argv[++i]); width = MAX(260, MIN(1600, px)); }
	}

	/* la misma tecla lo cierra; otra distinta (emojis con las apps abiertas) lo cambia */
	char path[512], prev[256] = "", me[256];
	const char *rt = getenv("XDG_RUNTIME_DIR");
	snprintf(path, sizeof path, "%s/vanta-menu.mode", rt && *rt ? rt : "/tmp");
	snprintf(me, sizeof me, "%s %s", names[mode], prompt);
	FILE *f = fopen(path, "r");
	if (f) { if (fgets(prev, sizeof prev, f)) prev[strcspn(prev, "\n")] = 0; fclose(f); }
	if (ui_toggle_instance("vanta-menu") && !strcmp(prev, me)) return 1;
	if ((f = fopen(path, "w"))) { fprintf(f, "%s\n", me); fclose(f); }

	conf_load();
	load();
	rows = lines > 0 ? MIN(lines, 20) : 7;
	if (mode == DMENU) rows = MAX(1, MIN(rows, nit));

	Ui ui;
	UiAnchor at = { .x = -1, .margin = 20, .close_outside = true };
	if (ui_init_at(&ui, "vanta-menu", width, TOP + rows * ROW + BOT, &at) < 0) return 1;
	ui.th.bg = alpha(ui.th.bg, 0xd8);
	char spec[256];
	const char *lf = conf_get("LAUNCHER_FONT", "sans:size=12");
	snprintf(spec, sizeof spec, "%s,Symbols Nerd Font:size=12", *lf ? lf : "sans:size=12");
	if (!(font = ui_load_font(spec))) font = ui.font;
	if (!opt_glyph || !(tile = ui_load_font("Symbols Nerd Font:size=17,Noto Color Emoji:size=17,sans:size=17"))) tile = ui.font_big;
	ui_run(&ui, frame, idle, NULL);
	ui_finish(&ui);
	/* se sueltan antes de lanzar: lo que se abra puede ser otro menú */
	unlink(path);
	snprintf(path, sizeof path, "%s/vanta-menu.pid", rt && *rt ? rt : "/tmp");
	unlink(path);

	if (picked < 0 && !typed_pick) return 1;
	if (mode == DMENU) {
		if (opt_index) printf("%d\n", picked);
		else puts(typed_pick ? query : it[picked].text);
		return 0;
	}
	if (*result && typed_pick) {
		char b[128];
		snprintf(b, sizeof b, "printf %%s '%s' | wl-copy", result);
		return ui_spawn(b) < 0;
	}
	if (mode == RUN) return ui_spawn(typed_pick ? query : it[picked].text) < 0;
	if (mode == CALC) {
		const char *eq = strstr(it[picked].text, "  =  ");
		char b[128];
		snprintf(b, sizeof b, "printf %%s '%s' | wl-copy", eq ? eq + 5 : "");
		return ui_spawn(b) < 0;
	}
	char *cmd = app_command(it[picked].app);
	if (!cmd) return 1;
	apps_used(it[picked].app);
	int r = ui_spawn(cmd);
	free(cmd);
	return r < 0;
}
