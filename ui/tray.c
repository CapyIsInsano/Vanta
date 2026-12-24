/* vanta-tray: la bandeja del sistema (StatusNotifierItem). Es el watcher y el host;
 * si ya hay otro watcher, solo host. Deja en $XDG_RUNTIME_DIR/vanta-tray una línea por
 * elemento ("número glifo estado título") que pinta vanta-status. Solo libdbus.
 *   vanta-tray [start]                 demonio (start: vuelve cuando ya está listo)
 *   vanta-tray activate|secondary|menu N
 *   vanta-tray quit */
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "glyphs.h"
#include "tray.h"

#define WATCHER "org.kde.StatusNotifierWatcher"
#define WPATH "/StatusNotifierWatcher"
#define PROPS "org.freedesktop.DBus.Properties"
#define BUS "org.freedesktop.DBus"
#define MAX_ITEMS 32
#define CALL_MS 2000
#define GENERIC "\U000f08c6"	/* aplicación desconocida */

extern char **environ;

typedef struct {
	int num;			/* 0 = hueco libre */
	char dest[256], path[256], owner[256], menu[256];
	char glyph[8], title[88];
	bool ready, passive, attention, is_menu, busy, again;
} Item;

static DBusConnection *bus;
static Item items[MAX_ITEMS];
static int last_num;
static bool watcher, running = true, changed;
static char state[512], drawn[2048];	/* drawn: lo que se ve en la barra */
static char host[64];

/* ---- estado -------------------------------------------------------- */

static void
spawn_refresh(void)
{
	char *argv[] = { "vanta-status", "-r", NULL };
	posix_spawnattr_t at;
	sigset_t def;
	sigemptyset(&def);
	sigaddset(&def, SIGCHLD);
	posix_spawnattr_init(&at);
	posix_spawnattr_setsigdefault(&at, &def);
	posix_spawnattr_setflags(&at, POSIX_SPAWN_SETSIGDEF);
	pid_t pid;
	posix_spawnp(&pid, argv[0], NULL, &at, argv, environ);
	posix_spawnattr_destroy(&at);
}

static void
write_state(void)
{
	char tmp[540], bar[sizeof drawn] = "";
	size_t o = 0;
	snprintf(tmp, sizeof tmp, "%s.XXXXXX", state);
	int fd = mkstemp(tmp);	/* 600 */
	if (fd < 0) return;
	for (int i = 0; i < MAX_ITEMS; i++) {
		Item *it = &items[i];
		if (!it->num || !it->ready || it->passive) continue;
		const char *st = it->attention ? "NeedsAttention" : "Active";
		dprintf(fd, "%d %s %s %s\n", it->num, it->glyph, st, it->title);
		o += (size_t)snprintf(bar + o, sizeof bar - o, "%d %s %s\n", it->num, it->glyph, st);
	}
	close(fd);
	if (rename(tmp, state)) { unlink(tmp); return; }
	/* la barra no enseña el título: un título que cambia sin parar no la redibuja */
	if (strcmp(bar, drawn)) {
		memcpy(drawn, bar, sizeof drawn);
		spawn_refresh();
	}
}

/* texto ajeno: sin caracteres de control (cada elemento es una línea) y sin partir utf-8 */
static void
clean(char *out, size_t cap, const char *in)
{
	size_t o = 0;
	for (; *in && o + 1 < cap; in++) {
		unsigned char c = (unsigned char)*in;
		out[o++] = c < 0x20 || c == 0x7f ? ' ' : *in;
	}
	if (*in)
		while (o && ((unsigned char)*in & 0xc0) == 0x80) { in--; o--; }
	out[o] = 0;
}

/* ---- elementos ------------------------------------------------------ */

static Item *
by_num(int num)
{
	for (int i = 0; num > 0 && i < MAX_ITEMS; i++)
		if (items[i].num == num) return &items[i];
	return NULL;
}

