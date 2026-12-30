#include "dev.h"

#ifdef SOUND3DS_DEV

#include "debuglog.h"
#include <3ds.h>
#include <curl/curl.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define STR2(x) #x
#define STR(x) STR2(x)
#ifndef SOUND3DS_DEV_HOST
#error "Falta SOUND3DS_DEV_HOST=IP:puerto del PC que recibe los registros"
#endif

#define DIR_APP   "sdmc:/3ds/sound3ds/"
#define LOG_KEEP  6               // registros de sesiones anteriores que se guardan
#define FILE_MAX  (96 * 1024)     // de cada archivo, lo último
#define BODY_MAX  (600 * 1024)
#define REINDEX   DIR_APP "dev_reindex"

const char* dev_name(void) { return STR(SOUND3DS_DEV); }

static void log_path(int i, char* out, size_t sz) {
    if (i == 0) snprintf(out, sz, DIR_APP "debug.log");
    else snprintf(out, sz, DIR_APP "debug.%d.log", i);
}

void dev_before_log(void) {
    char a[64], b[64];
    log_path(LOG_KEEP, a, sizeof(a));
    remove(a);
    for (int i = LOG_KEEP - 1; i >= 0; i--) {
        log_path(i, a, sizeof(a));
        log_path(i + 1, b, sizeof(b));
        rename(a, b);
    }
    if (dev_reindex_set()) {
        remove(DIR_APP "library.idx");
        remove(REINDEX);
    }
}

bool dev_reindex_set(void) { return access(REINDEX, F_OK) == 0; }

void dev_reindex(void) {
    if (dev_reindex_set()) { remove(REINDEX); return; }
    FILE* f = fopen(REINDEX, "wb");
    if (f) fclose(f);
}

// --- Fluidez: cuánto dura cada cuadro, por pantalla ---

#define PLACES 8
#define SLOW   48
typedef struct {
    const char* name;
    u32 frames, over20, over34, over50, over100;
    float max;
} Place;
static Place s_place[PLACES];
static struct { float at, ms; const char* name; } s_slow[SLOW];   // los últimos de más de 50 ms
static u32 s_slow_n = 0;
static u64 s_last = 0, s_first = 0;

void dev_frame(const char* where) {
    u64 now = svcGetSystemTick();
    if (!s_first) s_first = now;
    float ms = s_last ? (float)((double)(now - s_last) / (SYSCLOCK_ARM11 / 1000.0)) : 0.0f;
    s_last = where ? now : 0;
    if (!where || ms <= 0.0f || ms > 5000.0f) return;   // más de 5 s: estuvo suspendida
    Place* p = NULL;
    for (int i = 0; i < PLACES && !p; i++)
        if (!s_place[i].name || !strcmp(s_place[i].name, where)) p = &s_place[i];
    if (!p) return;
    p->name = where;
    p->frames++;
    p->over20 += ms > 20.0f;
    p->over34 += ms > 34.0f;
    p->over50 += ms > 50.0f;
    p->over100 += ms > 100.0f;
    if (ms > p->max) p->max = ms;
    if (ms > 50.0f) {
        int k = s_slow_n++ % SLOW;
        s_slow[k].at = (float)((double)(now - s_first) / SYSCLOCK_ARM11);
        s_slow[k].ms = ms;
        s_slow[k].name = where;
    }
}

// --- Envío ---

static Thread s_thread = NULL;
static volatile bool s_done = false;
static char s_status[96] = "";
static char s_result[96] = "";
static char* s_body = NULL;
static size_t s_len = 0;

