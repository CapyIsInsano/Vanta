/* vanta-settings: pestaña Créditos y cambios */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "image.h"
#include "set.h"

#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))

/* texto en varios renglones, cortado por palabras; devuelve la altura */
static int
paragraph(Ui *ui, struct fcft_font *f, int x, int y, int w, const char *txt, uint32_t c)
{
	int y0 = y;
	while (*txt) {
		char l[512];
		size_t n = 0, fit = 0;
		for (;;) {	/* de palabra en palabra hasta que no quepa */
			size_t e = n + strspn(txt + n, " ");
			e += strcspn(txt + e, " ");
			if (e == n || e >= sizeof l) break;
			memcpy(l, txt, e);
			l[e] = 0;
			if (fit && ui_text_width(f, l) > w) break;
			n = fit = e;
		}
		if (!fit) {	/* una palabra enorme: se parte sin romper un carácter */
			ui_utf8_copy(l, sizeof l, txt, false);
			if (!(fit = strlen(l))) break;
		} else {
			memcpy(l, txt, fit);
			l[fit] = 0;
		}
		ui_text(ui, f, x, y, l, c, 0);
		y += f->height + 3;
		txt += fit;
		txt += strspn(txt, " ");
	}
	return y - y0;
}

/* CHANGELOG.md, instalado en share/vanta: "## 0.8 · Nombre (fecha)" y renglones "- " */
static void
changelog(Ui *ui)
{
	enum { MAX_VER = 48 };
	static char *txt;
	static bool tried, open[MAX_VER] = { true };
	const Theme *t = &ui->th;
	if (!tried) {
		char p[600];
		tried = true;
		FILE *f = fopen(ui_share(p, sizeof p, "CHANGELOG.md"), "r");
		if (f && (txt = calloc(1, 65536))) {
			size_t n = fread(txt, 1, 65535, f), o = 0;
			for (size_t i = 0; i < n; i++) if (txt[i] != '`' && txt[i] != '*') txt[o++] = txt[i];	/* sin marcas de Markdown */
			txt[o] = 0;
		}
		if (f) fclose(f);
	}
	section(ui, "CAMBIOS");
	if (!txt) { ui_text(ui, ui->font_small, CX + 4, cy, "No encontré CHANGELOG.md. Corre ./install.sh otra vez.", t->dim, 0); cy += 28; return; }
	int v = -1;
	for (const char *l = txt; *l; l += strcspn(l, "\n"), l += *l == '\n') {
		char b[1024];
		snprintf(b, sizeof b, "%.*s", (int)strcspn(l, "\n"), l);
		ui_utf8_copy(b, sizeof b, b, false);
		if (!strncmp(b, "## ", 3)) {
			if (++v == MAX_VER) break;
			char *date = strrchr(b, '('), *name = strstr(b, " · ");
			if (date) { date[-1] = 0; date++; date[strcspn(date, ")")] = 0; }
			if (name) { *name = 0; name += strlen(" · "); }
			Rect r = R(CX, cy, CW, 40);
			bool h = ui_hover(ui, r);
			if (h) ui_rect(ui, r, 8, t->card);
			if (h && ui->clicked) { open[v] = !open[v]; ui->clicked = false; ui->dirty = true; }
			ui_text_in(ui, ui->font_icon, R(r.x + 4, r.y, 22, r.h), open[v] ? "\U000f0140" : "\U000f0142", t->dim, 0);
			ui_text_in(ui, ui->font, R(r.x + 34, r.y, 60, r.h), b + 3, t->accent, -1);
			ui_text_in(ui, ui->font, R(r.x + 94, r.y, 300, r.h), name ? name : "", t->fg, -1);
			if (!strcmp(b + 3, VERSION)) ui_text_in(ui, ui->font_small, R(r.x + r.w - 260, r.y, 140, r.h), "la que tienes", t->accent, 1);
			ui_text_in(ui, ui->font_small, R(r.x + r.w - 110, r.y, 100, r.h), date ? date : "", t->dim, 1);
			cy += r.h;
		} else if (v >= 0 && open[v] && !strncmp(b, "- ", 2)) {
			ui_rect(ui, R(CX + 40, cy + 8, 5, 5), 2, t->accent);
			cy += paragraph(ui, ui->font, CX + 56, cy, CW - 70, b + 2, ui_mix(t->bg, t->fg, 0.85)) + 7;
		}
	}
	cy += 8;
}

static int
lum(uint32_t c)
{
	return (int)(c >> 24) * 3 + (int)(c >> 16 & 0xff) * 6 + (int)(c >> 8 & 0xff);
}

