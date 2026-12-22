/* vanta-clipboard: el historial del portapapeles, con vista previa.
 * Lista a la izquierda, lo elegido a la derecha; copiar, editar y borrar.
 * vanta-clip (sh) es quien guarda cada copia en ~/.cache/vanta/clip/N; aquí solo se
 * leen esos archivos, y se vuelven a leer cuando cambian. Cerrada no gasta nada. */
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "desk.h"
#include "ui.h"

#define WIN_W 960
#define WIN_H 640
#define TOP 66
#define FOOT 38
#define TABS 44
#define LIST_W 560
#define ROW 66
#define MAX_READ (256 << 10)	/* de una copia enorme se enseña el principio */

enum { T_TEXT, T_LINK, T_MAIL, T_COLOR, T_PATH, T_CODE };

typedef struct {
	long n;			/* el nombre del archivo: más grande, más nuevo */
	char *text;
	char head[240];		/* el principio, en una sola línea */
	long bytes;
	time_t at;
	long nsec;
	int kind, lines;
	uint32_t color;
	bool cut, there;
} Clip;

typedef struct { int off, len; } Line;

static struct {
	char dir[512];
	Clip *v;
	int n, cap;
	int *view, nview;
	long sel;		/* número de la elegida, no su posición: la lista se mueve sola */
	int scroll, max;
	bool keep;		/* que la elegida quede a la vista */
	char q[256], seen[256];
	bool on;		/* CLIP_HISTORY */

	bool preview, wrap;
	Line *ln;
	int nln, cln, pscroll, px;
	long made;		/* de quién son esas líneas */
	int made_w;
	bool made_wrap;

	long copied;
	time_t copied_at, sure;	/* "Vaciar" pide un segundo clic */
	struct timespec m_dir;
} s = { .sel = -1, .made = -1, .copied = -1, .preview = true, .wrap = true };

/* ------------------------------------------------------------------ */
/* leer                                                                */

static int
utf8_len(const char *p)
{
	unsigned char c = (unsigned char)*p;
	int n = c < 0xc0 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
	for (int i = 1; i < n; i++) if ((p[i] & 0xc0) != 0x80) return i;
	return n;
}

static int
kind_of(Clip *c)
{
	const char *t = c->text + strspn(c->text, " \n");
	size_t w = strcspn(t, " \n");
	if (!t[w + strspn(t + w, " \n")]) {	/* una sola palabra */
		if (strstr(t, "://") && w > 6) return T_LINK;
		if (*t == '#' && (w == 7 || w == 4) && strspn(t + 1, "0123456789abcdefABCDEF") == w - 1) {
			char h[8] = "";
			for (size_t i = 0; i < 6; i++) h[i] = t[1 + (w == 4 ? i / 2 : i)];
			c->color = ui_hex(h, 0);
			return T_COLOR;
		}
		const char *a = strchr(t, '@');
		if (a && a != t && strchr(a, '.')) return T_MAIL;
		if ((*t == '/' || (*t == '~' && t[1] == '/')) && w > 2) return T_PATH;
	}
	/* código: se nota por la puntuación al final de las líneas */
	int marks = 0, lines = 0;
	for (const char *p = t; *p && lines < 200; lines++) {
		const char *e = p + strcspn(p, "\n"), *z = e;
		while (z > p && z[-1] == ' ') z--;
		if (z > p && strchr("{};>", z[-1])) marks++;
		p = *e ? e + 1 : e;
	}
	return !strncmp(t, "#!", 2) || (marks >= 2 && marks * 4 >= lines) ? T_CODE : T_TEXT;
}

/* tabulaciones a espacios y fuera los caracteres de control: así se puede medir y pintar */
static char *
clean(const char *in, size_t len)
{
	size_t tabs = 0, o = 0, col = 0;
	for (size_t i = 0; i < len; i++) tabs += in[i] == '\t';
	char *out = malloc(len + tabs * 4 + 1);
	if (!out) return NULL;
	for (size_t i = 0; i < len; i++) {
		unsigned char ch = (unsigned char)in[i];
		if (ch == '\t') { do out[o++] = ' '; while (++col % 4); continue; }
		if ((ch < 32 && ch != '\n') || ch == 127) continue;
		out[o++] = (char)ch;
		col = ch == '\n' ? 0 : col + ((ch & 0xc0) != 0x80);
	}
	out[o] = 0;
	return out;
}

