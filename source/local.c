#include "local.h"
#include "tags.h"
#include "loudness.h"
#include "audio.h"
#include "debuglog.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_OGG
#define DR_FLAC_NO_STDIO_WIDE
#define DR_FLAC_NO_CRC          // la tarjeta SD no corrompe datos y el CRC cuesta CPU en el Old 3DS
#define DR_FLAC_BUFFER_SIZE (16 * 1024)
#include "dr_flac.h"

#define LOCAL_THREAD_STACK_SZ (16 * 1024)
#define FLAC_THREAD_STACK_SZ  (64 * 1024)  // dr_flac decodifica en este hilo
#define LOCAL_READ_CHUNK      (16 * 1024)
#define FLAC_READ_FRAMES      1024   // tramas PCM por lectura (múltiplo de 8 para el diezmado)
#define FLAC_MAX_OUT_RATE     48000  // por encima se divide la frecuencia por 2, 4 u 8
#define FLAC_MAX_RATE         96000  // probado en un Old 2DS: 24-bit/96 kHz suena, 192 kHz no alcanza

static struct {
    Thread thread;
    volatile bool streaming;
    volatile bool stop;
    char path[256];
    float ratio;
    char error[64];
    volatile bool too_heavy; // el último FLAC supera FLAC_MAX_RATE: no se reprodujo
    bool core1;              // el hilo FLAC corre en el segundo núcleo
    // Gapless: al terminar un archivo el hilo pide el siguiente y sigue sin cortar
    char next_path[256];
    volatile int next_state;
} s_local;

enum { NEXT_NONE = 0, NEXT_WAITING, NEXT_GIVEN, NEXT_DECLINED };

uint8_t* local_read_cover(const LocalTrack* t, size_t* out_len) {
    if (!t || t->cover_len == 0 || t->cover_len > 4 * 1024 * 1024) return NULL;
    FILE* f = fopen(t->path, "rb");
    if (!f) return NULL;
    uint8_t* buf = (uint8_t*)malloc(t->cover_len);
    bool ok = buf && fseek(f, (long)t->cover_off, SEEK_SET) == 0 && fread(buf, 1, t->cover_len, f) == t->cover_len;
    fclose(f);
    if (!ok) {
        free(buf);
        return NULL;
    }
    if (out_len) *out_len = t->cover_len;
    return buf;
}

// ---------------------------------------------------------------------------
// Escritura de etiquetas (descargas)
// ---------------------------------------------------------------------------

static void put_be32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

// Marco de texto ID3v2.3 en UTF-16 con BOM (la versión 2.3 no admite UTF-8)
static size_t frame_text(uint8_t* out, size_t room, const char* id, const char* utf8) {
    if (!utf8 || !utf8[0]) return 0;
    uint8_t body[600];
    size_t n = 0;
    body[n++] = 1;      // UTF-16
    body[n++] = 0xFF;   // BOM little endian
    body[n++] = 0xFE;
    const uint8_t* p = (const uint8_t*)utf8;
    while (*p && n + 2 < sizeof(body) - 2) {
        uint32_t cp = *p++;
        if (cp >= 0xC0) {
            int extra = cp >= 0xF0 ? 3 : (cp >= 0xE0 ? 2 : 1);
            cp &= (0x3F >> extra);
            for (int k = 0; k < extra && (*p & 0xC0) == 0x80; k++) cp = (cp << 6) | (*p++ & 0x3F);
        }
        if (cp > 0xFFFF) cp = '?';
        body[n++] = (uint8_t)cp;
        body[n++] = (uint8_t)(cp >> 8);
    }
    if (10 + n > room) return 0;
    memcpy(out, id, 4);
    put_be32(out + 4, (uint32_t)n);
    out[8] = out[9] = 0;
    memcpy(out + 10, body, n);
    return 10 + n;
}