static void
emit(const char *signal_name, const char *arg)
{
	DBusMessage *m = dbus_message_new_signal(WPATH, WATCHER, signal_name);
	if (arg) dbus_message_append_args(m, DBUS_TYPE_STRING, &arg, DBUS_TYPE_INVALID);
	dbus_connection_send(bus, m, NULL);
	dbus_message_unref(m);
}

static void
drop(Item *it)
{
	char id[520];
	snprintf(id, sizeof id, "%s%s", it->dest, it->path);
	it->num = 0;
	changed = true;
	if (watcher) emit("StatusNotifierItemUnregistered", id);
}

/* pide sin esperar; la respuesta llega a fn (o el error a los CALL_MS) */
static bool
ask(DBusMessage *m, DBusPendingCallNotifyFunction fn, void *data, DBusFreeFunction free_data)
{
	DBusPendingCall *p = NULL;
	bool ok = m && dbus_connection_send_with_reply(bus, m, &p, CALL_MS) && p &&
		  dbus_pending_call_set_notify(p, fn, data, free_data);
	if (p) dbus_pending_call_unref(p);
	if (m) dbus_message_unref(m);
	return ok;
}

static void fetch(Item *it);

static void
got_props(DBusPendingCall *p, void *data)
{
	Item *it = by_num((int)(intptr_t)data);
	DBusMessage *r = dbus_pending_call_steal_reply(p);
	if (!it) goto out;
	it->busy = false;
	DBusMessageIter m, a;
	if (dbus_message_get_type(r) != DBUS_MESSAGE_TYPE_METHOD_RETURN || !dbus_message_iter_init(r, &m) ||
	    dbus_message_iter_get_arg_type(&m) != DBUS_TYPE_ARRAY)
		goto again;
	const char *id = "", *title = "", *tip = "", *icon = "", *status = "", *menu = "";
	dbus_bool_t is_menu = FALSE;
	for (dbus_message_iter_recurse(&m, &a); dbus_message_iter_get_arg_type(&a) == DBUS_TYPE_DICT_ENTRY;
	     dbus_message_iter_next(&a)) {
		DBusMessageIter e, v;
		const char *key;
		dbus_message_iter_recurse(&a, &e);
		if (dbus_message_iter_get_arg_type(&e) != DBUS_TYPE_STRING) continue;
		dbus_message_iter_get_basic(&e, &key);
		dbus_message_iter_next(&e);
		if (dbus_message_iter_get_arg_type(&e) != DBUS_TYPE_VARIANT) continue;
		dbus_message_iter_recurse(&e, &v);
		int t = dbus_message_iter_get_arg_type(&v);
		if (t == DBUS_TYPE_STRING) {
			if (!strcmp(key, "Id")) dbus_message_iter_get_basic(&v, &id);
			else if (!strcmp(key, "Title")) dbus_message_iter_get_basic(&v, &title);
			else if (!strcmp(key, "IconName")) dbus_message_iter_get_basic(&v, &icon);
			else if (!strcmp(key, "Status")) dbus_message_iter_get_basic(&v, &status);
		} else if (t == DBUS_TYPE_OBJECT_PATH && !strcmp(key, "Menu")) {
			dbus_message_iter_get_basic(&v, &menu);
		} else if (t == DBUS_TYPE_BOOLEAN && !strcmp(key, "ItemIsMenu")) {
			dbus_message_iter_get_basic(&v, &is_menu);
		} else if (t == DBUS_TYPE_STRUCT && !strcmp(key, "ToolTip")) {	/* (s a(iiay) s s) */
			DBusMessageIter s;
			dbus_message_iter_recurse(&v, &s);
			if (dbus_message_iter_next(&s) && dbus_message_iter_next(&s) &&
			    dbus_message_iter_get_arg_type(&s) == DBUS_TYPE_STRING)
				dbus_message_iter_get_basic(&s, &tip);
		}
	}
	it->ready = true;
	it->passive = !strcmp(status, "Passive");
	it->attention = !strcmp(status, "NeedsAttention");
	it->is_menu = is_menu;
	snprintf(it->menu, sizeof it->menu, "%s", menu);
	clean(it->title, sizeof it->title, *title ? title : *tip ? tip : id);
	/* Electron se presenta como chrome_status_icon_N: eso no dice qué app es */
	if (!strncmp(id, "chrome_status_icon", 18)) id = "";
	const char *g = vanta_app_glyph(title, tip);
	if (!g) g = vanta_app_glyph(id, icon);
	snprintf(it->glyph, sizeof it->glyph, "%s", g ? g : GENERIC);
	changed = true;
again:
	if (it->again) { it->again = false; fetch(it); }
out:
	dbus_message_unref(r);
}

