/* Llama a conf.c desde las pruebas:
 *   conf_set CLAVE VALOR [CLAVE VALOR...]   escribe con conf_set()
 *   conf_set -g CLAVE                       lee con conf_get() */
#include <stdio.h>
#include <string.h>

#include "ui.h"

int
main(int argc, char **argv)
{
	if (argc == 3 && !strcmp(argv[1], "-g")) {
		conf_load();
		puts(conf_get(argv[2], "(defecto)"));
		return 0;
	}
	for (int i = 1; i + 1 < argc; i += 2) conf_set(argv[i], argv[i + 1]);
	return 0;
}
