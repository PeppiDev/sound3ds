// Búsqueda de canciones en la SD. Corre en un hilo de baja prioridad y va publicando
// listas, cada una más completa que la anterior:
//   1. El índice guardado, al instante.
//   2. Lo que hay de verdad en las carpetas; las canciones nuevas entran con los datos
//      que dan su nombre y su carpeta.
//   3. Una canción leída por carpeta: su artista y su álbum se suponen para las demás.
//   4. Las etiquetas del resto, empezando por lo que está en pantalla.
#include "local.h"
#include "tags.h"
#include "debuglog.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define INDEX_PATH      "sdmc:/3ds/sound3ds/library.idx"
#define LOCAL_MAX_DEPTH 3
#define DIR_BATCH       32
#define TAG_WINDOW      4096      // casi todas las etiquetas caben; medido: leer más no ayuda
#define PUBLISH_MS      15000     // cada cuánto se muestra y se guarda lo avanzado
#define GUESS_MIN_MS 500      // mostrar los álbumes supuestos solo si falta más que esto
#define SAVE_MIN_PENDING 100       // con menos por leer, se guarda una sola vez al terminar
#define MIXED_CHECK     30        // en carpetas más grandes se leen dos canciones antes de suponer

static const char* const s_music_dirs[] = {
    "sdmc:/music",
    "sdmc:/3ds/sound3ds/music",
};

// ---- Compartido con el hilo principal ----
static LightLock s_lock = 1;             // 1 = libre (LightLock_Init)
static LocalTrack* s_pub = NULL;         // última lista publicada y aún no recogida
static int s_pub_count = 0;
static bool s_pub_ready = false;
static LocalTrack s_patch[LOCAL_PATCH_MAX];
static int s_patch_count = 0;
static const char* s_focus[LOCAL_FOCUS_MAX];
static int s_focus_count = 0;
static volatile bool s_abort = false, s_again = false, s_running = false;
static volatile int s_found = 0, s_read = 0, s_left_out = 0, s_pending = 0;

// ---- Solo del hilo que busca ----
static TrackList s_list;
static TrackHash s_hash;
static u8* s_seen = NULL;                // vistas en el recorrido actual
static bool s_loaded = false;            // el índice ya se leyó en esta sesión
static bool s_dirty = false;             // hay algo sin publicar
static bool s_unsaved = false;           // hay algo sin guardar
static FS_Archive s_arch;

void local_scan_progress(int* found, int* read_new) {
    if (found) *found = s_found;
    if (read_new) *read_new = s_read;
}

int local_scan_left_out(void) { return s_left_out; }
int local_scan_pending(void) { return s_pending; }
bool local_scan_finishing(void) { return s_running && s_pending > 0 && s_pending < SAVE_MIN_PENDING; }
void local_scan_abort(void) { s_abort = true; }
void local_scan_again(void) { s_again = true; }
bool local_scan_unfinished(void) { return s_again; }

bool local_scan_take(LocalTrack** tracks, int* count) {
    LightLock_Lock(&s_lock);
    bool ok = s_pub_ready;
    if (ok) {
        *tracks = s_pub;
        *count = s_pub_count;
        s_pub = NULL;
        s_pub_ready = false;
    }
    LightLock_Unlock(&s_lock);
    return ok;
}

bool local_scan_ready(void) { return s_pub_ready; }

int local_scan_patches(LocalTrack* out, int max) {
    if (s_patch_count == 0) return 0;
    LightLock_Lock(&s_lock);
    int n = s_patch_count < max ? s_patch_count : max;
    memcpy(out, s_patch, (size_t)n * sizeof(LocalTrack));
    s_patch_count -= n;
    memmove(s_patch, s_patch + n, (size_t)s_patch_count * sizeof(LocalTrack));
    LightLock_Unlock(&s_lock);
    return n;
}

void local_scan_focus(const char* const* paths, int n) {
    if (n > LOCAL_FOCUS_MAX) n = LOCAL_FOCUS_MAX;
    LightLock_Lock(&s_lock);
    memcpy(s_focus, paths, (size_t)n * sizeof(*paths));
    s_focus_count = n;
    LightLock_Unlock(&s_lock);
}

