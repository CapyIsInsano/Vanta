/* Aplicaciones e iconos según las normas de freedesktop, solo lo necesario:
 * se lee al abrir y no queda nada corriendo ni se escribe caché de iconos. */
#include <dirent.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <unistd.h>

#include "apps.h"
#include "image.h"
#include "ui.h"

#define MAXBASE 24

static char *bases[MAXBASE];	/* XDG_DATA_HOME y XDG_DATA_DIRS, por prioridad */
static int nbases;

static void
add_base(const char *p, size_t n)
{
	while (n > 1 && p[n - 1] == '/') n--;
	if (!n || nbases == MAXBASE) return;
	for (int i = 0; i < nbases; i++) if (strlen(bases[i]) == n && !strncmp(bases[i], p, n)) return;
	char *s = strndup(p, n);
	if (s) bases[nbases++] = s;
}

static void
load_bases(void)
{
	if (nbases) return;
	const char *home = getenv("HOME"), *dh = getenv("XDG_DATA_HOME"), *dd = getenv("XDG_DATA_DIRS");
	char p[1024];
	if (!home) home = "/";
	if (dh && *dh) snprintf(p, sizeof p, "%s", dh);
	else snprintf(p, sizeof p, "%s/.local/share", home);
	add_base(p, strlen(p));
	for (const char *d = dd && *dd ? dd : "/usr/local/share:/usr/share"; *d; d += strcspn(d, ":"), d += *d == ':')
		add_base(d, strcspn(d, ":"));
	/* flatpak, aunque la sesión no haya cargado su profile.d */
	snprintf(p, sizeof p, "%s/.local/share/flatpak/exports/share", home);
	add_base(p, strlen(p));
	add_base("/var/lib/flatpak/exports/share", 30);
}

/* ------------------------------------------------------------------ */
/* .desktop                                                            */

static App *apps;
static int napps, capps;
static char **seen;
static int nseen, cseen;
static char lang[2][32];	/* "es_MX", "es" */

/* \s \n \t \\ del formato; las listas usan \; */
static char *
unescape(const char *v)
{
	char *out = malloc(strlen(v) + 1), *o = out;
	if (!out) return NULL;
	for (; *v; v++) {
		if (*v != '\\' || !v[1]) { *o++ = *v; continue; }
		v++;
		*o++ = *v == 's' ? ' ' : *v == 'n' ? '\n' : *v == 't' ? '\t' : *v == 'r' ? '\r' : *v;
		if (!strchr("sntr\\;", *v)) { o[-1] = '\\'; *o++ = *v; }
	}
	*o = 0;
	/* "\\x" ocupa lo mismo que en el original: nunca se sale */
	return out;
}

static void
keep(char **dst, const char *v)
{
	char *n = unescape(v);
	if (n) { free(*dst); *dst = n; }
}

/* 0 = no es la clave; 1 = sin idioma, 2 = "es", 3 = "es_MX" */
static int
localized(const char *line, size_t klen, const char *key)
{
	size_t n = strlen(key);
	if (klen < n || strncmp(line, key, n)) return 0;
	if (klen == n) return 1;
	if (line[n] != '[' || line[klen - 1] != ']') return 0;
	size_t l = klen - n - 2;
	for (int i = 0; i < 2; i++)
		if (*lang[i] && strlen(lang[i]) == l && !strncmp(line + n + 1, lang[i], l)) return 3 - i;
	return 0;
}

static bool
in_desktop(const char *list)
{
	const char *cur = getenv("XDG_CURRENT_DESKTOP");
	if (!cur || !*cur) cur = "dwl";
	for (const char *c = cur; *c; c += strcspn(c, ":"), c += *c == ':') {
		size_t n = strcspn(c, ":");
		for (const char *l = list; *l; l += strcspn(l, ";"), l += *l == ';')
			if (strcspn(l, ";") == n && !strncasecmp(l, c, n)) return true;
	}
	return false;
}

