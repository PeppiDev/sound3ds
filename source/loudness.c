#include "loudness.h"
#include "audio.h"
#include "debuglog.h"

#include <3ds.h>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define STORE_PATH "sdmc:/3ds/sound3ds/loudness.bin"
#define STORE_MAX 4096
#define RG_REFERENCE (-18.0f)   // nivel al que lleva una ganancia ReplayGain

typedef struct {
    u32 key;
    s16 lufs_c;     // centésimas de LUFS
    u16 secs;
} Entry;

// El archivo solo crece (una entrada al final por canción medida; vale la última) y se
// reescribe al cargar si acumuló muchas repetidas
static Entry s_store[STORE_MAX];
static int s_count = 0;
static int s_next = 0;          // con la tabla llena se reemplaza la más antigua
static bool s_loaded = false;
static LightLock s_lock = 1;    // 1 = libre (LightLock_Init)

static u64 fnv(const char* p, u64 h) {
    for (; *p; p++) h = (h ^ (u8)tolower((unsigned char)*p)) * 1099511628211ull;
    return h;
}

static u32 short_key(u64 key) {
    return (u32)(key ^ key >> 32);
}

static void put_locked(const Entry* e) {
    for (int i = 0; i < s_count; i++)
        if (s_store[i].key == e->key) { s_store[i] = *e; return; }
    if (s_count < STORE_MAX) {
        s_store[s_count++] = *e;
        return;
    }
    s_store[s_next] = *e;
    s_next = (s_next + 1) % STORE_MAX;
}

static void load_locked(void) {
    if (s_loaded) return;
    s_loaded = true;
    FILE* f = fopen(STORE_PATH, "rb");
    if (!f) return;
    int read = 0;
    Entry e;
    while (fread(&e, sizeof(e), 1, f) == 1) {
        if (e.lufs_c > -7000 && e.lufs_c < 1000) put_locked(&e);
        read++;
    }
    fclose(f);
    if (read > s_count + 512 && (f = fopen(STORE_PATH, "wb"))) {
        fwrite(s_store, sizeof(Entry), (size_t)s_count, f);
        fclose(f);
    }
}

static void begin(u64 key, bool fixed, float lufs) {
    FxLoud l = { .key = key ? key : 1, .lufs = lufs, .secs = 0, .fixed = fixed };
    if (!fixed) {
        LightLock_Lock(&s_lock);
        load_locked();
        u32 k = short_key(l.key);
        for (int i = 0; i < s_count; i++)
            if (s_store[i].key == k) {
                l.lufs = s_store[i].lufs_c / 100.0f;
                l.secs = s_store[i].secs;
                break;
            }
        LightLock_Unlock(&s_lock);
    }
    audio_set_loudness(&l);
}

// ---------------------------------------------------------------------------
// ReplayGain
// ---------------------------------------------------------------------------

#define RG_KEY "replaygain_track_gain"

// Busca la clave en texto ya pasado a ASCII y lee su número ("-7.32 dB")
static bool rg_parse(const char* s, float* db) {
    size_t k = sizeof(RG_KEY) - 1;
    if (strncasecmp(s, RG_KEY, k) != 0) return false;
    s += k;
    while (*s == '=' || *s == ' ') s++;
    char* end;
    float v = strtof(s, &end);
    if (end == s || !(fabsf(v) < 40.0f)) return false;
    *db = v;
    return true;
}

