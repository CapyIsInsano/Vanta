/* Calculadora del lanzador: + - * / ^ % ( ), funciones y porcentajes. */
#ifndef VANTA_CALC_H
#define VANTA_CALC_H
#include <stdbool.h>
#include <stddef.h>

/* false = no es una cuenta completa. *op dice si hay algo que calcular ("42" a secas no) */
bool calc(const char *s, char *out, size_t cap, bool *op);

#endif
