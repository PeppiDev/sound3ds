# Historial de cambios

## [1.1.0] - 2026-12-30

### Añadido
- **Local muestra hasta 10.000 canciones** (antes 2.000). Si hay más, avisa cuántas quedaron fuera.
- **Biblioteca preparada en el PC**: con la tarjeta SD en el computador, Sound3DS Share 1.4.0 puede leer la música y dejar la lista hecha, para que la consola no tenga que leer las canciones una por una.

### Cambiado
- **Local abre al instante** con la lista guardada, y busca las canciones nuevas o borradas mientras se usa.
- **La primera vez ya no hay que esperar a que se lea todo**: las canciones aparecen por el nombre del archivo apenas se recorren las carpetas. Después se leen los datos, empezando por lo que está en pantalla. Mientras tanto, el álbum y el artista de cada carpeta se toman de una de sus canciones y se corrigen si no calzan.
- Lo leído se guarda cada cierto rato: cerrar la app a medias ya no obliga a empezar de cero. Al actualizar desde la 1.0.0 se aprovecha lo que ya estaba leído.
- La lista ocupa menos memoria y los favoritos se buscan más rápido.

### Corregido
- Al llegar al límite de canciones, las demás no aparecían y no había ningún aviso.
- Un MP3 con la duración mal escrita en sus etiquetas podía mostrar una duración de semanas.

## [1.0.0] - 2026-12-25

