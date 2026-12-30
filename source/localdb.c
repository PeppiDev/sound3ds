#include "localdb.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

// ---------------------------------------------------------------------------
// Textos
// ---------------------------------------------------------------------------

#define ARENA_CHUNK (32 * 1024)

static char* s_chunk = NULL;
static size_t s_chunk_left = 0;
static size_t s_text_bytes = 0;

// Textos repetidos (artistas y álbumes): tabla de punteros que crece al doble
static const char** s_uniq = NULL;
static uint32_t s_uniq_cap = 0, s_uniq_count = 0;

static uint32_t text_hash(const char* p) {
    uint32_t h = 2166136261u;
    while (*p) h = (h ^ (uint8_t)*p++) * 16777619u;
    return h;
}

uint32_t local_path_key(const char* p) {
    uint32_t h = 2166136261u;
    for (; *p; p++) {
        uint8_t c = (uint8_t)*p;
        if (c >= 'A' && c <= 'Z') c += 32;
        h = (h ^ c) * 16777619u;
    }
    return h;
}

const char* localdb_str(const char* s) {
    size_t n = strlen(s) + 1;
    if (n == 1) return "";
    if (n > ARENA_CHUNK / 4) return NULL;
    if (n > s_chunk_left) {
        char* c = (char*)malloc(ARENA_CHUNK);
        if (!c) return NULL;
        s_chunk = c;
        s_chunk_left = ARENA_CHUNK;
        s_text_bytes += ARENA_CHUNK;
    }
    char* out = s_chunk;
    memcpy(out, s, n);
    s_chunk += n;
    s_chunk_left -= n;
    return out;
}

static bool uniq_grow(void) {
    uint32_t cap = s_uniq_cap ? s_uniq_cap * 2 : 1024;
    const char** t = (const char**)calloc(cap, sizeof(*t));
    if (!t) return false;
    for (uint32_t i = 0; i < s_uniq_cap; i++) {
        if (!s_uniq[i]) continue;
        uint32_t k = text_hash(s_uniq[i]) & (cap - 1);
        while (t[k]) k = (k + 1) & (cap - 1);
        t[k] = s_uniq[i];
    }
    free(s_uniq);
    s_uniq = t;
    s_uniq_cap = cap;
    return true;
}

// Devuelve el texto único igual a s; si no existe agrega `s` mismo o una copia
static const char* uniq_get(const char* s, bool copy) {
    if (!*s) return "";
    if (s_uniq_count * 4 >= s_uniq_cap * 3 && !uniq_grow()) return NULL;
    uint32_t k = text_hash(s) & (s_uniq_cap - 1);
    while (s_uniq[k]) {
        if (s_uniq[k] == s || strcmp(s_uniq[k], s) == 0) return s_uniq[k];
        k = (k + 1) & (s_uniq_cap - 1);
    }
    const char* p = copy ? localdb_str(s) : s;
    if (!p) return NULL;
    s_uniq[k] = p;
    s_uniq_count++;
    return p;
}

const char* localdb_intern(const char* s) { return uniq_get(s, true); }

size_t localdb_text_bytes(void) { return s_text_bytes + s_uniq_cap * sizeof(char*); }

// ---------------------------------------------------------------------------
// Lista y búsqueda por ruta
// ---------------------------------------------------------------------------

static bool list_reserve(TrackList* l, int cap) {
    if (cap <= l->cap) return true;
    LocalTrack* g = (LocalTrack*)realloc(l->t, (size_t)cap * sizeof(LocalTrack));
    if (!g) return false;
    l->t = g;
    l->cap = cap;
    return true;
}

bool localdb_push(TrackList* l, const LocalTrack* t) {
    if (l->count >= LOCAL_MAX_TRACKS) return false;
    if (l->count == l->cap) {
        int cap = l->cap ? l->cap + l->cap / 2 : 512;
        if (cap > LOCAL_MAX_TRACKS) cap = LOCAL_MAX_TRACKS;
        if (!list_reserve(l, cap)) return false;
    }
    l->t[l->count++] = *t;
    return true;
}