bool local_write_id3(FILE* f, const LocalTagInfo* info) {
    size_t cap = 4096 + (info->jpeg ? info->jpeg_len + 32 : 0);
    uint8_t* tag = (uint8_t*)malloc(cap);
    if (!tag) return false;
    size_t n = 10;
    char num[24];
    n += frame_text(tag + n, cap - n, "TIT2", info->title);
    n += frame_text(tag + n, cap - n, "TPE1", info->artist);
    n += frame_text(tag + n, cap - n, "TALB", info->album);
    n += frame_text(tag + n, cap - n, "TPE2", info->album_artist);
    if (info->track_no > 0) {
        snprintf(num, sizeof(num), "%d", info->track_no);
        n += frame_text(tag + n, cap - n, "TRCK", num);
    }
    if (info->duration_ms > 0) {
        snprintf(num, sizeof(num), "%lu", (unsigned long)info->duration_ms);
        n += frame_text(tag + n, cap - n, "TLEN", num);
    }
    if (info->sc_id && info->sc_id[0]) {
        // TXXX: codificación latin-1, descripción "SOUNDCLOUD_ID" y el número como valor.
        // Sirve para reconocer exactamente la misma pista aunque haya versiones con el mismo nombre.
        static const char desc[] = LOCAL_SC_ID_DESC;
        size_t vlen = strlen(info->sc_id);
        size_t body = 1 + sizeof(desc) + vlen;
        if (n + 10 + body < cap) {
            memcpy(tag + n, "TXXX", 4);
            put_be32(tag + n + 4, (uint32_t)body);
            tag[n + 8] = tag[n + 9] = 0;
            size_t o = n + 10;
            tag[o++] = 0;
            memcpy(tag + o, desc, sizeof(desc));
            o += sizeof(desc);
            memcpy(tag + o, info->sc_id, vlen);
            n = o + vlen;
        }
    }
    if (info->jpeg && info->jpeg_len > 0) {
        // APIC: codificación latin-1, "image/jpeg", portada (3), descripción vacía
        static const char mime[] = "image/jpeg";
        size_t body = 1 + sizeof(mime) + 1 + 1 + info->jpeg_len;
        memcpy(tag + n, "APIC", 4);
        put_be32(tag + n + 4, (uint32_t)body);
        tag[n + 8] = tag[n + 9] = 0;
        size_t o = n + 10;
        tag[o++] = 0;
        memcpy(tag + o, mime, sizeof(mime));
        o += sizeof(mime);
        tag[o++] = 3;
        tag[o++] = 0;
        memcpy(tag + o, info->jpeg, info->jpeg_len);
        n = o + info->jpeg_len;
    }
    // Cabecera: versión 2.3, tamaño en formato syncsafe
    size_t size = n - 10;
    memcpy(tag, "ID3", 3);
    tag[3] = 3;
    tag[4] = 0;
    tag[5] = 0;
    tag[6] = (uint8_t)((size >> 21) & 0x7F);
    tag[7] = (uint8_t)((size >> 14) & 0x7F);
    tag[8] = (uint8_t)((size >> 7) & 0x7F);
    tag[9] = (uint8_t)(size & 0x7F);
    bool ok = fwrite(tag, 1, n, f) == n;
    free(tag);
    return ok;
}

bool local_read_sc_id(const char* path, char* out, size_t out_sz) {
    if (out_sz) out[0] = '\0';
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    uint8_t hdr[10];
    bool found = false;
    // Solo ID3v2.3 (lo que escriben las descargas); los marcos se recorren sin leer la carátula
    if (fread(hdr, 1, 10, f) == 10 && memcmp(hdr, "ID3", 3) == 0 && hdr[3] == 3) {
        long end = 10 + (long)tag_syncsafe(hdr + 6), pos = 10;
        while (!found && pos + 10 <= end) {
            uint8_t fr[10];
            fseek(f, pos, SEEK_SET);
            if (fread(fr, 1, 10, f) != 10 || fr[0] == 0) break;
            size_t fsize = (size_t)fr[4] << 24 | (size_t)fr[5] << 16 | fr[6] << 8 | fr[7];
            if (fsize == 0 || pos + 10 + (long)fsize > end) break;
            if (memcmp(fr, "TXXX", 4) == 0 && fsize < 128) {
                char body[128];
                static const char desc[] = LOCAL_SC_ID_DESC;
                if (fread(body, 1, fsize, f) == fsize && body[0] == 0 && fsize > sizeof(desc) &&
                    memcmp(body + 1, desc, sizeof(desc)) == 0) {
                    size_t vlen = fsize - 1 - sizeof(desc);
                    if (vlen >= out_sz) vlen = out_sz - 1;
                    memcpy(out, body + 1 + sizeof(desc), vlen);
                    out[vlen] = '\0';
                    found = vlen > 0;
                }
            }
            pos += 10 + (long)fsize;
        }
    }
    fclose(f);
    return found;
}

