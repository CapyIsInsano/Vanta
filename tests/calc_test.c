/* Tabla de casos de ui/calc.c. Una línea por grupo; sale con 1 si alguno falla. */
#include <stdio.h>
#include <string.h>

#include "calc.h"

#define MAL ""				/* a medias o mal escrita: sin resultado ni aviso */
#define ERR "No se puede calcular"	/* bien escrita, pero sin resultado */

enum { LANZ, DEG, RAD };		/* lanzador (sin opciones), o calculadora en grados o radianes */

typedef struct { const char *in, *want; int mode; } Case;

static const Case readme[] = {
	{ "200+16%", "232", LANZ }, { "2π", "6.283185307", RAD }, { "3(4+1)", "15", DEG },
	{ "17 mod 5", "2", LANZ }, { "√(2)", "1.414213562", LANZ }, { 0 },
};
static const Case precedencias[] = {
	{ "2+3*4", "14", LANZ }, { "(2+3)*4", "20", LANZ }, { "10-4-3", "3", LANZ }, { "100/10/2", "5", LANZ },
	{ "-2^2", "-4", LANZ }, { "2^3^2", "512", LANZ }, { "2**10", "1024", LANZ }, { "5!", "120", LANZ },
	{ "200-10%", "180", LANZ }, { "20% de 50", "10", LANZ }, { "3 x 4", "12", LANZ }, { "7%3", "1", LANZ },
	{ "0.1+0.2-0.3", "0", LANZ }, { "1,234.5+1", "1235.5", LANZ }, { "1,5*2", "3", LANZ }, { "=2+2", "4", LANZ },
	{ "(1+2", "3", LANZ }, { "2sin(30)", "1", DEG }, { "Ans+1", "42", DEG }, { "0/5", "0", LANZ }, { 0 },
};
static const Case angulos[] = {
	{ "sin(90)", "1", DEG }, { "cos(180)", "-1", DEG }, { "asin(1)", "90", DEG }, { "sin(30)^2", "0.25", DEG },
	{ "sin(pi/2)", "1", RAD }, { "sin(pi)", "0", RAD }, { "asin(1)", "1.570796327", RAD }, { "atan(1)", "45", DEG }, { 0 },
};
static const Case invalidas[] = {
	{ "", MAL, LANZ }, { "1+", MAL, LANZ }, { "abc", MAL, LANZ }, { "2)", MAL, LANZ }, { "xterm", MAL, LANZ },
	{ "3 x", MAL, LANZ }, { "1..2", MAL, LANZ }, { "2π", MAL, LANZ }, { "Ans", MAL, LANZ }, { "sin", MAL, DEG },
	{ "1/0+", MAL, LANZ }, { "1/0 abc", MAL, LANZ }, { 0 },
};
static const Case cero[] = {
	{ "1/0", ERR, LANZ }, { "-1/0", ERR, LANZ }, { "0/0", ERR, LANZ }, { "1÷0", ERR, DEG }, { "1:0", ERR, LANZ },
	{ "5 mod 0", ERR, LANZ }, { "5%0", ERR, LANZ }, { "5/0%", ERR, LANZ }, { "1/(1/0)", ERR, LANZ },
	{ "(5 mod 0)^0", ERR, LANZ }, { "1/(0.1+0.2-0.3)", ERR, LANZ }, { "1/sin(pi)", ERR, RAD }, { 0 },
};
static const Case infinitos[] = {
	{ "1e308*10", ERR, LANZ }, { "10^400", ERR, LANZ }, { "exp(1000)", ERR, LANZ }, { "1e999", ERR, LANZ },
	{ "0^-1", ERR, LANZ }, { "171!", ERR, LANZ }, { "ln(0)", ERR, LANZ }, { "ln(-1)", ERR, LANZ },
	{ "√(-1)", ERR, LANZ }, { "tan(90)", ERR, DEG }, { "asin(2)", ERR, DEG }, { 0 },
};
/* number() guarda hasta 63 caracteres: lo que no cabe entero no se calcula */
#define Z10 "0000000000"
#define D61 "1" Z10 Z10 Z10 Z10 Z10 Z10
#define D63 D61 "00"
static const Case largos[] = {
	{ D63, "1e+62", LANZ }, { D61 "e1", "1e+61", LANZ }, { D63 "0", MAL, LANZ }, { D63 ".5", MAL, DEG },
	{ D63 ",000", MAL, LANZ }, { D63 "e1", MAL, LANZ }, { D61 "0e1", MAL, LANZ }, { D61 "e-1", MAL, DEG },
	{ "1e" Z10 Z10 Z10 Z10 Z10 Z10 Z10 "1", MAL, LANZ }, { "1+" D63 "e+10", MAL, LANZ }, { 0 },
};

int
main(void)
{
	static const struct { const char *name; const Case *c; } g[] = {
		{ "ejemplos del README", readme }, { "precedencias y formatos", precedencias },
		{ "grados y radianes", angulos }, { "entradas inválidas", invalidas },
		{ "división entre cero", cero }, { "resultados no finitos", infinitos },
		{ "números largos", largos },
	};
	int total = 0;
	for (size_t i = 0; i < sizeof g / sizeof *g; i++) {
		char why[2048] = "";
		for (const Case *c = g[i].c; c->in; c++) {
			CalcOpt o = { .deg = c->mode == DEG, .ans = 41 };
			char out[64] = "basura";
			bool op, r = calc(c->in, out, sizeof out, &op, c->mode == LANZ ? NULL : &o);
			bool want = *c->want && strcmp(c->want, ERR);
			if (r == want && !strcmp(out, c->want)) continue;
			size_t n = strlen(why);
			snprintf(why + n, sizeof why - n, " [%s -> %s '%s', esperaba '%s']", c->in, r ? "true" : "false", out, c->want);
		}
		if (*why) { total++; printf("FALLA   calc: %s:%s\n", g[i].name, why); }
		else printf("ok      calc: %s\n", g[i].name);
	}
	/* op distingue una cuenta de un número suelto (el lanzador no muestra "42 = 42") */
	char out[64];
	bool a = true, b = false;
	calc("42", out, sizeof out, &a, NULL);
	calc("4+2", out, sizeof out, &b, NULL);
	if (a || !b) { total++; puts("FALLA   calc: número suelto: 'op' no distingue 42 de 4+2"); }
	else puts("ok      calc: número suelto");
	return total != 0;
}
