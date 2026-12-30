// Prueba en el PC del índice de la biblioteca local (localdb.c) y del lector de
// etiquetas (tags.c). Uso: tests/host/run_library.sh
#include "localdb.h"
#include "tags.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int s_fail = 0;
#define CHECK(c) do { if (!(c)) { printf("FALLA %s:%d: %s\n", __FILE__, __LINE__, #c); s_fail++; } } while (0)

static LocalTrack make_track(int i) {
    char path[256], title[64], artist[32], album[32];
    snprintf(path, sizeof(path), "sdmc:/music/Álbum %d/%05d - canción.mp3", i / 12, i);
    snprintf(title, sizeof(title), "Canción %d", i);
    snprintf(artist, sizeof(artist), "Artista %d", i / 36);
    snprintf(album, sizeof(album), "Álbum %d", i / 12);
    LocalTrack t = { .path = localdb_str(path), .title = localdb_str(title), .artist = localdb_intern(artist),
                     .album = localdb_intern(i % 50 ? album : ""), .album_artist = localdb_intern(artist),
                     .duration_ms = 1000u + (uint32_t)i, .cover_off = 77, .cover_len = (uint32_t)(i % 3),
                     .file_size = 5000u + (uint32_t)i, .track_no = (uint16_t)(i % 12 + 1), .is_flac = i % 5 == 0,
                     .is_aac = i % 7 == 1, .pending = i % 11 == 0 };
    t.key = local_path_key(t.path);
    return t;
}

static bool same(const LocalTrack* a, const LocalTrack* b, bool pending) {
    return !strcmp(a->path, b->path) && !strcmp(a->title, b->title) && !strcmp(a->artist, b->artist) &&
           !strcmp(a->album, b->album) && !strcmp(a->album_artist, b->album_artist) && a->key == b->key &&
           a->duration_ms == b->duration_ms && a->cover_off == b->cover_off && a->cover_len == b->cover_len &&
           a->file_size == b->file_size && a->track_no == b->track_no && a->is_aac == b->is_aac &&
           a->is_flac == b->is_flac && (!pending || a->pending == b->pending);
}

static long read_all(const char* path, uint8_t** out) {
    FILE* f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    rewind(f);
    *out = malloc((size_t)n + 1);
    if (fread(*out, 1, (size_t)n, f) != (size_t)n) n = -1;
    fclose(f);
    return n;
}

static void write_all(const char* path, const uint8_t* d, long n) {
    FILE* f = fopen(path, "wb");
    fwrite(d, 1, (size_t)n, f);
    fclose(f);
}