static bool
in_path(const char *bin)
{
	if (strchr(bin, '/')) return !access(bin, X_OK);
	const char *p = getenv("PATH");
	char f[1024];
	for (p = p ? p : "/usr/bin:/bin"; *p; p += strcspn(p, ":"), p += *p == ':') {
		snprintf(f, sizeof f, "%.*s/%s", (int)strcspn(p, ":"), p, bin);
		if (!access(f, X_OK)) return true;
	}
	return false;
}

static void
free_app(App *a)
{
	free(a->id); free(a->name); free(a->generic); free(a->keywords); free(a->exec); free(a->icon); free(a->dir);
}

static void
read_desktop(const char *path, const char *id)
{
	/* el primero que aparece gana, también si es para esconder al de abajo */
	for (int i = 0; i < nseen; i++) if (!strcmp(seen[i], id)) return;
	FILE *f = fopen(path, "r");
	if (!f) return;
	if (nseen == cseen) {
		char **s = realloc(seen, (size_t)(cseen + 256) * sizeof *seen);
		if (!s) { fclose(f); return; }
		seen = s;
		cseen += 256;
	}
	App a = { 0 };
	char *line = NULL;
	size_t cap = 0;
	ssize_t n;
	bool group = false, hide = false, app = false;
	int rn = 0, rg = 0, rk = 0, r;
	if ((seen[nseen] = strdup(id))) nseen++;
	while ((n = getline(&line, &cap, f)) > 0) {
		while (n && strchr("\r\n \t", line[n - 1])) line[--n] = 0;
		if (*line == '[') {
			if (group) break;	/* lo que sigue son acciones */
			group = !strcmp(line, "[Desktop Entry]");
			continue;
		}
		char *eq = group && *line != '#' ? strchr(line, '=') : NULL;
		if (!eq) continue;
		size_t k = (size_t)(eq - line);
		char *v = eq + 1;
		while (k && line[k - 1] == ' ') k--;
		while (*v == ' ') v++;
#define IS(s) (k == sizeof s - 1 && !strncmp(line, s, k))
		if ((r = localized(line, k, "Name"))) { if (r > rn) { keep(&a.name, v); rn = r; } }
		else if ((r = localized(line, k, "GenericName"))) { if (r > rg) { keep(&a.generic, v); rg = r; } }
		else if ((r = localized(line, k, "Keywords"))) { if (r > rk) { keep(&a.keywords, v); rk = r; } }
		else if (IS("Exec")) keep(&a.exec, v);
		else if (IS("Icon")) keep(&a.icon, v);
		else if (IS("Path")) keep(&a.dir, v);
		else if (IS("Type")) app = !strcmp(v, "Application");
		else if (IS("Terminal")) a.term = !strcmp(v, "true");
		else if (IS("NoDisplay") || IS("Hidden")) hide |= !strcmp(v, "true");
		else if (IS("OnlyShowIn")) hide |= !in_desktop(v);
		else if (IS("NotShowIn")) hide |= in_desktop(v);
		else if (IS("TryExec")) hide |= *v && !in_path(v);
#undef IS
	}
	free(line);
	fclose(f);
	if (!app || hide || !a.name || !*a.name || !a.exec || !*a.exec || !(a.id = strdup(id))) { free_app(&a); return; }
	if (napps == capps) {
		App *t = realloc(apps, (size_t)(capps + 128) * sizeof *apps);
		if (!t) { free_app(&a); return; }
		apps = t;
		capps += 128;
	}
	apps[napps++] = a;
}

