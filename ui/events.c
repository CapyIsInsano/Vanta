/* Eventos del calendario. Ver events.h */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include "events.h"

const char *const ev_icons[EV_ICONS][2] = {
	{ "estrella", "\U000F04CE" }, { "pastel", "\U000F00EB" }, { "regalo", "\U000F0E44" }, { "corazon", "\U000F02D1" },
	{ "avion", "\U000F001D" }, { "libro", "\U000F00BA" }, { "trabajo", "\U000F00D6" }, { "dinero", "\U000F0114" },
	{ "doctor", "\U000F04D9" }, { "musica", "\U000F075A" }, { "juego", "\U000F0297" }, { "deporte", "\U000F01E6" },
	{ "casa", "\U000F02DC" }, { "auto", "\U000F010B" }, { "comida", "\U000F025A" }, { "telefono", "\U000F03F2" },
	{ "fiesta", "\U000F1056" }, { "bandera", "\U000F023B" }, { "arbol", "\U000F0405" }, { "computadora", "\U000F0322" },
};

const char *
ev_glyph(const char *icon)
{
	for (int i = 0; i < EV_ICONS; i++)
		if (!strcmp(icon, ev_icons[i][0])) return ev_icons[i][1];
	return icon;
}

/* ------------------------------------------------------------------ */
/* fechas                                                              */

static bool
leap(int y)
{
	return y % 4 == 0 && (y % 100 != 0 || y % 400 == 0);
}

