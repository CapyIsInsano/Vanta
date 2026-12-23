/* vanta-ui: see ui.h */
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
#include <wayland-client.h>
#include <wayland-cursor.h>
#include <xkbcommon/xkbcommon.h>
#include <xkbcommon/xkbcommon-compose.h>

#include "ui.h"
#include "wlr-layer-shell-unstable-v1-protocol.h"
#include "viewporter-protocol.h"
#include "xdg-output-unstable-v1-protocol.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO_LOCALE
#include "stb_image.h"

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

/* ------------------------------------------------------------------ */
/* drawing                                                             */

/* Everything outside this file is measured in window pixels. On a HiDPI output each
 * of them is S x S pixels of the buffer: the drawing calls multiply here, and text
 * is drawn with the same font loaded S times bigger. */
static int S = 1;

int ui_px(int v) { return v * S; }

static Rect scaled(Rect r) { return R(r.x * S, r.y * S, r.w * S, r.h * S); }

/* what was asked for in ui_load_font, to load it again at 2x, 3x, 4x */
typedef struct { struct fcft_font *f, *big[3]; char *spec; } FontRec;
static FontRec *recs;
static int nrecs, caprecs;

static struct fcft_font *
font_open(const char *spec, int k)
{
	char *copy = strdup(spec), *save = NULL, scaled_name[6][300], attr[16];
	const char *names[6];
	size_t n = 0;
	for (char *t = copy ? strtok_r(copy, ",", &save) : NULL; t && n < 6; t = strtok_r(NULL, ",", &save)) {
		while (*t == ' ') t++;
		if (!*t) continue;
		/* dpi scales "size", but not "pixelsize" */
		char *px = k > 1 ? strstr(t, ":pixelsize=") : NULL, *end;
		if (px) {
			double v = strtod(px + 11, &end);
			snprintf(scaled_name[n], sizeof scaled_name[n], "%.*s:pixelsize=%d%s", (int)(px - t), t, (int)(v * k + 0.5), end);
			names[n] = scaled_name[n];
		} else names[n] = t;
		n++;
	}
	snprintf(attr, sizeof attr, "dpi=%d", 96 * k);
	struct fcft_font *f = n ? fcft_from_name(n, names, attr) : NULL;
	free(copy);
	return f;
}

struct fcft_font *
ui_load_font(const char *spec)
{
	struct fcft_font *f = font_open(spec, 1);
	if (!f) return NULL;
	if (nrecs == caprecs) {
		FontRec *more = realloc(recs, (size_t)(caprecs + 32) * sizeof *recs);
		if (!more) return f;	/* only its HiDPI version is lost */
		recs = more;
		caprecs += 32;
	}
	recs[nrecs++] = (FontRec){ .f = f, .spec = strdup(spec) };
	return f;
}

void
ui_free_font(struct fcft_font *f)
{
	for (int i = 0; f && i < nrecs; i++) {
		if (recs[i].f != f) continue;
		for (int k = 0; k < 3; k++) if (recs[i].big[k]) fcft_destroy(recs[i].big[k]);
		free(recs[i].spec);
		recs[i] = recs[--nrecs];
		break;
	}
	if (f) fcft_destroy(f);
}

/* the one that is really drawn */
static struct fcft_font *
font_now(struct fcft_font *f)
{
	if (S == 1) return f;
	for (int i = 0; i < nrecs; i++) {
		if (recs[i].f != f) continue;
		struct fcft_font **b = &recs[i].big[S - 2];
		if (!*b && recs[i].spec) *b = font_open(recs[i].spec, S);
		return *b ? *b : f;
	}
	return f;
}

static inline float
rr_cov(float px, float py, float x, float y, float w, float h, float r)
{
	if (w <= 0 || h <= 0)
		return 0;
	if (r * 2 > w) r = w / 2;
	if (r * 2 > h) r = h / 2;
	float dx = 0, dy = 0;
	if (px < x + r) dx = x + r - px; else if (px > x + w - r) dx = px - (x + w - r);
	if (py < y + r) dy = y + r - py; else if (py > y + h - r) dy = py - (y + h - r);
	if (dx > 0 && dy > 0) {
		float c = r + 0.5f - sqrtf(dx * dx + dy * dy);
		return c < 0 ? 0 : c > 1 ? 1 : c;
	}
	/* straight edges: antialias half pixel */
	float c = MIN(MIN(px - x, x + w - px), MIN(py - y, y + h - py)) + 0.5f;
	return c < 0 ? 0 : c > 1 ? 1 : c;
}

static inline void
put(uint32_t *d, float cr, float cg, float cb, float ca, float cov)
{
	float inv = 1.0f - ca * cov;
	uint32_t oa = (uint32_t)(ca * cov * 255 + (*d >> 24) * inv + 0.5f);
	uint32_t orr = (uint32_t)(cr * cov + ((*d >> 16) & 0xff) * inv + 0.5f);
	uint32_t og = (uint32_t)(cg * cov + ((*d >> 8) & 0xff) * inv + 0.5f);
	uint32_t ob = (uint32_t)(cb * cov + (*d & 0xff) * inv + 0.5f);
	*d = MIN(oa, 255u) << 24 | MIN(orr, 255u) << 16 | MIN(og, 255u) << 8 | MIN(ob, 255u);
}

/* solid run of pixels: integers only, two channels at a time */
static inline void
span(uint32_t *row, int x0, int x1, uint32_t src)
{
	uint32_t inv = 255 - (src >> 24);
	if (!inv) {
		for (int x = x0; x < x1; x++) row[x] = src;
		return;
	}
	for (int x = x0; x < x1; x++) {
		uint32_t rb = (row[x] & 0xff00ff) * inv + 0x800080, ag = ((row[x] >> 8) & 0xff00ff) * inv + 0x800080;
		rb = ((rb + ((rb >> 8) & 0xff00ff)) >> 8) & 0xff00ff;
		ag = (ag + ((ag >> 8) & 0xff00ff)) & 0xff00ff00;
		row[x] = src + (rb | ag);
	}
}

/* visible part of a box, in buffer pixels: x0 y0 x1 y1 */
static void
visible(Ui *ui, int *x0, int *y0, int *x1, int *y1)
{
	struct UiPriv *p = ui->priv;
	*x0 = MAX(*x0, 0); *y0 = MAX(*y0, 0); *x1 = MIN(*x1, ui->w * S); *y1 = MIN(*y1, ui->h * S);
	if (p->has_clip) {
		*x0 = MAX(*x0, p->clip.x); *y0 = MAX(*y0, p->clip.y);
		*x1 = MIN(*x1, p->clip.x + p->clip.w); *y1 = MIN(*y1, p->clip.y + p->clip.h);
	}
}

/* rounded box in buffer pixels, or only its outline (thick > 0). Just the corners need the
 * antialiased math; everything else goes through span(). */