static void add(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void add(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(s_body + s_len, BODY_MAX - s_len, fmt, ap);
    va_end(ap);
    if (n > 0) s_len = s_len + (size_t)n < BODY_MAX ? s_len + (size_t)n : BODY_MAX - 1;
}

static long file_size(const char* path) {
    struct stat st;
    return stat(path, &st) == 0 ? (long)st.st_size : -1;
}

static void add_file(const char* path) {
    long size = file_size(path);
    add("\n===== %s (%ld bytes) =====\n", path, size);
    FILE* f = size > 0 ? fopen(path, "rb") : NULL;
    if (!f) return;
    long want = size > FILE_MAX ? FILE_MAX : size;
    if (want > (long)(BODY_MAX - s_len) - 1) want = (long)(BODY_MAX - s_len) - 1;
    if (want > 0) {
        fseek(f, size - want, SEEK_SET);
        s_len += fread(s_body + s_len, 1, (size_t)want, f);
    }
    fclose(f);
}

// Va en el hilo principal: los contadores de cuadros son suyos
static void add_summary(void) {
    bool isnew = false;
    APT_CheckNew3DS(&isnew);
    struct mallinfo mi = mallinfo();
    add("===== resumen =====\nprueba %s, compilada %s %s\nmodelo %s, kernel %08lX\n", dev_name(), __DATE__, __TIME__,
        isnew ? "New" : "Old", (unsigned long)osGetKernelVersion());
    add("heap usado %d KB, libre %d KB; linear libre %lu KB; app libre %lu KB\n", (int)(mi.uordblks / 1024),
        (int)(mi.fordblks / 1024), (unsigned long)(linearSpaceFree() / 1024),
        (unsigned long)(osGetMemRegionFree(MEMREGION_APPLICATION) / 1024));
    FS_ArchiveResource r;
    if (R_SUCCEEDED(FSUSER_GetSdmcArchiveResource(&r)))
        add("sd: cluster %lu, libres %llu de %llu MB\n", (unsigned long)r.clusterSize,
            (unsigned long long)r.freeClusters * r.clusterSize >> 20, (unsigned long long)r.totalClusters * r.clusterSize >> 20);
    add("library.idx %ld bytes\n\ncuadros por pantalla (ms)\n", file_size(DIR_APP "library.idx"));
    for (int i = 0; i < PLACES && s_place[i].name; i++) {
        const Place* p = &s_place[i];
        add("%-18s total %6lu  >20: %5lu  >34: %5lu  >50: %4lu  >100: %4lu  max %.0f\n", p->name, (unsigned long)p->frames,
            (unsigned long)p->over20, (unsigned long)p->over34, (unsigned long)p->over50, (unsigned long)p->over100, p->max);
    }
    add("cuadros de mas de 50 ms: %lu, los ultimos:\n", (unsigned long)s_slow_n);
    for (u32 i = s_slow_n > SLOW ? s_slow_n - SLOW : 0; i < s_slow_n; i++)
        add("  %8.1f s  %4.0f ms  %s\n", s_slow[i % SLOW].at, s_slow[i % SLOW].ms, s_slow[i % SLOW].name);
}

static size_t sink(char* p, size_t sz, size_t n, void* u) {
    (void)p; (void)u;
    return sz * n;
}

static void worker(void* arg) {
    (void)arg;
    char path[64];
    for (int i = 0; i <= LOG_KEEP; i++) {
        log_path(i, path, sizeof(path));
        add_file(path);
    }
    add_file(DIR_APP "bg.log");

    CURL* c = curl_easy_init();
    CURLcode res = CURLE_FAILED_INIT;
    long http = 0;
    if (c) {
        curl_easy_setopt(c, CURLOPT_URL, "http://" STR(SOUND3DS_DEV_HOST) "/log");
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, s_body);
        curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, (long)s_len);
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, sink);
        curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 8L);
        curl_easy_setopt(c, CURLOPT_TIMEOUT, 60L);
        curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
        res = curl_easy_perform(c);
        curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &http);
        curl_easy_cleanup(c);
    }
    if (res == CURLE_OK && http == 200)
        snprintf(s_result, sizeof(s_result), "Enviado: %lu KB", (unsigned long)((s_len + 1023) / 1024));
    else if (res == CURLE_OK) snprintf(s_result, sizeof(s_result), "El PC respondió %ld", http);
    else snprintf(s_result, sizeof(s_result), "No llegó: %s", curl_easy_strerror(res));
    dlog("dev: %s", s_result);
    s_done = true;
}

void dev_send(void) {
    if (s_thread) return;
    s_body = malloc(BODY_MAX);
    if (!s_body) { snprintf(s_status, sizeof(s_status), "Sin memoria"); return; }
    s_len = 0;
    s_done = false;
    add_summary();
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    s_thread = threadCreate(worker, NULL, 64 * 1024, prio + 1 > 0x3F ? 0x3F : prio + 1, -2, false);
    snprintf(s_status, sizeof(s_status), s_thread ? "Enviando..." : "No se pudo crear el hilo");
    if (!s_thread) { free(s_body); s_body = NULL; }
}

static void collect(void) {
    threadJoin(s_thread, U64_MAX);
    threadFree(s_thread);
    s_thread = NULL;
    free(s_body);
    s_body = NULL;
    snprintf(s_status, sizeof(s_status), "%s", s_result);
}

void dev_tick(void) { if (s_thread && s_done) collect(); }
void dev_exit(void) { if (s_thread) collect(); }
const char* dev_send_status(void) { return s_status[0] ? s_status : "a " STR(SOUND3DS_DEV_HOST); }

#endif
