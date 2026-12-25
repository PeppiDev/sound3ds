#ifndef AUDIO_H
#define AUDIO_H

#include <3ds.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "fx.h"

#define AUDIO_SAMPLE_RATE   44100
#define AUDIO_CHANNELS      2
#define AUDIO_BUF_SAMPLES   4096
#define AUDIO_NUM_BUFFERS   3
#define AUDIO_RING_SIZE     (256 * 1024) // 256 KB ring buffer para streaming MP3

typedef enum {
    AUDIO_BACKEND_NONE = 0,
    AUDIO_BACKEND_NDSP,   // Preferido: requiere sdmc:/3ds/dspfirm.cdc
    AUDIO_BACKEND_CSND    // Respaldo sin firmware DSP
} AudioBackend;

// Formato de los bytes que se entregan con audio_feed_mp3_data
typedef enum {
    AUDIO_CODEC_MP3 = 0,
    AUDIO_CODEC_AAC,       // tramas AAC con cabecera ADTS
    AUDIO_CODEC_PCM        // PCM de 16 bits estéreo intercalado ya decodificado (FLAC)
} AudioCodec;

// Inicializa NDSP (o CSND como respaldo) y el worker multihilo de decodificación PCM
bool audio_init(void);

// Comprueba si el subsistema de audio está correctamente inicializado
bool audio_is_initialized(void);
const char* audio_get_init_error(void);

// Backend de salida activo
AudioBackend audio_get_backend(void);
const char* audio_get_backend_name(void);

// Tiempo reproducido de la pista actual, según las muestras enviadas al hardware
uint32_t audio_get_position_ms(void);

// Pistas encadenadas sin pausa (gapless): la fuente avisa que los próximos bytes que
// entregue son una pista nueva. skip = muestras a descartar al inicio (retardo del
// codificador MP3), total = muestras que dura (0 = desconocido, no se recorta el final).
// La primera tras audio_clear_buffers solo fija el recorte; las siguientes, al oírse,
// reinician la posición y suman uno a audio_track_changes.
void audio_begin_track(uint32_t skip, uint64_t total);
// Qué tan fuerte es la pista que viene (volumen normalizado). Antes de audio_begin_track y
// de entregar sus datos; si hay otra sonando, vale desde donde empiece la nueva.
void audio_set_loudness(const FxLoud* l);
// Medición terminada, para guardarla. finish: dar por terminada la pista actual (al salir)
bool audio_take_loudness(FxLoud* out, bool finish);
// Cambios de pista oídos desde audio_clear_buffers (se actualiza con audio_get_position_ms)
uint32_t audio_track_changes(void);

// Porcentaje de tiempo real que consume decodificar (100 = no alcanza a tiempo)
int audio_get_decode_load_percent(void);

AudioCodec audio_get_codec(void);

// true si el decodificador se quedó sin datos MP3 y está emitiendo silencio
bool audio_is_starved(void);

// Detiene el audio y libera el backend, buffers lineales e hilo
void audio_exit(void);

// Control de transporte
void audio_play(void);
void audio_pause(void);
void audio_stop(void);
bool audio_is_playing(void);

// Control de volumen (0.0f = silencio, 1.0f = maximo)
void audio_set_volume(float vol);
float audio_get_volume(void);

// Elige el decodificador; llamar tras audio_clear_buffers y antes de alimentar datos
void audio_set_codec(AudioCodec codec);

// Modo PCM: frecuencia del audio que se entrega con audio_feed_mp3_data y la carga de
// decodificación medida por quien decodifica (0..1 = tiempo de CPU / duración del audio)
void audio_set_pcm_rate(int rate);
void audio_report_decode_load(float load);

// Alimenta el ring buffer con bytes comprimidos (MP3 o ADTS según el códec)
size_t audio_feed_mp3_data(const uint8_t* data, size_t len);

// Reinicia el ring buffer de audio (para saltar o cambiar de pista)
void audio_clear_buffers(void);

// Obtiene el porcentaje de llenado del ring buffer (0 - 100)
int audio_get_buffer_fill_percent(void);

// Las próximas num_samples muestras (estéreo) desde la que se oye ahora, para el visualizador.
// Devuelve la frecuencia, o 0 si no hay nada sonando.
int audio_get_playing_samples(int16_t* out_samples, size_t num_samples);

// Audio por adelantado, para el juego de ritmo: con esto activo, cada canción que empiece
// después de audio_clear_buffers junta AUDIO_AHEAD_MS ya decodificados (y analizados con
// chart_feed) antes de sonar, y espera a audio_ahead_release. Al desactivarlo, lo que queda
// guardado termina de sonar sin cortes.
#define AUDIO_AHEAD_MS 2500
bool audio_set_ahead(bool on, int chart_config);   // false = sin memoria
bool audio_ahead_active(void);    // la canción actual va con adelanto
bool audio_ahead_ready(void);     // ya juntó lo necesario (o la canción es más corta)
void audio_ahead_release(void);   // que empiece a sonar
uint32_t audio_ahead_epoch(void); // cambia con cada canción (o salto) que empieza de cero

// Con la tapa cerrada: si el sistema durmió el DSP, lo vuelve a despertar
void audio_keep_dsp_awake(void);

// Guarda la salida de audio del códec con la tapa abierta (llamar al iniciar)
void audio_remember_output_route(void);

// Tapa cerrada sin audífonos: fuerza los parlantes. Abierta: deja la salida como estaba.
// Llamar periódicamente; solo escribe en el códec si hace falta.
void audio_route_for_lid(bool closed);

#endif // AUDIO_H
