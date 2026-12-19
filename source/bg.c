#include "bg.h"
#include "debuglog.h"

#include <3ds.h>
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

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
    f = fopen(path, "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, len, f) == len;
    return fclose(f) == 0 && ok;
}

static bool dir_has_wav(void) {
    DIR* d = opendir(BG_DIR);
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

BgResult bg_start(unsigned long* code) {
    if (code) *code = 0;
    if (!bg_available()) return BG_NO_MODULE;
    if (!is_luma()) return BG_NO_LUMA;
    if (bg_running()) return BG_ALREADY;

    mkdir("sdmc:/luma", 0777);
    mkdir("sdmc:/luma/sysmodules", 0777);
    if (!write_if_changed(BG_CXI_PATH, s3dsbg_cxi_bin, (size_t)(s3dsbg_cxi_bin_end - s3dsbg_cxi_bin))) {
        dlog("bg: no se pudo escribir %s", BG_CXI_PATH);
        return BG_WRITE_FAILED;
    }
    // Prueba de concepto: sin canciones preparadas, deja las de muestra
    mkdir("sdmc:/3ds", 0777);
    mkdir("sdmc:/3ds/sound3ds", 0777);
    mkdir(BG_DIR, 0777);
    if (!dir_has_wav()) {
        if (bgtest_wav_bin && &bgtest_wav_bin_end[0] > &bgtest_wav_bin[0])
            write_if_changed(BG_DIR "/01 Melodia.wav", bgtest_wav_bin, (size_t)(bgtest_wav_bin_end - bgtest_wav_bin));
        if (bgtest2_wav_bin && &bgtest2_wav_bin_end[0] > &bgtest2_wav_bin[0])
            write_if_changed(BG_DIR "/02 Melodia rapida.wav", bgtest2_wav_bin,
                             (size_t)(bgtest2_wav_bin_end - bgtest2_wav_bin));
    }

    // pm:app no está en la lista de servicios de una app normal: Luma deja tomar una sesión
    Handle pm = 0;
    Result rc = svcControlService(SERVICEOP_STEAL_CLIENT_SESSION, &pm, "pm:app");
    dlog("bg: sesion pm:app 0x%08lX", (unsigned long)rc);
    if (R_FAILED(rc) || !pm) {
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
        if (code) *code = (unsigned long)rc;
        return BG_LAUNCH_FAILED;
    }
    // Darle un momento para registrar su servicio
    for (int i = 0; i < 30 && !bg_running(); i++) svcSleepThread(100 * 1000000LL);
    dlog("bg: corriendo=%d", (int)bg_running());
    return BG_OK;
}
