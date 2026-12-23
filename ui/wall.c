/* vanta-wall: wallpaper picker (Mod+W). Thumbnails are cached in
 * ~/.cache/vanta/thumbs and generated one per loop turn, so the window
 * shows up instantly. Applying calls `vanta-wallpaper set`. */
#include <dirent.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "ui.h"

#define TW 208
#define TH 117
#define COLS 4
#define GAP 18
#define WIN_W (COLS * TW + (COLS - 1) * GAP + 2 * 32)
#define WIN_H 620
#define TOP 96

typedef struct {
	char *path, *name;
	time_t mtime;
	pixman_image_t *thumb;
	bool failed, video;
} Wall;

static bool
is_video_ext(const char *x)
{
	static const char *v[] = { ".mp4", ".webm", ".mkv", ".mov", ".avi", ".gif" };
	for (size_t i = 0; i < sizeof v / sizeof *v; i++) if (!strcasecmp(x, v[i])) return true;
	return false;
}

typedef struct {
	Wall *w;
	int n;
	int sel, scroll;	/* scroll in pixels */
	int mode;		/* 0 fill, 1 fit, 2 center */
	char dir[512], current[512], cache[512];
	char msg[128];
	bool trimmed;
} App;

static const char *modes[] = { "fill", "fit", "center" };
static const char *mode_names[] = { "Llenar", "Ajustar", "Centrar" };

static int
cmp(const void *a, const void *b)
{
	return strcasecmp(((const Wall *)a)->name, ((const Wall *)b)->name);
}

static void
expand(char *out, size_t cap, const char *in)
{
	const char *h = getenv("HOME");
	if (in[0] == '~' && h) snprintf(out, cap, "%s%s", h, in + 1);
	else if (!strncmp(in, "$HOME", 5) && h) snprintf(out, cap, "%s%s", h, in + 5);
	else snprintf(out, cap, "%s", in);
}

static void
scan(App *a)
{
	DIR *d = opendir(a->dir);
	if (!d) return;
	struct dirent *e;
	int cap = 0;
	while ((e = readdir(d))) {
		const char *x = strrchr(e->d_name, '.');
		if (!x || e->d_name[0] == '.') continue;
		bool vid = is_video_ext(x);
		if (!vid && strcasecmp(x, ".jpg") && strcasecmp(x, ".jpeg") && strcasecmp(x, ".png")) continue;
		if (a->n == cap) a->w = realloc(a->w, sizeof(Wall) * (cap = cap ? cap * 2 : 64));
		Wall *w = &a->w[a->n];
		memset(w, 0, sizeof *w);
		if (asprintf(&w->path, "%s/%s", a->dir, e->d_name) < 0) continue;
		w->name = strdup(e->d_name);
		w->video = vid;
		struct stat st;
		if (stat(w->path, &st) == 0) w->mtime = st.st_mtime;
		a->n++;
	}
	closedir(d);
	qsort(a->w, a->n, sizeof(Wall), cmp);
	for (int i = 0; i < a->n; i++)
		if (!strcmp(a->w[i].path, a->current)) a->sel = i;
}

static void
cache_name(App *a, Wall *w, char *out, size_t cap)
{
	uint64_t h = 1469598103934665603ULL;
	for (const char *c = w->path; *c; c++) h = (h ^ (unsigned char)*c) * 1099511628211ULL;
	snprintf(out, cap, "%s/%016llx-%lld.raw", a->cache, (unsigned long long)h, (long long)w->mtime);
}

static void
free_px(pixman_image_t *img, void *px)
{
	(void)img;
	free(px);
}

static pixman_image_t *
load_cached(const char *file)
{
	FILE *f = fopen(file, "rb");
	if (!f) return NULL;
	uint32_t hdr[3];
	pixman_image_t *img = NULL;
	if (fread(hdr, 4, 3, f) == 3 && hdr[0] == 0x31485456 && hdr[1] == TW && hdr[2] == TH) {
		uint32_t *px = malloc(TW * TH * 4);
		if (px && fread(px, 4, TW * TH, f) == TW * TH) {
			img = pixman_image_create_bits(PIXMAN_a8r8g8b8, TW, TH, px, TW * 4);
			pixman_image_set_destroy_function(img, free_px, px);
		} else free(px);
	}
	fclose(f);
	return img;
}

static void
save_cached(const char *file, pixman_image_t *img)
{
	char tmp[600];
	snprintf(tmp, sizeof tmp, "%s.tmp", file);
	FILE *f = fopen(tmp, "wb");
	if (!f) return;
	uint32_t hdr[3] = { 0x31485456, TW, TH };
	fwrite(hdr, 4, 3, f);
	fwrite(pixman_image_get_data(img), 4, TW * TH, f);
	fclose(f);
	rename(tmp, file);
}

