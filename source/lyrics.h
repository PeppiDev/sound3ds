#ifndef LYRICS_H
#define LYRICS_H

// Letras de la música local, con tiempos (LRC) o sin ellos.
//
// Se buscan en este orden: "<canción>.lrc" junto al archivo, el marco SYLT, y el texto
// embebido (USLT en MP3; SYNCEDLYRICS, LYRICS o UNSYNCEDLYRICS en FLAC), que también puede
// ser LRC. La lectura corre en un hilo aparte: la SD puede tardar.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t ms;        // cuándo empieza (0 si la letra no tiene tiempos)
    const char* text;   // UTF-8, dentro de buf
} LyricLine;

typedef struct {
    LyricLine* lines;
    int count;
    bool synced;
    char* buf;
} Lyrics;

// Lee la letra de una canción. false si no tiene. Liberar con lyrics_free.
bool lyrics_read(const char* song_path, Lyrics* out);
void lyrics_free(Lyrics* ly);
// Línea que se canta en ese momento (-1: todavía ninguna)
int lyrics_line_at(const Lyrics* ly, uint32_t ms);

// --- En segundo plano: la letra de lo que suena ---
// Pide la de esta canción ("" o NULL = nada). Repetir la misma ruta no hace nada.
void lyrics_request(const char* song_path);
void lyrics_reload(void);               // llegó un .lrc: volver a leer la que suena
void lyrics_poll(void);                 // en cada cuadro
const Lyrics* lyrics_current(void);     // NULL si no hay o aún se lee
uint32_t lyrics_generation(void);       // cambia con cada letra (para rehacer el dibujo)
bool lyrics_loading(void);
void lyrics_exit(void);

// Ajuste a mano de la canción que suena, en ms (positivo = la letra se adelanta). Se recuerda.
int  lyrics_shift(void);
void lyrics_shift_add(int ms);

#endif // LYRICS_H
