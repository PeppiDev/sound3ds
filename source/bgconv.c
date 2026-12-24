#include "bgconv.h"
#include "bg.h"
#include "local.h"
#include "debuglog.h"
#include "ima_adpcm.h"
#include "minimp3.h"
#define DR_FLAC_NO_OGG
#define DR_FLAC_NO_STDIO_WIDE
#define DR_FLAC_NO_CRC
#define DR_FLAC_BUFFER_SIZE (16 * 1024)
#include "dr_flac.h"
#include "aacdec.h"

#include <3ds.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define DIR_BASE  "sdmc:/3ds/sound3ds/bg"
#define DIR_MUSIC DIR_BASE "/music"     // la lista que toca el módulo
#define DIR_NEW   DIR_BASE "/new"       // la que se está preparando
#define DIR_OLD   DIR_BASE "/old"       // la anterior, mientras se borra
#define LIST_FILE DIR_NEW "/list.txt"
#define READY_FILE DIR_NEW "/ready"     // new/ está completa
#define LIST_MAGIC "S3BGLIST1"

#define BLOCK_BYTES  512                // por canal
#define BLOCK_FRAMES ((BLOCK_BYTES - 4) * 2 + 1)
#define OUT_BYTES    (32 * 1024)
#define IN_BYTES     (32 * 1024)
#define HEADER_BYTES 60
#define SPACE_MARGIN (16ULL * 1024 * 1024)

typedef struct { char path[256]; char title[96]; } Song;
static Song* s_songs = NULL;
static int s_count = 0;

static LightLock s_lock;
static bool s_lock_ready = false;
static BgConvStatus s_st;
static Thread s_thread = NULL;
static volatile bool s_stop = false, s_wipe = false, s_finished = false;
static u64 s_t0 = 0;             // para estimar cuánto falta
static float s_done_before = 0;  // avance que ya venía de antes

static void lock(void) {
    if (!s_lock_ready) { LightLock_Init(&s_lock); s_lock_ready = true; }
    LightLock_Lock(&s_lock);
}
static void unlock(void) { LightLock_Unlock(&s_lock); }

// --- Archivos ---------------------------------------------------------------

static bool exists(const char* path) {
    struct stat st;
    return stat(path, &st) == 0;
}

static void wipe_dir(const char* dir) {
    // Se relee desde el principio: borrar mientras se recorre puede saltarse archivos
    for (int pass = 0; pass < 8; pass++) {
        DIR* d = opendir(dir);
        if (!d) return;
        struct dirent* e;
        char path[400];
        int n = 0;
        while ((e = readdir(d))) {
            if (e->d_name[0] == '.' && (!e->d_name[1] || e->d_name[1] == '.')) continue;
            snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
            if (remove(path) == 0) n++;
        }
        closedir(d);
        if (!n) break;
    }
    rmdir(dir);
}

// Nombre final: "001 Título.wav", sin caracteres que FAT no acepte y sin cortar un
// carácter UTF-8 por la mitad. Que exista significa que está completa.
static void song_file(char* out, size_t n, int i) {
    char name[64];
    size_t w = 0;
    for (const char* p = s_songs[i].title; *p && w < sizeof(name) - 5;) {
        unsigned char c = (unsigned char)*p;
        int len = c < 0x80 ? 1 : (c >= 0xF0 ? 4 : (c >= 0xE0 ? 3 : 2));
        for (int k = 0; k < len && *p; k++, p++) {
            unsigned char b = (unsigned char)*p;
            name[w++] = b < 32 || (len == 1 && strchr("\\/:*?\"<>|", b)) ? '_' : (char)b;
        }
    }
    while (w && (name[w - 1] == ' ' || name[w - 1] == '.')) w--;
    name[w] = 0;
    snprintf(out, n, "%s/%03d %s.wav", DIR_NEW, i + 1, name);
}

