/* Datos del equipo para el menú de la distro (vanta-popup system). */
#ifndef VANTA_SYSINFO_H
#define VANTA_SYSINFO_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
	/* fijos: se leen una vez */
	char id[32], like[64], name[96], os[128];	/* os-release; os = "Gentoo GNU/Linux" */
	char kernel[96], cpu[96], socket[40], gpu[128], ram[64], shell[32], wm[32];
	int threads;
	long pkgs;				/* 0 = no se sabe */
	/* en vivo */
	long mem_used, mem_cache, mem_commit, mem_total, disk_used, disk_total;	/* MiB */
	int cpu_load, gpu_load;			/* %, -1 = no se puede saber */
	int cpu_temp, gpu_temp;			/* °C, -1 = sin sensor */
	double watts;				/* < 0 = sin dato */
	bool watts_cpu;				/* solo el procesador (RAPL); si no, todo el equipo (batería) */
	long uptime;				/* s */
} SysInfo;
extern SysInfo sys;

void sys_os(void);	/* solo os-release: id, like, name y os */
void sys_load(void);	/* lo que sale en el primer cuadro */
void sys_late(void);	/* lo lento (paquetes, shell): después de pintar */
void sys_sample(void);	/* una muestra; las cargas salen de la diferencia con la anterior */

/* socket por familia/modelo de CPUID y nombre; "" si no se conoce */
void cpu_socket(const char *vendor, int family, int model, int stepping, const char *name, char *out, size_t cap);

#endif