### Añadido
- **Modo segundo plano (beta)**: la música sigue en el menú HOME y dentro de los juegos. En Local, **(Y)** → **Usar esta lista en segundo plano** toma el álbum, la playlist o la lista que se ve (hasta 200 canciones). Cada canción se convierte **una sola vez** a un formato liviano que queda guardado en la SD; se puede seguir usando la app mientras tanto y, si la consola se apaga, al volver a abrir Sound3DS se ofrece seguir donde quedó. Sound3DS Share 1.3.0 puede enviarlas ya convertidas. Las versiones livianas no aparecen en la biblioteca: las canciones que ya tienen una llevan un punto en la lista, y en Configuración → **Reproducción** → **Música de segundo plano** se pueden ver o borrar. Se activa en Configuración → **Reproducción** (antes de activarlo muestra un aviso con sus límites) y se controla con SELECT + A (pausa), X (siguiente), Y (anterior) y B (salir). Necesita Luma3DS con **Enable loading external FIRMs and modules** y **Enable game patching**. Desde **Configuración → Segundo plano** se elige qué suena: un álbum, una playlist o todo lo ya preparado. Mientras está activo, reproducir algo en Sound3DS avisa que sonarían a la vez y ofrece detenerlo.
- **Letras de canciones en Local**: el botón del **micrófono**, junto a la barra de búsqueda (o el analógico hacia arriba), cambia la lista por la letra de lo que suena. Si trae tiempos, resalta la línea que se canta y avanza sola; si no, se mueve con el lápiz, la cruceta o el analógico. Lee un archivo `.lrc` con el mismo nombre junto a la canción, o la letra guardada dentro del MP3 o FLAC. Sound3DS Share 1.3.0 las envía junto con la música y puede buscarlas en internet. Si los tiempos de una letra no calzan, **− / +** arriba (o la cruceta a los lados) la atrasa o adelanta de a 0,1 s, y el ajuste se recuerda para esa canción.
- **Ecualizador**: en Configuración → **Reproducción**, con los preajustes **Graves**, **Agudos**, **Voz**, **Rock** y **Parlante** (quita los graves que los parlantes de la consola no pueden tocar y sube el resto). Vale para toda la música: Local, SoundCloud, servidor, Bandcamp y radios.
- **Volumen parejo entre canciones**: en la misma página. Lleva todas las canciones al mismo nivel sin distorsionar. Usa la etiqueta ReplayGain si la canción la tiene; si no, la consola la mide mientras suena la primera vez y lo recuerda para las siguientes. Ninguna de las dos funciones se aplica en el modo segundo plano.
- **Visualizadores nuevos**: cinco diseños (**Barras**, **Espejo**, **Onda**, **Neón** y **Jardín**). Cada tema trae el suyo, y en Configuración → **Pantalla** se puede fijar uno para todos; mientras se elige, la pantalla de arriba lo muestra en vivo. Y2K Tunes y Pocket LCD conservan su visor LED.
- **Visualizador en Local**: el **analógico hacia abajo** (o Configuración → Pantalla) cambia las carátulas de arriba por el reproductor con el visualizador. Al cambiar de álbum, las carátulas vuelven unos segundos.
- **Juego de ritmo**: las notas salen de los golpes de la canción que suena (graves a la izquierda, agudos a la derecha) y se tocan con **←**, **↑**, **X** y **A**. Funciona con la música de Local y con la de internet, menos las radios, y la misma canción da siempre las mismas notas. Tres dificultades (**Fácil** usa dos carriles), combo, nota final y récord por canción. Cada partida empieza la canción desde el principio; **START** pausa. Si tus toques caen siempre un poco antes o después, el juego se ajusta solo de una canción a la siguiente.
- **Salto**: el cubo corre y los obstáculos llegan con los golpes de la canción; se saltan con un solo botón (**A**). Usa el mismo análisis que el juego de ritmo, con sus tres dificultades y un récord por canción.
- **Rompediscos**: un rompebloques con el analógico (**X** lanza el disco). Los bloques laten con la música, romperlos justo en un golpe vale doble, y algunos sueltan mejoras: barra ancha, tres discos, disco de fuego o una vida. Se puede jugar sin música.
- **Icono nuevo** en el menú HOME: Cubo con audífonos.
- **Bienvenida**: la primera vez que se abre esta versión se elige idioma (parte con el de la consola) y tema, se explica de dónde puede salir la música y cómo conectar cada servicio con Sound3DS Share, con lector de QR ahí mismo. Se puede omitir y volver a ver desde Configuración → **Pantalla**. A quien actualiza también le sale una vez, con el idioma y el tema que ya tenía.
- **Elegir el minijuego**: en Configuración → **Juegos** se elige cuál de los cuatro abre el botón del mando, y la dificultad de Ritmo y Salto.
- **Temporizador para dormir**: en Configuración → **Reproducción** se elige 15, 30, 60 o 90 minutos, o **Fin** (al terminar la canción). Al cumplirse, la música queda en pausa; por tiempo, el volumen baja de a poco en los últimos 20 segundos. Funciona con la tapa cerrada y en todos los modos. No se guarda: vale hasta que se cumple o se cierra la app.
- **Borrar canciones desde la consola**: en Local, el menú de **(Y)** (o el botón **lista +**) trae **Borrar la canción de la SD**. Pide confirmación, borra el archivo y lo saca de Favoritos y de tus playlists; si era la que sonaba, la música se detiene. Antes solo se podía borrar con FBI, ftpd o el PC. Pedido por un usuario.
- **Adelantar y retroceder con la tapa cerrada**: nuevo modo **Buscar** en Configuración → L/R con la tapa cerrada. Funciona como **Toque** (1 toque pausa, 2 cambian de canción) y además dejar **R** apretado adelanta y **L** retrocede, a saltos de 10 segundos (20 después de unos cuantos), hasta soltarlo. Entre salto y salto suena un momento para saber por dónde va la canción. No pasa del final de la canción ni funciona en las radios. El modo Toque queda como estaba. Pedido por un usuario.

### Corregido
- Al adelantar un MP3 de bitrate variable, el tiempo mostrado podía quedar corrido varios segundos respecto de lo que sonaba.
- El visualizador iba adelantado a la música, se movía a saltos y no distinguía los graves. Ahora sigue lo que se oye, en todos los temas.
- El hilo de audio tenía la memoria casi al límite al decodificar MP3, lo que podía congelar la app.
- Los textos centrados quedaban corridos a la izquierda, más cuanto más largos.
- Los textos con el signo **?** se veían con otra letra, más separada.

### Cambiado
- **Configuración ahora tiene cuatro pestañas**: **General**, **Reproducción**, **Pantalla** y **Juegos**. Se cambia tocándolas o con **L/R**.
- En Configuración, la opción **Desactivados** de L/R con la tapa cerrada ahora se llama **Apagados**, para que quepan las cuatro.

## [0.9.0] - 2026-11-15

