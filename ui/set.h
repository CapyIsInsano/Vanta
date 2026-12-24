/* vanta-settings, por dentro: lo que comparten settings.c y sus pestañas (set_*.c) */
#ifndef VANTA_SET_H
#define VANTA_SET_H

#include <limits.h>
#include <stdio.h>
#include <sys/types.h>
#include <time.h>

#include "ui.h"

#define FIELD 1024	/* campos de texto: lo mismo que ConfEntry.val en conf.c, para no recortar */
#define WIN_W 980
#define WIN_H 660
#define SIDE_W 228
#define CX (SIDE_W + 36)
#define CW (WIN_W - CX - 36)
#define TOP 92
#define ROW 56
#define VERSION "0.9.1"
#define VERSION_NAME "Nochebuena"

enum { T_USER, T_GENERAL, T_APPS, T_KEYS, T_LOOK, T_SCREENS, T_SYSTEM, T_DEPS, T_CREDITS, T_COUNT };

/* ---- keybinds ---------------------------------------------------- */
#define MAX_KEYS 128
typedef struct { char combo[64]; char action[2048]; } Key;	/* los spawn pueden ser largos */

/* ---- outputs (wlr-randr) ----------------------------------------- */
#define MAX_OUT 4
#define MAX_MODES 48
#define OUTPUT_CHARS "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-"
typedef struct {
	char name[32], desc[96];
	bool enabled;
	char modes[MAX_MODES][40];
	int nmodes, mode;
	int scale100;		/* 100 = 1.0 */
	char x[8], y[8];
	int transform;
} Output;

typedef struct {
	int tab;
	int scroll[T_COUNT];
	int content_h;
	char msg[160];
	time_t msg_t;

	/* user */
	char user[64], realname[128], host[64], distro[96], kernel[96], cpu[128], uptime[64], mem[64], disk[64];
	pixman_image_t *avatar;
	char face_path[600];

	/* apps */
	char terminal[FIELD], browser[FIELD], files[FIELD], editor[FIELD], launcher_font[FIELD], ui_font[FIELD];

	/* keys */
	Key keys[MAX_KEYS];
	int nkeys;
	char keys_mark[64];	/* "# vanta-extras vN": sin ella vanta-dwl repone los atajos que borraste */
	int capture;		/* index of key row capturing a combo, -1 none */
	char *keys_raw;		/* líneas que no caben arriba: se guardan tal cual */
	bool keys_dirty, keys_failed;

	/* screens */
	Output out[MAX_OUT];
	int nout;
	bool has_profile;	/* estos monitores ya tienen perfil (vanta-monitors) */
	/* aplicado y sin confirmar: cómo guardarlo, cómo deshacerlo y hasta cuándo (0 = nada) */
	char scr_keep[2048], scr_back[2048];
	long scr_until;
	bool scr_move;		/* se apagó el monitor de esta ventana: hay que preguntar en otro */

	/* look */
	char icon_themes[24][64];
	int nicons, icon_sel;
	struct { char name[24]; uint32_t c[6]; } themes[12];	/* bg fg dim accent accent_fg warn */
	int nthemes;
	char cust[6][12];
	char cursors[32][64], cursor_dir[32][160];
	int ncursors, cursor_sel, cursor_shown;
	pixman_image_t *cursor_img[4];

	/* system */
	char bt_mac[FIELD];
	char city[FIELD], city_found[160];	/* clima: lo escrito y lo que encontró el servicio */
	bool has[16];
	UiJob city_job, deps_job;	/* igual que "Buscar": cada uno el suyo, pueden coincidir */
	bool city_busy, deps_busy;
	char city_q[FIELD];	/* la ciudad que se está buscando */

	/* credits */
	char update_info[160];
	UiJob update_job;	/* "Buscar": la red no congela la ventana */
	bool updating;
} S;

extern S s;
extern int cy;		/* running y inside the scrolled content */

/* s.has[] */
enum { H_NMCLI, H_BT, H_SUNSET, H_MAKO, H_IDLE, H_LOCK, H_WLPASTE, H_GIT, H_RANDR, H_GRIM, H_SLURP, H_TRAY };

/* Guardar sin dejar a medias: temporal junto al destino y rename. Si el destino
 * es un enlace (dotfiles) se escribe el archivo al que apunta, sin romperlo.
 * mode 0 = el que ya tenía */
typedef struct { char real[PATH_MAX], tmp[PATH_MAX + 16]; } Save;

/* settings.c */
int wheel_step(int cur, int n, int dir);
void toast(const char *fmt, const char *arg);
FILE *save_open(Save *sv, const char *path, mode_t mode);
bool save_close(Save *sv, FILE *f);
void in_terminal(const char *cmd);
const char *saved(const char *key);
void section(Ui *ui, const char *title);
Rect row(Ui *ui, const char *label, const char *desc);
bool conf_toggle(Ui *ui, const char *label, const char *desc, const char *key, int def);
void conf_input(Ui *ui, const char *label, const char *desc, const char *key, char *buf, size_t cap);
bool in_path(const char *bin);
void on_term(int sig);

/* set_keys.c */
void load_keys(void);
bool save_keys(void);
void page_keys(Ui *ui);

/* set_screens.c */
void load_outputs(void);
void load_profile(void);
long mono(void);
void undo_outputs(void);
void confirm_outputs(Ui *ui);
void page_screens(Ui *ui);

/* set_look.c */
void load_icon_themes(void);
void load_themes(void);
void load_cursors(void);
void page_look(Ui *ui);

/* set_deps.c */
void deps_done(void);
void page_deps(Ui *ui);

/* set_credits.c */
void page_credits(Ui *ui);

#endif
