#include "debuglog.h"

#include <3ds.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#define DLOG_PATH  "sdmc:/3ds/sound3ds/debug.log"
#define BUF_SZ     4096
#define QUIET_MS   1200   // al abrir no se escribe nada: compite por la SD con lo que se está cargando
#define STARTUP_MS 3000   // hasta aquí escribe el hilo: cada línea cuesta ~50 ms de SD y retrasaba el arranque

static LightLock s_lock = 1;    // el texto pendiente (1 = libre)
static LightLock s_file = 1;    // el archivo; se toma antes que s_lock
static LightEvent s_wake;
static char s_buf[BUF_SZ], s_out[BUF_SZ];
static size_t s_len = 0;
static u64 s_start;
static bool s_ready = false;
static Thread s_thread = NULL;
static volatile bool s_async = false, s_stop = false;

static void flush(void) {
    LightLock_Lock(&s_file);
    LightLock_Lock(&s_lock);
    size_t n = s_len;
    memcpy(s_out, s_buf, n);
    s_len = 0;
    LightLock_Unlock(&s_lock);
    FILE* f = n ? fopen(DLOG_PATH, "a") : NULL;
    if (f) {
        fwrite(s_out, 1, n, f);
        fclose(f);
    }
    LightLock_Unlock(&s_file);
}

static void writer(void* arg) {
    (void)arg;
    while (!s_stop && osGetTime() - s_start < QUIET_MS && s_len < BUF_SZ / 2)
        LightEvent_WaitTimeout(&s_wake, 100 * 1000000LL);
    while (!s_stop && osGetTime() - s_start < STARTUP_MS) {
        LightEvent_WaitTimeout(&s_wake, 250 * 1000000LL);
        flush();
    }
    s_async = false;   // antes de la última pasada: lo que se anote después lo escribe quien lo anota
    flush();
}

void dlog_init(void) {
    s_start = osGetTime();
    mkdir("sdmc:/3ds", 0777);
    mkdir("sdmc:/3ds/sound3ds", 0777);
    FILE* f = fopen(DLOG_PATH, "w"); // se reinicia en cada arranque
    if (!f) return;
    fclose(f);
    LightEvent_Init(&s_wake, RESET_ONESHOT);
    // Por encima del hilo principal: si este se cuelga, lo anotado igual llega a la SD
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    s_async = true;    // antes de crearlo: puede correr enseguida
    s_thread = threadCreate(writer, NULL, 8 * 1024, prio - 1, -2, false);
    if (!s_thread) s_async = false;
    s_ready = true;
}

void dlog(const char* fmt, ...) {
    if (!s_ready) return;
    for (int tries = 0; tries < 2; tries++) {
        LightLock_Lock(&s_lock);
        size_t room = BUF_SZ - s_len;
        int n = snprintf(s_buf + s_len, room, "[%7.2f] ", (double)(osGetTime() - s_start) / 1000.0);
        if (n > 0 && (size_t)n < room) {
            va_list ap;
            va_start(ap, fmt);
            int m = vsnprintf(s_buf + s_len + n, room - n, fmt, ap);
            va_end(ap);
            n = m < 0 ? -1 : n + m;
        }
        // Una línea que no cabe ni con todo el espacio libre se corta
        if (n >= 0 && (size_t)n + 1 >= room && s_len == 0) n = (int)room - 2;
        bool fits = n >= 0 && (size_t)n + 1 < room;
        if (fits) {
            s_len += (size_t)n;
            s_buf[s_len++] = '\n';
        }
        LightLock_Unlock(&s_lock);
        if (fits) break;
        flush();
    }
    if (s_async) LightEvent_Signal(&s_wake);
    else flush();
}

void dlog_exit(void) {
    if (!s_ready) return;
    s_stop = true;
    if (s_thread) {
        LightEvent_Signal(&s_wake);
        threadJoin(s_thread, U64_MAX);
        threadFree(s_thread);
        s_thread = NULL;
    }
    flush();
}
