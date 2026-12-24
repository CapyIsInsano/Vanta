/* vanta-calc: calculadora con botones, modo científico e historial.
 * Todo se puede hacer también con el teclado. Las cuentas las resuelve calc.c, el
 * mismo del lanzador. El historial vive en ~/.cache/vanta/calc, una cuenta por línea. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "calc.h"
#include "ui.h"

#define TOP 56
#define PAD 20
#define KEY_W 74
#define KEY_H 56
#define GAP 8
#define SCI_W 66
#define SCREEN_H 124
#define HIST_W 262
#define COLS_W (4 * KEY_W + 3 * GAP)
#define SCI_COLS (4 * SCI_W + 3 * GAP + 18)
#define WIN_H (TOP + SCREEN_H + 16 + 5 * KEY_H + 4 * GAP + PAD)
#define MAXHIST 100

typedef struct { char *expr, *res; } Past;

static struct {
	char q[512], res[64];	/* lo escrito y lo que va dando */
	int at;			/* cursor, en bytes */
	bool ok, op;
	bool fresh;		/* acabas de dar "=": un número empieza otra cuenta */
	bool bad;		/* "=" con algo a medias */
	char last[560];		/* la cuenta que dio este resultado */
	bool sci, deg, second;
	double ans;		/* lo último que mostró "=" */

	Past h[MAXHIST];	/* el 0 es el más viejo */
	int nh, recall, scroll;
	char path[600];
	int copied;		/* fila del historial; -2 = el resultado */
	time_t copied_at, sure;
} s = { .recall = -1, .copied = -1 };

/* ------------------------------------------------------------------ */
/* historial                                                           */

static void
past_add(const char *e, const char *r)
{
	Past p = { strdup(e), strdup(r) };
	if (!p.expr || !p.res) { free(p.expr); free(p.res); return; }
	if (s.nh == MAXHIST) {
		free(s.h[0].expr);
		free(s.h[0].res);
		memmove(s.h, s.h + 1, (MAXHIST - 1) * sizeof *s.h);
		s.nh--;
	}
	s.h[s.nh++] = p;
}

static void
past_load(void)
{
	FILE *f = fopen(s.path, "r");
	char l[1200];
	while (f && fgets(l, sizeof l, f)) {
		l[strcspn(l, "\n")] = 0;
		char *t = strchr(l, '\t');
		if (!t) continue;
		*t = 0;
		past_add(l, t + 1);
	}
	if (f) fclose(f);
}

static void
past_save(void)
{
	char tmp[620];
	snprintf(tmp, sizeof tmp, "%s.new", s.path);
	FILE *f = fopen(tmp, "w");
	if (!f) return;
	for (int i = 0; i < s.nh; i++) fprintf(f, "%s\t%s\n", s.h[i].expr, s.h[i].res);
	if (fclose(f) || rename(tmp, s.path)) unlink(tmp);
}

static void
past_clear(void)
{
	for (int i = 0; i < s.nh; i++) { free(s.h[i].expr); free(s.h[i].res); }
	s.nh = s.scroll = 0;
	s.recall = -1;
	s.ans = 0;
	unlink(s.path);
}

/* ------------------------------------------------------------------ */
/* la cuenta                                                           */

static void
solve(void)
{
	CalcOpt o = { .deg = s.deg, .ans = s.ans };
	s.op = false;
	*s.res = 0;
	s.ok = *s.q && calc(s.q, s.res, sizeof s.res, &s.op, &o);
	s.bad = false;
}

static void
set(const char *t)
{
	snprintf(s.q, sizeof s.q, "%s", t);
	s.at = (int)strlen(s.q);
	solve();
}

static bool
starts_op(const char *t)
{
	static const char *const ops[] = { "+", "-", "−", "×", "÷", "*", "/", "^", "%", "!", " mod", "E" };
	for (size_t i = 0; i < sizeof ops / sizeof *ops; i++) if (!strncmp(t, ops[i], strlen(ops[i]))) return true;
	return false;
}

