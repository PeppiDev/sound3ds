#include "lyrics.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MAX_BYTES (192 * 1024)   // más que esto no es una letra
#define MAX_LINES 2000

// ---------------------------------------------------------------------------
// Texto a UTF-8
// ---------------------------------------------------------------------------

static size_t put_utf8(char* out, uint32_t cp) {
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) { out[0] = (char)(0xC0 | cp >> 6); out[1] = (char)(0x80 | (cp & 0x3F)); return 2; }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | cp >> 12);
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | cp >> 18);
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

static bool valid_utf8(const uint8_t* p, size_t n) {
    for (size_t i = 0; i < n;) {
        uint8_t c = p[i];
        size_t len = c < 0x80 ? 1 : (c >= 0xC2 && c < 0xE0) ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c >= 0xF0 && c < 0xF5) ? 4 : 0;
        if (!len || i + len > n) return false;
        for (size_t k = 1; k < len; k++) if ((p[i + k] & 0xC0) != 0x80) return false;
        i += len;
    }
    return true;
}

// Codificaciones de ID3: 0 Latin-1, 1 UTF-16 con BOM, 2 UTF-16 big endian, 3 UTF-8; -1 = averiguar.
// Devuelve memoria nueva terminada en 0.
static char* to_utf8(const uint8_t* p, size_t n, int enc) {
    bool big = enc == 2;
    if (n >= 2 && enc != 0 && enc != 3 && ((p[0] == 0xFF && p[1] == 0xFE) || (p[0] == 0xFE && p[1] == 0xFF))) {
        big = p[0] == 0xFE;
        enc = 1;
        p += 2;
        n -= 2;
    }
    if (n >= 3 && enc != 1 && enc != 2 && memcmp(p, "\xEF\xBB\xBF", 3) == 0) { p += 3; n -= 3; enc = 3; }
    // Muchos programas dicen Latin-1 y escriben UTF-8
    if (enc == -1 || enc == 0 || enc == 3) enc = valid_utf8(p, n) ? 3 : 0;

    char* out = malloc(n * 2 + 4);
    if (!out) return NULL;
    size_t o = 0;
    if (enc == 3) {
        memcpy(out, p, n);
        o = n;
    } else if (enc == 0) {
        for (size_t i = 0; i < n; i++) o += put_utf8(out + o, p[i]);
    } else {
        for (size_t i = 0; i + 1 < n; i += 2) {
            uint32_t cp = big ? (uint32_t)p[i] << 8 | p[i + 1] : (uint32_t)p[i + 1] << 8 | p[i];
            if (cp >= 0xD800 && cp < 0xDC00 && i + 3 < n) {
                uint32_t lo = big ? (uint32_t)p[i + 2] << 8 | p[i + 3] : (uint32_t)p[i + 3] << 8 | p[i + 2];
                if (lo >= 0xDC00 && lo < 0xE000) { cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); i += 2; }
            }
            if (cp >= 0xD800 && cp < 0xE000) continue;
            o += put_utf8(out + o, cp);
        }
    }
    out[o] = 0;
    // Un 0 en medio cortaría la letra
    for (size_t i = 0; i < o; i++) if (!out[i]) out[i] = '\n';
    return out;
}

// ---------------------------------------------------------------------------
// LRC
// ---------------------------------------------------------------------------

// "mm:ss", "mm:ss.xx", "mm:ss.xxx" o "mm:ss:xx" hasta `close`. Devuelve lo que sigue, o NULL.
static const char* parse_time(const char* p, char close, uint32_t* ms) {
    if (!isdigit((unsigned char)*p)) return NULL;
    uint32_t m = 0, s = 0, frac = 0, scale = 1000;
    int digits = 0;
    while (isdigit((unsigned char)*p) && digits++ < 4) m = m * 10 + (uint32_t)(*p++ - '0');
    if (*p++ != ':' || !isdigit((unsigned char)*p)) return NULL;
    for (digits = 0; isdigit((unsigned char)*p) && digits < 2; digits++) s = s * 10 + (uint32_t)(*p++ - '0');
    if (*p == '.' || *p == ':' || *p == ',') {
        p++;
        while (isdigit((unsigned char)*p)) {
            if (scale > 1) { scale /= 10; frac += (uint32_t)(*p - '0') * scale; }
            p++;
        }
    }
    if (*p != close) return NULL;
    *ms = (m * 60 + s) * 1000 + frac;
    return p + 1;
}

