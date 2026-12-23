/* vanta-outputs: avisa cuando cambia el conjunto de monitores conectados.
 *   vanta-outputs [ORDEN ARGS...]
 * Por cada cambio escribe una línea y, si le das una orden, la ejecuta y espera.
 * Duerme hasta que el kernel avisa de algo en drm (uevents por netlink, sin
 * libudev ni sondeo) y entonces mira qué salidas hay con una conexión corta a
 * zwlr_output_manager_v1, en un hijo (wl_output no anuncia las apagadas). No se
 * queda ningún cliente de ese protocolo: wlroots 0.20 se cae (assert en
 * head_send_state) con uno permanente al reencender una salida con modo a
 * medida. La otra conexión no enlaza nada: solo sirve para saber cuándo acaba
 * la sesión. Encender, apagar o mover un monitor no cambia el conjunto, así que
 * aplicar un perfil no lo vuelve a disparar.
 * Salida: 0 = se cerró la sesión o ya hay otro; 2 = sin compositor; 3 = sin
 * protocolo; 4 = sin netlink. En un contenedor el kernel puede no mandar nada:
 * entonces solo duerme. */
#include <errno.h>
#include <fcntl.h>
#include <linux/netlink.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#include "wlr-output-management-unstable-v1-protocol.h"

#define QUIET_MS 1000	/* udev y wlroots necesitan su tiempo; un dock conecta varios */
#define AGAIN_MS 2000	/* el EDID puede tardar: si no había cambiado, otra mirada */
#define LOOK_S 5	/* tope de una mirada, por si el compositor no contesta */
#define MAX_HEADS 16
#define SET_CAP (MAX_HEADS * 256)

/* lo que ve la mirada (list_heads): nombre y descripción de cada salida */
typedef struct { char name[64], desc[160]; bool gone; } Head;
static Head heads[MAX_HEADS];
static int nheads;
static struct zwlr_output_manager_v1 *manager;

static long long
now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

static void head_name(void *d, struct zwlr_output_head_v1 *h, const char *s)
{ (void)h; snprintf(((Head *)d)->name, sizeof ((Head *)d)->name, "%s", s); }
static void head_description(void *d, struct zwlr_output_head_v1 *h, const char *s)
{ (void)h; snprintf(((Head *)d)->desc, sizeof ((Head *)d)->desc, "%s", s); }
static void head_physical_size(void *d, struct zwlr_output_head_v1 *h, int32_t w, int32_t ht) { (void)d; (void)h; (void)w; (void)ht; }
static void head_mode(void *d, struct zwlr_output_head_v1 *h, struct zwlr_output_mode_v1 *m) { (void)d; (void)h; (void)m; }
static void head_enabled(void *d, struct zwlr_output_head_v1 *h, int32_t e) { (void)d; (void)h; (void)e; }
static void head_current_mode(void *d, struct zwlr_output_head_v1 *h, struct zwlr_output_mode_v1 *m) { (void)d; (void)h; (void)m; }
static void head_position(void *d, struct zwlr_output_head_v1 *h, int32_t x, int32_t y) { (void)d; (void)h; (void)x; (void)y; }
static void head_transform(void *d, struct zwlr_output_head_v1 *h, int32_t t) { (void)d; (void)h; (void)t; }
static void head_scale(void *d, struct zwlr_output_head_v1 *h, wl_fixed_t s) { (void)d; (void)h; (void)s; }
static void head_finished(void *d, struct zwlr_output_head_v1 *h) { (void)h; ((Head *)d)->gone = true; }
/* se pide la versión 1: no llegan eventos posteriores */
static const struct zwlr_output_head_v1_listener head_listener = {
	.name = head_name, .description = head_description, .physical_size = head_physical_size,
	.mode = head_mode, .enabled = head_enabled, .current_mode = head_current_mode,
	.position = head_position, .transform = head_transform, .scale = head_scale,
	.finished = head_finished,
};