### Añadido
- **Radios en vivo** en las playlists `.m3u`: una línea `http(s)://` (con su `#EXTINF` para el nombre) es una radio por internet (Icecast/Shoutcast, MP3 o AAC). Se copia el `.m3u` a `sdmc:/3ds/sound3ds/playlists/` y aparece en Local como cualquier playlist; también se puede enviar desde Sound3DS Share (llega directo a esa carpeta y las playlists se recargan solas). Suena sin duración ni barra para adelantar ("EN VIVO"), muestra la canción que anuncia la emisora, se reconecta sola si se corta y, al reanudar tras una pausa, vuelve a lo que suena en ese momento. Pedido en el issue #2.
- **Reproducción sin pausas (gapless) en Local**: al terminar una canción la siguiente empieza sin silencio en medio, como en los discos en vivo o mezclados. En MP3 se descartan el retardo y el relleno que agrega el codificador (etiqueta LAME), así que el corte es exacto; en FLAC y AAC las pistas se encadenan tal cual. Funciona con aleatorio y con repetir; si la siguiente es de otro formato o frecuencia, se cambia como antes.
- **Repetir al instante en streaming**: la última canción de SoundCloud, Bandcamp o el servidor propio queda guardada en memoria (hasta 8 MB, unos 8 minutos a 128 kbps). Al repetirla o volver a ella con "anterior" suena enseguida, sin resolverla ni descargarla de nuevo, y adelantar o retroceder dentro de una canción ya descargada entera también es instantáneo. Las radios no se guardan; si queda poca memoria libre la caché se achica o se desactiva.
- **Selector de temas**: el botón de la paleta abre un menú con una vista previa de cada tema; SELECT sigue cambiando al siguiente. Cinco temas nuevos: **Midnight** (negro puro), **Sakura** (rosa claro), **Ocean**, **Synthwave** y **Pocket LCD** (cuatro verdes de consola de bolsillo). El tema elegido ahora se guarda y se mantiene al volver a abrir la app.

### Cambiado
- La duración de los MP3 sin etiqueta de duración se calcula exacta cuando traen la etiqueta LAME.
- **Nueva fuente de interfaz**: Nunito Bold, más redonda y legible en la pantalla de la consola. Los textos con caracteres que no tiene (japonés, chino, coreano y otros) siguen usando la fuente del sistema.
- **La mascota ahora es un cubo con volumen**, como el logo: caras con degradado, ojos con brillo y nuevas caras al despertar y al bailar.
- **Bordes redondeados** en carátulas, paneles, barras de búsqueda, filas de las listas y la barra de progreso.
- Las esquinas redondeadas se dibujan con un cuarto de los triángulos que antes.

### Documentación
- README: secciones de radios por internet, sin pausas y repetir al instante; temas nuevos y crédito de la fuente Nunito.

### Corregido
- Un archivo local muy corto (que se lee entero de golpe) podía marcarse como "No llegó audio" en lugar de sonar.

## [0.8.1] - 2026-11-14

### Corregido
- **SoundCloud dejó de funcionar ("SoundCloud respondio HTTP 401")**: SoundCloud cambió el `client_id` público de su web y el que traía la app quedó revocado. Ahora la app parte con el actual y, si SoundCloud lo vuelve a cambiar, busca el nuevo sola en los scripts de soundcloud.com (o en m.soundcloud.com), lo guarda en `sdmc:/3ds/sound3ds/client_id.txt` y reintenta, sin actualizar la app. La búsqueda tarda unos segundos y solo ocurre cuando el guardado deja de servir.
- **Canciones de SoundCloud lentas en empezar o que fallaban al iniciar**: SoundCloud ahora entrega casi todas las canciones completas por HLS (en segmentos de 10 s) y ya no en MP3 de una pieza. La lista, el segmento de inicio y los segmentos ahora usan una sola conexión, en vez de una conexión segura nueva por cada uno, que en la consola toma su tiempo. Además, la app pide el stream con el `track_authorization` de la canción (como la web, que así responde más rápido), espera hasta 20 s en vez de 10 y reintenta una vez si se corta la red. Las descargas por HLS también usan una sola conexión.
- `debug.log` anota cuánto tarda en resolverse el stream y en llegar el primer segmento.

## [0.8.0] - 2026-10-24

