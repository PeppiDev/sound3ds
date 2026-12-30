#ifndef TAGS_H
#define TAGS_H

// Etiquetas de una canción (ID3v2.2/2.3/2.4 y comentarios FLAC). No depende de la
// consola: también se compila en el PC (tests/host/test_library.c).

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    char title[128];
    char artist[64];
    char album[96];
    char album_artist[64];
    int track_no;            // 0 si no tiene
    uint32_t duration_ms;    // 0 si no tiene
    uint32_t cover_off;      // posición de la imagen embebida en el archivo
    uint32_t cover_len;      // tamaño de la imagen (0 = sin carátula)
} TagInfo;

// Archivo leído por ventanas: `fill` copia hasta n bytes desde pos y devuelve cuántos
typedef struct {
    uint32_t (*fill)(void* ctx, uint32_t pos, uint8_t* buf, uint32_t n);
    void* ctx;
    uint8_t* buf;
    uint32_t win;            // tamaño de buf
    uint32_t off, len, pos;  // uso interno
} TagReader;

void tags_read(TagReader* r, bool flac, uint32_t file_size, TagInfo* out);

static inline size_t tag_syncsafe(const uint8_t* p) {
    return ((size_t)(p[0] & 0x7F) << 21) | ((size_t)(p[1] & 0x7F) << 14) | ((size_t)(p[2] & 0x7F) << 7) | (p[3] & 0x7F);
}
static inline uint32_t tag_le32(const uint8_t* p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static inline uint32_t tag_be32(const uint8_t* p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

#endif // TAGS_H
