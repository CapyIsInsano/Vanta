# Cambios de Vanta

Cada versión tiene nombre. Esta misma lista sale en Ajustes > Créditos.

## 0.9.1 · Nochebuena (2026-12-24)

- **Brillo sin filas repetidas:** la pantalla del portátil ya no sale dos veces y el monitor externo vuelve a tener su barra (y sus teclas).
- **Energía** con cajas como las de Diagnóstico: batería en números grandes y una barra de bloques por monitor.
- **Perfiles de energía** con botones y solo los que tu equipo tiene. Se pueden quitar en Ajustes > Complementos.
- **Horizonte** rediseñado: hora en números de segmentos y el clima, el día, el calendario y los días cada uno en su caja.
- **Programas en segundo plano** (Steam, Discord, Spotify…) en la barra. Clic para abrirlos, clic derecho para su menú. Se quita en Ajustes > Complementos.
- **Tema navidad:** se pone solo en diciembre y luego vuelve el tuyo. Si eliges otro, se respeta. También lo puedes poner cuando quieras en Ajustes > Apariencia.
- **Solo con el tema navidad:** foquitos en la barra, nieve en el escritorio y sobre el lanzador, y en Horizonte la cuenta atrás para Navidad con foquitos en el 24 y el 25. Con batería la nieve se detiene y los foquitos quedan fijos.
- El icono de Telegram en la barra ya es el suyo.
- **Fondos nuevos** de Vanta en varios colores; el de fábrica es el rojo. Si ya tenías fondo, no se te cambia.
- **Logo de Vanta** en Ajustes > Créditos y como icono de Ajustes en el lanzador.
- El tema navidad de diciembre **trae su fondo**, y luego vuelve el tuyo.
- **Eventos en Horizonte:** agrega los tuyos con título, icono, color y repetición (semanal, mensual o anual). Se guardan en `~/.config/vanta/eventos.txt`, que también puedes editar a mano.
- **Más fechas en el calendario:** festivos y días especiales, y los de México si tu sistema está en español de México, además de los cumpleaños de Linus Torvalds y Richard Stallman. Se quitan en Ajustes > Complementos.
- **Menú de apagado nuevo**, con botones grandes y tu foto de perfil (`~/.config/vanta/face`). Sonido, Wi-Fi, Bluetooth y Notificaciones llevan ahora las mismas cajas que Diagnóstico.
- Con el tema navidad, el escritorio activo se marca con un **copo de nieve**.
- El puntero del ratón ya no desaparece al cerrar un menú de la barra.

## 0.9 · Horizonte (2026-12-24)

- **Horizonte:** clic en la hora abre un panel nuevo con el día en 24 horas, el calendario y el clima. La silueta es la temperatura; pasa el puntero para ver cada hora.
- **Días que giran:** elige un día en la lista o en el calendario y todo el panel cambia a ese día. Trae los dos anteriores, hoy y los seis que siguen.
- **Apagar la pantalla** tras un rato sin tocar nada, con su propio tiempo aparte del bloqueo (Ajustes > Complementos).
- **No apagar la pantalla:** un interruptor en el menú de energía, para ver películas. Mientras está puesto sale una taza en la barra; clic para quitarlo.
- **Aviso de lluvia** junto a la hora, si va a llover en las próximas 3 horas (opcional).
- **Un solo menú de energía**, el de la barra, que ahora también se maneja con flechas y Enter.
- **Volumen y micrófono** con los bloques inclinados de Vanta.
- **Calculadora:** elevar un resultado negativo ya da bien (2-7= y x² es 25), `Ans` es siempre lo último que mostró "=" y un número larguísimo ya no puede cerrarla, ni al lanzador.
- **Portapapeles:** dos copias casi a la vez ya no se pisan.
- El nombre de una distro con apóstrofo ya sale completo.

## 0.8.2 · Blindaje (2026-12-23)

