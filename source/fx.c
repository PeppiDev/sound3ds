#include "fx.h"

#include <math.h>
#include <string.h>

#define PI_F 3.14159265f
#define MAX_BANDS 5
#define CHUNK 512                // muestras estéreo por vuelta
#define FADE 1024                // muestras del fundido al cambiar de preajuste

// ---------------------------------------------------------------------------
// Filtros
// ---------------------------------------------------------------------------

typedef struct { float b0, b1, b2, a1, a2; } Coef;
typedef struct { Coef c; float s[4]; } Biquad;   // s: dos memorias por canal

typedef enum { BAND_LOW = 0, BAND_PEAK, BAND_HIGH, BAND_HIPASS } BandType;
typedef struct { BandType type; float hz, db, q; } Band;
typedef struct { int n; float makeup_db; Band band[MAX_BANDS]; } Preset;

static const Preset s_presets[FX_EQ_COUNT] = {
    [FX_EQ_OFF]     = { 0, 0, { { 0 } } },
    [FX_EQ_BASS]    = { 2, 0, { { BAND_LOW, 110, 6.0f, 0.7f }, { BAND_PEAK, 250, 1.5f, 0.9f } } },
    [FX_EQ_TREBLE]  = { 2, 0, { { BAND_PEAK, 3500, 2.0f, 0.8f }, { BAND_HIGH, 8000, 5.0f, 0.7f } } },
    [FX_EQ_VOICE]   = { 3, 0, { { BAND_LOW, 150, -5.0f, 0.7f }, { BAND_PEAK, 1200, 2.0f, 0.8f }, { BAND_PEAK, 3000, 3.5f, 0.9f } } },
    [FX_EQ_ROCK]    = { 4, 0, { { BAND_LOW, 100, 4.0f, 0.7f }, { BAND_PEAK, 700, -2.0f, 0.8f }, { BAND_PEAK, 3200, 2.5f, 0.9f },
                                { BAND_HIGH, 9000, 3.0f, 0.7f } } },
    // Parlantes de la consola: no pueden con lo muy grave; quitarlo deja lugar para subir el resto
    [FX_EQ_SPEAKER] = { 3, 4.0f, { { BAND_HIPASS, 170, 0, 0.7f }, { BAND_PEAK, 420, 3.0f, 0.8f }, { BAND_PEAK, 2600, 1.5f, 0.8f } } },
};

static void band_coef(const Band* b, int rate, Coef* c) {
    // Fórmulas de R. Bristow-Johnson
    float hz = b->hz < rate * 0.45f ? b->hz : rate * 0.45f;
    float w = 2.0f * PI_F * hz / (float)rate, cs = cosf(w), al = sinf(w) / (2.0f * b->q);
    float A = powf(10.0f, b->db / 40.0f), a0 = 1;
    if (b->type == BAND_PEAK) {
        a0 = 1 + al / A;
        *c = (Coef){ 1 + al * A, -2 * cs, 1 - al * A, -2 * cs, 1 - al / A };
    } else if (b->type == BAND_HIPASS) {
        a0 = 1 + al;
        *c = (Coef){ (1 + cs) / 2, -(1 + cs), (1 + cs) / 2, -2 * cs, 1 - al };
    } else {
        float k = 2.0f * sqrtf(A) * al, s = b->type == BAND_LOW ? 1.0f : -1.0f;
        a0 = (A + 1) + s * (A - 1) * cs + k;
        c->b0 = A * ((A + 1) - s * (A - 1) * cs + k);
        c->b1 = s * 2 * A * ((A - 1) - s * (A + 1) * cs);
        c->b2 = A * ((A + 1) - s * (A - 1) * cs - k);
        c->a1 = -s * 2 * ((A - 1) + s * (A + 1) * cs);
        c->a2 = (A + 1) + s * (A - 1) * cs - k;
    }
    float k = 1.0f / a0;
    c->b0 *= k; c->b1 *= k; c->b2 *= k; c->a1 *= k; c->a2 *= k;
}

// Los dos canales en la misma vuelta: así la unidad de coma flotante no espera cada resultado
static void biquad_run(Biquad* f, const float* in, float* out, size_t n) {
    const float b0 = f->c.b0, b1 = f->c.b1, b2 = f->c.b2, a1 = f->c.a1, a2 = f->c.a2;
    float l1 = f->s[0], l2 = f->s[1], r1 = f->s[2], r2 = f->s[3];
    for (size_t i = 0; i < n; i++) {
        float xl = in[i * 2], xr = in[i * 2 + 1];
        float yl = b0 * xl + l1, yr = b0 * xr + r1;
        l1 = b1 * xl - a1 * yl + l2;
        r1 = b1 * xr - a1 * yr + r2;
        l2 = b2 * xl - a2 * yl;
        r2 = b2 * xr - a2 * yr;
        out[i * 2] = yl;
        out[i * 2 + 1] = yr;
    }
    f->s[0] = l1; f->s[1] = l2; f->s[2] = r1; f->s[3] = r2;
    // En silencio la memoria tiende a números diminutos, que la consola calcula muy lento
    for (int k = 0; k < 4; k++) if (fabsf(f->s[k]) < 1e-12f) f->s[k] = 0;
}

