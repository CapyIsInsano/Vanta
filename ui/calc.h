/* Calculadora del lanzador: + - * / ^ % ( ), funciones y porcentajes. */
#ifndef VANTA_CALC_H
#define VANTA_CALC_H
#include <stdbool.h>
#include <stddef.h>

/* para la calculadora de verdad: grados, Ans y multiplicar sin signo (2π) */
typedef struct { bool deg; double ans; } CalcOpt;

/* false = no es una cuenta completa. *op dice si hay algo que calcular ("42" a secas no) */
bool calc(const char *s, char *out, size_t cap, bool *op, const CalcOpt *o);

#endif