static void
blend(Ui *ui, Rect r, int radius, uint32_t rgba, int thick)
{
	struct UiPriv *p = ui->priv;
	uint32_t a = rgba & 0xff;
	if (!a || r.w <= 0 || r.h <= 0)
		return;
	float ca = a / 255.0f;
	float cr = ((rgba >> 24) & 0xff) * ca, cg = ((rgba >> 16) & 0xff) * ca, cb = ((rgba >> 8) & 0xff) * ca;
	uint32_t src = a << 24 | (uint32_t)(cr + 0.5f) << 16 | (uint32_t)(cg + 0.5f) << 8 | (uint32_t)(cb + 0.5f);
	int x0 = r.x, y0 = r.y, x1 = r.x + r.w, y1 = r.y + r.h;
	visible(ui, &x0, &y0, &x1, &y1);
	int c = MIN(MAX(radius, 0), (MIN(r.w, r.h) + 1) / 2);	/* side of the corner boxes */
	for (int py = y0; py < y1; py++) {
		uint32_t *row = p->data + (size_t)py * ui->w * S;
		int dy = MIN(py - r.y, r.y + r.h - 1 - py);
		int side = dy < c ? c : 0;
		if (side) {
			for (int px = x0; px < x1; px++) {
				if (px >= r.x + side && px < r.x + r.w - side) px = r.x + r.w - side;
				if (px >= x1) break;
				float fx = px + 0.5f, fy = py + 0.5f;
				float cov = rr_cov(fx, fy, r.x, r.y, r.w, r.h, radius);
				if (thick > 0 && cov > 0)
					cov -= rr_cov(fx, fy, r.x + thick, r.y + thick, r.w - 2 * thick, r.h - 2 * thick, MAX(radius - thick, 0));
				if (cov > 0) put(&row[px], cr, cg, cb, ca, cov);
			}
		}
		if (!thick || dy < thick)
			span(row, MAX(x0, r.x + side), MIN(x1, r.x + r.w - side), src);
		else if (!side) {
			int t = MIN(thick, r.w);
			span(row, MAX(x0, r.x), MIN(x1, r.x + t), src);
			span(row, MAX(MAX(x0, r.x + t), r.x + r.w - thick), x1, src);
		}
	}
}

/* line with round ends, antialiased. For diagonals; straight ones: ui_rect */
void
ui_line(Ui *ui, float ax, float ay, float bx, float by, float width, uint32_t rgba)
{
	ax *= S; ay *= S; bx *= S; by *= S; width *= S;
	float ca = (rgba & 0xff) / 255.0f, hw = width / 2, dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy;
	float cr = ((rgba >> 24) & 0xff) * ca, cg = ((rgba >> 16) & 0xff) * ca, cb = ((rgba >> 8) & 0xff) * ca;
	int x0 = (int)floorf(MIN(ax, bx) - hw - 1), x1 = (int)ceilf(MAX(ax, bx) + hw + 1);
	int y0 = (int)floorf(MIN(ay, by) - hw - 1), y1 = (int)ceilf(MAX(ay, by) + hw + 1);
	visible(ui, &x0, &y0, &x1, &y1);
	for (int py = y0; py < y1; py++) {
		uint32_t *row = ui->priv->data + (size_t)py * ui->w * S;
		for (int px = x0; px < x1; px++) {
			float vx = px + 0.5f - ax, vy = py + 0.5f - ay;
			float t = l2 > 0 ? (vx * dx + vy * dy) / l2 : 0;
			t = t < 0 ? 0 : t > 1 ? 1 : t;
			vx -= t * dx; vy -= t * dy;
			float cov = hw + 0.5f - sqrtf(vx * vx + vy * vy);
			if (cov > 0) put(&row[px], cr, cg, cb, ca, MIN(cov, 1));
		}
	}
}

void ui_rect(Ui *ui, Rect r, int radius, uint32_t rgba) { blend(ui, scaled(r), radius * S, rgba, 0); }
void ui_border(Ui *ui, Rect r, int radius, uint32_t rgba) { blend(ui, scaled(r), radius * S, rgba, S); }

void
ui_clip(Ui *ui, Rect *r)
{
	struct UiPriv *p = ui->priv;
	if (r) {
		Rect b = p->clip = scaled(*r);
		p->has_clip = true;
		pixman_region32_t reg;
		pixman_region32_init_rect(&reg, b.x, b.y, MAX(b.w, 0), MAX(b.h, 0));
		pixman_image_set_clip_region32(ui->img, &reg);
		pixman_region32_fini(&reg);
	} else {
		p->has_clip = false;
		pixman_image_set_clip_region32(ui->img, NULL);
	}
}

/* the same drawing calls, on an image of any size instead of the window */
bool
ui_draw_to(Ui *ui, pixman_image_t *img, UiFrameFn draw, void *data)
{
	struct UiPriv *p = ui->priv;
	Ui was = *ui;
	uint32_t *px = p->data;
	Rect clip = p->clip;
	bool has = p->has_clip;
	int w = pixman_image_get_width(img), scale = S;
	if (pixman_image_get_stride(img) != w * 4) return false;
	S = 1;
	ui->img = img;
	ui->w = w;
	ui->h = pixman_image_get_height(img);
	ui->mx = ui->my = -1;
	ui->clicked = ui->rclicked = ui->pressed = ui->mdown = false;
	p->data = pixman_image_get_data(img);
	p->has_clip = false;
	draw(ui, data);
	*ui = was;
	S = scale;
	p->data = px;
	p->clip = clip;
	p->has_clip = has;
	return true;
}

static uint32_t
utf8_next(const char **s)
{
	const unsigned char *p = (const unsigned char *)*s;
	uint32_t c = *p++;
	int n = 0;
	if (c >= 0xf0) { c &= 0x07; n = 3; }
	else if (c >= 0xe0) { c &= 0x0f; n = 2; }
	else if (c >= 0xc0) { c &= 0x1f; n = 1; }
	while (n-- > 0 && (*p & 0xc0) == 0x80)
		c = c << 6 | (*p++ & 0x3f);
	*s = (const char *)p;
	return c;
}

static pixman_color_t
pcolor(uint32_t rgba)
{
	pixman_color_t c = {
		.red = ((rgba >> 24) & 0xff) * 257, .green = ((rgba >> 16) & 0xff) * 257,
		.blue = ((rgba >> 8) & 0xff) * 257, .alpha = (rgba & 0xff) * 257,
	};
	/* pixman wants premultiplied */
	c.red = (uint32_t)c.red * c.alpha / 0xffff;
	c.green = (uint32_t)c.green * c.alpha / 0xffff;
	c.blue = (uint32_t)c.blue * c.alpha / 0xffff;
	return c;
}

