/* vanta-snip: elegir el área de una captura.
 * Oscurece la pantalla; arrastras para marcar un recuadro (puedes rehacerlo),
 * Espacio o Enter captura, Esc cancela. Sin recuadro, Espacio captura todo el monitor.
 * Imprime "SALIDA X,Y ANCHOxALTO" (coordenadas lógicas dentro de esa salida) y
 * termina; vanta-shot lo convierte a coordenadas globales para grim.
 * Vive solo mientras eliges (~10 MB por el búfer de pantalla completa). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "ui.h"

static int ax = -1, ay, bx, by;	/* drag corners, ax < 0 = none */
static bool dragging, done, cancel;

static Rect
sel_rect(void)
{
	int x0 = ax < bx ? ax : bx, y0 = ay < by ? ay : by;
	return R(x0, y0, abs(bx - ax), abs(by - ay));
}

static void
frame(Ui *ui, void *data)
{
	(void)data;
	if (ui->key == XKB_KEY_Escape) { cancel = true; ui_quit(ui); return; }
	if (ui->key == XKB_KEY_space || ui->key == XKB_KEY_Return || ui->key == XKB_KEY_KP_Enter) {
		done = true; ui_quit(ui); return;
	}
	if (ui->mdown && !dragging && ui->mx >= 0) { dragging = true; ax = bx = ui->mx; ay = by = ui->my; }
	/* soltar sobre otro monitor llega como "el ratón salió" (-1,-1): no es una posición */
	if (dragging && !(ui->mx == -1 && ui->my == -1)) {
		bx = ui->mx < 0 ? 0 : ui->mx > ui->w ? ui->w : ui->mx;
		by = ui->my < 0 ? 0 : ui->my > ui->h ? ui->h : ui->my;
	}
	if (!ui->mdown && dragging) {
		dragging = false;
		Rect r = sel_rect();
		if (r.w < 4 || r.h < 4) ax = -1;	/* a plain click clears it */
	}

	const uint32_t dim = 0x00000070;
	Rect r = ax >= 0 ? sel_rect() : R(0, 0, 0, 0);
	if (r.w > 0 && r.h > 0) {
		/* dim around the selection; inside stays fully clear */
		ui_rect(ui, R(0, 0, ui->w, r.y), 0, dim);
		ui_rect(ui, R(0, r.y + r.h, ui->w, ui->h - r.y - r.h), 0, dim);
		ui_rect(ui, R(0, r.y, r.x, r.h), 0, dim);
		ui_rect(ui, R(r.x + r.w, r.y, ui->w - r.x - r.w, r.h), 0, dim);
		ui_rect(ui, R(r.x - 2, r.y - 2, r.w + 4, 2), 0, ui->th.accent | 0xff);
		ui_rect(ui, R(r.x - 2, r.y + r.h, r.w + 4, 2), 0, ui->th.accent | 0xff);
		ui_rect(ui, R(r.x - 2, r.y, 2, r.h), 0, ui->th.accent | 0xff);
		ui_rect(ui, R(r.x + r.w, r.y, 2, r.h), 0, ui->th.accent | 0xff);
		char sz[32];
		snprintf(sz, sizeof sz, "%d × %d", r.w, r.h);
		int tw = ui_text_width(ui->font_small, sz) + 16;
		int ly = r.y > 34 ? r.y - 30 : r.y + r.h + 6;
		ui_rect(ui, R(r.x, ly, tw, 24), 8, ui->th.bg | 0xff);
		ui_text_in(ui, ui->font_small, R(r.x, ly, tw, 24), sz, ui->th.fg, 0);
	} else {
		ui_rect(ui, R(0, 0, ui->w, ui->h), 0, dim);
	}

	const char *hint = r.w > 0 ? "Espacio o Enter: capturar  ·  arrastra otra vez para cambiar  ·  Esc: cancelar"
				   : "Arrastra para elegir  ·  Espacio: todo el monitor  ·  Esc: cancelar";
	int hw = ui_text_width(ui->font_small, hint) + 32;
	Rect hr = R((ui->w - hw) / 2, ui->h - 64, hw, 36);
	ui_rect(ui, hr, 18, ui->th.bg | 0xff);
	ui_border(ui, hr, 18, ui->th.line);
	ui_text_in(ui, ui->font_small, hr, hint, ui->th.fg, 0);
}

int
main(void)
{
	UiAnchor at = { .x = -1, .fullscreen = true };
	Ui ui;
	if (ui_init_at(&ui, "vanta-snip", 0, 0, &at) < 0)
		return 1;
	ui_run(&ui, frame, NULL, NULL);
	const char *out = ui_output(&ui);
	int w = ui.w, h = ui.h;
	ui_finish(&ui);	/* the overlay is gone before grim looks at the screen */
	if (cancel || !done) return 1;
	Rect r = ax >= 0 ? sel_rect() : R(0, 0, w, h);
	if (r.w < 1 || r.h < 1) r = R(0, 0, w, h);
	printf("%s %d,%d %dx%d\n", out ? out : "-", r.x, r.y, r.w, r.h);
	return 0;
}
