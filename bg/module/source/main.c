// Sound3DS BG: módulo de sistema que sigue tocando música mientras corre otro juego o
// el menú HOME. Prueba de concepto.
//
// Luma3DS lo carga desde sdmc:/luma/sysmodules/000401300053D502.cxi cuando Sound3DS lo
// lanza por pm:app. No decodifica nada: lee WAV (IMA ADPCM o PCM de 16 bits) de
// sdmc:/3ds/sound3ds/bg/store/ y se lo entrega a CSND, que mezcla por hardware encima del
// audio del juego (el juego usa el DSP). Controles: SELECT + A pausa, X siguiente,
// Y anterior, B salir. Deja un registro en sdmc:/3ds/sound3ds/bg.log.

#include <3ds.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "wavread.h"

#define BG_DIR      "sdmc:/3ds/sound3ds/bg"
#define BG_STORE    BG_DIR "/store"       // canciones convertidas
#define BG_QUEUE    BG_DIR "/queue.txt"   // cuáles tocar y en qué orden
#define BG_RELOAD   BG_DIR "/reload"      // lo crea Sound3DS al cambiar la lista
#define BG_LOG      "sdmc:/3ds/sound3ds/bg.log"
#define BG_SERVICE  "s3ds:bg"
#define BG_ACTIVE   BG_DIR "/active"      // lo crea Sound3DS al activar; sin él, no se toca nada
#define BG_STATE    BG_DIR "/state.txt"   // canción y posición, para retomar tras un reinicio
#define BG_GAMES    BG_DIR "/games.txt"   // títulos con exheader.bin puesto por Sound3DS
#define EARLY_EXIT_MS 10000
#define STATE_SAVE_MS 10000
// El módulo también arranca con el menú HOME en cada inicio de la consola. Solo retoma si
// el estado es reciente (reinicio por un juego de memoria extendida); si es viejo, fue un
// apagado normal y no debe ponerse a tocar solo.
#define RESUME_MAX_MS 120000

#define HEAP_SIZE     0x40000          // newlib (stdio, listas): 256 KB
#define RING_FRAMES   65536            // ~2 s a 32 kHz por canal
#define GUARD_FRAMES  1024             // margen detrás del cursor de reproducción
#define CHUNK_FRAMES  4096
#define MAX_TRACKS    200
#define TICK_MS       20
#define TICK_FAST_MS  5
#define INFO_SETTLE_MS 15
#define PREFILL_FRAMES 16384           // lo que se carga antes de arrancar (~0,5 s): el resto, de a poco
#define FILL_PER_TICK  4096            // tope de lectura por vuelta, para no acaparar la SD
#define RESYNC_MIN_MS  1500            // no resincronizar más seguido que esto

// --- Arranque sin lo que no hay en un módulo (APT, GSP...) -------------------

extern char* fake_heap_start;
extern char* fake_heap_end;
u32 __ctru_heap, __ctru_heap_size, __ctru_linear_heap, __ctru_linear_heap_size;

void __system_allocateHeaps(void) {
    u32 tmp = 0;
    __ctru_heap_size = HEAP_SIZE;
    __ctru_heap = 0x08000000;
    svcControlMemory(&tmp, __ctru_heap, 0, __ctru_heap_size, MEMOP_ALLOC, MEMPERM_READ | MEMPERM_WRITE);
    fake_heap_start = (char*)__ctru_heap;
    fake_heap_end = fake_heap_start + __ctru_heap_size;
    // csndInit y hidInit mapean memoria compartida aquí
    mappableInit(OS_MAP_AREA_BEGIN, OS_MAP_AREA_END);
}

void __appInit(void) {
    srvInit();
    fsInit();
    archiveMountSdmc();
}

void __appExit(void) {
    archiveUnmountAll();
    fsExit();
    srvExit();
}

// --- Registro -----------------------------------------------------------------

