/* vanta-tray-menu N: el menú de un programa de la bandeja (com.canonical.dbusmenu),
 * pegado a su icono como los de vanta-popup. N = 0: la lista de todos los programas.
 * Sin dbusmenu se le pide al programa que abra el suyo (ContextMenu). */
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "tray.h"
#include "ui.h"

#define MENU "com.canonical.dbusmenu"
#define MAX_ROWS 64		/* lo que llega del bus tiene límite */
#define MAX_DEPTH 8
#define SHOWN 14		/* filas a la vista; el resto con la rueda o las flechas */
#define CALL_MS 1500
#define PAD 18

enum { TOG_NONE, TOG_CHECK, TOG_RADIO };
typedef struct {
	int id;			/* dbusmenu, o número del elemento en la lista */
	char label[104], icon[8];
	bool sep, disabled, sub;
	int toggle;
	bool on;
} Row;

static DBusConnection *bus;
static char dest[256], path[256], menu[256];
static Row rows[MAX_ROWS];
static int nrows, sel = -1, top, list;
static struct { int id; char label[104]; } stack[MAX_DEPTH];
static int depth;
static int act = -1, act_right;	/* lista: lo elegido */

static void
clean(char *out, size_t cap, const char *in, bool mnemonic)
{
	char tmp[256];
	size_t o = 0;
	for (; *in && o + 1 < sizeof tmp; in++) {
		if (mnemonic && *in == '_') {	/* "_Salir" -> "Salir", "__" -> "_" */
			if (in[1] != '_') continue;
			in++;
		}
		tmp[o++] = (unsigned char)*in < 0x20 || *in == 0x7f ? ' ' : *in;
	}
	tmp[o] = 0;
	ui_utf8_copy(out, cap, tmp, true);
}

/* ---- dbusmenu ------------------------------------------------------- */

static DBusMessage *
menu_call(const char *method)
{
	return dbus_message_new_method_call(dest, menu, MENU, method);
}

static void
about_to_show(dbus_int32_t id)
{
	DBusMessage *m = menu_call("AboutToShow");
	dbus_message_append_args(m, DBUS_TYPE_INT32, &id, DBUS_TYPE_INVALID);
	DBusMessage *r = tray_call(bus, m, CALL_MS);
	if (r) dbus_message_unref(r);
}

static void
menu_event(dbus_int32_t id, const char *what)
{
	dbus_int32_t zero = 0;
	dbus_uint32_t when = (dbus_uint32_t)time(NULL);
	DBusMessage *m = menu_call("Event");
	DBusMessageIter i, v;
	dbus_message_iter_init_append(m, &i);
	dbus_message_iter_append_basic(&i, DBUS_TYPE_INT32, &id);
	dbus_message_iter_append_basic(&i, DBUS_TYPE_STRING, &what);
	dbus_message_iter_open_container(&i, DBUS_TYPE_VARIANT, "i", &v);
	dbus_message_iter_append_basic(&v, DBUS_TYPE_INT32, &zero);
	dbus_message_iter_close_container(&i, &v);
	dbus_message_iter_append_basic(&i, DBUS_TYPE_UINT32, &when);
	dbus_message_set_no_reply(m, TRUE);
	dbus_connection_send(bus, m, NULL);
	dbus_connection_flush(bus);
	dbus_message_unref(m);
}

