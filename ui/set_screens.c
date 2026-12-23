/* vanta-settings: pestaña Pantallas (wlr-randr y perfiles) */
#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/param.h>
#include <time.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon.h>

#include "set.h"

static const char *transforms[] = { "normal", "90", "180", "270" };
static const char *transform_names[] = { "Normal", "90°", "180°", "270°" };

void
load_outputs(void)
{
	s.nout = 0;
	char *buf = malloc(65536);
	if (!buf) return;
	if (ui_run_cmd("wlr-randr 2>/dev/null", buf, 65536) != 0 || !*buf) { free(buf); return; }
	Output *o = NULL;
	bool in_modes = false;
	for (char *line = strtok(buf, "\n"); line; line = strtok(NULL, "\n")) {
		if (line[0] != ' ') {
			/* el nombre acaba en órdenes y en monitors.sh: si es raro, se ignora
			 * la salida entera (o = NULL salta sus líneas) */
			char name[64] = "";
			o = NULL;
			in_modes = false;
			sscanf(line, "%63s", name);
			if (!*name || strlen(name) >= sizeof s.out[0].name || name[strspn(name, OUTPUT_CHARS)]) continue;
			if (s.nout >= MAX_OUT) break;
			o = &s.out[s.nout++];
			memset(o, 0, sizeof *o);
			o->scale100 = 100;
			strcpy(o->x, "0"); strcpy(o->y, "0");
			strcpy(o->name, name);
			char *q = strchr(line, '"');
			if (q) {
				snprintf(o->desc, sizeof o->desc, "%s", q + 1);
				o->desc[strcspn(o->desc, "\"")] = 0;
				ui_utf8_copy(o->desc, sizeof o->desc, o->desc, false);
			}
			continue;
		}
		if (!o) continue;
		char *p = line;
		while (*p == ' ') p++;
		if (!strncmp(p, "Enabled:", 8)) { o->enabled = strstr(p, "yes") != NULL; in_modes = false; }
		else if (!strncmp(p, "Modes:", 6)) in_modes = true;
		else if (!strncmp(p, "Position:", 9)) { in_modes = false; sscanf(p + 9, " %7[^,],%7s", o->x, o->y); }
		else if (!strncmp(p, "Scale:", 6)) { in_modes = false; o->scale100 = (int)(atof(p + 6) * 100 + 0.5); }
		else if (!strncmp(p, "Transform:", 10)) {
			in_modes = false;
			for (int i = 0; i < 4; i++) if (strstr(p + 10, transforms[i])) o->transform = i;
		} else if (in_modes && isdigit((unsigned char)*p) && o->nmodes < MAX_MODES) {
			int w, h; double hz;
			if (sscanf(p, "%dx%d px, %lf Hz", &w, &h, &hz) == 3) {
				snprintf(o->modes[o->nmodes], 40, "%dx%d@%.3f", w, h, hz);
				if (strstr(p, "current")) o->mode = o->nmodes;
				o->nmodes++;
			}
		} else if (*p && !in_modes) {
			/* other properties */
		}
	}
	free(buf);
}

void
load_profile(void)
{
	s.has_profile = system("vanta-monitors status >/dev/null 2>&1") == 0;
}

#define SCR_SECS 15

long
mono(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec;
}

/* s.out -> orden de wlr-randr */
static void
outputs_cmd(char *cmd, size_t cap)
{
	snprintf(cmd, cap, "wlr-randr");
	for (int i = 0; i < s.nout; i++) {
		Output *o = &s.out[i];
		char part[256];
		if (!o->enabled) {
			snprintf(part, sizeof part, " --output %s --off", o->name);
		} else {
			snprintf(part, sizeof part, " --output %s --on --mode %sHz --pos %d,%d --scale %.2f --transform %s",
				 o->name, o->nmodes ? o->modes[o->mode] : "", atoi(o->x), atoi(o->y), o->scale100 / 100.0, transforms[o->transform]);
			if (!o->nmodes) { char *m = strstr(part, " --mode Hz"); if (m) memmove(m, m + 10, strlen(m + 10) + 1); }
		}
		strncat(cmd, part, cap - strlen(cmd) - 1);
	}
}

