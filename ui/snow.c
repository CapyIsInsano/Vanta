/* vanta-snow: nieve del tema navidad, entre el fondo y las ventanas.
 *
 * Consumo: cada copo es una subsuperficie con un dibujo fijo; solo se cambia su
 * posición (25 veces por segundo) y el compositor repinta donde hay copos. No se
 * dibuja nada en cada cuadro ni hay búferes del tamaño de la pantalla. Sin
 * cuadros pedidos por el monitor (tapado o apagado) o con batería, duerme.
 * Se cierra solo si el tema deja de ser navidad o NAVIDAD_SNOW=0. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#include "ui.h"
#include "viewporter-protocol.h"
#include "wlr-layer-shell-unstable-v1-protocol.h"

#define FRAME_MS 40		/* 25 cuadros por segundo */
#define CHECK_MS 3000		/* cada cuánto se miran la config y la batería */
#define MAX_FLAKES 80		/* por monitor */
#define AREA 28000		/* px² por copo */
#define KINDS 3

static const struct { int size, alpha; float speed; } kind[KINDS] = {
	{ 3, 130, 18 }, { 5, 170, 28 }, { 8, 205, 42 },	/* lejos, medio, cerca */
};

typedef struct {
	struct wl_surface *surf;
	struct wl_subsurface *sub;
	float x, y, amp, phase, freq, vy;
	int kind, px, py;
} Flake;

typedef struct Out {
	struct Out *next;
	struct wl_output *wl;
	uint32_t id;
	int scale;
	struct wl_surface *surf;
	struct zwlr_layer_surface_v1 *layer;
	struct wp_viewport *vp;
	struct wl_callback *cb;		/* pendiente: el monitor aún no pide otro cuadro */
	int w, h, n;
	long last;
	Flake flake[MAX_FLAKES];
} Out;

static struct wl_display *dpy;
static struct wl_compositor *comp;
static struct wl_subcompositor *subcomp;
static struct wl_shm *shm;
static struct zwlr_layer_shell_v1 *shell;
static struct wp_viewporter *viewporter;
static Out *outs;
static struct wl_buffer *clear, *dot[KINDS][4];	/* por tipo y escala */
static bool stopped;				/* con batería: sin copos */

static long
now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000L + t.tv_nsec / 1000000;
}

static float rnd(float a, float b) { return a + (b - a) * (float)(rand() / (RAND_MAX + 1.0)); }

static struct wl_buffer *
new_buffer(int side, uint32_t **data)
{
	size_t size = (size_t)side * side * 4;
	int fd = memfd_create("vanta-snow", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) < 0) exit(1);
	*data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (*data == MAP_FAILED) exit(1);
	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
	struct wl_buffer *b = wl_shm_pool_create_buffer(pool, 0, side, side, side * 4, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	return b;
}

/* disco blanco de borde suave, premultiplicado */
static struct wl_buffer *
flake_buffer(int k, int scale)
{
	struct wl_buffer **b = &dot[k][scale - 1];
	if (*b) return *b;
	int side = kind[k].size * scale;
	uint32_t *d;
	*b = new_buffer(side, &d);
	float r = side / 2.0f;
	for (int y = 0; y < side; y++)
		for (int x = 0; x < side; x++) {
			float c = (r - hypotf(x + 0.5f - r, y + 0.5f - r)) / (r * 0.6f);
			uint32_t a = (uint32_t)(kind[k].alpha * (c < 0 ? 0 : c > 1 ? 1 : c));
			d[y * side + x] = a << 24 | a << 16 | a << 8 | a;
		}
	munmap(d, (size_t)side * side * 4);
	return *b;
}

static void
no_input(struct wl_surface *s)
{
	struct wl_region *none = wl_compositor_create_region(comp);
	wl_surface_set_input_region(s, none);	/* vacía: los clics pasan */
	wl_region_destroy(none);
}

static void
drop_flakes(Out *o)
{
	for (int i = 0; i < o->n; i++) {
		wl_subsurface_destroy(o->flake[i].sub);
		wl_surface_destroy(o->flake[i].surf);
	}
	o->n = 0;
}

static void
place(Out *o, Flake *f)
{
	int x = (int)(f->x + f->amp * sinf(f->phase)), y = (int)f->y;
	if (x == f->px && y == f->py) return;
	f->px = x;
	f->py = y;
	/* fuera de la pantalla no dibuja nada: no se asoma a otro monitor */
	x = x < 0 ? 0 : x > o->w - kind[f->kind].size ? o->w - kind[f->kind].size : x;
	y = y > o->h - kind[f->kind].size ? o->h - kind[f->kind].size : y < 0 ? 0 : y;
	wl_subsurface_set_position(f->sub, x, y);
}

