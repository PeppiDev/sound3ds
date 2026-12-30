#ifndef GFX_H
#define GFX_H

#include <3ds.h>
#include <citro2d.h>
#include <stdbool.h>
#include "theme.h"
#include "game.h"
#include "rhythm.h"
#include "breakout.h"
#include "lyrics.h"

#define SCREEN_TOP_W    400
#define SCREEN_TOP_H    240
#define SCREEN_BOT_W    320
#define SCREEN_BOT_H    240

// Lista de resultados en la pantalla inferior (compartido con ui.c)
#define LIST_ROWS       5
#define LIST_Y          42
#define LIST_ROW_STEP   21
#define LIST_ROW_H      19

// Controles inferiores (compartido con ui.c)
#define TRANSPORT_Y     186
#define PREV_X          100
#define PLAY_X          160
#define NEXT_X          220
#define SHUFFLE_X       44    // aleatorio y repetir, a los lados del transporte
#define REPEAT_X        276
#define MODE_BTN_R      14
#define PAGE_PREV_X     192
#define PAGE_NEXT_X     256
#define PAGER_Y         224
#define PAGER_BTN_R     11
#define HOME_X          290   // botón para volver al menú
#define HOME_Y          224

// Menú principal: cuadrícula de 2x2 tarjetas en la pantalla inferior (compartido con ui.c)
#define MENU_ITEMS      4     // SoundCloud, Local, servidor propio, Bandcamp
#define MENU_CARD_W     146
#define MENU_CARD_H     84
#define MENU_CARD_X(i)  (10 + ((i) % 2) * (MENU_CARD_W + 8))
#define MENU_CARD_Y(i)  (28 + ((i) / 2) * (MENU_CARD_H + 6))
// Fila de botones de abajo: paleta, minijuego, descarga (SoundCloud) y configuración
#define BAR_BTN_W       30
#define THEME_BTN_X     8
#define GAME_BTN_X      42
#define GAME_BTN_W      BAR_BTN_W
#define DL_BTN_X        76
#define DL_BTN_W        BAR_BTN_W
#define CFG_BTN_X       110   // en el reproductor
#define STAR_BTN_X      144   // estrella: favorita la canción que suena
#define CFG_MENU_BTN_X  42    // en el menú, junto a la paleta
#define NOWPLAY_X       78    // píldora "sonando ahora" junto a paleta y configuración

// Cabecera de la pantalla de abajo en SoundCloud (compartido con ui.c)
#define SEARCH_BAR_X    10
#define SEARCH_BAR_Y    8
#define SEARCH_BAR_H    28
#define SEARCH_BAR_SEL_W 212   // ancho de la barra cuando está el selector Canciones / Playlists
#define KIND_BTN_W      38
#define KIND_BTN_X0     228    // Canciones
#define KIND_BTN_X1     272    // Playlists
#define BACK_CHIP_W     40     // flecha para volver de una playlist a los resultados
// Pestañas de la cuenta (Buscar / Likes / Playlists / Feed) bajo la cabecera: con
// ellas la lista se compacta para que quepan las mismas 5 filas
#define TABS_Y          39
#define TABS_H          15
#define TAB_COUNT       4
#define TAB_W           72
#define TAB_X(k)        (10 + (k) * 76)
#define LIST_Y_TABS        56
#define LIST_ROW_STEP_TABS 18
#define LIST_ROW_H_TABS    16
#define DLALL_X         214    // botón "descargar playlist"
#define DLALL_W         96

// Diálogo de dos botones sobre la pantalla de abajo (compartido con ui.c)
#define DIALOG_BTN_Y    160
#define DIALOG_BTN_H    32
#define DIALOG_YES_X    36
#define DIALOG_NO_X     172
#define DIALOG_BTN_W    112
#define DIALOG_TALL_BTN_Y 200   // con lista de avisos (DialogViewModel.notes)
#define DIALOG_CHECK_Y    174
#define DIALOG_NOTES 6

// Resultados que caben en la lista paginada (páginas de LIST_ROWS)
#define MAX_LIST_ITEMS  500