static bool list_save(void) {
    FILE* f = fopen(LIST_FILE ".tmp", "wb");
    if (!f) return false;
    bool ok = fprintf(f, "%s %d\n", LIST_MAGIC, s_count) > 0;
    for (int i = 0; ok && i < s_count; i++) ok = fprintf(f, "%s\n%s\n", s_songs[i].path, s_songs[i].title) > 0;
    ok = fclose(f) == 0 && ok;
    remove(LIST_FILE);
    return ok && rename(LIST_FILE ".tmp", LIST_FILE) == 0;
}

static bool read_line(FILE* f, char* out, size_t n) {
    if (!fgets(out, (int)n, f)) return false;
    size_t len = strcspn(out, "\r\n");
    if (!out[len]) return false;   // línea cortada
    out[len] = 0;
    return true;
}

// Lee list.txt. fill = false: solo compara con la lista en memoria.
static bool list_load(bool fill) {
    FILE* f = fopen(LIST_FILE, "rb");
    if (!f) return false;
    char line[300];
    int n = 0;
    bool ok = read_line(f, line, sizeof(line)) && sscanf(line, LIST_MAGIC " %d", &n) == 1 && n > 0 && n <= BGCONV_MAX &&
              (fill || n == s_count);
    if (ok && fill) bgconv_list_clear();
    for (int i = 0; ok && i < n; i++) {
        char title[300];
        ok = read_line(f, line, sizeof(line)) && read_line(f, title, sizeof(title));
        if (!ok) break;
        if (fill) ok = bgconv_list_add(line, title);
        else ok = strcmp(line, s_songs[i].path) == 0 && strcmp(title, s_songs[i].title) == 0;
    }
    fclose(f);
    if (!ok && fill) bgconv_list_clear();
    return ok;
}

// Cambia la lista vieja por la nueva moviendo carpetas. Se puede cortar en cualquier punto:
// bgconv_recover la completa, y siempre queda entera al menos una de las dos.
static bool install_new(void) {
    if (!exists(READY_FILE)) return false;
    if (exists(DIR_MUSIC)) {
        wipe_dir(DIR_OLD);
        if (rename(DIR_MUSIC, DIR_OLD) != 0) return false;
    }
    if (rename(DIR_NEW, DIR_MUSIC) != 0) {
        rename(DIR_OLD, DIR_MUSIC);
        return false;
    }
    wipe_dir(DIR_OLD);
    return true;
}

// --- Codificador ------------------------------------------------------------

typedef struct {
    FILE* f;
    int ch, rate, factor;       // factor: se promedian grupos (FLAC de más de 48 kHz)
    u64 skip, limit;            // muestras del principio por descartar y duración (0 = toda)
    int16_t block[BLOCK_FRAMES * 2];
    int fill;
    ImaState st[2];
    int32_t acc[2];
    int acc_n;
    u8* out;
    size_t out_n;
    u32 frames, blocks;
    bool failed;
} Encoder;

static void w16(u8* p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }
static void w32(u8* p, u32 v) { w16(p, v); w16(p + 2, v >> 16); }

static void enc_flush(Encoder* e) {
    if (e->out_n && !e->failed && fwrite(e->out, 1, e->out_n, e->f) != e->out_n) e->failed = true;
    e->out_n = 0;
}

static void enc_block(Encoder* e) {
    if (!e->fill) return;
    size_t bytes = (size_t)BLOCK_BYTES * e->ch;
    if (e->out_n + bytes > OUT_BYTES) enc_flush(e);
    memset(e->block + e->fill * e->ch, 0, (size_t)(BLOCK_FRAMES - e->fill) * e->ch * sizeof(int16_t));
    u8* o = e->out + e->out_n;
    for (int c = 0; c < e->ch; c++) {
        ImaState* st = &e->st[c];
        st->pred = e->block[c];
        w16(o + 4 * c, (u16)st->pred);
        o[4 * c + 2] = (u8)st->index;
        o[4 * c + 3] = 0;
        const int16_t* in = e->block + e->ch + c;
        for (u8* p = o + 4 * e->ch + 4 * c; p < o + bytes; p += 4 * e->ch)
            for (int b = 0; b < 4; b++) {
                unsigned lo = ima_encode(st, *in); in += e->ch;
                unsigned hi = ima_encode(st, *in); in += e->ch;
                p[b] = (u8)(lo | hi << 4);
            }
    }
    e->out_n += bytes;
    e->frames += (u32)e->fill;
    e->blocks++;
    e->fill = 0;
}

