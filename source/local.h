#ifndef LOCAL_H
#define LOCAL_H

// Música local: busca MP3 en la tarjeta SD y los reproduce leyendo el archivo
// en un hilo, igual que el streaming de red pero desde disco.

#include <3ds.h>
#include <stdbool.h>
#include "audio.h"
#include <stdint.h>
#include <stdio.h>

#define LOCAL_MAX_TRACKS 2000

typedef struct {
    char path[256];
    char title[128];
    char artist[64];
    char album[96];          // TALB (vacío si no tiene)
    char album_artist[64];   // TPE2 (vacío si no tiene)
    int track_no;            // TRCK (0 si no tiene)
    uint32_t duration_ms;    // TLEN (0 si no tiene: se estima al reproducir)
    uint32_t cover_off;      // posición de la imagen embebida (APIC) en el archivo
    uint32_t cover_len;      // tamaño de la imagen (0 = sin carátula)
    uint32_t file_size;
    bool is_aac;             // .aac con tramas ADTS (descargas de SoundCloud en AAC)
    bool is_flac;            // .flac: se decodifica en el hilo de lectura y se entrega como PCM
} LocalTrack;

// Metadatos que se escriben en una etiqueta ID3v2.3 nueva
typedef struct {
    const char* title;
    const char* artist;
    const char* album;
    const char* album_artist;
    int track_no;            // 0 = no escribir
    uint32_t duration_ms;    // 0 = no escribir
    const uint8_t* jpeg;     // carátula (puede ser NULL)
    size_t jpeg_len;
    const char* sc_id;       // ID de la pista en SoundCloud (marco TXXX SOUNDCLOUD_ID); NULL = no escribir
} LocalTagInfo;

// Carpetas donde se buscan canciones (subcarpetas incluidas)
#define LOCAL_MUSIC_HINT "sdmc:/music"
// Donde se guardan las descargas de SoundCloud (forman el álbum "SoundCloud")
#define LOCAL_SC_DIR     "sdmc:/music/SoundCloud"
#define LOCAL_SC_ALBUM   "SoundCloud"
// Descripción del marco TXXX con el ID de la pista en SoundCloud
#define LOCAL_SC_ID_DESC "SOUNDCLOUD_ID"

// Recorre las carpetas de música y llena `out` ordenado por álbum (SoundCloud primero,
// sin álbum al final), número de pista y título. Devuelve cuántas pistas encontró.
int local_scan(LocalTrack* out, int max);

// Avance del escaneo en curso (se puede consultar desde otro hilo): canciones
// encontradas y cuántas de ellas hubo que leer (las del índice no se leen)
void local_scan_progress(int* found, int* read_new);

// Lee la imagen embebida de la pista (malloc; liberar con free). NULL si no tiene.
uint8_t* local_read_cover(const LocalTrack* t, size_t* out_len);

// Escribe una etiqueta ID3v2.3 completa al inicio de `f` (posición actual)
bool local_write_id3(FILE* f, const LocalTagInfo* info);

// Lee el ID de SoundCloud guardado en la etiqueta (TXXX SOUNDCLOUD_ID). false si no lo tiene.
bool local_read_sc_id(const char* path, char* out, size_t out_sz);

// Duración aproximada del MP3 (cabecera Xing/Info si existe; si no, por bitrate).
uint32_t local_estimate_duration_ms(const char* path);

// Dónde está el audio de un MP3/AAC y cuánto recortar para que no sobre silencio
typedef struct {
    long begin, end;    // bytes de audio [begin, end) sin etiquetas ID3
    uint32_t skip;      // muestras a descartar al inicio
    uint64_t total;     // muestras de la pista (0 = desconocido)
    int rate;           // frecuencia (0 = no se pudo leer)
    long toc_base;      // MP3 de bitrate variable: dónde empieza lo que mide toc
    uint8_t toc[100];   // toc[i]: fracción de los bytes (de 256) al i % del tiempo
    bool has_toc;
} LocalLayout;
void local_stream_layout(FILE* f, bool aac, LocalLayout* out);

// Empieza a leer el archivo desde la fracción `ratio` (0 = inicio) hacia el audio
bool local_start_stream(const char* path, float ratio);
// El último FLAC no se reprodujo por ser demasiado pesado para la consola (más de 96 kHz)
bool local_last_too_heavy(void);

// Cómo llegan al motor de audio los bytes de esta pista
static inline AudioCodec local_codec(const LocalTrack* t) {
    return t->is_flac ? AUDIO_CODEC_PCM : t->is_aac ? AUDIO_CODEC_AAC : AUDIO_CODEC_MP3;
}

void local_stop_stream(void);

// Gapless: el hilo terminó de leer el archivo y espera el siguiente. Hay que contestar
// con local_set_next (mismo formato; se encadena sin corte) o local_decline_next.
bool local_wants_next(void);
void local_set_next(const char* path);
void local_decline_next(void);

bool local_is_streaming(void);

// Motivo del último fallo (cadena vacía si no hubo)
const char* local_get_error(void);

#endif // LOCAL_H
