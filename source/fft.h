#ifndef FFT_H
#define FFT_H

// Espectro de lo que suena, para los visualizadores. No depende de la consola.

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define FFT_POINTS 1024          // muestras por análisis (~23 ms, 43 Hz por punto)
#define FFT_LEVELS 32            // barras de los visualizadores modernos (60 Hz a 14 kHz)
#define FFT_NUM_BANDS 16         // barras de los temas retro (y energía de la mascota)

typedef struct {
    float level[FFT_LEVELS];     // 0..1: sube rápido y cae con peso
    float peak[FFT_LEVELS];      // 0..1: se queda un momento arriba y después cae
    float slow[FFT_LEVELS];      // 0..1: sigue a level con retraso
    float bass;                  // 0..1: golpe de los graves
} Spectrum;

void fft_init(void);

// Analiza FFT_POINTS muestras estéreo (NULL = silencio: todo cae). dt: segundos desde la última vez
void fft_process(const int16_t* pcm_stereo, int rate, float dt);

// Movimiento inventado, para ver un diseño cuando no suena nada
void fft_demo(float t, float dt);

const Spectrum* fft_spectrum(void);

// Las mismas barras agrupadas en 16, de 0 a 255
void fft_get_bands(uint8_t out_bands[FFT_NUM_BANDS]);
void fft_get_peaks(uint8_t out_peaks[FFT_NUM_BANDS]);

#endif // FFT_H
