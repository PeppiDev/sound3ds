#include "gfx.h"
#include "debuglog.h"
#include "playlists.h"
#include "audio.h"
#include "fft.h"
#include "settings.h"
#include "library.h"
#include "local.h"
#include "i18n.h"
#include "dev.h"
#include "ui_font_bcfnt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static struct {
    bool initialized;
    C3D_RenderTarget* topTarget;
    C3D_RenderTarget* bottomTarget;
    C2D_TextBuf text_buf;
    float marquee_offset;
    u64 last_frame_time;

    // Batería: se consulta una vez por segundo para no saturar los servicios
    bool ptmu_ok;
    bool mcu_ok;
    u8 battery_percent;
    bool battery_charging;
    u64 battery_checked;

    u64 start_ms; // origen del reloj de animaciones
} s_gfx;

// Fuente de la interfaz (ver pick_font)
static C2D_Font s_ui_font = NULL;
static float s_ui_w = 1.0f;   // ancho de la tabla de la fuente -> ancho que dibuja Citro2D
static float s_ui_k = 1.0f;

// Segundos desde que arrancó la app, acotados a una hora: osGetTime() cuenta
// milisegundos desde 1900 y en float perdería toda la parte fraccionaria.
static float anim_time(void) {
    return (float)((osGetTime() - s_gfx.start_ms) % 3600000ULL) / 1000.0f;
}

bool gfx_init(void) {
    if (s_gfx.initialized) return true;

    memset(&s_gfx, 0, sizeof(s_gfx));

    gfxInitDefault();
    C3D_Init(C3D_DEFAULT_CMDBUF_SIZE);
    C2D_Init(C2D_DEFAULT_MAX_OBJECTS);
    C2D_Prepare();

    s_gfx.topTarget = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
    s_gfx.bottomTarget = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);

    fontEnsureMapped();
    s_ui_font = C2D_FontLoadFromMem(ui_font_bcfnt, ui_font_bcfnt_size);
    if (s_ui_font) {
        int ui_asc = C2D_FontGetInfo(s_ui_font)->ascent;
        if (ui_asc > 0) s_ui_k = (float)fontGetInfo(NULL)->ascent / ui_asc;
        // Citro2D escala cada fuente para que su celda mida 30 px, como la del sistema
        int cell = C2D_FontGetInfo(s_ui_font)->tglp->cellHeight;
        if (cell > 0) s_ui_w = 30.0f / cell;
    }
    s_gfx.start_ms = osGetTime();

    // ptm:u da el nivel en 5 pasos; mcu::HWC (si el sistema lo permite) da el porcentaje exacto
    s_gfx.ptmu_ok = R_SUCCEEDED(ptmuInit());
    s_gfx.mcu_ok = R_SUCCEEDED(mcuHwcInit());

    s_gfx.text_buf = C2D_TextBufNew(4096);
    if (!s_gfx.text_buf) {
        gfx_exit();
        return false;
    }

    s_gfx.initialized = true;
    return true;
}

static void coverflow_free(void);

void gfx_exit(void) {
    coverflow_free();
    gfx_clear_playlist_cover();
    if (!s_gfx.initialized) return;

    if (s_gfx.text_buf) {
        C2D_TextBufDelete(s_gfx.text_buf);
        s_gfx.text_buf = NULL;
    }

    if (s_ui_font) {
        C2D_FontFree(s_ui_font);
        s_ui_font = NULL;
    }
    if (s_gfx.mcu_ok) mcuHwcExit();
    if (s_gfx.ptmu_ok) ptmuExit();

    C2D_Fini();
    C3D_Fini();
    gfxExit();
    s_gfx.initialized = false;
}

void gfx_frame_begin(void) {
    C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
    C2D_TextBufClear(s_gfx.text_buf);
    s_gfx.marquee_offset += 0.6f;
    if (s_gfx.marquee_offset > 300.0f) {
        s_gfx.marquee_offset = -50.0f;
    }
}

// Fuente de la interfaz (Nunito, embebida). Se usa en todo texto cuyos caracteres
// tenga; si falta alguno (japonés, cirílico...) ese texto va con la del sistema.
// s_ui_k iguala su altura sobre la línea base con la de la fuente del sistema.

static C2D_Font pick_font(const char* str) {
    if (!s_ui_font || !str) return NULL;
    int alt = C2D_FontGetInfo(s_ui_font)->alterCharIndex;
    const uint8_t* p = (const uint8_t*)str;
    while (*p) {
        uint32_t cp;
        ssize_t units = decode_utf8(&cp, p);
        if (units <= 0) return NULL;
        // El glifo de "falta este carácter" es el propio '?'
        if (cp >= 0x20 && cp != '?' && C2D_FontGlyphIndexFromCodePoint(s_ui_font, cp) == alt) return NULL;
        p += units;
    }
    return s_ui_font;
}

static float char_width(C2D_Font f, uint32_t cp) {
    if (!f) return fontGetCharWidthInfo(NULL, fontGlyphIndexFromCodePoint(NULL, cp))->charWidth;
    return C2D_FontGetCharWidthInfo(f, C2D_FontGlyphIndexFromCodePoint(f, cp))->charWidth * s_ui_k * s_ui_w;
}

// Dibuja un texto ya traducido con la fuente dada (NULL = sistema)
static void draw_str(float x, float y, float z, float scale, u32 color, const char* str, C2D_Font f) {
    if (!str || str[0] == '\0') return;
    C2D_Text text;
    C2D_TextFontParse(&text, f, s_gfx.text_buf, str);
    C2D_TextOptimize(&text);
    float k = f ? s_ui_k : 1.0f;
    C2D_DrawText(&text, C2D_WithColor, x, y, z, scale * k, scale * k, color);
}

static void draw_text_z(float x, float y, float z, float scale, u32 color, const char* str) {
    if (!str || str[0] == '\0') return;
    str = L(str);
    draw_str(x, y, z, scale, color, str, pick_font(str));
}

static void draw_text(float x, float y, float scale, u32 color, const char* str) {
    draw_text_z(x, y, 0.5f, scale, color, str);
}

// Copia en `out` la parte de `src` que cabe en max_w píxeles a la escala dada,
// terminando en "..." si se recorta. Mide con la tabla de anchos de la fuente que
// le toca al texto completo (devuelta en font_out), sin consumir glifos del buffer.
static void fit_text_f(const char* src, float scale, float max_w, char* out, size_t out_sz, C2D_Font* font_out) {
    if (font_out) *font_out = NULL;
    if (out_sz == 0) return;
    out[0] = '\0';
    if (!src) return;
    src = L(src);
    C2D_Font f = pick_font(src);
    if (font_out) *font_out = f;
    float dots_w = 3.0f * char_width(f, '.') * scale;

    float width = 0.0f;
    size_t fit_len = 0;      // bytes que caben completos
    size_t fit_dots_len = 0; // bytes que caben dejando espacio para "..."
    const uint8_t* p = (const uint8_t*)src;
    while (*p) {
        uint32_t cp;
        ssize_t units = decode_utf8(&cp, p);
        if (units <= 0) break;
        width += char_width(f, cp) * scale;
        if (width > max_w) break;
        p += units;
        fit_len = (size_t)(p - (const uint8_t*)src);
        if (width + dots_w <= max_w) fit_dots_len = fit_len;
    }

    if (*p == '\0') {
        snprintf(out, out_sz, "%s", src);
    } else {
        size_t n = fit_dots_len < out_sz - 4 ? fit_dots_len : out_sz - 4;
        memcpy(out, src, n);
        memcpy(out + n, "...", 4);
    }
}

static void fit_text(const char* src, float scale, float max_w, char* out, size_t out_sz) {
    fit_text_f(src, scale, max_w, out, out_sz, NULL);
}

// Ancho del texto (ya traducido) con la tabla de anchos de su fuente
static float text_width(const char* str, float scale) {
    float w = 0.0f;
    C2D_Font f = pick_font(str);
    const uint8_t* p = (const uint8_t*)str;
    while (p && *p) {
        uint32_t cp;
        ssize_t units = decode_utf8(&cp, p);
        if (units <= 0) break;
        w += char_width(f, cp) * scale;
        p += units;
    }
    return w;
}

static void draw_text_centered_z(float cx, float y, float z, float scale, u32 color, const char* str) {
    if (!str || str[0] == '\0') return;
    str = L(str);
    C2D_Font f = pick_font(str);
    float k = f ? s_ui_k : 1.0f;
    C2D_Text text;
    C2D_TextFontParse(&text, f, s_gfx.text_buf, str);
    C2D_TextOptimize(&text);
    float w = 0, h = 0;
    C2D_TextGetDimensions(&text, scale * k, scale * k, &w, &h);
    C2D_DrawText(&text, C2D_WithColor, cx - w / 2, y, z, scale * k, scale * k, color);
}

static void draw_text_centered(float cx, float y, float scale, u32 color, const char* str) {
    draw_text_centered_z(cx, y, 0.5f, scale, color, str);
}

static void draw_text_fit(float x, float y, float scale, u32 color, const char* str, float max_w) {
    char buf[160];
    C2D_Font f;
    fit_text_f(str, scale, max_w, buf, sizeof(buf), &f);
    draw_str(x, y, 0.5f, scale, color, buf, f);
}

// Colores en formato Citro2D (0xAABBGGRR)
static u32 with_alpha(u32 c, u8 a) {
    return (c & 0x00FFFFFF) | ((u32)a << 24);
}

static u32 lerp_color(u32 a, u32 b, float t) {
    u32 out = 0;
    for (int sh = 0; sh < 32; sh += 8) {
        float ca = (float)((a >> sh) & 0xFF), cb = (float)((b >> sh) & 0xFF);
        out |= ((u32)(ca + (cb - ca) * t) & 0xFF) << sh;
    }
    return out;
}

static u32 shade(u32 c, float k) {
    return lerp_color(c, c & 0xFF000000, 1.0f - k);
}

// Círculo y elipse rellenos como abanico de triángulos. Se evita C2D_DrawCircleSolid
// porque Azahar no lo dibuja; así se ve igual en el emulador y en la consola.
static void fill_ellipse(float cx, float cy, float rx, float ry, float z, u32 color) {
    float r = rx > ry ? rx : ry;
    int segs = r < 4 ? 12 : (r < 12 ? 20 : 32);
    float px = cx + rx, py = cy;
    for (int i = 1; i <= segs; i++) {
        float a = 6.2832f * i / segs;
        float nx = cx + cosf(a) * rx, ny = cy + sinf(a) * ry;
        C2D_DrawTriangle(cx, cy, color, px, py, color, nx, ny, color, z);
        px = nx;
        py = ny;
    }
}

static void fill_circle(float cx, float cy, float z, float r, u32 color) {
    fill_ellipse(cx, cy, r, r, z, color);
}

// ---------------------------------------------------------------------------
// Íconos vectoriales dibujados con primitivas de Citro2D
// ---------------------------------------------------------------------------

#define ICON_Z 0.6f

static void draw_line_z(float x0, float y0, float x1, float y1, float thick, float z, u32 color) {
    C2D_DrawLine(x0, y0, color, x1, y1, color, thick, z);
}

static void draw_line(float x0, float y0, float x1, float y1, float thick, u32 color) {
    draw_line_z(x0, y0, x1, y1, thick, ICON_Z, color);
}

static void draw_tri_z(float x0, float y0, float x1, float y1, float x2, float y2, float z, u32 color) {
    C2D_DrawTriangle(x0, y0, color, x1, y1, color, x2, y2, color, z);
}

static void draw_tri(float x0, float y0, float x1, float y1, float x2, float y2, u32 color) {
    draw_tri_z(x0, y0, x1, y1, x2, y2, ICON_Z, color);
}

// Arco de circunferencia entre a0 y a1 (radianes), como tramos de línea
static void draw_arc(float cx, float cy, float r, float a0, float a1, float thick, u32 color) {
    const int segs = 14;
    float px = cx + cosf(a0) * r, py = cy + sinf(a0) * r;
    for (int i = 1; i <= segs; i++) {
        float a = a0 + (a1 - a0) * i / segs;
        float nx = cx + cosf(a) * r, ny = cy + sinf(a) * r;
        draw_line(px, py, nx, ny, thick, color);
        px = nx;
        py = ny;
    }
}

static void draw_ring(float cx, float cy, float r, float thick, u32 color) {
    draw_arc(cx, cy, r, 0.0f, 6.2832f, thick, color);
}

// Cuarto de círculo (esquina) como abanico: a0 en radianes, 90° en sentido horario
static void fill_corner(float cx, float cy, float r, float a0, float z, u32 color) {
    int segs = r < 4 ? 3 : (r < 9 ? 4 : 6);
    float px = cx + cosf(a0) * r, py = cy + sinf(a0) * r;
    for (int i = 1; i <= segs; i++) {
        float a = a0 + 1.5708f * i / segs;
        float nx = cx + cosf(a) * r, ny = cy + sinf(a) * r;
        C2D_DrawTriangle(cx, cy, color, px, py, color, nx, ny, color, z);
        px = nx;
        py = ny;
    }
}

// Rectángulo redondeado: tres rectángulos y cuatro esquinas (pocos triángulos,
// porque Citro2D tiene un límite de objetos por cuadro)
static void fill_round_rect(float x, float y, float w, float h, float r, float z, u32 color) {
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (r < 0.5f) { C2D_DrawRectSolid(x, y, z, w, h, color); return; }
    C2D_DrawRectSolid(x + r, y, z, w - 2 * r, h, color);
    C2D_DrawRectSolid(x, y + r, z, r, h - 2 * r, color);
    C2D_DrawRectSolid(x + w - r, y + r, z, r, h - 2 * r, color);
    fill_corner(x + r, y + r, r, 3.1416f, z, color);
    fill_corner(x + w - r, y + r, r, 4.7124f, z, color);
    fill_corner(x + w - r, y + h - r, r, 0.0f, z, color);
    fill_corner(x + r, y + h - r, r, 1.5708f, z, color);
}

// Tapa las esquinas de un rectángulo (una imagen) con el color de fondo para que
// se vean redondeadas: el área entre cada esquina y su arco
static void mask_corners(float x, float y, float w, float h, float r, float z, u32 color) {
    const float px[4] = { x, x + w, x + w, x }, py[4] = { y, y, y + h, y + h };
    const float cx[4] = { x + r, x + w - r, x + w - r, x + r }, cy[4] = { y + r, y + r, y + h - r, y + h - r };
    const float a0[4] = { 3.1416f, 4.7124f, 0.0f, 1.5708f };
    int segs = r < 4 ? 3 : (r < 9 ? 4 : 6);
    for (int c = 0; c < 4; c++) {
        float lx = cx[c] + cosf(a0[c]) * r, ly = cy[c] + sinf(a0[c]) * r;
        for (int i = 1; i <= segs; i++) {
            float a = a0[c] + 1.5708f * i / segs;
            float nx = cx[c] + cosf(a) * r, ny = cy[c] + sinf(a) * r;
            C2D_DrawTriangle(px[c], py[c], color, lx, ly, color, nx, ny, color, z);
            lx = nx;
            ly = ny;
        }
    }
}

static void icon_play(float cx, float cy, float size, u32 color) {
    // Triángulo desplazado a la derecha para que se vea centrado ópticamente
    float h = size, w = size * 0.9f, ox = size * 0.12f;
    draw_tri(cx - w / 2 + ox, cy - h / 2, cx - w / 2 + ox, cy + h / 2, cx + w / 2 + ox, cy, color);
}

static void icon_pause(float cx, float cy, float size, u32 color) {
    float bw = size * 0.3f, gap = size * 0.22f;
    fill_round_rect(cx - gap / 2 - bw, cy - size / 2, bw, size, bw * 0.3f, ICON_Z, color);
    fill_round_rect(cx + gap / 2, cy - size / 2, bw, size, bw * 0.3f, ICON_Z, color);
}

// Anterior / siguiente: dos triángulos y una barra en el extremo hacia el que apuntan
static void icon_skip(float cx, float cy, float size, bool next, u32 color) {
    float h = size * 0.8f, w = size * 0.42f, bar = size * 0.14f;
    float left = cx - (2 * w + bar) / 2, top = cy - h / 2, bottom = cy + h / 2;
    if (next) {
        draw_tri(left, top, left, bottom, left + w, cy, color);
        draw_tri(left + w, top, left + w, bottom, left + 2 * w, cy, color);
        C2D_DrawRectSolid(left + 2 * w, top, ICON_Z, bar, h, color);
    } else {
        C2D_DrawRectSolid(left, top, ICON_Z, bar, h, color);
        draw_tri(left + bar + w, top, left + bar + w, bottom, left + bar, cy, color);
        draw_tri(left + bar + 2 * w, top, left + bar + 2 * w, bottom, left + bar + w, cy, color);
    }
}

// Punta de flecha en (x, y) apuntando en la dirección (dx, dy) (unitaria)
static void arrow_head(float x, float y, float dx, float dy, float len, float half, u32 color) {
    float bx = x - dx * len, by = y - dy * len;
    draw_tri(x, y, bx - dy * half, by + dx * half, bx + dy * half, by - dx * half, color);
}

// Aleatorio: dos trazos que se cruzan, cada uno con su flecha a la derecha
static void icon_shuffle(float cx, float cy, float size, u32 color) {
    float w = size * 0.9f, h = size * 0.56f, t = size * 0.11f;
    float x0 = cx - w / 2, x1 = cx + w / 2 - size * 0.16f, y0 = cy - h / 2, y1 = cy + h / 2;
    float xa = x0 + w * 0.22f, xb = x0 + w * 0.6f;
    draw_line(x0, y0, xa, y0, t, color);
    draw_line(xa, y0, xb, y1, t, color);
    draw_line(xb, y1, x1, y1, t, color);
    draw_line(x0, y1, xa, y1, t, color);
    draw_line(xa, y1, xb, y0, t, color);
    draw_line(xb, y0, x1, y0, t, color);
    arrow_head(x1 + size * 0.18f, y0, 1, 0, size * 0.24f, size * 0.16f, color);
    arrow_head(x1 + size * 0.18f, y1, 1, 0, size * 0.24f, size * 0.16f, color);
}

// Repetir: dos arcos en círculo con flecha; con one, un "1" al centro
static void icon_repeat(float cx, float cy, float size, bool one, u32 color) {
    float r = size * 0.36f, t = size * 0.11f;
    const float g = 0.5f;   // hueco entre los arcos (radianes)
    for (int k = 0; k < 2; k++) {
        float a0 = k * 3.1416f + g, a1 = (k + 1) * 3.1416f - g * 0.3f;
        draw_arc(cx, cy, r, a0, a1, t, color);
        float ex = cx + cosf(a1) * r, ey = cy + sinf(a1) * r;
        arrow_head(ex - sinf(a1) * size * 0.14f, ey + cosf(a1) * size * 0.14f, -sinf(a1), cosf(a1),
                   size * 0.24f, size * 0.17f, color);
    }
    if (one) draw_text_centered_z(cx, cy - size * 0.24f, ICON_Z, 0.36f, color, "1");
}

// Lupa: anillo con mango diagonal
static void icon_search(float cx, float cy, float size, u32 color) {
    float r = size * 0.32f;
    float lx = cx - size * 0.08f, ly = cy - size * 0.08f;
    draw_ring(lx, ly, r, size * 0.13f, color);
    float a = 0.785f; // 45°
    draw_line(lx + cosf(a) * r, ly + sinf(a) * r, cx + size * 0.45f, cy + size * 0.45f, size * 0.17f, color);
}

// Flecha de paginador: "<" o ">" de dos trazos
static void icon_chevron(float cx, float cy, float size, bool right, u32 color) {
    float d = right ? 1.0f : -1.0f, w = size * 0.28f, h = size * 0.5f;
    draw_line(cx - d * w, cy - h, cx + d * w, cy, size * 0.22f, color);
    draw_line(cx + d * w, cy, cx - d * w, cy + h, size * 0.22f, color);
}

// Paleta de pintor: óvalo claro con agujero para el pulgar y cuatro gotas de color
static void icon_palette(float cx, float cy, float size, u32 hole_color) {
    u32 wood = C2D_Color32(236, 216, 186, 255);
    fill_ellipse(cx, cy, size * 0.5f, size * 0.4f, ICON_Z, wood);
    fill_circle(cx + size * 0.2f, cy + size * 0.14f, ICON_Z + 0.01f, size * 0.11f, hole_color);
    const u32 dots[4] = {
        C2D_Color32(239, 68, 68, 255), C2D_Color32(250, 204, 21, 255),
        C2D_Color32(34, 197, 94, 255), C2D_Color32(59, 130, 246, 255)
    };
    const float pos[4][2] = { {-0.24f, 0.08f}, {-0.16f, -0.18f}, {0.06f, -0.22f}, {0.26f, -0.1f} };
    for (int i = 0; i < 4; i++) {
        fill_circle(cx + pos[i][0] * size, cy + pos[i][1] * size, ICON_Z + 0.01f, size * 0.09f, dots[i]);
    }
}

static void update_battery(void) {
    u64 now = osGetTime();
    if (s_gfx.battery_checked && now - s_gfx.battery_checked < 1000) return;
    s_gfx.battery_checked = now;

    u8 level = 0;
    if (s_gfx.mcu_ok && R_SUCCEEDED(MCUHWC_GetBatteryLevel(&level))) {
        s_gfx.battery_percent = level > 100 ? 100 : level;
    } else if (s_gfx.ptmu_ok && R_SUCCEEDED(PTMU_GetBatteryLevel(&level))) {
        s_gfx.battery_percent = level * 20; // 0..5
    }
    u8 charging = 0;
    if (s_gfx.ptmu_ok && R_SUCCEEDED(PTMU_GetBatteryChargeState(&charging))) {
        s_gfx.battery_charging = charging != 0;
    }
}

// Pila horizontal con nivel de carga; rayo cuando está cargando
static void icon_battery(float x, float y, u32 outline) {
    update_battery();
    const float w = 22, h = 11;
    // Contorno
    C2D_DrawRectSolid(x, y, ICON_Z, w, 1.5f, outline);
    C2D_DrawRectSolid(x, y + h - 1.5f, ICON_Z, w, 1.5f, outline);
    C2D_DrawRectSolid(x, y, ICON_Z, 1.5f, h, outline);
    C2D_DrawRectSolid(x + w - 1.5f, y, ICON_Z, 1.5f, h, outline);
    C2D_DrawRectSolid(x + w, y + 3, ICON_Z, 2, h - 6, outline); // borne

    int pct = s_gfx.battery_percent;
    u32 fill = s_gfx.battery_charging ? C2D_Color32(34, 197, 94, 255)
             : (pct <= 20 ? C2D_Color32(239, 68, 68, 255) : outline);
    float inner = (w - 5) * pct / 100.0f;
    if (pct > 0 && inner < 2) inner = 2;
    C2D_DrawRectSolid(x + 2.5f, y + 2.5f, ICON_Z, inner, h - 5, fill);

    if (s_gfx.battery_charging) {
        u32 bolt = C2D_Color32(255, 255, 255, 255);
        float cx = x + w / 2, cy = y + h / 2;
        draw_tri(cx + 1, cy - 5, cx - 3, cy + 1, cx, cy + 1, bolt);
        draw_tri(cx - 1, cy + 5, cx + 3, cy - 1, cx, cy - 1, bolt);
    }
}

// Nube (SoundCloud): tres círculos y base plana
static void icon_cloud(float cx, float cy, float size, u32 color) {
    fill_circle(cx - size * 0.24f, cy + size * 0.06f, ICON_Z, size * 0.22f, color);
    fill_circle(cx + size * 0.04f, cy - size * 0.1f, ICON_Z, size * 0.3f, color);
    fill_circle(cx + size * 0.3f, cy + size * 0.08f, ICON_Z, size * 0.2f, color);
    C2D_DrawRectSolid(cx - size * 0.24f, cy + size * 0.06f, ICON_Z, size * 0.54f, size * 0.22f, color);
}

// Tarjeta SD con la esquina cortada, contactos y etiqueta
// Estrella de cinco puntas (rellena o solo el contorno)
static void icon_star(float cx, float cy, float size, bool filled, u32 color) {
    float ro = size * 0.5f, ri = size * 0.21f;
    float px[10], py[10];
    for (int k = 0; k < 10; k++) {
        float a = -1.5708f + k * 0.6283f, r = (k % 2) ? ri : ro;
        px[k] = cx + cosf(a) * r;
        py[k] = cy + sinf(a) * r + size * 0.04f;
    }
    if (filled) {
        for (int k = 0; k < 10; k++) {
            int n = (k + 1) % 10;
            draw_tri(cx, cy + size * 0.04f, px[k], py[k], px[n], py[n], color);
        }
    } else {
        for (int k = 0; k < 10; k++) {
            int n = (k + 1) % 10;
            draw_line(px[k], py[k], px[n], py[n], size * 0.09f, color);
        }
    }
}

// Servidor: tres bandejas apiladas con su luz
static void icon_server(float cx, float cy, float size, u32 color) {
    float w = size * 0.9f, h = size * 0.24f, gap = size * 0.08f;
    for (int k = -1; k <= 1; k++) {
        float y = cy + k * (h + gap) - h / 2;
        fill_round_rect(cx - w / 2, y, w, h, h * 0.3f, ICON_Z, color);
        fill_circle(cx + w / 2 - h * 0.6f, y + h / 2, ICON_Z + 0.01f, h * 0.18f, C2D_Color32(52, 152, 219, 255));
    }
}

// Bandcamp: su paralelogramo
static void icon_bandcamp(float cx, float cy, float size, u32 color) {
    float w = size * 0.95f, h = size * 0.5f, sk = size * 0.3f;
    float x0 = cx - w / 2, y0 = cy - h / 2;
    draw_tri(x0 + sk, y0, x0 + w, y0, x0, y0 + h, color);
    draw_tri(x0 + w, y0, x0 + w - sk, y0 + h, x0, y0 + h, color);
}

static void icon_sdcard(float cx, float cy, float size, u32 color, u32 detail) {
    float w = size * 0.68f, h = size * 0.88f, bev = size * 0.22f;
    float x0 = cx - w / 2, y0 = cy - h / 2;
    C2D_DrawRectSolid(x0, y0 + bev, ICON_Z, w, h - bev, color);
    C2D_DrawRectSolid(x0 + bev, y0, ICON_Z, w - bev, bev, color);
    draw_tri(x0, y0 + bev, x0 + bev, y0, x0 + bev, y0 + bev, color);
    for (int i = 0; i < 4; i++) {
        C2D_DrawRectSolid(x0 + bev + 1 + i * (w - bev - 2) / 4.0f, y0 + size * 0.06f, ICON_Z + 0.01f,
                          (w - bev - 2) / 4.0f - 1.5f, size * 0.16f, detail);
    }
    C2D_DrawRectSolid(x0 + w * 0.15f, y0 + h * 0.55f, ICON_Z + 0.01f, w * 0.7f, h * 0.3f, detail);
}

// Casa: volver al menú
static void icon_home(float cx, float cy, float size, u32 color) {
    draw_tri(cx - size * 0.5f, cy - size * 0.02f, cx + size * 0.5f, cy - size * 0.02f, cx, cy - size * 0.5f, color);
    C2D_DrawRectSolid(cx - size * 0.34f, cy - size * 0.04f, ICON_Z, size * 0.68f, size * 0.48f, color);
}

// Mando: cuerpo con empuñaduras, cruceta a la izquierda y dos botones a la derecha
static void icon_gamepad(float cx, float cy, float size, u32 color, u32 detail) {
    float w = size, h = size * 0.5f;
    fill_round_rect(cx - w / 2, cy - h / 2, w, h, h * 0.45f, ICON_Z, color);
    fill_circle(cx - w * 0.3f, cy + h * 0.32f, ICON_Z, h * 0.42f, color);
    fill_circle(cx + w * 0.3f, cy + h * 0.32f, ICON_Z, h * 0.42f, color);
    float dx = cx - w * 0.24f, t = size * 0.08f, l = size * 0.26f;
    C2D_DrawRectSolid(dx - l / 2, cy - t / 2, ICON_Z + 0.01f, l, t, detail);
    C2D_DrawRectSolid(dx - t / 2, cy - l / 2, ICON_Z + 0.01f, t, l, detail);
    fill_circle(cx + w * 0.18f, cy + h * 0.1f, ICON_Z + 0.01f, size * 0.06f, detail);
    fill_circle(cx + w * 0.3f, cy - h * 0.12f, ICON_Z + 0.01f, size * 0.06f, detail);
}

// Descarga: flecha hacia abajo sobre una bandeja
static void icon_download(float cx, float cy, float size, u32 color) {
    float t = size * 0.13f;
    C2D_DrawRectSolid(cx - t / 2, cy - size * 0.45f, ICON_Z, t, size * 0.5f, color);
    draw_tri(cx - size * 0.3f, cy - size * 0.02f, cx + size * 0.3f, cy - size * 0.02f, cx, cy + size * 0.28f, color);
    C2D_DrawRectSolid(cx - size * 0.42f, cy + size * 0.36f, ICON_Z, size * 0.84f, t, color);
    C2D_DrawRectSolid(cx - size * 0.42f, cy + size * 0.18f, ICON_Z, t, size * 0.2f, color);
    C2D_DrawRectSolid(cx + size * 0.42f - t, cy + size * 0.18f, ICON_Z, t, size * 0.2f, color);
}

static void fill_quad(float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3,
                      float z, u32 color);

// Engranaje: dientes alrededor de un aro con hueco central
static void icon_gear(float cx, float cy, float size, u32 color, u32 hole) {
    float r = size * 0.32f, tooth = size * 0.17f;
    for (int i = 0; i < 8; i++) {
        float a = i * 6.2832f / 8, c = cosf(a), s = sinf(a), w = size * 0.11f;
        float x0 = cx + c * r, y0 = cy + s * r, x1 = cx + c * (r + tooth), y1 = cy + s * (r + tooth);
        fill_quad(x0 - s * w, y0 + c * w, x1 - s * w, y1 + c * w, x1 + s * w, y1 - c * w, x0 + s * w, y0 - c * w,
                  ICON_Z, color);
    }
    fill_circle(cx, cy, ICON_Z, r + size * 0.04f, color);
    fill_circle(cx, cy, ICON_Z + 0.01f, size * 0.13f, hole);
}

static void draw_cfg_button(float x, bool touch_down, int touch_x, int touch_y, const UITheme* theme) {
    bool active = touch_down && touch_x >= x - 2 && touch_x <= x + BAR_BTN_W + 2 && touch_y >= 210 && touch_y <= 238;
    u32 bg = active ? theme->accent_active : theme->control_btn_bg;
    fill_round_rect(x, 212, BAR_BTN_W, 24, 7, 0.5f, bg);
    icon_gear(x + BAR_BTN_W / 2.0f, 224, 18, theme->control_icon, bg);
}

// Visto bueno (pista ya descargada)
static void icon_check(float cx, float cy, float size, u32 color) {
    draw_line(cx - size * 0.4f, cy, cx - size * 0.1f, cy + size * 0.3f, size * 0.18f, color);
    draw_line(cx - size * 0.1f, cy + size * 0.3f, cx + size * 0.45f, cy - size * 0.35f, size * 0.18f, color);
}

