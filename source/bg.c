#include "bg.h"
#include "bgstore.h"
#include "debuglog.h"

#include <3ds.h>
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#define BG_TITLE_ID 0x000401300053D502ULL
#define BG_CXI_PATH "sdmc:/luma/sysmodules/000401300053D502.cxi"
#define BG_DIR      "sdmc:/3ds/sound3ds/bg"
#define BG_SERVICE  "s3ds:bg"

// Los deja scripts/build_bg.sh en data/ (bin2o). Débiles: sin ellos la app compila igual.
extern const u8 s3dsbg_cxi_bin[] __attribute__((weak));
extern const u8 s3dsbg_cxi_bin_end[] __attribute__((weak));
extern const u8 bgtest_wav_bin[] __attribute__((weak));
extern const u8 bgtest_wav_bin_end[] __attribute__((weak));
extern const u8 bgtest2_wav_bin[] __attribute__((weak));
extern const u8 bgtest2_wav_bin_end[] __attribute__((weak));

Result svcControlService(u32 op, ...);
#define SERVICEOP_STEAL_CLIENT_SESSION 0

bool bg_available(void) {
    return s3dsbg_cxi_bin != NULL && &s3dsbg_cxi_bin_end[0] > &s3dsbg_cxi_bin[0];
}

// Versión de Luma3DS por su tipo propio de svcGetSystemInfo (el emulador y otros CFW no lo tienen)
static bool is_luma(void) {
    static int cached = -1;
    if (cached < 0) {
        s64 v = 0;
        cached = R_SUCCEEDED(svcGetSystemInfo(&v, 0x10000, 0)) && v != 0;
    }
    return cached;
}

bool bg_running(void) {
    bool r = false;
    return is_luma() && R_SUCCEEDED(srvIsServiceRegistered(&r, BG_SERVICE)) && r;
}

