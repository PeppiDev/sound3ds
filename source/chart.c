#include "chart.h"

#include <math.h>
#include <string.h>

// Se analiza a la mitad de la frecuencia: hasta 11 kHz basta para los platillos
#define WIN 512              // ~23 ms
#define HALF (WIN / 2)
#define HOP 256              // ~11,6 ms por cuadro
#define BANDS 34
#define LOW_HZ 350.0f        // bajo esto cuenta para la mano izquierda

#define HIST 1024            // cuadros guardados (potencia de 2), ~12 s
#define H(i) ((uint32_t)(i) & (HIST - 1))
#define POST 12              // cuadros posteriores para comparar un golpe con su entorno
#define PRE 40
#define PEAK 3               // un golpe es lo más alto a esta distancia

#define BEAT_FRAMES 700      // ~8 s para estimar el pulso
#define BEAT_EVERY 43
#define LAG_MIN 26           // ~200 pulsos por minuto
#define LAG_MAX 70           // ~74

#define PEND 32
#define QUEUE 128

typedef struct {
    float gap_s;             // separación mínima entre notas
    float need;              // qué tan fuerte debe ser un golpe respecto de los habituales
    int run;                 // notas seguidas permitidas en el mismo carril
} LevelCfg;

static const LevelCfg s_cfg[CHART_CONFIGS] = {
    { 0.44f, 0.62f, 4 },
    { 0.24f, 0.42f, 4 },
    { 0.14f, 0.26f, 3 },
    { 0.62f, 0.66f, 4 },   // Salto
    { 0.47f, 0.52f, 4 },
    { 0.37f, 0.40f, 4 },
};

typedef struct {
    uint32_t frame;
    float at;                // cuadro con fracción
    float s;                 // fuerza, ya ponderada por el pulso
    float raw;
    float low;               // 0..1: cuánto del golpe es grave
    float tone;              // altura media del golpe (en bandas)
    bool on_beat;
} Hit;

static float s_win[WIN], s_cos[HALF], s_sin[HALF];
static uint16_t s_rev[HALF];
static bool s_tables = false;

static struct {
    int level;
    int rate;
    int edge[BANDS + 1];
    int low_bands;
    float gap;               // en cuadros

    float buf[WIN];
    size_t fill;
    float half;              // muestra pendiente al reducir a la mitad
    bool has_half;

    uint32_t frame;          // cuadros analizados
    float db[3][BANDS];
    float ref;               // nivel habitual de la canción
    float nov[HIST], low[HIST], tone[HIST];

    float usual;             // fuerza habitual de los golpes
    float period, phase;     // pulso, en cuadros (0 = sin pulso)

    Hit pend[PEND];
    int pend_n;
    float last_at;           // cuadro de la última nota
    float last_double;
    float mid_low;           // reparto: mediana móvil de lo grave de los golpes
    float mid_tone[2];
    int last_lane, run;
} s_ch;

// Cola hacia el hilo principal: uno escribe y otro lee
static ChartNote s_q[QUEUE];
static volatile uint32_t s_q_head = 0, s_q_tail = 0;

static void make_tables(void) {
    const float pi = 3.14159265f;
    for (int i = 0; i < WIN; i++) s_win[i] = 0.5f - 0.5f * cosf(2 * pi * i / WIN);
    for (int i = 0; i < HALF; i++) {
        s_cos[i] = cosf(2 * pi * i / WIN);
        s_sin[i] = -sinf(2 * pi * i / WIN);
        int r = 0;
        for (int b = 1, v = i; b < HALF; b <<= 1, v >>= 1) r = r << 1 | (v & 1);
        s_rev[i] = (uint16_t)r;
    }
    s_tables = true;
}

static void set_rate(int rate) {
    s_ch.rate = rate;
    s_ch.gap = s_cfg[s_ch.level].gap_s * rate / 2 / HOP;
    float bin = (float)rate / 2 / WIN, hz = 40.0f, k = powf(10000.0f / 40.0f, 1.0f / BANDS);
    int prev = 0;
    s_ch.low_bands = 0;
    for (int b = 0; b <= BANDS; b++, hz *= k) {
        int e = (int)(hz / bin + 0.5f);
        if (e <= prev) e = prev + 1;          // en los graves, de a un punto
        if (e > HALF) e = HALF;
        s_ch.edge[b] = prev = e;
        if (b < BANDS && e * bin < LOW_HZ) s_ch.low_bands = b + 1;
    }
}

