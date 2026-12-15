/* vanta-osd: aviso pequeño de volumen / brillo al usar las teclas.
 * Uso: vanta-osd volume|brightness [PORCENTAJE]
 *   (con porcentaje no lee la pantalla del portátil: lo usa vanta-bright con monitores externos)
 * Una sola instancia: si ya hay una en pantalla, solo le avisa (SIGUSR1) y
 * esa se actualiza y reinicia su temporizador. Se cierra sola a los 1.5 s,
 * así que fuera de ese rato no ocupa RAM. No toma el teclado ni el ratón. */
#include <dirent.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "ui.h"

#define SHOW_MS 1500

static volatile sig_atomic_t again = 1;
static int mode;		/* 0 volume, 1 brightness */
static int value;		/* 0..100 (volume can go to 150) */
static int given = -1;		/* brightness given by the caller (external monitors) */
static bool muted;
static struct timespec until;
static char runtime[256];

static void on_usr1(int sig) { (void)sig; again = 1; }

static void
read_mode(void)
{
	char path[300], m[24] = "";
	snprintf(path, sizeof path, "%s/vanta-osd.mode", runtime);
	FILE *f = fopen(path, "r");
	if (f) { if (fgets(m, sizeof m, f)) m[strcspn(m, "\n")] = 0; fclose(f); }
	given = -1;
	mode = !strncmp(m, "brightness", 10);
	if (mode && m[10] == ' ') given = atoi(m + 11);
}

static void
read_value(void)
{
	value = 0;
	muted = false;
	if (mode == 0) {
		char out[128] = "";
		FILE *p = popen("wpctl get-volume @DEFAULT_AUDIO_SINK@ 2>/dev/null", "r");
		if (p) { if (!fgets(out, sizeof out, p)) *out = 0; pclose(p); }
		double v = 0;
		if (sscanf(out, "Volume: %lf", &v) == 1) value = (int)(v * 100 + 0.5);
		muted = strstr(out, "MUTED") != NULL;
		return;
	}
	if (given >= 0) { value = given > 100 ? 100 : given; return; }
	DIR *d = opendir("/sys/class/backlight");
	struct dirent *e;
	while (d && (e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		char p[300];
		long cur = 0, max = 0;
		snprintf(p, sizeof p, "/sys/class/backlight/%s/brightness", e->d_name);
		FILE *f = fopen(p, "r");
		if (f) { if (fscanf(f, "%ld", &cur) != 1) cur = 0; fclose(f); }
		snprintf(p, sizeof p, "/sys/class/backlight/%s/max_brightness", e->d_name);
		if ((f = fopen(p, "r"))) { if (fscanf(f, "%ld", &max) != 1) max = 0; fclose(f); }
		if (max > 0) { value = (int)(cur * 100 / max); break; }
	}
	if (d) closedir(d);
}

static void
frame(Ui *ui, void *data)
{
	(void)data;
	const char *icon;
	if (mode == 1) icon = value < 30 ? "\U000f00de" : value < 70 ? "\U000f00df" : "\U000f00e0";
	else if (muted || value == 0) icon = "\U000f0581";
	else icon = value < 33 ? "\U000f057f" : value < 66 ? "\U000f0580" : "\U000f057e";
	int h = ui->h;
	ui_text_in(ui, ui->font_icon, R(16, 0, 28, h), icon, muted ? ui->th.dim : ui->th.accent, 0);
	Rect bar = R(56, h / 2 - 4, ui->w - 56 - 64, 8);
	ui_rect(ui, bar, 4, ui->th.line);
	int v = value > 100 ? 100 : value;
	Rect fill = bar;
	fill.w = bar.w * v / 100;
	if (fill.w > 0) ui_rect(ui, fill, 4, muted ? ui->th.dim : (value > 100 ? ui->th.warn : ui->th.accent));
	char t[16];
	snprintf(t, sizeof t, "%d%%", value);
	ui_text_in(ui, ui->font, R(ui->w - 60, 0, 46, h), t, ui->th.fg, 1);
}

static int
idle(Ui *ui, void *data)
{
	(void)data;
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	if (again) {
		again = 0;
		read_mode();
		read_value();
		ui->dirty = true;
		until = now;
		until.tv_nsec += SHOW_MS * 1000000L;
		until.tv_sec += until.tv_nsec / 1000000000L;
		until.tv_nsec %= 1000000000L;
		return 0;
	}
	long ms = (until.tv_sec - now.tv_sec) * 1000 + (until.tv_nsec - now.tv_nsec) / 1000000;
	if (ms <= 0) { ui_quit(ui); return 0; }
	return (int)ms;
}

int
main(int argc, char **argv)
{
	const char *rt = getenv("XDG_RUNTIME_DIR");
	snprintf(runtime, sizeof runtime, "%s", rt && *rt ? rt : "/tmp");
	char path[300];
	snprintf(path, sizeof path, "%s/vanta-osd.mode", runtime);
	FILE *f = fopen(path, "w");
	if (f) {
		if (argc > 1 && !strcmp(argv[1], "brightness")) fprintf(f, argc > 2 ? "brightness %d\n" : "brightness\n", argc > 2 ? atoi(argv[2]) : 0);
		else fputs("volume\n", f);
		fclose(f);
	}

	/* already on screen? poke it and leave */
	snprintf(path, sizeof path, "%s/vanta-osd.pid", runtime);
	if ((f = fopen(path, "r"))) {
		int pid = 0;
		char comm[32] = "", pc[64];
		if (fscanf(f, "%d", &pid) != 1) pid = 0;
		fclose(f);
		snprintf(pc, sizeof pc, "/proc/%d/comm", pid);
		FILE *c = pid > 0 ? fopen(pc, "r") : NULL;
		if (c) { if (fgets(comm, sizeof comm, c)) comm[strcspn(comm, "\n")] = 0; fclose(c); }
		if (!strcmp(comm, "vanta-osd") && kill(pid, SIGUSR1) == 0)
			return 0;
	}
	if ((f = fopen(path, "w"))) { fprintf(f, "%d\n", getpid()); fclose(f); }

	struct sigaction sa = { .sa_handler = on_usr1 };
	sigemptyset(&sa.sa_mask);
	sigaction(SIGUSR1, &sa, NULL);

	conf_load();
	const char *bottom = conf_get("BAR_BOTTOM", "0");
	UiAnchor at = { .x = -1, .y = 72, .bottom = strcmp(bottom, "1") != 0, .passive = true };
	Ui ui;
	if (ui_init_at(&ui, "vanta-osd", 300, 56, &at) < 0)
		return 1;
	ui_run(&ui, frame, idle, NULL);
	ui_finish(&ui);
	unlink(path);
	return 0;
}