#define HASH_SLOTS 32768        // potencia de 2, más del triple de LOCAL_MAX_TRACKS
#define HASH_EMPTY 0xFFFF

bool localdb_hash_build(TrackHash* h, const LocalTrack* t, int count) {
    if (!h->slots) h->slots = (uint16_t*)malloc(HASH_SLOTS * sizeof(uint16_t));
    if (!h->slots) return false;
    memset(h->slots, 0xFF, HASH_SLOTS * sizeof(uint16_t));
    for (int i = 0; i < count; i++) localdb_hash_add(h, t, i);
    return true;
}

void localdb_hash_add(TrackHash* h, const LocalTrack* t, int i) {
    if (!h->slots) return;
    uint32_t k = t[i].key & (HASH_SLOTS - 1);
    while (h->slots[k] != HASH_EMPTY) k = (k + 1) & (HASH_SLOTS - 1);
    h->slots[k] = (uint16_t)i;
}

int localdb_hash_find(const TrackHash* h, const LocalTrack* t, const char* path, uint32_t key) {
    if (!h->slots) return -1;
    uint32_t k = key & (HASH_SLOTS - 1);
    for (; h->slots[k] != HASH_EMPTY; k = (k + 1) & (HASH_SLOTS - 1)) {
        const LocalTrack* x = &t[h->slots[k]];
        if (x->key == key && (x->path == path || strcasecmp(x->path, path) == 0)) return h->slots[k];
    }
    return -1;
}

void localdb_hash_free(TrackHash* h) {
    free(h->slots);
    h->slots = NULL;
}

// ---------------------------------------------------------------------------
// Orden
// ---------------------------------------------------------------------------

// Las descargas sueltas primero (SoundCloud y las del servidor, que tienen su nombre como
// álbum y como artista del álbum), luego alfabético y al final las sin álbum
static int album_rank(const LocalTrack* t) {
    if (!t->album[0]) return 2;
    if (strcasecmp(t->album, LOCAL_SC_ALBUM) == 0) return 0;
    if (strcasecmp(t->album, t->album_artist) == 0 && strncasecmp(t->path, "sdmc:/music/", 12) == 0) {
        size_t n = strlen(t->album);
        const char* rest = t->path + 12;
        if (strncasecmp(rest, t->album, n) == 0 && rest[n] == '/' && !strchr(rest + n + 1, '/')) return 0;
    }
    return 1;
}

static int cmp_tracks(const void* a, const void* b) {
    const LocalTrack* ta = *(const LocalTrack* const*)a;
    const LocalTrack* tb = *(const LocalTrack* const*)b;
    int c;
    if (ta->album != tb->album || ta->album_artist != tb->album_artist || !strcasecmp(ta->album, ta->album_artist)) {
        c = album_rank(ta) - album_rank(tb);
        if (c) return c;
    }
    if (ta->album != tb->album) {
        c = strcasecmp(ta->album, tb->album);
        if (c) return c;
    }
    // Dentro del álbum: por número de pista (las que no tienen, al final) y título
    int na = ta->track_no > 0 ? ta->track_no : 100000, nb = tb->track_no > 0 ? tb->track_no : 100000;
    if (na != nb) return na < nb ? -1 : 1;
    c = strcasecmp(ta->title, tb->title);
    if (c) return c;
    if (ta->artist != tb->artist && (c = strcasecmp(ta->artist, tb->artist)) != 0) return c;
    return strcasecmp(ta->path, tb->path);   // siempre el mismo orden, venga de donde venga la lista
}