static void enc_header(const Encoder* e, u8* h) {
    u32 align = (u32)BLOCK_BYTES * e->ch, data = e->blocks * align;
    memset(h, 0, HEADER_BYTES);
    memcpy(h, "RIFF", 4); w32(h + 4, HEADER_BYTES - 8 + data); memcpy(h + 8, "WAVEfmt ", 8);
    w32(h + 16, 20); w16(h + 20, 0x11); w16(h + 22, (u32)e->ch); w32(h + 24, (u32)e->rate);
    w32(h + 28, (u32)((u64)e->rate * align / BLOCK_FRAMES)); w16(h + 32, align); w16(h + 34, 4);
    w16(h + 36, 2); w16(h + 38, BLOCK_FRAMES);
    memcpy(h + 40, "fact", 4); w32(h + 44, 4); w32(h + 48, e->frames);
    memcpy(h + 52, "data", 4); w32(h + 56, data);
}

static bool enc_done(const Encoder* e) { return e->failed || (e->limit && e->frames + (u32)e->fill >= e->limit); }

// Recibe PCM intercalado de src_ch canales
static void enc_push(Encoder* e, const int16_t* pcm, size_t n, int src_ch, int rate) {
    if (!e->rate) {
        e->ch = src_ch > 1 ? 2 : 1;
        e->factor = 1;
        while (rate / e->factor > 48000) e->factor *= 2;
        e->rate = rate / e->factor;
    }
    for (size_t i = 0; i < n && !enc_done(e); i++, pcm += src_ch) {
        if (e->skip) { e->skip--; continue; }
        int l = pcm[0], r = src_ch > 1 ? pcm[1] : l;
        if (e->factor > 1) {
            e->acc[0] += l;
            e->acc[1] += r;
            if (++e->acc_n < e->factor) continue;
            l = e->acc[0] / e->factor;
            r = e->acc[1] / e->factor;
            e->acc[0] = e->acc[1] = 0;
            e->acc_n = 0;
        }
        int16_t* o = e->block + e->fill * e->ch;
        o[0] = (int16_t)l;
        if (e->ch > 1) o[1] = (int16_t)r;
        if (++e->fill == BLOCK_FRAMES) enc_block(e);
    }
}

// --- Decodificación ---------------------------------------------------------

static bool ends_with(const char* s, const char* ext) {
    size_t a = strlen(s), b = strlen(ext);
    return a > b && strcasecmp(s + a - b, ext) == 0;
}

static void set_progress(int i, float part) {
    lock();
    s_st.index = i;
    s_st.fraction = ((float)i + part) / (float)s_count;
    float made = s_st.fraction - s_done_before;
    u64 ms = osGetTime() - s_t0;
    s_st.eta_s = made > 0.01f && ms > 5000 ? (int)((float)ms / 1000.0f * (1.0f - s_st.fraction) / made) : -1;
    unlock();
}

// Suelta el procesador seguido: hay otros hilos con la misma prioridad (carátulas)
static void breathe(void) { svcSleepThread(1000000LL); }