static void blog(const char* fmt, ...) {
    FILE* f = fopen(BG_LOG, "a");
    if (!f) return;
    fprintf(f, "[%10.2f] ", (double)(osGetTime() % 100000000ULL) / 1000.0);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}

// --- Lista de canciones -------------------------------------------------------

static char s_tracks[MAX_TRACKS][128];
static int s_track_count = 0;
static int s_track = 0;

// La lista elegida en Sound3DS (source/bgstore.c); sin ella no suena nada
static void scan_tracks(void) {
    s_track_count = 0;
    bool complete = false;
    FILE* f = fopen(BG_QUEUE, "r");
    if (f) {
        char line[128];
        if (fgets(line, sizeof(line), f) && strncmp(line, "S3BGQUEUE1", 10) == 0)
            while (fgets(line, sizeof(line), f)) {
                line[strcspn(line, "\r\n")] = 0;
                if (strcmp(line, "END") == 0) { complete = true; break; }
                if (line[0] && s_track_count < MAX_TRACKS)
                    snprintf(s_tracks[s_track_count++], sizeof(s_tracks[0]), "%s", line);
            }
        fclose(f);
    }
    if (!complete) s_track_count = 0;   // se cortó al guardarla
}

static bool open_track(const char* name) {
    char path[224];
    snprintf(path, sizeof(path), "%s/%s", BG_STORE, name);
    return wav_open(path);
}

// --- CSND: anillo PCM por canal, en bucle -------------------------------------

static s16* s_ring[2];
static u32 s_ring_pa[2];
static int s_chn[2] = { -1, -1 };
static u32 s_timer = 0;
static bool s_running = false;
static u64 s_start_tick = 0;
static u64 s_written = 0;       // cuadros puestos en el anillo desde que arrancó
static u32 s_base_frame = 0;    // cuadro del archivo que corresponde a written = 0
static bool s_eof = false;
static s16 s_chunk[CHUNK_FRAMES * 2];

// NUNCA csndExecCmds(true), CSND_UpdateInfo(true) ni csndIsPlaying: esperan con un bucle
// vacío a que el módulo csnd marque el comando. Los dos corren en el núcleo 1 y este tiene
// más prioridad, así que si csnd aún no terminó, el bucle no lo deja correr y se cuelga la
// consola. Aquí se envían sin esperar y el estado se lee en una vuelta posterior.
static bool chn_active(int c) { return csndGetChnInfo((u32)c)->active != 0; }

static void refresh_info_blocking(void) {
    CSND_UpdateInfo(false);
    svcSleepThread(20 * 1000000LL);   // cede el núcleo para que csnd lo procese
}

static u64 played_frames(void) {
    if (!s_running) return 0;
    return (svcGetSystemTick() - s_start_tick) / (4ULL * s_timer);
}

static void stop_channels(void) {
    // Primero sin volumen: si el canal siguiera andando, repetiría el anillo (~1,4 s) o,
    // con el módulo ya cerrado, memoria que pasó a ser de otro programa. Que no se oiga.
    CSND_SetVol((u32)s_chn[0], 0, 0);
    CSND_SetVol((u32)s_chn[1], 0, 0);
    // SetPlayStateR detiene y limpia el canal. SetPlayState(0) solo lo pausa: queda
    // cargado, y alguien más podía reanudarlo después de cerrar el módulo.
    CSND_SetPlayStateR((u32)s_chn[0], 0);
    CSND_SetPlayStateR((u32)s_chn[1], 0);
    csndExecCmds(false);
    s_running = false;
}

static void silence_ring(void) {
    memset(s_ring[0], 0, 2 * RING_FRAMES * sizeof(s16));
    svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)s_ring[0], 2 * RING_FRAMES * sizeof(s16));
}