const LocalTrack** localdb_sort(const LocalTrack* t, int count) {
    const LocalTrack** o = (const LocalTrack**)malloc((size_t)(count > 0 ? count : 1) * sizeof(*o));
    if (!o) return NULL;
    bool sorted = true;
    for (int i = 0; i < count; i++) {
        o[i] = &t[i];
        if (sorted && i > 0 && cmp_tracks(&o[i - 1], &o[i]) > 0) sorted = false;
    }
    if (!sorted) qsort(o, (size_t)count, sizeof(*o), cmp_tracks);
    return o;
}

LocalTrack* localdb_flatten(const LocalTrack** order, int count) {
    LocalTrack* t = (LocalTrack*)malloc((size_t)(count > 0 ? count : 1) * sizeof(LocalTrack));
    for (int i = 0; t && i < count; i++) t[i] = *order[i];
    return t;
}

// ---------------------------------------------------------------------------
// Índice en la SD
//   cabecera de 32 bytes, `count` registros de 40 bytes y los textos en UTF-8
//   terminados en cero; los registros guardan la posición de cada texto.
// ---------------------------------------------------------------------------

#define INDEX_MAGIC   0x494C3353u   // "S3LI"
#define INDEX_VERSION 3

typedef struct {
    uint32_t magic, version, rec_size, count;
    uint32_t text_size;     // múltiplo de 4
    uint32_t sum;           // de los registros y los textos
    uint32_t reserved[2];
} IndexHeader;

typedef struct {
    uint32_t path, title, artist, album, album_artist;
    uint32_t duration_ms, cover_off, cover_len, file_size;
    uint16_t track_no, flags;
} IndexRec;

enum { IDX_AAC = 1, IDX_FLAC = 2, IDX_PENDING = 4 };

_Static_assert(sizeof(IndexHeader) == 32 && sizeof(IndexRec) == 40, "formato del índice");

static uint32_t sum_words(uint32_t h, const void* data, size_t bytes) {
    const uint32_t* w = (const uint32_t*)data;
    for (size_t i = 0; i < bytes / 4; i++) h = (h ^ w[i]) * 16777619u;
    return h;
}

// 1.0.0 y anteriores: cabecera de 16 bytes y registros con los textos en arreglos fijos
#define INDEX_V2_REC 632

static bool load_v2(FILE* f, uint32_t count, TrackList* out) {
    enum { BATCH = 32 };
    uint8_t* buf = (uint8_t*)malloc(BATCH * INDEX_V2_REC);
    if (!buf) return false;
    bool ok = true;
    for (uint32_t done = 0; ok && done < count;) {
        uint32_t n = count - done < BATCH ? count - done : BATCH;
        if (fread(buf, INDEX_V2_REC, n, f) != n) { ok = false; break; }
        for (uint32_t i = 0; ok && i < n; i++) {
            char* r = (char*)buf + i * INDEX_V2_REC;
            uint32_t num[5];
            memcpy(num, r + 608, sizeof(num));
            r[255] = r[383] = r[447] = r[543] = r[607] = '\0';
            LocalTrack t = {
                .path = localdb_str(r), .title = localdb_str(r + 256), .artist = localdb_intern(r + 384),
                .album = localdb_intern(r + 448), .album_artist = localdb_intern(r + 544),
                .duration_ms = num[1], .cover_off = num[2], .cover_len = num[3], .file_size = num[4],
                .track_no = (int32_t)num[0] < 0 ? 0 : num[0] > 0xFFFF ? 0xFFFF : (uint16_t)num[0],
                .is_aac = r[628] != 0, .is_flac = r[629] != 0,
            };
            ok = t.path && t.title && t.artist && t.album && t.album_artist && t.path[0];
            if (!ok) break;
            t.key = local_path_key(t.path);
            ok = localdb_push(out, &t);
        }
        done += n;
    }
    free(buf);
    return ok;
}

