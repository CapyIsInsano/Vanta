#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "calc.h"

typedef struct { const char *p; bool bad, math, op, pct, deg, loose; int depth; double ans; } P;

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

/* 1.5, .5, 1,234.5 (coma de miles), 1,5 (coma decimal) y 1.5e-7 */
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
	/* un número que no cabe se rechaza: cortado daría otro valor */
	if (n == sizeof b - 1 && (isdigit((unsigned char)*s) || *s == '.' || *s == ',')) c->bad = true;
	if (n && (*s == 'e' || *s == 'E')) {
		size_t k = s[1] == '+' || s[1] == '-' ? 2 : 1;
		if (isdigit((unsigned char)s[k])) {
			while (isdigit((unsigned char)s[k])) k++;	/* largo de "e-123" */
			if (k < sizeof b - n) { memcpy(b + n, s, k); n += k; s += k; }
			else c->bad = true;
		}
	}
	b[n] = 0;
	if (!n || !strcmp(b, ".")) { c->bad = true; return 0; }
	c->p = s;
	return strtod(b, NULL);
}

enum { NOANG, IN, OUT };	/* funciones de ángulos: lo reciben o lo dan */

/* tan(90°) no existe, aunque en coma flotante salga un número enorme */
static double tangent(double x) { return fabs(cos(x)) < 1e-15 ? NAN : tan(x); }

static double power(P *c);

static double
atom(P *c)
{
	static const struct { const char *n; double (*f)(double); int ang; } fn[] = {
		{ "sqrt", sqrt, 0 }, { "raiz", sqrt, 0 }, { "raíz", sqrt, 0 }, { "√", sqrt, 0 }, { "∛", cbrt, 0 }, { "cbrt", cbrt, 0 },
		{ "sen", sin, IN }, { "sin", sin, IN }, { "cos", cos, IN }, { "tan", tangent, IN },
		{ "asen", asin, OUT }, { "asin", asin, OUT }, { "acos", acos, OUT }, { "atan", atan, OUT },
		{ "senh", sinh, 0 }, { "sinh", sinh, 0 }, { "cosh", cosh, 0 }, { "tanh", tanh, 0 },
		{ "ln", log, 0 }, { "log", log10, 0 }, { "log2", log2, 0 }, { "abs", fabs, 0 }, { "exp", exp, 0 },
		{ "round", round, 0 }, { "floor", floor, 0 }, { "ceil", ceil, 0 },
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
		if (eat(c, fn[i].n) && (!isalnum((unsigned char)*c->p) || (fn[i].n[0] & 0x80))) {
			c->op = true;
			ws(c);
			/* sin(45)^2 es el cuadrado del seno; sin 45^2, el seno del cuadrado */
			double x = *c->p == '(' ? atom(c) : power(c), k = c->deg ? M_PI / 180 : 1;
			if (fn[i].ang != IN) return fn[i].f(x) / (fn[i].ang == OUT ? k : 1);
			x = fn[i].f(x * k);
			return fabs(x) < 1e-15 ? 0 : x;		/* sin(pi) */
		}
		c->p = was;
	}
	if (word(c, "pi") || eat(c, "π")) return M_PI;
	if (word(c, "e")) return M_E;
	if (c->loose && word(c, "Ans")) return c->ans;
	c->bad = true;
	return 0;
}

static double
unary(P *c)
{
	if (++c->depth > 200) { c->bad = true; return 0; }
	double v = eat(c, "-") || eat(c, "−") ? -power(c) : eat(c, "+") ? power(c) : atom(c);
	c->depth--;
	return v;
}

static double
power(P *c)
{
	ws(c);
	if (*c->p == '-' || *c->p == '+' || !strncmp(c->p, "−", 3)) return unary(c);	/* -2^2 = -4 */
	double v = unary(c);
	while (eat(c, "!")) { c->op = true; v = v >= 0 && v <= 170 && v == floor(v) ? round(tgamma(v + 1)) : NAN; }
	if (eat(c, "^") || eat(c, "**")) { c->op = true; return pow(v, power(c)); }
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

/* ¿viene algo que se multiplica sin poner el signo? */
static bool
next_to(P *c)
{
	const char *p = c->p;
	return *p == '(' || isalpha((unsigned char)*p) || !strncmp(p, "π", 2) || !strncmp(p, "√", 3) || !strncmp(p, "∛", 3)
		|| (isdigit((unsigned char)*p) && p[-1] == ')');
}

/* dividir entre cero se marca aquí: 1/(1/0) daría 0, que parece un resultado */
static double
divisor(P *c)
{
	double v = factor(c);
	if (v == 0) c->math = true;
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
		else if (eat(c, "/") || eat(c, "÷") || eat(c, ":")) v /= divisor(c);
		else if (eat(c, "%") || word(c, "mod")) v = fmod(v, divisor(c));
		else if (c->loose && next_to(c)) v *= factor(c);	/* 2π, 3(4+1), 2sin(30) */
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
		t = sign * (c->pct ? v * t : t);	/* 200 + 16% = 232 */
		v += t;
		if (fabs(v) < 1e-15 * fabs(t)) v = 0;	/* 0.1 + 0.2 - 0.3 */
		c->op = true;
	}
	c->pct = false;
	c->depth--;
	return v;
}

bool
calc(const char *s, char *out, size_t cap, bool *op, const CalcOpt *o)
{
	P c = { .p = s };
	if (o) { c.loose = true; c.deg = o->deg; c.ans = o->ans; }
	eat(&c, "=");
	double v = sum(&c);
	ws(&c);
	if (op) *op = c.op;
	bool whole = !c.bad && !*c.p;
	if (!whole || c.math || !isfinite(v)) {
		snprintf(out, cap, "%s", whole ? "No se puede calcular" : "");
		return false;
	}
	if (v == 0) v = 0;			/* sin el signo de -0 */
	if (v == floor(v) && fabs(v) < 1e15) snprintf(out, cap, "%.0f", v);
	else snprintf(out, cap, "%.10g", v);
	return true;
}
