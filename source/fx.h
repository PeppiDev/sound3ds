#ifndef FX_H
#define FX_H

// Procesado del audio ya decodificado: ecualizador, volumen normalizado y limitador.
// No depende de la consola (se puede compilar y medir en el PC). Lo llama solo el hilo de
// audio, salvo fx_set_* (basta con que escriban un valor) y lo que protege audio.c.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Preajustes, en el orden en que se muestran
enum { FX_EQ_OFF = 0, FX_EQ_BASS, FX_EQ_TREBLE, FX_EQ_VOICE, FX_EQ_ROCK, FX_EQ_SPEAKER, FX_EQ_COUNT };

#define FX_TARGET_LUFS (-12.0f)   // a este nivel se llevan todas las canciones

// Qué tan fuerte es una canción (sonoridad integrada, ITU-R BS.1770)
typedef struct {
    uint64_t key;   // identifica la canción (0 = desconocida)
    float lufs;
    float secs;     // segundos medidos (0 = nunca se midió)
    bool fixed;     // viene de su etiqueta ReplayGain: no hace falta medir
} FxLoud;

void fx_set_eq(int preset);
void fx_set_norm(bool on);

// Empieza otra canción. Con la misma key sigue la medición (se adelantó dentro de ella).
void fx_track(const FxLoud* info);
// Se vació el audio: olvidar lo que quedaba en los filtros
void fx_flush(void);
// Procesa n muestras estéreo en su lugar
void fx_process(int16_t* pcm, size_t n, int rate);

// Medición de la canción anterior, si aportó algo nuevo (una sola vez)
bool fx_take_measured(FxLoud* out);
// Da por terminada la canción actual (al salir) para poder guardar su medición
void fx_finish(void);

// Ajuste que se aplica ahora por la normalización, en dB
float fx_norm_db(void);

#endif // FX_H
