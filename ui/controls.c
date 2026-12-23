/* vanta-ui: buttons, switches, text fields and sliders. See ui.h */
#include <stdio.h>
#include <string.h>

#include "ui_priv.h"

bool
ui_hover(Ui *ui, Rect r)
{
	return ui->mx >= r.x && ui->mx < r.x + r.w && ui->my >= r.y && ui->my < r.y + r.h;
}

bool
ui_button(Ui *ui, Rect r, const char *label, bool primary)
{
	bool h = ui_hover(ui, r);
	uint32_t bg = primary ? ui->th.accent : ui->th.card;
	if (h && !primary) bg = ui->th.line;
	ui_rect(ui, r, 8, bg);
	if (h && primary) ui_rect(ui, r, 8, 0xffffff22);
	ui_text_in(ui, ui->font, r, label, primary ? ui->th.accent_fg : ui->th.fg, 0);
	return h && ui->clicked;
}

bool
ui_toggle(Ui *ui, Rect r, bool *v)
{
	Rect t = R(r.x + r.w - 44, r.y + (r.h - 24) / 2, 44, 24);
	bool hit = ui_hover(ui, r) && ui->clicked;
	if (hit) *v = !*v;
	ui_rect(ui, t, 12, *v ? ui->th.accent : ui->th.line);
	int kx = *v ? t.x + t.w - 21 : t.x + 3;
	ui_rect(ui, R(kx, t.y + 3, 18, 18), 9, *v ? ui->th.accent_fg : ui->th.dim);
	return hit;
}

bool
ui_stepper(Ui *ui, Rect r, int *v, int min, int max, int step)
{
	Rect minus = R(r.x + r.w - 112, r.y + (r.h - 30) / 2, 30, 30);
	Rect val = R(minus.x + 30, minus.y, 52, 30);
	Rect plus = R(val.x + 52, minus.y, 30, 30);
	int old = *v;
	if (ui_button(ui, minus, "−", false)) *v = MAX(min, *v - step);
	if (ui_button(ui, plus, "+", false)) *v = MIN(max, *v + step);
	if (ui_hover(ui, r) && ui->scroll) *v = MAX(min, MIN(max, *v - ui->scroll * step));
	char b[16];
	snprintf(b, sizeof b, "%d", *v);
	ui_text_in(ui, ui->font, val, b, ui->th.fg, 0);
	return *v != old;
}

bool
ui_choice(Ui *ui, Rect r, const char **opts, int n, int *sel)
{
	int x = r.x + r.w, old = *sel;
	int ws[16];
	for (int i = n - 1; i >= 0; i--) {
		ws[i] = ui_text_width(ui->font, opts[i]) + 24;
		x -= ws[i] + (i < n - 1 ? 4 : 0);
	}
	int y = r.y + (r.h - 30) / 2;
	ui_rect(ui, R(x - 4, y - 4, r.x + r.w - x + 8, 38), 10, ui->th.card);
	for (int i = 0; i < n; i++) {
		Rect b = R(x, y, ws[i], 30);
		bool h = ui_hover(ui, b);
		if (h && ui->clicked) *sel = i;
		if (*sel == i) ui_rect(ui, b, 7, ui->th.accent);
		else if (h) ui_rect(ui, b, 7, ui->th.line);
		ui_text_in(ui, ui->font, b, opts[i], *sel == i ? ui->th.accent_fg : ui->th.fg, 0);
		x += ws[i] + 4;
	}
	return *sel != old;
}

