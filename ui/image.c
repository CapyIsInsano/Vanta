/* Imágenes pequeñas (iconos y logos): PNG con stb_image y SVG con NanoSVG. */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/param.h>
#include <sys/stat.h>

#include "image.h"

#define STBI_ONLY_PNG
#include "stb_image.h"

/* NanoSVG (zlib, Mikko Mononen): avisos suyos, no nuestros */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wstringop-truncation"
#define NANOSVG_IMPLEMENTATION
#define NANOSVG_ALL_COLOR_KEYWORDS
#include "nanosvg.h"
#define NANOSVGRAST_IMPLEMENTATION
#include "nanosvgrast.h"
#pragma GCC diagnostic pop

static void
free_px(pixman_image_t *img, void *data)
{
	(void)img;
	free(data);
}

static pixman_image_t *
wrap(uint32_t *px, int w)
{
	pixman_image_t *i = pixman_image_create_bits(PIXMAN_a8r8g8b8, w, w, px, w * 4);
	if (i) pixman_image_set_destroy_function(i, free_px, px);
	else free(px);
	return i;
}

/* PNG con transparencia: entra completo y se promedia por área */
static pixman_image_t *
load_png(const char *path, int px)
{
	int w, h, n;
	unsigned char *s = stbi_load(path, &w, &h, &n, 4);
	uint32_t *out = s ? calloc((size_t)px * px, 4) : NULL;
	if (!out) { stbi_image_free(s); return NULL; }
	double k = MAX(w, h) / (double)px;
	double ox = (px - w / k) / 2, oy = (px - h / k) / 2;
	/* más chica que lo pedido: se agranda suavizando, sin cuadritos */
	for (int y = 0; k < 1 && y < px; y++) for (int x = 0; x < px; x++) {
		double fx = (x + 0.5 - ox) * k - 0.5, fy = (y + 0.5 - oy) * k - 0.5, c[4] = { 0 };
		int x0 = (int)floor(fx), y0 = (int)floor(fy);
		for (int j = 0; j < 4; j++) {
			int xx = x0 + j % 2, yy = y0 + j / 2;
			if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
			const unsigned char *q = s + ((size_t)yy * w + xx) * 4;
			double f = (j % 2 ? fx - x0 : 1 - fx + x0) * (j / 2 ? fy - y0 : 1 - fy + y0) * q[3];
			for (int i = 0; i < 3; i++) c[i] += q[i] * f / 255;
			c[3] += f;
		}
		out[y * px + x] = (uint32_t)c[3] << 24 | (uint32_t)MIN(c[0], c[3]) << 16 | (uint32_t)MIN(c[1], c[3]) << 8 | (uint32_t)MIN(c[2], c[3]);
	}
	for (int y = 0; k >= 1 && y < px; y++) for (int x = 0; x < px; x++) {
		double fx0 = (x - ox) * k, fy0 = (y - oy) * k;
		int x0 = (int)floor(fx0 + 0.5), y0 = (int)floor(fy0 + 0.5);
		int x1 = MAX(x0 + 1, (int)floor(fx0 + k + 0.5)), y1 = MAX(y0 + 1, (int)floor(fy0 + k + 0.5));
		unsigned long r = 0, g = 0, b = 0, a = 0, c = (unsigned long)(x1 - x0) * (unsigned long)(y1 - y0);
		for (int yy = MAX(y0, 0); yy < MIN(y1, h); yy++) for (int xx = MAX(x0, 0); xx < MIN(x1, w); xx++) {
			const unsigned char *q = s + ((size_t)yy * w + xx) * 4;
			r += q[0] * q[3]; g += q[1] * q[3]; b += q[2] * q[3]; a += q[3];
		}
		out[y * px + x] = (uint32_t)(a / c) << 24 | (uint32_t)(r / c / 255) << 16 | (uint32_t)(g / c / 255) << 8 | (uint32_t)(b / c / 255);
	}
	stbi_image_free(s);
	return wrap(out, px);
}

static pixman_image_t *
load_svg(const char *path, int px)
{
	struct stat st;
	if (stat(path, &st) || st.st_size > 2 << 20) return NULL;
	NSVGimage *svg = nsvgParseFromFile(path, "px", 96);
	NSVGrasterizer *ras = svg && svg->shapes && svg->width > 0 && svg->height > 0 ? nsvgCreateRasterizer() : NULL;
	unsigned char *out = ras ? calloc((size_t)px * px, 4) : NULL;
	bool ink = false;
	if (out) {
		float k = px / MAX(svg->width, svg->height);
		nsvgRasterize(ras, svg, (px - svg->width * k) / 2, (px - svg->height * k) / 2, k, out, px, px, px * 4);
		for (int i = 0; i < px * px; i++) {
			const unsigned char *q = out + i * 4;
			uint32_t a = q[3], c = a << 24 | (q[0] * a / 255) << 16 | (q[1] * a / 255) << 8 | q[2] * a / 255;
			memcpy(out + i * 4, &c, 4);
			ink |= a > 32;
		}
	}
	if (ras) nsvgDeleteRasterizer(ras);
	if (svg) nsvgDelete(svg);
	/* si usa algo que NanoSVG no dibuja y queda vacío, se prueba otro archivo */
	if (!ink) { free(out); return NULL; }
	return wrap((uint32_t *)(void *)out, px);
}

pixman_image_t *
image_load(const char *path, int px)
{
	size_t l = strlen(path);
	if (l > 4 && !strcasecmp(path + l - 4, ".svg")) return load_svg(path, px);
	if (l > 4 && !strcasecmp(path + l - 4, ".png")) return load_png(path, px);
	return NULL;
}