static bool add_line(Lyrics* ly, int* cap, uint32_t ms, const char* text) {
    if (ly->count >= MAX_LINES) return false;
    if (ly->count == *cap) {
        int nc = *cap ? *cap * 2 : 64;
        LyricLine* n = realloc(ly->lines, (size_t)nc * sizeof(LyricLine));
        if (!n) return false;
        ly->lines = n;
        *cap = nc;
    }
    ly->lines[ly->count++] = (LyricLine){ ms, text };
    return true;
}

// Orden estable por tiempo (las repeticiones "[00:10][01:20]estribillo" llegan mezcladas)
static void sort_lines(LyricLine* v, int n) {
    LyricLine* tmp = malloc((size_t)n * sizeof(LyricLine));
    if (!tmp) return;
    for (int w = 1; w < n; w *= 2) {
        for (int a = 0; a < n; a += 2 * w) {
            int m = a + w < n ? a + w : n, e = a + 2 * w < n ? a + 2 * w : n, i = a, j = m, k = a;
            while (i < m || j < e) tmp[k++] = j >= e || (i < m && v[i].ms <= v[j].ms) ? v[i++] : v[j++];
        }
        memcpy(v, tmp, (size_t)n * sizeof(LyricLine));
    }
    free(tmp);
}

// Quita las marcas por palabra "<mm:ss.xx>" y los espacios de los extremos
static char* clean_line(char* s) {
    char* w = s;
    for (const char* r = s; *r;) {
        uint32_t ms;
        const char* next = *r == '<' ? parse_time(r + 1, '>', &ms) : NULL;
        if (next) { r = next; continue; }
        *w++ = *r == '\t' ? ' ' : *r;
        r++;
    }
    while (w > s && w[-1] == ' ') w--;
    *w = 0;
    while (*s == ' ') s++;
    return s;
}

// Separa el texto en líneas. Se queda con `buf` (memoria de malloc) aunque falle.
static bool parse_text(char* buf, Lyrics* out) {
    memset(out, 0, sizeof(*out));
    if (!buf) return false;
    out->buf = buf;

    // ¿Tiene tiempos? Basta con una línea que empiece por uno
    bool synced = false;
    for (const char* p = buf; p && *p; p = strpbrk(p, "\r\n"), p = p ? p + strspn(p, "\r\n") : NULL) {
        uint32_t ms;
        while (*p == ' ') p++;
        if (*p == '[' && parse_time(p + 1, ']', &ms)) { synced = true; break; }
    }

    int cap = 0;
    long offset = 0;
    for (char* p = buf; p;) {
        char* line = p;
        size_t len = strcspn(p, "\r\n");
        char sep = p[len];
        p = sep ? p + len + (sep == '\r' && p[len + 1] == '\n' ? 2 : 1) : NULL;
        line[len] = 0;
        while (*line == ' ') line++;
        if (!synced) {
            char* t = clean_line(line);
            // Una sola línea en blanco entre estrofas, y ninguna al principio
            if (!*t && (out->count == 0 || !*out->lines[out->count - 1].text)) continue;
            if (!add_line(out, &cap, 0, t)) break;
            continue;
        }
        uint32_t stamps[32];
        int n = 0;
        const char* q = line;
        while (*q == '[' && n < 32) {
            const char* next = parse_time(q + 1, ']', &stamps[n]);
            if (!next) break;
            n++;
            q = next;
            while (*q == ' ') q++;
        }
        if (n == 0) {
            if (strncasecmp(line, "[offset:", 8) == 0) offset = strtol(line + 8, NULL, 10);
            continue;   // [ar:...], [ti:...] y otras etiquetas
        }
        char* t = clean_line((char*)q);
        for (int i = 0; i < n; i++) if (!add_line(out, &cap, stamps[i], t)) break;
    }
    while (!synced && out->count > 0 && !*out->lines[out->count - 1].text) out->count--;

    bool any = false;
    for (int i = 0; i < out->count; i++) {
        any = any || *out->lines[i].text;
        // [offset:+500] adelanta la letra medio segundo
        long t = (long)out->lines[i].ms - offset;
        if (synced) out->lines[i].ms = t > 0 ? (uint32_t)t : 0;
    }
    if (!any) { lyrics_free(out); return false; }
    out->synced = synced;
    if (synced) sort_lines(out->lines, out->count);
    return true;
}

