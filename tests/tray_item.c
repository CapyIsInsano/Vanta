/* Elemento de bandeja falso para tests/tray.sh (y capturas).
 *   tray_item [-p RUTA] [-a] [-m] [-c] ID TÍTULO
 *   -p registra por ruta de objeto (Ayatana)  -a sin Activate  -m con dbusmenu
 *   -c colgado: se registra y no contesta nada
 *   tray_item -w SERVICIO   hace de watcher ajeno que ya tiene ese elemento
 * SIGUSR1: NeedsAttention; SIGUSR2: Passive. Escribe en stdout lo que le piden. */
#include <dbus/dbus.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define ITEM "org.kde.StatusNotifierItem"
#define WATCHER "org.kde.StatusNotifierWatcher"
#define PROPS "org.freedesktop.DBus.Properties"

static const char *id, *title, *status = "Active", *path = "/StatusNotifierItem", *watched;
static bool no_activate, has_menu, sent;
static volatile sig_atomic_t want;

static void on_usr(int s) { want = s; }

static void
prop(DBusMessageIter *d, const char *key, int type, const void *val)
{
	DBusMessageIter e, v;
	char sig[2] = { (char)type, 0 };
	dbus_message_iter_open_container(d, DBUS_TYPE_DICT_ENTRY, NULL, &e);
	dbus_message_iter_append_basic(&e, DBUS_TYPE_STRING, &key);
	dbus_message_iter_open_container(&e, DBUS_TYPE_VARIANT, sig, &v);
	dbus_message_iter_append_basic(&v, type, val);
	dbus_message_iter_close_container(&e, &v);
	dbus_message_iter_close_container(d, &e);
}

/* (i a{sv} av) con las propiedades de una fila */
static void
node(DBusMessageIter *out, dbus_int32_t n, const char *label, const char *type, const char *toggle,
     bool enabled, bool sub, const int *kids, int nkids);

static const struct { const char *label, *type, *toggle; bool enabled, sub; } menu[] = {
	{ "", NULL, NULL, true, false },
	{ "_Abrir ventana", NULL, NULL, true, false },
	{ "No _molestar", NULL, "checkmark", true, false },
	{ "", "separator", NULL, true, false },
	{ "Estado", NULL, NULL, true, true },
	{ "Buscar actualizaciones", NULL, NULL, false, false },
	{ "", "separator", NULL, true, false },
	{ "_Salir de __todo", NULL, NULL, true, false },
	{ "En línea", NULL, "radio", true, false },
	{ "Ausente", NULL, "radio", true, false },
};

static void
node(DBusMessageIter *out, dbus_int32_t n, const char *label, const char *type, const char *toggle,
     bool enabled, bool sub, const int *kids, int nkids)
{
	DBusMessageIter s, d, a, v;
	dbus_message_iter_open_container(out, DBUS_TYPE_STRUCT, NULL, &s);
	dbus_message_iter_append_basic(&s, DBUS_TYPE_INT32, &n);
	dbus_message_iter_open_container(&s, DBUS_TYPE_ARRAY, "{sv}", &d);
	prop(&d, "label", DBUS_TYPE_STRING, &label);
	if (type) prop(&d, "type", DBUS_TYPE_STRING, &type);
	if (toggle) {
		dbus_int32_t on = n == 2 || n == 8;
		prop(&d, "toggle-type", DBUS_TYPE_STRING, &toggle);
		prop(&d, "toggle-state", DBUS_TYPE_INT32, &on);
	}
	if (!enabled) { dbus_bool_t no = FALSE; prop(&d, "enabled", DBUS_TYPE_BOOLEAN, &no); }
	if (sub) { const char *m = "submenu"; prop(&d, "children-display", DBUS_TYPE_STRING, &m); }
	dbus_message_iter_close_container(&s, &d);
	dbus_message_iter_open_container(&s, DBUS_TYPE_ARRAY, "v", &a);
	for (int i = 0; i < nkids; i++) {
		int k = kids[i];
		dbus_message_iter_open_container(&a, DBUS_TYPE_VARIANT, "(ia{sv}av)", &v);
		node(&v, k, menu[k].label, menu[k].type, menu[k].toggle, menu[k].enabled, menu[k].sub, NULL, 0);
		dbus_message_iter_close_container(&a, &v);
	}
	dbus_message_iter_close_container(&s, &a);
	dbus_message_iter_close_container(out, &s);
}

