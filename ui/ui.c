/* vanta-ui: windows, keyboard, mouse and main loop. See ui.h */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <limits.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "ui_priv.h"

static void
buf_release(void *data, struct wl_buffer *b)
{
	Buffer *bf = data;
	bf->busy = false;
	bf->ui->priv->no_buf = false;
	if (bf->once) {		/* desktop widgets: no pixels kept in RAM between redraws */
		wl_buffer_destroy(b);
		munmap(bf->data, bf->size);
		bf->buf = NULL;
	}
}
static const struct wl_buffer_listener buf_listener = { .release = buf_release };

static Buffer *
get_buffer(Ui *ui)
{
	struct UiPriv *p = ui->priv;
	int w = ui->w * ui_scale, h = ui->h * ui_scale;
	size_t size = (size_t)w * h * 4;
	for (int i = 0; i < 2; i++) {
		Buffer *b = &p->bufs[i];
		if (b->busy)
			continue;
		if (b->buf && b->w == w && b->h == h)
			return b;
		if (b->buf) {
			wl_buffer_destroy(b->buf);
			munmap(b->data, b->size);
			b->buf = NULL;
		}
		int fd = memfd_create("vanta-ui", MFD_CLOEXEC);
		if (fd < 0 || ftruncate(fd, size) < 0) { if (fd >= 0) close(fd); return NULL; }
		b->data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
		if (b->data == MAP_FAILED) { close(fd); return NULL; }
		struct wl_shm_pool *pool = wl_shm_create_pool(p->shm, fd, size);
		b->buf = wl_shm_pool_create_buffer(pool, 0, w, h, w * 4, WL_SHM_FORMAT_ARGB8888);
		wl_buffer_add_listener(b->buf, &buf_listener, b);
		wl_shm_pool_destroy(pool);
		close(fd);
		b->size = size;
		b->w = w;
		b->h = h;
		b->ui = ui;
		b->once = p->desktop;
		return b;
	}
	return NULL;
}

static void
lsurf_configure(void *data, struct zwlr_layer_surface_v1 *s, uint32_t serial, uint32_t w, uint32_t h)
{
	Ui *ui = data;
	zwlr_layer_surface_v1_ack_configure(s, serial);
	if (w && h) { ui->w = w; ui->h = h; }
	ui->priv->configured = true;
	ui->priv->full = true;
	ui->dirty = true;
}
static void
lsurf_closed(void *data, struct zwlr_layer_surface_v1 *s)
{
	(void)s;
	((Ui *)data)->running = false;
	((Ui *)data)->closed = true;
}
static const struct wl_surface_listener surf_listener;
static const struct zwlr_layer_surface_v1_listener lsurf_listener = {
	.configure = lsurf_configure, .closed = lsurf_closed,
};

/* keyboard */
static void
kb_keymap(void *data, struct wl_keyboard *k, uint32_t fmt, int32_t fd, uint32_t size)
{
	(void)k;
	struct UiPriv *p = ((Ui *)data)->priv;
	if (fmt != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) { close(fd); return; }
	char *m = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
	close(fd);
	if (m == MAP_FAILED) return;
	if (p->xstate) xkb_state_unref(p->xstate);
	if (p->keymap) xkb_keymap_unref(p->keymap);
	p->keymap = xkb_keymap_new_from_string(p->xkb, m, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
	munmap(m, size);
	p->xstate = p->keymap ? xkb_state_new(p->keymap) : NULL;
}
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *f, struct wl_array *a)
{ (void)d; (void)k; (void)s; (void)f; (void)a; }
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *f)
{ (void)k; (void)s; (void)f; ((Ui *)d)->priv->rep_code = 0; }

/* Dead keys and Compose: ´ + a = á. false = the key was swallowed, waiting for the
 * rest. The table takes a few ms to read, so only whoever uses it pays for it. */
static bool
compose(struct UiPriv *p, xkb_keysym_t *sym, char *text, size_t cap)
{
	bool starts = (*sym >= XKB_KEY_dead_grave && *sym <= XKB_KEY_dead_greek) || *sym == XKB_KEY_Multi_key;
	if (!p->compose && starts && !p->compose_tried) {
		p->compose_tried = true;
		const char *l = getenv("LC_ALL");
		if (!l || !*l) l = getenv("LC_CTYPE");
		if (!l || !*l) l = getenv("LANG");
		if (!l || !*l || !strcmp(l, "C") || !strcmp(l, "POSIX")) l = "en_US.UTF-8";
		struct xkb_compose_table *t = xkb_compose_table_new_from_locale(p->xkb, l, XKB_COMPOSE_COMPILE_NO_FLAGS);
		if (!t) t = xkb_compose_table_new_from_locale(p->xkb, "en_US.UTF-8", XKB_COMPOSE_COMPILE_NO_FLAGS);
		if (t) {
			p->compose = xkb_compose_state_new(t, XKB_COMPOSE_STATE_NO_FLAGS);
			xkb_compose_table_unref(t);
		}
	}
	if (!p->compose || xkb_compose_state_feed(p->compose, *sym) == XKB_COMPOSE_FEED_IGNORED) return true;
	switch (xkb_compose_state_get_status(p->compose)) {
	case XKB_COMPOSE_COMPOSING:
		return false;
	case XKB_COMPOSE_COMPOSED: {
		int n = xkb_compose_state_get_utf8(p->compose, text, cap);
		if (n <= 0 || (size_t)n >= cap) *text = 0;
		*sym = xkb_compose_state_get_one_sym(p->compose);
	}	/* fall through */
	case XKB_COMPOSE_CANCELLED:	/* no such pair: the accent is dropped, the key stays */
		xkb_compose_state_reset(p->compose);
		break;
	case XKB_COMPOSE_NOTHING:
		break;
	}
	return true;
}