// Corchea: cabeza, plica y bandera
// Micrófono (letra de la canción)
static void icon_mic(float cx, float cy, float size, u32 color) {
    float k = size / 16.0f;
    fill_round_rect(cx - 3 * k, cy - 8 * k, 6 * k, 10 * k, 3 * k, ICON_Z, color);
    draw_arc(cx, cy - 1 * k, 5.5f * k, 0.0f, 3.1416f, 1.5f * k, color);
    draw_line(cx, cy + 4.5f * k, cx, cy + 7.5f * k, 1.6f * k, color);
    draw_line(cx - 3 * k, cy + 7.5f * k, cx + 3 * k, cy + 7.5f * k, 1.6f * k, color);
}

static void icon_note(float x, float y, float size, u32 color) {
    fill_ellipse(x, y, size * 0.3f, size * 0.22f, ICON_Z, color);
    draw_line(x + size * 0.26f, y, x + size * 0.26f, y - size * 0.85f, size * 0.12f, color);
    draw_line(x + size * 0.26f, y - size * 0.85f, x + size * 0.6f, y - size * 0.55f, size * 0.12f, color);
}

// Playlist: tres renglones y una corchea pequeña
// Ícono de código QR: tres esquinas y unos módulos (hole = color del fondo)
static void icon_qr(float cx, float cy, float size, u32 color, u32 hole) {
    float s = size / 7.0f, x0 = cx - size / 2, y0 = cy - size / 2;
    const float corners[3][2] = { {0, 0}, {4, 0}, {0, 4} };
    for (int k = 0; k < 3; k++) {
        float x = x0 + corners[k][0] * s, y = y0 + corners[k][1] * s;
        C2D_DrawRectSolid(x, y, 0.6f, 3 * s, 3 * s, color);
        C2D_DrawRectSolid(x + s * 0.8f, y + s * 0.8f, 0.61f, s * 1.4f, s * 1.4f, hole);
        C2D_DrawRectSolid(x + s * 1.2f, y + s * 1.2f, 0.62f, s * 0.6f, s * 0.6f, color);
    }
    C2D_DrawRectSolid(x0 + 4 * s, y0 + 4 * s, 0.6f, s, s, color);
    C2D_DrawRectSolid(x0 + 6 * s, y0 + 5 * s, 0.6f, s, 2 * s, color);
    C2D_DrawRectSolid(x0 + 4 * s, y0 + 6 * s, 0.6f, s, s, color);
}

// Corazón: dos círculos y un triángulo
static void icon_heart(float cx, float cy, float size, u32 color) {
    float r = size * 0.27f;
    fill_circle(cx - r * 0.95f, cy - r * 0.45f, 0.6f, r, color);
    fill_circle(cx + r * 0.95f, cy - r * 0.45f, 0.6f, r, color);
    C2D_DrawTriangle(cx - r * 1.9f, cy - r * 0.2f, color, cx + r * 1.9f, cy - r * 0.2f, color, cx, cy + size * 0.5f,
                     color, 0.6f);
}

static void icon_playlist(float cx, float cy, float size, u32 color) {
    float t = size * 0.12f, x0 = cx - size * 0.45f;
    C2D_DrawRectSolid(x0, cy - size * 0.32f, ICON_Z, size * 0.62f, t, color);
    C2D_DrawRectSolid(x0, cy - size * 0.06f, ICON_Z, size * 0.62f, t, color);
    C2D_DrawRectSolid(x0, cy + size * 0.20f, ICON_Z, size * 0.36f, t, color);
    icon_note(cx + size * 0.18f, cy + size * 0.30f, size * 0.5f, color);
}

// ---------------------------------------------------------------------------
// Mascota: un cubo con dos ojitos cuadrados, dibujado en pseudo-3D (cara frontal,
// superior y lateral). (cx, base_y) es el centro de su base; s escala el dibujo
// (1.0 ≈ 50 px de alto).
// ---------------------------------------------------------------------------

static void fill_quad(float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3,
                      float z, u32 color) {
    draw_tri_z(x0, y0, x1, y1, x2, y2, z, color);
    draw_tri_z(x0, y0, x2, y2, x3, y3, z, color);
}

static void draw_mascot(float cx, float base_y, float s, const MascotViewModel* m, const UITheme* th) {
    float t = anim_time();
    u32 front = th->mascot_body;
    u32 top = th->mascot_light;
    u32 side = shade(front, 0.68f);
    u32 eye_white = C2D_Color32(250, 250, 250, 255);
    u32 ink = C2D_Color32(24, 24, 32, 255);
    MascotState st = m->state;
    // Capas propias, de atrás hacia adelante (Citro2D dibuja encima lo de mayor z)
    const float Z_SHADOW = 0.69f, Z_FACE = 0.72f, Z_EYE = 0.75f, Z_PUPIL = 0.76f;
    const float Z_SHINE = 0.77f, Z_FX = 0.80f;

    // Movimiento: respira, se balancea o rebota con los graves (estirar y aplastar)
    float hop = 0.0f, sway = 0.0f, squash = 0.0f;
    if (st == MASCOT_SLEEP) squash = sinf(t * 1.6f) * 0.03f;
    else if (st == MASCOT_DANCE) {
        float beat = fabsf(sinf(t * 5.0f));
        hop = beat * (3.0f + 6.0f * m->energy) * s;
        squash = (1.0f - beat) * 0.12f - 0.04f;   // aplasta al tocar el piso, se estira en el aire
        sway = sinf(t * 2.5f) * 3.0f * s;
    } else squash = sinf(t * 1.2f) * 0.015f;

    float W = 44 * s * (1.0f + squash), H = 40 * s * (1.0f - squash), d = 10 * s;
    float x0 = cx - (W + d) / 2 + sway, y0 = base_y - H - hop;  // esquina superior izquierda del frente

    // Sombra en el piso: más chica cuanto más alto salta
    float sh = 1.0f - hop / (12 * s + 1);
    fill_ellipse(cx + d / 2, base_y + 1.5f * s, (W * 0.55f + d) * sh, 3.5f * s * sh, Z_SHADOW,
                 C2D_Color32(0, 0, 0, 70));

    // Cubo de bordes suaves como el del logo: la cara de atrás (desplazada en
    // diagonal) une su contorno con la del frente; tapa clara, lado oscuro y frente
    // con degradado
    float r = 7.0f * s;
    if (r > W / 4) r = W / 4;
    if (r > H / 4) r = H / 4;
    const float k = 0.7071f;
    float bx = x0 + d, by = y0 - d;
    float fl = x0 + r, fr = x0 + W - r, ft = y0 + r, fb = y0 + H - r;   // centros de las esquinas del frente
    fill_round_rect(bx, by, W, H, r, Z_FACE - 0.006f, top);
    // Tapa: franja entre el borde superior del frente y el de atrás
    fill_quad(fl - k * r, ft - k * r, fl - k * r + d, ft - k * r - d, fr + k * r + d, ft - k * r - d,
              fr + k * r, ft - k * r, Z_FACE - 0.005f, top);
    // Lado derecho: franja diagonal más la parte derecha de la cara de atrás
    fill_quad(fr + k * r, ft - k * r, fr + k * r + d, ft - k * r - d, fr + k * r + d, fb + k * r - d,
              fr + k * r, fb + k * r, Z_FACE - 0.004f, side);
    C2D_DrawRectSolid(fr + d, ft - d, Z_FACE - 0.004f, r, fb - ft, side);
    fill_corner(fr + d, ft - d, r, -0.7854f, Z_FACE - 0.004f, side);
    fill_corner(fr + d, fb - d, r, -0.7854f + 0.7854f, Z_FACE - 0.004f, side);
    // Frente: degradado vertical (más claro arriba), esquinas redondeadas
    u32 f_top = lerp_color(front, top, 0.35f), f_bot = shade(front, 0.88f);
    u32 c_r1 = lerp_color(f_top, f_bot, r / H), c_r2 = lerp_color(f_top, f_bot, 1.0f - r / H);
    C2D_DrawRectangle(fl, y0, Z_FACE, fr - fl, H, f_top, f_top, f_bot, f_bot);
    C2D_DrawRectangle(x0, ft, Z_FACE, r, fb - ft, c_r1, c_r1, c_r2, c_r2);
    C2D_DrawRectangle(fr, ft, Z_FACE, r, fb - ft, c_r1, c_r1, c_r2, c_r2);
    u32 c_t = lerp_color(f_top, f_bot, r * 0.5f / H), c_b = lerp_color(f_top, f_bot, 1.0f - r * 0.5f / H);
    fill_corner(fl, ft, r, 3.1416f, Z_FACE, c_t);
    fill_corner(fr, ft, r, 4.7124f, Z_FACE, c_t);
    fill_corner(fr, fb, r, 0.0f, Z_FACE, c_b);
    fill_corner(fl, fb, r, 1.5708f, Z_FACE, c_b);
    // Brillo suave en la arista superior del frente
    fill_round_rect(x0 + r * 0.8f, y0 + 1.5f * s, W - r * 1.6f, 2.0f * s, 1.0f * s, Z_FACE + 0.005f,
                    with_alpha(C2D_Color32(255, 255, 255, 255), 70));

    // Hacia dónde mira según lo que hace
    float lx = sinf(t * 0.7f) * 0.5f, ly = 0.0f;
    if (st == MASCOT_CLOUD || st == MASCOT_SERVER || st == MASCOT_BANDCAMP) { lx = 0.75f; ly = -0.75f; }
    if (st == MASCOT_LOCAL) { lx = -0.7f; ly = 0.7f; }
    if (st == MASCOT_SEARCH) { lx = sinf(t * 5.0f); ly = 0.0f; }
    if (st == MASCOT_LOADING) { lx = 0.6f; ly = -0.85f; }  // mira hacia arriba, pensando
    bool blink = (st == MASCOT_CLOUD || st == MASCOT_LOCAL || st == MASCOT_SERVER || st == MASCOT_BANDCAMP) &&
                 fmodf(t, 4.0f) < 0.13f;
    bool happy = st == MASCOT_DANCE || st == MASCOT_AWAKE;   // ojos ^ ^ como en el logo

    // Ojos: ^ ^ contentos, una línea al dormir o parpadear, y redondos (mirando) en lo demás
    float es = 11 * s, ey = y0 + H * 0.42f, fcx = x0 + W / 2;
    for (int sd = -1; sd <= 1; sd += 2) {
        float ex = fcx + sd * 10 * s;
        if (st == MASCOT_SLEEP || blink) {
            draw_line_z(ex - es / 2, ey + 1 * s, ex + es / 2, ey + 1 * s, 2.2f * s, Z_PUPIL, ink);
        } else if (happy) {
            float hb = st == MASCOT_DANCE ? 0.0f : sinf(t * 1.5f) * 0.4f * s;
            draw_line_z(ex - es * 0.45f, ey + 2 * s + hb, ex, ey - 2.5f * s + hb, 2.3f * s, Z_PUPIL, ink);
            draw_line_z(ex, ey - 2.5f * s + hb, ex + es * 0.45f, ey + 2 * s + hb, 2.3f * s, Z_PUPIL, ink);
            fill_circle(ex, ey - 2.5f * s + hb, Z_PUPIL, 1.15f * s, ink);
        } else {
            fill_round_rect(ex - es / 2, ey - es / 2, es, es, es * 0.38f, Z_EYE, eye_white);
            float px = ex + lx * 2.6f * s, py = ey + ly * 2.6f * s;
            fill_circle(px, py, Z_PUPIL, 2.8f * s, ink);
            fill_circle(px - 0.9f * s, py - 0.9f * s, Z_SHINE, 0.9f * s, eye_white);
        }
    }

    // Mejillas rosadas redondas y boca
    u32 blush = C2D_Color32(255, 128, 160, 150);
    fill_ellipse(fcx - 15.5f * s, ey + 7.5f * s, 4.2f * s, 2.8f * s, Z_EYE, blush);
    fill_ellipse(fcx + 15.5f * s, ey + 7.5f * s, 4.2f * s, 2.8f * s, Z_EYE, blush);
    float my = y0 + H * 0.72f;
    if (st == MASCOT_DANCE) {
        fill_round_rect(fcx - 3 * s, my - 1.5f * s, 6 * s, 4.5f * s, 2 * s, Z_PUPIL, ink); // boca abierta
    } else if (st == MASCOT_SLEEP) {
        fill_ellipse(fcx, my, 1.8f * s, 1.5f * s, Z_PUPIL, ink);                    // "o" dormida
    } else if (st == MASCOT_LOADING) {
        draw_line_z(fcx - 3 * s, my, fcx + 3 * s, my, 1.6f * s, Z_PUPIL, ink);      // boca recta, pensando
    } else if (st == MASCOT_AWAKE) {
        fill_ellipse(fcx, my - 0.5f * s, 2.2f * s, 2.5f * s, Z_PUPIL, ink);         // "o" del logo
    } else {
        draw_line_z(fcx - 3.5f * s, my - 1 * s, fcx, my + 1 * s, 1.6f * s, Z_PUPIL, ink); // sonrisa
        draw_line_z(fcx, my + 1 * s, fcx + 3.5f * s, my - 1 * s, 1.6f * s, Z_PUPIL, ink);
    }

    // Detalles de cada estado, alrededor del cubo
    float ox = x0 + W + d, oy = y0 - d;  // esquina superior derecha del cubo
    if (st == MASCOT_SLEEP) {
        // ZzZ que suben y se desvanecen
        for (int i = 0; i < 3; i++) {
            float ph = fmodf(t * 0.55f + i / 3.0f, 1.0f);
            u8 alpha = (u8)(255 * (ph < 0.15f ? ph / 0.15f : 1.0f - (ph - 0.15f) / 0.85f));
            draw_text_z(ox + (2 + ph * 16) * s, oy - (8 + ph * 26) * s, Z_FX, (0.32f + ph * 0.3f) * s,
                        with_alpha(th->text_primary, alpha), i == 1 ? "z" : "Z");
        }
    } else if (st == MASCOT_CLOUD) {
        icon_cloud(ox + 14 * s, oy - 12 * s + sinf(t * 2.0f) * 2 * s, 22 * s, C2D_Color32(255, 119, 0, 255));
    } else if (st == MASCOT_SERVER) {
        icon_server(ox + 14 * s, oy - 12 * s + sinf(t * 2.0f) * 2 * s, 20 * s, C2D_Color32(52, 152, 219, 255));
    } else if (st == MASCOT_BANDCAMP) {
        icon_bandcamp(ox + 14 * s, oy - 12 * s + sinf(t * 2.0f) * 2 * s, 22 * s, C2D_Color32(98, 154, 169, 255));
    } else if (st == MASCOT_LOCAL) {
        icon_sdcard(x0 - 16 * s, y0 + H * 0.55f + sinf(t * 2.0f) * 2 * s, 20 * s, th->accent,
                    with_alpha(C2D_Color32(255, 255, 255, 255), 200));
    } else if (st == MASCOT_SEARCH) {
        icon_search(ox + 12 * s, oy - 6 * s, 16 * s, th->accent);
    } else if (st == MASCOT_LOADING) {
        float scx = ox + 12 * s, scy = oy - 8 * s, r = 8 * s;
        if (th->is_segmented) {
            // Y2K: spinner clásico de 8 puntos que avanza a saltos; el líder es el más
            // grande y oscuro y los demás se van aclarando detrás de él
            int lead = (int)(t * 10.0f) % 8;
            for (int i = 0; i < 8; i++) {
                int age = (lead - i + 8) % 8;          // 0 = líder
                float k = 1.0f - age / 8.0f;
                float a = i * 0.7854f - 1.5708f;       // empieza arriba, sentido horario
                fill_circle(scx + cosf(a) * r, scy + sinf(a) * r, Z_FX, (1.0f + 1.2f * k) * s,
                            with_alpha(th->text_secondary, (u8)(40 + 215 * k)));
            }
        } else {
            // Modern: una sola pieza tipo cometa, del color de la barra de progreso,
            // que se desvanece hacia la cola y termina en una cabeza redonda
            // Banda continua de triángulos con el degradado por vértice (sin uniones visibles)
            const int segs = 20;
            float a0 = t * 6.0f, span = 4.4f, thick = 2.6f * s;
            float ri = r - thick / 2, ro = r + thick / 2;
            for (int i = 0; i < segs; i++) {
                float a = a0 + span * i / segs, b = a0 + span * (i + 1) / segs;
                u32 ca = with_alpha(th->progress_fill, (u8)(255.0f * i / segs));
                u32 cb = with_alpha(th->progress_fill, (u8)(255.0f * (i + 1) / segs));
                float aix = scx + cosf(a) * ri, aiy = scy + sinf(a) * ri, aox = scx + cosf(a) * ro, aoy = scy + sinf(a) * ro;
                float bix = scx + cosf(b) * ri, biy = scy + sinf(b) * ri, box = scx + cosf(b) * ro, boy = scy + sinf(b) * ro;
                C2D_DrawTriangle(aix, aiy, ca, aox, aoy, ca, box, boy, cb, Z_FX);
                C2D_DrawTriangle(aix, aiy, ca, box, boy, cb, bix, biy, cb, Z_FX);
            }
            float ah = a0 + span;
            fill_circle(scx + cosf(ah) * r, scy + sinf(ah) * r, Z_FX, thick / 2, th->progress_fill);
        }
    } else if (st == MASCOT_DANCE) {
        for (int i = 0; i < 2; i++) {
            float ph = fmodf(t * 0.5f + i * 0.5f, 1.0f);
            u8 alpha = (u8)(255 * (1.0f - ph));
            float nx = (i ? ox + 8 * s : x0 - 10 * s) + sinf(ph * 6.0f) * 4 * s;
            icon_note(nx, y0 + 4 * s - ph * 30 * s, 11 * s, with_alpha(i ? th->viz_mid : th->viz_low, alpha));
        }
    }
}

static C3D_Tex s_artwork_tex;
static bool s_artwork_tex_loaded = false;

void gfx_clear_artwork(void) {
    if (s_artwork_tex_loaded) {
        C3D_TexDelete(&s_artwork_tex);
        s_artwork_tex_loaded = false;
    }
}

// Sube una imagen RGBA a una textura de 128x128 (escalada) en el orden de mosaico de la GPU
static bool upload_cover(C3D_Tex* tex, bool* loaded, const uint8_t* rgba, int w, int h) {
    if (*loaded) {
        C3D_TexDelete(tex);
        *loaded = false;
    }
    if (!rgba || w <= 0 || h <= 0) return false;
    const int tex_w = 128, tex_h = 128;
    if (!C3D_TexInit(tex, tex_w, tex_h, GPU_RGBA8)) return false;

    uint32_t* dst = (uint32_t*)tex->data;
    memset(dst, 0, tex_w * tex_h * sizeof(uint32_t));
    static const uint8_t morton_table[8][8] = {
        { 0,  1,  4,  5, 16, 17, 20, 21 },
        { 2,  3,  6,  7, 18, 19, 22, 23 },
        { 8,  9, 12, 13, 24, 25, 28, 29 },
        {10, 11, 14, 15, 26, 27, 30, 31 },
        {32, 33, 36, 37, 48, 49, 52, 53 },
        {34, 35, 38, 39, 50, 51, 54, 55 },
        {40, 41, 44, 45, 56, 57, 60, 61 },
        {42, 43, 46, 47, 58, 59, 62, 63 }
    };
    int tiles_x = tex_w / 8;
    const uint32_t* src32 = (const uint32_t*)rgba;
    for (int y = 0; y < tex_h; y++) {
        int src_y = (y * h) / tex_h;
        for (int x = 0; x < tex_w; x++) {
            int src_x = (x * w) / tex_w;
            int p_idx = ((y / 8) * tiles_x + x / 8) * 64 + morton_table[y % 8][x % 8];
            uint32_t col = src32[src_y * w + src_x];
            // GPU_RGBA8 espera R en el byte alto: 0xRRGGBBAA
            dst[p_idx] = ((col & 0xFF) << 24) | (((col >> 8) & 0xFF) << 16) | (((col >> 16) & 0xFF) << 8) | (col >> 24);
        }
    }
    C3D_TexFlush(tex);
    *loaded = true;
    return true;
}

static const Tex3DS_SubTexture s_cover_sub = { .width = 128, .height = 128, .left = 0.0f, .top = 1.0f, .right = 1.0f,
                                               .bottom = 0.0f };

void gfx_set_artwork_rgba(const uint8_t* rgba, int w, int h) {
    upload_cover(&s_artwork_tex, &s_artwork_tex_loaded, rgba, w, h);
}

bool gfx_set_artwork_library(int album) {
    if (album < 0) return false;
    C3D_Tex tex;
    if (!C3D_TexInit(&tex, LIB_COVER_SIZE, LIB_COVER_SIZE, GPU_RGB565)) return false;
    // La biblioteca la guarda ya en el formato de la GPU (RGB565 en mosaico)
    if (!library_copy_cover(album, (u16*)tex.data)) {
        C3D_TexDelete(&tex);
        return false;
    }
    C3D_TexSetFilter(&tex, GPU_LINEAR, GPU_LINEAR);
    C3D_TexFlush(&tex);
    gfx_clear_artwork();
    s_artwork_tex = tex;
    s_artwork_tex_loaded = true;
    return true;
}

static C3D_Tex s_pl_tex;
static bool s_pl_tex_loaded = false;

void gfx_set_playlist_cover_rgba(const uint8_t* rgba, int w, int h) {
    upload_cover(&s_pl_tex, &s_pl_tex_loaded, rgba, w, h);
}

void gfx_clear_playlist_cover(void) {
    if (s_pl_tex_loaded) {
        C3D_TexDelete(&s_pl_tex);
        s_pl_tex_loaded = false;
    }
}

// Dibuja la carátula o el disco de vinilo estilizado
// "02:14 / 03:45", o "EN VIVO · 12:03" en una radio
static void format_time(const PlaybackViewModel* pb, bool pad, char* out, size_t out_sz) {
    uint32_t cur = pb->elapsed_ms / 1000, tot = pb->duration_ms / 1000;
    if (pb->is_live)
        snprintf(out, out_sz, pad ? "%s · %02lu:%02lu" : "%s · %lu:%02lu", L("EN VIVO"), (unsigned long)(cur / 60),
                 (unsigned long)(cur % 60));
    else
        snprintf(out, out_sz, pad ? "%02lu:%02lu / %02lu:%02lu" : "%lu:%02lu / %lu:%02lu", (unsigned long)(cur / 60),
                 (unsigned long)(cur % 60), (unsigned long)(tot / 60), (unsigned long)(tot % 60));
}

static void draw_artwork(float x, float y, float size, const UITheme* theme) {
    fill_round_rect(x - 2, y - 2, size + 4, size + 4, 9, 0.5f, theme->panel_border);

    if (s_artwork_tex_loaded) {
        Tex3DS_SubTexture subtex = {
            .width = 128,
            .height = 128,
            .left = 0.0f,
            .top = 1.0f,
            .right = 1.0f,
            .bottom = 0.0f
        };
        C2D_Image img = { &s_artwork_tex, &subtex };
        C2D_DrawImageAt(img, x, y, 0.5f, NULL, size / 128.0f, size / 128.0f);
        mask_corners(x, y, size, size, 7, 0.51f, theme->panel_border);
        return;
    }

    // Marco exterior con sombra/borde
    fill_round_rect(x, y, size, size, 7, 0.5f, C2D_Color32(18, 20, 26, 255));

    // Disco de vinilo interior con ranuras
    float cx = x + size * 0.5f;
    float cy = y + size * 0.5f;
    float r = size * 0.44f;

    fill_circle(cx, cy, 0.5f, r, C2D_Color32(28, 30, 36, 255));
    fill_circle(cx, cy, 0.5f, r * 0.85f, C2D_Color32(20, 22, 28, 255));
    fill_circle(cx, cy, 0.5f, r * 0.70f, C2D_Color32(32, 34, 42, 255));
    fill_circle(cx, cy, 0.5f, r * 0.55f, C2D_Color32(24, 26, 32, 255));

    // Galleta central del vinilo con color de acento
    fill_circle(cx, cy, 0.5f, r * 0.35f, theme->accent);
    fill_circle(cx, cy, 0.5f, 4.0f, C2D_Color32(12, 14, 18, 255));
}

// --- Visualizadores ---------------------------------------------------------------
// Cinco diseños sobre el mismo espectro. Ocupan la franja de abajo de la pantalla superior,
// directamente sobre el fondo del tema.

#define VIZ_X 20.0f
#define VIZ_W 360.0f
#define VIZ_BASE 220.0f
#define VIZ_H 58.0f

// Color de graves (0) a agudos (1)
static u32 viz_color(const UITheme* th, float t) {
    return t < 0.5f ? lerp_color(th->viz_low, th->viz_mid, t * 2.0f) : lerp_color(th->viz_mid, th->viz_high, t * 2.0f - 1.0f);
}

// Media luna que remata una barra (dir -1: hacia arriba, 1: hacia abajo)
static void viz_cap(float x, float y, float r, float dir, float z, u32 color) {
    static const float cs[7] = { 1, 0.866f, 0.5f, 0, -0.5f, -0.866f, -1 }, sn[7] = { 0, 0.5f, 0.866f, 1, 0.866f, 0.5f, 0 };
    for (int i = 0; i < 6; i++)
        C2D_DrawTriangle(x, y, color, x + cs[i] * r, y + sn[i] * r * dir, color, x + cs[i + 1] * r, y + sn[i + 1] * r * dir, color, z);
}

// Barra con las dos puntas redondas y degradado
static void viz_capsule(float cx, float top, float bottom, float r, float z, u32 ct, u32 cb) {
    if (bottom - top < 2 * r) top = bottom - 2 * r;
    viz_cap(cx, top + r, r, -1, z, ct);
    viz_cap(cx, bottom - r, r, 1, z, cb);
    if (bottom - top > 2 * r) C2D_DrawRectangle(cx - r, top + r, z, 2 * r, bottom - top - 2 * r, ct, ct, cb, cb);
}

// Barras finas de puntas redondas, con halo, pico que flota y reflejo
static void viz_bars(const Spectrum* sp, const UITheme* th) {
    const float slot = VIZ_W / FFT_LEVELS, r = 3.4f, base = VIZ_BASE - 6;
    for (int i = 0; i < FFT_LEVELS; i++) {
        float cx = VIZ_X + (i + 0.5f) * slot, v = sp->level[i], h = 2 * r + v * (VIZ_H - 2 * r);
        u32 c = viz_color(th, (float)i / (FFT_LEVELS - 1)), hot = lerp_color(c, th->viz_peak, 0.35f * v);
        float top = base - h;
        // Halo: más visible mientras más fuerte
        u32 glow = with_alpha(c, (u8)(70 * v));
        C2D_DrawRectangle(cx - slot, top - 3, 0.46f, slot, h, with_alpha(c, 0), glow, with_alpha(c, 0), with_alpha(c, 0));
        C2D_DrawRectangle(cx, top - 3, 0.46f, slot, h, glow, with_alpha(c, 0), with_alpha(c, 0), with_alpha(c, 0));
        viz_capsule(cx, top, base, r, 0.5f, hot, lerp_color(c, th->bg_top, 0.45f));
        // Pico
        float py = base - 2 * r - sp->peak[i] * (VIZ_H - 2 * r) - 3.5f;
        if (sp->peak[i] > 0.02f) fill_round_rect(cx - r, py - 2, 2 * r, 2, 1, 0.52f, with_alpha(lerp_color(c, th->viz_peak, 0.6f), 230));
        // Reflejo en el piso
        float rh = 4 + h * 0.22f;
        C2D_DrawRectangle(cx - r, base + 2, 0.48f, 2 * r, rh, with_alpha(c, 80), with_alpha(c, 80), with_alpha(c, 0), with_alpha(c, 0));
    }
}

// Líneas finas simétricas desde el centro: graves al medio, agudos hacia los lados
static void viz_mirror(const Spectrum* sp, const UITheme* th) {
    const int half = FFT_LEVELS - 1;
    const float slot = VIZ_W / (2 * half + 1), cy = VIZ_BASE - VIZ_H / 2 + 6, r = 1.6f;
    for (int i = -half; i <= half; i++) {
        int b = i < 0 ? -i : i;
        float t = (float)b / half, cx = VIZ_X + VIZ_W / 2 + i * slot;
        float edge = 1.0f - 0.35f * t * t;                      // se afina hacia los bordes
        float h = r + sp->level[b] * edge * (VIZ_H / 2 + 2);
        u32 c = viz_color(th, t), tip = lerp_color(c, th->viz_peak, 0.25f), soft = with_alpha(c, (u8)(50 * sp->level[b]));
        C2D_DrawRectangle(cx - 2.8f, cy - h, 0.46f, 5.6f, 2 * h, with_alpha(c, 0), with_alpha(c, 0), soft, soft);
        viz_capsule(cx, cy - h, cy, r, 0.5f, tip, c);
        viz_capsule(cx, cy, cy + h, r, 0.5f, c, with_alpha(c, 110));
        if (h > 2 * r) C2D_DrawRectSolid(cx - r, cy - r, 0.505f, 2 * r, 2 * r, c);
    }
}

// Curva suave (Catmull-Rom) que pasa por todas las bandas; cae a cero en los extremos
static float viz_curve(const float* v, float u) {
    float p = u * (FFT_LEVELS + 1) - 1.0f;
    int i = (int)floorf(p);
    float f = p - (float)i, y[4];
    for (int k = 0; k < 4; k++) {
        int j = i - 1 + k;
        y[k] = j < 0 || j >= FFT_LEVELS ? 0 : j > 0 && j < FFT_LEVELS - 1 ? v[j] * 0.5f + (v[j - 1] + v[j + 1]) * 0.25f : v[j];
    }
    float r = y[1] + 0.5f * f * (y[2] - y[0] + f * (2 * y[0] - 5 * y[1] + 4 * y[2] - y[3] + f * (3 * (y[1] - y[2]) + y[3] - y[0])));
    return r < 0 ? 0 : r;
}

static void viz_wave(const Spectrum* sp, const UITheme* th) {
    const int n = 90;
    const float step = SCREEN_TOP_W / (float)n, base = SCREEN_TOP_H, floor_h = 14;
    // De atrás hacia adelante: el eco lento, uno intermedio y la ola
    for (int layer = 0; layer < 3; layer++) {
        float z = 0.44f + layer * 0.02f, py = 0;
        u32 pc = 0;
        for (int i = 0; i <= n; i++) {
            float u = (float)i / n, a = viz_curve(sp->slow, u), b = viz_curve(sp->level, u);
            float v = layer == 0 ? a * 1.25f : layer == 1 ? (a + b) * 0.52f : b * 0.86f;
            float x = i * step, y = base - floor_h - (v > 1 ? 1 : v) * (VIZ_H + 4);
            u32 c = viz_color(th, layer == 0 ? 1.0f - u * 0.4f : u);
            if (i > 0) {
                u8 up = layer == 0 ? 60 : layer == 1 ? 80 : 190, dn = layer == 2 ? 40 : 10;
                u32 a0 = with_alpha(pc, up), a1 = with_alpha(c, up), b0 = with_alpha(pc, dn), b1 = with_alpha(c, dn);
                C2D_DrawTriangle(x - step, py, a0, x, y, a1, x, base, b1, z);
                C2D_DrawTriangle(x - step, py, a0, x, base, b1, x - step, base, b0, z);
                if (layer == 2) {
                    u32 l0 = lerp_color(pc, th->viz_peak, 0.55f), l1 = lerp_color(c, th->viz_peak, 0.55f);
                    C2D_DrawLine(x - step, py, with_alpha(pc, 70), x, y, with_alpha(c, 70), 6, 0.49f);
                    C2D_DrawLine(x - step, py, l0, x, y, l1, 2, 0.5f);
                }
            }
            py = y;
            pc = c;
        }
    }
}

