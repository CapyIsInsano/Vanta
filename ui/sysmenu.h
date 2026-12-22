/* Menú que sale al picar la distro en la barra: tablero + mapa de distros. */
#ifndef VANTA_SYSMENU_H
#define VANTA_SYSMENU_H
#include "ui.h"
#define SYSMENU_W 900
#define SYSMENU_H 660
void sysmenu_load(void);
void sysmenu_frame(Ui *ui);
int  sysmenu_idle(Ui *ui);
#endif
