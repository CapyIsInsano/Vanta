/* vanta-settings: pestaña Atajos de teclado (keys.conf) */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon.h>

#include "set.h"

static const char *
keys_path(void)
{
	static char p[512];
	snprintf(p, sizeof p, "%s", conf_path());
	char *sl = strrchr(p, '/');
	if (sl) strcpy(sl + 1, "keys.conf");
	return p;
}

/* lo que no cabe (o sobra) no se recorta: la línea se guarda como estaba */
static void
keep_line(const char *line)
{
	size_t a = s.keys_raw ? strlen(s.keys_raw) : 0, b = strlen(line);
	char *p = realloc(s.keys_raw, a + b + 2);
	if (!p) return;
	memcpy(p + a, line, b);
	strcpy(p + a + b, "\n");
	s.keys_raw = p;
}

void
load_keys(void)
{
	s.nkeys = 0;
	*s.keys_mark = 0;
	free(s.keys_raw);
	s.keys_raw = NULL;
	FILE *f = fopen(keys_path(), "r");
	if (!f) {
		/* first run: let vanta-dwl create it from dwl's config.h or defaults */
		if (system("vanta-dwl init >/dev/null 2>&1")) {}
		f = fopen(keys_path(), "r");
	}
	char *line = NULL;
	size_t cap = 0;
	while (f && getline(&line, &cap, f) >= 0) {
		line[strcspn(line, "\n")] = 0;
		char *p = line;
		while (isspace((unsigned char)*p)) p++;
		if (!strncmp(p, "# vanta-extras", 14)) snprintf(s.keys_mark, sizeof s.keys_mark, "%s", p);
		if (!*p || *p == '#') continue;
		char *sp = p + strcspn(p, " \t");
		size_t cl = (size_t)(sp - p);
		while (isspace((unsigned char)*sp)) sp++;
		if (s.nkeys >= MAX_KEYS || cl >= sizeof s.keys[0].combo || !*sp || strlen(sp) >= sizeof s.keys[0].action) {
			keep_line(line);
			continue;
		}
		Key *k = &s.keys[s.nkeys++];
		snprintf(k->combo, sizeof k->combo, "%.*s", (int)cl, p);
		strcpy(k->action, sp);
	}
	free(line);
	if (f) fclose(f);
	s.keys_dirty = false;
}

bool
save_keys(void)
{
	Save sv;
	FILE *f = save_open(&sv, keys_path(), 0);
	if (!f) return false;
	fprintf(f, "# Vanta keybinds: COMBO ACCION [ARGS]\n"
		   "# COMBO: MOD+SHIFT+CTRL+ALT+SUPER+Tecla (MOD = el MODKEY de dwl)\n"
		   "# ACCIONES: spawn CMD, killclient, quit, focusstack +1|-1, incnmaster +1|-1,\n"
		   "#   setmfact +0.05|-0.05, zoom, view N|all, tag N|all, toggleview N, toggletag N,\n"
		   "#   setlayout tile|float|monocle, togglefloating, togglefullscreen,\n"
		   "#   focusmon left|right, tagmon left|right, overview\n"
		   "# Generado por vanta-settings. Aplica con: vanta-dwl apply\n%s\n\n", s.keys_mark);
	for (int i = 0; i < s.nkeys; i++)
		if (*s.keys[i].combo && *s.keys[i].action)
			fprintf(f, "%-24s %s\n", s.keys[i].combo, s.keys[i].action);
	if (s.keys_raw) fputs(s.keys_raw, f);
	if (!save_close(&sv, f)) return false;	/* disco lleno: se queda el archivo de antes */
	s.keys_dirty = false;
	return true;
}

/* MOD is whatever MODKEY is (Alt or Super); the other one is written out */
static void
format_combo(Ui *ui, char *out, size_t cap)
{
	char name[64];
	uint32_t k = ui->key;
	if (k >= 'A' && k <= 'Z') k = k - 'A' + 'a';
	xkb_keysym_get_name(k, name, sizeof name);
	bool super_mod = !strcmp(conf_get("MODKEY", "alt"), "super");
	bool alt = ui->mods & UI_MOD_ALT, sup = ui->mods & UI_MOD_SUPER;
	bool mod = super_mod ? sup : alt;
	snprintf(out, cap, "%s%s%s%s%s",
		 mod ? "MOD+" : "",
		 ui->mods & UI_MOD_SHIFT ? "SHIFT+" : "",
		 ui->mods & UI_MOD_CTRL ? "CTRL+" : "",
		 super_mod && alt ? "ALT+" : "",
		 !super_mod && sup ? "SUPER+" : "");
	size_t l = strlen(out);
	snprintf(out + l, cap - l, "%s", name);
}