static bool
input(Ui *ui, Rect r, char *buf, size_t cap, const char *placeholder, bool secret)
{
	int id = ++ui->next_id;
	bool h = ui_hover(ui, r), changed = false;
	if (ui->clicked)
		ui->focus = h ? id : (ui->focus == id ? 0 : ui->focus);
	bool f = ui->focus == id;
	if (f) {
		size_t l = strlen(buf);
		if (ui->key == XKB_KEY_BackSpace && l) {
			while (l && (buf[l - 1] & 0xc0) == 0x80) l--;
			if (l) l--;
			buf[l] = 0;
			changed = true;
		} else if (ui->key == XKB_KEY_Return || ui->key == XKB_KEY_KP_Enter || ui->key == XKB_KEY_Escape
			   || ui->key == XKB_KEY_Tab) {
			ui->focus = 0;
			ui->key = ui->key == XKB_KEY_Escape ? 0 : ui->key;
			changed = true;	/* commit */
		} else if (ui->text[0] && !(ui->mods & (UI_MOD_CTRL | UI_MOD_ALT | UI_MOD_SUPER))
			   && l + strlen(ui->text) < cap) {
			strcat(buf, ui->text);
			changed = true;
		}
		if (changed && ui->key != XKB_KEY_Return && ui->key != XKB_KEY_Tab)
			ui->key = 0;	/* consumed */
		ui->text[0] = 0;
	}
	ui_rect(ui, r, 8, ui->th.card);
	if (f) ui_border(ui, r, 8, ui->th.accent);
	else if (h) ui_border(ui, r, 8, ui->th.line);
	Rect in = R(r.x + 10, r.y, r.w - 20, r.h);
	int tw = 0;
	if (*buf) {
		/* show the tail when it does not fit */
		const char *s = buf;
		char dots[400];
		if (secret) {	/* one dot per character */
			size_t o = 0;
			while (*s && o + 4 < sizeof dots) { ui_utf8_next(&s); memcpy(dots + o, "\u2022", 3); o += 3; }
			dots[o] = 0;
			s = dots;
		}
		while (ui_text_width(ui->font, s) > in.w - 4 && *s)
			ui_utf8_next(&s);
		tw = ui_text(ui, ui->font, in.x, in.y + (in.h - ui->font->height) / 2, s, ui->th.fg, 0);
	} else if (placeholder && !f) {
		ui_text_in(ui, ui->font, in, placeholder, ui->th.dim, -1);
	}
	if (f)
		ui_rect(ui, R(in.x + tw + 1, r.y + 8, 2, r.h - 16), 1, ui->th.accent);
	return changed;
}

bool ui_input(Ui *ui, Rect r, char *buf, size_t cap, const char *placeholder)
{ return input(ui, r, buf, cap, placeholder, false); }
bool ui_password(Ui *ui, Rect r, char *buf, size_t cap, const char *placeholder)
{ return input(ui, r, buf, cap, placeholder, true); }

bool
ui_slider(Ui *ui, Rect r, int *v, int min, int max)
{
	int old = *v;
	Rect hit = R(r.x - 8, r.y - 6, r.w + 16, r.h + 12);
	if (ui_hover(ui, hit)) {
		if (ui->mdown || ui->clicked) {
			int nv = min + (int)((long)(ui->mx - r.x) * (max - min) / (r.w ? r.w : 1));
			*v = nv < min ? min : nv > max ? max : nv;
		}
		if (ui->scroll) {
			int st = (max - min) / 20 ? (max - min) / 20 : 1;
			*v -= ui->scroll * st;
			if (*v < min) *v = min;
			if (*v > max) *v = max;
		}
	}
	int cyy = r.y + r.h / 2;
	ui_rect(ui, R(r.x, cyy - 3, r.w, 6), 3, ui->th.line);
	int fx = r.x + (int)((long)(*v - min) * r.w / (max - min ? max - min : 1));
	ui_rect(ui, R(r.x, cyy - 3, fx - r.x, 6), 3, ui->th.accent);
	ui_rect(ui, R(fx - 8, cyy - 8, 16, 16), 8, ui->th.fg);
	return *v != old;
}

bool
ui_swatch(Ui *ui, Rect r, uint32_t rgba, bool selected)
{
	bool h = ui_hover(ui, r);
	ui_rect(ui, r, r.w / 2, rgba | 0xff);
	if (selected) ui_border(ui, R(r.x - 3, r.y - 3, r.w + 6, r.h + 6), r.w / 2 + 3, ui->th.fg);
	else if (h) ui_border(ui, R(r.x - 3, r.y - 3, r.w + 6, r.h + 6), r.w / 2 + 3, ui->th.dim);
	return h && ui->clicked;
}