// Llena el anillo hasta `target` cuadros (o hasta que se acabe el archivo, con silencio)
static void fill_until(u64 target) {
    while (s_written < target) {
        size_t idx = (size_t)(s_written % RING_FRAMES);
        size_t n = (size_t)(target - s_written);
        if (n > CHUNK_FRAMES) n = CHUNK_FRAMES;
        if (n > RING_FRAMES - idx) n = RING_FRAMES - idx;
        size_t got = 0;
        if (!s_eof) {
            got = wav_read(s_chunk, n);
            if (got < n) s_eof = true;
        }
        for (size_t i = 0; i < got; i++) {
            s_ring[0][idx + i] = s_chunk[i * g_wav.channels];
            s_ring[1][idx + i] = s_chunk[i * g_wav.channels + (g_wav.channels - 1)];
        }
        if (got < n) {
            // Fin del archivo: silencio detrás, y no contar esos cuadros como audio
            memset(s_ring[0] + idx + got, 0, (n - got) * sizeof(s16));
            memset(s_ring[1] + idx + got, 0, (n - got) * sizeof(s16));
        }
        svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)(s_ring[0] + idx), n * sizeof(s16));
        svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)(s_ring[1] + idx), n * sizeof(s16));
        s_written += n;
        if (got < n) break;
    }
}

// Pone a sonar los dos canales desde el cuadro `at` del anillo. El primer bloque va de
// ahí al final del anillo y el segundo (el que se repite) es el anillo completo.
static u64 s_launched_at = 0;
static bool s_info_asked = false;

static void launch_channels(u32 at) {
    at &= ~15u;
    u32 flags = SOUND_FORMAT_16BIT | SOUND_REPEAT | SOUND_ENABLE | (s_timer << 16);
    u32 bytes = RING_FRAMES * sizeof(s16), skip = at * sizeof(s16);
    for (int c = 0; c < 2; c++) {
        u32 vol = CSND_VOL(1.0f, c ? 1.0f : -1.0f);
        CSND_SetChnRegs(flags | SOUND_CHANNEL(s_chn[c]), s_ring_pa[c] + skip, s_ring_pa[c], bytes - skip, vol, vol);
        if (skip) CSND_SetBlock((u32)s_chn[c], 1, s_ring_pa[c], bytes);
    }
    csndExecCmds(false);
    s_launched_at = osGetTime();
    s_info_asked = false;
}

static void start_channels(void) {
    s_timer = CSND_TIMER(g_wav.rate);
    if (s_timer < 0x42) s_timer = 0x42;
    if (s_timer > 0xFFFF) s_timer = 0xFFFF;
    s_written = 0;
    s_eof = false;
    s_base_frame = g_wav.pos;
    // Silencio en lo que aún no se carga: si el hilo se atrasa no suena audio viejo
    silence_ring();
    fill_until(PREFILL_FRAMES);
    launch_channels(0);
    s_start_tick = svcGetSystemTick();
    s_running = true;
}

// Cuadro del archivo que se está oyendo ahora
static u32 current_frame(void) {
    u64 p = played_frames();
    if (p > s_written) p = s_written;
    u64 f = s_base_frame + p;
    return f > g_wav.frames ? g_wav.frames : (u32)f;
}

// --- Reproductor ----------------------------------------------------------------

static bool s_paused = false;
static int s_stop_checks = 0;   // en pausa: veces que se revisó que los canales pararan
static u32 s_resyncs = 0, s_max_gap_ms = 0;

static bool play_track(int i) {
    if (s_track_count <= 0) return false;
    if (s_running) stop_channels();
    // Si un archivo no sirve, probar con los siguientes (una vuelta como mucho)
    for (int tries = 0; tries < s_track_count; tries++) {
        s_track = ((i + tries) % s_track_count + s_track_count) % s_track_count;
        if (open_track(s_tracks[s_track])) {
            blog("suena %d/%d: %s (%lu Hz, %lu canales, %lu s)", s_track + 1, s_track_count, s_tracks[s_track],
                 (unsigned long)g_wav.rate, (unsigned long)g_wav.channels, (unsigned long)(g_wav.frames / g_wav.rate));
            s_paused = false;
            start_channels();
            return true;
        }
        blog("no sirve: %s", s_tracks[s_track]);
    }
    return false;
}