/* convex polygon, antialiased: xy = x0 y0 x1 y1 … (up to 8 points) */
void
ui_poly(Ui *ui, const float *xy, int n, uint32_t rgba)
{
	pixman_triangle_t t[6];
	if (n < 3 || n > 8) return;
	for (int i = 0; i < n - 2; i++) {
		int v[3] = { 0, i + 1, i + 2 };
		pixman_point_fixed_t *q[3] = { &t[i].p1, &t[i].p2, &t[i].p3 };
		for (int k = 0; k < 3; k++) {
			q[k]->x = pixman_double_to_fixed(xy[v[k] * 2] * S);
			q[k]->y = pixman_double_to_fixed(xy[v[k] * 2 + 1] * S);
		}
	}
	pixman_color_t c = pcolor(rgba);
	pixman_image_t *fill = pixman_image_create_solid_fill(&c);
	pixman_composite_triangles(PIXMAN_OP_OVER, fill, ui->img, PIXMAN_a8, 0, 0, 0, 0, n - 2, t);
	pixman_image_unref(fill);
}

/* draw (or measure when ui == NULL) text; y is the top of the line box. Inside it
 * counts buffer pixels, so a word measures the same as what is then drawn. */
static int
text_impl(Ui *ui, struct fcft_font *f, int x, int y, const char *s, uint32_t rgba, int maxw)
{
	if (!s || !f)
		return 0;
	int pen = 0;
	pixman_image_t *fill = NULL, *shade = NULL;
	if (ui) {
		pixman_color_t c = pcolor(rgba);
		fill = pixman_image_create_solid_fill(&c);
		if (ui->shadow) {
			c = pcolor(ui->shadow);
			shade = pixman_image_create_solid_fill(&c);
		}
	}
	int base = (y + f->ascent) * S;
	x *= S;
	maxw *= S;
	f = font_now(f);
	uint32_t prev = 0;
	const char *e = NULL;
	int ew = 0;
	if (maxw > 0) {
		const struct fcft_glyph *g = fcft_rasterize_char_utf32(f, 0x2026, FCFT_SUBPIXEL_NONE);
		ew = g ? g->advance.x : 0;
	}
	while (*s) {
		const char *at = s;
		uint32_t cp = utf8_next(&s);
		const struct fcft_glyph *g = fcft_rasterize_char_utf32(f, cp, FCFT_SUBPIXEL_NONE);
		if (!g)
			continue;
		long kern = 0;
		if (prev)
			fcft_kerning(f, prev, cp, &kern, NULL);
		prev = cp;
		if (maxw > 0 && pen + kern + g->advance.x > maxw - (*s ? ew : 0)) {
			e = at;
			break;
		}
		pen += kern;
		if (ui) {
			if (pixman_image_get_format(g->pix) == PIXMAN_a8r8g8b8)
				pixman_image_composite32(PIXMAN_OP_OVER, g->pix, NULL, ui->img, 0, 0, 0, 0,
							 x + pen + g->x, base - g->y, g->width, g->height);
			else {
				if (shade) pixman_image_composite32(PIXMAN_OP_OVER, shade, g->pix, ui->img, 0, 0, 0, 0,
							 x + pen + g->x + S, base - g->y + S, g->width, g->height);
				pixman_image_composite32(PIXMAN_OP_OVER, fill, g->pix, ui->img, 0, 0, 0, 0,
							 x + pen + g->x, base - g->y, g->width, g->height);
			}
		}
		pen += g->advance.x;
	}
	if (e && ew) {
		const struct fcft_glyph *g = fcft_rasterize_char_utf32(f, 0x2026, FCFT_SUBPIXEL_NONE);
		if (ui && g)
			pixman_image_composite32(PIXMAN_OP_OVER, fill, g->pix, ui->img, 0, 0, 0, 0,
						 x + pen + g->x, base - g->y, g->width, g->height);
		pen += ew;
	}
	if (fill)
		pixman_image_unref(fill);
	if (shade)
		pixman_image_unref(shade);
	return (pen + S - 1) / S;
}

int ui_text(Ui *ui, struct fcft_font *f, int x, int y, const char *s, uint32_t rgba, int maxw)
{ return text_impl(ui, f, x, y, s, rgba, maxw); }
int ui_text_width(struct fcft_font *f, const char *s) { return text_impl(NULL, f, 0, 0, s, 0, 0); }

void
ui_text_in(Ui *ui, struct fcft_font *f, Rect r, const char *s, uint32_t rgba, int align)
{
	int w = MIN(ui_text_width(f, s), r.w);
	int x = align < 0 ? r.x : align > 0 ? r.x + r.w - w : r.x + (r.w - w) / 2;
	int y = r.y + (r.h - f->height) / 2;
	ui_text(ui, f, x, y, s, rgba, r.w);
}

void
ui_blocks(Ui *ui, Rect r, const BlockSeg *seg, int nseg)
{
	const Theme *t = &ui->th;
	int n = r.w / 9, from = 0;
	float y0 = r.y, y1 = r.y + r.h;
	for (int s = 0; s <= nseg; s++) {
		int to = s == nseg ? n : (MAX(0, MIN(seg[s].pct, 100)) * n + 50) / 100;
		/* something is something: at least one block */
		if (s < nseg && to <= from && seg[s].pct > (s ? seg[s - 1].pct : 0)) to = from + 1;
		to = MIN(to, n);
		for (int i = from; i < to; i++) {
			float a = r.x + i * 9;
			uint32_t c = s == nseg ? ui_alpha(t->accent, 0x22) : seg[s].color ? seg[s].color
				   : ui_mix(ui_mix(t->bg, t->accent, 0.55), t->accent, (double)i / n * 1.6);
			ui_poly(ui, (float[]){ a + 3, y0, a + 8.5f, y0, a + 5.5f, y1, a, y1 }, 4, c);
		}
		from = MAX(from, to);
	}
}

void
ui_image(Ui *ui, pixman_image_t *src, Rect r)
{
	if (!src)
		return;
	r = scaled(r);
	int sw = pixman_image_get_width(src), sh = pixman_image_get_height(src);
	if (sw != r.w || sh != r.h) {
		pixman_transform_t t;
		pixman_transform_init_scale(&t, pixman_double_to_fixed((double)sw / r.w),
					    pixman_double_to_fixed((double)sh / r.h));
		pixman_image_set_transform(src, &t);
		pixman_image_set_filter(src, PIXMAN_FILTER_BILINEAR, NULL, 0);
	}
	pixman_image_composite32(PIXMAN_OP_OVER, src, NULL, ui->img, 0, 0, 0, 0, r.x, r.y, r.w, r.h);
	if (sw != r.w || sh != r.h)
		pixman_image_set_transform(src, NULL);
}

/* lo que instala Vanta: va junto a sus programas (bin/../share/vanta) */
const char *
ui_share(char *out, size_t n, const char *name)
{
	const char *e = getenv("VANTA_SHARE");
	char exe[512];
	ssize_t l = e && *e ? -1 : readlink("/proc/self/exe", exe, sizeof exe - 1);
	char *s = NULL;
	if (l > 0) {
		exe[l] = 0;
		if ((s = strrchr(exe, '/'))) { *s = 0; if ((s = strrchr(exe, '/'))) *s = 0; }
	}
	if (s) snprintf(out, n, "%s/share/vanta/%s", exe, name);
	else snprintf(out, n, "%s/%s", e && *e ? e : "/usr/local/share/vanta", name);
	return out;
}