static void test_index(const char* dir) {
    char file[512], tmp[520];
    snprintf(file, sizeof(file), "%s/library.idx", dir);
    snprintf(tmp, sizeof(tmp), "%s.tmp", file);
    TrackList l = { 0 }, r = { 0 };
    bool old;
    for (int i = 0; i < LOCAL_MAX_TRACKS; i++) {
        LocalTrack t = make_track((i * 7919) % LOCAL_MAX_TRACKS);
        CHECK(localdb_push(&l, &t));
    }
    LocalTrack extra = make_track(LOCAL_MAX_TRACKS);
    CHECK(!localdb_push(&l, &extra) && l.count == LOCAL_MAX_TRACKS);

    TrackHash h = { 0 };
    CHECK(localdb_hash_find(&h, l.t, extra.path, extra.key) == -1);   // vacía
    CHECK(localdb_hash_build(&h, l.t, l.count));
    for (int i = 0; i < l.count; i++) if (localdb_hash_find(&h, l.t, l.t[i].path, l.t[i].key) != i) { CHECK(!"hash"); break; }
    CHECK(localdb_hash_find(&h, l.t, extra.path, extra.key) == -1);

    const LocalTrack** o = localdb_sort(l.t, l.count);
    LocalTrack* flat = localdb_flatten(o, l.count);
    CHECK(localdb_save(file, o, l.count));
    CHECK(localdb_load(file, &r, &old) && !old && r.count == l.count);
    for (int i = 0; i < r.count; i++) if (!same(&flat[i], &r.t[i], true)) { CHECK(!"ida y vuelta"); break; }

    // Dañado o cortado: se rechaza sin leer fuera de lugar
    uint8_t* d;
    long n = read_all(file, &d);
    printf("indice de %d canciones: %ld KB\n", l.count, n / 1024);
    for (int k = 0; k < 60; k++) {
        long at = 8 + (long)((uint64_t)rand() * (uint64_t)(n - 8) / ((uint64_t)RAND_MAX + 1));
        uint8_t was = d[at];
        d[at] ^= (uint8_t)(1 << (k % 8));
        write_all(file, d, n);
        bool ok = localdb_load(file, &r, &old);
        if (ok && !(at >= 24 && at < 32)) { printf("byte %ld: ", at); CHECK(!"aceptó un índice dañado"); }
        d[at] = was;
        write_all(file, d, n * k / 60);
        CHECK(!localdb_load(file, &r, &old));
    }
    // Corte de luz entre borrar el viejo y renombrar el nuevo
    remove(file);
    write_all(tmp, d, n);
    CHECK(localdb_load(file, &r, &old) && old && r.count == l.count);
    remove(tmp);
    CHECK(!localdb_load(file, &r, &old));

    // Índice de la 1.0.0
    enum { V2 = 400 };
    uint8_t* v2 = calloc(1, 16 + V2 * 632);
    uint32_t head[4] = { 0x494C3353, 2, 632, V2 };
    memcpy(v2, head, 16);
    for (int i = 0; i < V2; i++) {
        char* p = (char*)v2 + 16 + i * 632;
        const LocalTrack* t = &flat[i];
        strcpy(p, t->path); strcpy(p + 256, t->title); strcpy(p + 384, t->artist);
        strcpy(p + 448, t->album); strcpy(p + 544, t->album_artist);
        uint32_t num[5] = { t->track_no, t->duration_ms, t->cover_off, t->cover_len, t->file_size };
        memcpy(p + 608, num, 20);
        p[628] = t->is_aac; p[629] = t->is_flac;
    }
    write_all(file, v2, 16 + V2 * 632);
    CHECK(localdb_load(file, &r, &old) && old && r.count == V2);
    for (int i = 0; i < r.count; i++) if (!same(&flat[i], &r.t[i], false)) { CHECK(!"v2"); break; }
    write_all(file, v2, 16 + V2 * 632 - 1);
    CHECK(!localdb_load(file, &r, &old));
    remove(file);
    free(v2); free(d); free(o); free(flat); free(l.t); free(r.t);
    localdb_hash_free(&h);
}

static uint32_t fill_file(void* ctx, uint32_t pos, uint8_t* buf, uint32_t n) {
    fseek((FILE*)ctx, (long)pos, SEEK_SET);
    return (uint32_t)fread(buf, 1, n, (FILE*)ctx);
}

// Imprime las etiquetas de cada archivo, una línea por archivo (para comparar)
static void print_tags(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    uint32_t size = (uint32_t)ftell(f);
    uint8_t buf[4096];
    TagReader r = { .fill = fill_file, .ctx = f, .buf = buf, .win = sizeof(buf) };
    TagInfo t;
    size_t n = strlen(path);
    tags_read(&r, n > 5 && !strcmp(path + n - 5, ".flac"), size, &t);
    printf("%s|%s|%s|%s|%s|%d|%u|%u|%u\n", path, t.title, t.artist, t.album, t.album_artist, t.track_no,
           t.duration_ms, t.cover_off, t.cover_len);
    fclose(f);
}

int main(int argc, char** argv) {
    if (argc > 2 && !strcmp(argv[1], "tags")) {
        for (int i = 2; i < argc; i++) print_tags(argv[i]);
        return 0;
    }
    test_index(argc > 1 ? argv[1] : ".");
    puts(s_fail ? "FALLO" : "OK");
    return s_fail != 0;
}