/* false = part of an accent that is not finished yet */
static bool
handle_key(Ui *ui, uint32_t code)
{
	struct UiPriv *p = ui->priv;
	if (!p->xstate || p->kq_len == (int)(sizeof p->kq / sizeof *p->kq)) return true;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(p->xstate, code + 8);
	char t[16];
	int n = xkb_state_key_get_utf8(p->xstate, code + 8, t, sizeof t);
	if (n <= 0 || n >= (int)sizeof t) *t = 0;
	uint32_t m = 0;
	if (xkb_state_mod_name_is_active(p->xstate, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0) m |= UI_MOD_SHIFT;
	if (xkb_state_mod_name_is_active(p->xstate, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0) m |= UI_MOD_CTRL;
	if (xkb_state_mod_name_is_active(p->xstate, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0) m |= UI_MOD_ALT;
	if (xkb_state_mod_name_is_active(p->xstate, XKB_MOD_NAME_LOGO, XKB_STATE_MODS_EFFECTIVE) > 0) m |= UI_MOD_SUPER;
	if (!(m & ~(uint32_t)UI_MOD_SHIFT) && !compose(p, &sym, t, sizeof t)) return false;
	int slot = (p->kq_head + p->kq_len++) % (int)(sizeof p->kq / sizeof *p->kq);
	p->kq[slot].sym = sym;
	p->kq[slot].mods = m;
	p->kq[slot].text[0] = 0;
	if ((unsigned char)t[0] >= 0x20 && t[0] != 0x7f) memcpy(p->kq[slot].text, t, strlen(t) + 1);
	ui->dirty = true;
	return true;
}

/* move one queued key into the frame's input */
static void
pop_key(Ui *ui)
{
	struct UiPriv *p = ui->priv;
	if (!p->kq_len) return;
	ui->key = p->kq[p->kq_head].sym;
	ui->mods = p->kq[p->kq_head].mods;
	memcpy(ui->text, p->kq[p->kq_head].text, sizeof ui->text);
	p->kq_head = (p->kq_head + 1) % (int)(sizeof p->kq / sizeof *p->kq);
	p->kq_len--;
	if (p->kq_len) ui->dirty = true;
}

static void
kb_key(void *data, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state)
{
	(void)k; (void)serial; (void)time;
	Ui *ui = data;
	struct UiPriv *p = ui->priv;
	if (state == WL_KEYBOARD_KEY_STATE_PRESSED) {
		p->rep_code = 0;
		if (handle_key(ui, key) && p->rep_rate > 0 && p->keymap && xkb_keymap_key_repeats(p->keymap, key + 8)) {
			p->rep_code = key;
			clock_gettime(CLOCK_MONOTONIC, &p->rep_next);
			p->rep_next.tv_nsec += (long)p->rep_delay * 1000000L;
			p->rep_next.tv_sec += p->rep_next.tv_nsec / 1000000000L;
			p->rep_next.tv_nsec %= 1000000000L;
		}
	} else if (p->rep_code == key) {
		p->rep_code = 0;
	}
}
static void
kb_mods(void *data, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp)
{
	(void)k; (void)s;
	struct UiPriv *p = ((Ui *)data)->priv;
	if (p->xstate) xkb_state_update_mask(p->xstate, dep, lat, lock, 0, 0, grp);
}
static void
kb_repeat(void *data, struct wl_keyboard *k, int32_t rate, int32_t delay)
{
	(void)k;
	struct UiPriv *p = ((Ui *)data)->priv;
	p->rep_rate = rate;
	p->rep_delay = delay;
}
static const struct wl_keyboard_listener kb_listener = {
	.keymap = kb_keymap, .enter = kb_enter, .leave = kb_leave,
	.key = kb_key, .modifiers = kb_mods, .repeat_info = kb_repeat,
};

/* ---- movable windows ---- */

static void
key_configure(void *data, struct zwlr_layer_surface_v1 *s, uint32_t serial, uint32_t w, uint32_t h)
{
	(void)w; (void)h;
	struct UiPriv *p = ((Ui *)data)->priv;
	zwlr_layer_surface_v1_ack_configure(s, serial);
	if (!p->key_buf) {
		int fd = memfd_create("vanta-keys", MFD_CLOEXEC);
		if (fd < 0 || ftruncate(fd, 4) < 0) { if (fd >= 0) close(fd); return; }
		struct wl_shm_pool *pool = wl_shm_create_pool(p->shm, fd, 4);
		p->key_buf = wl_shm_pool_create_buffer(pool, 0, 1, 1, 4, WL_SHM_FORMAT_ARGB8888);
		wl_shm_pool_destroy(pool);
		close(fd);
	}
	wl_surface_attach(p->key_surf, p->key_buf, 0, 0);
	wl_surface_commit(p->key_surf);
}

static void
keys_off(Ui *ui)
{
	struct UiPriv *p = ui->priv;
	if (!p->key_surf) return;
	zwlr_layer_surface_v1_destroy(p->key_lsurf);
	wl_surface_destroy(p->key_surf);
	p->key_surf = NULL;
	p->key_lsurf = NULL;
}

static void key_closed(void *data, struct zwlr_layer_surface_v1 *s) { (void)s; keys_off(data); }
static const struct zwlr_layer_surface_v1_listener key_listener = { .configure = key_configure, .closed = key_closed };

static void
pid_path(char *out, size_t cap, const char *name)
{
	const char *rt = getenv("XDG_RUNTIME_DIR");
	snprintf(out, cap, "%s/%s.pid", rt && *rt ? rt : "/tmp", name);
}

/* pid of another running copy of that program, 0 = none */
static int
instance(const char *name)
{
	char path[512], comm[64] = "", procp[64];
	int pid = 0;
	pid_path(path, sizeof path, name);
	FILE *f = fopen(path, "r");
	if (!f) return 0;
	bool ok = fscanf(f, "%d", &pid) == 1 && pid > 0 && pid != getpid();
	fclose(f);
	if (!ok) return 0;
	snprintf(procp, sizeof procp, "/proc/%d/comm", pid);
	if ((f = fopen(procp, "r"))) {
		if (fgets(comm, sizeof comm, f)) comm[strcspn(comm, "\n")] = 0;
		fclose(f);
	}
	/* a dead process nobody collected keeps its name, but not its cmdline */
	snprintf(procp, sizeof procp, "/proc/%d/cmdline", pid);
	ok = (f = fopen(procp, "r")) && fgetc(f) != EOF;
	if (f) fclose(f);
	return ok && !strncmp(comm, name, 15) ? pid : 0;
}

/* dwl gives the keyboard to the oldest window that wants it, so whoever arrives
 * asks the movable ones to let go. They take it back when the pointer moves
 * over them. SIGURG because by default it does nothing. */
static volatile sig_atomic_t let_go;
static void on_let_go(int sig) { (void)sig; let_go = 1; }

static void
take_keys(void)
{
	static const char *const names[] = { "vanta-settings", "vanta-modules", "vanta-clipboard", "vanta-calc", "vanta-distros" };
	for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
		int pid = instance(names[i]);
		if (pid > 0) kill(pid, SIGURG);
	}
}

static void
keys_on(Ui *ui)
{
	struct UiPriv *p = ui->priv;
	if (p->key_surf) return;
	take_keys();
	p->key_surf = wl_compositor_create_surface(p->comp);
	struct wl_region *none = wl_compositor_create_region(p->comp);
	wl_surface_set_input_region(p->key_surf, none);
	wl_region_destroy(none);
	p->key_lsurf = zwlr_layer_shell_v1_get_layer_surface(p->layer_shell, p->key_surf, p->out,
							     ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "vanta-keys");
	zwlr_layer_surface_v1_add_listener(p->key_lsurf, &key_listener, ui);
	zwlr_layer_surface_v1_set_size(p->key_lsurf, 1, 1);
	zwlr_layer_surface_v1_set_exclusive_zone(p->key_lsurf, -1);
	zwlr_layer_surface_v1_set_keyboard_interactivity(p->key_lsurf, 1);
	wl_surface_commit(p->key_surf);
}

static void move_commit(Ui *ui);

static void
move_done(void *data, struct wl_callback *cb, uint32_t t)
{
	(void)t;
	Ui *ui = data;
	struct UiPriv *p = ui->priv;
	wl_callback_destroy(cb);
	p->move_cb = NULL;
	if (p->moves >= 0) p->moves++;
	p->sx = p->cx;
	p->sy = p->cy;
	if (p->wx != p->cx || p->wy != p->cy) move_commit(ui);
}
static const struct wl_callback_listener move_listener = { .done = move_done };

static void
move_commit(Ui *ui)
{
	struct UiPriv *p = ui->priv;
	if (p->move_cb) return;		/* one at a time: we must know which position the pointer refers to */
	p->cx = p->wx;
	p->cy = p->wy;
	zwlr_layer_surface_v1_set_anchor(p->lsurf, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT);
	zwlr_layer_surface_v1_set_margin(p->lsurf, p->cy, 0, 0, p->cx);
	wl_surface_commit(p->surf);
	p->move_cb = wl_display_sync(p->dpy);
	wl_callback_add_listener(p->move_cb, &move_listener, ui);
}

/* size of the output the window is on; false = the compositor does not say */
static bool
out_size(Ui *ui, int *w, int *h)
{
	struct UiPriv *p = ui->priv;
	for (int i = 0; i < p->nouts; i++)
		if (p->cur_output == p->outs[i].name && p->outs[i].r.w > 0) {
			*w = p->outs[i].r.w;
			*h = p->outs[i].r.h;
			return true;
		}
	return false;
}

/* The window moves under the pointer, so what do local coordinates refer to? dwl
 * counts from where the window is now; sway, from where it was when the button went
 * down. The first drag tells: in dwl the pointer stays near the grabbed point, in
 * sway it gets as far from it as the window has moved. */
static void
move_to(Ui *ui, int mx, int my)
{
	struct UiPriv *p = ui->priv;
	static enum { UNKNOWN, NOW, GRAB } from;
	int W, H, dx = p->sx - p->s0x, dy = p->sy - p->s0y, lx = mx - p->gx, ly = my - p->gy;
	if (!out_size(ui, &W, &H)) return;
	if (from == UNKNOWN && p->moves >= 3 && abs(dx) + abs(dy) >= 24)
		from = abs(lx - dx) + abs(ly - dy) < abs(lx) + abs(ly) ? GRAB : NOW;
	int x = (from == GRAB ? p->s0x : p->sx) + lx, y = (from == GRAB ? p->s0y : p->sy) + ly;
	p->wx = MAX(0, MIN(x, W - ui->w));
	p->wy = MAX(0, MIN(y, H - ui->h));
	if (p->wx != x || p->wy != y) p->moves = -1;
	if (p->wx != p->cx || p->wy != p->cy) move_commit(ui);
}

void
ui_move_handle(Ui *ui, Rect r)
{
	struct UiPriv *p = ui->priv;
	int W, H;
	if (!p->movable || !ui->pressed || !ui->mdown || !ui_hover(ui, r) || !out_size(ui, &W, &H)) return;
	if (!p->placed) {	/* until now the compositor centered it */
		p->placed = true;
		p->wx = p->cx = p->sx = (W - ui->w) / 2;
		p->wy = p->cy = p->sy = (H - ui->h) / 2;
	}
	p->dragging = true;
	p->gx = ui->mx;
	p->gy = ui->my;
	p->s0x = p->sx;
	p->s0y = p->sy;
	p->moves = 0;
}

/* pointer */
static void
theme_cursor(struct UiPriv *p, struct wl_pointer *ptr, uint32_t serial)
{
	if (p->cursor_scale != p->scale) {
		const char *cs = getenv("XCURSOR_SIZE");
		if (p->cursor_theme) wl_cursor_theme_destroy(p->cursor_theme);
		p->cursor_theme = wl_cursor_theme_load(getenv("XCURSOR_THEME"), (cs && atoi(cs) > 0 ? atoi(cs) : 24) * p->scale, p->shm);
		p->cursor_scale = p->scale;
	}
	if (p->cursor_theme) {
		struct wl_cursor *c = wl_cursor_theme_get_cursor(p->cursor_theme, "default");
		if (!c) c = wl_cursor_theme_get_cursor(p->cursor_theme, "left_ptr");
		if (c && c->image_count) {
			struct wl_cursor_image *im = c->images[0];
			/* a theme without that size gives a smaller one: 1:1 then */
			int k = im->width % (uint32_t)p->scale || im->height % (uint32_t)p->scale ? 1 : p->scale;
			wl_pointer_set_cursor(ptr, serial, p->cursor_surf, (int)im->hotspot_x / k, (int)im->hotspot_y / k);
			wl_surface_set_buffer_scale(p->cursor_surf, k);
			wl_surface_attach(p->cursor_surf, wl_cursor_image_get_buffer(im), 0, 0);
			wl_surface_damage_buffer(p->cursor_surf, 0, 0, im->width, im->height);
			wl_surface_commit(p->cursor_surf);
		}
	}
}

static void
set_cursor(struct UiPriv *p, struct wl_pointer *ptr, uint32_t serial)
{
#ifdef HAVE_CURSOR_SHAPE
	if (p->shape_mgr) {
		if (!p->shape_dev) p->shape_dev = wp_cursor_shape_manager_v1_get_pointer(p->shape_mgr, ptr);
		wp_cursor_shape_device_v1_set_shape(p->shape_dev, serial, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT);
		return;
	}
#endif
	theme_cursor(p, ptr, serial);
}

static void
pt_enter(void *data, struct wl_pointer *ptr, uint32_t serial, struct wl_surface *s, wl_fixed_t x, wl_fixed_t y)
{
	Ui *ui = data;
	struct UiPriv *p = ui->priv;
	p->ptr_surf = s;
	if (p->movable && s == p->surf) keys_on(ui);
	ui->mx = s == p->surf ? wl_fixed_to_int(x) : -1;
	ui->my = s == p->surf ? wl_fixed_to_int(y) : -1;
	set_cursor(p, ptr, serial);
	if (!p->desktop) ui->dirty = true;
}
static void pt_leave(void *data, struct wl_pointer *p, uint32_t s, struct wl_surface *f)
{ (void)p; (void)s; Ui *ui = data; if (ui->priv->movable && f == ui->priv->surf) keys_off(ui); ui->mx = ui->my = -1; if (!ui->priv->desktop) ui->dirty = true; }
static void
pt_motion(void *data, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y)
{
	(void)p; (void)t;
	Ui *ui = data;
	if (ui->priv->ptr_surf && ui->priv->ptr_surf != ui->priv->surf)
		return;
	if (ui->priv->dragging) { move_to(ui, wl_fixed_to_int(x), wl_fixed_to_int(y)); return; }
	if (ui->priv->movable) keys_on(ui);
	ui->mx = wl_fixed_to_int(x);
	ui->my = wl_fixed_to_int(y);
	/* desktop: the program redraws only when the hovered button changes */
	if (!ui->priv->desktop) ui->dirty = true;
}
static void
pt_button(void *data, struct wl_pointer *p, uint32_t s, uint32_t t, uint32_t b, uint32_t st)
{
	(void)p; (void)s; (void)t;
	Ui *ui = data;
	bool down = st == WL_POINTER_BUTTON_STATE_PRESSED;
	if (ui->priv->catch_surf && ui->priv->ptr_surf == ui->priv->catch_surf) {
		/* clic fuera del popup. Se cierra al soltar: si se cierra con el botón
		 * apretado, dwl no le da el puntero a nadie y el cursor desaparece */
		if (down) ui->priv->catch_down = true;
		else if (ui->priv->catch_down) ui->running = false;
		return;
	}
	if (b == BTN_LEFT) {
		if (down) ui->pressed = true;
		if (ui->priv->dragging) ui->priv->dragging = false;	/* dropped: not a click */
		else if (!down && ui->mdown) ui->clicked = true;
		ui->mdown = down;
	} else if (b == BTN_RIGHT && !down) {
		ui->rclicked = true;
	}
	ui->dirty = true;
}
static void
pt_axis(void *data, struct wl_pointer *p, uint32_t t, uint32_t axis, wl_fixed_t v)
{
	(void)p; (void)t;
	Ui *ui = data;
	if (axis != WL_POINTER_AXIS_VERTICAL_SCROLL) return;
	/* a wheel notch is ~15 units; a touchpad sends many small ones. Steps
	 * (for lists and ‹ › choosers) come out every 15 units, so a touchpad
	 * no longer flies through them. */
	double d = wl_fixed_to_double(v);
	struct UiPriv *pp = ui->priv;
	ui->scroll_px += d;
	pp->scroll_acc += d;
	while (pp->scroll_acc >= 15) { ui->scroll++; pp->scroll_acc -= 15; }
	while (pp->scroll_acc <= -15) { ui->scroll--; pp->scroll_acc += 15; }
	ui->dirty = true;
}
static void pt_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void pt_src(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void pt_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void pt_disc(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener pt_listener = {
	.enter = pt_enter, .leave = pt_leave, .motion = pt_motion, .button = pt_button,
	.axis = pt_axis, .frame = pt_frame, .axis_source = pt_src, .axis_stop = pt_stop,
	.axis_discrete = pt_disc,
};

static void
seat_caps(void *data, struct wl_seat *seat, uint32_t caps)
{
	Ui *ui = data;
	struct UiPriv *p = ui->priv;
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !p->kbd) {
		p->kbd = wl_seat_get_keyboard(seat);
		wl_keyboard_add_listener(p->kbd, &kb_listener, ui);
	}
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !p->ptr) {
		p->ptr = wl_seat_get_pointer(seat);
		wl_pointer_add_listener(p->ptr, &pt_listener, ui);
	} else if (!(caps & WL_SEAT_CAPABILITY_POINTER) && p->ptr) {
#ifdef HAVE_CURSOR_SHAPE
		if (p->shape_dev) wp_cursor_shape_device_v1_destroy(p->shape_dev);
		p->shape_dev = NULL;
#endif
		wl_pointer_release(p->ptr);	/* mouse unplugged: re-bind when it comes back */
		p->ptr = NULL;
	}
	if (!(caps & WL_SEAT_CAPABILITY_KEYBOARD) && p->kbd) {
		wl_keyboard_release(p->kbd);
		p->kbd = NULL;
		p->rep_code = 0;
	}
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { .capabilities = seat_caps, .name = seat_name };

static void out_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph,
			 int32_t sp, const char *mk, const char *md, int32_t t)
{ (void)d; (void)o; (void)x; (void)y; (void)pw; (void)ph; (void)sp; (void)mk; (void)md; (void)t; }
static void out_mode(void *d, struct wl_output *o, uint32_t f, int32_t w, int32_t h, int32_t r)
{ (void)d; (void)o; (void)f; (void)w; (void)h; (void)r; }
static void out_done(void *d, struct wl_output *o) { (void)d; (void)o; }
static void
out_scale(void *d, struct wl_output *o, int32_t f)
{
	(void)o;
	Out *out = d;
	if (out->scale == f) return;
	out->scale = f;
	out->ui->priv->full = true;
	out->ui->dirty = true;
}
static void
out_name(void *d, struct wl_output *o, const char *name)
{
	(void)o;
	Out *out = d;
	snprintf(out->name, sizeof out->name, "%s", name);
}
static void out_desc(void *d, struct wl_output *o, const char *s) { (void)d; (void)o; (void)s; }
static const struct wl_output_listener out_listener = {
	.geometry = out_geometry, .mode = out_mode, .done = out_done, .scale = out_scale,
	.name = out_name, .description = out_desc,
};

/* where each output sits in the desktop (wl_output.geometry says 0,0 in wlroots) */
static void xo_pos(void *d, struct zxdg_output_v1 *x, int32_t px, int32_t py) { (void)x; ((Rect *)d)->x = px; ((Rect *)d)->y = py; }
static void xo_size(void *d, struct zxdg_output_v1 *x, int32_t w, int32_t h) { (void)x; ((Rect *)d)->w = w; ((Rect *)d)->h = h; }
static void xo_done(void *d, struct zxdg_output_v1 *x) { (void)d; (void)x; }
static void xo_str(void *d, struct zxdg_output_v1 *x, const char *s) { (void)d; (void)x; (void)s; }
static const struct zxdg_output_v1_listener xo_listener = {
	.logical_position = xo_pos, .logical_size = xo_size, .done = xo_done, .name = xo_str, .description = xo_str,
};

static void
reg_global(void *data, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver)
{
	Ui *ui = data;
	struct UiPriv *p = ui->priv;
	if (!strcmp(iface, wl_compositor_interface.name))
		p->comp = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_shm_interface.name))
		p->shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, zwlr_layer_shell_v1_interface.name))
		p->layer_shell = wl_registry_bind(r, name, &zwlr_layer_shell_v1_interface, MIN(ver, 4));
	else if (!strcmp(iface, wl_output_interface.name) && ver >= 4) {
		int k = 0;	/* the slot of an unplugged one first */
		while (k < p->nouts && p->outs[k].o) k++;
		if (k == (int)(sizeof p->outs / sizeof *p->outs)) return;
		if (k == p->nouts) p->nouts++;
		Out *out = &p->outs[k];
		*out = (Out){ .ui = ui, .id = name, .o = wl_registry_bind(r, name, &wl_output_interface, 4) };
		wl_output_add_listener(out->o, &out_listener, out);
		if (p->surf && p->xdg_out) {	/* plugged in later (at start ui_init_at does it) */
			out->x = zxdg_output_manager_v1_get_xdg_output(p->xdg_out, out->o);
			zxdg_output_v1_add_listener(out->x, &xo_listener, &out->r);
		}
	} else if (!strcmp(iface, zxdg_output_manager_v1_interface.name))
		p->xdg_out = wl_registry_bind(r, name, &zxdg_output_manager_v1_interface, MIN(ver, 3));
	else if (!strcmp(iface, wp_viewporter_interface.name))
		p->viewporter = wl_registry_bind(r, name, &wp_viewporter_interface, 1);
