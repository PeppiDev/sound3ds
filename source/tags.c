// Lectura de etiquetas ID3v2 y FLAC sin depender de la consola: los bytes llegan por
// ventanas a través de TagReader.fill, y casi todas las canciones se resuelven con una o dos.
#include "tags.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static bool tf_fill(TagReader* f, uint32_t pos) {
    f->len = f->fill(f->ctx, pos, f->buf, f->win);
    f->off = pos;
    return f->len > 0;
}

static size_t tf_read(void* dst, size_t one, size_t n, TagReader* f) {
    size_t done = 0;
    (void)one;
    while (done < n) {
        if (f->pos < f->off || f->pos >= f->off + f->len) {
            if (!tf_fill(f, f->pos)) break;
        }
        size_t k = f->off + f->len - f->pos;
        if (k > n - done) k = n - done;
        memcpy((uint8_t*)dst + done, f->buf + (f->pos - f->off), k);
        done += k;
        f->pos += k;
    }
    return done;
}

static int tf_seek(TagReader* f, long o, int wh) {
    f->pos = wh == SEEK_CUR ? f->pos + (uint32_t)o : (uint32_t)o;
    return 0;
}

static long tf_tell(TagReader* f) { return (long)f->pos; }

// Escribe un código Unicode como UTF-8; devuelve los bytes usados (0 si no cabe)
static size_t put_utf8(char* out, size_t room, uint32_t cp) {
    if (cp < 0x80 && room > 1) { out[0] = (char)cp; return 1; }
    if (cp < 0x800 && room > 2) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000 && room > 3) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    return 0;
}

// Texto de un marco ID3 (byte de codificación + contenido) a UTF-8
static void id3_text(const uint8_t* p, size_t len, char* out, size_t out_sz) {
    size_t o = 0;
    if (len == 0 || out_sz == 0) return;
    uint8_t enc = p[0];
    p++;
    len--;

    if (enc == 0 || enc == 3) {
        // ISO-8859-1 (cada byte es su código) o UTF-8 tal cual
        for (size_t i = 0; i < len && p[i]; i++) {
            if (enc == 3) {
                if (o + 1 >= out_sz) break;
                out[o++] = (char)p[i];
            } else {
                size_t n = put_utf8(out + o, out_sz - o, p[i]);
                if (!n) break;
                o += n;
            }
        }
    } else {
        // UTF-16 con BOM (1) o big endian (2); solo plano básico
        bool big = (enc == 2);
        size_t i = 0;
        if (enc == 1 && len >= 2) {
            big = (p[0] == 0xFE && p[1] == 0xFF);
            i = 2;
        }
        for (; i + 1 < len; i += 2) {
            uint32_t cp = big ? ((uint32_t)p[i] << 8 | p[i + 1]) : ((uint32_t)p[i + 1] << 8 | p[i]);
            if (cp == 0) break;
            if (cp >= 0xD800 && cp <= 0xDFFF) continue;
            size_t n = put_utf8(out + o, out_sz - o, cp);
            if (!n) break;
            o += n;
        }
    }
    out[o] = '\0';
}

// Lee un marco de texto pequeño y lo convierte a UTF-8
static void read_text_frame(TagReader* f, size_t fsize, char* out, size_t out_sz) {
    uint8_t buf[512];
    size_t n = fsize < sizeof(buf) ? fsize : sizeof(buf);
    if (tf_read(buf, 1, n, f) == n) id3_text(buf, n, out, out_sz);
}