/* el logo recortado a su dibujo, a w de ancho; se carga de nuevo solo si
 * cambia la escala o se pasa de tema claro a oscuro. NULL si no está */
static pixman_image_t *
logo(const Ui *ui, int w)
{
	static pixman_image_t *img;
	static int key;
	bool light = lum(ui->th.fg) < lum(ui->th.bg);
	int k = ui_px(2) + light;
	if (k == key) return img;
	key = k;
	if (img) pixman_image_unref(img);
	img = NULL;
	char p[600];
	int px = ui_px(w) * 1024 / 836;	/* el dibujo ocupa 836 de los 1024 */
	pixman_image_t *all = image_load(ui_share(p, sizeof p, light ? "logo/vanta-negro.png" : "logo/vanta.png"), px);
	if (!all) return NULL;
	const uint32_t *d = pixman_image_get_data(all);
	int x0 = px, y0 = px, x1 = 0, y1 = 0;
	for (int y = 0; y < px; y++)
		for (int x = 0; x < px; x++)
			if (d[y * px + x] >> 24 > 8) {
				x0 = MIN(x0, x), x1 = MAX(x1, x + 1);
				y0 = MIN(y0, y), y1 = MAX(y1, y + 1);
			}
	if (x1 > x0 && (img = pixman_image_create_bits(PIXMAN_a8r8g8b8, x1 - x0, y1 - y0, NULL, 0)))
		pixman_image_composite32(PIXMAN_OP_SRC, all, NULL, img, x0, y0, 0, 0, 0, 0, x1 - x0, y1 - y0);
	pixman_image_unref(all);
	return img;
}

void
page_credits(Ui *ui)
{
	cy += 6;
	int x = CX;
	pixman_image_t *img = logo(ui, 112);
	if (img) {
		int w = pixman_image_get_width(img) / ui_px(1), h = pixman_image_get_height(img) / ui_px(1);
		ui_image(ui, img, R(x, cy + (54 - h) / 2, w, h));
		x += w + 18;
	}
	ui_text(ui, ui->font_big, x, cy, "Vanta " VERSION "  ·  " VERSION_NAME, ui->th.fg, 0);
	ui_text(ui, ui->font, x, cy + 32, "Escritorio ligerísimo para dwl, hecho para Gentoo.", ui->th.dim, 0);
	cy += 74;
	section(ui, "ACTUALIZACIONES");
	{
		Rect c = row(ui, "Repositorio", *s.update_info ? s.update_info : conf_get("VANTA_DIR", "~/.local/share/vanta"));
		if (ui_button(ui, R(c.x + c.w - 300, c.y + 2, 140, 32), s.updating ? "Buscando…" : "Buscar", false) && !s.updating) {
			s.updating = ui_job_start(&s.update_job, "vanta-update check 2>&1 | tail -n 1", NULL);
			snprintf(s.update_info, sizeof s.update_info, "%s", s.updating ? "Buscando…" : "No se pudo");
			ui->dirty = true;
		}
		if (ui_button(ui, R(c.x + c.w - 150, c.y + 2, 150, 32), "Actualizar", true))
			in_terminal("vanta-update");
	}
	cy += 8;
	changelog(ui);
	section(ui, "HECHO POR");
	ui_text(ui, ui->font, CX + 4, cy, "Capy  ·  código, logo y fondos vanta-*  ·  github.com/CapyIsInsano/Vanta", ui->th.fg, 0);
	cy += 34;
	section(ui, "GRACIAS A");
	const char *credits[] = {
		"dwl  ·  el compositor (GPL-3.0)",
		"dwlb de kolunmi  ·  base de la barra (GPL-3.0)",
		"fcft de dnkl  ·  texto (MIT)",
		"pixman  ·  dibujo",
		"stb_image de Sean Barrett  ·  imágenes (dominio público)",
		"NanoSVG de Mikko Mononen  ·  iconos SVG (zlib)",
		"Nerd Fonts y Font Logos  ·  iconos y logos de distros",
		"Papirus, Numix y Kora (GPL-3.0), Simple Icons (CC0), fastfetch (MIT) y más  ·  logos de distros",
		"Linux Distribution Timeline y Distroware de Fabio Loli  ·  datos de las distros",
		"Open-Meteo.com  ·  datos del clima (CC BY 4.0)",
		"swaybg, wlr-randr, wl-clipboard, wtype",
	};
	for (size_t i = 0; i < sizeof credits / sizeof *credits; i++) {
		ui_text(ui, ui->font, CX + 4, cy, credits[i], ui->th.fg, CW);
		cy += 26;
	}
	cy += 10;
}