static void
scan(const char *dir, const char *prefix, int depth)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	while (d && (e = readdir(d))) {
		if (*e->d_name == '.') continue;
		char p[2048], id[1024];
		snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
		snprintf(id, sizeof id, "%s%s", prefix, e->d_name);
		size_t l = strlen(e->d_name);
		if (l > 8 && !strcmp(e->d_name + l - 8, ".desktop")) { read_desktop(p, id); continue; }
		struct stat st;
		if (depth < 4 && (e->d_type == DT_DIR || ((e->d_type == DT_LNK || e->d_type == DT_UNKNOWN) && !stat(p, &st) && S_ISDIR(st.st_mode)))) {
			strncat(id, "-", sizeof id - strlen(id) - 1);
			scan(p, id, depth + 1);
		}
	}
	if (d) closedir(d);
}

static void
cache_path(char *out, size_t cap, const char *file)
{
	const char *c = getenv("XDG_CACHE_HOME"), *h = getenv("HOME");
	if (c && *c) snprintf(out, cap, "%s/%s", c, file);
	else snprintf(out, cap, "%s/.cache/%s", h ? h : "", file);
}

/* "id|usos" por línea; el de fuzzel tiene el mismo formato y sirve de arranque */
static void
load_uses(void)
{
	char p[1024], l[1024];
	cache_path(p, sizeof p, "vanta/launcher");
	FILE *f = fopen(p, "r");
	if (!f) { cache_path(p, sizeof p, "fuzzel"); f = fopen(p, "r"); }
	while (f && fgets(l, sizeof l, f)) {
		char *bar = strrchr(l, '|');
		if (!bar) continue;
		*bar = 0;
		size_t n = strlen(l);
		for (int i = 0; i < napps; i++) {
			if (strncmp(apps[i].id, l, n) || (apps[i].id[n] && strcmp(apps[i].id + n, ".desktop"))) continue;
			apps[i].uses = MAX(0, MIN(atoi(bar + 1), 1000000));
			break;
		}
	}
	if (f) fclose(f);
}

void
apps_used(const App *a)
{
	char dir[1024], p[1100], t[1128];
	cache_path(dir, sizeof dir, "");
	mkdir(dir, 0700);
	cache_path(dir, sizeof dir, "vanta");
	mkdir(dir, 0755);
	snprintf(p, sizeof p, "%s/launcher", dir);
	snprintf(t, sizeof t, "%s.new.%ld", p, (long)getpid());	/* dos a la vez no comparten temporal */
	FILE *f = fopen(t, "w");
	if (!f) return;
	for (int i = 0; i < napps; i++) {
		int u = apps[i].uses + (&apps[i] == a);
		if (u) fprintf(f, "%s|%d\n", apps[i].id, u);
	}
	if (fclose(f) || rename(t, p)) unlink(t);
}

int
apps_load(App **out)
{
	const char *l = getenv("LC_ALL");
	if (!l || !*l) l = getenv("LC_MESSAGES");
	if (!l || !*l) l = getenv("LANG");
	if (l && *l && strcmp(l, "C") && strcmp(l, "POSIX")) {
		snprintf(lang[0], sizeof lang[0], "%.*s", (int)strcspn(l, ".@"), l);
		snprintf(lang[1], sizeof lang[1], "%.*s", (int)strcspn(l, "_.@"), l);
	}
	load_bases();
	for (int i = 0; i < nbases; i++) {
		char p[1100];
		snprintf(p, sizeof p, "%s/applications", bases[i]);
		scan(p, "", 0);
	}
	load_uses();
	*out = apps;
	return napps;
}

/* texto que crece */
typedef struct { char *s; size_t n, cap; } Str;

static void
add(Str *b, const char *s, size_t n)
{
	if (b->n + n + 1 > b->cap) {
		size_t c = (b->n + n + 1) * 2 + 64;
		char *t = realloc(b->s, c);
		if (!t) return;
		b->s = t;
		b->cap = c;
	}
	memcpy(b->s + b->n, s, n);
	b->s[b->n += n] = 0;
}

/* entre comillas simples para sh */
static void
quoted(Str *b, const char *s)
{
	add(b, "'", 1);
	for (; *s; s++) if (*s == '\'') add(b, "'\\''", 4); else add(b, s, 1);
	add(b, "'", 1);
}

