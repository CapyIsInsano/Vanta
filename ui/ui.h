/* vanta-ui: tiny immediate-mode UI on wlr-layer-shell + pixman + fcft.
 * Shared by vanta-wall and vanta-settings. No toolkit, redraws only on input. */
#ifndef VANTA_UI_H
#define VANTA_UI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <pixman.h>
#include <fcft/fcft.h>

typedef struct { int x, y, w, h; } Rect;

typedef struct {
	uint32_t bg, panel, card, fg, dim, accent, accent_fg, warn, line;
} Theme;

typedef struct Ui Ui;

typedef void (*UiFrameFn)(Ui *ui, void *data);
/* called every loop turn; returns how long the loop may sleep waiting for
 * input: -1 = until an event, 0 = more work now, N = wake up in N ms */
typedef int (*UiIdleFn)(Ui *ui, void *data);

struct Ui {
	int w, h;
	Theme th;
	struct fcft_font *font, *font_big, *font_small, *font_icon;

	/* input of the current frame */
	int mx, my;
	bool mdown, clicked, rclicked;
	int scroll;			/* wheel steps this frame: +down, -up */
	double scroll_px;		/* the same in pixels (touchpads give small amounts) */
	uint32_t key;			/* xkb keysym pressed this frame, 0 = none */
	uint32_t mods;			/* UI_MOD_* */
	char text[16];			/* utf-8 typed this frame */

	int focus;			/* id of focused text input, 0 = none */
	int next_id;			/* reset each frame, widgets take ids */
	bool running;
	bool closed;			/* the compositor closed the surface (monitor unplugged) */
	bool dirty;			/* request another frame */
	uint32_t shadow;		/* text gets a soft shadow of this color; 0 = none */

	pixman_image_t *img;		/* current target, valid inside frame() */
	struct UiPriv *priv;
};

enum { UI_MOD_SHIFT = 1, UI_MOD_CTRL = 2, UI_MOD_ALT = 4, UI_MOD_SUPER = 8 };

typedef struct {
	int x, y;		/* x: center of the popup, y: distance from the bar edge; x < 0 = centered */
	bool bottom;		/* bar at the bottom: grow upwards */
	int margin;		/* keep this far from the output edges */
	const char *output;	/* wl_output name, NULL = compositor's choice */
	bool close_outside;	/* a click anywhere else closes it */
	bool passive;		/* OSD: no keyboard, clicks go through; x < 0 = centered */
	bool desktop;		/* with fullscreen: under the windows, no keyboard; draws only while visible */
	bool fullscreen;	/* covers the whole output, no panel frame (screenshot selector) */
} UiAnchor;

int  ui_init(Ui *ui, const char *name, int w, int h);
int  ui_init_at(Ui *ui, const char *name, int w, int h, const UiAnchor *at);
void ui_resize(Ui *ui, int w, int h);
void ui_theme_reload(Ui *ui);
					/* ^ re-read colors after conf_load() */
const char *ui_output(Ui *ui);		/* name of the output the window is on, or NULL */
const char *ui_output_name(Ui *ui, int i);	/* i-th output, NULL past the end */
Rect ui_output_rect(Ui *ui, int i);	/* its place in the desktop */
int ui_list_outputs(char names[][64], int max);	/* without a window; -1 = no compositor */
bool ui_waiting(Ui *ui);		/* desktop: last frame not shown yet, so nothing is worth updating */
void ui_damage(Ui *ui, Rect r);		/* next frame only changes these rects (default: everything) */
void ui_input_rects(Ui *ui, const Rect *r, int n);	/* clicks elsewhere go through */
struct fcft_font *ui_load_font(const char *spec);	/* "sans:size=11,Symbols Nerd Font:size=11" */
pixman_image_t *ui_load_xcursor(const char *path, int size);	/* asks the compositor for a new size */
void ui_run(Ui *ui, UiFrameFn frame, UiIdleFn idle, void *data);
void ui_run_many(Ui **uis, int n, UiFrameFn frame, UiIdleFn idle, void *data);	/* up to 8 */
void ui_quit(Ui *ui);
void ui_finish(Ui *ui);
bool ui_toggle_instance(const char *name);

/* drawing */
void ui_rect(Ui *ui, Rect r, int radius, uint32_t rgba);
void ui_border(Ui *ui, Rect r, int radius, uint32_t rgba);
int  ui_text(Ui *ui, struct fcft_font *f, int x, int y, const char *s, uint32_t rgba, int maxw);
int  ui_text_width(struct fcft_font *f, const char *s);
void ui_text_in(Ui *ui, struct fcft_font *f, Rect r, const char *s, uint32_t rgba, int align); /* -1 left, 0 center, 1 right */
void ui_line(Ui *ui, float ax, float ay, float bx, float by, float width, uint32_t rgba);
void ui_poly(Ui *ui, const float *xy, int n, uint32_t rgba);	/* convex, up to 8 points */
void ui_image(Ui *ui, pixman_image_t *src, Rect r);
void ui_clip(Ui *ui, Rect *r);	/* NULL = no clip */

/* widgets */
bool ui_hover(Ui *ui, Rect r);
bool ui_button(Ui *ui, Rect r, const char *label, bool primary);
bool ui_toggle(Ui *ui, Rect r, bool *v);
bool ui_stepper(Ui *ui, Rect r, int *v, int min, int max, int step);
bool ui_choice(Ui *ui, Rect r, const char **opts, int n, int *sel);
bool ui_input(Ui *ui, Rect r, char *buf, size_t cap, const char *placeholder);
bool ui_swatch(Ui *ui, Rect r, uint32_t rgba, bool selected);
bool ui_slider(Ui *ui, Rect r, int *v, int min, int max);

/* helpers */
uint32_t ui_hex(const char *s, uint32_t def);	/* "RRGGBB[AA]" -> 0xRRGGBBAA */
pixman_image_t *ui_load_image(const char *path, int w, int h); /* cover-crop + area downscale */
bool ui_cpu_temp_path(char *out, size_t cap);	/* millidegrees; false = no sensor */
int  ui_spawn(const char *cmd);			/* sh -c, detached */
int  ui_run_cmd(const char *cmd, char *out, size_t cap); /* capture stdout */

/* ~/.config/vanta/vanta.conf */
const char *conf_get(const char *key, const char *def);
int  conf_get_int(const char *key, int def);
void conf_set(const char *key, const char *val);
void conf_load(void);
const char *conf_path(void);

#define R(x, y, w, h) ((Rect){ (x), (y), (w), (h) })

#endif
