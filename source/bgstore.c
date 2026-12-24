#include "bgstore.h"
#include "bg.h"
#include "debuglog.h"

#include <3ds.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define BG_DIR     "sdmc:/3ds/sound3ds/bg"
#define STORE_REL  "/3ds/sound3ds/bg/store"
#define STORE_DIR  "sdmc:" STORE_REL
#define QUEUE_FILE BG_DIR "/queue.txt"
#define QUEUE_MAGIC "S3BGQUEUE1"
#define QUEUE_END  "END"        // sin esta línea el archivo quedó a medias
#define JOB_FILE   BG_DIR "/job.txt"

typedef struct { u64 key; u32 bytes; } Entry;
static Entry* s_ents = NULL;    // ordenadas por clave
static int s_n = 0, s_cap = 0;
static LightLock s_lock;
static bool s_lock_ready = false;

static void lock(void) {
    if (!s_lock_ready) { LightLock_Init(&s_lock); s_lock_ready = true; }
    LightLock_Lock(&s_lock);
}
static void unlock(void) { LightLock_Unlock(&s_lock); }

static bool exists(const char* path) {
    struct stat st;
    return stat(path, &st) == 0;
}

u64 bgstore_key(const char* path, u32 size) {
    u64 h = 14695981039346656037ULL;
    for (; *path; path++) {
        u8 c = (u8)*path;
        if (c >= 'A' && c <= 'Z') c += 32;   // la SD no distingue mayúsculas
        h = (h ^ c) * 1099511628211ULL;
    }
    for (int i = 0; i < 4; i++) h = (h ^ ((size >> (8 * i)) & 0xFF)) * 1099511628211ULL;
    return h ? h : 1;
}

u64 bgstore_key_of_file(const char* path) {
    struct stat st;
    return stat(path, &st) == 0 ? bgstore_key(path, (u32)st.st_size) : 0;
}

void bgstore_path(char* out, int n, u64 key) {
    snprintf(out, (size_t)n, "%s/%016llx.wav", STORE_DIR, (unsigned long long)key);
}

// Posición de la clave, o dónde iría
static int find(u64 key, bool* hit) {
    int lo = 0, hi = s_n;
    while (lo < hi) {
        int m = (lo + hi) / 2;
        if (s_ents[m].key < key) lo = m + 1;
        else hi = m;
    }
    *hit = lo < s_n && s_ents[lo].key == key;
    return lo;
}

bool bgstore_has(u64 key) {
    bool hit;
    lock();
    find(key, &hit);
    unlock();
    return hit;
}

void bgstore_add(u64 key, u32 bytes) {
    bool hit;
    lock();
    int i = find(key, &hit);
    if (!hit && s_n == s_cap) {
        int cap = s_cap ? s_cap * 2 : 128;
        Entry* e = realloc(s_ents, (size_t)cap * sizeof(Entry));
        if (!e) { unlock(); return; }
        s_ents = e;
        s_cap = cap;
    }
    if (!hit) {
        memmove(s_ents + i + 1, s_ents + i, (size_t)(s_n - i) * sizeof(Entry));
        s_n++;
    }
    s_ents[i] = (Entry){ key, bytes };
    unlock();
}

bool bgstore_remove(u64 key) {
    char path[96];
    bgstore_path(path, sizeof(path), key);
    if (remove(path) != 0 && exists(path)) return false;   // el módulo la está tocando
    bool hit;
    lock();
    int i = find(key, &hit);
    if (hit) {
        memmove(s_ents + i, s_ents + i + 1, (size_t)(s_n - i - 1) * sizeof(Entry));
        s_n--;
    }
    unlock();
    return true;
}

int bgstore_count(u64* bytes) {
    lock();
    u64 sum = 0;
    for (int i = 0; i < s_n; i++) sum += s_ents[i].bytes;
    int n = s_n;
    unlock();
    if (bytes) *bytes = sum;
    return n;
}