// Pantallas de la app
typedef enum {
    MODE_MENU = 0,
    MODE_SOUNDCLOUD,
    MODE_LOCAL
} AppMode;

// Lo que está haciendo la mascota (un cubo de ojos cuadrados)
typedef enum {
    MASCOT_AWAKE = 0,  // despierto, parpadea y mira alrededor
    MASCOT_SLEEP,      // sin interacción: duerme y le salen ZzZ
    MASCOT_CLOUD,      // menú sobre SoundCloud: mira una nube
    MASCOT_LOCAL,      // menú sobre Local: mira una tarjeta SD
    MASCOT_SEARCH,     // buscando: mueve los ojos de lado a lado
    MASCOT_LOADING,    // cargando la pista: se queda pensando con un spinner
    MASCOT_DANCE,      // suena música: se balancea con el ritmo
    MASCOT_SERVER,     // menú sobre el servidor propio: mira un servidor
    MASCOT_BANDCAMP    // menú sobre Bandcamp
} MascotState;

typedef struct {
    MascotState state;
    float energy;      // 0..1, intensidad de los graves para el baile
    u64 state_since;   // cuándo empezó el estado (para animaciones)
} MascotViewModel;

typedef struct {
    int cursor;              // tarjeta enfocada (0 SoundCloud, 1 Local)
    bool has_track;          // hay una pista cargada para la píldora "sonando ahora"
    bool is_playing;
    char now_playing[200];
    char server[96];         // servidor propio conectado ("" = sin conectar)
} MenuViewModel;

typedef struct {
    char title[128];
    char artist[64];
    uint32_t duration_ms;
    uint32_t elapsed_ms;
    bool is_playing;
    bool is_buffering;
    bool artwork_loading;
    bool stream_error;
    float scrub_preview; // < 0: sin arrastre; 0..1 posición que se está arrastrando
    char status_msg[96]; // aviso temporal (errores de búsqueda o stream)
    u64 status_until;
    int buffer_percent;
    float volume;
    char account[64];    // cuenta de SoundCloud conectada (vacío si no hay)
    bool shuffle;
    int repeat;          // 0 no, 1 la lista, 2 la canción (RepeatMode)
    int favorite;        // canción que suena: -1 no se puede marcar, 0 no, 1 favorita
    bool is_live;        // radio en vivo: sin duración ni barra para adelantar
} PlaybackViewModel;

// Letra de lo que suena, en el lugar de la lista (pantalla de abajo)
#define LYRICS_AREA_Y 42
#define LYRICS_AREA_H 103
#define LYRICS_SHIFT_X 216   // ajuste de los tiempos, en la cabecera
#define LYRICS_SHIFT_W 94
typedef struct {
    const Lyrics* ly;        // NULL: no hay (o se está leyendo)
    uint32_t generation;     // cambia con cada letra
    bool loading;
    int shift_ms;            // ajuste a mano de esta canción
    bool has_song;           // suena una canción local
} LyricsViewModel;

