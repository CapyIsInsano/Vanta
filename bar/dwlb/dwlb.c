#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcft/fcft.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <pixman-1/pixman.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <wayland-cursor.h>
#include <wayland-util.h>

#include "utf8.h"
#include "xdg-shell-protocol.h"
#include "xdg-output-unstable-v1-protocol.h"
#include "wlr-layer-shell-unstable-v1-protocol.h"
#include "dwl-ipc-unstable-v2-protocol.h"
#include "../../ui/glyphs.h"

#define DIE(fmt, ...)						\
	do {							\
		cleanup();					\
		fprintf(stderr, fmt "\n", ##__VA_ARGS__);	\
		exit(1);					\
	} while (0)
#define EDIE(fmt, ...)						\
	DIE(fmt ": %s", ##__VA_ARGS__, strerror(errno));

#define MIN(a, b)				\
	((a) < (b) ? (a) : (b))
#define MAX(a, b)				\
	((a) > (b) ? (a) : (b))
#define LENGTH(x)				\
	(sizeof x / sizeof x[0])

#define ARRAY_INIT_CAP 16
#define ARRAY_EXPAND(arr, len, cap, inc)				\
	do {								\
		uint32_t new_len, new_cap;				\
		new_len = (len) + (inc);				\
		if (new_len > (cap)) {					\
			new_cap = new_len * 2;				\
			if (new_cap < ARRAY_INIT_CAP)			\
				new_cap = ARRAY_INIT_CAP;		\
			if (!((arr) = realloc((arr), sizeof(*(arr)) * new_cap))) \
				EDIE("realloc");			\
			(cap) = new_cap;				\
		}							\
		(len) = new_len;					\
	} while (0)
#define ARRAY_APPEND(arr, len, cap, ptr)		\
	do {						\
		ARRAY_EXPAND((arr), (len), (cap), 1);	\
		(ptr) = &(arr)[(len) - 1];		\
	} while (0)

#define PROGRAM "dwlb"
#define VERSION "0.2"
#define USAGE								\
	"usage: dwlb [OPTIONS]\n"					\
	"Ipc\n"								\
	"	-ipc				allow commands to be sent to dwl (dwl must be patched)\n" \
	"	-no-ipc				disable ipc\n"		\
	"Bar Config\n"							\
	"	-hidden				bars will initially be hidden\n" \
	"	-no-hidden			bars will not initially be hidden\n" \
	"	-bottom				bars will initially be drawn at the bottom\n" \
	"	-no-bottom			bars will initially be drawn at the top\n" \
	"	-position [POS]			initial position: top, bottom, left or right\n" \
	"	-app-title			show the focused app (icon + name from its .desktop) instead of the window title\n" \
	"	-icon-theme [NAME]		icon theme for -app-title (falls back to hicolor)\n" \
	"	-hide-vacant-tags		do not display empty and inactive tags\n" \
	"	-no-hide-vacant-tags		display empty and inactive tags\n" \
	"	-status-commands		enable in-line commands in status text\n" \
	"	-no-status-commands		disable in-line commands in status text\n" \
	"	-margin [TOP] [SIDE]		gap between bar and screen edges (floating bar)\n" \
	"	-radius [PX]			bar corner radius\n" \
	"	-pill-radius [PX]		active tag pill radius\n" \
	"	-side-padding [PX]		inner padding at both bar ends\n" \
	"	-center-font [FONT]		font for the center text\n" \
	"	-center-lines [PX]		length of decorative lines around center text (0 = off)\n" \
	"	-tag-cmd [CMD]			without ipc, run 'CMD N' when tag N is clicked\n" \
	"	-no-layout / -layout		hide/show the layout symbol\n" \
	"	-no-separator			no line between tags and title\n" \
	"	-bar-bg-color [COLOR]		bar body color (alpha allowed)\n" \
	"	-title-fg-color [COLOR]		window title color\n" \
	"	-status-fg-color [COLOR]	status text color\n" \
	"	-center-fg-color [COLOR]	center text color\n" \
	"	-line-color [COLOR]		separator/decoration color\n" \
	"	-center-title			center title text on bar\n" \
	"	-no-center-title		do not center title text on bar\n" \
	"	-custom-title			do not display window title and treat the area as another status text element; see -title command\n" \
	"	-no-custom-title		display current window title as normal\n" \
	"	-active-color-title		title colors will use active colors\n" \
	"	-no-active-color-title		title colors will use inactive colors\n" \
	"	-font [FONT]			specify a font\n"	\
	"	-tags [NUMBER] [FIRST]...[LAST]	if ipc is disabled, specify custom tag names. If NUMBER is 0, then no tag names should be given \n" \
	"	-vertical-padding [PIXELS]	specify vertical pixel padding above and below text\n" \
	"	-active-fg-color [COLOR]	specify text color of active tags or monitors\n" \
	"	-active-bg-color [COLOR]	specify background color of active tags or monitors\n" \
	"	-occupied-fg-color [COLOR]	specify text color of occupied tags\n" \
	"	-occupied-bg-color [COLOR]	specify background color of occupied tags\n" \
	"	-inactive-fg-color [COLOR]	specify text color of inactive tags or monitors\n" \
	"	-inactive-bg-color [COLOR]	specify background color of inactive tags or monitors\n" \
	"	-urgent-fg-color [COLOR]	specify text color of urgent tags\n" \
	"	-urgent-bg-color [COLOR]	specify background color of urgent tags\n" \
	"	-middle-bg-color [COLOR]	specify background color of the color in the middle of the bar\n" \
	"	-middle-bg-color-selected [COLOR]	specify background color of the color in the middle of the bar, when selected\n" \
	"	-scale [BUFFER_SCALE]		fix the integer buffer scale (default 0: the biggest output scale)\n" \
	"	-xmas-lights			start with the Christmas lights on\n" \
	"Commands\n"							\
	"	-target-socket [SOCKET-NAME]	set the socket to send command to. Sockets can be found in `$XDG_RUNTIME_DIR/dwlb/`\n"\
	"	-status	[OUTPUT] [TEXT]		set status text\n"	\
	"	-center	[OUTPUT] [TEXT]		set the big centered text (clock, distro...)\n"	\
	"	-color	[OUTPUT] [NAME] [HEX]	change a color live (bar-bg, fg, status-fg, center-fg, occupied-fg,\n"	\
	"					inactive-fg, line, active-bg, active-fg, urgent-bg, urgent-fg)\n"	\
	"	-lights	[OUTPUT] on|off		Christmas lights along the inner edge\n" \
	"	-status-stdin	[OUTPUT]		set status text from stdin\n"	\
	"	-title	[OUTPUT] [TEXT]		set title text, if -custom-title is enabled\n"	\
	"	-show [OUTPUT]			show bar\n"		\
	"	-hide [OUTPUT]			hide bar\n"		\
	"	-toggle-visibility [OUTPUT]	toggle bar visibility\n" \
	"	-set-pos [OUTPUT] [POS]		move bar: top, bottom, left or right\n"	\
	"	-set-top [OUTPUT]		draw bar at the top\n"	\
	"	-set-bottom [OUTPUT]		draw bar at the bottom\n" \
	"	-toggle-location [OUTPUT]	toggle bar location\n"	\
	"Other\n"							\
	"	-v				get version information\n" \
	"	-h				view this help text\n"

#define TEXT_MAX 2048

enum { WheelUp, WheelDown };

typedef struct {
	pixman_color_t color;
	bool bg;
	char *start;
} Color;

typedef struct {
	uint32_t btn;
	uint32_t x1;
	uint32_t x2;
	uint32_t l1, l2;		/* text lines it covers (vertical bar) */
	uint32_t p1, p2;		/* byte range in the text; x1, x2 are measured from it */
	char command[128];
} Button;

typedef struct {
	char text[TEXT_MAX];
	Color *colors;
	uint32_t colors_l, colors_c;
	Button *buttons;
	uint32_t buttons_l, buttons_c;
} CustomText;

enum position { PosTop, PosBottom, PosLeft, PosRight };
static const char *position_names[] = { "top", "bottom", "left", "right" };

typedef struct {
	struct wl_output *wl_output;
	struct wl_surface *wl_surface;
	struct zwlr_layer_surface_v1 *layer_surface;
	struct zxdg_output_v1 *xdg_output;
	struct zdwl_ipc_output_v2 *dwl_wm_output;

	uint32_t registry_name;
	uint32_t scale;			/* integer scale of the output */
	char *xdg_output_name;

	bool configured;
	uint32_t width, height;
	uint32_t textpadding;
	uint32_t stride, bufsize;
	
	uint32_t mtags, ctags, urg, sel;
	char *layout, *window_title;
	struct AppInfo *app;		/* -app-title: focused app (from the cache) */
	uint32_t layout_idx, last_layout_idx;
	CustomText title, status, center;

	bool hidden;
	enum position pos;
	bool redraw;
	struct wl_callback *lights_cb;	/* pending: the bar is not on screen */
	bool lights_step;		/* only the lights changed */

	struct wl_list link;
} Bar;

typedef struct {
	struct wl_seat *wl_seat;
	struct wl_pointer *wl_pointer;
	uint32_t registry_name;

	Bar *bar;
	uint32_t pointer_x, pointer_y;
	uint32_t pointer_button;

	struct wl_list link;
} Seat;

static int sock_fd;
static char socketdir[256];
static char *socketpath;
static char sockbuf[4096];

static char *stdinbuf;
static size_t stdinbuf_cap;

static struct wl_display *display;
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct zwlr_layer_shell_v1 *layer_shell;
static struct zxdg_output_manager_v1 *output_manager;

static struct zdwl_ipc_manager_v2 *dwl_wm;
static struct wl_cursor_theme *cursor_theme;
static struct wl_cursor_image *cursor_image;
static struct wl_surface *cursor_surface;

static struct wl_list bar_list, seat_list;

static char **tags;
static uint32_t tags_l, tags_c;
static char **layouts;
static uint32_t layouts_l, layouts_c;

static struct fcft_font *font, *cfont, *sfont;	/* sfont: vertical bar, what does not fit across */
static uint32_t height, textpadding, buffer_scale;
/* -scale N pins buffer_scale; without it, it follows the outputs */
static bool scale_fixed, scale_dirty;

static bool run_display;

/* Vanta, tema navidad: foquitos que cambian de grupo cada LIGHTS_MS */
#define LIGHTS_MS 1500
static bool lights, lights_still;	/* still: on battery, all lit and no blinking */
static uint32_t lights_phase;
static uint64_t lights_at, lights_bat_at;

#include "config.h"

static void
wl_buffer_release(void *data, struct wl_buffer *wl_buffer)
{
	/* Sent by the compositor when it's no longer using this buffer */
	wl_buffer_destroy(wl_buffer);
}

static const struct wl_buffer_listener wl_buffer_listener = {
	.release = wl_buffer_release,
};

/* Shared memory support function adapted from [wayland-book] */
static int
allocate_shm_file(size_t size)
{
	int fd = memfd_create("surface", MFD_CLOEXEC);
	if (fd == -1)
		return -1;
	int ret;
	do {
		ret = ftruncate(fd, size);
	} while (ret == -1 && errno == EINTR);
	if (ret == -1) {
		close(fd);
		return -1;
	}
	return fd;
}

/* Vertical bar: rows of the buffer that belong to the line being drawn, so that
 * its colors do not spill over the others. y2 == 0: the whole buffer. */
static struct { int y1, y2; } band;

/* utf8decode() stays in UTF8_REJECT for ever. Here a bad sequence gives one
 * U+FFFD and decoding goes on. *again: the byte that broke it was not part of
 * it and may start a character, so it has to be read once more */
static uint32_t
utf8step(uint32_t *state, uint32_t *codepoint, uint8_t byte, bool *again)
{
	bool inside = *state != UTF8_ACCEPT;
	*again = false;
	if (utf8decode(state, codepoint, byte) == UTF8_REJECT) {
		*again = inside;
		*codepoint = 0xfffd;
		*state = UTF8_ACCEPT;
	}
	return *state;
}

static uint32_t
draw_text(struct fcft_font *fnt,
	  char *text,
	  uint32_t x,
	  uint32_t y,
	  pixman_image_t *foreground,
	  pixman_image_t *foreground_mask,
	  pixman_image_t *background,
	  pixman_color_t *fg_color,
	  pixman_color_t *bg_color,
	  uint32_t max_x,
	  uint32_t buf_height,
	  uint32_t padding,
	  Color *colors,
	  uint32_t colors_l)
{
	if (!text || !*text || !max_x)
		return x;

	uint32_t ix = x, nx;

	if ((nx = x + padding) + padding >= max_x)
		return x;
	x = nx;

	bool draw_fg = foreground && fg_color;
	bool draw_bg = background && bg_color;
	
	pixman_image_t *fg_mask_fill;
	pixman_color_t *cur_fg_color;
	pixman_color_t *cur_bg_color;
	if (draw_fg) {
		cur_fg_color = fg_color;
		fg_mask_fill= pixman_image_create_solid_fill(&(pixman_color_t){0xFFFF,0xFFFF,0xFFFF,0xFFFF});
	}
	if (draw_bg)
		cur_bg_color = bg_color;

	uint32_t color_ind = 0, codepoint, state = UTF8_ACCEPT, last_cp = 0;
	for (char *p = text; *p; p++) {
		/* Check for new colors */
		/* ">=": a broken character can swallow the byte where a color starts */
		if (state == UTF8_ACCEPT && colors && (draw_fg || draw_bg)) {
			while (color_ind < colors_l && p >= colors[color_ind].start) {
				if (colors[color_ind].bg) {
					if (draw_bg)
						cur_bg_color = &colors[color_ind].color;
				} else if (draw_fg) {
					cur_fg_color = &colors[color_ind].color;
				}
				color_ind++;
			}
		}
		
		/* text written for a vertical bar, until the status script catches up */
		char ch = *p == '\n' ? ' ' : *p;

		/* Returns nonzero if more bytes are needed */
		bool again;
		if (utf8step(&state, &codepoint, ch, &again))
			continue;
		if (again)
			p--;

		/* Turn off subpixel rendering, which complicates things when
		 * mixed with alpha channels */
		const struct fcft_glyph *glyph = fcft_rasterize_char_utf32(fnt, codepoint, FCFT_SUBPIXEL_NONE);
		if (!glyph)
			continue;

		/* Adjust x position based on kerning with previous glyph */
		long kern = 0;
		if (last_cp)
			fcft_kerning(fnt, last_cp, codepoint, &kern, NULL);
		if ((nx = x + kern + glyph->advance.x) + padding > max_x)
			break;
		last_cp = codepoint;
		x += kern;

		if (draw_fg) {
			/* Detect and handle pre-rendered glyphs (e.g. emoji) */
			if (pixman_image_get_format(glyph->pix) == PIXMAN_a8r8g8b8) {
				pixman_image_composite32(
					PIXMAN_OP_OVER, glyph->pix, NULL, foreground, 0, 0, 0, 0,
					x + glyph->x, y - glyph->y, glyph->width, glyph->height);
			} else {
				pixman_image_fill_boxes(PIXMAN_OP_OVER, foreground,
					cur_fg_color, 1, &(pixman_box32_t){
						.x1 = x, .x2 = nx,
						.y1 = band.y1, .y2 = band.y2 ? band.y2 : (int)buf_height
					});
			}
			pixman_image_composite32(
				PIXMAN_OP_OVER, glyph->pix, fg_mask_fill, foreground_mask, 0, 0, 0, 0,
				x + glyph->x, y - glyph->y, glyph->width, glyph->height);
		}
		
		if (draw_bg) {
			pixman_image_fill_boxes(PIXMAN_OP_OVER, background,
						cur_bg_color, 1, &(pixman_box32_t){
							.x1 = x, .x2 = nx,
							.y1 = 0, .y2 = buf_height
						});
		}
		
		/* increment pen position */
		x = nx;
	}
	
	if (draw_fg)
		pixman_image_unref(fg_mask_fill);
	if (!last_cp)
		return ix;
	
	nx = x + padding;
	if (draw_bg) {
		/* Fill padding background */
		pixman_image_fill_boxes(PIXMAN_OP_OVER, background,
					bg_color, 1, &(pixman_box32_t){
						.x1 = ix, .x2 = ix + padding,
						.y1 = 0, .y2 = buf_height
					});
		pixman_image_fill_boxes(PIXMAN_OP_OVER, background,
					bg_color, 1, &(pixman_box32_t){
						.x1 = x, .x2 = nx,
						.y1 = 0, .y2 = buf_height
					});
	}
	
	return nx;
}

#define TEXT_WIDTH_F(fnt, text, maxwidth, padding)			\
	draw_text(fnt, text, 0, 0, NULL, NULL, NULL, NULL, NULL, maxwidth, 0, padding, NULL, 0)
#define TEXT_WIDTH(text, maxwidth, padding)				\
	draw_text(font, text, 0, 0, NULL, NULL, NULL, NULL, NULL, maxwidth, 0, padding, NULL, 0)

/* ---- Vanta: rounded shapes, floating layout ------------------------- */

static pixman_color_t transparent_color = { 0 };

/* One premultiplied pixel: color c covering cov (0..1) of it */
static inline void
blend_px(uint32_t *px, const pixman_color_t *c, float cov)
{
	const float ca = (c->alpha >> 8) / 255.0f;
	const float cr = (c->red >> 8) * ca, cg = (c->green >> 8) * ca, cb = (c->blue >> 8) * ca;
	uint32_t d = *px;
	float sa = ca * cov, inv = 1.0f - sa;
	uint32_t oa = (uint32_t)(sa * 255 + ((d >> 24) & 0xff) * inv + 0.5f);
	uint32_t orr = (uint32_t)(cr * cov + ((d >> 16) & 0xff) * inv + 0.5f);
	uint32_t og = (uint32_t)(cg * cov + ((d >> 8) & 0xff) * inv + 0.5f);
	uint32_t ob = (uint32_t)(cb * cov + (d & 0xff) * inv + 0.5f);
	*px = MIN(oa, 255u) << 24 | MIN(orr, 255u) << 16 | MIN(og, 255u) << 8 | MIN(ob, 255u);
}

/* Blend an anti-aliased rounded rectangle straight into a premultiplied
 * ARGB8888 buffer. Only corner pixels pay for a sqrtf. */
static void
blend_rrect(uint32_t *data, int bw, int bh, int x, int y, int w, int h, int r,
	    const pixman_color_t *c)
{
	if (w <= 0 || h <= 0 || !c->alpha)
		return;
	if (r * 2 > w) r = w / 2;
	if (r * 2 > h) r = h / 2;
	int y0 = MAX(y, 0), y1 = MIN(y + h, bh);
	int x0 = MAX(x, 0), x1 = MIN(x + w, bw);
	for (int py = y0; py < y1; py++) {
		float fy = py + 0.5f, dy = 0;
		if (fy < y + r) dy = y + r - fy;
		else if (fy > y + h - r) dy = fy - (y + h - r);
		uint32_t *row = data + (size_t)py * bw;
		for (int px = x0; px < x1; px++) {
			float cov = 1.0f;
			if (dy > 0) {
				float fx = px + 0.5f, dx = 0;
				if (fx < x + r) dx = x + r - fx;
				else if (fx > x + w - r) dx = fx - (x + w - r);
				if (dx > 0) {
					cov = r + 0.5f - sqrtf(dx * dx + dy * dy);
					if (cov <= 0) continue;
					if (cov > 1) cov = 1;
				}
			}
			blend_px(&row[px], c, cov);
		}
	}
}

/* distance from (x, y) to the segment a-b */
static float
seg_dist(float x, float y, float ax, float ay, float bx, float by)
{
	const float dx = bx - ax, dy = by - ay;
	float t = ((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy);
	t = t < 0 ? 0 : t > 1 ? 1 : t;
	return hypotf(x - ax - t * dx, y - ay - t * dy);
}

/* Vanta, tema navidad: copo de seis brazos (uno hacia arriba) de radio r, con un
 * hexágono en el centro para que el número se lea */
static void
blend_flake(uint32_t *data, int bw, int bh, float cx, float cy, float r, const pixman_color_t *c)
{
	static const float dir[6][2] = {	/* cos, sin */
		{ 0, -1 }, { .866f, -.5f }, { .866f, .5f }, { 0, 1 }, { -.866f, .5f }, { -.866f, -.5f },
	};
	const float core = r * .58f, arm = r * .075f;	/* radio del centro, medio grosor */
	const float at = r * .72f, len = r * .25f;	/* ramitas: dónde salen y cuánto */
	for (int py = MAX(0, (int)(cy - r - 1)); py < MIN(bh, (int)(cy + r + 2)); py++)
		for (int px = MAX(0, (int)(cx - r - 1)); px < MIN(bw, (int)(cx + r + 2)); px++) {
			const float x = px + .5f - cx, y = py + .5f - cy;
			float hex = -r, d = r;
			for (int k = 0; k < 6; k++) {
				/* u a lo largo del brazo, v a un lado (las dos ramitas son iguales) */
				const float u = x * dir[k][0] + y * dir[k][1], v = fabsf(y * dir[k][0] - x * dir[k][1]);
				hex = fmaxf(hex, u * .866f + v * .5f - core * .866f);
				d = fminf(d, seg_dist(u, v, 0, 0, r - arm, 0) - arm);
				d = fminf(d, seg_dist(u, v, at, 0, at + len * .6f, len * .8f) - arm * .85f);
			}
			const float cov = .5f - fminf(d, hex);
			if (cov > 0)
				blend_px(&data[(size_t)py * bw + px], c, cov > 1 ? 1 : cov);
		}
}

#define MAX_TAGS 32

typedef struct {
	bool tag_shown[MAX_TAGS];
	uint32_t tag_x[MAX_TAGS], tag_w[MAX_TAGS];
	uint32_t tags_end;
	uint32_t layout_x, layout_w;
	uint32_t sep_x;			/* 0 = no separator */
	uint32_t title_x, title_max;
	uint32_t icon_x;		/* 0 = no app icon */
	uint32_t center_x, center_w;	/* center_w == 0: no center */
	uint32_t deco_w, deco_gap;
	uint32_t status_x, status_w;
} Layout;

/* ---- -app-title: "icon  Name" from the app_id, resolved once per app ---- */
/* the launcher's icon search (ui/apps.c, ui/image.c): PNG and SVG, with the parents
 * of the theme. It asks for the theme through conf_get. */
pixman_image_t *icon_load(const char *name, int px);
const char *conf_get(const char *key, const char *def);

typedef struct AppInfo {
	char id[128];
	char text[200];			/* what the bar draws: name, or glyph + name */
	pixman_image_t *icon;		/* scaled to the font height; NULL = glyph */
} AppInfo;

static bool app_title;
static char *icon_theme;
static AppInfo app_cache[24];
static unsigned app_next;

static bool
ends_with_ci(const char *s, const char *suf)
{
	size_t a = strlen(s), b = strlen(suf);
	return a >= b && !strcasecmp(s + a - b, suf);
}

/* [Desktop Entry] Name / Icon / StartupWMClass */
static bool
read_desktop(const char *path, char *name, char *icon, char *wmclass)
{
	FILE *f = fopen(path, "r");
	if (!f) return false;
	char line[512];
	bool in = false;
	*name = *icon = *wmclass = 0;
	while (fgets(line, sizeof line, f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (*line == '[') { if (in) break; in = !strcmp(line, "[Desktop Entry]"); continue; }
		if (!in) continue;
		if (!strncmp(line, "Name=", 5) && !*name) snprintf(name, 128, "%s", line + 5);
		else if (!strncmp(line, "Icon=", 5)) snprintf(icon, 256, "%s", line + 5);
		else if (!strncmp(line, "StartupWMClass=", 15)) snprintf(wmclass, 128, "%s", line + 15);
	}
	fclose(f);
	return *name;
}

static int
app_dirs(char dirs[][256], int max)
{
	int n = 0;
	const char *home = getenv("HOME"), *dh = getenv("XDG_DATA_HOME"), *dd = getenv("XDG_DATA_DIRS");
	if (dh && *dh) snprintf(dirs[n++], 256, "%s/applications", dh);
	else if (home) snprintf(dirs[n++], 256, "%s/.local/share/applications", home);
	if (home) snprintf(dirs[n++], 256, "%s/.local/share/flatpak/exports/share/applications", home);
	snprintf(dirs[n++], 256, "/var/lib/flatpak/exports/share/applications");
	char buf[1024];
	snprintf(buf, sizeof buf, "%s", dd && *dd ? dd : "/usr/local/share:/usr/share");
	for (char *t = strtok(buf, ":"); t && n < max; t = strtok(NULL, ":"))
		snprintf(dirs[n++], 256, "%s/applications", t);
	return n;
}

static bool
find_desktop(const char *id, char *name, char *icon)
{
	char dirs[12][256], path[600], wm[128];
	int n = app_dirs(dirs, 12);
	/* 1) id.desktop as is, then lowercase */
	char low[128];
	size_t i;
	for (i = 0; id[i] && i < sizeof low - 1; i++) low[i] = tolower((unsigned char)id[i]);
	low[i] = 0;
	for (int d = 0; d < n; d++) {
		snprintf(path, sizeof path, "%s/%s.desktop", dirs[d], id);
		if (read_desktop(path, name, icon, wm)) return true;
		snprintf(path, sizeof path, "%s/%s.desktop", dirs[d], low);
		if (read_desktop(path, name, icon, wm)) return true;
	}
	/* 2) reverse-DNS files (org.foo.Id.desktop) or a matching StartupWMClass */
	char dotted[140];
	snprintf(dotted, sizeof dotted, ".%s.desktop", id);
	for (int d = 0; d < n; d++) {
		DIR *dir = opendir(dirs[d]);
		struct dirent *e;
		bool found = false;
		while (dir && !found && (e = readdir(dir))) {
			if (!ends_with_ci(e->d_name, ".desktop")) continue;
			snprintf(path, sizeof path, "%s/%s", dirs[d], e->d_name);
			if (ends_with_ci(e->d_name, dotted)) { found = read_desktop(path, name, icon, wm); continue; }
			if (read_desktop(path, name, icon, wm) && *wm && !strcasecmp(wm, id)) found = true;
		}
		if (dir) closedir(dir);
		if (found) return true;
	}
	return false;
}

const char *
conf_get(const char *key, const char *def)
{
	return !strcmp(key, "ICON_THEME") && icon_theme ? icon_theme : def;
}

/* Resolve name, glyph and icon (at the current font height) into a cache slot */
static void
app_fill(AppInfo *a, const char *id)
{
	if (a->icon) pixman_image_unref(a->icon);
	memset(a, 0, sizeof *a);
	snprintf(a->id, sizeof a->id, "%s", id);
	char name[128], icon[256];
	/* the client picks its app_id: a '/' would reach any file as icon or ../x.desktop */
	bool path = strchr(id, '/') != NULL;
	if (path) {
		snprintf(name, sizeof name, "%s", id);
		*icon = '\0';
	} else if (!find_desktop(id, name, icon)) {
		/* org.kde.dolphin -> Dolphin, zen-browser -> Zen Browser */
		const char *base = strrchr(id, '.');
		base = base && base[1] ? base + 1 : id;
		snprintf(name, sizeof name, "%s", base);
		bool up = true;
		for (char *p = name; *p; p++) {
			if (*p == '-' || *p == '_') { *p = ' '; up = true; continue; }
			if (up) *p = toupper((unsigned char)*p);
			up = false;
		}
		snprintf(icon, sizeof icon, "%s", id);
	}
	/* The icon theme ranks its folders for the first size asked, once. Ask for
	 * the 2x size so that an icon stays sharp if the scale goes up later. */
	static bool probed;
	if (!probed && !scale_fixed) {
		pixman_image_t *img = icon_load("dwlb-theme-probe", 2 * font->height / buffer_scale);
		if (img) pixman_image_unref(img);
		probed = true;
	}
	a->icon = path ? NULL : icon_load(icon, font->height);
	const char *glyph = vanta_app_glyph(id, icon);
	if (a->icon) snprintf(a->text, sizeof a->text, "%s", name);
	else snprintf(a->text, sizeof a->text, "%s  %s", glyph ? glyph : "\U000f05af" /* generic window */, name);
}

static AppInfo *
app_lookup(const char *id)
{
	if (!id || !*id) return NULL;
	for (size_t i = 0; i < LENGTH(app_cache); i++)
		if (!strcmp(app_cache[i].id, id)) return &app_cache[i];
	/* reuse a slot that no bar is showing right now */
	AppInfo *a = NULL;
	for (size_t tries = 0; tries < LENGTH(app_cache) && !a; tries++) {
		AppInfo *c = &app_cache[app_next++ % LENGTH(app_cache)];
		bool shown = false;
		Bar *b;
		wl_list_for_each(b, &bar_list, link)
			if (b->app == c) shown = true;
		if (!shown) a = c;
	}
	if (!a) return NULL;
	app_fill(a, id);
	return a;
}

static void
set_appid(Bar *bar, const char *id)
{
	AppInfo *a = app_lookup(id);
	if (a != bar->app) { bar->app = a; bar->redraw = true; }
}

/* The font changed size: reload what bars show, forget the rest */
static void
reload_apps(void)
{
	for (size_t i = 0; i < LENGTH(app_cache); i++) {
		AppInfo *a = &app_cache[i];
		bool shown = false;
		Bar *b;
		wl_list_for_each(b, &bar_list, link)
			if (b->app == a) shown = true;
		if (shown) {
			char id[sizeof a->id];
			memcpy(id, a->id, sizeof id);
			app_fill(a, id);
		} else {
			if (a->icon) pixman_image_unref(a->icon);
			memset(a, 0, sizeof *a);
		}
	}
}

static char *
bar_title(Bar *bar)
{
	if (custom_title) return bar->title.text;
	if (app_title) return bar->app ? bar->app->text : NULL;
	return bar->window_title;
}

static void
compute_layout(Bar *bar, Layout *L)
{
	memset(L, 0, sizeof *L);
	const uint32_t pad = side_padding * buffer_scale;
	const uint32_t right = bar->width > pad ? bar->width - pad : bar->width;
	uint32_t x = pad;

	for (uint32_t i = 0; i < tags_l && i < MAX_TAGS; i++) {
		const bool active = bar->mtags & 1 << i;
		const bool occupied = bar->ctags & 1 << i;
		const bool urgent = bar->urg & 1 << i;
		if (hide_vacant && !active && !occupied && !urgent)
			continue;
		uint32_t w = TEXT_WIDTH(tags[i], right - x, bar->textpadding);
		L->tag_shown[i] = true;
		L->tag_x[i] = x;
		L->tag_w[i] = w;
		x += w;
	}
	L->tags_end = x;

	if (show_layout && bar->layout && *bar->layout) {
		L->layout_x = x;
		L->layout_w = TEXT_WIDTH(bar->layout, right - x, bar->textpadding);
		x += L->layout_w;
	}

	L->status_w = TEXT_WIDTH(bar->status.text, right > x ? right - x : 0, bar->textpadding);
	L->status_x = right - L->status_w;

	uint32_t limit = L->status_x;
	if (*bar->center.text && cfont) {
		uint32_t cw = TEXT_WIDTH_F(cfont, bar->center.text, bar->width, bar->textpadding);
		uint32_t cx = bar->width > cw ? (bar->width - cw) / 2 : 0;
		uint32_t deco = center_lines * buffer_scale;
		uint32_t gap = deco ? bar->textpadding : 0;
		/* drop the decoration first, then the whole center, if it does not fit */
		if (deco && (cx < x + deco + gap + bar->textpadding * 4 || cx + cw + deco + gap > L->status_x))
			deco = gap = 0;
		if (cx > x + bar->textpadding && cx + cw < L->status_x) {
			L->center_x = cx;
			L->center_w = cw;
			L->deco_w = deco;
			L->deco_gap = gap;
			limit = cx - deco - gap;
		}
	}

	char *t = bar_title(bar);
	if (t && *t) {
		L->sep_x = draw_separator ? x + bar->textpadding / 2 : 0;
		L->title_x = x + (draw_separator ? bar->textpadding * 3 / 2 : bar->textpadding / 2);
		L->title_max = limit > L->title_x + bar->textpadding ? limit - bar->textpadding : L->title_x;
		if (app_title && !custom_title && bar->app && bar->app->icon) {
			L->icon_x = L->title_x;
			L->title_x += font->height + bar->textpadding / 2;
			if (L->title_x > L->title_max) L->title_x = L->title_max;
		}
	}
}

/* ---- Vanta: vertical bar (left / right) -------------------------------
 * Tags from the top, status from the bottom, center in the middle: one item per
 * line. Status and center come as lines of text separated by '\n'; a line made
 * of "─" is a separator. What is wider than the bar uses a smaller font. */

static bool is_vertical(const Bar *bar) { return bar->pos == PosLeft || bar->pos == PosRight; }

/* Thickness in buffer pixels: a vertical bar needs room for "100%" */
static uint32_t
thickness(const Bar *bar)
{
	return (is_vertical(bar) ? MAX(height, 40u) : height) * buffer_scale;
}

enum { VTag, VLayout, VSep, VApp, VCenter, VStatus, VDeco };
typedef struct { int kind, y, h; uint32_t n; char *text; struct fcft_font *font; } VItem;
#define MAX_VITEMS 96

static uint32_t
line_width(struct fcft_font *f, char *text)
{
	char *end = text + strcspn(text, "\n"), was = *end;
	*end = '\0';
	uint32_t w = TEXT_WIDTH_F(f, text, 1 << 20, 0);
	*end = was;
	return w;
}

/* Lines of ct, from y down; returns the total height */
static int
vertical_lines(CustomText *ct, int kind, struct fcft_font *big, int W, int y, VItem *it, int *n)
{
	int y0 = y;
	uint32_t line = 0;
	for (char *p = ct->text; *p; line++) {
		size_t len = strcspn(p, "\n");
		if (len && *n < MAX_VITEMS) {
			VItem *v = &it[(*n)++];
			bool sep = !strncmp(p, "─", 3) && len == 3;
			struct fcft_font *f = big;
			if (!sep && sfont && line_width(f, p) > (uint32_t)(W - 4 * (int)buffer_scale)) f = sfont;
			*v = (VItem){ sep ? VSep : kind, y, sep ? font->height / 2 : f->height + (f == font ? 6 * (int)buffer_scale : 0), line, p, f };
			y += v->h;
		}
		p += len + (p[len] == '\n');
	}
	return y - y0;
}

static int
vertical_layout(Bar *bar, VItem *it)
{
	const int W = bar->width, H = bar->height, pad = side_padding * buffer_scale;
	const int cell = font->height + 10 * buffer_scale;
	int n = 0, y = pad;
	for (uint32_t i = 0; i < tags_l && i < MAX_TAGS; i++) {
		if (hide_vacant && !((bar->mtags | bar->ctags | bar->urg) & 1 << i))
			continue;
		it[n++] = (VItem){ VTag, y, cell, i, tags[i], font };
		y += cell;
	}
	if (show_layout && bar->layout && *bar->layout) {
		it[n++] = (VItem){ VLayout, y, cell, 0, bar->layout, line_width(font, bar->layout) > (uint32_t)W && sfont ? sfont : font };
		y += cell;
	}

	/* status: laid out from 0, then pushed down to the end of the bar */
	int first = n, sh = vertical_lines(&bar->status, VStatus, font, W, 0, it, &n);
	int sy = MAX(y, H - pad - sh);
	for (int i = first; i < n; i++) it[i].y += sy;

	int top = y;
	if (app_title && !custom_title && bar->app && y + font->height / 2 + cell < sy && n < MAX_VITEMS - 1) {
		if (draw_separator) { it[n++] = (VItem){ VSep, y, font->height / 2, 0, NULL, font }; y += font->height / 2; }
		it[n++] = (VItem){ VApp, y, cell, 0, NULL, font };
		top = y + cell;
	}
	if (*bar->center.text && cfont && n < MAX_VITEMS - 2) {
		int cf = n, ch = vertical_lines(&bar->center, VCenter, cfont, W, 0, it, &n), cy = (H - ch) / 2;
		if (cy < top + pad || cy + ch > sy - pad) n = cf;	/* no room */
		else {
			for (int i = cf; i < n; i++) it[i].y += cy;
			int deco = center_lines * buffer_scale, gap = bar->textpadding;
			if (deco && cy - gap - deco > top + 2 * gap && cy + ch + gap + deco < sy - 2 * gap && n < MAX_VITEMS - 1) {
				it[n++] = (VItem){ VDeco, cy - gap - deco, deco, 0, NULL, NULL };
				it[n++] = (VItem){ VDeco, cy + ch + gap, deco, 0, NULL, NULL };
			}
		}
	}
	return n;
}

/* One centered line, with the ^fg() colors of the whole text */
static void
draw_line(VItem *v, int W, int H, pixman_image_t *fg, pixman_image_t *mask, pixman_image_t *bg,
	  pixman_color_t *color, Color *colors, uint32_t ncolors)
{
	uint32_t k = 0;
	for (; k < ncolors && colors[k].start < v->text; k++)
		if (!colors[k].bg) color = &colors[k].color;
	char *end = v->text + strcspn(v->text, "\n"), was = *end;
	*end = '\0';
	int w = TEXT_WIDTH_F(v->font, v->text, 1 << 20, 0), y = v->y + (v->h + v->font->ascent - v->font->descent) / 2;
	band.y1 = MAX(0, v->y);
	band.y2 = MIN(H, v->y + v->h);
	draw_text(v->font, v->text, MAX(0, (W - w) / 2), y, fg, mask, bg, color, NULL, W + 1, H, 0, colors + k, ncolors - k);
	band.y1 = band.y2 = 0;
	*end = was;
}

/* El copo es para nombres cortos (un número); con uno ancho se queda la pastilla */
static bool
flake_fits(char *tag, float r)
{
	return lights && line_width(font, tag) <= (uint32_t)r;
}

static void
draw_vertical(Bar *bar, uint32_t *data, int W, int H, pixman_image_t *fg, pixman_image_t *mask, pixman_image_t *bg)
{
	const int s = buffer_scale;
	VItem it[MAX_VITEMS];
	int n = vertical_layout(bar, it);
	for (int i = 0; i < n; i++) {
		VItem *v = &it[i];
		switch (v->kind) {
		case VTag: {
			const bool active = bar->mtags & 1 << v->n, occupied = bar->ctags & 1 << v->n, urgent = bar->urg & 1 << v->n;
			const float r = MIN(v->h / 2 - s, W / 2 - 2 * s);
			if ((urgent || active) && flake_fits(v->text, r))
				blend_flake(data, W, H, W / 2.0f, v->y + v->h / 2.0f, r, urgent ? &urgent_bg_color : &active_bg_color);
			else if (urgent || active)
				blend_rrect(data, W, H, 5 * s, v->y + s, W - 10 * s, v->h - 2 * s, pill_radius * s, urgent ? &urgent_bg_color : &active_bg_color);
			else if (occupied)
				blend_rrect(data, W, H, (W - 3 * s) / 2, v->y + v->h - 4 * s, 3 * s, 3 * s, 3 * s, &occupied_fg_color);
			draw_line(v, W, H, fg, mask, bg, urgent ? &urgent_fg_color : active ? &active_fg_color : occupied ? &occupied_fg_color : &inactive_fg_color, NULL, 0);
			break;
		}
		case VLayout: draw_line(v, W, H, fg, mask, bg, &inactive_fg_color, NULL, 0); break;
		case VSep: blend_rrect(data, W, H, W / 4, v->y + v->h / 2, W - 2 * (W / 4), s, 0, &line_color); break;
		case VDeco: blend_rrect(data, W, H, W / 2, v->y, s, v->h, 0, &line_color); break;
		case VCenter: draw_line(v, W, H, fg, mask, bg, &center_fg_color, bar->center.colors, bar->center.colors_l); break;
		case VStatus: draw_line(v, W, H, fg, mask, bg, &status_fg_color, bar->status.colors, bar->status.colors_l); break;
		case VApp:
			if (bar->app->icon) {
				int isz = font->height;
				pixman_image_composite32(PIXMAN_OP_OVER, bar->app->icon, NULL, fg, 0, 0, 0, 0, (W - isz) / 2, v->y + (v->h - isz) / 2, isz, isz);
				pixman_image_composite32(PIXMAN_OP_OVER, bar->app->icon, NULL, mask, 0, 0, 0, 0, (W - isz) / 2, v->y + (v->h - isz) / 2, isz, isz);
			} else {
				char glyph[32];		/* "glyph  Name" */
				snprintf(glyph, sizeof glyph, "%.*s", (int)strcspn(bar->app->text, " "), bar->app->text);
				v->text = glyph;
				draw_line(v, W, H, fg, mask, bg, &title_fg_color, NULL, 0);
			}
		}
	}
}

/* Guirnalda en el borde que mira a la pantalla. Va antes que el texto y las
 * pastillas, así nunca los tapa */
static void
draw_lights(Bar *bar, uint32_t *data, int W, int H)
{
	static const pixman_color_t bulb[] = {
		{ 0xf0f0, 0x4040, 0x4a4a, 0xffff }, { 0xf2f2, 0xc1c1, 0x4e4e, 0xffff },
		{ 0x4c4c, 0xc2c2, 0x7474, 0xffff }, { 0xf5f5, 0xecec, 0xd9d9, 0xffff },
	};
	static const pixman_color_t wire = { 0x2a2a, 0x6e6e, 0x4444, 0xffff };
	const int s = buffer_scale, v = is_vertical(bar);
	const int len = v ? H : W, end = corner_radius * s + 4 * s;
	const int n = (len - 2 * end) / (22 * s);
	if (n < 1)
		return;
	const int gap = (len - 2 * end) / n;
	/* barra vertical: junto a un texto que la llena (100%) no van foquitos */
	VItem it[MAX_VITEMS];
	const int ni = v ? vertical_layout(bar, it) : 0;

	/* (u, d): u a lo largo de la barra, d hacia dentro desde el borde interior */
#define LBOX(u, d, lu, ld, rad, c) do {						\
	int d_ = bar->pos == PosTop ? H - (d) - (ld) : bar->pos == PosLeft ? W - (d) - (ld) : (d); \
	if (v) blend_rrect(data, W, H, d_, (u), (ld), (lu), (rad), (c));		\
	else blend_rrect(data, W, H, (u), d_, (lu), (ld), (rad), (c));		\
} while (0)

	for (int i = 0; i <= n; i++) {
		int u = end + i * gap;
		bool wide = false;
		for (int k = 0; k < ni && !wide; k++)
			wide = (it[k].kind == VStatus || it[k].kind == VCenter) && u + 4 * s > it[k].y
				&& u - 4 * s < it[k].y + it[k].h && line_width(it[k].font, it[k].text) > (uint32_t)(W - 16 * s);
		if (wide)
			continue;
		/* el cable cuelga un poco entre foco y foco */
		if (i < n)
			for (int k = 0; k < 4; k++)
				LBOX(u + k * gap / 4, k == 0 || k == 3 ? 6 * s : 5 * s, (k + 1) * gap / 4 - k * gap / 4, s, 0, &wire);
		const pixman_color_t *c = &bulb[i % 4];
		bool lit = lights_still || i % 3 != (int)(lights_phase % 3);
		pixman_color_t body = *c, glow = *c;
		if (!lit) {
			body.red /= 2; body.green /= 2; body.blue /= 2;
		} else {
			glow.alpha = 0x3000;
			LBOX(u - 5 * s, 0, 10 * s, 8 * s, 4 * s, &glow);
		}
		LBOX(u - 1 * s, 5 * s, 3 * s, 2 * s, 0, &wire);		/* casquillo */
		LBOX(u - 2 * s, s, 5 * s, 5 * s, 5 * s / 2, &body);
	}
#undef LBOX
}

static void
lights_frame_done(void *data, struct wl_callback *cb, uint32_t time)
{
	wl_callback_destroy(cb);
	((Bar *)data)->lights_cb = NULL;
}

static const struct wl_callback_listener lights_frame_listener = {
	.done = lights_frame_done,
};

static void
lights_drop(Bar *bar)
{
	if (bar->lights_cb)
		wl_callback_destroy(bar->lights_cb);
	bar->lights_cb = NULL;
}

static uint64_t
now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000ull + t.tv_nsec / 1000000;
}

/* A battery of the machine is discharging (mice and headsets do not count) */
static bool
on_battery(void)
{
	const char *root = getenv("VANTA_SYSROOT");	/* tests */
	char base[300], path[600], v[32];
	DIR *dir;
	struct dirent *e;
	bool yes = false;
	snprintf(base, sizeof base, "%s/sys/class/power_supply", root ? root : "");
	if (!(dir = opendir(base)))
		return false;
	while (!yes && (e = readdir(dir))) {
		static const char *file[] = { "scope", "status" };
		for (int i = 0; i < 2; i++) {
			snprintf(path, sizeof path, "%s/%s/%s", base, e->d_name, file[i]);
			FILE *f = fopen(path, "r");
			if (!f)
				continue;
			if (!fgets(v, sizeof v, f))
				*v = '\0';
			fclose(f);
			if (i == 0 && !strncmp(v, "Device", 6))
				break;
			if (i == 1 && !strncmp(v, "Discharging", 11))
				yes = true;
		}
	}
	closedir(dir);
	return yes;
}

/* How long the loop may sleep; NULL = until something happens (lights off).
 * Advances the blink when it is due. */
static struct timeval *
lights_tick(struct timeval *tv)
{
	if (!lights)
		return NULL;
	const uint64_t now = now_ms();
	Bar *bar;
	if (now >= lights_bat_at) {
		lights_bat_at = now + 10000;
		bool still = on_battery();
		if (still != lights_still) {
			lights_still = still;
			wl_list_for_each(bar, &bar_list, link)
				bar->redraw = true;
		}
	}
	uint64_t wake = lights_bat_at;
	if (!lights_still) {
		bool seen = false;
		wl_list_for_each(bar, &bar_list, link)
			if (!bar->hidden && bar->configured && !bar->lights_cb)
				seen = true;
		if (seen && now >= lights_at) {
			lights_phase++;
			lights_at = now + LIGHTS_MS;
			wl_list_for_each(bar, &bar_list, link) {
				if (bar->hidden || !bar->configured || bar->lights_cb)
					continue;
				bar->lights_cb = wl_surface_frame(bar->wl_surface);
				wl_callback_add_listener(bar->lights_cb, &lights_frame_listener, bar);
				bar->lights_step = !bar->redraw;
				bar->redraw = true;
			}
		}
		if (seen && lights_at < wake)
			wake = lights_at;
	}
	const uint64_t ms = wake > now ? wake - now : 0;
	*tv = (struct timeval){ .tv_sec = ms / 1000, .tv_usec = ms % 1000 * 1000 };
	return tv;
}

static int
draw_frame(Bar *bar)
{
	/* Allocate buffer to be attached to the surface */
	int fd = allocate_shm_file(bar->bufsize);
	if (fd == -1)
		return -1;

	uint32_t *data = mmap(NULL, bar->bufsize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (data == MAP_FAILED) {
		close(fd);
		return -1;
	}

	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, bar->bufsize);
	struct wl_buffer *buffer = wl_shm_pool_create_buffer(pool, 0, bar->width, bar->height, bar->stride, WL_SHM_FORMAT_ARGB8888);
	wl_buffer_add_listener(buffer, &wl_buffer_listener, NULL);
	wl_shm_pool_destroy(pool);
	close(fd);

	const int W = bar->width, H = bar->height;
	const int s = buffer_scale;

	/* Bar body: one rounded, translucent rectangle */
	memset(data, 0, bar->bufsize);
	blend_rrect(data, W, H, 0, 0, W, H, corner_radius * s, &bar_bg_color);
	if (lights)
		draw_lights(bar, data, W, H);

	pixman_image_t *final = pixman_image_create_bits(PIXMAN_a8r8g8b8, W, H, data, W * 4);
	pixman_image_t *foreground = pixman_image_create_bits(PIXMAN_a8r8g8b8, W, H, NULL, W * 4);
	pixman_image_t *foreground_mask = pixman_image_create_bits(PIXMAN_a8, W, H, NULL, W * 4);
	pixman_image_t *background = pixman_image_create_bits(PIXMAN_a8r8g8b8, W, H, NULL, W * 4);

	if (is_vertical(bar)) {
		draw_vertical(bar, data, W, H, foreground, foreground_mask, background);
		goto compose;
	}

	Layout L;
	compute_layout(bar, &L);

	const uint32_t y = (H + font->ascent - font->descent) / 2;
	const int pill_h = MIN(H - 2 * s * 3, (int)font->height + 6 * s);
	const int pill_y = (H - pill_h) / 2;

	/* Tags: pill behind the active one, dot under occupied ones */
	for (uint32_t i = 0; i < tags_l && i < MAX_TAGS; i++) {
		if (!L.tag_shown[i])
			continue;
		const bool active = bar->mtags & 1 << i;
		const bool occupied = bar->ctags & 1 << i;
		const bool urgent = bar->urg & 1 << i;
		pixman_color_t *fg = urgent ? &urgent_fg_color : (active ? &active_fg_color : (occupied ? &occupied_fg_color : &inactive_fg_color));

		if (urgent || active) {
			pixman_color_t *bg = urgent ? &urgent_bg_color : &active_bg_color;
			/* el copo: hasta donde dejan la barra y las etiquetas de al lado */
			const float r = MIN(MIN(pill_h / 2 + s, H / 2 - s), (int)L.tag_w[i] / 2 + s);
			if (flake_fits(tags[i], r))
				blend_flake(data, W, H, L.tag_x[i] + L.tag_w[i] / 2.0f, H / 2.0f, r, bg);
			else
				blend_rrect(data, W, H, L.tag_x[i] + s, pill_y, L.tag_w[i] - 2 * s, pill_h, pill_radius * s, bg);
		} else if (occupied) {
			int d = MAX(2, 3 * s);
			int dy = MIN(H - d - 2 * s, (H + (int)font->height) / 2);
			blend_rrect(data, W, H, L.tag_x[i] + (L.tag_w[i] - d) / 2, dy, d, d, d, &occupied_fg_color);
		}
		draw_text(font, tags[i], L.tag_x[i], y, foreground, foreground_mask, background,
			  fg, NULL, W, H, bar->textpadding, NULL, 0);
	}

	if (L.layout_w)
		draw_text(font, bar->layout, L.layout_x, y, foreground, foreground_mask, background,
			  &inactive_fg_color, NULL, W, H, bar->textpadding, NULL, 0);

	if (L.sep_x) {
		int sh = font->height * 3 / 4;
		blend_rrect(data, W, H, L.sep_x, (H - sh) / 2, s, sh, 0, &line_color);
	}

	if (L.icon_x && bar->app && bar->app->icon) {
		int isz = font->height;
		pixman_image_composite32(PIXMAN_OP_OVER, bar->app->icon, NULL, foreground, 0, 0, 0, 0,
					 L.icon_x, (H - isz) / 2, isz, isz);
		/* foreground is drawn through this mask: give it the icon's alpha */
		pixman_image_composite32(PIXMAN_OP_OVER, bar->app->icon, NULL, foreground_mask, 0, 0, 0, 0,
					 L.icon_x, (H - isz) / 2, isz, isz);
	}
	if (L.title_x && L.title_max > L.title_x)
		draw_text(font, bar_title(bar), L.title_x, y, foreground, foreground_mask, background,
			  (bar->sel && active_color_title) ? &active_fg_color : &title_fg_color,
			  &transparent_color, L.title_max, H, 0,
			  custom_title ? bar->title.colors : NULL,
			  custom_title ? bar->title.colors_l : 0);

	if (L.center_w) {
		const uint32_t cy = (H + cfont->ascent - cfont->descent) / 2;
		draw_text(cfont, bar->center.text, L.center_x, cy, foreground, foreground_mask, background,
			  &center_fg_color, &transparent_color, L.center_x + L.center_w, H, bar->textpadding,
			  bar->center.colors, bar->center.colors_l);
		if (L.deco_w) {
			int ly = H / 2;
			blend_rrect(data, W, H, L.center_x - L.deco_gap - L.deco_w, ly, L.deco_w, s, 0, &line_color);
			blend_rrect(data, W, H, L.center_x + L.center_w + L.deco_gap, ly, L.deco_w, s, 0, &line_color);
		}
	}

	draw_text(font, bar->status.text, L.status_x, y, foreground, foreground_mask, background,
		  &status_fg_color, &transparent_color, L.status_x + L.status_w, H, bar->textpadding,
		  bar->status.colors, bar->status.colors_l);

compose:
	/* Inline ^bg() colors, then text */
	pixman_image_composite32(PIXMAN_OP_OVER, background, NULL, final, 0, 0, 0, 0, 0, 0, W, H);
	pixman_image_set_alpha_map(foreground, foreground_mask, 0, 0);
	pixman_image_composite32(PIXMAN_OP_OVER, foreground, foreground_mask, final, 0, 0, 0, 0, 0, 0, W, H);

	pixman_image_unref(foreground);
	pixman_image_unref(foreground_mask);
	pixman_image_unref(background);
	pixman_image_unref(final);

	munmap(data, bar->bufsize);

	wl_surface_set_buffer_scale(bar->wl_surface, buffer_scale);
	wl_surface_attach(bar->wl_surface, buffer, 0, 0);
	if (bar->lights_step) {	/* solo la franja de los foquitos */
		const int t = 9 * s;
		if (is_vertical(bar))
			wl_surface_damage_buffer(bar->wl_surface, bar->pos == PosLeft ? W - t : 0, 0, t, H);
		else
			wl_surface_damage_buffer(bar->wl_surface, 0, bar->pos == PosTop ? H - t : 0, W, t);
		bar->lights_step = false;
	} else
		wl_surface_damage_buffer(bar->wl_surface, 0, 0, W, H);
	wl_surface_commit(bar->wl_surface);

	return 0;
}

/* Layer-surface setup adapted from layer-shell example in [wlroots] */
static void
layer_surface_configure(void *data, struct zwlr_layer_surface_v1 *surface,
			uint32_t serial, uint32_t w, uint32_t h)
{
	w = w * buffer_scale;
	h = h * buffer_scale;

	zwlr_layer_surface_v1_ack_configure(surface, serial);
	
	Bar *bar = (Bar *)data;
	
	if (bar->configured && w == bar->width && h == bar->height)
		return;
	
	bar->width = w;
	bar->height = h;
	bar->stride = bar->width * 4;
	bar->bufsize = bar->stride * bar->height;
	bar->configured = true;

	draw_frame(bar);
}

static void
layer_surface_closed(void *data, struct zwlr_layer_surface_v1 *surface)
{
}

static const struct zwlr_layer_surface_v1_listener layer_surface_listener = {
	.configure = layer_surface_configure,
	.closed = layer_surface_closed,
};

static void
cleanup(void)
{
	if (socketpath)
		unlink(socketpath);
}

static void
output_name(void *data, struct zxdg_output_v1 *xdg_output, const char *name)
{
	Bar *bar = (Bar *)data;
	
	if (bar->xdg_output_name)
		free(bar->xdg_output_name);
	if (!(bar->xdg_output_name = strdup(name)))
		EDIE("strdup");
}

static void
output_logical_position(void *data, struct zxdg_output_v1 *xdg_output,
			int32_t x, int32_t y)
{
}

static void
output_logical_size(void *data, struct zxdg_output_v1 *xdg_output,
		    int32_t width, int32_t height)
{
}

static void
output_done(void *data, struct zxdg_output_v1 *xdg_output)
{
}

static void
output_description(void *data, struct zxdg_output_v1 *xdg_output,
		   const char *description)
{
}

static const struct zxdg_output_v1_listener output_listener = {
	.name = output_name,
	.logical_position = output_logical_position,
	.logical_size = output_logical_size,
	.done = output_done,
	.description = output_description
};

/* Vanta: where the click happened, so popups can open right next to the icon.
 * VANTA_X runs along the bar and VANTA_Y away from its edge, whatever side it is on */
static int click_x = -1;
static const char *click_output;
static Bar *click_bar;

static void
shell_command(char *command)
{
	if (fork() == 0) {
		setsid();
		/* not the bar's: an ignored SIGCHLD breaks system() and waitpid(),
		 * and stdin is the pipe with the status of dwl */
		signal(SIGCHLD, SIG_DFL);
		int null = open("/dev/null", O_RDONLY);
		if (null > 0) {
			dup2(null, STDIN_FILENO);
			close(null);
		}
		if (click_bar) {
			char b[32];
			snprintf(b, sizeof b, "%d", click_x);
			setenv("VANTA_X", b, 1);
			snprintf(b, sizeof b, "%u", (unsigned)(margin_top + thickness(click_bar) / buffer_scale));
			setenv("VANTA_Y", b, 1);
			setenv("VANTA_EDGE", position_names[click_bar->pos], 1);
			snprintf(b, sizeof b, "%d", margin_side);
			setenv("VANTA_MARGIN", b, 1);
			if (click_output)
				setenv("VANTA_OUTPUT", click_output, 1);
		}
		execl("/bin/sh", "sh", "-c", command, NULL);
		_exit(127);
	}
}

static void
pointer_enter(void *data, struct wl_pointer *pointer,
	      uint32_t serial, struct wl_surface *surface,
	      wl_fixed_t surface_x, wl_fixed_t surface_y)
{
	Seat *seat = (Seat *)data;

	seat->bar = NULL;
	Bar *bar;
	wl_list_for_each(bar, &bar_list, link) {
		if (bar->wl_surface == surface) {
			seat->bar = bar;
			break;
		}
	}
	/* the enter event carries the position too: a click right after entering
	 * (e.g. after a popup closed) must not reuse a stale x */
	seat->pointer_x = wl_fixed_to_int(surface_x);
	seat->pointer_y = wl_fixed_to_int(surface_y);

	if (!cursor_image) {
		const char *size_str = getenv("XCURSOR_SIZE");
		int size = size_str ? atoi(size_str) : 0;
		if (size == 0)
			size = 24;
		/* kept even without "left_ptr", not to load it again on every enter */
		if (!cursor_theme)
			cursor_theme = wl_cursor_theme_load(getenv("XCURSOR_THEME"), size * buffer_scale, shm);
		struct wl_cursor *cursor = cursor_theme ? wl_cursor_theme_get_cursor(cursor_theme, "left_ptr") : NULL;
		if (!cursor)
			return;
		cursor_image = cursor->images[0];
		if (!cursor_surface)
			cursor_surface = wl_compositor_create_surface(compositor);
		wl_surface_set_buffer_scale(cursor_surface, buffer_scale);
		wl_surface_attach(cursor_surface, wl_cursor_image_get_buffer(cursor_image), 0, 0);
		wl_surface_damage_buffer(cursor_surface, 0, 0, cursor_image->width, cursor_image->height);
		wl_surface_commit(cursor_surface);
	}
	/* the hotspot is in surface coordinates */
	wl_pointer_set_cursor(pointer, serial, cursor_surface,
			      cursor_image->hotspot_x / buffer_scale,
			      cursor_image->hotspot_y / buffer_scale);
}

/* Loaded again, at the new size, on the next pointer enter */
static void
drop_cursor(void)
{
	if (cursor_theme)
		wl_cursor_theme_destroy(cursor_theme);
	cursor_theme = NULL;
	cursor_image = NULL;
}

static void
pointer_leave(void *data, struct wl_pointer *pointer,
	      uint32_t serial, struct wl_surface *surface)
{
	Seat *seat = (Seat *)data;
	
	seat->bar = NULL;
}

static void
pointer_button(void *data, struct wl_pointer *pointer, uint32_t serial,
	       uint32_t time, uint32_t button, uint32_t state)
{
	Seat *seat = (Seat *)data;

	seat->pointer_button = state == WL_POINTER_BUTTON_STATE_PRESSED ? button : 0;
}

static void
pointer_motion(void *data, struct wl_pointer *pointer, uint32_t time,
	       wl_fixed_t surface_x, wl_fixed_t surface_y)
{
	Seat *seat = (Seat *)data;
	
	seat->pointer_x = wl_fixed_to_int(surface_x);
	seat->pointer_y = wl_fixed_to_int(surface_y);
}

static void
run_buttons(Bar *bar, CustomText *ct, uint32_t btn, int64_t rel, bool any_x, int64_t origin)
{
	for (uint32_t i = 0; i < ct->buttons_l; i++) {
		Button *b = &ct->buttons[i];
		if (b->btn == btn && (any_x || (rel >= b->x1 && rel < b->x2))) {
			/* center of the clicked region, in surface coordinates */
			click_x = (int)((any_x ? origin : origin + (b->x1 + b->x2) / 2) / buffer_scale) + margin_side;
			click_output = bar->xdg_output_name;
			click_bar = bar;
			shell_command(b->command);
			click_bar = NULL;
			return;
		}
	}
}

static void
click_tag(Bar *bar, uint32_t btn, uint32_t i)
{
	if (ipc) {
		if (btn == BTN_LEFT)
			zdwl_ipc_output_v2_set_tags(bar->dwl_wm_output, 1 << i, 1);
		else if (btn == BTN_MIDDLE)
			zdwl_ipc_output_v2_set_tags(bar->dwl_wm_output, ~0, 1);
		else if (btn == BTN_RIGHT)
			zdwl_ipc_output_v2_set_tags(bar->dwl_wm_output, bar->mtags ^ (1 << i), 0);
	} else if (tag_cmd && btn == BTN_LEFT) {
		char cmd[256];
		snprintf(cmd, sizeof cmd, "%s %u", tag_cmd, i + 1);
		shell_command(cmd);
	}
}

static void
click_layout(Bar *bar, uint32_t btn)
{
	if (!ipc)
		return;
	if (btn == BTN_LEFT)
		zdwl_ipc_output_v2_set_layout(bar->dwl_wm_output, bar->last_layout_idx);
	else if (btn == BTN_RIGHT)
		zdwl_ipc_output_v2_set_layout(bar->dwl_wm_output, 2);
}

static void
vertical_click(Bar *bar, uint32_t btn, int y)
{
	VItem it[MAX_VITEMS];
	int n = vertical_layout(bar, it), i = 0;
	while (i < n && (y < it[i].y || y >= it[i].y + it[i].h)) i++;
	if (i == n)
		return;
	if (it[i].kind == VTag) { click_tag(bar, btn, it[i].n); return; }
	if (it[i].kind == VLayout) { click_layout(bar, btn); return; }
	if (it[i].kind != VCenter && it[i].kind != VStatus)
		return;
	CustomText *ct = it[i].kind == VCenter ? &bar->center : &bar->status;
	for (uint32_t b = 0; b < ct->buttons_l; b++) {
		Button *k = &ct->buttons[b];
		if (k->btn != btn || it[i].n < k->l1 || it[i].n > k->l2)
			continue;
		int y0 = it[i].y, y1 = it[i].y + it[i].h;	/* all its lines */
		for (int j = 0; j < n; j++)
			if (it[j].kind == it[i].kind && it[j].n >= k->l1 && it[j].n <= k->l2) {
				y0 = MIN(y0, it[j].y);
				y1 = MAX(y1, it[j].y + it[j].h);
			}
		click_x = (y0 + y1) / 2 / (int)buffer_scale + margin_side;
		click_output = bar->xdg_output_name;
		click_bar = bar;
		shell_command(k->command);
		click_bar = NULL;
		return;
	}
}

/* Dispatch a click or wheel "button" at buffer coordinates px, py */
static void
bar_click(Bar *bar, uint32_t btn, uint32_t px, uint32_t py)
{
	if (is_vertical(bar)) {
		vertical_click(bar, btn, py);
		return;
	}
	Layout L;
	compute_layout(bar, &L);

	for (uint32_t i = 0; i < tags_l && i < MAX_TAGS; i++) {
		if (!L.tag_shown[i] || px < L.tag_x[i] || px >= L.tag_x[i] + L.tag_w[i])
			continue;
		click_tag(bar, btn, i);
		return;
	}

	if (L.layout_w && px >= L.layout_x && px < L.layout_x + L.layout_w) {
		click_layout(bar, btn);
		return;
	}

	if (L.status_w && px >= L.status_x) {
		run_buttons(bar, &bar->status, btn, (int64_t)px - L.status_x - bar->textpadding, false, L.status_x + bar->textpadding);
		return;
	}

	if (L.center_w && px + L.deco_w + L.deco_gap >= L.center_x
	    && px < L.center_x + L.center_w + L.deco_gap + L.deco_w) {
		/* center uses a bigger font: any matching button fires */
		run_buttons(bar, &bar->center, btn, 0, true, L.center_x + L.center_w / 2);
		return;
	}

	if (custom_title && L.title_x && px >= L.title_x && px < L.title_max)
		run_buttons(bar, &bar->title, btn, (int64_t)px - L.title_x, false, L.title_x);
}

static void
pointer_frame(void *data, struct wl_pointer *pointer)
{
	Seat *seat = (Seat *)data;

	if (!seat->pointer_button || !seat->bar)
		return;

	bar_click(seat->bar, seat->pointer_button, seat->pointer_x * buffer_scale, seat->pointer_y * buffer_scale);
	seat->pointer_button = 0;
}

static void
pointer_axis(void *data, struct wl_pointer *pointer,
	     uint32_t time, uint32_t axis, wl_fixed_t value)
{
}

static void
pointer_axis_discrete(void *data, struct wl_pointer *pointer,
		      uint32_t axis, int32_t discrete)
{
	Seat *seat = (Seat *)data;

	if (!seat->bar || axis != WL_POINTER_AXIS_VERTICAL_SCROLL)
		return;

	bar_click(seat->bar, discrete < 0 ? WheelUp : WheelDown, seat->pointer_x * buffer_scale, seat->pointer_y * buffer_scale);
}

static void
pointer_axis_source(void *data, struct wl_pointer *pointer,
		    uint32_t axis_source)
{
}

static void
pointer_axis_stop(void *data, struct wl_pointer *pointer,
		  uint32_t time, uint32_t axis)
{
}

static void
pointer_axis_value120(void *data, struct wl_pointer *pointer,
		      uint32_t axis, int32_t discrete)
{
}

static const struct wl_pointer_listener pointer_listener = {
	.axis = pointer_axis,
	.axis_discrete = pointer_axis_discrete,
	.axis_source = pointer_axis_source,
	.axis_stop = pointer_axis_stop,
	.axis_value120 = pointer_axis_value120,
	.button = pointer_button,
	.enter = pointer_enter,
	.frame = pointer_frame,
	.leave = pointer_leave,
	.motion = pointer_motion,
};

static void
seat_capabilities(void *data, struct wl_seat *wl_seat,
		  uint32_t capabilities)
{
	Seat *seat = (Seat *)data;
	
	uint32_t has_pointer = capabilities & WL_SEAT_CAPABILITY_POINTER;
	if (has_pointer && !seat->wl_pointer) {
		seat->wl_pointer = wl_seat_get_pointer(seat->wl_seat);
		wl_pointer_add_listener(seat->wl_pointer, &pointer_listener, seat);
	} else if (!has_pointer && seat->wl_pointer) {
		wl_pointer_destroy(seat->wl_pointer);
		seat->wl_pointer = NULL;
	}
}

static void
seat_name(void *data, struct wl_seat *wl_seat, const char *name)
{
}

static const struct wl_seat_listener seat_listener = {
	.capabilities = seat_capabilities,
	.name = seat_name,
};

/* Side of the screen, size and margins. Floating bar: the compositor adds the
 * margin to the exclusive zone */
static void
place_bar(Bar *bar)
{
	static const uint32_t side[] = { ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP, ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM,
					 ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT, ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT };
	const uint32_t t = thickness(bar) / buffer_scale;
	const int m = margin_top, l = margin_side;
	if (is_vertical(bar)) {
		zwlr_layer_surface_v1_set_size(bar->layer_surface, t, 0);
		zwlr_layer_surface_v1_set_anchor(bar->layer_surface, side[bar->pos] | side[PosTop] | side[PosBottom]);
		zwlr_layer_surface_v1_set_margin(bar->layer_surface, l, bar->pos == PosRight ? m : 0, l, bar->pos == PosLeft ? m : 0);
	} else {
		zwlr_layer_surface_v1_set_size(bar->layer_surface, 0, t);
		zwlr_layer_surface_v1_set_anchor(bar->layer_surface, side[bar->pos] | side[PosLeft] | side[PosRight]);
		zwlr_layer_surface_v1_set_margin(bar->layer_surface, bar->pos == PosTop ? m : 0, l, bar->pos == PosBottom ? m : 0, l);
	}
	zwlr_layer_surface_v1_set_exclusive_zone(bar->layer_surface, t);
}

static void
show_bar(Bar *bar)
{
	bar->wl_surface = wl_compositor_create_surface(compositor);
	if (!bar->wl_surface)
		DIE("Could not create wl_surface");

	bar->layer_surface = zwlr_layer_shell_v1_get_layer_surface(layer_shell, bar->wl_surface, bar->wl_output,
								   ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM, PROGRAM);
	if (!bar->layer_surface)
		DIE("Could not create layer_surface");
	zwlr_layer_surface_v1_add_listener(bar->layer_surface, &layer_surface_listener, bar);

	place_bar(bar);
	wl_surface_commit(bar->wl_surface);

	bar->hidden = false;
}

static void
hide_bar(Bar *bar)
{
	lights_drop(bar);
	zwlr_layer_surface_v1_destroy(bar->layer_surface);
	wl_surface_destroy(bar->wl_surface);

	bar->configured = false;
	bar->hidden = true;
}

static void
dwl_wm_tags(void *data, struct zdwl_ipc_manager_v2 *dwl_wm,
	uint32_t amount)
{
	if (!tags && !(tags = malloc(amount * sizeof(char *))))
		EDIE("malloc");
	uint32_t i = tags_l;
	ARRAY_EXPAND(tags, tags_l, tags_c, MAX(0, (int)amount - (int)tags_l));
	for (; i < amount; i++)
		if (!(tags[i] = strdup(tags_names[MIN(i, LENGTH(tags_names)-1)])))
			EDIE("strdup");
}

static void
dwl_wm_layout(void *data, struct zdwl_ipc_manager_v2 *dwl_wm,
	const char *name)
{
	char **ptr;
	ARRAY_APPEND(layouts, layouts_l, layouts_c, ptr);
	if (!(*ptr = strdup(name)))
		EDIE("strdup");
}

static const struct zdwl_ipc_manager_v2_listener dwl_wm_listener = {
	.tags = dwl_wm_tags,
	.layout = dwl_wm_layout
};

static void
dwl_wm_output_toggle_visibility(void *data, struct zdwl_ipc_output_v2 *dwl_wm_output)
{
	Bar *bar = (Bar *)data;

	if (bar->hidden)
		show_bar(bar);
	else
		hide_bar(bar);
}

static void
dwl_wm_output_active(void *data, struct zdwl_ipc_output_v2 *dwl_wm_output,
	uint32_t active)
{
	Bar *bar = (Bar *)data;

	if (active != bar->sel)
		bar->sel = active;
}

static void
dwl_wm_output_tag(void *data, struct zdwl_ipc_output_v2 *dwl_wm_output,
	uint32_t tag, uint32_t state, uint32_t clients, uint32_t focused)
{
	Bar *bar = (Bar *)data;

	if (state & ZDWL_IPC_OUTPUT_V2_TAG_STATE_ACTIVE)
		bar->mtags |= 1 << tag;
	else
		bar->mtags &= ~(1 << tag);
	if (clients > 0)
		bar->ctags |= 1 << tag;
	else
		bar->ctags &= ~(1 << tag);
	if (state & ZDWL_IPC_OUTPUT_V2_TAG_STATE_URGENT)
		bar->urg |= 1 << tag;
	else
		bar->urg &= ~(1 << tag);
}

static void
dwl_wm_output_layout(void *data, struct zdwl_ipc_output_v2 *dwl_wm_output,
	uint32_t layout)
{
	Bar *bar = (Bar *)data;

	bar->last_layout_idx = bar->layout_idx;
	bar->layout_idx = layout;
}

static void
dwl_wm_output_title(void *data, struct zdwl_ipc_output_v2 *dwl_wm_output,
	const char *title)
{
	if (custom_title)
		return;

	Bar *bar = (Bar *)data;

	if (bar->window_title)
		free(bar->window_title);
	if (!(bar->window_title = strdup(title)))
		EDIE("strdup");
}

static void
dwl_wm_output_appid(void *data, struct zdwl_ipc_output_v2 *dwl_wm_output,
	const char *appid)
{
	if (app_title && !custom_title)
		set_appid((Bar *)data, appid);
}

static void
dwl_wm_output_layout_symbol(void *data, struct zdwl_ipc_output_v2 *dwl_wm_output,
	const char *layout)
{
	Bar *bar = (Bar *)data;

	if (layouts[bar->layout_idx])
		free(layouts[bar->layout_idx]);
	if (!(layouts[bar->layout_idx] = strdup(layout)))
		EDIE("strdup");
	bar->layout = layouts[bar->layout_idx];
}

static void
dwl_wm_output_frame(void *data, struct zdwl_ipc_output_v2 *dwl_wm_output)
{
	Bar *bar = (Bar *)data;
	bar->redraw = true;
}

static void
dwl_wm_output_fullscreen(void *data, struct zdwl_ipc_output_v2 *dwl_wm_output,
	uint32_t is_fullscreen)
{
}

static void
dwl_wm_output_floating(void *data, struct zdwl_ipc_output_v2 *dwl_wm_output,
	uint32_t is_floating)
{
}

static const struct zdwl_ipc_output_v2_listener dwl_wm_output_listener = {
	.toggle_visibility = dwl_wm_output_toggle_visibility,
	.active = dwl_wm_output_active,
	.tag = dwl_wm_output_tag,
	.layout = dwl_wm_output_layout,
	.title = dwl_wm_output_title,
	.appid = dwl_wm_output_appid,
	.layout_symbol = dwl_wm_output_layout_symbol,
	.frame = dwl_wm_output_frame,
	.fullscreen = dwl_wm_output_fullscreen,
	.floating = dwl_wm_output_floating
};

static void
setup_bar(Bar *bar)
{
	bar->textpadding = textpadding;
	bar->pos = position;
	bar->hidden = hidden;

	bar->xdg_output = zxdg_output_manager_v1_get_xdg_output(output_manager, bar->wl_output);
	if (!bar->xdg_output)
		DIE("Could not create xdg_output");
	zxdg_output_v1_add_listener(bar->xdg_output, &output_listener, bar);

	if (ipc) {
		bar->dwl_wm_output = zdwl_ipc_manager_v2_get_output(dwl_wm, bar->wl_output);
		if (!bar->dwl_wm_output)
			DIE("Could not create dwl_wm_output");
		zdwl_ipc_output_v2_add_listener(bar->dwl_wm_output, &dwl_wm_output_listener, bar);
	}
	
	if (!bar->hidden)
		show_bar(bar);
}

static void
wl_output_geometry(void *data, struct wl_output *wl_output, int32_t x, int32_t y,
		   int32_t physical_width, int32_t physical_height, int32_t subpixel,
		   const char *make, const char *model, int32_t transform)
{
}

static void
wl_output_mode(void *data, struct wl_output *wl_output, uint32_t flags,
	       int32_t width, int32_t height, int32_t refresh)
{
}

static void
wl_output_done(void *data, struct wl_output *wl_output)
{
	scale_dirty = true;
}

static void
wl_output_scale(void *data, struct wl_output *wl_output, int32_t factor)
{
	Bar *bar = (Bar *)data;
	bar->scale = MAX(1, MIN(factor, 8));
}

static const struct wl_output_listener wl_output_listener = {
	.geometry = wl_output_geometry,
	.mode = wl_output_mode,
	.done = wl_output_done,
	.scale = wl_output_scale,
};

static void
handle_global(void *data, struct wl_registry *registry,
	      uint32_t name, const char *interface, uint32_t version)
{
	if (!strcmp(interface, wl_compositor_interface.name)) {
		compositor = wl_registry_bind(registry, name, &wl_compositor_interface, 4);
	} else if (!strcmp(interface, wl_shm_interface.name)) {
		shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
	} else if (!strcmp(interface, zwlr_layer_shell_v1_interface.name)) {
		layer_shell = wl_registry_bind(registry, name, &zwlr_layer_shell_v1_interface, 1);
	} else if (!strcmp(interface, zxdg_output_manager_v1_interface.name)) {
		output_manager = wl_registry_bind(registry, name, &zxdg_output_manager_v1_interface, 2);
	} else if (!strcmp(interface, zdwl_ipc_manager_v2_interface.name)) {
		if (ipc) {
			dwl_wm = wl_registry_bind(registry, name, &zdwl_ipc_manager_v2_interface, 2);
			zdwl_ipc_manager_v2_add_listener(dwl_wm, &dwl_wm_listener, NULL);
		}
	} else if (!strcmp(interface, wl_output_interface.name)) {
		Bar *bar = calloc(1, sizeof(Bar));
		if (!bar)
			EDIE("calloc");
		bar->registry_name = name;
		bar->wl_output = wl_registry_bind(registry, name, &wl_output_interface, MIN(version, 2));
		wl_output_add_listener(bar->wl_output, &wl_output_listener, bar);
		if (run_display)
			setup_bar(bar);
		wl_list_insert(&bar_list, &bar->link);
	} else if (!strcmp(interface, wl_seat_interface.name)) {
		Seat *seat = calloc(1, sizeof(Seat));
		if (!seat)
			EDIE("calloc");
		seat->registry_name = name;
		seat->wl_seat = wl_registry_bind(registry, name, &wl_seat_interface, 7);
		wl_seat_add_listener(seat->wl_seat, &seat_listener, seat);
		wl_list_insert(&seat_list, &seat->link);
	}
}

static void
teardown_bar(Bar *bar)
{
	Seat *seat;
	wl_list_for_each(seat, &seat_list, link)
		if (seat->bar == bar)
			seat->bar = NULL;
	if (bar->status.colors)
		free(bar->status.colors);
	if (bar->status.buttons)
		free(bar->status.buttons);
	if (bar->title.colors)
		free(bar->title.colors);
	if (bar->title.buttons)
		free(bar->title.buttons);
	if (bar->center.colors)
		free(bar->center.colors);
	if (bar->center.buttons)
		free(bar->center.buttons);
	if (bar->window_title)
		free(bar->window_title);
	if (!ipc && bar->layout)
		free(bar->layout);
	if (ipc)
		zdwl_ipc_output_v2_destroy(bar->dwl_wm_output);
	if (bar->xdg_output_name)
		free(bar->xdg_output_name);
	lights_drop(bar);
	if (!bar->hidden) {
		zwlr_layer_surface_v1_destroy(bar->layer_surface);
		wl_surface_destroy(bar->wl_surface);
	}
	zxdg_output_v1_destroy(bar->xdg_output);
	wl_output_destroy(bar->wl_output);
	free(bar);
}

static void
teardown_seat(Seat *seat)
{
	if (seat->wl_pointer)
		wl_pointer_destroy(seat->wl_pointer);
	wl_seat_destroy(seat->wl_seat);
	free(seat);
}

static void
handle_global_remove(void *data, struct wl_registry *registry, uint32_t name)
{
	Bar *bar;
	Seat *seat;
	
	wl_list_for_each(bar, &bar_list, link) {
		if (bar->registry_name == name) {
			wl_list_remove(&bar->link);
			teardown_bar(bar);
			scale_dirty = true;
			return;
		}
	}
	wl_list_for_each(seat, &seat_list, link) {
		if (seat->registry_name == name) {
			wl_list_remove(&seat->link);
			teardown_seat(seat);
			return;
		}
	}
}

static const struct wl_registry_listener registry_listener = {
	.global = handle_global,
	.global_remove = handle_global_remove
};

static int
advance_word(char **beg, char **end)
{
	for (*beg = *end; **beg == ' '; (*beg)++);
	for (*end = *beg; **end && **end != ' '; (*end)++);
	if (!**end)
		/* last word */
		return -1;
	**end = '\0';
	(*end)++;
	return 0;
}

#define ADVANCE() advance_word(&wordbeg, &wordend)
#define ADVANCE_IF_LAST_CONT() if (ADVANCE() == -1) continue
#define ADVANCE_IF_LAST_RET() if (ADVANCE() == -1) return

static void
read_stdin(void)
{
	static size_t len = 0;	/* what is left of a line cut between two reads */
	for (;;) {
		ssize_t rv = read(STDIN_FILENO, stdinbuf + len, stdinbuf_cap - len);
		if (rv == -1) {
			if (errno == EINTR)
				continue;
			if (errno == EWOULDBLOCK)
				break;
			EDIE("read");
		}
		if (rv == 0) {
			/* what did arrive is still handled below */
			run_display = false;
			break;
		}

		if ((len += rv) > stdinbuf_cap / 2)
			if (!(stdinbuf = realloc(stdinbuf, (stdinbuf_cap *= 2))))
				EDIE("realloc");
	}

	char *linebeg, *lineend;
	char *wordbeg, *wordend;
	
	for (linebeg = stdinbuf;
	     (lineend = memchr(linebeg, '\n', stdinbuf + len - linebeg));
	     linebeg = lineend) {
		*lineend++ = '\0';
		wordend = linebeg;

		ADVANCE_IF_LAST_CONT();

		Bar *it, *bar = NULL;
		wl_list_for_each(it, &bar_list, link) {
			if (it->xdg_output_name && !strcmp(wordbeg, it->xdg_output_name)) {
				bar = it;
				break;
			}
		}
		if (!bar)
			continue;
		
		ADVANCE_IF_LAST_CONT();

		uint32_t val;
		if (!strcmp(wordbeg, "tags")) {
			ADVANCE_IF_LAST_CONT();
			if ((val = atoi(wordbeg)) != bar->ctags) {
				bar->ctags = val;
				bar->redraw = true;
			}
			ADVANCE_IF_LAST_CONT();
			if ((val = atoi(wordbeg)) != bar->mtags) {
				bar->mtags = val;
				bar->redraw = true;
			}
			ADVANCE_IF_LAST_CONT();
			/* skip sel */
			ADVANCE();
			if ((val = atoi(wordbeg)) != bar->urg) {
				bar->urg = val;
				bar->redraw = true;
			}
		} else if (!strcmp(wordbeg, "layout")) {
			if (bar->layout)
				free(bar->layout);
			if (!(bar->layout = strdup(wordend)))
				EDIE("strdup");
			bar->redraw = true;
		} else if (!strcmp(wordbeg, "title")) {
			if (custom_title)
				continue;
			if (bar->window_title)
				free(bar->window_title);
			if (!(bar->window_title = strdup(wordend)))
				EDIE("strdup");
			bar->redraw = true;
		} else if (!strcmp(wordbeg, "appid")) {
			if (app_title && !custom_title)
				set_appid(bar, wordend);
		} else if (!strcmp(wordbeg, "selmon")) {
			ADVANCE();
			if ((val = atoi(wordbeg)) != bar->sel) {
				bar->sel = val;
				bar->redraw = true;
				/* Vanta: monitor enfocado, para las teclas de brillo (vanta-bright) */
				const char *rt = getenv("XDG_RUNTIME_DIR");
				if (val && rt && bar->xdg_output_name) {
					char path[512];
					snprintf(path, sizeof path, "%s/vanta-selmon", rt);
					FILE *sf = fopen(path, "w");
					if (sf) { fprintf(sf, "%s\n", bar->xdg_output_name); fclose(sf); }
				}
			}
		}
	}

	len = stdinbuf + len - linebeg;
	memmove(stdinbuf, linebeg, len);
}

static void
set_position(Bar *bar, enum position pos)
{
	if (bar->pos == pos)
		return;
	bool turns = is_vertical(bar);
	bar->pos = pos;
	if (bar->hidden)
		return;
	/* another size: nothing to draw until the compositor answers with it */
	if (turns != is_vertical(bar))
		bar->configured = false;
	place_bar(bar);
	wl_surface_commit(bar->wl_surface);
	bar->redraw = true;
}

/* top, bottom, left, right; -1 = none of them */
static int
parse_position(const char *s)
{
	for (size_t i = 0; i < LENGTH(position_names); i++)
		if (!strcmp(s, position_names[i])) return (int)i;
	return -1;
}

/* Color parsing logic adapted from [sway] */
static int
parse_color(const char *str, pixman_color_t *clr)
{
	if (*str == '#')
		str++;
	int len = strlen(str);

	// Disallows "0x" prefix that strtoul would ignore
	if ((len != 6 && len != 8) || !isxdigit(str[0]) || !isxdigit(str[1]))
		return -1;

	char *ptr;
	uint32_t parsed = strtoul(str, &ptr, 16);
	if (*ptr)
		return -1;

	if (len == 8) {
		clr->alpha = (parsed & 0xff) * 0x101;
		parsed >>= 8;
	} else {
		clr->alpha = 0xffff;
	}
	clr->red =   ((parsed >> 16) & 0xff) * 0x101;
	clr->green = ((parsed >>  8) & 0xff) * 0x101;
	clr->blue =  ((parsed >>  0) & 0xff) * 0x101;
	return 0;
}

/* Horizontal extent of each clickable region, with the current font */
static void
measure_buttons(CustomText *ct)
{
	uint32_t codepoint, state = UTF8_ACCEPT, last_cp = 0, x = 0;

	if (!ct->buttons_l)
		return;
	for (uint32_t pos = 0;; pos++) {
		for (uint32_t i = 0; i < ct->buttons_l; i++) {
			if (ct->buttons[i].p1 == pos)
				ct->buttons[i].x1 = x;
			if (ct->buttons[i].p2 == pos)
				ct->buttons[i].x2 = x;
		}
		char c = ct->text[pos];
		if (!c)
			break;
		if (c == '\n') {
			x = last_cp = 0;
			state = UTF8_ACCEPT;	/* a vertical bar draws each line on its own */
			continue;
		}

		bool again;
		if (utf8step(&state, &codepoint, c, &again))
			continue;
		if (again)
			pos--;

		const struct fcft_glyph *glyph = fcft_rasterize_char_utf32(font, codepoint, FCFT_SUBPIXEL_NONE);
		if (!glyph)
			continue;

		long kern = 0;
		if (last_cp)
			fcft_kerning(font, last_cp, codepoint, &kern, NULL);
		last_cp = codepoint;

		x += kern + glyph->advance.x;
	}
}

static void
parse_into_customtext(CustomText *ct, char *text)
{
	ct->colors_l = ct->buttons_l = 0;

	if (!status_commands) {
		snprintf(ct->text, sizeof ct->text, "%s", text);
		return;
	}

	uint32_t line = 0;
	size_t str_pos = 0;
	/* open regions: index into ct->buttons, -1 = none (the array may move) */
	static const struct { const char *name; uint32_t btn; } kinds[] = {
		{ "lm", BTN_LEFT }, { "mm", BTN_MIDDLE }, { "rm", BTN_RIGHT }, { "us", WheelUp }, { "ds", WheelDown },
	};
	int open[LENGTH(kinds)];
	for (size_t i = 0; i < LENGTH(kinds); i++) open[i] = -1;

	for (char *p = text; *p && str_pos < sizeof(ct->text) - 1; p++) {
		/* '^' is never part of a longer character, not even of a broken one */
		if (*p == '^') {
			p++;
			if (!*p)
				break;
			if (*p != '^') {
				char *arg, *end;
				if (!(arg = strchr(p, '(')) || !(end = strchr(arg + 1, ')')))
					continue;
				*arg++ = '\0';
				*end = '\0';

				bool bg = !strcmp(p, "bg");
				if (bg || !strcmp(p, "fg")) {
					Color *color;
					ARRAY_APPEND(ct->colors, ct->colors_l, ct->colors_c, color);
					color->color = bg ? inactive_bg_color : inactive_fg_color;
					if (*arg)
						parse_color(arg, &color->color);
					color->bg = bg;
					color->start = ct->text + str_pos;
				}
				for (size_t i = 0; i < LENGTH(kinds); i++) {
					if (strcmp(p, kinds[i].name))
						continue;
					if (open[i] >= 0) {
						ct->buttons[open[i]].p2 = str_pos;
						ct->buttons[open[i]].l2 = line;
						open[i] = -1;
					} else if (*arg) {
						Button *b;
						ARRAY_APPEND(ct->buttons, ct->buttons_l, ct->buttons_c, b);
						*b = (Button){ .btn = kinds[i].btn, .p1 = str_pos, .l1 = line };
						snprintf(b->command, sizeof b->command, "%s", arg);
						open[i] = ct->buttons_l - 1;
					}
				}

				*--arg = '(';
				*end = ')';

				p = end;
				continue;
			}
		}

		ct->text[str_pos++] = *p;
		if (*p == '\n')
			line++;
	}

	for (size_t i = 0; i < LENGTH(kinds); i++)
		if (open[i] >= 0) {
			ct->buttons[open[i]].p2 = str_pos;
			ct->buttons[open[i]].l2 = line;
		}
	ct->text[str_pos] = '\0';
	measure_buttons(ct);
}

static void
copy_customtext(CustomText *from, CustomText *to)
{
	snprintf(to->text, sizeof to->text, "%s", from->text);
	to->colors_l = to->buttons_l = 0;
	for (uint32_t i = 0; i < from->colors_l; i++) {
		Color *color;
		ARRAY_APPEND(to->colors, to->colors_l, to->colors_c, color);
		color->color = from->colors[i].color;
		color->bg = from->colors[i].bg;
		color->start = from->colors[i].start - (char *)&from->text + (char *)&to->text;
	}
	for (uint32_t i = 0; i < from->buttons_l; i++) {
		Button *button;
		ARRAY_APPEND(to->buttons, to->buttons_l, to->buttons_c, button);
		*button = from->buttons[i];
	}
}

static void
read_socket(void)
{
	int cli_fd;
	/* a client that fails or says nothing is dropped, the bar goes on */
	if ((cli_fd = accept(sock_fd, NULL, 0)) == -1)
		return;
	setsockopt(cli_fd, SOL_SOCKET, SO_RCVTIMEO, &(struct timeval){ .tv_usec = 200000 }, sizeof(struct timeval));
	ssize_t len = recv(cli_fd, sockbuf, sizeof sockbuf - 1, 0);
	close(cli_fd);
	if (len <= 0)
		return;
	sockbuf[len] = '\0';

	char *wordbeg, *wordend;
	wordend = (char *)&sockbuf;

	ADVANCE_IF_LAST_RET();
		
	Bar *bar = NULL, *it;
	bool all = false;
		
	if (!strcmp(wordbeg, "all")) {
		all = true;
	} else if (!strcmp(wordbeg, "selected")) {
		wl_list_for_each(it, &bar_list, link) {
			if (it->sel) {
				bar = it;
				break;
			}
		}
	} else {
		wl_list_for_each(it, &bar_list, link) {
			if (it->xdg_output_name && !strcmp(wordbeg, it->xdg_output_name)) {
				bar = it;
				break;
			}
		}
	}
		
	if (!all && !bar)
		return;
	
	ADVANCE();

	if (!strcmp(wordbeg, "status")) {
		if (!*wordend)
			return;
		if (all) {
			Bar *first = NULL;
			wl_list_for_each(bar, &bar_list, link) {
				if (first) {
					copy_customtext(&first->status, &bar->status);
				} else {
					parse_into_customtext(&bar->status, wordend);
					first = bar;
				}
				bar->redraw = true;
			}
		} else {
			parse_into_customtext(&bar->status, wordend);
			bar->redraw = true;
		}
	} else if (!strcmp(wordbeg, "title")) {
		if (!custom_title || !*wordend)
			return;
		if (all) {
			Bar *first = NULL;
			wl_list_for_each(bar, &bar_list, link) {
				if (first) {
					copy_customtext(&first->title, &bar->title);
				} else {
					parse_into_customtext(&bar->title, wordend);
					first = bar;
				}
				bar->redraw = true;
			}
		} else {
			parse_into_customtext(&bar->title, wordend);
			bar->redraw = true;
		}
	} else if (!strcmp(wordbeg, "center")) {
		if (all) {
			Bar *first = NULL;
			wl_list_for_each(bar, &bar_list, link) {
				if (first) {
					copy_customtext(&first->center, &bar->center);
				} else {
					parse_into_customtext(&bar->center, wordend);
					first = bar;
				}
				bar->redraw = true;
			}
		} else {
			parse_into_customtext(&bar->center, wordend);
			bar->redraw = true;
		}
	} else if (!strcmp(wordbeg, "color")) {
		/* Vanta themes: change colors without restarting the bar */
		char *name = wordend, *val;
		while (*name == ' ') name++;
		if (!(val = strchr(name, ' ')))
			return;
		*val++ = '\0';
		while (*val == ' ') val++;
		val[strcspn(val, " \n")] = '\0';
		static const struct { const char *n; pixman_color_t *c; } map[] = {
			{ "bar-bg", &bar_bg_color }, { "fg", &title_fg_color }, { "status-fg", &status_fg_color },
			{ "center-fg", &center_fg_color }, { "occupied-fg", &occupied_fg_color },
			{ "inactive-fg", &inactive_fg_color }, { "line", &line_color },
			{ "active-bg", &active_bg_color }, { "active-fg", &active_fg_color },
			{ "urgent-bg", &urgent_bg_color }, { "urgent-fg", &urgent_fg_color },
		};
		for (size_t i = 0; i < LENGTH(map); i++)
			if (!strcmp(name, map[i].n) && parse_color(val, map[i].c) == 0)
				wl_list_for_each(bar, &bar_list, link)
					bar->redraw = true;
	} else if (!strcmp(wordbeg, "lights")) {
		bool on = !strncmp(wordend, "on", 2);
		if (on != lights) {
			lights = on;
			lights_at = lights_bat_at = 0;
			lights_still = false;
			wl_list_for_each(bar, &bar_list, link) {
				lights_drop(bar);
				bar->redraw = true;
			}
		}
	} else if (!strcmp(wordbeg, "show")) {
		if (all) {
			wl_list_for_each(bar, &bar_list, link)
				if (bar->hidden)
					show_bar(bar);
		} else {
			if (bar->hidden)
				show_bar(bar);
		}
	} else if (!strcmp(wordbeg, "hide")) {
		if (all) {
			wl_list_for_each(bar, &bar_list, link)
				if (!bar->hidden)
					hide_bar(bar);
		} else {
			if (!bar->hidden)
				hide_bar(bar);
		}
	} else if (!strcmp(wordbeg, "toggle-visibility")) {
		if (all) {
			wl_list_for_each(bar, &bar_list, link)
				if (bar->hidden)
					show_bar(bar);
				else
					hide_bar(bar);
		} else {
			if (bar->hidden)
				show_bar(bar);
			else
				hide_bar(bar);
		}
	} else if (!strcmp(wordbeg, "set-pos") || !strcmp(wordbeg, "set-top") || !strcmp(wordbeg, "set-bottom")
		   || !strcmp(wordbeg, "toggle-location")) {
		int pos = parse_position(!strcmp(wordbeg, "set-pos") ? wordend : wordbeg + 4);
		bool toggle = *wordbeg == 't';
		if (pos < 0 && !toggle)
			return;
		wl_list_for_each(it, &bar_list, link)
			if (all || it == bar)
				set_position(it, !toggle ? (enum position)pos : it->pos == PosBottom ? PosTop : PosBottom);
	}
}

static void apply_scale(void);

static void
redraw_bars(void)
{
	Bar *bar;
	wl_list_for_each(bar, &bar_list, link) {
		if (bar->redraw) {
			if (!bar->hidden && bar->configured)
				draw_frame(bar);
			bar->redraw = false;
		}
	}
}

static void
event_loop(void)
{
	int wl_fd = wl_display_get_fd(display);

	while (run_display) {
		fd_set rfds;
		FD_ZERO(&rfds);
		FD_SET(wl_fd, &rfds);
		FD_SET(sock_fd, &rfds);
		if (!ipc)
			FD_SET(STDIN_FILENO, &rfds);

		apply_scale();
		struct timeval tv, *wait = lights_tick(&tv);
		redraw_bars();
		wl_display_flush(display);

		if (select(MAX(sock_fd, wl_fd) + 1, &rfds, NULL, NULL, wait) == -1) {
			if (errno == EINTR)
				continue;
			else
				EDIE("select");
		}
		
		if (FD_ISSET(wl_fd, &rfds))
			if (wl_display_dispatch(display) == -1)
				break;
		if (FD_ISSET(sock_fd, &rfds))
			read_socket();
		if (!ipc && FD_ISSET(STDIN_FILENO, &rfds))
			read_stdin();
	}
}

static void
client_send_command(struct sockaddr_un *sock_address, const char *output,
		    const char *cmd, const char *data, const char *target_socket)
{
	DIR *dir;
	if (!(dir = opendir(socketdir)))
		EDIE("Could not open directory '%s'", socketdir);

	if (data)
		snprintf(sockbuf, sizeof sockbuf, "%s %s %s", output, cmd, data);
	else
		snprintf(sockbuf, sizeof sockbuf, "%s %s", output, cmd);
	
	size_t len = strlen(sockbuf);
			
	struct dirent *de;
	bool newfd = true;

	/* Send data to all dwlb instances */
	while ((de = readdir(dir))) {
		if (!strncmp(de->d_name, "dwlb-", 5)) {
			if (!target_socket || !strncmp(de -> d_name, target_socket, 6)){
				if (newfd && (sock_fd = socket(AF_UNIX, SOCK_STREAM, 1)) == -1)
					EDIE("socket");
				snprintf(sock_address->sun_path, sizeof sock_address->sun_path, "%s/%s", socketdir, de->d_name);
				if (connect(sock_fd, (struct sockaddr *) sock_address, sizeof(*sock_address)) == -1) {
					newfd = false;
					continue;
				}
				if (send(sock_fd, sockbuf, len, 0) == -1)
					fprintf(stderr, "Could not send status data to '%s'\n", sock_address->sun_path);
				close(sock_fd);
				newfd = true;
			}
		}
	}

	closedir(dir);
}

/* "Main:size=11,Fallback:size=11" -> primary font plus fallbacks */
static struct fcft_font *
load_font(const char *spec, const char *attrs)
{
	char *copy = strdup(spec), *save = NULL;
	const char *names[8];
	size_t n = 0;
	if (!copy)
		EDIE("strdup");
	for (char *tok = strtok_r(copy, ",", &save); tok && n < LENGTH(names); tok = strtok_r(NULL, ",", &save)) {
		while (*tok == ' ')
			tok++;
		if (*tok)
			names[n++] = tok;
	}
	struct fcft_font *f = n ? fcft_from_name(n, names, attrs) : NULL;
	free(copy);
	return f;
}

/* The same fonts at 70 % of their size */
static struct fcft_font *
load_small(const char *spec, const char *attrs)
{
	char out[1024];
	size_t o = 0;
	for (const char *p = spec; *p && o + 24 < sizeof out;) {
		if (!strncmp(p, "size=", 5)) {
			char *end;
			double v = strtod(p + 5, &end);
			/* no decimal comma from the locale: fontconfig wants a point */
			o += snprintf(out + o, sizeof out - o, "size=%d.%d", (int)(v * 0.7), (int)(v * 7) % 10);
			p = end;
		} else out[o++] = *p++;
	}
	out[o] = '\0';
	return load_font(out, attrs);
}

/* (Re)load every font for a scale and derive the sizes that depend on them.
 * On failure the current fonts and scale stay. */
static bool
load_fonts(uint32_t scale)
{
	char attrs[16];
	snprintf(attrs, sizeof attrs, "dpi=%u", 96 * scale);
	struct fcft_font *f = load_font(fontstr, attrs), *cf = NULL;
	if (!f)
		return false;
	if (center_fontstr && *center_fontstr
	    && !(cf = load_font(center_fontstr, attrs)))
		fprintf(stderr, "Could not load center font, center text disabled\n");
	fcft_destroy(font);
	fcft_destroy(cfont);
	fcft_destroy(sfont);
	font = f;
	cfont = cf;
	sfont = load_small(fontstr, attrs);
	buffer_scale = scale;
	textpadding = font->height / 2;
	height = MAX(font->height, cfont ? cfont->height : 0) / buffer_scale + vertical_padding * 2;
	return true;
}

static uint32_t
max_scale(void)
{
	uint32_t s = 1;
	Bar *bar;
	wl_list_for_each(bar, &bar_list, link)
		s = MAX(s, bar->scale);
	return s;
}

/* An output appeared, left or changed: move every bar to the new biggest scale */
static void
apply_scale(void)
{
	if (!scale_dirty)
		return;
	scale_dirty = false;

	const uint32_t old = buffer_scale, s = max_scale();
	if (scale_fixed || s == old || !load_fonts(s))
		return;
	drop_cursor();
	reload_apps();

	Bar *bar;
	wl_list_for_each(bar, &bar_list, link) {
		bar->textpadding = textpadding;
		measure_buttons(&bar->status);
		measure_buttons(&bar->title);
		measure_buttons(&bar->center);
		if (bar->configured) {
			/* same logical size until the compositor says otherwise */
			bar->width = bar->width / old * s;
			bar->height = bar->height / old * s;
			bar->stride = bar->width * 4;
			bar->bufsize = bar->stride * bar->height;
		}
		if (bar->hidden)
			continue;
		/* the thickness may differ by a pixel or so */
		place_bar(bar);
		if (!bar->configured || draw_frame(bar) == -1)
			wl_surface_commit(bar->wl_surface);
		bar->redraw = false;
	}
}

void
sig_handler(int sig)
{
	if (sig == SIGINT || sig == SIGHUP || sig == SIGTERM)
		run_display = false;
}

int
main(int argc, char **argv)
{
	char *xdgruntimedir;
	struct sockaddr_un sock_address;
	Bar *bar, *bar2;
	Seat *seat, *seat2;

	/* Establish socket directory */
	if (!(xdgruntimedir = getenv("XDG_RUNTIME_DIR")))
		DIE("Could not retrieve XDG_RUNTIME_DIR");
	snprintf(socketdir, sizeof socketdir, "%s/dwlb", xdgruntimedir);
	if (mkdir(socketdir, S_IRWXU) == -1)
		if (errno != EEXIST)
			EDIE("Could not create directory '%s'", socketdir);
	sock_address.sun_family = AF_UNIX;

	/* Parse options */
	char *target_socket = NULL;
	int i = 1;
	if (argc > 1 && !strcmp(argv[1], "-target-socket")) {
		if (2 >= argc) {
			DIE("Option -socket requires an argument");
		}
		target_socket = argv[2];
		i += 2;
	}
	for (; i < argc; i++) {
		if (!strcmp(argv[i], "-status")) {
			if (++i + 1 >= argc)
				DIE("Option -status requires two arguments");
			client_send_command(&sock_address, argv[i], "status", argv[i + 1], target_socket);
			return 0;
		} else if (!strcmp(argv[i], "-status-stdin")) {
			if (++i >= argc)
				DIE("Option -status-stdin requires an argument");
			char *status = malloc(TEXT_MAX * sizeof(char));
			while (fgets(status, TEXT_MAX-1, stdin)) {
				status[strcspn(status, "\n")] = '\0';
				client_send_command(&sock_address, argv[i], "status", status, target_socket);
			}
			free(status);
			return 0;
		} else if (!strcmp(argv[i], "-title")) {
			if (++i + 1 >= argc)
				DIE("Option -title requires two arguments");
			client_send_command(&sock_address, argv[i], "title", argv[i + 1], target_socket);
			return 0;
		} else if (!strcmp(argv[i], "-color")) {
			if (i + 3 >= argc)
				DIE("Option -color requires three arguments (output name hexcolor)");
			char data[128];
			snprintf(data, sizeof data, "%s %s", argv[i + 2], argv[i + 3]);
			client_send_command(&sock_address, argv[i + 1], "color", data, target_socket);
			return 0;
		} else if (!strcmp(argv[i], "-lights")) {
			if (i + 2 >= argc)
				DIE("Option -lights requires an output and on or off");
			client_send_command(&sock_address, argv[i + 1], "lights", argv[i + 2], target_socket);
			return 0;
		} else if (!strcmp(argv[i], "-xmas-lights")) {
			lights = true;
		} else if (!strcmp(argv[i], "-center")) {
			if (++i + 1 >= argc)
				DIE("Option -center requires two arguments");
			client_send_command(&sock_address, argv[i], "center", argv[i + 1], target_socket);
			return 0;
		} else if (!strcmp(argv[i], "-show")) {
			if (++i >= argc)
				DIE("Option -show requires an argument");
			client_send_command(&sock_address, argv[i], "show", NULL, target_socket);
			return 0;
		} else if (!strcmp(argv[i], "-hide")) {
			if (++i >= argc)
				DIE("Option -hide requires an argument");
			client_send_command(&sock_address, argv[i], "hide", NULL, target_socket);
			return 0;
		} else if (!strcmp(argv[i], "-toggle-visibility")) {
			if (++i >= argc)
				DIE("Option -toggle requires an argument");
			client_send_command(&sock_address, argv[i], "toggle-visibility", NULL, target_socket);
			return 0;
		} else if (!strcmp(argv[i], "-set-pos")) {
			if (++i + 1 >= argc || parse_position(argv[i + 1]) < 0)
				DIE("Option -set-pos requires an output and one of top, bottom, left, right");
			client_send_command(&sock_address, argv[i], "set-pos", argv[i + 1], target_socket);
			return 0;
		} else if (!strcmp(argv[i], "-set-top")) {
			if (++i >= argc)
				DIE("Option -set-top requires an argument");
			client_send_command(&sock_address, argv[i], "set-top", NULL, target_socket);
			return 0;
		} else if (!strcmp(argv[i], "-set-bottom")) {
			if (++i >= argc)
				DIE("Option -set-bottom requires an argument");
			client_send_command(&sock_address, argv[i], "set-bottom", NULL, target_socket);
			return 0;
		} else if (!strcmp(argv[i], "-toggle-location")) {
			if (++i >= argc)
				DIE("Option -toggle-location requires an argument");
			client_send_command(&sock_address, argv[i], "toggle-location", NULL, target_socket);
			return 0;
		} else if (!strcmp(argv[i], "-ipc")) {
			ipc = true;
		} else if (!strcmp(argv[i], "-no-ipc")) {
			ipc = false;
		} else if (!strcmp(argv[i], "-app-title")) {
			app_title = true;
		} else if (!strcmp(argv[i], "-no-app-title")) {
			app_title = false;
		} else if (!strcmp(argv[i], "-icon-theme")) {
			if (++i >= argc)
				DIE("Option -icon-theme requires an argument");
			icon_theme = argv[i];
		} else if (!strcmp(argv[i], "-hide-vacant-tags")) {
			hide_vacant = true;
		} else if (!strcmp(argv[i], "-no-hide-vacant-tags")) {
			hide_vacant = false;
		} else if (!strcmp(argv[i], "-bottom")) {
			position = PosBottom;
		} else if (!strcmp(argv[i], "-no-bottom")) {
			position = PosTop;
		} else if (!strcmp(argv[i], "-position")) {
			if (++i >= argc || parse_position(argv[i]) < 0)
				DIE("Option -position requires one of top, bottom, left, right");
			position = parse_position(argv[i]);
		} else if (!strcmp(argv[i], "-hidden")) {
			hidden = true;
		} else if (!strcmp(argv[i], "-no-hidden")) {
			hidden = false;
		} else if (!strcmp(argv[i], "-status-commands")) {
			status_commands = true;
		} else if (!strcmp(argv[i], "-no-status-commands")) {
			status_commands = false;
		} else if (!strcmp(argv[i], "-center-title")) {
			center_title = true;
		} else if (!strcmp(argv[i], "-no-center-title")) {
			center_title = false;
		} else if (!strcmp(argv[i], "-custom-title")) {
			custom_title = true;
		} else if (!strcmp(argv[i], "-no-custom-title")) {
			custom_title = false;
		} else if (!strcmp(argv[i], "-active-color-title")) {
			active_color_title = true;
		} else if (!strcmp(argv[i], "-no-active-color-title")) {
			active_color_title = false; 
		} else if (!strcmp(argv[i], "-font")) {
			if (++i >= argc)
				DIE("Option -font requires an argument");
			fontstr = argv[i];
		} else if (!strcmp(argv[i], "-vertical-padding")) {
			if (++i >= argc)
				DIE("Option -vertical-padding requires an argument");
			vertical_padding = MAX(MIN(atoi(argv[i]), 100), 0);
		} else if (!strcmp(argv[i], "-active-fg-color")) {
			if (++i >= argc)
				DIE("Option -active-fg-color requires an argument");
			if (parse_color(argv[i], &active_fg_color) == -1)
				DIE("malformed color string");
		} else if (!strcmp(argv[i], "-active-bg-color")) {
			if (++i >= argc)
				DIE("Option -active-bg-color requires an argument");
			if (parse_color(argv[i], &active_bg_color) == -1)
				DIE("malformed color string");
		} else if (!strcmp(argv[i], "-occupied-fg-color")) {
			if (++i >= argc)
				DIE("Option -occupied-fg-color requires an argument");
			if (parse_color(argv[i], &occupied_fg_color) == -1)
				DIE("malformed color string");
		} else if (!strcmp(argv[i], "-occupied-bg-color")) {
			if (++i >= argc)
				DIE("Option -occupied-bg-color requires an argument");
			if (parse_color(argv[i], &occupied_bg_color) == -1)
				DIE("malformed color string");
		} else if (!strcmp(argv[i], "-inactive-fg-color")) {
			if (++i >= argc)
				DIE("Option -inactive-fg-color requires an argument");
			if (parse_color(argv[i], &inactive_fg_color) == -1)
				DIE("malformed color string");
		} else if (!strcmp(argv[i], "-inactive-bg-color")) {
			if (++i >= argc)
				DIE("Option -inactive-bg-color requires an argument");
			if (parse_color(argv[i], &inactive_bg_color) == -1)
				DIE("malformed color string");
		} else if (!strcmp(argv[i], "-urgent-fg-color")) {
			if (++i >= argc)
				DIE("Option -urgent-fg-color requires an argument");
			if (parse_color(argv[i], &urgent_fg_color) == -1)
				DIE("malformed color string");
		} else if (!strcmp(argv[i], "-urgent-bg-color")) {
			if (++i >= argc)
				DIE("Option -urgent-bg-color requires an argument");
			if (parse_color(argv[i], &urgent_bg_color) == -1)
				DIE("malformed color string");
		} else if (!strcmp(argv[i], "-middle-bg-color-selected")) {
			if (++i >= argc)
				DIE("Option -middle-bg-color-selected requires an argument");
			if (parse_color(argv[i], &middle_bg_color_selected) == -1)
				DIE("malformed color string");
		} else if (!strcmp(argv[i], "-middle-bg-color")) {
			if (++i >= argc)
				DIE("Option -middle-bg-color requires an argument");
			if (parse_color(argv[i], &middle_bg_color) == -1)
				DIE("malformed color string");
		} else if (!strcmp(argv[i], "-bar-bg-color")) {
			if (++i >= argc)
				DIE("Option -bar-bg-color requires an argument");
			if (parse_color(argv[i], &bar_bg_color) == -1)
				DIE("malformed color string");
		} else if (!strcmp(argv[i], "-title-fg-color")) {
			if (++i >= argc)
				DIE("Option -title-fg-color requires an argument");
			if (parse_color(argv[i], &title_fg_color) == -1)
				DIE("malformed color string");
		} else if (!strcmp(argv[i], "-status-fg-color")) {
			if (++i >= argc)
				DIE("Option -status-fg-color requires an argument");
			if (parse_color(argv[i], &status_fg_color) == -1)
				DIE("malformed color string");
		} else if (!strcmp(argv[i], "-center-fg-color")) {
			if (++i >= argc)
				DIE("Option -center-fg-color requires an argument");
			if (parse_color(argv[i], &center_fg_color) == -1)
				DIE("malformed color string");
		} else if (!strcmp(argv[i], "-line-color")) {
			if (++i >= argc)
				DIE("Option -line-color requires an argument");
			if (parse_color(argv[i], &line_color) == -1)
				DIE("malformed color string");
		} else if (!strcmp(argv[i], "-center-font")) {
			if (++i >= argc)
				DIE("Option -center-font requires an argument");
			center_fontstr = argv[i];
		} else if (!strcmp(argv[i], "-margin")) {
			if (i + 2 >= argc)
				DIE("Option -margin requires two arguments (top side)");
			int mt = atoi(argv[++i]), ms = atoi(argv[++i]);
			margin_top = MAX(MIN(mt, 200), 0);
			margin_side = MAX(MIN(ms, 2000), 0);
		} else if (!strcmp(argv[i], "-radius")) {
			if (++i >= argc)
				DIE("Option -radius requires an argument");
			corner_radius = MAX(MIN(atoi(argv[i]), 200), 0);
		} else if (!strcmp(argv[i], "-pill-radius")) {
			if (++i >= argc)
				DIE("Option -pill-radius requires an argument");
			pill_radius = MAX(MIN(atoi(argv[i]), 200), 0);
		} else if (!strcmp(argv[i], "-side-padding")) {
			if (++i >= argc)
				DIE("Option -side-padding requires an argument");
			side_padding = MAX(MIN(atoi(argv[i]), 500), 0);
		} else if (!strcmp(argv[i], "-center-lines")) {
			if (++i >= argc)
				DIE("Option -center-lines requires an argument");
			center_lines = MAX(MIN(atoi(argv[i]), 2000), 0);
		} else if (!strcmp(argv[i], "-tag-cmd")) {
			if (++i >= argc)
				DIE("Option -tag-cmd requires an argument");
			tag_cmd = argv[i];
		} else if (!strcmp(argv[i], "-no-layout")) {
			show_layout = false;
		} else if (!strcmp(argv[i], "-layout")) {
			show_layout = true;
		} else if (!strcmp(argv[i], "-no-separator")) {
			draw_separator = false;
		} else if (!strcmp(argv[i], "-tags")) {
			if (++i >= argc)
				DIE("Option -tags requires at least one argument");
			int v;
			if ((v = atoi(argv[i])) < 0 || i + v >= argc)
				DIE("-tags: invalid arguments");
			if (tags) {
				for (uint32_t j = 0; j < tags_l; j++)
					free(tags[j]);
				free(tags);
			}
			if (!(tags = malloc(v * sizeof(char *))))
				EDIE("malloc");
			for (int j = 0; j < v; j++)
				if (!(tags[j] = strdup(argv[i + 1 + j])))
					EDIE("strdup");
			tags_l = tags_c = v;
			i += v;
		} else if (!strcmp(argv[i], "-scale")) {
			if (++i >= argc)
				DIE("Option -scale requires an argument");
			buffer_scale = MIN(strtoul(argv[i], NULL, 10), 8);
		} else if (!strcmp(argv[i], "-v")) {
			fprintf(stderr, PROGRAM " " VERSION "\n");
			return 0;
		} else if (!strcmp(argv[i], "-h")) {
			fprintf(stderr, USAGE);
			return 0;
		} else {
			DIE("Option '%s' not recognized\n" USAGE, argv[i]);
		}
	}

	/* Set up display and protocols */
	display = wl_display_connect(NULL);
	if (!display)
		DIE("Failed to create display");

	wl_list_init(&bar_list);
	wl_list_init(&seat_list);
	
	struct wl_registry *registry = wl_display_get_registry(display);
	wl_registry_add_listener(registry, &registry_listener, NULL);
	wl_display_roundtrip(display);
	if (!compositor || !shm || !layer_shell || !output_manager || (ipc && !dwl_wm))
		DIE("Compositor does not support all needed protocols");

	/* the outputs tell their scale only after being bound */
	scale_fixed = buffer_scale > 0;
	if (!scale_fixed) {
		wl_display_roundtrip(display);
		scale_dirty = false;
	}

	/* Load selected font */
	fcft_init(FCFT_LOG_COLORIZE_AUTO, 0, FCFT_LOG_CLASS_ERROR);
	fcft_set_scaling_filter(FCFT_SCALING_FILTER_LANCZOS3);

	if (!load_fonts(scale_fixed ? buffer_scale : max_scale()))
		DIE("Could not load font");

	/* Configure tag names */
	if (!ipc && !tags) {
		if (!(tags = malloc(LENGTH(tags_names) * sizeof(char *))))
			EDIE("malloc");
		tags_l = tags_c = LENGTH(tags_names);
		for (uint32_t i = 0; i < tags_l; i++)
			if (!(tags[i] = strdup(tags_names[i])))
				EDIE("strdup");
	}
	
	/* Setup bars */
	wl_list_for_each(bar, &bar_list, link)
		setup_bar(bar);
	wl_display_roundtrip(display);

	if (!ipc) {
		/* Configure stdin */
		if (fcntl(STDIN_FILENO, F_SETFL, O_NONBLOCK) == -1)
			EDIE("fcntl");
	
		/* Allocate stdin buffer */
		if (!(stdinbuf = malloc(1024)))
			EDIE("malloc");
		stdinbuf_cap = 1024;
	}

	/* Set up socket */
	bool found = false;
	for (uint32_t i = 0; i < 50; i++) {
		if ((sock_fd = socket(AF_UNIX, SOCK_STREAM, 1)) == -1)
			DIE("socket");
		snprintf(sock_address.sun_path, sizeof sock_address.sun_path, "%s/dwlb-%i", socketdir, i);
		if (connect(sock_fd, (struct sockaddr *)&sock_address, sizeof sock_address) == -1) {
			found = true;
			break;
		}
		close(sock_fd);
	}
	if (!found)
		DIE("Could not secure a socket path");

	socketpath = (char *)&sock_address.sun_path;
	unlink(socketpath);
	if (bind(sock_fd, (struct sockaddr *)&sock_address, sizeof sock_address) == -1)
		EDIE("bind");
	if (listen(sock_fd, SOMAXCONN) == -1)
		EDIE("listen");
	fcntl(sock_fd, F_SETFD, FD_CLOEXEC | fcntl(sock_fd, F_GETFD));

	/* Set up signals */
	signal(SIGINT, sig_handler);
	signal(SIGHUP, sig_handler);
	signal(SIGTERM, sig_handler);
	signal(SIGCHLD, SIG_IGN);
	
	/* Run */
	run_display = true;
	event_loop();

	/* Clean everything up */
	close(sock_fd);
	unlink(socketpath);
	
	if (!ipc)
		free(stdinbuf);

	if (tags) {
		for (uint32_t i = 0; i < tags_l; i++)
			free(tags[i]);
		free(tags);
	}
	if (layouts) {
		for (uint32_t i = 0; i < layouts_l; i++)
			free(layouts[i]);
		free(layouts);
	}

	wl_list_for_each_safe(bar, bar2, &bar_list, link)
		teardown_bar(bar);
	wl_list_for_each_safe(seat, seat2, &seat_list, link)
		teardown_seat(seat);
	
	drop_cursor();
	if (cursor_surface)
		wl_surface_destroy(cursor_surface);
	zwlr_layer_shell_v1_destroy(layer_shell);
	zxdg_output_manager_v1_destroy(output_manager);
	if (ipc)
		zdwl_ipc_manager_v2_destroy(dwl_wm);
	
	fcft_destroy(font);
	if (cfont)
		fcft_destroy(cfont);
	if (sfont)
		fcft_destroy(sfont);
	fcft_fini();
	
	wl_shm_destroy(shm);
	wl_compositor_destroy(compositor);
	wl_registry_destroy(registry);
	wl_display_disconnect(display);

	return 0;
}