static bool
read_clip(Clip *c, const char *path)
{
	FILE *f = fopen(path, "r");
	char *raw = f ? malloc(MAX_READ) : NULL;
	size_t len = raw ? fread(raw, 1, MAX_READ, f) : 0;
	if (f) fclose(f);
	c->cut = len < (size_t)c->bytes;
	if (c->cut) {	/* no partir una letra */
		while (len && (raw[len - 1] & 0xc0) == 0x80) len--;
		if (len && (raw[len - 1] & 0x80)) len--;
	}
	c->text = raw ? clean(raw, len) : NULL;
	free(raw);
	if (!c->text) return false;

	size_t o = 0;
	bool gap = false;
	for (const char *p = c->text + strspn(c->text, " \n"); *p; ) {
		int n = utf8_len(p);
		if (*p == ' ' || *p == '\n') { gap = true; p++; continue; }
		if (o + (size_t)n + 2 > sizeof c->head) break;
		if (gap) c->head[o++] = ' ';
		gap = false;
		memcpy(c->head + o, p, (size_t)n);
		o += (size_t)n;
		p += n;
	}
	c->head[o] = 0;
	size_t end = strlen(c->text);
	while (end && c->text[end - 1] == '\n') end--;
	c->lines = 1;
	for (size_t i = 0; i < end; i++) c->lines += c->text[i] == '\n';
	c->kind = kind_of(c);
	return true;
}

static int
newer(const void *a, const void *b)
{
	const Clip *x = a, *y = b;
	return x->n < y->n ? 1 : x->n > y->n ? -1 : 0;
}

static void
filter(void)
{
	s.nview = 0;
	int *v = realloc(s.view, (size_t)MAX(1, s.n) * sizeof *v);
	if (!v) return;
	s.view = v;
	bool seen = false;
	for (int i = 0; i < s.n; i++) {
		if (*s.q && !strcasestr(s.v[i].text, s.q)) continue;
		s.view[s.nview++] = i;
		seen |= s.v[i].n == s.sel;
	}
	if (!seen) { s.sel = s.nview ? s.v[s.view[0]].n : -1; s.keep = true; }
}

/* relee solo lo que cambió; true si hay algo distinto */
static bool
load(void)
{
	bool diff = false, top = !s.n || s.sel == s.v[0].n;	/* en la más nueva: seguir a la más nueva */
	for (int i = 0; i < s.n; i++) s.v[i].there = false;
	DIR *d = opendir(s.dir);
	struct dirent *e;
	while (d && (e = readdir(d))) {
		char *end, p[800];
		struct stat st;
		if (!isdigit((unsigned char)*e->d_name)) continue;
		long n = strtol(e->d_name, &end, 10);
		snprintf(p, sizeof p, "%s/%s", s.dir, e->d_name);
		if (*end || stat(p, &st) || !S_ISREG(st.st_mode)) continue;
		int i = 0;
		while (i < s.n && s.v[i].n != n) i++;
		if (i < s.n && s.v[i].at == st.st_mtime && s.v[i].nsec == st.st_mtim.tv_nsec && s.v[i].bytes == st.st_size) { s.v[i].there = true; continue; }
		if (i == s.n && s.n == s.cap) {
			Clip *v = realloc(s.v, (size_t)(s.cap + 64) * sizeof *v);
			if (!v) break;
			s.v = v;
			s.cap += 64;
		}
		Clip c = { .n = n, .at = st.st_mtime, .nsec = st.st_mtim.tv_nsec, .bytes = st.st_size, .there = true };
		if (!read_clip(&c, p)) continue;
		if (i == s.n) s.n++;
		else free(s.v[i].text);
		s.v[i] = c;
		if (s.made == n) s.made = -1;
		diff = true;
	}
	if (d) closedir(d);
	int o = 0;
	for (int i = 0; i < s.n; i++) {
		if (s.v[i].there) s.v[o++] = s.v[i];
		else { free(s.v[i].text); diff = true; }
	}
	s.n = o;
	if (!diff) return false;
	if (s.n) qsort(s.v, (size_t)s.n, sizeof *s.v, newer);
	if (top && s.n && !*s.q) { s.sel = s.v[0].n; s.keep = true; }
	filter();
	return true;
}