/* one thumbnail per call; returns true while work remains */
static int
idle(Ui *ui, void *data)
{
	App *a = data;
	/* visible ones first */
	int first = (a->scroll / (TH + 40)) * COLS;
	for (int pass = 0; pass < 2; pass++)
		for (int i = pass ? 0 : first; i < a->n; i++) {
			Wall *w = &a->w[i];
			if (w->thumb || w->failed) continue;
			char file[600];
			cache_name(a, w, file, sizeof file);
			if (!(w->thumb = load_cached(file))) {
				const char *src = w->path;
				char still[600] = "";
				if (w->video) {
					/* a frame of the video (ffmpeg, cached by vanta-wallpaper) */
					char cmd[1400], q[1200];
					size_t o = 0;
					for (const char *c = w->path; *c && o < sizeof q - 5; c++) {
						if (*c == '\'') { memcpy(q + o, "'\\''", 4); o += 4; } else q[o++] = *c;
					}
					q[o] = 0;
					snprintf(cmd, sizeof cmd, "vanta-wallpaper still '%s' 2>/dev/null", q);
					if (ui_run_cmd(cmd, still, sizeof still) == 0) still[strcspn(still, "\n")] = 0;
					else *still = 0;
					src = still;
				}
				w->thumb = *src ? ui_load_image(src, TW, TH) : NULL;
				if (w->thumb) save_cached(file, w->thumb);
				else w->failed = true;
			}
			ui->dirty = true;
			return 0;
		}
	if (!a->trimmed) {
		malloc_trim(0);	/* hand the decoder's big buffers back to the kernel */
		a->trimmed = true;
	}
	return -1;
}

static void
apply(Ui *ui, App *a, int i)
{
	if (i < 0 || i >= a->n) return;
	char cmd[1200], q[1100];
	/* single-quote the path for sh */
	size_t o = 0;
	for (const char *c = a->w[i].path; *c && o < sizeof q - 5; c++) {
		if (*c == '\'') { memcpy(q + o, "'\\''", 4); o += 4; } else q[o++] = *c;
	}
	q[o] = 0;
	snprintf(cmd, sizeof cmd, "vanta-wallpaper set '%s' %s", q, modes[a->mode]);
	ui_spawn(cmd);
	snprintf(a->current, sizeof a->current, "%s", a->w[i].path);
	snprintf(a->msg, sizeof a->msg, "Aplicado: %s", a->w[i].name);
	ui->dirty = true;
}