#ifdef HAVE_CURSOR_SHAPE
	else if (!strcmp(iface, wp_cursor_shape_manager_v1_interface.name))
		p->shape_mgr = wl_registry_bind(r, name, &wp_cursor_shape_manager_v1_interface, 1);
#endif
	else if (!strcmp(iface, wl_seat_interface.name) && !p->seat) {
		p->seat = wl_registry_bind(r, name, &wl_seat_interface, MIN(ver, 5));
		wl_seat_add_listener(p->seat, &seat_listener, ui);
	}
}
/* An unplugged output leaves its slot empty: the others must not move, their
 * listeners point at them. */
static void
reg_remove(void *data, struct wl_registry *r, uint32_t name)
{
	(void)r;
	Ui *ui = data;
	struct UiPriv *p = ui->priv;
	for (int i = 0; i < p->nouts; i++) {
		Out *out = &p->outs[i];
		if (!out->o || out->id != name) continue;
		if (p->cur_output == out->name) p->cur_output = NULL;
		if (p->out == out->o) p->out = NULL;
		if (out->x) zxdg_output_v1_destroy(out->x);
		wl_output_release(out->o);
		*out = (Out){ 0 };
		p->full = true;
		ui->dirty = true;
	}
}
static const struct wl_registry_listener reg_listener = { .global = reg_global, .global_remove = reg_remove };