static int
place(void)
{
	for (int i = 0; i < s.nview; i++) if (s.v[s.view[i]].n == s.sel) return i;
	return -1;
}

static Clip *
current(void)
{
	int i = place();
	return i < 0 ? NULL : &s.v[s.view[i]];
}

/* ------------------------------------------------------------------ */
/* hacer                                                               */

static void
act(const char *before, long n)
{
	char p[640], q[1400], c[1600];
	snprintf(p, sizeof p, "%s/%ld", s.dir, n);
	ui_shq(q, sizeof q, p);
	snprintf(c, sizeof c, "%s %s", before, q);
	ui_spawn(c);
}

static void
copy(const Clip *c)
{
	act("exec wl-copy --type text/plain <", c->n);
	s.copied = c->n;
	s.copied_at = time(NULL);
}

static void
erase(long n)
{
	char p[640];
	int at = place();
	if (at >= 0 && s.nview > 1) s.sel = s.v[s.view[at + 1 < s.nview ? at + 1 : at - 1]].n;
	snprintf(p, sizeof p, "%s/%ld", s.dir, n);
	unlink(p);
	s.keep = true;
	load();
}

static void
wipe(void)
{
	char p[640];
	for (int i = 0; i < s.n; i++) {
		snprintf(p, sizeof p, "%s/%ld", s.dir, s.v[i].n);
		unlink(p);
	}
	s.sure = 0;
	load();
}

/* ------------------------------------------------------------------ */
/* pintar                                                              */

static void
add_line(int off, int len)
{
	if (s.nln == s.cln) {
		Line *l = realloc(s.ln, (size_t)(s.cln + 512) * sizeof *l);
		if (!l) return;
		s.ln = l;
		s.cln += 512;
	}
	s.ln[s.nln++] = (Line){ off, len };
}

/* corta el texto en renglones; con ajuste, por palabras */
static void
layout(Ui *ui, const Clip *c, int w)
{
	if (s.made == c->n && s.made_w == w && s.made_wrap == s.wrap) return;
	if (s.made != c->n) s.pscroll = s.px = 0;
	s.made = c->n;
	s.made_w = w;
	s.made_wrap = s.wrap;
	s.nln = 0;
	static short adv[128];		/* anchos + 1 de ASCII, que es casi todo */
	const char *t = c->text;
	int len = (int)strlen(t), from = 0, brk = -1, x = 0;
	while (len && t[len - 1] == '\n') len--;
	for (int i = 0; i < len; ) {
		if (t[i] == '\n') { add_line(from, i - from); from = ++i; brk = -1; x = 0; continue; }
		int n = MIN(utf8_len(t + i), len - i), cw;
		unsigned char ch = (unsigned char)t[i];
		if (ch < 128) {
			if (!adv[ch]) adv[ch] = (short)(ui_text_width(ui->font, (char[]){ t[i], 0 }) + 1);
			cw = adv[ch] - 1;
		} else {
			char g[5] = "";
			memcpy(g, t + i, (size_t)n);
			cw = ui_text_width(ui->font, g);
		}
		if (s.wrap && x + cw > w && i > from) {
			int cut = ch == ' ' || brk <= from ? i : brk;
			add_line(from, cut - from);
			from = i = ch == ' ' ? i + 1 : cut;
			brk = -1;
			x = 0;
			continue;
		}
		x += cw;
		i += n;
		if (ch == ' ') brk = i;
	}
	add_line(from, len - from);
}

static bool
icon_button(Ui *ui, Rect r, const char *icon, const char *tip, bool on)
{
	const Theme *t = &ui->th;
	bool h = ui_hover(ui, r);
	if (h || on) ui_rect(ui, r, 8, ui_alpha(t->accent, h ? 0x40 : 0x24));
	ui_text_in(ui, ui_font(20, 'i'), r, icon, h ? t->fg : t->accent, 0);
	if (h) {
		int w = ui_text_width(ui->font_small, tip) + 20;
		Rect b = R(MIN(r.x + r.w / 2 - w / 2, ui->w - w - 26), r.y - 30, w, 24);
		ui_rect(ui, b, 6, ui_mix(t->bg, t->accent, 0.30));
		ui_text_in(ui, ui->font_small, b, tip, t->fg, 0);
	}
	return h && ui->clicked;
}