void
ui_mask(Ui *ui, pixman_image_t *m, Rect r, uint32_t rgba)
{
	if (!m || r.w <= 0 || r.h <= 0) return;
	r = scaled(r);
	pixman_transform_t t;
	pixman_transform_init_scale(&t, pixman_double_to_fixed((double)pixman_image_get_width(m) / r.w),
				    pixman_double_to_fixed((double)pixman_image_get_height(m) / r.h));
	pixman_image_set_transform(m, &t);
	pixman_image_set_filter(m, PIXMAN_FILTER_BILINEAR, NULL, 0);
	pixman_color_t c = pcolor(rgba);
	pixman_image_t *fill = pixman_image_create_solid_fill(&c);
	pixman_image_composite32(PIXMAN_OP_OVER, fill, m, ui->img, 0, 0, 0, 0, r.x, r.y, r.w, r.h);
	pixman_image_unref(fill);
	pixman_image_set_transform(m, NULL);
}

/* ------------------------------------------------------------------ */
/* widgets                                                             */

bool
ui_hover(Ui *ui, Rect r)
{
	return ui->mx >= r.x && ui->mx < r.x + r.w && ui->my >= r.y && ui->my < r.y + r.h;
}

bool
ui_button(Ui *ui, Rect r, const char *label, bool primary)
{
	bool h = ui_hover(ui, r);
	uint32_t bg = primary ? ui->th.accent : ui->th.card;
	if (h && !primary) bg = ui->th.line;
	ui_rect(ui, r, 8, bg);
	if (h && primary) ui_rect(ui, r, 8, 0xffffff22);
	ui_text_in(ui, ui->font, r, label, primary ? ui->th.accent_fg : ui->th.fg, 0);
	return h && ui->clicked;
}

bool
ui_toggle(Ui *ui, Rect r, bool *v)
{
	Rect t = R(r.x + r.w - 44, r.y + (r.h - 24) / 2, 44, 24);
	bool hit = ui_hover(ui, r) && ui->clicked;
	if (hit) *v = !*v;
	ui_rect(ui, t, 12, *v ? ui->th.accent : ui->th.line);
	int kx = *v ? t.x + t.w - 21 : t.x + 3;
	ui_rect(ui, R(kx, t.y + 3, 18, 18), 9, *v ? ui->th.accent_fg : ui->th.dim);
	return hit;
}

bool
ui_stepper(Ui *ui, Rect r, int *v, int min, int max, int step)
{
	Rect minus = R(r.x + r.w - 112, r.y + (r.h - 30) / 2, 30, 30);
	Rect val = R(minus.x + 30, minus.y, 52, 30);
	Rect plus = R(val.x + 52, minus.y, 30, 30);
	int old = *v;
	if (ui_button(ui, minus, "−", false)) *v = MAX(min, *v - step);
	if (ui_button(ui, plus, "+", false)) *v = MIN(max, *v + step);
	if (ui_hover(ui, r) && ui->scroll) *v = MAX(min, MIN(max, *v - ui->scroll * step));
	char b[16];
	snprintf(b, sizeof b, "%d", *v);
	ui_text_in(ui, ui->font, val, b, ui->th.fg, 0);
	return *v != old;
}

bool
ui_choice(Ui *ui, Rect r, const char **opts, int n, int *sel)
{
	int x = r.x + r.w, old = *sel;
	int ws[16];
	for (int i = n - 1; i >= 0; i--) {
		ws[i] = ui_text_width(ui->font, opts[i]) + 24;
		x -= ws[i] + (i < n - 1 ? 4 : 0);
	}
	int y = r.y + (r.h - 30) / 2;
	ui_rect(ui, R(x - 4, y - 4, r.x + r.w - x + 8, 38), 10, ui->th.card);
	for (int i = 0; i < n; i++) {
		Rect b = R(x, y, ws[i], 30);
		bool h = ui_hover(ui, b);
		if (h && ui->clicked) *sel = i;
		if (*sel == i) ui_rect(ui, b, 7, ui->th.accent);
		else if (h) ui_rect(ui, b, 7, ui->th.line);
		ui_text_in(ui, ui->font, b, opts[i], *sel == i ? ui->th.accent_fg : ui->th.fg, 0);
		x += ws[i] + 4;
	}
	return *sel != old;
}

static bool
input(Ui *ui, Rect r, char *buf, size_t cap, const char *placeholder, bool secret)
{
	int id = ++ui->next_id;
	bool h = ui_hover(ui, r), changed = false;
	if (ui->clicked)
		ui->focus = h ? id : (ui->focus == id ? 0 : ui->focus);
	bool f = ui->focus == id;
	if (f) {
		size_t l = strlen(buf);
		if (ui->key == XKB_KEY_BackSpace && l) {
			while (l && (buf[l - 1] & 0xc0) == 0x80) l--;
			if (l) l--;
			buf[l] = 0;
			changed = true;
		} else if (ui->key == XKB_KEY_Return || ui->key == XKB_KEY_KP_Enter || ui->key == XKB_KEY_Escape
			   || ui->key == XKB_KEY_Tab) {
			ui->focus = 0;
			ui->key = ui->key == XKB_KEY_Escape ? 0 : ui->key;
			changed = true;	/* commit */
		} else if (ui->text[0] && !(ui->mods & (UI_MOD_CTRL | UI_MOD_ALT | UI_MOD_SUPER))
			   && l + strlen(ui->text) < cap) {
			strcat(buf, ui->text);
			changed = true;
		}
		if (changed && ui->key != XKB_KEY_Return && ui->key != XKB_KEY_Tab)
			ui->key = 0;	/* consumed */
		ui->text[0] = 0;
	}
	ui_rect(ui, r, 8, ui->th.card);
	if (f) ui_border(ui, r, 8, ui->th.accent);
	else if (h) ui_border(ui, r, 8, ui->th.line);
	Rect in = R(r.x + 10, r.y, r.w - 20, r.h);
	int tw = 0;
	if (*buf) {
		/* show the tail when it does not fit */
		const char *s = buf;
		char dots[400];
		if (secret) {	/* one dot per character */
			size_t o = 0;
			while (*s && o + 4 < sizeof dots) { utf8_next(&s); memcpy(dots + o, "\u2022", 3); o += 3; }
			dots[o] = 0;
			s = dots;
		}
		while (ui_text_width(ui->font, s) > in.w - 4 && *s)
			utf8_next(&s);
		tw = ui_text(ui, ui->font, in.x, in.y + (in.h - ui->font->height) / 2, s, ui->th.fg, 0);
	} else if (placeholder && !f) {
		ui_text_in(ui, ui->font, in, placeholder, ui->th.dim, -1);
	}
	if (f)
		ui_rect(ui, R(in.x + tw + 1, r.y + 8, 2, r.h - 16), 1, ui->th.accent);
	return changed;
}