int
ev_month_len(int y, int m)
{
	static const int len[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	return m < 1 || m > 12 ? 0 : len[m - 1] + (m == 2 && leap(y));
}

/* calendario gregoriano sin mktime: ni husos ni cambios de horario */
int
ev_days(int date)
{
	int y = date / 10000, m = date / 100 % 100, d = date % 100;
	y -= m <= 2;
	int era = y / 400, yoe = y - era * 400;
	int doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
	return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

int
ev_date(int days)
{
	int z = days + 719468, era = z / 146097, doe = z - era * 146097;
	int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	int doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	int mp = (5 * doy + 2) / 153, d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9;
	return (yoe + era * 400 + (m <= 2)) * 10000 + m * 100 + d;
}

int
ev_next(const Event *e, int from)
{
	if (from < e->date) from = e->date;
	int y = from / 10000, m = from / 100 % 100, sm = e->date / 100 % 100, sd = e->date % 100;
	switch (e->repeat) {
	case EV_WEEK: {
		int f = ev_days(from);
		return ev_date(f + (7 - (f - ev_days(e->date)) % 7) % 7);
	}
	case EV_MONTH:	/* el 29, 30 y 31 solo en los meses que lo tienen */
		for (int i = 0; i < 14; i++) {
			int c = y * 10000 + m * 100 + sd;
			if (sd <= ev_month_len(y, m) && c >= from) return c;
			if (++m > 12) { m = 1; y++; }
		}
		return 0;
	case EV_YEAR:	/* el 29 de febrero cae en 28 los años que no son bisiestos */
		for (int i = 0; i < 2; i++, y++) {
			int c = y * 10000 + sm * 100 + (sm == 2 && sd == 29 && !leap(y) ? 28 : sd);
			if (c >= from) return c;
		}
		return 0;
	default:
		return e->date >= from ? e->date : 0;
	}
}

/* cómputo gregoriano (Meeus/Jones/Butcher) */
int
ev_easter(int y)
{
	int a = y % 19, b = y / 100, c = y % 100;
	int h = (19 * a + b - b / 4 - (b - (b + 8) / 25 + 1) / 3 + 15) % 30;
	int l = (32 + 2 * (b % 4) + 2 * (c / 4) - h - c % 4) % 7;
	int n = h + l - 7 * ((a + 11 * h + 22 * l) / 451) + 114;
	return y * 10000 + n / 31 * 100 + n % 31 + 1;
}

/* ------------------------------------------------------------------ */
/* texto                                                               */

/* bytes del carácter UTF-8 que empieza en s; 0 = roto. *cp = su código */
static int
utf8_len(const unsigned char *s, uint32_t *cp)
{
	int n = *s < 0x80 ? 1 : (*s & 0xe0) == 0xc0 ? 2 : (*s & 0xf0) == 0xe0 ? 3 : (*s & 0xf8) == 0xf0 ? 4 : 0;
	if (!n) return 0;
	uint32_t c = n == 1 ? *s : *s & (0x7f >> n);
	for (int i = 1; i < n; i++) {
		if ((s[i] & 0xc0) != 0x80) return 0;
		c = c << 6 | (s[i] & 0x3f);
	}
	static const uint32_t min[] = { 0, 0, 0x80, 0x800, 0x10000 };
	if (c < min[n] || c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff)) return 0;
	*cp = c;
	return n;
}

static bool
control(uint32_t c)
{
	return c < 0x20 || (c >= 0x7f && c < 0xa0) || c == 0x2028 || c == 0x2029;
}

bool
ev_clean(char *out, size_t cap, const char *title)
{
	const unsigned char *s = (const unsigned char *)title;
	size_t o = 0;
	while (*s) {
		uint32_t c;
		int n = utf8_len(s, &c);
		if (!n) { s++; continue; }
		bool space = control(c) || c == ' ';
		if (space && !o) { s += n; continue; }
		size_t w = space ? 1 : (size_t)n;
		if (o + w >= cap) break;
		if (space) out[o] = ' ';
		else memcpy(out + o, s, w);
		o += w;
		s += n;
	}
	while (o && out[o - 1] == ' ') o--;
	out[o] = 0;
	return o > 0;
}

/* siguiente campo separado por espacios; false = no hay o no cabe */
static bool
field(const char **p, char *out, size_t cap)
{
	const char *s = *p + strspn(*p, " \t");
	size_t n = strcspn(s, " \t");
	if (!n || n >= cap) return false;
	memcpy(out, s, n);
	out[n] = 0;
	*p = s + n;
	return true;
}

static const char *const repeats[] = { "una", "semana", "mes", "año" };

bool
ev_parse(const char *line, Event *e)
{
	size_t len = strlen(line);
	if (len >= EV_LINE) return false;
	for (const unsigned char *s = (const unsigned char *)line; *s; ) {
		uint32_t c;
		int n = utf8_len(s, &c);
		if (!n || (control(c) && c != '\t')) return false;
		s += n;
	}
	const char *p = line;
	char date[11], rep[8], color[7];
	*e = (Event){ 0 };
	if (p[strspn(p, " \t")] == '#') return false;
	if (!field(&p, date, sizeof date) || !field(&p, rep, sizeof rep)
	    || !field(&p, e->icon, sizeof e->icon) || !field(&p, color, sizeof color)) return false;
	if (strlen(date) != 10) return false;
	for (int i = 0; i < 10; i++)
		if (i == 4 || i == 7 ? date[i] != '-' : date[i] < '0' || date[i] > '9') return false;
	int y = atoi(date), m = atoi(date + 5), d = atoi(date + 8);
	if (y < 1900 || y > 2200 || d < 1 || d > ev_month_len(y, m)) return false;
	e->date = y * 10000 + m * 100 + d;

	e->repeat = -1;
	for (int i = 0; i < 4; i++) if (!strcmp(rep, repeats[i])) e->repeat = i;
	if (!strcmp(rep, "anual") || !strcmp(rep, "ano")) e->repeat = EV_YEAR;
	if (e->repeat < 0) return false;

	if (strcmp(color, "tema")) {
		if (strlen(color) != 6 || strspn(color, "0123456789abcdefABCDEF") != 6) return false;
		e->color = (uint32_t)strtoul(color, NULL, 16) << 8 | 0xff;
	}
	if (!ev_clean(e->title, sizeof e->title, p)) return false;
	memcpy(e->line, line, len + 1);
	return true;
}

bool
ev_format(char *out, size_t cap, const Event *e)
{
	if (e->repeat < 0 || e->repeat > EV_YEAR || !*e->icon || strpbrk(e->icon, " \t\r\n")) return false;
	char color[8] = "tema", title[EV_LINE];
	if (e->color) snprintf(color, sizeof color, "%06x", (unsigned)(e->color >> 8));
	if (!ev_clean(title, sizeof title, e->title)) return false;
	int n = snprintf(out, cap, "%04d-%02d-%02d %s %s %s %s", e->date / 10000, e->date / 100 % 100, e->date % 100,
			 repeats[e->repeat], e->icon, color, title);
	Event check;
	return n > 0 && (size_t)n < cap && n < EV_LINE && ev_parse(out, &check);
}

/* ------------------------------------------------------------------ */
/* archivo                                                             */

#define BOM "\xef\xbb\xbf"

/* largo de la línea sin su salto */
static size_t
body(const char *l, size_t n)
{
	if (n && l[n - 1] == '\n') n--;
	if (n && l[n - 1] == '\r') n--;
	return n;
}

int
ev_load(const char *path, Event *out, int max)
{
	struct stat st;
	if (stat(path, &st)) return errno == ENOENT ? 0 : -1;
	if (!S_ISREG(st.st_mode)) return -1;	/* un fifo colgaría la ventana */
	FILE *f = fopen(path, "r");
	if (!f) return -1;
	char *line = NULL;
	size_t cap = 0;
	ssize_t len;
	int n = 0;
	for (bool first = true; n < max && (len = getline(&line, &cap, f)) >= 0; first = false) {
		size_t l = body(line, (size_t)len);
		line[l] = 0;
		if (strlen(line) != l) continue;	/* bytes nulos */
		const char *s = first && !strncmp(line, BOM, 3) ? line + 3 : line;
		if (ev_parse(s, &out[n])) n++;
	}
	bool bad = ferror(f);
	free(line);
	fclose(f);
	return bad ? -1 : n;
}

static void
make_dirs(const char *path)
{
	char d[PATH_MAX];
	snprintf(d, sizeof d, "%s", path);
	for (char *s = d + 1; (s = strchr(s, '/')); s++) {
		*s = 0;
		mkdir(d, 0755);		/* si ya está o no se puede, se verá al abrir */
		*s = '/';
	}
}

/* copia in a out cambiando o quitando old, o añadiendo line al final */
static int
rewrite(FILE *in, FILE *out, const char *old, const char *line)
{
	char *l = NULL;
	size_t cap = 0;
	ssize_t len;
	bool found = false, open_end = false;
	for (bool first = true; in && (len = getline(&l, &cap, in)) >= 0; first = false) {
		size_t all = (size_t)len, b = body(l, all);
		size_t skip = first && b >= 3 && !memcmp(l, BOM, 3) ? 3 : 0;
		if (old && !found && b - skip == strlen(old) && !memcmp(l + skip, old, b - skip)) {
			found = true;
			fwrite(l, 1, skip, out);
			if (line) {
				fputs(line, out);
				fwrite(l + b, 1, all - b, out);	/* su mismo salto */
				open_end = all == b;
			}
			continue;
		}
		fwrite(l, 1, all, out);
		open_end = l[all - 1] != '\n';
	}
	free(l);
	if (in && (ferror(in) || !feof(in))) return -1;
	if (old) return found ? 0 : EV_GONE;
	if (open_end) fputc('\n', out);		/* la última venía sin salto */
	if (!in) fputs("# Eventos de Vanta, uno por línea:\n# AAAA-MM-DD  una|semana|mes|año  icono  RRGGBB|tema  Título\n", out);
	fprintf(out, "%s\n", line);
	return 0;
}

int
ev_save(const char *path, const char *old, const char *line)
{
	if (!old && !line) return 0;
	char real[PATH_MAX], tmp[PATH_MAX + 32], dir[PATH_MAX];
	make_dirs(path);
	/* si es un enlace (dotfiles) se escribe el archivo de verdad y el enlace queda */
	if (!realpath(path, real)) {
		struct stat ls;
		if (errno != ENOENT) return -1;
		if (!lstat(path, &ls)) { errno = ENOENT; return -1; }	/* enlace roto */
		snprintf(real, sizeof real, "%s", path);
	}
	snprintf(dir, sizeof dir, "%s", real);
	char *slash = strrchr(dir, '/');
	if (slash) slash[slash == dir] = 0;
	else strcpy(dir, ".");
	int lock = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	while (lock >= 0 && flock(lock, LOCK_EX) && errno == EINTR);

	int rc = -1, err = 0;
	FILE *in = NULL, *out = NULL;
	struct stat st;
	bool exists = !stat(real, &st);
	*tmp = 0;
	if (exists) {
		if (!S_ISREG(st.st_mode)) { errno = EINVAL; goto end; }
		if (!(in = fopen(real, "r"))) goto end;	/* sin leerlo no se reemplaza */
	} else if (errno != ENOENT) goto end;
	else if (old) { rc = EV_GONE; goto end; }

	snprintf(tmp, sizeof tmp, "%s.XXXXXX", real);
	int fd = mkstemp(tmp);
	if (fd < 0) { *tmp = 0; goto end; }
	if (!(out = fdopen(fd, "w"))) { close(fd); goto end; }
	mode_t mask = umask(0);
	umask(mask);
	if (fchmod(fd, exists ? st.st_mode & 07777 : 0666 & ~mask)) goto end;
	rc = rewrite(in, out, old, line);
	if (!rc && (ferror(out) || fflush(out) || fsync(fileno(out)))) rc = -1;
end:
	err = errno;
	if (out && fclose(out) && !rc) { rc = -1; err = errno; }
	if (in) fclose(in);
	if (!rc && rename(tmp, real)) { rc = -1; err = errno; }
	if (rc && *tmp) unlink(tmp);
	if (!rc && lock >= 0) fsync(lock);
	if (lock >= 0) close(lock);
	errno = err;
	return rc;
}

/* ------------------------------------------------------------------ */
/* fechas incluidas                                                    */

bool
ev_mx(void)
{
	const char *names[] = { "LC_ALL", "LC_TIME", "LANG" };
	for (int i = 0; i < 3; i++) {
		const char *v = getenv(names[i]);
		if (!v || !*v) continue;
		const char *u = strchr(v, '_');
		return u && !strncmp(u + 1, "MX", 2) && (!u[3] || u[3] == '.' || u[3] == '@');
	}
	return false;
}

#define RED 0xe5484dff
#define ORANGE 0xf08c3aff
#define YELLOW 0xe5c04bff
#define GREEN 0x5fbf77ff
#define CYAN 0x3fb8c9ff
#define BLUE 0x5b8defff
#define VIOLET 0xa77bf3ff
#define PINK 0xec6fb0ff

typedef struct { int md; bool mx; const char *icon; uint32_t color; const char *title; } Fixed;

static const Fixed fixed[] = {
	{ 101, false, "fiesta", YELLOW, "Año Nuevo" },
	{ 106, false, "\U000F01A5", YELLOW, "Día de Reyes" },
	{ 214, false, "corazon", RED, "San Valentín" },
	{ 308, false, "\U000F029C", VIOLET, "Día de la Mujer" },
	{ 314, false, "\U000F03FF", CYAN, "Día de Pi" },
	{ 316, false, "\U000F019A", GREEN, "Cumpleaños de Richard Stallman" },	/* vaca: por el ñu de GNU */
	{ 422, false, "\U000F01E7", GREEN, "Día de la Tierra" },
	{ 501, false, "\U000F08EA", ORANGE, "Día del Trabajo" },
	{ 825, false, "\U000F033D", YELLOW, "Cumpleaños de Linux" },
	{ 1031, false, "\U000F02A0", ORANGE, "Halloween" },
	{ 1102, false, "\U000F068C", PINK, "Día de Muertos" },
	{ 1224, false, "\U000F05E2", YELLOW, "Nochebuena" },
	{ 1225, false, "arbol", GREEN, "Navidad" },
	{ 1228, false, "pastel", ORANGE, "Cumpleaños de Linus Torvalds" },
	{ 1231, false, "\U000F0876", VIOLET, "Nochevieja" },
	{ 205, true, "\U000F029B", BLUE, "Día de la Constitución" },
	{ 224, true, "bandera", GREEN, "Día de la Bandera" },
	{ 321, true, "\U000F0070", BLUE, "Natalicio de Benito Juárez" },
	{ 505, true, "\U000F04E5", ORANGE, "Batalla de Puebla" },
	{ 510, true, "\U000F024A", PINK, "Día de las Madres" },
	{ 915, true, "\U000F009A", RED, "Grito de Dolores" },
	{ 916, true, "bandera", GREEN, "Día de la Independencia" },
	{ 1120, true, "\U000F0240", RED, "Día de la Revolución" },
	{ 1212, true, "\U000F0144", PINK, "Virgen de Guadalupe" },
};

static void
add(Event *out, int *n, int max, int date, const char *icon, uint32_t color, const char *title)
{
	if (*n >= max) return;
	Event *e = &out[(*n)++];
	*e = (Event){ .date = date, .repeat = EV_ONCE, .color = color, .builtin = true };
	snprintf(e->icon, sizeof e->icon, "%s", icon);
	snprintf(e->title, sizeof e->title, "%s", title);
}

int
ev_builtins(int year, bool mx, Event *out, int max)
{
	int n = 0;
	for (size_t i = 0; i < sizeof fixed / sizeof *fixed; i++)
		if (mx || !fixed[i].mx)
			add(out, &n, max, year * 10000 + fixed[i].md, fixed[i].icon, fixed[i].color, fixed[i].title);
	add(out, &n, max, ev_date(ev_days(year * 10000 + 101) + 255), "\U000F0174", GREEN, "Día del Programador");
	int easter = ev_easter(year);
	add(out, &n, max, ev_date(ev_days(easter) - 2), "\U000F0953", VIOLET, "Viernes Santo");
	add(out, &n, max, easter, "\U000F0AB0", PINK, "Domingo de Pascua");
	return n;
}