static void
bar(Ui *ui, Rect tr, int *pos, int max, int view, int tall, bool *held)
{
	*pos = MAX(0, MIN(*pos, max));
	if (max <= 0) { *held = false; return; }
	int bh = MAX(28, (int)((long long)tr.h * view / tall));
	if (ui->pressed && ui_hover(ui, R(tr.x - 6, tr.y, tr.w + 12, tr.h))) *held = true;
	if (!ui->mdown) *held = false;
	if (*held) *pos = MAX(0, MIN((int)((long long)(ui->my - tr.y - bh / 2) * max / MAX(1, tr.h - bh)), max));
	ui_rect(ui, tr, tr.w / 2, ui_alpha(ui->th.accent, 0x1c));
	ui_rect(ui, R(tr.x, tr.y + (int)((long long)(tr.h - bh) * *pos / max), tr.w, bh), tr.w / 2, *held ? ui->th.accent : ui_alpha(ui->th.accent, 0xa0));
}

static void
ago(time_t at, char *b, size_t n)
{
	long d = (long)(time(NULL) - at);
	if (d < 60) snprintf(b, n, "ahora");
	else if (d < 3600) snprintf(b, n, "hace %ld min", d / 60);
	else if (d < 86400) snprintf(b, n, "hace %ld h", d / 3600);
	else if (d < 172800) snprintf(b, n, "hace un día");
	else snprintf(b, n, "hace %ld días", d / 86400);
}

static bool
just_copied(const Clip *c)
{
	return s.copied == c->n && time(NULL) - s.copied_at < 2;
}

static void
row(Ui *ui, Rect r, Clip *c)
{
	static const char *const icons[] = { "\U000f0284", "\U000f0339", "\U000f01f0", "\U000f03d8", "\U000f024b", "\U000f0174" };
	const Theme *t = &ui->th;
	bool sel = c->n == s.sel, h = ui_hover(ui, r), done = just_copied(c);
	if (sel || h) ui_rect(ui, r, 8, ui_alpha(t->accent, sel ? 0x2c : 0x12));
	if (sel) ui_rect(ui, R(r.x + 6, r.y + 10, 3, r.h - 20), 1, t->accent);
	Rect ic = R(r.x + 20, r.y + (r.h - 38) / 2, 38, 38);
	ui_rect(ui, ic, 19, ui_alpha(t->accent, 0x20));
	if (c->kind == T_COLOR) {
		Rect dot = R(ic.x + 8, ic.y + 8, 22, 22);
		ui_rect(ui, dot, 11, c->color);
		ui_border(ui, dot, 11, ui_alpha(t->fg, 0x60));
	} else ui_text_in(ui, ui_font(19, 'i'), ic, icons[c->kind], sel ? t->accent : ui_mix(t->bg, t->accent, 0.8), 0);

	Rect cp = R(r.x + r.w - 54, r.y + (r.h - 40) / 2, 40, 40);
	bool ch = ui_hover(ui, cp);
	if (ch) ui_rect(ui, cp, 8, ui_alpha(t->accent, 0x40));
	ui_text_in(ui, ui_font(21, 'i'), cp, done ? "\U000f012c" : "\U000f018f", ch ? t->fg : t->accent, 0);

	int x = ic.x + ic.w + 14, w = cp.x - x - 12;
	char b[80], when[40];
	ui_text(ui, ui->font, x, r.y + 13, *c->head ? c->head : "(solo espacios)", *c->head ? t->fg : t->dim, w);
	ago(c->at, when, sizeof when);
	if (c->lines > 1) snprintf(b, sizeof b, "%s  ·  %d líneas", when, c->lines);
	else snprintf(b, sizeof b, "%s", when);
	ui_text(ui, ui->font_small, x, r.y + 36, done ? "Copiado" : b, done ? t->accent : t->dim, w);

	if (h && ui->clicked) {
		s.sel = c->n;
		if (ch) copy(c);
		ui->clicked = false;
		ui->dirty = true;
	}
}

