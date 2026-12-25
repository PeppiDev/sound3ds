#include "fft.h"
#include <math.h>
#include <string.h>

#define HALF (FFT_POINTS / 2)    // las muestras reales se empaquetan en una FFT compleja de la mitad
#define LOW_HZ 60.0f
#define HIGH_HZ 14000.0f
#define RANGE_DB 36.0f           // lo que hay entre una barra vacía y una llena
#define TILT_DB_OCT 3.5f         // la música tiene menos energía en los agudos: compensarlo
#define QUIET_DB (-46.0f)        // bajo esto no se agranda más (el silencio no debe bailar)

static float s_win[FFT_POINTS];
static float s_cos[HALF], s_sin[HALF];
static uint16_t s_rev[HALF];
static float s_re[HALF], s_im[HALF], s_pow[HALF + 1];
static bool s_ready = false;

static Spectrum s_sp;
static float s_target[FFT_LEVELS], s_fall[FFT_LEVELS], s_hold[FFT_LEVELS], s_peak_fall[FFT_LEVELS];
static float s_ref_db = -20.0f;  // lo más fuerte de los últimos segundos: llena la barra
static int s_rate = 0;
static float s_edge[FFT_LEVELS + 1], s_tilt[FFT_LEVELS];

void fft_init(void) {
    if (s_ready) return;
    const float pi = 3.14159265f;
    for (int i = 0; i < FFT_POINTS; i++) s_win[i] = (0.5f - 0.5f * cosf(2 * pi * i / FFT_POINTS)) / 32768.0f;
    for (int i = 0; i < HALF; i++) {
        s_cos[i] = cosf(2 * pi * i / FFT_POINTS);
        s_sin[i] = -sinf(2 * pi * i / FFT_POINTS);
        int r = 0;
        for (int b = 1, v = i; b < HALF; b <<= 1, v >>= 1) r = r << 1 | (v & 1);
        s_rev[i] = (uint16_t)r;
    }
    s_ready = true;
}

static void set_rate(int rate) {
    s_rate = rate;
    float k = powf(HIGH_HZ / LOW_HZ, 1.0f / FFT_LEVELS), hz = LOW_HZ;
    for (int i = 0; i <= FFT_LEVELS; i++, hz *= k) {
        s_edge[i] = hz * FFT_POINTS / rate;
        if (s_edge[i] > HALF - 1) s_edge[i] = HALF - 1;
        if (i < FFT_LEVELS) s_tilt[i] = TILT_DB_OCT * log2f(hz / 1000.0f);
    }
}

static void transform(const int16_t* pcm) {
    for (int i = 0; i < HALF; i++) {
        const int16_t* p = pcm + i * 4;
        int r = s_rev[i];
        s_re[r] = (float)(p[0] + p[1]) * 0.5f * s_win[i * 2];
        s_im[r] = (float)(p[2] + p[3]) * 0.5f * s_win[i * 2 + 1];
    }
    for (int len = 2; len <= HALF; len <<= 1) {
        int h = len >> 1, step = FFT_POINTS / len;
        for (int j = 0; j < h; j++) {
            float c = s_cos[j * step], s = s_sin[j * step];
            for (int a = j; a < HALF; a += len) {
                int b = a + h;
                float vr = s_re[b] * c - s_im[b] * s, vi = s_re[b] * s + s_im[b] * c;
                s_re[b] = s_re[a] - vr;
                s_im[b] = s_im[a] - vi;
                s_re[a] += vr;
                s_im[a] += vi;
            }
        }
    }
    // Separar las dos mitades empaquetadas. Un tono a todo volumen da potencia 1
    const float k = 1.0f / (FFT_POINTS / 4.0f);
    for (int i = 1; i < HALF; i++) {
        int n = HALF - i;
        float er = (s_re[i] + s_re[n]) * 0.5f, ei = (s_im[i] - s_im[n]) * 0.5f;
        float or_ = (s_im[i] + s_im[n]) * 0.5f, oi = (s_re[n] - s_re[i]) * 0.5f;
        float re = (er + or_ * s_cos[i] - oi * s_sin[i]) * k, im = (ei + or_ * s_sin[i] + oi * s_cos[i]) * k;
        s_pow[i] = re * re + im * im;
    }
    s_pow[0] = s_pow[1];
    s_pow[HALF] = 0;
}

static float power_at(float bin) {
    int i = (int)bin;
    float t = bin - (float)i;
    return s_pow[i] + (s_pow[i + 1] - s_pow[i]) * t;
}