// Recorre la etiqueta ID3v2 (2.2, 2.3 o 2.4) leyendo solo las cabeceras de los marcos:
// textos que interesan y la posición de la carátula, sin cargar la imagen
static void read_id3(TagReader* f, TagInfo* t) {
    uint8_t hdr[10];
    tf_seek(f, 0, SEEK_SET);
    if (tf_read(hdr, 1, 10, f) != 10 || memcmp(hdr, "ID3", 3) != 0) return;
    int ver = hdr[3];
    if (ver < 2 || ver > 4) return;
    long end = 10 + (long)tag_syncsafe(hdr + 6);
    long pos = 10;

    // Cabecera extendida: se salta
    if ((hdr[5] & 0x40) && ver >= 3) {
        uint8_t ext[4];
        if (tf_read(ext, 1, 4, f) != 4) return;
        size_t ext_size = ver == 4 ? tag_syncsafe(ext) : ((size_t)ext[0] << 24 | (size_t)ext[1] << 16 | ext[2] << 8 | ext[3]) + 4;
        pos += (long)ext_size;
    }

    size_t id_len = (ver == 2) ? 3 : 4, hdr_len = (ver == 2) ? 6 : 10;
    while (pos + (long)hdr_len <= end) {
        uint8_t fr[10];
        tf_seek(f, pos, SEEK_SET);
        if (tf_read(fr, 1, hdr_len, f) != hdr_len || fr[0] == 0) break;
        size_t fsize = (ver == 2) ? ((size_t)fr[3] << 16 | fr[4] << 8 | fr[5])
                     : (ver == 4) ? tag_syncsafe(fr + 4)
                     : ((size_t)fr[4] << 24 | (size_t)fr[5] << 16 | fr[6] << 8 | fr[7]);
        long data = pos + (long)hdr_len;
        if (fsize == 0 || data + (long)fsize > end) break;

#define IS(id4, id3) ((id_len == 4 && memcmp(fr, id4, 4) == 0) || (id_len == 3 && memcmp(fr, id3, 3) == 0))
        char num[16];
        if (IS("TIT2", "TT2")) read_text_frame(f, fsize, t->title, sizeof(t->title));
        else if (IS("TPE1", "TP1")) read_text_frame(f, fsize, t->artist, sizeof(t->artist));
        else if (IS("TALB", "TAL")) read_text_frame(f, fsize, t->album, sizeof(t->album));
        else if (IS("TPE2", "TP2")) read_text_frame(f, fsize, t->album_artist, sizeof(t->album_artist));
        else if (IS("TRCK", "TRK")) { num[0] = 0; read_text_frame(f, fsize, num, sizeof(num)); t->track_no = atoi(num); }
        else if (IS("TLEN", "TLE")) { num[0] = 0; read_text_frame(f, fsize, num, sizeof(num)); t->duration_ms = strchr(num, '-') ? 0 : (uint32_t)strtoul(num, NULL, 10); }
        else if (IS("APIC", "PIC") && t->cover_len == 0) {
            // Encabezado de la imagen: codificación, tipo MIME (o formato de 3 letras en 2.2),
            // tipo de imagen y descripción; después vienen los bytes de la imagen
            uint8_t head[256];
            size_t hn = fsize < sizeof(head) ? fsize : sizeof(head);
            if (tf_read(head, 1, hn, f) == hn && hn > 4) {
                uint8_t enc = head[0];
                size_t i = 1;
                if (ver == 2) i += 3;
                else { while (i < hn && head[i]) i++; i++; }
                i++; // tipo de imagen
                if (enc == 1 || enc == 2) { while (i + 1 < hn && (head[i] || head[i + 1])) i += 2; i += 2; }
                else { while (i < hn && head[i]) i++; i++; }
                if (i < hn && i < fsize) {
                    t->cover_off = (uint32_t)(data + (long)i);
                    t->cover_len = (uint32_t)(fsize - i);
                }
            }
        }
#undef IS
        pos = data + (long)fsize;
    }
}

// Comentario Vorbis "CLAVE=valor": copia el valor si la clave coincide (sin distinguir mayúsculas)
static bool vorbis_field(const char* entry, const char* key, char* out, size_t out_sz) {
    size_t k = strlen(key);
    if (strncasecmp(entry, key, k) != 0 || entry[k] != '=') return false;
    snprintf(out, out_sz, "%s", entry + k + 1);
    return true;
}

// Deja el lector justo después de "fLaC" (puede haber una etiqueta ID3 antes)
static bool flac_seek_marker(TagReader* f) {
    uint8_t hdr[10];
    long pos = 0;
    tf_seek(f, 0, SEEK_SET);
    if (tf_read(hdr, 1, 10, f) == 10 && memcmp(hdr, "ID3", 3) == 0) pos = 10 + (long)tag_syncsafe(hdr + 6);
    tf_seek(f, pos, SEEK_SET);
    return tf_read(hdr, 1, 4, f) == 4 && memcmp(hdr, "fLaC", 4) == 0;
}