static void
draw_list(Ui *ui, Rect a)
{
	const Theme *t = &ui->th;
	static bool held;
	/* franja: título y vaciar */
	char b[64];
	if (*s.q) snprintf(b, sizeof b, "%d DE %d", s.nview, s.n);
	else snprintf(b, sizeof b, "RECIENTES");
	Rect tab = R(a.x + 20, a.y, ui_text_width(ui->font, b) + 24, TABS);
	ui_text_in(ui, ui->font, tab, b, t->accent, 0);
	ui_rect(ui, R(a.x, a.y + TABS - 1, a.w, 1), 0, ui_alpha(t->accent, 0x30));
	ui_rect(ui, R(tab.x, a.y + TABS - 2, tab.w, 2), 0, t->accent);
	if (s.n) {
		bool sure = s.sure && time(NULL) - s.sure < 4;
		const char *l = sure ? "¿Borrar todo?" : "Vaciar";
		int w = ui_text_width(ui->font_small, l) + 46;
		Rect v = R(a.x + a.w - w - 14, a.y + 8, w, TABS - 17);
		bool h = ui_hover(ui, v);
		if (h || sure) ui_rect(ui, v, 6, ui_alpha(t->accent, sure ? 0x60 : 0x28));
		ui_text_in(ui, ui_font(16, 'i'), R(v.x + 8, v.y, 20, v.h), "\U000f0a7a", h || sure ? t->fg : t->accent, 0);
		ui_text_in(ui, ui->font_small, R(v.x + 32, v.y, w - 34, v.h), l, h || sure ? t->fg : t->dim, -1);
		if (h && ui->clicked) {
			ui->clicked = false;
			if (sure) wipe();
			else s.sure = time(NULL);
			ui->dirty = true;
		}
	}

	Rect v = R(a.x + 10, a.y + TABS + 1, a.w - 34, a.h - TABS - 2);
	if (!s.nview) {
		const char *m1 = *s.q ? "Nada con ese texto" : s.on ? "Todavía no has copiado nada" : "El historial está apagado";
		const char *m2 = *s.q ? "" : s.on ? "Lo que copies aparecerá aquí" : "Préndelo en Ajustes > Complementos";
		ui_text_in(ui, ui_font(44, 'i'), R(v.x, v.y + v.h / 2 - 90, v.w, 60), "\U000f0a38", ui_alpha(t->accent, 0x70), 0);
		ui_text_in(ui, ui->font, R(v.x, v.y + v.h / 2 - 20, v.w, 24), m1, t->fg, 0);
		ui_text_in(ui, ui->font_small, R(v.x, v.y + v.h / 2 + 6, v.w, 22), m2, t->dim, 0);
		return;
	}
	int tall = s.nview * (ROW + 1) + 12;
	s.max = MAX(0, tall - v.h);
	if (ui_hover(ui, R(a.x, v.y, a.w, v.h))) s.scroll += (int)(ui->scroll_px * 3.2);
	if (s.keep) {
		int y = 6 + MAX(0, place()) * (ROW + 1);
		if (y - 6 < s.scroll) s.scroll = y - 6;
		if (y + ROW + 6 > s.scroll + v.h) s.scroll = y + ROW + 6 - v.h;
		s.keep = false;
	}
	bar(ui, R(a.x + a.w - 22, v.y + 6, 6, v.h - 12), &s.scroll, s.max, v.h, tall, &held);
	int mx = ui->mx;
	if (!ui_hover(ui, v)) ui->mx = -1000;	/* lo que asoma por los bordes no recibe clics */
	ui_clip(ui, &v);
	for (int i = 0; i < s.nview; i++) {
		int y = v.y + 6 + i * (ROW + 1) - s.scroll;
		if (y + ROW < v.y || y > v.y + v.h) continue;
		if (i) ui_rect(ui, R(v.x + 8, y - 1, v.w - 16, 1), 0, ui_alpha(t->accent, 0x22));
		row(ui, R(v.x, y, v.w, ROW), &s.v[s.view[i]]);
	}
	ui_clip(ui, NULL);
	ui->mx = mx;
}