// Atardecer de los ochenta: sol a rayas, barras de neón y una rejilla que avanza
static void viz_neon(const Spectrum* sp, float time, const UITheme* th) {
    const float hz = 210, cx = SCREEN_TOP_W / 2.0f;
    // Sol: crece con los graves
    float R = 58 + 6 * sp->bass;
    C2D_DrawRectangle(cx - 130, hz - 60, 0.43f, 130, 60, with_alpha(th->viz_mid, 0), with_alpha(th->viz_mid, 0), with_alpha(th->viz_mid, 0), with_alpha(th->viz_mid, 90));
    C2D_DrawRectangle(cx, hz - 60, 0.43f, 130, 60, with_alpha(th->viz_mid, 0), with_alpha(th->viz_mid, 0), with_alpha(th->viz_mid, 90), with_alpha(th->viz_mid, 0));
    for (float y = 1; y < R; y += 2) {
        float k = y / R;
        if (k < 0.8f && fmodf(y, 9.0f) < 1.0f + (0.8f - k) * 4.0f) continue;   // franjas, más anchas abajo
        float w = sqrtf(R * R - y * y);
        C2D_DrawRectSolid(cx - w, hz - y - 1, 0.44f, 2 * w, 2, lerp_color(th->viz_mid, th->viz_high, k));
    }
    // Barras: cuerpo oscuro que tapa el sol y borde encendido
    const float slot = VIZ_W / FFT_LEVELS, w = slot - 3;
    for (int i = 0; i < FFT_LEVELS; i++) {
        float x = VIZ_X + i * slot + 1.5f, h = 2 + sp->level[i] * (VIZ_H - 12), top = hz - h;
        u32 c = lerp_color(th->viz_low, lerp_color(th->viz_mid, th->accent_active, 0.4f), (float)i / (FFT_LEVELS - 1)), hi = lerp_color(c, th->viz_peak, 0.45f);
        u32 body = lerp_color(th->bg_top, c, 0.55f), foot = lerp_color(th->bg_top, c, 0.12f);
        C2D_DrawRectangle(x, top, 0.5f, w, h, body, body, foot, foot);
        C2D_DrawRectangle(x - 1, top, 0.51f, 1, h, hi, hi, with_alpha(c, 60), with_alpha(c, 60));
        C2D_DrawRectangle(x + w, top, 0.51f, 1, h, hi, hi, with_alpha(c, 60), with_alpha(c, 60));
        C2D_DrawRectSolid(x - 1, top - 1.5f, 0.52f, w + 2, 1.5f, hi);
        C2D_DrawRectangle(x - 2, top - 6, 0.49f, w + 4, 5, with_alpha(c, 0), with_alpha(c, 0), with_alpha(c, 90), with_alpha(c, 90));
    }
    // Piso: horizonte brillante y rejilla en perspectiva
    float fh = SCREEN_TOP_H - hz;
    C2D_DrawRectSolid(0, hz, 0.53f, SCREEN_TOP_W, fh, shade(th->bg_top, 0.6f));
    C2D_DrawRectangle(0, hz, 0.54f, SCREEN_TOP_W, 9, with_alpha(th->viz_mid, 120), with_alpha(th->viz_mid, 120), with_alpha(th->viz_mid, 0), with_alpha(th->viz_mid, 0));
    float phase = fmodf(time * 0.7f, 1.0f);
    for (int i = 0; i < 6; i++) {
        float d = (i + phase) / 6.0f, y = hz + d * d * fh;
        C2D_DrawRectSolid(0, y, 0.55f, SCREEN_TOP_W, 1, with_alpha(th->viz_mid, (u8)(60 + 150 * d)));
    }
    for (int i = -12; i <= 12; i++)
        C2D_DrawLine(cx + i * 17, hz, with_alpha(th->viz_mid, 70), cx + i * 46, SCREEN_TOP_H, with_alpha(th->viz_mid, 190), 1, 0.55f);
    C2D_DrawRectSolid(0, hz - 0.5f, 0.56f, SCREEN_TOP_W, 1.5f, lerp_color(th->viz_mid, th->viz_peak, 0.5f));
}

// Flor de cinco pétalos: el contorno es una curva con cinco lóbulos
#define FLOWER_PTS 30
static void viz_flower(float cx, float cy, float r, float turn, float z, u32 in, u32 out, u32 heart) {
    static float px[FLOWER_PTS], py[FLOWER_PTS];
    if (px[0] == 0)
        for (int i = 0; i < FLOWER_PTS; i++) {
            float a = 6.2832f * i / FLOWER_PTS, k = 0.52f + 0.48f * sqrtf(fabsf(cosf(2.5f * a)));
            px[i] = cosf(a) * k;
            py[i] = sinf(a) * k;
        }
    float c = cosf(turn) * r, s = sinf(turn) * r;
    float lx = cx + px[FLOWER_PTS - 1] * c - py[FLOWER_PTS - 1] * s, ly = cy + px[FLOWER_PTS - 1] * s + py[FLOWER_PTS - 1] * c;
    for (int i = 0; i < FLOWER_PTS; i++) {
        float x = cx + px[i] * c - py[i] * s, y = cy + px[i] * s + py[i] * c;
        C2D_DrawTriangle(cx, cy, in, lx, ly, out, x, y, out, z);
        lx = x;
        ly = y;
    }
    viz_cap(cx, cy, r * 0.27f, -1, z + 0.005f, heart);
    viz_cap(cx, cy, r * 0.27f, 1, z + 0.005f, heart);
}

// Jardín: cada banda es una flor que crece, se abre y se mece; caen pétalos con la música
static void viz_garden(const Spectrum* sp, float time, const UITheme* th) {
    const int n = 16;
    const float slot = VIZ_W / n, ground = 236;
    u32 stem = C2D_Color32(96, 160, 104, 255), stem_lo = C2D_Color32(64, 122, 82, 255), heart = C2D_Color32(255, 214, 102, 255);
    C2D_DrawRectangle(0, ground - 14, 0.44f, SCREEN_TOP_W, SCREEN_TOP_H - ground + 14, with_alpha(th->viz_low, 0), with_alpha(th->viz_low, 0),
                      with_alpha(th->viz_low, 120), with_alpha(th->viz_low, 120));
    for (int i = 0; i < n; i++) {
        float v = sp->level[i * 2] > sp->level[i * 2 + 1] ? sp->level[i * 2] : sp->level[i * 2 + 1];
        float s = (sp->slow[i * 2] + sp->slow[i * 2 + 1]) * 0.5f;
        float h = 14 + (0.55f * v + 0.45f * s) * 52, r = 5.5f + 5.5f * v;
        float sway = sinf(time * 1.6f + i * 0.8f) * (1.5f + h * 0.05f);
        float x0 = VIZ_X + (i + 0.5f) * slot, x1 = x0 + sway * 0.35f, x2 = x0 + sway, ym = ground - h * 0.5f, yt = ground - h;
        C2D_DrawLine(x0, SCREEN_TOP_H, stem_lo, x1, ym, stem, 2.2f, 0.47f);
        C2D_DrawLine(x1, ym, stem, x2, yt, stem, 2, 0.47f);
        // Hojas, alternadas
        float d = i & 1 ? 1 : -1, yl = ground - h * 0.3f;
        C2D_DrawTriangle(x0, yl, stem_lo, x0 + d * 8, yl - 6, stem, x0 + d * 2, yl - 6.5f, stem, 0.475f);
        u32 c = viz_color(th, (float)i / (n - 1));
        viz_flower(x2, yt, r, sway * 0.12f + i * 0.7f, 0.5f, lerp_color(c, th->viz_peak, 0.25f), lerp_color(c, C2D_Color32(255, 255, 255, 255), 0.35f), heart);
    }
    // Pétalos sueltos
    float seen = sp->bass * 3.0f > 1 ? 1 : sp->bass * 3.0f;
    for (int i = 0; i < 9 && seen > 0.02f; i++) {
        float k = fmodf(time * (0.10f + 0.012f * i) + i * 0.37f, 1.0f), a = time * 2.0f + i * 1.9f;
        float x = 24 + i * 44 + sinf(time + i * 2.1f) * 14, y = 146 + k * 88, fade = k < 0.15f ? k / 0.15f : k > 0.8f ? (1 - k) / 0.2f : 1;
        u32 c = with_alpha(viz_color(th, i / 8.0f), (u8)(190 * fade * seen));
        float dx = cosf(a) * 3.4f, dy = sinf(a) * 2.2f;
        C2D_DrawTriangle(x - dx, y - dy, c, x + dy, y - dx * 0.5f, c, x + dx, y + dy, c, 0.46f);
        C2D_DrawTriangle(x - dx, y - dy, c, x + dx, y + dy, c, x - dy, y + dx * 0.5f, c, 0.46f);
    }
}

// Dibuja el visualizador: el visor LED de los temas retro (16 bandas) o el diseño elegido
static void draw_visualizer(float start_x, float base_y, float total_w, float max_h,
                            const uint8_t bands[16], const uint8_t peaks[16], const UITheme* theme) {
    const float gap = 5.0f;
    float slot = total_w / 16.0f;
    float bar_w = slot - gap;

    if (theme->is_segmented) {
        // Y2K: analizador LED dentro de un visor oscuro empotrado
        u32 frame = theme->is_lcd_box ? theme->lcd_frame : C2D_Color32(100, 110, 120, 255);
        u32 well = theme->is_lcd_box ? shade(theme->lcd_bg, 0.8f) : C2D_Color32(16, 22, 18, 255);
        fill_round_rect(start_x - 6, base_y - max_h - 6, total_w + 7, max_h + 12, 6, 0.45f, frame);
        fill_round_rect(start_x - 4, base_y - max_h - 4, total_w + 3, max_h + 8, 4, 0.46f, well);

        const int total_leds = 12;
        float led_h = max_h / total_leds - 1.5f;
        for (int i = 0; i < 16; i++) {
            float bx = start_x + i * slot;
            int active = (int)((float)bands[i] / 255.0f * total_leds + 0.5f);
            int peak = (int)((float)peaks[i] / 255.0f * total_leds + 0.5f) - 1;
            for (int l = 0; l < total_leds; l++) {
                float ly = base_y - (l + 1) * (led_h + 1.5f);
                u32 zone = l < 7 ? theme->viz_low : (l < 10 ? theme->viz_mid : theme->viz_high);
                bool lit = l < active || (l == peak && peak >= active);
                C2D_DrawRectSolid(bx, ly, 0.5f, bar_w, led_h, lit ? zone : with_alpha(zone, 38));
            }
        }
        return;
    }

    int style = g_settings.viz != VIZ_THEME ? g_settings.viz : theme->viz;
    const Spectrum* sp = fft_spectrum();
    float t = (float)((osGetTime() - s_gfx.start_ms) % 3600000) / 1000.0f;
    if (style == VIZ_MIRROR) viz_mirror(sp, theme);
    else if (style == VIZ_WAVE) viz_wave(sp, theme);
    else if (style == VIZ_NEON) viz_neon(sp, t, theme);
    else if (style == VIZ_GARDEN) viz_garden(sp, t, theme);
    else viz_bars(sp, theme);
}

// Fondo y barra superior (estado, batería) comunes al menú y al reproductor
static void begin_top(const UITheme* theme, const PlaybackViewModel* playback) {
    C2D_TargetClear(s_gfx.topTarget, theme->bg_top);
    C2D_SceneBegin(s_gfx.topTarget);

    // Textura sutil de metal cepillado si el tema lo requiere
    if (theme->has_metal_texture) {
        for (int y = 0; y < SCREEN_TOP_H; y += 4) {
            C2D_DrawRectSolid(0, y, 0.1f, SCREEN_TOP_W, 1, C2D_Color32(255, 255, 255, 20));
        }
    }

    // Barra de encabezado
    C2D_DrawRectSolid(0, 0, 0.5f, SCREEN_TOP_W, 22, theme->header_bg);
    draw_text(12, 4, 0.45f, theme->text_primary, "Sound3DS");
    // Cuenta de SoundCloud conectada (si no hay, el nombre del tema)
    if (playback && playback->account[0]) {
        fill_circle(114, 11, 0.55f, 3.0f, C2D_Color32(255, 119, 0, 255));
        draw_text_fit(121, 4, 0.40f, theme->accent, playback->account, 82);
    } else {
        draw_text(110, 4, 0.40f, theme->accent, theme->name);
    }
    // Backend, códec y carga del decodificador (para medir el rendimiento en consola)
    char dsp_info[32];
    AudioCodec codec = audio_get_codec();
    snprintf(dsp_info, sizeof(dsp_info), "%s %s %d%%", audio_get_backend_name(),
             codec == AUDIO_CODEC_AAC ? "AAC" : codec == AUDIO_CODEC_PCM ? "FLAC" : "MP3", audio_get_decode_load_percent());
    draw_text(206, 5, 0.34f, theme->text_muted, dsp_info);

    icon_battery(SCREEN_TOP_W - 32, 6, theme->text_primary);

    if (!audio_is_initialized()) {
        draw_text(300, 4, 0.40f, C2D_Color32(239, 68, 68, 255), "AUD ERR");
        char audio_error[80];
        snprintf(audio_error, sizeof(audio_error), "Audio init: %s", audio_get_init_error());
        draw_text(12, 23, 0.32f, C2D_Color32(239, 68, 68, 255), audio_error);
    } else if (playback->is_buffering) {
        char buf_msg[32];
        snprintf(buf_msg, sizeof(buf_msg), "Buffer %d%%", playback->buffer_percent);
        draw_text(300, 4, 0.40f, C2D_Color32(255, 200, 0, 255), buf_msg);
    } else if (playback->stream_error) {
        draw_text(300, 4, 0.40f, C2D_Color32(239, 68, 68, 255), "SIN STREAM");
    } else if (playback->is_playing) {
        draw_text(312, 4, 0.40f, C2D_Color32(34, 197, 94, 255), "ONLINE");
    } else {
        draw_text(318, 4, 0.40f, theme->text_muted, "PAUSA");
    }
}

void gfx_render_top(const PlaybackViewModel* playback, const uint8_t bands[16], const uint8_t peaks[16],
                    const MascotViewModel* mascot) {
    const UITheme* theme = theme_get_current();
    begin_top(theme, playback);

    // 1. Caratula del album (100x100)
    draw_artwork(16, 32, 100, theme);
    if (playback->artwork_loading) {
        draw_text(36, 120, 0.35f, theme->text_muted, "Cargando...");
    }

    // 2. Visor de Metadatos
    float meta_x = 126;
    float meta_y = 32;
    float meta_w = SCREEN_TOP_W - meta_x - 14;

    if (theme->is_lcd_box) {
        // Caja LCD estilo retro
        fill_round_rect(meta_x - 2, meta_y - 2, meta_w + 4, 64, 8, 0.5f, theme->lcd_frame);
        fill_round_rect(meta_x, meta_y, meta_w, 60, 6, 0.5f, theme->lcd_bg);
    } else {
        // Panel moderno
        fill_round_rect(meta_x - 1, meta_y - 1, meta_w + 2, 62, 9, 0.5f, theme->panel_border);
        fill_round_rect(meta_x, meta_y, meta_w, 60, 8, 0.5f, theme->panel_bg);
    }

    // Titulo de la cancion
    u32 title_color = theme->is_lcd_box ? theme->lcd_text : theme->text_primary;
    u32 artist_color = theme->is_lcd_box ? theme->lcd_text_dim : theme->text_secondary;

    draw_text_fit(meta_x + 8, meta_y + 8, 0.55f, title_color, playback->title, meta_w - 16);
    draw_text_fit(meta_x + 8, meta_y + 26, 0.45f, artist_color, playback->artist, meta_w - 16);

    // Tiempos (02:14 / 03:45)
    char time_str[40];
    format_time(playback, true, time_str, sizeof(time_str));
    draw_text(meta_x + 8, meta_y + 42, 0.40f, theme->is_lcd_box ? title_color : theme->accent, time_str);

    // Aviso temporal bajo el visor
    if (playback->status_msg[0]) {
        draw_text_fit(meta_x, meta_y + 66, 0.38f, C2D_Color32(250, 180, 60, 255), playback->status_msg, 200);
    }

    // Cubo pequeño en el hueco entre el visor y el ecualizador
    draw_mascot(360, 148, 0.8f, mascot, theme);

    // 3. Visualizador FFT en la seccion inferior de la pantalla superior
    // Más bajo que la carátula (que termina en y=134) para que no choquen
    draw_visualizer(22.0f, 222.0f, SCREEN_TOP_W - 44.0f, 60.0f, bands, peaks, theme);
}

// --- Letra de la canción ---------------------------------------------------------

#define LY_ROW_H    17.0f
#define LY_SCALE    0.48f
#define LY_MAX_ROWS 3000
#define LY_LEAD_MS  150     // la línea se enciende justo antes de la voz, para alcanzar a leerla
#define LY_MANUAL_MS 4000   // tras moverla a mano, cuánto tarda en volver a seguir la canción

typedef struct { uint16_t line, off, len; float w; } LyricRow;
static LyricRow s_ly_rows[LY_MAX_ROWS];
static int s_ly_row_n = 0;
static uint32_t s_ly_gen = 0;
static bool s_ly_synced = false;
static float s_ly_scroll = 0, s_ly_target = 0;
static u64 s_ly_manual_at = 0, s_ly_last = 0;

static void ly_add_row(int line, size_t off, size_t len, float w) {
    if (s_ly_row_n >= LY_MAX_ROWS || off > 0xFFFF || len > 0xFFFF) return;
    s_ly_rows[s_ly_row_n++] = (LyricRow){ (uint16_t)line, (uint16_t)off, (uint16_t)len, w };
}

// Parte cada línea en las filas que hagan falta, por palabras (o por letra si no hay espacios,
// como en japonés). Se hace una vez por letra.
static void ly_layout(const Lyrics* ly) {
    const float max_w = SCREEN_BOT_W - 44;
    s_ly_row_n = 0;
    for (int i = 0; ly && i < ly->count; i++) {
        const char* s = ly->lines[i].text;
        C2D_Font f = pick_font(s);
        size_t start = 0, pos = 0, brk = 0;   // brk: tras el último espacio de la fila
        float w = 0, brk_w = 0, brk_end_w = 0;   // ancho hasta brk, con y sin ese espacio
        while (s[pos]) {
            uint32_t cp;
            ssize_t units = decode_utf8(&cp, (const uint8_t*)s + pos);
            if (units <= 0) break;
            float cw = char_width(f, cp) * LY_SCALE;
            if (w + cw > max_w && pos > start && cp != ' ') {
                if (brk > start) {
                    ly_add_row(i, start, brk - start - 1, brk_end_w);
                    start = brk;
                    w -= brk_w;
                } else {
                    ly_add_row(i, start, pos - start, w);
                    start = pos;
                    w = 0;
                }
                brk = start;
            }
            pos += (size_t)units;
            if (cp == ' ') { brk_end_w = w; brk = pos; brk_w = w + cw; }
            w += cw;
        }
        ly_add_row(i, start, pos - start, w);
    }
}

// Filas [a, b) de una línea
static void ly_line_rows(int line, int* a, int* b) {
    int lo = 0, hi = s_ly_row_n;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (s_ly_rows[mid].line < line) lo = mid + 1;
        else hi = mid;
    }
    *a = *b = lo;
    while (*b < s_ly_row_n && s_ly_rows[*b].line == line) (*b)++;
}

static float ly_clamp(float y) {
    float total = s_ly_row_n * LY_ROW_H;
    float lo = s_ly_synced ? -LYRICS_AREA_H / 2.0f + LY_ROW_H / 2 : 0.0f;
    float hi = s_ly_synced ? total - LYRICS_AREA_H / 2.0f - LY_ROW_H / 2 : total - LYRICS_AREA_H + 20;
    if (hi < lo) hi = lo;
    return y < lo ? lo : (y > hi ? hi : y);
}

void gfx_lyrics_scroll(float dy, bool now) {
    s_ly_target = ly_clamp((now ? s_ly_scroll : s_ly_target) + dy);
    if (now) s_ly_scroll = s_ly_target;
    s_ly_manual_at = osGetTime();
}

static void draw_lyrics(const PlaybackViewModel* playback, const LyricsViewModel* vm, bool touch_down, int touch_x,
                        int touch_y, const UITheme* theme) {
    // Cabecera: tocarla (o B) vuelve a la lista
    bool active = touch_down && touch_x >= SEARCH_BAR_X && touch_x < LYRICS_SHIFT_X && touch_y >= SEARCH_BAR_Y && touch_y <= SEARCH_BAR_Y + SEARCH_BAR_H;
    fill_round_rect(SEARCH_BAR_X, SEARCH_BAR_Y, BACK_CHIP_W, SEARCH_BAR_H, 7, 0.5f,
                    active ? theme->accent_active : theme->control_btn_bg);
    icon_chevron(SEARCH_BAR_X + BACK_CHIP_W / 2.0f - 1, SEARCH_BAR_Y + SEARCH_BAR_H / 2.0f, 12, false, theme->control_icon);
    icon_mic(SEARCH_BAR_X + BACK_CHIP_W + 16, SEARCH_BAR_Y + SEARCH_BAR_H / 2.0f, 16, theme->accent);
    draw_text_fit(SEARCH_BAR_X + BACK_CHIP_W + 30, 14, 0.45f, theme->text_primary,
                  vm->has_song ? playback->title : "Letra", vm->ly && vm->ly->synced ? LYRICS_SHIFT_X - 88 : SCREEN_BOT_W - 100);
    if (vm->ly && vm->ly->synced) {
        // "- 0.0 s +": también con la cruceta a los lados
        const float cy = SEARCH_BAR_Y + SEARCH_BAR_H / 2.0f, half = LYRICS_SHIFT_W / 2.0f;
        int side = touch_down && touch_x >= LYRICS_SHIFT_X && touch_y >= SEARCH_BAR_Y && touch_y <= SEARCH_BAR_Y + SEARCH_BAR_H
                 ? (touch_x >= LYRICS_SHIFT_X + half ? 1 : -1) : 0;
        fill_round_rect(LYRICS_SHIFT_X, SEARCH_BAR_Y + 2, LYRICS_SHIFT_W, SEARCH_BAR_H - 4, 7, 0.5f, theme->control_btn_bg);
        for (int k = -1; k <= 1; k += 2) {
            float x = LYRICS_SHIFT_X + half + k * (half - 13);
            u32 c = side == k ? theme->accent : theme->control_icon;
            C2D_DrawRectSolid(x - 5, cy - 1, 0.6f, 10, 2, c);
            if (k > 0) C2D_DrawRectSolid(x - 1, cy - 5, 0.6f, 2, 10, c);
        }
        char shift[16];
        int tenths = vm->shift_ms / 100;
        snprintf(shift, sizeof(shift), "%s%d.%d s", tenths > 0 ? "+" : tenths < 0 ? "-" : "", abs(tenths) / 10, abs(tenths) % 10);
        draw_text_centered(LYRICS_SHIFT_X + half, 15, 0.40f, tenths ? theme->accent : theme->text_secondary, shift);
    }

    fill_round_rect(10, LYRICS_AREA_Y, SCREEN_BOT_W - 20, LYRICS_AREA_H, 8, 0.45f, theme->panel_bg);
    u64 now = osGetTime();
    const Lyrics* ly = vm->ly;
    int64_t at = (int64_t)playback->elapsed_ms + LY_LEAD_MS + vm->shift_ms;
    int cur = at < 0 ? -1 : lyrics_line_at(ly, (uint32_t)at);
    if (vm->generation != s_ly_gen) {
        s_ly_gen = vm->generation;
        s_ly_synced = ly && ly->synced;
        u64 t = osGetTime();
        ly_layout(ly);
        if (ly) dlog("letra: %d filas en %lu ms", s_ly_row_n, (unsigned long)(osGetTime() - t));
        s_ly_manual_at = 0;
        s_ly_last = 0;
        s_ly_scroll = s_ly_target = ly_clamp(0);
    }
    if (!ly) {
        const char* msg = !vm->has_song ? "Reproduce una canción de Local para ver su letra"
                        : vm->loading ? "Leyendo la letra..." : "Esta canción no tiene letra";
        draw_text_centered(SCREEN_BOT_W / 2.0f, LYRICS_AREA_Y + LYRICS_AREA_H / 2.0f - 7, 0.42f, theme->text_muted, msg);
        return;
    }

    int ra = 0, rb = 0;
    if (cur >= 0) ly_line_rows(cur, &ra, &rb);
    if (s_ly_synced && now - s_ly_manual_at > LY_MANUAL_MS)
        s_ly_target = ly_clamp((cur >= 0 ? (ra + rb) / 2.0f : 0.5f) * LY_ROW_H - LYRICS_AREA_H / 2.0f);
    // Recién abierta o tras un rato sin dibujarse: directo a su lugar
    float dt = s_ly_last ? (float)(now - s_ly_last) / 1000.0f : 1.0f;
    s_ly_last = now;
    float k = dt * 9.0f;
    s_ly_scroll += (s_ly_target - s_ly_scroll) * (k > 1.0f ? 1.0f : k);

    const float top = LYRICS_AREA_Y, bottom = LYRICS_AREA_Y + LYRICS_AREA_H;
    const float pad = s_ly_synced ? 0 : 10;
    int first = (int)((s_ly_scroll - pad) / LY_ROW_H) - 1;
    if (first < 0) first = 0;
    for (int r = first; r < s_ly_row_n; r++) {
        float y = top + pad + r * LY_ROW_H - s_ly_scroll;
        if (y + LY_ROW_H > bottom) break;
        if (y < top) continue;
        const LyricRow* row = &s_ly_rows[r];
        if (row->len == 0) continue;
        // Se desvanece al acercarse a los bordes (no hay recorte de pantalla)
        float edge = y - top < bottom - y - LY_ROW_H ? y - top : bottom - y - LY_ROW_H;
        u8 alpha = edge >= 10 ? 255 : (u8)(55 + edge * 20);
        const char* line = ly->lines[row->line].text;
        char buf[256];
        size_t len = row->len < sizeof(buf) ? row->len : sizeof(buf) - 1;
        memcpy(buf, line + row->off, len);
        buf[len] = 0;
        bool on = s_ly_synced && row->line == cur;
        u32 color = !s_ly_synced ? theme->text_primary : on ? theme->accent : theme->text_secondary;
        // Sin pasar por la traducción: es texto de la canción
        draw_str((SCREEN_BOT_W - row->w) / 2.0f, y + 1, 0.55f, LY_SCALE, with_alpha(color, alpha), buf, pick_font(line));
    }
    // Sin tiempos: barra que muestra por dónde va
    float total = s_ly_row_n * LY_ROW_H + 20;
    if (!s_ly_synced && total > LYRICS_AREA_H) {
        float h = LYRICS_AREA_H * LYRICS_AREA_H / total, travel = LYRICS_AREA_H - 12 - (h < 12 ? 12 : h);
        fill_round_rect(SCREEN_BOT_W - 16, top + 6 + travel * s_ly_scroll / (total - LYRICS_AREA_H), 3, h < 12 ? 12 : h, 1.5f, 0.5f,
                        theme->accent);
    }
}

