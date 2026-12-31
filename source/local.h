#ifndef LOCAL_H
#define LOCAL_H

// Música local: busca MP3 en la tarjeta SD y los reproduce leyendo el archivo
// en un hilo, igual que el streaming de red pero desde disco.

#include <3ds.h>
#include <stdbool.h>
#include "audio.h"
#include "localdb.h"
#include <stdint.h>
#include <stdio.h>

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
// Descripción del marco TXXX con el ID de la pista en SoundCloud
#define LOCAL_SC_ID_DESC "SOUNDCLOUD_ID"

// ---- Búsqueda de canciones (localscan.c) ----
// Pone la biblioteca al día. Tarda: va en un hilo, que publica listas cada vez más completas
// (el índice guardado, los archivos que hay, las etiquetas). El avance queda en la SD.
void local_scan(bool in_thread);
// Termina pronto, guardando lo avanzado
void local_scan_abort(void);
// Las carpetas cambiaron mientras busca: que las vuelva a recorrer
void local_scan_again(void);
// true si ese pedido llegó cuando ya terminaba: hay que buscar otra vez
bool local_scan_unfinished(void);

// Recoge la última lista publicada, ordenada por álbum (SoundCloud primero, sin álbum al
// final), número de pista y título. Quien la recoge la libera con free. false si no hay.
bool local_scan_take(LocalTrack** tracks, int* count);
bool local_scan_ready(void);

// Canciones cuyas etiquetas se leyeron desde la última lista (se reconocen por `path`)
#define LOCAL_PATCH_MAX 64
int local_scan_patches(LocalTrack* out, int max);

// Lo que está en pantalla: sus etiquetas se leen primero. Rutas de la lista publicada.
#define LOCAL_FOCUS_MAX 24
void local_scan_focus(const char* const* paths, int n);

// Avance (se puede consultar desde otro hilo): archivos encontrados y etiquetas leídas
void local_scan_progress(int* found, int* read_new);
int local_scan_pending(void);     // canciones con etiquetas por leer
bool local_scan_finishing(void);      // buscando, y quedan pocas por leer
int local_scan_left_out(void);    // canciones que no caben en LOCAL_MAX_TRACKS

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