typedef struct {
    char query[64];
    char placeholder[32];    // texto de la barra cuando no hay consulta
    char empty_msg[64];      // aviso cuando la lista está vacía
    bool is_searching;
    int selected_index;
    int total_results;
    int page;            // página visible (LIST_ROWS resultados por página)
    int cursor;          // resultado enfocado con la cruceta (índice absoluto)
    char result_titles[MAX_LIST_ITEMS][128];
    char result_artists[MAX_LIST_ITEMS][64];
    bool result_preview[MAX_LIST_ITEMS];
    bool result_saved[MAX_LIST_ITEMS];   // ya descargada en la SD
    char result_badge[MAX_LIST_ITEMS][8];  // dato corto a la derecha (canciones de una playlist)
    bool show_download;      // botón de descarga (solo SoundCloud)
    bool lyrics_btn;         // Local: lo que suena tiene letra (botón junto a la barra)
    const LyricsViewModel* lyrics;   // letra abierta, o NULL
    bool show_playlist_btn;  // Local: botón para agregar a una playlist propia (en el lugar del de descarga)
    bool download_active;    // hay una descarga en curso
    int download_percent;
    // Cabecera: barra de búsqueda (con o sin selector) o la de una playlist abierta
    bool show_selector;      // botones Canciones / Playlists junto a la barra
    int search_kind;         // 0 canciones, 1 playlists (el botón resaltado)
    bool playlist_header;    // flecha atrás + nombre de la playlist en vez de la búsqueda
    char header_title[128];
    bool show_dl_all;        // botón "descargar playlist"
    char dl_all_label[24];   // "12/20" mientras se baja ("" = ícono)
    // Cuenta conectada: pestañas y cabecera con título (Likes, Playlists, Feed)
    bool show_tabs;
    int source;              // 0 SoundCloud, 1 servidor propio (Favoritos / Álbumes / Al azar),
                             // 2 Bandcamp (Populares / Destacados / Novedades), 3 Bandcamp con cuenta
                             // (Populares / Colección / Novedades)
    int active_tab;          // 0 Buscar, 1 Likes, 2 Playlists, 3 Feed
    bool title_header;       // título en vez de la barra de búsqueda
    char header_info[24];    // dato a la derecha del título ("50+", "Cargando...")
    bool result_repost[MAX_LIST_ITEMS];   // feed: la canción es un repost
    // Si está, el texto de cada fila se pide aquí en vez de result_titles/result_artists
    // (Local: la biblioteca ya está en memoria, así que no se copia y la lista no tiene
    // el límite de MAX_LIST_ITEMS)
    void (*row_text)(int idx, const char** title, const char** artist);
    bool (*row_bg)(int idx);   // Local: la canción tiene versión para el segundo plano
} SearchViewModel;

// Geometría de la lista según haya pestañas o no
static inline int gfx_list_y(const SearchViewModel* v) { return v && v->show_tabs ? LIST_Y_TABS : LIST_Y; }
static inline int gfx_list_step(const SearchViewModel* v) { return v && v->show_tabs ? LIST_ROW_STEP_TABS : LIST_ROW_STEP; }
static inline int gfx_list_row_h(const SearchViewModel* v) { return v && v->show_tabs ? LIST_ROW_H_TABS : LIST_ROW_H; }

// Pantalla superior de una playlist abierta (como un álbum)
typedef struct {
    char title[128];
    char creator[64];
    int track_count;
    int unavailable;         // canciones que no se pueden reproducir
    uint32_t total_ms;
    bool loading;
    char download_status[64];   // "Descargando 12 de 20" ("" = nada)
    bool album;              // álbum del servidor propio (no una playlist)
} PlaylistTopViewModel;

// Menú de opciones en la pantalla de abajo (playlists propias: agregar, quitar...)
#define SHEET_MAX   160
#define SHEET_X     16
#define SHEET_W     (SCREEN_BOT_W - 32)
#define SHEET_ROW_Y 46
#define SHEET_ROW_H 24
#define SHEET_ROWS  7
typedef struct {
    char title[64];
    char items[SHEET_MAX][64];
    bool checked[SHEET_MAX];   // la canción ya está en esa playlist
    int count;
    int cursor;
} SheetViewModel;
// Primera fila visible (se avanza de a páginas de SHEET_ROWS)
#define SHEET_FIRST(sh) ((sh)->cursor - (sh)->cursor % SHEET_ROWS)

// Diálogo Sí / No en la pantalla de abajo
typedef struct {
    char title[64];
    char body[128];
    char yes[24];
    char no[24];
    bool account_icon;   // icono de cuenta en lugar del de descarga
    // Trabajo en curso: barra de avance en vez del cuerpo en dos líneas. Los botones con
    // texto vacío no se dibujan.
    bool progress;
    float fraction;      // 0..1; < 0 = no se sabe cuánto falta (barra que va y viene)
    char detail[96];     // segunda línea ("Faltan unos 4 min")
    // Aviso largo: párrafos (claves de i18n) en vez del cuerpo, y una casilla con (Y)
    const char* notes[DIALOG_NOTES];
    int note_count;
    bool checked;        // "No volver a mostrar"
} DialogViewModel;