static void
put(const char *t)
{
	size_t tl = strlen(t);
	if (s.fresh && ((tl > 1 && t[tl - 1] == '(') || !strcmp(t, "1÷"))) {
		/* una función tras "=" se le aplica al resultado: √(232) */
		char b[sizeof s.q];
		snprintf(b, sizeof b, "%s%s%s", t, s.q, t[tl - 1] == '(' ? ")" : "");
		s.fresh = false;
		*s.last = 0;
		set(b);
		return;
	}
	if (s.fresh) {
		/* tras "=": un signo sigue con el resultado, lo demás empieza de cero */
		if (!starts_op(t) || strspn(s.q, "-0123456789.e+") != strlen(s.q)) { *s.q = 0; s.at = 0; }
		else if (*s.q == '-' && (*t == '^' || *t == '!' || !strncmp(t, "**", 2))) {
			/* -5^2 es -25: la potencia o el factorial van sobre todo el resultado */
			char b[sizeof s.q];
			snprintf(b, sizeof b, "(%.*s)", (int)sizeof b - 3, s.q);
			memcpy(s.q, b, sizeof s.q);
			s.at = (int)strlen(s.q);
		}
		s.fresh = false;
		*s.last = 0;
	}
	size_t l = strlen(s.q), n = strlen(t);
	if (l + n >= sizeof s.q) return;
	memmove(s.q + s.at + n, s.q + s.at, l - (size_t)s.at + 1);
	memcpy(s.q + s.at, t, n);
	s.at += (int)n;
	s.recall = -1;
	solve();
}

/* lo que hay antes del cursor y se borra o se salta de una vez: una letra o "sin(" entero */
static int
back(int at)
{
	static const char *const whole[] = { "asin(", "acos(", "atan(", "sin(", "cos(", "tan(", "log(", "ln(", "abs(", " mod ", "Ans", "√(", "∛(" };
	for (size_t i = 0; i < sizeof whole / sizeof *whole; i++) {
		int n = (int)strlen(whole[i]);
		if (at >= n && !strncmp(s.q + at - n, whole[i], (size_t)n)) return n;
	}
	int n = 0;
	while (n < at && (s.q[at - ++n] & 0xc0) == 0x80) ;
	return n;
}

static int
forth(int at)
{
	for (int e = at + 1; s.q[at] && e <= (int)strlen(s.q); e++) if (e - back(e) == at) return e - at;
	return 0;
}

static void
del(int from, int n)
{
	if (n <= 0) return;
	memmove(s.q + from, s.q + from + n, strlen(s.q + from + n) + 1);
	s.at = from;
	s.fresh = false;
	*s.last = 0;
	solve();
}

static void
clear(void)
{
	*s.q = *s.last = 0;
	s.at = 0;
	s.fresh = false;
	s.recall = -1;
	solve();
}

static void
equals(void)
{
	if (!*s.q || s.fresh) return;
	if (!s.ok) { s.bad = true; return; }
	if (!s.op) {
		s.ans = strtod(s.res, NULL);
		if (*s.q == '(' && *s.res == '-') set(s.res);	/* "(-5)": para seguir con él */
		s.fresh = true;
		return;
	}
	/* los paréntesis que faltan se cierran para que el historial se lea bien */
	int open = 0;
	for (const char *p = s.q; *p; p++) open += *p == '(' ? 1 : *p == ')' ? -1 : 0;
	while (open-- > 0 && strlen(s.q) + 1 < sizeof s.q) strcat(s.q, ")");
	char r[64];
	memcpy(r, s.res, sizeof r);
	past_add(s.q, r);
	past_save();
	s.ans = strtod(r, NULL);
	snprintf(s.last, sizeof s.last, "%s =", s.q);
	set(r);
	s.fresh = true;
	s.scroll = 0;
	s.recall = -1;
}