/* una sola petición a la vez por elemento, aunque mande señales sin parar */
static void
fetch(Item *it)
{
	if (it->busy) { it->again = true; return; }
	const char *iface = TRAY_ITEM;
	DBusMessage *m = dbus_message_new_method_call(it->dest, it->path, PROPS, "GetAll");
	dbus_message_append_args(m, DBUS_TYPE_STRING, &iface, DBUS_TYPE_INVALID);
	it->busy = ask(m, got_props, (void *)(intptr_t)it->num, NULL);
}

static void
got_owner(DBusPendingCall *p, void *data)
{
	Item *it = by_num((int)(intptr_t)data);
	DBusMessage *r = dbus_pending_call_steal_reply(p);
	const char *owner;
	if (it) {
		if (dbus_message_get_type(r) == DBUS_MESSAGE_TYPE_METHOD_RETURN &&
		    dbus_message_get_args(r, NULL, DBUS_TYPE_STRING, &owner, DBUS_TYPE_INVALID)) {
			snprintf(it->owner, sizeof it->owner, "%s", owner);
			fetch(it);
		} else drop(it);
	}
	dbus_message_unref(r);
}

/* arg: nombre de bus, ruta de objeto (Ayatana: el nombre es quien llama) o las dos juntas */
static void
add_item(const char *arg, const char *sender)
{
	char dest[256], path[256] = "/StatusNotifierItem";
	const char *slash = strchr(arg, '/');
	if (strlen(arg) >= sizeof dest) return;
	if (slash == arg) {
		if (!sender) return;
		snprintf(dest, sizeof dest, "%s", sender);
		snprintf(path, sizeof path, "%s", arg);
	} else {
		snprintf(dest, sizeof dest, "%.*s", slash ? (int)(slash - arg) : (int)strlen(arg), arg);
		if (slash) snprintf(path, sizeof path, "%s", slash);
	}
	if (!dbus_validate_bus_name(dest, NULL) || !dbus_validate_path(path, NULL)) return;

	Item *it = NULL;
	for (int i = 0; i < MAX_ITEMS; i++) {
		if (items[i].num && !strcmp(items[i].dest, dest) && !strcmp(items[i].path, path)) {
			fetch(&items[i]);
			return;
		}
		if (!items[i].num && !it) it = &items[i];
	}
	if (!it) return;
	*it = (Item){ .num = ++last_num };
	snprintf(it->dest, sizeof it->dest, "%s", dest);
	snprintf(it->path, sizeof it->path, "%s", path);
	const char *name = it->dest;
	DBusMessage *m = dbus_message_new_method_call(BUS, "/org/freedesktop/DBus", BUS, "GetNameOwner");
	dbus_message_append_args(m, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID);
	ask(m, got_owner, (void *)(intptr_t)it->num, NULL);
	if (watcher) {
		char id[520];
		snprintf(id, sizeof id, "%s%s", dest, path);
		emit("StatusNotifierItemRegistered", id);
	}
}

/* ---- otro watcher: somos solo host --------------------------------- */