bool ui_input(Ui *ui, Rect r, char *buf, size_t cap, const char *placeholder)
{ return input(ui, r, buf, cap, placeholder, false); }
bool ui_password(Ui *ui, Rect r, char *buf, size_t cap, const char *placeholder)
{ return input(ui, r, buf, cap, placeholder, true); }

bool
ui_slider(Ui *ui, Rect r, int *v, int min, int max)
{
	int old = *v;
	Rect hit = R(r.x - 8, r.y - 6, r.w + 16, r.h + 12);
	if (ui_hover(ui, hit)) {
		if (ui->mdown || ui->clicked) {
			int nv = min + (int)((long)(ui->mx - r.x) * (max - min) / (r.w ? r.w : 1));
			*v = nv < min ? min : nv > max ? max : nv;
		}
		if (ui->scroll) {
			int st = (max - min) / 20 ? (max - min) / 20 : 1;
			*v -= ui->scroll * st;
			if (*v < min) *v = min;
			if (*v > max) *v = max;
		}
	}
	int cyy = r.y + r.h / 2;
	ui_rect(ui, R(r.x, cyy - 3, r.w, 6), 3, ui->th.line);
	int fx = r.x + (int)((long)(*v - min) * r.w / (max - min ? max - min : 1));
	ui_rect(ui, R(r.x, cyy - 3, fx - r.x, 6), 3, ui->th.accent);
	ui_rect(ui, R(fx - 8, cyy - 8, 16, 16), 8, ui->th.fg);
	return *v != old;
}

bool
ui_swatch(Ui *ui, Rect r, uint32_t rgba, bool selected)
{
	bool h = ui_hover(ui, r);
	ui_rect(ui, r, r.w / 2, rgba | 0xff);
	if (selected) ui_border(ui, R(r.x - 3, r.y - 3, r.w + 6, r.h + 6), r.w / 2 + 3, ui->th.fg);
	else if (h) ui_border(ui, R(r.x - 3, r.y - 3, r.w + 6, r.h + 6), r.w / 2 + 3, ui->th.dim);
	return h && ui->clicked;
}

/* ------------------------------------------------------------------ */
/* helpers                                                             */

uint32_t ui_alpha(uint32_t c, int a) { return (c & ~0xffu) | (uint32_t)a; }

uint32_t
ui_mix(uint32_t a, uint32_t b, double t)
{
	uint32_t o = 0xff;
	t = t < 0 ? 0 : t > 1 ? 1 : t;
	for (int sh = 8; sh < 32; sh += 8)
		o |= (uint32_t)(((a >> sh) & 0xff) * (1 - t) + ((b >> sh) & 0xff) * t + 0.5) << sh;
	return o;
}

void
ui_shq(char *out, size_t cap, const char *in)
{
	size_t o = 0;
	out[o++] = '\'';
	for (; *in && o + 6 < cap; in++) {
		if (*in == '\'') { memcpy(out + o, "'\\''", 4); o += 4; }
		else out[o++] = *in;
	}
	out[o++] = '\'';
	out[o] = 0;
}

/* first line of a small file; false = not there */
static bool
read_word(const char *dir, const char *name, const char *file, char *out, size_t cap)
{
	char p[600];
	snprintf(p, sizeof p, "%s/%s/%s", dir, name, file);
	*out = 0;
	FILE *f = fopen(p, "r");
	if (!f) return false;
	bool ok = fgets(out, (int)cap, f) != NULL;
	fclose(f);
	out[strcspn(out, "\n")] = 0;
	return ok;
}