/* Integer scale of the output the window is on. With a fractional one (1.5) the
 * compositor asks for the next integer and shrinks it. Before the window is shown
 * nobody knows where it will be: the biggest, which at worst is shrunk one frame. */
static int
pick_scale(struct UiPriv *p)
{
	int k = 1;
	for (int i = 0; i < p->nouts; i++) {
		if (!p->outs[i].o) continue;
		if (p->cur_output ? p->cur_output == p->outs[i].name : p->out == p->outs[i].o) {
			k = p->outs[i].scale;
			break;
		}
		if (!p->cur_output && !p->out) k = MAX(k, p->outs[i].scale);
	}
	return MAX(1, MIN(k, 4));
}

static const struct zwlr_layer_surface_v1_listener catch_listener;

/* next to the clicked icon, kept inside the output */
static void
place_popup(Ui *ui, int w, int h)
{
	struct UiPriv *p = ui->priv;
	const UiAnchor *at = &p->at;
	bool side = at->edge == UI_LEFT || at->edge == UI_RIGHT;
	int m = at->margin, len = side ? p->catch_h : p->catch_w, size = side ? h : w, pos = at->x - size / 2, off = at->y + 6;
	if (len && pos + size > len - m) pos = len - m - size;
	if (pos < m) pos = m;
	static const uint32_t anchor[] = { ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP, ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM,
					   ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT, ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT };
	zwlr_layer_surface_v1_set_anchor(p->lsurf, anchor[at->edge] |
		(side ? ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP : ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT));
	zwlr_layer_surface_v1_set_margin(p->lsurf, side ? pos : off, off, off, side ? off : pos);
}