/* abre o cierra, según lo que ya hay antes del cursor */
static void
paren(void)
{
	int open = 0;
	for (int i = 0; i < s.at; i++) open += s.q[i] == '(' ? 1 : s.q[i] == ')' ? -1 : 0;
	char p = s.at ? s.q[s.at - 1] : 0;
	bool done = (p >= '0' && p <= '9') || p == ')' || p == '%' || p == '!' || p == 'e' || p == '.' || (unsigned char)p == 0x80;	/* …π */
	put(open > 0 && done && !s.fresh ? ")" : "(");
}

static void
copy(const char *t, int who)
{
	char q[700], c[760];
	ui_shq(q, sizeof q, t);
	snprintf(c, sizeof c, "printf %%s %s | wl-copy", q);
	ui_spawn(c);
	s.copied = who;
	s.copied_at = time(NULL);
}

static void
paste(void)
{
	char b[300], o[300];
	size_t n = 0;
	ui_run_cmd("wl-paste -n 2>/dev/null | head -c 200", b, sizeof b);
	ui_utf8_copy(b, sizeof b, b, false);	/* head cuenta bytes */
	for (char *p = b; *p; p++) if ((unsigned char)*p >= 0x20) o[n++] = *p;
	o[n] = 0;
	if (n) put(o);
}

static void
recall(int d)
{
	int i = s.recall < 0 ? (d < 0 ? s.nh - 1 : -1) : s.recall + d;
	if (i < 0 || i >= s.nh) { if (d > 0 && s.recall >= 0) clear(); return; }
	s.fresh = false;
	*s.last = 0;
	set(s.h[i].expr);
	s.recall = i;
}

static void
keep(const char *k, bool v)
{
	conf_set(k, v ? "1" : "0");
}

static int win_w(void) { return 2 * PAD + COLS_W + (s.sci ? SCI_COLS : 0) + HIST_W + 1; }

static void
toggle_sci(Ui *ui)
{
	s.sci = !s.sci;
	keep("CALC_SCIENTIFIC", s.sci);
	ui_resize(ui, win_w(), WIN_H);
	ui->dirty = true;
}

static void
keys(Ui *ui)
{
	bool ctrl = ui->mods & UI_MOD_CTRL;
	const char *t = ui->text;
	switch (ui->key) {
	case 0: return;
	case XKB_KEY_Escape: if (*s.q) clear(); else ui_quit(ui); return;
	case XKB_KEY_Return: case XKB_KEY_KP_Enter: case XKB_KEY_equal: equals(); return;
	case XKB_KEY_BackSpace:
		if (s.fresh || ctrl) { clear(); return; }
		{ int n = back(s.at); del(s.at - n, n); }
		return;
	case XKB_KEY_Delete: del(s.at, forth(s.at)); return;
	case XKB_KEY_Left: s.fresh = false; s.at -= back(s.at); return;
	case XKB_KEY_Right: s.fresh = false; s.at += forth(s.at); return;
	case XKB_KEY_Home: s.fresh = false; s.at = 0; return;
	case XKB_KEY_End: s.fresh = false; s.at = (int)strlen(s.q); return;
	case XKB_KEY_Up: recall(-1); return;
	case XKB_KEY_Down: recall(1); return;
	case XKB_KEY_Tab: toggle_sci(ui); return;
	}
	if (ctrl) {
		if (ui->key == XKB_KEY_c && s.ok) copy(s.res, -2);
		if (ui->key == XKB_KEY_v) paste();
		if (ui->key == XKB_KEY_l) past_clear();
		return;
	}
	if (!*t || (ui->mods & (UI_MOD_ALT | UI_MOD_SUPER))) return;
	put(!strcmp(t, "*") ? "×" : !strcmp(t, "/") ? "÷" : !strcmp(t, ",") ? "." : t);
}

/* ------------------------------------------------------------------ */
/* pintar                                                              */

enum { NUM, OPER, FUNC, EQ, LIT };