// ---------------------------------------------------------------------------
// Datos que salen del nombre del archivo
// ---------------------------------------------------------------------------

static bool has_ext(const char* name, const char* ext) {
    size_t n = strlen(name), e = strlen(ext);
    return n > e && strcasecmp(name + n - e, ext) == 0;
}

static bool is_audio_file(const char* name) {
    return has_ext(name, ".mp3") || has_ext(name, ".aac") || has_ext(name, ".flac");
}

typedef struct {
    char title[128], artist[64], folder[96];
    bool own_artist;      // el artista viene en el nombre del archivo
    int track_no;
} NameInfo;

static void copy_part(char* out, size_t out_sz, const char* s, size_t n) {
    if (n >= out_sz) n = out_sz - 1;
    memcpy(out, s, n);
    out[n] = '\0';
}

// "Artista - Título.mp3", o el nombre y la carpeta. Con `guess` (la etiqueta todavía no
// se leyó) además se separa el número de pista del comienzo: "07 - Título", "07. Título".
static void name_info(const char* path, bool guess, NameInfo* o) {
    memset(o, 0, sizeof(*o));
    const char* slash = strrchr(path, '/');
    const char* name = slash ? slash + 1 : path;
    char base[128];
    snprintf(base, sizeof(base), "%s", name);
    char* dot = strrchr(base, '.');
    if (dot) *dot = '\0';

    const char* dir_end = slash ? slash : path;
    const char* dir = dir_end;
    while (dir > path && dir[-1] != '/') dir--;
    copy_part(o->folder, sizeof(o->folder), dir, (size_t)(dir_end - dir));

    const char* s = base;
    if (guess) {
        int digits = 0;
        while (digits < 4 && s[digits] >= '0' && s[digits] <= '9') digits++;
        const char* r = s + digits;
        while (*r == ' ' || *r == '.' || *r == '-' || *r == '_') r++;
        if (digits > 0 && digits < 4 && r > s + digits && *r) {
            o->track_no = atoi(s);
            s = r;
        }
    }
    const char* dash = strstr(s, " - ");
    if (dash) {
        copy_part(o->artist, sizeof(o->artist), s, (size_t)(dash - s));
        snprintf(o->title, sizeof(o->title), "%s", dash + 3);
        o->own_artist = true;
    } else {
        snprintf(o->title, sizeof(o->title), "%s", s);
        copy_part(o->artist, sizeof(o->artist), dir, (size_t)(dir_end - dir));
    }
}

static bool in_music_root(const char* path) {
    const char* slash = strrchr(path, '/');
    size_t n = slash ? (size_t)(slash - path) : 0;
    for (size_t i = 0; i < sizeof(s_music_dirs) / sizeof(s_music_dirs[0]); i++)
        if (strlen(s_music_dirs[i]) == n && strncasecmp(path, s_music_dirs[i], n) == 0) return true;
    return false;
}

// Mientras no se lea la etiqueta, la carpeta hace de álbum (como se suele ordenar la música)
static bool set_provisional(LocalTrack* t) {
    NameInfo o;
    name_info(t->path, true, &o);
    const char* title = localdb_str(o.title);
    const char* artist = localdb_intern(o.artist);
    const char* album = in_music_root(t->path) ? "" : localdb_intern(o.folder);
    if (!title || !artist || !album) return false;
    t->title = title;
    t->artist = artist;
    t->album = album;
    t->album_artist = "";
    t->track_no = (u16)o.track_no;
    return true;
}

// ---------------------------------------------------------------------------
// Publicar y guardar
// ---------------------------------------------------------------------------

// Quedan muchas por leer: conviene guardar lo avanzado por si se cierra la app
static bool worth_saving(void) {
    int n = 0;
    for (int i = 0; i < s_list.count && n < SAVE_MIN_PENDING; i++) n += s_list.t[i].pending;
    return n >= SAVE_MIN_PENDING;
}