static bool load_v3(FILE* f, const IndexHeader* h, TrackList* out) {
    size_t rec_bytes = h->count * sizeof(IndexRec);
    IndexRec* recs = (IndexRec*)malloc(rec_bytes);
    char* text = (char*)malloc(h->text_size);   // se queda en memoria: las canciones apuntan aquí
    bool ok = recs && text && list_reserve(out, (int)h->count) && fread(recs, 1, rec_bytes, f) == rec_bytes &&
              fread(text, 1, h->text_size, f) == h->text_size && text[h->text_size - 1] == '\0' &&
              sum_words(sum_words(0, recs, rec_bytes), text, h->text_size) == h->sum;
    const uint32_t top = h->text_size;
    for (uint32_t i = 0; ok && i < h->count; i++) {
        const IndexRec* r = &recs[i];
        ok = r->path < top && r->title < top && r->artist < top && r->album < top && r->album_artist < top;
    }
    if (!ok) {
        free(recs);
        free(text);
        return false;
    }
    s_text_bytes += h->text_size;
    // Artistas y álbumes ya vienen una sola vez en el archivo: basta mirar cuando cambian
    uint32_t last[3] = { 0, 0, 0 };
    const char* lastp[3] = { "", "", "" };
    for (uint32_t i = 0; i < h->count; i++) {
        const IndexRec* r = &recs[i];
        const uint32_t off[3] = { r->artist, r->album, r->album_artist };
        for (int k = 0; k < 3; k++) {
            if (off[k] == last[k] && i > 0) continue;
            const char* p = uniq_get(text + off[k], false);
            last[k] = off[k];
            lastp[k] = p ? p : text + off[k];
        }
        out->t[out->count++] = (LocalTrack){
            .path = text + r->path, .title = text + r->title, .artist = lastp[0], .album = lastp[1],
            .album_artist = lastp[2], .key = local_path_key(text + r->path), .duration_ms = r->duration_ms,
            .cover_off = r->cover_off, .cover_len = r->cover_len, .file_size = r->file_size, .track_no = r->track_no,
            .is_aac = (r->flags & IDX_AAC) != 0, .is_flac = (r->flags & IDX_FLAC) != 0,
            .pending = (r->flags & IDX_PENDING) != 0,
        };
    }
    free(recs);
    return true;
}

static bool load_file(const char* file, TrackList* out, bool* old_format) {
    FILE* f = fopen(file, "rb");
    if (!f) return false;
    IndexHeader h;
    bool ok = false;
    out->count = 0;
    if (fread(&h, 1, 16, f) == 16 && h.magic == INDEX_MAGIC && h.count > 0 && h.count <= LOCAL_MAX_TRACKS) {
        if (h.version == 2 && h.rec_size == INDEX_V2_REC) {
            ok = load_v2(f, h.count, out);
            if (ok) *old_format = true;
        } else if (h.version == INDEX_VERSION && h.rec_size == sizeof(IndexRec) &&
                   fread((uint8_t*)&h + 16, 1, sizeof(h) - 16, f) == sizeof(h) - 16 && h.text_size >= 4 &&
                   h.text_size % 4 == 0 && h.text_size <= LOCAL_MAX_TRACKS * 700u) {
            ok = load_v3(f, &h, out);
        }
    }
    fclose(f);
    if (!ok) out->count = 0;
    return ok;
}

bool localdb_load(const char* file, TrackList* out, bool* old_format) {
    *old_format = false;
    if (load_file(file, out, old_format)) return true;
    // Un corte entre borrar el índice y renombrar el nuevo deja solo el temporal
    char tmp[128];
    snprintf(tmp, sizeof(tmp), "%s.tmp", file);
    if (!load_file(tmp, out, old_format)) return false;
    *old_format = true;
    return true;
}

// Textos ya puestos en el archivo (por puntero: los repetidos son el mismo)
typedef struct { const char* p; uint32_t off; } Placed;

typedef struct {
    char* text;
    uint32_t size, cap;
    Placed* seen;
    uint32_t mask;
} TextOut;