int bgstore_keys(u64* out, int max) {
    lock();
    int n = s_n < max ? s_n : max;
    for (int i = 0; i < n; i++) out[i] = s_ents[i].key;
    unlock();
    return n;
}

// Lee la carpeta con la API de archivos: trae los tamaños sin abrir cada uno
static void refresh(void) {
    lock();
    s_n = 0;
    unlock();
    FS_Archive arch;
    if (R_FAILED(FSUSER_OpenArchive(&arch, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, "")))) return;
    Handle h;
    if (R_SUCCEEDED(FSUSER_OpenDirectory(&h, arch, fsMakePath(PATH_ASCII, STORE_REL)))) {
        FS_DirectoryEntry* ents = malloc(32 * sizeof(FS_DirectoryEntry));
        u32 got = 0;
        while (ents && R_SUCCEEDED(FSDIR_Read(h, &got, 32, ents)) && got > 0)
            for (u32 i = 0; i < got; i++) {
                char name[32];
                int k = 0;
                for (; k < 31 && ents[i].name[k] && ents[i].name[k] < 128; k++) name[k] = (char)ents[i].name[k];
                name[k] = 0;
                char* end;
                u64 key = strtoull(name, &end, 16);
                if (k == 20 && end == name + 16 && strcasecmp(end, ".wav") == 0) bgstore_add(key, (u32)ents[i].fileSize);
            }
        free(ents);
        FSDIR_Close(h);
    }
    FSUSER_CloseArchive(arch);
}

// --- Lista que toca el módulo -------------------------------------------------

static int queue_read(const char* path, u64* out, int max) {
    FILE* f = fopen(path, "r");
    if (!f) return 0;
    char line[64];
    int n = 0;
    bool ok = false;
    if (fgets(line, sizeof(line), f) && strncmp(line, QUEUE_MAGIC, strlen(QUEUE_MAGIC)) == 0)
        while (fgets(line, sizeof(line), f)) {
            if (strncmp(line, QUEUE_END, strlen(QUEUE_END)) == 0) { ok = true; break; }
            if (n < max) out[n++] = strtoull(line, NULL, 16);
        }
    fclose(f);
    return ok ? n : 0;
}

int bgstore_queue_load(u64* out, int max) { return queue_read(QUEUE_FILE, out, max); }

bool bgstore_queue_save(const u64* keys, int n) {
    FILE* f = fopen(QUEUE_FILE ".tmp", "w");
    if (!f) return false;
    bool ok = fprintf(f, QUEUE_MAGIC "\n") > 0;
    for (int i = 0; ok && i < n && i < BG_QUEUE_MAX; i++) ok = fprintf(f, "%016llx.wav\n", (unsigned long long)keys[i]) > 0;
    ok = ok && fprintf(f, QUEUE_END "\n") > 0;
    ok = fclose(f) == 0 && ok;
    if (!ok) { remove(QUEUE_FILE ".tmp"); return false; }
    remove(QUEUE_FILE);
    return rename(QUEUE_FILE ".tmp", QUEUE_FILE) == 0;
}

// --- Lo convertido por las primeras versiones -----------------------------------
// Guardaban una sola lista: bg/music/ (o bg/new/ a medio hacer) con "NNN Título.wav" y
// list.txt con la ruta de cada original. Se mueve todo al almacén, sin convertir de nuevo.