static void decode_stream(Encoder* e, const char* path, int i, bool aac) {
    LocalLayout lay;
    FILE* f = fopen(path, "rb");
    if (!f) return;
    local_stream_layout(f, aac, &lay);
    e->skip = lay.skip;
    e->limit = lay.total;
    u8* in = malloc(IN_BYTES);
    int16_t* pcm = malloc(4096 * sizeof(int16_t));
    mp3dec_t* mp3 = aac ? NULL : malloc(sizeof(mp3dec_t));
    HAACDecoder dec = aac ? AACInitDecoder() : NULL;
    if (in && pcm && (mp3 || dec) && fseek(f, lay.begin, SEEK_SET) == 0) {
        if (mp3) mp3dec_init(mp3);
        long left = lay.end - lay.begin, size = left;
        size_t have = 0, at = 0;
        int turn = 0;
        while (!s_stop && !enc_done(e)) {
            if (have - at < IN_BYTES / 2 && left > 0) {
                memmove(in, in + at, have - at);
                have -= at;
                at = 0;
                size_t want = IN_BYTES - have;
                if ((long)want > left) want = (size_t)left;
                size_t got = fread(in + have, 1, want, f);
                left = got < want ? 0 : left - (long)got;
                have += got;
                set_progress(i, size > 0 ? (float)(size - left - (long)have) / (float)size : 0.0f);
            }
            if (have - at < 8) break;
            if (mp3) {
                mp3dec_frame_info_t info;
                int n = mp3dec_decode_frame(mp3, in + at, (int)(have - at), pcm, &info);
                if (info.frame_bytes <= 0) {
                    if (left <= 0) break;
                    at = have;   // nada reconocible en 16 KB: seguir más adelante
                    continue;
                }
                at += (size_t)info.frame_bytes;
                if (n > 0) enc_push(e, pcm, (size_t)n, info.channels, info.hz);
            } else {
                const u8* p = in + at;
                size_t len = ((size_t)(p[3] & 3) << 11) | ((size_t)p[4] << 3) | (p[5] >> 5);
                if (p[0] != 0xFF || (p[1] & 0xF6) != 0xF0 || len < 7) { at++; continue; }
                if (len > have - at) break;
                unsigned char* q = in + at;
                int rest = (int)len;
                at += len;
                if (AACDecode(dec, &q, &rest, pcm) != 0) continue;
                AACFrameInfo fi;
                AACGetLastFrameInfo(dec, &fi);
                if (fi.nChans >= 1 && fi.nChans <= 2 && fi.outputSamps > 0)
                    enc_push(e, pcm, (size_t)(fi.outputSamps / fi.nChans), fi.nChans, fi.sampRateOut);
            }
            if (++turn % 8 == 0) breathe();
        }
    }
    if (dec) AACFreeDecoder(dec);
    free(mp3);
    free(pcm);
    free(in);
    fclose(f);
}

static void decode_flac(Encoder* e, const char* path, int i) {
    drflac* fl = drflac_open_file(path, NULL);
    if (!fl) return;
    int16_t* pcm = malloc(2048 * 8 * sizeof(int16_t));
    int turn = 0;
    u64 done = 0;
    while (pcm && !s_stop && !enc_done(e)) {
        size_t n = (size_t)drflac_read_pcm_frames_s16(fl, 2048, pcm);
        if (!n) break;
        enc_push(e, pcm, n, fl->channels, (int)fl->sampleRate);
        done += n;
        if (++turn % 4 == 0) {
            if (fl->totalPCMFrameCount) set_progress(i, (float)done / (float)fl->totalPCMFrameCount);
            breathe();
        }
    }
    free(pcm);
    drflac_close(fl);
}