static u32 be32(const u8* p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static u32 le32(const u8* p) { return (u32)p[3] << 24 | (u32)p[2] << 16 | (u32)p[1] << 8 | p[0]; }
static u32 syncsafe32(const u8* p) { return (u32)(p[0] & 127) << 21 | (u32)(p[1] & 127) << 14 | (u32)(p[2] & 127) << 7 | (p[3] & 127); }

static bool rg_id3(FILE* f, const u8* hdr, float* db) {
    if (hdr[3] != 3 && hdr[3] != 4) return false;
    long end = 10 + (long)syncsafe32(hdr + 6), pos = 10;
    if (hdr[5] & 0x40) {   // cabecera extendida: saltarla
        u8 x[4];
        fseek(f, pos, SEEK_SET);
        if (fread(x, 1, 4, f) != 4) return false;
        pos += hdr[3] == 4 ? (long)syncsafe32(x) : 4 + (long)be32(x);
        if (pos < 10 || pos > end) return false;   // tamaño dañado
    }
    while (pos + 10 <= end) {
        u8 fr[10];
        fseek(f, pos, SEEK_SET);
        if (fread(fr, 1, 10, f) != 10 || fr[0] == 0) return false;
        u32 size = hdr[3] == 4 ? syncsafe32(fr + 4) : be32(fr + 4);
        if (size == 0 || size > (u32)(end - pos - 10)) return false;
        if (memcmp(fr, "TXXX", 4) == 0 && size < 160) {
            u8 raw[160];
            char txt[160];
            size_t n = 0;
            if (fread(raw, 1, size, f) != size) return false;
            // Sin los ceros ni la marca de UTF-16 queda "CLAVEvalor" en cualquier codificación
            for (u32 i = 1; i < size; i++)
                if (raw[i] != 0 && raw[i] < 0x80) txt[n++] = (char)raw[i];
            txt[n] = '\0';
            if (rg_parse(txt, db)) return true;
        }
        pos += 10 + (long)size;
    }
    return false;
}

static bool rg_flac(FILE* f, long pos, float* db) {
    for (int blocks = 0; blocks < 64; blocks++) {
        u8 h[4];
        fseek(f, pos, SEEK_SET);
        if (fread(h, 1, 4, f) != 4) return false;
        long len = (long)(be32(h) & 0xFFFFFF), end = pos + 4 + len;
        if ((h[0] & 0x7F) == 4) {
            u8 b[4];
            if (fread(b, 1, 4, f) != 4 || le32(b) > (u32)len) return false;
            fseek(f, (long)le32(b), SEEK_CUR);
            if (fread(b, 1, 4, f) != 4) return false;
            for (u32 i = le32(b); i > 0 && ftell(f) + 4 <= end; i--) {
                char e[96];
                if (fread(b, 1, 4, f) != 4) return false;
                u32 n = le32(b);
                if (n > (u32)(end - ftell(f))) return false;
                if (n >= sizeof(e)) { fseek(f, (long)n, SEEK_CUR); continue; }
                if (fread(e, 1, n, f) != n) return false;
                e[n] = '\0';
                if (rg_parse(e, db)) return true;
            }
            return false;
        }
        if (h[0] & 0x80) return false;
        pos = end;
    }
    return false;
}

void loudness_begin_file(const char* path) {
    float db = 0;
    bool tag = false;
    char size[16] = "";
    FILE* f = fopen(path, "rb");
    if (f) {
        u8 hdr[10];
        fseek(f, 0, SEEK_END);
        snprintf(size, sizeof(size), "|%ld", ftell(f));   // otro archivo con el mismo nombre
        fseek(f, 0, SEEK_SET);
        if (fread(hdr, 1, 10, f) == 10) {
            long at = 0;
            if (memcmp(hdr, "ID3", 3) == 0) {
                tag = rg_id3(f, hdr, &db);
                at = 10 + (long)syncsafe32(hdr + 6);
            }
            u8 m[4];
            fseek(f, at, SEEK_SET);
            if (!tag && fread(m, 1, 4, f) == 4 && memcmp(m, "fLaC", 4) == 0) tag = rg_flac(f, at + 4, &db);
        }
        fclose(f);
    }
    begin(fnv(size, fnv(path, 14695981039346656037ull)), tag, RG_REFERENCE - db);
}

void loudness_begin_stream(const char* id) {
    begin(fnv(id, 14695981039346656037ull), false, 0);
}

static void save(const FxLoud* l) {
    float secs = l->secs > 60000.0f ? 60000.0f : l->secs;
    Entry e = { short_key(l->key), (s16)lroundf(l->lufs * 100.0f), (u16)secs };
    LightLock_Lock(&s_lock);
    load_locked();
    put_locked(&e);
    LightLock_Unlock(&s_lock);
    FILE* f = fopen(STORE_PATH, "ab");
    if (f) {
        fwrite(&e, sizeof(e), 1, f);
        fclose(f);
    }
    dlog("volumen: medida %.1f LUFS en %.0f s", (double)l->lufs, (double)l->secs);
}

void loudness_poll(void) {
    FxLoud l;
    if (audio_take_loudness(&l, false)) save(&l);
}

void loudness_exit(void) {
    FxLoud l;
    loudness_poll();
    if (audio_take_loudness(&l, true)) save(&l);
}
