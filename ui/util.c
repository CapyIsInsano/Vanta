/* vanta-ui: colors, battery, images, processes. See ui.h */
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "ui_priv.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO_LOCALE
#include "stb_image.h"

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

/* recorta en círculo: alfa con antialiasing (4x4 muestras por píxel en el
 * borde), premultiplicado como lo espera pixman */
static void
round_mask(pixman_image_t *img)
{
	int w = pixman_image_get_width(img), h = pixman_image_get_height(img);
	int stride = pixman_image_get_stride(img) / 4;
	uint32_t *px = pixman_image_get_data(img);
	double cx = w / 2.0, cy = h / 2.0, r = (w < h ? w : h) / 2.0;
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			int in = 0;
			for (int sy = 0; sy < 4; sy++)
				for (int sx = 0; sx < 4; sx++) {
					double dx = x + (sx + 0.5) / 4 - cx, dy = y + (sy + 0.5) / 4 - cy;
					in += dx * dx + dy * dy <= r * r;
				}
			if (in == 16) continue;
			uint32_t c = px[y * stride + x];
			uint32_t a = (c >> 24) * in / 16, rr = ((c >> 16) & 0xff) * in / 16,
				 g = ((c >> 8) & 0xff) * in / 16, b = (c & 0xff) * in / 16;
			px[y * stride + x] = a << 24 | rr << 16 | g << 8 | b;
		}
}

void
ui_face_dir(char *out, size_t cap)
{
	snprintf(out, cap, "%s", conf_path());
	char *sl = strrchr(out, '/');
	if (sl) snprintf(sl + 1, cap - (sl + 1 - out), "face");
}

void
ui_face_path(char *out, size_t cap)
{
	char dir[512], best[256] = "";
	ui_face_dir(dir, sizeof dir);
	DIR *d = opendir(dir);
	struct dirent *e;
	while (d && (e = readdir(d))) {
		const char *x = strrchr(e->d_name, '.');
		if (e->d_name[0] == '.' || !x) continue;
		if (strcasecmp(x, ".png") && strcasecmp(x, ".jpg") && strcasecmp(x, ".jpeg")) continue;
		if (!*best || strcmp(e->d_name, best) < 0) snprintf(best, sizeof best, "%s", e->d_name);
	}
	if (d) closedir(d);
	const char *home = getenv("HOME");
	if (*best) snprintf(out, cap, "%s/%s", dir, best);
	else snprintf(out, cap, "%s/.face", home ? home : "");
}

pixman_image_t *
ui_load_face(const char *path, int px)
{
	pixman_image_t *img = access(path, R_OK) ? NULL : ui_load_image(path, px, px);
	if (img) round_mask(img);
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
int
ui_spawn_pump(void)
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
ui_spawn_flush(void)
{
	for (size_t i = 0; i < sizeof last / sizeof *last; i++)
		if (*last[i].next) { ui_spawn(last[i].next); *last[i].next = 0; }
}

void
ui_spawn_last(int slot, const char *cmd)
{
	snprintf(last[slot].next, sizeof last[slot].next, "%s", cmd);
	ui_spawn_pump();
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