static void
draw_preview(Ui *ui, Rect a)
{
	const Theme *t = &ui->th;
	static bool held;
	const Clip *c = current();
	ui_rect(ui, a, 0, ui_alpha(t->accent, 0x08));
	ui_text_in(ui, ui->font, R(a.x + 24, a.y, 200, TABS), "VISTA PREVIA", ui_mix(t->bg, t->fg, 0.75), -1);
	if (!c) return;
	char b[128];
	if (c->bytes >= 10240) snprintf(b, sizeof b, "%ld KB", c->bytes / 1024);
	else {
		int chars = 0;
		for (const char *p = c->text; *p; p++) chars += (*p & 0xc0) != 0x80;
		snprintf(b, sizeof b, chars == 1 ? "%d letra" : "%d letras", chars);
	}
	ui_text_in(ui, ui->font_small, R(a.x + a.w - 164, a.y, 140, TABS), b, t->dim, 1);

	Rect box = R(a.x + 20, a.y + TABS + 6, a.w - 40, a.h - TABS - 6 - 96);
	ui_rect(ui, box, 10, ui_alpha(t->bg, 0x80));
	ui_border(ui, box, 10, ui_alpha(t->accent, 0x50));
	Rect v = R(box.x + 16, box.y + 14, box.w - 38, box.h - 14 - 56);
	if (c->kind == T_COLOR) {
		ui_rect(ui, R(v.x, v.y, v.w, 90), 8, c->color);
		v.y += 104;
		v.h -= 104;
	}
	layout(ui, c, v.w);
	int lh = ui->font->height + 3, tall = (s.nln + c->cut) * lh, max = MAX(0, tall - v.h);
	if (ui_hover(ui, box)) {
		if (!s.wrap && (ui->mods & UI_MOD_SHIFT)) s.px = MAX(0, s.px + (int)(ui->scroll_px * 3));
		else s.pscroll += (int)(ui->scroll_px * 3.2);
	}
	bar(ui, R(box.x + box.w - 14, v.y, 6, v.h), &s.pscroll, max, v.h, tall, &held);
	ui_clip(ui, &v);
	for (int i = s.pscroll / lh; i < s.nln && i * lh - s.pscroll < v.h; i++) {
		char l[4096];
		const char *from = c->text + s.ln[i].off;
		int n = MIN(s.ln[i].len, (int)sizeof l - 1);
		while (n < s.ln[i].len && n && (from[n] & 0xc0) == 0x80) n--;
		memcpy(l, from, (size_t)n);
		l[n] = 0;
		ui_text(ui, ui->font, v.x - (s.wrap ? 0 : s.px), v.y + i * lh - s.pscroll, l, t->fg, 0);
	}
	if (c->cut) ui_text(ui, ui->font_small, v.x, v.y + s.nln * lh - s.pscroll, "… sigue; al copiar va completa", t->dim, v.w);
	ui_clip(ui, NULL);

	int by = box.y + box.h - 48, bx = box.x + box.w - 3 * 46 - 6;
	if (icon_button(ui, R(bx, by, 40, 40), just_copied(c) ? "\U000f012c" : "\U000f018f", "Copiar", false)) { copy(c); ui->dirty = true; }
	if (icon_button(ui, R(bx + 46, by, 40, 40), "\U000f03eb", "Editar", false)) act("exec vanta-open editor", c->n);
	if (icon_button(ui, R(bx + 92, by, 40, 40), "\U000f05b6", "Ajustar líneas", s.wrap)) { s.wrap = !s.wrap; s.px = 0; ui->dirty = true; }

	int y = box.y + box.h + 14;
	struct tm tm;
	localtime_r(&c->at, &tm);
	snprintf(b, sizeof b, "%d de %s de %d, %02d:%02d:%02d", tm.tm_mday, months[tm.tm_mon], tm.tm_year + 1900, tm.tm_hour, tm.tm_min, tm.tm_sec);
	uint32_t soft = ui_mix(t->bg, t->fg, 0.8);
	ui_text_in(ui, ui_font(17, 'i'), R(a.x + 24, y, 22, 26), "\U000f0150", t->dim, 0);
	ui_text_in(ui, ui->font, R(a.x + 56, y, a.w - 76, 26), b, soft, -1);
	Rect del = R(a.x + 20, y + 32, 100, 28);
	bool h = ui_hover(ui, del);
	if (h) ui_rect(ui, del, 6, ui_alpha(t->accent, 0x30));
	ui_text_in(ui, ui_font(17, 'i'), R(a.x + 24, del.y, 22, del.h), "\U000f0156", t->accent, 0);
	ui_text_in(ui, ui->font, R(a.x + 56, del.y, 64, del.h), "Borrar", h ? t->fg : soft, -1);
	if (h && ui->clicked) { ui->clicked = false; erase(c->n); ui->dirty = true; }
}