// Cada línea del registro cuesta ~50 ms de SD en la consola: se juntan y se escriben de una vez
static char s_note[640];

static void note_flush(void) {
    if (s_note[0]) dlog("%s", s_note);
    s_note[0] = '\0';
}

static void note(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void note(const char* fmt, ...) {
    size_t n = strlen(s_note);
    if (n > sizeof(s_note) - 200) { note_flush(); n = 0; }
    if (n) s_note[n++] = '\n';
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_note + n, sizeof(s_note) - n, fmt, ap);
    va_end(ap);
}

static void publish(bool show, bool save) {
    u64 t0 = osGetTime();
    const LocalTrack** order = localdb_sort(s_list.t, s_list.count);
    if (!order) return;
    if (show) {
        LocalTrack* t = localdb_flatten(order, s_list.count);
        if (t) {
            LightLock_Lock(&s_lock);
            LocalTrack* old = s_pub;
            s_pub = t;
            s_pub_count = s_list.count;
            s_pub_ready = true;
            s_patch_count = 0;
            LightLock_Unlock(&s_lock);
            free(old);
            s_dirty = false;
        }
    }
    u64 t1 = osGetTime();
    if (save && s_unsaved) {
        mkdir("sdmc:/3ds", 0777);
        mkdir("sdmc:/3ds/sound3ds", 0777);
        if (localdb_save(INDEX_PATH, order, s_list.count)) s_unsaved = false;
    }
    free(order);
    if (save) note("biblioteca: lista de %d (%d sin leer), ordenar %lu ms, guardar %lu ms, textos %lu KB", s_list.count, s_pending,
         (unsigned long)(t1 - t0), (unsigned long)(osGetTime() - t1), (unsigned long)(localdb_text_bytes() / 1024));
    if (s_pending) note_flush();   // queda lectura por delante: que conste ya
}

// ---------------------------------------------------------------------------
// Recorrido de las carpetas
// ---------------------------------------------------------------------------

typedef struct { int added, changed, left_out; } Walk;

static void walk_file(Walk* w, const char* full, const char* name, u32 size) {
    u32 key = local_path_key(full);
    int i = localdb_hash_find(&s_hash, s_list.t, full, key);
    if (i >= 0) {
        LocalTrack* t = &s_list.t[i];
        s_seen[i] = 1;
        if (t->file_size != size) {   // cambió: conserva sus datos hasta releerla
            t->file_size = size;
            t->pending = true;
            w->changed++;
        }
    } else {
        LocalTrack t = { .key = key, .file_size = size, .pending = true,
                         .is_aac = has_ext(name, ".aac"), .is_flac = has_ext(name, ".flac") };
        bool ok = s_list.count < LOCAL_MAX_TRACKS && (t.path = localdb_str(full)) != NULL && set_provisional(&t) &&
                  localdb_push(&s_list, &t);
        if (!ok) {
            w->left_out++;
            return;
        }
        i = s_list.count - 1;
        s_seen[i] = 1;
        localdb_hash_add(&s_hash, s_list.t, i);
        w->added++;
    }
    s_found++;
}