// ---------------------------------------------------------------------------
// FLAC: frecuencia y duración (las etiquetas se leen en tags.c)
// ---------------------------------------------------------------------------

// Deja f justo después de "fLaC" (saltando una etiqueta ID3 delante, que algunos programas ponen)
static bool flac_seek_marker(FILE* f) {
    uint8_t hdr[10];
    long pos = 0;
    fseek(f, 0, SEEK_SET);
    if (fread(hdr, 1, 10, f) == 10 && memcmp(hdr, "ID3", 3) == 0) pos = 10 + (long)tag_syncsafe(hdr + 6);
    fseek(f, pos, SEEK_SET);
    return fread(hdr, 1, 4, f) == 4 && memcmp(hdr, "fLaC", 4) == 0;
}

// Datos de STREAMINFO: frecuencia y total de muestras. false si no es un FLAC válido.
static bool flac_streaminfo(FILE* f, uint32_t* rate, uint64_t* total) {
    uint8_t blk[4 + 34];
    if (!flac_seek_marker(f) || fread(blk, 1, sizeof(blk), f) != sizeof(blk) || (blk[0] & 0x7F) != 0) return false;
    const uint8_t* si = blk + 4;
    *rate = (uint32_t)si[10] << 12 | (uint32_t)si[11] << 4 | si[12] >> 4;
    *total = (uint64_t)(si[13] & 0x0F) << 32 | tag_be32(si + 14);
    return *rate > 0;
}

static bool has_ext(const char* name, const char* ext) {
    size_t n = strlen(name), e = strlen(ext);
    return n > e && strcasecmp(name + n - e, ext) == 0;
}

// ---------------------------------------------------------------------------
// Duración: cabecera de la primera trama MP3
// ---------------------------------------------------------------------------

static const int s_bitrates_v1[16] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0};
static const int s_bitrates_v2[16] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0};
static const int s_rates[3] = {44100, 48000, 32000};

// Desplazamiento donde empieza el audio (tras la etiqueta ID3v2)
static long audio_start(FILE* f) {
    uint8_t hdr[10];
    fseek(f, 0, SEEK_SET);
    if (fread(hdr, 1, 10, f) == 10 && memcmp(hdr, "ID3", 3) == 0) {
        return 10 + (long)tag_syncsafe(hdr + 6) + ((hdr[5] & 0x10) ? 10 : 0);
    }
    return 0;
}

