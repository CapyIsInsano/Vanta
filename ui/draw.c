/* vanta-ui: shapes, text and images. See ui.h */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui_priv.h"

/* Everything outside this file is measured in window pixels. On a HiDPI output each
 * of them is ui_scale x ui_scale pixels of the buffer: the drawing calls multiply here, and text
 * is drawn with the same font loaded ui_scale times bigger. */
int ui_scale = 1;

int ui_px(int v) { return v * ui_scale; }

Rect ui_scaled(Rect r) { return R(r.x * ui_scale, r.y * ui_scale, r.w * ui_scale, r.h * ui_scale); }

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
	if (ui_scale == 1) return f;
	for (int i = 0; i < nrecs; i++) {
		if (recs[i].f != f) continue;
		struct fcft_font **b = &recs[i].big[ui_scale - 2];
		if (!*b && recs[i].spec) *b = font_open(recs[i].spec, ui_scale);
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
	*x0 = MAX(*x0, 0); *y0 = MAX(*y0, 0); *x1 = MIN(*x1, ui->w * ui_scale); *y1 = MIN(*y1, ui->h * ui_scale);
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
		uint32_t *row = p->data + (size_t)py * ui->w * ui_scale;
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
	ax *= ui_scale; ay *= ui_scale; bx *= ui_scale; by *= ui_scale; width *= ui_scale;
	float ca = (rgba & 0xff) / 255.0f, hw = width / 2, dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy;
	float cr = ((rgba >> 24) & 0xff) * ca, cg = ((rgba >> 16) & 0xff) * ca, cb = ((rgba >> 8) & 0xff) * ca;
	int x0 = (int)floorf(MIN(ax, bx) - hw - 1), x1 = (int)ceilf(MAX(ax, bx) + hw + 1);
	int y0 = (int)floorf(MIN(ay, by) - hw - 1), y1 = (int)ceilf(MAX(ay, by) + hw + 1);
	visible(ui, &x0, &y0, &x1, &y1);
	for (int py = y0; py < y1; py++) {
		uint32_t *row = ui->priv->data + (size_t)py * ui->w * ui_scale;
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

void ui_rect(Ui *ui, Rect r, int radius, uint32_t rgba) { blend(ui, ui_scaled(r), radius * ui_scale, rgba, 0); }
void ui_border(Ui *ui, Rect r, int radius, uint32_t rgba) { blend(ui, ui_scaled(r), radius * ui_scale, rgba, ui_scale); }

void
ui_clip(Ui *ui, Rect *r)
{
	struct UiPriv *p = ui->priv;
	if (r) {
		Rect b = p->clip = ui_scaled(*r);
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
	int w = pixman_image_get_width(img), scale = ui_scale;
	if (pixman_image_get_stride(img) != w * 4) return false;
	ui_scale = 1;
	ui->img = img;
	ui->w = w;
	ui->h = pixman_image_get_height(img);
	ui->mx = ui->my = -1;
	ui->clicked = ui->rclicked = ui->pressed = ui->mdown = false;
	p->data = pixman_image_get_data(img);
	p->has_clip = false;
	draw(ui, data);
	*ui = was;
	ui_scale = scale;
	p->data = px;
	p->clip = clip;
	p->has_clip = has;
	return true;
}

uint32_t
ui_utf8_next(const char **s)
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
			q[k]->x = pixman_double_to_fixed(xy[v[k] * 2] * ui_scale);
			q[k]->y = pixman_double_to_fixed(xy[v[k] * 2 + 1] * ui_scale);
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
	int base = (y + f->ascent) * ui_scale;
	x *= ui_scale;
	maxw *= ui_scale;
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
		uint32_t cp = ui_utf8_next(&s);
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
							 x + pen + g->x + ui_scale, base - g->y + ui_scale, g->width, g->height);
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
	return (pen + ui_scale - 1) / ui_scale;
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
ui_panel(Ui *ui, Rect r, const char *title, bool hot, const char *side)
{
	const Theme *t = &ui->th;
	ui_rect(ui, r, 0, ui_alpha(t->accent, hot ? 0x14 : 0x08));
	ui_rect(ui, R(r.x, r.y, r.w, UI_HEAD), 0, ui_alpha(t->accent, hot ? 0x30 : 0x1a));
	ui_rect(ui, R(r.x, r.y, 1, r.h), 0, ui_alpha(t->accent, 0x30));
	ui_rect(ui, R(r.x + r.w - 1, r.y, 1, r.h), 0, ui_alpha(t->accent, 0x30));
	ui_rect(ui, R(r.x, r.y + UI_HEAD, r.w, 2), 0, ui_alpha(t->accent, 0xa0));
	ui_rect(ui, R(r.x, r.y + r.h - 1, r.w, 1), 0, ui_alpha(t->accent, 0xa0));
	ui_text_in(ui, ui->font_small, R(r.x + 14, r.y, r.w - 40, UI_HEAD), title, t->accent, -1);
	if (side) {
		int used = 14 + ui_text_width(ui->font_small, title) + 12;
		if (*side) ui_text_in(ui, ui->font_small, R(r.x + used, r.y, r.w - used - 12, UI_HEAD), side, t->dim, 1);
		return;
	}
	float cx = r.x + r.w - 16, cy = r.y + UI_HEAD / 2.0f;
	ui_poly(ui, (float[]){ cx - 4, cy, cx, cy - 4, cx + 4, cy, cx, cy + 4 }, 4, ui_alpha(t->accent, 0xc0));
}

/* número de 7 segmentos inclinado; apagados se adivinan, como en un display de verdad */
void
ui_digit(Ui *ui, Rect r, int v, uint32_t on, uint32_t off)
{
	static const unsigned char seg[] = { 0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07, 0x7f, 0x6f };
	unsigned bits = v < 0 ? 0 : seg[v % 10];
	float t = r.w * 0.17f, h = t / 2, x0 = r.x + h, x1 = r.x + r.w - h, y0 = r.y + h, y1 = r.y + r.h / 2.0f, y2 = r.y + r.h - h;
	const float s[7][4] = { { x0, y0, x1, y0 }, { x1, y0, x1, y1 }, { x1, y1, x1, y2 }, { x0, y2, x1, y2 },
				{ x0, y1, x0, y2 }, { x0, y0, x0, y1 }, { x0, y1, x1, y1 } };
	for (int i = 0; i < 7; i++) {
		float ax = s[i][0], ay = s[i][1], bx = s[i][2], by = s[i][3], g = 1.2f;	/* hueco entre segmentos */
		float flat[] = { ax + g, ay, ax + g + h, ay - h, bx - g - h, ay - h, bx - g, ay, bx - g - h, ay + h, ax + g + h, ay + h };
		float tall[] = { ax, ay + g, ax + h, ay + g + h, ax + h, by - g - h, ax, by - g, ax - h, by - g - h, ax - h, ay + g + h };
		float *p = ay == by ? flat : tall;
		for (int j = 0; j < 12; j += 2) p[j] += (p[j + 1] - y1) * UI_SLANT;
		ui_poly(ui, p, 6, bits >> i & 1 ? on : off);
	}
}

void
ui_image(Ui *ui, pixman_image_t *src, Rect r)
{
	if (!src)
		return;
	r = ui_scaled(r);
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

void
ui_mask(Ui *ui, pixman_image_t *m, Rect r, uint32_t rgba)
{
	if (!m || r.w <= 0 || r.h <= 0) return;
	r = ui_scaled(r);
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

/* Who draws keeps these pointers during the whole frame: the table grows, and it
 * is only emptied between frames (render), when zooming has filled it too much. */
#define FONTS_PX_MAX 64
static struct FontPx { int px; char kind; struct fcft_font *f; } *fonts_px;
static int nfonts_px, capfonts_px;

void
ui_fonts_trim(void)
{
	if (nfonts_px <= FONTS_PX_MAX) return;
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
