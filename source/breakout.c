#include "breakout.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define BEST_PATH "sdmc:/3ds/sound3ds/breakout_best.txt"
#define AUTO_LAUNCH 6.0f
#define OVER_SECS 6.0f
#define PADDLE_SPEED 340.0f
#define WIDTH_NORMAL 62.0f
#define WIDTH_WIDE 98.0f

static u32 s_rng = 0x1B873593;

static float frand(void) {
    s_rng ^= s_rng << 13;
    s_rng ^= s_rng >> 17;
    s_rng ^= s_rng << 5;
    return (float)(s_rng & 0xFFFFFF) / (float)0x1000000;
}

static float ball_speed(const BreakoutState* g) {
    float v = 195.0f + 12.0f * (g->stage - 1);
    return v > 290.0f ? 290.0f : v;
}

static void hold_ball(BreakoutState* g) {
    memset(g->balls, 0, sizeof(g->balls));
    g->balls[0] = (BreakoutBall){ .x = g->px, .y = BK_PADDLE_Y - BK_BALL_R - 1, .alive = true };
    g->idle_t = 0;
}

static void to_ready(BreakoutState* g) {
    g->phase = BK_READY;
    g->phase_t = 0;
    g->chain = 0;
    g->wide_t = g->fire_t = 0;
    memset(g->drops, 0, sizeof(g->drops));
    hold_ball(g);
}

static void new_stage(BreakoutState* g) {
    int s = g->stage - 1;
    for (int r = 0; r < BK_ROWS; r++)
        for (int c = 0; c < BK_COLS; c++) {
            int d = c < BK_COLS / 2 ? BK_COLS / 2 - c : c - BK_COLS / 2;   // distancia al centro
            bool on;
            switch (s % 5) {
                case 0: on = r < 5; break;                        // muro
                case 1: on = (r + c) % 2 == 0 || r == 0; break;   // tablero
                case 2: on = d <= r + 1; break;                   // pirámide
                case 3: on = c % 3 != 2; break;                   // columnas
                default: on = d + (r < 3 ? 2 - r : r - 3) <= 5 && !(d < 2 && (r == 2 || r == 3)); break;   // disco
            }
            int hp = on ? 1 : 0;
            if (on && (r == 0 || (s >= 5 && r % 2 == 0))) hp = 2;
            g->hp[r][c] = (uint8_t)hp;
            g->hit_t[r][c] = 0;
        }
    to_ready(g);
}

static void new_game(BreakoutState* g) {
    int best = g->best;
    memset(g, 0, sizeof(*g));
    g->best = best;
    g->px = 200;
    g->width = WIDTH_NORMAL;
    g->lives = 3;
    g->stage = 1;
    new_stage(g);
}

void breakout_init(BreakoutState* g) {
    s_rng ^= (u32)osGetTime();
    if (!s_rng) s_rng = 1;
    memset(g, 0, sizeof(*g));
    FILE* f = fopen(BEST_PATH, "r");
    if (f) {
        if (fscanf(f, "%d", &g->best) != 1 || g->best < 0) g->best = 0;
        fclose(f);
    }
    new_game(g);
}

void breakout_resume(BreakoutState* g) {
    g->phase_t = 0;
    if (g->phase != BK_PLAYING) return;
    // Solo cambia el disco que está en juego: las mejoras y los bloques siguen igual
    hold_ball(g);
    g->phase = BK_READY;
}

static void burst(BreakoutState* g, float x, float y, int row, int n) {
    for (int i = 0; i < BK_PARTS && n > 0; i++) {
        BreakoutPart* p = &g->parts[i];
        if (p->life > 0) continue;
        p->x = x + (frand() - 0.5f) * BK_W * 0.7f;
        p->y = y;
        p->vx = (frand() - 0.5f) * 130;
        p->vy = -20 - frand() * 70;
        p->life = 0.35f + frand() * 0.35f;
        p->row = row;
        n--;
    }
}

static void game_over(BreakoutState* g) {
    g->phase = BK_OVER;
    g->phase_t = 0;
    g->new_best = g->score > g->best;
    if (!g->new_best) return;
    g->best = g->score;
    FILE* f = fopen(BEST_PATH, "w");
    if (!f) return;
    fprintf(f, "%d\n", g->best);
    fclose(f);
}