// Escribe el archivo solo si falta o cambió (no gastar la SD en cada inicio)
static bool write_if_changed(const char* path, const u8* data, size_t len) {
    FILE* f = fopen(path, "rb");
    if (f) {
        bool same = false;
        fseek(f, 0, SEEK_END);
        if ((size_t)ftell(f) == len) {
            static u8 buf[4096];
            size_t off = 0, n;
            fseek(f, 0, SEEK_SET);
            same = true;
            while (same && off < len && (n = fread(buf, 1, sizeof(buf), f)) > 0) {
                same = memcmp(buf, data + off, n) == 0;
                off += n;
            }
            same = same && off == len;
        }
        fclose(f);
        if (same) return true;
    }
    // Se escribe aparte y se renombra: si se corta la energía, Luma nunca encuentra un
    // archivo a medias (un exheader.bin incompleto impediría abrir el menú HOME)
    char tmp[128];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    f = fopen(tmp, "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, len, f) == len;
    if (fclose(f) != 0) ok = false;
    if (ok) {
        remove(path);
        ok = rename(tmp, path) == 0;
    }
    if (!ok) remove(tmp);
    return ok;
}

static bool dir_has_wav(const char* dir) {
    DIR* d = opendir(dir);
    if (!d) return false;
    struct dirent* e;
    bool any = false;
    while (!any && (e = readdir(d))) {
        size_t n = strlen(e->d_name);
        any = n > 4 && strcasecmp(e->d_name + n - 4, ".wav") == 0;
    }
    closedir(d);
    return any;
}

// ---------------------------------------------------------------------------
// Juegos de memoria extendida (Old 3DS/2DS): al abrirlos la consola se reinicia y el
// módulo muere. Para que vuelva solo, se agrega como dependencia del juego: Luma3DS
// usa sdmc:/luma/titles/<id>/exheader.bin en vez del exheader del juego (opción
// "Enable game patching"), y el sistema lanza las dependencias junto con el juego.
// El exheader original se le pide al cargador del sistema (puerto "Loader").
// ---------------------------------------------------------------------------

#define BG_GAMES_LIST BG_DIR "/games.txt"   // juegos ya parchados (uno por línea, en hex)
#define BG_MAX_GAMES 64

static Result loader_register(Handle h, u64* prog, const FS_ProgramInfo* title, const FS_ProgramInfo* update) {
    u32* cmd = getThreadCommandBuffer();
    cmd[0] = IPC_MakeHeader(2, 8, 0);
    memcpy(&cmd[1], title, sizeof(FS_ProgramInfo));
    memcpy(&cmd[5], update, sizeof(FS_ProgramInfo));
    Result rc = svcSendSyncRequest(h);
    if (R_FAILED(rc)) return rc;
    *prog = ((u64)cmd[3] << 32) | cmd[2];
    return (Result)cmd[1];
}

static Result loader_unregister(Handle h, u64 prog) {
    u32* cmd = getThreadCommandBuffer();
    cmd[0] = IPC_MakeHeader(3, 2, 0);
    cmd[1] = (u32)prog;
    cmd[2] = (u32)(prog >> 32);
    Result rc = svcSendSyncRequest(h);
    return R_FAILED(rc) ? rc : (Result)cmd[1];
}

static Result loader_get_info(Handle h, ExHeader_Info* out, u64 prog) {
    u32* cmd = getThreadCommandBuffer();
    u32* sbuf = getThreadStaticBuffers();
    cmd[0] = IPC_MakeHeader(4, 2, 0);
    cmd[1] = (u32)prog;
    cmd[2] = (u32)(prog >> 32);
    u32 keep[2] = { sbuf[0], sbuf[1] };
    sbuf[0] = IPC_Desc_StaticBuffer(sizeof(ExHeader_Info), 0);
    sbuf[1] = (u32)out;
    Result rc = svcSendSyncRequest(h);
    sbuf[0] = keep[0];
    sbuf[1] = keep[1];
    return R_FAILED(rc) ? rc : (Result)cmd[1];
}

// Avance de lo que se está haciendo, para mostrarlo desde el hilo principal
static const char* volatile s_phase = "";
static volatile int s_step = 0, s_steps = 0;
static void phase(const char* text) { s_steps = 0; s_step = 0; s_phase = text; }

static u64 s_ours[BG_MAX_GAMES];
static int s_ours_n = 0;

static void games_load(void) {
    s_ours_n = 0;
    FILE* f = fopen(BG_GAMES_LIST, "r");
    if (!f) return;
    char line[32];
    while (s_ours_n < BG_MAX_GAMES && fgets(line, sizeof(line), f)) {
        u64 t = strtoull(line, NULL, 16);
        if (t) s_ours[s_ours_n++] = t;
    }
    fclose(f);
}

static void games_save(void) {
    FILE* f = fopen(BG_GAMES_LIST, "w");
    if (!f) return;
    for (int i = 0; i < s_ours_n; i++) fprintf(f, "%016llX\n", (unsigned long long)s_ours[i]);
    fclose(f);
}


static bool games_is_ours(u64 tid) {
    for (int i = 0; i < s_ours_n; i++)
        if (s_ours[i] == tid) return true;
    return false;
}

// Anota el título antes de escribir su parche: si se corta la energía entre las dos cosas,
// el parche queda en la lista y el módulo lo puede quitar
static bool games_note(u64 tid) {
    if (games_is_ours(tid)) return true;
    if (s_ours_n >= BG_MAX_GAMES) return false;
    s_ours[s_ours_n++] = tid;
    FILE* f = fopen(BG_GAMES_LIST, "a");
    if (!f) return false;
    bool ok = fprintf(f, "%016llX\n", (unsigned long long)tid) > 0;
    return fclose(f) == 0 && ok;
}

static void exheader_path(char* out, size_t n, u64 tid, bool file);

// Quita todos los parches anotados (el módulo también lo hace al detenerse)
static void drop_patches(void) {
    char path[80];
    games_load();
    for (int i = 0; i < s_ours_n; i++) {
        exheader_path(path, sizeof(path), s_ours[i], true);
        remove(path);
    }
}

static void exheader_path(char* out, size_t n, u64 tid, bool file) {
    snprintf(out, n, "sdmc:/luma/titles/%016llX%s", (unsigned long long)tid, file ? "/exheader.bin" : "");
}

// Solo se parchan los juegos SIN actualización instalada. Con actualización, el exheader
// de reemplazo vale para el juego base y para la actualización a la vez (Luma lo busca
// por el id del juego), y en la prueba con Smash el sistema terminó cargando el código
// base con el exheader de la actualización y se cayó al arrancar. Falta entender cómo
// decide el sistema; mientras tanto esos juegos se dejan intactos.
#define BG_PATCH_GAMES 1

int bg_last_skipped = 0;

static Result read_exheader(Handle loader, ExHeader_Info* out, u64 tid, FS_MediaType media, u64 upd_tid,
                            FS_MediaType upd_media) {
    FS_ProgramInfo title, update;
    memset(&title, 0, sizeof(title));
    memset(&update, 0, sizeof(update));
    title.programId = tid;
    title.mediaType = media;
    update.programId = upd_tid;
    update.mediaType = upd_media;
    u64 prog = 0;
    Result rc = loader_register(loader, &prog, &title, &update);
    if (R_FAILED(rc)) return rc;
    rc = loader_get_info(loader, out, prog);
    loader_unregister(loader, prog);
    return rc;
}

static void log_layout(const char* what, u64 tid, Result rc, const ExHeader_Info* e) {
    if (R_FAILED(rc)) {
        dlog("bg: %016llX %s: 0x%08lX", (unsigned long long)tid, what, (unsigned long)rc);
        return;
    }
    const ExHeader_CodeSetInfo* c = &e->sci.codeset_info;
    dlog("bg: %016llX %s: modo %d text %lX+%lX ro %lX+%lX data %lX+%lX bss %lX id %016llX", (unsigned long long)tid, what,
         (int)e->aci.local_caps.core_info.o3ds_system_mode, (unsigned long)c->text.address, (unsigned long)c->text.size,
         (unsigned long)c->rodata.address, (unsigned long)c->rodata.size, (unsigned long)c->data.address,
         (unsigned long)c->data.size, (unsigned long)c->bss_size, (unsigned long long)e->aci.local_caps.title_id);
}

// Revisa un juego y, si es de memoria extendida, deja su exheader con el módulo como
// dependencia. Devuelve 1 si es de memoria extendida, 0 si no, -1 si falló.
static int prepare_title(Handle loader, u64 tid, FS_MediaType media, bool has_update) {
    char path[80];
    exheader_path(path, sizeof(path), tid, true);
    // Los parches nuestros se quitan siempre antes de leer (si no, se leería el parche)
    bool ours = games_is_ours(tid);
    if (ours) remove(path);

    static ExHeader_Info base;
    Result rc = read_exheader(loader, &base, tid, media, tid, media);
    if (R_FAILED(rc)) {
        log_layout("base", tid, rc, &base);
        return -1;
    }
    if (base.aci.local_caps.core_info.o3ds_system_mode == SYSMODE_O3DS_PROD) return 0;

    // Diagnóstico: las formas posibles de pedir "juego + actualización"
    log_layout("base", tid, rc, &base);
    dlog("bg: %016llX actualizacion instalada=%d medio=%d", (unsigned long long)tid, (int)has_update, (int)media);
#if BG_PATCH_GAMES
    if (has_update) {
        bg_last_skipped++;
        for (int i = 0; i < s_ours_n; i++)
            if (s_ours[i] == tid) s_ours[i] = s_ours[--s_ours_n];
        return 0;
    }
    int slot = -1;
    for (int i = 0; i < 48; i++) {
        if (base.sci.dependencies[i] == BG_TITLE_ID) { slot = -2; break; }
        if (base.sci.dependencies[i] == 0 && slot < 0) slot = i;
    }
    if (slot == -1) {
        dlog("bg: %016llX sin espacio para dependencias", (unsigned long long)tid);
        return -1;
    }
    if (slot >= 0) base.sci.dependencies[slot] = BG_TITLE_ID;
    char dir[64];
    mkdir("sdmc:/luma/titles", 0777);
    exheader_path(dir, sizeof(dir), tid, false);
    mkdir(dir, 0777);
    if (!games_note(tid) || !write_if_changed(path, (const u8*)&base, sizeof(base))) {
        dlog("bg: no se pudo escribir %s", path);
        return -1;
    }
    dlog("bg: %016llX dependencia agregada (lugar %d)", (unsigned long long)tid, slot);
    return 1;
#else
    (void)has_update;
    return 0;
#endif
}

// El menú HOME arranca en cada inicio de la consola, también en el reinicio de los juegos
// de memoria extendida y al salir de ellos, y no tiene actualizaciones que confundan al
// sistema. Con el módulo como dependencia suya, vuelve solo en todos esos casos (y él
// mismo decide si toca: ver bg/module). Devuelve 1 si quedó listo, -1 si falló.
// OJO: con este parche puesto, si falta el .cxi del módulo el menú HOME no carga. Se
// recupera desmarcando "Enable game patching" en Luma (SELECT al encender).
static int prepare_home_menu(Handle loader) {
    static const u32 menu_low[7] = { 0x00008202, 0x00008F02, 0x00009802, 0x00009802, 0x0000A102, 0x0000A902, 0x0000B102 };
    u8 region = 0xFF;
    if (R_FAILED(cfguInit())) return -1;
    Result rc = CFGU_SecureInfoGetRegion(&region);
    cfguExit();
    if (R_FAILED(rc) || region > 6) {
        dlog("bg: region 0x%08lX %d", (unsigned long)rc, (int)region);
        return -1;
    }
    u64 tid = 0x0004003000000000ULL | menu_low[region];
    char path[80];
    exheader_path(path, sizeof(path), tid, true);
    bool ours = games_is_ours(tid);
    if (ours) {
        remove(path);
    } else {
        FILE* f = fopen(path, "rb");
        if (f) {
            // Un exheader del menú que no pusimos nosotros (otro mod): no tocarlo
            fclose(f);
            dlog("bg: el menu HOME ya tiene un exheader ajeno, no se toca");
            return -1;
        }
    }
    static ExHeader_Info exh;
    rc = read_exheader(loader, &exh, tid, MEDIATYPE_NAND, tid, MEDIATYPE_NAND);
    log_layout("menu HOME", tid, rc, &exh);
    if (R_FAILED(rc) || exh.aci.local_caps.title_id != tid) return -1;
    int slot = -1, used = 0;
    for (int i = 0; i < 48; i++) {
        if (exh.sci.dependencies[i]) used++;
        if (exh.sci.dependencies[i] == BG_TITLE_ID) { slot = -2; break; }
        if (exh.sci.dependencies[i] == 0 && slot < 0) slot = i;
    }
    if (slot == -1) return -1;
    if (slot >= 0) exh.sci.dependencies[slot] = BG_TITLE_ID;
    char dir[64];
    mkdir("sdmc:/luma/titles", 0777);
    exheader_path(dir, sizeof(dir), tid, false);
    mkdir(dir, 0777);
    if (!games_note(tid) || !write_if_changed(path, (const u8*)&exh, sizeof(exh))) {
        dlog("bg: no se pudo escribir %s", path);
        return -1;
    }
    dlog("bg: menu HOME %016llX dependencia agregada (lugar %d de %d usadas)", (unsigned long long)tid, slot, used);
    return 1;
}

int bg_last_menu = 0;

// Prepara el cartucho puesto y los juegos instalados en la SD. Devuelve cuántos de
// memoria extendida quedaron listos (-1 si no se pudo hablar con el cargador).
static int prepare_games(void) {
    bool is_new = false;
    APT_CheckNew3DS(&is_new);
    if (is_new) return 0;   // en New 3DS esos juegos no reinician la consola

    bg_last_menu = 0;
    Handle loader = 0;
    Result rc = svcControlService(SERVICEOP_STEAL_CLIENT_SESSION, &loader, "Loader");
    dlog("bg: sesion Loader 0x%08lX", (unsigned long)rc);
    if (R_FAILED(rc) || !loader) return -1;
    if (R_FAILED(amInit())) {
        svcCloseHandle(loader);
        return -1;
    }
    games_load();
    bg_last_skipped = 0;

    static u64 tids[512];
    int ready = 0, checked = 0;
    static const FS_MediaType medias[2] = { MEDIATYPE_GAME_CARD, MEDIATYPE_SD };
    for (int m = 0; m < 2; m++) {
        u32 count = 0, got = 0;
        if (R_FAILED(AM_GetTitleCount(medias[m], &count)) || count == 0) continue;
        if (count > 512) count = 512;
        if (R_FAILED(AM_GetTitleList(&got, medias[m], count, tids))) continue;
        s_steps = (int)got;
        for (u32 i = 0; i < got; i++) {
            s_step = (int)i + 1;
            if ((tids[i] >> 32) != 0x00040000) continue;   // solo juegos y apps
            u64 upd = tids[i] | 0x0000000E00000000ULL;
            AM_TitleEntry e;
            bool has_update = R_SUCCEEDED(AM_GetTitleInfo(MEDIATYPE_SD, 1, &upd, &e));
            checked++;
            if (prepare_title(loader, tids[i], medias[m], has_update) == 1) ready++;
        }
    }
    amExit();
    phase("Preparando el menú HOME");
    bg_last_menu = prepare_home_menu(loader);
    svcCloseHandle(loader);
#if !BG_PATCH_GAMES
    // Quitar también los parches de juegos que ya no están a la vista (cartucho fuera)
    for (int i = 0; i < s_ours_n; i++) {
        char path[80];
        exheader_path(path, sizeof(path), s_ours[i], true);
        remove(path);
        dlog("bg: parche quitado %016llX", (unsigned long long)s_ours[i]);
    }
    s_ours_n = 0;
#endif
    games_save();
    dlog("bg: juegos revisados %d, de memoria extendida %d", checked, ready);
    return ready;
}

int bg_last_prepared = 0;

BgResult bg_start(unsigned long* code) {
    if (code) *code = 0;
    if (!bg_available()) return BG_NO_MODULE;
    if (!is_luma()) return BG_NO_LUMA;

    mkdir("sdmc:/3ds", 0777);
    mkdir("sdmc:/3ds/sound3ds", 0777);
    mkdir(BG_DIR, 0777);
    mkdir("sdmc:/luma", 0777);
    mkdir("sdmc:/luma/sysmodules", 0777);
    phase("Copiando el módulo");
    // Sin parches mientras se cambia el módulo: el menú HOME y los juegos no deben pedirlo
    // si se corta la energía justo ahora
    if (!bg_running()) drop_patches();
    // Primero el módulo: un juego preparado no abre si su dependencia no está en la SD
    if (!write_if_changed(BG_CXI_PATH, s3dsbg_cxi_bin, (size_t)(s3dsbg_cxi_bin_end - s3dsbg_cxi_bin))) {
        dlog("bg: no se pudo escribir %s", BG_CXI_PATH);
        return BG_WRITE_FAILED;
    }
    // También si ya corre: puede haber un cartucho o un juego nuevo que preparar
    phase("Revisando tus juegos");
    bg_last_prepared = prepare_games();
    if (bg_running()) return BG_ALREADY;

    phase("Iniciando la música");
    bgstore_migrate();
    // Prueba de concepto: sin canciones preparadas, deja las de muestra
    u64 first;
    if (bgstore_queue_load(&first, 1) == 0 && !dir_has_wav(BG_DIR)) {
        if (bgtest_wav_bin && &bgtest_wav_bin_end[0] > &bgtest_wav_bin[0])
            write_if_changed(BG_DIR "/01 Melodia.wav", bgtest_wav_bin, (size_t)(bgtest_wav_bin_end - bgtest_wav_bin));
        if (bgtest2_wav_bin && &bgtest2_wav_bin_end[0] > &bgtest2_wav_bin[0])
            write_if_changed(BG_DIR "/02 Melodia rapida.wav", bgtest2_wav_bin,
                             (size_t)(bgtest2_wav_bin_end - bgtest2_wav_bin));
    }

    // El módulo solo toca si el usuario lo pidió (también arranca solo con los juegos
    // preparados): este archivo es la señal. SELECT + B lo borra.
    // Inicio pedido por el usuario: desde la primera canción. El registro no se borra
    // (el módulo lo recorta solo): ahí queda lo que pasó al abrir un juego.
    remove(BG_DIR "/state.txt");
    remove(BG_DIR "/reload");
    FILE* flag = fopen(BG_DIR "/active", "w");
    if (flag) {
        // La hora le dice al módulo si se activó recién (ver RESUME_MAX_MS en bg/module)
        fprintf(flag, "%llu\n", (unsigned long long)osGetTime());
        fclose(flag);
    }

    // pm:app no está en la lista de servicios de una app normal: Luma deja tomar una sesión
    Handle pm = 0;
    Result rc = svcControlService(SERVICEOP_STEAL_CLIENT_SESSION, &pm, "pm:app");
    dlog("bg: sesion pm:app 0x%08lX", (unsigned long)rc);
    if (R_FAILED(rc) || !pm) {
        remove(BG_DIR "/active");
        if (code) *code = (unsigned long)rc;
        return BG_LAUNCH_FAILED;
    }
    FS_ProgramInfo info;
    memset(&info, 0, sizeof(info));
    info.programId = BG_TITLE_ID;
    info.mediaType = MEDIATYPE_NAND;
    u32* cmd = getThreadCommandBuffer();
    cmd[0] = IPC_MakeHeader(0x1, 5, 0);   // PMAPP:LaunchTitle
    memcpy(&cmd[1], &info, sizeof(info));
    cmd[5] = PMLAUNCHFLAG_LOAD_DEPENDENCIES;
    rc = svcSendSyncRequest(pm);
    if (R_SUCCEEDED(rc)) rc = (Result)cmd[1];
    svcCloseHandle(pm);
    dlog("bg: LaunchTitle 0x%08lX", (unsigned long)rc);
    if (R_FAILED(rc)) {
        remove(BG_DIR "/active");   // que no arranque solo más tarde
        if (code) *code = (unsigned long)rc;
        return BG_LAUNCH_FAILED;
    }
    // Darle un momento para registrar su servicio
    for (int i = 0; i < 30 && !bg_running(); i++) svcSleepThread(100 * 1000000LL);
    dlog("bg: corriendo=%d", (int)bg_running());
    return BG_OK;
}

#ifdef BG_DIAG
// Solo en compilaciones de diagnóstico: envía los registros al PC de desarrollo
// (EXTRA=-DBG_DIAG; en el PC escucha contexto/herramientas/MP3DS/recibir_diag.py, puerto 8001). Quitar antes de publicar.
#ifndef BG_DIAG_URL
#define BG_DIAG_URL "http://192.168.10.3:8001/log"
#endif
#include <curl/curl.h>
#include <stdlib.h>

static size_t diag_sink(char* p, size_t sz, size_t n, void* u) { (void)p; (void)u; return sz * n; }

bool bg_send_diag(void) {
    static const char* const files[2] = { "sdmc:/3ds/sound3ds/debug.log", "sdmc:/3ds/sound3ds/bg.log" };
    size_t cap = 96 * 1024, len = 0;
    char* buf = malloc(cap);
    if (!buf) return false;
    for (int i = 0; i < 2; i++) {
        len += (size_t)snprintf(buf + len, cap - len, "===== %s =====\n", files[i]);
        FILE* f = fopen(files[i], "rb");
        if (!f) continue;
        // Si es largo, lo último es lo que importa
        fseek(f, 0, SEEK_END);
        long size = ftell(f), room = (long)(cap - len) - 64 - (i == 0 ? 16 * 1024 : 0);
        fseek(f, size > room ? size - room : 0, SEEK_SET);
        len += fread(buf + len, 1, (size_t)(size > room ? room : size), f);
        fclose(f);
        buf[len++] = '\n';
    }
    CURL* c = curl_easy_init();
    bool ok = false;
    if (c) {
        curl_easy_setopt(c, CURLOPT_URL, BG_DIAG_URL);
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, buf);
        curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, (long)len);
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, diag_sink);
        curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 5L);
        curl_easy_setopt(c, CURLOPT_TIMEOUT, 15L);
        ok = curl_easy_perform(c) == CURLE_OK;
        curl_easy_cleanup(c);
    }
    free(buf);
    return ok;
}
#endif