// Recorre una carpeta con la API de archivos de la consola (sdmc:/x/y -> /x/y en la SD),
// que entrega el tamaño sin abrir cada archivo
static void walk_dir(Walk* w, const char* dir, int depth) {
    static u16 wpath[512];
    ssize_t n = utf8_to_utf16(wpath, (const uint8_t*)dir + 5, 511);
    if (n < 0) return;
    wpath[n] = 0;
    Handle h;
    if (R_FAILED(FSUSER_OpenDirectory(&h, s_arch, fsMakePath(PATH_UTF16, wpath)))) return;
    // Primero se juntan las subcarpetas (la ruta en UTF-16 se reutiliza al bajar)
    FS_DirectoryEntry* ents = (FS_DirectoryEntry*)malloc(DIR_BATCH * sizeof(FS_DirectoryEntry));
    char (*subdirs)[LOCAL_PATH_MAX] = NULL;
    int nsub = 0, capsub = 0;
    while (ents && !s_abort) {
        u32 got = 0;
        if (R_FAILED(FSDIR_Read(h, &got, DIR_BATCH, ents)) || got == 0) break;
        for (u32 i = 0; i < got; i++) {
            char name[262];
            ssize_t len = utf16_to_utf8((uint8_t*)name, ents[i].name, sizeof(name) - 1);
            if (len <= 0) continue;
            name[len] = '\0';
            if (name[0] == '.') continue;
            bool is_dir = ents[i].attributes & FS_ATTRIBUTE_DIRECTORY;
            if (!is_dir && !is_audio_file(name)) continue;
            char full[LOCAL_PATH_MAX];
            if (snprintf(full, sizeof(full), "%s/%s", dir, name) >= (int)sizeof(full)) continue;   // demasiado larga
            if (!is_dir) {
                walk_file(w, full, name, (u32)ents[i].fileSize);
                continue;
            }
            if (depth >= LOCAL_MAX_DEPTH) continue;
            if (nsub == capsub) {
                int cap = capsub ? capsub * 2 : 8;
                char (*g)[LOCAL_PATH_MAX] = realloc(subdirs, (size_t)cap * sizeof(*subdirs));
                if (!g) continue;
                subdirs = g;
                capsub = cap;
            }
            memcpy(subdirs[nsub++], full, sizeof(full));
        }
    }
    free(ents);
    FSDIR_Close(h);
    for (int i = 0; i < nsub && !s_abort; i++) walk_dir(w, subdirs[i], depth + 1);
    free(subdirs);
}

// Pone la lista al día con las carpetas. false si se interrumpió.
static bool walk_all(void) {
    int left_out = 0;
    for (int pass = 0; pass < 2; pass++) {
        Walk w = { 0 };
        s_found = 0;
        memset(s_seen, 0, LOCAL_MAX_TRACKS);
        for (size_t i = 0; i < sizeof(s_music_dirs) / sizeof(s_music_dirs[0]); i++) walk_dir(&w, s_music_dirs[i], 0);
        if (w.added || w.changed) s_dirty = s_unsaved = true;
        if (s_abort) return false;
        // Fuera las que ya no están
        int keep = 0;
        for (int i = 0; i < s_list.count; i++) {
            if (!s_seen[i]) continue;
            if (keep != i) s_list.t[keep] = s_list.t[i];
            keep++;
        }
        int removed = s_list.count - keep;
        if (removed) {
            s_list.count = keep;
            localdb_hash_build(&s_hash, s_list.t, keep);
            s_dirty = s_unsaved = true;
        }
        left_out = w.left_out;
        // Las borradas ocupaban lugar que ahora puede usar alguna que quedó fuera
        if (!removed || !w.left_out) break;
    }
    s_left_out = left_out;
    s_pending = 0;
    for (int i = 0; i < s_list.count; i++) s_pending += s_list.t[i].pending;
    return true;
}

// ---------------------------------------------------------------------------
// Etiquetas
// ---------------------------------------------------------------------------

static uint32_t fs_fill(void* ctx, uint32_t pos, uint8_t* buf, uint32_t n) {
    u32 got = 0;
    return R_FAILED(FSFILE_Read(*(Handle*)ctx, &got, pos, buf, n)) ? 0 : got;
}

// Canciones por leer, agrupadas por carpeta
typedef struct {
    const char* path;               // de cualquiera de sus canciones
    u16 len;                        // largo de la carpeta dentro de path
    u16 first, count;               // lista enlazada por Todo.next
    const char *album, *album_artist;   // supuestos para las demás
    bool assumed;                   // album y album_artist se aplicaron a las pendientes
} Folder;

typedef struct {
    Folder* folders;
    int nfolders, cap;
    u16* next;       // siguiente canción de la misma carpeta
    u16* folder;     // carpeta de cada canción
    u16* slots;      // búsqueda de carpetas
    u8* tried;       // ya se intentó leer en esta pasada
} Todo;

