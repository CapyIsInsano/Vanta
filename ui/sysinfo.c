/* Datos del equipo para el menú de la distro: ver sysinfo.h.
 * Todo sale de /proc y /sys, sin procesos (salvo nvidia-smi con el driver
 * propietario, que no deja otra forma). */
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/param.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

#include "ui.h"
#include "sysinfo.h"

SysInfo sys;

/* prefijo para las pruebas (VANTA_SYSROOT=/ruta con un /proc y /sys de otra máquina) */
static const char *
P(const char *path)
{
	static char buf[4][640];
	static int n;
	static const char *root;
	if (!root) { root = getenv("VANTA_SYSROOT"); if (!root) root = ""; }
	if (!*root) return path;
	char *b = buf[n++ % 4];
	snprintf(b, sizeof buf[0], "%s%s", root, path);
	return b;
}

static bool
read_ll(const char *path, long long *v)
{
	FILE *f = fopen(P(path), "r");
	if (!f) return false;
	bool ok = fscanf(f, "%lld", v) == 1;
	fclose(f);
	return ok;
}

/* de dónde sale cada lectura en vivo (se busca una vez) */
#define MAX_CLIENTS 64
#define MAX_ENG 8
typedef struct { int pid, fd; unsigned long id; bool fresh; uint64_t busy[MAX_ENG], total[MAX_ENG]; } Client;
static struct {
	int card;		/* cardN, -1 si no hay */
	unsigned vid;
	char pdev[32];		/* 0000:00:02.0 */
	char cpu_temp[128], gpu_temp[128], busy[96], rc6[96], bat[96], rapl[96];
	unsigned long long cpu_busy, cpu_total;
	long long rc6_ms, rapl_uj;
	double rc6_at, rapl_at, fd_at, scan_at;
	int nv;			/* lo que escribe nvidia-smi -l 1; 0 = no hay */
	char eng[MAX_ENG][24];
	int cap[MAX_ENG], neng;
	Client cl[MAX_CLIENTS];
	int ncl;
} g = { .card = -1 };

static double
now_s(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static void
os_field(const char *buf, const char *key, char *out, size_t cap)
{
	*out = 0;
	size_t kl = strlen(key);
	for (const char *l = buf; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) {
		if (strncmp(l, key, kl) || l[kl] != '=') continue;
		const char *v = l + kl + 1;
		/* con comillas acaba en la misma comilla: NAME="Foo's Linux" */
		char q = *v == '"' || *v == '\'' ? *v++ : 0;
		size_t n = 0;
		while (*v && *v != '\n' && *v != q && n + 1 < cap) {
			if (q == '"' && *v == '\\' && v[1] && strchr("\"$\\`", v[1])) v++;
			out[n++] = *v++;
		}
		out[n] = 0;
		return;
	}
}

static void
cut_suffix(char *s, const char *suf)
{
	size_t a = strlen(s), b = strlen(suf);
	if (a > b && !strcasecmp(s + a - b, suf)) s[a - b] = 0;
}

static void
squeeze(char *s, const char *word)
{
	char *p;
	size_t n = strlen(word);
	while ((p = strstr(s, word))) memmove(p, p + n, strlen(p + n) + 1);
}

static long
count_dirs(const char *path, int depth)
{
	DIR *d = opendir(path);
	if (!d) return -1;
	long n = 0;
	struct dirent *e;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		if (depth > 1) {
			char p[512];
			snprintf(p, sizeof p, "%s/%s", path, e->d_name);
			long k = count_dirs(p, depth - 1);
			if (k > 0) n += k;
		} else n++;
	}
	closedir(d);
	return n;
}

/* GPU: PCI id -> nombre, en cascada (la idea viene de gpu.c de zukifetch, de Capy):
 *   1. tabla embebida (gpu_ids.h, de pci.ids: Intel, AMD/ATI, NVIDIA, 3dfx y otras, por familias; ~110 KB en disco,
 *      en RAM solo mientras está abierto el menú);
 *   2. el pci.ids del sistema, para hardware más nuevo que la tabla;
 *   3. "Fabricante (vvvv:dddd)". */
#include "gpu_ids.h"

static const char *
gpu_vendor(unsigned vid)
{
	for (size_t i = 0; i < sizeof gpu_vendors / sizeof *gpu_vendors; i++)
		if (gpu_vendors[i].vid == vid) return gpu_vendors[i].name;
	return "";
}

/* antepone el fabricante salvo que el nombre ya empiece por él */
static void
gpu_compose(const char *prefix, const char *model, char *out, size_t n)
{
	size_t pl = strlen(prefix);
	bool has = pl && !strncasecmp(model, prefix, pl) && model[pl] == ' ';
	if (!strncmp(model, "ATI ", 4)) has = true;   /* Radeon viejas: ATI, no AMD */
	if (!pl || has) snprintf(out, n, "%s", model);
	else snprintf(out, n, "%s %s", prefix, model);
}