// Guarda qué suena y dónde: los juegos de memoria extendida reinician la consola y el
// módulo vuelve a arrancar con ellos
static void state_save(void) {
    if (!wav_is_open() || s_track_count <= 0) return;
    FILE* f = fopen(BG_STATE, "w");
    if (!f) return;
    fprintf(f, "%lu %d %llu\n%s\n", (unsigned long)(s_running ? current_frame() : g_wav.pos), (int)s_paused,
            (unsigned long long)osGetTime(), s_tracks[s_track]);
    fclose(f);
}

static void set_paused(bool pause);

// Retoma lo guardado. false si no había nada (o la canción ya no está)
static bool state_resume(void) {
    FILE* f = fopen(BG_STATE, "r");
    if (!f) return false;
    unsigned long frame = 0;
    int paused = 0;
    unsigned long long saved_at = 0;
    char name[128] = "";
    bool ok = fscanf(f, "%lu %d %llu\n", &frame, &paused, &saved_at) == 3 && fgets(name, sizeof(name), f);
    fclose(f);
    if (!ok) return false;
    name[strcspn(name, "\r\n")] = 0;
    for (int i = 0; i < s_track_count; i++) {
        if (strcmp(s_tracks[i], name) != 0) continue;
        s_track = i;
        if (!open_track(s_tracks[i])) return false;
        wav_seek((u32)frame);
        blog("retoma %s en el cuadro %lu%s", name, frame, paused ? " (en pausa)" : "");
        s_paused = paused != 0;
        if (!s_paused) start_channels();
        return true;
    }
    return false;
}

static void set_paused(bool pause) {
    if (pause == s_paused || !wav_is_open()) return;
    if (pause) {
        u32 at = current_frame();
        stop_channels();
        silence_ring();
        s_stop_checks = 0;
        s_launched_at = osGetTime();
        s_info_asked = false;
        wav_seek(at);
    } else {
        start_channels();
    }
    s_paused = pause;
    blog(pause ? "pausa" : "sigue");
    state_save();
}

// El hilo estuvo sin correr (juego cargando, consola dormida): el anillo dio la vuelta
// con audio viejo. Retoma desde donde se iba.
static u64 s_last_resync = 0;

static void resync(void) {
    u64 now = osGetTime();
    if (now - s_last_resync < RESYNC_MIN_MS) return;
    s_last_resync = now;
    u32 at = current_frame();
    stop_channels();
    wav_seek(at);
    start_channels();
    s_resyncs++;
}

// Dentro de Smash algo detiene los canales (cualquiera que se use) una y otra vez. El
// audio sigue en el anillo y el reloj sigue corriendo: basta con relanzarlos en el punto
// que toca, sin leer la SD ni tocar la memoria.
static u32 s_revived = 0;                               // en total
static u32 s_life_n = 0, s_life_min = 0, s_life_max = 0, s_life_sum = 0;   // desde el último informe (ms)
static u64 s_alive_since = 0, s_last_stop = 0;

// En pausa: comprobar que de verdad se detuvieron y, si no, insistir (unas pocas veces)
static void check_stopped(void) {
    if (!s_paused || s_stop_checks >= 10 || osGetTime() - s_launched_at < 100) return;
    s_launched_at = osGetTime();
    if (s_info_asked) {
        bool a = chn_active(s_chn[0]), b = chn_active(s_chn[1]);
        if (!a && !b) {
            blog("en pausa: canales detenidos (revision %d)", s_stop_checks + 1);
            s_stop_checks = 10;
            return;
        }
        s_stop_checks++;
        blog("en pausa: canales aun activos (%d,%d), intento %d", (int)a, (int)b, s_stop_checks);
        stop_channels();
    }
    CSND_UpdateInfo(false);
    s_info_asked = true;
}