static void
got_list(DBusPendingCall *p, void *data)
{
	(void)data;
	DBusMessage *r = dbus_pending_call_steal_reply(p);
	DBusMessageIter m, v, a;
	if (dbus_message_get_type(r) == DBUS_MESSAGE_TYPE_METHOD_RETURN && dbus_message_iter_init(r, &m) &&
	    dbus_message_iter_get_arg_type(&m) == DBUS_TYPE_VARIANT) {
		dbus_message_iter_recurse(&m, &v);
		if (dbus_message_iter_get_arg_type(&v) == DBUS_TYPE_ARRAY &&
		    dbus_message_iter_get_element_type(&v) == DBUS_TYPE_STRING)
			for (dbus_message_iter_recurse(&v, &a); dbus_message_iter_get_arg_type(&a) == DBUS_TYPE_STRING;
			     dbus_message_iter_next(&a)) {
				const char *s;
				dbus_message_iter_get_basic(&a, &s);
				add_item(s, NULL);
			}
	}
	dbus_message_unref(r);
}

static void
join_watcher(void)
{
	const char *h = host, *iface = WATCHER, *prop = "RegisteredStatusNotifierItems";
	DBusMessage *m = dbus_message_new_method_call(WATCHER, WPATH, WATCHER, "RegisterStatusNotifierHost");
	dbus_message_append_args(m, DBUS_TYPE_STRING, &h, DBUS_TYPE_INVALID);
	dbus_message_set_no_reply(m, TRUE);
	dbus_connection_send(bus, m, NULL);
	dbus_message_unref(m);
	m = dbus_message_new_method_call(WATCHER, WPATH, PROPS, "Get");
	dbus_message_append_args(m, DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &prop, DBUS_TYPE_INVALID);
	ask(m, got_list, NULL, NULL);
}

/* ---- llamadas que nos hacen ----------------------------------------- */

static void
put_property(DBusMessageIter *out, const char *name)
{
	DBusMessageIter v, a;
	if (!strcmp(name, "RegisteredStatusNotifierItems")) {
		dbus_message_iter_open_container(out, DBUS_TYPE_VARIANT, "as", &v);
		dbus_message_iter_open_container(&v, DBUS_TYPE_ARRAY, "s", &a);
		for (int i = 0; i < MAX_ITEMS; i++) {
			if (!items[i].num) continue;
			char id[520];
			const char *s = id;
			snprintf(id, sizeof id, "%s%s", items[i].dest, items[i].path);
			dbus_message_iter_append_basic(&a, DBUS_TYPE_STRING, &s);
		}
		dbus_message_iter_close_container(&v, &a);
	} else if (!strcmp(name, "IsStatusNotifierHostRegistered")) {
		dbus_bool_t yes = TRUE;
		dbus_message_iter_open_container(out, DBUS_TYPE_VARIANT, "b", &v);
		dbus_message_iter_append_basic(&v, DBUS_TYPE_BOOLEAN, &yes);
	} else {
		dbus_int32_t zero = 0;
		dbus_message_iter_open_container(out, DBUS_TYPE_VARIANT, "i", &v);
		dbus_message_iter_append_basic(&v, DBUS_TYPE_INT32, &zero);
	}
	dbus_message_iter_close_container(out, &v);
}

static const char *prop_names[] = { "RegisteredStatusNotifierItems", "IsStatusNotifierHostRegistered", "ProtocolVersion" };