static void measure(void) {
    float db[FFT_LEVELS], top = -120.0f;
    for (int b = 0; b < FFT_LEVELS; b++) {
        // Lo más fuerte dentro de la banda (en los graves es más angosta que un punto: se interpola)
        float a = s_edge[b], z = s_edge[b + 1], p = power_at((a + z) * 0.5f);
        for (int i = (int)a + 1; (float)i < z; i++) if (s_pow[i] > p) p = s_pow[i];
        db[b] = 10.0f * log10f(p + 1e-12f) + s_tilt[b];
        if (db[b] > top) top = db[b];
    }
    s_ref_db = top > s_ref_db ? s_ref_db + (top - s_ref_db) * 0.5f : s_ref_db;
    float ref = s_ref_db > QUIET_DB ? s_ref_db : QUIET_DB;
    for (int b = 0; b < FFT_LEVELS; b++) {
        float v = 1.0f + (db[b] - ref) / RANGE_DB;
        v = v < 0 ? 0 : v > 1 ? 1 : v;
        s_target[b] = v * (0.25f + 0.75f * v);   // separa más los golpes del fondo
    }
}

static void animate(float dt) {
    float up = 1.0f - expf(-dt / 0.022f), lag = 1.0f - expf(-dt / 0.20f);
    for (int b = 0; b < FFT_LEVELS; b++) {
        float* v = &s_sp.level[b];
        if (s_target[b] >= *v) {
            *v += (s_target[b] - *v) * up;
            s_fall[b] = 0.25f;
        } else {
            s_fall[b] += 5.5f * dt;
            *v -= s_fall[b] * dt;
            if (*v < s_target[b]) *v = s_target[b];
        }
        s_sp.slow[b] += (*v - s_sp.slow[b]) * lag;

        float* p = &s_sp.peak[b];
        if (*v >= *p) {
            *p = *v;
            s_hold[b] = 0.35f;
            s_peak_fall[b] = 0;
        } else if (s_hold[b] > 0) {
            s_hold[b] -= dt;
        } else {
            s_peak_fall[b] += 1.8f * dt;
            *p -= s_peak_fall[b] * dt;
            if (*p < *v) *p = *v;
        }
    }
    float bass = 0;
    for (int b = 0; b < 7; b++) bass += s_sp.level[b];
    s_sp.bass = bass / 7.0f;
}

void fft_process(const int16_t* pcm, int rate, float dt) {
    static bool skip = false;
    if (!s_ready) fft_init();
    if (dt > 0.1f) dt = 0.1f;
    if (dt <= 0) return;
    if (!pcm) {
        memset(s_target, 0, sizeof(s_target));
    } else {
        if (rate > 0 && rate != s_rate) set_rate(rate);
        // A 60 cuadros por segundo basta con analizar uno de cada dos; el movimiento se suaviza en todos
        skip = !skip && dt < 0.022f;
        if (!skip && s_rate > 0) {
            transform(pcm);
            measure();
        }
        s_ref_db -= 2.5f * dt;
        if (s_ref_db < -60.0f) s_ref_db = -60.0f;
    }
    animate(dt);
}

void fft_demo(float t, float dt) {
    float beat = expf(-4.0f * fmodf(t * 2.0f, 1.0f));
    for (int b = 0; b < FFT_LEVELS; b++) {
        float v = 0.42f + 0.22f * sinf(t * 2.3f + b * 0.45f) + 0.16f * sinf(t * 5.1f - b * 0.9f);
        if (b < 8) v = v * 0.6f + 0.55f * beat;
        s_target[b] = v < 0 ? 0 : v > 1 ? 1 : v;
    }
    animate(dt > 0.1f ? 0.1f : dt);
}

const Spectrum* fft_spectrum(void) {
    return &s_sp;
}

static void pack(const float* v, uint8_t* out) {
    for (int i = 0; i < FFT_NUM_BANDS; i++) {
        float m = v[i * 2] > v[i * 2 + 1] ? v[i * 2] : v[i * 2 + 1];
        out[i] = (uint8_t)(m <= 0 ? 0 : m >= 1 ? 255 : m * 255.0f);
    }
}

void fft_get_bands(uint8_t out_bands[FFT_NUM_BANDS]) {
    pack(s_sp.level, out_bands);
}

void fft_get_peaks(uint8_t out_peaks[FFT_NUM_BANDS]) {
    pack(s_sp.peak, out_peaks);
}
