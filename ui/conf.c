/* vanta-ui: ~/.config/vanta/vanta.conf. Same rules as bin/vanta-conf */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ui.h"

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

bool
ui_xmas(void)
{
	return !strcmp(conf_get("THEME", "vanta"), "navidad");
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