static const char *introspect =
	"<node><interface name='" WATCHER "'>"
	"<method name='RegisterStatusNotifierItem'><arg type='s' direction='in'/></method>"
	"<method name='RegisterStatusNotifierHost'><arg type='s' direction='in'/></method>"
	"<property name='RegisteredStatusNotifierItems' type='as' access='read'/>"
	"<property name='IsStatusNotifierHostRegistered' type='b' access='read'/>"
	"<property name='ProtocolVersion' type='i' access='read'/>"
	"<signal name='StatusNotifierItemRegistered'><arg type='s'/></signal>"
	"<signal name='StatusNotifierItemUnregistered'><arg type='s'/></signal>"
	"<signal name='StatusNotifierHostRegistered'/></interface>"
	"<interface name='" PROPS "'>"
	"<method name='Get'><arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='v' direction='out'/></method>"
	"<method name='GetAll'><arg type='s' direction='in'/><arg type='a{sv}' direction='out'/></method>"
	"</interface></node>";

static DBusMessage *
watcher_call(DBusMessage *m)
{
	const char *a = NULL, *b = NULL;
	DBusMessage *r = NULL;
	DBusMessageIter i, d, e;
	if (dbus_message_is_method_call(m, WATCHER, "RegisterStatusNotifierItem") &&
	    dbus_message_get_args(m, NULL, DBUS_TYPE_STRING, &a, DBUS_TYPE_INVALID)) {
		add_item(a, dbus_message_get_sender(m));
		r = dbus_message_new_method_return(m);
	} else if (dbus_message_is_method_call(m, WATCHER, "RegisterStatusNotifierHost")) {
		emit("StatusNotifierHostRegistered", NULL);
		r = dbus_message_new_method_return(m);
	} else if (dbus_message_is_method_call(m, PROPS, "Get") &&
		   dbus_message_get_args(m, NULL, DBUS_TYPE_STRING, &a, DBUS_TYPE_STRING, &b, DBUS_TYPE_INVALID)) {
		for (int k = 0; k < 3; k++)
			if (!strcmp(b, prop_names[k])) {
				r = dbus_message_new_method_return(m);
				dbus_message_iter_init_append(r, &i);
				put_property(&i, b);
			}
		if (!r) r = dbus_message_new_error(m, DBUS_ERROR_UNKNOWN_PROPERTY, b);
	} else if (dbus_message_is_method_call(m, PROPS, "GetAll")) {
		r = dbus_message_new_method_return(m);
		dbus_message_iter_init_append(r, &i);
		dbus_message_iter_open_container(&i, DBUS_TYPE_ARRAY, "{sv}", &d);
		for (int k = 0; k < 3; k++) {
			dbus_message_iter_open_container(&d, DBUS_TYPE_DICT_ENTRY, NULL, &e);
			dbus_message_iter_append_basic(&e, DBUS_TYPE_STRING, &prop_names[k]);
			put_property(&e, prop_names[k]);
			dbus_message_iter_close_container(&d, &e);
		}
		dbus_message_iter_close_container(&i, &d);
	} else if (dbus_message_is_method_call(m, "org.freedesktop.DBus.Introspectable", "Introspect")) {
		r = dbus_message_new_method_return(m);
		dbus_message_append_args(r, DBUS_TYPE_STRING, &introspect, DBUS_TYPE_INVALID);
	}
	return r;
}

/* respuesta a `vanta-tray activate`: TRUE = no se activa, hay que abrir su menú */
static void
reply_bool(DBusMessage *call, dbus_bool_t v)
{
	DBusMessage *r = dbus_message_new_method_return(call);
	dbus_message_append_args(r, DBUS_TYPE_BOOLEAN, &v, DBUS_TYPE_INVALID);
	dbus_connection_send(bus, r, NULL);
	dbus_message_unref(r);
}

static void
activated(DBusPendingCall *p, void *data)
{
	DBusMessage *r = dbus_pending_call_steal_reply(p);
	/* sin Activate (Ayatana): el menú. Un programa colgado, nada */
	reply_bool(data, dbus_message_is_error(r, DBUS_ERROR_UNKNOWN_METHOD) ||
			 dbus_message_is_error(r, DBUS_ERROR_UNKNOWN_INTERFACE) ||
			 dbus_message_is_error(r, DBUS_ERROR_NOT_SUPPORTED));
	dbus_message_unref(r);
}