void chart_reset(int level) {
    if (!s_tables) make_tables();
    memset(&s_ch, 0, sizeof(s_ch));
    s_ch.level = level >= 0 && level < CHART_CONFIGS ? level : CHART_NORMAL;
    s_ch.last_at = -1000;
    s_ch.last_double = -1000;
    s_ch.mid_low = 0.5f;
    s_ch.mid_tone[0] = 4;
    s_ch.mid_tone[1] = 20;
    s_ch.last_lane = -1;
    s_q_tail = s_q_head;
}

bool chart_take(ChartNote* out) {
    if (s_q_tail == s_q_head) return false;
    __sync_synchronize();
    *out = s_q[s_q_tail % QUEUE];
    __sync_synchronize();
    s_q_tail++;
    return true;
}

static void push_note(float at, int lane) {
    if (s_q_head - s_q_tail >= QUEUE) return;
    // Punto de la ventana en que se nota el golpe (medido con golpes sintéticos: ±5 ms)
    float samples = (at * HOP + WIN * 0.30f) * 2;
    ChartNote* n = &s_q[s_q_head % QUEUE];
    n->ms = samples > 0 ? (uint32_t)(samples * 1000.0f / s_ch.rate) : 0;
    n->lane = (uint8_t)lane;
    __sync_synchronize();
    s_q_head++;
}

// Energía en dB de cada banda del cuadro que hay en buf
static void analyze(float* db) {
    static float re[HALF], im[HALF];
    for (int i = 0; i < HALF; i++) {
        int r = s_rev[i];
        re[r] = s_ch.buf[i * 2] * s_win[i * 2];
        im[r] = s_ch.buf[i * 2 + 1] * s_win[i * 2 + 1];
    }
    for (int len = 2; len <= HALF; len <<= 1) {
        int h = len >> 1, step = WIN / len;
        for (int j = 0; j < h; j++) {
            float c = s_cos[j * step], s = s_sin[j * step];
            for (int a = j; a < HALF; a += len) {
                int b = a + h;
                float vr = re[b] * c - im[b] * s, vi = re[b] * s + im[b] * c;
                re[b] = re[a] - vr;
                im[b] = im[a] - vi;
                re[a] += vr;
                im[a] += vi;
            }
        }
    }
    const float k = 1.0f / (WIN / 4.0f);
    float top = 0, e[BANDS];
    for (int b = 0; b < BANDS; b++) {
        float sum = 0;
        for (int i = s_ch.edge[b]; i < s_ch.edge[b + 1]; i++) {
            int n = HALF - i;
            float er = (re[i] + re[n]) * 0.5f, ei = (im[i] - im[n]) * 0.5f;
            float or_ = (im[i] + im[n]) * 0.5f, oi = (re[n] - re[i]) * 0.5f;
            float x = (er + or_ * s_cos[i] - oi * s_sin[i]) * k, y = (ei + or_ * s_sin[i] + oi * s_cos[i]) * k;
            sum += x * x + y * y;
        }
        e[b] = sum;
        if (sum > top) top = sum;
    }
    s_ch.ref += (top - s_ch.ref) * (top > s_ch.ref ? 0.2f : 0.002f);
    float floor_ = 1e-7f + s_ch.ref * 3e-4f;   // lo muy bajo para esta canción no cuenta
    for (int b = 0; b < BANDS; b++) db[b] = 10.0f * log10f(e[b] + floor_);
}

// Pulso: a qué distancia se repiten los golpes de los últimos segundos, y dónde caen
static float corr(uint32_t end, int lag, float mean) {
    float sum = 0;
    int n = BEAT_FRAMES - lag;
    for (int i = 0; i < n; i += 1) sum += (s_ch.nov[H(end - i)] - mean) * (s_ch.nov[H(end - i - lag)] - mean);
    return sum / n;
}

