# Pruebas

    tests/run.sh

Una línea por prueba (`ok`, `FALLA` u `omitida`); sale con 1 si algo falla. Usa solo `sh`, `cc` y
`git`, en una carpeta temporal: sin Wayland, red, root ni Vanta instalada.

Cubre: sintaxis de los scripts (con `dash` y `shellcheck` si están), `vanta-conf`, que `conf_set` de
C escriba igual y no pise sus cambios (necesita `make` y las librerías de `ui/`), la calculadora,
los eventos del calendario, `vanta-update` contra un repositorio local, las fichas de `distros/info` y los enlaces del README.
No cubre las ventanas.