static void read_vorbis_comments(TagReader* f, long end, TagInfo* t) {
    uint8_t b[4];
    if (tf_read(b, 1, 4, f) != 4) return;
    tf_seek(f, (long)tag_le32(b), SEEK_CUR); // vendor
    if (tf_read(b, 1, 4, f) != 4) return;
    uint32_t count = tag_le32(b);
    char entry[256];
    for (uint32_t i = 0; i < count && tf_tell(f) + 4 <= end; i++) {
        if (tf_read(b, 1, 4, f) != 4) return;
        uint32_t len = tag_le32(b);
        if (tf_tell(f) + (long)len > end) return;
        if (len >= sizeof(entry)) { // carátulas en base64 u otros campos largos: se saltan
            tf_seek(f, (long)len, SEEK_CUR);
            continue;
        }
        if (tf_read(entry, 1, len, f) != len) return;
        entry[len] = '\0';
        char num[16];
        if (vorbis_field(entry, "TITLE", t->title, sizeof(t->title)) || vorbis_field(entry, "ARTIST", t->artist, sizeof(t->artist)) ||
            vorbis_field(entry, "ALBUM", t->album, sizeof(t->album)) ||
            vorbis_field(entry, "ALBUMARTIST", t->album_artist, sizeof(t->album_artist)) ||
            vorbis_field(entry, "ALBUM ARTIST", t->album_artist, sizeof(t->album_artist)))
            continue;
        if (vorbis_field(entry, "TRACKNUMBER", num, sizeof(num))) t->track_no = atoi(num);
    }
}

static bool flac_streaminfo(TagReader* f, uint32_t* rate, uint64_t* total) {
    uint8_t blk[4 + 34];
    if (!flac_seek_marker(f) || tf_read(blk, 1, sizeof(blk), f) != sizeof(blk) || (blk[0] & 0x7F) != 0) return false;
    const uint8_t* si = blk + 4;
    *rate = (uint32_t)si[10] << 12 | (uint32_t)si[11] << 4 | si[12] >> 4;
    *total = (uint64_t)(si[13] & 0x0F) << 32 | tag_be32(si + 14);
    return *rate > 0;
}

static void read_flac(TagReader* f, TagInfo* t, uint32_t file_size) {
    uint32_t rate;
    uint64_t total;
    if (flac_streaminfo(f, &rate, &total) && total > 0) t->duration_ms = (uint32_t)(total * 1000 / rate);

    flac_seek_marker(f);
    uint32_t best_type = 0xFFFFFFFF;
    for (int guard = 0; guard < 64; guard++) {
        uint8_t h[4];
        if (tf_read(h, 1, 4, f) != 4) return;
        bool last = h[0] & 0x80;
        int type = h[0] & 0x7F;
        long start = tf_tell(f);
        long end = start + (long)((uint32_t)h[1] << 16 | (uint32_t)h[2] << 8 | h[3]);
        if (end > (long)file_size) return;

        if (type == 4) {
            read_vorbis_comments(f, end, t);
        } else if (type == 6 && best_type != 3) {
            // PICTURE: tipo, MIME, descripción, 16 bytes de medidas y la imagen. La portada (3) manda.
            uint8_t b[4];
            uint32_t pic_type = 0, len = 0;
            bool ok = tf_read(b, 1, 4, f) == 4 && ((pic_type = tag_be32(b)), true) && tf_read(b, 1, 4, f) == 4 &&
                      tf_seek(f, (long)tag_be32(b), SEEK_CUR) == 0 && tf_read(b, 1, 4, f) == 4 &&
                      tf_seek(f, (long)tag_be32(b) + 16, SEEK_CUR) == 0 && tf_read(b, 1, 4, f) == 4;
            if (ok) {
                len = tag_be32(b);
                if (len > 0 && tf_tell(f) + (long)len <= end && (t->cover_len == 0 || pic_type == 3)) {
                    t->cover_off = (uint32_t)tf_tell(f);
                    t->cover_len = len;
                    best_type = pic_type;
                }
            }
        }
        if (last) return;
        tf_seek(f, end, SEEK_SET);
    }
}

void tags_read(TagReader* r, bool flac, uint32_t file_size, TagInfo* out) {
    memset(out, 0, sizeof(*out));
    r->off = r->len = r->pos = 0;
    if (flac) read_flac(r, out, file_size);
    else read_id3(r, out);
}