static void find_beat(void) {
    if (s_ch.frame < BEAT_FRAMES + 8) return;
    uint32_t end = s_ch.frame - 1;
    float mean = 0;
    for (int i = 0; i < BEAT_FRAMES; i++) mean += s_ch.nov[H(end - i)];
    mean /= BEAT_FRAMES;
    float zero = corr(end, 0, mean), best = 0;
    static float c[LAG_MAX * 2 + 4];
    for (int l = LAG_MIN; l <= LAG_MAX * 2 + 2; l++) c[l] = corr(end, l, mean);
    int lag = 0;
    for (int l = LAG_MIN; l <= LAG_MAX; l++) {
        float two = c[l * 2 - 1] > c[l * 2] ? c[l * 2 - 1] : c[l * 2];
        if (c[l * 2 + 1] > two) two = c[l * 2 + 1];
        float oct = log2f((float)l / 43.0f);     // a igualdad, cerca de 120 por minuto
        float v = (c[l] + two) * expf(-0.7f * oct * oct);
        if (v > best) { best = v; lag = l; }
    }
    if (!lag || zero <= 0 || best < zero * 0.16f) { s_ch.period = 0; return; }
    // Afinar el período con cuatro pulsos
    float p = lag, top = -1e9f;
    for (int l = lag * 4 - 5; l <= lag * 4 + 5; l++) {
        float v = corr(end, l, mean);
        if (v > top) { top = v; p = l / 4.0f; }
    }
    float phase = 0;
    top = -1e9f;
    for (int o = 0; o < (int)p + 1; o++) {
        float v = 0;
        for (float x = o; x < BEAT_FRAMES - 2; x += p) {
            int i = (int)(x + 0.5f);
            v += s_ch.nov[H(end - i)] + 0.5f * (s_ch.nov[H(end - i - 1)] + s_ch.nov[H(end - i + (i > 0))]);
        }
        if (v > top) { top = v; phase = o; }
    }
    s_ch.period = p;
    s_ch.phase = (float)end - phase;
}

int chart_bpm_x1000(void) {
    float p = s_ch.period;
    return p > 0 && s_ch.rate ? (int)(60000.0f * s_ch.rate / 2 / HOP / p) : 0;
}

static int pick_lane(const Hit* h, float since) {
    // Las dos manos trabajan parecido en cualquier canción: el corte grave/agudo se acomoda
    bool right = h->low < s_ch.mid_low;
    s_ch.mid_low += right ? -0.03f * s_ch.mid_low : 0.03f * (1.0f - s_ch.mid_low);
    bool high = h->tone > s_ch.mid_tone[right];
    s_ch.mid_tone[right] += (h->tone - s_ch.mid_tone[right]) * 0.12f;

    int lane = s_ch.level == CHART_EASY ? (right ? 3 : 0) : right * 2 + high;
    int run = s_cfg[s_ch.level].run;
    if (since * 2 * HOP < 0.19f * s_ch.rate) run = 2;     // seguidas y rápidas en un dedo cansa
    if (lane == s_ch.last_lane && s_ch.run >= run) lane = s_ch.level == CHART_EASY ? 3 - lane : lane ^ 1;
    s_ch.run = lane == s_ch.last_lane ? s_ch.run + 1 : 1;
    s_ch.last_lane = lane;
    return lane;
}

// Elegir entre los golpes pendientes los que ya tienen suficiente futuro a la vista
static void decide(void) {
    while (s_ch.pend_n > 0) {
        Hit h = s_ch.pend[0];
        if ((float)(s_ch.frame - POST - PEAK) < h.at + s_ch.gap) return;
        // Tras un rato sin notas (partes tranquilas) se acepta algo más suave
        float quiet = (h.at - s_ch.last_at) * 2 * HOP / s_ch.rate - 1.5f;
        float need = s_cfg[s_ch.level].need * (quiet > 0 ? fmaxf(0.15f, 1.0f - 0.4f * quiet) : 1.0f);
        bool ok = h.at - s_ch.last_at >= s_ch.gap && h.s >= s_ch.usual * need;
        // Si justo después viene uno más fuerte, la nota es para ese
        for (int i = 1; ok && i < s_ch.pend_n && s_ch.pend[i].at < h.at + s_ch.gap; i++)
            if (s_ch.pend[i].s > h.s * 1.15f) ok = false;
        if (ok) {
            int lane = pick_lane(&h, h.at - s_ch.last_at);
            push_note(h.at, lane);
            float per_s = (float)s_ch.rate / 2 / HOP;
            if (s_ch.level == CHART_HARD && h.on_beat && h.raw > s_ch.usual * 1.35f &&
                h.at - s_ch.last_at > 0.2f * per_s && h.at - s_ch.last_double > 1.4f * per_s) {
                push_note(h.at, 3 - lane);
                s_ch.last_double = h.at;
            }
            s_ch.last_at = h.at;
        }
        s_ch.pend_n--;
        memmove(s_ch.pend, s_ch.pend + 1, sizeof(Hit) * s_ch.pend_n);
    }
}