static bool
key(Ui *ui, Rect r, const char *label, int kind)
{
	const Theme *t = &ui->th;
	bool h = ui_hover(ui, r), down = h && ui->mdown;
	uint32_t bg = kind == EQ ? t->accent : ui_alpha(t->accent, kind == NUM ? 0x0e : kind == LIT ? 0x58 : kind == OPER ? 0x34 : 0x1c);
	ui_rect(ui, r, 10, bg);
	if (h) ui_rect(ui, r, 10, ui_alpha(kind == EQ ? t->fg : t->accent, down ? 0x50 : 0x28));
	ui_border(ui, r, 10, ui_alpha(t->accent, h ? 0xb0 : 0x30));
	bool icon = (unsigned char)*label == 0xf3;	/* los de Nerd Font que usamos empiezan así */
	struct fcft_font *f = icon ? ui_font(22, 'i') : kind == FUNC || kind == LIT ? ui_font(16, 'n') : ui_font(21, kind == NUM ? 'n' : 'b');
	ui_text_in(ui, f, r, label, kind == EQ ? t->accent_fg : kind == OPER ? (h ? t->fg : t->accent) : t->fg, 0);
	return h && ui->clicked;
}

static void
screen(Ui *ui, Rect r)
{
	const Theme *t = &ui->th;
	ui_rect(ui, r, 12, ui_alpha(t->bg, 0xa0));
	ui_border(ui, r, 12, ui_alpha(t->accent, s.bad ? 0xff : 0x50));
	Rect in = R(r.x + 18, r.y, r.w - 36, r.h);
	ui_text_in(ui, ui->font_small, R(in.x, r.y + 8, in.w, 20), *s.last ? s.last : s.sci ? (s.deg ? "grados" : "radianes") : "", t->dim, *s.last ? 1 : -1);

	/* la cuenta, a la derecha; si no cabe se ve el trozo donde está el cursor */
	struct fcft_font *f = ui_font(26, s.fresh ? 'b' : 'n');
	char left[512];
	snprintf(left, sizeof left, "%.*s", s.at, s.q);
	int lw = ui_text_width(f, left), rw = ui_text_width(f, s.q + s.at);
	int x = in.x + in.w - 2 - rw;				/* dónde queda el cursor */
	if (x - lw < in.x) x = MIN(in.x + in.w - 2, MAX(x, MIN(in.x + lw, in.x + in.w * 2 / 3)));
	ui_clip(ui, &in);
	int y = r.y + 36;
	if (!*s.q) ui_text(ui, f, in.x + in.w - 2 - ui_text_width(f, "0"), y, "0", ui_alpha(t->fg, 0x60), 0);
	else {
		ui_text(ui, f, x - lw, y, left, s.fresh ? t->accent : t->fg, 0);
		ui_text(ui, f, x, y, s.q + s.at, s.fresh ? t->accent : t->fg, 0);
	}
	if (!s.fresh) ui_rect(ui, R(x, y + 2, 2, f->height - 4), 1, t->accent);
	ui_clip(ui, NULL);

	/* lo que va dando */
	Rect sub = R(in.x, r.y + r.h - 42, in.w, 32);
	bool done = s.copied == -2 && time(NULL) - s.copied_at < 2, h = s.ok && ui_hover(ui, sub);
	char b[96] = "";
	if (done) snprintf(b, sizeof b, "Copiado");
	else if (s.bad) snprintf(b, sizeof b, "%s", *s.res ? s.res : "Falta algo en la cuenta");
	else if (s.fresh && h) snprintf(b, sizeof b, "Clic para copiar");
	else if (s.ok && s.op && !s.fresh) snprintf(b, sizeof b, "= %s", s.res);
	ui_text_in(ui, ui_font(18, 'n'), sub, b, done || s.bad ? t->accent : h ? t->fg : t->dim, 1);
	if (h && ui->clicked) { copy(s.res, -2); ui->dirty = true; }
}

