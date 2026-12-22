/* PNG mínimo: filtro por renglón y deflate con códigos fijos, buscando repeticiones con
 * una tabla de un solo lugar. Para dibujos planos (las fichas) queda en unos cuantos KB. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "png.h"

typedef struct { unsigned char *b; size_t n, cap; uint32_t bits; int nb; bool bad; } Out;

static void
byte(Out *o, unsigned c)
{
	if (o->n == o->cap) {
		size_t cap = o->cap ? o->cap * 2 : 1 << 16;
		unsigned char *b = realloc(o->b, cap);
		if (!b) { o->bad = true; o->n = 0; return; }
		o->b = b;
		o->cap = cap;
	}
	o->b[o->n++] = (unsigned char)c;
}

static void
bits(Out *o, uint32_t v, int n)
{
	o->bits |= v << o->nb;
	for (o->nb += n; o->nb >= 8 && !o->bad; o->nb -= 8, o->bits >>= 8) byte(o, o->bits & 255);
}

/* los códigos de Huffman van con el bit alto primero */
static void
code(Out *o, uint32_t v, int n)
{
	uint32_t r = 0;
	for (int i = 0; i < n; i++) r |= (v >> i & 1) << (n - 1 - i);
	bits(o, r, n);
}

static void
symbol(Out *o, int s)
{
	if (s < 144) code(o, 0x30 + (uint32_t)s, 8);
	else if (s < 256) code(o, 0x190 + (uint32_t)s - 144, 9);
	else if (s < 280) code(o, (uint32_t)s - 256, 7);
	else code(o, 0xc0 + (uint32_t)s - 280, 8);
}

static void
match(Out *o, int len, int dist)
{
	static const short lb[] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258, 259 };
	static const char le[] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
	static const int db[] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577, 32769 };
	static const char de[] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };
	int i = 0, j = 0;
	while (len >= lb[i + 1]) i++;
	symbol(o, 257 + i);
	bits(o, (uint32_t)(len - lb[i]), le[i]);
	while (dist >= db[j + 1]) j++;
	code(o, (uint32_t)j, 5);
	bits(o, (uint32_t)(dist - db[j]), de[j]);
}

static void
deflate(Out *o, const unsigned char *s, size_t n)
{
	size_t *seen = calloc(1 << 15, sizeof *seen);	/* posición + 1 */
	if (!seen) { o->bad = true; return; }
	byte(o, 0x78); byte(o, 0x01);
	bits(o, 1, 1); bits(o, 1, 2);
	for (size_t i = 0; i < n && !o->bad;) {
		int len = 0;
		size_t at = 0;
		if (i + 4 <= n) {
			uint32_t h;
			memcpy(&h, s + i, 4);
			h = h * 2654435761u >> 17;
			at = seen[h];
			seen[h] = i + 1;
			if (at-- && i - at <= 32768) while (len < 258 && i + (size_t)len < n && s[at + (size_t)len] == s[i + (size_t)len]) len++;
		}
		if (len >= 4) { match(o, len, (int)(i - at)); i += (size_t)len; }
		else symbol(o, s[i++]);
	}
	symbol(o, 256);
	if (o->nb) bits(o, 0, 8 - o->nb);
	uint32_t a = 1, b = 0;
	for (size_t i = 0; i < n; i++) { a = (a + s[i]) % 65521; b = (b + a) % 65521; }
	byte(o, b >> 8); byte(o, b & 255); byte(o, a >> 8); byte(o, a & 255);
	free(seen);
}

static void
be32(unsigned char *p, uint32_t v) { p[0] = (unsigned char)(v >> 24); p[1] = (unsigned char)(v >> 16); p[2] = (unsigned char)(v >> 8); p[3] = (unsigned char)v; }

static uint32_t
crc(uint32_t c, const unsigned char *p, size_t n)
{
	while (n--) {
		c ^= *p++;
		for (int k = 0; k < 8; k++) c = c >> 1 ^ (c & 1 ? 0xedb88320u : 0);
	}
	return c;
}

static bool
chunk(FILE *f, const char *type, const unsigned char *p, size_t n)
{
	unsigned char h[8], t[4];
	be32(h, (uint32_t)n);
	memcpy(h + 4, type, 4);
	be32(t, ~crc(crc(~0u, h + 4, 4), p, n));
	return fwrite(h, 1, 8, f) == 8 && (!n || fwrite(p, 1, n, f) == n) && fwrite(t, 1, 4, f) == 4;
}

bool
png_write(const char *path, const uint32_t *px, int w, int h)
{
	size_t row = (size_t)w * 3 + 1;
	unsigned char *raw = malloc(row * (size_t)h);
	if (!raw) return false;
	for (int y = 0; y < h; y++) {
		unsigned char *d = raw + row * (size_t)y;
		*d++ = y ? 2 : 0;	/* diferencia con el renglón de arriba */
		for (int x = 0; x < w; x++) {
			uint32_t c = px[(size_t)y * (size_t)w + (size_t)x], u = y ? px[(size_t)(y - 1) * (size_t)w + (size_t)x] : 0;
			for (int k = 16; k >= 0; k -= 8) *d++ = (unsigned char)((c >> k & 255) - (u >> k & 255));
		}
	}
	Out o = { 0 };
	deflate(&o, raw, row * (size_t)h);
	free(raw);

	char tmp[1100];
	bool ok = !o.bad && (size_t)snprintf(tmp, sizeof tmp, "%s.%ld.tmp", path, (long)getpid()) < sizeof tmp;
	FILE *f = ok ? fopen(tmp, "wbe") : NULL;
	if (f) {
		unsigned char hd[13] = { 0 };
		be32(hd, (uint32_t)w);
		be32(hd + 4, (uint32_t)h);
		hd[8] = 8; hd[9] = 2;
		ok = fwrite("\x89PNG\r\n\x1a\n", 1, 8, f) == 8 && chunk(f, "IHDR", hd, 13) && chunk(f, "IDAT", o.b, o.n) && chunk(f, "IEND", hd, 0);
		if (fclose(f)) ok = false;
		if (!ok || rename(tmp, path)) { unlink(tmp); ok = false; }
	} else ok = false;
	free(o.b);
	return ok;
}