static DBusHandlerResult
filter(DBusConnection *c, DBusMessage *m, void *data)
{
	(void)data;
	if (dbus_message_get_type(m) != DBUS_MESSAGE_TYPE_METHOD_CALL) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
	const char *member = dbus_message_get_member(m);
	DBusMessage *r = NULL;
	DBusMessageIter i, d;
	if (dbus_message_has_interface(m, PROPS) && !strcmp(member, "GetAll")) {
		r = dbus_message_new_method_return(m);
		dbus_message_iter_init_append(r, &i);
		dbus_message_iter_open_container(&i, DBUS_TYPE_ARRAY, "{sv}", &d);
		prop(&d, "Id", DBUS_TYPE_STRING, &id);
		prop(&d, "Title", DBUS_TYPE_STRING, &title);
		prop(&d, "Status", DBUS_TYPE_STRING, &status);
		const char *mp = "/MenuBar";
		if (has_menu) prop(&d, "Menu", DBUS_TYPE_OBJECT_PATH, &mp);
		dbus_message_iter_close_container(&i, &d);
	} else if (watched && dbus_message_has_interface(m, PROPS) && !strcmp(member, "Get")) {
		DBusMessageIter v, a;
		r = dbus_message_new_method_return(m);
		dbus_message_iter_init_append(r, &i);
		dbus_message_iter_open_container(&i, DBUS_TYPE_VARIANT, "as", &v);
		dbus_message_iter_open_container(&v, DBUS_TYPE_ARRAY, "s", &a);
		dbus_message_iter_append_basic(&a, DBUS_TYPE_STRING, &watched);
		dbus_message_iter_close_container(&v, &a);
		dbus_message_iter_close_container(&i, &v);
	} else if (dbus_message_has_interface(m, ITEM) && !(no_activate && !strcmp(member, "Activate"))) {
		printf("%s\n", member);
		r = dbus_message_new_method_return(m);
	} else if (!strcmp(member, "AboutToShow")) {
		dbus_bool_t no = FALSE;
		r = dbus_message_new_method_return(m);
		dbus_message_append_args(r, DBUS_TYPE_BOOLEAN, &no, DBUS_TYPE_INVALID);
	} else if (!strcmp(member, "GetLayout")) {
		static const int root[] = { 1, 2, 3, 4, 5, 6, 7 }, estado[] = { 8, 9 };
		dbus_int32_t parent = 0;
		dbus_uint32_t rev = 1;
		dbus_message_get_args(m, NULL, DBUS_TYPE_INT32, &parent, DBUS_TYPE_INVALID);
		r = dbus_message_new_method_return(m);
		dbus_message_iter_init_append(r, &i);
		dbus_message_iter_append_basic(&i, DBUS_TYPE_UINT32, &rev);
		node(&i, parent, "", NULL, NULL, true, true, parent == 4 ? estado : root, parent == 4 ? 2 : 7);
	} else if (!strcmp(member, "Event")) {
		dbus_int32_t n;
		const char *what;
		if (dbus_message_get_args(m, NULL, DBUS_TYPE_INT32, &n, DBUS_TYPE_STRING, &what, DBUS_TYPE_INVALID))
			printf("Event %d %s\n", n, what);
		r = dbus_message_new_method_return(m);
	}
	fflush(stdout);
	if (!r) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
	dbus_connection_send(c, r, NULL);
	dbus_message_unref(r);
	return DBUS_HANDLER_RESULT_HANDLED;
}

int
main(int argc, char **argv)
{
	int o;
	bool hung = false;
	while ((o = getopt(argc, argv, "p:amcw:")) != -1) {
		if (o == 'p') { path = optarg; sent = true; }
		else if (o == 'a') no_activate = true;
		else if (o == 'm') has_menu = true;
		else if (o == 'c') hung = true;
		else if (o == 'w') watched = optarg;
		else return 1;
	}
	DBusConnection *c = dbus_bus_get(DBUS_BUS_SESSION, NULL);
	if (!c) return 1;
	signal(SIGUSR1, on_usr);
	signal(SIGUSR2, on_usr);
	dbus_connection_add_filter(c, filter, NULL, NULL);
	if (watched) {
		if (dbus_bus_request_name(c, WATCHER, DBUS_NAME_FLAG_DO_NOT_QUEUE, NULL) != 1) return 1;
	} else {
		if (optind + 2 > argc) return 1;
		id = argv[optind];
		title = argv[optind + 1];
		char name[96];
		const char *arg = path;
		if (!sent) {
			snprintf(name, sizeof name, ITEM "-%d-1", (int)getpid());
			dbus_bus_request_name(c, name, 0, NULL);
			arg = name;
		}
		DBusMessage *m = dbus_message_new_method_call(WATCHER, "/StatusNotifierWatcher", WATCHER,
							      "RegisterStatusNotifierItem");
		dbus_message_append_args(m, DBUS_TYPE_STRING, &arg, DBUS_TYPE_INVALID);
		dbus_message_set_no_reply(m, TRUE);
		dbus_connection_send(c, m, NULL);
		dbus_message_unref(m);
	}
	dbus_connection_flush(c);
	if (hung) for (;;) pause();
	while (dbus_connection_read_write_dispatch(c, 100)) {
		if (!want) continue;
		status = want == SIGUSR1 ? "NeedsAttention" : "Passive";
		want = 0;
		DBusMessage *m = dbus_message_new_signal(path, ITEM, "NewStatus");
		dbus_message_append_args(m, DBUS_TYPE_STRING, &status, DBUS_TYPE_INVALID);
		dbus_connection_send(c, m, NULL);
		dbus_message_unref(m);
	}
	return 0;
}