static void check_channels(void) {
    if (!s_running) { s_alive_since = 0; check_stopped(); return; }
    u64 now = osGetTime();
    if (!s_alive_since) s_alive_since = now;
    // Se lee lo pedido en la vuelta anterior. Tras lanzar los canales, esperar un poco: lo
    // que haya en memoria todavía es de antes.
    bool fresh = s_info_asked && now - s_launched_at >= INFO_SETTLE_MS;
    bool a = chn_active(s_chn[0]), b = chn_active(s_chn[1]);
    CSND_UpdateInfo(false);
    s_info_asked = true;
    if (!fresh || (a && b)) return;
    launch_channels((u32)(played_frames() % RING_FRAMES));
    // Cuánto alcanzó a sonar desde el lanzamiento anterior: dice cada cuánto los detienen
    u32 life = (u32)(now - s_alive_since);
    if (!s_life_n || life < s_life_min) s_life_min = life;
    if (life > s_life_max) s_life_max = life;
    s_life_sum += life;
    s_life_n++;
    s_revived++;
    s_alive_since = s_last_stop = now;
    if (s_revived <= 8) blog("canales detenidos (%d,%d) tras %lu ms: relanzo", (int)a, (int)b, (unsigned long)life);
}

static void service_audio(void) {
    if (!s_running) return;
    u64 played = played_frames();
    if (s_eof && played >= s_written) {
        play_track(s_track + 1);
        return;
    }
    if (s_eof) return;
    if (played + GUARD_FRAMES >= s_written) {
        // La reproducción alcanzó a lo cargado (hilo sin correr, SD lenta, consola dormida):
        // lo que se escribiera ahora quedaría detrás del cursor. Retomar desde ahí.
        resync();
        return;
    }
    // De a poco: una vuelta nunca lee más que FILL_PER_TICK cuadros
    u64 target = played + RING_FRAMES - GUARD_FRAMES;
    if (target > s_written + FILL_PER_TICK) target = s_written + FILL_PER_TICK;
    fill_until(target);
}

// Quita los exheader.bin que puso Sound3DS (menú HOME y juegos; ver source/bg.c): solo
// deben existir mientras el segundo plano está activo. Sound3DS los vuelve a poner al
// iniciarlo. Solo se tocan los anotados en games.txt.
static void remove_patches(void) {
    FILE* f = fopen(BG_GAMES, "r");
    if (!f) return;
    char line[32], path[80];
    int removed = 0, failed = 0;
    while (fgets(line, sizeof(line), f)) {
        unsigned long long tid = strtoull(line, NULL, 16);
        if (!tid) continue;
        snprintf(path, sizeof(path), "sdmc:/luma/titles/%016llX/exheader.bin", tid);
        FILE* e = fopen(path, "rb");
        if (!e) continue;
        fclose(e);
        if (remove(path) == 0) removed++;
        else failed++;
    }
    fclose(f);
    if (!failed) remove(BG_GAMES);   // si alguno falló, la lista sirve para reintentar
    blog("parches quitados: %d, fallidos: %d", removed, failed);
}

static bool active_exists(void) {
    FILE* f = fopen(BG_ACTIVE, "r");
    if (!f) return false;
    fclose(f);
    return true;
}

// No cerrarse apenas arranca: el pm de Luma pone en marcha el módulo y recién después
// anota sus dependencias (launch.c, loadWithDependencies). Si el proceso termina en ese
// intervalo, pm escribe en un registro ya liberado y descuadra las cuentas de uso.
// Devuelve true si mientras tanto el usuario activó el segundo plano.
static bool idle_before_exit(void) {
    for (int i = 0; i < EARLY_EXIT_MS / 250; i++) {
        svcSleepThread(250 * 1000000LL);
        if (active_exists()) return true;
    }
    return false;
}

