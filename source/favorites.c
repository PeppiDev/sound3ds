#include "favorites.h"
#include "local.h"
#include "debuglog.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define FAV_MAX LOCAL_MAX_TRACKS

// Se consulta una vez por cada canción de la lista: la búsqueda va por tabla hash
typedef struct { char* path; uint32_t key; } Fav;

static Fav* s_favs = NULL;
static int s_count = 0, s_cap = 0;
static uint16_t* s_slots = NULL;    // posición en s_favs + 1; 0 = libre
static uint32_t s_mask = 0;
static uint32_t s_gen = 1;

static int find_key(const char* path, uint32_t key) {
    if (s_count == 0 || !s_slots) return -1;
    for (uint32_t k = key & s_mask; s_slots[k]; k = (k + 1) & s_mask) {
        const Fav* f = &s_favs[s_slots[k] - 1];
        if (f->key == key && strcasecmp(f->path, path) == 0) return s_slots[k] - 1;
    }
    return -1;
}

static int find(const char* path) {
    return s_count ? find_key(path, local_path_key(path)) : -1;
}

static void slot_add(int i) {
    uint32_t k = s_favs[i].key & s_mask;
    while (s_slots[k]) k = (k + 1) & s_mask;
    s_slots[k] = (uint16_t)(i + 1);
}

// Rehace la tabla con lugar de sobra. false sin memoria.
static bool rehash(int want) {
    uint32_t n = 64;
    while (n < (uint32_t)want * 2) n <<= 1;
    if (n != s_mask + 1 || !s_slots) {
        uint16_t* g = (uint16_t*)malloc(n * sizeof(uint16_t));
        if (!g) return false;
        free(s_slots);
        s_slots = g;
        s_mask = n - 1;
    }
    memset(s_slots, 0, n * sizeof(uint16_t));
    for (int i = 0; i < s_count; i++) slot_add(i);
    return true;
}

static bool add(const char* path) {
    if (s_count >= FAV_MAX) return false;
    if (s_count == s_cap) {
        int cap = s_cap ? s_cap * 2 : 32;
        Fav* g = (Fav*)realloc(s_favs, (size_t)cap * sizeof(Fav));
        if (!g) return false;
        s_favs = g;
        s_cap = cap;
        if (!rehash(cap)) return false;
    }
    char* p = strdup(path);
    if (!p) return false;
    s_favs[s_count] = (Fav){ p, local_path_key(p) };
    slot_add(s_count++);
    return true;
}

static void save(void) {
    mkdir("sdmc:/3ds", 0777);
    mkdir("sdmc:/3ds/sound3ds", 0777);
    FILE* f = fopen(FAVORITES_PATH ".tmp", "w");
    if (!f) return;
    for (int i = 0; i < s_count; i++) fprintf(f, "%s\n", s_favs[i].path);
    fclose(f);
    remove(FAVORITES_PATH);
    rename(FAVORITES_PATH ".tmp", FAVORITES_PATH);
}

void favorites_init(void) {
    FILE* f = fopen(FAVORITES_PATH, "r");
    if (!f) return;
    char line[512];
    while (s_count < FAV_MAX && fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (line[0] && find(line) < 0) add(line);
    }
    fclose(f);
    dlog("favoritos: %d", s_count);
}

bool favorites_has(const char* path) {
    return path && find(path) >= 0;
}

bool favorites_has_track(const LocalTrack* t) {
    return find_key(t->path, t->key) >= 0;
}

bool favorites_toggle(const char* path) {
    int i = find(path);
    if (i >= 0) {
        free(s_favs[i].path);
        memmove(&s_favs[i], &s_favs[i + 1], (size_t)(s_count - i - 1) * sizeof(Fav));
        s_count--;
        rehash(s_cap);
    } else {
        add(path);
    }
    s_gen++;
    save();
    return i < 0;
}

int favorites_count(void) {
    return s_count;
}

uint32_t favorites_generation(void) {
    return s_gen;
}
