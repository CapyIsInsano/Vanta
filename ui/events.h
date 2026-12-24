/* Eventos del calendario: ~/.config/vanta/eventos.txt y las fechas incluidas.
 * Una línea por evento:  AAAA-MM-DD  REPITE  ICONO  COLOR  Título
 * Sin dibujo ni Wayland, para poder probarlo solo. Las fechas son AAAAMMDD. */
#ifndef VANTA_EVENTS_H
#define VANTA_EVENTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define EV_LINE 400		/* línea más larga que se lee (sin el salto) */
#define EV_ICON 17		/* 16 bytes y el 0 */
#define EV_ICONS 20
#define EV_BUILTINS 32

enum { EV_ONCE, EV_WEEK, EV_MONTH, EV_YEAR };

typedef struct {
	int date, repeat;		/* la primera vez, y cada cuánto */
	uint32_t color;			/* RRGGBBAA; 0 = el del tema */
	bool builtin;			/* incluida: no se edita */
	char icon[EV_ICON];		/* nombre de la tabla o el dibujo tal cual */
	char title[EV_LINE];
	char line[EV_LINE];		/* la línea original, para cambiarla o borrarla */
} Event;

extern const char *const ev_icons[EV_ICONS][2];	/* nombre, dibujo */
const char *ev_glyph(const char *icon);

int  ev_month_len(int y, int m);
int  ev_days(int date);			/* días desde 1970-01-01 */
int  ev_date(int days);
int  ev_next(const Event *e, int from);	/* primera vez desde from (incluido); 0 = ya no hay */
int  ev_easter(int year);		/* Domingo de Pascua */

bool ev_parse(const char *line, Event *e);	/* sin salto de línea */
/* título sin saltos, controles ni bytes rotos, recortado; false = quedó vacío */
bool ev_clean(char *out, size_t cap, const char *title);
bool ev_format(char *out, size_t cap, const Event *e);	/* false = no cabe o no es válido */
int  ev_load(const char *path, Event *out, int max);	/* cuántos; -1 = no se pudo leer */

/* old = NULL añade; line = NULL borra. 0 = hecho, EV_GONE = old ya no está, -1 = error (errno).
 * Todo lo demás del archivo queda igual; si algo falla, el archivo no se toca. */
#define EV_GONE (-2)
int  ev_save(const char *path, const char *old, const char *line);

int  ev_builtins(int year, bool mx, Event *out, int max);
bool ev_mx(void);			/* la región de LC_ALL, LC_TIME o LANG es MX */

#endif