static void look_for_hit(void) {
    if (s_ch.frame < POST + PEAK + 2) return;
    uint32_t i = s_ch.frame - 1 - POST;
    float v = s_ch.nov[H(i)];
    for (int k = 1; k <= PEAK; k++) {
        if (i >= (uint32_t)k && s_ch.nov[H(i - k)] >= v) return;
        if (s_ch.nov[H(i + k)] > v) return;
    }
    float mean = 0;
    int n = 0;
    for (int k = -PRE; k <= POST; k++) {
        if ((int)i + k < 0) continue;
        mean += s_ch.nov[H(i + k)];
        n++;
    }
    mean /= n;
    float raw = v - mean * 1.3f;
    if (raw < 0.35f) return;                       // en dB medios por banda: menos no se percibe
    Hit h = { .frame = i, .raw = raw, .s = raw, .low = s_ch.low[H(i)], .tone = s_ch.tone[H(i)] };
    // Afinar entre cuadros con sus vecinos
    float a = i ? s_ch.nov[H(i - 1)] : 0, b = s_ch.nov[H(i + 1)], den = a - 2 * v + b;
    h.at = (float)i + (den < -1e-6f ? 0.5f * (a - b) / den : 0);
    if (s_ch.period > 0) {
        float q = (h.at - s_ch.phase) / s_ch.period * 4.0f, r = roundf(q);
        float off = fabsf(q - r) * s_ch.period / 4.0f;
        int m = (((int)r % 4) + 4) % 4;
        h.on_beat = off < 2.0f && m == 0;
        h.s *= off >= 2.0f ? 0.75f : m == 0 ? 1.4f : m == 2 ? 1.2f : 0.95f;
    } else h.on_beat = true;
    s_ch.usual += (raw - s_ch.usual) * (s_ch.usual == 0 ? 1.0f : 0.05f);
    if (s_ch.pend_n < PEND) s_ch.pend[s_ch.pend_n++] = h;
}

static void one_frame(void) {
    uint32_t f = s_ch.frame;
    float* now = s_ch.db[f % 3];
    float* old = s_ch.db[(f + 1) % 3];             // dos cuadros atrás
    analyze(now);
    float lo = 0, hi = 0, w = 0;
    if (f >= 2) {
        for (int b = 0; b < BANDS; b++) {
            // Contra el máximo de las vecinas: un vibrato no es un golpe
            float o = old[b];
            if (b > 0 && old[b - 1] > o) o = old[b - 1];
            if (b < BANDS - 1 && old[b + 1] > o) o = old[b + 1];
            float d = now[b] - o;
            if (d <= 0) continue;
            if (b < s_ch.low_bands) lo += d;
            else hi += d;
            w += d * b;
        }
    }
    float sum = lo + hi;
    s_ch.nov[H(f)] = sum / BANDS;
    float l = lo / (s_ch.low_bands + 1), r = hi / (BANDS - s_ch.low_bands + 1);
    s_ch.low[H(f)] = l + r > 0 ? l / (l + r) : 0.5f;
    s_ch.tone[H(f)] = sum > 0 ? w / sum : 0;
    s_ch.frame++;
    if (s_ch.frame % BEAT_EVERY == 0) find_beat();
    look_for_hit();
    decide();
}

void chart_feed(const int16_t* pcm, size_t n, int rate) {
    if (rate <= 0) return;
    if (rate != s_ch.rate) set_rate(rate);
    const float k = 1.0f / (32768.0f * 4);
    size_t i = 0;
    if (s_ch.has_half && n > 0) goto second;
    while (i < n) {
        s_ch.half = (float)(pcm[i * 2] + pcm[i * 2 + 1]);
        s_ch.has_half = true;
        if (++i >= n) return;
second:
        s_ch.buf[s_ch.fill++] = (s_ch.half + (float)(pcm[i * 2] + pcm[i * 2 + 1])) * k;
        s_ch.has_half = false;
        i++;
        if (s_ch.fill == WIN) {
            one_frame();
            memmove(s_ch.buf, s_ch.buf + HOP, sizeof(float) * (WIN - HOP));
            s_ch.fill = WIN - HOP;
        }
    }
}