/* Exec: comillas dobles con \ y códigos %; sin archivos que pasar, %f %u se van */
char *
app_command(const App *a)
{
	Str b = { 0 };
	if (a->dir && *a->dir) { add(&b, "cd ", 3); quoted(&b, a->dir); add(&b, " 2>/dev/null; ", 14); }
	add(&b, "exec ", 5);
	if (a->term) add(&b, "vanta-open terminal -e ", 23);
	const char *p = a->exec;
	int args = 0;
	while (*p) {
		while (*p == ' ' || *p == '\t') p++;
		if (!*p) break;
		Str w = { 0 };
		bool q = false, any = false, icon = false;
		add(&w, "", 0);
		for (; *p && (q || (*p != ' ' && *p != '\t')); p++) {
			if (*p == '"') { q = !q; any = true; }
			else if (q && *p == '\\' && p[1]) { add(&w, ++p, 1); any = true; }
			else if (*p == '%' && p[1]) {
				p++;
				if (*p == '%') { add(&w, "%", 1); any = true; }
				else if (*p == 'c') { add(&w, a->name, strlen(a->name)); any = true; }
				else if (*p == 'i') icon = true;
			}
			else { add(&w, p, 1); any = true; }
		}
		if (icon && a->icon && *a->icon) { add(&b, "--icon ", 7); quoted(&b, a->icon); add(&b, " ", 1); }
		if (any && w.s) { quoted(&b, w.s); add(&b, " ", 1); args++; }
		free(w.s);
	}
	if (!args) { free(b.s); return NULL; }
	return b.s;
}

/* ------------------------------------------------------------------ */
/* iconos                                                              */

typedef struct { char *path; int off; } IconDir;	/* off = qué tan lejos queda del tamaño pedido */
typedef struct { char *name; IconDir *dirs; int n; } IconTheme;

static IconTheme themes[12];	/* en orden de búsqueda; hicolor al final */
static int nthemes, want;

static int
by_off(const void *a, const void *b)
{
	const IconDir *x = a, *y = b;
	return x->off != y->off ? x->off - y->off : strcmp(x->path, y->path);
}