typedef struct { int n; float gain; Biquad b[MAX_BANDS]; } Eq;

static void eq_build(Eq* e, int preset, int rate) {
    const Preset* p = &s_presets[preset];
    memset(e, 0, sizeof(*e));
    float top = 0;
    e->n = p->n;
    for (int i = 0; i < p->n; i++) {
        band_coef(&p->band[i], rate, &e->b[i].c);
        if (p->band[i].db > top) top = p->band[i].db;
    }
    // Lo que se realza se compensa a medias bajando todo; del resto se ocupa el limitador
    e->gain = powf(10.0f, (p->makeup_db - top * 0.5f) / 20.0f);
}

static void eq_run(Eq* e, const float* in, float* out, size_t n) {
    const float g = e->gain;
    for (size_t i = 0; i < n * 2; i++) out[i] = in[i] * g;
    for (int k = 0; k < e->n; k++) biquad_run(&e->b[k], out, out, n);
}

// ---------------------------------------------------------------------------
// Estado
// ---------------------------------------------------------------------------

#define HIST_MIN (-70.0f)
#define HIST_STEP 0.5f
#define HIST_N 160               // hasta +10 LUFS
#define MEASURE_ENOUGH 150.0f    // ya se escuchó casi entera otra vez: no hace falta seguir midiendo
#define GUESS_LUFS (-10.0f)      // sin datos: lo típico de la música actual...
#define GUESS_SECS 6.0f          // ...hasta tener unos segundos medidos
#define GAIN_MIN (-12.0f)
#define GAIN_MAX 8.0f
#define LIM_BLOCK 32             // el limitador mira dos bloques por delante (1,5 ms)
#define LIM_CEIL 0.97f

static volatile int s_eq_want = FX_EQ_OFF;
static volatile bool s_norm_want = false;

static struct {
    int rate;
    int eq_now;
    Eq eq, old;
    size_t fade;                 // muestras que quedan del fundido desde `old`

    // Medición
    FxLoud track;
    Biquad kw[2];                // ponderación K
    double energy;
    size_t energy_n, block_n;
    uint32_t hist[HIST_N];
    float measured;              // segundos medidos ahora
    FxLoud done;
    bool has_done;

    float norm_db, norm_target;  // ajuste actual y al que va
    bool snap;                   // aplicar el ajuste de golpe (recién empieza)
    float slew;                  // dB por segundo

    // Limitador: dos bloques de espera
    float lim[2][LIM_BLOCK * 2];
    float lim_target[2];
    float lim_peak, lim_g, lim_step;
    int lim_i;
    bool active;
} s_fx = { .snap = true, .slew = 0.75f, .lim_target = { 1, 1 }, .lim_g = 1 };

void fx_set_eq(int preset) {
    s_eq_want = preset >= 0 && preset < FX_EQ_COUNT ? preset : FX_EQ_OFF;
}

void fx_set_norm(bool on) {
    s_norm_want = on;
}

float fx_norm_db(void) {
    return s_norm_want ? s_fx.norm_db : 0.0f;
}

static void kw_build(int rate) {
    // Los dos filtros de BS.1770 para cualquier frecuencia (como en libebur128)
    double k = tan(M_PI * 1681.974450955533 / rate), q = 0.7071752369554196;
    double vh = pow(10.0, 3.999843853973347 / 20.0), vb = pow(vh, 0.4996667741545416);
    double a0 = 1 + k / q + k * k;
    s_fx.kw[0].c = (Coef){ (float)((vh + vb * k / q + k * k) / a0), (float)(2 * (k * k - vh) / a0),
                           (float)((vh - vb * k / q + k * k) / a0), (float)(2 * (k * k - 1) / a0), (float)((1 - k / q + k * k) / a0) };
    k = tan(M_PI * 38.13547087602444 / rate);
    q = 0.5003270373238773;
    a0 = 1 + k / q + k * k;
    s_fx.kw[1].c = (Coef){ 1, -2, 1, (float)(2 * (k * k - 1) / a0), (float)((1 - k / q + k * k) / a0) };
}