static void
make_flakes(Out *o)
{
	drop_flakes(o);
	if (stopped || !o->w) return;
	int n = (int)((long)o->w * o->h / AREA);
	o->n = n > MAX_FLAKES ? MAX_FLAKES : n;
	for (int i = 0; i < o->n; i++) {
		Flake *f = &o->flake[i];
		/* muchos chicos, pocos grandes */
		f->kind = i % 10 < 5 ? 0 : i % 10 < 8 ? 1 : 2;
		f->x = rnd(0, o->w);
		f->y = rnd(0, o->h - 10);
		f->amp = rnd(4, 16);
		f->phase = rnd(0, 6.28f);
		f->freq = rnd(0.4f, 1.2f);
		f->vy = kind[f->kind].speed * rnd(0.8f, 1.25f);
		f->px = f->py = -1;
		f->surf = wl_compositor_create_surface(comp);
		f->sub = wl_subcompositor_get_subsurface(subcomp, f->surf, o->surf);
		no_input(f->surf);
		wl_surface_set_buffer_scale(f->surf, o->scale);
		wl_surface_attach(f->surf, flake_buffer(f->kind, o->scale), 0, 0);
		wl_surface_damage_buffer(f->surf, 0, 0, 64, 64);
		wl_surface_commit(f->surf);
		place(o, f);
	}
}

static void frame_done(void *data, struct wl_callback *cb, uint32_t t)
{
	(void)t;
	wl_callback_destroy(cb);
	((Out *)data)->cb = NULL;
}
static const struct wl_callback_listener frame_listener = { .done = frame_done };

static void
commit(Out *o)
{
	if (!o->cb) {
		o->cb = wl_surface_frame(o->surf);
		wl_callback_add_listener(o->cb, &frame_listener, o);
	}
	wl_surface_commit(o->surf);
}

static void
step(Out *o, long now)
{
	float dt = (now - o->last) / 1000.0f;
	if (dt > 0.1f) dt = 0.1f;	/* tras estar tapado no salta */
	o->last = now;
	for (int i = 0; i < o->n; i++) {
		Flake *f = &o->flake[i];
		f->y += f->vy * dt;
		f->phase += f->freq * dt;
		if (f->y > o->h) {
			f->y = 0;
			f->x = rnd(0, o->w);
		}
		place(o, f);
	}
	commit(o);
}

static void
layer_configure(void *data, struct zwlr_layer_surface_v1 *l, uint32_t serial, uint32_t w, uint32_t h)
{
	Out *o = data;
	zwlr_layer_surface_v1_ack_configure(l, serial);
	if (!w || !h) return;
	bool same = (int)w == o->w && (int)h == o->h;
	o->w = w;
	o->h = h;
	/* un píxel transparente estirado: sin fondo propio */
	wp_viewport_set_destination(o->vp, w, h);
	wl_surface_attach(o->surf, clear, 0, 0);
	if (!same) make_flakes(o);
	commit(o);
}

static void
out_close(Out *o)
{
	if (!o->layer) return;
	drop_flakes(o);
	if (o->cb) wl_callback_destroy(o->cb);
	wp_viewport_destroy(o->vp);
	zwlr_layer_surface_v1_destroy(o->layer);
	wl_surface_destroy(o->surf);
	o->cb = NULL;
	o->layer = NULL;
	o->w = o->h = 0;
}

static void layer_closed(void *data, struct zwlr_layer_surface_v1 *l) { (void)l; out_close(data); }
static const struct zwlr_layer_surface_v1_listener layer_listener = { .configure = layer_configure, .closed = layer_closed };

static void
out_open(Out *o)
{
	o->surf = wl_compositor_create_surface(comp);
	no_input(o->surf);
	o->vp = wp_viewporter_get_viewport(viewporter, o->surf);
	o->layer = zwlr_layer_shell_v1_get_layer_surface(shell, o->surf, o->wl,
							 ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM, "vanta-snow");
	zwlr_layer_surface_v1_add_listener(o->layer, &layer_listener, o);
	/* respeta la zona de la barra: no nieva encima de ella */
	zwlr_layer_surface_v1_set_anchor(o->layer, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
					 ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
	wl_surface_commit(o->surf);
}

static void out_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph, int32_t sp,
			 const char *mk, const char *md, int32_t t)
{ (void)d; (void)o; (void)x; (void)y; (void)pw; (void)ph; (void)sp; (void)mk; (void)md; (void)t; }
static void out_mode(void *d, struct wl_output *o, uint32_t f, int32_t w, int32_t h, int32_t r)
{ (void)d; (void)o; (void)f; (void)w; (void)h; (void)r; }
static void out_done(void *d, struct wl_output *o) { (void)d; (void)o; }
static void
out_scale(void *data, struct wl_output *wl, int32_t s)
{
	(void)wl;
	Out *o = data;
	s = s < 1 ? 1 : s > 4 ? 4 : s;
	if (s == o->scale) return;
	o->scale = s;
	if (o->layer && o->w) { make_flakes(o); commit(o); }
}
static const struct wl_output_listener out_listener = {
	.geometry = out_geometry, .mode = out_mode, .done = out_done, .scale = out_scale,
};