static void
move(int d)
{
	if (!s.nview) return;
	s.sel = s.v[s.view[MAX(0, MIN(place() + d, s.nview - 1))]].n;
	s.keep = true;
}

static void
frame(Ui *ui, void *data)
{
	(void)data;
	const Theme *t = &ui->th;
	const Clip *c = current();
	bool ours = true;
	switch (ui->key) {
	case XKB_KEY_Escape:
		if (!*s.q) { ui_quit(ui); return; }
		*s.q = 0;
		break;
	case XKB_KEY_Return: case XKB_KEY_KP_Enter:
		if (c) { copy(c); ui_quit(ui); return; }
		break;
	case XKB_KEY_Up: move(-1); break;
	case XKB_KEY_Down: move(1); break;
	case XKB_KEY_Page_Up: move(-7); break;
	case XKB_KEY_Page_Down: move(7); break;
	case XKB_KEY_Home: move(-s.nview); break;
	case XKB_KEY_End: move(s.nview); break;
	case XKB_KEY_Delete: if (c) erase(c->n); break;
	case XKB_KEY_Left: s.px = MAX(0, s.px - 60); break;
	case XKB_KEY_Right: if (!s.wrap) s.px += 60; break;
	case XKB_KEY_Tab: break;
	default: ours = false;
	}
	if (ours) { ui->key = 0; ui->text[0] = 0; }

	/* encabezado: de aquí se agarra la ventana */
	struct fcft_font *big = ui_font(21, 'b');
	int tw = ui_text_width(big, "Portapapeles");
	ui_text_in(ui, big, R(24, 0, tw + 30, TOP), "Portapapeles", t->fg, -1);
	ui_text_in(ui, ui_font(23, 'i'), R(24 + tw + 8, 0, 28, TOP), "\U000f0a38", t->accent, 0);
	Rect x = R(ui->w - 24 - 30, (TOP - 30) / 2, 30, 30), q = R(24 + tw + 58, (TOP - 38) / 2, x.x - 24 - (24 + tw + 58), 38);
	bool xh = ui_hover(ui, x);
	if (xh) ui_rect(ui, x, 6, ui_alpha(t->accent, 0x44));
	ui_text_in(ui, ui->font_icon, x, "\U000f0156", xh ? t->fg : t->dim, 0);
	if (xh && ui->clicked) { ui_quit(ui); return; }
	if (!xh && !ui_hover(ui, q)) ui_move_handle(ui, R(0, 0, ui->w, TOP));

	/* escribir siempre busca */
	ui_border(ui, q, 8, ui_alpha(t->accent, 0x70));
	ui_text_in(ui, ui_font(18, 'i'), R(q.x + 10, q.y, 26, q.h), "\U000f0349", t->accent, 0);
	Rect in = R(q.x + 46, q.y, q.w - 56, q.h);
	if (ui->text[0] && !(ui->mods & (UI_MOD_CTRL | UI_MOD_ALT | UI_MOD_SUPER)) && strlen(s.q) + strlen(ui->text) < sizeof s.q) strcat(s.q, ui->text);
	size_t l = strlen(s.q);
	if (ui->key == XKB_KEY_BackSpace && l) {
		while (l && (s.q[l - 1] & 0xc0) == 0x80) l--;
		s.q[l ? l - 1 : 0] = 0;
		if (ui->mods & UI_MOD_CTRL) *s.q = 0;
	}
	const char *tail = s.q;
	while (ui_text_width(ui->font, tail) > in.w - 6 && *tail) tail += utf8_len(tail);
	int cw = ui_text_width(ui->font, tail);
	ui_text_in(ui, ui->font, in, *s.q ? tail : "Buscar en lo copiado…", *s.q ? t->fg : t->dim, -1);
	ui_rect(ui, R(in.x + (*s.q ? cw + 1 : -4), q.y + 10, 2, q.h - 20), 1, t->accent);
	if (strcmp(s.q, s.seen)) {
		memcpy(s.seen, s.q, sizeof s.seen);
		s.sel = -1;		/* la primera que coincida */
		filter();
	}
	ui_rect(ui, R(0, TOP, ui->w, 1), 0, ui_alpha(t->accent, 0x40));

	Rect a = R(1, TOP + 1, ui->w - 2, ui->h - TOP - FOOT - 2);
	int lw = s.preview ? LIST_W : a.w;
	/* esconder o sacar la vista previa: va encima, así que primero se mira si es para él */
	Rect sw = R(a.x + lw - (s.preview ? 14 : 34), a.y + a.h / 2 - 15, 28, 30);
	bool h = ui_hover(ui, sw), hit = h && ui->clicked;
	if (h) ui->clicked = ui->pressed = false;
	draw_list(ui, R(a.x, a.y, lw, a.h));
	if (s.preview) {
		draw_preview(ui, R(a.x + lw + 1, a.y, a.w - lw - 1, a.h));
		ui_rect(ui, R(a.x + lw, a.y, 1, a.h), 0, ui_alpha(t->accent, 0x40));
	}
	ui_rect(ui, sw, 7, h ? ui_mix(t->bg, t->accent, 0.45) : t->bg | 0xff);
	ui_border(ui, sw, 7, ui_alpha(t->accent, 0xb0));
	ui_text_in(ui, ui_font(16, 'i'), sw, s.preview ? "\U000f0142" : "\U000f0141", h ? t->fg : t->accent, 0);
	if (hit) { s.preview = !s.preview; ui->dirty = true; }

	Rect f = R(24, ui->h - FOOT, ui->w - 48, FOOT);
	ui_rect(ui, R(1, f.y, ui->w - 2, 1), 0, ui_alpha(t->accent, 0x40));
	ui_text_in(ui, ui->font_small, f, "Enter: copiar y cerrar  ·  Supr: borrar  ·  flechas: moverse", t->dim, -1);
	char b[64];
	snprintf(b, sizeof b, s.n == 1 ? "%d copia guardada" : "%d copias guardadas", s.n);
	ui_text_in(ui, ui->font_small, f, b, t->dim, 1);
}

