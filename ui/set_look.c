/* vanta-settings: pestaña Apariencia e iconos */
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "set.h"

void
load_icon_themes(void)
{
	s.nicons = 0;
	const char *home = getenv("HOME");
	char dirs[3][512];
	snprintf(dirs[0], 512, "%s/.local/share/icons", home ? home : "");
	snprintf(dirs[1], 512, "%s/.icons", home ? home : "");
	snprintf(dirs[2], 512, "/usr/share/icons");
	const char *cur = conf_get("ICON_THEME", "");
	s.icon_sel = 0;
	strcpy(s.icon_themes[s.nicons++], "(del sistema)");
	for (int d = 0; d < 3; d++) {
		DIR *dir = opendir(dirs[d]);
		struct dirent *e;
		while (dir && (e = readdir(dir)) && s.nicons < 24) {
			if (e->d_name[0] == '.' || !strcmp(e->d_name, "default") || !strcmp(e->d_name, "hicolor")) continue;
			char p[1024];
			/* icon themes have more than a cursors/ dir */
			snprintf(p, sizeof p, "%s/%s/index.theme", dirs[d], e->d_name);
			if (access(p, R_OK)) continue;
			snprintf(p, sizeof p, "%s/%s/cursors", dirs[d], e->d_name);
			struct stat st;
			char p2[1024];
			snprintf(p2, sizeof p2, "%s/%s/scalable", dirs[d], e->d_name);
			char p3[1024];
			snprintf(p3, sizeof p3, "%s/%s/48x48", dirs[d], e->d_name);
			if (!stat(p, &st) && stat(p2, &st) && stat(p3, &st)) {
				/* only cursors: still allow if it has other dirs, skip pure cursor themes */
				DIR *sub;
				snprintf(p, sizeof p, "%s/%s", dirs[d], e->d_name);
				sub = opendir(p);
				int n = 0;
				struct dirent *se;
				while (sub && (se = readdir(sub))) if (se->d_name[0] != '.') n++;
				if (sub) closedir(sub);
				if (n <= 2) continue;
			}
			bool dup = false;
			for (int i = 0; i < s.nicons; i++) if (!strcmp(s.icon_themes[i], e->d_name)) dup = true;
			if (dup) continue;
			snprintf(s.icon_themes[s.nicons], 64, "%s", e->d_name);
			if (!strcmp(e->d_name, cur)) s.icon_sel = s.nicons;
			s.nicons++;
		}
		if (dir) closedir(dir);
	}
}

void
load_themes(void)
{
	static const char *keys[6] = { "BAR_BG", "BAR_FG", "BAR_DIM", "BAR_ACCENT", "BAR_ACCENT_FG", "BAR_WARN" };
	static const char *defs[6] = { "0d0a0be6", "f3e9e7", "a88b89", "d9303a", "ffffff", "f2a65a" };
	char *buf = malloc(4096);
	s.nthemes = 0;
	if (buf && ui_run_cmd("vanta-theme list -v 2>/dev/null", buf, 4096) == 0) {
		for (char *l = strtok(buf, "\n"); l && s.nthemes < 12; l = strtok(NULL, "\n")) {
			char n[24], h[6][12];
			if (sscanf(l, "%23s %11s %11s %11s %11s %11s %11s", n, h[0], h[1], h[2], h[3], h[4], h[5]) != 7) continue;
			snprintf(s.themes[s.nthemes].name, sizeof s.themes[0].name, "%s", n);
			for (int i = 0; i < 6; i++) s.themes[s.nthemes].c[i] = ui_hex(h[i], 0xff);
			s.nthemes++;
		}
	}
	free(buf);
	for (int i = 0; i < 6; i++) snprintf(s.cust[i], sizeof s.cust[i], "%s", conf_get(keys[i], defs[i]));
}

static void
load_cursor_preview(void)
{
	static const char *names[4][2] = { { "left_ptr", "default" }, { "hand2", "pointer" },
					   { "xterm", "text" }, { "watch", "wait" } };
	/* animated ones (watch) carry many frames; the first is enough */
	for (int i = 0; i < 4; i++) {
		if (s.cursor_img[i]) pixman_image_unref(s.cursor_img[i]);
		s.cursor_img[i] = NULL;
		if (!s.ncursors) continue;
		for (int j = 0; j < 2 && !s.cursor_img[i]; j++) {
			char p[300];
			snprintf(p, sizeof p, "%s/cursors/%s", s.cursor_dir[s.cursor_sel], names[i][j]);
			s.cursor_img[i] = ui_load_xcursor(p, 48);
		}
	}
	s.cursor_shown = s.cursor_sel;
}

