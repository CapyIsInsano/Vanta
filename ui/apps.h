/* Aplicaciones (.desktop) e iconos del tema, para vanta-menu. */
#ifndef VANTA_APPS_H
#define VANTA_APPS_H
#include <pixman.h>
#include <stdbool.h>
#include <stddef.h>

typedef struct {
	char *id;		/* "firefox.desktop" */
	char *name, *generic, *keywords, *exec, *icon, *dir;
	bool term;
	int uses;
} App;

int apps_load(App **out);		/* las que se deben mostrar, sin repetir */
char *app_command(const App *a);	/* línea para sh -c; hay que liberarla */
void apps_used(const App *a);		/* suma un uso y lo guarda */

/* icono por nombre o ruta, de px por px; NULL si no hay */
pixman_image_t *icon_load(const char *name, int px);

#endif
