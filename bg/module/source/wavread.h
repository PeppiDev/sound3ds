#ifndef WAVREAD_H
#define WAVREAD_H
// Lector de WAV: PCM de 16 bits o IMA ADPCM, mono o estéreo. No depende de la consola.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t rate, channels, frames;   // frames: duración en cuadros
    uint32_t pos;                      // siguiente cuadro por leer
} WavInfo;
extern WavInfo g_wav;

bool wav_open(const char* path);
void wav_close(void);
bool wav_is_open(void);
void wav_seek(uint32_t frame);
// Lee hasta n cuadros intercalados (canales del archivo). Menos de n: se acabó o falló.
size_t wav_read(int16_t* out, size_t n);
#endif