// ---------------------------------------------------------------------------
// De dónde sale
// ---------------------------------------------------------------------------

static uint8_t* read_block(FILE* f, long pos, size_t len) {
    if (len == 0 || len > MAX_BYTES || fseek(f, pos, SEEK_SET) != 0) return NULL;
    uint8_t* b = malloc(len);
    if (b && fread(b, 1, len, f) != len) { free(b); b = NULL; }
    return b;
}

static bool read_lrc_file(const char* song, Lyrics* out) {
    char path[300];
    const char* dot = strrchr(song, '.');
    const char* slash = strrchr(song, '/');
    size_t stem = dot && (!slash || dot > slash) ? (size_t)(dot - song) : strlen(song);
    if (stem + 5 > sizeof(path)) return false;
    memcpy(path, song, stem);
    strcpy(path + stem, ".lrc");
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    uint8_t* b = size > 0 ? read_block(f, 0, (size_t)size) : NULL;
    fclose(f);
    if (!b) return false;
    char* text = to_utf8(b, (size_t)size, -1);
    free(b);
    if (parse_text(text, out)) return true;
    return false;
}

static size_t syncsafe(const uint8_t* p) {
    return (size_t)(p[0] & 0x7F) << 21 | (size_t)(p[1] & 0x7F) << 14 | (size_t)(p[2] & 0x7F) << 7 | (p[3] & 0x7F);
}

static uint32_t be32(const uint8_t* p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint32_t le32(const uint8_t* p) {
    return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
}

// Largo de un texto ID3 (con su terminador) desde i; no pasa de n
static size_t text_end(const uint8_t* b, size_t i, size_t n, bool wide, size_t* len) {
    size_t s = i;
    if (wide) {
        while (i + 1 < n && (b[i] || b[i + 1])) i += 2;
        *len = i - s;
        return i + 2 < n ? i + 2 : n;
    }
    while (i < n && b[i]) i++;
    *len = i - s;
    return i + 1 < n ? i + 1 : n;
}

// USLT: codificación, idioma (3), descripción y el texto
static bool parse_uslt(const uint8_t* b, size_t n, Lyrics* out) {
    if (n < 5) return false;
    size_t len, i = text_end(b, 4, n, b[0] == 1 || b[0] == 2, &len);
    return i < n && parse_text(to_utf8(b + i, n - i, b[0]), out);
}

// SYLT: codificación, idioma (3), unidad del tiempo, tipo, descripción y pares texto + tiempo
static bool parse_sylt(const uint8_t* b, size_t n, Lyrics* out) {
    if (n < 7 || b[4] != 2) return false;   // solo en milisegundos (1 = cuadros MPEG)
    bool wide = b[0] == 1 || b[0] == 2;
    size_t len, i = text_end(b, 6, n, wide, &len);
    // Se pasa a LRC, que ya sabe ordenar y limpiar. Una sílaba sin salto de línea delante
    // continúa la línea anterior.
    size_t cap = n * 3 + 64, o = 0;
    char* lrc = NULL;
    // Cada par agrega como mucho su texto en UTF-8 y una marca de 14 caracteres
    size_t pairs = 0;
    for (size_t k = i; k < n; pairs++) k = text_end(b, k, n, wide, &len) + 4;
    cap += pairs * 16;
    lrc = malloc(cap);
    if (!lrc) return false;
    bool by_line = false;   // ¿marca los saltos de línea? Si no, cada par es una línea
    for (size_t k = i; k < n && !by_line;) {
        size_t s = k;
        k = text_end(b, k, n, wide, &len) + 4;
        for (size_t c = 0; c < len && !by_line; c++) by_line = b[s + c] == '\n' && (!wide || (c + 1 < len || c > 0));
    }
    while (i < n) {
        size_t s = i;
        i = text_end(b, i, n, wide, &len);
        if (i + 4 > n) break;
        uint32_t ms = be32(b + i);
        i += 4;
        char* t = to_utf8(b + s, len, b[0]);
        if (!t) break;
        const char* q = t;
        bool brk = o == 0 || !by_line || *q == '\n' || *q == '\r';
        q += strspn(q, "\r\n");
        if (brk) {
            if (ms > 5999999) ms = 5999999;
            o += (size_t)snprintf(lrc + o, cap - o, "\n[%02u:%02u.%03u]", (unsigned)(ms / 60000), (unsigned)(ms / 1000 % 60),
                                  (unsigned)(ms % 1000));
        }
        for (; *q && o + 1 < cap; q++) lrc[o++] = *q == '\n' || *q == '\r' ? ' ' : *q;
        free(t);
    }
    lrc[o] = 0;
    return parse_text(lrc, out);
}

static size_t undo_unsync(uint8_t* b, size_t n) {
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        b[o++] = b[i];
        if (b[i] == 0xFF && i + 1 < n && b[i + 1] == 0) i++;
    }
    return o;
}