// Cabecera, pestañas y lista de canciones
static void draw_list_area(const SearchViewModel* search, bool touch_down, int touch_x, int touch_y, const UITheme* theme) {
    // 1. Cabecera: playlist abierta (volver + nombre + descargar todo) o barra de búsqueda
    if (search->playlist_header) {
        bool back_active = touch_down && touch_x >= SEARCH_BAR_X && touch_x <= SEARCH_BAR_X + BACK_CHIP_W &&
                           touch_y >= SEARCH_BAR_Y && touch_y <= SEARCH_BAR_Y + SEARCH_BAR_H;
        fill_round_rect(SEARCH_BAR_X, SEARCH_BAR_Y, BACK_CHIP_W, SEARCH_BAR_H, 7, 0.5f,
                        back_active ? theme->accent_active : theme->control_btn_bg);
        icon_chevron(SEARCH_BAR_X + BACK_CHIP_W / 2.0f - 1, SEARCH_BAR_Y + SEARCH_BAR_H / 2.0f, 12, false,
                     theme->control_icon);
        float title_x = SEARCH_BAR_X + BACK_CHIP_W + 8;
        float title_w = (search->show_dl_all ? DLALL_X - 8 : SCREEN_BOT_W - 10) - title_x;
        icon_playlist(title_x + 7, SEARCH_BAR_Y + SEARCH_BAR_H / 2.0f, 14, theme->accent);
        draw_text_fit(title_x + 18, 14, 0.45f, theme->text_primary, search->header_title, title_w - 18);
        if (search->show_dl_all) {
            bool dl_active = touch_down && touch_x >= DLALL_X && touch_x <= DLALL_X + DLALL_W &&
                             touch_y >= SEARCH_BAR_Y && touch_y <= SEARCH_BAR_Y + SEARCH_BAR_H;
            fill_round_rect(DLALL_X, SEARCH_BAR_Y, DLALL_W, SEARCH_BAR_H, 7, 0.5f,
                            dl_active ? theme->accent_active : theme->accent);
            u32 white = C2D_Color32(255, 255, 255, 255);
            if (search->dl_all_label[0]) {
                draw_text_centered(DLALL_X + DLALL_W / 2.0f, 15, 0.42f, white, search->dl_all_label);
            } else {
                icon_download(DLALL_X + 16, SEARCH_BAR_Y + SEARCH_BAR_H / 2.0f - 1, 14, white);
                draw_text(DLALL_X + 28, 15, 0.42f, white, "Descargar");
            }
        }
    } else if (search->title_header) {
        // Likes / Playlists / Feed: título de la lista; tocarlo la vuelve a cargar
        bool active = touch_down && touch_x >= SEARCH_BAR_X && touch_x <= SCREEN_BOT_W - 10 &&
                      touch_y >= SEARCH_BAR_Y && touch_y <= SEARCH_BAR_Y + SEARCH_BAR_H;
        fill_round_rect(SEARCH_BAR_X, SEARCH_BAR_Y, SCREEN_BOT_W - 20, SEARCH_BAR_H, 8, 0.5f, theme->panel_border);
        fill_round_rect(SEARCH_BAR_X + 1, SEARCH_BAR_Y + 1, SCREEN_BOT_W - 22, SEARCH_BAR_H - 2, 7, 0.5f,
                        active ? theme->control_btn_bg : theme->panel_bg);
        if (search->active_tab == 2) icon_playlist(26, SEARCH_BAR_Y + SEARCH_BAR_H / 2.0f, 14, theme->accent);
        else if (search->active_tab == 1) icon_heart(26, SEARCH_BAR_Y + SEARCH_BAR_H / 2.0f, 13, theme->accent);
        else icon_cloud(26, SEARCH_BAR_Y + SEARCH_BAR_H / 2.0f, 16, theme->accent);
        float info_w = search->header_info[0] ? text_width(L(search->header_info), 0.38f) + 8 : 0;
        draw_text_fit(40, 14, 0.45f, theme->text_primary, search->header_title, SCREEN_BOT_W - 56 - info_w);
        if (info_w > 0)
            draw_text(SCREEN_BOT_W - 16 - info_w + 8, 15, 0.38f, theme->text_muted, search->header_info);
    } else {
        float bar_w = search->show_selector ? SEARCH_BAR_SEL_W : search->lyrics_btn ? KIND_BTN_X1 - 6 - SEARCH_BAR_X
                                                                                  : SCREEN_BOT_W - 20;
        fill_round_rect(SEARCH_BAR_X, SEARCH_BAR_Y, bar_w, SEARCH_BAR_H, 8, 0.5f, theme->panel_border);
        fill_round_rect(SEARCH_BAR_X + 1, SEARCH_BAR_Y + 1, bar_w - 2, SEARCH_BAR_H - 2, 7, 0.5f, theme->panel_bg);

        // Lupa + ":" y el texto de la búsqueda (o el placeholder)
        icon_search(28, 22, 14, theme->accent);
        draw_text(39, 13, 0.45f, theme->accent, ":");
        if (search->is_searching) {
            draw_text(50, 14, 0.45f, theme->accent, "Buscando...");
        } else if (search->query[0] != '\0') {
            draw_text_fit(50, 14, 0.45f, theme->text_primary, search->query, bar_w - 50);
        } else {
            draw_text(50, 14, 0.45f, theme->text_muted, search->placeholder[0] ? search->placeholder : "search");
        }

        if (search->lyrics_btn) {
            bool pressed = touch_down && touch_x >= KIND_BTN_X1 && touch_x <= KIND_BTN_X1 + KIND_BTN_W &&
                           touch_y >= SEARCH_BAR_Y && touch_y <= SEARCH_BAR_Y + SEARCH_BAR_H;
            fill_round_rect(KIND_BTN_X1, SEARCH_BAR_Y, KIND_BTN_W, SEARCH_BAR_H, 7, 0.5f,
                            pressed ? theme->accent_active : theme->control_btn_bg);
            icon_mic(KIND_BTN_X1 + KIND_BTN_W / 2.0f, SEARCH_BAR_Y + SEARCH_BAR_H / 2.0f, 17, theme->accent);
        }

        // Selector: canciones (corchea) o playlists
        if (search->show_selector) {
            for (int k = 0; k < 2; k++) {
                float bx = k == 0 ? KIND_BTN_X0 : KIND_BTN_X1;
                bool on = search->search_kind == k;
                bool pressed = touch_down && touch_x >= bx && touch_x <= bx + KIND_BTN_W && touch_y >= SEARCH_BAR_Y &&
                               touch_y <= SEARCH_BAR_Y + SEARCH_BAR_H;
                u32 bg = pressed ? theme->accent_active : (on ? theme->accent : theme->control_btn_bg);
                u32 fg = on ? C2D_Color32(255, 255, 255, 255) : theme->control_icon;
                fill_round_rect(bx, SEARCH_BAR_Y, KIND_BTN_W, SEARCH_BAR_H, 7, 0.5f, bg);
                if (k == 0) icon_note(bx + KIND_BTN_W / 2.0f - 3, SEARCH_BAR_Y + 20, 14, fg);
                else icon_playlist(bx + KIND_BTN_W / 2.0f, SEARCH_BAR_Y + SEARCH_BAR_H / 2.0f, 18, fg);
            }
        }
    }

    // 1b. Pestañas de la cuenta
    if (search->show_tabs) {
        static const char* sc_names[TAB_COUNT] = { "Buscar", "Likes", "Playlists", "Feed" };
        static const char* srv_names[TAB_COUNT] = { "Buscar", "Favoritos", "Álbumes", "Al azar" };
        static const char* bc_names[TAB_COUNT] = { "Buscar", "Populares", "Destacados", "Novedades" };
        static const char* bca_names[TAB_COUNT] = { "Buscar", "Populares", "Colección", "Novedades" };
        const char* const* names = search->source == 1 ? srv_names : search->source == 2 ? bc_names
                                 : search->source == 3 ? bca_names : sc_names;
        for (int k = 0; k < TAB_COUNT; k++) {
            float tx = TAB_X(k);
            bool on = search->active_tab == k;
            bool pressed = touch_down && touch_x >= tx && touch_x <= tx + TAB_W && touch_y >= TABS_Y - 2 &&
                           touch_y <= TABS_Y + TABS_H + 2;
            u32 bg = pressed ? theme->accent_active : (on ? theme->accent : theme->control_btn_bg);
            fill_round_rect(tx, TABS_Y, TAB_W, TABS_H, 6, 0.5f, bg);
            draw_text_centered(tx + TAB_W / 2.0f, TABS_Y + 1, 0.38f,
                               on ? C2D_Color32(255, 255, 255, 255) : theme->text_secondary, names[k]);
        }
    }

    // 2. Lista de canciones / Resultados (5 filas; más bajas si hay pestañas)
    const float list_y = gfx_list_y(search), row_step = gfx_list_step(search), row_h = gfx_list_row_h(search);
    const float ty = search->show_tabs ? 1.5f : 3.0f;   // margen del texto en la fila
    for (int row = 0; row < LIST_ROWS; row++) {
        int i = search->page * LIST_ROWS + row;
        float iy = list_y + row * row_step;
        bool is_sel = (i == search->selected_index);
        bool is_cursor = (i == search->cursor) && i < search->total_results;

        u32 row_bg = is_sel ? theme->accent : theme->panel_bg;
        if (is_cursor) {
            // Marco de la fila enfocada con la cruceta
            u32 frame = is_sel ? C2D_Color32(255, 255, 255, 230) : theme->accent;
            fill_round_rect(10, iy, SCREEN_BOT_W - 20, row_h, 6, 0.49f, frame);
            fill_round_rect(11.5f, iy + 1.5f, SCREEN_BOT_W - 23, row_h - 3, 4.5f, 0.5f, row_bg);
        } else {
            fill_round_rect(10, iy, SCREEN_BOT_W - 20, row_h, 6, 0.5f, row_bg);
        }

        u32 item_text_clr = is_sel ? C2D_Color32(255, 255, 255, 255) : theme->text_primary;
        u32 item_art_clr  = is_sel ? C2D_Color32(240, 240, 240, 255) : theme->text_muted;

        if (i < search->total_results) {
            char num_label[12];
            snprintf(num_label, sizeof(num_label), "%d", i + 1);
            // Con listas largas (Local) el número se achica para no tocar el título
            float num_scale = i + 1 >= 1000 ? 0.30f : (i + 1 >= 100 ? 0.34f : 0.40f);
            draw_text_centered(21, iy + ty + (0.40f - num_scale) * 14, num_scale, item_text_clr, num_label);
            // Título en x 34..194 y artista en x 200..306: el recorte por ancho evita que se encimen
            // Texto de la fila: copiado en la vista, o leído de otra parte (Local)
            const char *title, *artist, *badge = "";
            bool preview = false, saved = false, repost = false;
            if (search->row_text) {
                search->row_text(i, &title, &artist);
            } else {
                title = search->result_titles[i];
                artist = search->result_artists[i];
                badge = search->result_badge[i];
                preview = search->result_preview[i];
                saved = search->result_saved[i];
                repost = search->result_repost[i];
            }
            draw_text_fit(34, iy + ty, 0.40f, item_text_clr, title, 160);
            // Lista para el segundo plano: un punto discreto al borde derecho
            bool bg_ready = search->row_bg && search->row_bg(i);
            float mid = iy + row_h / 2.0f - 0.5f;
            // Marca "repost" del feed: ocupa el lugar de la derecha y acorta al artista
            float art_cut = 0;
            if (repost) {
                art_cut = 44;
                float rx = 306 - 40 - (preview || saved ? 22 : 0);
                fill_round_rect(rx, mid - 6.5f, 40, 13, 6, 0.55f, is_sel ? C2D_Color32(255, 255, 255, 90) : theme->accent);
                draw_text_centered_z(rx + 20, mid - 6.5f, 0.6f, 0.34f, C2D_Color32(255, 255, 255, 255), "repost");
            }
            if (badge[0]) {
                draw_text_fit(200, iy + ty + 1, 0.36f, item_art_clr, artist, 78);
                icon_playlist(287, mid, 10, is_sel ? item_text_clr : theme->accent);
                draw_text(294, iy + ty + 1, 0.34f, is_sel ? item_text_clr : theme->accent, badge);
            } else if (preview) {
                draw_text_fit(200, iy + ty + 1, 0.36f, item_art_clr, artist, 80 - art_cut);
                draw_text(284, iy + ty + 1, 0.34f, is_sel ? item_text_clr : theme->accent, "30s");
            } else if (saved) {
                draw_text_fit(200, iy + ty + 1, 0.36f, item_art_clr, artist, 90 - art_cut);
                icon_check(299, mid, 9, is_sel ? item_text_clr : C2D_Color32(34, 197, 94, 255));
            } else {
                draw_text_fit(200, iy + ty + 1, 0.36f, item_art_clr, artist, (bg_ready ? 94 : 106) - art_cut);
                if (bg_ready) fill_circle(301, mid, 0.55f, 3.0f, is_sel ? item_text_clr : theme->accent);
            }
        } else if (search->total_results == 0 && row == 2 && search->empty_msg[0]) {
            draw_text_centered(SCREEN_BOT_W / 2.0f, iy + ty, 0.40f, theme->text_muted, search->empty_msg);
        } else if (search->total_results > 0) {
            draw_text(16, iy + ty, 0.40f, theme->text_muted, "-");
        }
    }
}

void gfx_render_bottom(const PlaybackViewModel* playback, const SearchViewModel* search, bool game_on,
                       bool touch_down, int touch_x, int touch_y) {
    const UITheme* theme = theme_get_current();

    C2D_TargetClear(s_gfx.bottomTarget, theme->bg_bottom);
    C2D_SceneBegin(s_gfx.bottomTarget);

    // 1 y 2. La lista, o la letra de lo que suena
    if (search->lyrics) draw_lyrics(playback, search->lyrics, touch_down, touch_x, touch_y, theme);
    else draw_list_area(search, touch_down, touch_x, touch_y, theme);

    // 3. Barra de progreso (Scrubber)
    float scrub_y = 152;
    float scrub_w = SCREEN_BOT_W - 40;
    fill_round_rect(20, scrub_y, scrub_w, 6, 3, 0.5f, theme->progress_track);

    float progress_ratio = 0.0f;
    if (playback->scrub_preview >= 0.0f) {
        progress_ratio = playback->scrub_preview;
    } else if (playback->duration_ms > 0) {
        progress_ratio = (float)playback->elapsed_ms / (float)playback->duration_ms;
        if (progress_ratio > 1.0f) progress_ratio = 1.0f;
    }
    if (playback->is_live) progress_ratio = 1.0f;   // radio: barra llena, sin puntero
    float fill_w = scrub_w * progress_ratio;
    if (fill_w >= 1.0f) fill_round_rect(20, scrub_y, fill_w, 6, 3, 0.5f, theme->progress_fill);
    // Puntero / Knob circular
    if (!playback->is_live) fill_circle(20 + fill_w, scrub_y + 3, 0.5f, 6.0f, theme->progress_knob);

    // 4. Transporte: botones circulares con íconos
    bool prev_active = touch_down && touch_x >= PREV_X - 20 && touch_x <= PREV_X + 20 && touch_y >= 165 && touch_y <= 207;
    fill_circle(PREV_X, TRANSPORT_Y, 0.5f, 18, prev_active ? theme->accent_active : theme->control_btn_bg);
    icon_skip(PREV_X, TRANSPORT_Y, 16, false, theme->control_icon);

    bool play_active = touch_down && touch_x >= PLAY_X - 24 && touch_x <= PLAY_X + 24 && touch_y >= 162 && touch_y <= 210;
    fill_circle(PLAY_X, TRANSPORT_Y, 0.5f, 23, play_active ? theme->accent_active : theme->accent);
    if (playback->is_playing) {
        icon_pause(PLAY_X, TRANSPORT_Y, 18, C2D_Color32(255, 255, 255, 255));
    } else {
        icon_play(PLAY_X, TRANSPORT_Y, 18, C2D_Color32(255, 255, 255, 255));
    }

    bool next_active = touch_down && touch_x >= NEXT_X - 20 && touch_x <= NEXT_X + 20 && touch_y >= 165 && touch_y <= 207;
    fill_circle(NEXT_X, TRANSPORT_Y, 0.5f, 18, next_active ? theme->accent_active : theme->control_btn_bg);
    icon_skip(NEXT_X, TRANSPORT_Y, 16, true, theme->control_icon);

    // 4b. Aleatorio y repetir: encendidos con el color de acento
    const u32 white = C2D_Color32(255, 255, 255, 255);
    bool shuf_active = touch_down && touch_x >= SHUFFLE_X - 18 && touch_x <= SHUFFLE_X + 18 && touch_y >= 168 &&
                       touch_y <= 204;
    fill_circle(SHUFFLE_X, TRANSPORT_Y, 0.5f, MODE_BTN_R,
                shuf_active ? theme->accent_active : (playback->shuffle ? theme->accent : theme->control_btn_bg));
    icon_shuffle(SHUFFLE_X, TRANSPORT_Y, 16, playback->shuffle ? white : theme->control_icon);
    bool rep_active = touch_down && touch_x >= REPEAT_X - 18 && touch_x <= REPEAT_X + 18 && touch_y >= 168 &&
                      touch_y <= 204;
    fill_circle(REPEAT_X, TRANSPORT_Y, 0.5f, MODE_BTN_R,
                rep_active ? theme->accent_active : (playback->repeat ? theme->accent : theme->control_btn_bg));
    icon_repeat(REPEAT_X, TRANSPORT_Y, 17, playback->repeat == 2, playback->repeat ? white : theme->control_icon);

    // 5. Tema: botón con ícono de paleta
    bool theme_active = touch_down && touch_x >= THEME_BTN_X - 2 && touch_x <= THEME_BTN_X + BAR_BTN_W + 2 &&
                        touch_y >= 210 && touch_y <= 238;
    u32 theme_bg = theme_active ? theme->accent_active : theme->control_btn_bg;
    fill_round_rect(THEME_BTN_X, 212, BAR_BTN_W, 24, 7, 0.5f, theme_bg);
    icon_palette(THEME_BTN_X + BAR_BTN_W / 2.0f, 224, 20, theme_bg);

    // 5b. Minijuego en la pantalla superior: resaltado mientras se muestra
    bool game_active = touch_down && touch_x >= GAME_BTN_X - 2 && touch_x <= GAME_BTN_X + GAME_BTN_W + 2 &&
                       touch_y >= 210 && touch_y <= 238;
    u32 game_bg = game_active ? theme->accent_active : (game_on ? theme->accent : theme->control_btn_bg);
    fill_round_rect(GAME_BTN_X, 212, GAME_BTN_W, 24, 7, 0.5f, game_bg);
    icon_gamepad(GAME_BTN_X + GAME_BTN_W / 2.0f, 224, 22, game_on ? C2D_Color32(255, 255, 255, 255) : theme->control_icon,
                 game_bg);

    // 5b'. Local: agregar la canción enfocada a una playlist propia
    if (search->show_playlist_btn) {
        bool pressed = touch_down && touch_x >= DL_BTN_X - 2 && touch_x <= DL_BTN_X + DL_BTN_W + 2 &&
                       touch_y >= 210 && touch_y <= 238;
        fill_round_rect(DL_BTN_X, 212, DL_BTN_W, 24, 7, 0.5f, pressed ? theme->accent_active : theme->control_btn_bg);
        icon_playlist(DL_BTN_X + DL_BTN_W / 2.0f - 3, 224, 16, theme->control_icon);
        float px = DL_BTN_X + DL_BTN_W / 2.0f + 8, py = 218;
        C2D_DrawRectSolid(px - 4, py - 1, 0.6f, 8, 2, theme->accent);
        C2D_DrawRectSolid(px - 1, py - 4, 0.6f, 2, 8, theme->accent);
    }

    // 5c. Descargar la pista enfocada (SoundCloud): muestra el avance mientras baja
    if (search->show_download) {
        bool dl_pressed = touch_down && touch_x >= DL_BTN_X - 2 && touch_x <= DL_BTN_X + DL_BTN_W + 2 &&
                          touch_y >= 210 && touch_y <= 238;
        u32 dl_bg = dl_pressed ? theme->accent_active : theme->control_btn_bg;
        fill_round_rect(DL_BTN_X, 212, DL_BTN_W, 24, 7, 0.5f, dl_bg);
        if (search->download_active) {
            float k = search->download_percent / 100.0f;
            C2D_DrawRectSolid(DL_BTN_X + 4, 231, 0.55f, (DL_BTN_W - 8) * k, 2, theme->accent);
            char pct[8];
            snprintf(pct, sizeof(pct), "%d%%", search->download_percent);
            draw_text_centered_z(DL_BTN_X + DL_BTN_W / 2.0f, 215, 0.6f, 0.34f, theme->text_primary, pct);
        } else {
            icon_download(DL_BTN_X + DL_BTN_W / 2.0f, 223, 16, theme->control_icon);
        }
    }

    // 5d. Configuración
    draw_cfg_button(CFG_BTN_X, touch_down, touch_x, touch_y, theme);

    // 5e. Estrella: favorita la canción que suena
    {
        bool active = touch_down && touch_x >= STAR_BTN_X - 2 && touch_x <= STAR_BTN_X + BAR_BTN_W + 2 &&
                      touch_y >= 210 && touch_y <= 238;
        u32 bg = active ? theme->accent_active : theme->control_btn_bg;
        fill_round_rect(STAR_BTN_X, 212, BAR_BTN_W, 24, 7, 0.5f, bg);
        u32 gold = C2D_Color32(255, 196, 61, 255);
        icon_star(STAR_BTN_X + BAR_BTN_W / 2.0f, 224, 17, playback->favorite == 1,
                  playback->favorite == 1 ? gold : with_alpha(theme->control_icon, playback->favorite < 0 ? 70 : 255));
    }

    // 6. Paginador de resultados (con la letra abierta no hay páginas)
    if (!search->lyrics) {
        int pages = (search->total_results + LIST_ROWS - 1) / LIST_ROWS;
        if (pages < 1) pages = 1;
        bool can_prev = search->page > 0;
        bool can_next = search->page < pages - 1;
        bool pprev_active = touch_down && can_prev && touch_x >= PAGE_PREV_X - 18 && touch_x <= PAGE_PREV_X + 18 &&
                            touch_y >= PAGER_Y - 14 && touch_y <= PAGER_Y + 14;
        bool pnext_active = touch_down && can_next && touch_x >= PAGE_NEXT_X - 18 && touch_x <= PAGE_NEXT_X + 18 &&
                            touch_y >= PAGER_Y - 14 && touch_y <= PAGER_Y + 14;

        fill_circle(PAGE_PREV_X, PAGER_Y, 0.5f, PAGER_BTN_R, pprev_active ? theme->accent_active : theme->control_btn_bg);
        icon_chevron(PAGE_PREV_X - 1, PAGER_Y, 12, false, can_prev ? theme->control_icon : with_alpha(theme->control_icon, 60));
        fill_circle(PAGE_NEXT_X, PAGER_Y, 0.5f, PAGER_BTN_R, pnext_active ? theme->accent_active : theme->control_btn_bg);
        icon_chevron(PAGE_NEXT_X + 1, PAGER_Y, 12, true, can_next ? theme->control_icon : with_alpha(theme->control_icon, 60));

        char page_label[24];
        snprintf(page_label, sizeof(page_label), "%d / %d", search->page + 1, pages);
        float pscale = pages >= 100 ? 0.36f : 0.45f;
        draw_text_centered((PAGE_PREV_X + PAGE_NEXT_X) / 2.0f, PAGER_Y - 7 + (0.45f - pscale) * 14, pscale,
                           theme->text_secondary, page_label);
    }

    // 7. Volver al menú
    bool home_active = touch_down && touch_x >= HOME_X - 16 && touch_x <= HOME_X + 16 &&
                       touch_y >= HOME_Y - 14 && touch_y <= HOME_Y + 14;
    fill_circle(HOME_X, HOME_Y, 0.5f, 12, home_active ? theme->accent_active : theme->control_btn_bg);
    icon_home(HOME_X, HOME_Y + 1, 13, theme->control_icon);
}

// ---------------------------------------------------------------------------
// Playlist abierta (pantalla superior) y diálogo (pantalla inferior)
// ---------------------------------------------------------------------------

void gfx_render_playlist_top(const PlaylistTopViewModel* pl, const PlaybackViewModel* playback,
                             const MascotViewModel* mascot) {
    const UITheme* theme = theme_get_current();
    begin_top(theme, playback);

    // Carátula grande con borde y sombra
    const float cx = 18, cy = 34, size = 124;
    fill_round_rect(cx + 2, cy + 4, size + 2, size + 2, 10, 0.45f, C2D_Color32(0, 0, 0, 70));
    fill_round_rect(cx - 2, cy - 2, size + 4, size + 4, 10, 0.5f, theme->panel_border);
    if (s_pl_tex_loaded) {
        C2D_Image img = { &s_pl_tex, &s_cover_sub };
        C2D_DrawImageAt(img, cx, cy, 0.55f, NULL, size / 128.0f, size / 128.0f);
        mask_corners(cx, cy, size, size, 8, 0.56f, theme->panel_border);
    } else {
        fill_round_rect(cx, cy, size, size, 8, 0.55f, theme->panel_bg);
        icon_playlist(cx + size / 2, cy + size / 2, 48, with_alpha(theme->accent, pl->loading ? 120 : 220));
    }

    // Datos de la playlist
    float tx = cx + size + 16, tw = SCREEN_TOP_W - tx - 14;
    draw_text(tx, 34, 0.38f, theme->accent, pl->album ? "ÁLBUM" : "PLAYLIST");
    draw_text_fit(tx, 50, 0.62f, theme->text_primary, pl->title, tw);
    draw_text_fit(tx, 74, 0.46f, theme->text_secondary, pl->creator, tw);
    if (pl->loading) {
        draw_text(tx, 98, 0.42f, theme->text_muted, "Cargando playlist...");
    } else {
        char info[64];
        uint32_t min = pl->total_ms / 60000;
        snprintf(info, sizeof(info), L("%d canciones - %lu min"), pl->track_count, (unsigned long)min);
        draw_text(tx, 98, 0.42f, theme->text_muted, info);
        if (pl->unavailable > 0) {
            snprintf(info, sizeof(info), L("%d no disponibles"), pl->unavailable);
            draw_text(tx, 114, 0.38f, theme->text_muted, info);
        }
    }
    if (pl->download_status[0]) {
        icon_download(tx + 6, 138, 12, theme->accent);
        draw_text_fit(tx + 16, 131, 0.40f, theme->accent, pl->download_status, tw - 16);
    }

    // Lo que suena, abajo
    float py = 172;
    fill_round_rect(13, py - 1, SCREEN_TOP_W - 26, 56, 9, 0.5f, theme->panel_border);
    fill_round_rect(14, py, SCREEN_TOP_W - 28, 54, 8, 0.5f, theme->panel_bg);
    icon_note(30, py + 33, 16, playback->is_playing ? theme->accent : theme->text_muted);
    draw_text_fit(46, py + 8, 0.48f, theme->text_primary, playback->title, 250);
    draw_text_fit(46, py + 28, 0.40f, theme->text_secondary, playback->artist, 200);
    char time_str[40];
    format_time(playback, true, time_str, sizeof(time_str));
    draw_text(250, py + 30, 0.38f, theme->accent, time_str);
    if (playback->status_msg[0]) draw_text_fit(14, py - 16, 0.36f, C2D_Color32(250, 180, 60, 255), playback->status_msg, 360);
    draw_mascot(358, py + 46, 0.6f, mascot, theme);
}

// Párrafo con viñeta en varias líneas; devuelve la altura siguiente
static float draw_note(float y, const char* text, const UITheme* theme) {
    const float scale = 0.40f, w = SCREEN_BOT_W - 66;
    fill_circle(27, y + 7, 0.6f, 2.0f, theme->accent);
    const char* rest = L(text);
    for (int n = 0; *rest && n < 4; n++) {
        char line[160];
        fit_text(rest, scale, w, line, sizeof(line));
        size_t len = strlen(line);
        if (len < strlen(rest)) {   // no cupo entero: cortar en el último espacio
            if (len >= 3) line[len - 3] = 0;
            char* sp = strrchr(line, ' ');
            if (sp) *sp = 0;
        }
        draw_text(35, y, scale, theme->text_secondary, line);
        rest += strlen(line);
        while (*rest == ' ') rest++;
        y += 13;
    }
    return y + 3;
}

void gfx_render_dialog_bottom(const DialogViewModel* d, bool touch_down, int touch_x, int touch_y) {
    const UITheme* theme = theme_get_current();
    C2D_TargetClear(s_gfx.bottomTarget, theme->bg_bottom);
    C2D_SceneBegin(s_gfx.bottomTarget);

    const float btn_y = d->note_count ? DIALOG_TALL_BTN_Y : DIALOG_BTN_Y;
    if (d->note_count) {
        fill_round_rect(10, 4, SCREEN_BOT_W - 20, 232, 12, 0.5f, theme->panel_bg);
        draw_text_centered(SCREEN_BOT_W / 2.0f, 10, 0.52f, theme->text_primary, d->title);
        C2D_DrawRectSolid(22, 30, 0.55f, SCREEN_BOT_W - 44, 1, theme->panel_border);
        float y = 36;
        for (int i = 0; i < d->note_count; i++) y = draw_note(y, d->notes[i], theme);
        fill_round_rect(24, DIALOG_CHECK_Y + 2, 14, 14, 4, 0.55f, d->checked ? theme->accent : theme->control_btn_bg);
        if (d->checked) icon_check(31, DIALOG_CHECK_Y + 9, 8, C2D_Color32(255, 255, 255, 255));
        char label[64];
        snprintf(label, sizeof(label), "(Y) %s", L("No volver a mostrar"));
        draw_text(45, DIALOG_CHECK_Y + 2, 0.42f, theme->text_primary, label);
    } else {
        fill_round_rect(16, 40, SCREEN_BOT_W - 32, 168, 12, 0.5f, theme->panel_bg);
        C2D_DrawRectSolid(28, 72, 0.55f, SCREEN_BOT_W - 56, 1, theme->panel_border);
        if (d->account_icon) {
            // Silueta de persona: cabeza y hombros
            fill_circle(38, 54, 0.6f, 4.5f, theme->accent);
            fill_round_rect(31, 60, 14, 8, 4, 0.6f, theme->accent);
        } else {
            icon_download(38, 58, 16, theme->accent);
        }
        draw_text_fit(52, 50, 0.52f, theme->text_primary, d->title, SCREEN_BOT_W - 84);
        if (d->progress) {
            draw_text_fit(32, 82, 0.44f, theme->text_secondary, d->body, SCREEN_BOT_W - 64);
            if (d->detail[0]) draw_text_fit(32, 100, 0.40f, theme->text_muted, d->detail, SCREEN_BOT_W - 116);
            const float bx = 32, bw = SCREEN_BOT_W - 64, by = 122, bh = 8;
            fill_round_rect(bx, by, bw, bh, 4, 0.55f, theme->control_btn_bg);
            if (d->fraction >= 0.0f) {
                float w = bw * (d->fraction > 1.0f ? 1.0f : d->fraction);
                if (w >= 8) fill_round_rect(bx, by, w, bh, 4, 0.6f, theme->accent);
                char pct[16];
                snprintf(pct, sizeof(pct), "%d%%", (int)(d->fraction * 100.0f));
                draw_text(bx + bw - 34, 100, 0.44f, theme->text_primary, pct);
            }
            // Un brillo que recorre la barra: se nota que sigue vivo aunque el número no cambie
            float t = (float)(osGetTime() % 1600) / 1600.0f;
            float glow = d->fraction < 0.0f ? 60.0f : 14.0f;
            fill_round_rect(bx + (bw - glow) * (0.5f - 0.5f * cosf(t * 6.2831853f)), by, glow, bh, 4, 0.65f,
                            d->fraction < 0.0f ? theme->accent : C2D_Color32(255, 255, 255, 90));
        }
        // Cuerpo en hasta dos líneas: se corta en el último espacio que quepa
        char line1[128], line2[128] = "";
        fit_text(d->body, 0.44f, SCREEN_BOT_W - 64, line1, sizeof(line1));
        size_t used = strlen(line1);
        if (used >= 3 && strcmp(line1 + used - 3, "...") == 0) {
            line1[used - 3] = '\0';
            char* sp = strrchr(line1, ' ');
            if (sp) *sp = '\0';
            const char* rest = L(d->body) + strlen(line1);
            while (*rest == ' ') rest++;
            fit_text(rest, 0.44f, SCREEN_BOT_W - 64, line2, sizeof(line2));
        }
        if (!d->progress) draw_text(32, 88, 0.44f, theme->text_secondary, line1);
        if (!d->progress && line2[0]) draw_text(32, 108, 0.44f, theme->text_secondary, line2);
    }

    for (int k = 0; k < 2; k++) {
        if (!(k == 0 ? d->yes : d->no)[0]) continue;
        float bx = k == 0 ? DIALOG_YES_X : DIALOG_NO_X;
        bool pressed = touch_down && touch_x >= bx && touch_x <= bx + DIALOG_BTN_W && touch_y >= btn_y &&
                       touch_y <= btn_y + DIALOG_BTN_H;
        u32 bg = pressed ? theme->accent_active : (k == 0 ? theme->accent : theme->control_btn_bg);
        fill_round_rect(bx, btn_y, DIALOG_BTN_W, DIALOG_BTN_H, 9, 0.5f, bg);
        char label[48];
        snprintf(label, sizeof(label), "%s %s", k == 0 ? "(A)" : "(B)", L(k == 0 ? d->yes : d->no));
        draw_text_centered(bx + DIALOG_BTN_W / 2.0f, btn_y + 9, 0.44f,
                           k == 0 ? C2D_Color32(255, 255, 255, 255) : theme->text_primary, label);
    }
}