static void
frame(Ui *ui, void *data)
{
	App *a = data;
	const Theme *t = &ui->th;
	int rows = (a->n + COLS - 1) / COLS;
	int view_h = ui->h - TOP - 20;
	int content_h = rows * (TH + 40);
	int max_scroll = content_h > view_h ? content_h - view_h : 0;

	/* keyboard */
	switch (ui->key) {
	case XKB_KEY_Escape: case XKB_KEY_q: ui_quit(ui); return;
	case XKB_KEY_Right: case XKB_KEY_l: a->sel = a->sel + 1 < a->n ? a->sel + 1 : a->sel; break;
	case XKB_KEY_Left: case XKB_KEY_h: a->sel = a->sel > 0 ? a->sel - 1 : 0; break;
	case XKB_KEY_Down: case XKB_KEY_j: a->sel = a->sel + COLS < a->n ? a->sel + COLS : a->sel; break;
	case XKB_KEY_Up: case XKB_KEY_k: a->sel = a->sel >= COLS ? a->sel - COLS : a->sel; break;
	case XKB_KEY_Return: case XKB_KEY_KP_Enter: case XKB_KEY_space: apply(ui, a, a->sel); break;
	case XKB_KEY_r: if (a->n) { a->sel = rand() % a->n; apply(ui, a, a->sel); } break;
	}
	if (ui->key >= XKB_KEY_Left && ui->key <= XKB_KEY_Down) {
		int row_y = (a->sel / COLS) * (TH + 40);
		if (row_y < a->scroll) a->scroll = row_y;
		if (row_y + TH + 40 > a->scroll + view_h) a->scroll = row_y + TH + 40 - view_h;
	}
	if (ui->scroll_px && ui->my > TOP) a->scroll += (int)(ui->scroll_px * 4);	/* 60 px per wheel notch, smooth on a touchpad */
	if (a->scroll > max_scroll) a->scroll = max_scroll;
	if (a->scroll < 0) a->scroll = 0;

	/* header */
	ui_text(ui, ui->font_icon, 32, 30, "\U000f0e09", t->accent, 0);
	ui_text(ui, ui->font_big, 62, 26, "Fondos de pantalla", t->fg, 0);
	char sub[600];
	snprintf(sub, sizeof sub, "%s  ·  %d fondos", a->dir, a->n);
	ui_text(ui, ui->font_small, 62, 56, *a->msg ? a->msg : sub, t->dim, 420);

	if (ui_choice(ui, R(ui->w - 32 - 330, 28, 230, 36), mode_names, 3, &a->mode))
		conf_set("WALL_MODE", modes[a->mode]);
	if (ui_button(ui, R(ui->w - 32 - 88, 31, 88, 30), "Aleatorio", false) && a->n) {
		a->sel = rand() % a->n;
		apply(ui, a, a->sel);
	}

	/* grid */
	Rect view = R(0, TOP, ui->w, view_h);
	ui_clip(ui, &view);
	if (!a->n)
		ui_text_in(ui, ui->font, view, "No hay imágenes ni videos. Cambia WALL_DIR en ~/.config/vanta/vanta.conf", t->dim, 0);
	for (int i = 0; i < a->n; i++) {
		int cx = 32 + (i % COLS) * (TW + GAP);
		int cy = TOP + (i / COLS) * (TH + 40) - a->scroll;
		if (cy + TH + 40 < TOP || cy > ui->h) continue;
		Rect r = R(cx, cy, TW, TH);
		Wall *w = &a->w[i];
		bool h = ui_hover(ui, r) && ui_hover(ui, view);
		if (h && ui->clicked) { a->sel = i; apply(ui, a, i); }
		if (w->thumb) ui_image(ui, w->thumb, r);
		else ui_rect(ui, r, 10, t->card);
		if (w->failed) ui_text_in(ui, ui->font_small, r, "no se pudo leer", t->warn, 0);
		/* round the thumbnail corners by painting the window bg over them */
		ui_border(ui, R(r.x - 2, r.y - 2, r.w + 4, r.h + 4), 12, t->bg);
		ui_border(ui, R(r.x - 1, r.y - 1, r.w + 2, r.h + 2), 11, t->bg);
		ui_border(ui, r, 10, t->bg);
		if (i == a->sel) ui_border(ui, R(r.x - 3, r.y - 3, r.w + 6, r.h + 6), 13, t->accent);
		else if (h) ui_border(ui, R(r.x - 3, r.y - 3, r.w + 6, r.h + 6), 13, t->dim);
		if (!strcmp(w->path, a->current)) {
			ui_rect(ui, R(r.x + r.w - 30, r.y + 8, 22, 22), 11, t->accent);
			ui_text_in(ui, ui->font_small, R(r.x + r.w - 30, r.y + 8, 22, 22), "\U000f012c", t->accent_fg, 0);
		}
		if (w->video) {	/* play badge */
			ui_rect(ui, R(r.x + 8, r.y + 8, 26, 26), 13, 0x000000a0);
			ui_text_in(ui, ui->font_small, R(r.x + 8, r.y + 8, 26, 26), "\U000f040a", 0xffffffff, 0);
		}
		ui_text(ui, ui->font_small, r.x + 2, r.y + TH + 8, w->name, i == a->sel ? t->fg : t->dim, TW - 4);
	}
	ui_clip(ui, NULL);

	/* scrollbar */
	if (max_scroll > 0) {
		int bh = view_h * view_h / content_h;
		int by = TOP + (view_h - bh) * a->scroll / max_scroll;
		ui_rect(ui, R(ui->w - 12, by, 4, bh), 2, t->line);
	}
	ui_text(ui, ui->font_small, 32, ui->h - 18, "Enter aplica  ·  flechas mueven  ·  R aleatorio  ·  Esc cierra", t->dim, 0);
}

int
main(int argc, char **argv)
{
	App a = { 0 };
	Ui ui;
	if (ui_toggle_instance("vanta-wall"))
		return 0;
	srand((unsigned)time(NULL) ^ (unsigned)getpid());
	if (ui_init(&ui, "vanta-wall", WIN_W, WIN_H) < 0)
		return 1;
	expand(a.dir, sizeof a.dir, argc > 1 ? argv[1] : conf_get("WALL_DIR", "~/Pictures/Wallpapers"));
	expand(a.current, sizeof a.current, conf_get("WALLPAPER", ""));
	const char *m = conf_get("WALL_MODE", "fill");
	for (int i = 0; i < 3; i++) if (!strcmp(m, modes[i])) a.mode = i;
	const char *xc = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
	if (xc && *xc) snprintf(a.cache, sizeof a.cache, "%s/vanta/thumbs", xc);
	else snprintf(a.cache, sizeof a.cache, "%s/.cache/vanta/thumbs", home ? home : "/tmp");
	char mk[2100], q[2048];
	ui_shq(q, sizeof q, a.cache);
	snprintf(mk, sizeof mk, "mkdir -p %s", q);
	if (system(mk)) {}
	scan(&a);
	ui_run(&ui, frame, idle, &a);
	ui_finish(&ui);
	return 0;
}