static uint32_t text_put(TextOut* o, const char* s, bool shared) {
    if (!*s) return 0;   // la posición 0 es siempre un texto vacío
    uint32_t k = 0;
    if (shared) {
        k = (uint32_t)(((uintptr_t)s >> 1) * 2654435761u) & o->mask;
        while (o->seen[k].p) {
            if (o->seen[k].p == s) return o->seen[k].off;
            k = (k + 1) & o->mask;
        }
    }
    uint32_t n = (uint32_t)strlen(s) + 1, off = o->size;
    if (off + n > o->cap) return 0;   // no pasa: la medida previa cuenta todos los textos
    memcpy(o->text + off, s, n);
    o->size += n;
    if (shared) o->seen[k] = (Placed){ s, off };
    return off;
}

bool localdb_save(const char* file, const LocalTrack** order, int count) {
    char tmp[128];
    snprintf(tmp, sizeof(tmp), "%s.tmp", file);
    if (count == 0) {
        remove(tmp);
        remove(file);
        return true;
    }
    // Medida por exceso de los textos: se cuentan de nuevo cuando cambian de una canción a otra
    size_t cap = 8;
    uint32_t distinct = 0;
    for (int i = 0; i < count; i++) {
        const LocalTrack *t = order[i], *q = i > 0 ? order[i - 1] : NULL;
        cap += strlen(t->path) + strlen(t->title) + 2;
        if (!q || q->artist != t->artist) { cap += strlen(t->artist) + 1; distinct++; }
        if (!q || q->album != t->album) { cap += strlen(t->album) + 1; distinct++; }
        if (!q || q->album_artist != t->album_artist) { cap += strlen(t->album_artist) + 1; distinct++; }
    }
    uint32_t slots = 64;
    while (slots < distinct * 2) slots <<= 1;
    size_t rec_bytes = (size_t)count * sizeof(IndexRec);
    uint8_t* blob = (uint8_t*)malloc(sizeof(IndexHeader) + rec_bytes + cap + 4);
    TextOut o = { .size = 1, .cap = (uint32_t)cap, .seen = (Placed*)calloc(slots, sizeof(Placed)), .mask = slots - 1 };
    if (!blob || !o.seen) {
        free(blob);
        free(o.seen);
        return false;
    }
    IndexRec* recs = (IndexRec*)(blob + sizeof(IndexHeader));
    o.text = (char*)recs + rec_bytes;
    o.text[0] = '\0';
    for (int i = 0; i < count; i++) {
        const LocalTrack* t = order[i];
        recs[i] = (IndexRec){
            .path = text_put(&o, t->path, false), .title = text_put(&o, t->title, false),
            .artist = text_put(&o, t->artist, true), .album = text_put(&o, t->album, true),
            .album_artist = text_put(&o, t->album_artist, true), .duration_ms = t->duration_ms,
            .cover_off = t->cover_off, .cover_len = t->cover_len, .file_size = t->file_size, .track_no = t->track_no,
            .flags = (uint16_t)((t->is_aac ? IDX_AAC : 0) | (t->is_flac ? IDX_FLAC : 0) | (t->pending ? IDX_PENDING : 0)),
        };
    }
    free(o.seen);
    do o.text[o.size++] = '\0'; while (o.size % 4);
    IndexHeader h = { .magic = INDEX_MAGIC, .version = INDEX_VERSION, .rec_size = sizeof(IndexRec),
                      .count = (uint32_t)count, .text_size = o.size,
                      .sum = sum_words(0, recs, rec_bytes + o.size) };
    memcpy(blob, &h, sizeof(h));

    // Primero a un temporal y luego se renombra: un corte nunca deja el índice a medias
    size_t total = sizeof(h) + rec_bytes + o.size;
    FILE* f = fopen(tmp, "wb");
    bool ok = f && fwrite(blob, 1, total, f) == total;
    if (f) ok = fclose(f) == 0 && ok;
    free(blob);
    if (!ok) {
        remove(tmp);
        return false;
    }
    remove(file);
    return rename(tmp, file) == 0;
}