// Pantalla de configuración (abajo)
// Cuatro páginas (pestañas de la cabecera, o L/R). General: idioma, LED, L/R con tapa
// cerrada, cuenta, recibir desde el PC. Reproducción: temporizador para dormir,
// ecualizador, volumen normalizado y modo segundo plano (beta). Pantalla: tema, diseño
// del visualizador y qué se ve arriba en Local. Juegos: cuál abre el botón del mando y su
// dificultad.
// Las compilaciones de prueba agregan una quinta, Dev (dev.h).
#ifdef SOUND3DS_DEV
#define SETTINGS_ROWS 18
#define SETTINGS_PAGES 5
#else
#define SETTINGS_ROWS 16
#define SETTINGS_PAGES 4
#endif
#define SETTINGS_ROW_SLEEP 5
#define SETTINGS_ROW_EQ 6
#define SETTINGS_ROW_NORM 7
#define SETTINGS_ROW_BG 8
#define SETTINGS_ROW_BGMUSIC 9
#define SETTINGS_ROW_THEME 10
#define SETTINGS_ROW_VIZ 11
#define SETTINGS_ROW_LOCALTOP 12
#define SETTINGS_ROW_WELCOME 13   // en Pantalla, al final
#define SETTINGS_ROW_GAME 14
#define SETTINGS_ROW_RHLEVEL 15
#define SETTINGS_ROW_DEVSEND 16
#define SETTINGS_ROW_DEVINDEX 17
#define SETTINGS_PAGE_OF(row) ((row) >= SETTINGS_ROW_DEVSEND ? 4 : (row) >= SETTINGS_ROW_GAME ? 3 : (row) >= SETTINGS_ROW_THEME ? 2 : (row) >= SETTINGS_ROW_SLEEP ? 1 : 0)
#define SETTINGS_PAGE_FIRST(page) ((page) == 4 ? SETTINGS_ROW_DEVSEND : (page) == 3 ? SETTINGS_ROW_GAME : (page) == 2 ? SETTINGS_ROW_THEME : (page) == 1 ? SETTINGS_ROW_SLEEP : 0)
#define SETTINGS_PAGE_LAST(page) ((page) == 4 ? SETTINGS_ROWS - 1 : (page) == 3 ? SETTINGS_ROW_DEVSEND - 1 : (page) == 2 ? SETTINGS_ROW_GAME - 1 : (page) == 1 ? SETTINGS_ROW_THEME - 1 : SETTINGS_ROW_SLEEP - 1)
// Temporizador para dormir: opciones en pantalla
#define SLEEP_OPTS 6      // no, 15, 30, 60, 90 min, al terminar la canción
#define SLEEP_OPT_END 5
#define SETTINGS_ROW_LANG 0
#define SETTINGS_ROW_LED 1
#define SETTINGS_ROW_LID 2
#define SETTINGS_ROW_ACCOUNT 3
#define SETTINGS_ROW_RECEIVE 4
#define SETTINGS_CLOSE_X 282   // botón X de la cabecera
#define SETTINGS_CLOSE_W 30