/* un hijo: (i a{sv} av). false = oculto o mal formado */
static bool
read_row(DBusMessageIter *var, Row *row)
{
	DBusMessageIter s, props, e, v;
	if (dbus_message_iter_get_arg_type(var) != DBUS_TYPE_STRUCT) return false;
	dbus_message_iter_recurse(var, &s);
	if (dbus_message_iter_get_arg_type(&s) != DBUS_TYPE_INT32) return false;
	*row = (Row){ 0 };
	dbus_message_iter_get_basic(&s, &row->id);
	if (!dbus_message_iter_next(&s) || dbus_message_iter_get_arg_type(&s) != DBUS_TYPE_ARRAY) return false;
	for (dbus_message_iter_recurse(&s, &props); dbus_message_iter_get_arg_type(&props) == DBUS_TYPE_DICT_ENTRY;
	     dbus_message_iter_next(&props)) {
		const char *key, *str = "";
		dbus_int32_t num = 0;
		dbus_bool_t b = TRUE;
		dbus_message_iter_recurse(&props, &e);
		if (dbus_message_iter_get_arg_type(&e) != DBUS_TYPE_STRING) continue;
		dbus_message_iter_get_basic(&e, &key);
		if (!dbus_message_iter_next(&e) || dbus_message_iter_get_arg_type(&e) != DBUS_TYPE_VARIANT) continue;
		dbus_message_iter_recurse(&e, &v);
		int t = dbus_message_iter_get_arg_type(&v);
		if (t == DBUS_TYPE_STRING) dbus_message_iter_get_basic(&v, &str);
		else if (t == DBUS_TYPE_INT32) dbus_message_iter_get_basic(&v, &num);
		else if (t == DBUS_TYPE_BOOLEAN) dbus_message_iter_get_basic(&v, &b);
		if (!strcmp(key, "label")) clean(row->label, sizeof row->label, str, true);
		else if (!strcmp(key, "visible") && !b) return false;
		else if (!strcmp(key, "enabled")) row->disabled = !b;
		else if (!strcmp(key, "type")) row->sep = !strcmp(str, "separator");
		else if (!strcmp(key, "toggle-type"))
			row->toggle = !strcmp(str, "checkmark") ? TOG_CHECK : !strcmp(str, "radio") ? TOG_RADIO : TOG_NONE;
		else if (!strcmp(key, "toggle-state")) row->on = num == 1;
		else if (!strcmp(key, "children-display")) row->sub = !strcmp(str, "submenu");
	}
	return true;
}

/* un nivel por vez: así ni el tamaño ni la profundidad dependen del programa */
static bool
load_level(dbus_int32_t parent)
{
	dbus_int32_t one = 1;
	const char **none = NULL;
	about_to_show(parent);
	DBusMessage *m = menu_call("GetLayout");
	dbus_message_append_args(m, DBUS_TYPE_INT32, &parent, DBUS_TYPE_INT32, &one,
				 DBUS_TYPE_ARRAY, DBUS_TYPE_STRING, &none, 0, DBUS_TYPE_INVALID);
	DBusMessage *r = tray_call(bus, m, CALL_MS);
	if (!r) return false;
	DBusMessageIter i, s, kids, v;
	bool ok = false;
	/* u (i a{sv} av) */
	if (dbus_message_iter_init(r, &i) && dbus_message_iter_next(&i) &&
	    dbus_message_iter_get_arg_type(&i) == DBUS_TYPE_STRUCT) {
		dbus_message_iter_recurse(&i, &s);
		if (dbus_message_iter_next(&s) && dbus_message_iter_next(&s) &&
		    dbus_message_iter_get_arg_type(&s) == DBUS_TYPE_ARRAY) {
			nrows = 0;
			ok = true;
			for (dbus_message_iter_recurse(&s, &kids);
			     nrows < MAX_ROWS && dbus_message_iter_get_arg_type(&kids) == DBUS_TYPE_VARIANT;
			     dbus_message_iter_next(&kids)) {
				dbus_message_iter_recurse(&kids, &v);
				if (read_row(&v, &rows[nrows])) nrows++;
			}
		}
	}
	dbus_message_unref(r);
	if (ok) menu_event(parent, "opened");
	return ok;
}

/* la lista de programas sale del archivo de estado: "N glifo estado título" */
static void
load_list(void)
{
	char file[512], line[256];
	const char *rt = getenv("XDG_RUNTIME_DIR");
	snprintf(file, sizeof file, "%s/vanta-tray", rt ? rt : "");
	FILE *f = fopen(file, "r");
	while (f && nrows < MAX_ROWS && fgets(line, sizeof line, f)) {
		Row *r = &rows[nrows];
		int n = 0;
		line[strcspn(line, "\n")] = 0;
		*r = (Row){ 0 };
		if (sscanf(line, "%d %7s %*s %n", &r->id, r->icon, &n) != 2 || !n) continue;
		clean(r->label, sizeof r->label, line + n, false);
		nrows++;
	}
	if (f) fclose(f);
}

/* ---- ventana -------------------------------------------------------- */

static bool
pickable(int i)
{
	return i >= 0 && i < nrows && !rows[i].sep && !rows[i].disabled;
}

static int
row_h(int i)
{
	return rows[i].sep ? 9 : 40;
}

static int
menu_height(void)
{
	int h = depth ? 40 + 9 : 0;
	for (int i = top; i < nrows && i < top + SHOWN; i++) h += row_h(i);
	return (h ? h : 40) + 20;
}

