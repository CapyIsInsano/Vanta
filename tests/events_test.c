/* Eventos del calendario (ui/events.c). Una línea por grupo; sale con 1 si alguno falla.
 * Recibe una carpeta vacía donde escribir. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "events.h"

static int mal, total;
static const char *grupo;

static void
check(int ok, int line)
{
	if (ok) return;
	printf("FALLA   eventos: %s: línea %d\n", grupo, line);
	mal++;
	total++;
}
#define CHECK(x) check(!!(x), __LINE__)

static void
fin(void)
{
	if (!mal) printf("ok      eventos: %s\n", grupo);
	mal = 0;
}

static void
put(const char *path, const char *data, size_t n)
{
	FILE *f = fopen(path, "w");
	if (!f) exit(2);
	fwrite(data, 1, n, f);
	fclose(f);
}

static int
same(const char *path, const char *data, size_t n)
{
	char b[4096];
	FILE *f = fopen(path, "r");
	if (!f) return 0;
	size_t got = fread(b, 1, sizeof b, f);
	fclose(f);
	return got == n && !memcmp(b, data, n);
}
#define SAME(p, s) same(p, s, sizeof s - 1)
#define PUT(p, s) put(p, s, sizeof s - 1)

static Event ev(int date, int repeat)
{
	return (Event){ .date = date, .repeat = repeat, .icon = "estrella", .title = "x" };
}

int
main(int argc, char **argv)
{
	if (argc < 2) return 2;
	Event e, all[16];
	char line[EV_LINE + 100];

	grupo = "lectura";
	CHECK(ev_parse("2026-12-24 una pastel ff8800 Cena de  Nochebuena  ", &e));
	CHECK(e.date == 20261224 && e.repeat == EV_ONCE && e.color == 0xff8800ff);
	CHECK(!strcmp(e.icon, "pastel") && !strcmp(e.title, "Cena de  Nochebuena"));
	CHECK(ev_parse("\t2000-02-29\taño\t★\ttema\tÑandú", &e) && e.repeat == EV_YEAR && !e.color);
	CHECK(!strcmp(ev_glyph(e.icon), "★") && strcmp(ev_glyph("casa"), "casa"));
	CHECK(ev_parse("2026-01-01 anual x tema y", &e) && e.repeat == EV_YEAR);
	CHECK(ev_parse("2026-01-01 ano x tema y", &e) && e.repeat == EV_YEAR);
	CHECK(ev_parse("2026-01-01 semana x tema y", &e) && e.repeat == EV_WEEK);
	CHECK(ev_parse("2026-01-01 mes x tema y", &e) && e.repeat == EV_MONTH);
	fin();

	grupo = "líneas malas";
	static const char *const bad[] = {
		"", "   ", "# 2026-01-01 una x tema comentario", "2026-01-01 una x tema", "2026-01-01 una x tema    ",
		"2026-1-01 una x tema t", "2026-02-29 una x tema t", "2026-13-01 una x tema t", "2026-04-31 una x tema t",
		"+026-01-01 una x tema t", "2026-01-01x una x tema t", "2026-01-01 diario x tema t", "2026-01-01 una x rojo t",
		"2026-01-01 una x 12345 t", "2026-01-01 una x 1234567 t", "2026-01-01 una iconodemasiadolargo tema t",
		"2026-01-01 una x tema mal\xff utf8", "2026-01-01 una x tema corta\xc3", "2026-01-01 una x tema \xc0\xaf",
		"2026-01-01 una x tema \x1b[31m",
	};
	for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) CHECK(!ev_parse(bad[i], &e));
	memset(line, 'a', sizeof line);
	memcpy(line, "2026-01-01 una x tema ", 22);
	line[EV_LINE] = 0;
	CHECK(!ev_parse(line, &e));
	line[EV_LINE - 1] = 0;
	CHECK(ev_parse(line, &e));
	char t[64];
	CHECK(ev_clean(t, sizeof t, "  a\nb\tc\x7f  ") && !strcmp(t, "a b c"));
	CHECK(!ev_clean(t, sizeof t, " \n\t "));
	CHECK(ev_clean(t, 4, "aañ") && !strcmp(t, "aa"));	/* no parte la ñ */
	e = ev(20260105, EV_WEEK);
	strcpy(e.title, "uno\ndos");
	e.color = 0x0a0b0cff;
	CHECK(ev_format(line, sizeof line, &e) && !strcmp(line, "2026-01-05 semana estrella 0a0b0c uno dos"));
	strcpy(e.title, "   ");
	CHECK(!ev_format(line, sizeof line, &e));
	strcpy(e.title, "t");
	strcpy(e.icon, "a b");
	CHECK(!ev_format(line, sizeof line, &e));
	fin();

	grupo = "repeticiones";
	e = ev(20260110, EV_ONCE);
	CHECK(ev_next(&e, 20260101) == 20260110 && ev_next(&e, 20260110) == 20260110 && !ev_next(&e, 20260111));
	e = ev(20261224, EV_WEEK);
	CHECK(ev_next(&e, 20200101) == 20261224 && ev_next(&e, 20261225) == 20261231 && ev_next(&e, 20270101) == 20270107);
	CHECK(ev_next(&e, 20270318) == 20270318 && ev_next(&e, 20270404) == 20270408);	/* con cambio de horario */
	e = ev(20260131, EV_MONTH);
	CHECK(ev_next(&e, 20260101) == 20260131 && ev_next(&e, 20260201) == 20260331 && ev_next(&e, 20260401) == 20260531);
	CHECK(ev_next(&e, 20261201) == 20261231 && ev_next(&e, 20270101) == 20270131);
	e = ev(20240229, EV_YEAR);
	CHECK(ev_next(&e, 20230101) == 20240229 && ev_next(&e, 20240301) == 20250228 && ev_next(&e, 20250228) == 20250228);
	CHECK(ev_next(&e, 20250301) == 20260228 && ev_next(&e, 20280101) == 20280229 && ev_next(&e, 20280228) == 20280229);
	CHECK(ev_next(&e, 21000101) == 21000228);
	e = ev(20261225, EV_YEAR);
	CHECK(ev_next(&e, 20251225) == 20261225 && ev_next(&e, 20261226) == 20271225);
	CHECK(ev_days(19700101) == 0 && ev_date(ev_days(20240228) + 1) == 20240229 && ev_date(ev_days(20261231) + 1) == 20270101);
	fin();

	grupo = "Pascua y fechas incluidas";
	CHECK(ev_easter(2000) == 20000423 && ev_easter(2024) == 20240331 && ev_easter(2025) == 20250420);
	CHECK(ev_easter(2026) == 20260405 && ev_easter(2027) == 20270328 && ev_easter(2038) == 20380425);
	Event b[EV_BUILTINS];
	int world = ev_builtins(2026, false, b, EV_BUILTINS), mx = ev_builtins(2026, true, b, EV_BUILTINS);
	CHECK(world == 18 && mx == 27);
	int found = 0;
	for (int i = 0; i < mx; i++) {
		CHECK(b[i].builtin && b[i].color && *b[i].title && *b[i].icon);
		if (!strcmp(b[i].title, "Día del Programador")) found += b[i].date == 20260913;
		if (!strcmp(b[i].title, "Viernes Santo")) found += b[i].date == 20260403;
		if (!strcmp(b[i].title, "Cumpleaños de Richard Stallman")) found += b[i].date == 20260316;
		if (!strcmp(b[i].title, "Cumpleaños de Linus Torvalds")) found += b[i].date == 20261228;
	}
	CHECK(found == 4);
	ev_builtins(2024, false, b, EV_BUILTINS);
	CHECK(b[world - 3].date == 20240912);
	unsetenv("LC_ALL");
	unsetenv("LC_TIME");
	setenv("LANG", "es_MX.UTF-8", 1);
	CHECK(ev_mx());
	setenv("LC_TIME", "es_ES.UTF-8", 1);
	CHECK(!ev_mx());
	setenv("LC_ALL", "es_MX", 1);
	CHECK(ev_mx());
	setenv("LC_ALL", "C", 1);
	CHECK(!ev_mx());
	fin();

	grupo = "guardar, cambiar y borrar";
	char p[600], real[600];
	snprintf(p, sizeof p, "%s/nueva/vanta/eventos.txt", argv[1]);
	CHECK(ev_load(p, all, 16) == 0);
	CHECK(ev_save(p, NULL, "2026-01-01 una x tema uno") == 0 && ev_load(p, all, 16) == 1);
	CHECK(ev_save(p, "2026-01-01 una x tema uno", NULL) == 0 && ev_load(p, all, 16) == 0);

	/* comentarios, basura, CRLF, nulos y sin salto final: todo queda igual */
	snprintf(p, sizeof p, "%s/e.txt", argv[1]);