void gfx_render_sheet_bottom(const SheetViewModel* sh, bool touch_down, int touch_x, int touch_y) {
    const UITheme* theme = theme_get_current();
    C2D_TargetClear(s_gfx.bottomTarget, theme->bg_bottom);
    C2D_SceneBegin(s_gfx.bottomTarget);

    fill_round_rect(SHEET_X, 10, SHEET_W, 220, 12, 0.5f, theme->panel_bg);
    icon_playlist(SHEET_X + 18, 27, 16, theme->accent);
    draw_text_fit(SHEET_X + 32, 19, 0.5f, theme->text_primary, sh->title, SHEET_W - 44);
    C2D_DrawRectSolid(SHEET_X + 10, 40, 0.55f, SHEET_W - 20, 1, theme->panel_border);

    int first = SHEET_FIRST(sh);
    for (int r = 0; r < SHEET_ROWS && first + r < sh->count; r++) {
        int i = first + r;
        float y = SHEET_ROW_Y + r * SHEET_ROW_H;
        bool pressed = touch_down && touch_x >= SHEET_X + 6 && touch_x <= SHEET_X + SHEET_W - 6 && touch_y >= y &&
                       touch_y < y + SHEET_ROW_H - 2;
        if (i == sh->cursor || pressed)
            fill_round_rect(SHEET_X + 6, y, SHEET_W - 12, SHEET_ROW_H - 2, 6, 0.55f,
                            pressed ? theme->accent_active : theme->accent);
        u32 fg = i == sh->cursor || pressed ? C2D_Color32(255, 255, 255, 255) : theme->text_primary;
        char fit[80];
        fit_text(sh->items[i], 0.44f, SHEET_W - (sh->checked[i] ? 52 : 30), fit, sizeof(fit));
        draw_text_z(SHEET_X + 14, y + 4, 0.6f, 0.44f, fg, fit);
        if (sh->checked[i]) icon_check(SHEET_X + SHEET_W - 22, y + 11, 12, fg);
    }
    if (sh->count > SHEET_ROWS) {
        char pg[24];
        snprintf(pg, sizeof(pg), "%d / %d", first / SHEET_ROWS + 1, (sh->count + SHEET_ROWS - 1) / SHEET_ROWS);
        draw_text(SHEET_X + SHEET_W - 50, 19, 0.38f, theme->text_muted, pg);
    }
    draw_text_centered(SCREEN_BOT_W / 2.0f, 215, 0.36f, theme->text_muted, "(A) elegir - (B) cerrar");
}

// ---------------------------------------------------------------------------
// Cover flow del modo Local: álbumes en perspectiva con reflejo
// ---------------------------------------------------------------------------

#define CF_SLOTS   13      // texturas de carátula en GPU (álbumes visibles y vecinos)
#define CF_STRIPS  14      // franjas verticales para simular la perspectiva
#define CF_SIZE    100.0f  // lado de la carátula central
#define CF_CY      90.0f   // centro vertical de las carátulas

static struct {
    C3D_Tex tex;
    bool init;
    u32 key;        // library_cover_key: 0 = libre
    int vis;        // posición en el cover flow cuando se usó (para elegir cuál reemplazar)
    bool loaded;
} s_cf[CF_SLOTS];

static void coverflow_free(void) {
    for (int i = 0; i < CF_SLOTS; i++)
        if (s_cf[i].init) {
            C3D_TexDelete(&s_cf[i].tex);
            s_cf[i].init = false;
        }
}

static int s_lib_scanning = -1;
static int s_all_songs = 0, s_fav_songs = 0, s_bg_songs = 0;

void gfx_set_bg_songs_count(int n) {
    s_bg_songs = n;
}

void gfx_set_all_songs_count(int n) {
    s_all_songs = n;
}

void gfx_set_fav_songs_count(int n) {
    s_fav_songs = n;
}

void gfx_set_library_scanning(int found) {
    s_lib_scanning = found;
}

// Textura del álbum (asigna una ranura libre o la del álbum más lejano). NULL si aún
// no hay carátula: se dibuja un marcador mientras el hilo la prepara.
static C3D_Tex* cf_texture(int album, int vis, float center, int* uploads) {
    u32 key = library_cover_key(album);
    int slot = -1;
    for (int i = 0; i < CF_SLOTS; i++)
        if (s_cf[i].init && s_cf[i].key == key) { slot = i; break; }
    if (slot < 0) {
        float far_d = -1;
        for (int i = 0; i < CF_SLOTS; i++) {
            float d = !s_cf[i].init ? 1e9f : fabsf(s_cf[i].vis - center);
            if (d > far_d) { far_d = d; slot = i; }
        }
        if (!s_cf[slot].init) {
            if (!C3D_TexInit(&s_cf[slot].tex, LIB_COVER_SIZE, LIB_COVER_SIZE, GPU_RGB565)) return NULL;
            C3D_TexSetFilter(&s_cf[slot].tex, GPU_LINEAR, GPU_LINEAR);
            s_cf[slot].init = true;
        }
        s_cf[slot].key = key;
        s_cf[slot].loaded = false;
    }
    s_cf[slot].vis = vis;
    if (!s_cf[slot].loaded && *uploads < 3) {
        if (library_copy_cover(album, (u16*)s_cf[slot].tex.data)) {
            C3D_TexFlush(&s_cf[slot].tex);
            s_cf[slot].loaded = true;
            (*uploads)++;
        }
    }
    return s_cf[slot].loaded ? &s_cf[slot].tex : NULL;
}

// Carátula como trapecio: franjas verticales con altura que va de h_left a h_right.
// dark oscurece (0..1); alpha general 0..255. Con reflejo dibuja debajo la imagen
// invertida desvaneciéndose.
static void draw_cover_trapezoid(C3D_Tex* tex, float cx, float cy, float w, float h_left, float h_right, float z,
                                 float dark, u32 fallback) {
    float x_left = cx - w / 2;
    for (int k = 0; k < CF_STRIPS; k++) {
        float u0 = (float)k / CF_STRIPS, u1 = (float)(k + 1) / CF_STRIPS;
        float h = h_left + (h_right - h_left) * (u0 + u1) * 0.5f;
        float x = x_left + w * u0, sw = w / CF_STRIPS + 0.6f;
        float y = cy - h / 2;
        if (!tex) {
            C2D_DrawRectSolid(x, y, z, sw, h, lerp_color(fallback, C2D_Color32(0, 0, 0, 255), dark));
            C2D_DrawRectSolid(x, cy + h / 2 + 2, z, sw, h * 0.35f, with_alpha(fallback, (u8)(60 * (1 - dark))));
            continue;
        }
        Tex3DS_SubTexture sub = { .width = LIB_COVER_SIZE, .height = LIB_COVER_SIZE,
                                  .left = u0, .right = u1, .top = 1.0f, .bottom = 0.0f };
        C2D_Image img = { tex, &sub };
        C2D_ImageTint tint;
        C2D_PlainImageTint(&tint, C2D_Color32(0, 0, 0, 255), dark);
        C2D_DrawParams p = { .pos = { x, y, sw, h }, .center = { 0, 0 }, .depth = z, .angle = 0 };
        C2D_DrawImage(img, &p, &tint);

        // Reflejo: la parte de abajo de la carátula, invertida y desvaneciéndose
        float rh = h * 0.42f;
        Tex3DS_SubTexture rsub = { .width = LIB_COVER_SIZE, .height = LIB_COVER_SIZE,
                                   .left = u0, .right = u1, .top = 0.0f, .bottom = 0.42f };
        C2D_Image rimg = { tex, &rsub };
        C2D_ImageTint rt;
        u8 a0 = (u8)(85 * (1 - dark * 0.6f));
        C2D_SetImageTint(&rt, C2D_TopLeft, C2D_Color32(0, 0, 0, a0), 0.35f + dark * 0.5f);
        C2D_SetImageTint(&rt, C2D_TopRight, C2D_Color32(0, 0, 0, a0), 0.35f + dark * 0.5f);
        C2D_SetImageTint(&rt, C2D_BotLeft, C2D_Color32(0, 0, 0, 0), 0.6f);
        C2D_SetImageTint(&rt, C2D_BotRight, C2D_Color32(0, 0, 0, 0), 0.6f);
        C2D_DrawParams rp = { .pos = { x, cy + h / 2 + 2, sw, rh }, .center = { 0, 0 }, .depth = z, .angle = 0 };
        C2D_DrawImage(rimg, &rp, &rt);
    }
}