- **Perfiles de monitores:** cada conjunto de monitores recuerda su acomodo y se aplica solo al conectar o desconectar.
- **Barra nítida** en pantallas con escala.
- **Ajustes:** la barra de desplazamiento ya se puede agarrar y arrastrar.
- **Otras distros:** con `DWL_SRC`, `vanta-dwl apply` compila tu propio dwl.
- **Instalar en tu carpeta** ya no pide `sudo`.
- La calculadora avisa cuando una cuenta no se puede hacer (1/0).
- El nombre de una red ya no puede meter órdenes en la barra.
- **Más privado:** el historial de avisos, las notas y tu ubicación solo los puedes leer tú.
- Los módulos apagados y el widget de música gastan menos.
- **Pruebas:** `tests/run.sh` revisa lo principal sin tocar tu sesión.
- **Pantallas de alta resolución:** Ajustes, los menús y los widgets se ven nítidos con escala.
- **Acentos y ñ** con teclas muertas en todos los campos de texto.
- **Menú del wifi:** no se congela mientras conecta, dice por qué falló, y la clave ya no se ve en la lista de procesos.
- **Pantallas:** después de Aplicar pregunta si conservas los cambios. Si no contestas en 15 segundos, vuelve a como estaba, aunque hayas apagado el monitor de Ajustes.
- **Iconos SVG en la barra:** busca los iconos igual que el lanzador.
- **Luz nocturna** según el sol de tu ciudad; sin ciudad, con el horario NIGHT_FROM y NIGHT_TO.
- **Energía:** `vanta-power` funciona con systemd o elogind, y avisa si algo falla.
- **Actualizador:** si una actualización se queda a medias, la próxima vez la termina.
- `vanta.conf` ya no se daña ni pierde cambios cuando dos programas lo guardan a la vez (`vanta-conf set`).
- Mover el volumen o el brillo ya no lanza un proceso por cada píxel.
- **Suspender siempre bloquea antes:** si no se puede bloquear, avisa y no suspende.
- **Cerrar sesión, reiniciar y apagar** piden confirmación en los dos menús de energía.
- Los widgets ya no se cierran solos al usar muchos tamaños distintos.
- **Brillo:** un monitor en 0 ya no desaparece, las teclas rápidas no pierden pasos y el menú abre sin esperar a los monitores. Vanta Modules admite seis.
- **Atajos largos:** Ajustes ya no los recorta, y solo dice "guardado" si se guardó.
- **Ajustes no se congela** al buscar tu ciudad, las actualizaciones o las dependencias.
- **Barra:** aguanta nombres con caracteres rotos, ya no pierde avisos de dwl ni se queda colgada esperando a otro programa.
- **`vanta-dwl apply`:** si la compilación falla, deja tu configuración como estaba.
- **Emojis** también cuando instalas en tu carpeta.
- El instalador sigue aunque falle la fuente de iconos.
- Los textos recortados ya no parten una letra con acento.
- Quitados `vanta-keys` (ahora es `vanta-dwl`), el ejemplo viejo de `config.h` y ocho capturas sin uso.

## 0.8.1 · Ramas (2026-12-22)

- **Vista de escritorios** con Mod+Tab: todos tus escritorios a la vez, con la app que hay en cada uno y el lugar que ocupa cada ventana. Ve con un clic, con las flechas y Enter, o con el número. "Escritorio anterior" pasó a Mod+Shift+Tab. Hay que correr `vanta-dwl apply` y volver a entrar.
- **Mapa de distros corregido:** Guix ya no sale como hija de NixOS (es independiente), y se arregló de dónde vienen SUSE, antiX, MX, Porteus, siduction, BunsenLabs, Flatcar, LineageOS y Bazzite, además de varios años.
- **365 distros** en el mapa, entre ellas Tinfoil Hat, Lunar, Source Mage, MagOS y toda la familia de Linux From Scratch (BLFS, CLFS, HLFS, MLFS, GLFS y SLFS).
- **GNU/Linux y Linux a secas, separados:** las que usan el kernel con otras utilidades (Chimera, Alpine, KISS, Android) tienen su propia rama, y abajo dice cuáles usan.
- **111 logos más**, entre ellos Pentoo, Funtoo, Exherbo, Feren y KISS.
- Un "~" antes del año quiere decir que es aproximado.
- **El mapa ya es una app:** "Mapa de distros" en el lanzador (`vanta-distros`), y se sigue abriendo desde tu distro en el menú del sistema.
- **Buscador en el mapa:** por nombre, familia (debian la remarca y pone abajo todas sus derivadas), estado (muertas), año (2002) o gestor (pacman). También se combinan: "arch muertas". Basta con empezar a escribir.
- **Estadísticas:** cuántas distros hay, una barra de cuatro colores (activas, en pausa, muertas y desconocidas), las familias más grandes y los gestores más usados.
- **Fichas:** doble clic en una distro para ver su logo, descripción, años, origen, gestor y estado. "Obtener ficha" la guarda como imagen en Descargas/Vanta, con los colores de tu tema.
- Los datos viven en `distros/info` y los logos en `distros/logos`, un archivo por distro. Puedes agregar o corregir distros en `~/.config/vanta/distros`.

## 0.8 · Engranaje (2026-12-22)