void
load_cursors(void)
{
	const char *home = getenv("HOME");
	char dirs[3][256];
	snprintf(dirs[0], 256, "%s/.local/share/icons", home ? home : "");
	snprintf(dirs[1], 256, "%s/.icons", home ? home : "");
	snprintf(dirs[2], 256, "/usr/share/icons");
	const char *cur = conf_get("CURSOR_THEME", "");
	s.ncursors = s.cursor_sel = 0;
	for (int d = 0; d < 3; d++) {
		DIR *dir = opendir(dirs[d]);
		struct dirent *e;
		while (dir && (e = readdir(dir)) && s.ncursors < 32) {
			if (e->d_name[0] == '.' || !strcmp(e->d_name, "default")) continue;
			char p[600];
			struct stat st;
			snprintf(p, sizeof p, "%s/%s/cursors", dirs[d], e->d_name);
			if (stat(p, &st) || !S_ISDIR(st.st_mode)) continue;
			bool dup = false;
			for (int i = 0; i < s.ncursors; i++) if (!strcmp(s.cursors[i], e->d_name)) dup = true;
			if (dup) continue;
			snprintf(s.cursors[s.ncursors], 64, "%s", e->d_name);
			snprintf(s.cursor_dir[s.ncursors], 160, "%s/%s", dirs[d], e->d_name);
			if (!strcmp(e->d_name, cur)) s.cursor_sel = s.ncursors;
			s.ncursors++;
		}
		if (dir) closedir(dir);
	}
	s.cursor_shown = -1;
}