bool bg_stop(void) {
    if (!bg_running()) return true;
    phase("Deteniendo la música");
    // El módulo revisa este archivo cada 2 s y se cierra si falta
    remove(BG_DIR "/active");
    remove(BG_DIR "/state.txt");
    for (int i = 0; i < 60 && bg_running(); i++) svcSleepThread(100 * 1000000LL);
    dlog("bg: detener -> corriendo=%d", (int)bg_running());
    bgstore_migrate();
    return !bg_running();
}

void bg_reload(void) {
    if (!bg_running()) return;
    FILE* f = fopen(BG_DIR "/reload", "w");
    if (f) fclose(f);
}

// --- En un hilo aparte, para que la app siga dibujando ------------------------

static Thread s_op_thread = NULL;
static volatile bool s_op_done = false;
static bool s_op_start = false;
static BgResult s_op_result;
static unsigned long s_op_code = 0;

static void op_worker(void* arg) {
    (void)arg;
#ifdef BG_DIAG
    phase("Enviando el diagnóstico");
    bg_send_diag();   // lo que quedó de la sesión anterior
#endif
    if (s_op_start) s_op_result = bg_start(&s_op_code);
    else s_op_result = bg_stop() ? BG_STOPPED : BG_STOP_FAILED;
#ifdef BG_DIAG
    phase("Enviando el diagnóstico");
    bg_send_diag();
#endif
    s_op_done = true;
}

bool bg_op_begin(bool start) {
    if (s_op_thread) return false;
    s_op_start = start;
    s_op_done = false;
    s_op_code = 0;
    phase(start ? "Copiando el módulo" : "Deteniendo la música");
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    s_op_thread = threadCreate(op_worker, NULL, 64 * 1024, prio + 1 > 0x3F ? 0x3F : prio + 1, -2, false);
    return s_op_thread != NULL;
}

bool bg_op_busy(void) { return s_op_thread != NULL; }

void bg_op_progress(const char** text, int* step, int* steps) {
    *text = s_phase;
    *step = s_step;
    *steps = s_steps;
}

bool bg_op_take(bool wait, BgResult* r, unsigned long* code) {
    if (!s_op_thread || (!s_op_done && !wait)) return false;
    threadJoin(s_op_thread, U64_MAX);
    threadFree(s_op_thread);
    s_op_thread = NULL;
    *r = s_op_result;
    *code = s_op_code;
    return true;
}
