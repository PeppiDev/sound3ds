#ifndef CHART_H
#define CHART_H

// Notas del juego de ritmo a partir del audio. Recibe lo decodificado antes de que se oiga,
// busca los golpes (saltos de energía por bandas), estima el pulso y elige cuáles tocar.
// No depende de la consola. La misma canción desde el principio da siempre las mismas notas.

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define CHART_LANES 4        // 0 y 1 mano izquierda (graves), 2 y 3 mano derecha (agudos)

typedef enum { CHART_EASY = 0, CHART_NORMAL, CHART_HARD, CHART_LEVELS } ChartLevel;
// Para Salto: una sola acción, con tiempo de caer entre una y otra (CHART_JUMP + dificultad)
#define CHART_JUMP 3
#define CHART_CONFIGS 6

// Lo que el análisis necesita oír después de un golpe antes de decidir (en ms, el peor caso)
#define CHART_DELAY_MS 840

typedef struct {
    uint32_t ms;             // desde la primera muestra entregada tras chart_reset
    uint8_t lane;            // en Fácil: 0 (izquierda) o 3 (derecha)
} ChartNote;

// Empieza una canción
void chart_reset(int config);

// Audio estéreo de 16 bits, en trozos de cualquier tamaño (hilo de audio)
void chart_feed(const int16_t* pcm, size_t n, int rate);

// Siguiente nota, en orden (hilo principal). false = todavía no hay más
bool chart_take(ChartNote* out);

// Pulso estimado en milésimas de pulso por minuto (0 = sin pulso claro). Para diagnóstico
int chart_bpm_x1000(void);

#endif // CHART_H