uint32_t local_estimate_duration_ms(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return 0;
    if (has_ext(path, ".flac")) {
        uint32_t rate;
        uint64_t total;
        bool ok = flac_streaminfo(f, &rate, &total);
        fclose(f);
        return ok ? (uint32_t)(total * 1000 / rate) : 0;
    }
    if (has_ext(path, ".aac")) {
        // ADTS sin TLEN: se asume ~128 kbps (las descargas siempre traen TLEN)
        fseek(f, 0, SEEK_END);
        long end = ftell(f);
        long size = end - audio_start(f);
        fclose(f);
        return size > 0 ? (uint32_t)((uint64_t)size * 8 / 128) : 0;
    }
    // Con la etiqueta LAME se sabe la cantidad exacta de muestras
    LocalLayout lay;
    local_stream_layout(f, false, &lay);
    if (lay.total > 0 && lay.rate > 0) {
        fclose(f);
        return (uint32_t)(lay.total * 1000 / (u64)lay.rate);
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    long start = audio_start(f);

    uint8_t buf[4096];
    fseek(f, start, SEEK_SET);
    size_t n = fread(buf, 1, sizeof(buf), f);
    fclose(f);

    for (size_t i = 0; i + 4 < n; i++) {
        if (buf[i] != 0xFF || (buf[i + 1] & 0xE0) != 0xE0) continue;
        int version = (buf[i + 1] >> 3) & 3;   // 3 = MPEG1, 2 = MPEG2, 0 = MPEG2.5
        int layer = (buf[i + 1] >> 1) & 3;     // 1 = Layer III
        int br_idx = buf[i + 2] >> 4, sr_idx = (buf[i + 2] >> 2) & 3;
        if (version == 1 || layer != 1 || br_idx == 0 || br_idx == 15 || sr_idx == 3) continue;

        bool mpeg1 = (version == 3);
        int rate = s_rates[sr_idx] >> (mpeg1 ? 0 : (version == 2 ? 1 : 2));
        int kbps = mpeg1 ? s_bitrates_v1[br_idx] : s_bitrates_v2[br_idx];
        bool mono = ((buf[i + 3] >> 6) & 3) == 3;
        int samples_per_frame = mpeg1 ? 1152 : 576;

        // VBR: la cabecera Xing/Info dice cuántas tramas hay
        size_t xing = i + 4 + (mpeg1 ? (mono ? 17 : 32) : (mono ? 9 : 17));
        if (xing + 12 <= n && (memcmp(buf + xing, "Xing", 4) == 0 || memcmp(buf + xing, "Info", 4) == 0) &&
            (buf[xing + 7] & 1)) {
            uint32_t frames = (uint32_t)buf[xing + 8] << 24 | buf[xing + 9] << 16 | buf[xing + 10] << 8 | buf[xing + 11];
            return (uint32_t)((uint64_t)frames * samples_per_frame * 1000 / rate);
        }
        // CBR (aproximado)
        return (uint32_t)((uint64_t)(size - start) * 8 / kbps);
    }
    return 0;
}

// ---------------------------------------------------------------------------
// Lectura en segundo plano
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// Gapless: datos de cada archivo para encadenarlo con el anterior
// ---------------------------------------------------------------------------

// Dónde está el audio de un MP3/AAC y cuánto recortar. MP3: se salta la trama
// Xing/Info (es silencio) y, si trae la etiqueta LAME, se descartan el retardo del
// codificador al inicio y el relleno al final, como hacen los reproductores gapless.

void local_stream_layout(FILE* f, bool aac, LocalLayout* out) {
    memset(out, 0, sizeof(*out));
    fseek(f, 0, SEEK_END);
    out->end = ftell(f);
    out->begin = audio_start(f);
    // Etiqueta ID3v1 al final (128 bytes que empiezan con "TAG")
    uint8_t tag[3];
    if (out->end - out->begin > 128) {
        fseek(f, out->end - 128, SEEK_SET);
        if (fread(tag, 1, 3, f) == 3 && memcmp(tag, "TAG", 3) == 0) out->end -= 128;
    }

    uint8_t buf[4096];
    fseek(f, out->begin, SEEK_SET);
    size_t n = fread(buf, 1, sizeof(buf), f);
    if (aac) {
        static const int aac_rates[13] = {96000, 88200, 64000, 48000, 44100, 32000, 24000,
                                          22050, 16000, 12000, 11025, 8000, 7350};
        for (size_t i = 0; i + 7 <= n; i++) {
            if (buf[i] != 0xFF || (buf[i + 1] & 0xF6) != 0xF0) continue;
            int sf = (buf[i + 2] >> 2) & 0xF;
            if (sf < 13) out->rate = aac_rates[sf];
            break;
        }
        return;
    }
    for (size_t i = 0; i + 4 < n; i++) {
        if (buf[i] != 0xFF || (buf[i + 1] & 0xE0) != 0xE0) continue;
        int version = (buf[i + 1] >> 3) & 3, layer = (buf[i + 1] >> 1) & 3;
        int br_idx = buf[i + 2] >> 4, sr_idx = (buf[i + 2] >> 2) & 3;
        if (version == 1 || layer != 1 || br_idx == 0 || br_idx == 15 || sr_idx == 3) continue;
        bool mpeg1 = version == 3;
        out->rate = s_rates[sr_idx] >> (mpeg1 ? 0 : (version == 2 ? 1 : 2));
        int kbps = mpeg1 ? s_bitrates_v1[br_idx] : s_bitrates_v2[br_idx];
        int spf = mpeg1 ? 1152 : 576;
        long frame_len = (long)(mpeg1 ? 144000 : 72000) * kbps / out->rate + ((buf[i + 2] >> 1) & 1);
        bool mono = ((buf[i + 3] >> 6) & 3) == 3;
        bool crc = !(buf[i + 1] & 1);
        size_t x = i + 4 + (crc ? 2 : 0) + (mpeg1 ? (mono ? 17 : 32) : (mono ? 9 : 17));
        if (x + 8 > n || (memcmp(buf + x, "Xing", 4) != 0 && memcmp(buf + x, "Info", 4) != 0)) {
            out->begin += (long)i;
            return;
        }
        // Trama Xing/Info: no es audio
        out->begin += (long)i + frame_len;
        int flags = buf[x + 7];
        size_t toc = x + 8 + (flags & 1 ? 4 : 0) + (flags & 2 ? 4 : 0);
        if ((flags & 4) && buf[x] == 'X' && toc + 100 <= n) {
            memcpy(out->toc, buf + toc, 100);
            out->toc_base = out->begin - frame_len;
            out->has_toc = true;
        }
        if (!(flags & 1)) return;
        size_t t = x + 8;
        u32 frames = (u32)buf[t] << 24 | (u32)buf[t + 1] << 16 | (u32)buf[t + 2] << 8 | buf[t + 3];
        t += 4;
        if (flags & 2) t += 4;
        if (flags & 4) t += 100;
        if (flags & 8) t += 4;
        if (t + 24 > n || !buf[t]) return; // sin extensión LAME/Lavc
        t += 21;
        u32 delay = ((u32)buf[t] << 4) | (buf[t + 1] >> 4);
        u32 pad = ((u32)(buf[t + 1] & 0xF) << 8) | buf[t + 2];
        u64 samples = (u64)frames * spf;
        if (samples <= delay + pad) return;
        out->skip = delay + 529;   // + retardo del decodificador
        out->total = samples - delay - pad;
        return;
    }
}

// El archivo terminó: pedir el siguiente a la interfaz y esperarlo. false = no hay
// (fin de la lista, otro formato, parar) y el hilo termina como siempre.
static bool wait_next_file(void) {
    s_local.next_state = NEXT_WAITING;
    for (int waited = 0; !s_local.stop && waited < 10000; waited += 5) {
        int st = s_local.next_state;
        if (st == NEXT_GIVEN) {
            snprintf(s_local.path, sizeof(s_local.path), "%s", s_local.next_path);
            s_local.next_state = NEXT_NONE;
            return true;
        }
        if (st == NEXT_DECLINED) break;
        svcSleepThread(5 * 1000 * 1000LL);
    }
    s_local.next_state = NEXT_NONE;
    return false;
}

bool local_wants_next(void) {
    return s_local.next_state == NEXT_WAITING;
}

void local_set_next(const char* path) {
    if (s_local.next_state != NEXT_WAITING) return;
    snprintf(s_local.next_path, sizeof(s_local.next_path), "%s", path ? path : "");
    s_local.next_state = path && path[0] ? NEXT_GIVEN : NEXT_DECLINED;
}

void local_decline_next(void) {
    if (s_local.next_state == NEXT_WAITING) s_local.next_state = NEXT_DECLINED;
}

// ---------------------------------------------------------------------------
// Lectura en segundo plano
// ---------------------------------------------------------------------------

// Abre un FLAC y calcula cómo se entrega: factor de diezmado y frecuencia de salida.
// NULL si no se puede (o es demasiado pesado: too_heavy).
static drflac* flac_open(const char* path, int* factor, int* out_rate, bool* too_heavy) {
    *too_heavy = false;
    drflac* fl = drflac_open_file(path, NULL);
    if (!fl) return NULL;
    if (fl->sampleRate > FLAC_MAX_RATE) {
        *too_heavy = true;
        drflac_close(fl);
        return NULL;
    }
    int k = 1;
    while (fl->sampleRate / k > FLAC_MAX_OUT_RATE && k < 8) k *= 2;
    *factor = k;
    *out_rate = (int)(fl->sampleRate / k);
    return fl;
}

// FLAC: se decodifica aquí con dr_flac y al ring buffer va PCM estéreo de 16 bits.
// Mono se duplica, más de 2 canales se quedan en los 2 primeros y sobre 48 kHz se
// promedian grupos de 2, 4 u 8 muestras (la consola sale a ~32,7 kHz de todos modos).
// Al terminar sigue con el siguiente FLAC si sale a la misma frecuencia (gapless).
static void local_worker_flac(void) {
    int factor = 1, out_rate = 0;
    bool heavy;
    drflac* fl = flac_open(s_local.path, &factor, &out_rate, &heavy);
    if (!fl) {
        if (heavy) {
            dlog("flac: supera el maximo, se salta");
            snprintf(s_local.error, sizeof(s_local.error), "FLAC de +96 kHz: conviertelo en Share");
            s_local.too_heavy = true;
        } else {
            snprintf(s_local.error, sizeof(s_local.error), "No se pudo abrir el FLAC");
        }
        s_local.streaming = false;
        return;
    }
    dlog("flac: abierto %luHz %dch %dbits desde %.2f", (unsigned long)fl->sampleRate, fl->channels,
         fl->bitsPerSample, (double)s_local.ratio);
    loudness_begin_file(s_local.path);
    if (s_local.ratio > 0.0f && fl->totalPCMFrameCount > 0)
        drflac_seek_to_pcm_frame(fl, (drflac_uint64)((double)fl->totalPCMFrameCount * s_local.ratio));
    else
        audio_begin_track(0, 0);
    audio_set_pcm_rate(out_rate);

    // Espacio para el máximo de canales de FLAC (8)
    int16_t* in = (int16_t*)malloc(FLAC_READ_FRAMES * 8 * sizeof(int16_t));
    int16_t* out = (int16_t*)malloc(FLAC_READ_FRAMES * 2 * sizeof(int16_t));
    while (in && out && fl && !s_local.stop) {
        if (audio_get_buffer_fill_percent() > 80) {
            svcSleepThread(15 * 1000 * 1000LL);
            continue;
        }
        int ch = fl->channels;
        double tick_per_frame = (double)SYSCLOCK_ARM11 / fl->sampleRate;
        u64 t0 = svcGetSystemTick();
        drflac_uint64 got = drflac_read_pcm_frames_s16(fl, FLAC_READ_FRAMES, in);
        if (got == 0) {
            // Fin del archivo: encadenar el siguiente si sale igual
            drflac_close(fl);
            fl = NULL;
            if (!wait_next_file() || !has_ext(s_local.path, ".flac")) break;
            int nf = 1, nr = 0;
            fl = flac_open(s_local.path, &nf, &nr, &heavy);
            if (fl && nr != out_rate) {
                drflac_close(fl);
                fl = NULL;
            }
            if (!fl) {
                dlog("gapless: el siguiente FLAC no se puede encadenar");
                break;
            }
            factor = nf;
            dlog("gapless: flac encadenado");
            loudness_begin_file(s_local.path);
            audio_begin_track(0, 0);
            continue;
        }
        size_t n = 0;
        int right = ch > 1 ? 1 : 0;
        for (drflac_uint64 i = 0; i + factor <= got; i += factor, n++) {
            int32_t l = 0, r = 0;
            for (int k = 0; k < factor; k++) {
                const int16_t* fr = in + (i + k) * ch;
                l += fr[0];
                r += fr[right];
            }
            out[n * 2] = (int16_t)(l / factor);
            out[n * 2 + 1] = (int16_t)(r / factor);
        }
        audio_report_decode_load((float)((double)(svcGetSystemTick() - t0) / (got * tick_per_frame)));

        size_t bytes = n * 4, written = 0;
        while (!s_local.stop && written < bytes) {
            size_t w = audio_feed_mp3_data((const uint8_t*)out + written, bytes - written);
            written += w;
            if (w == 0) svcSleepThread(10 * 1000 * 1000LL);
        }
    }
    free(in);
    free(out);
    if (fl) drflac_close(fl);
    dlog("flac: hilo terminado");
    s_local.streaming = false;
}

// MP3 y AAC: los bytes van tal cual al ring buffer. Al terminar un archivo sigue con
// el siguiente del mismo formato y frecuencia sin vaciar el buffer (gapless).
static void local_worker(void* arg) {
    if (has_ext(s_local.path, ".flac")) {
        local_worker_flac();
        return;
    }
    bool aac = has_ext(s_local.path, ".aac");
    bool first = true;
    int rate = 0;
    uint8_t* chunk = (uint8_t*)malloc(LOCAL_READ_CHUNK);
    while (chunk && !s_local.stop) {
        FILE* f = fopen(s_local.path, "rb");
        if (!f) {
            if (first) snprintf(s_local.error, sizeof(s_local.error), "No se pudo abrir el archivo");
            break;
        }
        LocalLayout lay;
        local_stream_layout(f, aac, &lay);
        if (!first && (lay.rate == 0 || lay.rate != rate)) {
            dlog("gapless: %d Hz -> %d Hz, no se encadena", rate, lay.rate);
            fclose(f);
            break;
        }
        rate = lay.rate;
        long offset = lay.begin;
        loudness_begin_file(s_local.path);
        if (first && s_local.ratio > 0.0f) {
            // Adelantar: sin recorte (la cuenta de muestras ya no sirve)
            offset = audio_start(f);
            float k = s_local.ratio;
            if (lay.has_toc) {
                // Bitrate variable: la tabla dice en qué byte va cada momento (si no, el tiempo
                // mostrado y la letra quedarían corridos)
                float at = k * 100.0f;
                int i = at > 99.0f ? 99 : (int)at;
                float a = i > 0 ? lay.toc[i] + 0.5f : 0.0f, b = i < 99 ? lay.toc[i + 1] + 0.5f : 256.0f;
                k = (a + (b - a) * (at - (float)i)) / 256.0f;
                offset = lay.toc_base;
            }
            offset += (long)((float)(lay.end - offset) * k);
            if (offset < lay.begin) offset = lay.begin;
        } else {
            audio_begin_track(lay.skip, lay.total);
            if (!first) dlog("gapless: encadenado (recorte %lu, %llu muestras)", (unsigned long)lay.skip,
                             (unsigned long long)lay.total);
        }
        first = false;
        fseek(f, offset, SEEK_SET);
        long left = lay.end - offset;

        while (left > 0 && !s_local.stop) {
            size_t want = left < LOCAL_READ_CHUNK ? (size_t)left : LOCAL_READ_CHUNK;
            size_t n = fread(chunk, 1, want, f);
            if (n == 0) break;
            left -= (long)n;
            size_t written = 0;
            while (!s_local.stop && written < n) {
                // Como en red: esperar mientras el ring buffer esté casi lleno
                if (audio_get_buffer_fill_percent() > 80) {
                    svcSleepThread(15 * 1000 * 1000LL);
                    continue;
                }
                written += audio_feed_mp3_data(chunk + written, n - written);
            }
        }
        fclose(f);
        if (s_local.stop || !wait_next_file() || has_ext(s_local.path, ".aac") != aac ||
            has_ext(s_local.path, ".flac"))
            break;
    }
    free(chunk);
    s_local.streaming = false;
}

bool local_start_stream(const char* path, float ratio) {
    local_stop_stream();
    if (!path || !path[0]) return false;

    snprintf(s_local.path, sizeof(s_local.path), "%s", path);
    s_local.ratio = ratio < 0.0f ? 0.0f : (ratio > 0.99f ? 0.99f : ratio);
    s_local.error[0] = '\0';
    s_local.too_heavy = false;
    s_local.next_state = NEXT_NONE;
    s_local.stop = false;
    s_local.streaming = true;

    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    if (has_ext(path, ".flac")) {
        // FLAC se decodifica en este hilo: en el segundo núcleo (hasta 80 % de su tiempo) y,
        // si no se puede, en el principal con más prioridad que la interfaz, como el hilo de audio
        // El límite se sube una sola vez y queda así: cambiarlo de nuevo con la app andando
        // colgaba la consola al adelantar o cambiar de canción
        static bool s_cpu_limit_set = false;
        if (!s_cpu_limit_set) {
            Result rc = APT_SetAppCpuTimeLimit(80);
            dlog("flac: limite nucleo 1 -> 80 (0x%08lX)", (unsigned long)rc);
            s_cpu_limit_set = true;
        }
        s32 hi = prio - 1 < 0x18 ? 0x18 : prio - 1;
        s_local.thread = threadCreate(local_worker, NULL, FLAC_THREAD_STACK_SZ, hi, 1, false);
        s_local.core1 = s_local.thread != NULL;
        if (!s_local.thread) s_local.thread = threadCreate(local_worker, NULL, FLAC_THREAD_STACK_SZ, hi, -2, false);
        dlog("flac: hilo en nucleo %d", s_local.core1 ? 1 : 0);
    } else {
        s_local.thread = threadCreate(local_worker, NULL, LOCAL_THREAD_STACK_SZ, prio + 1 > 0x3F ? 0x3F : prio + 1, -2, false);
    }
    if (!s_local.thread) {
        s_local.streaming = false;
        snprintf(s_local.error, sizeof(s_local.error), "No se pudo crear el hilo de lectura");
        return false;
    }
    return true;
}

void local_stop_stream(void) {
    s_local.stop = true;
    if (s_local.thread) {
        dlog("local: deteniendo hilo (nucleo %d)", s_local.core1 ? 1 : 0);
        threadJoin(s_local.thread, U64_MAX);
        threadFree(s_local.thread);
        s_local.thread = NULL;
        dlog("local: hilo detenido");
    }
    s_local.core1 = false;
    s_local.streaming = false;
}

bool local_is_streaming(void) {
    return s_local.streaming;
}

bool local_last_too_heavy(void) {
    return s_local.too_heavy;
}

const char* local_get_error(void) {
    return s_local.error;
}