static void hit_brick(BreakoutState* g, int r, int c) {
    g->idle_t = 0;
    float x = BK_X(c) + BK_W / 2, y = BK_Y(r) + BK_H / 2;
    if (g->hp[r][c] > 1 && g->fire_t <= 0) {
        g->hp[r][c]--;
        g->hit_t[r][c] = 0.18f;
        return;
    }
    g->hp[r][c] = 0;
    g->chain++;
    int pts = 10 * (BK_ROWS - r) + (g->chain > 1 ? 5 * (g->chain > 10 ? 10 : g->chain) : 0);
    if (g->beat_t > 0) {
        pts *= 2;
        g->bonus_t = 0.6f;
        g->bonus_x = x;
        g->bonus_y = y;
    }
    g->score += pts;
    burst(g, x, y, r, 5);
    if (frand() > 0.13f) return;
    for (int i = 0; i < BK_DROPS; i++) {
        BreakoutDrop* d = &g->drops[i];
        if (d->alive) continue;
        float k = frand();
        d->kind = k < 0.38f ? BK_WIDE : k < 0.72f ? BK_MULTI : k < 0.94f ? BK_FIRE : BK_LIFE;
        d->x = x;
        d->y = y;
        d->alive = true;
        break;
    }
}

// Bloque que toca un disco en (x, y), si hay alguno
static bool touching(const BreakoutState* g, float x, float y, int* row, int* col) {
    for (int r = 0; r < BK_ROWS; r++) {
        float by = BK_Y(r);
        if (y + BK_BALL_R < by || y - BK_BALL_R > by + BK_H) continue;
        for (int c = 0; c < BK_COLS; c++) {
            float bx = BK_X(c);
            if (!g->hp[r][c] || x + BK_BALL_R < bx || x - BK_BALL_R > bx + BK_W) continue;
            *row = r;
            *col = c;
            return true;
        }
    }
    return false;
}

static void set_direction(const BreakoutState* g, BreakoutBall* b, float vx, float vy) {
    // Nunca casi horizontal: rebotaría para siempre entre las paredes
    float len = sqrtf(vx * vx + vy * vy), v = ball_speed(g);
    if (len < 1e-3f) { vx = 0; vy = -1; len = 1; }
    vx /= len;
    vy /= len;
    if (fabsf(vy) < 0.28f) {
        vy = vy < 0 ? -0.28f : 0.28f;
        vx = vx < 0 ? -0.96f : 0.96f;
    }
    b->vx = vx * v;
    b->vy = vy * v;
}

static void move_ball(BreakoutState* g, BreakoutBall* b, float dt) {
    int steps = (int)(ball_speed(g) * dt / 3.0f) + 1, r, c;
    float h = dt / steps;
    for (int i = 0; i < steps && b->alive; i++) {
        b->x += b->vx * h;
        if (b->x < BK_BALL_R) { b->x = BK_BALL_R; b->vx = fabsf(b->vx); }
        if (b->x > 400 - BK_BALL_R) { b->x = 400 - BK_BALL_R; b->vx = -fabsf(b->vx); }
        if (touching(g, b->x, b->y, &r, &c)) {
            hit_brick(g, r, c);
            if (g->fire_t <= 0) { b->vx = -b->vx; b->x += b->vx * h; }
        }
        b->y += b->vy * h;
        if (b->y < BK_TOP + BK_BALL_R) { b->y = BK_TOP + BK_BALL_R; b->vy = fabsf(b->vy); }
        if (touching(g, b->x, b->y, &r, &c)) {
            hit_brick(g, r, c);
            if (g->fire_t <= 0) { b->vy = -b->vy; b->y += b->vy * h; }
        }
        float half = g->width / 2 + BK_BALL_R;
        if (b->vy > 0 && b->y + BK_BALL_R >= BK_PADDLE_Y && b->y < BK_PADDLE_Y + 6 && fabsf(b->x - g->px) <= half) {
            // Dónde pega en la barra decide hacia dónde sale
            float a = (b->x - g->px) / half * 1.05f;
            b->y = BK_PADDLE_Y - BK_BALL_R;
            set_direction(g, b, sinf(a), -cosf(a));
            g->chain = 0;
        }
        if (b->y > 240 + BK_BALL_R) b->alive = false;
    }
}

