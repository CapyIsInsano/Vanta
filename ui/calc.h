/* Calculadora del lanzador: + - * / ^ % ( ), funciones y porcentajes. */
#ifndef VANTA_CALC_H
#define VANTA_CALC_H
#include <stdbool.h>
#include <stddef.h>

/* para la calculadora de verdad: grados, Ans y multiplicar sin signo (2π) */
typedef struct { bool deg; double ans; } CalcOpt;

/* false = no hay resultado. out queda vacío si la cuenta está a medias o mal escrita, o con el
 * aviso si no se puede hacer (división entre cero, desbordamiento, fuera de dominio).
 * *op dice si hay algo que calcular ("42" a secas no) */
bool calc(const char *s, char *out, size_t cap, bool *op, const CalcOpt *o);

#endif
