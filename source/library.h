#ifndef LIBRARY_H
#define LIBRARY_H

// Biblioteca local agrupada por álbum (etiqueta TALB) para el cover flow.
// Las carátulas se decodifican en un hilo de baja prioridad, empezando por el
// álbum enfocado, y se guardan en sdmc:/3ds/sound3ds/covers para abrir rápido
// la próxima vez. Cada carátula queda como textura RGB565 de 128x128 ya en el
// orden de mosaico de la GPU.

#include <3ds.h>
#include <stdbool.h>
#include "local.h"

#define LIB_COVER_SIZE 128
#define LIB_MAX_ALBUMS LOCAL_MAX_TRACKS
// Álbum virtual "Todas las canciones" del cover flow (no existe en la biblioteca: es
// solo una lista de referencias a las canciones ya cargadas)
#define LIB_ALL (-2)
// Álbum virtual "Favoritos" (las canciones con estrella)
#define LIB_FAV (-3)
// Canciones con versión para el segundo plano: solo aparece al pedirla en Configuración
#define LIB_BG (-4)
// Playlists propias (playlists.c): LIB_PL(i) es la playlist i en el cover flow
#define LIB_PL_BASE (-100)
#define LIB_PL(i) (LIB_PL_BASE - (i))
#define LIB_IS_PL(id) ((id) <= LIB_PL_BASE)
#define LIB_PL_INDEX(id) (LIB_PL_BASE - (id))

typedef struct {
    const char* name;    // "Sin álbum" para las pistas sin etiqueta (válido hasta cerrar la app)
    const char* artist;  // artista del álbum, o "Varios artistas"
    int first, count;    // rango de sus pistas en el arreglo de pistas (contiguo)
    bool is_soundcloud;  // álbum de descargas de SoundCloud: carátula propia
    bool is_server;      // canciones sueltas descargadas del servidor propio: carátula propia
    bool is_unknown;     // pistas sin álbum
    bool has_art;        // alguna pista trae carátula embebida
} LibAlbum;

// Agrupa las pistas (ya ordenadas) y arranca la carga de carátulas. Reemplaza la
// biblioteca anterior; las carátulas ya cargadas que siguen sirviendo se conservan.
void library_build(const LocalTrack* tracks, int count);

// Detiene el hilo y libera las carátulas
void library_exit(void);

int library_album_count(void);
const LibAlbum* library_album(int i);

// Álbum que contiene la pista (índice en el arreglo de pistas), -1 si ninguno
int library_album_of_track(int track_idx);

// Álbum enfocado en el cover flow: sus carátulas (y las vecinas) se cargan primero
void library_set_focus(int album);

// Cambia cada vez que se reconstruye la biblioteca (para invalidar texturas)
u32 library_generation(void);

// Identifica la carátula del álbum: no cambia al rehacer la biblioteca si la imagen es la misma
u32 library_cover_key(int album);

// Se leyeron las etiquetas de una pista: si trae la primera carátula de su álbum, pasa a
// ser la del álbum. true si cambió.
bool library_track_updated(int track_idx, const LocalTrack* t);

// Copia la carátula lista (128x128 RGB565 en mosaico) a dst. false si aún no está.
bool library_copy_cover(int album, u16* dst);

#endif // LIBRARY_H
