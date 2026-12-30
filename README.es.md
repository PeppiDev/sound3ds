# Sound3DS 🎵
[![XERJ Corpus Hub contributor](https://hub.xerj.org/contributors/PeppiDev/badge.svg)](https://hub.xerj.org/contributors/PeppiDev)

[English](README.md) | **Español**

### Reproductor de Audio Estético para Nintendo 3DS / 2DS (Optimizado para Old 3DS)

**Sound3DS** es un reproductor de música (MP3, AAC y FLAC) y cliente de streaming para Nintendo 3DS/2DS: SoundCloud, tu propio servidor Navidrome/Subsonic, Bandcamp y radios por internet. El objetivo de rendimiento es mantener una interfaz fluida en Old 3DS/2DS; el rendimiento y la salida de audio deben validarse en hardware real.

## 📲 Instalar con QR
<p align="center">
  <a href="https://github.com/PeppiDev/sound3ds/releases/latest/download/sound3ds.cia">
    <img src="docs/qr-cia.png" alt="QR para instalar sound3ds.cia con FBI" width="220">
  </a>
</p>

En la consola abre **FBI → Remote Install → Scan QR Code** y escanea el código: descarga e instala el `.cia` de la última versión publicada. Al terminar, Sound3DS aparece en el menú HOME. Requiere conexión Wi-Fi y una consola con CFW (Luma3DS).

<p align="center">
  <img src="docs/screenshot-soundcloud.png" alt="Sound3DS reproduciendo pyro (Slowed) By ZERTAL desde SoundCloud" width="420">
  <br>
  <em>Reproduciendo «pyro (Slowed) By ZERTAL» en streaming desde SoundCloud</em>
</p>

---

## 🌟 Características Principales

1. **Cuatro fuentes de música** en el menú principal:
   - **SoundCloud**: busca canciones y playlists y, con tu cuenta conectada, tus **Likes**, **Playlists** y **Feed**. Canciones completas por HLS + AAC; las previews de 30 s se marcan "30s".
   - **Tu servidor propio**: **Navidrome** o cualquier servidor **Subsonic** (Airsonic, Gonic…), con búsqueda, favoritos, álbumes, al azar y descargas. Suena cualquier formato: el servidor lo convierte a MP3.
   - **Bandcamp**: busca y recorre Populares, Destacados y Novedades (solo escuchar, sin descargas).
   - **Local**: tu música de la tarjeta SD.
2. **Biblioteca local con cover flow**: MP3, AAC y **FLAC** (hasta 24-bit / 96 kHz en una Old 3DS), agrupados por álbum según sus etiquetas y mostrados como el cover flow del iPod. Se lee en segundo plano y queda indexada en la SD, así que abre al instante después de la primera vez. Incluye el álbum **Todas las canciones**, el álbum **Favoritos** (el botón de la estrella) y tus propias **playlists**, armadas en la misma consola (solo referencias, guardadas como `.m3u`). Los álbumes suenan **sin pausas (gapless)**: sin silencio entre pistas en discos en vivo o mezclados.
3. **Descargas a la SD**: canciones y playlists completas de SoundCloud, y canciones y álbumes de tu servidor, con etiquetas y carátula. La cola corre en segundo plano y se reanuda si se corta.
4. **Radios por internet**: pon la dirección del stream de una emisora en una playlist `.m3u` (o envíala desde Sound3DS Share) y suena en vivo, con la canción que anuncia la emisora.
5. **Controles de reproducción**: aleatorio y repetir (no / la lista / la canción), adelantar, repetir al instante la última canción en streaming (queda en memoria, así que repetirla o adelantar no la vuelve a descargar), el botón de los audífonos de cable con micrófono (1 toque pausa, 2 siguiente, 3 anterior) y **modo reposo**: cierra la tapa y la música sigue, con L/R para controlarla.
6. **[Sound3DS Share](https://github.com/PeppiDev/sound3ds-share)** en el PC: envía canciones y playlists de radios por Wi-Fi con un QR (los FLAC hi-res se convierten en el camino) y conecta tu cuenta de SoundCloud, tu servidor o Bandcamp. Tus contraseñas nunca llegan a la consola.
7. **Temas y extras**: siete temas con un selector con vista previa (el botón de la paleta):
   - **Modern Glow**: Estética cyberpunk/minimalista en modo oscuro con acentos violeta/neón y barras continuas con antialiasing.
   - **Y2K Classic Tunes**: Estilo reproductores de los años 2000 (iTunes clásico / Winamp), con fondo de aluminio cepillado, visor estilo LCD retro fósforo verde y analizador de espectro con segmentos LED discretos (Verde/Amarillo/Rojo).
   - **Midnight** (negro puro), **Sakura** (rosa claro), **Ocean**, **Synthwave** y **Pocket LCD** (los cuatro verdes de la pantalla de una consola de bolsillo).
   - **Cinco visualizadores** (Barras, Espejo, Onda, Neón y Jardín), un cubo mascota que baila con la música, **cuatro minijuegos** (dos van al ritmo de tu canción) y el LED de notificación en arcoíris mientras suena música.
8. **Letras sincronizadas** en Local (estilo karaoke), desde archivos `.lrc` o guardadas en la canción.
9. **Ecualizador** con preajustes y **volumen parejo entre canciones**, para todas las fuentes de música.
10. **Modo segundo plano (beta)**: tu música sigue en el menú HOME y dentro de los juegos. Necesita Luma3DS; mira [Modo segundo plano](#modo-segundo-plano-beta).
11. **Por dentro** (pensado para Old 3DS / 2DS):
   - Decodificación en la consola: MP3 con `minimp3`, AAC con Helix AAC (punto fijo) y FLAC con `dr_flac` en el segundo núcleo de la CPU.
   - Audio por **NDSP** (preferido, sin cortes y con pausa real; necesita `sdmc:/3ds/dspfirm.cdc`, que se obtiene con [DSP1](https://github.com/zoogie/DSP1)) con respaldo automático por **CSND**. La pantalla de arriba muestra el backend y la carga del decodificador.
   - Audio, red, biblioteca y carátulas corren en sus propios hilos, así que la interfaz nunca se traba y cada transferencia se puede cancelar.
   - FFT de 1024 puntos sobre lo que se oye en ese momento, para el visualizador de 32 bandas.

---

## 🎮 Controles

### Primer inicio
La primera vez que la abres, una bienvenida corta te deja elegir idioma y tema, y explica de dónde puede salir tu música y cómo conectar cada servicio. Se omite con **(B)** y se puede volver a ver en **Configuración → Pantalla**.

### Menú principal
- **Pantalla superior**: la mascota, un cubo con ojitos cuadrados que reacciona a lo que haces (y se duerme si no haces nada).
- **Pantalla inferior**: elige **SoundCloud**, **Local**, **Servidor** o **Bandcamp** con la cruceta + (A) o tocando la tarjeta. La paleta abre el selector de temas y la píldora "sonando ahora" lleva a la lista de lo que suena.

### Reproductor (SoundCloud y Local)
- **Pantalla superior**: carátula, título, artista, tiempo, ecualizador y la mascota pequeña.
- **Barra de búsqueda**: en SoundCloud busca; en Local filtra tus canciones (vacío = todas).
- **Lista**: resultados de SoundCloud de a 50 (las listas de la cuenta piden más al llegar al final) y hasta 10.000 canciones en Local, en páginas de 5.
- **Pestañas de la cuenta** (con la cuenta conectada): **Buscar · Likes · Playlists · Feed**, bajo la barra de búsqueda. Tocar la pestaña activa o el título recarga la lista.
- **Barra de progreso**: arrastra y suelta para saltar.
- **Transporte**: aleatorio, anterior, reproducir/pausa, siguiente y repetir (no → toda la lista → esta canción). El aleatorio mezcla la lista desde la que estás escuchando (un álbum, una playlist, tus Likes…) sin repetir canciones hasta que suenen todas.
- **Abajo**: paleta de tema, minijuego, descarga (SoundCloud y tu servidor) o **agregar a playlist** (Local), configuración, la **estrella** de favoritos, paginador y casa para volver al menú.
- **En Local**, la pantalla de arriba es el cover flow de álbumes y la lista muestra las canciones del álbum enfocado. El primer álbum, **Todas las canciones**, tiene toda tu biblioteca (o lo que coincida con el filtro).

### Botones físicos
- **Cruceta arriba / abajo**: recorrer canciones (o tarjetas en el menú)
- **Cruceta izquierda / derecha**: página anterior / siguiente
- **(A)**: reproducir la canción enfocada, o pausar/reanudar la que suena
- **(B)**: volver al menú
- **(L) / (R)**: pista anterior / siguiente
- **(ZL) / (ZR)** (New 3DS y New 2DS XL): pestaña anterior / siguiente de la cuenta
- **(Y)**: descargar la canción enfocada (SoundCloud y tu servidor); en Local, el menú de la canción (playlists, segundo plano y borrar)
- **(X)**: marcar como favorita la canción que suena (estrella)
- **(SELECT)**: pasar al siguiente tema
- **(START)**: salir
- **Analógico** (Local): **arriba** muestra la letra, **abajo** cambia las carátulas por el reproductor con su visualizador
- **Volumen**: deslizador físico de la consola

### Configuración
El botón del **engranaje** (en el menú, junto a la paleta, y en el reproductor, junto al de descarga) abre la configuración, con cuatro pestañas (se tocan o se cambian con **(L) / (R)**).

**General**
- **Idioma**: inglés (por defecto) o español.
- **LED RGB al reproducir**: el LED de notificación (el de StreetPass) brilla en arcoíris mientras suena música. Funciona en todos los modelos de la familia 3DS.
- **L/R con la tapa cerrada**: **Toque** (1 toque pausa, 2 toques cambian de canción), **Mantener** (mantener L o R 1 segundo cambia de canción y L+R juntos pausa, para que no se aprieten en el bolsillo), **Buscar** (como Toque, y además dejar R o L apretado adelanta o retrocede a saltos de 10 segundos hasta soltarlo) o **Apagados**.
- **Conexiones**: tu cuenta de SoundCloud, tu servidor y tu cuenta de Bandcamp, cada una con el botón **Desconectar** (borra la sesión de la SD).
- **Recibir desde el PC**: abre la cámara para escanear el QR de Sound3DS Share (canciones o la cuenta).

**Reproducción**
- **Temporizador para dormir**: 15, 30, 60 o 90 minutos, o **Fin** (al terminar la canción). El volumen baja de a poco al final y la música queda en pausa, también con la tapa cerrada.
- **Ecualizador**: **Graves**, **Agudos**, **Voz**, **Rock** o **Parlante** (más fuerte y claro sin audífonos).
- **Volumen parejo entre canciones**: lleva todas las canciones al mismo nivel sin distorsionar. Usa la etiqueta ReplayGain si la canción la tiene; si no, la consola la mide la primera vez que suena y lo recuerda.
- **Segundo plano** y **Música de segundo plano**: mira [Modo segundo plano](#modo-segundo-plano-beta).

**Pantalla**
- **Tema**, **Visualizador** (el de cada tema, o el mismo para todos; Y2K Tunes y Pocket LCD conservan su visor LED), qué se ve **arriba en Local** y ver la bienvenida otra vez.

**Juegos**
- Qué minijuego abre el botón del mando, y la dificultad.

Se navega tocando o con la cruceta y **(A)**; **(B)** o la **X** de arriba cierran. Los cambios se guardan en `sdmc:/3ds/sound3ds/settings.ini`.

### Minijuegos
El botón del **mando** (junto a la paleta) cambia la pantalla de arriba entre el reproductor y un minijuego. Se elige cuál en **Configuración → Juegos**, donde también está la dificultad de Ritmo y Salto:

- **Cubo vs. Ruido** (el inicial): mueve el cubo con el **analógico** y esquiva los bloques de ruido (salen más con los graves). **(X)** es un impulso rápido, y mientras dura no te golpean; **(Y)** es una onda expansiva que limpia el ruido cercano (se carga juntando 4 notas). Tienes tres vidas.
- **Ritmo**: las notas salen de los golpes de la canción que suena. Se tocan con **←**, **↑**, **(X)** y **(A)** (Fácil usa dos carriles). Combo, nota final y récord por canción. Si tus toques caen siempre un poco antes o después, el juego se ajusta solo de una canción a la siguiente.
- **Salto**: el cubo corre y los obstáculos llegan con el ritmo; se saltan con **(A)**. También con tres dificultades y récord por canción.
- **Rompediscos**: un rompebloques con el **analógico**; **(X)** lanza el disco. Los bloques laten con la música, romper uno justo en un golpe vale doble y algunos sueltan mejoras (barra ancha, tres discos, disco de fuego o una vida extra).

*Cubo vs. Ruido* y *Rompediscos* no interrumpen la música. *Ritmo* y *Salto* empiezan la canción desde el principio en cada partida, se pausan con **(START)** y funcionan con cualquier canción menos las radios.

### En reposo
Si cierras la tapa (o activas el interruptor de reposo de la 2DS) con música sonando, la app sigue reproduciendo con las pantallas apagadas. El sonido sale por los parlantes, o por los audífonos si están conectados. Por defecto, los controles son un toque de **(L)** o **(R)** para pausar/reanudar, doble toque de **(L)** para la anterior y doble toque de **(R)** para la siguiente (en Configuración se pueden cambiar a *Mantener* o desactivar); al abrirla todo vuelve a la normalidad. Sin música, la consola se suspende como siempre.

### Botón de los audífonos
Los audífonos de cable con micrófono y botón (los típicos de celular) funcionan como en el celular, con la tapa abierta o cerrada:
- **1 toque**: pausa / reanudar
- **2 toques**: siguiente canción
- **3 toques**: canción anterior

### Música local y cover flow
Arrastra tus MP3, AAC y FLAC a `sdmc:/music/` (o envíalos por Wi-Fi con [Sound3DS Share](#-sound3ds-share-conectar-tu-cuenta-y-pasar-música-desde-el-pc)), sin organizar carpetas: el modo Local los agrupa por **álbum** según sus etiquetas. Antes de copiarlos, ponles los metadatos con [Mp3tag](https://www.mp3tag.de/) o similar:
- **Título**, **Artista**, **Álbum** y **N.º de pista** (el orden dentro del álbum)
- **Artista del álbum** si el disco tiene varios artistas
- **Carátula** embebida (JPEG o PNG): es la que se ve en el cover flow

La pantalla de arriba muestra los álbumes como el cover flow del iPod y la de abajo las canciones del álbum enfocado. **Cruceta izquierda/derecha** (o el analógico) cambia de álbum; **arriba/abajo** y **(A)** eligen la canción. Las canciones sin álbum quedan en "Sin álbum" y, sin etiquetas, el título y el artista salen del nombre `Artista - Título.mp3`.

### Descargar de SoundCloud
En SoundCloud, enfoca una canción y toca el botón con la **flecha** (o pulsa **(Y)**): se descarga a `sdmc:/music/SoundCloud/` en segundo plano, con sus metadatos y carátula, y aparece en el álbum **SoundCloud** del modo Local. Las ya descargadas llevan un ✓. Las que SoundCloud solo ofrece como preview de 30 s no se pueden descargar.

Una **playlist** abierta tiene el botón **Descargar**: baja todas sus canciones a `sdmc:/music/SoundCloud/<playlist>/` y aparece en Local como un álbum con su nombre y carátula. La cola se guarda en la SD: si sales, vas a HOME, se apaga la consola o se corta el Wi-Fi, al volver a abrir Sound3DS pregunta si reanudarla.

### Cuenta de SoundCloud
Para ver tus **likes, playlists y feed** en la consola:

1. En el PC abre [Sound3DS Share](https://github.com/PeppiDev/sound3ds-share) y toca **Conectar SoundCloud**. Se abre la página oficial de SoundCloud: inicia sesión como siempre (también con Google o Apple).
2. Share muestra un QR. En la consola abre **Configuración → Recibir desde el PC** y escanéalo.
3. Listo: aparecen las pestañas **Likes · Playlists · Feed** y tu nombre arriba. La sesión se renueva sola.

**Importante:** Sound3DS guarda tu sesión de SoundCloud en la tarjeta SD. Cualquiera que copie la SD podría usar tu cuenta: no compartas la tarjeta y usa **Desconectar** en Configuración si vas a prestarla o venderla. La app solo **lee** de tu cuenta (no publica, no compra ni cambia nada). No es una integración oficial de SoundCloud: usa la misma API que su web y podría dejar de funcionar si SoundCloud la cambia. Si la sesión vence, solo hay que volver a conectarla.

### Favoritos y playlists propias (Local)
- **Favoritos**: el botón de la **estrella** (junto al engranaje) o **(X)** marca la canción que suena. En Local tus favoritas forman el álbum **Favoritos** al inicio del cover flow; en tu servidor propio la estrella se guarda en el mismo servidor.
- **Playlists**: en Local, enfoca una canción y pulsa **(Y)** o el botón **lista +** de la fila de abajo. Elige **+ Nueva playlist…** (el nombre se escribe con el teclado de la consola) o una de tus playlists; las que ya tienen la canción llevan un ✓. Tus playlists aparecen en el cover flow después de Favoritos y suenan en su orden (aleatorio y repetir funcionan dentro de ellas).
- Dentro de una playlist, el mismo botón permite quitar la canción, agregarla a otra playlist, renombrar la playlist o borrarla (las canciones siguen en la SD).
- Las playlists solo guardan **referencias**: cada una es un archivo `.m3u` en `sdmc:/3ds/sound3ds/playlists/` con una ruta por línea, así que casi no ocupan espacio. También se pueden crear o editar en el PC; las canciones que ya no están en la SD se saltan. Hasta 32 playlists de 500 canciones.

### Borrar canciones (Local)
Enfoca una canción, pulsa **(Y)** y elige **Borrar la canción de la SD**. Pregunta antes, y también la saca de Favoritos y de tus playlists.

### Letras (Local)
El botón del **micrófono**, junto a la barra de búsqueda (o el **analógico hacia arriba**), cambia la lista por la letra de lo que suena. Si trae tiempos, resalta la línea que se canta y avanza sola; si no, se mueve con el lápiz, la cruceta o el analógico.

- Se leen de un archivo `.lrc` con el mismo nombre junto a la canción (`Canción.mp3` y `Canción.lrc`), o de la letra guardada dentro del MP3 o FLAC.
- Sound3DS Share 1.3.0 las envía con tu música y, si lo activas, busca las que falten en [LRCLIB](https://lrclib.net).
- Si los tiempos no calzan, **− / +** arriba (o la cruceta a los lados) los corre de a 0,1 s, y se recuerda para esa canción.

### Modo segundo plano (beta)
Tu música sigue en el menú HOME y dentro de los juegos. **Está en beta**: puede fallar, cortarse o colgar la consola, así que guarda tu partida seguido. Funciona con muchos juegos, pero no con todos.

**Necesitas** Luma3DS 12 o más nuevo con estas dos opciones activadas (mantén **SELECT** al encender la consola para abrir el menú de Luma, márcalas con **(A)** y pulsa **START** para guardar):
- **Enable loading external FIRMs and modules**
- **Enable game patching**

Deja las dos activadas o las dos desactivadas mientras lo uses, nunca una sola.

**Cómo se usa**
1. En Local, abre un álbum o playlist (hasta 200 canciones), pulsa **(Y)** y elige **Usar esta lista en segundo plano**. Cada canción se convierte una sola vez a un formato liviano que queda en la SD (unos 2,6 MB por minuto). La consola tarda un rato, pero puedes seguir usando la app; Sound3DS Share 1.3.0 puede enviarlas ya convertidas.
2. En **Configuración → Reproducción → Segundo plano**, toca **Iniciar** y elige qué suena: un álbum, una playlist o todo lo que hayas preparado.
3. Pulsa **HOME** y abre un juego.

Para detenerlo, pulsa **SELECT + B** en cualquier parte, o toca **Detener** en la misma opción. Después de apagar la consola, abre Sound3DS e inícialo de nuevo.

**Controles**, en cualquier parte: **SELECT + A** pausa, **SELECT + X** siguiente, **SELECT + Y** anterior, **SELECT + B** salir.

- En 2DS y 3DS (no New), los juegos grandes como Smash Bros. reinician la consola al abrir y cerrar: la música se corta un momento y vuelve sola. También puede haber tirones cuando un juego carga.
- El ecualizador y el volumen parejo no se aplican en este modo.
- Mientras está activo, reproducir algo en Sound3DS ofrece detenerlo, para que no suenen los dos a la vez.
- Para borrar las canciones convertidas, ve a **Configuración → Reproducción → Música de segundo plano**. Tus canciones originales no se tocan.
- Probado solo en una Old 2DS. Si un juego no abre, detén el segundo plano; si sigue igual, desactiva las dos opciones de Luma y [abre un issue](https://github.com/PeppiDev/sound3ds/issues).

### Radios por internet
Una línea con una dirección `http://` o `https://` en una playlist `.m3u` es una radio en vivo (Icecast/SHOUTcast, MP3 o AAC). Por ejemplo, guarda esto como `Newgrounds Radio.m3u`:

```
#EXTM3U
#EXTINF:-1,Newgrounds Radio
https://stream.newgroundsradio.com/radio.mp3
```

Cópialo a `sdmc:/3ds/sound3ds/playlists/` o envíalo con [Sound3DS Share](https://github.com/PeppiDev/sound3ds-share) (llega directo a esa carpeta). Aparece en Local como cualquier playlist, y una playlist puede mezclar radios y canciones. La radio suena "EN VIVO", sin duración ni adelantar, muestra la canción que anuncia la emisora, se reconecta sola si se corta y, al reanudar tras una pausa, vuelve a lo que suena en ese momento.

### Sin pausas y repetir al instante
- **Sin pausas (gapless)** (Local): al terminar una canción la siguiente empieza sin silencio en medio. En MP3 se descartan el retardo y el relleno del codificador (etiqueta LAME), así que el corte es exacto; en FLAC y AAC las pistas se encadenan tal cual. Si la siguiente es de otro formato o frecuencia, hay un cambio breve como antes.
- **Repetir al instante** (SoundCloud, Bandcamp y tu servidor): la última canción que escuchaste queda en memoria (hasta 8 MB, unos 8 minutos a 128 kbps). Al repetirla o volver a ella suena enseguida, y adelantar dentro de una canción ya descargada entera también es instantáneo. Se guarda cuando la canción terminó de descargarse, que pasa cerca de su final. Las radios no se guardan.

### FLAC
El modo Local reproduce **FLAC** además de MP3 y AAC, con sus etiquetas (título, artista, álbum, pista) y su carátula embebida. En una Old 3DS/2DS suena bien la calidad CD (16-bit / 44,1 kHz) y el hi-res hasta **24-bit / 96 kHz**; los de más de 96 kHz (por ejemplo 192 kHz) son demasiado pesados y se saltan con un aviso. No se pierde nada al convertirlos: la 3DS sale a unos 32,7 kHz / 16-bit de todos modos. [Sound3DS Share](https://github.com/PeppiDev/sound3ds-share) convierte solo los FLAC de más de 48 kHz a 16-bit / 44,1 o 48 kHz al enviarlos (suenan igual en la consola y pesan unas 5 veces menos).

### Servidor propio (Navidrome / Subsonic)
Si tienes tu propio servidor de música con la API de Subsonic (**Navidrome**, Airsonic, Gonic…), la tarjeta **Servidor** del menú lo abre:

1. En el PC abre [Sound3DS Share](https://github.com/PeppiDev/sound3ds-share), toca **Conectar servidor** y escribe la dirección (por ejemplo `http://192.168.1.10:4533`), tu usuario y contraseña. Share los prueba contra el servidor.
2. Share muestra un QR. En la consola abre **Configuración → Recibir desde el PC** y escanéalo.
3. Listo: **Servidor** en el menú tiene las pestañas **Buscar · Favoritos · Álbumes · Al azar**.

- La consola nunca recibe tu contraseña: solo un token (el estándar de Subsonic, `md5(contraseña + sal)`). Se guarda en `sdmc:/3ds/sound3ds/server.json`; **Desconectar** en Configuración lo borra.
- El servidor convierte cada canción a **MP3 192 kbps** mientras escuchas (FLAC, Opus, lo que tengas), así que siempre suena en la 3DS. Se puede adelantar.
- La **estrella** marca la canción como favorita en el servidor (aparece en la pestaña Favoritos y en tus otras apps de Subsonic).
- **Descargas**: canciones y álbumes completos se bajan en MP3 192 kbps con etiquetas y carátula a `sdmc:/music/<servidor>/` (por ejemplo `sdmc:/music/Navidrome/`). Las sueltas forman el álbum **Navidrome** en Local, con su propia portada; los álbumes conservan su nombre y carátula.
- **Fuera de casa**: la consola solo necesita llegar a la dirección que conectaste. En casa basta la IP local. Para escuchar fuera, publica el servidor detrás de un proxy inverso con **HTTPS** (Caddy, nginx, un Cloudflare Tunnel…) o una VPN como Tailscale, y conecta esa dirección. Evita abrir el puerto del servidor a internet por **HTTP** sin cifrar: el token y tu música viajarían a la vista.

### Bandcamp
La tarjeta **Bandcamp** es para escuchar y descubrir, sin cuenta: **Buscar** (canciones o álbumes), **Populares**, **Destacados** (álbumes) y **Novedades**, del Descubrir de Bandcamp. Suena el mismo MP3 de 128 kbps que Bandcamp deja escuchar a cualquiera; las canciones que el artista solo permite comprando se saltan.
- **Sin descargas**: Bandcamp vive de que la gente compre música, así que Sound3DS no descarga de ahí. Compra el álbum en Bandcamp si quieres tenerlo (después puedes pasarlo a la consola con Share).
- **Cuenta (experimental)**: Share puede conectar tu cuenta de Bandcamp (**Conectar Bandcamp**) y entonces la pestaña del medio pasa a ser **Tu colección**. En nuestras pruebas no funcionó de forma confiable (la colección puede aparecer vacía), así que tómalo como experimental.
- Bandcamp no tiene una API pública para escuchar: Sound3DS usa las mismas rutas que su web, así que podría dejar de funcionar si Bandcamp las cambia.

---

## 📲 Sound3DS Share: conectar tu cuenta y pasar música desde el PC
<p align="center">
  <a href="https://github.com/PeppiDev/sound3ds-share">
    <img src="https://raw.githubusercontent.com/PeppiDev/sound3ds-share/main/docs/share-pc.png" alt="Sound3DS Share en el PC" width="640">
  </a>
</p>

**[Sound3DS Share](https://github.com/PeppiDev/sound3ds-share)** es la app compañera para el PC (Windows, Linux y, de forma experimental, macOS). **Es necesaria para conectar tu cuenta de SoundCloud** (pasos en [Cuenta de SoundCloud](#cuenta-de-soundcloud)) y además sirve para **llenar el modo Local sin sacar la tarjeta SD**:

1. Abre **Sound3DS Share**, explora tus carpetas y elige canciones. Se agrupan por álbum con su carátula y etiquetas, y puedes corregir lo que falte (álbum, artista, número de pista, carátula) antes de enviar.
2. Toca **Generar QR**.
3. En la consola abre **Configuración → Recibir desde el PC** y escanéalo: las canciones se descargan por Wi-Fi a `sdmc:/music` en segundo plano (sin cortar la música) y aparecen en **Local**, cada una en su álbum del cover flow.

Share también envía **playlists de radios** (archivos `.m3u` con direcciones de streams): llegan a `sdmc:/3ds/sound3ds/playlists/` y aparecen en Local al instante. Si envías una de nuevo, reemplaza a la anterior.

Las descargas e instrucciones de Sound3DS Share están en su repositorio: **https://github.com/PeppiDev/sound3ds-share** (la app Sound3DS QR aparte sigue funcionando, pero ya no hace falta).

---

## 🛠️ Compilación y Ejecución

El proyecto utiliza un contenedor aislado con **Podman** y el toolchain oficial `devkitpro/devkitarm`.

### 1. Compilar el binario `.3dsx`
```bash
./scripts/build_bg.sh
./scripts/build.sh
```
`build_bg.sh` compila el módulo del modo segundo plano, que la app lleva dentro. Sin él, la app compila igual pero sin ese modo.

### 2. Ejecutar en el emulador Azahar (Citra Fork)
```bash
./scripts/run_azahar.sh
```

### 3. Probar en el PC el camino HLS/AAC
```bash
tests/host/run.sh <carpeta con playlist.m3u8, init.mp4 y seg0.m4s, seg1.m4s...>
```
Compila el demuxer y Helix AAC para el PC, decodifica los segmentos y compara el resultado con ffmpeg (debe superar 40 dB de SNR).

### 4. Generar el `.cia`
```bash
./scripts/build_cia.sh
```
Necesita en el equipo `makerom` ([Project_CTR](https://github.com/3DSGuy/Project_CTR)) y `bannertool`; por defecto los busca en `~/.local/share/3ds-tools/` (se pueden indicar con `MAKEROM=` y `BANNERTOOL=`). El ícono, el banner y su sonido están en `cia/`.

### 5. Instalar en tu consola física (Old 3DS / 2DS / New 3DS)
- **Como `.cia`**: sirve el archivo con un servidor local (por ejemplo `serve_cia.py`) y, en FBI, usa *Remote Install → Scan QR Code*. Queda en el menú HOME.
- **Como `.3dsx`**: copia `sound3ds.3dsx` y `sound3ds.smdh` a `sdmc:/3ds/sound3ds/` y ábrelo desde el **Homebrew Launcher**.

Los binarios no se guardan en el repositorio; cada versión se publica en GitHub Releases.

---

## 📌 Estado Actual y Próximos Pasos

- Probado en hardware real: Old 2DS, New 3DS XL y New 2DS XL (Luma3DS). Falta probar el respaldo CSND en consola (Azahar no lo reproduce).
- El streaming soporta MP3 progresivo y HLS con AAC-LC en fMP4. Las pistas cifradas (DRM) de SoundCloud no se pueden reproducir.
- Carga del decodificador AAC medida por un usuario en una Old 3DS real: estable en 12-13 % (la pantalla superior la muestra en porcentaje).
- FLAC en una Old 2DS: 16-bit / 44,1 kHz y 24-bit / 96 kHz suenan bien (se decodifica en el segundo núcleo); 192 kHz no alcanza.
- 0.9.0 (radios, sin pausas, repetir al instante, fuente y temas nuevos) y 1.0.0 (segundo plano, letras, ecualizador, visualizadores y minijuegos) probadas en una Old 2DS.
- La colección de la cuenta de Bandcamp es experimental y no apareció en nuestras pruebas.
- El `client_id` de SoundCloud está fijo en el código y la verificación SSL está desactivada; se revisarán al evaluar proveedores.
- La evaluación de migración a YouTube Music está en [`docs/YOUTUBE_MUSIC_EVALUATION.md`](docs/YOUTUBE_MUSIC_EVALUATION.md).

## 🤖 Uso de IA

Sí, Sound3DS se desarrolló con IA (Claude). No lo escondo, y aquí está cómo.

No fue *vibe coding* (pedirle cosas a un chat y pegar lo que salga). Se trabajó con **desarrollo guiado por especificaciones** (SDD, *spec-driven development*):

1. **Primero la especificación.** Cada función parte de un documento: qué debe hacer, por qué, qué límites tiene (la CPU y la memoria de una Old 3DS, un formato, un servicio) y cómo se sabe que está terminada. El diseño, el alcance y lo que *no* se hace los decido yo.
2. **La IA implementa contra esa especificación**, en C, con las mismas bibliotecas de devkitPro que usa cualquier homebrew.
3. **Se verifica.** Primero con pruebas automáticas en el emulador (Azahar) y después en consolas reales: Old 2DS, New 3DS XL y New 2DS XL. Nada sale en una versión sin funcionar en hardware.
4. **Manda lo que dice el hardware.** Varias decisiones salieron de medir en la consola y no de la teoría: el botón de los audífonos se encontró leyendo los registros del códec en una 2DS, los FLAC de 192 kHz se descartaron porque una Old 2DS no alcanza a decodificarlos, y un cuelgue al adelantar se encontró y se corrigió en la consola.

La IA escribe la mayor parte del código; las decisiones, las pruebas y la responsabilidad por lo que se publica son mías. Si algo falla, abre un issue: lo voy a leer yo.

<details>
<summary>Si llegaste hasta aquí solo para ver si se usó IA</summary>

<br>

Entonces esta parte es para ti. Si tu revisión de este proyecto empezó y terminó en esta sección, no revisaste el proyecto: revisaste una palabra. Si descartas una app, un homebrew o cualquier código apenas lees "IA", te invito a revisar ese criterio, porque un criterio que cabe en un Ctrl+F no es un criterio, es un filtro. Juzgar un programa por cómo se escribió y no por lo que hace es como juzgar un libro por la máquina de escribir con que se escribió. Es muy probable que ya uses software hecho en parte con IA; la diferencia es que aquí te lo dijeron.

La pregunta útil no es "¿se usó IA?", sino: ¿funciona?, ¿es estable?, ¿respeta a quien lo usa?, ¿su código está abierto para revisarlo? Todo Sound3DS está en este repositorio. Léelo, pruébalo en tu consola y critícalo por lo que encuentres. Esa crítica sí me sirve. "AI slop", en cambio, no es una crítica: es la forma más rápida de opinar sobre algo sin haberlo abierto.

La 3DS lleva años sin soporte oficial. Lo que la mantiene viva es gente haciéndole cosas nuevas, con las herramientas que tenga a mano. Comentar "AI slop" bajo el trabajo de otro todavía no ha mantenido viva ninguna consola. Si de verdad te importa la calidad del homebrew, el repositorio acepta issues y pull requests; eso sí, cuesta un poco más que un comentario.

</details>

## 🙌 Créditos y licencias de terceros

- [minimp3](https://github.com/lieff/minimp3) (CC0) para MP3, [Helix AAC](https://github.com/pschatzmann/arduino-libhelix) de RealNetworks (RPSL) para AAC, [stb_image](https://github.com/nothings/stb) (dominio público / MIT) para carátulas, [quirc](https://github.com/dlbeer/quirc) (ISC) para leer QR, [dr_flac](https://github.com/mackron/dr_libs) (dominio público / MIT-0) para FLAC y la fuente [Nunito](https://github.com/googlefonts/nunito) (SIL OFL 1.1).
- [devkitPro](https://devkitpro.org): libctru, citro2d/citro3d, libcurl, mbedTLS y jansson.
- Los textos de las licencias de terceros están en [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).

## 📄 Licencia

Sound3DS se publica bajo la [licencia MIT](LICENSE). Los componentes de terceros mantienen sus propias licencias (ver [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)); el decodificador Helix AAC de `source/helix-aac/` está bajo la RealNetworks Public Source License.

## Versionado y notas de cambios

Consulta [`CHANGELOG.md`](CHANGELOG.md) para el historial. Esta versión registra el trabajo de audio, el cambio de pista y el diagnóstico de errores; no declara compatibilidad universal de formatos ni una migración de proveedor terminada.