### Añadido
- **Servidor propio (Navidrome / Subsonic)**: nueva tarjeta **Servidor** en el menú. Se conecta con **Conectar servidor** en [Sound3DS Share](https://github.com/PeppiDev/sound3ds-share) (dirección, usuario y contraseña) y un QR de un solo uso; la consola recibe solo el token de Subsonic (`md5(contraseña + sal)`), nunca la contraseña, y lo guarda en `sdmc:/3ds/sound3ds/server.json`. Pestañas **Buscar** (canciones o álbumes), **Favoritos** (canciones con estrella), **Álbumes** (playlists del servidor y todos los álbumes, de a 50) y **Al azar**. El servidor convierte cada canción a MP3 192 kbps al vuelo, así que suena cualquier formato; adelantar pide la canción desde ese segundo.
- **Descargas desde el servidor**: canciones sueltas y álbumes completos en MP3 192 kbps con etiqueta y carátula, en `sdmc:/music/<servidor>/` (por ejemplo `Navidrome`). Las sueltas forman en Local el álbum del servidor, con portada propia y "Descargas", junto al de SoundCloud.
- **Bandcamp**: nueva tarjeta para escuchar y descubrir sin cuenta: **Buscar** (canciones o álbumes), **Populares**, **Destacados** y **Novedades** (el Descubrir de Bandcamp). Suena el MP3 de 128 kbps que Bandcamp deja escuchar gratis; no se descarga nada (para tenerlo, se compra). Con **Conectar Bandcamp** en Share la pestaña del medio pasa a **Tu colección**; es experimental y en las pruebas la colección apareció vacía.
- **FLAC** en Local, decodificado con [dr_flac](https://github.com/mackron/dr_libs) en el segundo núcleo de la consola, con etiquetas Vorbis y carátula embebida. En una Old 2DS suenan bien 16-bit / 44,1 kHz y 24-bit / 96 kHz (sobre 48 kHz se baja la frecuencia promediando muestras); los de más de 96 kHz se saltan con un aviso para convertirlos en Share. La barra de arriba muestra "FLAC" y su carga.
- **Favoritos**: botón de **estrella** (o **(X)**) para la canción que suena. En Local forman el álbum **Favoritos** (después de "Todas las canciones", guardado en `sdmc:/3ds/sound3ds/favorites.txt`); en el servidor se marca la estrella en el mismo servidor.
- **Playlists propias en Local**: con **(Y)** o el botón nuevo de la barra se agrega la canción enfocada a una playlist o a una nueva (nombre con el teclado de la consola); dentro de una playlist se puede quitar la canción, renombrarla o borrarla. Aparecen en el cover flow como álbumes y suenan en su orden. Son archivos `.m3u` con referencias (sin copiar audio) en `sdmc:/3ds/sound3ds/playlists/`, editables desde el PC.
- Configuración: la fila de conexiones muestra SoundCloud, el servidor y Bandcamp, cada uno con **Desconectar**.

### Cambiado
- El menú principal es una cuadrícula de 2×2: SoundCloud, Local, Servidor y Bandcamp, con su mascota para cada uno.
- El cover flow da la vuelta: después del último álbum viene el primero (y al revés).
- Recibir desde el PC acepta `.flac` y los QR para conectar el servidor y Bandcamp.
- El índice de la biblioteca cambia de versión: la primera vez se vuelve a leer toda la música (para sumar los FLAC).
- Bandcamp recibe un User-Agent propio ("Sound3DS (Nintendo 3DS)"): al de navegador le responde con un desafío JavaScript.

### Documentación
- README: secciones de servidor propio (con cómo escucharlo fuera de casa por HTTPS o VPN), Bandcamp, FLAC, favoritos y playlists.

## [0.7.1] - 2026-10-20

### Añadido
- **Aleatorio y repetir**: dos botones nuevos a los lados del transporte. Repetir pasa por tres estados: no repetir (al terminar la lista se detiene y Play vuelve a empezar), repetir la lista y repetir la canción (con un "1"). Aleatorio recorre la lista sin repetir canciones hasta pasar por todas, y "anterior" vuelve por las que ya sonaron. Funcionan en Local, la búsqueda de SoundCloud, las playlists, Likes y Feed, y se guardan en la configuración.
- **"Todas las canciones"** en Local: primer álbum del cover flow, con toda la biblioteca (o lo que coincida con el filtro). Es una lista de referencias a las mismas canciones, sin copias ni carátulas extra. En un álbum el aleatorio mezcla ese álbum; aquí mezcla toda la biblioteca (o, con el filtro, por ejemplo todas las canciones de un artista).
- **Botón de los audífonos** (los de cable con micrófono): 1 toque pausa/reanuda, 2 toques pasa a la siguiente y 3 a la anterior, con la tapa abierta o cerrada. El códec del 3DS informa el botón en la página 100, registro 0x2C (bit 1), que no está documentado; se encontró leyendo el códec en una consola. Mientras hay audífonos conectados el micrófono queda encendido para que la línea tenga voltaje (su señal no se usa).
- Configuración: **L/R con la tapa cerrada** con tres modos: **Toque** (como antes: 1 toque pausa, 2 cambian de canción), **Mantener** (mantener L o R 1 segundo cambia de canción y L+R juntos pausa, para que no se apriete en el bolsillo) y **Desactivados**.

### Cambiado
- La lista de Local lee las canciones directo de la biblioteca en lugar de copiarlas, así que ya no se corta en 500: muestra hasta las 2000 que admite el escaneo. Con números de 3 o 4 cifras el número de fila y el paginador se achican.
- La pantalla de Configuración es más compacta para que entre la fila nueva.
- La descripción de la app en el menú HOME es solo "Sound3DS", y el `.3dsx` lleva como autor "PeppiDev".

## [0.7.0] - 2026-10-19

### Añadido
- Búsqueda de playlists: junto a la barra de búsqueda de SoundCloud hay dos botones, **Canciones** y **Playlists**. Las playlists se buscan sin cuenta y solo aparecen las de usuarios (los álbumes oficiales casi siempre son avances de 30 s).
- Playlist abierta como un álbum: arriba se ven su carátula, nombre, creador, cantidad de canciones y duración; abajo sus canciones en orden. (A) reproduce desde la elegida y sigue con las siguientes; la flecha o (B) vuelve a los resultados. Se cargan hasta 500 canciones por playlist.
- **Descargar** la playlist completa: queda en `sdmc:/music/SoundCloud/<playlist>/` y aparece en Local como un álbum con el nombre, el creador y la carátula de la playlist, ordenado por su posición. Los avances de 30 s se saltan y al final se informa cuántas se bajaron.
- La cola de descargas se guarda en la SD tras cada canción: si se corta (salir, HOME, apagar la consola, sin Wi-Fi o sin espacio), al volver a abrir Sound3DS pregunta si reanudarla o descartarla. Sin conexión o sin espacio la cola queda en pausa en vez de perderse.
- Las descargas guardan el ID de SoundCloud en la etiqueta (`TXXX:SOUNDCLOUD_ID`). Dentro de un mismo álbum una canción solo se salta si es exactamente la misma pista; otra versión con el mismo nombre se guarda como "Nombre (2)".
- **Cuenta de SoundCloud**: se conecta con [Sound3DS Share](https://github.com/PeppiDev/sound3ds-share) en el PC y Sound3DS QR en la consola, que la guarda en `sdmc:/3ds/sound3ds/account.json`. Sound3DS renueva la sesión solo (al abrir si tiene más de 20 h, mientras sigue abierto y tras un 401) y guarda el token nuevo sin dejar el archivo a medias. Si SoundCloud la rechaza, se borra y se pide volver a conectar; si solo falta red, se reintenta más tarde.
- Configuración tiene una fila "Cuenta de SoundCloud" con el usuario y **Desconectar** (borra la sesión de la SD tras confirmar), o cómo conectarla. Con una cuenta conectada su nombre aparece en la barra de arriba.
- Con la cuenta conectada, SoundCloud suma pestañas bajo la búsqueda: **Buscar**, **Likes**, **Playlists** (propias y guardadas, también las privadas) y **Feed** (canciones nuevas y reposts de quienes sigues, con la marca "repost"). Se cambian tocándolas o con ZL/ZR en New 3DS y New 2DS XL; tocar la pestaña activa o el título recarga la lista. Se cargan de a 50 y al llegar a la última página se piden más. Las canciones se reproducen y descargan como las de la búsqueda, y las playlists se abren y descargan como un álbum.
- **Recibir desde el PC** (Configuración): Sound3DS QR ahora vive dentro de Sound3DS. Abre la cámara exterior y lee el QR de [Sound3DS Share](https://github.com/PeppiDev/sound3ds-share): las canciones del PC van a la cola de descargas (en segundo plano, con avance, reanudables y sin cortar la música) y aparecen en Local; el QR de **Conectar SoundCloud** deja la cuenta conectada al instante, con la advertencia de seguridad. La cámara se apaga al cerrar, en HOME o en reposo, y libera su memoria.

### Cambiado
- La biblioteca local se lee en segundo plano desde que abre la app, con "Leyendo tu música… N canciones" mientras tanto: la interfaz y la música no se traban. Las carpetas se recorren con la API de archivos de la consola y las etiquetas quedan en un índice (`sdmc:/3ds/sound3ds/library.idx`): después de la primera vez solo se leen las canciones nuevas o cambiadas (en el emulador, 826 canciones pasaron de 25 s a menos de 1 s). Tras cada descarga ya no se relee toda la SD.
- Configuración se cierra con la X de arriba o con (B); la fila "Cerrar" dejó su lugar a "Recibir desde el PC".
- La biblioteca local admite hasta 2000 canciones (antes 300) y las listas hasta 500 elementos.
- La cola de descargas ya no tiene límite de 16 canciones.

### Documentación
- Nueva sección sobre [Sound3DS Share](https://github.com/PeppiDev/sound3ds-share), el proyecto compañero para pasar música desde el PC con un QR.

## [0.6.0] - 2026-10-18

### Añadido
- Descargas de SoundCloud: el botón con la flecha (junto al del minijuego) o (Y) baja la canción enfocada a `sdmc:/music/SoundCloud/`. Se descargan de a una en segundo plano (cola de hasta 16) mientras sigue sonando la música; el botón muestra el avance y las ya descargadas llevan un ✓ en la lista. Cada archivo lleva etiqueta ID3v2.3 con título, artista, álbum "SoundCloud", número de pista, duración y la carátula en 300x300. Las previews de 30 s no se descargan. SoundCloud hoy solo entrega AAC por HLS, así que se guardan como `.aac` (ADTS); si una pista trae MP3 progresivo se guarda como `.mp3`.
- Cover flow en el modo Local: la pantalla de arriba muestra los álbumes en perspectiva con reflejo, agrupados por la etiqueta de álbum (TALB) que se pone con mp3tag o similares, sin carpetas. Abajo van las canciones del álbum enfocado, ordenadas por número de pista. La cruceta izquierda/derecha (o el analógico) cambia de álbum; arriba/abajo y (A) eligen la canción. El álbum de las descargas va primero con su carátula naranja de SoundCloud; las pistas sin álbum quedan al final en "Sin álbum". La lupa filtra por título, artista o álbum.
- Carátulas: se leen de la imagen embebida (APIC, JPEG o PNG), se reducen a 128x128 en un hilo de baja prioridad empezando por el álbum enfocado y se guardan en `sdmc:/3ds/sound3ds/covers/` para abrir al instante la próxima vez. Los álbumes sin carátula reciben una portada de color con una corchea y su nombre.
- El modo Local reproduce también `.aac` y usa la duración de la etiqueta TLEN cuando existe.
- Banner del menú HOME nuevo: el cubo mascota en 3D, quieto en su pose de baile, con el título debajo (renderizado con Blender; `tools/banner/`). Al elegir la app suena un jingle propio: el salto del cubo, un arpegio tipo marimba y un destello.
- Configuración (engranaje, junto a la paleta en el menú y en la fila de botones del reproductor): idioma español / inglés para toda la interfaz y los avisos, y "LED RGB al reproducir", que ilumina el LED de notificación (el de StreetPass) en un arcoíris mientras suena música y lo apaga al pausar o salir. Usa el MCU (`mcu::HWC`), así que funciona en toda la familia: 3DS, 3DS XL, 2DS, New 3DS, New 3DS XL y New 2DS XL. Se guarda en `sdmc:/3ds/sound3ds/settings.ini`.
- Banner 3D en el menú HOME (modelo CGFX animado, con la bandera `extendedbanner`) y jingle con instrumentos y voz.

### Cambiado
- Anterior/siguiente en Local recorre el álbum desde el que se eligió la canción, aunque se esté mirando otro.

## [0.5.0] - 2026-10-16

### Añadido
- Menú principal con dos fuentes: **SoundCloud** (el reproductor de streaming) y **Local** (MP3 de la tarjeta SD). Se elige con la cruceta + (A) o tocando la tarjeta; (B) o el botón de casa vuelven al menú. Junto a la paleta de tema, una píldora muestra lo que suena y lleva de vuelta a esa lista.
- Modo Local: busca MP3 en `sdmc:/music` y `sdmc:/3ds/sound3ds/music` (hasta 3 niveles de subcarpetas, máx. 300), lee título y artista de las etiquetas ID3v2 (o del nombre `Artista - Título.mp3`), calcula la duración (cabecera Xing/Info para VBR) y permite adelantar. La lupa filtra la lista.
- Música en reposo: con música sonando, cerrar la tapa (o activar el interruptor de reposo de la 2DS) ya no suspende la app. Las pantallas se apagan, el audio sigue por los parlantes (o los audífonos si están conectados) y el Wi-Fi se mantiene. Un toque de (L) o (R) pausa/reanuda, doble toque de (L) va a la anterior y de (R) a la siguiente; START, (B) y el táctil se ignoran hasta abrirla.
- Minijuego "Cubo vs. Ruido": el botón del mando, junto a la paleta en SoundCloud y Local, alterna la pantalla superior entre el reproductor y el juego. Con el analógico el cubo esquiva bloques de ruido (aparecen más con los graves de la canción) y junta notas; (X) da un impulso invulnerable y (Y) lanza una onda que limpia el ruido cercano tras juntar 4 notas. Tres vidas; al perder muestra puntos y récord (guardado en `sdmc:/3ds/sound3ds/game_best.txt`) y vuelve a empezar solo. Mientras está oculto queda congelado y al volver hay una cuenta corta.
- Registro de diagnóstico en `sdmc:/3ds/sound3ds/debug.log` (reposo, menú HOME, salida).
- Estado "cargando" de la mascota: desde que se elige una canción (o se adelanta) hasta que suena, y si el stream se queda sin datos, se queda pensando junto a un spinner. En Modern es un cometa cian de una sola pieza; en Y2K, el clásico de 8 puntos que avanza a saltos.
- Mascota: un cubo con dos ojitos cuadrados, morado en Modern Glow y verde en Y2K. Duerme con ZzZ tras 10 s sin interacción, mira una nube en el menú de SoundCloud o una tarjeta SD en el de Local, mueve los ojos mientras busca y baila con los graves cuando suena música. Grande en el menú y pequeño en el reproductor.

### Cambiado
- La app arranca en el menú. Se quitaron el audio demo y las cuatro pistas de ejemplo.
- Una búsqueda nueva ya no interrumpe la canción que suena.

### Corregido
- Las animaciones usan un reloj relativo al arranque: `osGetTime()` en `float` perdía la parte fraccionaria.

## [0.4.0] - 2026-10-16

### Añadido
- Reproducción de canciones completas de SoundCloud en HLS + AAC, decodificadas en la consola: lista m3u8, segmentos fMP4 (`fmp4.c`, `hls.c`) y decodificador Helix AAC en punto fijo (`source/helix-aac`, RPSL) con el camino ARMv6 en ensamblador.
- La búsqueda elige por pista la mejor transcodificación: MP3 completo, luego HLS AAC, luego la preview MP3 de 30 s.
- La barra de progreso en HLS salta al segmento que contiene el instante elegido.
- Indicador de carga del decodificador en la pantalla superior (por ejemplo `NDSP AAC 6%`).
- Prueba en el PC del camino HLS/AAC (`tests/host/run.sh`), comparada contra ffmpeg.
- Ícono de batería en la cabecera: porcentaje exacto vía `mcu::HWC` (o 5 niveles vía `ptm:u`), rojo bajo 20 % y con rayo al cargar.
- Resultados paginados: hasta 50 por búsqueda en páginas de 5, con paginador táctil y la cruceta (arriba/abajo recorre canciones, izquierda/derecha cambia de página; (A) reproduce la enfocada).
- Íconos vectoriales: anterior/siguiente y reproducir/pausa en botones circulares, paleta de colores para cambiar el tema y lupa con `: search` en la barra de búsqueda.

### Cambiado
- La búsqueda usa jansson para leer el JSON de SoundCloud en vez de buscar texto.
- La salida de audio sigue la frecuencia de la pista (44,1 o 48 kHz).
- Nada se reproduce solo: ni al abrir la app ni al terminar una búsqueda.
- Se quitó el control de volumen de la app: queda al máximo y el nivel lo fija el deslizador físico de la consola. Su lugar lo ocupa el paginador.
- El botón de tema pasa a ser solo el ícono de paleta.
- Ecualizador rediseñado y más bajo para no chocar con la carátula: barras redondeadas con degradado de graves a agudos, picos en píldora y reflejo (Modern); visor LED empotrado de 12 segmentos con LEDs apagados tenues (Y2K).
- Los círculos se dibujan como abanicos de triángulos: Azahar no dibuja `C2D_DrawCircleSolid` (el vinilo de la carátula tampoco se veía).

### Corregido
- Elegir un resultado sin stream MP3 reproducía el audio demo en su lugar.
- Los errores de búsqueda y de stream se muestran en pantalla.

## [0.3.0] - 2026-10-16

### Añadido
- Backend de audio NDSP con cola de buffers sin huecos y pausa real; CSND queda como respaldo automático cuando falta `sdmc:/3ds/dspfirm.cdc`.
- Indicador del backend activo, "Buscando..." durante la búsqueda y "Cargando..." mientras llega la carátula.
- Adelantar con la barra de progreso: al soltarla, el stream se reinicia desde el byte proporcional con HTTP Range (reutiliza la URL resuelta del CDN y la vuelve a resolver si caducó); en el demo se salta dentro del MP3 incrustado.
- Empaquetado `.cia` con `scripts/build_cia.sh`, ícono, banner y sonido propios (título `000400000F5D3D00`).
- Paso automático a la siguiente pista al terminar un stream; si una pista no entrega audio se muestra "SIN STREAM" y (A) la reintenta.

### Corregido
- Cortes periódicos de audio: CSND ahora reproduce un anillo PCM en bucle en lugar de bloques sueltos con silencio entre ellos.
- La búsqueda y la descarga de carátulas ya no congelan la interfaz; las transferencias se cancelan al cambiar de pista y el stream se corta si la conexión queda colgada.
- Colores de la carátula (orden de bytes de `GPU_RGBA8`).
- La lista muestra los 5 resultados de búsqueda; títulos y artistas se recortan por ancho real y ya no se superponen.
- El tiempo transcurrido sigue al audio reproducido en lugar del reloj.
- Lectura del buffer MP3 con `memcpy` y salto directo de etiquetas ID3.

### Cambiado
- `sound3ds.3dsx` y `sound3ds.smdh` dejan de versionarse; los binarios se publican en GitHub Releases.
- La búsqueda pide 20 pistas en un buffer de 256 KB (antes 35 en 128 KB).
- Se quitó `romfs/demo.mp3`, que se empaquetaba sin usarse; el demo sigue incrustado desde `data/demo.bin`.

### Pendiente de validar
- Reproducción continua con NDSP y CSND en una Old 3DS/2DS física.
- Orientación de la carátula descargada.

## [0.2.0] - 2026-10-16

### Añadido
- Diagnóstico en pantalla cuando CSND no puede inicializarse, con el código o causa informada por el servicio.
- Buffers estéreo separados para emitir audio PCM mediante dos canales CSND y limpieza de caché antes de reproducirlos.
- Manejo de muestras MP3 restantes entre bloques para evitar descartar el final de una trama al llenar un buffer.

### Corregido
- Al elegir otra pista se detiene el flujo anterior y se descartan los buffers pendientes, evitando que el audio de la canción previa se mezcle con la nueva.
- El audio de demostración queda reservado al modo de demostración y no reemplaza silenciosamente una búsqueda sin stream compatible.
- La transferencia de red reintenta alimentar el ring buffer cuando está lleno y se detiene limpiamente al cancelar el flujo.
- Se restableció la terminación nula de títulos y artistas copiados a los modelos de reproducción.

### Documentación
- Se actualizó el README para describir el backend y los límites de validación sin afirmar compatibilidad universal ni 60 FPS garantizados.
- Se añadió una evaluación de la alternativa YouTube Music y de su encaje con la plataforma 3DS.

### Pendiente de validar
- Reproducción continua y cambio entre canciones en Azahar y en una Old 3DS/2DS física.
- Diferentes respuestas de streaming, cortes de red, pausado y reanudación.
- El backend actual acepta MP3 progresivo; AAC/HLS no está implementado en esta versión.
