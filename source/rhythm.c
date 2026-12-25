#include "rhythm.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SAVE_PATH "sdmc:/3ds/sound3ds/rhythm.txt"
#define SAVE_TMP  "sdmc:/3ds/sound3ds/rhythm.tmp"

#define PERFECT_MS 48.0f
#define GOOD_MS    110.0f
#define EARLY_MS   170.0f    // tocar entre GOOD y esto: demasiado pronto, se pierde la nota
#define CAL_MAX    90.0f

typedef struct { uint64_t song; int level, score; } Record;
static Record* s_rec = NULL;
static int s_rec_n = 0, s_rec_cap = 0;

static const float s_approach[CHART_LEVELS] = { 1700, 1450, 1200 };
static const float s_jump_len[CHART_LEVELS] = { 520, 420, 340 };
#define JUMP_REC 10          // los récords de Salto van aparte, con la dificultad + 10
#define JUMP_OK 0.30f        // cuánto se puede errar el despegue (parte del salto)
#define JUMP_BUFFER 100.0f   // ms antes de caer en que ya se acepta el siguiente

static Record* rec_find(uint64_t song, int level) {
    for (int i = 0; i < s_rec_n; i++) if (s_rec[i].song == song && s_rec[i].level == level) return &s_rec[i];
    return NULL;
}

static void rec_set(uint64_t song, int level, int score) {
    Record* r = rec_find(song, level);
    if (!r) {
        if (s_rec_n == s_rec_cap) {
            int cap = s_rec_cap ? s_rec_cap * 2 : 64;
            Record* p = realloc(s_rec, sizeof(Record) * cap);
            if (!p) return;
            s_rec = p;
            s_rec_cap = cap;
        }
        r = &s_rec[s_rec_n++];
        r->song = song;
        r->level = level;
    }
    r->score = score;
}

static void save(const RhythmState* g) {
    FILE* f = fopen(SAVE_TMP, "w");
    if (!f) return;
    fprintf(f, "cal %d\n", (int)lroundf(g->cal));
    for (int i = 0; i < s_rec_n; i++)
        fprintf(f, "%016llx %d %d\n", (unsigned long long)s_rec[i].song, s_rec[i].level, s_rec[i].score);
    bool ok = !ferror(f);
    if (fclose(f) != 0 || !ok) return;
    remove(SAVE_PATH);
    rename(SAVE_TMP, SAVE_PATH);
}

void rhythm_init(RhythmState* g) {
    memset(g, 0, sizeof(*g));
    FILE* f = fopen(SAVE_PATH, "r");
    if (!f) f = fopen(SAVE_TMP, "r");   // se apagó justo al guardar
    if (!f) return;
    char line[64];
    while (fgets(line, sizeof(line), f)) {
        unsigned long long song;
        int a, b;
        if (sscanf(line, "cal %d", &a) == 1) g->cal = a > CAL_MAX ? CAL_MAX : a < -CAL_MAX ? -CAL_MAX : a;
        else if (sscanf(line, "%llx %d %d", &song, &a, &b) == 3 && a >= 0 && a < JUMP_REC + CHART_LEVELS && b > 0) rec_set(song, a, b);
    }
    fclose(f);
}

void rhythm_set_phase(RhythmState* g, RhythmPhase p) {
    if (g->phase == p) return;
    g->phase = p;
    g->phase_t = 0;
}

static uint64_t song_key(const char* title, const char* artist) {
    uint64_t h = 1469598103934665603ULL;
    for (const char* p = title; *p; p++) h = (h ^ (uint8_t)*p) * 1099511628211ULL;
    h = (h ^ '|') * 1099511628211ULL;
    for (const char* p = artist; *p; p++) h = (h ^ (uint8_t)*p) * 1099511628211ULL;
    return h;
}

void rhythm_begin(RhythmState* g, ChartLevel level, bool jump, const char* title, const char* artist) {
    float cal = g->cal;
    memset(g, 0, sizeof(*g));
    g->cal = cal;
    g->level = level < CHART_LEVELS ? level : CHART_NORMAL;
    g->approach = s_approach[g->level];
    g->jump = jump;
    g->jump_len = s_jump_len[g->level];
    g->land_t = 99;
    g->clock = -RHYTHM_COUNT_MS;
    g->last_t = 99;
    for (int i = 0; i < CHART_LANES; i++) g->hit_t[i] = 99;
    g->song = song_key(title, artist);
    Record* r = rec_find(g->song, g->level + (jump ? JUMP_REC : 0));
    g->record = r ? r->score : 0;
    g->phase = RH_COUNT;
}