#define HEAD "# mis cosas\n\nbasura \xff\x01\nnul\0o\n"
#define A "2026-01-01 una x tema A"
#define B "2026-02-02 mes x tema B"
	PUT(p, HEAD A "\r\n" B);
	chmod(p, 0640);
	CHECK(ev_load(p, all, 16) == 2 && !strcmp(all[0].line, A) && !strcmp(all[1].line, B));
	CHECK(ev_save(p, A, A "2") == 0 && SAME(p, HEAD A "2\r\n" B));
	CHECK(ev_save(p, NULL, "2026-03-03 una x tema C") == 0 && SAME(p, HEAD A "2\r\n" B "\n2026-03-03 una x tema C\n"));
	CHECK(ev_save(p, B, NULL) == 0 && SAME(p, HEAD A "2\r\n2026-03-03 una x tema C\n"));
	CHECK(ev_save(p, B, B) == EV_GONE && ev_save(p, B, NULL) == EV_GONE && SAME(p, HEAD A "2\r\n2026-03-03 una x tema C\n"));
	struct stat st;
	CHECK(!stat(p, &st) && (st.st_mode & 0777) == 0640);
	PUT(p, A "\n" A "\n");	/* repetidas: solo una */
	CHECK(ev_save(p, A, NULL) == 0 && SAME(p, A "\n"));
	PUT(p, "\xef\xbb\xbf" A "\n");
	CHECK(ev_load(p, all, 16) == 1 && ev_save(p, all[0].line, B) == 0 && SAME(p, "\xef\xbb\xbf" B "\n"));
	fin();

	grupo = "enlaces y fallos";
	snprintf(real, sizeof real, "%s/real.txt", argv[1]);
	snprintf(p, sizeof p, "%s/enlace.txt", argv[1]);
	PUT(real, A "\n");
	CHECK(!symlink(real, p) && ev_save(p, NULL, B) == 0);
	CHECK(!lstat(p, &st) && S_ISLNK(st.st_mode) && SAME(real, A "\n" B "\n"));
	snprintf(p, sizeof p, "%s/roto.txt", argv[1]);
	CHECK(!symlink("/no/existe", p) && ev_save(p, NULL, B) == -1 && !lstat(p, &st) && S_ISLNK(st.st_mode));
	CHECK(ev_save(argv[1], NULL, B) == -1 && ev_load(argv[1], all, 16) == -1);
	if (geteuid()) {	/* root se salta los permisos */
		snprintf(p, sizeof p, "%s/ro", argv[1]);
		mkdir(p, 0755);
		snprintf(p, sizeof p, "%s/ro/eventos.txt", argv[1]);
		PUT(p, A "\n");
		snprintf(real, sizeof real, "%s/ro", argv[1]);
		chmod(real, 0500);
		CHECK(ev_save(p, A, NULL) == -1 && ev_save(p, NULL, B) == -1 && SAME(p, A "\n"));
		chmod(real, 0755);
		chmod(p, 0);
		CHECK(ev_save(p, NULL, B) == -1);
		chmod(p, 0644);
		CHECK(SAME(p, A "\n"));
	}
	fin();

	return total != 0;
}