void
ui_battery(Battery *b)
{
	const char *root = getenv("VANTA_SYSROOT");	/* tests */
	char dir[300], v[64];
	snprintf(dir, sizeof dir, "%s/sys/class/power_supply", root ? root : "");
	*b = (Battery){ .minutes = -1 };
	DIR *d = opendir(dir);
	struct dirent *e;
	double now = 0, full = 0, rate = 0, pct = 0;
	int n = 0;
	bool discharging = false, all_full = true, gauges = true;
	while (d && (e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		read_word(dir, e->d_name, "type", v, sizeof v);
		if (strcmp(v, "Battery")) {
			if (*v && read_word(dir, e->d_name, "online", v, sizeof v) && atoi(v) > 0) b->plugged = true;
			continue;
		}
		/* the mouse and the headphones also say "Battery" */
		if (read_word(dir, e->d_name, "scope", v, sizeof v) && !strcmp(v, "Device")) continue;
		if (!read_word(dir, e->d_name, "capacity", v, sizeof v)) continue;
		n++;
		pct += atoi(v);
		read_word(dir, e->d_name, "status", v, sizeof v);
		if (!strcmp(v, "Charging")) b->charging = true;
		if (!strcmp(v, "Discharging")) discharging = true;
		if (strcmp(v, "Full")) all_full = false;
		/* µWh and µW, or µAh and µA */
		double one[3] = { 0 };
		static const char *k[2][3] = { { "energy_now", "energy_full", "power_now" }, { "charge_now", "charge_full", "current_now" } };
		for (int t = 0; t < 2 && !one[1]; t++)
			for (int i = 0; i < 3; i++) one[i] = read_word(dir, e->d_name, k[t][i], v, sizeof v) ? fabs(atof(v)) : 0;
		if (one[1] <= 0) gauges = false;
		now += one[0]; full += one[1]; rate += one[2];
	}
	if (d) closedir(d);
	if (!n) { b->plugged = true; return; }
	b->present = true;
	b->full = all_full;
	b->charging = b->charging && !discharging;
	if (!discharging) b->plugged = true;
	b->pct = (int)(n > 1 && gauges ? now * 100 / full + 0.5 : pct / n + 0.5);
	b->pct = MAX(0, MIN(100, b->pct));
	if (gauges && rate > 0 && (b->charging || discharging)) {
		double h = (b->charging ? full - now : now) / rate;
		if (h > 0 && h < 48) b->minutes = (long)(h * 60);
	}
}

int
ui_bar_edge(void)
{
	const char *p = conf_get("BAR_POSITION", "");
	if (!strcmp(p, "bottom")) return UI_BOTTOM;
	if (!strcmp(p, "left")) return UI_LEFT;
	if (!strcmp(p, "right")) return UI_RIGHT;
	return !*p && conf_get_int("BAR_BOTTOM", 0) == 1 ? UI_BOTTOM : UI_TOP;
}

int
ui_bar_space(void)
{
	int e = ui_bar_edge();
	return conf_get_int("BAR_MARGIN_TOP", 8) + (e == UI_LEFT || e == UI_RIGHT ? 40 : 36);
}

uint32_t
ui_hex(const char *s, uint32_t def)
{
	if (!s) return def;
	if (*s == '#') s++;
	size_t l = strlen(s);
	char *e;
	unsigned long v = strtoul(s, &e, 16);
	if (*e || (l != 6 && l != 8)) return def;
	return l == 6 ? (uint32_t)(v << 8 | 0xff) : (uint32_t)v;
}

static void
free_bits(pixman_image_t *img, void *data)
{
	(void)img;
	free(data);
}

pixman_image_t *
ui_load_image(const char *path, int tw, int th)
{
	int w, h, n;
	unsigned char *px = stbi_load(path, &w, &h, &n, 4);
	if (!px)
		return NULL;
	/* cover crop */
	double sa = (double)w / h, ta = (double)tw / th;
	int cw = w, ch = h, cx = 0, cy = 0;
	if (sa > ta) { cw = (int)(h * ta); cx = (w - cw) / 2; }
	else { ch = (int)(w / ta); cy = (h - ch) / 2; }
	uint32_t *out = malloc((size_t)tw * th * 4);
	if (!out) { stbi_image_free(px); return NULL; }
	/* area average */
	for (int y = 0; y < th; y++) {
		int sy0 = cy + y * ch / th, sy1 = MAX(sy0 + 1, cy + (y + 1) * ch / th);
		for (int x = 0; x < tw; x++) {
			int sx0 = cx + x * cw / tw, sx1 = MAX(sx0 + 1, cx + (x + 1) * cw / tw);
			unsigned long r = 0, g = 0, b = 0, cnt = 0;
			int stepy = MAX(1, (sy1 - sy0) / 4), stepx = MAX(1, (sx1 - sx0) / 4);
			for (int yy = sy0; yy < sy1; yy += stepy)
				for (int xx = sx0; xx < sx1; xx += stepx) {
					unsigned char *q = px + ((size_t)yy * w + xx) * 4;
					r += q[0]; g += q[1]; b += q[2]; cnt++;
				}
			out[(size_t)y * tw + x] = 0xffu << 24 | (uint32_t)(r / cnt) << 16 | (uint32_t)(g / cnt) << 8 | (uint32_t)(b / cnt);
		}
	}
	stbi_image_free(px);
	pixman_image_t *img = pixman_image_create_bits(PIXMAN_a8r8g8b8, tw, th, out, tw * 4);
	pixman_image_set_destroy_function(img, free_bits, out);
	return img;
}

void
ui_utf8_copy(char *out, size_t cap, const char *in, bool dots)
{
	if (!cap) return;
	size_t n = strlen(in);
	bool cut = n >= cap;
	if (cut) {
		dots = dots && cap > 3;
		n = cap - 1 - (dots ? 3 : 0);
	}
	/* the last character, whole or not at all (also for text cut by someone else) */
	size_t i = n;
	while (i && n - i < 3 && (in[i - 1] & 0xc0) == 0x80) i--;
	unsigned char c = i ? (unsigned char)in[i - 1] : 0;
	if (c >= 0xc0 && n - (i - 1) < (size_t)(c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : 2)) n = i - 1;
	memmove(out, in, n);
	if (cut && dots) { memcpy(out + n, "\u2026", 3); n += 3; }
	out[n] = 0;
}

int
ui_spawn(const char *cmd)
{
	pid_t pid = fork();
	if (pid < 0) return -1;
	if (pid == 0) {
		if (fork() == 0) {
			sigset_t none;
			sigemptyset(&none);
			sigprocmask(SIG_SETMASK, &none, NULL);
			setsid();
			execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
			_exit(127);
		}
		_exit(0);
	}
	waitpid(pid, NULL, 0);
	return 0;
}

/* A slider asks for a new value on every pixel. Per slot there is one process at a
 * time, at most one every LAST_MS, and the newest value always arrives. */
#define LAST_MS 50
static struct { pid_t pid; struct timespec at; char next[256]; } last[4];

/* returns in how many ms it wants to be called again, -1 = nothing waiting */
static int
last_pump(void)
{
	int wait = -1;
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	for (size_t i = 0; i < sizeof last / sizeof *last; i++) {
		if (last[i].pid > 0 && waitpid(last[i].pid, NULL, WNOHANG)) last[i].pid = 0;
		if (!*last[i].next) continue;
		long ms = (now.tv_sec - last[i].at.tv_sec) * 1000 + (now.tv_nsec - last[i].at.tv_nsec) / 1000000;
		if (last[i].pid > 0 || ms < LAST_MS) { wait = 10; continue; }
		last[i].at = now;
		pid_t pid = fork();
		if (pid == 0) {
			sigset_t none;
			sigemptyset(&none);
			sigprocmask(SIG_SETMASK, &none, NULL);
			setsid();
			execl("/bin/sh", "sh", "-c", last[i].next, (char *)NULL);
			_exit(127);
		}
		last[i].pid = pid;
		*last[i].next = 0;
	}
	return wait;
}

void
ui_spawn_last(int slot, const char *cmd)
{
	snprintf(last[slot].next, sizeof last[slot].next, "%s", cmd);
	last_pump();
}

bool
ui_job_start(UiJob *j, const char *cmd, const char *input)
{
	int in[2], out[2];
	*j = (UiJob){ .fd = -1 };
	if (pipe2(in, O_CLOEXEC)) return false;
	if (pipe2(out, O_CLOEXEC | O_NONBLOCK)) { close(in[0]); close(in[1]); return false; }
	pid_t pid = fork();
	if (pid == 0) {
		sigset_t none;
		sigemptyset(&none);
		sigprocmask(SIG_SETMASK, &none, NULL);
		setsid();
		dup2(in[0], 0);
		dup2(out[1], 1);
		dup2(out[1], 2);
		fcntl(1, F_SETFL, fcntl(1, F_GETFL) & ~O_NONBLOCK);
		execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
	/* our copy of in[0] is still open, so this cannot raise SIGPIPE */
	size_t l = pid > 0 && input ? strlen(input) : 0;
	if (l && write(in[1], input, l) != (ssize_t)l) {}
	close(in[0]);
	close(in[1]);
	close(out[1]);
	if (pid < 0) { close(out[0]); return false; }
	j->pid = pid;
	j->fd = out[0];
	return true;
}

bool
ui_job_done(UiJob *j)
{
	int st;
	pid_t p = j->pid > 0 ? waitpid(j->pid, &st, WNOHANG) : -1;
	char sink[256];
	for (ssize_t n; j->fd >= 0; ) {
		size_t room = sizeof j->out - 1 - j->len;
		n = read(j->fd, room ? j->out + j->len : sink, room ? room : sizeof sink);
		if (n <= 0) break;
		if (room) j->len += (size_t)n;
	}
	j->out[j->len] = 0;
	if (!p) return false;
	j->rc = p > 0 && WIFEXITED(st) ? WEXITSTATUS(st) : -1;
	if (j->fd >= 0) close(j->fd);
	j->fd = -1;
	j->pid = 0;
	return true;
}

int
ui_run_cmd(const char *cmd, char *out, size_t cap)
{
	FILE *f = popen(cmd, "r");
	if (!f) { if (cap) out[0] = 0; return -1; }
	size_t n = cap ? fread(out, 1, cap - 1, f) : 0;
	if (cap) out[n] = 0;
	return pclose(f);
}

/* ------------------------------------------------------------------ */
/* config                                                              */

typedef struct { char key[48]; char val[1024]; } ConfEntry;
static ConfEntry conf[256];
static int nconf;
static char confpath[512];

const char *
conf_path(void)
{
	if (!*confpath) {
		const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
		if (x && *x) snprintf(confpath, sizeof confpath, "%s/vanta/vanta.conf", x);
		else snprintf(confpath, sizeof confpath, "%s/.config/vanta/vanta.conf", h ? h : "");
	}
	return confpath;
}

/* parses `KEY=value # comment`; returns pointer past the value */
static const char *
parse_line(const char *l, char *key, size_t kcap, char *val, size_t vcap)
{
	while (*l == ' ' || *l == '\t') l++;
	size_t k = 0;
	while ((*l == '_' || (*l >= 'A' && *l <= 'Z') || (*l >= 'a' && *l <= 'z') || (*l >= '0' && *l <= '9')) && k + 1 < kcap)
		key[k++] = *l++;
	key[k] = 0;
	if (!k || *l != '=') return NULL;
	l++;
	size_t v = 0;
	if (*l == '\'' || *l == '"') {
		char q = *l++;
		/* val may fill up: keep scanning, conf_set needs the real end of the value */
		while (*l) {
			char c = *l;
			int n = 1;
			if (q == '\'' && !strncmp(l, "'\\''", 4)) n = 4;	/* it'\''s */
			else if (c == q) break;
			if (v + 1 < vcap) val[v++] = c;
			l += n;
		}
		if (*l == q) l++;
	} else {
		for (; *l && *l != ' ' && *l != '\t' && *l != '#' && *l != '\n'; l++)
			if (v + 1 < vcap) val[v++] = *l;
	}
	val[v] = 0;
	return l;
}

void
conf_load(void)
{
	nconf = 0;
	FILE *f = fopen(conf_path(), "r");
	if (!f) return;
	char *line = NULL;
	size_t cap = 0;
	while (getline(&line, &cap, f) >= 0 && nconf < (int)(sizeof conf / sizeof *conf)) {
		ConfEntry e;
		char v[sizeof e.val + 1];	/* one byte more, to tell that it did not fit */
		if (!parse_line(line, e.key, sizeof e.key, v, sizeof v))
			continue;
		int i;
		for (i = 0; i < nconf && strcmp(conf[i].key, e.key); i++);
		/* too long: never hand out half a value. Forget the key, even an earlier
		 * line of it, so that conf_get gives the default */
		if (strlen(v) >= sizeof e.val) {
			if (i < nconf) conf[i] = conf[--nconf];
			continue;
		}
		strcpy(e.val, v);
		conf[i] = e;
		if (i == nconf) nconf++;
	}
	free(line);
	fclose(f);
}

const char *
conf_get(const char *key, const char *def)
{
	for (int i = 0; i < nconf; i++)
		if (!strcmp(conf[i].key, key))
			return conf[i].val;
	return def;
}

int
conf_get_int(const char *key, int def)
{
	const char *v = conf_get(key, NULL);
	return v && *v ? atoi(v) : def;
}

/* Same lock as bin/vanta-conf: the config directory itself. Two writers at once
 * would lose one of the changes. */
static int
conf_lock(void)
{
	char dir[512];
	snprintf(dir, sizeof dir, "%s", conf_path());
	char *s = strrchr(dir, '/');
	if (s) *s = 0;
	int fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (fd < 0) {	/* config dir missing: create it */
		char q[1100], c[1200];
		ui_shq(q, sizeof q, dir);
		snprintf(c, sizeof c, "mkdir -p %s", q);
		if (system(c)) return -1;
		fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	}
	while (fd >= 0 && flock(fd, LOCK_EX) && errno == EINTR);
	return fd;
}

void
conf_set(const char *key, const char *val)
{
	/* worst case every byte is a quote: '\'' */
	char *quoted = malloc(4 * strlen(val) + 3);
	if (!quoted) return;
	bool plain = *val != 0;
	for (const char *c = val; *c; c++)
		if (!strchr("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.,:/%+-@", *c))
			plain = false;
	if (plain) strcpy(quoted, val);
	else {
		size_t o = 0;
		quoted[o++] = '\'';
		for (const char *c = val; *c; c++) {
			if (*c == '\'') { memcpy(quoted + o, "'\\''", 4); o += 4; }
			else if (*c == '\r' || *c == '\n') {	/* a run of them is one space, like vanta-conf */
				quoted[o++] = ' ';
				c += strspn(c, "\r\n") - 1;
			} else quoted[o++] = *c;
		}
		quoted[o++] = '\'';
		quoted[o] = 0;
	}

	/* if it is a symlink (dotfiles), write to the real file and keep the link */
	char real[PATH_MAX], tmp[PATH_MAX + 32];
	int lock = conf_lock();
	if (!realpath(conf_path(), real)) snprintf(real, sizeof real, "%s", conf_path());
	snprintf(tmp, sizeof tmp, "%s.tmp.%d", real, (int)getpid());
	FILE *in = fopen(real, "r");
	FILE *out = fopen(tmp, "w");
	if (!out) {
		if (in) fclose(in);
		if (lock >= 0) close(lock);
		free(quoted);
		return;
	}
	struct stat st;
	if (in && !fstat(fileno(in), &st)) fchmod(fileno(out), st.st_mode & 07777);
	bool done = false;
	char *line = NULL;
	size_t cap = 0;
	while (in && getline(&line, &cap, in) >= 0) {
		char k[48], v[256];
		const char *rest = parse_line(line, k, sizeof k, v, sizeof v);
		if (rest && !strcmp(k, key)) {
			if (!done) {
				const char *cm = strchr(rest, '#');
				if (cm) {
					char pad[64];
					int n = 24 - (int)(strlen(key) + 1 + strlen(quoted));
					snprintf(pad, sizeof pad, "%*s", n > 1 ? n : 1, "");
					fprintf(out, "%s=%s%s%s", key, quoted, pad, cm);
				} else {
					fprintf(out, "%s=%s\n", key, quoted);
				}
				done = true;
			}
			continue;
		}
		fputs(line, out);
		size_t l = strlen(line);
		if (l && line[l - 1] != '\n') fputc('\n', out);	/* the last line may come without one */
	}
	if (!done)
		fprintf(out, "%s=%s\n", key, quoted);
	free(line);
	free(quoted);
	if (in) fclose(in);
	bool ok = !ferror(out);
	if (fclose(out) || !ok || rename(tmp, real)) unlink(tmp);	/* disk full: keep the old one */
	if (lock >= 0) close(lock);
	conf_load();
}

/* ------------------------------------------------------------------ */
/* wayland                                                             */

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
	int w = ui->w * S, h = ui->h * S;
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
pt_enter(void *data, struct wl_pointer *ptr, uint32_t serial, struct wl_surface *s, wl_fixed_t x, wl_fixed_t y)
{
	Ui *ui = data;
	struct UiPriv *p = ui->priv;
	p->ptr_surf = s;
	if (p->movable && s == p->surf) keys_on(ui);
	ui->mx = s == p->surf ? wl_fixed_to_int(x) : -1;
	ui->my = s == p->surf ? wl_fixed_to_int(y) : -1;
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
		if (down) ui->running = false;	/* clicked outside the popup */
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

/* Who draws keeps these pointers during the whole frame: the table grows, and it
 * is only emptied between frames (render), when zooming has filled it too much. */
#define FONTS_PX_MAX 64
static struct FontPx { int px; char kind; struct fcft_font *f; } *fonts_px;
static int nfonts_px, capfonts_px;

static void
drop_fonts_px(void)
{
	for (int i = 0; i < nfonts_px; i++) ui_free_font(fonts_px[i].f);
	nfonts_px = 0;
}

struct fcft_font *
ui_font(int px, char kind)
{
	for (int i = 0; i < nfonts_px; i++)
		if (fonts_px[i].px == px && fonts_px[i].kind == kind) return fonts_px[i].f;
	char spec[300];
	const char *fam = conf_get("UI_FONT", "sans");
	if (kind == 'i') snprintf(spec, sizeof spec, "Symbols Nerd Font:pixelsize=%d", px);
	else snprintf(spec, sizeof spec, "%s:pixelsize=%d%s,Symbols Nerd Font:pixelsize=%d", *fam ? fam : "sans", px,
		      kind == 'b' ? ":weight=bold" : kind == 'l' ? ":weight=light" : "", px);
	if (nfonts_px == capfonts_px) {
		struct FontPx *more = realloc(fonts_px, (size_t)(capfonts_px + 32) * sizeof *fonts_px);
		if (!more) return ui_load_font(spec);	/* without caching it */
		fonts_px = more;
		capfonts_px += 32;
	}
	fonts_px[nfonts_px].px = px;
	fonts_px[nfonts_px].kind = kind;
	fonts_px[nfonts_px].f = ui_load_font(spec);
	return fonts_px[nfonts_px++].f;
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
	S = p->scale = pick_scale(p);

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

/* Xcursor file -> image of the size closest to `want` (premultiplied ARGB,
 * same as pixman a8r8g8b8). Only reads the table of contents and one chunk. */
pixman_image_t *
ui_load_xcursor(const char *path, int want)
{
	FILE *f = fopen(path, "rb");
	if (!f) return NULL;
	uint32_t hd[4], best_pos = 0, best_d = ~0u;
	pixman_image_t *img = NULL;
	if (fread(hd, 4, 4, f) != 4 || memcmp(hd, "Xcur", 4) || hd[3] > 4096) goto out;
	if (fseek(f, hd[1], SEEK_SET)) goto out;
	for (uint32_t i = 0; i < hd[3]; i++) {
		uint32_t toc[3];
		if (fread(toc, 4, 3, f) != 3) goto out;
		if (toc[0] != 0xfffd0002) continue;
		uint32_t d = toc[1] > (uint32_t)want ? toc[1] - want : want - toc[1];
		if (d < best_d) { best_d = d; best_pos = toc[2]; }
	}
	if (!best_pos || fseek(f, best_pos, SEEK_SET)) goto out;
	uint32_t ch[9];	/* header, type, size, version, w, h, xhot, yhot, delay */
	if (fread(ch, 4, 9, f) != 9 || ch[1] != 0xfffd0002 || !ch[4] || !ch[5] || ch[4] > 512 || ch[5] > 512) goto out;
	img = pixman_image_create_bits(PIXMAN_a8r8g8b8, ch[4], ch[5], NULL, ch[4] * 4);
	if (!img) goto out;
	if (fread(pixman_image_get_data(img), 4, (size_t)ch[4] * ch[5], f) != (size_t)ch[4] * ch[5]) {
		pixman_image_unref(img);
		img = NULL;
	}
out:
	fclose(f);
	return img;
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
	S = p->scale = pick_scale(p);
	Buffer *b = get_buffer(ui);
	if (!b) { p->no_buf = true; return; }
	memset(b->data, 0, b->size);
	p->data = b->data;
	ui->img = pixman_image_create_bits(PIXMAN_a8r8g8b8, b->w, b->h, b->data, b->w * 4);
	p->has_clip = false;
	ui->dirty = false;
	ui->next_id = 0;
	pop_key(ui);
	if (nfonts_px > FONTS_PX_MAX) drop_fonts_px();	/* nobody holds one here */
	if (!p->plain) {
		ui_rect(ui, R(0, 0, ui->w, ui->h), 16, ui->th.bg);
		ui_border(ui, R(0, 0, ui->w, ui->h), 16, 0xffffff14);
	}
	frame(ui, data);
	pixman_image_unref(ui->img);
	ui->img = NULL;
	wl_surface_set_buffer_scale(p->surf, S);
	wl_surface_attach(p->surf, b->buf, 0, 0);
	if (p->ndmg && !p->full)
		for (int i = 0; i < p->ndmg; i++) {
			Rect d = scaled(p->dmg[i]);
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

		int timeout = idle_to, more = last_pump();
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
	for (size_t i = 0; i < sizeof last / sizeof *last; i++)
		if (*last[i].next) { ui_spawn(last[i].next); *last[i].next = 0; }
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

/* file with the CPU temperature in millidegrees. hwmon first: AMD (k10temp)
 * never shows up in thermal_zone. */
bool
ui_cpu_temp_path(char *out, size_t cap)
{
	static const char *good[] = { "coretemp", "k10temp", "zenpower", "cpu_thermal" };
	char p[96], t[32];
	FILE *f;
	for (int i = 0; i < 32; i++) {
		snprintf(p, sizeof p, "/sys/class/hwmon/hwmon%d/name", i);
		if (!(f = fopen(p, "r"))) continue;
		if (!fgets(t, sizeof t, f)) *t = 0;
		fclose(f);
		t[strcspn(t, "\n")] = 0;
		for (size_t k = 0; k < sizeof good / sizeof *good; k++) {
			if (strcmp(t, good[k])) continue;
			snprintf(out, cap, "/sys/class/hwmon/hwmon%d/temp1_input", i);
			if (!access(out, R_OK)) return true;
		}
	}
	*out = 0;
	for (int i = 0; i < 32; i++) {
		snprintf(p, sizeof p, "/sys/class/thermal/thermal_zone%d/type", i);
		if (!(f = fopen(p, "r"))) break;
		if (!fgets(t, sizeof t, f)) *t = 0;
		fclose(f);
		bool best = !strncmp(t, "x86_pkg_temp", 12) || !strncmp(t, "cpu", 3);
		if (!best && (*out || strncmp(t, "acpitz", 6))) continue;
		snprintf(out, cap, "/sys/class/thermal/thermal_zone%d/temp", i);
		if (best) break;
	}
	return *out;
}