// Sonoridad de lo medido, con las dos compuertas de BS.1770. false si no hubo sonido.
static bool integrated(float* out) {
    static float power[HIST_N];
    if (power[HIST_N - 1] == 0)
        for (int i = 0; i < HIST_N; i++) power[i] = powf(10.0f, (HIST_MIN + (i + 0.5f) * HIST_STEP) / 10.0f);
    float from = HIST_MIN;
    for (int pass = 0; pass < 2; pass++) {
        double sum = 0;
        uint32_t n = 0;
        int i = (int)((from - HIST_MIN) / HIST_STEP);
        for (i = i < 0 ? 0 : i; i < HIST_N; i++) {
            sum += (double)power[i] * s_fx.hist[i];
            n += s_fx.hist[i];
        }
        if (n == 0) return false;
        *out = 10.0f * log10f((float)(sum / n));
        from = *out - 10.0f;
    }
    return true;
}

// Junta lo que ya se sabía de la canción con lo medido ahora
static float estimate(void) {
    const FxLoud* t = &s_fx.track;
    if (t->fixed) return t->lufs;
    float prior = t->secs > 0 ? t->lufs : GUESS_LUFS, w = t->secs > 0 ? t->secs : GUESS_SECS, now;
    if (s_fx.measured <= 0 || !integrated(&now)) return prior;
    return (prior * w + now * s_fx.measured) / (w + s_fx.measured);
}

static void update_target(void) {
    float db = FX_TARGET_LUFS - estimate();
    s_fx.norm_target = db < GAIN_MIN ? GAIN_MIN : db > GAIN_MAX ? GAIN_MAX : db;
}

void fx_finish(void) {
    float now;
    FxLoud* t = &s_fx.track;
    if (t->key && !t->fixed && s_fx.measured >= 20.0f && integrated(&now)) {
        s_fx.done = *t;
        s_fx.done.lufs = (t->lufs * t->secs + now * s_fx.measured) / (t->secs + s_fx.measured);
        s_fx.done.secs = t->secs + s_fx.measured;
        s_fx.has_done = true;
    }
    memset(s_fx.hist, 0, sizeof(s_fx.hist));
    s_fx.measured = 0;
    t->key = 0;
}

bool fx_take_measured(FxLoud* out) {
    if (!s_fx.has_done) return false;
    *out = s_fx.done;
    s_fx.has_done = false;
    return true;
}

void fx_track(const FxLoud* info) {
    if (info->key && info->key == s_fx.track.key) return;
    fx_finish();
    s_fx.track = *info;
    s_fx.energy = 0;
    s_fx.energy_n = 0;
    // Encadenada con la anterior (sin fx_flush de por medio): pasar rápido pero sin escalón
    s_fx.slew = 4.0f;
    update_target();
}

void fx_flush(void) {
    for (int i = 0; i < MAX_BANDS; i++) memset(s_fx.eq.b[i].s, 0, sizeof(s_fx.eq.b[i].s));
    for (int i = 0; i < 2; i++) memset(s_fx.kw[i].s, 0, sizeof(s_fx.kw[i].s));
    memset(s_fx.lim, 0, sizeof(s_fx.lim));
    s_fx.lim_target[0] = s_fx.lim_target[1] = 1;
    s_fx.lim_peak = 0;
    s_fx.lim_g = 1;
    s_fx.lim_step = 0;
    s_fx.lim_i = 0;
    s_fx.fade = 0;
    s_fx.energy = 0;
    s_fx.energy_n = 0;
    s_fx.snap = true;
}

static void measure(const float* x, size_t n) {
    static float tmp[CHUNK * 2];
    biquad_run(&s_fx.kw[0], x, tmp, n);
    biquad_run(&s_fx.kw[1], tmp, tmp, n);
    float e = 0;
    for (size_t i = 0; i < n; i++) e += tmp[i * 2] * tmp[i * 2] + tmp[i * 2 + 1] * tmp[i * 2 + 1];
    s_fx.energy += e;
    s_fx.energy_n += n;
    if (s_fx.energy_n < s_fx.block_n) return;
    float l = -0.691f + 10.0f * log10f((float)(s_fx.energy / s_fx.energy_n) + 1e-12f);
    if (l > HIST_MIN) {
        int i = (int)((l - HIST_MIN) / HIST_STEP);
        s_fx.hist[i < HIST_N ? i : HIST_N - 1]++;
        s_fx.measured += (float)s_fx.energy_n / s_fx.rate;
        update_target();
    }
    s_fx.energy = 0;
    s_fx.energy_n = 0;
}