// 1 lista, 0 no se pudo leer, -1 no se pudo escribir (o se pidió parar)
static int convert_song(int i, const char* dest) {
    static Encoder e;
    char tmp[96];
    snprintf(tmp, sizeof(tmp), "%s/%03d.tmp", DIR_NEW, i + 1);
    memset(&e, 0, sizeof(e));
    e.out = malloc(OUT_BYTES);
    if (!e.out) return -1;
    e.f = fopen(tmp, "wb");
    if (!e.f) { free(e.out); return -1; }
    setvbuf(e.f, NULL, _IONBF, 0);   // ya se junta en `out`
    u8 h[HEADER_BYTES] = { 0 };
    if (fwrite(h, 1, sizeof(h), e.f) != sizeof(h)) e.failed = true;

    u64 t0 = osGetTime();
    const char* path = s_songs[i].path;
    if (ends_with(path, ".flac")) decode_flac(&e, path, i);
    else decode_stream(&e, path, i, ends_with(path, ".aac"));
    if (e.rate && !s_stop) enc_block(&e);
    enc_flush(&e);

    // La cabecera con los tamaños se escribe al final; hasta el rename, el archivo no cuenta
    if (e.rate) enc_header(&e, h);
    if (fseek(e.f, 0, SEEK_SET) != 0 || fwrite(h, 1, sizeof(h), e.f) != sizeof(h)) e.failed = true;
    if (fclose(e.f) != 0) e.failed = true;
    free(e.out);
    int res = s_stop || e.failed ? -1 : (e.frames > 0 ? 1 : 0);
    if (res == 1) {
        remove(dest);
        if (rename(tmp, dest) != 0) res = -1;
    }
    if (res != 1) remove(tmp);
    u32 ms = (u32)(osGetTime() - t0);
    dlog("bgconv: %d/%d res=%d %d Hz %d ch, %lu s de audio en %lu ms", i + 1, s_count, res, e.rate, e.ch,
         (unsigned long)(e.rate ? e.frames / (u32)e.rate : 0), (unsigned long)ms);
    return res;
}

// --- Hilo ---------------------------------------------------------------------

static bool enough_space(void) {
    u64 need = SPACE_MARGIN;
    char dest[400];
    for (int i = 0; i < s_count && !s_stop; i++) {
        song_file(dest, sizeof(dest), i);
        if (!exists(dest)) need += (u64)local_estimate_duration_ms(s_songs[i].path) * 49;   // 48 kHz estéreo
    }
    FS_ArchiveResource r;
    if (R_FAILED(FSUSER_GetSdmcArchiveResource(&r))) return true;
    u64 have = (u64)r.freeClusters * r.clusterSize;
    dlog("bgconv: espacio %llu MB, hacen falta hasta %llu MB", have >> 20, need >> 20);
    return have >= need;
}

static BgConvState run(void) {
    mkdir(DIR_BASE, 0777);
    if (exists(DIR_NEW) && !list_load(false)) wipe_dir(DIR_NEW);   // era otra lista
    mkdir(DIR_NEW, 0777);
    remove(READY_FILE);
    if (!exists(LIST_FILE) && !list_save()) return BGCONV_WRITE_ERROR;
    if (!enough_space()) return BGCONV_NO_SPACE;

    int ok = 0;
    bool counting = true;
    char dest[400];
    for (int i = 0; i < s_count; i++) {
        if (s_stop) return BGCONV_CANCELLED;
        lock();
        snprintf(s_st.title, sizeof(s_st.title), "%s", s_songs[i].title);
        unlock();
        song_file(dest, sizeof(dest), i);
        if (exists(dest)) {
            // Ya estaba de una sesión anterior: no cuenta para estimar el tiempo
            if (counting) s_done_before = (float)(i + 1) / (float)s_count;
            ok++;
            set_progress(i, 1.0f);
            continue;
        }
        if (counting) { counting = false; s_t0 = osGetTime(); }
        set_progress(i, 0.0f);
        int r = convert_song(i, dest);
        if (s_stop) return BGCONV_CANCELLED;
        if (r < 0) return BGCONV_WRITE_ERROR;
        if (r == 0) { lock(); s_st.failed++; unlock(); }
        else ok++;
    }
    if (!ok) return BGCONV_NONE_OK;

    lock();
    s_st.state = BGCONV_INSTALLING;
    s_st.fraction = 1.0f;
    unlock();
    FILE* f = fopen(READY_FILE, "wb");
    if (!f) return BGCONV_WRITE_ERROR;
    bool wrote = fputs("ok\n", f) >= 0;
    if (fclose(f) != 0 || !wrote) return BGCONV_WRITE_ERROR;
    // El módulo tiene abierta una canción de la lista anterior
    if (!bg_stop()) return BGCONV_MODULE_BUSY;
    return install_new() ? BGCONV_DONE : BGCONV_WRITE_ERROR;
}