void gfx_render_coverflow_top(const PlaybackViewModel* playback, const int* albums, int count, float pos,
                              int playing_album) {
    const UITheme* theme = theme_get_current();
    begin_top(theme, playback);

    if (count == 0 && library_album_count() == 0 && s_lib_scanning >= 0) {
        // Primer escaneo de la SD en curso
        float t = anim_time();
        draw_ring(SCREEN_TOP_W / 2.0f, 92, 16, 4, with_alpha(theme->accent, 60));
        fill_circle(SCREEN_TOP_W / 2.0f + cosf(t * 6) * 16, 92 + sinf(t * 6) * 16, 0.6f, 3.5f, theme->accent);
        draw_text_centered(SCREEN_TOP_W / 2.0f, 120, 0.55f, theme->text_primary, "Leyendo tu música...");
        if (s_lib_scanning > 0) {
            char n[48];
            snprintf(n, sizeof(n), L("%d canciones encontradas"), s_lib_scanning);
            draw_text_centered(SCREEN_TOP_W / 2.0f, 144, 0.42f, theme->text_secondary, n);
        }
    } else if (count == 0 && library_album_count() > 0) {
        draw_text_centered(SCREEN_TOP_W / 2.0f, 100, 0.55f, theme->text_primary, "Ningún álbum coincide con el filtro");
    } else if (count == 0) {
        draw_text_centered(SCREEN_TOP_W / 2.0f, 92, 0.55f, theme->text_primary, "No hay música en la tarjeta SD");
        draw_text_centered(SCREEN_TOP_W / 2.0f, 118, 0.42f, theme->text_secondary,
                           "Copia tus MP3 con etiquetas a " LOCAL_MUSIC_HINT);
        draw_text_centered(SCREEN_TOP_W / 2.0f, 138, 0.42f, theme->text_secondary,
                           "o descárgalos desde SoundCloud");
    }

    int center = (int)floorf(pos + 0.5f);
    if (center >= 0 && center < count && albums[center] >= 0) library_set_focus(albums[center]);
    int uploads = 0;
    // De lo más lejano a lo más cercano para que el centro quede encima
    for (int ring = 5; ring >= 0; ring--) {
        for (int side = -1; side <= 1; side += 2) {
            if (ring == 0 && side > 0) continue;
            int i = center + ring * side;
            if (i < 0 || i >= count) continue;
            float d = i - pos, ad = fabsf(d);
            if (ad > 5.2f) continue;
            float t = ad < 1 ? ad : 1;
            float sgn = d < 0 ? -1.0f : 1.0f;
            float cx = SCREEN_TOP_W / 2.0f + (ad <= 1 ? d * 96 : sgn * (96 + (ad - 1) * 36));
            float w = CF_SIZE * (1 - 0.52f * t);
            float h_near = CF_SIZE * (1 - 0.03f * t), h_far = CF_SIZE * (1 - 0.30f * t);
            float hl = d > 0 ? h_near : h_far, hr = d > 0 ? h_far : h_near;
            if (ad < 0.01f) hl = hr = CF_SIZE;
            float dark = fminf(ad * 0.32f, 0.62f);
            float z = 0.5f - ad * 0.02f;
            if (albums[i] == LIB_ALL) {
                // "Todas las canciones": portada dibujada (color de acento y notas), sin textura
                draw_cover_trapezoid(NULL, cx, CF_CY, w, hl, hr, z, dark, theme->accent);
                if (ad < 0.5f) {
                    u32 white = C2D_Color32(255, 255, 255, 235);
                    icon_note(cx - 16, CF_CY + 4, 34, white);
                    icon_note(cx + 16, CF_CY - 8, 26, with_alpha(white, 170));
                }
                continue;
            }
            if (LIB_IS_PL(albums[i])) {
                // Playlist propia: color propio según el nombre, el ícono de lista y el nombre
                const char* name = playlists_name(LIB_PL_INDEX(albums[i]));
                u32 h = 2166136261u;
                for (const char* p = name; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
                u32 col = C2D_Color32(70 + (h & 0x7F), 70 + ((h >> 8) & 0x7F), 90 + ((h >> 16) & 0x7F), 255);
                draw_cover_trapezoid(NULL, cx, CF_CY, w, hl, hr, z, dark, col);
                if (ad < 0.5f) {
                    icon_playlist(cx, CF_CY - 14, 48, C2D_Color32(255, 255, 255, 235));
                    char fit[96];
                    fit_text(name, 0.42f, CF_SIZE - 12, fit, sizeof(fit));
                    draw_text_centered_z(cx, CF_CY + CF_SIZE / 2 - 22, 0.55f, 0.42f, C2D_Color32(255, 255, 255, 235), fit);
                }
                continue;
            }
            if (albums[i] == LIB_BG) {
                // Segundo plano: una luna (la música sigue con la app cerrada)
                draw_cover_trapezoid(NULL, cx, CF_CY, w, hl, hr, z, dark, C2D_Color32(40, 60, 120, 255));
                if (ad < 0.5f) {
                    fill_circle(cx, CF_CY - 4, 0.55f, 26, C2D_Color32(255, 255, 255, 235));
                    fill_circle(cx + 11, CF_CY - 11, 0.56f, 22, C2D_Color32(40, 60, 120, 255));
                }
                continue;
            }
            if (albums[i] == LIB_FAV) {
                // "Favoritos": portada dorada con una estrella
                draw_cover_trapezoid(NULL, cx, CF_CY, w, hl, hr, z, dark, C2D_Color32(230, 165, 30, 255));
                if (ad < 0.5f) icon_star(cx, CF_CY - 4, 56, true, C2D_Color32(255, 255, 255, 235));
                continue;
            }
            C3D_Tex* tex = cf_texture(albums[i], i, pos, &uploads);
            draw_cover_trapezoid(tex, cx, CF_CY, w, hl, hr, z, dark, theme->panel_bg);

            // Álbum sin carátula: el nombre sobre la portada generada (solo el central)
            const LibAlbum* a = library_album(albums[i]);
            if (ad < 0.5f && a && !a->has_art && !a->is_soundcloud && !a->is_server) {
                char fit[96];
                fit_text(a->name, 0.42f, CF_SIZE - 12, fit, sizeof(fit));
                draw_text_centered_z(cx, CF_CY + CF_SIZE / 2 - 18, 0.55f, 0.42f, C2D_Color32(255, 255, 255, 230), fit);
            }
        }
    }

    // Nombre y artista del álbum enfocado
    const LibAlbum* a = (center >= 0 && center < count) ? library_album(albums[center]) : NULL;
    if (center >= 0 && center < count && albums[center] < 0) {
        bool fav = albums[center] == LIB_FAV, bg = albums[center] == LIB_BG, pl = LIB_IS_PL(albums[center]);
        int n = pl ? playlists_size(LIB_PL_INDEX(albums[center])) : bg ? s_bg_songs : fav ? s_fav_songs : s_all_songs;
        char fit[128];
        fit_text(pl ? playlists_name(LIB_PL_INDEX(albums[center])) : bg ? L("Listas para segundo plano") : fav ? L("Favoritos") : L("Todas las canciones"), 0.55f,
                 360, fit, sizeof(fit));
        draw_text_centered_z(SCREEN_TOP_W / 2.0f, 172, 0.7f, 0.55f, theme->text_primary, fit);
        char sub[64];
        if (pl) snprintf(sub, sizeof(sub), "%s - %d %s", L("Playlist"), n, L(n == 1 ? "canción" : "canciones"));
        else snprintf(sub, sizeof(sub), "%d %s", n, L(n == 1 ? "canción" : "canciones"));
        draw_text_centered_z(SCREEN_TOP_W / 2.0f, 190, 0.7f, 0.42f, theme->text_secondary, sub);
        char idx[32];
        snprintf(idx, sizeof(idx), "%d / %d", center + 1, count);
        draw_text_z(12, 26, 0.7f, 0.38f, theme->text_muted, idx);
        if (center == playing_album) icon_note(SCREEN_TOP_W - 22, 38, 12, theme->accent);
    } else if (a) {
        char fit[128];
        fit_text(a->name, 0.55f, 360, fit, sizeof(fit));
        draw_text_centered_z(SCREEN_TOP_W / 2.0f, 172, 0.7f, 0.55f, theme->text_primary, fit);
        char sub[128];
        snprintf(sub, sizeof(sub), "%s - %d %s", L(a->artist), a->count, L(a->count == 1 ? "canción" : "canciones"));
        fit_text(sub, 0.42f, 360, fit, sizeof(fit));
        draw_text_centered_z(SCREEN_TOP_W / 2.0f, 190, 0.7f, 0.42f, theme->text_secondary, fit);
        char idx[32];
        snprintf(idx, sizeof(idx), "%d / %d", center + 1, count);
        draw_text_z(12, 26, 0.7f, 0.38f, theme->text_muted, idx);
        if (center == playing_album) icon_note(SCREEN_TOP_W - 22, 38, 12, theme->accent);
    }

    // Barra "sonando ahora" (o el aviso temporal)
    float by = 212;
    fill_round_rect(10, by, SCREEN_TOP_W - 20, 24, 8, 0.7f, theme->panel_bg);
    if (playback->status_msg[0]) {
        char fit[96];
        fit_text(playback->status_msg, 0.40f, SCREEN_TOP_W - 40, fit, sizeof(fit));
        draw_text_z(20, by + 5, 0.75f, 0.40f, C2D_Color32(250, 180, 60, 255), fit);
    } else if (playing_album >= 0 || playback->is_playing) {
        if (playback->is_playing) icon_pause(24, by + 12, 10, theme->accent);
        else icon_play(24, by + 12, 10, theme->accent);
        char np[200], fit[160];
        if (playback->artist[0]) snprintf(np, sizeof(np), "%s - %s", playback->title, playback->artist);
        else snprintf(np, sizeof(np), "%s", playback->title);
        fit_text(np, 0.40f, 270, fit, sizeof(fit));
        draw_text_z(36, by + 5, 0.75f, 0.40f, theme->text_primary, fit);
        char tm[40];
        format_time(playback, false, tm, sizeof(tm));
        draw_text_z(SCREEN_TOP_W - 86, by + 6, 0.75f, 0.36f, theme->text_secondary, tm);
        float ratio = playback->duration_ms ? fminf((float)playback->elapsed_ms / playback->duration_ms, 1.0f) : 0;
        C2D_DrawRectSolid(18, by + 21, 0.76f, (SCREEN_TOP_W - 36) * ratio, 2, theme->progress_fill);
    } else {
        draw_text_z(20, by + 5, 0.75f, 0.40f, theme->text_muted, "D-pad izq./der.: álbum - arriba/abajo: canción - A: reproducir");
    }
}

// ---------------------------------------------------------------------------
// Minijuego "Cubo vs. Ruido" en la pantalla superior
// ---------------------------------------------------------------------------

// Bloque de ruido: cuadrado girando con un núcleo oscuro (en Y2K, bloques rectos)
static void draw_hazard(const GameHazard* h, float ox, float oy, bool blocky, u32 color) {
    float x = h->x + ox, y = h->y + oy, r = h->r;
    if (blocky) {
        C2D_DrawRectSolid(x - r, y - r, 0.62f, 2 * r, 2 * r, color);
        C2D_DrawRectSolid(x - r * 0.45f, y - r * 0.45f, 0.63f, r * 0.9f, r * 0.9f, shade(color, 0.45f));
        return;
    }
    float c = cosf(h->rot), s = sinf(h->rot);
    for (int layer = 0; layer < 2; layer++) {
        float k = layer == 0 ? r * 1.2f : r * 0.55f;
        u32 col = layer == 0 ? color : shade(color, 0.45f);
        float ax = c * k, ay = s * k;   // medio lado rotado
        fill_quad(x - ax + ay, y - ay - ax, x + ax + ay, y + ay - ax, x + ax - ay, y + ay + ax,
                  x - ax - ay, y - ay + ax, 0.62f + layer * 0.01f, col);
    }
}

void gfx_render_game_top(const PlaybackViewModel* playback, const GameState* g, float energy) {
    const UITheme* theme = theme_get_current();
    begin_top(theme, playback);
    float t = anim_time();
    const u32 noise = C2D_Color32(239, 68, 68, 255);
    const u32 white = C2D_Color32(255, 255, 255, 255);

    // Sacudida tras un golpe
    float ox = 0, oy = 0;
    if (g->shake > 0) {
        float k = g->shake / 0.35f;
        ox = sinf(t * 95.0f) * 4.0f * k;
        oy = cosf(t * 83.0f) * 3.0f * k;
    }

    // Rejilla de puntos que late con los graves
    u32 grid = with_alpha(theme->text_muted, (u8)(35 + 90 * fminf(energy * 1.6f, 1.0f)));
    for (int gy = 36; gy < SCREEN_TOP_H; gy += 24)
        for (int gx = 14; gx < SCREEN_TOP_W; gx += 24)
            C2D_DrawRectSolid(gx + ox, gy + oy, 0.2f, 2, 2, grid);

    // Notas: flotan y parpadean antes de desaparecer
    for (int i = 0; i < GAME_MAX_NOTES; i++) {
        const GameNote* n = &g->notes[i];
        if (!n->alive) continue;
        if (n->age > 5.5f && fmodf(t, 0.2f) < 0.1f) continue;
        float bob = sinf(t * 4.0f + i) * 2.5f;
        fill_circle(n->x + ox, n->y + bob + oy, 0.55f, 12, with_alpha(theme->accent, 55));
        icon_note(n->x - 3 + ox, n->y + 4 + bob + oy, 14, theme->accent);
    }

    // Ruido
    for (int i = 0; i < GAME_MAX_HAZARDS; i++)
        if (g->hazards[i].alive) draw_hazard(&g->hazards[i], ox, oy, theme->is_segmented, noise);

    // Onda expansiva
    if (g->wave_t >= 0) {
        float k = g->wave_t / 0.45f;
        draw_ring(g->wave_x + ox, g->wave_y + oy, 130.0f * k, 3.0f, with_alpha(theme->accent, (u8)(230 * (1 - k))));
        draw_ring(g->wave_x + ox, g->wave_y + oy, 130.0f * k * 0.7f, 2.0f, with_alpha(theme->accent, (u8)(120 * (1 - k))));
    }

    // Estela del impulso
    if (g->dash_t > 0) {
        for (int i = 1; i <= 3; i++) {
            fill_ellipse(g->px - g->dir_x * i * 9 + ox, g->py - g->dir_y * i * 9 + oy, 11 - i * 2, 10 - i * 2, 0.66f,
                         with_alpha(theme->mascot_body, (u8)(150 - i * 40)));
        }
    }

    // El cubo (parpadea mientras es invulnerable)
    bool blink = g->invuln > 0 && fmodf(t, 0.16f) < 0.08f;
    if (!blink && !(g->phase == GAME_OVER)) {
        MascotViewModel m = { .state = MASCOT_AWAKE, .energy = energy, .state_since = 0 };
        draw_mascot(g->px + ox, g->py + 12 + oy, 0.5f, &m, theme);
    }

    // Partículas
    for (int i = 0; i < GAME_MAX_PARTICLES; i++) {
        const GameParticle* p = &g->parts[i];
        if (p->life <= 0) continue;
        u32 col = with_alpha(p->hazard ? noise : theme->mascot_body, (u8)(255 * fminf(p->life / 0.4f, 1.0f)));
        C2D_DrawRectSolid(p->x - 1.5f + ox, p->y - 1.5f + oy, 0.82f, 3, 3, col);
    }

    // HUD: puntos, vidas, récord y carga de la onda
    char buf[64];
    snprintf(buf, sizeof(buf), "%d", g->score);
    draw_text_z(10, 26, 0.9f, 0.6f, theme->text_primary, buf);
    for (int i = 0; i < GAME_LIVES; i++) {
        u32 c = i < g->lives ? theme->mascot_body : with_alpha(theme->text_muted, 70);
        C2D_DrawRectSolid(12 + i * 13, 48, 0.9f, 9, 8, c);
        C2D_DrawRectSolid(12 + i * 13, 48, 0.91f, 9, 2, i < g->lives ? theme->mascot_light : c);
    }
    snprintf(buf, sizeof(buf), L("Récord %d"), g->best);
    draw_text_z(SCREEN_TOP_W - 92, 27, 0.9f, 0.42f, theme->text_secondary, buf);

    bool wave_ready = g->charge >= GAME_NOTES_FOR_WAVE;
    float pulse = wave_ready ? 0.5f + 0.5f * sinf(t * 8.0f) : 0.0f;
    fill_circle(SCREEN_TOP_W - 84, 50, 0.9f, 7, wave_ready ? lerp_color(theme->accent, white, pulse * 0.4f)
                                                            : theme->control_btn_bg);
    draw_text_centered_z(SCREEN_TOP_W - 84, 44, 0.92f, 0.38f, wave_ready ? white : theme->text_muted, "Y");
    for (int i = 0; i < GAME_NOTES_FOR_WAVE; i++) {
        u32 c = i < g->charge ? theme->accent : with_alpha(theme->text_muted, 70);
        C2D_DrawRectSolid(SCREEN_TOP_W - 72 + i * 15, 47, 0.9f, 11, 6, c);
    }

    // Lo que suena, discreto al pie
    if (playback->title[0]) {
        char np[200];
        if (playback->artist[0]) snprintf(np, sizeof(np), "%s - %s", playback->title, playback->artist);
        else snprintf(np, sizeof(np), "%s", playback->title);
        char fit[160];
        fit_text(np, 0.38f, 300, fit, sizeof(fit));
        draw_text_centered_z(SCREEN_TOP_W / 2.0f, 224, 0.9f, 0.38f, with_alpha(theme->text_muted, 200), fit);
    }

    // Avisos: listo / fin de la partida
    if (g->phase == GAME_READY) {
        fill_round_rect(110, 92, 180, 62, 10, 0.93f, with_alpha(theme->panel_bg, 235));
        draw_text_centered_z(200, 98, 0.95f, 0.7f, theme->text_primary, "¿Listo?");
        draw_text_centered_z(200, 128, 0.95f, 0.36f, theme->text_secondary, "Analógico mover - X impulso - Y onda");
    } else if (g->phase == GAME_OVER) {
        fill_round_rect(100, 74, 200, 100, 10, 0.93f, with_alpha(theme->panel_bg, 240));
        draw_text_centered_z(200, 80, 0.95f, 0.6f, theme->text_primary, "Fin de la partida");
        snprintf(buf, sizeof(buf), L("Puntos %d"), g->score);
        draw_text_centered_z(200, 108, 0.95f, 0.5f, theme->accent, buf);
        draw_text_centered_z(200, 130, 0.95f, 0.4f, g->new_best ? theme->accent : theme->text_secondary,
                             g->new_best ? "Nuevo récord" : "Sigue intentando");
        draw_text_centered_z(200, 152, 0.95f, 0.36f, theme->text_muted, "X para jugar otra vez");
    }
}

// ---------------------------------------------------------------------------
// Juego de ritmo en la pantalla superior
// ---------------------------------------------------------------------------

#define RT_CX 200.0f
#define RT_HIT_Y 202.0f       // línea donde se tocan las notas
#define RT_VAN_Y (-160.0f)    // punto de fuga
#define RT_FAR 1.97f          // profundidad del borde de arriba (justo bajo la cabecera)
#define RT_HALF 118.0f        // media pista a la altura de la línea

static float rt_y(float depth) { return RT_VAN_Y + (RT_HIT_Y - RT_VAN_Y) / depth; }
static float rt_x(float u, float depth) { return RT_CX + (u * 2.0f - 1.0f) * RT_HALF / depth; }   // u: 0..1 a lo ancho

// Tramo de pista entre dos profundidades y dos bordes (0..1)
static void rt_strip(float u0, float u1, float d0, float d1, float z, u32 color) {
    fill_quad(rt_x(u0, d0), rt_y(d0), rt_x(u1, d0), rt_y(d0), rt_x(u1, d1), rt_y(d1), rt_x(u0, d1), rt_y(d1), z, color);
}

static u32 rt_lane_color(const UITheme* th, int lane) {
    const u32 c[CHART_LANES] = { C2D_Color32(255, 92, 138, 255), C2D_Color32(255, 177, 61, 255),
                                        C2D_Color32(52, 211, 190, 255), C2D_Color32(96, 146, 255, 255) };
    if (th->is_lcd_box && theme_get_current_id() == THEME_POCKET_LCD)
        return lerp_color(th->bg_top, C2D_Color32(255, 255, 255, 255), (lane == 1 || lane == 2) ? 0.55f : 0.0f);
    return c[lane];
}

static void rt_lane_span(const RhythmState* g, int lane, float* a, float* b) {
    if (g->level == CHART_EASY) {
        *a = lane < 2 ? 0.0f : 0.5f;
        *b = *a + 0.5f;
    } else {
        *a = lane * 0.25f;
        *b = *a + 0.25f;
    }
}

// Lo que hay que apretar, dibujado sobre cada tablero
static void rt_glyph(const RhythmState* g, int lane, float x, float y, float z, u32 color) {
    if (g->level == CHART_EASY) {
        if (lane == 0) {
            C2D_DrawRectSolid(x - 7, y - 2, z, 14, 4, color);
            C2D_DrawRectSolid(x - 2, y - 7, z, 4, 14, color);
        } else {
            fill_circle(x - 5, y, z, 2.6f, color);
            fill_circle(x + 5, y, z, 2.6f, color);
            fill_circle(x, y - 5, z, 2.6f, color);
            fill_circle(x, y + 5, z, 2.6f, color);
        }
    } else if (lane == 0) draw_tri_z(x - 6, y, x + 4, y - 6, x + 4, y + 6, z, color);
    else if (lane == 1) draw_tri_z(x, y - 6, x + 6, y + 4, x - 6, y + 4, z, color);
    else draw_text_centered_z(x, y - 9, z, 0.5f, color, lane == 2 ? "X" : "A");
}

static const char* const s_level_names[CHART_LEVELS] = { "Fácil", "Normal", "Difícil" };

static void rt_song_line(const PlaybackViewModel* pb, float y, float z, float w, u32 color) {
    char np[200], fit[160];
    if (pb->artist[0]) snprintf(np, sizeof(np), "%s - %s", pb->title, pb->artist);
    else snprintf(np, sizeof(np), "%s", pb->title);
    fit_text(np, 0.40f, w, fit, sizeof(fit));
    draw_text_centered_z(RT_CX, y, z, 0.40f, color, fit);
}

// Puntaje, combo y carteles: lo mismo para Ritmo y Salto
static void rt_overlay(const PlaybackViewModel* playback, const RhythmState* g, const MascotViewModel* mascot) {
    const UITheme* theme = theme_get_current();
    const u32 white = C2D_Color32(255, 255, 255, 255);
    bool live = g->phase == RH_COUNT || g->phase == RH_PLAY;
    // En Salto el lado izquierdo es del cubo: combo y multiplicador van arriba al centro
    float combo_x = g->jump ? 176 : 42, combo_y = g->jump ? 42 : 108, mult_x = g->jump ? 236 : 30, mult_y = g->jump ? 28 : 172;
    // Marcadores a los lados
    char buf[64];
    if (live || g->phase == RH_RESULT) {
        snprintf(buf, sizeof(buf), "%d", g->score);
        draw_text_z(10, 27, 0.7f, 0.62f, theme->text_primary, buf);
        if (g->record > 0) {
            snprintf(buf, sizeof(buf), L("Récord %d"), g->record);
            draw_text_z(10, 47, 0.7f, 0.36f, theme->text_secondary, buf);
        }
        const char* lv = L(s_level_names[g->level]);
        draw_text_z(SCREEN_TOP_W - 10 - text_width(lv, 0.40f), 29, 0.7f, 0.40f, theme->text_secondary, lv);
        snprintf(buf, sizeof(buf), "%d%%", (int)(rhythm_accuracy(g) * 100 + 0.5f));
        if (g->perfect + g->good + g->miss > 0)
            draw_text_z(SCREEN_TOP_W - 10 - text_width(buf, 0.50f), 44, 0.7f, 0.50f, theme->text_primary, buf);
        // Avance de la canción, bajo la cabecera
        if (playback->duration_ms) {
            float r = fminf((float)playback->elapsed_ms / playback->duration_ms, 1.0f);
            C2D_DrawRectSolid(0, 22, 0.7f, SCREEN_TOP_W * r, 2, theme->accent);
        }
    }
    if (live) {
        int m = rhythm_mult(g);
        if (g->combo >= 5) {
            float pop = g->last_t < 0.12f ? 1.0f + 0.25f * (1.0f - g->last_t / 0.12f) : 1.0f;
            snprintf(buf, sizeof(buf), "%d", g->combo);
            draw_text_centered_z(combo_x, combo_y - 6 * pop, 0.7f, 0.80f * pop, m > 1 ? theme->accent : theme->text_primary, buf);
            draw_text_centered_z(combo_x, combo_y + 24, 0.7f, 0.38f, theme->text_secondary, "combo");
        }
        // Multiplicador: diez rayitas hasta el siguiente
        snprintf(buf, sizeof(buf), "x%d", m);
        draw_text_centered_z(mult_x, mult_y, 0.7f, 0.62f, m > 1 ? theme->accent : theme->text_muted, buf);
        for (int i = 0; i < 10; i++) {
            bool on = m == 4 || i < g->combo % 10;
            C2D_DrawRectSolid(mult_x - 22 + i * 5, mult_y + 22, 0.7f, 3.5f, 8, on ? theme->accent : with_alpha(theme->text_muted, 80));
        }
        MascotViewModel mv = *mascot;
        if (mv.state == MASCOT_LOADING && g->phase == RH_PLAY) mv.state = MASCOT_DANCE;
        if (!g->jump) draw_mascot(366, 226, 0.72f, &mv, theme);

        if (g->phase == RH_PLAY && g->last_t < 0.45f) {
            static const char* const names[4] = { "", "¡Perfecto!", "Bien", "Fallo" };
            u32 col = g->last == RH_PERFECT ? C2D_Color32(255, 224, 90, 255) : g->last == RH_GOOD ? white
                                                                             : C2D_Color32(248, 113, 113, 255);
            float p = g->last_t / 0.45f, k = p > 0.6f ? (1 - p) / 0.4f : 1;
            draw_text_centered_z(RT_CX, (g->jump ? 104 : 150) - 8 * p, 0.72f, g->last == RH_PERFECT ? 0.62f : 0.54f,
                                 with_alpha(col, (u8)(255 * k)), names[g->last]);
        }
    }

    // Carteles
    if (!playback->is_playing && live) {
        fill_round_rect(105, 84, 190, 66, 10, 0.80f, with_alpha(theme->panel_bg, 245));
        draw_text_centered_z(RT_CX, 91, 0.85f, 0.6f, theme->text_primary, "En pausa");
        draw_text_centered_z(RT_CX, 116, 0.85f, 0.38f, theme->text_secondary, "START: seguir - B: salir del juego");
        draw_text_centered_z(RT_CX, 131, 0.85f, 0.38f, theme->text_secondary, "X: empezar otra vez");
    } else if (g->phase == RH_COUNT) {
        rt_song_line(playback, g->jump ? 72 : 60, 0.85f, g->jump ? 240 : 150, g->jump ? theme->text_primary : white);
        bool wait = g->clock <= -RHYTHM_HOLD_MS + 1;
        int left = (int)ceilf(-g->clock / 1000.0f);
        if (wait && g->phase_t > 2.0f) {
            draw_text_centered_z(RT_CX, 100, 0.85f, 0.5f, g->jump ? theme->text_primary : white, "Escuchando la canción...");
        } else {
            float p = 1.0f - (left + g->clock / 1000.0f);   // 1 al empezar cada segundo
            snprintf(buf, sizeof(buf), "%d", left < 1 ? 1 : left);
            float sc = 1.3f + 0.5f * p;
            draw_text_centered_z(RT_CX, 118 - 15 * sc, 0.85f, sc, with_alpha(g->jump ? theme->text_primary : white, (u8)(110 + 145 * p)), buf);
            if (g->jump) draw_text_centered_z(RT_CX, 148, 0.85f, 0.42f, theme->text_secondary, "Salta con A justo en cada golpe");
        }
    } else if (g->phase == RH_IDLE || g->phase == RH_OFFER) {
        fill_round_rect(82, 62, 236, 104, 12, 0.80f, with_alpha(theme->panel_bg, 248));
        draw_text_centered_z(RT_CX, 69, 0.85f, 0.62f, theme->text_primary, g->jump ? "Salto" : "Juego de ritmo");
        if (g->phase == RH_IDLE) {
            draw_text_centered_z(RT_CX, 100, 0.85f, 0.42f, theme->text_secondary,
                                 g->radio ? "Las radios no se pueden jugar" : "Elige una canción abajo para jugarla");
        } else {
            rt_song_line(playback, 95, 0.85f, 214, theme->accent);
            draw_text_centered_z(RT_CX, 114, 0.85f, 0.42f, theme->text_primary, "X: jugar desde el principio");
        }
        snprintf(buf, sizeof(buf), L("Y: dificultad (%s)"), L(s_level_names[g->level]));
        draw_text_centered_z(RT_CX, 138, 0.85f, 0.42f, theme->text_secondary, buf);
    } else if (g->phase == RH_RESULT) {
        fill_round_rect(68, 40, 264, 176, 12, 0.80f, with_alpha(theme->panel_bg, 250));
        rt_song_line(playback, 47, 0.85f, 240, theme->text_secondary);
        float pop = g->phase_t < 0.25f ? 1.6f - 0.6f * g->phase_t / 0.25f : 1.0f;
        draw_text_centered_z(118, 96 - 30 * pop, 0.86f, 2.0f * pop, theme->accent, rhythm_grade(g));
        snprintf(buf, sizeof(buf), "%d", g->score);
        draw_text_centered_z(236, 68, 0.85f, 0.85f, theme->text_primary, buf);
        if (g->new_record) draw_text_centered_z(236, 96, 0.85f, 0.42f, theme->accent, "¡Nuevo récord!");
        else if (g->practice) draw_text_centered_z(236, 96, 0.85f, 0.36f, theme->text_muted, "Práctica: sin récord");
        else {
            snprintf(buf, sizeof(buf), L("Récord %d"), g->record);
            draw_text_centered_z(236, 96, 0.85f, 0.42f, theme->text_secondary, buf);
        }
        const char* lbl[4] = { "Perfecto", "Bien", "Fallo", "Mejor combo" };
        int val[4] = { g->perfect, g->good, g->miss, g->best_combo };
        for (int i = 0; i < 4; i++) {
            float x = 105 + i * 63.5f;
            snprintf(buf, sizeof(buf), "%d", val[i]);
            draw_text_centered_z(x, 128, 0.85f, 0.56f, theme->text_primary, buf);
            draw_text_centered_z(x, 148, 0.85f, 0.34f, theme->text_muted, lbl[i]);
        }
        draw_text_centered_z(RT_CX, 176, 0.85f, 0.40f, theme->text_secondary, "A: siguiente - X: repetir");
        snprintf(buf, sizeof(buf), L("Y: dificultad (%s)"), L(s_level_names[g->level]));
        draw_text_centered_z(RT_CX, 192, 0.85f, 0.40f, theme->text_secondary, buf);
    }
}

void gfx_render_rhythm_top(const PlaybackViewModel* playback, const RhythmState* g, const MascotViewModel* mascot) {
    const UITheme* theme = theme_get_current();
    begin_top(theme, playback);
    const u32 white = C2D_Color32(255, 255, 255, 255);
    bool live = g->phase == RH_COUNT || g->phase == RH_PLAY;
    float energy = mascot->energy > 1 ? 1 : mascot->energy;
    float near = (RT_HIT_Y - RT_VAN_Y) / (SCREEN_TOP_H - RT_VAN_Y);   // profundidad del borde de abajo
    int lanes[CHART_LANES], n_lanes = 0;
    for (int i = 0; i < CHART_LANES; i++)
        if (g->level != CHART_EASY || i == 0 || i == 3) lanes[n_lanes++] = i;

    // Pista: siempre oscura, para que las notas resalten en cualquier tema
    u32 road = lerp_color(theme->bg_top, C2D_Color32(8, 8, 16, 255), 0.82f);
    rt_strip(0, 1, RT_FAR, near, 0.20f, road);
    for (int k = 0; k < n_lanes; k++) {
        int i = lanes[k];
        float a, b;
        rt_lane_span(g, i, &a, &b);
        u32 col = rt_lane_color(theme, i);
        // Haz de luz del carril: al apretar, y más fuerte al acertar
        float f = g->held[i] ? 0.30f : g->lane_flash[i] / 0.12f * 0.30f;
        float h = g->hit_t[i] < 0.25f ? (1.0f - g->hit_t[i] / 0.25f) * 0.5f : 0;
        if (h > f) f = h;
        for (int s = 0; s < 4 && f > 0.01f; s++) {
            float d0 = 1.0f + (RT_FAR - 1.0f) * 0.75f * (4 - s) / 4.0f, d1 = 1.0f + (RT_FAR - 1.0f) * 0.75f * (3 - s) / 4.0f;
            rt_strip(a, b, d0, d1, 0.22f, with_alpha(col, (u8)(255 * f * (s + 1) / 4)));
        }
        if (k > 0) {
            float d0 = RT_FAR, d1 = near;
            draw_line_z(rt_x(a, d0), rt_y(d0), rt_x(a, d1), rt_y(d1), 1.2f, 0.24f, C2D_Color32(255, 255, 255, 38));
        }
    }
    // Bordes que laten con la música
    u32 edge = with_alpha(theme->accent, (u8)(120 + 135 * energy));
    for (int s = 0; s < 2; s++) draw_line_z(rt_x(s, RT_FAR), rt_y(RT_FAR), rt_x(s, near), rt_y(near), 2.0f + 2.0f * energy, 0.26f, edge);

    // Línea y tableros
    C2D_DrawRectSolid(rt_x(0, 1), RT_HIT_Y - 1, 0.28f, RT_HALF * 2, 2, C2D_Color32(255, 255, 255, 110));
    for (int k = 0; k < n_lanes; k++) {
        int i = lanes[k];
        float a, b;
        rt_lane_span(g, i, &a, &b);
        u32 col = rt_lane_color(theme, i);
        float x = (rt_x(a, 1) + rt_x(b, 1)) / 2, w = (b - a) * RT_HALF * 2 - 8;
        bool on = g->held[i] || g->lane_flash[i] > 0;
        float sink = on ? 1.5f : 0;
        fill_round_rect(x - w / 2, RT_HIT_Y - 11 + sink, w, 22 - sink, 8, 0.30f, with_alpha(col, on ? 255 : 110));
        fill_round_rect(x - w / 2 + 2, RT_HIT_Y - 9 + sink, w - 4, 18 - sink, 7, 0.31f, on ? lerp_color(col, white, 0.25f) : road);
        rt_glyph(g, i, x, RT_HIT_Y + sink * 0.5f, 0.32f, on ? white : col);
        // Acierto: aro que se abre
        if (g->hit_t[i] < 0.28f) {
            float p = g->hit_t[i] / 0.28f;
            bool perf = g->hit_kind[i] == RH_PERFECT;
            draw_ring(x, RT_HIT_Y, 12 + 26 * p, perf ? 3.0f : 1.8f, with_alpha(perf ? white : col, (u8)(230 * (1 - p))));
        }
    }

    // Notas, de lejos a cerca
    if (live) {
        for (int i = 0; i < RHYTHM_MAX_NOTES; i++) {
            const RhythmNote* n = &g->notes[i];
            if (!n->used) continue;
            float p = (n->t + g->cal - g->clock) / g->approach;
            if (p > 1.0f || p < -0.3f) continue;
            float d = 1.0f + (RT_FAR - 1.0f) * p, y = rt_y(d);
            if (y > SCREEN_TOP_H + 12) continue;
            float a, b;
            rt_lane_span(g, n->lane, &a, &b);
            float x = (rt_x(a, d) + rt_x(b, d)) / 2, w = ((b - a) * RT_HALF * 2 - 12) / d, h = 15 / d;
            float z = 0.40f + (1.0f - p) * 0.15f;
            u32 col = rt_lane_color(theme, n->lane);
            u8 al = p > 0.85f ? (u8)(255 * (1.0f - p) / 0.15f) : 255;   // aparecen de a poco
            if (n->judge == RH_MISS) { col = C2D_Color32(110, 110, 120, 255); al = 130; }
            fill_round_rect(x - w / 2, y - h / 2 + 2 / d, w, h, h * 0.45f, z, with_alpha(shade(col, 0.5f), al));
            fill_round_rect(x - w / 2, y - h / 2, w, h - 1, h * 0.45f, z + 0.002f, with_alpha(col, al));
            fill_round_rect(x - w * 0.36f, y - h * 0.28f, w * 0.72f, h * 0.26f, h * 0.12f, z + 0.004f, with_alpha(white, al / 2));
        }
    }

    rt_overlay(playback, g, mascot);
}

// ---------------------------------------------------------------------------
// Salto: el cubo corre y los obstáculos llegan con los golpes de la canción
// ---------------------------------------------------------------------------

#define JP_X 92.0f          // dónde corre el cubo
#define JP_GROUND 206.0f
#define JP_HEIGHT 60.0f     // altura del salto

void gfx_render_jump_top(const PlaybackViewModel* playback, const RhythmState* g, const MascotViewModel* mascot) {
    static const float speeds[CHART_LEVELS] = { 0.200f, 0.225f, 0.250f };   // px por ms
    const UITheme* theme = theme_get_current();
    begin_top(theme, playback);
    const u32 white = C2D_Color32(255, 255, 255, 255);
    bool live = g->phase == RH_COUNT || g->phase == RH_PLAY;
    float energy = mascot->energy > 1 ? 1 : mascot->energy;
    float now = g->clock - g->cal, speed = speeds[g->level];

    // Ciudad de fondo: los edificios son el visualizador
    const Spectrum* sp = fft_spectrum();
    for (int i = 0; i < FFT_LEVELS; i++) {
        float h = 12 + 92 * sp->slow[i], w = SCREEN_TOP_W / (float)FFT_LEVELS;
        C2D_DrawRectSolid(i * w, JP_GROUND - h, 0.15f, w - 2, h, with_alpha(viz_color(theme, i / (float)FFT_LEVELS), 46));
    }

    // Suelo: avanza con la canción
    u32 ground = lerp_color(theme->bg_top, C2D_Color32(8, 8, 16, 255), 0.82f);
    C2D_DrawRectSolid(0, JP_GROUND, 0.20f, SCREEN_TOP_W, SCREEN_TOP_H - JP_GROUND, ground);
    C2D_DrawRectSolid(0, JP_GROUND, 0.22f, SCREEN_TOP_W, 2 + 2 * energy, theme->accent);
    float off = fmodf(now * speed, 40.0f);
    if (off < 0) off += 40.0f;
    for (int i = 0; i <= 11; i++) {
        float x = i * 40.0f - off;
        fill_quad(x + 6, JP_GROUND + 6, x + 22, JP_GROUND + 6, x + 12, SCREEN_TOP_H, x - 4, SCREEN_TOP_H, 0.21f, C2D_Color32(255, 255, 255, 16));
    }

    // Obstáculos: cada uno cruza al cubo en la mitad del salto. Encima, una nota de premio
    const u32 noise = theme_get_current_id() == THEME_POCKET_LCD ? theme->text_primary : C2D_Color32(239, 68, 68, 255);
    if (live) {
        for (int i = 0; i < RHYTHM_MAX_NOTES; i++) {
            const RhythmNote* n = &g->notes[i];
            if (!n->used) continue;
            float x = JP_X + (n->t + g->jump_len / 2 - now) * speed;
            if (x < -20 || x > SCREEN_TOP_W + 20) continue;
            u32 col = n->judge == RH_MISS ? with_alpha(noise, 90) : noise;
            float y = JP_GROUND;
            if (n->lane < 2) {
                // Golpe grave: un bloque de ruido
                C2D_DrawRectSolid(x - 9, y - 21, 0.42f, 18, 21, col);
                C2D_DrawRectSolid(x - 5, y - 16, 0.43f, 10, 10, shade(col, 0.45f));
            } else {
                // Golpe agudo: una púa
                draw_tri_z(x, y - 25, x + 11, y, x - 11, y, 0.42f, col);
                draw_tri_z(x, y - 14, x + 5, y - 2, x - 5, y - 2, 0.43f, shade(col, 0.45f));
            }
            if (!n->judge) {
                fill_circle(x, y - JP_HEIGHT - 16, 0.40f, 10, with_alpha(theme->accent, 45));
                icon_note(x - 3, y - JP_HEIGHT - 12, 13, theme->accent);
            } else if (n->judge != RH_MISS && g->last_t < 0.3f && now - n->t < g->jump_len / 2 + 300) {
                float p = g->last_t / 0.3f;
                draw_ring(JP_X, y - JP_HEIGHT - 14, 8 + 22 * p, n->judge == RH_PERFECT ? 3.0f : 1.8f,
                          with_alpha(n->judge == RH_PERFECT ? white : theme->accent, (u8)(230 * (1 - p))));
            }
        }
    }

    // El cubo: estela en el aire, polvo al caer, y parpadea al chocar
    if (g->phase != RH_RESULT) {
        float h = rhythm_height(g) * JP_HEIGHT, base = JP_GROUND - h;
        fill_ellipse(JP_X, JP_GROUND + 5, 15 - h * 0.12f, 3, 0.45f, C2D_Color32(0, 0, 0, 90));
        if (h > 0)
            for (int k = 1; k <= 3; k++) {
                RhythmState past = { .air = true, .clock = g->clock - k * 28, .jump_at = g->jump_at, .jump_len = g->jump_len };
                float ph = rhythm_height(&past) * JP_HEIGHT;
                fill_circle(JP_X - k * 9, JP_GROUND - ph - 13, 0.46f, 9 - k * 2, with_alpha(theme->mascot_body, (u8)(120 - k * 32)));
            }
        if (g->land_t < 0.25f && h <= 0)
            for (int k = 0; k < 4; k++) {
                float p = g->land_t / 0.25f, dir = k < 2 ? -1 : 1;
                fill_circle(JP_X + dir * (12 + (k % 2) * 7 + 12 * p), JP_GROUND - 3 - 5 * p, 0.46f, 3.5f * (1 - p) + 0.5f,
                            with_alpha(theme->text_muted, (u8)(170 * (1 - p))));
            }
        bool hurt = g->phase == RH_PLAY && g->last == RH_MISS && g->last_t < 0.5f;
        if (!hurt || fmodf(g->last_t, 0.12f) < 0.07f) {
            MascotViewModel mv = { .state = MASCOT_AWAKE, .energy = h > 0 ? 0 : energy, .state_since = 0 };
            draw_mascot(JP_X, base, 0.56f, &mv, theme);
        }
    }

    rt_overlay(playback, g, mascot);
}

// ---------------------------------------------------------------------------
// Rompediscos
// ---------------------------------------------------------------------------

static u32 bk_row_color(const UITheme* th, int row) {
    if (theme_get_current_id() == THEME_POCKET_LCD) return lerp_color(th->text_primary, th->text_muted, row * 0.12f);
    return viz_color(th, 1.0f - row / (float)(BK_ROWS - 1));
}

static void bk_drop_icon(float x, float y, int kind, const UITheme* theme) {
    static const char* const mark[BK_DROP_KINDS] = { "", "x3", "", "" };
    const u32 white = C2D_Color32(255, 255, 255, 255);
    const u32 col[BK_DROP_KINDS] = { C2D_Color32(59, 130, 246, 255), C2D_Color32(16, 185, 129, 255),
                                     C2D_Color32(249, 115, 22, 255), C2D_Color32(236, 72, 153, 255) };
    fill_round_rect(x - 13, y - 7, 26, 14, 7, 0.60f, col[kind]);
    if (kind == BK_WIDE) {
        C2D_DrawRectSolid(x - 5, y - 1, 0.62f, 10, 2, white);
        draw_tri_z(x - 9, y, x - 4, y - 4, x - 4, y + 4, 0.62f, white);
        draw_tri_z(x + 9, y, x + 4, y - 4, x + 4, y + 4, 0.62f, white);
    } else if (kind == BK_FIRE) {
        draw_tri_z(x, y - 6, x + 4, y + 1, x - 4, y + 1, 0.62f, white);
        fill_circle(x, y + 1.5f, 0.62f, 3.6f, white);
    } else if (kind == BK_LIFE) {
        icon_heart(x, y, 10, white);
    } else draw_text_centered_z(x, y - 7, 0.62f, 0.38f, white, mark[kind]);
    (void)theme;
}

void gfx_render_breakout_top(const PlaybackViewModel* playback, const BreakoutState* g, float energy) {
    const UITheme* theme = theme_get_current();
    begin_top(theme, playback);
    const u32 white = C2D_Color32(255, 255, 255, 255);
    float t = anim_time();
    char buf[64];
    if (energy > 1) energy = 1;
    const Spectrum* sp = fft_spectrum();

    // Bloques: cada columna late con su parte del sonido
    for (int r = 0; r < BK_ROWS; r++) {
        u32 base = bk_row_color(theme, r);
        for (int c = 0; c < BK_COLS; c++) {
            if (!g->hp[r][c]) continue;
            float v = sp->level[c * (FFT_LEVELS - 1) / (BK_COLS - 1)], grow = 1.2f * v;
            float x = BK_X(c) - grow / 2, y = BK_Y(r) - grow / 2, w = BK_W + grow, h = BK_H + grow;
            u32 col = lerp_color(shade(base, 0.72f), base, v);
            if (g->beat_t > 0) col = lerp_color(col, white, 0.25f);
            if (g->hit_t[r][c] > 0) col = white;
            C2D_DrawRectSolid(x + 1, y, 0.40f, w - 2, h, col);
            C2D_DrawRectSolid(x, y + 1, 0.40f, w, h - 2, col);
            C2D_DrawRectSolid(x + 2, y + 1, 0.41f, w - 4, 2, with_alpha(white, 70));
            if (g->hp[r][c] > 1) {   // reforzado: aguanta dos golpes
                C2D_DrawRectSolid(x + 4, y + 4, 0.42f, w - 8, h - 7, with_alpha(C2D_Color32(0, 0, 0, 255), 80));
                C2D_DrawRectSolid(x + 7, y + 6, 0.43f, w - 14, h - 11, with_alpha(white, 150));
            }
        }
    }

    for (int i = 0; i < BK_PARTS; i++) {
        const BreakoutPart* p = &g->parts[i];
        if (p->life <= 0) continue;
        C2D_DrawRectSolid(p->x - 2, p->y - 1.5f, 0.55f, 4, 3, with_alpha(bk_row_color(theme, p->row), (u8)(255 * fminf(p->life / 0.4f, 1))));
    }
    for (int i = 0; i < BK_DROPS; i++) if (g->drops[i].alive) bk_drop_icon(g->drops[i].x, g->drops[i].y, g->drops[i].kind, theme);

    // Discos: vinilos que giran
    bool fire = g->fire_t > 0 && (g->fire_t > 1.5f || fmodf(t, 0.2f) < 0.1f);
    for (int i = 0; i < BK_BALLS; i++) {
        const BreakoutBall* b = &g->balls[i];
        if (!b->alive || g->phase == BK_OVER) continue;
        if (g->phase == BK_PLAYING)
            for (int k = 1; k <= 3; k++)
                fill_circle(b->x - b->vx * k * 0.014f, b->y - b->vy * k * 0.014f, 0.50f, BK_BALL_R - k * 0.8f,
                            with_alpha(fire ? C2D_Color32(249, 115, 22, 255) : theme->accent, (u8)(110 - k * 28)));
        fill_circle(b->x, b->y, 0.56f, BK_BALL_R + 1, fire ? C2D_Color32(249, 115, 22, 255) : theme->text_primary);
        fill_circle(b->x, b->y, 0.57f, BK_BALL_R - 1.5f, theme->accent);
        fill_circle(b->x + 2.2f * cosf(t * 14), b->y + 2.2f * sinf(t * 14), 0.58f, 1, white);
    }

    // Barra
    float bx = g->px - g->width / 2;
    fill_round_rect(bx - 1.5f, BK_PADDLE_Y - 1.5f, g->width + 3, 11, 5.5f, 0.52f, with_alpha(theme->accent, (u8)(70 + 120 * energy)));
    fill_round_rect(bx, BK_PADDLE_Y, g->width, 8, 4, 0.54f, theme->accent);
    C2D_DrawRectSolid(bx + 5, BK_PADDLE_Y + 1.5f, 0.55f, g->width - 10, 1.5f, with_alpha(white, 120));

    if (g->bonus_t > 0) {
        float p = 1 - g->bonus_t / 0.6f;
        draw_text_centered_z(g->bonus_x, g->bonus_y - 8 - 14 * p, 0.70f, 0.42f, with_alpha(C2D_Color32(255, 214, 60, 255), (u8)(255 * (1 - p))),
                             "¡Al ritmo! x2");
    }

    // Marcador
    snprintf(buf, sizeof(buf), "%d", g->score);
    draw_text_z(10, 26, 0.7f, 0.6f, theme->text_primary, buf);
    for (int i = 0; i < g->lives; i++) icon_heart(100 + i * 14, 37, 11, C2D_Color32(239, 68, 68, 255));
    snprintf(buf, sizeof(buf), L("Nivel %d"), g->stage);
    draw_text_centered_z(214, 29, 0.7f, 0.42f, theme->text_secondary, buf);
    snprintf(buf, sizeof(buf), L("Récord %d"), g->best);
    draw_text_z(SCREEN_TOP_W - 10 - text_width(buf, 0.42f), 29, 0.7f, 0.42f, theme->text_secondary, buf);

    if (g->phase == BK_READY) {
        draw_text_centered_z(200, 168, 0.85f, 0.46f, theme->text_primary, "X: lanzar el disco");
        draw_text_centered_z(200, 186, 0.85f, 0.36f, theme->text_muted, "Analógico: mover - romper al ritmo vale doble");
    } else if (g->phase == BK_OVER) {
        fill_round_rect(100, 74, 200, 100, 10, 0.93f, with_alpha(theme->panel_bg, 240));
        draw_text_centered_z(200, 80, 0.95f, 0.6f, theme->text_primary, "Fin de la partida");
        snprintf(buf, sizeof(buf), L("Puntos %d"), g->score);
        draw_text_centered_z(200, 108, 0.95f, 0.5f, theme->accent, buf);
        draw_text_centered_z(200, 130, 0.95f, 0.4f, g->new_best ? theme->accent : theme->text_secondary,
                             g->new_best ? "Nuevo récord" : "Sigue intentando");
        draw_text_centered_z(200, 152, 0.95f, 0.36f, theme->text_muted, "X para jugar otra vez");
    }
}

// ---------------------------------------------------------------------------
// Menú principal
// ---------------------------------------------------------------------------

static const char* mascot_caption(MascotState st) {
    switch (st) {
        case MASCOT_SLEEP:  return "Zzz... toca algo para despertarlo";
        case MASCOT_CLOUD:  return "Streaming desde SoundCloud";
        case MASCOT_LOCAL:  return "Música de tu tarjeta SD";
        case MASCOT_SERVER: return "Tu propio servidor de música";
        case MASCOT_BANDCAMP: return "Bandcamp llega pronto";
        case MASCOT_SEARCH: return "Buscando...";
        case MASCOT_LOADING: return "Cargando la canción...";
        case MASCOT_DANCE:  return "¡Qué temazo!";
        default:            return "Elige qué quieres escuchar";
    }
}

void gfx_render_menu_top(const PlaybackViewModel* playback, const MascotViewModel* mascot) {
    const UITheme* theme = theme_get_current();
    begin_top(theme, playback);

    // Cubo grande en el centro
    draw_mascot(200, 196, 2.2f, mascot, theme);

    draw_text_centered(SCREEN_TOP_W / 2.0f, 218, 0.45f, theme->text_secondary, mascot_caption(mascot->state));
}

void gfx_render_menu_bottom(const MenuViewModel* menu, bool touch_down, int touch_x, int touch_y) {
    const UITheme* theme = theme_get_current();
    C2D_TargetClear(s_gfx.bottomTarget, theme->bg_bottom);
    C2D_SceneBegin(s_gfx.bottomTarget);

    draw_text_centered(SCREEN_BOT_W / 2.0f, 9, 0.45f, theme->text_secondary, "¿Qué quieres escuchar?");

    static const char* const titles[MENU_ITEMS] = { "SoundCloud", "Local", "Servidor", "Bandcamp" };
    for (int i = 0; i < MENU_ITEMS; i++) {
        float x = MENU_CARD_X(i), y = MENU_CARD_Y(i);
        bool focused = (i == menu->cursor);
        bool pressed = touch_down && touch_x >= x && touch_x <= x + MENU_CARD_W && touch_y >= y &&
                       touch_y <= y + MENU_CARD_H;
        bool soon = false;

        if (focused) fill_round_rect(x - 2, y - 2, MENU_CARD_W + 4, MENU_CARD_H + 4, 10, 0.48f, theme->accent);
        fill_round_rect(x, y, MENU_CARD_W, MENU_CARD_H, 8, 0.5f, pressed ? theme->control_btn_bg : theme->panel_bg);

        // Ícono en un círculo de color arriba a la izquierda, título y una línea abajo
        float icx = x + 26, icy = y + 26;
        u32 white = C2D_Color32(255, 255, 255, 255);
        if (i == 0) {
            fill_circle(icx, icy, 0.55f, 18, C2D_Color32(255, 119, 0, 255));
            icon_cloud(icx - 1, icy + 1, 23, white);
        } else if (i == 1) {
            fill_circle(icx, icy, 0.55f, 18, theme->accent);
            icon_sdcard(icx, icy, 21, white, theme->accent);
        } else if (i == 2) {
            fill_circle(icx, icy, 0.55f, 18, C2D_Color32(52, 152, 219, 255));
            icon_server(icx, icy, 20, white);
        } else {
            fill_circle(icx, icy, 0.55f, 18, soon ? theme->control_btn_bg : C2D_Color32(98, 154, 169, 255));
            icon_bandcamp(icx, icy, 20, soon ? theme->text_muted : white);
        }
        draw_text(x + 50, y + 16, 0.55f, soon ? theme->text_muted : theme->text_primary, titles[i]);

        const char* sub = i == 0 ? "Streaming en línea"
                        : i == 1 ? "Tu música de la SD"
                        : i == 2 ? (menu->server[0] ? menu->server : "Navidrome / Subsonic")
                        : "Escucha y descubre";
        draw_text_fit(x + 10, y + 54, 0.38f, theme->text_muted, sub, MENU_CARD_W - 20);
        if (i == 2 && !menu->server[0])
            draw_text_fit(x + 10, y + 67, 0.34f, theme->text_muted, "Conéctalo desde Share", MENU_CARD_W - 20);
    }

    // Tema: mismo botón y lugar que en el reproductor
    bool theme_active = touch_down && touch_x >= THEME_BTN_X - 2 && touch_x <= THEME_BTN_X + BAR_BTN_W + 2 &&
                        touch_y >= 210 && touch_y <= 238;
    u32 theme_bg = theme_active ? theme->accent_active : theme->control_btn_bg;
    fill_round_rect(THEME_BTN_X, 212, BAR_BTN_W, 24, 7, 0.5f, theme_bg);
    icon_palette(THEME_BTN_X + BAR_BTN_W / 2.0f, 224, 20, theme_bg);

    draw_cfg_button(CFG_MENU_BTN_X, touch_down, touch_x, touch_y, theme);

    // Sonando ahora: toca para volver a esa lista
    bool np_active = touch_down && menu->has_track && touch_x >= NOWPLAY_X && touch_x <= SCREEN_BOT_W - 10 &&
                     touch_y >= 210 && touch_y <= 238;
    fill_round_rect(NOWPLAY_X, 212, SCREEN_BOT_W - 10 - NOWPLAY_X, 24, 12, 0.5f,
                    np_active ? theme->accent_active : theme->panel_bg);
    if (menu->has_track) {
        u32 ic = theme->accent;
        if (menu->is_playing) icon_pause(NOWPLAY_X + 15, 224, 10, ic);
        else icon_play(NOWPLAY_X + 15, 224, 10, ic);
        draw_text_fit(NOWPLAY_X + 28, 217, 0.40f, theme->text_primary, menu->now_playing,
                      SCREEN_BOT_W - 10 - NOWPLAY_X - 38);
    } else {
        draw_text(NOWPLAY_X + 14, 217, 0.40f, theme->text_muted, "Nada sonando");
    }
}

// ---------------------------------------------------------------------------
// Configuración
// ---------------------------------------------------------------------------

#define SET_ROW_X 14
#define SET_ROW_W (SCREEN_BOT_W - 28)
static const float s_set_row_y[] = { 32, 61, 90, 134, 197, 32, 73, 114, 143, 184, 32, 66, 112, 158, 32, 122, 32, 90 };
static const float s_set_row_h[] = { 26, 26, 40, 59, 22, 38, 38, 26, 38, 38, 28, 40, 40, 28, 84, 62, 50, 50 };
static int s_set_page = 0;   // página dibujada (los toques se resuelven contra ella)
// Pestañas de la cabecera, entre el título y la X
#ifdef SOUND3DS_DEV
static const float s_set_tab_x[SETTINGS_PAGES] = { 40, 85, 156, 205, 242 };   // sin el título, para que quepa Dev
static const float s_set_tab_w[SETTINGS_PAGES] = { 42, 68, 46, 34, 32 };
#else
static const float s_set_tab_x[SETTINGS_PAGES] = { 84, 128, 198, 246 };
static const float s_set_tab_w[SETTINGS_PAGES] = { 42, 68, 46, 34 };
#endif
#define SET_TAB_Y 7
#define SET_TAB_H 20

int gfx_settings_tab_at(int x, int y) {
    for (int i = 0; i < SETTINGS_PAGES; i++)
        if (x >= s_set_tab_x[i] - 2 && x <= s_set_tab_x[i] + s_set_tab_w[i] + 2 && y <= SET_TAB_Y + SET_TAB_H + 4) return i;
    return -1;
}
#define SET_ACCOUNT_LINES 3
#define SET_DISCONNECT_W 96
// Opciones lado a lado: idioma (2, a la derecha de la fila) y L/R (3, bajo el título)
#define SET_LANG_W 74
#define SET_LID_Y_OFF 20
#define SET_LID_H 18

static void set_option_rect(int row, int k, float* x, float* y, float* w, float* h) {
    if (row == SETTINGS_ROW_LANG) {
        *w = SET_LANG_W;
        *h = 20;
        *x = SET_ROW_X + SET_ROW_W - 8 - (2 - k) * (SET_LANG_W + 4) + 4;
        *y = s_set_row_y[row] + 4;
    } else if (row == SETTINGS_ROW_SLEEP || row == SETTINGS_ROW_EQ || row == SETTINGS_ROW_VIZ) {
        float bw = (SET_ROW_W - 24 - (SLEEP_OPTS - 1) * 4) / (float)SLEEP_OPTS;   // seis las dos filas
        *w = bw;
        *h = 16;
        *x = SET_ROW_X + 12 + k * (bw + 4);
        *y = s_set_row_y[row] + 19;
    } else if (row == SETTINGS_ROW_RHLEVEL) {
        *w = (SET_ROW_W - 24 - 2 * 6) / 3.0f;
        *h = 18;
        *x = SET_ROW_X + 12 + k * (*w + 6);
        *y = s_set_row_y[row] + 20;
    } else if (row == SETTINGS_ROW_GAME) {
        *w = (SET_ROW_W - 24 - 6) / 2.0f;
        *h = 18;
        *x = SET_ROW_X + 12 + (k % 2) * (*w + 6);
        *y = s_set_row_y[row] + 20 + (k / 2) * 23;
    } else if (row == SETTINGS_ROW_LOCALTOP) {
        *w = (SET_ROW_W - 24 - 6) / 2.0f;
        *h = 16;
        *x = SET_ROW_X + 12 + k * (*w + 6);
        *y = s_set_row_y[row] + 20;
    } else {
        float bw = (SET_ROW_W - 24 - 3 * 6) / 4.0f;
        *w = bw;
        *h = SET_LID_H;
        *x = SET_ROW_X + 12 + k * (bw + 6);
        *y = s_set_row_y[row] + SET_LID_Y_OFF;
    }
}

int gfx_settings_row_at(int x, int y) {
    for (int i = SETTINGS_PAGE_FIRST(s_set_page); i <= SETTINGS_PAGE_LAST(s_set_page); i++)
        if (x >= SET_ROW_X && x <= SET_ROW_X + SET_ROW_W && y >= s_set_row_y[i] && y <= s_set_row_y[i] + s_set_row_h[i])
            return i;
    return -1;
}

int gfx_settings_option_at(int row, int x, int y) {
    if (row == SETTINGS_ROW_ACCOUNT) {
        int line = (int)((y - s_set_row_y[row]) / (s_set_row_h[row] / SET_ACCOUNT_LINES));
        return line < 0 ? 0 : (line >= SET_ACCOUNT_LINES ? SET_ACCOUNT_LINES - 1 : line);
    }
    int n = row == SETTINGS_ROW_LANG ? 2 : row == SETTINGS_ROW_LID ? 4 : row == SETTINGS_ROW_SLEEP ? SLEEP_OPTS
          : row == SETTINGS_ROW_EQ ? FX_EQ_COUNT : row == SETTINGS_ROW_VIZ ? VIZ_COUNT
          : row == SETTINGS_ROW_LOCALTOP ? 2 : row == SETTINGS_ROW_GAME ? GAME_COUNT : row == SETTINGS_ROW_RHLEVEL ? 3 : 0;
    for (int k = 0; k < n; k++) {
        float bx, by, bw, bh;
        set_option_rect(row, k, &bx, &by, &bw, &bh);
        if (x >= bx - 2 && x <= bx + bw + 2 && y >= by - 4 && y <= by + bh + 4) return k;
    }
    return -1;
}

// Interruptor tipo píldora (encendido a la derecha)
static void draw_switch(float x, float y, bool on, const UITheme* theme) {
    fill_round_rect(x, y, 44, 22, 11, 0.55f, on ? theme->accent : theme->control_btn_bg);
    fill_circle(on ? x + 33 : x + 11, y + 11, 0.6f, 8.5f, C2D_Color32(255, 255, 255, 255));
}

static void draw_option(int row, int k, bool sel, const char* label, const UITheme* theme) {
    float bx, by, bw, bh;
    set_option_rect(row, k, &bx, &by, &bw, &bh);
    fill_round_rect(bx, by, bw, bh, 7, 0.55f, sel ? theme->accent : theme->control_btn_bg);
    draw_text_centered_z(bx + bw / 2, by + (bh - 13) / 2, 0.6f, 0.42f,
                         sel ? C2D_Color32(255, 255, 255, 255) : theme->text_secondary, label);
}

void gfx_render_settings_bottom(const SettingsViewModel* st, bool touch_down, int touch_x, int touch_y) {
    const UITheme* theme = theme_get_current();
    C2D_TargetClear(s_gfx.bottomTarget, theme->bg_bottom);
    C2D_SceneBegin(s_gfx.bottomTarget);

    icon_gear(24, 17, 20, theme->accent, theme->bg_bottom);
#ifndef SOUND3DS_DEV
    draw_text(40, 9, 0.50f, theme->text_primary, "Config");
#endif
    // Cerrar (también con B)
    bool close_active = touch_down && touch_x >= SETTINGS_CLOSE_X && touch_x <= SETTINGS_CLOSE_X + SETTINGS_CLOSE_W &&
                        touch_y <= 32;
    fill_circle(SETTINGS_CLOSE_X + SETTINGS_CLOSE_W / 2.0f, 17, 0.55f, 11,
                close_active ? theme->accent_active : theme->control_btn_bg);
    float xc = SETTINGS_CLOSE_X + SETTINGS_CLOSE_W / 2.0f;
    C2D_DrawLine(xc - 5, 12, theme->control_icon, xc + 5, 22, theme->control_icon, 2.2f, 0.6f);
    C2D_DrawLine(xc - 5, 22, theme->control_icon, xc + 5, 12, theme->control_icon, 2.2f, 0.6f);

    // Pestañas (también con L/R)
    s_set_page = SETTINGS_PAGE_OF(st->cursor);
    static const char* const tabs[] = { "General", "Reproducción", "Pantalla", "Juegos", "Dev" };
    for (int i = 0; i < SETTINGS_PAGES; i++) {
        bool on = i == s_set_page;
        fill_round_rect(s_set_tab_x[i], SET_TAB_Y, s_set_tab_w[i], SET_TAB_H, 8, 0.55f,
                        on ? theme->accent : theme->control_btn_bg);
        draw_text_centered_z(s_set_tab_x[i] + s_set_tab_w[i] / 2, SET_TAB_Y + 4, 0.6f, 0.34f,
                             on ? C2D_Color32(255, 255, 255, 255) : theme->text_secondary, tabs[i]);
    }

    int pressed = touch_down ? gfx_settings_row_at(touch_x, touch_y) : -1;
    for (int i = SETTINGS_PAGE_FIRST(s_set_page); i <= SETTINGS_PAGE_LAST(s_set_page); i++) {
        float y = s_set_row_y[i], h = s_set_row_h[i];
        bool focused = st->cursor == i;
        if (focused) fill_round_rect(SET_ROW_X - 2, y - 2, SET_ROW_W + 4, h + 4, 9, 0.48f, theme->accent);
        fill_round_rect(SET_ROW_X, y, SET_ROW_W, h, 7, 0.5f, pressed == i ? theme->control_btn_bg : theme->panel_bg);
    }

#ifdef SOUND3DS_DEV
    if (s_set_page == 4) {
        float y = s_set_row_y[SETTINGS_ROW_DEVSEND];
        draw_text(SET_ROW_X + 12, y + 7, 0.45f, theme->text_primary, "Enviar registros al PC");
        draw_text_fit(SET_ROW_X + 12, y + 28, 0.38f, theme->accent, dev_send_status(), SET_ROW_W - 24);
        y = s_set_row_y[SETTINGS_ROW_DEVINDEX];
        draw_text(SET_ROW_X + 12, y + 7, 0.45f, theme->text_primary, "Leer la biblioteca desde cero");
        draw_text_fit(SET_ROW_X + 12, y + 28, 0.38f, st->dev_reindex ? theme->accent : theme->text_muted,
                      st->dev_reindex ? "Listo: cierra la app con START y ábrela" : "Repite la primera vez; no toca tu música", SET_ROW_W - 24);
        char info[64];
        snprintf(info, sizeof(info), "Versión de prueba %s", dev_name());
        draw_text_centered(SCREEN_BOT_W / 2.0f, 156, 0.38f, theme->text_secondary, info);
        draw_text_centered(SCREEN_BOT_W / 2.0f, 224, 0.34f, theme->text_muted,
                           "Toca una opción o usa la cruceta y A - L/R: página - B: volver");
        return;
    }
#endif

    if (s_set_page == 3) {
        float gy = s_set_row_y[SETTINGS_ROW_GAME];
        char info[96];
        draw_text(SET_ROW_X + 12, gy + 3, 0.45f, theme->text_primary, "Juego del botón del mando");
        draw_option(SETTINGS_ROW_GAME, 0, st->game == GAME_CUBE, "Cubo vs. Ruido", theme);
        draw_option(SETTINGS_ROW_GAME, 1, st->game == GAME_RHYTHM, "Ritmo", theme);
        draw_option(SETTINGS_ROW_GAME, 2, st->game == GAME_JUMP, "Salto", theme);
        draw_option(SETTINGS_ROW_GAME, 3, st->game == GAME_BREAKOUT, "Rompediscos", theme);
        if (st->game == GAME_RHYTHM) snprintf(info, sizeof(info), "%s", L("Toca las notas de la canción que suena"));
        else if (st->game == GAME_JUMP) snprintf(info, sizeof(info), "%s", L("Salta los obstáculos al ritmo de la canción"));
        else if (st->game == GAME_BREAKOUT) snprintf(info, sizeof(info), L("Rompe los bloques con el analógico - Récord %d"), st->breakout_best);
        else snprintf(info, sizeof(info), L("Esquiva el ruido con el analógico - Récord %d"), st->cube_best);
        draw_text_fit(SET_ROW_X + 12, gy + 67, 0.34f, theme->text_muted, info, SET_ROW_W - 24);

        float dy = s_set_row_y[SETTINGS_ROW_RHLEVEL];
        draw_text(SET_ROW_X + 12, dy + 3, 0.45f, theme->text_primary, "Dificultad de Ritmo y Salto");
        for (int k = 0; k < CHART_LEVELS; k++) draw_option(SETTINGS_ROW_RHLEVEL, k, st->rh_level == k, s_level_names[k], theme);
        static const char* const how[CHART_LEVELS] = { "2 carriles: cruceta, y cualquiera de A B X Y",
                                                       "4 carriles: izquierda, arriba, X y A",
                                                       "4 carriles, más notas y dobles" };
        static const char* const how_jump[CHART_LEVELS] = { "Un botón (A), saltos separados", "Un botón (A), más obstáculos",
                                                            "Un botón (A), obstáculos seguidos" };
        draw_text_fit(SET_ROW_X + 12, dy + 45, 0.34f, theme->text_muted,
                      st->game == GAME_JUMP ? how_jump[st->rh_level] : how[st->rh_level], SET_ROW_W - 24);
        if (st->rh_records > 0) {
            snprintf(info, sizeof(info), L("Récords guardados: %d"), st->rh_records);
            draw_text_centered(SCREEN_BOT_W / 2.0f, 196, 0.38f, theme->text_secondary, info);
        }
        draw_text_centered(SCREEN_BOT_W / 2.0f, 224, 0.34f, theme->text_muted,
                           "Toca una opción o usa la cruceta y A - L/R: página - B: volver");
        return;
    }

    if (s_set_page == 2) {
        float ty = s_set_row_y[SETTINGS_ROW_THEME];
        icon_palette(SET_ROW_X + 20, ty + 14, 16, theme->panel_bg);
        draw_text(SET_ROW_X + 34, ty + 7, 0.45f, theme->text_primary, "Tema");
        float tw = text_width(theme->name, 0.40f);
        draw_text(SET_ROW_X + SET_ROW_W - 26 - tw, ty + 8, 0.40f, theme->accent, theme->name);
        icon_chevron(SET_ROW_X + SET_ROW_W - 14, ty + 14, 11, true, theme->text_muted);

        // Diseño del visualizador: arriba se ve en vivo mientras se elige
        float vy = s_set_row_y[SETTINGS_ROW_VIZ];
        draw_text(SET_ROW_X + 12, vy + 3, 0.45f, theme->text_primary, "Visualizador");
        static const char* const viz_lbl[VIZ_COUNT] = { "Tema", "Barras", "Espejo", "Onda", "Neón", "Jardín" };
        const char* vh = L(theme->is_segmented ? "Este tema usa su visor LED" : st->viz == VIZ_THEME ? "El propio de cada tema"
                                                                                             : "El mismo en todos los temas");
        draw_text(SET_ROW_X + SET_ROW_W - 10 - text_width(vh, 0.34f), vy + 5, 0.34f, theme->text_muted, vh);
        for (int k = 0; k < VIZ_COUNT; k++) draw_option(SETTINGS_ROW_VIZ, k, st->viz == k, viz_lbl[k], theme);

        float oy = s_set_row_y[SETTINGS_ROW_LOCALTOP];
        draw_text(SET_ROW_X + 12, oy + 3, 0.45f, theme->text_primary, "Arriba en Local");
        const char* oh = L("También con el analógico hacia abajo");
        draw_text(SET_ROW_X + SET_ROW_W - 10 - text_width(oh, 0.34f), oy + 5, 0.34f, theme->text_muted, oh);
        draw_option(SETTINGS_ROW_LOCALTOP, 0, !st->local_viz, "Carátulas", theme);
        draw_option(SETTINGS_ROW_LOCALTOP, 1, st->local_viz, "Visualizador", theme);

        float wy = s_set_row_y[SETTINGS_ROW_WELCOME];
        draw_text(SET_ROW_X + 12, wy + 7, 0.45f, theme->text_primary, "Ver la bienvenida otra vez");
        icon_chevron(SET_ROW_X + SET_ROW_W - 14, wy + 14, 11, true, theme->text_muted);
        draw_text_centered(SCREEN_BOT_W / 2.0f, 224, 0.34f, theme->text_muted,
                           "Toca una opción o usa la cruceta y A - L/R: página - B: volver");
        return;
    }

    if (s_set_page == 1) {
        // Temporizador para dormir: se apaga solo al cumplirse (no se guarda entre sesiones)
        float sy = s_set_row_y[SETTINGS_ROW_SLEEP];
        draw_text(SET_ROW_X + 12, sy + 3, 0.45f, theme->text_primary, "Temporizador para dormir");
        char left[48];
        if (st->sleep_opt == SLEEP_OPT_END) snprintf(left, sizeof(left), "%s", L("Al terminar la canción"));
        else if (st->sleep_opt > 0) snprintf(left, sizeof(left), L("Quedan %d:%02d"), st->sleep_left_s / 60, st->sleep_left_s % 60);
        else snprintf(left, sizeof(left), "%s", L("Pausa la música sola"));
        float lw = text_width(left, 0.34f);
        draw_text(SET_ROW_X + SET_ROW_W - 10 - lw, sy + 5, 0.34f, st->sleep_opt ? theme->accent : theme->text_muted, left);
        static const char* const sleep_lbl[SLEEP_OPTS] = { "No", "15 min", "30 min", "60 min", "90 min", "Fin" };
        for (int k = 0; k < SLEEP_OPTS; k++) draw_option(SETTINGS_ROW_SLEEP, k, st->sleep_opt == k, sleep_lbl[k], theme);

        // Ecualizador
        float ey = s_set_row_y[SETTINGS_ROW_EQ];
        draw_text(SET_ROW_X + 12, ey + 3, 0.45f, theme->text_primary, "Ecualizador");
        static const char* const eq_lbl[FX_EQ_COUNT] = { "No", "Graves", "Agudos", "Voz", "Rock", "Parlante" };
        static const char* const eq_hint[FX_EQ_COUNT] = { "Sonido original", "Más golpe abajo", "Más brillo",
                                                          "Voces más claras", "Graves y brillo", "Más fuerte sin audífonos" };
        int eq = st->eq >= 0 && st->eq < FX_EQ_COUNT ? st->eq : 0;
        float ew = text_width(L(eq_hint[eq]), 0.34f);
        draw_text(SET_ROW_X + SET_ROW_W - 10 - ew, ey + 5, 0.34f, eq ? theme->accent : theme->text_muted, eq_hint[eq]);
        for (int k = 0; k < FX_EQ_COUNT; k++) draw_option(SETTINGS_ROW_EQ, k, eq == k, eq_lbl[k], theme);

        // Volumen normalizado, con lo que ajusta a la canción que suena
        float ny = s_set_row_y[SETTINGS_ROW_NORM];
        draw_text(SET_ROW_X + 12, ny + 7, 0.45f, theme->text_primary, "Volumen parejo entre canciones");
        draw_switch(SET_ROW_X + SET_ROW_W - 54, ny + 2, st->norm, theme);
        if (st->norm) {
            char db[16];
            snprintf(db, sizeof(db), "%+.1f dB", (double)st->norm_db);
            draw_text(SET_ROW_X + SET_ROW_W - 62 - text_width(db, 0.34f), ny + 9, 0.34f, theme->accent, db);
        }

        // Segundo plano: lanza el módulo que sigue tocando sobre otros juegos
        float by = s_set_row_y[SETTINGS_ROW_BG];
        draw_text(SET_ROW_X + 12, by + 3, 0.45f, st->bg_available ? theme->text_primary : theme->text_muted,
                  "Segundo plano (beta)");
        const char* state = !st->bg_available ? "No incluido" : st->bg_running ? "Detener" : "Iniciar";
        float sw = text_width(L(state), 0.40f) + 18;
        fill_round_rect(SET_ROW_X + SET_ROW_W - 10 - sw, by + 3, sw, 16, 6, 0.55f,
                        st->bg_running ? theme->accent : theme->control_btn_bg);
        draw_text_centered_z(SET_ROW_X + SET_ROW_W - 10 - sw / 2, by + 4, 0.6f, 0.40f,
                             st->bg_running ? C2D_Color32(255, 255, 255, 255) : theme->text_secondary, state);
        draw_text_fit(SET_ROW_X + 12, by + 23, 0.34f, theme->text_muted,
                      "SELECT + A: pausa - X: siguiente - Y: anterior - B: salir", SET_ROW_W - 24);

        // Lo convertido: verlo o borrarlo
        float my = s_set_row_y[SETTINGS_ROW_BGMUSIC];
        draw_text(SET_ROW_X + 12, my + 3, 0.45f, theme->text_primary, "Música de segundo plano");
        icon_playlist(SET_ROW_X + SET_ROW_W - 20, my + 12, 12, theme->accent);
        char info[96];
        if (st->bg_songs > 0)
            snprintf(info, sizeof(info), L("%d canciones listas, ocupan %d MB"), st->bg_songs, st->bg_mb);
        else snprintf(info, sizeof(info), "%s", L("Elige un álbum en Local y pulsa Y"));
        draw_text_fit(SET_ROW_X + 12, my + 23, 0.34f, theme->text_muted, info, SET_ROW_W - 24);
        draw_text_centered(SCREEN_BOT_W / 2.0f, 224, 0.34f, theme->text_muted,
                           "Toca una opción o usa la cruceta y A - L/R: página - B: volver");
        return;
    }

    // Idioma: dos opciones a la derecha
    draw_text(SET_ROW_X + 12, s_set_row_y[SETTINGS_ROW_LANG] + 7, 0.45f, theme->text_primary, "Idioma");
    draw_option(SETTINGS_ROW_LANG, 0, !st->lang_en, "Español", theme);
    draw_option(SETTINGS_ROW_LANG, 1, st->lang_en, "English", theme);

    // LED RGB
    float ly = s_set_row_y[SETTINGS_ROW_LED];
    draw_text(SET_ROW_X + 12, ly + 7, 0.45f, theme->text_primary, "LED RGB al reproducir");
    draw_switch(SET_ROW_X + SET_ROW_W - 54, ly + 3, st->led_rgb, theme);
    // muestra de colores del arcoíris junto al interruptor
    static const u32 dots[6] = { 0xFF4040FF, 0xFF40C0FF, 0xFF40FF40, 0xFFFFFF40, 0xFFFF4040, 0xFFFF40FF };
    for (int k = 0; k < 6; k++)
        fill_circle(SET_ROW_X + SET_ROW_W - 104 + k * 7, ly + 14, 0.6f, 2.6f, st->led_rgb ? dots[k] : theme->text_muted);

    // L/R con la tapa cerrada: toque / mantener / no
    float cy = s_set_row_y[SETTINGS_ROW_LID];
    draw_text(SET_ROW_X + 12, cy + 3, 0.45f, theme->text_primary, "L/R con la tapa cerrada");
    static const char* const lid_hint[4] = { "1 toque: pausa - 2: cambiar", "Mantén 1 s - L+R: pausa",
                                             "Usa los audífonos", "Como Toque + mantén: buscar" };
    const char* hint = L(lid_hint[st->lid_keys < 0 || st->lid_keys > 3 ? 0 : st->lid_keys]);
    float hw = text_width(hint, 0.34f);
    draw_text(SET_ROW_X + SET_ROW_W - 10 - hw, cy + 5, 0.34f, theme->text_muted, hint);
    draw_option(SETTINGS_ROW_LID, 0, st->lid_keys == 0, "Toque", theme);
    draw_option(SETTINGS_ROW_LID, 1, st->lid_keys == 1, "Mantener", theme);
    draw_option(SETTINGS_ROW_LID, 2, st->lid_keys == 3, "Buscar", theme);
    draw_option(SETTINGS_ROW_LID, 3, st->lid_keys == 2, "Apagados", theme);

    // Conexiones: SoundCloud, el servidor propio y Bandcamp, cada una con Desconectar
    float ay = s_set_row_y[SETTINGS_ROW_ACCOUNT];
    const float bw = 84;
    float bx = SET_ROW_X + SET_ROW_W - bw - 6;
    for (int k = 0; k < SET_ACCOUNT_LINES; k++) {
        float ly = ay + 2 + k * 19, mid = ly + 9;
        const char* who = k == 0 ? st->account : k == 1 ? st->server : st->bandcamp;
        bool on = who[0] != 0;
        if (k == 0) icon_cloud(SET_ROW_X + 15, mid + 1, 15, C2D_Color32(255, 119, 0, 255));
        else if (k == 1) icon_server(SET_ROW_X + 15, mid, 13, C2D_Color32(52, 152, 219, 255));
        else icon_bandcamp(SET_ROW_X + 15, mid, 13, C2D_Color32(98, 154, 169, 255));
        if (on) {
            draw_text_fit(SET_ROW_X + 28, ly + 2, 0.42f, theme->text_primary, who, SET_ROW_W - bw - 44);
            fill_round_rect(bx, ly + 1, bw, 16, 6, 0.55f, theme->control_btn_bg);
            draw_text_centered_z(bx + bw / 2.0f, ly + 2, 0.6f, 0.36f, C2D_Color32(239, 68, 68, 255), "Desconectar");
        } else if (k == 0 && st->account_expired) {
            draw_text_fit(SET_ROW_X + 28, ly + 3, 0.36f, C2D_Color32(255, 170, 60, 255),
                          "Venció: reconéctala desde Sound3DS Share", SET_ROW_W - 40);
        } else {
            draw_text_fit(SET_ROW_X + 28, ly + 3, 0.36f, theme->text_muted,
                          k == 0 ? "SoundCloud: conéctala desde Sound3DS Share"
                          : k == 1 ? "Servidor: conéctalo desde Sound3DS Share" : "Bandcamp: conéctalo desde Sound3DS Share",
                          SET_ROW_W - 40);
        }
    }

    // Recibir desde el PC (canciones o la cuenta, con un QR de Sound3DS Share)
    float ry = s_set_row_y[SETTINGS_ROW_RECEIVE];
    icon_qr(SET_ROW_X + 18, ry + 12, 14, theme->accent, theme->panel_bg);
    draw_text(SET_ROW_X + 32, ry + 4, 0.48f, theme->text_primary, "Recibir desde el PC");
    icon_chevron(SET_ROW_X + SET_ROW_W - 14, ry + 12, 11, true, theme->text_muted);

    draw_text_centered(SCREEN_BOT_W / 2.0f, 224, 0.34f, theme->text_muted,
                       "Toca una opción o usa la cruceta y A - L/R: página - B: volver");
}

// ---------------------------------------------------------------------------
// Selector de temas
// ---------------------------------------------------------------------------

#define TP_W 72
#define TP_H 84
#define TP_GAP 4
#define TP_X0 ((SCREEN_BOT_W - THEME_PICK_COLS * TP_W - (THEME_PICK_COLS - 1) * TP_GAP) / 2)
#define TP_Y0 38
#define TP_ROW_GAP 8

static void theme_card_rect(int i, float* x, float* y) {
    *x = TP_X0 + (i % THEME_PICK_COLS) * (TP_W + TP_GAP);
    *y = TP_Y0 + (i / THEME_PICK_COLS) * (TP_H + TP_ROW_GAP);
}

int gfx_theme_card_at(int x, int y) {
    for (int i = 0; i < THEME_COUNT; i++) {
        float cx, cy;
        theme_card_rect(i, &cx, &cy);
        if (x >= cx - 2 && x <= cx + TP_W + 2 && y >= cy - 2 && y <= cy + TP_H + 2) return i;
    }
    return -1;
}

// Miniatura del reproductor con los colores del tema: cabecera, cubo, barras,
// progreso y el nombre en un panel
static void draw_theme_card(int i, bool focused, bool pressed, bool active, const UITheme* cur) {
    const UITheme* t = theme_get((ThemeId)i);
    float x, y;
    theme_card_rect(i, &x, &y);
    if (focused) fill_round_rect(x - 3, y - 3, TP_W + 6, TP_H + 6, 10, 0.48f, cur->accent);
    else fill_round_rect(x - 1, y - 1, TP_W + 2, TP_H + 2, 9, 0.48f, cur->panel_border);
    fill_round_rect(x, y, TP_W, TP_H, 8, 0.5f, pressed ? t->bg_bottom : t->bg_top);
    if (t->has_metal_texture)
        for (float ly = y + 12; ly < y + 50; ly += 3) C2D_DrawRectSolid(x + 3, ly, 0.51f, TP_W - 6, 1, C2D_Color32(255, 255, 255, 22));
    fill_round_rect(x + 4, y + 4, TP_W - 8, 6, 3, 0.52f, t->header_bg);
    fill_circle(x + 9, y + 7, 0.53f, 1.5f, t->accent);

    // Cubo: cara superior clara y frontal con ojos
    fill_round_rect(x + 7, y + 15, 18, 8, 3, 0.52f, t->mascot_light);
    fill_round_rect(x + 7, y + 19, 18, 15, 3, 0.53f, t->mascot_body);
    u32 eye = shade(t->mascot_body, 0.25f);
    fill_circle(x + 12, y + 26, 0.54f, 1.6f, eye);
    fill_circle(x + 20, y + 26, 0.54f, 1.6f, eye);

    // Barras del visualizador
    static const float hts[6] = { 9, 15, 19, 12, 16, 7 };
    for (int b = 0; b < 6; b++) {
        float bx = x + 31 + b * 6.5f, base = y + 34, h = hts[b];
        u32 c = h < 10 ? t->viz_low : (h < 16 ? t->viz_mid : t->viz_high);
        if (t->is_segmented) {
            for (float sy = base - 3; sy >= base - h; sy -= 4) C2D_DrawRectSolid(bx, sy, 0.52f, 5, 3, c);
        } else {
            fill_round_rect(bx, base - h, 5, h, 2, 0.52f, c);
        }
    }

    // Progreso
    fill_round_rect(x + 7, y + 40, TP_W - 14, 4, 2, 0.52f, t->progress_track);
    fill_round_rect(x + 7, y + 40, (TP_W - 14) * 0.6f, 4, 2, 0.53f, t->progress_fill);
    fill_circle(x + 7 + (TP_W - 14) * 0.6f, y + 42, 0.54f, 3, t->progress_knob);

    // Nombre (en LCD si el tema la usa)
    u32 pbg = t->is_lcd_box ? t->lcd_bg : t->panel_bg;
    u32 ptx = t->is_lcd_box ? t->lcd_text : t->text_primary;
    u32 psub = t->is_lcd_box ? t->lcd_text_dim : t->text_muted;
    if (t->is_lcd_box) fill_round_rect(x + 3, y + 49, TP_W - 6, 32, 6, 0.52f, t->lcd_frame);
    fill_round_rect(x + 4, y + 50, TP_W - 8, 30, 5, 0.53f, pbg);
    char buf[48];
    fit_text(t->name, 0.36f, TP_W - 14, buf, sizeof(buf));
    draw_text_z(x + 8, y + 52, 0.6f, 0.36f, ptx, buf);
    fit_text(t->subtitle, 0.30f, TP_W - 14, buf, sizeof(buf));
    draw_text_z(x + 8, y + 66, 0.6f, 0.30f, psub, buf);

    // Tema en uso: insignia con check
    if (active) {
        float bx = x + TP_W - 9, by = y + 18;
        fill_circle(bx, by, 0.55f, 6.5f, t->accent);
        u32 w = C2D_Color32(255, 255, 255, 255);
        C2D_DrawLine(bx - 3, by, w, bx - 1, by + 2.5f, w, 1.8f, 0.56f);
        C2D_DrawLine(bx - 1, by + 2.5f, w, bx + 3.5f, by - 2.5f, w, 1.8f, 0.56f);
    }
}

void gfx_render_themes_bottom(int cursor, bool touch_down, int touch_x, int touch_y) {
    const UITheme* theme = theme_get_current();
    C2D_TargetClear(s_gfx.bottomTarget, theme->bg_bottom);
    C2D_SceneBegin(s_gfx.bottomTarget);

    icon_palette(22, 17, 20, theme->bg_bottom);
    draw_text(40, 8, 0.58f, theme->text_primary, "Temas");
    bool close_active = touch_down && touch_x >= SETTINGS_CLOSE_X && touch_x <= SETTINGS_CLOSE_X + SETTINGS_CLOSE_W &&
                        touch_y <= 32;
    float xc = SETTINGS_CLOSE_X + SETTINGS_CLOSE_W / 2.0f;
    fill_circle(xc, 17, 0.55f, 11, close_active ? theme->accent_active : theme->control_btn_bg);
    C2D_DrawLine(xc - 5, 12, theme->control_icon, xc + 5, 22, theme->control_icon, 2.2f, 0.6f);
    C2D_DrawLine(xc - 5, 22, theme->control_icon, xc + 5, 12, theme->control_icon, 2.2f, 0.6f);

    int pressed = touch_down ? gfx_theme_card_at(touch_x, touch_y) : -1;
    ThemeId cur = theme_get_current_id();
    for (int i = 0; i < THEME_COUNT; i++) draw_theme_card(i, cursor == i, pressed == i, cur == (ThemeId)i, theme);

    draw_text_centered(SCREEN_BOT_W / 2.0f, 224, 0.34f, theme->text_muted, "Toca un tema o usa la cruceta y A - B: volver");
}

// ---------------------------------------------------------------------------
// Recibir desde el PC (lector de QR)
// ---------------------------------------------------------------------------

#define SCAN_VF_X 110
#define SCAN_VF_Y 26
#define SCAN_VF_S 180

static struct {
    C3D_Tex tex;
    bool ok;
    u32 row_base[240];
    u32 col_base[400];
} s_scan;

bool gfx_scan_begin(void) {
    if (s_scan.ok) return true;
    // Textura de 512x256 para el cuadro de 400x240, en el orden de mosaico de la GPU:
    // bloques de 8x8 con los píxeles en orden Morton
    s_scan.ok = C3D_TexInit(&s_scan.tex, 512, 256, GPU_RGB565);
    if (!s_scan.ok) return false;
    C3D_TexSetFilter(&s_scan.tex, GPU_LINEAR, GPU_LINEAR);
    memset(s_scan.tex.data, 0, s_scan.tex.size);
    for (int x = 0; x < 400; x++) {
        int i = x & 7;
        s_scan.col_base[x] = (x >> 3) * 64 + ((i & 1) | ((i & 2) << 1) | ((i & 4) << 2));
    }
    for (int y = 0; y < 240; y++) {
        int i = y & 7;
        s_scan.row_base[y] = (y >> 3) * (512 / 8) * 64 + (((i & 1) << 1) | ((i & 2) << 2) | ((i & 4) << 3));
    }
    return true;
}

void gfx_scan_end(void) {
    if (!s_scan.ok) return;
    C3D_TexDelete(&s_scan.tex);
    s_scan.ok = false;
}

void gfx_scan_upload(const u16* frame) {
    if (!s_scan.ok || !frame) return;
    u16* dst = (u16*)s_scan.tex.data;
    for (int y = 0; y < 240; y++) {
        const u16* src = frame + y * 400;
        u16* row = dst + s_scan.row_base[y];
        for (int x = 0; x < 400; x++) row[s_scan.col_base[x]] = src[x];
    }
    C3D_TexFlush(&s_scan.tex);
}

static void scan_pill(float cy, u32 bg, u32 fg, const char* str) {
    float w = text_width(L(str), 0.5f) + 28;
    fill_round_rect(SCREEN_TOP_W / 2.0f - w / 2, cy - 12, w, 24, 12, 0.8f, bg);
    draw_text_centered_z(SCREEN_TOP_W / 2.0f, cy - 8, 0.81f, 0.5f, fg, str);
}

void gfx_render_scan_top(const ScanViewModel* vm, const PlaybackViewModel* playback) {
    const UITheme* theme = theme_get_current();
    C2D_TargetClear(s_gfx.topTarget, C2D_Color32(0, 0, 0, 255));
    C2D_SceneBegin(s_gfx.topTarget);
    float t = anim_time();
    const u32 white = C2D_Color32(255, 255, 255, 255), green = C2D_Color32(34, 197, 94, 255);

    if (vm->state != SCAN_SEARCHING || !vm->has_frame || !s_scan.ok) {
        // Sin imagen (arrancando o con la cámara rota) o ya leído: fondo con estado
        C2D_DrawRectangle(0, 0, 0.2f, SCREEN_TOP_W, SCREEN_TOP_H, theme->bg_top, theme->bg_top, theme->bg_bottom,
                          theme->bg_bottom);
        if (vm->state == SCAN_SEARCHING && vm->cam_failed) {
            fill_circle(200, 96, 0.5f, 24, C2D_Color32(239, 68, 68, 255));
            C2D_DrawLine(190, 86, white, 210, 106, white, 4, 0.6f);
            C2D_DrawLine(190, 106, white, 210, 86, white, 4, 0.6f);
            draw_text_centered(200, 132, 0.55f, theme->text_primary, "No se pudo abrir la cámara");
        } else if (vm->state == SCAN_SEARCHING) {
            draw_ring(200, 104, 18, 4, with_alpha(theme->accent, 60));
            fill_circle(200 + cosf(t * 6) * 18, 104 + sinf(t * 6) * 18, 0.6f, 4, theme->accent);
            draw_text_centered(200, 134, 0.5f, theme->text_secondary, "Iniciando la cámara...");
        } else if (vm->state == SCAN_WORKING) {
            draw_ring(200, 96, 40, 6, with_alpha(theme->accent, 50));
            for (int k = 0; k < 6; k++) {
                float a = t * 5 + k * 0.35f;
                fill_circle(200 + cosf(a) * 40, 96 + sinf(a) * 40, 0.6f, 2 + k * 0.6f, theme->accent);
            }
            if (vm->server) icon_server(200, 96, 34, theme->text_primary);
            else if (vm->account) icon_cloud(198, 98, 40, theme->text_primary);
            else icon_note(194, 110, 30, theme->text_primary);
            draw_text_centered(200, 152, 0.55f, theme->text_primary,
                               vm->server ? "Conectando el servidor..."
                               : vm->account ? "Recibiendo la cuenta de SoundCloud..." : "Leyendo la lista del PC...");
        } else {
            bool ok = vm->state == SCAN_DONE;
            u32 col = ok ? green : C2D_Color32(239, 68, 68, 255);
            fill_circle(200, 84, 0.5f, 44, with_alpha(col, 60));
            fill_circle(200, 84, 0.55f, 36, col);
            if (ok) {
                C2D_DrawLine(184, 84, white, 196, 96, white, 6, 0.6f);
                C2D_DrawLine(196, 96, white, 218, 72, white, 6, 0.6f);
            } else {
                C2D_DrawLine(188, 72, white, 212, 96, white, 6, 0.6f);
                C2D_DrawLine(188, 96, white, 212, 72, white, 6, 0.6f);
            }
            draw_text_centered(200, 134, 0.7f, theme->text_primary, vm->title);
            char fit[128];
            fit_text(vm->line1, 0.48f, 380, fit, sizeof(fit));
            draw_text_centered(200, 166, 0.48f, ok && vm->account ? theme->accent : theme->text_secondary, fit);
            fit_text(vm->line2, 0.42f, 380, fit, sizeof(fit));
            draw_text_centered(200, 190, 0.42f, theme->text_muted, fit);
        }
        return;
    }

    // Imagen de la cámara
    static const Tex3DS_SubTexture sub = { 400, 240, 0.0f, 1.0f, 400 / 512.0f, 1.0f - 240 / 256.0f };
    C2D_Image img = { &s_scan.tex, &sub };
    C2D_DrawImageAt(img, 0, 0, 0.3f, NULL, 1.0f, 1.0f);

    // Oscurece fuera del visor para que se note dónde poner el código
    u32 shade_c = C2D_Color32(10, 4, 20, 120);
    C2D_DrawRectSolid(0, 0, 0.4f, SCREEN_TOP_W, SCAN_VF_Y, shade_c);
    C2D_DrawRectSolid(0, SCAN_VF_Y + SCAN_VF_S, 0.4f, SCREEN_TOP_W, SCREEN_TOP_H - SCAN_VF_Y - SCAN_VF_S, shade_c);
    C2D_DrawRectSolid(0, SCAN_VF_Y, 0.4f, SCAN_VF_X, SCAN_VF_S, shade_c);
    C2D_DrawRectSolid(SCAN_VF_X + SCAN_VF_S, SCAN_VF_Y, 0.4f, SCREEN_TOP_W - SCAN_VF_X - SCAN_VF_S, SCAN_VF_S, shade_c);

    // Esquinas: respiran mientras busca; se cierran y se ponen verdes al reconocerlo
    bool found = vm->found_t >= 0;
    float k = found ? fminf(vm->found_t / 0.25f, 1.0f) : 0.0f;
    float inset = found ? 10 * k : 2 + 2 * sinf(t * 3.0f);
    u32 cc = found ? green : white;
    float x0 = SCAN_VF_X + inset, y0 = SCAN_VF_Y + inset, x1 = SCAN_VF_X + SCAN_VF_S - inset,
          y1 = SCAN_VF_Y + SCAN_VF_S - inset, L_ = 28, th = 4;
    C2D_DrawLine(x0, y0, cc, x0 + L_, y0, cc, th, 0.5f); C2D_DrawLine(x0, y0, cc, x0, y0 + L_, cc, th, 0.5f);
    C2D_DrawLine(x1, y0, cc, x1 - L_, y0, cc, th, 0.5f); C2D_DrawLine(x1, y0, cc, x1, y0 + L_, cc, th, 0.5f);
    C2D_DrawLine(x0, y1, cc, x0 + L_, y1, cc, th, 0.5f); C2D_DrawLine(x0, y1, cc, x0, y1 - L_, cc, th, 0.5f);
    C2D_DrawLine(x1, y1, cc, x1 - L_, y1, cc, th, 0.5f); C2D_DrawLine(x1, y1, cc, x1, y1 - L_, cc, th, 0.5f);

    if (!found) {
        // Línea de barrido que sube y baja
        float ph = (sinf(t * 2.2f) + 1) / 2;
        float ly = SCAN_VF_Y + 10 + ph * (SCAN_VF_S - 20);
        C2D_DrawRectSolid(SCAN_VF_X + 8, ly - 1, 0.5f, SCAN_VF_S - 16, 2, theme->accent);
        scan_pill(SCREEN_TOP_H - 18, C2D_Color32(20, 10, 36, 200), white, "Apunta la cámara al código QR");
    } else {
        C2D_DrawRectSolid(0, 0, 0.7f, SCREEN_TOP_W, SCREEN_TOP_H, with_alpha(white, (u8)fmaxf(0, 128 - vm->found_t * 400)));
        scan_pill(SCREEN_TOP_H - 18, green, C2D_Color32(20, 10, 36, 255), "QR detectado");
    }
    (void)playback;
}

// Texto en varias líneas cortando en espacios; devuelve la y siguiente
static float draw_text_wrap(float x, float y, float scale, u32 color, const char* str, float max_w, float line_h) {
    char line[200];
    const char* p = L(str);
    while (*p) {
        size_t best = 0, n = 0;
        while (p[n]) {
            size_t next = n;
            while (p[next] && p[next] != ' ') next++;
            if (next >= sizeof(line)) break;
            memcpy(line, p, next);
            line[next] = 0;
            if (best && text_width(line, scale) > max_w) break;
            best = next;
            if (!p[next]) break;
            n = next + 1;
        }
        if (!best) best = strlen(p) < sizeof(line) - 1 ? strlen(p) : sizeof(line) - 1;
        memcpy(line, p, best);
        line[best] = 0;
        draw_text(x, y, scale, color, line);
        y += line_h;
        p += best;
        while (*p == ' ') p++;
    }
    return y;
}

static void scan_step(float y, int n, const char* title, const char* sub, const UITheme* theme) {
    char num[4];
    snprintf(num, sizeof(num), "%d", n);
    fill_circle(30, y + 11, 0.55f, 10, theme->accent);
    draw_text_centered_z(30, y + 3, 0.6f, 0.45f, C2D_Color32(255, 255, 255, 255), num);
    draw_text_fit(48, y - 1, 0.46f, theme->text_primary, title, 256);
    draw_text_fit(48, y + 15, 0.38f, theme->text_muted, sub, 256);
}

static void scan_button(float x, float w, const char* key, const char* label, bool pressed, bool primary,
                        const UITheme* theme) {
    fill_round_rect(x, SCAN_BTN_Y, w, SCAN_BTN_H, 9, 0.5f,
                    pressed ? theme->accent_active : (primary ? theme->accent : theme->control_btn_bg));
    u32 fg = primary ? C2D_Color32(255, 255, 255, 255) : theme->text_primary;
    fill_circle(x + 15, SCAN_BTN_Y + SCAN_BTN_H / 2.0f, 0.55f, 9, primary ? with_alpha(C2D_Color32(0, 0, 0, 255), 60)
                                                                           : theme->panel_bg);
    draw_text_centered_z(x + 15, SCAN_BTN_Y + 6, 0.6f, 0.42f, fg, key);
    draw_text_z(x + 30, SCAN_BTN_Y + 6, 0.6f, 0.46f, fg, label);
}

void gfx_render_scan_bottom(const ScanViewModel* vm, bool touch_down, int touch_x, int touch_y) {
    const UITheme* theme = theme_get_current();
    C2D_TargetClear(s_gfx.bottomTarget, theme->bg_bottom);
    C2D_SceneBegin(s_gfx.bottomTarget);

    icon_qr(24, 20, 16, theme->accent, theme->bg_bottom);
    draw_text(40, 10, 0.6f, theme->text_primary, "Recibir desde el PC");

    if (vm->state == SCAN_DONE && vm->server) {
        fill_round_rect(10, 38, SCREEN_BOT_W - 20, 160, 10, 0.5f, theme->panel_bg);
        draw_text(22, 48, 0.5f, theme->text_primary, "Tu servidor quedó conectado");
        draw_text_wrap(20, 72, 0.42f, theme->text_secondary,
                       "Ábrelo desde la tarjeta Servidor del menú. Sound3DS guarda un token de acceso en la SD, nunca tu contraseña; puedes desconectarlo en Configuración.",
                       SCREEN_BOT_W - 40, 17);
    } else if (vm->state == SCAN_DONE && vm->account) {
        // Advertencia de seguridad: una vez, al recibir la cuenta
        fill_round_rect(10, 38, SCREEN_BOT_W - 20, 160, 10, 0.5f, theme->panel_bg);
        fill_circle(26, 54, 0.55f, 8, C2D_Color32(255, 170, 60, 255));
        C2D_DrawRectSolid(25, 48, 0.6f, 2.5f, 7, theme->panel_bg);
        C2D_DrawRectSolid(25, 57, 0.6f, 2.5f, 2.5f, theme->panel_bg);
        draw_text(40, 45, 0.5f, C2D_Color32(255, 170, 60, 255), "Importante");
        draw_text_wrap(20, 68, 0.42f, theme->text_primary,
                       "Sound3DS guardará tu sesión de SoundCloud en la tarjeta SD. Cualquiera que copie la SD podría usar tu cuenta. No compartas la tarjeta y usa Desconectar en Configuración si vas a prestarla o venderla.",
                       SCREEN_BOT_W - 40, 17);
    } else if (vm->state == SCAN_DONE || vm->state == SCAN_ERROR) {
        fill_round_rect(10, 38, SCREEN_BOT_W - 20, 160, 10, 0.5f, theme->panel_bg);
        if (vm->state == SCAN_DONE) {
            draw_text(22, 48, 0.5f, theme->text_primary, "Las canciones se bajan en segundo plano");
            draw_text_wrap(22, 74, 0.42f, theme->text_secondary,
                           "Puedes seguir escuchando música. El avance se ve en el botón de descarga y al terminar aparecen en Local, cada una en su álbum.",
                           SCREEN_BOT_W - 44, 17);
            draw_text_wrap(22, 150, 0.4f, theme->text_muted,
                           "Deja Sound3DS Share abierto en el PC hasta que terminen.", SCREEN_BOT_W - 44, 16);
        } else {
            draw_text(22, 48, 0.5f, theme->text_primary, "Qué revisar:");
            draw_text(22, 76, 0.42f, theme->text_secondary, "- Sound3DS Share sigue abierto en el PC");
            draw_text(22, 98, 0.42f, theme->text_secondary, "- PC y consola en la misma red Wi-Fi");
            draw_text(22, 120, 0.42f, theme->text_secondary, "- El firewall del PC deja pasar la conexión");
            draw_text(22, 142, 0.42f, theme->text_secondary, "- El QR de la cuenta dura 10 minutos y sirve una vez");
        }
    } else {
        fill_round_rect(10, 38, SCREEN_BOT_W - 20, 160, 10, 0.5f, theme->panel_bg);
        scan_step(48, 1, "En el PC abre Sound3DS Share", "elige canciones o toca Conectar SoundCloud", theme);
        scan_step(88, 2, "Toca Generar QR", "o espera el QR de la cuenta", theme);
        scan_step(128, 3, "Apunta la cámara al QR", "la cámara de afuera, a unos 20 cm", theme);
        draw_text_fit(22, 172, 0.4f, theme->text_muted,
                      vm->state == SCAN_WORKING ? "Conectando con Sound3DS Share..." : "La música sigue sonando mientras tanto",
                      SCREEN_BOT_W - 44);
    }

    bool done = vm->state == SCAN_DONE || vm->state == SCAN_ERROR;
    if (done) {
        bool again = touch_down && touch_x >= SCAN_AGAIN_X && touch_x <= SCAN_AGAIN_X + SCAN_AGAIN_W &&
                     touch_y >= SCAN_BTN_Y && touch_y <= SCAN_BTN_Y + SCAN_BTN_H;
        scan_button(SCAN_AGAIN_X, SCAN_AGAIN_W, "A", "Escanear otro", again, false, theme);
    }
    bool back = touch_down && touch_x >= SCAN_BACK_X && touch_x <= SCAN_BACK_X + SCAN_BACK_W &&
                touch_y >= SCAN_BTN_Y && touch_y <= SCAN_BTN_Y + SCAN_BTN_H;
    scan_button(SCAN_BACK_X, SCAN_BACK_W, "B", done ? "Listo" : "Volver", back, done, theme);
}

// ---------------------------------------------------------------------------
// Bienvenida: idioma, tema, de dónde sale la música y lo básico
// ---------------------------------------------------------------------------

static void welcome_row_rect(int page, int i, float* x, float* y, float* w, float* h) {
    if (page == WELCOME_LANG) {
        *x = 40; *w = SCREEN_BOT_W - 80; *h = 50; *y = 62 + i * 62;
    } else {
        *x = 12; *w = SCREEN_BOT_W - 24; *h = 38; *y = 38 + i * 43;
    }
}

int gfx_welcome_row_at(int page, int x, int y) {
    if (page == WELCOME_THEME) return gfx_theme_card_at(x, y);
    int n = page == WELCOME_LANG ? 2 : page == WELCOME_MUSIC ? MENU_ITEMS : 0;
    for (int i = 0; i < n; i++) {
        float rx, ry, rw, rh;
        welcome_row_rect(page, i, &rx, &ry, &rw, &rh);
        if (x >= rx && x <= rx + rw && y >= ry - 2 && y <= ry + rh + 2) return i;
    }
    return -1;
}

static void welcome_icon(int i, float x, float y, const UITheme* theme) {
    const u32 white = C2D_Color32(255, 255, 255, 255);
    u32 bg = i == 0 ? theme->accent : i == 1 ? C2D_Color32(255, 119, 0, 255) : i == 2 ? C2D_Color32(52, 152, 219, 255)
                                                                                     : C2D_Color32(98, 154, 169, 255);
    fill_circle(x, y, 0.55f, 14, bg);
    if (i == 0) icon_sdcard(x, y, 16, white, bg);
    else if (i == 1) icon_cloud(x - 1, y + 1, 18, white);
    else if (i == 2) icon_server(x, y, 15, white);
    else icon_bandcamp(x, y, 15, white);
}

void gfx_render_welcome_top(const PlaybackViewModel* playback, const WelcomeViewModel* w, const MascotViewModel* mascot) {
    const UITheme* theme = theme_get_current();
    begin_top(theme, playback);
    if (w->page == WELCOME_LANG) {
        draw_mascot(200, 158, 1.9f, mascot, theme);
        draw_text_centered(200, 172, 0.75f, theme->text_primary, "¡Hola! Esto es Sound3DS");
        draw_text_centered(200, 200, 0.46f, theme->text_secondary, "Tu música en la 3DS. Dejémoslo a tu gusto en un minuto.");
    } else if (w->page == WELCOME_MUSIC) {
        static const char* const title[MENU_ITEMS] = { "Música de tu tarjeta SD", "SoundCloud", "Tu propio servidor", "Bandcamp" };
        static const char* const body[MENU_ITEMS] = {
            "Copia tus MP3, FLAC o AAC a la carpeta music de la tarjeta SD, o envíalos por Wi-Fi desde el PC con Sound3DS Share.",
            "Puedes buscar y escuchar sin cuenta. Si conectas la tuya, verás también tus likes, tus playlists y tu feed.",
            "Si tienes un servidor Navidrome o Subsonic, conéctalo para escuchar toda tu colección sin copiarla a la SD.",
            "Busca y descubre música sin cuenta. Si conectas la tuya, verás también lo que has comprado." };
        static const char* const how[MENU_ITEMS] = {
            "En el PC: abre Sound3DS Share, elige canciones y toca Generar QR. Aquí, pulsa X y apunta la cámara.",
            "En el PC: abre Sound3DS Share y toca Conectar SoundCloud. Aquí, pulsa X y apunta la cámara al QR.",
            "En el PC: abre Sound3DS Share y toca Conectar servidor. Aquí, pulsa X y apunta la cámara al QR.",
            "En el PC: abre Sound3DS Share y toca Conectar Bandcamp. Aquí, pulsa X y apunta la cámara al QR." };
        int i = w->cursor >= 0 && w->cursor < MENU_ITEMS ? w->cursor : 0;
        fill_round_rect(16, 32, SCREEN_TOP_W - 32, 168, 12, 0.4f, theme->panel_bg);
        welcome_icon(i, 44, 58, theme);
        draw_text(66, 47, 0.62f, theme->text_primary, title[i]);
        float y = draw_text_wrap(32, 82, 0.46f, theme->text_secondary, body[i], SCREEN_TOP_W - 64, 18);
        C2D_DrawRectSolid(32, y + 5, 0.5f, SCREEN_TOP_W - 64, 1, theme->panel_border);
        if (w->ready[i] && i > 0) {
            icon_check(42, y + 24, 14, theme->accent);
            draw_text_fit(56, y + 16, 0.48f, theme->accent, w->detail[i], SCREEN_TOP_W - 90);
        } else {
            draw_text_wrap(32, y + 13, 0.46f, theme->text_primary, how[i], SCREEN_TOP_W - 64, 18);
        }
        draw_text_centered(200, 209, 0.42f, theme->text_muted, "Sound3DS Share es gratis: github.com/PeppiDev/sound3ds-share");
    } else {
        draw_mascot(200, 146, 1.7f, mascot, theme);
        draw_text_centered(200, 162, 0.75f, theme->text_primary, "¡Todo listo!");
        draw_text_centered(200, 192, 0.46f, theme->text_secondary, "Puedes cambiar todo esto cuando quieras en Configuración.");
    }
}

static void welcome_tip(float y, const char* title, const char* text, const UITheme* theme) {
    fill_round_rect(12, y, SCREEN_BOT_W - 24, 40, 8, 0.5f, theme->panel_bg);
    C2D_DrawRectSolid(12, y + 8, 0.52f, 3, 24, theme->accent);
    draw_text(24, y + 4, 0.46f, theme->text_primary, title);
    draw_text_fit(24, y + 22, 0.38f, theme->text_secondary, text, SCREEN_BOT_W - 48);
}

void gfx_render_welcome_bottom(const WelcomeViewModel* w, bool touch_down, int touch_x, int touch_y) {
    const UITheme* theme = theme_get_current();
    const u32 white = C2D_Color32(255, 255, 255, 255);
    C2D_TargetClear(s_gfx.bottomTarget, theme->bg_bottom);
    C2D_SceneBegin(s_gfx.bottomTarget);
    static const char* const titles[WELCOME_PAGES] = { "Idioma / Language", "Elige un tema", "¿De dónde sale tu música?", "Lo básico" };
    draw_text(14, 9, 0.54f, theme->text_primary, titles[w->page]);
    for (int i = 0; i < WELCOME_PAGES; i++) {
        bool on = i == w->page;
        fill_circle(SCREEN_BOT_W - 16 - (WELCOME_PAGES - 1 - i) * 13, 18, 0.55f, on ? 4.5f : 3, on ? theme->accent : theme->control_btn_bg);
    }

    int pressed = touch_down ? gfx_welcome_row_at(w->page, touch_x, touch_y) : -1;
    if (w->page == WELCOME_THEME) {
        ThemeId cur = theme_get_current_id();
        for (int i = 0; i < THEME_COUNT; i++) draw_theme_card(i, (int)cur == i, pressed == i, (int)cur == i, theme);
    } else if (w->page == WELCOME_READY) {
        welcome_tip(38, "Con la consola cerrada también suena", "Con L y R pausas o cambias de canción", theme);
        welcome_tip(83, "Un minijuego mientras escuchas", "Con el botón del mando; se elige en Configuración", theme);
        welcome_tip(128, "Ajusta el sonido", "Ecualizador y volumen parejo, en Configuración", theme);
        draw_text_centered(SCREEN_BOT_W / 2.0f, 180, 0.40f, theme->text_muted, "START cierra la aplicación");
    } else {
        int n = w->page == WELCOME_LANG ? 2 : MENU_ITEMS;
        for (int i = 0; i < n; i++) {
            float x, y, rw, rh;
            welcome_row_rect(w->page, i, &x, &y, &rw, &rh);
            if (i == w->cursor) fill_round_rect(x - 2, y - 2, rw + 4, rh + 4, 10, 0.48f, theme->accent);
            fill_round_rect(x, y, rw, rh, 8, 0.5f, pressed == i ? theme->control_btn_bg : theme->panel_bg);
            if (w->page == WELCOME_LANG) {
                draw_text_centered(x + rw / 2, y + 15, 0.62f, i == w->cursor ? theme->accent : theme->text_primary,
                                   i == 0 ? "Español" : "English");
                continue;
            }
            static const char* const names[MENU_ITEMS] = { "Local", "SoundCloud", "Servidor", "Bandcamp" };
            welcome_icon(i, x + 21, y + 19, theme);
            draw_text(x + 44, y + 3, 0.48f, theme->text_primary, names[i]);
            draw_text_fit(x + 44, y + 21, 0.38f, w->ready[i] ? theme->accent : theme->text_muted, w->detail[i], rw - 74);
            if (w->ready[i]) icon_check(x + rw - 18, y + 19, 13, theme->accent);
        }
    }

    // Atrás / Escanear / Siguiente
    for (int k = 0; k < 3; k++) {
        static const float bx[3] = { WELCOME_BACK_X, WELCOME_SCAN_X, WELCOME_NEXT_X };
        static const float bw[3] = { WELCOME_BACK_W, WELCOME_SCAN_W, WELCOME_NEXT_W };
        if (k == 1 && w->page != WELCOME_MUSIC) continue;
        bool on = touch_down && touch_x >= bx[k] && touch_x <= bx[k] + bw[k] && touch_y >= WELCOME_BTN_Y;
        fill_round_rect(bx[k], WELCOME_BTN_Y, bw[k], WELCOME_BTN_H, 8, 0.5f,
                        on ? theme->accent_active : k == 2 ? theme->accent : theme->control_btn_bg);
        const char* lbl = k == 0 ? (w->page == 0 ? "B Omitir" : "B Atrás") : k == 1 ? "X Escanear QR"
                                 : w->page == WELCOME_READY ? "A Empezar" : "A Siguiente";
        draw_text_centered_z(bx[k] + bw[k] / 2, WELCOME_BTN_Y + 4, 0.6f, 0.42f, k == 2 ? white : theme->text_primary, lbl);
    }
}

void gfx_frame_end(void) {
    C3D_FrameEnd(0);
}