static bool read_id3(FILE* f, Lyrics* out) {
    uint8_t h[10];
    fseek(f, 0, SEEK_SET);
    if (fread(h, 1, 10, f) != 10 || memcmp(h, "ID3", 3) != 0 || h[3] < 2 || h[3] > 4) return false;
    int ver = h[3];
    bool tag_unsync = h[5] & 0x80;
    long end = 10 + (long)syncsafe(h + 6), pos = 10;
    if ((h[5] & 0x40) && ver >= 3) {
        uint8_t e[4];
        if (fread(e, 1, 4, f) != 4) return false;
        pos += (long)(ver == 4 ? syncsafe(e) : be32(e) + 4);
    }
    int hdr = ver == 2 ? 6 : 10;
    bool have = false;
    while (pos + hdr <= end) {
        uint8_t fr[10] = { 0 };
        fseek(f, pos, SEEK_SET);
        if (fread(fr, 1, (size_t)hdr, f) != (size_t)hdr || fr[0] == 0) break;
        size_t size = ver == 2 ? (size_t)fr[3] << 16 | fr[4] << 8 | fr[5] : ver == 4 ? syncsafe(fr + 4) : be32(fr + 4);
        if (size == 0 || size > (size_t)(end - pos - hdr)) break;
        bool sylt = memcmp(fr, ver == 2 ? "SLT" : "SYLT", ver == 2 ? 3 : 4) == 0;
        bool uslt = memcmp(fr, ver == 2 ? "ULT" : "USLT", ver == 2 ? 3 : 4) == 0;
        // Comprimido o cifrado: no se lee
        bool plain = ver == 2 || (ver == 3 ? !(fr[9] & 0xC0) : !(fr[9] & 0x0C));
        if (plain && (sylt || (uslt && !have))) {
            uint8_t* b = read_block(f, pos + hdr, size);
            if (b) {
                size_t n = size, skip = ver == 4 && (fr[9] & 1) ? 4 : 0;
                if (ver == 4 ? (fr[9] & 2) != 0 : tag_unsync) n = undo_unsync(b, n);
                Lyrics ly;
                if (n > skip && (sylt ? parse_sylt(b + skip, n - skip, &ly) : parse_uslt(b + skip, n - skip, &ly))) {
                    if (have) lyrics_free(out);
                    *out = ly;
                    have = true;
                }
                free(b);
                if (have && out->synced) return true;
            }
        }
        pos += hdr + (long)size;
    }
    return have;
}

