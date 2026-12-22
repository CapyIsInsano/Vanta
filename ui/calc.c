#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "calc.h"

typedef struct { const char *p; bool bad, op, pct; int depth; } P;

static double sum(P *c);

static void ws(P *c) { while (*c->p == ' ') c->p++; }

static bool
eat(P *c, const char *t)
{
	ws(c);
	size_t n = strlen(t);
	if (strncmp(c->p, t, n)) return false;
	c->p += n;
	return true;
}

/* palabra completa: "x" en "3 x 4", pero no en "xterm" */
static bool
word(P *c, const char *t)
{
	const char *was = c->p;
	if (eat(c, t) && !isalpha((unsigned char)*c->p)) return true;
	c->p = was;
	return false;
}

/* 1.5, .5, 1,234.5 (coma de miles) y 1,5 (coma decimal) */
static double
number(P *c)
{
	char b[64];
	size_t n = 0;
	bool dot = false;
	const char *s = c->p;
	for (; n < sizeof b - 1; s++) {
		if (isdigit((unsigned char)*s)) { b[n++] = *s; continue; }
		if (*s == '.' && !dot) { b[n++] = '.'; dot = true; continue; }
		if (*s == ',' && isdigit((unsigned char)s[1]) && !dot) {
			bool miles = isdigit((unsigned char)s[2]) && isdigit((unsigned char)s[3]) && !isdigit((unsigned char)s[4]);
			if (!miles) { b[n++] = '.'; dot = true; }
			continue;
		}
		break;
	}
	b[n] = 0;
	if (!n || !strcmp(b, ".")) { c->bad = true; return 0; }
	c->p = s;
	return strtod(b, NULL);
}

static double raiz(double x) { return sqrt(x); }

static double power(P *c);

static double
atom(P *c)
{
	static const struct { const char *n; double (*f)(double); } fn[] = {
		{ "sqrt", raiz }, { "raiz", raiz }, { "raíz", raiz }, { "√", raiz }, { "sen", sin }, { "sin", sin }, { "cos", cos }, { "tan", tan },
		{ "ln", log }, { "log", log10 }, { "abs", fabs }, { "exp", exp }, { "round", round }, { "floor", floor }, { "ceil", ceil },
	};
	ws(c);
	if (eat(c, "(")) {
		double v = sum(c);
		ws(c);
		if (*c->p == ')') c->p++;
		else if (*c->p) c->bad = true;	/* el paréntesis final se puede omitir */
		return v;
	}
	if (isdigit((unsigned char)*c->p) || *c->p == '.') return number(c);
	for (size_t i = 0; i < sizeof fn / sizeof *fn; i++) {
		const char *was = c->p;
		if (eat(c, fn[i].n) && (!isalpha((unsigned char)*c->p) || !strcmp(fn[i].n, "√"))) {
			c->op = true;
			return fn[i].f(power(c));
		}
		c->p = was;
	}
	if (word(c, "pi") || eat(c, "π")) return M_PI;
	if (word(c, "e")) return M_E;
	c->bad = true;
	return 0;
}

static double
unary(P *c)
{
	if (++c->depth > 200) { c->bad = true; return 0; }
	double v = eat(c, "-") ? -power(c) : eat(c, "+") ? power(c) : atom(c);
	c->depth--;
	return v;
}

static double
power(P *c)
{
	ws(c);
	if (*c->p == '-' || *c->p == '+') return unary(c);	/* -2^2 = -4 */
	double v = unary(c);
	if (eat(c, "^") || eat(c, "**")) { c->op = true; return pow(v, power(c)); }
	if (eat(c, "!")) { c->op = true; return v >= 0 && v <= 170 && v == floor(v) ? round(tgamma(v + 1)) : NAN; }
	return v;
}

/* "%" seguido de otro número es el resto; si no, porcentaje */
static double
factor(P *c)
{
	double v = power(c);
	c->pct = false;
	ws(c);
	if (*c->p == '%') {
		const char *q = c->p + 1;
		while (*q == ' ') q++;
		if (!isdigit((unsigned char)*q) && *q != '(' && *q != '.') { c->p++; c->op = c->pct = true; return v / 100; }
	}
	return v;
}

static double
term(P *c)
{
	double v = factor(c);
	bool pct = c->pct;
	while (!c->bad) {
		ws(c);
		if (c->p[0] == '*' && c->p[1] == '*') break;
		if (eat(c, "*") || eat(c, "×") || word(c, "x") || word(c, "de")) v *= factor(c);
		else if (eat(c, "/") || eat(c, "÷") || eat(c, ":")) v /= factor(c);
		else if (eat(c, "%")) v = fmod(v, factor(c));
		else break;
		c->op = true;
		pct = false;
	}
	c->pct = pct;
	return v;
}

static double
sum(P *c)
{
	if (++c->depth > 200) { c->bad = true; return 0; }
	double v = term(c);
	while (!c->bad) {
		double sign = eat(c, "+") ? 1 : eat(c, "-") || eat(c, "−") ? -1 : 0;
		if (sign == 0) break;
		double t = term(c);
		v += sign * (c->pct ? v * t : t);	/* 200 + 16% = 232 */
		c->op = true;
	}
	c->pct = false;
	c->depth--;
	return v;
}

bool
calc(const char *s, char *out, size_t cap, bool *op)
{
	P c = { .p = s };
	eat(&c, "=");
	double v = sum(&c);
	ws(&c);
	if (op) *op = c.op;
	if (c.bad || *c.p) return false;
	if (isnan(v) || isinf(v)) { snprintf(out, cap, "%s", isnan(v) ? "no existe" : "infinito"); return true; }
	if (fabs(v) < 1e-12) v = 0;		/* sin(pi) */
	if (v == floor(v) && fabs(v) < 1e15) snprintf(out, cap, "%.0f", v);
	else snprintf(out, cap, "%.10g", v);
	return true;
}
