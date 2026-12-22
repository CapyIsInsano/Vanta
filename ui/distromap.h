/* Mapa de distros, para vanta-distros y el menú del sistema. */
#ifndef VANTA_DISTROMAP_H
#define VANTA_DISTROMAP_H
#include "ui.h"
void map_load(void);			/* después de sys_load() o sys_os() */
bool map_frame(Ui *ui, Rect r, bool app);	/* false = ya se quiere salir. app: ventana propia, se arrastra */
void map_my_logo(Ui *ui, int cx, int cy, int px, uint32_t c);
void map_my_family(char *out, size_t cap);	/* "Debian → Ubuntu → Linux Mint" */
#endif