static void
reg_global(void *data, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver)
{
	(void)data;
	if (!strcmp(iface, wl_compositor_interface.name) && ver >= 4)
		comp = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_subcompositor_interface.name))
		subcomp = wl_registry_bind(r, name, &wl_subcompositor_interface, 1);
	else if (!strcmp(iface, wl_shm_interface.name))
		shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, zwlr_layer_shell_v1_interface.name))
		shell = wl_registry_bind(r, name, &zwlr_layer_shell_v1_interface, 1);
	else if (!strcmp(iface, wp_viewporter_interface.name))
		viewporter = wl_registry_bind(r, name, &wp_viewporter_interface, 1);
	else if (!strcmp(iface, wl_output_interface.name)) {
		Out *o = calloc(1, sizeof *o);
		if (!o) return;
		o->id = name;
		o->scale = 1;
		o->wl = wl_registry_bind(r, name, &wl_output_interface, ver < 2 ? ver : 2);
		wl_output_add_listener(o->wl, &out_listener, o);
		o->next = outs;
		outs = o;
	}
}

static void
reg_remove(void *data, struct wl_registry *r, uint32_t name)
{
	(void)data; (void)r;
	for (Out **p = &outs; *p; p = &(*p)->next) {
		Out *o = *p;
		if (o->id != name) continue;
		out_close(o);
		wl_output_destroy(o->wl);
		*p = o->next;
		free(o);
		return;
	}
}
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

static bool
wanted(void)
{
	conf_load();
	return ui_xmas() && conf_get_int("NAVIDAD_SNOW", 1);
}

static bool
word(const char *dir, const char *name, const char *file, char *out, size_t cap)
{
	char p[600];
	snprintf(p, sizeof p, "%s/%s/%s", dir, name, file);
	FILE *f = fopen(p, "r");
	bool ok = f && fgets(out, cap, f);
	if (f) fclose(f);
	if (ok) out[strcspn(out, "\n")] = 0;
	return ok;
}

/* alguna batería del equipo descargándose (las del ratón no cuentan) */
static bool
on_battery(void)
{
	const char *root = getenv("VANTA_SYSROOT");	/* pruebas */
	char dir[300], v[32];
	snprintf(dir, sizeof dir, "%s/sys/class/power_supply", root ? root : "");
	DIR *d = opendir(dir);
	struct dirent *e;
	bool yes = false;
	while (d && !yes && (e = readdir(d))) {
		if (e->d_name[0] == '.' || !word(dir, e->d_name, "type", v, sizeof v) || strcmp(v, "Battery")) continue;
		if (word(dir, e->d_name, "scope", v, sizeof v) && !strcmp(v, "Device")) continue;
		yes = word(dir, e->d_name, "status", v, sizeof v) && !strcmp(v, "Discharging");
	}
	if (d) closedir(d);
	return yes;
}

int
main(void)
{
	if (!wanted()) return 0;
	const char *rt = getenv("XDG_RUNTIME_DIR"), *wd = getenv("WAYLAND_DISPLAY");
	if (!rt || !*rt) return 1;
	/* una sola por sesión; el candado se suelta solo al salir */
	char lock[600];
	const char *base = wd ? strrchr(wd, '/') : NULL;
	snprintf(lock, sizeof lock, "%s/vanta-snow-%s.lock", rt, base ? base + 1 : wd ? wd : "0");
	int lfd = open(lock, O_CREAT | O_RDWR | O_CLOEXEC, 0600);
	if (lfd < 0 || flock(lfd, LOCK_EX | LOCK_NB)) return 0;

	if (!(dpy = wl_display_connect(NULL))) return 2;
	struct wl_registry *reg = wl_display_get_registry(dpy);
	wl_registry_add_listener(reg, &reg_listener, NULL);
	wl_display_roundtrip(dpy);
	if (!comp || !subcomp || !shm || !shell || !viewporter) return 3;
	uint32_t *px;
	clear = new_buffer(1, &px);
	srand((unsigned)(time(NULL) ^ getpid()));
	stopped = on_battery();

	long check = now_ms() + CHECK_MS, tick = now_ms();
	for (;;) {
		for (Out *o = outs; o; o = o->next)
			if (!o->layer) out_open(o);
		long now = now_ms();
		if (now >= check) {
			check = now + CHECK_MS;
			if (!wanted()) return 0;
			bool bat = on_battery();
			if (bat != stopped) {
				stopped = bat;
				for (Out *o = outs; o; o = o->next)
					if (o->w) { make_flakes(o); commit(o); }
			}
		}
		bool due = now >= tick, moving = false;
		for (Out *o = outs; o; o = o->next) {
			if (!o->n || o->cb) continue;	/* tapado o apagado: espera */
			if (due) step(o, now);
			else moving = true;
		}
		if (due) tick = now + FRAME_MS;

		while (wl_display_prepare_read(dpy)) wl_display_dispatch_pending(dpy);
		if (wl_display_flush(dpy) < 0 && errno != EAGAIN) return 0;
		long wait = (moving && tick < check ? tick : check) - now_ms();
		struct pollfd p = { .fd = wl_display_get_fd(dpy), .events = POLLIN };
		if (poll(&p, 1, wait < 0 ? 0 : (int)wait) > 0) {
			if (wl_display_read_events(dpy) < 0) return 0;
		} else wl_display_cancel_read(dpy);
		if (wl_display_dispatch_pending(dpy) < 0) return 0;
	}
}