static void
mgr_head(void *d, struct zwlr_output_manager_v1 *m, struct zwlr_output_head_v1 *h)
{
	(void)d; (void)m;
	if (nheads < MAX_HEADS) zwlr_output_head_v1_add_listener(h, &head_listener, &heads[nheads++]);
}
static void mgr_done(void *d, struct zwlr_output_manager_v1 *m, uint32_t serial) { (void)d; (void)m; (void)serial; }
static void mgr_finished(void *d, struct zwlr_output_manager_v1 *m) { (void)d; (void)m; }
static const struct zwlr_output_manager_v1_listener mgr_listener = {
	.head = mgr_head, .done = mgr_done, .finished = mgr_finished,
};

static void
reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver)
{
	(void)d; (void)ver;
	if (!strcmp(iface, zwlr_output_manager_v1_interface.name)) {
		manager = wl_registry_bind(r, name, &zwlr_output_manager_v1_interface, 1);
		zwlr_output_manager_v1_add_listener(manager, &mgr_listener, NULL);
	}
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t name) { (void)d; (void)r; (void)name; }
static const struct wl_registry_listener reg_listener = { .global = reg_global, .global_remove = reg_remove };

static int
by_text(const void *a, const void *b)
{
	return strcmp(a, b);
}

/* en el hijo: escribe en fd el conjunto, ordenado. Devuelve el código de salida */
static int
look(int fd)
{
	struct wl_display *dpy = wl_display_connect(NULL);
	if (!dpy) return 2;
	struct wl_registry *reg = wl_display_get_registry(dpy);
	wl_registry_add_listener(reg, &reg_listener, NULL);
	if (wl_display_roundtrip(dpy) < 0) return 2;
	if (!manager) return 3;
	if (wl_display_roundtrip(dpy) < 0) return 2;
	char line[MAX_HEADS][256];
	int n = 0;
	for (int i = 0; i < nheads; i++)
		if (!heads[i].gone) snprintf(line[n++], sizeof line[0], "%s\t%s\n", heads[i].name, heads[i].desc);
	qsort(line, (size_t)n, sizeof line[0], by_text);
	for (int i = 0; i < n; i++)
		if (write(fd, line[i], strlen(line[i])) < 0) return 2;
	return 0;
}

/* el conjunto conectado. Lo mira un hijo con su propia conexión, que al salir lo
 * libera todo; a los LOOK_S segundos lo mata la alarma. 0 = bien, 2 o 3 = no */
static int
list_heads(char *out)
{
	int fd[2];
	if (pipe(fd)) return 2;
	pid_t pid = fork();
	if (pid == 0) {
		sigset_t set;
		sigemptyset(&set);
		sigaddset(&set, SIGALRM);
		sigprocmask(SIG_UNBLOCK, &set, NULL);
		signal(SIGALRM, SIG_DFL);
		alarm(LOOK_S);
		close(fd[0]);
		_exit(look(fd[1]));
	}
	close(fd[1]);
	size_t len = 0;
	while (len < SET_CAP - 1) {
		ssize_t r = read(fd[0], out + len, SET_CAP - 1 - len);
		if (r > 0) len += (size_t)r;
		else if (!r || errno != EINTR) break;
	}
	out[len] = 0;
	close(fd[0]);
	int st = 0;
	if (pid < 0) return 2;
	while (waitpid(pid, &st, 0) < 0)
		if (errno != EINTR) return 2;
	return WIFEXITED(st) ? WEXITSTATUS(st) : 2;
}

/* avisos del kernel (grupo 1); el de udev, que es otro grupo, no hace falta */
static int
uevent_open(void)
{
	int fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_KOBJECT_UEVENT);
	if (fd < 0) return -1;
	struct sockaddr_nl a = { .nl_family = AF_NETLINK, .nl_groups = 1 };
	if (bind(fd, (struct sockaddr *)&a, sizeof a)) { close(fd); return -1; }
	return fd;
}