/* Aplica y pregunta. Si la pantalla se queda en negro nadie contesta, y a los
 * SCR_SECS segundos vuelve sola a como estaba. */
static void
apply_outputs(Ui *ui)
{
	static Output want[MAX_OUT];
	int on = 0, n = s.nout;
	for (int i = 0; i < s.nout; i++) on += s.out[i].enabled;
	if (!on) { toast("Deja al menos una pantalla encendida%s", ""); return; }	/* si no, te quedas a oscuras */
	outputs_cmd(s.scr_keep, sizeof s.scr_keep);
	memcpy(want, s.out, sizeof want);
	load_outputs();		/* cómo está ahora de verdad */
	bool ok = s.nout > 0;
	if (ok) outputs_cmd(s.scr_back, sizeof s.scr_back);
	memcpy(s.out, want, sizeof want);	/* lo que pediste sigue en la página */
	s.nout = n;
	if (!ok) { toast("wlr-randr falló%s", ""); return; }
	if (system(s.scr_keep) != 0) {
		if (system(s.scr_back)) {}
		toast("wlr-randr falló%s", "");
		return;
	}
	signal(SIGTERM, on_term);
	s.scr_until = mono() + SCR_SECS;
	const char *here = ui_output(ui);	/* dwl no cierra la ventana: se queda donde no se ve */
	for (int i = 0; here && i < s.nout; i++)
		if (!strcmp(s.out[i].name, here) && !s.out[i].enabled) { s.scr_move = true; ui_quit(ui); }
}

static void
keep_outputs(void)
{
	s.scr_until = 0;
	/* persist for autostart */
	char path[600];
	snprintf(path, sizeof path, "%s", conf_path());
	char *sl = strrchr(path, '/');
	if (sl) strcpy(sl + 1, "monitors.sh");
	Save sv;
	FILE *f = save_open(&sv, path, 0755);
	bool sh = false;
	if (f) {
		fprintf(f, "#!/bin/sh\n# generado por vanta-settings; lo ejecuta autostart.sh\n%s\n", s.scr_keep);
		sh = save_close(&sv, f);
	}
	/* y como perfil de estos monitores */
	bool want = conf_get_int("MONITOR_PROFILES", 1) != 0;
	bool prof = want && system("vanta-monitors save >/dev/null 2>&1") == 0;
	load_profile();
	toast(sh && prof ? "Guardado para estos monitores%s" :
	      prof ? "Guardé el perfil, pero no monitors.sh%s" :
	      sh && want ? "Guardé monitors.sh, pero no el perfil%s" :
	      sh ? "Pantallas guardadas en monitors.sh%s" : "No pude guardar las pantallas%s", "");
}

void
undo_outputs(void)
{
	s.scr_until = 0;
	if (system(s.scr_back)) {}
	load_outputs();
	toast("Pantallas como estaban%s", "");
}

/* lo único que se ve mientras no contestes */
void
confirm_outputs(Ui *ui)
{
	long left = s.scr_until - mono();
	int w = 420, x = (ui->w - w) / 2, y0 = ui->h / 2 - 80;
	char b[96];
	if (left <= 0 || ui->key == XKB_KEY_Escape) { undo_outputs(); ui->dirty = true; return; }
	if (ui->key == XKB_KEY_Return || ui->key == XKB_KEY_KP_Enter) { keep_outputs(); ui->dirty = true; return; }
	ui_text_in(ui, ui->font_big, R(x, y0, w, 34), "¿Conservar estos cambios?", ui->th.fg, 0);
	snprintf(b, sizeof b, "Si no contestas, vuelve a como estaba en %ld s", left);
	ui_text_in(ui, ui->font, R(x, y0 + 44, w, 24), b, ui->th.dim, 0);
	if (ui_button(ui, R(x, y0 + 92, w / 2 - 6, 40), "Volver a como estaba", false)) { undo_outputs(); ui->dirty = true; }
	else if (ui_button(ui, R(x + w / 2 + 6, y0 + 92, w / 2 - 6, 40), "Conservar", true)) { keep_outputs(); ui->dirty = true; }
}

