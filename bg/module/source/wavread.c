#include "wavread.h"
#include "../../../include/ima_adpcm.h"

#include <stdio.h>
#include <string.h>

#define MAX_ALIGN 2048
#define MAX_BLOCK_FRAMES 4096

WavInfo g_wav;
static FILE* s_file = NULL;
static bool s_adpcm = false;
static uint32_t s_data_start, s_data_size, s_align, s_spb;   // spb: cuadros por bloque
static int16_t s_block[MAX_BLOCK_FRAMES * 2];                // bloque ADPCM decodificado
static uint32_t s_block_no = 0xFFFFFFFFu;
static uint32_t s_next_block = 0;                            // el que está bajo el cursor del archivo
// Lecturas grandes y espaciadas: menos viajes a la SD, que comparte con el juego
static char s_iobuf[32 * 1024];

static uint32_t rd32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint32_t rd16(const uint8_t* p) { return p[0] | (p[1] << 8); }

void wav_close(void) {
    if (s_file) fclose(s_file);
    s_file = NULL;
}

bool wav_is_open(void) { return s_file != NULL; }

bool wav_open(const char* path) {
    wav_close();
    memset(&g_wav, 0, sizeof(g_wav));
    s_block_no = 0xFFFFFFFFu;
    s_next_block = 0;
    s_file = fopen(path, "rb");
    if (!s_file) return false;
    setvbuf(s_file, s_iobuf, _IOFBF, sizeof(s_iobuf));
    uint8_t h[12];
    if (fread(h, 1, 12, s_file) != 12 || memcmp(h, "RIFF", 4) != 0 || memcmp(h + 8, "WAVE", 4) != 0) goto bad;
    bool have_fmt = false;
    uint32_t fact = 0;
    for (;;) {
        uint8_t ch[8], f[20];
        if (fread(ch, 1, 8, s_file) != 8) goto bad;
        uint32_t size = rd32(ch + 4), used = 0;
        if (memcmp(ch, "fmt ", 4) == 0) {
            used = size < 20 ? 16 : 20;
            if (size < 16 || fread(f, 1, used, s_file) != used) goto bad;
            uint32_t format = rd16(f), bits = rd16(f + 14);
            g_wav.channels = rd16(f + 2);
            g_wav.rate = rd32(f + 4);
            s_align = rd16(f + 12);
            if (g_wav.channels < 1 || g_wav.channels > 2 || g_wav.rate < 8000 || g_wav.rate > 48000) goto bad;
            if (format == 1 && bits == 16) {
                s_adpcm = false;
            } else if (format == 0x11 && bits == 4 && used == 20) {
                s_adpcm = true;
                s_spb = rd16(f + 18);
                if (s_align < 8 * g_wav.channels || s_align > MAX_ALIGN || s_spb < 1 || s_spb > MAX_BLOCK_FRAMES ||
                    s_spb > (s_align / g_wav.channels - 4) * 2 + 1)
                    goto bad;
            } else {
                goto bad;
            }
            have_fmt = true;
        } else if (memcmp(ch, "fact", 4) == 0 && size >= 4) {
            used = 4;
            if (fread(f, 1, 4, s_file) != 4) goto bad;
            fact = rd32(f);
        } else if (memcmp(ch, "data", 4) == 0) {
            if (!have_fmt) goto bad;
            s_data_start = (uint32_t)ftell(s_file);
            s_data_size = size;
            g_wav.frames = s_adpcm ? size / s_align * s_spb : size / (2 * g_wav.channels);
            // `fact` descuenta el relleno del último bloque. libsndfile lo escribe mal en
            // estéreo (la mitad): solo se le cree si cae dentro del último bloque.
            if (s_adpcm && fact < g_wav.frames && fact + s_spb > g_wav.frames) g_wav.frames = fact;
            return g_wav.frames > 0;
        }
        if (fseek(s_file, (long)(size - used + (size & 1)), SEEK_CUR) != 0) goto bad;
    }
bad:
    wav_close();
    return false;
}

void wav_seek(uint32_t frame) {
    if (!s_file) return;
    if (frame > g_wav.frames) frame = g_wav.frames;
    g_wav.pos = frame;
    if (!s_adpcm) fseek(s_file, (long)(s_data_start + frame * 2 * g_wav.channels), SEEK_SET);
}

static bool load_block(uint32_t no) {
    if (no == s_block_no) return true;
    static uint8_t raw[MAX_ALIGN];
    if (no != s_next_block && fseek(s_file, (long)(s_data_start + no * s_align), SEEK_SET) != 0) return false;
    size_t got = fread(raw, 1, s_align, s_file);
    s_next_block = no + 1;
    if (got < s_align) {
        if (got < 4 * g_wav.channels) { s_block_no = s_next_block = 0xFFFFFFFFu; return false; }
        memset(raw + got, 0, s_align - got);
        s_next_block = 0xFFFFFFFFu;
    }
    uint32_t nch = g_wav.channels;
    for (uint32_t c = 0; c < nch; c++) {
        const uint8_t* hd = raw + 4 * c;
        ImaState st = { (int16_t)rd16(hd), hd[2] > 88 ? 88 : hd[2] };
        int16_t* out = s_block + c;
        *out = (int16_t)st.pred;
        out += nch;
        // Tras la cabecera, los canales se turnan de a 4 bytes (8 muestras)
        const uint8_t* p = raw + 4 * nch + 4 * c;
        for (uint32_t i = 1; i < s_spb; p += 4 * nch)
            for (int b = 0; b < 4 && i < s_spb; b++)
                for (int s = 0; s < 8 && i < s_spb; s += 4, i++, out += nch)
                    *out = (int16_t)ima_decode(&st, (p[b] >> s) & 15);
    }
    s_block_no = no;
    return true;
}

size_t wav_read(int16_t* out, size_t n) {
    if (!s_file) return 0;
    if (n > g_wav.frames - g_wav.pos) n = g_wav.frames - g_wav.pos;
    uint32_t nch = g_wav.channels;
    if (!s_adpcm) {
        size_t got = n ? fread(out, 2 * nch, n, s_file) : 0;
        g_wav.pos += got;
        return got;
    }
    size_t done = 0;
    while (done < n) {
        uint32_t off = g_wav.pos % s_spb;
        if (!load_block(g_wav.pos / s_spb)) break;
        size_t k = s_spb - off;
        if (k > n - done) k = n - done;
        memcpy(out + done * nch, s_block + off * nch, k * nch * sizeof(int16_t));
        done += k;
        g_wav.pos += k;
    }
    return done;
}