// Recibir desde el PC: lector de QR (cámara arriba, pasos y resultado abajo)
typedef enum { SCAN_SEARCHING = 0, SCAN_WORKING, SCAN_DONE, SCAN_ERROR } ScanState;
typedef struct {
    ScanState state;
    bool has_frame;          // ya llegó imagen de la cámara
    bool cam_failed;
    float found_t;           // segundos desde que se reconoció el QR (<0: aún no)
    bool account;            // el QR era una conexión: la cuenta de SoundCloud o un servidor
    bool server;             // ...un servidor propio
    char title[64];          // resultado: "Cuenta conectada", "9 canciones en camino"...
    char line1[96];
    char line2[96];
} ScanViewModel;
#define SCAN_BTN_Y      206
#define SCAN_BTN_H      26
#define SCAN_AGAIN_X    12
#define SCAN_AGAIN_W    168
#define SCAN_BACK_X     196
#define SCAN_BACK_W     112
typedef struct {
    int cursor;          // fila enfocada con la cruceta
#ifdef SOUND3DS_DEV
    bool dev_reindex;    // el próximo inicio lee la biblioteca desde cero
#endif
    bool lang_en;
    bool led_rgb;
    char account[64];    // cuenta de SoundCloud conectada (vacío si no hay)
    bool account_expired;   // SoundCloud rechazó la sesión: pedir volver a conectar
    char server[96];     // servidor propio conectado ("usuario @ host"; vacío si no hay)
    char bandcamp[64];   // cuenta de Bandcamp conectada (vacío si no hay)
    int lid_keys;        // L/R con la tapa cerrada (LidKeys)
    int sleep_opt;       // temporizador para dormir (0 = no ... SLEEP_OPT_END)
    int sleep_left_s;    // segundos que le quedan (si corre por tiempo)
    int viz;             // diseño del visualizador (VizStyle)
    bool local_viz;      // Local: visualizador arriba en vez de carátulas
    int game;            // minijuego elegido (GAME_*)
    int rh_level;        // dificultad del de ritmo
    int rh_records;      // canciones con récord
    int cube_best;       // récord de Cubo vs. Ruido
    int breakout_best;   // y de Rompediscos
    int eq;              // ecualizador (FX_EQ_*)
    bool norm;           // volumen normalizado
    float norm_db;       // lo que ajusta ahora a la canción que suena
    bool bg_available;   // la compilación trae el módulo de segundo plano
    bool bg_running;     // el módulo está corriendo
    int bg_songs;        // canciones convertidas y lo que ocupan
    int bg_mb;
} SettingsViewModel;

// Bienvenida: la primera vez que se abre la app (o desde Configuración -> Pantalla)
enum { WELCOME_LANG = 0, WELCOME_THEME, WELCOME_MUSIC, WELCOME_READY, WELCOME_PAGES };
typedef struct {
    int page;
    int cursor;                       // fila enfocada (idioma o de dónde sale la música)
    bool ready[MENU_ITEMS];           // Local, SoundCloud, servidor, Bandcamp: ya hay algo ahí
    char detail[MENU_ITEMS][96];
} WelcomeViewModel;
#define WELCOME_BTN_Y 214
#define WELCOME_BTN_H 22
#define WELCOME_BACK_X 10
#define WELCOME_BACK_W 80
#define WELCOME_SCAN_X 98
#define WELCOME_SCAN_W 108
#define WELCOME_NEXT_X 214
#define WELCOME_NEXT_W 96
int gfx_welcome_row_at(int page, int x, int y);   // fila o tema tocado; -1 si ninguno

// Inicializa subsistemas gráficos de 3DS y buffers de texto
bool gfx_init(void);

// Libera recursos gráficos
void gfx_exit(void);

// Inicia un nuevo cuadro sincronizado con VBlank
void gfx_frame_begin(void);

// Pantalla superior del reproductor (carátula, metadatos, visualizador y la mascota pequeña)
void gfx_render_top(const PlaybackViewModel* playback, const uint8_t bands[16], const uint8_t peaks[16],
                    const MascotViewModel* mascot);

// Pantalla inferior del reproductor (búsqueda, lista, controles, tema, paginador y volver)
// game_on resalta el botón del minijuego mientras se muestra arriba
// Desplaza la letra a mano (píxeles). now: sin animación (arrastrando con el lápiz)
void gfx_lyrics_scroll(float dy, bool now);

void gfx_render_bottom(const PlaybackViewModel* playback, const SearchViewModel* search, bool game_on,
                       bool touch_down, int touch_x, int touch_y);

// Pantalla superior del modo Local: cover flow de álbumes. albums son los índices de
// biblioteca visibles (tras el filtro), pos la posición animada en esa lista y
// playing la posición del álbum que suena (-1 si ninguno).
void gfx_render_coverflow_top(const PlaybackViewModel* playback, const int* albums, int count, float pos, int playing);

// Canciones de los álbumes virtuales "Todas las canciones" (LIB_ALL) y "Favoritos" (LIB_FAV)
void gfx_set_all_songs_count(int n);
void gfx_set_fav_songs_count(int n);
void gfx_set_bg_songs_count(int n);