static void
unref_message(void *m)
{
	dbus_message_unref(m);
}

static DBusMessage *
own_call(DBusMessage *m)
{
	dbus_int32_t n = 0;
	if (dbus_message_is_method_call(m, TRAY_NAME, "Quit")) {
		running = false;
		return dbus_message_new_method_return(m);
	}
	if (!dbus_message_get_args(m, NULL, DBUS_TYPE_INT32, &n, DBUS_TYPE_INVALID)) return NULL;
	Item *it = by_num(n);
	if (!it) return dbus_message_new_error(m, DBUS_ERROR_INVALID_ARGS, "no existe");
	if (dbus_message_is_method_call(m, TRAY_NAME, "Info")) {
		const char *d = it->dest, *p = it->path, *menu = it->menu;
		DBusMessage *r = dbus_message_new_method_return(m);
		dbus_message_append_args(r, DBUS_TYPE_STRING, &d, DBUS_TYPE_STRING, &p, DBUS_TYPE_STRING, &menu,
					 DBUS_TYPE_INVALID);
		return r;
	}
	bool second = dbus_message_is_method_call(m, TRAY_NAME, "Secondary");
	if (!second && !dbus_message_is_method_call(m, TRAY_NAME, "Activate")) return NULL;
	if (!second && it->is_menu) { reply_bool(m, TRUE); return NULL; }
	dbus_int32_t zero = 0;
	DBusMessage *q = dbus_message_new_method_call(it->dest, it->path, TRAY_ITEM, second ? "SecondaryActivate" : "Activate");
	dbus_message_append_args(q, DBUS_TYPE_INT32, &zero, DBUS_TYPE_INT32, &zero, DBUS_TYPE_INVALID);
	dbus_message_ref(m);
	if (!ask(q, activated, m, unref_message)) dbus_message_unref(m);
	return NULL;
}