static bool
gpu_from_pci_ids(unsigned vid, unsigned did, char *out, size_t n)
{
	static const char *paths[] = { "/usr/share/hwdata/pci.ids", "/usr/share/misc/pci.ids", "/usr/share/pci.ids",
				       "/usr/local/share/pciids/pci.ids", "/var/lib/pciutils/pci.ids" };
	for (size_t p = 0; p < sizeof paths / sizeof *paths; p++) {
		FILE *f = fopen(paths[p], "r");
		if (!f) continue;
		char line[512];
		bool in_vendor = false, found = false;
		while (fgets(line, sizeof line, f)) {
			if (line[0] == '#' || line[0] == '\n') continue;
			if (line[0] != '\t') {
				if (in_vendor) break;
				in_vendor = line[4] == ' ' && strtoul(line, NULL, 16) == vid;
				continue;
			}
			if (!in_vendor || line[1] == '\t' || strtoul(line + 1, NULL, 16) != did) continue;
			char model[256];
			snprintf(model, sizeof model, "%s", line + 7);
			model[strcspn(model, "\n")] = 0;
			char *a = strchr(model, '['), *b = a ? strchr(a + 1, ']') : NULL;
			if (a && b && b > a + 1) { *b = 0; memmove(model, a + 1, (size_t)(b - a)); }
			if (*model) { gpu_compose(gpu_vendor(vid), model, out, n); found = true; }
			break;
		}
		fclose(f);
		if (found) return true;
	}
	return false;
}

static void
gpu_name(char *out, size_t cap)
{
	*out = 0;
	unsigned vid = 0, did = 0;
	for (int i = 0; i < 8 && !vid; i++) {
		char path[96];
		snprintf(path, sizeof path, "/sys/class/drm/card%d/device/vendor", i);
		FILE *f = fopen(P(path), "r");
		if (!f) continue;
		if (fscanf(f, "%x", &vid) != 1) vid = 0;
		fclose(f);
		snprintf(path, sizeof path, "/sys/class/drm/card%d/device/device", i);
		if ((f = fopen(P(path), "r"))) { if (fscanf(f, "%x", &did) != 1) did = 0; fclose(f); }
		if (vid) g.card = i;
	}
	g.vid = vid;
	if (!vid) return;
	for (size_t i = 0; i < sizeof gpu_ids / sizeof *gpu_ids; i++)
		if (gpu_ids[i].vid == vid && gpu_ids[i].did == did) {
			gpu_compose(gpu_vendor(vid), gpu_ids[i].name, out, cap);
			return;
		}
	if (gpu_from_pci_ids(vid, did, out, cap)) return;
	const char *v = gpu_vendor(vid);
	if (*v) snprintf(out, cap, "%s (%04x:%04x)", v, vid, did);
	else snprintf(out, cap, "GPU %04x:%04x", vid, did);
}

/* RAM: tipo y velocidad. Sin root: udev (70-memory.rules) deja lo de la DMI en
 * /run/udev/data/+dmi:id. Si no está, la tabla DMI cruda (solo legible con root). */
static void
ram_info(char *out, size_t cap)
{
	*out = 0;
	char type[16] = "";
	long speed = 0, conf = 0, mb[16] = { 0 };	/* mb: tamaño de cada módulo */
	FILE *f = fopen(P("/run/udev/data/+dmi:id"), "r");
	if (f) {
		char line[256];
		while (fgets(line, sizeof line, f)) {
			int n; char key[64]; long v;
			if (sscanf(line, "E:MEMORY_DEVICE_%d_%63[A-Z_]=%ld", &n, key, &v) == 3) {
				if (!strcmp(key, "CONFIGURED_SPEED_MTS") && v > conf) conf = v;
				else if (!strcmp(key, "SPEED_MTS") && v > speed) speed = v;
				else if (!strcmp(key, "SIZE") && n >= 0 && n < 16 && v > 0) mb[n] = v >> 20;
			} else if (!*type && sscanf(line, "E:MEMORY_DEVICE_%d_TYPE=%15s", &n, type) == 2) {
				if (!strcmp(type, "Unknown") || !strcmp(type, "Other")) *type = 0;
			}
		}
		fclose(f);
	}
	if (!speed && !conf) {
		static const struct { unsigned char t; const char *n; } types[] = {
			{ 0x12, "DDR" }, { 0x13, "DDR2" }, { 0x18, "DDR3" }, { 0x1a, "DDR4" }, { 0x1b, "LPDDR" },
			{ 0x1c, "LPDDR2" }, { 0x1d, "LPDDR3" }, { 0x1e, "LPDDR4" }, { 0x22, "DDR5" }, { 0x23, "LPDDR5" },
		};
		for (int i = 0; i < 16; i++) {
			char p[64]; unsigned char b[0x24] = { 0 };
			snprintf(p, sizeof p, "/sys/firmware/dmi/entries/17-%d/raw", i);
			if (!(f = fopen(P(p), "rb"))) break;
			size_t n = fread(b, 1, sizeof b, f);
			fclose(f);
			if (n < 0x17 || !(b[0x0c] | b[0x0d]) || (b[0x0c] == 0xff && b[0x0d] == 0xff)) continue; /* ranura vacía */
			long sp = b[0x15] | b[0x16] << 8, cs = n >= 0x22 ? (b[0x20] | b[0x21] << 8) : 0;
			long sz = b[0x0c] | b[0x0d] << 8;
			if (sz == 0x7fff && n >= 0x20) sz = b[0x1c] | b[0x1d] << 8 | b[0x1e] << 16 | (long)(b[0x1f] & 0x7f) << 24;
			else if (sz & 0x8000) sz = (sz & 0x7fff) / 1024;
			mb[i] = sz;
			if (sp > speed) speed = sp;
			if (cs > conf) conf = cs;
			for (size_t t = 0; t < sizeof types / sizeof *types && !*type; t++)
				if (types[t].t == b[0x12]) snprintf(type, sizeof type, "%s", types[t].n);
		}
	}
	long mts = conf ? conf : speed;
	if (mts && *type) snprintf(out, cap, "%s %ld MT/s", type, mts);
	else if (mts) snprintf(out, cap, "%ld MT/s", mts);
	else if (*type) snprintf(out, cap, "%s", type);
	/* "2×8 GB" si todos los módulos son iguales */
	int mods = 0;
	long each = 0;
	bool same = true;
	for (int i = 0; i < 16; i++) {
		if (!mb[i]) continue;
		if (each && mb[i] != each) same = false;
		each = mb[i];
		mods++;
	}
	size_t l = strlen(out);
	if (l && mods && same && each >= 1024) snprintf(out + l, cap - l, "  ·  %d×%ld GB", mods, each / 1024);
}

