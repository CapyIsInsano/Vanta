/* vanta-distros: el mapa de distros en su propia ventana. */
#include "distromap.h"
#include "sysinfo.h"

static void
frame(Ui *ui, void *data)
{
	(void)data;
	if (!map_frame(ui, R(12, 12, ui->w - 24, ui->h - 24), true)) ui_quit(ui);
}

int
main(void)
{
	if (ui_toggle_instance("vanta-distros")) return 0;
	conf_load();
	sys_os();
	map_load();
	Ui ui;
	UiAnchor at = { .x = -1, .movable = true };
	if (ui_init_at(&ui, "vanta-distros", 1120, 720, &at) < 0) return 1;
	ui_run(&ui, frame, NULL, NULL);
	ui_finish(&ui);
	return 0;
}