static void
history(Ui *ui, Rect a)
{
	const Theme *t = &ui->th;
	ui_rect(ui, a, 0, ui_alpha(t->accent, 0x08));
	ui_rect(ui, R(a.x, a.y, 1, a.h), 0, ui_alpha(t->accent, 0x40));
	ui_text_in(ui, ui->font, R(a.x + 18, a.y, 140, 42), "HISTORIAL", t->accent, -1);
	if (!s.nh) {
		ui_text_in(ui, ui_font(38, 'i'), R(a.x, a.y + a.h / 2 - 70, a.w, 50), "\U000f02da", ui_alpha(t->accent, 0x60), 0);
		ui_text_in(ui, ui->font_small, R(a.x, a.y + a.h / 2 - 10, a.w, 22), "Aquí se guardan tus cuentas", t->dim, 0);
		return;
	}
	bool sure = s.sure && time(NULL) - s.sure < 4;
	const char *l = sure ? "¿Borrar todo?" : "";
	int w = 34 + (sure ? ui_text_width(ui->font_small, l) + 14 : 0);
	Rect d = R(a.x + a.w - w - 12, a.y + 6, w, 30);
	bool dh = ui_hover(ui, d);
	if (dh || sure) ui_rect(ui, d, 7, ui_alpha(t->accent, sure ? 0x60 : 0x34));
	ui_text_in(ui, ui_font(17, 'i'), R(d.x, d.y, 34, d.h), "\U000f0a7a", dh || sure ? t->fg : t->accent, 0);
	if (sure) ui_text_in(ui, ui->font_small, R(d.x + 32, d.y, w - 34, d.h), l, t->fg, -1);
	if (dh && ui->clicked) {
		ui->clicked = false;
		if (sure) { past_clear(); s.sure = 0; }
		else s.sure = time(NULL);
		ui->dirty = true;
		if (!s.nh) return;
	}

	Rect v = R(a.x + 8, a.y + 44, a.w - 16, a.h - 52);
	int rh = 58, tall = s.nh * rh, max = MAX(0, tall - v.h);
	if (ui_hover(ui, a)) s.scroll += (int)(ui->scroll_px * 3);
	s.scroll = MAX(0, MIN(s.scroll, max));
	int mx = ui->mx;
	if (!ui_hover(ui, v)) ui->mx = -1000;
	ui_clip(ui, &v);
	for (int k = 0; k < s.nh; k++) {
		int i = s.nh - 1 - k;		/* lo último, arriba */
		Rect r = R(v.x, v.y + k * rh - s.scroll, v.w - (max ? 8 : 0), rh - 4);
		if (r.y + r.h < v.y || r.y > v.y + v.h) continue;
		bool h = ui_hover(ui, r), done = s.copied == i && time(NULL) - s.copied_at < 2;
		Rect c = R(r.x + 6, r.y + 24, 26, 26);
		bool ch = h && ui_hover(ui, c);
		if (h) ui_rect(ui, r, 8, ui_alpha(t->accent, 0x1e));
		else if (k) ui_rect(ui, R(r.x + 8, r.y - 2, r.w - 16, 1), 0, ui_alpha(t->accent, 0x20));
		ui_text_in(ui, ui->font_small, R(r.x + 10, r.y + 6, r.w - 20, 20), s.h[i].expr, h && ui->my < r.y + 26 ? t->fg : t->dim, 1);
		ui_text_in(ui, ui_font(18, 'b'), R(r.x + 38, r.y + 26, r.w - 48, 24), s.h[i].res, h && !ch && ui->my >= r.y + 26 ? t->accent : t->fg, 1);
		if (h || done) {
			if (ch) ui_rect(ui, c, 6, ui_alpha(t->accent, 0x50));
			ui_text_in(ui, ui_font(15, 'i'), c, done ? "\U000f012c" : "\U000f018f", ch ? t->fg : t->accent, 0);
		}
		if (h && ui->clicked) {
			ui->clicked = false;
			ui->dirty = true;
			if (ch) copy(s.h[i].res, i);
			else if (ui->my < r.y + 26) { s.fresh = false; *s.last = 0; set(s.h[i].expr); }	/* la cuenta: a corregirla */
			else {	/* el resultado: a usarlo; un negativo va entre paréntesis (-5^2 es -25) */
				char b[80];
				snprintf(b, sizeof b, *s.h[i].res == '-' ? "(%s)" : "%s", s.h[i].res);
				put(b);
			}
		}
	}
	ui_clip(ui, NULL);
	ui->mx = mx;
	if (max) {
		static bool held;
		Rect tr = R(a.x + a.w - 10, v.y, 4, v.h);
		int bh = MAX(24, v.h * v.h / tall);
		if (ui->pressed && ui_hover(ui, R(tr.x - 4, tr.y, 14, tr.h))) held = true;
		if (!ui->mdown) held = false;
		if (held) { s.scroll = MAX(0, MIN((ui->my - tr.y - bh / 2) * max / MAX(1, tr.h - bh), max)); }
		ui_rect(ui, tr, 2, ui_alpha(t->accent, 0x1c));
		ui_rect(ui, R(tr.x, tr.y + (tr.h - bh) * s.scroll / max, tr.w, bh), 2, ui_alpha(t->accent, 0xa0));
	}
}