static DBusHandlerResult
filter(DBusConnection *c, DBusMessage *m, void *data)
{
	(void)data;
	const char *path = dbus_message_get_path(m), *sender = dbus_message_get_sender(m);
	const char *name, *old, *new;
	if (dbus_message_get_type(m) == DBUS_MESSAGE_TYPE_METHOD_CALL) {
		DBusMessage *r = NULL;
		bool own = path && !strcmp(path, TRAY_PATH) && dbus_message_has_interface(m, TRAY_NAME);
		if (own) r = own_call(m);
		else if (path && !strcmp(path, WPATH) && watcher) r = watcher_call(m);
		else return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
		if (r) {
			dbus_connection_send(c, r, NULL);
			dbus_message_unref(r);
		}
		/* si no, la respuesta llega luego (Activate) */
		return r || own ? DBUS_HANDLER_RESULT_HANDLED : DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
	}
	if (dbus_message_is_signal(m, BUS, "NameOwnerChanged") && sender && !strcmp(sender, BUS) &&
	    dbus_message_get_args(m, NULL, DBUS_TYPE_STRING, &name, DBUS_TYPE_STRING, &old,
				  DBUS_TYPE_STRING, &new, DBUS_TYPE_INVALID)) {
		for (int i = 0; i < MAX_ITEMS; i++) {
			if (!items[i].num) continue;
			if (!*new && (!strcmp(name, items[i].dest) || !strcmp(name, items[i].owner)))
				drop(&items[i]);
			else if (*new && !strcmp(name, items[i].dest)) {
				snprintf(items[i].owner, sizeof items[i].owner, "%s", new);
				fetch(&items[i]);
			}
		}
		/* el otro watcher cambió (si se fue, el bus nos da el nombre) */
		if (!watcher && !strcmp(name, WATCHER) && *new && strcmp(new, dbus_bus_get_unique_name(c)))
			join_watcher();
	} else if (dbus_message_is_signal(m, BUS, "NameAcquired") &&
		   dbus_message_get_args(m, NULL, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID) &&
		   !strcmp(name, WATCHER) && !watcher) {
		watcher = true;
		emit("StatusNotifierHostRegistered", NULL);
	} else if (dbus_message_has_interface(m, TRAY_ITEM) && path && sender) {
		for (int i = 0; i < MAX_ITEMS; i++)
			if (items[i].num && !strcmp(items[i].path, path) && !strcmp(items[i].owner, sender))
				fetch(&items[i]);
	} else if (!watcher && dbus_message_has_interface(m, WATCHER) &&
		   dbus_message_get_args(m, NULL, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID)) {
		if (dbus_message_has_member(m, "StatusNotifierItemRegistered"))
			add_item(name, NULL);
		else if (dbus_message_has_member(m, "StatusNotifierItemUnregistered"))
			for (int i = 0; i < MAX_ITEMS; i++) {
				char id[520];
				snprintf(id, sizeof id, "%s%s", items[i].dest, items[i].path);
				if (items[i].num && (!strcmp(name, id) || !strcmp(name, items[i].dest)))
					drop(&items[i]);
			}
	}
	return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

/* ---- tiempos límite: sin esto las llamadas sin respuesta no caducan -- */

static struct { DBusTimeout *t; long long at; } timers[64];

static long long
now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

static dbus_bool_t
timer_add(DBusTimeout *t, void *data)
{
	(void)data;
	for (size_t i = 0; i < sizeof timers / sizeof *timers; i++)
		if (!timers[i].t) {
			timers[i].t = t;
			timers[i].at = now_ms() + dbus_timeout_get_interval(t);
			return TRUE;
		}
	return FALSE;
}

static void
timer_remove(DBusTimeout *t, void *data)
{
	(void)data;
	for (size_t i = 0; i < sizeof timers / sizeof *timers; i++)
		if (timers[i].t == t) timers[i].t = NULL;
}

static void
timer_toggled(DBusTimeout *t, void *data)
{
	timer_remove(t, data);
	timer_add(t, data);
}

static int
timer_next(void)
{
	long long best = -1, now = now_ms();
	for (size_t i = 0; i < sizeof timers / sizeof *timers; i++) {
		if (!timers[i].t || !dbus_timeout_get_enabled(timers[i].t)) continue;
		if (timers[i].at <= now) {
			DBusTimeout *t = timers[i].t;
			timers[i].at = now + dbus_timeout_get_interval(t);
			dbus_timeout_handle(t);
			return 0;
		}
		if (best < 0 || timers[i].at - now < best) best = timers[i].at - now;
	}
	return (int)best;
}

/* ---- demonio -------------------------------------------------------- */

static void
on_term(int sig)
{
	(void)sig;
	unlink(state);
	_exit(0);
}

/* ready: fd donde avisar a `start` de que ya estamos, o -1 */
static int
serve(int ready)
{
	const char *rt = getenv("XDG_RUNTIME_DIR");
	if (!rt || !*rt) { fprintf(stderr, "vanta-tray: falta XDG_RUNTIME_DIR\n"); return 1; }
	snprintf(state, sizeof state, "%s/vanta-tray", rt);
	bus = tray_bus();
	if (!bus) { fprintf(stderr, "vanta-tray: no hay bus D-Bus de sesión\n"); return 1; }
	/* una sola por sesión */
	if (dbus_bus_request_name(bus, TRAY_NAME, DBUS_NAME_FLAG_DO_NOT_QUEUE, NULL) != DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER)
		return 0;
	signal(SIGCHLD, SIG_IGN);
	signal(SIGPIPE, SIG_IGN);
	signal(SIGTERM, on_term);
	signal(SIGINT, on_term);
	signal(SIGHUP, on_term);
	dbus_connection_set_timeout_functions(bus, timer_add, timer_remove, timer_toggled, NULL, NULL);
	dbus_connection_add_filter(bus, filter, NULL, NULL);
	dbus_bus_add_match(bus, "type='signal',sender='" BUS "',member='NameOwnerChanged'", NULL);
	dbus_bus_add_match(bus, "type='signal',interface='" TRAY_ITEM "'", NULL);
	dbus_bus_add_match(bus, "type='signal',interface='" WATCHER "'", NULL);
	snprintf(host, sizeof host, "org.kde.StatusNotifierHost-%d", (int)getpid());
	dbus_bus_request_name(bus, host, DBUS_NAME_FLAG_DO_NOT_QUEUE, NULL);
	/* si ya hay watcher quedamos en la cola: al irse, el bus nos pasa el nombre */
	watcher = dbus_bus_request_name(bus, WATCHER, 0, NULL) == DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER;
	if (watcher) emit("StatusNotifierHostRegistered", NULL);
	else join_watcher();
	unlink(state);	/* de una sesión anterior */
	write_state();
	dbus_connection_flush(bus);
	if (ready >= 0) {
		if (write(ready, "", 1) < 0) {}
		close(ready);
	}

	while (running) {
		while (dbus_connection_dispatch(bus) == DBUS_DISPATCH_DATA_REMAINS) {}
		if (changed) {
			changed = false;
			write_state();
		}
		if (!running) break;
		int ms = timer_next();
		if (ms && !dbus_connection_read_write(bus, ms)) break;	/* se cerró el bus */
	}
	dbus_connection_flush(bus);
	unlink(state);
	spawn_refresh();
	return 0;
}

static int
start(void)
{
	int fd[2];
	if (pipe(fd)) return 1;
	pid_t pid = fork();
	if (pid < 0) return 1;
	if (!pid) {
		close(fd[0]);
		fcntl(fd[1], F_SETFD, FD_CLOEXEC);
		setsid();
		return serve(fd[1]);
	}
	close(fd[1]);
	char c;
	if (read(fd[0], &c, 1) < 0) {}
	return 0;
}

/* ---- órdenes para la barra ------------------------------------------ */

int
main(int argc, char **argv)
{
	const char *cmd = argc > 1 ? argv[1] : "";
	if (!*cmd) return serve(-1);
	if (!strcmp(cmd, "start")) return start();
	if (!strcmp(cmd, "menu") && argc > 2) {	/* hereda VANTA_X, VANTA_Y… del clic */
		execlp("vanta-tray-menu", "vanta-tray-menu", argv[2], (char *)NULL);
		perror("vanta-tray-menu");
		return 1;
	}
	const char *method = !strcmp(cmd, "quit") ? "Quit" : !strcmp(cmd, "activate") ? "Activate" :
			     !strcmp(cmd, "secondary") ? "Secondary" : NULL;
	if (!method || (strcmp(cmd, "quit") && argc < 3)) {
		fprintf(stderr, "uso: vanta-tray [start|quit|activate N|secondary N|menu N]\n");
		return 1;
	}
	DBusConnection *c = tray_bus();
	if (!c) return 1;
	DBusMessage *m = dbus_message_new_method_call(TRAY_NAME, TRAY_PATH, TRAY_NAME, method);
	if (argc > 2) {
		dbus_int32_t n = atoi(argv[2]);
		dbus_message_append_args(m, DBUS_TYPE_INT32, &n, DBUS_TYPE_INVALID);
	}
	dbus_message_set_auto_start(m, FALSE);
	DBusMessage *r = tray_call(c, m, CALL_MS + 1000);
	dbus_bool_t menu = FALSE;
	if (!r) return 1;
	if (dbus_message_get_args(r, NULL, DBUS_TYPE_BOOLEAN, &menu, DBUS_TYPE_INVALID) && menu) {
		execlp("vanta-tray-menu", "vanta-tray-menu", argv[2], (char *)NULL);
		perror("vanta-tray-menu");
		return 1;
	}
	return 0;
}