#define NONE 0xFFFF
#define FOLDER_SLOTS 32768

static void todo_free(Todo* d) {
    free(d->folders);
    free(d->next);
    free(d->folder);
    free(d->slots);
    free(d->tried);
    memset(d, 0, sizeof(*d));
}

static int folder_of(Todo* d, const char* path) {
    const char* slash = strrchr(path, '/');
    int len = slash ? (int)(slash - path) : 0;
    u32 h = 2166136261u;
    for (int i = 0; i < len; i++) h = (h ^ (u8)path[i]) * 16777619u;
    u32 k = h & (FOLDER_SLOTS - 1);
    for (; d->slots[k] != NONE; k = (k + 1) & (FOLDER_SLOTS - 1)) {
        const Folder* f = &d->folders[d->slots[k]];
        if (f->len == len && memcmp(f->path, path, (size_t)len) == 0) return d->slots[k];
    }
    if (d->nfolders == d->cap) {
        int cap = d->cap ? d->cap * 2 : 64;
        Folder* g = (Folder*)realloc(d->folders, (size_t)cap * sizeof(Folder));
        if (!g) return -1;
        d->folders = g;
        d->cap = cap;
    }
    d->folders[d->nfolders] = (Folder){ .path = path, .len = (u16)len, .first = NONE };
    d->slots[k] = (u16)d->nfolders;
    return d->nfolders++;
}

static bool todo_build(Todo* d) {
    int n = s_list.count > 0 ? s_list.count : 1;
    memset(d, 0, sizeof(*d));
    d->next = (u16*)malloc((size_t)n * sizeof(u16));
    d->folder = (u16*)malloc((size_t)n * sizeof(u16));
    d->slots = (u16*)malloc(FOLDER_SLOTS * sizeof(u16));
    d->tried = (u8*)calloc((size_t)n, 1);
    if (!d->next || !d->folder || !d->slots || !d->tried) return false;
    memset(d->slots, 0xFF, FOLDER_SLOTS * sizeof(u16));
    for (int i = 0; i < s_list.count; i++) {
        d->folder[i] = NONE;
        if (!s_list.t[i].pending) continue;
        int f = folder_of(d, s_list.t[i].path);
        if (f < 0) return false;
        d->folder[i] = (u16)f;
    }
    for (int i = s_list.count - 1; i >= 0; i--) {   // al revés: cada lista queda en orden
        if (d->folder[i] == NONE) continue;
        Folder* f = &d->folders[d->folder[i]];
        d->next[i] = f->first;
        f->first = (u16)i;
        f->count++;
    }
    return true;
}

// Deja las pendientes de la carpeta con el álbum indicado
static void assume(Todo* d, Folder* f, const char* album, const char* album_artist, const char* artist) {
    for (int i = f->first; i != NONE; i = d->next[i]) {
        LocalTrack* t = &s_list.t[i];
        if (!t->pending) continue;
        NameInfo o;
        name_info(t->path, true, &o);
        const char* a = o.own_artist || !artist ? localdb_intern(o.artist) : artist;
        t->album = album;
        t->album_artist = album_artist;
        if (a) t->artist = a;
    }
    s_dirty = s_unsaved = true;
}