int rhythm_mult(const RhythmState* g) {
    int m = 1 + g->combo / 10;
    return m > 4 ? 4 : m;
}

float rhythm_accuracy(const RhythmState* g) {
    int n = g->perfect + g->good + g->miss;
    return n ? (g->perfect + 0.6f * g->good) / n : 0;
}

const char* rhythm_grade(const RhythmState* g) {
    float a = rhythm_accuracy(g);
    return a >= 0.95f ? "S" : a >= 0.87f ? "A" : a >= 0.75f ? "B" : a >= 0.60f ? "C" : "D";
}

int rhythm_record_count(void) {
    return s_rec_n;
}

static void judge(RhythmState* g, RhythmNote* n, RhythmJudge j) {
    n->judge = j;
    g->last = j;
    g->last_t = 0;
    if (j == RH_MISS) {
        g->miss++;
        g->combo = 0;
        return;
    }
    g->combo++;
    if (g->combo > g->best_combo) g->best_combo = g->combo;
    g->score += (j == RH_PERFECT ? 100 : 60) * rhythm_mult(g);
    if (j == RH_PERFECT) g->perfect++;
    else g->good++;
    g->hit_t[n->lane] = 0;
    g->hit_kind[n->lane] = j;
    if (!g->jump) n->used = false;     // desaparece al acertar; las falladas siguen de largo
}

static void press(RhythmState* g, int lane) {
    g->lane_flash[lane] = 0.12f;
    RhythmNote* best = NULL;
    for (int i = 0; i < RHYTHM_MAX_NOTES; i++) {
        RhythmNote* n = &g->notes[i];
        // La más antigua que aún se puede tocar en ese carril
        if (n->used && !n->judge && n->lane == lane && (!best || n->t < best->t)) best = n;
    }
    float d = best ? g->clock - g->cal - best->t : -9999;
    if (d < -EARLY_MS) {
        // Tocar sin nota cerca: en Fácil no importa; en las otras corta el combo
        if (g->level != CHART_EASY) g->combo = 0;
        return;
    }
    if (fabsf(d) > GOOD_MS) { judge(g, best, RH_MISS); return; }
    judge(g, best, fabsf(d) <= PERFECT_MS ? RH_PERFECT : RH_GOOD);
    g->err_sum += d;
    g->err_n++;
}

float rhythm_height(const RhythmState* g) {
    if (!g->air) return 0;
    float u = (g->clock - g->jump_at) / g->jump_len;
    return u <= 0 || u >= 1 ? 0 : 4 * u * (1 - u);
}

static void take_off(RhythmState* g, float at) {
    g->air = true;
    g->queued = false;
    g->jump_at = at;
}

static void update_jump(RhythmState* g, u32 kDown) {
    const u32 keys = KEY_A | KEY_B | KEY_X | KEY_Y | KEY_DUP | KEY_L | KEY_R;
    float end = g->jump_at + g->jump_len;
    if ((kDown & keys) && (!g->air || g->clock >= end - JUMP_BUFFER)) {
        if (g->air) g->queued = true;
        else take_off(g, g->clock);
    }
    // El obstáculo cruza al cubo medio salto después del golpe
    for (int i = 0; i < RHYTHM_MAX_NOTES; i++) {
        RhythmNote* n = &g->notes[i];
        if (!n->used) continue;
        float cross = n->t + g->cal + g->jump_len / 2;
        if (!n->judge && g->clock >= cross) {
            float d = fabsf(g->jump_at - g->cal - n->t);
            bool over = g->air && d <= g->jump_len * JUMP_OK;
            judge(g, n, !over ? RH_MISS : d <= PERFECT_MS + 12 ? RH_PERFECT : RH_GOOD);
        }
        if (g->clock > cross + 700.0f) n->used = false;
    }
    end = g->jump_at + g->jump_len;    // pudo despegar recién, en este mismo cuadro
    if (g->air && g->clock >= end) {
        g->air = false;
        g->land_t = 0;
        if (g->queued) take_off(g, end);
    }
}