/* shell que de verdad usas: el que corre dentro de tu terminal (aunque el de
 * login sea otro). Si no hay terminal abierta, el de $SHELL. */
static void
real_shell(char *out, size_t cap)
{
	static const char *shells[] = { "zsh", "fish", "bash", "nu", "ksh", "mksh", "tcsh", "csh", "dash",
					 "elvish", "xonsh", "oil", "osh", "yash", "ion", "sh" };
	uid_t me = getuid();
	long best = -1;
	*out = 0;
	DIR *d = opendir("/proc");
	struct dirent *e;
	while (d && (e = readdir(d))) {
		if (!isdigit((unsigned char)e->d_name[0])) continue;
		char p[64], st[512];
		struct stat sb;
		snprintf(p, sizeof p, "/proc/%s", e->d_name);
		if (stat(p, &sb) || sb.st_uid != me) continue;
		snprintf(p, sizeof p, "/proc/%s/stat", e->d_name);
		FILE *f = fopen(p, "r");
		if (!f) continue;
		size_t n = fread(st, 1, sizeof st - 1, f);
		fclose(f);
		st[n] = 0;
		char *l = strchr(st, '('), *r = strrchr(st, ')');
		if (!l || !r) continue;
		char comm[32];
		snprintf(comm, sizeof comm, "%.*s", (int)(r - l - 1), l + 1);
		if (*comm == '-') memmove(comm, comm + 1, strlen(comm));	/* "-zsh" de login */
		size_t k = 0;
		while (k < sizeof shells / sizeof *shells && strcmp(comm, shells[k])) k++;
		if (k == sizeof shells / sizeof *shells) continue;
		/* campos tras ')': estado ppid pgrp sesión tty ... ; con tty = está en una terminal */
		char state; int ppid, pgrp, sess, tty;
		if (sscanf(r + 2, "%c %d %d %d %d", &state, &ppid, &pgrp, &sess, &tty) != 5 || !tty) continue;
		/* la más reciente (pid más alto) que no sea hija de otro shell */
		char pp[64], pc[32] = "";
		snprintf(pp, sizeof pp, "/proc/%d/comm", ppid);
		if ((f = fopen(pp, "r"))) { if (!fgets(pc, sizeof pc, f)) *pc = 0; fclose(f); }
		pc[strcspn(pc, "\n")] = 0;
		bool parent_shell = false;
		for (size_t j = 0; j < sizeof shells / sizeof *shells; j++) if (!strcmp(pc, shells[j])) parent_shell = true;
		long pid = atol(e->d_name);
		if (!parent_shell && pid > best) { best = pid; snprintf(out, cap, "%s", comm); }
	}
	if (d) closedir(d);
	if (!*out) {
		const char *sh = getenv("SHELL");
		snprintf(out, cap, "%s", sh && strrchr(sh, '/') ? strrchr(sh, '/') + 1 : "sh");
	}
}

/* ------------------------------------------------------------------ */
/* socket: leerlo de la DMI pide root, así que sale del modelo de CPUID */