static int
idle(Ui *ui, void *data)
{
	(void)data;
	static time_t last;
	time_t now = time(NULL);
	if (now == last) return 1000;
	last = now;
	struct stat st;
	struct timespec was = s.m_dir;
	s.m_dir = stat(s.dir, &st) ? (struct timespec){ 0, 0 } : st.st_mtim;
	/* el editor puede escribir sin que cambie la carpeta: la elegida se mira siempre */
	const Clip *c = current();
	char p[640];
	if (c) snprintf(p, sizeof p, "%s/%ld", s.dir, c->n);
	bool edit = c && (stat(p, &st) || st.st_mtime != c->at || st.st_mtim.tv_nsec != c->nsec);
	if ((edit || was.tv_sec != s.m_dir.tv_sec || was.tv_nsec != s.m_dir.tv_nsec) && load()) ui->dirty = true;
	if (s.copied_at && now - s.copied_at >= 2) { s.copied_at = 0; ui->dirty = true; }
	if (s.sure && now - s.sure >= 4) { s.sure = 0; ui->dirty = true; }
	if (now % 60 == 0) ui->dirty = true;	/* "hace 5 min" */
	return 1000;
}

int
main(void)
{
	if (ui_toggle_instance("vanta-clipboard")) return 0;
	conf_load();
	const char *x = getenv("XDG_CACHE_HOME"), *h = getenv("HOME");
	snprintf(s.dir, sizeof s.dir, "%s%s/vanta/clip", x && *x ? x : h ? h : "", x && *x ? "" : "/.cache");
	s.on = conf_get_int("CLIP_HISTORY", 1);
	load();
	Ui ui;
	UiAnchor at = { .x = -1, .movable = true };
	if (ui_init_at(&ui, "vanta-clipboard", WIN_W, WIN_H, &at) < 0) return 1;
	ui_run(&ui, frame, idle, NULL);
	ui_finish(&ui);
	return 0;
}