static u32 lane_keys(const RhythmState* g, int lane) {
    if (g->level == CHART_EASY)
        return lane == 0 ? KEY_DLEFT | KEY_DUP | KEY_DRIGHT | KEY_DDOWN | KEY_L
             : lane == 3 ? KEY_A | KEY_B | KEY_X | KEY_Y | KEY_R : 0;
    // Los vecinos menos usados cuentan igual: con los dedos rápidos es fácil correrse
    static const u32 k[CHART_LANES] = { KEY_DLEFT | KEY_DDOWN, KEY_DUP | KEY_DRIGHT, KEY_X | KEY_Y, KEY_A | KEY_B };
    return k[lane];
}

bool rhythm_update(RhythmState* g, float dt, uint32_t pos_ms, bool playing, bool ready, u32 kDown, u32 kHeld) {
    if (dt > 0.1f) dt = 0.1f;
    g->phase_t += dt;
    g->last_t += dt;
    g->land_t += dt;
    for (int i = 0; i < CHART_LANES; i++) {
        g->hit_t[i] += dt;
        g->lane_flash[i] = g->lane_flash[i] > dt ? g->lane_flash[i] - dt : 0;
        g->held[i] = (g->phase == RH_PLAY || g->phase == RH_COUNT) && (kHeld & lane_keys(g, i)) != 0;
    }
    if ((g->phase != RH_COUNT && g->phase != RH_PLAY) || !playing) return false;

    bool release = false;
    if (g->phase == RH_COUNT) {
        g->clock += dt * 1000.0f;
        if (!ready && g->clock > -RHYTHM_HOLD_MS) g->clock = -RHYTHM_HOLD_MS;
        if (g->clock >= 0) {
            g->clock = 0;
            rhythm_set_phase(g, RH_PLAY);
            release = true;
        }
    } else if (pos_ms == 0) {
        g->clock = 0;                        // el audio está por salir
    } else {
        // El reloj avanza parejo y se arrima a lo que de verdad suena
        g->clock += dt * 1000.0f;
        float err = (float)pos_ms - g->clock;
        if (fabsf(err) > 120.0f) g->clock = (float)pos_ms;
        else g->clock += err * 0.10f;
    }

    ChartNote c;
    while (chart_take(&c)) {
        for (int i = 0; i < RHYTHM_MAX_NOTES; i++) {
            RhythmNote* n = &g->notes[i];
            if (n->used) continue;
            n->t = (float)c.ms;
            n->lane = c.lane;
            n->judge = RH_NONE;
            n->used = true;
            break;
        }
    }

    if (g->jump) {
        update_jump(g, kDown);
        return release;
    }
    if (g->phase == RH_PLAY)
        for (int i = 0; i < CHART_LANES; i++) if (kDown & lane_keys(g, i)) press(g, i);

    for (int i = 0; i < RHYTHM_MAX_NOTES; i++) {
        RhythmNote* n = &g->notes[i];
        if (!n->used) continue;
        float late = g->clock - g->cal - n->t;
        if (!n->judge && late > GOOD_MS) judge(g, n, RH_MISS);
        if (late > 400.0f) n->used = false;
    }
    return release;
}

void rhythm_finish(RhythmState* g) {
    if (g->phase == RH_RESULT) return;
    rhythm_set_phase(g, RH_RESULT);
    memset(g->notes, 0, sizeof(g->notes));
    // Si los toques caen siempre un poco antes o después, correr el tiempo de a poco
    if (g->err_n >= 30) {
        g->cal += 0.5f * g->err_sum / g->err_n;
        g->cal = g->cal > CAL_MAX ? CAL_MAX : g->cal < -CAL_MAX ? -CAL_MAX : g->cal;
    }
    g->new_record = !g->practice && g->score > g->record;
    if (g->new_record) rec_set(g->song, g->level + (g->jump ? JUMP_REC : 0), g->score);
    if (g->new_record || g->err_n >= 30) save(g);
}