/* letras que siguen al número: "i7-8750H" -> "H", "Ryzen 5 5600X" -> "X" */
static void
model_suffix(const char *name, char *out, size_t cap)
{
	*out = 0;
	for (const char *c = name; *c; c++) {
		if (!isdigit((unsigned char)*c)) continue;
		size_t d = strspn(c, "0123456789");
		if (d < 3) { c += d - 1; continue; }
		size_t n = strspn(c + d, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789");
		snprintf(out, cap, "%.*s", (int)n, c + d);
		return;
	}
}

static bool
one_of(const char *s, const char *list)	/* "U|HX|HS" */
{
	size_t n = strlen(s);
	for (const char *p = list; n && *p; p += strcspn(p, "|"), p += *p == '|')
		if (strcspn(p, "|") == n && !strncmp(p, s, n)) return true;
	return false;
}

static const char *
socket_amd(int fam, int m, const char *name, const char *x)
{
	bool epyc = strstr(name, "EPYC"), tr = strstr(name, "Threadripper"), pro = strstr(name, "PRO");
	bool opteron = strstr(name, "Opteron");
	bool mob = one_of(x, "U|H|HS|HX|HX3D|C|M|P|B|N") || strstr(name, "Mobile") || strstr(name, "Turion") || strstr(name, " Z1") || strstr(name, " Z2");
	switch (fam) {
	case 0x0f: return m >= 0x40 ? (opteron ? "Socket F" : mob ? "Socket S1" : "AM2") : "Socket 754/939";
	case 0x10: return m == 8 || m == 9 ? "G34/C32" : opteron ? "Socket F" : mob ? "Socket S1" : m == 2 ? "AM2+" : "AM3";
	case 0x11: return "Socket S1";
	case 0x12: return mob ? "FS1" : "FM1";
	case 0x14: return "BGA FT1";
	case 0x15:
		if (m < 0x10) return opteron ? "G34/C32" : "AM3+";
		if (m < 0x20) return mob ? "FS1r2/FP2" : "FM2";
		if (m >= 0x30 && m < 0x40) return mob ? "BGA FP3" : "FM2+";
		if (m >= 0x60 && m < 0x70) return mob || strstr(name, "FX-") ? "BGA FP4" : strstr(name, "845") || strstr(name, "7680") ? "FM2+" : "AM4";
		if (m >= 0x70) return "BGA FT4";
		return "";
	case 0x16: return m < 0x10 && (strstr(name, "5350") || strstr(name, "5370") || strstr(name, "5150") || strstr(name, "2650") || strstr(name, "3850")) ? "AM1" : "BGA FT3";
	case 0x17: case 0x18:
		if (epyc && (m == 0x01 || m == 0x31)) return "SP3";
		if (tr) return m == 0x31 ? (pro ? "sWRX8" : "sTRX4") : "TR4";
		if (m == 0x11 || m == 0x18) return mob ? "BGA FP5" : "AM4";
		if (m == 0x20) return "BGA FP5";
		if (m == 0x60) return mob ? "BGA FP6" : "AM4";
		if (m == 0x68) return "BGA FP6";
		if (m == 0x90 || m == 0x91) return "BGA FF3";
		if (m == 0xa0) return "BGA FT6";
		return m == 0x01 || m == 0x08 || m == 0x71 ? "AM4" : "";
	case 0x19:
		if (m == 0x01) return "SP3";
		if (m == 0x08) return "sWRX8";
		if (m == 0x11) return "SP5";
		if (m == 0x18) return "sTR5";
		if (m >= 0xa0) return strstr(name, " 8") ? "SP6" : "SP5";
		if (m == 0x21) return "AM4";
		if (m == 0x50) return mob ? "BGA FP6" : "AM4";
		if (m >= 0x40 && m < 0x50) return "BGA FP7";
		if (m >= 0x60 && m < 0x70) return mob ? "BGA FL1" : "AM5";
		if (m >= 0x70 && m < 0x80) return mob ? "BGA FP7/FP8" : "AM5";
		return "";
	case 0x1a:
		if (tr) return "sTR5";
		if (epyc) return m >= 0x40 ? "AM5" : "SP5";
		if (m >= 0x40 && m < 0x50) return mob ? "BGA FL1" : "AM5";
		if (m >= 0x70 && m < 0x80) return "BGA FP11";
		if ((m >= 0x20 && m < 0x30) || (m >= 0x60 && m < 0x70)) return "BGA FP8";
		return "";
	}
	return "";
}

static const char *
socket_intel(int fam, int m, int step, const char *name, const char *x)
{
	bool xeon = strstr(name, "Xeon");
	bool h = *x == 'H', u = *x == 'U' || *x == 'Y';	/* HQ HK HX, U Y */
	bool mm = *x == 'M' || one_of(x, "QM|XM|LM|UM") || strstr(name, " B8") || strstr(name, " B9");
	if (strstr(name, "Celeron 8")) u = true;	/* 847, 877… */
	bool mob = h || u || mm;
	if (fam == 15) return m >= 3 ? "Socket 478/LGA 775" : m == 2 ? "Socket 478" : "Socket 423";
	if (fam != 6) return "";
	switch (m) {
	case 0x0f: case 0x16: case 0x17:
		if (xeon && (strstr(name, "51") || strstr(name, "53") || strstr(name, "52") || strstr(name, "54"))) return "LGA 771";
		if (strstr(name, " T") || strstr(name, " P7") || strstr(name, " P8") || strstr(name, " P9") || strstr(name, " SU") || strstr(name, " L7")) return "Socket P";
		return "LGA 775";
	case 0x1d: return "Socket 604";
	case 0x1a: case 0x2c: return "LGA 1366";
	case 0x1e: return mob ? "Socket G1" : "LGA 1156";
	case 0x25: return strstr(x, "UM") || strstr(x, "LM") ? "BGA 1288" : mob ? "Socket G1" : "LGA 1156";
	case 0x2e: case 0x2f: return "LGA 1567";
	case 0x2a: case 0x3a: return mm ? "Socket G2" : mob ? "BGA 1023" : "LGA 1155";
	case 0x2d: case 0x3e: return strstr(name, "E5-24") ? "LGA 1356" : "LGA 2011";
	case 0x3c: return h ? "BGA 1364" : mob ? "Socket G3" : "LGA 1150";
	case 0x46: return "BGA 1364";
	case 0x45: case 0x3d: return "BGA 1168";
	case 0x47: return mob ? "BGA 1364" : "LGA 1150";
	case 0x3f: case 0x4f: return "LGA 2011-3";
	case 0x56: return "BGA 1667";
	case 0x4e: return *x == 'Y' ? "BGA 1515" : "BGA 1356";
	case 0x5e: return mob ? "BGA 1440" : "LGA 1151";
	case 0x55: return xeon && !strstr(name, "W-2") ? "LGA 3647" : "LGA 2066";
	case 0x8e: return *x == 'Y' ? "BGA 1515" : step >= 11 ? "BGA 1528" : "BGA 1356";
	case 0x9e: return mob ? "BGA 1440" : strstr(name, "7740X") || strstr(name, "7640X") ? "LGA 2066" : "LGA 1151";
	case 0x66: return "BGA 1440";
	case 0xa5: return mob ? "BGA 1440" : "LGA 1200";
	case 0xa6: return "BGA 1528";
	case 0xa7: return "LGA 1200";
	case 0x7d: case 0x7e: return strstr(name, "0G") && !strstr(name, "5G") ? "BGA 1377" : "BGA 1526";
	case 0x8c: return strstr(name, "0G") ? "BGA 1598" : "BGA 1449";		/* 1130G7, 1160G7… son UP4 */
	case 0x8d: return "BGA 1787";
	case 0x97: case 0xb7: return mob ? "BGA 1964" : "LGA 1700";
	case 0xbf: case 0xd7: return mob ? "BGA 1744" : "LGA 1700";
	case 0x9a: case 0xba: return "BGA 1744";
	case 0xac: case 0xaa: case 0xb5: case 0xc5: return "BGA 2049";
	case 0xc6: return mob ? "BGA 2114" : "LGA 1851";
	case 0xbd: return "BGA 2833";
	case 0x6a: return "LGA 4189";
	case 0x8f: case 0xcf: return "LGA 4677";
	case 0xbe: return "BGA 1264";
	case 0x9c: return "BGA 1338";
	case 0x96: return "BGA 1493";
	case 0x7a: return "BGA 1090";
	case 0x5c: return "BGA 1296";
	case 0x37: case 0x4c: return "BGA 1170";
	case 0xcc: case 0xd5: return "BGA";
	}
	return "";
}

void
cpu_socket(const char *vendor, int family, int model, int stepping, const char *name, char *out, size_t cap)
{
	char x[16];
	model_suffix(name, x, sizeof x);
	const char *r = !strcmp(vendor, "GenuineIntel") ? socket_intel(family, model, stepping, name, x)
		      : !strcmp(vendor, "AuthenticAMD") ? socket_amd(family, model, name, x) : "";
	snprintf(out, cap, "%s%s", r, !strncmp(r, "BGA", 3) ? "  (soldado)" : "");
}

/* ------------------------------------------------------------------ */

/* primera carpeta base/PREFIJO* que tenga el archivo file */
static bool
find_in(const char *base, const char *prefix, const char *file, char *out, size_t cap)
{
	DIR *d = opendir(P(base));
	struct dirent *e;
	bool ok = false;
	while (d && !ok && (e = readdir(d))) {
		if (e->d_name[0] == '.' || strncmp(e->d_name, prefix, strlen(prefix))) continue;
		snprintf(out, cap, "%s/%.60s/%s", base, e->d_name, file);
		ok = !access(P(out), R_OK);
	}
	if (d) closedir(d);
	if (!ok) *out = 0;
	return ok;
}

/* un solo proceso que escribe una línea por segundo. El kernel lo mata cuando el menú
 * termina, como sea (cerrar, el mismo icono, SIGTERM): no hay que esperarlo, ni contar
 * con que se entere de que la tubería se cerró */
static void
nv_start(void)
{
	int fd[2];
	if (pipe2(fd, O_CLOEXEC)) return;
	pid_t me = getpid(), pid = fork();
	if (pid == 0) {
		prctl(PR_SET_PDEATHSIG, SIGKILL);
		if (getppid() != me) _exit(0);
		dup2(fd[1], 1);
		int null = open("/dev/null", O_WRONLY);
		if (null >= 0) dup2(null, 2);
		execlp("nvidia-smi", "nvidia-smi", "--query-gpu=utilization.gpu,temperature.gpu",
		       "--format=csv,noheader,nounits", "-l", "1", (char *)NULL);
		_exit(127);
	}
	close(fd[1]);
	if (pid < 0) { close(fd[0]); return; }
	fcntl(fd[0], F_SETFL, O_NONBLOCK);
	g.nv = fd[0];
}

static void
find_sources(void)
{
	char p[128], l[256];
	long long v;
	if (getenv("VANTA_SYSROOT")) find_in("/sys/class/hwmon", "hwmon", "temp1_input", g.cpu_temp, sizeof g.cpu_temp);
	else ui_cpu_temp_path(g.cpu_temp, sizeof g.cpu_temp);
	if (find_in("/sys/class/power_supply", "BAT", "status", g.bat, sizeof g.bat)) *strrchr(g.bat, '/') = 0;
	if (read_ll("/sys/class/powercap/intel-rapl:0/energy_uj", &v))	/* normalmente solo root */
		snprintf(g.rapl, sizeof g.rapl, "/sys/class/powercap/intel-rapl:0/energy_uj");
	if (g.card < 0) return;
	snprintf(p, sizeof p, "/sys/class/drm/card%d/device/hwmon", g.card);
	find_in(p, "hwmon", "temp1_input", g.gpu_temp, sizeof g.gpu_temp);
	snprintf(p, sizeof p, "/sys/class/drm/card%d/device", g.card);
	ssize_t n = readlink(P(p), l, sizeof l - 1);
	if (n > 0) {
		l[n] = 0;
		snprintf(g.pdev, sizeof g.pdev, "%.31s", strrchr(l, '/') ? strrchr(l, '/') + 1 : l);
	}
	snprintf(g.busy, sizeof g.busy, "/sys/class/drm/card%d/device/gpu_busy_percent", g.card);
	if (!read_ll(g.busy, &v)) *g.busy = 0;
	static const char *rc6[] = { "/sys/class/drm/card%d/gt/gt0/rc6_residency_ms", "/sys/class/drm/card%d/power/rc6_residency_ms" };
	for (int i = 0; i < 2 && !*g.rc6; i++) {
		snprintf(g.rc6, sizeof g.rc6, i ? rc6[1] : rc6[0], g.card);
		if (!read_ll(g.rc6, &v)) *g.rc6 = 0;
	}
	if (g.vid == 0x10de && !access(P("/proc/driver/nvidia/version"), R_OK)) {
		nv_start();
	}
}

void
sys_os(void)
{
	char buf[4096] = "";
	FILE *f = fopen(P("/etc/os-release"), "r");
	if (!f) f = fopen(P("/usr/lib/os-release"), "r");
	if (f) { size_t n = fread(buf, 1, sizeof buf - 1, f); buf[n] = 0; fclose(f); }
	os_field(buf, "NAME", sys.name, sizeof sys.name);
	os_field(buf, "ID", sys.id, sizeof sys.id);
	os_field(buf, "ID_LIKE", sys.like, sizeof sys.like);
	if (!*sys.name) snprintf(sys.name, sizeof sys.name, "Linux");
	cut_suffix(sys.name, " GNU/Linux"); cut_suffix(sys.name, " Linux"); cut_suffix(sys.name, "/Linux");
	/* glibc = GNU/Linux; sin ella, BusyBox/Linux o Linux a secas */
	char libc[64] = "", sh[256] = "";
	struct stat st;
	confstr(_CS_GNU_LIBC_VERSION, libc, sizeof libc);
	ssize_t sl = readlink("/bin/sh", sh, sizeof sh - 1);
	if (sl > 0) sh[sl] = 0;
	if (strstr(sys.name, "Linux")) snprintf(sys.os, sizeof sys.os, "%s", sys.name);	/* Linux Mint */
	else snprintf(sys.os, sizeof sys.os, "%s %s", sys.name, *libc ? "GNU/Linux" :
		 strstr(sh, "busybox") || !stat("/bin/busybox", &st) ? "BusyBox/Linux" : "Linux");
}

void
sys_load(void)
{
	char vendor[32] = "";
	int fam = 0, model = 0, step = 0;
	FILE *f;
	sys_os();
	struct utsname u;
	if (!uname(&u)) snprintf(sys.kernel, sizeof sys.kernel, "%s", u.release);

	/* "11th Gen Intel(R) Core(TM) i5-1135G7 @ 2.40GHz" -> "Intel Core i5-1135G7" */
	if ((f = fopen(P("/proc/cpuinfo"), "r"))) {
		char line[2048];	/* la línea de flags es larga */
		while (fgets(line, sizeof line, f)) {
			char *v = strchr(line, ':');
			if (!v) continue;
			v += v[1] == ' ' ? 2 : 1;
			v[strcspn(v, "\n")] = 0;
			if (!strncmp(line, "processor", 9)) sys.threads++;
			else if (sys.threads > 1) continue;
			else if (!strncmp(line, "vendor_id", 9)) snprintf(vendor, sizeof vendor, "%s", v);
			else if (!strncmp(line, "cpu family", 10)) fam = atoi(v);
			else if (!strncmp(line, "model name", 10)) snprintf(sys.cpu, sizeof sys.cpu, "%s", v);
			else if (!strncmp(line, "model", 5)) model = atoi(v);
			else if (!strncmp(line, "stepping", 8)) step = atoi(v);
		}
		fclose(f);
	}
	squeeze(sys.cpu, "(R)"); squeeze(sys.cpu, "(TM)"); squeeze(sys.cpu, "(tm)"); squeeze(sys.cpu, " CPU"); squeeze(sys.cpu, " Processor");
	char *at = strstr(sys.cpu, " @"); if (at) *at = 0;
	char *gen = strstr(sys.cpu, "Gen "); if (gen && gen - sys.cpu < 6) memmove(sys.cpu, gen + 4, strlen(gen + 4) + 1);
	char *pc = strstr(sys.cpu, " with "); if (!pc) pc = strstr(sys.cpu, " w/ ");	/* AMD "... with Radeon Graphics" */
	if (pc) *pc = 0;
	for (char *c = strstr(sys.cpu, "-Core"); c; c = NULL) {		/* "Ryzen 5 5600X 6-Core" */
		while (c > sys.cpu && c[-1] != ' ') c--;
		if (c > sys.cpu) c[-1] = 0;
	}
	/* CPU_SOCKET en vanta.conf manda, por si tu placa es rara */
	const char *force = conf_get("CPU_SOCKET", "");
	if (*force) snprintf(sys.socket, sizeof sys.socket, "%s", force);
	else cpu_socket(vendor, fam, model, step, sys.cpu, sys.socket, sizeof sys.socket);

	gpu_name(sys.gpu, sizeof sys.gpu);
	ram_info(sys.ram, sizeof sys.ram);
	const char *wm = getenv("XDG_CURRENT_DESKTOP");
	snprintf(sys.wm, sizeof sys.wm, "%s", wm && *wm ? wm : "dwl");
	sys.gpu_load = sys.cpu_temp = sys.gpu_temp = -1;
	sys.watts = -1;
	find_sources();
	sys_sample();
}

void
sys_late(void)
{
	long n = count_dirs("/var/db/pkg", 2);				/* Gentoo */
	if (n < 0) n = count_dirs("/var/lib/pacman/local", 1) - 1;	/* Arch (sobra ALPM_DB_VERSION) */
	if (n < 0) {							/* Debian: un .list por paquete */
		DIR *d = opendir("/var/lib/dpkg/info");
		struct dirent *e;
		for (n = 0; d && (e = readdir(d)); ) {
			size_t l = strlen(e->d_name);
			n += l > 5 && !strcmp(e->d_name + l - 5, ".list");
		}
		if (d) closedir(d);
	}
	if (n <= 0) {							/* Alpine */
		FILE *f = fopen("/lib/apk/db/installed", "r");
		char line[256];
		for (n = 0; f && fgets(line, sizeof line, f); ) n += !strncmp(line, "P:", 2);
		if (f) fclose(f);
	}
	sys.pkgs = n;
	real_shell(sys.shell, sizeof sys.shell);
}

/* ------------------------------------------------------------------ */
/* en vivo                                                             */

/* Carga de la GPU sin root: el kernel publica en /proc/PID/fdinfo cuánto tiempo
 * usó cada motor cada programa (i915, xe, amdgpu, nouveau…). Se suman los tuyos. */
static int
engine(const char *name, size_t n)
{
	for (int i = 0; i < g.neng; i++) if (strlen(g.eng[i]) == n && !strncmp(g.eng[i], name, n)) return i;
	if (g.neng == MAX_ENG || n >= sizeof g.eng[0]) return -1;
	snprintf(g.eng[g.neng], sizeof g.eng[0], "%.*s", (int)n, name);
	g.cap[g.neng] = 1;
	return g.neng++;
}

static bool
read_client(int pid, int fd, Client *c)
{
	char p[64], line[160];
	bool id = false, mine = !*g.pdev;
	snprintf(p, sizeof p, "/proc/%d/fdinfo/%d", pid, fd);
	FILE *f = fopen(P(p), "r");
	if (!f) return false;
	memset(c, 0, sizeof *c);
	c->pid = pid;
	c->fd = fd;
	while (fgets(line, sizeof line, f)) {
		if (strncmp(line, "drm-", 4)) continue;
		char *k = line + 4, *v = strchr(k, ':');
		if (!v) continue;
		size_t n = (size_t)(v++ - k);
		int e;
		if (!strncmp(k, "client-id:", 10)) { c->id = strtoul(v, NULL, 10); id = true; }
		else if (!strncmp(k, "pdev:", 5)) mine = !*g.pdev || strstr(v, g.pdev);
		else if (!strncmp(k, "engine-capacity-", 16)) { if ((e = engine(k + 16, n - 16)) >= 0 && atoi(v) > 0) g.cap[e] = atoi(v); }
		else if (!strncmp(k, "engine-", 7)) { if ((e = engine(k + 7, n - 7)) >= 0) c->busy[e] = strtoull(v, NULL, 10); }
		else if (!strncmp(k, "total-cycles-", 13)) { if ((e = engine(k + 13, n - 13)) >= 0) c->total[e] = strtoull(v, NULL, 10); }
		else if (!strncmp(k, "cycles-", 7)) { if ((e = engine(k + 7, n - 7)) >= 0) c->busy[e] = strtoull(v, NULL, 10); }
	}
	fclose(f);
	return id && mine;
}

/* busca quién tiene abierta la GPU: es lo caro, así que solo cada 3 s */
static void
scan_clients(void)
{
	static Client found[MAX_CLIENTS];
	int n = 0;
	uid_t me = getuid();
	DIR *d = opendir(P("/proc"));
	struct dirent *e, *fe;
	while (d && (e = readdir(d)) && n < MAX_CLIENTS) {
		if (!isdigit((unsigned char)e->d_name[0])) continue;
		char p[96], t[64];
		struct stat st;
		snprintf(p, sizeof p, "/proc/%.20s/fd", e->d_name);
		if (stat(P(p), &st) || st.st_uid != me) continue;
		DIR *fd = opendir(P(p));
		while (fd && (fe = readdir(fd)) && n < MAX_CLIENTS) {
			ssize_t l = readlinkat(dirfd(fd), fe->d_name, t, sizeof t - 1);
			if (l < 9) continue;
			t[l] = 0;
			if (strncmp(t, "/dev/dri/", 9)) continue;
			Client c;
			if (!read_client(atoi(e->d_name), atoi(fe->d_name), &c)) continue;
			bool dup = false;	/* el mismo cliente en varios fd */
			for (int i = 0; i < n; i++) dup |= found[i].id == c.id;
			if (dup) continue;
			c.fresh = true;
			for (int i = 0; i < g.ncl; i++)
				if (g.cl[i].id == c.id) { c = g.cl[i]; c.pid = atoi(e->d_name); c.fd = atoi(fe->d_name); }
			found[n++] = c;
		}
		if (fd) closedir(fd);
	}
	if (d) closedir(d);
	memcpy(g.cl, found, sizeof(Client) * (size_t)n);
	g.ncl = n;
}

static int
clients_load(double now)
{
	double dt = now - g.fd_at, busy[MAX_ENG] = { 0 }, best = 0;
	bool first = g.fd_at == 0;
	if (first || now - g.scan_at > 3) { scan_clients(); g.scan_at = now; }
	int alive = 0;
	for (int i = 0; i < g.ncl; i++) {
		Client c, *o = &g.cl[i];
		if (!read_client(o->pid, o->fd, &c) || c.id != o->id) { o->id = ~0ul; continue; }
		alive++;
		for (int e = 0; e < g.neng && !o->fresh && dt > 0; e++) {
			if (c.busy[e] < o->busy[e]) continue;
			double b = (double)(c.busy[e] - o->busy[e]);
			if (c.total[e] > o->total[e]) busy[e] += b / (double)(c.total[e] - o->total[e]);	/* xe: ciclos */
			else if (!c.total[e]) busy[e] += b / (dt * 1e9);					/* ns */
		}
		*o = c;
	}
	g.fd_at = now;
	if (!alive) return -1;
	for (int e = 0; e < g.neng; e++) if (busy[e] / g.cap[e] > best) best = busy[e] / g.cap[e];
	return first ? 0 : best > 1 ? 100 : (int)(best * 100 + 0.5);
}

static void
sample_gpu(double now)
{
	long long v;
	if (*g.gpu_temp && read_ll(g.gpu_temp, &v)) sys.gpu_temp = (int)(v / 1000);
	if (g.nv) {
		char b[512];
		ssize_t n = read(g.nv, b, sizeof b - 1);
		if (n > 0) {
			b[n] = 0;
			while (n && b[n - 1] == '\n') b[--n] = 0;
			char *l = strrchr(b, '\n');
			int u, t;
			if (sscanf(l ? l + 1 : b, "%d, %d", &u, &t) == 2) { sys.gpu_load = u; sys.gpu_temp = t; }
		}
		return;
	}
	if (*g.busy) { if (read_ll(g.busy, &v)) sys.gpu_load = (int)v; return; }
	if (g.card < 0) return;
	int l = clients_load(now);
	if (l < 0 && *g.rc6 && read_ll(g.rc6, &v)) {
		/* Intel sin fdinfo: el tiempo que NO estuvo dormida (tira a exagerar) */
		if (g.rc6_at > 0 && now > g.rc6_at) {
			double idle = (double)(v - g.rc6_ms) / ((now - g.rc6_at) * 1000);
			l = idle >= 1 ? 0 : idle <= 0 ? 100 : (int)((1 - idle) * 100 + 0.5);
		}
		g.rc6_ms = v;
		g.rc6_at = now;
	}
	sys.gpu_load = l;
}

static void
sample_power(double now)
{
	long long v, c;
	char p[128], st[24] = "";
	sys.watts = -1;
	if (*g.bat) {	/* con batería, su descarga = lo que gasta todo el equipo */
		snprintf(p, sizeof p, "%s/status", g.bat);
		FILE *f = fopen(P(p), "r");
		if (f) { if (!fgets(st, sizeof st, f)) *st = 0; fclose(f); }
		if (!strncmp(st, "Discharging", 11)) {
			snprintf(p, sizeof p, "%s/power_now", g.bat);
			if (read_ll(p, &v)) sys.watts = llabs(v) / 1e6;
			else {
				snprintf(p, sizeof p, "%s/current_now", g.bat);
				bool ok = read_ll(p, &c);
				snprintf(p, sizeof p, "%s/voltage_now", g.bat);
				if (ok && read_ll(p, &v)) sys.watts = llabs(c) / 1e6 * (v / 1e6);
			}
			sys.watts_cpu = false;
		}
	}
	if (sys.watts < 0 && *g.rapl && read_ll(g.rapl, &v)) {
		if (g.rapl_at > 0 && now > g.rapl_at && v >= g.rapl_uj) {
			sys.watts = (v - g.rapl_uj) / 1e6 / (now - g.rapl_at);
			sys.watts_cpu = true;
		}
		g.rapl_uj = v;
		g.rapl_at = now;
	}
}

void
sys_sample(void)
{
	double now = now_s();
	FILE *f = fopen(P("/proc/stat"), "r");
	if (f) {
		unsigned long long v[8] = { 0 }, tot = 0;
		if (fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", v, v + 1, v + 2, v + 3, v + 4, v + 5, v + 6, v + 7) == 8) {
			for (int i = 0; i < 8; i++) tot += v[i];
			unsigned long long busy = tot - v[3] - v[4];
			if (g.cpu_total && tot > g.cpu_total && busy >= g.cpu_busy)
				sys.cpu_load = (int)(((busy - g.cpu_busy) * 200 / (tot - g.cpu_total) + 1) / 2);
			if (sys.cpu_load > 100) sys.cpu_load = 100;
			g.cpu_busy = busy;
			g.cpu_total = tot;
		}
		fclose(f);
	}
	if ((f = fopen(P("/proc/meminfo"), "r"))) {
		char line[128];
		long tot = 0, avail = 0, unused = 0, commit = 0;
		while (fgets(line, sizeof line, f)) {
			if (sscanf(line, "MemTotal: %ld", &tot) == 1) continue;
			if (sscanf(line, "MemFree: %ld", &unused) == 1) continue;
			if (sscanf(line, "MemAvailable: %ld", &avail) == 1) continue;
			if (sscanf(line, "Committed_AS: %ld", &commit) == 1) break;
		}
		fclose(f);
		sys.mem_total = tot / 1024;
		sys.mem_used = (tot - avail) / 1024;
		sys.mem_cache = MAX(0, avail - unused) / 1024;	/* se libera sola si hace falta */
		sys.mem_commit = commit / 1024;			/* prometida a los programas, la usen o no */
	}
	struct statvfs vf;
	if (!statvfs("/", &vf)) {
		sys.disk_total = (long)((double)vf.f_blocks * vf.f_frsize / 1048576);
		sys.disk_used = sys.disk_total - (long)((double)vf.f_bavail * vf.f_frsize / 1048576);
	}
	long long t;
	if (*g.cpu_temp && read_ll(g.cpu_temp, &t)) sys.cpu_temp = (int)(t / 1000);
	if (read_ll("/proc/uptime", &t)) sys.uptime = (long)t;
	sample_gpu(now);
	sample_power(now);
}