static void read_track(Todo* d, int i) {
    LocalTrack* t = &s_list.t[i];
    d->tried[i] = 1;
    static u16 wpath[LOCAL_PATH_MAX + 8];
    static u8 window[TAG_WINDOW];
    static TagInfo tag;
    ssize_t n = utf8_to_utf16(wpath, (const uint8_t*)t->path + 5, LOCAL_PATH_MAX);
    Handle h;
    if (n < 0) return;
    wpath[n] = 0;
    if (R_FAILED(FSUSER_OpenFile(&h, s_arch, fsMakePath(PATH_UTF16, wpath), FS_OPEN_READ, 0))) return;
    TagReader r = { .fill = fs_fill, .ctx = &h, .buf = window, .win = sizeof(window) };
    tags_read(&r, t->is_flac, t->file_size, &tag);
    FSFILE_Close(h);

    // La etiqueta manda si trae datos; si no, el nombre del archivo
    if (!tag.title[0] || !tag.artist[0]) {
        NameInfo o;
        name_info(t->path, false, &o);
        if (!tag.title[0]) snprintf(tag.title, sizeof(tag.title), "%s", o.title);
        if (!tag.artist[0]) snprintf(tag.artist, sizeof(tag.artist), "%s", o.artist);
    }
    LocalTrack x = *t;
    x.title = strcmp(tag.title, t->title) == 0 ? t->title : localdb_str(tag.title);
    x.artist = localdb_intern(tag.artist);
    x.album = localdb_intern(tag.album);
    x.album_artist = localdb_intern(tag.album_artist);
    if (!x.title || !x.artist || !x.album || !x.album_artist) return;
    x.track_no = tag.track_no < 0 ? 0 : tag.track_no > 0xFFFF ? 0xFFFF : (u16)tag.track_no;
    x.duration_ms = tag.duration_ms;
    x.cover_off = tag.cover_off;
    x.cover_len = tag.cover_len;
    x.pending = false;
    *t = x;
    s_dirty = s_unsaved = true;
    s_read++;
    s_pending--;

    LightLock_Lock(&s_lock);
    if (s_patch_count < LOCAL_PATCH_MAX) s_patch[s_patch_count++] = x;
    if (s_pub_ready) {   // la lista que espera también queda al día
        for (int k = 0; k < s_pub_count; k++) {
            if (s_pub[k].path != x.path) continue;
            const char *album = s_pub[k].album, *album_artist = s_pub[k].album_artist;
            s_pub[k] = x;    // sin cambiarla de álbum: ya está ordenada
            s_pub[k].album = album;
            s_pub[k].album_artist = album_artist;
            break;
        }
    }
    LightLock_Unlock(&s_lock);

    // Si contradice lo supuesto, la carpeta mezcla álbumes: las demás vuelven a su carpeta
    Folder* f = &d->folders[d->folder[i]];
    if (f->assumed && f->album != x.album && strcasecmp(f->album, x.album) != 0) {
        f->assumed = false;
        char name[LOCAL_PATH_MAX];
        copy_part(name, sizeof(name), f->path, f->len);
        const char* slash = strrchr(name, '/');
        const char* album = localdb_intern(slash ? slash + 1 : name);
        if (album) assume(d, f, album, "", NULL);
    }
}

// Lee primero lo que está en pantalla. false si no queda nada de eso.
static bool read_focus(Todo* d) {
    const char* want[LOCAL_FOCUS_MAX];
    LightLock_Lock(&s_lock);
    int n = s_focus_count;
    memcpy(want, s_focus, (size_t)n * sizeof(*want));
    LightLock_Unlock(&s_lock);
    for (int k = 0; k < n; k++) {
        int i = localdb_hash_find(&s_hash, s_list.t, want[k], local_path_key(want[k]));
        if (i < 0 || !s_list.t[i].pending || d->tried[i] || d->folder[i] == NONE) continue;
        read_track(d, i);
        return true;
    }
    return false;
}

static void probe_folder(Todo* d, Folder* f) {
    if (f->count < 2 || in_music_root(s_list.t[f->first].path)) return;
    int last = f->first;
    for (int i = f->first; i != NONE; i = d->next[i]) last = i;
    int pick[2] = { f->first, last }, n = f->count > MIXED_CHECK ? 2 : 1;
    for (int k = 0; k < n; k++) {
        if (!d->tried[pick[k]]) read_track(d, pick[k]);
        if (s_list.t[pick[k]].pending) return;   // no se pudo leer
    }
    const LocalTrack *a = &s_list.t[pick[0]], *b = &s_list.t[pick[n - 1]];
    if (a->album != b->album) return;
    f->album = a->album;
    f->album_artist = a->album_artist;
    f->assumed = true;
    assume(d, f, a->album, a->album_artist, a->artist);
}