static bool read_flac(FILE* f, Lyrics* out) {
    uint8_t h[10];
    long pos = 0;
    fseek(f, 0, SEEK_SET);
    if (fread(h, 1, 10, f) != 10) return false;
    if (memcmp(h, "ID3", 3) == 0) pos = 10 + (long)syncsafe(h + 6);
    fseek(f, pos, SEEK_SET);
    if (fread(h, 1, 4, f) != 4 || memcmp(h, "fLaC", 4) != 0) return false;
    pos += 4;
    for (int guard = 0; guard < 64; guard++) {
        fseek(f, pos, SEEK_SET);
        if (fread(h, 1, 4, f) != 4) return false;
        long end = pos + 4 + (long)((uint32_t)h[1] << 16 | (uint32_t)h[2] << 8 | h[3]);
        bool last = h[0] & 0x80;
        if ((h[0] & 0x7F) == 4) {
            uint8_t w[4];
            if (fread(w, 1, 4, f) != 4) return false;
            long p = pos + 8 + (long)le32(w);
            fseek(f, p, SEEK_SET);
            if (p < pos || p + 4 > end || fread(w, 1, 4, f) != 4) return false;
            uint32_t count = le32(w);
            p += 4;
            bool have = false;
            for (uint32_t i = 0; i < count && p + 4 <= end; i++) {
                fseek(f, p, SEEK_SET);
                if (fread(w, 1, 4, f) != 4) break;
                uint32_t len = le32(w);
                p += 4;
                if (len > (uint32_t)(end - p)) break;
                static const char* const keys[] = { "SYNCEDLYRICS=", "LYRICS=", "UNSYNCEDLYRICS=" };
                char head[16] = "";
                size_t hn = len < 15 ? len : 15;
                if (fread(head, 1, hn, f) != hn) break;
                for (int k = 0; k < 3; k++) {
                    size_t kl = strlen(keys[k]);
                    if (hn < kl || strncasecmp(head, keys[k], kl) != 0) continue;
                    uint8_t* b = read_block(f, p + (long)kl, len - kl);
                    Lyrics ly;
                    // Gana la que tenga tiempos
                    if (b && parse_text(to_utf8(b, len - kl, 3), &ly)) {
                        if (!have || (ly.synced && !out->synced)) {
                            if (have) lyrics_free(out);
                            *out = ly;
                            have = true;
                        } else {
                            lyrics_free(&ly);
                        }
                    }
                    free(b);
                    break;
                }
                p += (long)len;
            }
            return have;
        }
        if (last) return false;
        pos = end;
    }
    return false;
}

bool lyrics_read(const char* song, Lyrics* out) {
    memset(out, 0, sizeof(*out));
    if (!song || !song[0]) return false;
    Lyrics lrc;
    bool have = read_lrc_file(song, &lrc);
    if (have && lrc.synced) { *out = lrc; return true; }
    FILE* f = fopen(song, "rb");
    Lyrics tag;
    bool in_tag = false;
    if (f) {
        const char* dot = strrchr(song, '.');
        in_tag = dot && strcasecmp(dot, ".flac") == 0 ? read_flac(f, &tag) : read_id3(f, &tag);
        fclose(f);
    }
    // Un .lrc sin tiempos cede ante una letra embebida que sí los tenga
    if (have && (!in_tag || !tag.synced)) {
        if (in_tag) lyrics_free(&tag);
        *out = lrc;
        return true;
    }
    if (have) lyrics_free(&lrc);
    if (in_tag) *out = tag;
    return in_tag;
}

void lyrics_free(Lyrics* ly) {
    free(ly->lines);
    free(ly->buf);
    memset(ly, 0, sizeof(*ly));
}

int lyrics_line_at(const Lyrics* ly, uint32_t ms) {
    if (!ly || !ly->synced) return -1;
    int lo = 0, hi = ly->count;   // primera línea posterior a ms
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (ly->lines[mid].ms <= ms) lo = mid + 1;
        else hi = mid;
    }
    return lo - 1;
}

// ---------------------------------------------------------------------------
// Hilo
// ---------------------------------------------------------------------------
#ifdef __3DS__
#include <3ds.h>
#include "debuglog.h"

static char s_want[256];        // la que se quiere
static char s_job[256];         // la que lee (o leyó) el hilo
static Lyrics s_cur, s_new;
static bool s_have = false, s_new_ok = false;
static volatile bool s_done = false;
static bool s_pending = false;
static Thread s_thread = NULL;
static uint32_t s_gen = 0;

// --- Ajuste por canción: "clave ms" por línea ---
#define SHIFT_PATH "sdmc:/3ds/sound3ds/lyrics_shift.txt"
#define SHIFT_MAX  300
#define SHIFT_LIMIT 5000
static struct { u64 key; int ms; } s_shifts[SHIFT_MAX];
static int s_shift_n = -1;          // -1: todavía no se lee el archivo
static u64 s_shift_dirty_at = 0;    // 0: nada por guardar

static u64 path_key(const char* p) {
    u64 h = 14695981039346656037ull;
    for (; *p; p++) h = (h ^ (u8)tolower((unsigned char)*p)) * 1099511628211ull;
    return h;
}