static void
theme_add(const char *name, int depth)
{
	if (!*name || strchr(name, '/') || nthemes == (int)(sizeof themes / sizeof *themes) || depth > 6) return;
	for (int i = 0; i < nthemes; i++) if (!strcmp(themes[i].name, name)) return;

	/* carpetas donde vive el tema (puede estar repartido) */
	char roots[MAXBASE + 1][1200];
	int nr = 0;
	const char *home = getenv("HOME");
	FILE *f = NULL;
	char p[2400];
	for (int i = -1; i < nbases; i++) {
		if (i < 0) snprintf(roots[nr], sizeof roots[nr], "%s/.icons/%s", home ? home : "", name);
		else snprintf(roots[nr], sizeof roots[nr], "%s/icons/%s", bases[i], name);
		if (access(roots[nr], X_OK)) continue;
		if (!f) { snprintf(p, sizeof p, "%s/index.theme", roots[nr]); f = fopen(p, "r"); }
		nr++;
	}
	if (!f) return;
	IconTheme *t = &themes[nthemes++];
	*t = (IconTheme){ .name = strdup(name) };
	if (!t->name) { nthemes--; fclose(f); return; }

	char *line = NULL, sec[512] = "", inherits[512] = "";
	size_t cap = 0;
	int size = 0, min = 0, max = 0, scale = 1, thr = 2, ndir = 0;
	char type = 't';
	bool symbolic = false;
	for (;;) {
		ssize_t n = getline(&line, &cap, f);
		while (n > 0 && strchr("\r\n ", line[n - 1])) line[--n] = 0;
		if (n < 0 || *line == '[') {
			if (*sec && size > 0 && scale == 1 && !symbolic) {
				int lo = type == 's' ? (min ? min : size) : type == 'f' ? size : size - thr;
				int hi = type == 's' ? (max ? max : size) : type == 'f' ? size : size + thr;
				/* achicar se ve mejor que agrandar */
				int off = want < lo ? lo - want : want > hi ? (want - hi) * 8 : 0;
				for (int i = 0; i < nr; i++) {
					snprintf(p, sizeof p, "%s/%s", roots[i], sec);
					if (access(p, X_OK)) continue;
					if (t->n == ndir) {
						IconDir *d = realloc(t->dirs, (size_t)(ndir + 64) * sizeof *d);
						if (!d) continue;
						t->dirs = d;
						ndir += 64;
					}
					bool app = strstr(sec, "apps") != NULL;
					if ((t->dirs[t->n].path = strdup(p))) t->dirs[t->n++].off = off * 2 + !app;
				}
			}
			if (n < 0) break;
			size = min = max = 0; scale = 1; thr = 2; type = 't';
			snprintf(sec, sizeof sec, "%.*s", (int)strcspn(line + 1, "]"), line + 1);
			symbolic = strstr(sec, "symbolic") != NULL;
			if (!strcmp(sec, "Icon Theme")) *sec = 0;
			continue;
		}
		char *v = strchr(line, '=');
		if (!v) continue;
		*v++ = 0;
		if (!strcmp(line, "Inherits") && !*inherits) snprintf(inherits, sizeof inherits, "%s", v);
		else if (!strcmp(line, "Size")) size = atoi(v);
		else if (!strcmp(line, "MinSize")) min = atoi(v);
		else if (!strcmp(line, "MaxSize")) max = atoi(v);
		else if (!strcmp(line, "Scale")) scale = atoi(v);
		else if (!strcmp(line, "Threshold")) thr = atoi(v);
		else if (!strcmp(line, "Type")) type = *v == 'S' ? 's' : *v == 'F' ? 'f' : 't';
	}
	free(line);
	fclose(f);
	if (t->n) qsort(t->dirs, (size_t)t->n, sizeof *t->dirs, by_off);
	/* la madre directa primero */
	for (const char *s = inherits; *s; s += strcspn(s, ","), s += *s == ',') {
		char one[256];
		s += strspn(s, " ");
		snprintf(one, sizeof one, "%.*s", (int)strcspn(s, ", "), s);
		if (strcmp(one, "hicolor")) theme_add(one, depth + 1);
	}
}

static void
load_themes(int px)
{
	want = px;
	load_bases();
	const char *t = conf_get("ICON_THEME", "");
	char l[512], name[256] = "";
	if (t && *t) snprintf(name, sizeof name, "%s", t);
	const char *c = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
	for (int v = 3; v <= 4 && !*name; v++) {
		if (c && *c) snprintf(l, sizeof l, "%s/gtk-%d.0/settings.ini", c, v);
		else snprintf(l, sizeof l, "%s/.config/gtk-%d.0/settings.ini", h ? h : "", v);
		FILE *f = fopen(l, "r");
		while (f && fgets(l, sizeof l, f)) {
			if (strncmp(l, "gtk-icon-theme-name", 19) || !strchr(l, '=')) continue;
			char *s = strchr(l, '=') + 1;
			s += strspn(s, " \"");
			snprintf(name, sizeof name, "%.*s", (int)strcspn(s, "\"\r\n"), s);
		}
		if (f) fclose(f);
	}
	if (*name) theme_add(name, 0);
	theme_add("hicolor", 0);
	theme_add("Adwaita", 0);	/* por si el tema elegido no trae alguno */
}

static pixman_image_t *
try_dir(const char *dir, const char *name, int px)
{
	static const char *ext[] = { "svg", "png" };
	char p[2600];
	for (int i = 0; i < 2; i++) {
		snprintf(p, sizeof p, "%s/%s.%s", dir, name, ext[i]);
		if (access(p, R_OK)) continue;
		pixman_image_t *img = image_load(p, px);
		if (img) return img;
	}
	return NULL;
}