- **Vanta Modules:** una ventana con todo lo que se prende y apaga (reloj, clima, sistema, calendario, música, notas, red, batería, volumen y brillo, Bluetooth, luz nocturna y temporizador), cada uno con su dato en vivo. Apagar un módulo quita todo lo suyo: barra, menú y widget. Se abre desde el lanzador o con el engranaje del diagnóstico.
- **Barra donde quieras:** arriba, abajo, izquierda o derecha, y se mueve al instante. Los menús, avisos y widgets la siguen.
- **Portapapeles nuevo:** lista, buscador y vista previa, con copiar, editar, ajustar líneas y borrar. Reconoce enlaces, correos, colores, rutas y código. Lo que copias dos veces ya no se repite.
- **Calculadora nueva:** botones para el mouse, modo científico (grados o radianes, potencias, raíces, logaritmos, factorial) e historial. Con el teclado sigue funcionando todo.
- El portapapeles, la calculadora, Vanta Modules y Ajustes se agarran del encabezado y se mueven. El teclado va a la ventana que tenga el mouse encima.
- **Mapa de monitores** en Ajustes > Pantallas: arrástralos para acomodarlos.
- **Widget de batería** en el escritorio. En una PC de torre solo dice AC.
- **Temporizador** en la barra, con pausa y aviso al terminar.
- **RAM en tres tonos** en el diagnóstico: en uso, caché y confirmada.
- **Logos de 43 distros más** en el mapa, con los colores del tema. En ~/.config/vanta/distros puedes poner los tuyos.
- Arreglos: los ajustes ya no se pierden si el disco está lleno, y respetan un vanta.conf enlazado desde tus dotfiles.
- README nuevo y esta lista de cambios dentro de Ajustes.

## 0.7.1 · Cristal (2026-12-22)

- Transparencia del fondo de los widgets, de todos a la vez o uno por uno.
- Los números de CPU y GPU del menú del sistema van inclinados y parpadean al llegar al 100 %.

## 0.7 · Raíces (2026-12-22)

- Menú del sistema nuevo: gráfica de GPU, CPU y GPU en siete segmentos y un diagnóstico completo, con el socket del procesador.
- Mapa de distros: tu distro con todo su camino marcado, para arrastrar y acercar.
- Lanzador propio en C, con cuentas incluidas. Ya no hacen falta fuzzel ni bc.
- Arreglos en los atajos, la temperatura de CPUs AMD, las redes guardadas y el gasto de CPU de las ventanas.

## 0.6.1 · Dueto (2026-12-22)

- Cada widget puede ir en el monitor que quieras; el editor se abre en todos a la vez.
- Si desconectas un monitor, sus widgets pasan al otro y regresan solos.

## 0.6 · Mural (2026-12-22)

- Widgets en el escritorio: reloj, sistema, clima, calendario, música y notas, con su editor.
- Tema vanta (negro y rojo), el nuevo por defecto.
- Fondos incluidos, que se copian sin repetir ni pisar los tuyos.

## 0.5.1 · Inventario (2026-12-15)

- Ajustes > Dependencias: qué usa Vanta, para qué sirve y si lo tienes instalado.

## 0.5 · Faro (2026-12-15)

- Brillo por monitor, también en pantallas externas con ddcutil.
- Historial de notificaciones y aviso de batería baja.
- Batería de los aparatos Bluetooth, tipo y velocidad de la RAM, y botones para elegir tus apps.

## 0.4.3 · Lija (2026-12-15)

- Desplazamiento suave en Ajustes y varios cierres inesperados corregidos.

## 0.4.2 · Recorte (2026-12-15)

- Capturas: eliges el área con calma y Espacio captura. Foto de perfil redonda.

## 0.4.1 · Placa (2026-12-15)

- El nombre de tu tarjeta gráfica sale completo, sin instalar nada más.

## 0.4 · Candado (2026-12-15)

- Bloqueo de pantalla, avisos de volumen y brillo, y fondos de video.
- Clic en tu distro para ver la info del sistema. Mod+B oculta la barra.
- Separación y borde también con una sola ventana.

## 0.3.1 · Rótulo (2026-12-14)

- La barra enseña el icono y el nombre de la app, no el título entero.

## 0.3 · Paleta (2026-12-14)

- Menús debajo de cada icono de la barra.
- Temas, notificaciones, capturas y cursores.
- Bordes y separación entre ventanas.

## 0.2 · Puerta (2026-12-14)

- Lanzador, selector de fondos y Ajustes con pestañas.
- Atajos de teclado editables sin tocar el código de dwl.

## 0.1 · Viga (2026-12-14)

- La barra: flotante, redondeada y con la hora o tu distro al centro.