static void
frame(Ui *ui, void *data)
{
	(void)data;
	const Theme *t = &ui->th;
	keys(ui);
	if (!ui->running) return;

	/* encabezado: de aquí se agarra la ventana */
	ui_text_in(ui, ui_font(22, 'i'), R(PAD, 0, 26, TOP), "\U000f0a9a", t->accent, 0);
	ui_text_in(ui, ui_font(18, 'b'), R(PAD + 36, 0, 160, TOP), "Calculadora", t->fg, -1);
	Rect x = R(ui->w - PAD - 26, (TOP - 30) / 2, 30, 30);
	const char *ml = s.sci ? "Básica" : "Científica";
	Rect md = R(x.x - 132, (TOP - 30) / 2, 118, 30);
	bool xh = ui_hover(ui, x), mh = ui_hover(ui, md);
	if (xh) ui_rect(ui, x, 6, ui_alpha(t->accent, 0x44));
	ui_text_in(ui, ui->font_icon, x, "\U000f0156", xh ? t->fg : t->dim, 0);
	ui_rect(ui, md, 8, ui_alpha(t->accent, mh ? 0x48 : 0x1c));
	ui_border(ui, md, 8, ui_alpha(t->accent, 0x60));
	ui_text_in(ui, ui_font(17, 'i'), R(md.x + 8, md.y, 24, md.h), s.sci ? "\U000f00ec" : "\U000f0871", t->accent, 0);
	ui_text_in(ui, ui->font_small, R(md.x + 34, md.y, md.w - 38, md.h), ml, t->fg, -1);
	if (xh && ui->clicked) { ui_quit(ui); return; }
	if (mh && ui->clicked) { ui->clicked = false; toggle_sci(ui); }
	if (!xh && !mh) ui_move_handle(ui, R(0, 0, ui->w, TOP));
	ui_rect(ui, R(0, TOP - 1, ui->w, 1), 0, ui_alpha(t->accent, 0x40));

	Rect hist = R(ui->w - HIST_W - 1, TOP, HIST_W, ui->h - TOP - 1);
	int left = hist.x - PAD;
	screen(ui, R(PAD, TOP + 12, left - PAD, SCREEN_H - 8));
	int y0 = TOP + SCREEN_H + 16, x0 = left - COLS_W;

	static const struct { const char *l, *put; int kind; } num[20] = {
		{ "C", NULL, OPER }, { "\U000f0b5c", NULL, OPER }, { "%", "%", OPER }, { "÷", "÷", OPER },
		{ "7", "7", NUM }, { "8", "8", NUM }, { "9", "9", NUM }, { "×", "×", OPER },
		{ "4", "4", NUM }, { "5", "5", NUM }, { "6", "6", NUM }, { "−", "−", OPER },
		{ "1", "1", NUM }, { "2", "2", NUM }, { "3", "3", NUM }, { "+", "+", OPER },
		{ "( )", NULL, NUM }, { "0", "0", NUM }, { ".", ".", NUM }, { "=", NULL, EQ },
	};
	for (int i = 0; i < 20; i++) {
		Rect r = R(x0 + i % 4 * (KEY_W + GAP), y0 + i / 4 * (KEY_H + GAP), KEY_W, KEY_H);
		if (!key(ui, r, num[i].l, num[i].kind)) continue;
		ui->dirty = true;
		if (num[i].put) put(num[i].put);
		else if (i == 0) clear();
		else if (i == 1) { if (s.fresh) clear(); else { int n = back(s.at); del(s.at - n, n); } }
		else if (i == 16) paren();
		else equals();
	}

	/* l2, p2: con la tecla 2ª */
	static const struct { const char *l, *put, *l2, *p2; } fn[20] = {
		{ "2ª", NULL, NULL, NULL }, { "deg", NULL, NULL, NULL }, { "Ans", "Ans", NULL, NULL }, { "n!", "!", NULL, NULL },
		{ "sin", "sin(", "asin", "asin(" }, { "cos", "cos(", "acos", "acos(" }, { "tan", "tan(", "atan", "atan(" }, { "π", "π", NULL, NULL },
		{ "ln", "ln(", "eˣ", "e^(" }, { "log", "log(", "10ˣ", "10^(" }, { "√", "√(", "∛", "∛(" }, { "e", "e", NULL, NULL },
		{ "x²", "^2", "x³", "^3" }, { "xʸ", "^", "ʸ√x", "^(1÷" }, { "1/x", "1÷", "x⁻¹", "^(−1)" }, { "|x|", "abs(", NULL, NULL },
		{ "(", "(", NULL, NULL }, { ")", ")", NULL, NULL }, { "EXP", "E", NULL, NULL }, { "mod", " mod ", NULL, NULL },
	};
	for (int i = 0; s.sci && i < 20; i++) {
		Rect r = R(PAD + i % 4 * (SCI_W + GAP), y0 + i / 4 * (KEY_H + GAP), SCI_W, KEY_H);
		bool two = s.second && fn[i].l2;
		const char *l = i == 1 ? (s.deg ? "DEG" : "RAD") : two ? fn[i].l2 : fn[i].l;
		if (!key(ui, r, l, i == 0 && s.second ? LIT : FUNC)) continue;
		ui->dirty = true;
		if (i == 0) { s.second = !s.second; continue; }
		if (i == 1) { s.deg = !s.deg; keep("CALC_DEG", s.deg); if (!s.fresh) solve(); continue; }
		put(two ? fn[i].p2 : fn[i].put);
		s.second = false;
	}
	history(ui, hist);
}