static void wipe_dir(const char* dir) {
    for (int pass = 0; pass < 8; pass++) {   // borrar mientras se recorre puede saltarse archivos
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

static void migrate_dir(const char* dir, bool finished) {
    if (!exists(dir)) return;
    char list[96], line[300];
    snprintf(list, sizeof(list), "%s/list.txt", dir);
    u64* keys = calloc(BG_QUEUE_MAX, sizeof(u64));
    char (*names)[128] = calloc(BG_QUEUE_MAX, 128);
    FILE* f = fopen(list, "r");
    int n = 0;
    if (!keys || !names) { if (f) fclose(f); free(keys); free(names); return; }
    if (f && fgets(line, sizeof(line), f) && sscanf(line, "S3BGLIST1 %d", &n) == 1 && n > 0 && n <= BG_QUEUE_MAX) {
        for (int i = 0; i < n; i++) {
            if (!fgets(line, sizeof(line), f)) break;
            line[strcspn(line, "\r\n")] = 0;
            keys[i] = bgstore_key_of_file(line);
            if (!fgets(line, sizeof(line), f)) break;   // título
        }
    } else n = 0;
    if (f) fclose(f);

    DIR* d = opendir(dir);
    struct dirent* e;
    while (d && (e = readdir(d))) {
        size_t len = strlen(e->d_name);
        int num = atoi(e->d_name);
        if (num >= 1 && num <= n && len > 8 && len < 128 && strcasecmp(e->d_name + len - 4, ".wav") == 0)
            snprintf(names[num - 1], 128, "%s", e->d_name);
    }
    if (d) closedir(d);

    int moved = 0, failed = 0, q = 0;
    char from[240], to[96];
    for (int i = 0; i < n; i++) {
        if (!keys[i]) continue;   // el original ya no está
        bgstore_path(to, sizeof(to), keys[i]);
        if (names[i][0] && !exists(to)) {
            snprintf(from, sizeof(from), "%s/%s", dir, names[i]);
            if (rename(from, to) == 0) moved++;
            else failed++;
        }
        if (exists(to)) keys[q++] = keys[i];
    }
    dlog("bgstore: %s: %d de %d canciones al almacen, %d fallaron", dir, moved, n, failed);
    if (!failed) {
        // Si se corta antes de borrar la carpeta, la próxima vez da el mismo resultado
        if (finished && q > 0 && !exists(QUEUE_FILE)) bgstore_queue_save(keys, q);
        if (!finished && n > 0 && !exists(JOB_FILE)) rename(list, JOB_FILE);
        wipe_dir(dir);
    }
    free(keys);
    free(names);
}

void bgstore_migrate(void) {
    if (bg_running()) return;
    if (!exists(BG_DIR "/new") && !exists(BG_DIR "/music") && !exists(BG_DIR "/old")) return;
    mkdir(STORE_DIR, 0777);
    migrate_dir(BG_DIR "/new", exists(BG_DIR "/new/ready"));   // primero: es la más nueva
    migrate_dir(BG_DIR "/music", true);
    migrate_dir(BG_DIR "/old", true);
    refresh();
}

void bgstore_init(void) {
    mkdir("sdmc:/3ds", 0777);
    mkdir("sdmc:/3ds/sound3ds", 0777);
    mkdir(BG_DIR, 0777);
    mkdir(STORE_DIR, 0777);
    u64 tmp;
    if (!exists(QUEUE_FILE) && queue_read(QUEUE_FILE ".tmp", &tmp, 1) > 0) rename(QUEUE_FILE ".tmp", QUEUE_FILE);
    bgstore_migrate();
    // Conversiones cortadas a la mitad
    DIR* d = opendir(STORE_DIR);
    struct dirent* e;
    char junk[8][64];
    int n = 0;
    while (d && (e = readdir(d)) && n < 8) {
        size_t len = strlen(e->d_name);
        if (len > 4 && len < 32 && strcasecmp(e->d_name + len - 4, ".tmp") == 0)
            snprintf(junk[n++], sizeof(junk[0]), "%s/%.31s", STORE_DIR, e->d_name);
    }
    if (d) closedir(d);
    for (int i = 0; i < n; i++) remove(junk[i]);
    refresh();
    u64 bytes;
    int c = bgstore_count(&bytes);
    dlog("bgstore: %d canciones, %lu MB", c, (unsigned long)(bytes >> 20));
}
