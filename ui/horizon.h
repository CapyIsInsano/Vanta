/* Horizonte, el panel que sale al picar la hora: reloj, el día en 24 h, calendario
 * y la rueda de días. */
#ifndef VANTA_HORIZON_H
#define VANTA_HORIZON_H
#include "ui.h"
#define HORIZON_W 680
#define HORIZON_H 590
void horizon_load(void);
void horizon_size(int *w, int *h);	/* sin ciudad es más chico */
void horizon_frame(Ui *ui);
int  horizon_idle(Ui *ui);
#endif