static void
step(int dir)
{
	for (int k = 0, i = sel; k < nrows; k++) {
		i = i < 0 ? (dir > 0 ? 0 : nrows - 1) : (i + dir + nrows) % nrows;
		if (pickable(i)) { sel = i; break; }
	}
	if (sel >= 0 && sel < top) top = sel;
	if (sel >= top + SHOWN) top = sel - SHOWN + 1;
}

static void
back(void)
{
	if (!depth) return;
	int from = stack[--depth].id;
	load_level(depth ? stack[depth - 1].id : 0);
	sel = -1;
	top = 0;
	for (int i = 0; i < nrows; i++)
		if (rows[i].id == from) sel = i;
	if (sel >= SHOWN) top = sel - SHOWN + 1;
}

static void
choose(Ui *ui, int i, bool by_key)
{
	if (!pickable(i)) return;
	Row *r = &rows[i];
	if (list) {
		act = r->id;
		ui_quit(ui);
	} else if (r->sub) {
		if (depth >= MAX_DEPTH) return;
		stack[depth].id = r->id;
		snprintf(stack[depth].label, sizeof stack[depth].label, "%s", r->label);
		depth++;
		if (!load_level(r->id)) nrows = 0;
		sel = -1;
		top = 0;
		if (by_key) step(1);
	} else {
		menu_event(r->id, "clicked");
		ui_quit(ui);
	}
}

/* como list_row de vanta-popup */
static bool
draw_row(Ui *ui, int y, const char *icon, const char *label, const char *right, bool active, bool disabled)
{
	Rect r = R(PAD - 8, y, ui->w - 2 * PAD + 16, 38);
	bool h = !disabled && ui_hover(ui, r);
	if (active) ui_rect(ui, r, 9, ui->th.card);
	else if (h) ui_rect(ui, r, 9, ui->th.panel);
	if (icon && *icon) ui_text_in(ui, ui->font_icon, R(r.x + 8, r.y, 22, r.h), icon, active ? ui->th.accent : ui->th.dim, 0);
	ui_text_in(ui, ui->font, R(r.x + 38, r.y, r.w - (right ? 66 : 46), r.h), label, disabled ? ui->th.dim : ui->th.fg, -1);
	if (right) ui_text_in(ui, ui->font_icon, R(r.x + r.w - 30, r.y, 22, r.h), right, ui->th.dim, 1);
	return h && (ui->clicked || ui->rclicked);
}

static void
frame(Ui *ui, void *data)
{
	(void)data;
	static int px = -1, py = -1;
	if (ui->key == XKB_KEY_Escape) { if (depth) back(); else ui_quit(ui); ui->key = 0; }
	if (ui->key == XKB_KEY_Down || ui->key == XKB_KEY_Tab) step(1);
	if (ui->key == XKB_KEY_Up || ui->key == XKB_KEY_ISO_Left_Tab) step(-1);
	if (ui->key == XKB_KEY_Left || ui->key == XKB_KEY_BackSpace) back();
	if (ui->key == XKB_KEY_Right && pickable(sel) && rows[sel].sub) choose(ui, sel, true);
	else if (ui->key == XKB_KEY_Return || ui->key == XKB_KEY_KP_Enter) choose(ui, sel, true);
	if (ui->scroll && nrows > SHOWN) {
		top += ui->scroll > 0 ? 1 : -1;
		top = top < 0 ? 0 : top > nrows - SHOWN ? nrows - SHOWN : top;
		ui->dirty = true;
	}

	/* el ratón marca solo si se mueve, para no quitarle la marca al teclado */
	bool moved = px >= 0 && (ui->mx != px || ui->my != py);
	px = ui->mx;
	py = ui->my;

	int y = 10, went_back = 0, picked = -1;
	if (depth) {
		if (draw_row(ui, y, "\U000f0141", stack[depth - 1].label, NULL, false, false)) went_back = 1;
		ui_rect(ui, R(PAD, y + 43, ui->w - 2 * PAD, 1), 0, ui->th.line);
		y += 49;
	}
	if (!nrows) ui_text_in(ui, ui->font, R(PAD, y, ui->w - 2 * PAD, 38), "Nada aquí", ui->th.dim, 0);
	for (int i = top; i < nrows && i < top + SHOWN; i++) {
		Row *r = &rows[i];
		if (r->sep) {
			ui_rect(ui, R(PAD, y + 4, ui->w - 2 * PAD, 1), 0, ui->th.line);
			y += row_h(i);
			continue;
		}
		const char *icon = r->toggle == TOG_CHECK ? (r->on ? "\U000f0132" : "\U000f0131") :
				   r->toggle == TOG_RADIO ? (r->on ? "\U000f0134" : "\U000f0130") : r->icon;
		if (moved && !r->disabled && ui_hover(ui, R(PAD - 8, y, ui->w - 2 * PAD + 16, 38))) sel = i;
		if (draw_row(ui, y, icon, r->label, r->sub ? "\U000f0142" : NULL, sel == i, r->disabled)) {
			picked = i;
			act_right = ui->rclicked;
		}
		y += row_h(i);
	}
	/* después de dibujar: cambian las filas */
	if (went_back) { back(); ui->dirty = true; }
	else if (picked >= 0) { choose(ui, picked, false); ui->dirty = true; }
}

