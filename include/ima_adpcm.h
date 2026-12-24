#ifndef IMA_ADPCM_H
#define IMA_ADPCM_H
// IMA ADPCM (4 bits por muestra). Lo usan la app (source/bgconv.c, al convertir) y el
// módulo de segundo plano (bg/module, al tocar). Los archivos son WAV estándar (formato
// 0x11): también se pueden crear con sox o ffmpeg.
#include <stdint.h>

static const int16_t ima_steps[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97,
    107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871,
    5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623,
    27086, 29794, 32767 };
static const int8_t ima_index[16] = { -1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8 };

typedef struct { int pred, index; } ImaState;

static inline int ima_decode(ImaState* st, unsigned code) {
    int step = ima_steps[st->index], d = step >> 3;
    if (code & 4) d += step;
    if (code & 2) d += step >> 1;
    if (code & 1) d += step >> 2;
    int p = (code & 8) ? st->pred - d : st->pred + d;
    st->pred = p > 32767 ? 32767 : (p < -32768 ? -32768 : p);
    int i = st->index + ima_index[code & 15];
    st->index = i < 0 ? 0 : (i > 88 ? 88 : i);
    return st->pred;
}

static inline unsigned ima_encode(ImaState* st, int sample) {
    int step = ima_steps[st->index], diff = sample - st->pred;
    unsigned code = 0;
    if (diff < 0) { code = 8; diff = -diff; }
    if (diff >= step) { code |= 4; diff -= step; }
    if (diff >= step >> 1) { code |= 2; diff -= step >> 1; }
    if (diff >= step >> 2) code |= 1;
    ima_decode(st, code);
    return code;
}
#endif