void
page_look(Ui *ui)
{
	section(ui, "TEMA");
	{
		const char *cur = conf_get("THEME", "vanta");
		int cols = 4, gap = 12, w = (CW - gap * (cols - 1)) / cols, h = 62;
		for (int i = 0; i < s.nthemes; i++) {
			Rect r = R(CX + (i % cols) * (w + gap), cy + (i / cols) * (h + gap), w, h);
			uint32_t *c = s.themes[i].c;
			bool sel = !strcmp(cur, s.themes[i].name);
			ui_rect(ui, r, 12, (c[0] & ~0xffu) | 0xff);
			ui_border(ui, r, 12, sel ? ui->th.accent : (ui_hover(ui, r) ? ui->th.dim : ui->th.line));
			if (sel) ui_border(ui, R(r.x + 1, r.y + 1, r.w - 2, r.h - 2), 11, ui->th.accent);
			ui_text(ui, ui->font, r.x + 14, r.y + 10, s.themes[i].name, c[1], w - 20);
			if (!strcmp(s.themes[i].name, "navidad")) {	/* sus foquitos */
				static const uint32_t bulb[4] = { 0xe5484dff, 0xf2c14eff, 0x4cc274ff, 0xf5ecd9ff };
				ui_rect(ui, R(r.x + r.w - 74, r.y + 10, 62, 1), 0, c[2]);
				for (int k = 0; k < 6; k++) ui_rect(ui, R(r.x + r.w - 72 + k * 11, r.y + 11 + k % 2, 5, 7), 2, bulb[k % 4]);
			}
			int dx = r.x + 14;
			const int dots[4] = { 3, 1, 2, 5 };
			for (int k = 0; k < 4; k++, dx += 20) ui_rect(ui, R(dx, r.y + 38, 14, 14), 7, c[dots[k]]);
			/* navidad puesta sola: un clic la deja puesta */
			if (ui_hover(ui, r) && ui->clicked && (!sel || !strcmp(s.themes[i].name, "navidad"))) {
				char q[128], cmd[180];
				ui_shq(q, sizeof q, s.themes[i].name);
				snprintf(cmd, sizeof cmd, "vanta-theme set %s >/dev/null 2>&1", q);
				if (system(cmd) == 0) {
					conf_load();
					ui_theme_reload(ui);
					load_themes();
					toast("Tema %s aplicado (bordes de ventana: Aplicar en Atajos)", s.themes[i].name);
				} else toast("No se pudo aplicar el tema%s", "");
			}
		}
		cy += ((s.nthemes + cols - 1) / cols) * (h + gap) + 4;
	}
	if (conf_toggle(ui, "Navidad automática", "En diciembre se pone sola, con su fondo; luego vuelve lo tuyo", "NAVIDAD_AUTO", 1) &&
	    system("vanta-theme season >/dev/null 2>&1") == 0) {
		conf_load();
		ui_theme_reload(ui);
		load_themes();
	}
	if (conf_toggle(ui, "Nieve en el escritorio", "Solo con el tema navidad; se detiene con batería", "NAVIDAD_SNOW", 1))
		ui_spawn("exec vanta-snow >/dev/null 2>&1");
	section(ui, "PERSONALIZADO");
	{
		static const char *labels[6] = { "Fondo", "Texto", "Tenue", "Acento", "Texto sobre acento", "Avisos" };
		int w = (CW - 16) / 2;
		for (int i = 0; i < 6; i++) {
			int x = CX + (i % 2) * (w + 16), yy = cy + (i / 2) * 50;
			ui_swatch(ui, R(x + 2, yy + 6, 28, 28), (ui_hex(s.cust[i], 0x808080ff) & ~0xffu) | 0xff, false);
			ui_border(ui, R(x + 2, yy + 6, 28, 28), 14, ui->th.line);
			ui_text_in(ui, ui->font_small, R(x + 40, yy, 130, 40), labels[i], ui->th.dim, -1);
			ui_input(ui, R(x + w - 140, yy + 2, 140, 36), s.cust[i], sizeof s.cust[i], "rrggbb");
		}
		cy += 150;
		if (ui_button(ui, R(CX + CW - 200, cy, 200, 34), "Aplicar colores", true)) {
			/* only hex digits reach the shell */
			char hx[6][12], cmd[200];
			for (int i = 0; i < 6; i++) {
				int n = 0;
				for (const char *q = s.cust[i]; *q && n < 10; q++) if (isxdigit((unsigned char)*q)) hx[i][n++] = *q;
				hx[i][n] = 0;
			}
			snprintf(cmd, sizeof cmd, "vanta-theme custom '%s' '%s' '%s' '%s' '%s' '%s' 2>&1",
				 hx[0], hx[1], hx[2], hx[3], hx[4], hx[5]);
			char out[200];
			if (ui_run_cmd(cmd, out, sizeof out) == 0) {
				conf_load();
				ui_theme_reload(ui);
				toast("Colores aplicados%s", "");
			} else {
				out[strcspn(out, "\n")] = 0;
				toast("%s", out);
			}
		}
		ui_text_in(ui, ui->font_small, R(CX + 4, cy, CW - 220, 34), "Hex RRGGBB; el fondo acepta alfa (RRGGBBAA).", ui->th.dim, -1);
		cy += 50;
	}
	section(ui, "TRANSPARENCIA");
	{
		Rect c = row(ui, "Opacidad de la barra", "0–255, se ve al instante");
		const char *bg = conf_get("BAR_BG", "0d0a0be6");
		int a = strlen(bg) == 8 ? (int)strtol(bg + 6, NULL, 16) : 255;
		if (ui_stepper(ui, c, &a, 60, 255, 10)) {
			char nb[12];
			snprintf(nb, sizeof nb, "%.6s%02x", bg, a);
			conf_set("BAR_BG", nb);
			ui_spawn("vanta-theme apply");
		}
	}
	section(ui, "ICONOS Y FUENTES");
	{
		Rect c = row(ui, "Tema de iconos", "Lanzador y apps de Vanta");
		Rect l = R(c.x, c.y + 2, 34, 32), m = R(c.x + 40, c.y, c.w - 80, 36), rr = R(c.x + c.w - 34, c.y + 2, 34, 32);
		int old = s.icon_sel;
		if (ui_button(ui, l, "‹", false)) s.icon_sel = (s.icon_sel + s.nicons - 1) % s.nicons;
		if (ui_button(ui, rr, "›", false)) s.icon_sel = (s.icon_sel + 1) % s.nicons;
		if (ui_hover(ui, m) && ui->scroll) { s.icon_sel = wheel_step(s.icon_sel, s.nicons, ui->scroll); ui->scroll = 0; ui->scroll_px = 0; }
		ui_rect(ui, m, 8, ui->th.card);
		ui_text_in(ui, ui->font, m, s.icon_themes[s.icon_sel], ui->th.fg, 0);
		if (old != s.icon_sel) conf_set("ICON_THEME", s.icon_sel ? s.icon_themes[s.icon_sel] : "");
	}
	conf_input(ui, "Fuente de las ventanas", "Familia (ajustes y fondos)", "UI_FONT", s.ui_font, sizeof s.ui_font);
	{
		static char bar_font[FIELD];
		if (!*bar_font) snprintf(bar_font, sizeof bar_font, "%s", saved("BAR_FONT"));
		conf_input(ui, "Fuente de la barra", "fontconfig, con el fallback de iconos", "BAR_FONT", bar_font, sizeof bar_font);
	}
	section(ui, "CURSOR DEL RATÓN");
	if (!s.ncursors) {
		ui_text(ui, ui->font_small, CX + 4, cy, "No hay temas de cursor (busca x11-themes/* o ponlos en ~/.icons)", ui->th.dim, 0);
		cy += 30;
	} else {
		if (s.cursor_shown != s.cursor_sel) load_cursor_preview();
		Rect c = row(ui, "Tema del cursor", "Solo en dwl; vale al volver a entrar");
		Rect l = R(c.x, c.y + 2, 34, 32), m = R(c.x + 40, c.y, c.w - 80, 36), rr = R(c.x + c.w - 34, c.y + 2, 34, 32);
		if (ui_button(ui, l, "‹", false)) s.cursor_sel = (s.cursor_sel + s.ncursors - 1) % s.ncursors;
		if (ui_button(ui, rr, "›", false)) s.cursor_sel = (s.cursor_sel + 1) % s.ncursors;
		if (ui_hover(ui, m) && ui->scroll) { s.cursor_sel = wheel_step(s.cursor_sel, s.ncursors, ui->scroll); ui->scroll = 0; ui->scroll_px = 0; }
		ui_rect(ui, m, 8, ui->th.card);
		ui_text_in(ui, ui->font, m, s.cursors[s.cursor_sel], ui->th.fg, 0);
		/* preview: arrow, hand, text, busy on a light and a dark tile */
		Rect pv = R(CX, cy + 6, CW, 76);
		ui_rect(ui, pv, 12, ui->th.panel);
		static const char *cap[4] = { "normal", "enlace", "texto", "ocupado" };
		int tw = (CW - 190) / 4;
		for (int i = 0; i < 4; i++) {
			Rect t = R(CX + 12 + i * tw, pv.y + 8, tw - 12, 60);
			ui_rect(ui, R(t.x, t.y, 56, 60), 10, (i % 2) ? 0xf2f0f6ff : 0x2a2733ff);
			if (s.cursor_img[i]) ui_image(ui, s.cursor_img[i], R(t.x + 10, t.y + 12, 36, 36));
			else ui_text_in(ui, ui->font, R(t.x, t.y, 56, 60), "?", 0x8f89a8ff, 0);
			ui_text_in(ui, ui->font_small, R(t.x + 62, t.y, tw - 66, 60), cap[i], ui->th.dim, -1);
		}
		bool applied = !strcmp(conf_get("CURSOR_THEME", ""), s.cursors[s.cursor_sel]);
		if (ui_button(ui, R(CX + CW - 160, pv.y + 21, 146, 34), applied ? "En uso" : "Usar este", !applied) && !applied) {
			char cmd[160], out[300];
			snprintf(cmd, sizeof cmd, "vanta-cursor set '%s' 2>&1 | tail -n 1", s.cursors[s.cursor_sel]);
			if (strchr(s.cursors[s.cursor_sel], '\'')) toast("Nombre de tema raro%s", "");
			else if (ui_run_cmd(cmd, out, sizeof out) == 0) {
				conf_load();
				out[strcspn(out, "\n")] = 0;
				toast("%s", out);
			}
		}
		cy += 92;
	}
	section(ui, "FONDO");
	{
		Rect c = row(ui, "Fondo de pantalla", conf_get("WALLPAPER", "(ninguno)"));
		if (ui_button(ui, R(c.x + c.w - 150, c.y + 2, 150, 32), "Elegir… (Mod+W)", false)) ui_spawn("vanta-wall");
	}
}