static int
idle(Ui *ui, void *data)
{
	(void)data;
	time_t now = time(NULL);
	bool wait = false;
	if (s.copied_at) {
		if (now - s.copied_at >= 2) { s.copied_at = 0; s.copied = -1; ui->dirty = true; }
		wait = true;
	}
	if (s.sure) {
		if (now - s.sure >= 4) { s.sure = 0; ui->dirty = true; }
		wait = true;
	}
	return ui->dirty ? 0 : wait ? 500 : -1;
}

int
main(void)
{
	if (ui_toggle_instance("vanta-calc")) return 0;
	conf_load();
	const char *x = getenv("XDG_CACHE_HOME"), *h = getenv("HOME");
	char dir[512];
	snprintf(dir, sizeof dir, "%s%s", x && *x ? x : h ? h : "", x && *x ? "" : "/.cache");
	mkdir(dir, 0755);
	snprintf(dir + strlen(dir), sizeof dir - strlen(dir), "/vanta");
	mkdir(dir, 0755);
	snprintf(s.path, sizeof s.path, "%s/calc", dir);
	past_load();
	s.ans = s.nh ? strtod(s.h[s.nh - 1].res, NULL) : 0;
	s.sci = conf_get_int("CALC_SCIENTIFIC", 0);
	s.deg = conf_get_int("CALC_DEG", 1);
	Ui ui;
	UiAnchor at = { .x = -1, .movable = true };
	if (ui_init_at(&ui, "vanta-calc", win_w(), WIN_H, &at) < 0) return 1;
	ui_run(&ui, frame, idle, NULL);
	ui_finish(&ui);
	return 0;
}