// Baja solo lo justo cuando un pico se pasaría del máximo, empezando antes de que llegue
static void limiter(float* x, size_t n, int16_t* out) {
    const float release = 6.0f * LIM_BLOCK / s_fx.rate;   // recupera en ~0,2 s
    for (size_t i = 0; i < n; i++) {
        int k = s_fx.lim_i;
        float* a = &s_fx.lim[0][k * 2];
        float* b = &s_fx.lim[1][k * 2];
        float g = s_fx.lim_g + s_fx.lim_step * (float)k;
        for (int c = 0; c < 2; c++) {
            float v = a[c] * g * 32767.0f;
            out[i * 2 + c] = (int16_t)(v > 32767.0f ? 32767.0f : v < -32768.0f ? -32768.0f : v);
            // a sale, b avanza y entra la nueva
            a[c] = b[c];
            b[c] = x[i * 2 + c];
            float m = fabsf(b[c]);
            if (m > s_fx.lim_peak) s_fx.lim_peak = m;
        }
        if (++s_fx.lim_i < LIM_BLOCK) continue;
        s_fx.lim_i = 0;
        s_fx.lim_g += s_fx.lim_step * LIM_BLOCK;
        s_fx.lim_target[0] = s_fx.lim_target[1];
        s_fx.lim_target[1] = s_fx.lim_peak > LIM_CEIL ? LIM_CEIL / s_fx.lim_peak : 1.0f;
        s_fx.lim_peak = 0;
        // Al final del bloque que va a salir, la ganancia sirve para él y para el que sigue
        float end = s_fx.lim_g + release;
        if (end > s_fx.lim_target[0]) end = s_fx.lim_target[0];
        if (end > s_fx.lim_target[1]) end = s_fx.lim_target[1];
        s_fx.lim_step = (end - s_fx.lim_g) / LIM_BLOCK;
    }
}

static void process_chunk(int16_t* pcm, size_t n) {
    static float x[CHUNK * 2], y[CHUNK * 2];
    for (size_t i = 0; i < n * 2; i++) x[i] = pcm[i] * (1.0f / 32768.0f);

    // Volumen normalizado: va hacia su ajuste sin escalones (apagado, vuelve a 0 dB)
    float target = 0, slew = 12.0f;
    if (s_norm_want) {
        if (!s_fx.track.fixed && s_fx.track.secs < MEASURE_ENOUGH) measure(x, n);
        target = s_fx.norm_target;
        slew = s_fx.slew;
    }
    if (s_fx.snap) s_fx.norm_db = target;
    s_fx.snap = false;
    float g0 = powf(10.0f, s_fx.norm_db / 20.0f), g1 = g0;
    float d = target - s_fx.norm_db, max = slew * n / s_fx.rate;
    if (fabsf(d) <= max) {
        s_fx.norm_db = target;
        s_fx.slew = 0.75f;
    } else {
        s_fx.norm_db += d > 0 ? max : -max;
    }
    if (d != 0) g1 = powf(10.0f, s_fx.norm_db / 20.0f);

    if (s_fx.fade > 0) {
        // Cambió el preajuste: los dos a la vez mientras uno reemplaza al otro
        eq_run(&s_fx.old, x, y, n);
        eq_run(&s_fx.eq, x, x, n);
        for (size_t i = 0; i < n; i++) {
            float t = s_fx.fade > i ? (float)(s_fx.fade - i) / FADE : 0.0f;
            x[i * 2] += (y[i * 2] - x[i * 2]) * t;
            x[i * 2 + 1] += (y[i * 2 + 1] - x[i * 2 + 1]) * t;
        }
        s_fx.fade -= s_fx.fade < n ? s_fx.fade : n;
    } else if (s_fx.eq_now != FX_EQ_OFF) {
        eq_run(&s_fx.eq, x, x, n);
    }

    if (g0 != 1.0f || g1 != 1.0f) {
        float step = (g1 - g0) / (float)n;
        for (size_t i = 0; i < n; i++, g0 += step) {
            x[i * 2] *= g0;
            x[i * 2 + 1] *= g0;
        }
    }
    limiter(x, n, pcm);
}

void fx_process(int16_t* pcm, size_t n, int rate) {
    int want = s_eq_want;
    if (n == 0 || rate <= 0) return;
    if (want == FX_EQ_OFF && !s_norm_want && (!s_fx.active || (s_fx.eq_now == FX_EQ_OFF && s_fx.fade == 0 && s_fx.norm_db == 0))) {
        s_fx.active = false;     // todo apagado: el audio sale intacto y sin gastar CPU
        return;
    }
    if (!s_fx.active) {
        fx_flush();
        s_fx.active = true;
    }
    if (rate != s_fx.rate) {
        s_fx.rate = rate;
        s_fx.block_n = (size_t)rate * 2 / 5;   // 400 ms
        memset(s_fx.kw, 0, sizeof(s_fx.kw));
        kw_build(rate);
        eq_build(&s_fx.eq, s_fx.eq_now, rate);
        s_fx.fade = 0;
    }
    if (want != s_fx.eq_now) {
        s_fx.old = s_fx.eq;
        s_fx.eq_now = want;
        eq_build(&s_fx.eq, want, rate);
        s_fx.fade = FADE;
    }
    while (n > 0) {
        size_t k = n < CHUNK ? n : CHUNK;
        process_chunk(pcm, k);
        pcm += k * 2;
        n -= k;
    }
}