static bool stop_reading(void) { return s_abort || s_again; }

static void read_pending(void) {
    s_pending = 0;
    for (int i = 0; i < s_list.count; i++) s_pending += s_list.t[i].pending;
    if (s_pending == 0) return;
    note_flush();
    Todo d;
    if (!todo_build(&d)) {
        todo_free(&d);
        return;
    }
    u64 t0 = osGetTime();
    int guessed = 0, read0 = s_read;
    for (int f = 0; f < d.nfolders && !stop_reading(); f++) {
        while (!stop_reading() && read_focus(&d)) {}
        probe_folder(&d, &d.folders[f]);
        guessed += d.folders[f].assumed;
    }
    // Si lo que falta se lee en un momento, rehacer la lista a medias solo la demora
    u64 left = s_read > read0 ? (osGetTime() - t0) * (u64)s_pending / (u64)(s_read - read0) : 0;
    if (guessed && left > GUESS_MIN_MS && !stop_reading()) {
        dlog("biblioteca: %d carpetas nuevas, %d con album supuesto, %lu ms", d.nfolders, guessed, (unsigned long)(osGetTime() - t0));
        publish(true, false);
    }

    u64 last = osGetTime();
    u32 every = PUBLISH_MS;
    for (int f = 0; f < d.nfolders && !stop_reading(); f++) {
        for (int i = d.folders[f].first; i != NONE && !stop_reading(); i = d.next[i]) {
            while (!stop_reading() && read_focus(&d)) {}
            if (!d.tried[i] && !stop_reading()) read_track(&d, i);
            u64 now = osGetTime();
            if (now - last < every || !s_dirty) continue;
            publish(true, true);
            last = osGetTime();
            // Con una SD lenta se guarda menos seguido
            every = (u32)(last - now) * 12 > PUBLISH_MS ? (u32)(last - now) * 12 : PUBLISH_MS;
        }
    }
    todo_free(&d);
}

// El recorrido espera a que la lista guardada esté a la vista: al abrir la app compite por la
// SD con el resto del arranque y la demoraba (medido en la 2DS)
static void wait_taken(void) {
    for (int i = 0; i < 200 && s_pub_ready && !s_abort; i++) svcSleepThread(10 * 1000000LL);
}

void local_scan(bool in_thread) {
    u64 t0 = osGetTime();
    s_running = true;
    s_read = 0;
    if (!s_seen) s_seen = (u8*)malloc(LOCAL_MAX_TRACKS);
    bool first = !s_loaded;
    if (!s_loaded) {
        s_loaded = true;
        bool old = false;
        if (localdb_load(INDEX_PATH, &s_list, &old)) {
            first = false;
            for (int i = 0; i < s_list.count; i++) s_pending += s_list.t[i].pending;
            note("biblioteca: indice con %d canciones en %lu ms", s_list.count, (unsigned long)(osGetTime() - t0));
            publish(true, false);
            s_unsaved = old;
            if (in_thread) wait_taken();
        }
        localdb_hash_build(&s_hash, s_list.t, s_list.count);
    }
    if (s_seen && s_hash.slots && R_SUCCEEDED(FSUSER_OpenArchive(&s_arch, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, "")))) {
        do {
            s_again = false;
            u64 t1 = osGetTime();
            if (!walk_all()) break;
            note("biblioteca: carpetas recorridas en %lu ms, %d canciones, %d fuera", (unsigned long)(osGetTime() - t1),
                 s_list.count, s_left_out);
            if (s_dirty || first) publish(true, worth_saving());
            first = false;
            read_pending();
        } while (s_again && !s_abort);
        FSUSER_CloseArchive(s_arch);
    }
    if (first && !s_abort) publish(true, false);   // sin acceso a la SD: lista vacía
    s_running = false;
    if (s_dirty || s_unsaved) publish(!s_abort, true);
    note("biblioteca: %d canciones, %d leidas, %d pendientes, %lu ms", s_list.count, s_read, s_pending,
         (unsigned long)(osGetTime() - t0));
    note_flush();
}