pixman_image_t *
icon_load(const char *icon, int px)
{
	if (!icon || !*icon) return NULL;
	if (*icon == '/') return image_load(icon, px);
	if (!nthemes) load_themes(px);
	char name[512];
	snprintf(name, sizeof name, "%s", icon);
	size_t l = strlen(name);
	if (l > 4 && (!strcmp(name + l - 4, ".png") || !strcmp(name + l - 4, ".svg") || !strcmp(name + l - 4, ".xpm"))) name[l - 4] = 0;
	pixman_image_t *img;
	for (int t = 0; t < nthemes; t++)
		for (int i = 0; i < themes[t].n; i++)
			if ((img = try_dir(themes[t].dirs[i].path, name, px))) return img;
	for (int i = 0; i < nbases; i++) {
		char p[1200];
		snprintf(p, sizeof p, "%s/pixmaps", bases[i]);
		if ((img = try_dir(p, name, px))) return img;
		snprintf(p, sizeof p, "%s/icons", bases[i]);
		if ((img = try_dir(p, name, px))) return img;
	}
	return NULL;
}

/* ------------------------------------------------------------------ */
/* del app_id de una ventana a su nombre e icono                       */

static bool
ends_ci(const char *s, const char *suf)
{
	size_t a = strlen(s), b = strlen(suf);
	return a >= b && !strcasecmp(s + a - b, suf);
}

static bool
read_entry(const char *path, char *name, char *icon, char *wm)
{
	FILE *f = fopen(path, "r");
	if (!f) return false;
	char line[512];
	bool in = false;
	*name = *icon = *wm = 0;
	while (fgets(line, sizeof line, f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (*line == '[') { if (in) break; in = !strcmp(line, "[Desktop Entry]"); continue; }
		if (!in) continue;
		if (!strncmp(line, "Name=", 5) && !*name) snprintf(name, 128, "%s", line + 5);
		else if (!strncmp(line, "Icon=", 5)) snprintf(icon, 256, "%s", line + 5);
		else if (!strncmp(line, "StartupWMClass=", 15)) snprintf(wm, 128, "%s", line + 15);
	}
	fclose(f);
	return *name;
}

bool
app_lookup(const char *id, char name[128], char icon[256])
{
	char path[1400], low[128], dotted[140], wm[128], base[600];
	size_t n = 0;
	load_bases();
	*name = *icon = 0;
	if (!*id || strchr(id, '/')) return false;
	for (; id[n] && n < sizeof low - 1; n++) low[n] = (char)(id[n] >= 'A' && id[n] <= 'Z' ? id[n] + 32 : id[n]);
	low[n] = 0;
	for (int d = 0; d < 2 * nbases; d++) {
		snprintf(path, sizeof path, "%s/applications/%s.desktop", bases[d / 2], d % 2 ? low : id);
		if (read_entry(path, name, icon, wm)) return true;
	}
	/* org.foo.Id.desktop, o quien diga StartupWMClass=id */
	snprintf(dotted, sizeof dotted, ".%.120s.desktop", id);
	for (int d = 0; d < nbases; d++) {
		snprintf(base, sizeof base, "%s/applications", bases[d]);
		DIR *dir = opendir(base);
		struct dirent *e;
		while (dir && (e = readdir(dir))) {
			if (!ends_ci(e->d_name, ".desktop")) continue;
			snprintf(path, sizeof path, "%s/%s", base, e->d_name);
			if (read_entry(path, name, icon, wm) && (ends_ci(e->d_name, dotted) || (*wm && !strcasecmp(wm, id)))) { closedir(dir); return true; }
		}
		if (dir) closedir(dir);
	}
	*name = *icon = 0;
	return false;
}