static void worker(void* arg) {
    (void)arg;
    BgConvState r = run();
    // Cancelado o sin remedio: no dejar basura ocupando la SD
    if ((r == BGCONV_CANCELLED && s_wipe) || r == BGCONV_NO_SPACE || r == BGCONV_NONE_OK) wipe_dir(DIR_NEW);
    dlog("bgconv: fin %d, fallidas %d", (int)r, s_st.failed);
    lock();
    s_st.state = r;
    unlock();
    s_finished = true;
}

void bgconv_list_clear(void) {
    if (s_thread) return;
    free(s_songs);
    s_songs = NULL;
    s_count = 0;
}

bool bgconv_list_add(const char* path, const char* title) {
    if (s_thread || s_count >= BGCONV_MAX) return false;
    if (!s_songs && !(s_songs = calloc(BGCONV_MAX, sizeof(Song)))) return false;
    Song* s = &s_songs[s_count++];
    snprintf(s->path, sizeof(s->path), "%s", path);
    snprintf(s->title, sizeof(s->title), "%s", title);
    // Van en un archivo de una línea por dato
    for (char* p = s->title; *p; p++) if (*p == '\n' || *p == '\r') *p = ' ';
    return true;
}

bool bgconv_start(void) {
    if (s_thread || !s_count) return false;
    lock();
    memset(&s_st, 0, sizeof(s_st));
    s_st.state = BGCONV_WORKING;
    s_st.total = s_count;
    s_st.eta_s = -1;
    unlock();
    s_stop = s_wipe = s_finished = false;
    s_done_before = 0;
    s_t0 = osGetTime();
    // La prioridad más baja: la interfaz y el audio siempre pasan antes
    s_thread = threadCreate(worker, NULL, 64 * 1024, 0x3F, -2, false);
    if (!s_thread) s_st.state = BGCONV_IDLE;
    return s_thread != NULL;
}

bool bgconv_busy(void) { return s_thread != NULL; }

void bgconv_get_status(BgConvStatus* out) {
    lock();
    *out = s_st;
    unlock();
}

bool bgconv_take_result(BgConvStatus* out) {
    if (!s_thread || !s_finished) return false;
    threadJoin(s_thread, U64_MAX);
    threadFree(s_thread);
    s_thread = NULL;
    bgconv_get_status(out);
    bgconv_list_clear();
    return true;
}

void bgconv_cancel(void) {
    s_wipe = true;
    s_stop = true;
}

void bgconv_shutdown(void) {
    if (!s_thread) return;
    s_stop = true;
    threadJoin(s_thread, U64_MAX);
    threadFree(s_thread);
    s_thread = NULL;
}

void bgconv_recover(void) {
    if (exists(READY_FILE)) {
        // Se cortó justo al reemplazar (o el módulo seguía tocando)
        if (bg_running()) return;
        dlog("bgconv: completo el reemplazo pendiente: %d", (int)install_new());
    } else if (!exists(DIR_MUSIC) && exists(DIR_OLD)) {
        dlog("bgconv: recupero la lista anterior: %d", rename(DIR_OLD, DIR_MUSIC));
    } else if (exists(DIR_OLD)) {
        wipe_dir(DIR_OLD);
    }
}

bool bgconv_unfinished(int* done, int* total) {
    if (s_thread || exists(READY_FILE) || !exists(LIST_FILE)) return false;
    if (!list_load(true)) {
        wipe_dir(DIR_NEW);
        return false;
    }
    char dest[400];
    int n = 0;
    for (int i = 0; i < s_count; i++) {
        song_file(dest, sizeof(dest), i);
        if (exists(dest)) n++;
    }
    *done = n;
    *total = s_count;
    return true;
}

bool bgconv_resume(void) { return bgconv_start(); }

void bgconv_discard(void) {
    if (s_thread) return;
    wipe_dir(DIR_NEW);
    bgconv_list_clear();
}
