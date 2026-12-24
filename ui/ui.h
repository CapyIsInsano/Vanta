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
	bool pressed;			/* the left button went down this frame */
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
	int x, y;		/* x: center of the popup along the bar, y: distance from its edge; x < 0 = centered */
	int edge;		/* UI_TOP…: side of the screen the popup hangs from (where the bar is) */
	int margin;		/* keep this far from the output edges */
	const char *output;	/* wl_output name, NULL = compositor's choice */
	bool close_outside;	/* a click anywhere else closes it */
	bool passive;		/* OSD: no keyboard, clicks go through; x < 0 = centered */
	bool desktop;		/* with fullscreen: under the windows, no keyboard; draws only while visible */
	bool fullscreen;	/* covers the whole output, no panel frame (screenshot selector) */
	bool movable;		/* free window: ui_move_handle() drags it, and it only takes the
				 * keyboard while the pointer is over it */
} UiAnchor;

enum { UI_TOP, UI_BOTTOM, UI_LEFT, UI_RIGHT };
int  ui_bar_edge(void);		/* BAR_POSITION (or the old BAR_BOTTOM=1) */
int  ui_bar_space(void);	/* pixels the bar takes from that edge */

int  ui_init(Ui *ui, const char *name, int w, int h);
int  ui_init_at(Ui *ui, const char *name, int w, int h, const UiAnchor *at);
void ui_resize(Ui *ui, int w, int h);	/* asks the compositor for a new size */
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
void ui_free_font(struct fcft_font *f);	/* and its HiDPI versions */
int  ui_px(int v);			/* window pixels -> buffer pixels: size to load an image at */
pixman_image_t *ui_load_xcursor(const char *path, int size);
void ui_run(Ui *ui, UiFrameFn frame, UiIdleFn idle, void *data);
void ui_run_many(Ui **uis, int n, UiFrameFn frame, UiIdleFn idle, void *data);	/* up to 8 */
void ui_quit(Ui *ui);
void ui_finish(Ui *ui);
bool ui_toggle_instance(const char *name);
void ui_move_handle(Ui *ui, Rect r);	/* movable: pressing here drags the window */

/* drawing */
void ui_rect(Ui *ui, Rect r, int radius, uint32_t rgba);
void ui_border(Ui *ui, Rect r, int radius, uint32_t rgba);
int  ui_text(Ui *ui, struct fcft_font *f, int x, int y, const char *s, uint32_t rgba, int maxw);
int  ui_text_width(struct fcft_font *f, const char *s);
void ui_text_in(Ui *ui, struct fcft_font *f, Rect r, const char *s, uint32_t rgba, int align); /* -1 left, 0 center, 1 right */
void ui_line(Ui *ui, float ax, float ay, float bx, float by, float width, uint32_t rgba);
void ui_poly(Ui *ui, const float *xy, int n, uint32_t rgba);	/* convex, up to 8 points */
void ui_image(Ui *ui, pixman_image_t *src, Rect r);
void ui_mask(Ui *ui, pixman_image_t *mask, Rect r, uint32_t rgba);	/* only its alpha, in that color */
const char *ui_share(char *out, size_t n, const char *name);	/* path of a file installed with Vanta */
uint32_t ui_alpha(uint32_t c, int a);
uint32_t ui_mix(uint32_t a, uint32_t b, double t);	/* opaque blend */
struct fcft_font *ui_font(int px, char kind);	/* cached: n normal, l light, b bold, i icons only */
typedef struct { int pct; uint32_t color; } BlockSeg;	/* up to pct; color 0 = shades of the accent */
void ui_blocks(Ui *ui, Rect r, const BlockSeg *seg, int n);	/* meter made of slanted blocks */
/* cajas y números de Diagnóstico */
#define UI_HEAD 28		/* franja del título de ui_panel */
#define UI_SLANT 0.16f		/* inclinación "\\": arriba a la izquierda, la base a la derecha */
/* side, a la derecha del título: NULL = rombo, "" = nada, otra cosa = ese texto */
void ui_panel(Ui *ui, Rect r, const char *title, bool hot, const char *side);
void ui_digit(Ui *ui, Rect r, int v, uint32_t on, uint32_t off);	/* 7 segmentos; v < 0 = apagado */
bool ui_draw_to(Ui *ui, pixman_image_t *img, UiFrameFn draw, void *data);	/* a8r8g8b8, stride = 4 w */
void ui_clip(Ui *ui, Rect *r);	/* NULL = no clip */

/* widgets */
bool ui_hover(Ui *ui, Rect r);
bool ui_button(Ui *ui, Rect r, const char *label, bool primary);
bool ui_toggle(Ui *ui, Rect r, bool *v);
bool ui_stepper(Ui *ui, Rect r, int *v, int min, int max, int step);
bool ui_choice(Ui *ui, Rect r, const char **opts, int n, int *sel);
bool ui_input(Ui *ui, Rect r, char *buf, size_t cap, const char *placeholder);
bool ui_password(Ui *ui, Rect r, char *buf, size_t cap, const char *placeholder);	/* shows dots */
bool ui_swatch(Ui *ui, Rect r, uint32_t rgba, bool selected);
bool ui_slider(Ui *ui, Rect r, int *v, int min, int max);

/* helpers */
uint32_t ui_hex(const char *s, uint32_t def);	/* "RRGGBB[AA]" -> 0xRRGGBBAA */
pixman_image_t *ui_load_image(const char *path, int w, int h); /* cover-crop + area downscale */
/* foto de perfil: la primera imagen de ~/.config/vanta/face/, si no ~/.face */
void ui_face_dir(char *out, size_t cap);
void ui_face_path(char *out, size_t cap);	/* puede no existir; no crea nada */
pixman_image_t *ui_load_face(const char *path, int px);	/* px x px recortada en círculo, o NULL */
typedef struct {
	bool present, charging, full, plugged;
	int pct;
	long minutes;		/* to empty or to full; -1 = unknown */
} Battery;
void ui_battery(Battery *b);	/* all the batteries of the machine as one; not present = desktop PC */
bool ui_cpu_temp_path(char *out, size_t cap);	/* millidegrees; false = no sensor */
void ui_shq(char *out, size_t cap, const char *in);	/* 'quoted' for sh */
/* copy that never splits a utf-8 character; dots: "…" when it had to cut. out may be in */
void ui_utf8_copy(char *out, size_t cap, const char *in, bool dots);
int  ui_spawn(const char *cmd);			/* sh -c, detached */
void ui_spawn_last(int slot, const char *cmd);	/* for sliders: slot 0..3, one at a time, the newest wins */
typedef struct { int pid, fd, rc; size_t len; char out[512]; } UiJob;
bool ui_job_start(UiJob *j, const char *cmd, const char *input);	/* without waiting; input goes to its stdin */
bool ui_job_done(UiJob *j);			/* call it now and then; true = finished: rc and out */
int  ui_run_cmd(const char *cmd, char *out, size_t cap); /* capture stdout */

/* ~/.config/vanta/vanta.conf */
const char *conf_get(const char *key, const char *def);
int  conf_get_int(const char *key, int def);
void conf_set(const char *key, const char *val);
void conf_load(void);
const char *conf_path(void);
bool ui_xmas(void);		/* está puesto el tema navideño */

#define R(x, y, w, h) ((Rect){ (x), (y), (w), (h) })

#endif