/* "acción@ruta\0CLAVE=VALOR\0...": ¿alguna cadena es SUBSYSTEM=drm? */
static bool
is_drm(const char *buf, size_t len)
{
	static const char want[] = "SUBSYSTEM=drm";
	for (size_t i = 0; i < len; ) {
		size_t n = strnlen(buf + i, len - i);
		if (n == len - i) return false;	/* cadena sin terminar: mensaje raro */
		if (n == sizeof want - 1 && !memcmp(buf + i, want, n)) return true;
		i += n + 1;
	}
	return false;
}

/* vacía el socket; true = hay que mirar */
static bool
uevent_read(int fd)
{
	static char buf[8192];	/* el kernel manda como mucho 2 KB de variables más la ruta */
	bool drm = false;
	for (;;) {
		struct sockaddr_nl from = { 0 };
		struct iovec io = { buf, sizeof buf };
		struct msghdr m = { .msg_name = &from, .msg_namelen = sizeof from, .msg_iov = &io, .msg_iovlen = 1 };
		ssize_t n = recvmsg(fd, &m, 0);
		if (n < 0) {
			if (errno == EINTR) continue;
			if (errno == ENOBUFS) { drm = true; continue; }	/* se perdieron avisos */
			return drm;
		}
		/* cualquier programa puede escribirnos: solo vale el kernel */
		if (m.msg_namelen < sizeof from || from.nl_pid != 0 || (m.msg_flags & MSG_TRUNC)) continue;
		if (is_drm(buf, (size_t)n)) drm = true;
	}
}

/* uno por sesión: el candado se suelta solo al morir, y la orden no lo hereda */
static bool
only_one(void)
{
	const char *rt = getenv("XDG_RUNTIME_DIR"), *wd = getenv("WAYLAND_DISPLAY");
	if (!rt || !*rt) return true;
	if (!wd || !*wd) wd = "wayland-0";
	const char *sl = strrchr(wd, '/');
	char path[512];
	snprintf(path, sizeof path, "%s/vanta-outputs-%s.lock", rt, sl ? sl + 1 : wd);
	int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	return fd < 0 || !flock(fd, LOCK_EX | LOCK_NB) || errno != EWOULDBLOCK;
}

static void
notify(char **cmd)
{
	puts("monitores");
	fflush(stdout);
	if (!cmd[0]) return;
	pid_t pid = fork();
	if (pid == 0) {
		execvp(cmd[0], cmd);
		_exit(127);
	}
	if (pid > 0) while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
}

int
main(int argc, char **argv)
{
	(void)argc;
	if (!only_one()) return 0;
	static char set[SET_CAP], seen[SET_CAP];
	int nl = uevent_open();	/* antes de mirar: que no se escape nada */
	if (nl < 0) { fprintf(stderr, "vanta-outputs: sin netlink: %s\n", strerror(errno)); return 4; }
	struct wl_display *dpy = wl_display_connect(NULL);	/* solo para saber cuándo acaba */
	if (!dpy) return 2;
	int rc = list_heads(seen);	/* lo que ya estaba conectado no es un cambio */
	if (rc) return rc;

	long long deadline = -1;	/* cuándo mirar; -1 = dormir */
	bool again = false;
	for (;;) {
		int wait = -1;
		if (deadline >= 0) wait = deadline > now_ms() ? (int)(deadline - now_ms()) : 0;
		struct pollfd p[2] = { { .fd = wl_display_get_fd(dpy), .events = POLLIN }, { .fd = nl, .events = POLLIN } };
		if (poll(p, 2, wait) < 0) {
			if (errno == EINTR) continue;
			return 0;
		}
		/* sin globales enlazados el compositor no manda nada: si hay algo, es el final */
		if (p[0].revents && wl_display_dispatch(dpy) < 0) return 0;
		if (p[1].revents && uevent_read(nl)) {
			deadline = now_ms() + QUIET_MS;
			again = true;
		}
		if (deadline < 0 || now_ms() < deadline) continue;
		deadline = -1;
		if (!list_heads(set) && strcmp(set, seen)) {
			strcpy(seen, set);
			notify(argv + 1);
		} else if (again) {
			again = false;
			deadline = now_ms() + AGAIN_MS;
		}
	}
}