static int shift_index(void) {
    if (s_shift_n < 0) {
        s_shift_n = 0;
        FILE* f = fopen(SHIFT_PATH, "r");
        if (f) {
            unsigned long long key;
            int ms;
            while (s_shift_n < SHIFT_MAX && fscanf(f, "%llx %d", &key, &ms) == 2) {
                s_shifts[s_shift_n].key = key;
                s_shifts[s_shift_n++].ms = ms;
            }
            fclose(f);
        }
    }
    u64 key = path_key(s_want);
    for (int i = 0; i < s_shift_n; i++) if (s_shifts[i].key == key) return i;
    return -1;
}

int lyrics_shift(void) {
    static uint32_t gen = 0;
    static int ms = 0;
    if (gen != s_gen || s_shift_dirty_at) {   // solo se busca al cambiar de canción o de ajuste
        gen = s_gen;
        int i = s_want[0] ? shift_index() : -1;
        ms = i >= 0 ? s_shifts[i].ms : 0;
    }
    return ms;
}

void lyrics_shift_add(int ms) {
    if (!s_want[0]) return;
    int i = shift_index();
    if (i < 0) {
        if (s_shift_n == SHIFT_MAX) memmove(&s_shifts[0], &s_shifts[1], sizeof(s_shifts[0]) * (size_t)--s_shift_n);
        i = s_shift_n++;
        s_shifts[i].key = path_key(s_want);
        s_shifts[i].ms = 0;
    }
    int v = s_shifts[i].ms + ms;
    s_shifts[i].ms = v > SHIFT_LIMIT ? SHIFT_LIMIT : v < -SHIFT_LIMIT ? -SHIFT_LIMIT : v;
    s_shift_dirty_at = osGetTime();
}

static void shift_save(void) {
    s_shift_dirty_at = 0;
    FILE* f = fopen(SHIFT_PATH, "w");
    if (!f) return;
    for (int i = 0; i < s_shift_n; i++)
        if (s_shifts[i].ms) fprintf(f, "%016llx %d\n", (unsigned long long)s_shifts[i].key, s_shifts[i].ms);
    fclose(f);
}

static void worker(void* arg) {
    (void)arg;
    s_new_ok = lyrics_read(s_job, &s_new);
    s_done = true;
}

void lyrics_request(const char* path) {
    if (!path) path = "";
    if (strcmp(path, s_want) == 0) return;
    snprintf(s_want, sizeof(s_want), "%s", path);
    if (s_have) lyrics_free(&s_cur);
    s_have = false;
    s_gen++;
    s_pending = path[0] != 0;
}

void lyrics_reload(void) {
    if (s_want[0]) s_pending = true;   // la que se ve sigue hasta tener la nueva
}

void lyrics_poll(void) {
    // No en cada toque: cuando se deja de ajustar
    if (s_shift_dirty_at && osGetTime() - s_shift_dirty_at > 2000) shift_save();
    if (s_thread && s_done) {
        threadJoin(s_thread, U64_MAX);
        threadFree(s_thread);
        s_thread = NULL;
        if (strcmp(s_job, s_want) == 0) {
            if (s_have) lyrics_free(&s_cur);
            s_cur = s_new;
            s_have = s_new_ok;
            s_gen++;
            if (s_have) dlog("letra: %d lineas, tiempos=%d", s_cur.count, (int)s_cur.synced);
        } else if (s_new_ok) {
            lyrics_free(&s_new);   // ya se pidió otra
        }
    }
    if (s_pending && !s_thread) {
        s_pending = false;
        s_done = false;
        snprintf(s_job, sizeof(s_job), "%s", s_want);
        s32 prio = 0x30;
        svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
        s_thread = threadCreate(worker, NULL, 32 * 1024, prio + 2 > 0x3F ? 0x3F : prio + 2, -2, false);
        if (!s_thread) s_want[0] = 0;   // sin memoria: se vuelve a pedir en el próximo cuadro
    }
}

const Lyrics* lyrics_current(void) { return s_have ? &s_cur : NULL; }
uint32_t lyrics_generation(void) { return s_gen; }
bool lyrics_loading(void) { return s_pending || s_thread != NULL; }

void lyrics_exit(void) {
    if (s_shift_dirty_at) shift_save();
    if (s_thread) {
        threadJoin(s_thread, U64_MAX);
        threadFree(s_thread);
        s_thread = NULL;
        if (s_new_ok) lyrics_free(&s_new);
    }
    if (s_have) lyrics_free(&s_cur);
    s_have = false;
    s_pending = false;
}
#endif
