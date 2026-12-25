#ifndef RHYTHM_H
#define RHYTHM_H

// Juego de ritmo para la pantalla superior: las notas salen de la canción que suena
// (chart.c) y se tocan con ← ↑ (mano izquierda) y X A (derecha). Aquí van las reglas, el
// puntaje y los récords; main.c maneja el audio y gfx.c dibuja.
//
// Salto usa lo mismo con otra acción: en cada golpe llega un obstáculo y hay que saltarlo.
// Saltar justo en el golpe lo pasa por el punto más alto.

#include <3ds.h>
#include <stdbool.h>
#include "chart.h"

#define RHYTHM_MAX_NOTES 64
#define RHYTHM_COUNT_MS 3000     // cuenta antes de empezar
#define RHYTHM_HOLD_MS 1900      // si el audio aún no está listo, la cuenta espera aquí

typedef enum {
    RH_IDLE = 0,     // no suena nada (o es una radio)
    RH_OFFER,        // suena algo que no empezó con el juego: ofrecer partir de cero
    RH_COUNT,        // cuenta regresiva (o cargando)
    RH_PLAY,
    RH_RESULT
} RhythmPhase;

typedef enum { RH_NONE = 0, RH_PERFECT, RH_GOOD, RH_MISS } RhythmJudge;

typedef struct {
    float t;                 // ms de la canción en que hay que tocarla
    uint8_t lane;
    uint8_t judge;           // RhythmJudge
    bool used;
} RhythmNote;

typedef struct {
    RhythmPhase phase;
    ChartLevel level;
    bool jump;               // es Salto, no Ritmo
    float jump_len;          // ms que dura un salto
    float jump_at;           // ms de la canción en que despegó
    bool air, queued;        // en el aire; tocó saltar justo antes de caer
    float land_t;            // s desde que cayó
    bool radio;              // RH_IDLE porque es una radio
    float clock;             // ms de la canción, suavizado
    float approach;          // ms que tarda una nota en llegar
    RhythmNote notes[RHYTHM_MAX_NOTES];

    int score, combo, best_combo;
    int perfect, good, miss;
    float cal;               // corrección aprendida del tiempo de los toques (ms)
    float err_sum;
    int err_n;

    RhythmJudge last;        // último resultado, y hace cuánto (s)
    float last_t;
    float lane_flash[CHART_LANES];   // s que quedan del brillo al tocar
    float hit_t[CHART_LANES];        // s desde el último acierto (grande = nada)
    RhythmJudge hit_kind[CHART_LANES];
    bool held[CHART_LANES];

    uint64_t song;           // clave de la canción para el récord
    int record;              // récord de esta canción y dificultad (0 = no hay)
    bool new_record;
    bool practice;           // no empezó desde el principio: no guarda récord
    float phase_t;           // s en la fase actual
} RhythmState;

void rhythm_init(RhythmState* g);

// Cambia de fase sin tocar el puntaje
void rhythm_set_phase(RhythmState* g, RhythmPhase p);

// Canción nueva desde el principio: puntaje en cero y cuenta regresiva
void rhythm_begin(RhythmState* g, ChartLevel level, bool jump, const char* title, const char* artist);

// Un cuadro. pos_ms: lo que se oye; ready: ya hay audio guardado. Devuelve true cuando
// termina la cuenta y hay que soltar el audio.
bool rhythm_update(RhythmState* g, float dt, uint32_t pos_ms, bool playing, bool ready, u32 kDown, u32 kHeld);

// Terminó la canción: resultado y récord
void rhythm_finish(RhythmState* g);

// Salto: altura del cubo (0..1) ahora mismo
float rhythm_height(const RhythmState* g);

int rhythm_mult(const RhythmState* g);          // x1..x4 según el combo
float rhythm_accuracy(const RhythmState* g);    // 0..1
const char* rhythm_grade(const RhythmState* g); // S, A, B, C o D
int rhythm_record_count(void);                  // canciones con récord

#endif // RHYTHM_H
