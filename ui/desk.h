/* Datos y dibujos que comparten los widgets del escritorio y Vanta Modules. */
#ifndef VANTA_DESK_H
#define VANTA_DESK_H

#include "ui.h"

/* carpeta de ~/.cache/vanta/widgets; con tail, un archivo de adentro */
void desk_path(char *out, size_t cap, const char *tail);

typedef struct {
	int cpu, ram, disk, temp;	/* %, °C; temp -1 = sin sensor */
	unsigned long long busy, total;
} Load;
bool load_read(Load *l);		/* true si algo cambió; la CPU sale de la diferencia con la lectura anterior */

typedef struct {
	bool ok, is_day;
	char place[160];
	long at;			/* cuándo se pidió */
	int temp, code, ndays;
	struct { char date[12]; int code, hi, lo; } day[4];
} Weather;
void weather_read(Weather *w);
const char *weather_text(int code);
void weather_icon(Ui *ui, int x, int y, int scale, int code, bool day);	/* 40 x 40 al 100 % */

typedef struct {
	char player[96], status[16], cover[512], title[200], artist[160];
	long long len, pos;		/* µs */
	long pos_at;
} Music;
void music_read(Music *m);
bool music_playing(const Music *m);
int music_pct(const Music *m, time_t now);

/* "3 h 40 min restantes", "Cargando", "Conectada"… */
void battery_text(const Battery *b, char *out, size_t cap);
/* pila con su nivel y un rayo si está cargando */
void battery_icon(Ui *ui, Rect r, const Battery *b);

extern const char *const days_long[7], *const days_short[7], *const months[12];

#endif
