/* Lo que comparten el demonio (tray.c) y sus menús (traymenu.c) */
#ifndef VANTA_TRAY_H
#define VANTA_TRAY_H

#include <dbus/dbus.h>
#include <stdlib.h>

#define TRAY_NAME "org.vanta.Tray"
#define TRAY_PATH "/Tray"
#define TRAY_ITEM "org.kde.StatusNotifierItem"

/* sin bus de sesión no se intenta: libdbus abriría uno aparte */
static inline DBusConnection *
tray_bus(void)
{
	const char *a = getenv("DBUS_SESSION_BUS_ADDRESS"), *r = getenv("XDG_RUNTIME_DIR");
	if ((!a || !*a) && (!r || !*r)) return NULL;
	DBusConnection *c = dbus_bus_get(DBUS_BUS_SESSION, NULL);
	if (c) dbus_connection_set_exit_on_disconnect(c, FALSE);
	return c;
}

/* llamada con tiempo límite: un programa colgado no congela a nadie. NULL = error */
static inline DBusMessage *
tray_call(DBusConnection *c, DBusMessage *m, int ms)
{
	if (!m) return NULL;
	DBusMessage *r = dbus_connection_send_with_reply_and_block(c, m, ms, NULL);
	dbus_message_unref(m);
	return r;
}

#endif
