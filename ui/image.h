/* Iconos y logos sueltos, para vanta-menu y vanta-popup. */
#ifndef VANTA_IMAGE_H
#define VANTA_IMAGE_H
#include <pixman.h>

/* .png o .svg centrado en px por px, a8r8g8b8 premultiplicado; NULL si no se puede */
pixman_image_t *image_load(const char *path, int px);

#endif