int
ui_init(Ui *ui, const char *name, int w, int h)
{
	return ui_init_at(ui, name, w, h, NULL);
}

int
ui_init_at(Ui *ui, const char *name, int w, int h, const UiAnchor *at)
{
	memset(ui, 0, sizeof *ui);
	struct UiPriv *p = calloc(1, sizeof *p);
	if (!p) return -1;
	ui->priv = p;
	ui->w = w;
	ui->h = h;
	ui->mx = ui->my = -1;

	conf_load();
	ui_theme_reload(ui);

	p->dpy = wl_display_connect(NULL);
	if (!p->dpy) { fprintf(stderr, "%s: no wayland display\n", name); return -1; }
	if (at && at->movable) {	/* only arrives inside ppoll(), so it is never missed */
		sigset_t m;
		sigemptyset(&m);
		sigaddset(&m, SIGURG);
		sigprocmask(SIG_BLOCK, &m, NULL);
		signal(SIGURG, on_let_go);
	}
	else if (!at || (!at->passive && !at->desktop)) take_keys();
	p->xkb = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	p->reg = wl_display_get_registry(p->dpy);
	wl_registry_add_listener(p->reg, &reg_listener, ui);
	wl_display_roundtrip(p->dpy);
	if (!p->comp || !p->shm || !p->layer_shell) {
		fprintf(stderr, "%s: compositor lacks wlr-layer-shell\n", name);
		return -1;
	}
	for (int i = 0; p->xdg_out && i < p->nouts; i++) {
		if (!p->outs[i].o || p->outs[i].x) continue;
		p->outs[i].x = zxdg_output_manager_v1_get_xdg_output(p->xdg_out, p->outs[i].o);
		zxdg_output_v1_add_listener(p->outs[i].x, &xo_listener, &p->outs[i].r);
	}
	wl_display_roundtrip(p->dpy);

	fcft_init(FCFT_LOG_COLORIZE_NEVER, false, FCFT_LOG_CLASS_ERROR);
	const char *fam = conf_get("UI_FONT", "sans");
	char spec[256];
	snprintf(spec, sizeof spec, "%s:size=11,Symbols Nerd Font:size=11", fam);
	ui->font = ui_load_font(spec);
	snprintf(spec, sizeof spec, "%s:size=17:weight=bold,Symbols Nerd Font:size=17", fam);
	ui->font_big = ui_load_font(spec);
	snprintf(spec, sizeof spec, "%s:size=9,Symbols Nerd Font:size=9", fam);
	ui->font_small = ui_load_font(spec);
	ui->font_icon = ui_load_font("Symbols Nerd Font:size=14");
	if (!ui->font_icon) ui->font_icon = ui->font;
	if (!ui->font || !ui->font_big || !ui->font_small) { fprintf(stderr, "%s: cannot load fonts\n", name); return -1; }

	p->cursor_surf = wl_compositor_create_surface(p->comp);

	struct wl_output *out = NULL;
	if (at && at->output)
		for (int i = 0; i < p->nouts; i++)
			if (p->outs[i].o && !strcmp(p->outs[i].name, at->output))
				out = p->outs[i].o;
	p->out = out;
	ui_scale = p->scale = pick_scale(p);

	if (at && at->close_outside && p->viewporter) {
		p->catch_surf = wl_compositor_create_surface(p->comp);
		p->catch_vp = wp_viewporter_get_viewport(p->viewporter, p->catch_surf);
		p->catch_lsurf = zwlr_layer_shell_v1_get_layer_surface(p->layer_shell, p->catch_surf, out,
								       ZWLR_LAYER_SHELL_V1_LAYER_TOP, "vanta-catch");
		zwlr_layer_surface_v1_add_listener(p->catch_lsurf, &catch_listener, ui);
		zwlr_layer_surface_v1_set_anchor(p->catch_lsurf, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
			ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
			ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
		zwlr_layer_surface_v1_set_exclusive_zone(p->catch_lsurf, -1);
		wl_surface_commit(p->catch_surf);
		for (int i = 0; i < 20 && !p->catch_w; i++)
			wl_display_roundtrip(p->dpy);
		/* pantalla chica: que quepa */
		bool side = at->edge == UI_LEFT || at->edge == UI_RIGHT;
		int off = at->y + 6 + at->margin;
		if (p->catch_w) w = ui->w = MIN(w, p->catch_w - (side ? off : 2 * at->margin));
		if (p->catch_h) h = ui->h = MIN(h, p->catch_h - (side ? 2 * at->margin : off));
	}

	p->surf = wl_compositor_create_surface(p->comp);
	wl_surface_add_listener(p->surf, &surf_listener, ui);
	p->lsurf = zwlr_layer_shell_v1_get_layer_surface(p->layer_shell, p->surf, out,
							 at && at->desktop ? ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM
									   : ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, name);
	p->desktop = at && at->desktop;
	zwlr_layer_surface_v1_add_listener(p->lsurf, &lsurf_listener, ui);
	zwlr_layer_surface_v1_set_size(p->lsurf, w, h);
	zwlr_layer_surface_v1_set_keyboard_interactivity(p->lsurf, !(at && (at->passive || at->desktop || at->movable)));
	if (at && at->passive) {
		struct wl_region *none = wl_compositor_create_region(p->comp);
		wl_surface_set_input_region(p->surf, none);	/* empty: clicks pass through */
		wl_region_destroy(none);
		zwlr_layer_surface_v1_set_exclusive_zone(p->lsurf, -1);
	}
	if (at && at->fullscreen) {
		p->plain = true;
		zwlr_layer_surface_v1_set_size(p->lsurf, 0, 0);
		zwlr_layer_surface_v1_set_anchor(p->lsurf, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
			ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
			ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
		zwlr_layer_surface_v1_set_exclusive_zone(p->lsurf, -1);
	} else if (at && at->passive && at->x < 0) {
		zwlr_layer_surface_v1_set_anchor(p->lsurf,
			at->edge == UI_BOTTOM ? ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM : ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP);
		zwlr_layer_surface_v1_set_margin(p->lsurf, at->y, 0, at->y, 0);
	} else if (at && at->x >= 0) {
		p->at = *at;
		p->anchored = true;
		place_popup(ui, w, h);
	}
	if (at && at->movable) {
		p->movable = true;
		zwlr_layer_surface_v1_set_exclusive_zone(p->lsurf, -1);
		keys_on(ui);
	}
	wl_surface_commit(p->surf);
	ui->running = true;
	return 0;
}

static void
catch_configure(void *data, struct zwlr_layer_surface_v1 *s, uint32_t serial, uint32_t w, uint32_t h)
{
	Ui *ui = data;
	struct UiPriv *p = ui->priv;
	zwlr_layer_surface_v1_ack_configure(s, serial);
	p->catch_w = w;
	p->catch_h = h;
	if (!p->catch_buf.buf) {
		/* 1x1 transparent pixel stretched over the whole output */
		int fd = memfd_create("vanta-catch", MFD_CLOEXEC);
		if (fd < 0 || ftruncate(fd, 4) < 0) { if (fd >= 0) close(fd); return; }
		struct wl_shm_pool *pool = wl_shm_create_pool(p->shm, fd, 4);
		p->catch_buf.buf = wl_shm_pool_create_buffer(pool, 0, 1, 1, 4, WL_SHM_FORMAT_ARGB8888);
		wl_shm_pool_destroy(pool);
		close(fd);
	}
	wl_surface_attach(p->catch_surf, p->catch_buf.buf, 0, 0);
	wp_viewport_set_destination(p->catch_vp, w, h);
	wl_surface_commit(p->catch_surf);
}
static void
catch_closed(void *data, struct zwlr_layer_surface_v1 *s)
{
	(void)s;
	((Ui *)data)->running = false;
}
static const struct zwlr_layer_surface_v1_listener catch_listener = {
	.configure = catch_configure, .closed = catch_closed,
};

static void
surf_enter(void *data, struct wl_surface *s, struct wl_output *o)
{
	(void)s;
	struct UiPriv *p = ((Ui *)data)->priv;
	for (int i = 0; i < p->nouts; i++)
		if (o && p->outs[i].o == o) p->cur_output = p->outs[i].name;
	if (pick_scale(p) != p->scale) { p->full = true; ((Ui *)data)->dirty = true; }
}
static void surf_leave(void *d, struct wl_surface *s, struct wl_output *o) { (void)d; (void)s; (void)o; }
static const struct wl_surface_listener surf_listener = { .enter = surf_enter, .leave = surf_leave };

const char *
ui_output(Ui *ui)
{
	return ui->priv->cur_output;
}

/* the i-th one that is plugged in: empty slots do not count */
static Out *
nth_out(struct UiPriv *p, int i)
{
	for (int k = 0; i >= 0 && k < p->nouts; k++)
		if (p->outs[k].o && !i--) return &p->outs[k];
	return NULL;
}

const char *
ui_output_name(Ui *ui, int i)
{
	Out *o = nth_out(ui->priv, i);
	return o ? o->name : NULL;
}

Rect
ui_output_rect(Ui *ui, int i)
{
	Out *o = nth_out(ui->priv, i);
	return o ? o->r : (Rect){ 0 };
}

int
ui_list_outputs(char names[][64], int max)
{
	Ui u = { 0 };
	struct UiPriv *p = calloc(1, sizeof *p);
	int n = -1;
	if (!p) return -1;
	u.priv = p;
	if ((p->dpy = wl_display_connect(NULL))) {
		p->reg = wl_display_get_registry(p->dpy);
		wl_registry_add_listener(p->reg, &reg_listener, &u);
		wl_display_roundtrip(p->dpy);
		wl_display_roundtrip(p->dpy);
		Out *o;
		for (n = 0; n < max && (o = nth_out(p, n)); n++) snprintf(names[n], 64, "%s", o->name);
		wl_display_disconnect(p->dpy);
	}
	free(p);
	return n;
}

bool ui_waiting(Ui *ui) { return ui->priv->waiting; }

void
ui_damage(Ui *ui, Rect r)
{
	struct UiPriv *p = ui->priv;
	if (p->ndmg < (int)(sizeof p->dmg / sizeof *p->dmg)) p->dmg[p->ndmg++] = r;
	else p->full = true;
	ui->dirty = true;
}

void
ui_input_rects(Ui *ui, const Rect *r, int n)
{
	struct UiPriv *p = ui->priv;
	struct wl_region *reg = wl_compositor_create_region(p->comp);
	for (int i = 0; i < n; i++) wl_region_add(reg, r[i].x, r[i].y, r[i].w, r[i].h);
	wl_surface_set_input_region(p->surf, reg);	/* takes effect with the next frame */
	wl_region_destroy(reg);
}

static void
frame_done(void *data, struct wl_callback *cb, uint32_t t)
{
	(void)t;
	wl_callback_destroy(cb);
	((Ui *)data)->priv->waiting = false;
}
static const struct wl_callback_listener frame_listener = { .done = frame_done };

void
ui_theme_reload(Ui *ui)
{
	ui->th.bg = (ui_hex(conf_get("BAR_BG", NULL), 0x0d0a0bff) & ~0xffu) | 0xf4;
	ui->th.fg = ui_hex(conf_get("BAR_FG", NULL), 0xf3e9e7ff);
	ui->th.dim = ui_hex(conf_get("BAR_DIM", NULL), 0xa88b89ff);
	ui->th.accent = ui_hex(conf_get("BAR_ACCENT", NULL), 0xd9303aff);
	ui->th.accent_fg = ui_hex(conf_get("BAR_ACCENT_FG", NULL), 0xffffffff);
	ui->th.warn = ui_hex(conf_get("BAR_WARN", NULL), 0xf2a65aff);
	/* surfaces derive from the text color, so light themes work too */
	ui->th.panel = (ui->th.fg & ~0xffu) | 0x08;
	ui->th.card = (ui->th.fg & ~0xffu) | 0x12;
	ui->th.line = ui_hex(conf_get("BAR_LINE", NULL), (ui->th.fg & ~0xffu) | 0x22);
	ui->dirty = true;
}

void
ui_resize(Ui *ui, int w, int h)
{
	struct UiPriv *p = ui->priv;
	if (!p->lsurf || (w == ui->w && h == ui->h)) return;
	zwlr_layer_surface_v1_set_size(p->lsurf, w, h);
	if (p->anchored) place_popup(ui, w, h);
	if (p->movable && p->placed && !p->move_cb) {	/* the bigger window must still fit */
		int W, H;
		if (out_size(ui, &W, &H)) {
			p->wx = MAX(0, MIN(p->wx, W - w));
			p->wy = MAX(0, MIN(p->wy, H - h));
			if (p->wx != p->cx || p->wy != p->cy) move_commit(ui);
		}
	}
	wl_surface_commit(p->surf);	/* the configure that follows sets ui->w/h and redraws */
}

static void
render(Ui *ui, UiFrameFn frame, void *data)
{
	struct UiPriv *p = ui->priv;
	ui_scale = p->scale = pick_scale(p);
	Buffer *b = get_buffer(ui);
	if (!b) { p->no_buf = true; return; }
	memset(b->data, 0, b->size);
	p->data = b->data;
	ui->img = pixman_image_create_bits(PIXMAN_a8r8g8b8, b->w, b->h, b->data, b->w * 4);
	p->has_clip = false;
	ui->dirty = false;
	ui->next_id = 0;
	pop_key(ui);
	ui_fonts_trim();	/* nobody holds one here */
	if (!p->plain) {
		ui_rect(ui, R(0, 0, ui->w, ui->h), 16, ui->th.bg);
		ui_border(ui, R(0, 0, ui->w, ui->h), 16, 0xffffff14);
	}
	frame(ui, data);
	pixman_image_unref(ui->img);
	ui->img = NULL;
	wl_surface_set_buffer_scale(p->surf, ui_scale);
	wl_surface_attach(p->surf, b->buf, 0, 0);
	if (p->ndmg && !p->full)
		for (int i = 0; i < p->ndmg; i++) {
			Rect d = ui_scaled(p->dmg[i]);
			wl_surface_damage_buffer(p->surf, d.x, d.y, d.w, d.h);
		}
	else
		wl_surface_damage_buffer(p->surf, 0, 0, b->w, b->h);
	p->ndmg = 0;
	p->full = false;
	/* at most one redraw per screen refresh, however fast the mouse reports */
	struct wl_callback *cb = wl_surface_frame(p->surf);
	wl_callback_add_listener(cb, &frame_listener, ui);
	p->waiting = true;
	wl_surface_commit(p->surf);
	b->busy = true;
	/* input of this frame is consumed */
	ui->clicked = ui->rclicked = ui->pressed = false;
	ui->scroll = 0;
	ui->scroll_px = 0;
	ui->key = 0;
	ui->text[0] = 0;
}

static long
ms_until(struct timespec *t)
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	long ms = (t->tv_sec - now.tv_sec) * 1000 + (t->tv_nsec - now.tv_nsec) / 1000000;
	return ms < 0 ? 0 : ms;
}

void
ui_run(Ui *ui, UiFrameFn frame, UiIdleFn idle, void *data)
{
	ui_run_many(&ui, 1, frame, idle, data);
}

/* several windows (one per output) in the same loop. Ends when any stops. */
void
ui_run_many(Ui **uis, int n, UiFrameFn frame, UiIdleFn idle, void *data)
{
	int idle_to = idle ? 0 : -1;
	struct pollfd pfd[8];
	for (;;) {
		for (int i = 0; i < n; i++) {
			struct UiPriv *p = uis[i]->priv;
			if (p->configured && uis[i]->dirty && !p->waiting && !p->no_buf)
				render(uis[i], frame, data);
		}
		for (int i = 0; i < n; i++) if (!uis[i]->running) return;

		int timeout = idle_to, more = ui_spawn_pump();
		if (more >= 0) timeout = timeout < 0 ? more : MIN(timeout, more);
		for (int i = 0; i < n; i++) {
			struct UiPriv *p = uis[i]->priv;
			while (wl_display_prepare_read(p->dpy) != 0)
				wl_display_dispatch_pending(p->dpy);
			wl_display_flush(p->dpy);
			if (p->rep_code) {
				long ms = ms_until(&p->rep_next);
				timeout = timeout < 0 ? (int)ms : MIN(timeout, (int)ms);
			}
			/* another window's frame (or this dispatch) asked for a redraw */
			if (p->configured && uis[i]->dirty && !p->waiting && !p->no_buf) timeout = 0;
			pfd[i] = (struct pollfd){ .fd = wl_display_get_fd(p->dpy), .events = POLLIN };
		}
		struct timespec ts = { timeout / 1000, timeout % 1000 * 1000000L };
		sigset_t none;
		sigemptyset(&none);
		int r = ppoll(pfd, (nfds_t)n, timeout < 0 ? NULL : &ts, &none);
		if (let_go) { let_go = 0; for (int i = 0; i < n; i++) keys_off(uis[i]); }
		bool lost = false;
		for (int i = 0; i < n; i++) {
			struct UiPriv *p = uis[i]->priv;
			if (r > 0 && (pfd[i].revents & POLLIN)) wl_display_read_events(p->dpy);
			else wl_display_cancel_read(p->dpy);
			if (r > 0 && (pfd[i].revents & (POLLERR | POLLHUP))) lost = true;
		}
		if (lost) return;
		for (int i = 0; i < n; i++) {
			struct UiPriv *p = uis[i]->priv;
			wl_display_dispatch_pending(p->dpy);
			if (p->rep_code && ms_until(&p->rep_next) == 0) {
				handle_key(uis[i], p->rep_code);
				int iv = p->rep_rate > 0 ? 1000 / p->rep_rate : 40;
				p->rep_next.tv_nsec += (long)iv * 1000000L;
				p->rep_next.tv_sec += p->rep_next.tv_nsec / 1000000000L;
				p->rep_next.tv_nsec %= 1000000000L;
			}
		}
		if (idle)
			idle_to = idle(uis[0], data);
	}
}

void ui_quit(Ui *ui) { ui->running = false; }

void
ui_finish(Ui *ui)
{
	struct UiPriv *p = ui->priv;
	ui_spawn_flush();
	if (p->lsurf) zwlr_layer_surface_v1_destroy(p->lsurf);
	if (p->surf) wl_surface_destroy(p->surf);
	wl_display_flush(p->dpy);
	wl_display_disconnect(p->dpy);
}

/* Same hotkey toggles: if another instance runs, close it and return true.
 * The pid file always ends up with ours, so a popup that replaces another one
 * can be closed in turn. */
bool
ui_toggle_instance(const char *name)
{
	int pid = instance(name);
	bool closed = pid > 0 && kill(pid, SIGTERM) == 0;
	char path[512];
	pid_path(path, sizeof path, name);
	FILE *f = fopen(path, "w");
	if (f) { fprintf(f, "%d\n", getpid()); fclose(f); }
	return closed;
}