int main(void) {
    // El registro se conserva entre arranques (para ver qué pasó al abrir un juego); si
    // creció mucho, se empieza de nuevo
    FILE* lf = fopen(BG_LOG, "rb");
    if (lf) {
        fseek(lf, 0, SEEK_END);
        long size = ftell(lf);
        fclose(lf);
        if (size > 48 * 1024) remove(BG_LOG);
    }
    // Arrancó solo junto con un juego preparado, pero el usuario no activó el segundo plano
    if (!active_exists()) {
        blog("Sound3DS BG: arranque sin 'active', salgo en %d s", EARLY_EXIT_MS / 1000);
        remove_patches();
        if (!idle_before_exit()) return 0;
    }

    // Estado viejo: la consola se apagó con el segundo plano activo. No tocar solo.
    // El estado lo guarda el módulo; si aún no hay, vale la hora que la app deja en 'active'
    // (si el módulo se colgó antes de guardar, no debe volver a arrancar al encender).
    {
        unsigned long fr = 0;
        int pa = 0;
        unsigned long long at = 0;
        bool have = false;
        FILE* f = fopen(BG_STATE, "r");
        if (f) {
            have = fscanf(f, "%lu %d %llu", &fr, &pa, &at) == 3;
            fclose(f);
        } else if ((f = fopen(BG_ACTIVE, "r"))) {
            have = fscanf(f, "%llu", &at) == 1;
            fclose(f);
        }
        u64 now = osGetTime();
        if (!have || now < at || now - at > RESUME_MAX_MS) {
            blog("Sound3DS BG: arranque en frio, me desactivo");
            remove(BG_STATE);
            remove(BG_ACTIVE);
            remove_patches();
            if (!idle_before_exit()) return 0;
        }
    }

    blog("---- Sound3DS BG: inicio ----");

    // Una sola copia a la vez: el servicio sirve de testigo (y Sound3DS lo consulta)
    Handle svc = 0;
    Result rc = srvRegisterService(&svc, BG_SERVICE, 1);
    blog("servicio %s: 0x%08lX", BG_SERVICE, (unsigned long)rc);

    Handle notif = 0;
    srvEnableNotification(&notif);

    // Memoria lineal (contigua) para lo que lee CSND por dirección física
    u32 lin = 0;
    rc = svcControlMemory(&lin, 0, 0, 2 * RING_FRAMES * sizeof(s16), MEMOP_ALLOC_LINEAR, MEMPERM_READ | MEMPERM_WRITE);
    blog("memoria lineal: 0x%08lX en 0x%08lX", (unsigned long)rc, (unsigned long)lin);
    if (R_FAILED(rc)) return 1;
    s_ring[0] = (s16*)lin;
    s_ring[1] = s_ring[0] + RING_FRAMES;
    s_ring_pa[0] = osConvertVirtToPhys(s_ring[0]);
    s_ring_pa[1] = osConvertVirtToPhys(s_ring[1]);
    blog("fisica: 0x%08lX", (unsigned long)s_ring_pa[0]);
    if (!s_ring_pa[0]) return 1;

    rc = csndInit();
    blog("csndInit: 0x%08lX canales=0x%08lX", (unsigned long)rc, (unsigned long)csndChannels);
    if (R_FAILED(rc)) return 1;
    // Los dos canales más altos: dentro de Smash algo detenía los canales 8 y 9 una y otra
    // vez (los juegos que usan CSND suelen ocupar los primeros)
    int found = 0;
    for (int c = CSND_NUM_CHANNELS - 1; c >= 8 && found < 2; c--)
        if (csndChannels & BIT(c)) s_chn[found++] = c;
    blog("canales elegidos: %d y %d", s_chn[0], s_chn[1]);
    if (found < 2) {
        blog("sin canales libres");
        csndExit();
        return 1;
    }

    rc = hidInit();
    blog("hidInit: 0x%08lX", (unsigned long)rc);
    bool have_hid = R_SUCCEEDED(rc);

    scan_tracks();
    blog("canciones: %d", s_track_count);
    if (!state_resume() && !play_track(0)) blog("nada que tocar en %s", BG_QUEUE);

    u64 last = osGetTime(), last_report = last, last_state = last, last_active = last;
    bool user_quit = false;
    u32 prev_keys = 0;
    bool quit = false;
    while (!quit) {
        // Si los están deteniendo, mirar más seguido para que el corte sea corto
        svcSleepThread((osGetTime() - s_last_stop < 3000 ? TICK_FAST_MS : TICK_MS) * 1000000LL);

        // Aviso de apagado del sistema
        if (notif && svcWaitSynchronization(notif, 0) == 0) {
            u32 id = 0;
            if (R_SUCCEEDED(srvReceiveNotification(&id)) && id == 0x100) quit = true;
        }

        // Cuánto tardó la vuelta anterior completa (solo para el registro)
        u64 now = osGetTime();
        u32 gap = (u32)(now - last);
        last = now;
        if (gap > s_max_gap_ms) s_max_gap_ms = gap;

        // Sound3DS lo detiene borrando el archivo de señal
        if (now - last_active >= 2000) {
            last_active = now;
            FILE* af = fopen(BG_ACTIVE, "r");
            if (af) fclose(af);
            else quit = user_quit = true;
            if (!quit && (af = fopen(BG_RELOAD, "r"))) {
                fclose(af);
                remove(BG_RELOAD);
                scan_tracks();
                blog("lista nueva: %d canciones", s_track_count);
                play_track(0);
            }
        }

        if (have_hid) {
            hidScanInput();
            u32 held = hidKeysHeld();
            u32 combo = (held & KEY_SELECT) ? (held & (KEY_A | KEY_B | KEY_X | KEY_Y)) : 0;
            u32 down = combo & ~prev_keys;
            prev_keys = combo;
            if (down & KEY_A) set_paused(!s_paused);
            else if (down & KEY_X) play_track(s_track + 1);
            else if (down & KEY_Y) play_track(s_track - 1);
            else if (down & KEY_B) quit = user_quit = true;
        }

        check_channels();
        service_audio();

        if (s_running && now - last_state >= STATE_SAVE_MS) {
            state_save();
            last_state = now;
        }

        if (now - last_report >= 20000) {
            // Qué canales de CSND están sonando (los nuestros y los de cualquier otro)
            u32 mask = 0;
            for (int c = 0; c < CSND_NUM_CHANNELS; c++)
                if ((csndChannels & BIT(c)) && chn_active(c)) mask |= BIT(c);
            blog("estado: pista %d cuadro %lu resinc=%lu hueco_max=%lu ms activos=%08lX", s_track + 1,
                 (unsigned long)current_frame(), (unsigned long)s_resyncs, (unsigned long)s_max_gap_ms, (unsigned long)mask);
            if (s_life_n)
                blog("detenidos %lu veces; duraron min=%lu media=%lu max=%lu ms", (unsigned long)s_life_n,
                     (unsigned long)s_life_min, (unsigned long)(s_life_sum / s_life_n), (unsigned long)s_life_max);
            s_life_n = s_life_min = s_life_max = s_life_sum = 0;
            s_max_gap_ms = 0;
            last_report = now;
        }
    }

    if (user_quit) {
        // Salida pedida: la próxima vez se empieza de cero y no se arranca solo
        remove(BG_STATE);
        remove(BG_ACTIVE);
        remove_patches();
    } else {
        state_save();
    }
    // Parar siempre (aunque el módulo crea que no suena) y dejar el anillo en silencio:
    // una vez quedó un trozo repitiéndose después de cerrar. Se comprueba y se reintenta.
    silence_ring();
    for (int tries = 0; tries < 5; tries++) {
        stop_channels();
        svcSleepThread(40 * 1000000LL);
        refresh_info_blocking();
        bool a = chn_active(s_chn[0]), b = chn_active(s_chn[1]);
        if (!a && !b) break;
        blog("al cerrar: canales aun activos (%d,%d), intento %d", (int)a, (int)b, tries + 1);
    }
    csndExit();
    if (have_hid) hidExit();
    wav_close();
    blog("fin");
    if (svc) {
        srvUnregisterService(BG_SERVICE);
        svcCloseHandle(svc);
    }
    return 0;
}