static bool
is_modifier(uint32_t k)
{
	return (k >= XKB_KEY_Shift_L && k <= XKB_KEY_Hyper_R) || k == XKB_KEY_ISO_Level3_Shift;
}

void
page_keys(Ui *ui)
{
	/* capture a combo for row s.capture */
	if (s.capture >= 0 && ui->key && !is_modifier(ui->key)) {
		if (ui->key == XKB_KEY_Escape && !ui->mods) s.capture = -1;
		else {
			format_combo(ui, s.keys[s.capture].combo, sizeof s.keys[0].combo);
			s.keys_dirty = true;
			s.capture = -1;
		}
		ui->key = 0;
	}

	ui_text(ui, ui->font_small, CX, cy, "Clic en la combinación para grabar otra. Aplicar recompila dwl (sus atajos van compilados).", ui->th.dim, CW);
	cy += 30;
	int del = -1, up = -1, down = -1;
	for (int i = 0; i < s.nkeys; i++) {
		Key *k = &s.keys[i];
		Rect chip = R(CX, cy + 6, 190, 34);
		bool h = ui_hover(ui, chip);
		ui_rect(ui, chip, 8, s.capture == i ? ui->th.accent : (h ? ui->th.line : ui->th.card));
		ui_text_in(ui, ui->font, R(chip.x + 10, chip.y, chip.w - 20, chip.h),
			   s.capture == i ? "pulsa la combinación…" : k->combo,
			   s.capture == i ? ui->th.accent_fg : ui->th.fg, -1);
		if (h && ui->clicked) { s.capture = s.capture == i ? -1 : i; ui->clicked = false; }

		if (ui_input(ui, R(CX + 202, cy + 6, CW - 202 - 118, 34), k->action, sizeof k->action, "acción, p. ej. spawn kitty"))
			s.keys_dirty = true;
		int bx = CX + CW - 110;
		if (ui_button(ui, R(bx, cy + 6, 34, 34), "\U000f005d", false)) up = i;
		if (ui_button(ui, R(bx + 38, cy + 6, 34, 34), "\U000f0045", false)) down = i;
		if (ui_button(ui, R(bx + 76, cy + 6, 34, 34), "\U000f0156", false)) del = i;
		cy += 44;
	}
	if (up > 0) { Key t = s.keys[up]; s.keys[up] = s.keys[up - 1]; s.keys[up - 1] = t; s.keys_dirty = true; }
	if (down >= 0 && down < s.nkeys - 1) { Key t = s.keys[down]; s.keys[down] = s.keys[down + 1]; s.keys[down + 1] = t; s.keys_dirty = true; }
	if (del >= 0) { memmove(&s.keys[del], &s.keys[del + 1], sizeof(Key) * (s.nkeys - del - 1)); s.nkeys--; s.keys_dirty = true; }
	cy += 10;
	if (ui_button(ui, R(CX, cy, 130, 34), "+ Añadir", false) && s.nkeys < MAX_KEYS) {
		memset(&s.keys[s.nkeys], 0, sizeof(Key));
		s.capture = s.nkeys++;
		s.keys_dirty = true;
	}
	if (ui_button(ui, R(CX + 140, cy, 170, 34), "Restaurar defecto", false)) {
		if (system("vanta-dwl defaults >/dev/null 2>&1")) {}
		load_keys();
		toast("Atajos restaurados%s", "");
	}
	if (ui_button(ui, R(CX + CW - 300, cy, 140, 34), "Guardar", false)) {
		if (save_keys()) toast("Guardado en %s", keys_path());
		else toast("No pude guardar %s", keys_path());
	}
	if (ui_button(ui, R(CX + CW - 150, cy, 150, 34), "Aplicar", true)) {
		if (save_keys()) {
			in_terminal("vanta-dwl apply");
			toast("Recompilando dwl en la terminal; los atajos nuevos valen al reiniciar la sesión%s", "");
		} else toast("No pude guardar los atajos: no aplico%s", "");
	}
	cy += 50;
}