/* tamaño que ocupa en el escritorio: resolución entre escala, girada si toca */
static Rect
out_rect(Ui *ui, const Output *o)
{
	Rect r = { atoi(o->x), atoi(o->y), 0, 0 };
	if (!o->nmodes || sscanf(o->modes[o->mode], "%dx%d", &r.w, &r.h) != 2) {	/* sin lista de modos: lo que diga el compositor */
		const char *n;
		r.w = 1920; r.h = 1080;
		for (int i = 0; (n = ui_output_name(ui, i)); i++)
			if (!strcmp(n, o->name)) { Rect q = ui_output_rect(ui, i); if (q.w > 0 && q.h > 0) { r.w = q.w; r.h = q.h; } return r; }
		return r;
	}
	if (o->transform & 1) { int t = r.w; r.w = r.h; r.h = t; }
	r.w = r.w * 100 / MAX(1, o->scale100);
	r.h = r.h * 100 / MAX(1, o->scale100);
	return r;
}

static bool
crosses(Rect a, Rect b)
{
	return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

/* el sitio válido más cercano a donde lo sueltas: pegado a otro monitor, sin
 * encimarse, y alineado si queda a menos de "near" */
static Rect
snap(Rect me, const Rect *o, int n, int near)
{
	Rect best = me;
	double bd = -1;
	for (int i = 0; i < n; i++) for (int side = 0; side < 4; side++) {
		Rect c = me;
		bool v = side < 2;	/* a los lados: se desliza en vertical */
		if (side == 0) c.x = o[i].x - me.w;
		if (side == 1) c.x = o[i].x + o[i].w;
		if (side == 2) c.y = o[i].y - me.h;
		if (side == 3) c.y = o[i].y + o[i].h;
		int *p = v ? &c.y : &c.x, len = v ? me.h : me.w, a = v ? o[i].y : o[i].x, al = v ? o[i].h : o[i].w;
		*p = MAX(a - len + 100, MIN(*p, a + al - 100));	/* que el ratón pueda pasar */
		int line[3] = { a, a + al - len, a + (al - len) / 2 };
		for (int k = 0; k < 3; k++) if (abs(*p - line[k]) <= near) { *p = line[k]; break; }
		bool hit = false;
		for (int k = 0; k < n; k++) hit |= crosses(c, o[k]);
		double d = hypot(c.x - me.x, c.y - me.y);
		if (!hit && (bd < 0 || d < bd)) { bd = d; best = c; }
	}
	return best;
}

/* que la esquina de arriba a la izquierda del conjunto sea 0,0 */
static void
normalize(void)
{
	int mx = INT_MAX, my = INT_MAX;
	for (int i = 0; i < s.nout; i++) if (s.out[i].enabled) { mx = MIN(mx, atoi(s.out[i].x)); my = MIN(my, atoi(s.out[i].y)); }
	for (int i = 0; i < s.nout; i++) if (s.out[i].enabled) {
		snprintf(s.out[i].x, sizeof s.out[i].x, "%d", atoi(s.out[i].x) - mx);
		snprintf(s.out[i].y, sizeof s.out[i].y, "%d", atoi(s.out[i].y) - my);
	}
}

/* los monitores a escala: se arrastran para acomodarlos */
static void
screens_map(Ui *ui)
{
	static int held = -1, gx, gy;		/* agarrado, y de dónde */
	static double k, ox, oy;		/* escritorio * k + o = ventana; quieto mientras arrastras */
	const Theme *t = &ui->th;
	Rect box = R(CX, cy, CW, 236), r[MAX_OUT];
	ui_rect(ui, box, 10, ui_alpha(t->accent, 0x0c));
	ui_border(ui, box, 10, ui_alpha(t->accent, 0x40));
	int x0 = INT_MAX, y0 = INT_MAX, x1 = INT_MIN, y1 = INT_MIN, on = 0;
	for (int i = 0; i < s.nout; i++) {
		r[i] = out_rect(ui, &s.out[i]);
		if (!s.out[i].enabled) continue;
		on++;
		x0 = MIN(x0, r[i].x); y0 = MIN(y0, r[i].y);
		x1 = MAX(x1, r[i].x + r[i].w); y1 = MAX(y1, r[i].y + r[i].h);
	}
	cy += box.h + 8;
	if (held >= 0 && (held >= s.nout || !s.out[held].enabled)) held = -1;
	if (!on) return;
	if (held < 0) {
		/* con sitio alrededor para poder soltarlos a cualquier lado */
		k = MIN((box.w - 60.0) / ((x1 - x0) * 1.35), (box.h - 40.0) / ((y1 - y0) * 1.35));
		ox = box.x + (box.w - (x1 - x0) * k) / 2 - x0 * k;
		oy = box.y + (box.h - (y1 - y0) * k) / 2 - y0 * k;
	}
#define M(q) R((int)(ox + (q).x * k), (int)(oy + (q).y * k), (int)((q).w * k), (int)((q).h * k))
	if (ui->pressed && on > 1 && ui_hover(ui, box)) for (int i = 0; i < s.nout; i++)
		if (s.out[i].enabled && ui_hover(ui, M(r[i]))) { held = i; gx = ui->mx; gy = ui->my; }

	Rect to = { 0, 0, 0, 0 };
	if (held >= 0) {
		Rect o[MAX_OUT];
		int n = 0;
		for (int i = 0; i < s.nout; i++) if (i != held && s.out[i].enabled) o[n++] = r[i];
		bool moved = abs(ui->mx - gx) + abs(ui->my - gy) > 4;
		if (moved && ui->mx > -1) { r[held].x += (int)((ui->mx - gx) / k); r[held].y += (int)((ui->my - gy) / k); }
		to = moved ? snap(r[held], o, n, (int)(12 / k)) : r[held];
		if (!ui->mdown) {
			if (moved) {
				snprintf(s.out[held].x, sizeof s.out[held].x, "%d", to.x);
				snprintf(s.out[held].y, sizeof s.out[held].y, "%d", to.y);
				normalize();
				toast("Pulsa Aplicar para usar esta posición%s", "");
			}
			held = -1;
			ui->dirty = true;	/* a dibujar ya en su sitio */
			for (int i = 0; i < s.nout; i++) r[i] = out_rect(ui, &s.out[i]);
		}
	}
	/* lo que se salga del cuadro no tapa el resto de la página */
	Rect view = R(SIDE_W, TOP, ui->w - SIDE_W, ui->h - TOP - 16), cut = box;
	cut.y = MAX(box.y, view.y);
	cut.h = MAX(0, MIN(box.y + box.h, view.y + view.h) - cut.y);
	ui_clip(ui, &cut);
	if (held >= 0) ui_rect(ui, M(to), 6, ui_alpha(t->accent, 0x30));	/* dónde va a quedar */
	for (int pass = 0; pass < 2; pass++) for (int i = 0; i < s.nout; i++) {
		if (!s.out[i].enabled || (i == held) != pass) continue;	/* el agarrado, encima */
		Rect q = M(r[i]);
		q.w -= 2; q.h -= 2;
		bool h = i == held || (held < 0 && ui_hover(ui, q) && on > 1);
		ui_rect(ui, q, 6, ui_alpha(ui_mix(t->bg, t->accent, h ? 0.42 : 0.24), i == held ? 0xd8 : 0xff));
		ui_border(ui, q, 6, h ? t->accent : ui_alpha(t->accent, 0xa0));
		char b[48];
		Rect p = i == held ? to : r[i];
		int mid = q.y + q.h / 2;
		ui_text_in(ui, ui->font, R(q.x + 4, mid - 28, q.w - 8, 22), s.out[i].name, t->fg, 0);
		snprintf(b, sizeof b, "%d × %d", r[i].w, r[i].h);
		ui_text_in(ui, ui->font_small, R(q.x + 4, mid - 7, q.w - 8, 18), b, t->dim, 0);
		snprintf(b, sizeof b, "%d, %d", p.x, p.y);
		ui_text_in(ui, ui->font_small, R(q.x + 4, mid + 11, q.w - 8, 18), b, h ? t->accent : t->dim, 0);
	}
#undef M
	ui_clip(ui, &view);
	ui_text(ui, ui->font_small, CX, cy, on > 1 ? "Arrástralos para acomodarlos como están en tu escritorio y pulsa Aplicar." : "Con otra pantalla conectada, aquí se acomodan arrastrando.", t->dim, CW - 170);
	cy += 26;
}

void
page_screens(Ui *ui)
{
	if (!s.has[H_RANDR]) {
		ui_text(ui, ui->font, CX, cy, "Instala wlr-randr (gui-apps/wlr-randr) para configurar pantallas.", ui->th.warn, 0);
		cy += 30;
		return;
	}
	if (!s.nout) { ui_text(ui, ui->font, CX, cy, "No encontré pantallas.", ui->th.dim, 0); cy += 30; }
	if (s.nout) {
		if (ui_button(ui, R(CX + CW - 150, cy + 240, 150, 30), "Aplicar", true)) apply_outputs(ui);
		screens_map(ui);
		cy += 8;
	}
	for (int i = 0; i < s.nout; i++) {
		Output *o = &s.out[i];
		char t[160];
		snprintf(t, sizeof t, "%s  ·  %s", o->name, o->desc);
		section(ui, t);
		{
			Rect c = row(ui, "Encendida", NULL);
			ui_toggle(ui, c, &o->enabled);
		}
		{
			Rect c = row(ui, "Resolución y frecuencia", NULL);
			Rect l = R(c.x, c.y + 2, 34, 32), m = R(c.x + 40, c.y, c.w - 80, 36), rr = R(c.x + c.w - 34, c.y + 2, 34, 32);
			if (o->nmodes) {
				if (ui_button(ui, l, "‹", false)) o->mode = (o->mode + o->nmodes - 1) % o->nmodes;
				if (ui_button(ui, rr, "›", false)) o->mode = (o->mode + 1) % o->nmodes;
				if (ui_hover(ui, m) && ui->scroll && o->nmodes) { o->mode = wheel_step(o->mode, o->nmodes, ui->scroll); ui->scroll = 0; ui->scroll_px = 0; }
				ui_rect(ui, m, 8, ui->th.card);
				char mm[48];
				snprintf(mm, sizeof mm, "%s Hz", o->modes[o->mode]);
				char *at = strchr(mm, '@');
				if (at) *at = ' ';
				ui_text_in(ui, ui->font, m, mm, ui->th.fg, 0);
			}
		}
		{
			Rect c = row(ui, "Escala", "En %");
			ui_stepper(ui, c, &o->scale100, 50, 300, 25);
		}
		{
			Rect c = row(ui, "Posición", "x, y en píxeles");
			ui_input(ui, R(c.x + c.w - 210, c.y, 100, 36), o->x, sizeof o->x, "x");
			ui_input(ui, R(c.x + c.w - 100, c.y, 100, 36), o->y, sizeof o->y, "y");
		}
		{
			Rect c = row(ui, "Rotación", NULL);
			ui_choice(ui, c, transform_names, 4, &o->transform);
		}
	}
	cy += 12;
	if (ui_button(ui, R(CX + CW - 150, cy, 150, 34), "Aplicar", true)) apply_outputs(ui);
	if (ui_button(ui, R(CX + CW - 300, cy, 140, 34), "Recargar", false)) { load_outputs(); load_profile(); }
	cy += 50;
	section(ui, "PERFILES");
	conf_toggle(ui, "Recordar por monitores", "Se aplica al conectar o desconectar", "MONITOR_PROFILES", 1);
	{
		Rect c = row(ui, "Estos monitores", s.has_profile ? "Tienen un perfil guardado" : "Sin perfil: Aplicar y Conservar");
		if (s.has_profile && ui_button(ui, R(c.x + c.w - 120, c.y + 2, 120, 32), "Olvidar", false)) {
			if (system("vanta-monitors forget >/dev/null 2>&1")) toast("No pude olvidarlo%s", "");
			load_profile();
			ui->dirty = true;
		}
	}
	cy += 12;
	ui_text(ui, ui->font_small, CX, cy, "Si tu autostart.sh llama a wlr-randr, quítalo: vanta-autostart ya acomoda las pantallas.", ui->th.dim, CW);
	cy += 24;
}
