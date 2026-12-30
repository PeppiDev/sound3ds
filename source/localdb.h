#ifndef LOCALDB_H
#define LOCALDB_H

// Memoria compacta de la biblioteca local y su índice en la SD. No depende de la
// consola: también se compila en el PC (tests/host/test_library.c), y Sound3DS Share
// escribe este mismo índice (pc/library_index.py): si cambia aquí, cambia allá.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LOCAL_MAX_TRACKS 10000
#define LOCAL_PATH_MAX   256      // rutas más largas no se incluyen
#define LOCAL_SC_ALBUM   "SoundCloud"

// Los textos nunca son NULL ("" si no hay dato) y siguen siendo válidos hasta cerrar la
// app, aunque la lista se vuelva a leer: se pueden guardar los punteros.
typedef struct {
    const char* path;
    const char* title;
    const char* artist;
    const char* album;           // vacío si no tiene
    const char* album_artist;    // vacío si no tiene
    uint32_t key;                // local_path_key(path)
    uint32_t duration_ms;        // 0 si no se sabe: se estima al reproducir
    uint32_t cover_off;          // posición de la imagen embebida en el archivo
    uint32_t cover_len;          // tamaño de la imagen (0 = sin carátula)
    uint32_t file_size;
    uint16_t track_no;           // 0 si no tiene
    bool is_aac : 1;             // .aac con tramas ADTS (descargas de SoundCloud en AAC)
    bool is_flac : 1;            // .flac: se decodifica en el hilo de lectura y se entrega como PCM
    bool pending : 1;            // etiquetas sin leer: los datos salen del nombre y la carpeta
} LocalTrack;

// FNV-1a de la ruta sin distinguir mayúsculas (la SD tampoco las distingue)
uint32_t local_path_key(const char* path);

// ---- Textos: se guardan una sola vez y no se liberan. Solo los usa el hilo que busca. ----
const char* localdb_str(const char* s);      // copia (rutas y títulos). NULL sin memoria
const char* localdb_intern(const char* s);   // copia única (artistas y álbumes). NULL sin memoria
size_t localdb_text_bytes(void);

// ---- Lista de canciones ----
typedef struct {
    LocalTrack* t;
    int count, cap;
} TrackList;

bool localdb_push(TrackList* l, const LocalTrack* t);   // false sin memoria o en el límite

// Búsqueda por ruta: tabla de índices de una lista
typedef struct { uint16_t* slots; } TrackHash;          // {0} = vacía
bool localdb_hash_build(TrackHash* h, const LocalTrack* t, int count);
void localdb_hash_add(TrackHash* h, const LocalTrack* t, int i);
int localdb_hash_find(const TrackHash* h, const LocalTrack* t, const char* path, uint32_t key);  // -1 si no está
void localdb_hash_free(TrackHash* h);

// Orden de la biblioteca: SoundCloud y descargas primero, álbumes de la A a la Z, sin álbum
// al final; dentro, por número de pista y título. Devuelve un arreglo de punteros (free).
const LocalTrack** localdb_sort(const LocalTrack* t, int count);
// Copia ordenada (free)
LocalTrack* localdb_flatten(const LocalTrack** order, int count);

// ---- Índice en la SD ----
// `old_format` queda en true si venía de una versión anterior y conviene guardarlo de nuevo
bool localdb_load(const char* file, TrackList* out, bool* old_format);
bool localdb_save(const char* file, const LocalTrack** order, int count);

#endif // LOCALDB_H
