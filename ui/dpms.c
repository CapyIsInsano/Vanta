/* vanta-dpms: apaga o enciende todas las pantallas.
 *   vanta-dpms on|off
 * Usa zwlr_output_power_manager_v1: la salida sigue en su sitio (ventanas y
 * barra no se mueven), solo deja de dar imagen. El estado queda al salir.
 * Salida: 0 = bien; 1 = uso o alguna pantalla no quiso; 2 = sin compositor;
 * 3 = sin protocolo. */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <wayland-client.h>

#include "wlr-output-power-management-unstable-v1-protocol.h"

#define MAX_OUTPUTS 16

static struct zwlr_output_power_manager_v1 *manager;
static struct wl_output *outputs[MAX_OUTPUTS];
static int noutputs;
static bool failed;

static void
reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver)
{
	(void)d; (void)ver;
	if (!strcmp(iface, zwlr_output_power_manager_v1_interface.name))
		manager = wl_registry_bind(r, name, &zwlr_output_power_manager_v1_interface, 1);
	else if (!strcmp(iface, wl_output_interface.name) && noutputs < MAX_OUTPUTS)
		outputs[noutputs++] = wl_registry_bind(r, name, &wl_output_interface, 1);
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t name) { (void)d; (void)r; (void)name; }
static const struct wl_registry_listener reg_listener = { .global = reg_global, .global_remove = reg_remove };

static void power_mode(void *d, struct zwlr_output_power_v1 *p, uint32_t mode) { (void)d; (void)p; (void)mode; }
/* sin soporte en esa salida, u otro programa la controla */
static void power_failed(void *d, struct zwlr_output_power_v1 *p) { (void)d; (void)p; failed = true; }
static const struct zwlr_output_power_v1_listener power_listener = { .mode = power_mode, .failed = power_failed };

int
main(int argc, char **argv)
{
	bool on = argc == 2 && !strcmp(argv[1], "on");
	if (argc != 2 || (!on && strcmp(argv[1], "off"))) {
		fprintf(stderr, "uso: vanta-dpms on|off\n");
		return 1;
	}
	struct wl_display *dpy = wl_display_connect(NULL);
	if (!dpy) { fprintf(stderr, "vanta-dpms: no hay compositor wayland\n"); return 2; }
	struct wl_registry *reg = wl_display_get_registry(dpy);
	wl_registry_add_listener(reg, &reg_listener, NULL);
	if (wl_display_roundtrip(dpy) < 0) return 2;
	if (!manager) {
		fprintf(stderr, "vanta-dpms: el compositor no tiene wlr-output-power-management\n");
		return 3;
	}
	for (int i = 0; i < noutputs; i++) {
		struct zwlr_output_power_v1 *p = zwlr_output_power_manager_v1_get_output_power(manager, outputs[i]);
		zwlr_output_power_v1_add_listener(p, &power_listener, NULL);
		zwlr_output_power_v1_set_mode(p, on ? ZWLR_OUTPUT_POWER_V1_MODE_ON : ZWLR_OUTPUT_POWER_V1_MODE_OFF);
	}
	if (wl_display_roundtrip(dpy) < 0) return 2;
	wl_display_disconnect(dpy);
	if (failed) fprintf(stderr, "vanta-dpms: alguna pantalla no se pudo %s\n", on ? "encender" : "apagar");
	return failed;
}
