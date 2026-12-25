#ifndef BREAKOUT_H
#define BREAKOUT_H

// Minijuego "Rompediscos" para la pantalla superior: un rompebloques. La barra se mueve con
// el analógico, (X) lanza el disco. Romper un bloque justo en un golpe de la música vale
// doble. Solo avanza cuando se llama a breakout_update.

#include <3ds.h>
#include <stdbool.h>

#define BK_COLS 11
#define BK_ROWS 6
#define BK_W 33.0f
#define BK_H 12.0f
#define BK_X(c) (9.0f + (c) * 35.0f)
#define BK_Y(r) (54.0f + (r) * 15.0f)
#define BK_TOP 24.0f
#define BK_PADDLE_Y 226.0f
#define BK_BALL_R 4.5f
#define BK_BALLS 4
#define BK_DROPS 5
#define BK_PARTS 40

typedef enum { BK_READY = 0, BK_PLAYING, BK_OVER } BreakoutPhase;
typedef enum { BK_WIDE = 0, BK_MULTI, BK_FIRE, BK_LIFE, BK_DROP_KINDS } BreakoutDropKind;

typedef struct { float x, y, vx, vy; bool alive; } BreakoutBall;
typedef struct { float x, y; int kind; bool alive; } BreakoutDrop;
typedef struct { float x, y, vx, vy, life; int row; } BreakoutPart;

typedef struct {
    BreakoutPhase phase;
    float phase_t;
    uint8_t hp[BK_ROWS][BK_COLS];    // 0 = roto
    float hit_t[BK_ROWS][BK_COLS];   // brillo tras un golpe que no lo rompió
    BreakoutBall balls[BK_BALLS];
    BreakoutDrop drops[BK_DROPS];
    BreakoutPart parts[BK_PARTS];
    float px, width;                 // centro y ancho de la barra
    float wide_t, fire_t;            // s que quedan de cada mejora
    int lives, stage, score, best;
    bool new_best;
    int chain;                       // bloques sin volver a la barra
    float idle_t;                    // s sin tocar ningún bloque
    float beat_t;                    // > 0 justo después de un golpe de la música
    float last_bass;
    float bonus_t;                   // cartel "¡Al ritmo!"
    float bonus_x, bonus_y;
} BreakoutState;

void breakout_init(BreakoutState* g);
void breakout_resume(BreakoutState* g);   // al volver a mostrarlo: el disco espera en la barra
void breakout_update(BreakoutState* g, float dt, float stick_x, u32 kDown, float bass);

#endif // BREAKOUT_H