static void take_drop(BreakoutState* g, int kind) {
    if (kind == BK_WIDE) g->wide_t = 14;
    else if (kind == BK_FIRE) g->fire_t = 6;
    else if (kind == BK_LIFE) { if (g->lives < 5) g->lives++; }
    else {
        const BreakoutBall* src = NULL;
        for (int i = 0; i < BK_BALLS; i++) if (g->balls[i].alive) src = &g->balls[i];
        if (!src) return;
        BreakoutBall from = *src;
        int made = 0;
        for (int i = 0; i < BK_BALLS && made < 2; i++) {
            if (g->balls[i].alive) continue;
            g->balls[i] = from;
            set_direction(g, &g->balls[i], from.vx + (made ? 90.0f : -90.0f), from.vy);
            made++;
        }
    }
    g->score += 25;
}

void breakout_update(BreakoutState* g, float dt, float stick_x, u32 kDown, float bass) {
    if (dt > 0.05f) dt = 0.05f;
    if (dt <= 0) return;
    g->phase_t += dt;
    if (g->bonus_t > 0) g->bonus_t -= dt;
    for (int i = 0; i < BK_PARTS; i++) {
        BreakoutPart* p = &g->parts[i];
        if (p->life <= 0) continue;
        p->life -= dt;
        p->x += p->vx * dt;
        p->y += p->vy * dt;
        p->vy += 260 * dt;
    }
    for (int r = 0; r < BK_ROWS; r++)
        for (int c = 0; c < BK_COLS; c++) if (g->hit_t[r][c] > 0) g->hit_t[r][c] -= dt;

    // Golpe de la música: un salto de los graves
    if (g->beat_t > 0) g->beat_t -= dt;
    if (bass > 0.12f && bass > g->last_bass * 1.25f && g->beat_t <= 0) g->beat_t = 0.16f;
    g->last_bass += (bass - g->last_bass) * (dt * 4 > 1 ? 1 : dt * 4);

    if (g->phase == BK_OVER) {
        if (g->phase_t > OVER_SECS || (g->phase_t > 0.8f && (kDown & KEY_X))) new_game(g);
        return;
    }

    if (g->wide_t > 0) g->wide_t -= dt;
    if (g->fire_t > 0) g->fire_t -= dt;
    float want = g->wide_t > 0 ? WIDTH_WIDE : WIDTH_NORMAL, k = dt * 12;
    g->width += (want - g->width) * (k > 1 ? 1 : k);
    if (fabsf(stick_x) < 0.12f) stick_x = 0;
    if (stick_x > 1) stick_x = 1;
    if (stick_x < -1) stick_x = -1;
    g->px += stick_x * PADDLE_SPEED * dt;
    float half = g->width / 2;
    if (g->px < half) g->px = half;
    if (g->px > 400 - half) g->px = 400 - half;

    if (g->phase == BK_READY) {
        BreakoutBall* b = &g->balls[0];
        b->x = g->px;
        b->y = BK_PADDLE_Y - BK_BALL_R - 1;
        if ((kDown & KEY_X) || g->phase_t > AUTO_LAUNCH) {
            set_direction(g, b, (frand() - 0.5f) * 0.9f, -1);
            g->phase = BK_PLAYING;
            g->phase_t = 0;
        }
        return;
    }

    // Mucho rato sin tocar bloques: un empujón, por si quedó en un vaivén que se repite
    g->idle_t += dt;
    if (g->idle_t > 9) {
        g->idle_t = 6;
        for (int i = 0; i < BK_BALLS; i++) {
            BreakoutBall* b = &g->balls[i];
            if (b->alive) set_direction(g, b, b->vx + (frand() - 0.5f) * 160, b->vy);
        }
    }

    int alive = 0, left = 0;
    for (int i = 0; i < BK_BALLS; i++) {
        if (!g->balls[i].alive) continue;
        move_ball(g, &g->balls[i], dt);
        if (g->balls[i].alive) alive++;
    }
    for (int i = 0; i < BK_DROPS; i++) {
        BreakoutDrop* d = &g->drops[i];
        if (!d->alive) continue;
        d->y += 72 * dt;
        if (d->y > 250) d->alive = false;
        else if (d->y > BK_PADDLE_Y - 7 && d->y < BK_PADDLE_Y + 10 && fabsf(d->x - g->px) < half + 9) {
            d->alive = false;
            take_drop(g, d->kind);
        }
    }
    for (int r = 0; r < BK_ROWS; r++) for (int c = 0; c < BK_COLS; c++) left += g->hp[r][c] != 0;
    if (left == 0) {
        g->score += 200 * g->stage;
        g->stage++;
        new_stage(g);
    } else if (alive == 0) {
        g->lives--;
        if (g->lives <= 0) game_over(g);
        else to_ready(g);
    }
}