static int
idle(Ui *ui, void *data)
{
	(void)data;
	if (menu_height() != ui->h) ui_resize(ui, ui->w, menu_height());
	return -1;
}

int
main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "uso: vanta-tray-menu N (0 = lista)\n");
		return 1;
	}
	int num = atoi(argv[1]);
	/* el mismo icono lo cierra; otro lo cambia */
	char mode[512], prev[16] = "";
	const char *rt = getenv("XDG_RUNTIME_DIR");
	snprintf(mode, sizeof mode, "%s/vanta-tray-menu.n", rt ? rt : "/tmp");
	FILE *f = fopen(mode, "r");
	if (f) { if (fgets(prev, sizeof prev, f)) prev[strcspn(prev, "\n")] = 0; fclose(f); }
	if (ui_toggle_instance("vanta-tray-menu") && atoi(prev) == num)
		return 0;
	if ((f = fopen(mode, "w"))) { fprintf(f, "%d\n", num); fclose(f); }

	const char *ex = getenv("VANTA_X"), *ey = getenv("VANTA_Y");
	conf_load();
	list = !num;
	if (list) load_list();
	else {
		if (!(bus = tray_bus())) return 1;
		dbus_int32_t n = num;
		DBusMessage *m = dbus_message_new_method_call(TRAY_NAME, TRAY_PATH, TRAY_NAME, "Info");
		dbus_message_append_args(m, DBUS_TYPE_INT32, &n, DBUS_TYPE_INVALID);
		dbus_message_set_auto_start(m, FALSE);
		DBusMessage *r = tray_call(bus, m, CALL_MS);
		const char *d, *p, *mn;
		if (!r || !dbus_message_get_args(r, NULL, DBUS_TYPE_STRING, &d, DBUS_TYPE_STRING, &p,
						 DBUS_TYPE_STRING, &mn, DBUS_TYPE_INVALID))
			return 1;
		snprintf(dest, sizeof dest, "%s", d);
		snprintf(path, sizeof path, "%s", p);
		snprintf(menu, sizeof menu, "%s", mn);
		dbus_message_unref(r);
		if (!*menu || !strcmp(menu, "/") || !strcmp(menu, "/NO_DBUSMENU") || !load_level(0) || !nrows) {
			dbus_int32_t x = ex ? atoi(ex) : 0, y = ey ? atoi(ey) : 0;
			m = dbus_message_new_method_call(dest, path, TRAY_ITEM, "ContextMenu");
			dbus_message_append_args(m, DBUS_TYPE_INT32, &x, DBUS_TYPE_INT32, &y, DBUS_TYPE_INVALID);
			if ((r = tray_call(bus, m, CALL_MS))) dbus_message_unref(r);
			unlink(mode);
			return 0;
		}
	}

	UiAnchor at = {
		.x = ex ? atoi(ex) : 100000,	/* sin clic: arriba a la derecha */
		.y = ey ? atoi(ey) : ui_bar_space() + 4,
		.edge = ui_bar_edge(),
		.margin = getenv("VANTA_MARGIN") ? atoi(getenv("VANTA_MARGIN")) : 10,
		.output = getenv("VANTA_OUTPUT"),
		.close_outside = true,
	};
	Ui ui;
	if (ui_init_at(&ui, "vanta-tray-menu", 280, menu_height(), &at) < 0)
		return 1;
	if (!ex) step(1);	/* abierto sin ratón: el teclado ya tiene dónde empezar */
	ui_run(&ui, frame, idle, NULL);
	ui_finish(&ui);
	unlink(mode);
	if (act >= 0) {
		char n[16];
		snprintf(n, sizeof n, "%d", act);
		if (act_right) execlp("vanta-tray-menu", "vanta-tray-menu", n, (char *)NULL);
		else execlp("vanta-tray", "vanta-tray", "activate", n, (char *)NULL);
		return 1;
	}
	return 0;
}