// Escaneo de la biblioteca en curso: canciones encontradas (-1 = no se está escaneando)
void gfx_set_library_scanning(int found);


// Pantalla superior con el minijuego (energy 0..1: graves de la música)
void gfx_render_game_top(const PlaybackViewModel* playback, const GameState* g, float energy);

// Juego de ritmo: pista con las notas de la canción que suena
void gfx_render_rhythm_top(const PlaybackViewModel* playback, const RhythmState* g, const MascotViewModel* mascot);
void gfx_render_welcome_top(const PlaybackViewModel* playback, const WelcomeViewModel* w, const MascotViewModel* mascot);
void gfx_render_welcome_bottom(const WelcomeViewModel* w, bool touch_down, int touch_x, int touch_y);
void gfx_render_jump_top(const PlaybackViewModel* playback, const RhythmState* g, const MascotViewModel* mascot);
void gfx_render_breakout_top(const PlaybackViewModel* playback, const BreakoutState* g, float energy);

// Pantalla superior de una playlist abierta: carátula, datos y lo que suena
void gfx_render_playlist_top(const PlaylistTopViewModel* pl, const PlaybackViewModel* playback,
                             const MascotViewModel* mascot);

// Carátula de la playlist abierta (textura aparte de la de la pista que suena)
void gfx_set_playlist_cover_rgba(const uint8_t* rgba, int w, int h);
void gfx_clear_playlist_cover(void);

// Diálogo Sí / No sobre la pantalla de abajo
void gfx_render_dialog_bottom(const DialogViewModel* d, bool touch_down, int touch_x, int touch_y);
void gfx_render_sheet_bottom(const SheetViewModel* sh, bool touch_down, int touch_x, int touch_y);

// Pantalla superior del menú: barra de estado y la mascota en grande
void gfx_render_menu_top(const PlaybackViewModel* playback, const MascotViewModel* mascot);

// Pantalla inferior del menú: tarjetas SoundCloud / Local, tema y "sonando ahora"
void gfx_render_menu_bottom(const MenuViewModel* menu, bool touch_down, int touch_x, int touch_y);

// Pantalla de abajo con la configuración (idioma y LED RGB)
void gfx_render_settings_bottom(const SettingsViewModel* s, bool touch_down, int touch_x, int touch_y);
// Pestaña de la cabecera bajo el toque (-1 si ninguna)
int gfx_settings_tab_at(int x, int y);

// Fila de la configuración bajo el punto tocado (-1 si ninguna)
int gfx_settings_row_at(int x, int y);
// Opción tocada dentro de una fila con varias (idioma, L/R; en la de cuentas, 0 = SoundCloud
// y 1 = servidor): 0.., o -1
int gfx_settings_option_at(int row, int x, int y);

// Selector de temas (pantalla inferior): tarjetas con vista previa, 4 por fila
#define THEME_PICK_COLS 4
void gfx_render_themes_bottom(int cursor, bool touch_down, int touch_x, int touch_y);
// Tarjeta bajo el toque (-1 si ninguna)
int gfx_theme_card_at(int x, int y);

// Recibir desde el PC: textura de la cámara (se crea al abrir y se libera al cerrar)
bool gfx_scan_begin(void);
void gfx_scan_end(void);
// Sube un cuadro de 400x240 RGB565 de la cámara a la textura
void gfx_scan_upload(const u16* frame);
void gfx_render_scan_top(const ScanViewModel* vm, const PlaybackViewModel* playback);
void gfx_render_scan_bottom(const ScanViewModel* vm, bool touch_down, int touch_x, int touch_y);

// Finaliza el cuadro actual
void gfx_frame_end(void);

// Carga la carátula decodificada como textura dinámica para Citro2D
void gfx_set_artwork_rgba(const uint8_t* rgba, int w, int h);

// Carátula de una canción local: la del álbum que ya preparó la biblioteca.
// false si todavía no está lista (volver a intentar más tarde).
bool gfx_set_artwork_library(int album);

// Limpia la carátula actual y vuelve al vinilo retro
void gfx_clear_artwork(void);

#endif // GFX_H
