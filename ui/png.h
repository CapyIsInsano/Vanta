/* Escribe un PNG sin libpng ni zlib. */
#ifndef VANTA_PNG_H
#define VANTA_PNG_H
#include <stdbool.h>
#include <stdint.h>

/* px = a8r8g8b8; se guarda opaco (RGB). Escribe a un lado y renombra: o queda entero o no queda */
bool png_write(const char *path, const uint32_t *px, int w, int h);

#endif
