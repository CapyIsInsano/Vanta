/* vanta-ui, inside: only for ui.c, draw.c, controls.c, conf.c and util.c.
 * The programs use ui.h. */
#ifndef VANTA_UI_PRIV_H
#define VANTA_UI_PRIV_H

#include <time.h>
#include <wayland-client.h>
#include <wayland-cursor.h>
#include <xkbcommon/xkbcommon.h>
#include <xkbcommon/xkbcommon-compose.h>

#include "ui.h"
#include "wlr-layer-shell-unstable-v1-protocol.h"
#include "viewporter-protocol.h"
#include "xdg-output-unstable-v1-protocol.h"
#ifdef HAVE_CURSOR_SHAPE	/* lo pone el Makefile */
#include "cursor-shape-v1-protocol.h"
#endif

#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))

typedef struct {
	struct wl_buffer *buf;
	uint32_t *data;
	size_t size;
	int w, h;
	bool busy, once;
	Ui *ui;
} Buffer;

typedef struct {
	struct wl_output *o;	/* NULL = free slot (unplugged) */
	uint32_t id;		/* its registry name */
	char name[64];
	struct zxdg_output_v1 *x;
	Rect r;
	int scale;
	Ui *ui;
} Out;

struct UiPriv {
	int scale;		/* buffer pixels per window pixel, in the last frame */
	int cursor_scale;
	bool plain;		/* no panel background (fullscreen selector) */
	double scroll_acc;	/* touchpad scroll not yet turned into a step */
	const char *cur_output;	/* output the surface is on (wl_surface.enter) */
	struct wl_display *dpy;
	struct wl_registry *reg;
	struct wl_compositor *comp;
	struct wl_shm *shm;
	struct zwlr_layer_shell_v1 *layer_shell;
	struct wl_seat *seat;
	struct wl_keyboard *kbd;
	struct wl_pointer *ptr;
	struct wl_surface *surf;
	struct zwlr_layer_surface_v1 *lsurf;
	struct xkb_context *xkb;
	struct xkb_keymap *keymap;
	struct xkb_state *xstate;
	struct xkb_compose_state *compose;	/* dead keys; loaded with the first one */
	bool compose_tried;
	struct wl_cursor_theme *cursor_theme;
	struct wl_surface *cursor_surf;
#ifdef HAVE_CURSOR_SHAPE
	/* la forma la dibuja el compositor: sigue ahí aunque el programa se cierre */
	struct wp_cursor_shape_manager_v1 *shape_mgr;
	struct wp_cursor_shape_device_v1 *shape_dev;
#endif
	Buffer bufs[2];
	bool configured;
	int32_t rep_rate, rep_delay;
	uint32_t rep_code;
	struct timespec rep_next;
	Rect clip;
	bool has_clip;
	uint32_t *data;		/* current frame pixels */
	struct { uint32_t sym, mods; char text[16]; } kq[32];	/* keys typed faster than frames */
	int kq_head, kq_len;

	Out outs[8];
	struct zxdg_output_manager_v1 *xdg_out;
	int nouts;
	struct wp_viewporter *viewporter;
	/* invisible full-screen surface under a popup: a click on it closes the popup */
	struct wl_surface *catch_surf;
	struct zwlr_layer_surface_v1 *catch_lsurf;
	struct wp_viewport *catch_vp;
	Buffer catch_buf;
	int catch_w, catch_h;
	bool catch_down;	/* se apretó fuera: se cierra al soltar */
	struct wl_surface *ptr_surf;

	/* popup hanging from the bar */
	UiAnchor at;
	bool anchored;

	/* movable windows. The keyboard goes to an invisible surface that only exists
	 * while the pointer is over the window: dwl gives the keyboard to an overlay for
	 * as long as it asks for it, and then you could not type anywhere else. */
	bool movable, placed, dragging;
	struct wl_output *out;
	struct wl_surface *key_surf;
	struct zwlr_layer_surface_v1 *key_lsurf;
	struct wl_buffer *key_buf;
	struct wl_callback *move_cb;
	int wx, wy;		/* where we want it */
	int cx, cy;		/* sent */
	int sx, sy;		/* where the compositor has it: pointer coordinates are relative to this */
	int gx, gy;		/* point of the window that was grabbed */
	int s0x, s0y;		/* where the window was when grabbed */
	int moves;		/* moves done in this drag; -1 = it hit an edge */

	/* desktop widgets (UiAnchor.desktop) */
	bool desktop;
	bool waiting;		/* frame sent, compositor has not shown it yet (covered or screen off) */
	bool no_buf;		/* both buffers in use: wait for a release instead of spinning */
	bool full;		/* next frame damages everything */
	Rect dmg[16];
	int ndmg;
};

/* draw.c */
extern int ui_scale;		/* buffer pixels per window pixel, see draw.c */
Rect ui_scaled(Rect r);
uint32_t ui_utf8_next(const char **s);
void ui_fonts_trim(void);	/* between frames: empties the ui_font cache if it grew too much */

/* util.c */
int  ui_spawn_pump(void);	/* ui_spawn_last: ms until it wants to be called again, -1 = nothing waiting */
void ui_spawn_flush(void);	/* starts what is still waiting */

#endif
