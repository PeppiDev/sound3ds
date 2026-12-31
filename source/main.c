#include <3ds.h>
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "audio.h"
#include "fft.h"
#include "gfx.h"
#include "theme.h"
#include "ui.h"
#include "network.h"
#include "account.h"
#include "qrscan.h"
#include "local.h"
#include "loudness.h"
#include "debuglog.h"
#include "dev.h"
#include "game.h"
#include "library.h"
#include "settings.h"
#include "bg.h"
#include "bgconv.h"
#include "bgstore.h"
#include "i18n.h"
#include "headset.h"
#include "subsonic.h"
#include "bandcamp.h"
#include "favorites.h"
#include "playlists.h"
#include <math.h>

// Tiempo sin tocar nada tras el cual la mascota se duerme
#define MASCOT_SLEEP_MS 10000

// De dónde viene la pista que suena
typedef enum {
    SRC_NONE = 0,
    SRC_SOUNDCLOUD,
    SRC_LOCAL,
    SRC_PLAYLIST,  // canciones de la playlist de SoundCloud abierta
    SRC_LIKES,     // likes de la cuenta conectada
    SRC_FEED       // feed de la cuenta conectada
} TrackSource;

static AppMode s_mode = MODE_MENU;
static TrackSource s_playing_src = SRC_NONE;

// Posición (ms) desde la que arrancó el audio actual tras un adelanto
static uint32_t s_seek_base_ms = 0;

// Se pidió reproducir y todavía no suena audio (para el estado "cargando" de la mascota)
static bool s_waiting_audio = false;

// Reposo con música: con la tapa cerrada (o el interruptor de reposo de la 2DS) la app
// sigue sonando con las pantallas apagadas y solo responde a pausa / anterior / siguiente
static bool s_lid_closed = false;
// Minijuego en la pantalla superior del reproductor: solo avanza mientras se ve
static GameState s_game;
static BreakoutState s_breakout;
static bool s_show_game = false;
static RhythmState s_rhythm;
static bool s_rhythm_on = false;      // el juego de ritmo está a la vista (audio adelantado activo)
static u32 s_rhythm_epoch = 0;
static bool s_lyrics_open = false;       // Local: la letra en vez de la lista
static LyricsViewModel s_lyrics_vm;
// Con la consola cerrada, dos toques del mismo gatillo dentro de este tiempo cambian de
// pista; uno solo pausa
#define DOUBLE_TAP_MS 400
// Modo "Mantener": hay que dejar L o R apretado este tiempo (un roce en el bolsillo no cuenta)
#define LID_HOLD_MS 800
// Modo Buscar con la tapa cerrada: dejar L o R apretado retrocede o adelanta a saltos
#define LID_SEEK_HOLD_MS 600   // cuánto hay que mantener para que empiece
#define LID_SEEK_STEP_MS 650   // lo que suena entre un salto y el siguiente
#define LID_SEEK_SLOW_MS 2500  // si el audio no vuelve (pausa, red lenta), saltar igual
static bool s_ptmu_ok = false;
// Pantalla de configuración (idioma y LED RGB) abierta sobre la pantalla de abajo
static bool s_settings_open = false;
static bool s_themes_open = false;
static int s_theme_cursor = 0;
static SettingsViewModel s_settings_vm;
// Recibir desde el PC: lector de QR de Sound3DS Share (canciones o la cuenta)
#define SCAN_FOUND_ANIM_S 0.45f   // cuánto se muestra "QR detectado" antes de procesarlo
static bool s_scan_open = false;
static bool s_welcome_open = false;
static WelcomeViewModel s_welcome;
static ScanViewModel s_scan_vm;
static char s_scan_text[1024];

// Estáticos: las listas no caben en la pila del hilo principal
static PlaybackViewModel s_playback;
static SearchViewModel s_sc_view;
static SearchViewModel s_local_view;
static SearchResultSet s_sc_results;

// SoundCloud: qué se busca (canciones o playlists) y la playlist abierta
typedef enum { SC_KIND_TRACKS = 0, SC_KIND_PLAYLISTS = 1 } ScKind;
static ScKind s_sc_kind = SC_KIND_TRACKS;
static SearchViewModel s_plr_view;          // resultados de la búsqueda de playlists
static PlaylistResultSet s_plr_results;
static bool s_in_playlist = false;          // se está viendo una playlist abierta
static bool s_pl_loading = false;
static SearchViewModel s_pl_view;           // canciones de la playlist abierta
static PlaylistDetail s_pl;
static PlaylistTopViewModel s_pl_top;
static int s_pl_marks_page = -1;            // página de la playlist con las marcas de descargada al día
static u32 s_marks_gen = 0, s_pl_marks_gen = 0;

// Cuenta conectada: pestañas Buscar / Likes / Playlists / Feed. Cada lista de la
// cuenta se carga de a 50 y pide la página siguiente al llegar al final.
typedef enum { SC_TAB_SEARCH = 0, SC_TAB_LIKES, SC_TAB_PLAYLISTS, SC_TAB_FEED } ScTab;
static ScTab s_sc_tab = SC_TAB_SEARCH;
typedef struct {
    SearchViewModel view;
    bool loading, loaded, appending;
    char next[1024];          // next_href de la API ("" = no hay más)
    int empty_pages;          // páginas seguidas sin nada útil (para no pedir sin fin)
    int marks_page;           // página con las marcas de descargada al día
    u32 marks_gen;
} AccList;
static AccList s_acc[3];      // índice = AccListKind
static SearchResultTrack s_likes_tracks[MAX_LIST_ITEMS];
static SearchResultTrack s_feed_tracks[MAX_LIST_ITEMS];
static PlaylistResult s_accpl_items[MAX_LIST_ITEMS];
static AccPage s_acc_page;
static bool s_account_was_on = false;

static AccListKind tab_list(ScTab t) {
    return t == SC_TAB_LIKES ? ACC_LIST_LIKES : (t == SC_TAB_PLAYLISTS ? ACC_LIST_PLAYLISTS : ACC_LIST_FEED);
}

// Navegador en línea: SoundCloud, el servidor propio (Subsonic) o Bandcamp. Las pestañas
// están con la cuenta de SoundCloud conectada o, en el servidor y Bandcamp, siempre.
static NetSource s_source = NET_SOURCE_SOUNDCLOUD;
#define s_server (s_source == NET_SOURCE_SERVER)
#define s_soundcloud (s_source == NET_SOURCE_SOUNDCLOUD)
static NetSource s_playing_source = NET_SOURCE_SOUNDCLOUD;   // de dónde vino lo que suena
#define s_playing_server (s_playing_source == NET_SOURCE_SERVER)
static char s_playing_id[32] = "";        // id de la canción del servidor que suena
static bool s_playing_starred = false;    // ...y si tiene estrella

static bool tabs_available(void) {
    return s_source == NET_SOURCE_BANDCAMP || (s_server ? subsonic_configured() : account_connected());
}

// Diálogo Sí / No (descargas pendientes de una sesión anterior o desconectar la cuenta)
typedef enum { DLG_PENDING_DOWNLOADS, DLG_DISCONNECT, DLG_DISCONNECT_SERVER, DLG_DISCONNECT_BANDCAMP, DLG_DELETE_PLAYLIST, DLG_DELETE_TRACK,
               DLG_BG_BUSY, DLG_CONV, DLG_CONV_CANCEL, DLG_CONV_DONE, DLG_CONV_RESUME, DLG_BG_CLEAR, DLG_BG_BETA, DLG_BG_BLOCKS } DialogKind;
static DialogKind s_dialog_kind = DLG_PENDING_DOWNLOADS;
static bool s_dialog_open = false;
static DialogViewModel s_dialog;
static MenuViewModel s_menu;
static MascotViewModel s_mascot;

// Música local: todas las pistas escaneadas y la vista filtrada (índice de vista -> pista)
static LocalTrack* s_local_all = NULL;
static int s_local_count = 0;
static bool s_local_scanned = false;
static bool s_local_dirty = false;        // hubo descargas: volver a escanear al entrar
static int s_local_map[LOCAL_MAX_TRACKS];   // fila de la lista -> índice en s_local_all
static int s_local_playing = -1; // índice en s_local_all de la pista local que suena
// Radios en vivo de una playlist (.m3u con direcciones http): en la lista y la cola van
// como LOCAL_RADIO(k), k = posición en la playlist
#define LOCAL_RADIO(k)   (-1000 - (k))
#define IS_LOCAL_RADIO(v) ((v) <= -1000)
#define LOCAL_RADIO_K(v) (-1000 - (v))
static int s_radio_k = -1;        // radio que suena (posición en su playlist), -1 = ninguna
static int s_radio_pl = -1;       // playlist de esa radio
static char s_local_filter[64] = "";

// Cover flow: álbumes visibles (los que tienen pistas que coinciden con el filtro),
// el enfocado y su posición animada
static int s_vis_albums[LIB_MAX_ALBUMS + 3 + PLAYLISTS_MAX];   // + Todas, Favoritos y las playlists propias
static int s_vis_count = 0;
static int s_cf_index = 0;
static float s_cf_pos = 0.0f;

// Cola de reproducción local: las pistas del álbum desde el que se eligió la canción
static int s_local_queue[LOCAL_MAX_TRACKS];
static int s_local_queue_n = 0;
static int s_local_queue_pos = -1;
static int s_heavy_skips = 0;      // FLAC pesados saltados seguidos (corta la cadena)
static int s_local_from_all = 0;   // la cola es un álbum virtual (LIB_ALL, LIB_FAV o una playlist propia) o 0

// Menú de opciones de las playlists propias (abajo)
typedef enum { SHEET_ADD_TO, SHEET_IN_PLAYLIST, SHEET_BG_MUSIC, SHEET_BG_PICK } SheetKind;
static SheetViewModel s_sheet;
static bool s_sheet_open = false;
static SheetKind s_sheet_kind = SHEET_ADD_TO;
static int s_sheet_track = -1;      // canción (índice en s_local_all); -1 si no hay
static int s_sheet_playlist = -1;   // playlist enfocada en el cover flow (SHEET_IN_PLAYLIST)
static int s_sheet_bg_item = -1;       // fila "Usar esta lista en segundo plano" (-1: no está)
static int s_sheet_bg_del_item = -1;   // fila "Borrar su versión de segundo plano" (-1: no está)
static bool s_show_bg_album = false;   // el cover flow muestra LIB_BG (se pide en Configuración)
static int s_sheet_delete_item = -1;   // fila "Borrar la canción de la SD" en SHEET_ADD_TO (-1: no está)
static char s_delete_path[256];        // canción que espera la confirmación para borrarse

// Ruta -> índice en s_local_all (las playlists guardan rutas)
static TrackHash s_path_hash;

static int find_local_track(const char* path) {
    return s_local_count > 0 ? localdb_hash_find(&s_path_hash, s_local_all, path, local_path_key(path)) : -1;
}

// Mensaje temporal en pantalla (errores de búsqueda o de stream)
static void set_status(const char* msg) {
    snprintf(s_playback.status_msg, sizeof(s_playback.status_msg), "%.95s", msg);
    s_playback.status_until = osGetTime() + 6000;
}

static void bg_toggle(bool start);
static void open_dialog(DialogKind kind, const char* title, const char* body, const char* yes, const char* no);
static void open_bg_music_sheet(void);
static void open_bg_pick_sheet(void);

static SearchViewModel* view_for(TrackSource src) {
    if (src == SRC_LOCAL) return &s_local_view;
    if (src == SRC_PLAYLIST) return &s_pl_view;
    if (src == SRC_LIKES) return &s_acc[ACC_LIST_LIKES].view;
    if (src == SRC_FEED) return &s_acc[ACC_LIST_FEED].view;
    return &s_sc_view;
}

static TrackSource source_of_mode(AppMode mode) {
    if (mode == MODE_LOCAL) return SRC_LOCAL;
    if (s_in_playlist) return SRC_PLAYLIST;
    if (s_sc_tab == SC_TAB_LIKES) return SRC_LIKES;
    if (s_sc_tab == SC_TAB_FEED) return SRC_FEED;
    return SRC_SOUNDCLOUD;
}

// En SoundCloud se muestran los resultados de playlists (para abrir una, no para reproducir)
static bool showing_playlist_results(void) {
    return s_mode == MODE_SOUNDCLOUD && !s_in_playlist &&
           ((s_sc_tab == SC_TAB_SEARCH && s_sc_kind == SC_KIND_PLAYLISTS) || s_sc_tab == SC_TAB_PLAYLISTS);
}

// La lista que se ve abajo
static SearchViewModel* shown_view(void) {
    if (s_mode == MODE_LOCAL) return &s_local_view;
    if (s_in_playlist) return &s_pl_view;
    if (s_sc_tab != SC_TAB_SEARCH) return &s_acc[tab_list(s_sc_tab)].view;
    return s_sc_kind == SC_KIND_PLAYLISTS ? &s_plr_view : &s_sc_view;
}

// Pista de SoundCloud de una lista (búsqueda o playlist abierta)
static const SearchResultTrack* sc_track(TrackSource src, int idx) {
    if (src == SRC_PLAYLIST) return &s_pl.tracks[idx];
    if (src == SRC_LIKES) return &s_likes_tracks[idx];
    if (src == SRC_FEED) return &s_feed_tracks[idx];
    return &s_sc_results.tracks[idx];
}

static void clear_selection(void) {
    s_sc_view.selected_index = -1;
    s_pl_view.selected_index = -1;
    s_acc[ACC_LIST_LIKES].view.selected_index = -1;
    s_acc[ACC_LIST_FEED].view.selected_index = -1;
}

static void stop_sources(void) {
    network_stop_stream();
    local_stop_stream();
}

static bool source_streaming(void) {
    return network_is_streaming() || local_is_streaming();
}

static bool contains_ci(const char* hay, const char* needle) {
    size_t n = strlen(needle);
    if (n == 0) return true;
    for (; *hay; hay++) {
        size_t i = 0;
        while (i < n && hay[i] && tolower((unsigned char)hay[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == n) return true;
    }
    return false;
}

static bool track_matches(const LocalTrack* t, const char* filter) {
    return contains_ci(t->title, filter) || contains_ci(t->artist, filter) || contains_ci(t->album, filter);
}

// Texto de una fila de la lista Local: se lee de la biblioteca, sin copiarlo
static void local_row_text(int idx, const char** title, const char** artist) {
    if (IS_LOCAL_RADIO(s_local_map[idx])) {
        int focus = s_vis_count > 0 ? s_vis_albums[s_cf_index] : 0;
        int p = LIB_IS_PL(focus) ? LIB_PL_INDEX(focus) : -1, k = LOCAL_RADIO_K(s_local_map[idx]);
        const char* label = playlists_song_label(p, k);
        *title = label[0] ? label : playlists_song(p, k);
        *artist = L("Radio en vivo");
        return;
    }
    const LocalTrack* t = &s_local_all[s_local_map[idx]];
    *title = t->title;
    *artist = t->artist;
}

// ¿Tiene versión liviana para el segundo plano?
static bool track_bg_ready(const LocalTrack* t) {
    return bgstore_has(bgstore_key(t->path, t->file_size));
}

static bool local_row_bg(int idx) {
    return !IS_LOCAL_RADIO(s_local_map[idx]) && track_bg_ready(&s_local_all[s_local_map[idx]]);
}

// Lista de abajo: las pistas del álbum enfocado que coinciden con el filtro
static void local_fill_album_view(void) {
    SearchViewModel* v = &s_local_view;
    int n = 0;
    v->selected_index = -1;
    int focus = s_vis_count > 0 ? s_vis_albums[s_cf_index] : 0;
    if (s_vis_count > 0 && LIB_IS_PL(focus)) {
        // Playlist propia: sus canciones en su orden (las que ya no están en la SD se saltan)
        int p = LIB_PL_INDEX(focus);
        for (int k = 0; k < playlists_size(p) && n < LOCAL_MAX_TRACKS; k++) {
            const char* song = playlists_song(p, k);
            if (playlists_is_url(song)) {
                if (!contains_ci(playlists_song_label(p, k), s_local_filter) && !contains_ci(song, s_local_filter))
                    continue;
                s_local_map[n] = LOCAL_RADIO(k);
                if (s_radio_k == k && s_radio_pl == p && s_playing_src == SRC_LOCAL) v->selected_index = n;
                n++;
                continue;
            }
            int i = find_local_track(song);
            if (i < 0 || !track_matches(&s_local_all[i], s_local_filter)) continue;
            s_local_map[n] = i;
            if (i == s_local_playing && s_playing_src == SRC_LOCAL && s_local_from_all == focus) v->selected_index = n;
            n++;
        }
        v->total_results = n;
        v->cursor = v->selected_index >= 0 ? v->selected_index : 0;
        v->page = v->cursor / LIST_ROWS;
        snprintf(v->empty_msg, sizeof(v->empty_msg), "%s",
                 playlists_size(p) == 0 ? "Playlist vacía: agrega canciones con Y" : "Nada coincide con el filtro");
        return;
    }
    bool all = s_vis_count > 0 && focus < 0;   // Todas las canciones o Favoritos
    bool fav = all && focus == LIB_FAV, bg = all && focus == LIB_BG;
    const LibAlbum* a = s_vis_count > 0 && !all ? library_album(focus) : NULL;
    int first = all ? 0 : (a ? a->first : 0), end = all ? s_local_count : (a ? a->first + a->count : 0);
    for (int i = first; i < end && n < LOCAL_MAX_TRACKS; i++) {
        const LocalTrack* t = &s_local_all[i];
        if (!track_matches(t, s_local_filter) || (fav && !favorites_has_track(t)) || (bg && !track_bg_ready(t))) continue;
        s_local_map[n] = i;
        if (i == s_local_playing && s_playing_src == SRC_LOCAL) v->selected_index = n;
        n++;
    }
    v->total_results = n;
    v->cursor = v->selected_index >= 0 ? v->selected_index : 0;
    v->page = v->cursor / LIST_ROWS;
    snprintf(v->empty_msg, sizeof(v->empty_msg), "%s",
             !s_local_scanned ? "Leyendo tu música..."
             : s_local_count == 0 ? "Copia tus MP3 a " LOCAL_MUSIC_HINT : "Nada coincide con el filtro");
}

// Álbumes que tienen alguna pista que coincide con el filtro
static void local_apply_filter(const char* filter) {
    int keep = s_vis_count > 0 ? s_vis_albums[s_cf_index] : -1;
    snprintf(s_local_filter, sizeof(s_local_filter), "%s", filter);
    snprintf(s_local_view.query, sizeof(s_local_view.query), "%s", filter);
    int all_n = 0, fav_n = 0, bg_n = 0;
    for (int i = 0; i < s_local_count; i++) {
        if (!track_matches(&s_local_all[i], filter)) continue;
        all_n++;
        fav_n += favorites_has_track(&s_local_all[i]);
        if (s_show_bg_album) bg_n += track_bg_ready(&s_local_all[i]);
    }
    gfx_set_all_songs_count(all_n);
    gfx_set_fav_songs_count(fav_n);
    gfx_set_bg_songs_count(bg_n);

    // Álbumes con alguna pista que coincide, después de los virtuales: "Todas las
    // canciones" (si hay más de un álbum) y "Favoritos" (si hay alguna con estrella)
    int real = 0;
    for (int al = 0; al < library_album_count(); al++) {
        const LibAlbum* a = library_album(al);
        bool any = false;
        for (int i = a->first; i < a->first + a->count && !any; i++) any = track_matches(&s_local_all[i], filter);
        if (any) real++;
    }
    s_vis_count = 0;
    if (real > 1) s_vis_albums[s_vis_count++] = LIB_ALL;
    if (fav_n > 0) s_vis_albums[s_vis_count++] = LIB_FAV;
    if (bg_n > 0) s_vis_albums[s_vis_count++] = LIB_BG;
    // Playlists propias (las vacías también, salvo con filtro)
    for (int p = 0; p < playlists_count(); p++) {
        bool show = !filter[0];
        for (int k = 0; k < playlists_size(p) && !show; k++) {
            if (playlists_is_url(playlists_song(p, k))) {
                show = contains_ci(playlists_song_label(p, k), filter);
                continue;
            }
            int i = find_local_track(playlists_song(p, k));
            show = i >= 0 && track_matches(&s_local_all[i], filter);
        }
        if (show) s_vis_albums[s_vis_count++] = LIB_PL(p);
    }
    for (int al = 0; al < library_album_count(); al++) {
        const LibAlbum* a = library_album(al);
        bool any = false;
        for (int i = a->first; i < a->first + a->count && !any; i++) any = track_matches(&s_local_all[i], filter);
        if (any) s_vis_albums[s_vis_count++] = al;
    }
    // Queda enfocado el mismo álbum si sigue visible
    s_cf_index = 0;
    for (int i = 0; i < s_vis_count; i++)
        if (s_vis_albums[i] == keep) s_cf_index = i;
    s_cf_pos = (float)s_cf_index;
    local_fill_album_view();
}

// Cambia de álbum en el cover flow; al pasar del último vuelve al primero (y al revés).
// En la vuelta la animación parte del lado de afuera, así se ve un solo paso.
static void local_change_album(int step) {
    if (s_vis_count < 2) return;
    int idx = s_cf_index + step;
    if (idx < 0) {
        idx = s_vis_count - 1;
        s_cf_pos = (float)s_vis_count;
    } else if (idx >= s_vis_count) {
        idx = 0;
        s_cf_pos = -1.0f;
    }
    s_cf_index = idx;
    local_fill_album_view();
}

// Posición en el cover flow del álbum que suena (-1 si no es visible)
static int local_playing_vis(void) {
    if (s_playing_src != SRC_LOCAL || s_local_playing < 0) return -1;
    int al = s_local_from_all ? s_local_from_all : library_album_of_track(s_local_playing);
    for (int i = 0; i < s_vis_count; i++)
        if (s_vis_albums[i] == al) return i;
    return -1;
}

// Búsqueda de canciones en segundo plano (localscan.c): el hilo publica listas cada vez más
// completas y aquí se reemplaza la que se ve, sin perder el lugar ni lo que suena.
static Thread s_scan_thread = NULL;
static volatile bool s_scan_done = false;
static bool s_scan_announce = false;   // al terminar, avisar cuántas canciones hay
static bool s_left_out_told = false;   // ya se avisó que hay canciones que no caben
static u64 s_last_input_ms = 0;        // último botón o toque

static void scan_worker(void* arg) {
    (void)arg;
    local_scan(true);
    s_scan_done = true;
}

// Letra de la canción local que suena: pedirla al cambiar y mostrarla en Local
static void lyrics_tick(void) {
    bool song = s_playing_src == SRC_LOCAL && s_radio_k < 0 && s_local_playing >= 0 && s_local_playing < s_local_count;
    lyrics_request(song ? s_local_all[s_local_playing].path : "");
    lyrics_poll();
    loudness_poll();
    s_lyrics_vm.ly = lyrics_current();
    s_lyrics_vm.generation = lyrics_generation();
    s_lyrics_vm.loading = lyrics_loading();
    s_lyrics_vm.shift_ms = lyrics_shift();
    s_lyrics_vm.has_song = song;
    s_local_view.lyrics_btn = s_lyrics_vm.ly != NULL;
    s_local_view.lyrics = s_lyrics_open ? &s_lyrics_vm : NULL;
}

// Moverla a mano: arrastrando con el lápiz, o con la cruceta o el analógico apretados.
// El analógico hacia arriba la abre.
// Local: qué se ve arriba. Con el visualizador elegido, las carátulas vuelven unos segundos
// cada vez que se cambia de álbum (si no, no se sabría cuál es)
#define CF_PEEK_MS 3500
static bool local_shows_player(void) {
    static int last = -1;
    static u64 moved = 0;
    if (s_cf_index != last) {
        if (last >= 0) moved = osGetTime();
        last = s_cf_index;
    }
    return g_settings.local_viz && s_playing_src != SRC_NONE && osGetTime() - moved > CF_PEEK_MS;
}

// Analógico hacia abajo en Local: alternar carátulas y visualizador
static void local_top_input(void) {
    static bool was_down = true;
    circlePosition cp;
    hidCircleRead(&cp);
    bool down = cp.dy < -100 && abs(cp.dx) < 70;
    if (down && !was_down && !s_lyrics_open && !s_show_game) {
        g_settings.local_viz = !g_settings.local_viz;
        settings_save();
        if (g_settings.local_viz && s_playing_src == SRC_NONE) set_status("El visualizador aparece al reproducir");
    }
    was_down = down || s_lyrics_open;
}

static void lyrics_input(u32 kDown, u32 kHeld, touchPosition touch, float dt) {
    static bool dragging = false, cpad_up = true;
    static int last_y = 0;
    static float held = 0;
    circlePosition cp;
    hidCircleRead(&cp);
    bool up = cp.dy > 100 && abs(cp.dx) < 70;
    if (!s_lyrics_open) {
        if (up && !cpad_up && s_lyrics_vm.ly && !s_show_game) s_lyrics_open = true;
        cpad_up = up;
        dragging = false;
        return;
    }
    if ((kDown & KEY_TOUCH) && touch.py >= LYRICS_AREA_Y && touch.py < LYRICS_AREA_Y + LYRICS_AREA_H) {
        dragging = true;
        last_y = touch.py;
    } else if (dragging && (kHeld & KEY_TOUCH)) {
        if (touch.py != last_y) gfx_lyrics_scroll((float)(last_y - touch.py), true);
        last_y = touch.py;
    } else {
        dragging = false;
    }
    u32 dir = kHeld & (KEY_DUP | KEY_DDOWN);
    held = dir ? held + dt : 0;
    if (held > 0.35f) gfx_lyrics_scroll(dir & KEY_DUP ? -150.0f * dt : 150.0f * dt, false);
    // Hasta soltar el analógico, el gesto que la abrió no la mueve
    if (abs(cp.dy) < 40) cpad_up = false;
    else if (!cpad_up && !s_show_game) gfx_lyrics_scroll(-cp.dy * dt, false);
}

static void local_rescan(void);
static void local_rescan_poll(void);

static void enter_mode(AppMode mode) {
    // "Listas para segundo plano" es una visita: al salir de Local deja de mostrarse
    if (mode != MODE_LOCAL && s_show_bg_album) {
        s_show_bg_album = false;
        if (s_local_scanned) local_apply_filter(s_local_filter);
    }
    s_mode = mode;
    if (mode == MODE_LOCAL && (!s_local_scanned || s_local_dirty)) {
        // Primera vez: si el escaneo del inicio sigue en curso se muestra el avance
        if (!s_local_scanned) s_scan_announce = true;
        if (s_local_dirty || !s_scan_thread) local_rescan();
    }
}

// Marca en la lista de SoundCloud las pistas que ya están en la SD
static void refresh_saved_marks(void) {
    if (s_source == NET_SOURCE_BANDCAMP) return;
    for (int i = 0; i < s_sc_view.total_results; i++)
        s_sc_view.result_saved[i] = network_download_exists(&s_sc_results.tracks[i]);
}

// El segundo plano y la app sonarían a la vez (usan salidas de audio distintas). Con el
// módulo activo no se reproduce aquí: se avisa y se ofrece detenerlo y tocar lo pedido.
typedef enum { PEND_NONE, PEND_TRACK, PEND_LOCAL, PEND_TOGGLE } PendingPlay;
static PendingPlay s_pending_play = PEND_NONE;
static TrackSource s_pending_src;
static int s_pending_idx;
#ifdef SOUND3DS_AUTOTEST
static bool s_fake_bg = false;   // el emulador no puede correr el módulo
#endif

static bool bg_blocks_play(PendingPlay what, TrackSource src, int idx) {
    bool on = bg_running();
#ifdef SOUND3DS_AUTOTEST
    on = on || s_fake_bg;
#endif
    if (!on) return false;
    s_pending_play = what;
    s_pending_src = src;
    s_pending_idx = idx;
    open_dialog(DLG_BG_BLOCKS, "El segundo plano está activo",
                "Las dos músicas sonarían a la vez. ¿Detenerlo y escuchar aquí?", "Detener", "Cancelar");
    return true;
}

static void finish_start(bool started) {
    if (!started) {
        s_playback.is_playing = false;
        s_playback.stream_error = true;
        set_status("No se pudo iniciar la pista");
        return;
    }
    audio_play();
    s_playback.is_playing = true;
    s_waiting_audio = true;
}

// Reproduce la posición `pos` de la cola local
// Carátula de la canción local que suena (la del álbum, preparada por la biblioteca):
// se pide hasta que esté lista
static int s_local_art_album = -1;
static u32 s_local_art_gen = 0;

static void update_local_artwork(void) {
    if (s_local_art_album < 0) return;
    if (s_local_art_gen != library_generation()) {
        // Se reconstruyó la biblioteca: el álbum puede tener otro índice
        s_local_art_album = s_local_playing >= 0 ? library_album_of_track(s_local_playing) : -1;
        s_local_art_gen = library_generation();
        if (s_local_art_album < 0) return;
    }
    if (gfx_set_artwork_library(s_local_art_album)) s_local_art_album = -1;
}

// ---------------------------------------------------------------------------
// Aleatorio y repetir
// ---------------------------------------------------------------------------

// Aleatorio: se recorren las posiciones de la lista sin repetir hasta agotarlas, y el
// historial permite volver atrás por el mismo camino
#define SHUF_HIST 256
static u8 s_shuf_played[LOCAL_MAX_TRACKS];
static int s_shuf_hist[SHUF_HIST];
static int s_shuf_hist_n = 0;
static bool s_auto_pick = false;   // la pista la eligió play_step, no el usuario
static bool s_list_ended = false;  // se terminó la lista sin repetir: Play vuelve a empezar

static void shuffle_reset(void) {
    memset(s_shuf_played, 0, sizeof(s_shuf_played));
    s_shuf_hist_n = 0;
}

static void shuffle_note(int pos) {
    if (pos < 0 || pos >= LOCAL_MAX_TRACKS) return;
    s_shuf_played[pos] = 1;
    if (s_shuf_hist_n == SHUF_HIST) {
        memmove(s_shuf_hist, s_shuf_hist + 1, (SHUF_HIST - 1) * sizeof(int));
        s_shuf_hist_n--;
    }
    s_shuf_hist[s_shuf_hist_n++] = pos;
}

// Llamado al empezar cualquier pista: si la eligió el usuario, el aleatorio arranca de nuevo
static void play_started(int pos) {
    s_list_ended = false;
    if (s_auto_pick) return;
    shuffle_reset();
    shuffle_note(pos);
}

// Una posición al azar que no haya sonado (cur excluida). Si ya sonaron todas y se
// permite, empieza otra vuelta; si no, -1.
static int shuffle_pick(int n, int cur, bool allow_restart) {
    if (n > LOCAL_MAX_TRACKS) n = LOCAL_MAX_TRACKS;
    int left = 0;
    for (int i = 0; i < n; i++)
        if (!s_shuf_played[i] && i != cur) left++;
    if (left == 0) {
        if (!allow_restart) return -1;
        if (n == 1) return 0;
        memset(s_shuf_played, 0, n);
        left = n - (cur >= 0 && cur < n ? 1 : 0);
        if (left <= 0) return -1;
    }
    int r = rand() % left;
    for (int i = 0; i < n; i++)
        if (!s_shuf_played[i] && i != cur && r-- == 0) return i;
    return -1;
}

// Cola local con toda la biblioteca que coincide con el filtro; devuelve la posición de track
static int local_queue_library(int track, bool only_fav) {
    int n = 0, pos = 0;
    for (int i = 0; i < s_local_count && n < LOCAL_MAX_TRACKS; i++) {
        if (!track_matches(&s_local_all[i], s_local_filter)) continue;
        if (only_fav && !favorites_has_track(&s_local_all[i]) && i != track) continue;
        if (i == track) pos = n;
        s_local_queue[n++] = i;
    }
    s_local_queue_n = n;
    return pos;
}

static void play_radio(int pos);

// Gapless: posición de la cola que el lector ya encadenó y aún no se oye
static int s_gapless_pos = -1;
static u32 s_gapless_seen = 0;   // valor de audio_track_changes ya atendido

static void gapless_reset(void) {
    s_gapless_pos = -1;
    s_gapless_seen = 0;
}

// Muestra en pantalla la pista `pos` de la cola local (título, carátula, duración y
// la fila resaltada) sin tocar el audio
static void show_local_track(int pos) {
    clear_selection();
    s_radio_k = -1;
    s_local_queue_pos = pos;
    s_local_playing = s_local_queue[pos];
    const LocalTrack* t = &s_local_all[s_local_playing];
    s_playing_src = SRC_LOCAL;
    s_seek_base_ms = 0;
    s_playback.stream_error = false;
    snprintf(s_playback.title, sizeof(s_playback.title), "%s", t->title);
    snprintf(s_playback.artist, sizeof(s_playback.artist), "%s", t->artist);
    s_playback.elapsed_ms = 0;
    gfx_clear_artwork();
    network_artwork_async(NULL);
    s_playback.artwork_loading = false;
    s_local_art_album = library_album_of_track(s_local_playing);
    s_local_art_gen = library_generation();
    update_local_artwork();
    s_playback.duration_ms = t->duration_ms ? t->duration_ms : local_estimate_duration_ms(t->path);

    // Resaltar la fila si el álbum que suena es el que se está viendo
    SearchViewModel* v = &s_local_view;
    v->selected_index = -1;
    for (int r = 0; r < v->total_results; r++)
        if (s_local_map[r] == s_local_playing) {
            v->selected_index = r;
            v->cursor = r;
            v->page = r / LIST_ROWS;
        }
}

// ---------------------------------------------------------------------------
// Lista nueva de la búsqueda en segundo plano
// ---------------------------------------------------------------------------

static int cmp_int(const void* a, const void* b) {
    return *(const int*)a - *(const int*)b;
}

// Lleva la cola a la lista nueva (remap: índice viejo -> nuevo, -1 si ya no está), con las
// canciones que el aleatorio ya tocó. La lista vieja tenía old_count canciones.
static void queue_remap(const int* remap, int old_count, int playing_album_count) {
    int n = s_local_queue_n, playing = s_local_playing;
    int* pos = (int*)malloc((size_t)(n + s_local_count + 1) * sizeof(int));   // posición vieja -> nueva
    if (!pos) {
        s_local_queue_n = 0;
        s_local_queue_pos = -1;
        shuffle_reset();
        return;
    }
    bool ordered = !LIB_IS_PL(s_local_from_all);   // un álbum o Todas: siguen el orden de la lista
    bool whole_album = s_local_from_all == 0 && n == playing_album_count;
    bool whole_library = s_local_from_all == LIB_ALL && n == old_count;
    static u8 played[LOCAL_MAX_TRACKS];

    if (!ordered || playing < 0) {
        int m = 0;
        memset(played, 0, sizeof(played));
        for (int i = 0; i < n; i++) {
            int v = s_local_queue[i];
            if (!IS_LOCAL_RADIO(v)) v = remap[v];
            pos[i] = v == -1 ? -1 : m;
            if (v == -1) continue;
            played[m] = s_shuf_played[i];
            s_local_queue[m++] = v;
        }
        s_local_queue_n = m;
    } else {
        // played e inverse van por canción mientras se ordena la cola
        int* inverse = pos + n;
        for (int i = 0; i < n; i++) pos[i] = remap[s_local_queue[i]];
        memset(played, 0, sizeof(played));
        for (int i = 0; i < n; i++) if (pos[i] >= 0) played[pos[i]] = s_shuf_played[i];
        int m = 0;
        if (whole_album || whole_library) {
            const LibAlbum* a = whole_album ? library_album(library_album_of_track(playing)) : NULL;
            int first = a ? a->first : 0, count = a ? a->count : s_local_count;
            for (int k = 0; k < count; k++) s_local_queue[m++] = first + k;
        } else {
            for (int i = 0; i < n; i++) if (pos[i] >= 0) s_local_queue[m++] = pos[i];
            qsort(s_local_queue, (size_t)m, sizeof(int), cmp_int);
        }
        s_local_queue_n = m;
        for (int i = 0; i < s_local_count; i++) inverse[i] = -1;
        for (int i = 0; i < m; i++) {
            inverse[s_local_queue[i]] = i;
            s_shuf_played[i] = played[s_local_queue[i]];
        }
        memcpy(played, s_shuf_played, (size_t)m);
        memset(played + m, 0, sizeof(played) - (size_t)m);
        for (int i = 0; i < n; i++) if (pos[i] >= 0) pos[i] = inverse[pos[i]];
    }
    memcpy(s_shuf_played, played, sizeof(played));

    int h = 0;
    for (int i = 0; i < s_shuf_hist_n; i++) {
        int v = s_shuf_hist[i] < n ? pos[s_shuf_hist[i]] : -1;
        if (v >= 0) s_shuf_hist[h++] = v;
    }
    s_shuf_hist_n = h;
    s_local_queue_pos = s_local_queue_pos >= 0 && s_local_queue_pos < n ? pos[s_local_queue_pos] : -1;
    if (s_gapless_pos >= 0) s_gapless_pos = s_gapless_pos < n ? pos[s_gapless_pos] : -1;
    free(pos);
}

// Reemplaza la lista de Local (queda como dueño de `tracks`). Conserva el álbum y la canción
// enfocados, la cola y lo que suena; las posiciones se buscan de nuevo por ruta.
static void local_apply_list(LocalTrack* tracks, int count) {
    SearchViewModel* v = &s_local_view;
    LocalTrack* old = s_local_all;
    int old_count = s_local_count;

    // Dónde estaba el usuario
    int focus = s_vis_count > 0 ? s_vis_albums[s_cf_index] : 0;
    const char* focus_name = s_vis_count > 0 && focus >= 0 ? library_album(focus)->name : NULL;
    int row = v->cursor, page_ahead = v->page - v->cursor / LIST_ROWS;
    bool at_top = row == 0 && v->page == 0;
    const char* row_path = NULL;
    int row_radio = 0;
    if (row >= 0 && row < v->total_results) {
        if (IS_LOCAL_RADIO(s_local_map[row])) row_radio = s_local_map[row];
        else row_path = old[s_local_map[row]].path;
    }
    int playing_album = s_local_playing >= 0 ? library_album_of_track(s_local_playing) : -1;
    int playing_album_count = playing_album >= 0 ? library_album(playing_album)->count : 0;
    u32 playing_cover = library_cover_key(playing_album);

    s_local_all = tracks;
    s_local_count = count;
    library_build(s_local_all, s_local_count);
    localdb_hash_build(&s_path_hash, s_local_all, s_local_count);

    int* remap = (int*)malloc((size_t)(old_count + 1) * sizeof(int));
    for (int i = 0; remap && i < old_count; i++)
        remap[i] = localdb_hash_find(&s_path_hash, s_local_all, old[i].path, old[i].key);
    if (remap && (s_local_playing < 0 || remap[s_local_playing] >= 0)) {
        if (s_local_playing >= 0) s_local_playing = remap[s_local_playing];
        queue_remap(remap, old_count, playing_album_count);
    } else {   // la que sonaba ya no está
        s_local_playing = -1;
        s_local_queue_n = 0;
        s_local_queue_pos = -1;
        gapless_reset();
        shuffle_reset();
    }
    free(remap);
    free(old);
    bool first = !s_local_scanned;
    s_local_scanned = true;

    local_apply_filter(s_local_filter);
    if (!first && s_vis_count > 0) {
        int want = focus;
        if (focus_name) {   // un álbum: por nombre, o el de la canción enfocada
            int t = row_path ? find_local_track(row_path) : -1;
            want = t >= 0 ? library_album_of_track(t) : -1;
            for (int al = 0; al < library_album_count(); al++)
                if (strcasecmp(library_album(al)->name, focus_name) == 0) { want = al; break; }
        }
        float moving = s_cf_pos - (float)s_cf_index;
        s_cf_index = 0;
        for (int i = 0; i < s_vis_count; i++) if (s_vis_albums[i] == want) s_cf_index = i;
        s_cf_pos = (float)s_cf_index + (fabsf(moving) < 1.0f ? moving : 0.0f);
        local_fill_album_view();
        int at = at_top ? 0 : -1;
        int row_track = row_path ? find_local_track(row_path) : -1;
        for (int r = 0; r < v->total_results && at < 0; r++)
            if ((row_radio && s_local_map[r] == row_radio) || (row_track >= 0 && s_local_map[r] == row_track)) at = r;
        if (at < 0) at = row < v->total_results ? row : v->total_results > 0 ? v->total_results - 1 : 0;
        v->cursor = at;
        v->page = at / LIST_ROWS + page_ahead;
        int last = v->total_results > 0 ? (v->total_results - 1) / LIST_ROWS : 0;
        if (v->page > last) v->page = last;
        if (v->page < 0) v->page = 0;
    }
    if (s_vis_count > 0 && s_vis_albums[s_cf_index] >= 0) library_set_focus(s_vis_albums[s_cf_index]);

    // La carátula de lo que suena, si recién ahora se conoce
    if (s_playing_src == SRC_LOCAL && s_local_playing >= 0) {
        int al = library_album_of_track(s_local_playing);
        if (library_cover_key(al) != playing_cover) {
            s_local_art_album = al;
            s_local_art_gen = library_generation();
        }
    }
    gfx_set_library_scanning(-1);
}

// Quita una canción de la lista sin esperar a la búsqueda
static void local_remove_track(int idx) {
    if (idx < 0 || idx >= s_local_count) return;
    LocalTrack* t = (LocalTrack*)malloc((size_t)s_local_count * sizeof(LocalTrack));
    if (!t) return;
    memcpy(t, s_local_all, (size_t)idx * sizeof(LocalTrack));
    memcpy(t + idx, s_local_all + idx + 1, (size_t)(s_local_count - idx - 1) * sizeof(LocalTrack));
    local_apply_list(t, s_local_count - 1);
}

// Pide buscar canciones en la SD (al abrir la app o tras descargar)
static void local_rescan(void) {
    s_local_dirty = false;
    if (s_scan_thread) {
        local_scan_again();
        return;
    }
    s_scan_done = false;
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    // Menos prioridad que la interfaz y el audio: la música y las animaciones siguen fluidas
    s_scan_thread = threadCreate(scan_worker, NULL, 64 * 1024, prio + 2 > 0x3F ? 0x3F : prio + 2, -2, false);
    if (!s_scan_thread) local_scan(false);   // sin hilo: espera, y la lista se recoge en el próximo cuadro
}

// Lo que el usuario tiene a la vista se lee primero
static void local_send_focus(void) {
    static u64 last = 0;
    if (local_scan_pending() == 0 || osGetTime() - last < 120) return;
    last = osGetTime();
    const char* want[LOCAL_FOCUS_MAX];
    int n = 0;
    if (s_playing_src == SRC_LOCAL && s_local_playing >= 0) want[n++] = s_local_all[s_local_playing].path;
    // La página que se ve, la siguiente y la anterior
    const SearchViewModel* v = &s_local_view;
    static const int pages[3] = { 0, 1, -1 };
    for (int k = 0; k < 3; k++)
        for (int r = 0; r < LIST_ROWS && n < LOCAL_FOCUS_MAX; r++) {
            int i = (v->page + pages[k]) * LIST_ROWS + r;
            if (i < 0 || i >= v->total_results || IS_LOCAL_RADIO(s_local_map[i])) continue;
            const LocalTrack* t = &s_local_all[s_local_map[i]];
            if (t->pending) want[n++] = t->path;
        }
    // Y una canción de cada álbum vecino, por su carátula
    for (int d = 1; d <= 3; d++)
        for (int side = -1; side <= 1; side += 2) {
            int i = s_cf_index + d * side;
            if (i < 0 || i >= s_vis_count || s_vis_albums[i] < 0 || n >= LOCAL_FOCUS_MAX) continue;
            const LocalTrack* t = &s_local_all[library_album(s_vis_albums[i])->first];
            if (t->pending) want[n++] = t->path;
        }
    local_scan_focus(want, n);
}

// Canciones recién leídas: se completan en su lugar, sin reordenar la lista
static void local_apply_patches(void) {
    LocalTrack got[16];
    int n = local_scan_patches(got, 16);
    for (int k = 0; k < n; k++) {
        int i = localdb_hash_find(&s_path_hash, s_local_all, got[k].path, got[k].key);
        if (i < 0) continue;
        LocalTrack* t = &s_local_all[i];
        const char *album = t->album, *album_artist = t->album_artist;   // con ellos está agrupada
        *t = got[k];
        t->album = album;
        t->album_artist = album_artist;
        bool art = library_track_updated(i, t);
        if (s_playing_src != SRC_LOCAL || s_local_playing < 0) continue;
        if (i == s_local_playing) {
            snprintf(s_playback.title, sizeof(s_playback.title), "%s", t->title);
            snprintf(s_playback.artist, sizeof(s_playback.artist), "%s", t->artist);
            if (t->duration_ms) s_playback.duration_ms = t->duration_ms;
        }
        if (art && library_album_of_track(i) == library_album_of_track(s_local_playing)) {
            s_local_art_album = library_album_of_track(i);
            s_local_art_gen = library_generation();
        }
    }
}

// Llamar en cada cuadro
static void local_rescan_poll(void) {
    if (s_local_scanned) {
        local_apply_patches();
        local_send_focus();
    }
    // La lista nueva espera a que el usuario suelte los botones y cierre los diálogos, que
    // guardan posiciones de la actual. La definitiva entra en la primera pausa corta: esperar más
    // dejaba los álbumes supuestos mientras no parara de moverse (10 s en la 2DS)
    u32 quiet = s_scan_done ? 400 : 1500;
    bool busy = s_dialog_open || s_sheet_open || (s_mode == MODE_LOCAL && osGetTime() - s_last_input_ms < quiet);
    if (local_scan_ready() && (!s_local_scanned || !busy)) {
        LocalTrack* t = NULL;
        int n = 0;
        if (local_scan_take(&t, &n)) local_apply_list(t, n);
    }
    int out = local_scan_left_out();
    if (out > 0 && !s_left_out_told && s_local_scanned && s_mode == MODE_LOCAL) {
        s_left_out_told = true;
        char msg[96];
        snprintf(msg, sizeof(msg), L("Local muestra hasta %d canciones: quedaron %d fuera"), LOCAL_MAX_TRACKS, out);
        set_status(msg);
    }
    if (!s_scan_done || local_scan_ready()) return;
    s_scan_done = false;
    if (s_scan_thread) {
        local_scan_abort();   // guarda lo leído hasta ahora
        threadJoin(s_scan_thread, U64_MAX);
        threadFree(s_scan_thread);
        s_scan_thread = NULL;
    }
    if (local_scan_unfinished()) {
        local_rescan();
        return;
    }
    if (s_scan_announce) {
        char msg[96];
        snprintf(msg, sizeof(msg), L("%d canciones en %d álbumes"), s_local_count, library_album_count());
        set_status(msg);
    }
    s_scan_announce = false;
}

static void play_local(int pos) {
    if (pos < 0 || pos >= s_local_queue_n) return;
    if (bg_blocks_play(PEND_LOCAL, SRC_LOCAL, pos)) return;
    if (IS_LOCAL_RADIO(s_local_queue[pos])) {
        play_radio(pos);
        return;
    }
    play_started(pos);
    stop_sources();
    audio_clear_buffers();
    gapless_reset();

    show_local_track(pos);
    const LocalTrack* t = &s_local_all[s_local_playing];
    audio_set_codec(local_codec(t));
    finish_start(local_start_stream(t->path, 0.0f));
}

// Radio en vivo de una playlist propia: suena como stream de red, sin duración ni adelantar
static void play_radio(int pos) {
    int p = LIB_IS_PL(s_local_from_all) ? LIB_PL_INDEX(s_local_from_all) : -1;
    int k = LOCAL_RADIO_K(s_local_queue[pos]);
    const char* url = playlists_song(p, k);
    if (p < 0 || !playlists_is_url(url)) return;
    play_started(pos);
    stop_sources();
    audio_clear_buffers();
    gapless_reset();

    clear_selection();
    s_local_queue_pos = pos;
    s_local_playing = -1;
    s_radio_k = k;
    s_radio_pl = p;
    s_playing_src = SRC_LOCAL;
    s_seek_base_ms = 0;
    s_playback.stream_error = false;
    const char* label = playlists_song_label(p, k);
    snprintf(s_playback.title, sizeof(s_playback.title), "%s", label[0] ? label : url);
    snprintf(s_playback.artist, sizeof(s_playback.artist), "%s", L("Radio en vivo"));
    s_playback.elapsed_ms = 0;
    s_playback.duration_ms = 0;
    gfx_clear_artwork();
    network_artwork_async(NULL);
    s_playback.artwork_loading = false;
    s_local_art_album = -1;
    {
        // Solo el servidor: la dirección puede llevar usuario o clave, y el registro se comparte
        const char* h = strstr(url, "://");
        h = h ? h + 3 : url;
        size_t n = strcspn(h, "/?#");
        const char* at = memchr(h, '@', n);
        if (at) { n -= (size_t)(at + 1 - h); h = at + 1; }
        dlog("radio: %.*s", (int)n, h);
    }

    SearchViewModel* v = &s_local_view;
    v->selected_index = -1;
    for (int r = 0; r < v->total_results; r++)
        if (s_local_map[r] == LOCAL_RADIO(k)) {
            v->selected_index = r;
            v->cursor = r;
            v->page = r / LIST_ROWS;
        }
    loudness_begin_stream(url);
    finish_start(network_start_live(url));
}

static void play_track(TrackSource src, int idx) {
    SearchViewModel* v = view_for(src);
    if (idx < 0 || idx >= v->total_results) return;
    if (bg_blocks_play(PEND_TRACK, src, idx)) return;
    if (src == SRC_LOCAL) {
        // La cola pasa a ser el álbum enfocado; en "Todas las canciones", toda la
        // biblioteca que coincide con el filtro
        int focus = s_vis_count > 0 ? s_vis_albums[s_cf_index] : 0;
        s_local_from_all = s_vis_count > 0 && focus < 0 ? focus : 0;
        if (focus == LIB_ALL || focus == LIB_FAV) {
            play_local(local_queue_library(s_local_map[idx], focus == LIB_FAV));
            return;
        }
        s_local_queue_n = v->total_results;
        for (int i = 0; i < v->total_results; i++) s_local_queue[i] = s_local_map[i];
        play_local(idx);
        return;
    }

    play_started(idx);
    // Detener lo que suene y vaciar el audio antes de preparar la nueva pista
    stop_sources();
    audio_clear_buffers();
    gapless_reset();
    s_radio_k = -1;

    clear_selection();
    s_local_view.selected_index = -1;
    v->selected_index = idx;
    v->cursor = idx;
    v->page = idx / LIST_ROWS;
    s_playing_src = src;
    s_seek_base_ms = 0;
    s_playback.stream_error = false;
    snprintf(s_playback.title, sizeof(s_playback.title), "%s", v->result_titles[idx]);
    snprintf(s_playback.artist, sizeof(s_playback.artist), "%s", v->result_artists[idx]);
    s_playback.elapsed_ms = 0;
    gfx_clear_artwork();
    s_local_art_album = -1;

    const SearchResultTrack* t = sc_track(src, idx);
    s_playing_source = s_source;
    snprintf(s_playing_id, sizeof(s_playing_id), "%s", t->id);
    s_playing_starred = t->starred;
    s_playback.duration_ms = t->is_preview ? 30 * 1000 : t->duration_ms; // las previews duran 30 s
    // La carátula se descarga en segundo plano; mientras tanto se ve el vinilo
    s_playback.artwork_loading = network_artwork_async(t->artwork_url);
    char loud_id[48];
    snprintf(loud_id, sizeof(loud_id), "%d:%s", (int)s_source, t->id);
    loudness_begin_stream(loud_id);
    finish_start(network_start_stream(t->stream_endpoint, t->kind));
}

static int list_count(TrackSource src) {
    return src == SRC_LOCAL ? s_local_queue_n : view_for(src)->total_results;
}

static int list_current(TrackSource src) {
    return src == SRC_LOCAL ? s_local_queue_pos : view_for(src)->selected_index;
}

static void play_at(TrackSource src, int pos) {
    s_auto_pick = true;
    if (src == SRC_LOCAL) play_local(pos);
    else play_track(src, pos);
    s_auto_pick = false;
}

// Fin de la lista sin repetir: se detiene; Play vuelve a empezar
static void stop_at_end(void) {
    audio_pause();
    s_playback.is_playing = false;
    s_list_ended = true;
    set_status("Fin de la lista");
}

// Posición a la que lleva un paso: siguiente (step 1) o anterior (-1). at_end: la pista
// terminó sola (ahí cuentan repetir la canción y detenerse al final). -1 = fin de la
// lista. Con step 1 no cambia nada; el aleatorio se anota con note_step al tocarla.
static int step_target(int n, int cur, int step, bool at_end) {
    if (at_end && g_settings.repeat == REPEAT_ONE && cur >= 0) return cur;
    if (g_settings.shuffle) {
        if (step < 0) {
            // Volver por el historial; sin historial, repetir la actual
            if (s_shuf_hist_n >= 2) {
                s_shuf_hist_n--;
                return s_shuf_hist[s_shuf_hist_n - 1];
            }
            return cur >= 0 ? cur : 0;
        }
        return shuffle_pick(n, cur, !at_end || g_settings.repeat == REPEAT_ALL);
    }
    int pos = cur < 0 ? 0 : cur + step;
    if (pos >= n) {
        if (at_end && g_settings.repeat == REPEAT_OFF) return -1;
        pos = 0;
    }
    if (pos < 0) pos = n - 1;
    return pos;
}

static void note_step(int step, bool at_end, int cur, int pos) {
    if (g_settings.shuffle && step > 0 && !(at_end && g_settings.repeat == REPEAT_ONE && cur >= 0))
        shuffle_note(pos);
}

// ---------------------------------------------------------------------------
// Temporizador para dormir: pausa la música al cumplirse el tiempo (con un fundido al
// final) o cuando termina la canción. No se guarda: vale para esta sesión.
// ---------------------------------------------------------------------------
#define SLEEP_FADE_MS 20000
static int s_sleep_opt = 0;          // 0 = no, 1..4 = 15/30/60/90 min, SLEEP_OPT_END = fin de la canción
static u64 s_sleep_deadline = 0;     // osGetTime() en que se cumple (por tiempo)
static const int s_sleep_minutes[SLEEP_OPTS] = { 0, 15, 30, 60, 90, 0 };

static void sleep_set(int opt) {
    if (opt < 0 || opt >= SLEEP_OPTS) opt = 0;
    s_sleep_opt = opt;
    s_sleep_deadline = s_sleep_minutes[opt] ? osGetTime() + (u64)s_sleep_minutes[opt] * 60000 : 0;
    audio_set_volume(1.0f);   // por si se cambió en pleno fundido
    dlog("dormir: opcion %d", opt);
}

static int sleep_left_s(void) {
    u64 now = osGetTime();
    return s_sleep_deadline > now ? (int)((s_sleep_deadline - now + 999) / 1000) : 0;
}

// Se cumplió: pausa y deja todo listo para seguir con Play
static void sleep_fire(void) {
    audio_pause();
    audio_set_volume(1.0f);
    s_playback.is_playing = false;
    s_waiting_audio = false;
    s_sleep_opt = 0;
    s_sleep_deadline = 0;
    set_status("Temporizador: música en pausa");
    dlog("dormir: cumplido");
}

// Llamar en cada cuadro
static void sleep_tick(void) {
    if (!s_sleep_deadline) return;
    u64 now = osGetTime();
    if (now >= s_sleep_deadline) {
        sleep_fire();
    } else if (s_sleep_deadline - now < SLEEP_FADE_MS) {
        audio_set_volume((float)(s_sleep_deadline - now) / SLEEP_FADE_MS);
    }
}

static void play_step(int step, bool at_end) {
    TrackSource src = s_playing_src != SRC_NONE ? s_playing_src : source_of_mode(s_mode);
    int n = list_count(src);
    if (n <= 0) return;
    int cur = list_current(src);
    int pos = step_target(n, cur, step, at_end);
    if (pos < 0) {
        if (at_end && s_sleep_opt == SLEEP_OPT_END) sleep_set(0);
        stop_at_end();
        return;
    }
    note_step(step, at_end, cur, pos);
    play_at(src, pos);
    // Dormir al terminar la canción: la siguiente queda cargada y en pausa
    if (at_end && s_sleep_opt == SLEEP_OPT_END) sleep_fire();
}

// Gapless en Local: el lector terminó el archivo y pide el siguiente. Se elige ya (con
// aleatorio y repetir) y, si es del mismo formato, se encadena sin vaciar el audio.
static void gapless_answer(void) {
    if (!local_wants_next()) return;
    if (audio_ahead_active()) {      // juego de ritmo: cada canción se juega por separado
        local_decline_next();
        return;
    }
    if (s_gapless_pos >= 0) return; // el anterior encadenado aún no se oye: esperar
    if (s_sleep_opt == SLEEP_OPT_END) {
        // Dormir al terminar la canción: no encadenar, para poder pausar en el corte
        local_decline_next();
        return;
    }
    int pos = -1;
    if (s_playing_src == SRC_LOCAL && s_radio_k < 0 && s_local_playing >= 0 && s_local_queue_n > 0)
        pos = step_target(s_local_queue_n, s_local_queue_pos, 1, true);
    if (pos < 0 || IS_LOCAL_RADIO(s_local_queue[pos]) ||
        local_codec(&s_local_all[s_local_queue[pos]]) != local_codec(&s_local_all[s_local_playing])) {
        local_decline_next();
        return;
    }
    s_gapless_pos = pos;
    local_set_next(s_local_all[s_local_queue[pos]].path);
    dlog("gapless: siguiente pos=%d", pos);
}

// Ya suena la pista encadenada: pasar la interfaz a ella
static void gapless_heard(void) {
    u32 ch = audio_track_changes();
    if (ch == s_gapless_seen) return;
    s_gapless_seen = ch;
    if (ch == 0 || s_gapless_pos < 0) return;
    int pos = s_gapless_pos;
    s_gapless_pos = -1;
    note_step(1, true, s_local_queue_pos, pos);
    s_list_ended = false;
    s_heavy_skips = 0;
    s_seek_base_ms = 0;
    show_local_track(pos);
    s_playback.elapsed_ms = 0;
    dlog("gapless: suena pos=%d", pos);
    // Dormir al terminar la canción, con la siguiente ya encadenada: pausar en el corte
    if (s_sleep_opt == SLEEP_OPT_END) sleep_fire();
}

static void play_relative(int step) {
    play_step(step, false);
}

static void toggle_shuffle(void) {
    g_settings.shuffle = !g_settings.shuffle;
    settings_save();
    set_status(g_settings.shuffle ? "Aleatorio activado" : "Aleatorio desactivado");
    shuffle_reset();
    TrackSource src = s_playing_src != SRC_NONE ? s_playing_src : source_of_mode(s_mode);
    shuffle_note(list_current(src));
}

static void cycle_repeat(void) {
    g_settings.repeat = (RepeatMode)((g_settings.repeat + 1) % 3);
    settings_save();
    static const char* const msgs[3] = { "Repetir: no", "Repetir: la lista", "Repetir: la canción" };
    set_status(msgs[g_settings.repeat]);
}

static void toggle_play_pause(void) {
    dlog("play/pausa (sonando=%d)", (int)audio_is_playing());
    if (s_list_ended && !audio_is_playing() && s_playing_src != SRC_NONE) {
        // Se terminó la lista: empezar otra vez (desde el principio o al azar)
        TrackSource src = s_playing_src;
        int n = list_count(src);
        if (n > 0) {
            shuffle_reset();
            int pos = g_settings.shuffle ? rand() % n : 0;
            shuffle_note(pos);
            play_at(src, pos);
        }
        return;
    }
    if (audio_is_playing()) {
        audio_pause();
        s_playback.is_playing = false;
    } else if (s_radio_k >= 0 && s_local_queue_pos >= 0) {
        // Radio en pausa: volver a conectar para escuchar lo que suena ahora
        play_local(s_local_queue_pos);
    } else if (s_playing_src == SRC_NONE || s_playback.stream_error) {
        // Nada cargado (o falló): reproducir la pista enfocada de la lista actual
        if (s_playing_src == SRC_NONE && showing_playlist_results()) return;
        TrackSource src = s_playing_src != SRC_NONE ? s_playing_src : source_of_mode(s_mode);
        SearchViewModel* v = view_for(src);
        if (src == SRC_LOCAL && s_playback.stream_error && s_local_queue_pos >= 0) play_local(s_local_queue_pos);
        else play_track(src, s_playback.stream_error && v->selected_index >= 0 ? v->selected_index : v->cursor);
    } else {
        if (bg_blocks_play(PEND_TOGGLE, SRC_NONE, 0)) return;
        audio_play();
        s_playback.is_playing = true;
    }
}

static void seek_to(float ratio) {
    s_playback.scrub_preview = -1.0f;
    if (s_playing_src == SRC_NONE || s_playback.duration_ms == 0) return;
    bool was_playing = s_playback.is_playing;
    uint32_t start_ms = (uint32_t)((float)s_playback.duration_ms * ratio);
    bool ok;
    if (s_playing_src == SRC_LOCAL) {
        local_stop_stream();
        audio_clear_buffers();
        gapless_reset();
        audio_set_codec(local_codec(&s_local_all[s_local_playing]));
        ok = local_start_stream(s_local_all[s_local_playing].path, ratio);
    } else {
        ok = network_seek_stream(ratio, s_playback.duration_ms, &start_ms);
    }
    if (ok) {
        s_seek_base_ms = start_ms;
        s_waiting_audio = true;
        if (was_playing) audio_play();
    }
}

// Un salto de la búsqueda con la tapa cerrada: 10 s los primeros, 20 s después.
// No pasa del final (no cambia de canción) y las radios no se pueden adelantar.
static void lid_seek_step(int dir, int steps) {
    uint32_t dur = s_playback.duration_ms;
    if (s_playing_src == SRC_NONE || dur < 10000) return;
    int64_t pos = (int64_t)s_seek_base_ms + audio_get_position_ms();
    int64_t last = (int64_t)dur - 5000;
    if (dir > 0 && pos >= last) return;
    int64_t target = pos + dir * (steps < 6 ? 10000 : 20000);
    if (target < 0) target = 0;
    if (target > last) target = last;
    dlog("reposo: salto a %ld s", (long)(target / 1000));
    seek_to((float)target / (float)dur);
}

static void move_cursor(SearchViewModel* v, int step) {
    // Recorre la lista; al pasar el borde de la página cambia de página
    if (v->total_results <= 0) return;
    int c = v->cursor + step;
    if (c < 0) c = 0;
    if (c > v->total_results - 1) c = v->total_results - 1;
    v->cursor = c;
    v->page = c / LIST_ROWS;
}

static void change_page(SearchViewModel* v, int step) {
    int pages = (v->total_results + LIST_ROWS - 1) / LIST_ROWS;
    int p = v->page + step;
    if (pages <= 0 || p < 0 || p >= pages) return;
    v->page = p;
    v->cursor = p * LIST_ROWS;
}

// Abre la playlist idx de la lista de playlists visible (búsqueda o biblioteca de la
// cuenta): se carga en segundo plano. Las de la biblioteca se piden con la cuenta,
// así también se abren las privadas.
static void open_playlist(int idx) {
    bool library = s_sc_tab == SC_TAB_PLAYLISTS;
    SearchViewModel* lv = library ? &s_acc[ACC_LIST_PLAYLISTS].view : &s_plr_view;
    if (idx < 0 || idx >= lv->total_results) return;
    const PlaylistResult* r = library ? &s_accpl_items[idx] : &s_plr_results.items[idx];
    lv->cursor = idx;
    s_in_playlist = true;
    s_pl_loading = network_playlist_async_ex(r->id, library);
    gfx_clear_playlist_cover();
    memset(&s_pl_top, 0, sizeof(s_pl_top));
    snprintf(s_pl_top.title, sizeof(s_pl_top.title), "%s", r->title);
    snprintf(s_pl_top.creator, sizeof(s_pl_top.creator), "%s", r->creator);
    s_pl_top.album = strncmp(r->id, "al:", 3) == 0 || strncmp(r->id, "bc:a:", 5) == 0;
    s_pl_top.loading = s_pl_loading;
    snprintf(s_pl_view.header_title, sizeof(s_pl_view.header_title), "%s", r->title);
    s_pl_view.total_results = 0;
    s_pl_view.page = 0;
    s_pl_view.cursor = 0;
    s_pl_view.show_dl_all = false;
    snprintf(s_pl_view.empty_msg, sizeof(s_pl_view.empty_msg), "%s",
             s_pl_loading ? "Cargando playlist..." : "No se pudo abrir la playlist");
    // Si suena una canción de la playlist anterior, deja de estar resaltada aquí
    s_pl_view.selected_index = -1;
    s_pl_marks_page = -1;
}

// Marcas de "ya descargada" de la página visible de la playlist (leen la SD: solo 5 filas)
static void refresh_playlist_marks(void) {
    if (s_source == NET_SOURCE_BANDCAMP) return;
    if (!s_in_playlist || s_pl_loading) return;
    if (s_pl_marks_page == s_pl_view.page && s_pl_marks_gen == s_marks_gen) return;
    s_pl_marks_page = s_pl_view.page;
    s_pl_marks_gen = s_marks_gen;
    for (int r = 0; r < LIST_ROWS; r++) {
        int i = s_pl_view.page * LIST_ROWS + r;
        if (i < s_pl_view.total_results) s_pl_view.result_saved[i] = network_download_exists_in_playlist(&s_pl, i);
    }
}

static void download_message(DownloadResult r, const char* title, const char* album) {
    char msg[96];
    switch (r) {
        case DL_QUEUED:         snprintf(msg, sizeof(msg), L("Descargando: %.70s"), title); break;
        case DL_ALREADY_QUEUED: snprintf(msg, sizeof(msg), "Ya está en la cola de descargas"); break;
        case DL_ALREADY_THERE:  snprintf(msg, sizeof(msg), L("Ya está en el álbum %.60s"), album); break;
        case DL_PREVIEW_ONLY:   snprintf(msg, sizeof(msg), "Solo hay una preview de 30 s: no se descarga"); break;
        default:                snprintf(msg, sizeof(msg), "No se pudo poner en la cola"); break;
    }
    set_status(msg);
}

static void download_whole_playlist(void) {
    if (!s_in_playlist || s_pl_loading || s_pl.count == 0) return;
    int skipped = 0, done = 0, total = 0;
    int queued = network_download_enqueue_playlist(&s_pl, &skipped);
    char msg[96];
    if (queued > 0 && skipped > 0)
        snprintf(msg, sizeof(msg), L("Descargando %d canciones (%d omitidas)"), queued, skipped);
    else if (queued > 0)
        snprintf(msg, sizeof(msg), L("Descargando %d canciones de la playlist"), queued);
    else if (network_download_group_progress(s_pl.id, &done, &total))
        snprintf(msg, sizeof(msg), "La playlist ya se está descargando");
    else
        snprintf(msg, sizeof(msg), "Ya estaba todo descargado");
    set_status(msg);
}

// ---------------------------------------------------------------------------
// Listas de la cuenta
// ---------------------------------------------------------------------------

static void acc_header_info(AccList* L) {
    SearchViewModel* v = &L->view;
    if (L->loading && !L->appending) snprintf(v->header_info, sizeof(v->header_info), "Cargando...");
    else if (!L->loaded) v->header_info[0] = '\0';
    else snprintf(v->header_info, sizeof(v->header_info), "%d%s", v->total_results, L->next[0] ? "+" : "");
}

// Pide la primera página (more = false) o la siguiente
static void acc_list_request(AccListKind k, bool more) {
    AccList* L = &s_acc[k];
    if (!tabs_available() || (more && !L->next[0])) return;
    if (!network_account_list_async(k, more ? L->next : NULL)) return;
    // Solo hay un pedido a la vez: el de otra lista queda cancelado
    for (int o = 0; o < 3; o++) {
        if (o == (int)k || !s_acc[o].loading) continue;
        s_acc[o].loading = false;
        if (!s_acc[o].loaded) snprintf(s_acc[o].view.empty_msg, sizeof(s_acc[o].view.empty_msg), "Toca el título para cargar");
        acc_header_info(&s_acc[o]);
    }
    L->loading = true;
    L->appending = more;
    if (!more) {
        L->empty_pages = 0;
        if (!L->loaded) snprintf(L->view.empty_msg, sizeof(L->view.empty_msg), "Cargando...");
    }
    acc_header_info(L);
}

static void poll_account_list(void) {
    AccListKind k = ACC_LIST_LIKES;
    NetJobStatus st = network_poll_account_list(&k, &s_acc_page);
    if (st == NET_JOB_RUNNING || st == NET_JOB_IDLE) return;
    AccList* L = &s_acc[k];
    SearchViewModel* v = &L->view;
    if (!L->loading) return;   // se cambió de lista mientras tanto
    L->loading = false;
    if (st != NET_JOB_DONE) {
        const char* err = network_get_account_error();
        if (!L->loaded) snprintf(v->empty_msg, sizeof(v->empty_msg), "%s", err[0] ? err : "No se pudo cargar");
        set_status(err[0] ? err : "No se pudo cargar");
        acc_header_info(L);
        return;
    }
    const AccPage* pg = &s_acc_page;
    int n = L->appending ? v->total_results : 0;
    if (!L->appending) {
        // Lista nueva: si sonaba una canción de esta lista deja de estar resaltada
        v->selected_index = -1;
        v->page = 0;
        v->cursor = 0;
        L->marks_page = -1;
    }
    for (int i = 0; i < pg->count && n < MAX_LIST_ITEMS; i++, n++) {
        if (k == ACC_LIST_PLAYLISTS) {
            const PlaylistResult* r = &pg->playlists[i];
            s_accpl_items[n] = *r;
            snprintf(v->result_titles[n], sizeof(v->result_titles[n]), "%s", r->title);
            snprintf(v->result_artists[n], sizeof(v->result_artists[n]), "%s", r->creator);
            snprintf(v->result_badge[n], sizeof(v->result_badge[n]), "%d", r->track_count > 999 ? 999 : r->track_count);
            v->result_preview[n] = false;
            v->result_repost[n] = false;
        } else {
            SearchResultTrack* dst = k == ACC_LIST_LIKES ? &s_likes_tracks[n] : &s_feed_tracks[n];
            *dst = pg->tracks[i];
            snprintf(v->result_titles[n], sizeof(v->result_titles[n]), "%s", dst->title);
            snprintf(v->result_artists[n], sizeof(v->result_artists[n]), "%s", dst->artist);
            v->result_badge[n][0] = '\0';
            v->result_preview[n] = dst->is_preview;
            v->result_repost[n] = pg->repost[i];
        }
        v->result_saved[n] = false;
    }
    v->total_results = n;
    L->empty_pages = pg->count == 0 ? L->empty_pages + 1 : 0;
    snprintf(L->next, sizeof(L->next), "%s", n < MAX_LIST_ITEMS ? pg->next_href : "");
    L->loaded = true;
    L->marks_page = -1;
    if (n == 0)
        snprintf(v->empty_msg, sizeof(v->empty_msg), "%s",
                 s_server ? (k == ACC_LIST_LIKES ? "No tienes canciones con estrella"
                             : k == ACC_LIST_PLAYLISTS ? "El servidor no tiene álbumes" : "El servidor no tiene canciones")
                 : !s_soundcloud ? "Bandcamp no devolvió nada"
                 : k == ACC_LIST_LIKES ? "Todavía no tienes likes"
                 : k == ACC_LIST_PLAYLISTS ? "No tienes playlists guardadas" : "Tu feed no tiene canciones nuevas");
    acc_header_info(L);
    dlog("cuenta: lista %d -> %d elementos (+%d, saltados %d)%s", (int)k, n, pg->count, pg->skipped,
         L->next[0] ? ", hay más" : "");
}

// Al llegar a la última página de una lista de la cuenta se pide la siguiente
static void acc_list_autoload(void) {
    if (s_mode != MODE_SOUNDCLOUD || s_in_playlist || s_sc_tab == SC_TAB_SEARCH) return;
    AccListKind k = tab_list(s_sc_tab);
    AccList* L = &s_acc[k];
    SearchViewModel* v = &L->view;
    if (!L->loaded || L->loading || !L->next[0] || L->empty_pages >= 4) return;
    int last_page = v->total_results > 0 ? (v->total_results - 1) / LIST_ROWS : 0;
    if (v->page >= last_page) acc_list_request(k, true);
}

// Marcas de "ya descargada" de la página visible de likes y feed (leen la SD: 5 filas)
static void acc_list_marks(void) {
    if (s_source == NET_SOURCE_BANDCAMP) return;
    if (s_mode != MODE_SOUNDCLOUD || s_in_playlist || (s_sc_tab != SC_TAB_LIKES && s_sc_tab != SC_TAB_FEED)) return;
    AccListKind k = tab_list(s_sc_tab);
    AccList* L = &s_acc[k];
    SearchViewModel* v = &L->view;
    if (L->loading && !L->appending) return;
    if (L->marks_page == v->page && L->marks_gen == s_marks_gen) return;
    L->marks_page = v->page;
    L->marks_gen = s_marks_gen;
    for (int r = 0; r < LIST_ROWS; r++) {
        int i = v->page * LIST_ROWS + r;
        if (i < v->total_results) v->result_saved[i] = network_download_exists(sc_track(k == ACC_LIST_LIKES ? SRC_LIKES : SRC_FEED, i));
    }
}

static void set_sc_tab(ScTab t, bool tapped) {
    if (t != SC_TAB_SEARCH && !tabs_available()) return;
    if (t == s_sc_tab && !s_in_playlist) {
        // Tocar la pestaña activa vuelve a cargar su lista
        if (tapped && t != SC_TAB_SEARCH && !s_acc[tab_list(t)].loading) acc_list_request(tab_list(t), false);
        return;
    }
    s_in_playlist = false;
    s_sc_tab = t;
    if (t != SC_TAB_SEARCH) {
        AccList* L = &s_acc[tab_list(t)];
        if (!L->loaded && !L->loading) acc_list_request(tab_list(t), false);
    }
}

// Pestañas visibles solo con la cuenta conectada; al desconectarla se olvidan sus listas
static void sync_account_tabs(void) {
    bool on = tabs_available();
    if (!on && s_account_was_on) {
        for (int k = 0; k < 3; k++) {
            AccList* L = &s_acc[k];
            L->loaded = L->loading = false;
            L->next[0] = '\0';
            L->view.total_results = 0;
            L->view.header_info[0] = '\0';
            snprintf(L->view.empty_msg, sizeof(L->view.empty_msg), "Toca el título para cargar");
        }
        if (s_sc_tab != SC_TAB_SEARCH) {
            s_sc_tab = SC_TAB_SEARCH;
            s_in_playlist = false;
        }
    }
    s_account_was_on = on;
    SearchViewModel* views[6] = { &s_sc_view, &s_plr_view, &s_pl_view, &s_acc[0].view, &s_acc[1].view, &s_acc[2].view };
    for (int i = 0; i < 6; i++) {
        views[i]->show_tabs = on;
        views[i]->source = s_source == NET_SOURCE_BANDCAMP && bandcamp_connected() ? 3 : (int)s_source;
        views[i]->active_tab = (int)s_sc_tab;
    }
}

// Estrella del reproductor: favorita (o no) la canción que suena. Local: en la SD (álbum
// Favoritos). Servidor propio: con estrella en el servidor (pestaña Favoritos).
static int playing_favorite_state(void) {
    if (s_playing_src == SRC_LOCAL && s_local_playing >= 0) return favorites_has(s_local_all[s_local_playing].path);
    if (s_playing_src != SRC_NONE && s_playing_src != SRC_LOCAL && s_playing_server) return s_playing_starred;
    return -1;
}

static void toggle_favorite(void) {
    if (s_playing_src == SRC_NONE) {
        set_status("Reproduce una canción para marcarla");
    } else if (s_playing_src == SRC_LOCAL) {
        if (s_local_playing < 0) return;
        bool on = favorites_toggle(s_local_all[s_local_playing].path);
        set_status(on ? "Agregada a Favoritos" : "Quitada de Favoritos");
        if (s_local_scanned) local_apply_filter(s_local_filter);
    } else if (s_playing_server) {
        if (!network_star_async(s_playing_id, !s_playing_starred)) return;
        s_playing_starred = !s_playing_starred;   // se ve al instante; si falla se revierte
        set_status(s_playing_starred ? "Agregada a Favoritos" : "Quitada de Favoritos");
    } else if (s_playing_source == NET_SOURCE_BANDCAMP) {
        set_status("Bandcamp no tiene favoritos sin cuenta");
    } else {
        set_status("En SoundCloud usa los Likes");
    }
}

// Resultado de la estrella en el servidor: actualizar las listas abiertas
static void poll_star(void) {
    char id[32];
    bool starred;
    NetJobStatus st = network_poll_star(id, sizeof(id), &starred);
    if (st != NET_JOB_DONE && st != NET_JOB_FAILED) return;
    if (st == NET_JOB_FAILED) {
        if (strcmp(id, s_playing_id) == 0) s_playing_starred = !starred;
        set_status("El servidor no guardó la estrella");
        return;
    }
    for (int i = 0; i < s_sc_results.count; i++)
        if (strcmp(s_sc_results.tracks[i].id, id) == 0) s_sc_results.tracks[i].starred = starred;
    for (int i = 0; i < s_pl.count; i++)
        if (strcmp(s_pl.tracks[i].id, id) == 0) s_pl.tracks[i].starred = starred;
    for (int i = 0; i < s_acc[ACC_LIST_FEED].view.total_results; i++)
        if (strcmp(s_feed_tracks[i].id, id) == 0) s_feed_tracks[i].starred = starred;
    for (int i = 0; i < s_acc[ACC_LIST_LIKES].view.total_results; i++)
        if (strcmp(s_likes_tracks[i].id, id) == 0) s_likes_tracks[i].starred = starred;
    // La pestaña Favoritos se vuelve a pedir la próxima vez que se abra
    if (s_sc_tab != SC_TAB_LIKES) s_acc[ACC_LIST_LIKES].loaded = false;
}

// Cambia el navegador en línea entre SoundCloud, el servidor propio y Bandcamp: cada uno
// tiene sus propias búsquedas y listas, así que al cambiar se vacían
static void set_online_source(NetSource src) {
    if (src == s_source) return;
    network_set_source(src);
    s_source = src;
    bool server = src == NET_SOURCE_SERVER, bandcamp = src == NET_SOURCE_BANDCAMP;
    s_in_playlist = false;
    s_pl_loading = false;
    s_sc_tab = SC_TAB_SEARCH;
    s_sc_kind = SC_KIND_TRACKS;
    s_sc_results.count = 0;
    s_sc_view.total_results = 0;
    s_sc_view.query[0] = '\0';
    s_plr_results.count = 0;
    s_plr_view.total_results = 0;
    s_plr_view.query[0] = '\0';
    s_pl_view.total_results = 0;
    s_pl_view.show_dl_all = false;
    clear_selection();
    snprintf(s_sc_view.empty_msg, sizeof(s_sc_view.empty_msg), "%s",
             server ? "Toca la lupa para buscar en tu servidor"
             : bandcamp ? "Toca la lupa para buscar en Bandcamp" : "Toca la lupa para buscar");
    snprintf(s_plr_view.placeholder, sizeof(s_plr_view.placeholder), "%s", server || bandcamp ? "álbumes" : "playlists");
    snprintf(s_plr_view.empty_msg, sizeof(s_plr_view.empty_msg), "%s",
             server || bandcamp ? "Toca la lupa para buscar álbumes" : "Toca la lupa para buscar playlists");
    static const char* sc_titles[3] = { "Tus likes", "Tus playlists", "Feed" };
    static const char* srv_titles[3] = { "Favoritos", "Álbumes", "Al azar" };
    static const char* bc_titles[3] = { "Populares", "Destacados", "Novedades" };
    static const char* bc_acc_titles[3] = { "Populares", "Tu colección", "Novedades" };
    const char* const* titles = server ? srv_titles : bandcamp ? (bandcamp_connected() ? bc_acc_titles : bc_titles) : sc_titles;
    for (int k = 0; k < 3; k++) {
        AccList* L = &s_acc[k];
        L->loaded = L->loading = L->appending = false;
        L->next[0] = '\0';
        L->view.total_results = 0;
        L->view.header_info[0] = '\0';
        L->view.show_download = src != NET_SOURCE_BANDCAMP && k != ACC_LIST_PLAYLISTS;
        snprintf(L->view.header_title, sizeof(L->view.header_title), "%s", titles[k]);
        snprintf(L->view.empty_msg, sizeof(L->view.empty_msg), "Toca el título para cargar");
    }
    s_sc_view.show_download = src != NET_SOURCE_BANDCAMP;   // Bandcamp es para escuchar
    s_pl_view.show_download = src != NET_SOURCE_BANDCAMP;
    dlog("fuente en línea: %s", server ? "servidor" : bandcamp ? "Bandcamp" : "SoundCloud");
}

// La cuenta de Bandcamp cambió: la pestaña del medio pasa de Destacados a Tu colección (o al revés)
static void bandcamp_account_changed(void) {
    if (s_source != NET_SOURCE_BANDCAMP) return;
    AccList* L = &s_acc[ACC_LIST_PLAYLISTS];
    L->loaded = L->loading = L->appending = false;
    L->next[0] = '\0';
    L->view.total_results = 0;
    L->view.header_info[0] = '\0';
    snprintf(L->view.header_title, sizeof(L->view.header_title), "%s", bandcamp_connected() ? "Tu colección" : "Destacados");
    if (s_sc_tab == SC_TAB_PLAYLISTS && !s_in_playlist) acc_list_request(ACC_LIST_PLAYLISTS, false);
}

// Abre una tarjeta del menú: 0 SoundCloud, 1 Local, 2 servidor propio, 3 Bandcamp
static void open_menu_item(int i) {
    s_menu.cursor = i;
    if (i == 1) {
        enter_mode(MODE_LOCAL);
    } else if (i == 2) {
        if (!subsonic_configured()) {
            set_status("Conecta tu servidor desde Sound3DS Share");
            return;
        }
        set_online_source(NET_SOURCE_SERVER);
        enter_mode(MODE_SOUNDCLOUD);
    } else if (i == 3) {
        set_online_source(NET_SOURCE_BANDCAMP);
        enter_mode(MODE_SOUNDCLOUD);
    } else {
        set_online_source(NET_SOURCE_SOUNDCLOUD);
        enter_mode(MODE_SOUNDCLOUD);
    }
}

// ---------------------------------------------------------------------------
// Recibir desde el PC
// ---------------------------------------------------------------------------

static void scan_reset_vm(void) {
    memset(&s_scan_vm, 0, sizeof(s_scan_vm));
    s_scan_vm.state = SCAN_SEARCHING;
    s_scan_vm.found_t = -1;
}

static void open_scan(void) {
    s_settings_open = false;
    if (s_scan_open) return;
    scan_reset_vm();
    gfx_scan_begin();
    qrscan_open();
    s_scan_open = true;
}

static void close_scan(void) {
    if (!s_scan_open) return;
    qrscan_close();
    gfx_scan_end();
    s_scan_open = false;
}

// Avanza el lector: QR leído -> breve animación -> se procesa en segundo plano -> resultado
static void update_scan(float dt) {
    if (!s_scan_open) return;
    ScanViewModel* vm = &s_scan_vm;
    qrscan_tick();
    vm->has_frame = qrscan_has_frame();
    vm->cam_failed = qrscan_failed();
    if (vm->state == SCAN_SEARCHING) {
        if (vm->found_t < 0) {
            if (qrscan_take(s_scan_text, sizeof(s_scan_text))) vm->found_t = 0;
        } else if ((vm->found_t += dt) > SCAN_FOUND_ANIM_S) {
            vm->server = network_receive_is_server(s_scan_text);
            vm->account = vm->server || network_receive_is_account(s_scan_text) || network_receive_is_bandcamp(s_scan_text);
            if (network_receive_async(s_scan_text)) {
                vm->state = SCAN_WORKING;
            } else {
                vm->state = SCAN_ERROR;
                snprintf(vm->title, sizeof(vm->title), "No se pudo recibir");
                snprintf(vm->line1, sizeof(vm->line1), "Inténtalo de nuevo");
            }
        }
    } else if (vm->state == SCAN_WORKING) {
        ReceiveResult r;
        NetJobStatus st = network_poll_receive(&r);
        if (st == NET_JOB_RUNNING || st == NET_JOB_IDLE) return;
        vm->state = st == NET_JOB_DONE ? SCAN_DONE : SCAN_ERROR;
        vm->line2[0] = '\0';
        if (r.kind == RECV_SERVER) {
            if (st == NET_JOB_DONE) {
                snprintf(vm->title, sizeof(vm->title), "Servidor conectado");
                snprintf(vm->line1, sizeof(vm->line1), "%s", r.username);
                snprintf(vm->line2, sizeof(vm->line2), "Ábrelo desde Servidor en el menú");
            } else {
                snprintf(vm->title, sizeof(vm->title), "No se pudo conectar el servidor");
                snprintf(vm->line1, sizeof(vm->line1), "%s", r.error);
            }
        } else if (r.kind == RECV_BANDCAMP) {
            if (st == NET_JOB_DONE) {
                snprintf(vm->title, sizeof(vm->title), "Bandcamp conectado");
                snprintf(vm->line1, sizeof(vm->line1), "%s", r.username);
                snprintf(vm->line2, sizeof(vm->line2), "Tu colección está en Bandcamp, en el menú");
                bandcamp_account_changed();
            } else {
                snprintf(vm->title, sizeof(vm->title), "No se pudo conectar Bandcamp");
                snprintf(vm->line1, sizeof(vm->line1), "%s", r.error);
            }
        } else if (r.kind == RECV_ACCOUNT) {
            if (st == NET_JOB_DONE) {
                snprintf(vm->title, sizeof(vm->title), "Cuenta conectada");
                snprintf(vm->line1, sizeof(vm->line1), "%s", r.username);
                snprintf(vm->line2, sizeof(vm->line2), "Tus Likes, Playlists y Feed ya están en SoundCloud");
            } else {
                snprintf(vm->title, sizeof(vm->title), "No se pudo conectar la cuenta");
                snprintf(vm->line1, sizeof(vm->line1), "%s", r.error);
            }
        } else if (st == NET_JOB_DONE) {
            if (r.queued == 0 && r.light > 0)
                snprintf(vm->title, sizeof(vm->title), L("%d para segundo plano en camino"), r.light);
            else if (r.queued == 0 && r.lyrics > 0) snprintf(vm->title, sizeof(vm->title), "Buscando letras en el PC");
            else if (r.queued > 0) snprintf(vm->title, sizeof(vm->title), L("%d canciones en camino"), r.queued);
            else snprintf(vm->title, sizeof(vm->title), "Ya estaban todas en la SD");
            if (r.existing > 0) snprintf(vm->line1, sizeof(vm->line1), L("%d ya estaban en la SD"), r.existing);
            else snprintf(vm->line1, sizeof(vm->line1), "Se guardan en sdmc:/music");
            snprintf(vm->line2, sizeof(vm->line2), "Aparecen en Local, cada una en su álbum");
        } else {
            snprintf(vm->title, sizeof(vm->title), "No se pudo recibir");
            snprintf(vm->line1, sizeof(vm->line1), "%s", r.error);
        }
    }
}

static void handle_scan_event(const UIEvent* ev) {
    if (ev->type == UI_ACTION_SCAN_CLOSE) {
        // Mientras se procesa el QR se espera a que termine (es corto)
        if (s_scan_vm.state != SCAN_WORKING) close_scan();
    } else if (ev->type == UI_ACTION_SCAN_AGAIN) {
        scan_reset_vm();
        qrscan_rearm();
    }
}

static void open_themes(void) {
    s_themes_open = true;
    s_theme_cursor = (int)theme_get_current_id();
}

// Algo tapa la pantalla de abajo y se queda con los botones
static bool overlay_open(void) {
    return s_dialog_open || s_sheet_open || s_scan_open || s_welcome_open || s_themes_open || s_settings_open;
}

// ---------------------------------------------------------------------------
// Bienvenida: idioma, tema, de dónde sale la música y lo básico
// ---------------------------------------------------------------------------

static void welcome_page(int page) {
    s_welcome.page = page;
    s_welcome.cursor = page == WELCOME_LANG ? g_settings.lang == LANG_EN : 0;
}

static void open_welcome(void) {
    s_settings_open = false;
    s_welcome_open = true;
    welcome_page(WELCOME_LANG);
}

static void close_welcome(void) {
    s_welcome_open = false;
    g_settings.welcomed = true;
    settings_save();
}

static void welcome_lang(int k) {
    s_welcome.cursor = k;
    g_settings.lang = k == 1 ? LANG_EN : LANG_ES;
    i18n_set(g_settings.lang);
}

static void welcome_refresh(void) {
    WelcomeViewModel* w = &s_welcome;
    char name[64];
    w->ready[0] = s_local_count > 0;
    if (s_local_count > 0) snprintf(w->detail[0], sizeof(w->detail[0]), "%d %s", s_local_count, L(s_local_count == 1 ? "canción" : "canciones"));
    else snprintf(w->detail[0], sizeof(w->detail[0]), "%s", L("Aún no hay canciones en la SD"));
    account_username(name, sizeof(name));
    w->ready[1] = account_connected();
    if (w->ready[1]) snprintf(w->detail[1], sizeof(w->detail[1]), L("Conectado: %s"), name);
    else snprintf(w->detail[1], sizeof(w->detail[1]), "%s", L("Funciona sin cuenta"));
    subsonic_label(w->detail[2], sizeof(w->detail[2]));
    w->ready[2] = subsonic_configured();
    if (!w->ready[2]) snprintf(w->detail[2], sizeof(w->detail[2]), "%s", L("Opcional: Navidrome o Subsonic"));
    bandcamp_label(name, sizeof(name));
    w->ready[3] = bandcamp_connected();
    if (w->ready[3]) snprintf(w->detail[3], sizeof(w->detail[3]), L("Conectado: %s"), name);
    else snprintf(w->detail[3], sizeof(w->detail[3]), "%s", L("Funciona sin cuenta"));
}

static void handle_welcome_event(const UIEvent* ev) {
    WelcomeViewModel* w = &s_welcome;
    switch (ev->type) {
        case UI_ACTION_WELCOME_NEXT:
            settings_save();   // lo elegido queda aunque se apague a mitad
            if (w->page == WELCOME_READY) close_welcome();
            else welcome_page(w->page + 1);
            break;
        case UI_ACTION_WELCOME_BACK:
            if (w->page == WELCOME_LANG) close_welcome();
            else welcome_page(w->page - 1);
            break;
        case UI_ACTION_WELCOME_SCAN: open_scan(); break;
        case UI_ACTION_WELCOME_PICK:
            if (w->page == WELCOME_LANG) welcome_lang(ev->track_index);
            else if (w->page == WELCOME_THEME) theme_set((ThemeId)ev->track_index);
            else w->cursor = ev->track_index;
            break;
        default: {
            bool up = ev->type == UI_ACTION_CURSOR_UP, down = ev->type == UI_ACTION_CURSOR_DOWN;
            if (w->page == WELCOME_LANG) {
                if (up || down) welcome_lang(!w->cursor);
            } else if (w->page == WELCOME_THEME) {
                // Igual que el selector de temas, pero se aplica al moverse
                int c = (int)theme_get_current_id(), n = THEME_COUNT;
                if (ev->type == UI_ACTION_PAGE_PREV) c = (c + n - 1) % n;
                else if (ev->type == UI_ACTION_PAGE_NEXT) c = (c + 1) % n;
                else if (up && c >= THEME_PICK_COLS) c -= THEME_PICK_COLS;
                else if (down && c / THEME_PICK_COLS < (n - 1) / THEME_PICK_COLS) c = c + THEME_PICK_COLS < n ? c + THEME_PICK_COLS : n - 1;
                theme_set((ThemeId)c);
            } else if (w->page == WELCOME_MUSIC) {
                if (up) w->cursor = (w->cursor + MENU_ITEMS - 1) % MENU_ITEMS;
                if (down) w->cursor = (w->cursor + 1) % MENU_ITEMS;
            }
            break;
        }
    }
}

// Una vez para todos. Si no hay configuración de antes, parte con el idioma de la consola
static void welcome_first_start(void) {
    if (g_settings.welcomed) return;
    if (!g_settings.existed && R_SUCCEEDED(cfguInit())) {
        u8 lang = CFG_LANGUAGE_EN;
        if (R_SUCCEEDED(CFGU_GetSystemLanguage(&lang))) g_settings.lang = lang == CFG_LANGUAGE_ES ? LANG_ES : LANG_EN;
        cfguExit();
        i18n_set(g_settings.lang);
    }
    open_welcome();
}

static void handle_themes_event(const UIEvent* ev) {
    int n = THEME_COUNT, c = s_theme_cursor;
    switch (ev->type) {
        case UI_ACTION_THEMES_CLOSE: s_themes_open = false; break;
        case UI_ACTION_PAGE_PREV:   c = (c + n - 1) % n; break;
        case UI_ACTION_PAGE_NEXT:   c = (c + 1) % n; break;
        case UI_ACTION_CURSOR_UP:   if (c >= THEME_PICK_COLS) c -= THEME_PICK_COLS; break;
        case UI_ACTION_CURSOR_DOWN: c = c + THEME_PICK_COLS < n ? c + THEME_PICK_COLS
                                      : (c / THEME_PICK_COLS < (n - 1) / THEME_PICK_COLS ? n - 1 : c); break;
        case UI_ACTION_THEME_PICK:
            if (ev->track_index >= 0) c = ev->track_index;
            theme_set((ThemeId)c);
            settings_save();
            break;
        default: break;
    }
    s_theme_cursor = c;
}

// ---------------------------------------------------------------------------
// Juego de ritmo: la canción se toca con 2,5 s de adelanto guardado, para conocer las notas
// antes de que suenen. Por eso cada partida empieza la canción desde el principio.
// ---------------------------------------------------------------------------

#ifdef SOUND3DS_AUTOTEST
static bool s_rhythm_bot = false;
#endif

// Ritmo y Salto comparten todo menos la acción y qué tan seguidas van las notas
static bool game_is_rhythm(void) {
    return g_settings.game == GAME_RHYTHM || g_settings.game == GAME_JUMP;
}

static int chart_config(void) {
    return g_settings.rh_level + (g_settings.game == GAME_JUMP ? CHART_JUMP : 0);
}

static bool rhythm_live(void) {
    return s_rhythm_on && (s_rhythm.phase == RH_COUNT || s_rhythm.phase == RH_PLAY);
}

// La dificultad nueva vale desde la próxima partida
static void rhythm_set_level(int level) {
    g_settings.rh_level = level;
    settings_save();
    if (s_rhythm_on) audio_set_ahead(true, chart_config());
    if (!rhythm_live()) s_rhythm.level = (ChartLevel)level;
}

// La canción actual, desde el principio
static void rhythm_restart(void) {
    if (s_playing_src == SRC_NONE || s_radio_k >= 0) return;
    u32 before = audio_ahead_epoch();
    s_playback.is_playing = true;     // seek_to retoma la música solo si sonaba
    seek_to(0.0f);
    if (audio_ahead_epoch() == before) {
        // Aún no se podía adelantar (recién conectando): pedirla de nuevo
        int cur = list_current(s_playing_src);
        if (cur >= 0) play_at(s_playing_src, cur);
        else s_playback.is_playing = audio_is_playing();
    }
}

static void rhythm_next(void) {
    rhythm_set_phase(&s_rhythm, RH_OFFER);   // si no hay siguiente, queda el cartel
    play_step(1, true);
}

// Botones del juego. Devuelve los que quedan para el resto de la interfaz
static u32 rhythm_keys(u32 kDown) {
    if (!s_rhythm_on) return kDown;
    if (rhythm_live()) {
        if (s_playback.is_playing) {
            if (kDown & KEY_START) toggle_play_pause();
        } else {
            if (kDown & (KEY_START | KEY_A)) toggle_play_pause();
            else if (kDown & KEY_X) rhythm_restart();
            else if (kDown & KEY_B) s_show_game = false;
        }
        return kDown & KEY_TOUCH;
    }
    if (kDown & KEY_Y) rhythm_set_level((g_settings.rh_level + 1) % CHART_LEVELS);
    if ((kDown & KEY_X) && s_rhythm.phase != RH_IDLE) rhythm_restart();
    if ((kDown & KEY_A) && s_rhythm.phase == RH_RESULT) {
        rhythm_next();
        kDown &= ~KEY_A;
    }
    return kDown & ~(KEY_X | KEY_Y);
}

// Un cuadro. overlay: hay un menú encima (Configuración, un aviso...)
static void rhythm_tick(bool visible, bool overlay, float dt, u32 kDown, u32 kHeld) {
    if (visible != s_rhythm_on) {
        s_rhythm_on = visible;
        s_rhythm_epoch = audio_ahead_epoch();
        if (visible && !audio_set_ahead(true, chart_config())) {
            s_rhythm_on = s_show_game = false;
            set_status("No hay memoria para el juego de ritmo");
            return;
        }
        if (!visible) audio_set_ahead(false, chart_config());
        s_rhythm.level = (ChartLevel)g_settings.rh_level;
        s_rhythm.jump = g_settings.game == GAME_JUMP;
        rhythm_set_phase(&s_rhythm, RH_OFFER);
        if (!visible) return;
    }
    if (!visible) return;

    if (audio_ahead_epoch() != s_rhythm_epoch) {
        // Empezó una canción (o se adelantó la barra): partida nueva
        s_rhythm_epoch = audio_ahead_epoch();
        if (s_playing_src != SRC_NONE && s_radio_k < 0) {
            rhythm_begin(&s_rhythm, (ChartLevel)g_settings.rh_level, g_settings.game == GAME_JUMP, s_playback.title, s_playback.artist);
            s_rhythm.practice = s_seek_base_ms > 0;
        }
    }
    s_rhythm.radio = s_radio_k >= 0;
    if (s_playing_src == SRC_NONE || s_radio_k >= 0) {
        rhythm_set_phase(&s_rhythm, RH_IDLE);
        if (audio_ahead_active() && audio_ahead_ready()) audio_ahead_release();   // la radio suena igual
    } else if (s_rhythm.phase == RH_IDLE || (rhythm_live() && s_playback.stream_error)) {
        rhythm_set_phase(&s_rhythm, RH_OFFER);
    }

#ifdef SOUND3DS_AUTOTEST
    // Jugador de prueba: toca cada nota a tiempo, con algún error de vez en cuando
    if (s_rhythm_bot && s_rhythm.phase == RH_PLAY) {
        static const u32 k[CHART_LANES] = { KEY_DLEFT, KEY_DUP, KEY_X, KEY_A };
        for (int i = 0; i < RHYTHM_MAX_NOTES; i++) {
            const RhythmNote* n = &s_rhythm.notes[i];
            if (s_rhythm.jump && s_rhythm.clock - s_rhythm.cal > n->t + 100) continue;
            int h = ((int)n->t / 7) % 23;
            if (s_rhythm.jump && s_rhythm.jump_at > n->t - 20) continue;   // un solo toque por obstáculo
            if (n->used && !n->judge && h != 0 && s_rhythm.clock - s_rhythm.cal >= n->t + (h < 4 ? 60 : -8)) kDown |= s_rhythm.jump ? KEY_A : k[n->lane];
        }
        kHeld |= kDown;
    }
#endif
    if (rhythm_live() && overlay && s_playback.is_playing) toggle_play_pause();
    if (rhythm_update(&s_rhythm, dt, audio_get_position_ms(), s_playback.is_playing, audio_ahead_ready(), kDown, kHeld))
        audio_ahead_release();
    if (s_rhythm.phase == RH_RESULT && s_rhythm.phase_t > 15.0f && !overlay) rhythm_next();
}

static void handle_settings_event(const UIEvent* ev) {
    SettingsViewModel* vm = &s_settings_vm;
    switch (ev->type) {
        // Arriba/abajo recorren la página; las páginas se cambian con las pestañas o L/R
        case UI_ACTION_CURSOR_UP: {
            int pg = SETTINGS_PAGE_OF(vm->cursor);
            vm->cursor = vm->cursor > SETTINGS_PAGE_FIRST(pg) ? vm->cursor - 1 : SETTINGS_PAGE_LAST(pg);
            break;
        }
        case UI_ACTION_CURSOR_DOWN: {
            int pg = SETTINGS_PAGE_OF(vm->cursor);
            vm->cursor = vm->cursor < SETTINGS_PAGE_LAST(pg) ? vm->cursor + 1 : SETTINGS_PAGE_FIRST(pg);
            break;
        }
        case UI_ACTION_SETTINGS_PAGE: {
            int pg = SETTINGS_PAGE_OF(vm->cursor);
            int np = ev->option > 0 ? ev->option - 1
                   : (pg + (ev->option < 0 ? SETTINGS_PAGES - 1 : 1)) % SETTINGS_PAGES;
            if (np != pg && np >= 0 && np < SETTINGS_PAGES) vm->cursor = SETTINGS_PAGE_FIRST(np);
            break;
        }
        case UI_ACTION_SETTINGS_CLOSE: s_settings_open = false; break;
        case UI_ACTION_SETTINGS_TOGGLE: {
            int row = ev->track_index >= 0 ? ev->track_index : vm->cursor;
            vm->cursor = row;
            if (row == SETTINGS_ROW_LANG) {
                Lang l = ev->option > 0 ? (ev->option == 2 ? LANG_EN : LANG_ES)
                                        : (g_settings.lang == LANG_EN ? LANG_ES : LANG_EN);
                g_settings.lang = l;
                i18n_set(g_settings.lang);
                settings_save();
            } else if (row == SETTINGS_ROW_LED) {
                g_settings.led_rgb = !g_settings.led_rgb;
                settings_save();
                set_status(g_settings.led_rgb ? "LED RGB activado" : "LED RGB desactivado");
            } else if (row == SETTINGS_ROW_LID) {
                // En pantalla van Toque, Mantener, Buscar y Apagados
                static const LidKeys order[4] = { LID_KEYS_TAP, LID_KEYS_HOLD, LID_KEYS_SEEK, LID_KEYS_OFF };
                int k = 0;
                for (int i = 0; i < 4; i++) if (order[i] == g_settings.lid_keys) k = i;
                k = ev->option > 0 ? ev->option - 1 : (ev->option < 0 ? (k + 3) % 4 : (k + 1) % 4);
                g_settings.lid_keys = order[k < 0 || k > 3 ? 0 : k];
                settings_save();
            } else if (row == SETTINGS_ROW_SLEEP) {
                int k = ev->option > 0 ? ev->option - 1
                      : (s_sleep_opt + (ev->option < 0 ? SLEEP_OPTS - 1 : 1)) % SLEEP_OPTS;
                sleep_set(k);
            } else if (row == SETTINGS_ROW_THEME) {
                open_themes();
            } else if (row == SETTINGS_ROW_VIZ) {
                g_settings.viz = ev->option > 0 ? ev->option - 1
                               : (g_settings.viz + (ev->option < 0 ? VIZ_COUNT - 1 : 1)) % VIZ_COUNT;
                settings_save();
            } else if (row == SETTINGS_ROW_WELCOME) {
                open_welcome();
            } else if (row == SETTINGS_ROW_GAME) {
                g_settings.game = ev->option > 0 ? ev->option - 1 : (g_settings.game + (ev->option < 0 ? GAME_COUNT - 1 : 1)) % GAME_COUNT;
                // Si había uno a la vista, el nuevo entra desde cero
                if (s_rhythm_on) {
                    audio_set_ahead(false, chart_config());
                    s_rhythm_on = false;
                }
                settings_save();
            } else if (row == SETTINGS_ROW_RHLEVEL) {
                rhythm_set_level(ev->option > 0 ? ev->option - 1
                                 : (g_settings.rh_level + (ev->option < 0 ? CHART_LEVELS - 1 : 1)) % CHART_LEVELS);
            } else if (row == SETTINGS_ROW_LOCALTOP) {
                g_settings.local_viz = ev->option > 0 ? ev->option == 2 : !g_settings.local_viz;
                settings_save();
            } else if (row == SETTINGS_ROW_EQ) {
                g_settings.eq = ev->option > 0 ? ev->option - 1
                              : (g_settings.eq + (ev->option < 0 ? FX_EQ_COUNT - 1 : 1)) % FX_EQ_COUNT;
                fx_set_eq(g_settings.eq);
                settings_save();
            } else if (row == SETTINGS_ROW_NORM) {
                g_settings.norm = !g_settings.norm;
                fx_set_norm(g_settings.norm);
                settings_save();
            } else if (row == SETTINGS_ROW_BG) {
                // Si está activo, el botón lo detiene
                if (bg_running()) bg_toggle(false);
                else open_bg_pick_sheet();   // elegir qué suena
            } else if (row == SETTINGS_ROW_BGMUSIC) {
                open_bg_music_sheet();
            } else if (row == SETTINGS_ROW_ACCOUNT) {
                // Tres líneas: SoundCloud, servidor y Bandcamp (con A, la primera conectada)
                int line = ev->option > 0 ? ev->option - 1
                         : account_connected() ? 0 : subsonic_configured() ? 1 : bandcamp_connected() ? 2 : 0;
                if (line == 2) {
                    if (bandcamp_connected()) {
                        s_dialog_kind = DLG_DISCONNECT_BANDCAMP;
                        snprintf(s_dialog.title, sizeof(s_dialog.title), "¿Desconectar Bandcamp?");
                        snprintf(s_dialog.body, sizeof(s_dialog.body), "Se borrará la sesión guardada en la tarjeta SD.");
                        s_dialog.account_icon = true;
                        snprintf(s_dialog.yes, sizeof(s_dialog.yes), "Desconectar");
                        snprintf(s_dialog.no, sizeof(s_dialog.no), "Cancelar");
                        s_dialog_open = true;
                    } else {
                        set_status("Conecta Bandcamp desde Sound3DS Share");
                    }
                } else if (line == 1) {
                    if (subsonic_configured()) {
                        s_dialog_kind = DLG_DISCONNECT_SERVER;
                        snprintf(s_dialog.title, sizeof(s_dialog.title), "¿Desconectar el servidor?");
                        snprintf(s_dialog.body, sizeof(s_dialog.body), "Se borrará el token guardado en la tarjeta SD.");
                        s_dialog.account_icon = true;
                        snprintf(s_dialog.yes, sizeof(s_dialog.yes), "Desconectar");
                        snprintf(s_dialog.no, sizeof(s_dialog.no), "Cancelar");
                        s_dialog_open = true;
                    } else {
                        set_status("Conecta tu servidor desde Sound3DS Share");
                    }
                } else if (account_connected()) {
                    s_dialog_kind = DLG_DISCONNECT;
                    snprintf(s_dialog.title, sizeof(s_dialog.title), "¿Desconectar la cuenta?");
                    snprintf(s_dialog.body, sizeof(s_dialog.body), "Se borrará la sesión guardada en la tarjeta SD.");
                    s_dialog.account_icon = true;
                    snprintf(s_dialog.yes, sizeof(s_dialog.yes), "Desconectar");
                    snprintf(s_dialog.no, sizeof(s_dialog.no), "Cancelar");
                    s_dialog_open = true;
                } else {
                    set_status("Conéctala desde Sound3DS Share en el PC");
                }
            } else if (row == SETTINGS_ROW_RECEIVE) {
                open_scan();
            }
#ifdef SOUND3DS_DEV
            else if (row == SETTINGS_ROW_DEVSEND) dev_send();
            else if (row == SETTINGS_ROW_DEVINDEX) {
                dev_reindex();
                vm->dev_reindex = dev_reindex_set();
            }
#endif
            break;
        }
        default: break;
    }
}

// ---------------------------------------------------------------------------
// Modo segundo plano: activar o detener y preparar la música, sin trabar la app
// ---------------------------------------------------------------------------

static void open_dialog(DialogKind kind, const char* title, const char* body, const char* yes, const char* no) {
    memset(&s_dialog, 0, sizeof(s_dialog));
    s_dialog_kind = kind;
    snprintf(s_dialog.title, sizeof(s_dialog.title), "%s", title);
    snprintf(s_dialog.body, sizeof(s_dialog.body), "%s", body);
    snprintf(s_dialog.yes, sizeof(s_dialog.yes), "%s", yes);
    snprintf(s_dialog.no, sizeof(s_dialog.no), "%s", no);
    s_dialog_open = true;
}

static void bg_op_start(bool start) {
    if (!bg_op_begin(start)) return;
    // La música pasa al módulo: la de la app se pausa al terminar (ver bg_poll)
    aptSetHomeAllowed(false);   // son unos segundos; que no quede a medias
    open_dialog(DLG_BG_BUSY, start ? "Activando el segundo plano" : "Deteniendo el segundo plano", "", "", "");
    s_dialog.progress = true;
    s_dialog.fraction = -1.0f;
}

// ¿Queda alguna canción de la lista elegida?
static bool bg_has_music(void) {
    static u64 q[BG_QUEUE_MAX];
    int n = bgstore_queue_load(q, BG_QUEUE_MAX);
    for (int i = 0; i < n; i++) if (bgstore_has(q[i])) return true;
    return false;
}

// Activa (con el aviso de beta, salvo que se haya pedido no verlo más) o detiene
static void bg_toggle(bool start) {
    if (bg_op_busy()) return;
    if (!start) { bg_op_start(false); return; }
    if (!bg_available()) { set_status("Esta versión no trae el modo segundo plano"); return; }
    if (!bg_has_music()) {
        set_status("Primero elige la música: en Local, abre un álbum y pulsa Y");
        return;
    }
    if (g_settings.bg_warned) { bg_op_start(true); return; }
    open_dialog(DLG_BG_BETA, "Segundo plano: función en beta", "", "Activar", "Cancelar");
    static const char* const notes[] = {
        "Puede fallar, cortarse o colgar la consola: guarda tu partida seguido.",
        "Funciona con muchos juegos, pero no con todos.",
        "En 2DS y 3DS (no New), los juegos grandes como Smash Bros. reinician la consola al abrir y cerrar: "
        "la música se corta un momento y vuelve sola.",
        "Puede haber tirones cuando un juego carga.",
    };
    s_dialog.note_count = (int)(sizeof(notes) / sizeof(notes[0]));
    for (int i = 0; i < s_dialog.note_count; i++) s_dialog.notes[i] = notes[i];
}

static void bg_result_status(BgResult r, unsigned long code) {
    char msg[96];
    switch (r) {
        case BG_STOPPED: set_status("Segundo plano detenido"); break;
        case BG_STOP_FAILED: set_status("El segundo plano no respondió. Reinicia la consola"); break;
        case BG_OK:
        case BG_ALREADY:
            if (r == BG_OK && audio_is_playing()) toggle_play_pause();
            if (bg_last_menu < 0) set_status("Segundo plano activo. No se pudo preparar el menú HOME");
            else set_status("Segundo plano activo: sal con HOME y abre un juego");
            break;
        case BG_NO_MODULE: set_status("Esta versión no trae el modo segundo plano"); break;
        case BG_NO_LUMA: set_status("El segundo plano necesita Luma3DS"); break;
        case BG_WRITE_FAILED: set_status("No se pudo copiar el módulo a la SD"); break;
        default:
            snprintf(msg, sizeof(msg), L("No se pudo iniciar (%08lX). Revisa la opción de Luma"), code);
            set_status(msg);
            break;
    }
}

static void conv_open_progress(void) {
    open_dialog(DLG_CONV, "Preparando tu música", "", "Ocultar", "Cancelar");
    s_dialog.progress = true;
}

// Prepara para el segundo plano las canciones que se ven en la lista de Local
static void conv_begin_list(void) {
    s_sheet_open = false;
    if (bgconv_busy()) { conv_open_progress(); return; }
    const SearchViewModel* v = &s_local_view;
    int songs = 0;
    for (int i = 0; i < v->total_results; i++) if (!IS_LOCAL_RADIO(s_local_map[i])) songs++;
    if (songs == 0) {
        set_status("No hay canciones en esta lista");
        return;
    }
    if (songs > BGCONV_MAX) {
        char msg[96];
        snprintf(msg, sizeof(msg), L("Son %d canciones: elige un álbum o playlist de hasta %d"), songs, BGCONV_MAX);
        set_status(msg);
        return;
    }
    bgconv_list_clear();
    for (int i = 0; i < v->total_results; i++) {
        if (IS_LOCAL_RADIO(s_local_map[i])) continue;
        const LocalTrack* t = &s_local_all[s_local_map[i]];
        bgconv_list_add(t->path, t->title, bgstore_key(t->path, t->file_size));
    }
    if (bgconv_start()) conv_open_progress();
    else set_status("No se pudo empezar la preparación");
}

static bool s_marks_changed = false;   // cambió lo que hay en el almacén: rehacer su vista

static void conv_result(const BgConvStatus* st) {
    char msg[128];
    // Si estaba a la vista (o preguntando si cancelar), ese diálogo ya no aplica
    if (s_dialog_open && (s_dialog_kind == DLG_CONV || s_dialog_kind == DLG_CONV_CANCEL)) s_dialog_open = false;
    switch (st->state) {
        case BGCONV_DONE:
            if (st->failed) snprintf(msg, sizeof(msg), L("%d canciones listas; %d no se pudieron leer."), st->songs - st->failed, st->failed);
            else snprintf(msg, sizeof(msg), L("%d canciones listas para el segundo plano."), st->songs);
            bg_reload();   // si el módulo está tocando, pasa a esta lista
            s_marks_changed = true;
            if (!s_dialog_open && !bg_running()) open_dialog(DLG_CONV_DONE, "Música preparada", msg, "Activar", "Después");
            else set_status(msg);
            break;
        case BGCONV_CANCELLED:   set_status("Preparación cancelada"); break;
        case BGCONV_NO_SPACE:    set_status("No hay espacio suficiente en la SD"); break;
        case BGCONV_NONE_OK:     set_status("No se pudo leer ninguna canción"); break;
        default:                 set_status("Error al escribir en la SD. Puedes seguir desde el menú Y"); break;
    }
}

// Llamar en cada cuadro
static void bg_poll(void) {
    {
        // Consultar al sistema solo de vez en cuando
        static u64 checked = 0;
        u64 t = osGetTime();
        if (!checked || t - checked > 5000) {
            checked = t;
            s_settings_vm.bg_running = bg_running();
        }
        headset_suspend(s_settings_vm.bg_running || bg_op_busy());
    }
    // Los demás diálogos llenan s_dialog campo por campo: aquí se decide si lleva barra
    s_dialog.progress = s_dialog_kind == DLG_BG_BUSY || s_dialog_kind == DLG_CONV;
    if (s_dialog_kind != DLG_BG_BETA) s_dialog.note_count = 0;
    BgResult r;
    unsigned long code;
    if (bg_op_take(false, &r, &code)) {
        aptSetHomeAllowed(true);
        if (s_dialog_open && s_dialog_kind == DLG_BG_BUSY) s_dialog_open = false;
        s_settings_vm.bg_running = bg_running();
        bg_result_status(r, code);
        // Se detuvo para escuchar aquí: tocar lo que se había pedido
        PendingPlay p = s_pending_play;
        s_pending_play = PEND_NONE;
        if (r == BG_STOPPED) {
            if (p == PEND_TRACK) play_track(s_pending_src, s_pending_idx);
            else if (p == PEND_LOCAL) play_local(s_pending_idx);
            else if (p == PEND_TOGGLE) toggle_play_pause();
        }
    } else if (bg_op_busy() && s_dialog_open && s_dialog_kind == DLG_BG_BUSY) {
        const char* text;
        int step, steps;
        bg_op_progress(&text, &step, &steps);
        if (steps > 0) snprintf(s_dialog.body, sizeof(s_dialog.body), "%s (%d/%d)", L(text), step, steps);
        else snprintf(s_dialog.body, sizeof(s_dialog.body), "%s", L(text));
        s_dialog.fraction = steps > 0 ? (float)step / (float)steps : -1.0f;
        snprintf(s_dialog.detail, sizeof(s_dialog.detail), "No apagues la consola");
    }

    if (s_marks_changed && s_local_scanned) {
        s_marks_changed = false;
        if (s_show_bg_album) local_apply_filter(s_local_filter);
    }

    BgConvStatus st;
    if (bgconv_take_result(&st)) {
        conv_result(&st);
    } else if (bgconv_busy() && s_dialog_open && s_dialog_kind == DLG_CONV) {
        bgconv_get_status(&st);
        s_dialog.fraction = st.fraction;
        if (st.title[0]) snprintf(s_dialog.body, sizeof(s_dialog.body), "%d/%d  %s", st.index + 1, st.total, st.title);
        else snprintf(s_dialog.body, sizeof(s_dialog.body), "%s", L("Revisando la lista"));
        if (st.eta_s < 0) snprintf(s_dialog.detail, sizeof(s_dialog.detail), "%s", L("Calculando cuánto falta"));
        else if (st.eta_s < 60) snprintf(s_dialog.detail, sizeof(s_dialog.detail), "%s", L("Falta menos de un minuto"));
        else snprintf(s_dialog.detail, sizeof(s_dialog.detail), L("Faltan unos %d min"), (st.eta_s + 30) / 60);
    }
}

// ---------------------------------------------------------------------------
// Playlists propias (Local)
// ---------------------------------------------------------------------------

// Rehace el cover flow y deja enfocada la playlist p (o el mismo álbum si p < 0)
static void playlists_refresh(int focus_playlist) {
    local_apply_filter(s_local_filter);
    if (focus_playlist < 0) return;
    for (int i = 0; i < s_vis_count; i++)
        if (s_vis_albums[i] == LIB_PL(focus_playlist)) {
            s_cf_index = i;
            s_cf_pos = (float)i;
            local_fill_album_view();
        }
}

// Convierte lo que se ve en la lista (álbum, playlist, favoritos...) para el segundo plano
static void sheet_add_bg_item(void) {
    s_sheet_bg_item = s_sheet_bg_del_item = -1;
    if (!bg_available()) return;
    s_sheet_bg_item = s_sheet.count;
    snprintf(s_sheet.items[s_sheet.count], sizeof(s_sheet.items[0]), "%s",
             bgconv_busy() ? L("Ver el avance del segundo plano") : L("Usar esta lista en segundo plano"));
    s_sheet.checked[s_sheet.count++] = false;
    if (s_sheet_track >= 0 && track_bg_ready(&s_local_all[s_sheet_track])) {
        s_sheet_bg_del_item = s_sheet.count;
        snprintf(s_sheet.items[s_sheet.count], sizeof(s_sheet.items[0]), "%s", L("Borrar su versión de segundo plano"));
        s_sheet.checked[s_sheet.count++] = false;
    }
}

// --- Lo convertido para el segundo plano (Configuración -> Reproducción) ---

typedef enum { BGDEL_ALL, BGDEL_NOT_IN_LIST, BGDEL_ORPHANS } BgDelete;
static BgDelete s_bgdel_what;
static int s_bgmusic_opts[4];   // qué hace cada fila del menú

static int cmp_u64(const void* a, const void* b) {
    u64 x = *(const u64*)a, y = *(const u64*)b;
    return x < y ? -1 : x > y;
}

// Junta las claves por borrar (o solo las cuenta si out es NULL)
static int bg_select(BgDelete what, u64* out) {
    int n = bgstore_count(NULL), keep_n = 0, res = 0;
    if (n == 0) return 0;
    u64* keys = malloc((size_t)n * sizeof(u64));
    u64* keep = malloc((size_t)(s_local_count + BG_QUEUE_MAX) * sizeof(u64));
    if (keys && keep) {
        n = bgstore_keys(keys, n);
        if (what == BGDEL_NOT_IN_LIST) keep_n = bgstore_queue_load(keep, BG_QUEUE_MAX);
        if (what == BGDEL_ORPHANS)
            for (int i = 0; i < s_local_count; i++) keep[keep_n++] = bgstore_key(s_local_all[i].path, s_local_all[i].file_size);
        qsort(keep, (size_t)keep_n, sizeof(u64), cmp_u64);
        for (int i = 0; i < n; i++) {
            if (keep_n > 0 && bsearch(&keys[i], keep, (size_t)keep_n, sizeof(u64), cmp_u64)) continue;
            if (out) out[res] = keys[i];
            res++;
        }
    }
    free(keys);
    free(keep);
    return res;
}

static void open_bg_music_sheet(void) {
    u64 bytes;
    int n = bgstore_count(&bytes);
    if (n == 0) {
        set_status("Aún no hay música de segundo plano: en Local, elige un álbum y pulsa Y");
        return;
    }
    memset(&s_sheet, 0, sizeof(s_sheet));
    s_sheet_kind = SHEET_BG_MUSIC;
    s_sheet_bg_item = s_sheet_bg_del_item = s_sheet_delete_item = -1;
    snprintf(s_sheet.title, sizeof(s_sheet.title), L("Segundo plano: %d canciones, %d MB"), n, (int)((bytes + (1 << 20) - 1) >> 20));
    s_bgmusic_opts[0] = -1;   // verlas
    snprintf(s_sheet.items[s_sheet.count++], sizeof(s_sheet.items[0]), "%s", L("Ver las canciones en Local"));
    static const char* const opts[3] = { "Borrar todas (%d)", "Dejar solo la lista actual (borra %d)",
                                         "Borrar las que ya no están en Local (%d)" };
    static const BgDelete what[3] = { BGDEL_ORPHANS, BGDEL_NOT_IN_LIST, BGDEL_ALL };
    for (int k = 0; k < 3; k++) {
        if (what[k] == BGDEL_ORPHANS && (s_scan_thread || local_scan_left_out() > 0 || s_local_count == 0)) continue;
        int c = bg_select(what[k], NULL);
        if (c == 0 || (what[k] == BGDEL_NOT_IN_LIST && c == n)) continue;
        s_bgmusic_opts[s_sheet.count] = what[k];
        snprintf(s_sheet.items[s_sheet.count++], sizeof(s_sheet.items[0]), L(opts[what[k]]), c);
    }
    s_sheet_open = true;
}

// --- Iniciar desde Configuración: elegir entre lo ya convertido ---

static int s_bgpick[SHEET_MAX];   // qué es cada fila: LIB_BG (todas), un álbum o LIB_PL(p)

// Canciones convertidas de un álbum, playlist o todas, en su orden. total: cuántas tiene
static int bg_pick_keys(int what, u64* out, int max, int* total) {
    bool pl = LIB_IS_PL(what);
    const LibAlbum* a = what >= 0 && what < library_album_count() ? library_album(what) : NULL;
    int n = 0, all = 0;
    int count = pl ? playlists_size(LIB_PL_INDEX(what)) : what == LIB_BG ? s_local_count : a ? a->count : 0;
    for (int k = 0; k < count; k++) {
        int i = pl ? find_local_track(playlists_song(LIB_PL_INDEX(what), k)) : (a ? a->first : 0) + k;
        if (i < 0) continue;   // radio, o ya no está en la SD
        all++;
        if (!track_bg_ready(&s_local_all[i])) continue;
        if (out && n < max) out[n] = bgstore_key(s_local_all[i].path, s_local_all[i].file_size);
        n++;
    }
    if (total) *total = all;
    return n;
}

static void bg_pick_add(int what, const char* name) {
    int total, n = bg_pick_keys(what, NULL, 0, &total);
    if (n == 0 || s_sheet.count >= SHEET_MAX) return;
    char tail[24];
    if (n == total || what == LIB_BG) snprintf(tail, sizeof(tail), " (%d)", n);
    else snprintf(tail, sizeof(tail), " (%d/%d)", n, total);
    // Que un nombre largo no tape la cantidad (sin cortar una letra UTF-8 por la mitad)
    size_t len = strlen(name);
    if (len > 34) {
        len = 34;
        while (len > 0 && ((unsigned char)name[len] & 0xC0) == 0x80) len--;
    }
    snprintf(s_sheet.items[s_sheet.count], sizeof(s_sheet.items[0]), "%.*s%s%s", (int)len, name, name[len] ? "..." : "", tail);
    s_bgpick[s_sheet.count++] = what;
}

static void open_bg_pick_sheet(void) {
    if (bg_op_busy()) return;
    if (!bg_available()) { set_status("Esta versión no trae el modo segundo plano"); return; }
    if (!s_local_scanned) { set_status("Leyendo tu música..."); return; }
    memset(&s_sheet, 0, sizeof(s_sheet));
    s_sheet_kind = SHEET_BG_PICK;
    s_sheet_bg_item = s_sheet_bg_del_item = s_sheet_delete_item = -1;
    snprintf(s_sheet.title, sizeof(s_sheet.title), "%s", L("¿Qué suena en segundo plano?"));
    bg_pick_add(LIB_BG, L("Todas las preparadas"));
    for (int al = 0; al < library_album_count(); al++) bg_pick_add(al, L(library_album(al)->name));
    for (int p = 0; p < playlists_count(); p++) bg_pick_add(LIB_PL(p), playlists_name(p));
    if (s_sheet.count == 0) {
        set_status("Primero prepara música: en Local, abre un álbum y pulsa Y");
        return;
    }
    s_sheet_open = true;
}

static void bg_pick_chosen(int what) {
    s_sheet_open = false;
    static u64 keys[BG_QUEUE_MAX];
    int n = bg_pick_keys(what, keys, BG_QUEUE_MAX, NULL);
    // La preparación en curso guarda su propia lista al terminar
    if (bgconv_busy()) { set_status("Espera a que termine la preparación"); return; }
    if (n > BG_QUEUE_MAX) {
        char msg[96];
        snprintf(msg, sizeof(msg), L("Sonarán las primeras %d canciones"), BG_QUEUE_MAX);
        set_status(msg);
        n = BG_QUEUE_MAX;
    }
    if (n == 0 || !bgstore_queue_save(keys, n)) { set_status("No se pudo guardar la lista en la SD"); return; }
    bg_toggle(true);
}

// Muestra en Local las canciones que ya están convertidas
static void show_bg_album(void) {
    s_sheet_open = false;
    s_settings_open = false;
    enter_mode(MODE_LOCAL);
    s_show_bg_album = true;
    if (!s_local_scanned) return;
    local_apply_filter("");
    for (int i = 0; i < s_vis_count; i++)
        if (s_vis_albums[i] == LIB_BG) {
            s_cf_index = i;
            s_cf_pos = (float)i;
            local_fill_album_view();
        }
}

static void ask_bg_clear(BgDelete what) {
    s_sheet_open = false;
    if (bgconv_busy()) {
        set_status("Espera a que termine la preparación");
        return;
    }
    // El módulo tiene abierta la canción que suena
    if (what == BGDEL_ALL && bg_running()) {
        set_status("Primero detén el segundo plano");
        return;
    }
    s_bgdel_what = what;
    char body[128];
    snprintf(body, sizeof(body), L("Se borran %d versiones livianas. Tus canciones no se tocan."), bg_select(what, NULL));
    open_dialog(DLG_BG_CLEAR, "¿Borrar la música de segundo plano?", body, "Borrar", "Cancelar");
}

static void bg_clear_confirmed(void) {
    int n = bgstore_count(NULL), done = 0;
    u64* keys = malloc((size_t)(n > 0 ? n : 1) * sizeof(u64));
    n = keys ? bg_select(s_bgdel_what, keys) : 0;
    for (int i = 0; i < n; i++) done += bgstore_remove(keys[i]);
    free(keys);
    if (s_bgdel_what == BGDEL_ALL) bgstore_queue_save(NULL, 0);
    s_marks_changed = true;
    char msg[96];
    snprintf(msg, sizeof(msg), L("%d versiones borradas"), done);
    set_status(msg);
}

static void sheet_add_items(void) {
    s_sheet_kind = SHEET_ADD_TO;
    const char* title = s_sheet_track >= 0 ? s_local_all[s_sheet_track].title : "";
    snprintf(s_sheet.title, sizeof(s_sheet.title), "%s %s", L("Agregar a:"), title);
    s_sheet.count = 0;
    snprintf(s_sheet.items[s_sheet.count], sizeof(s_sheet.items[0]), "%s", L("+ Nueva playlist..."));
    s_sheet.checked[s_sheet.count++] = false;
    for (int p = 0; p < playlists_count() && s_sheet.count < SHEET_MAX - 3; p++) {
        snprintf(s_sheet.items[s_sheet.count], sizeof(s_sheet.items[0]), "%s", playlists_name(p));
        s_sheet.checked[s_sheet.count++] = s_sheet_track >= 0 && playlists_contains(p, s_local_all[s_sheet_track].path);
    }
    sheet_add_bg_item();
    // Al final, lejos de "+ Nueva playlist": borrar el archivo de la SD (pide confirmación)
    s_sheet_delete_item = -1;
    if (s_sheet_track >= 0 && s_sheet_playlist < 0) {
        s_sheet_delete_item = s_sheet.count;
        snprintf(s_sheet.items[s_sheet.count], sizeof(s_sheet.items[0]), "%s", L("Borrar la canción de la SD"));
        s_sheet.checked[s_sheet.count++] = false;
    }
    s_sheet.cursor = 0;
}

// Y (o el botón de la barra) en Local: dentro de una playlist propia, opciones de la
// playlist; en cualquier otro álbum, agregar la canción enfocada a una playlist
static void open_playlist_sheet(void) {
    if (!s_local_scanned) return;
    SearchViewModel* v = &s_local_view;
    int focus = s_vis_count > 0 ? s_vis_albums[s_cf_index] : 0;
    s_sheet_track = v->total_results > 0 ? s_local_map[v->cursor] : -1;
    if (IS_LOCAL_RADIO(s_sheet_track)) s_sheet_track = -1;   // las radios se editan en el .m3u
    memset(&s_sheet, 0, sizeof(s_sheet));
    if (s_vis_count > 0 && LIB_IS_PL(focus)) {
        s_sheet_kind = SHEET_IN_PLAYLIST;
        s_sheet_playlist = LIB_PL_INDEX(focus);
        snprintf(s_sheet.title, sizeof(s_sheet.title), "%s", playlists_name(s_sheet_playlist));
        static const char* opts[5] = { "Quitar la canción de la playlist", "Agregar la canción a otra playlist",
                                       "Renombrar la playlist", "Borrar la playlist", "Borrar la canción de la SD" };
        for (int k = s_sheet_track >= 0 ? 0 : 2; k < (s_sheet_track >= 0 ? 5 : 4); k++)
            snprintf(s_sheet.items[s_sheet.count++], sizeof(s_sheet.items[0]), "%s", L(opts[k]));
        sheet_add_bg_item();
    } else {
        if (s_sheet_track < 0) {
            set_status("Elige una canción para agregarla a una playlist");
            return;
        }
        s_sheet_playlist = -1;
        sheet_add_items();
    }
    s_sheet_open = true;
}

static void sheet_new_playlist(void) {
    char name[PLAYLIST_NAME_LEN] = "";
    s_sheet_open = false;
    if (!ui_open_keyboard(name, sizeof(name), L("Nombre de la playlist"), false) || !name[0]) return;
    int p = playlists_create(name);
    if (p < 0) {
        set_status(playlists_count() >= PLAYLISTS_MAX ? "Ya tienes el máximo de playlists" : "Ya hay una playlist con ese nombre");
        return;
    }
    if (s_sheet_track >= 0) playlists_add(p, s_local_all[s_sheet_track].path);
    char msg[96];
    snprintf(msg, sizeof(msg), L("Playlist creada: %s"), playlists_name(p));
    set_status(msg);
    playlists_refresh(-1);
}

// Pide confirmación para borrar de la SD la canción del menú
static void ask_delete_track(void) {
    s_sheet_open = false;
    if (s_sheet_track < 0) return;
    const LocalTrack* t = &s_local_all[s_sheet_track];
    snprintf(s_delete_path, sizeof(s_delete_path), "%s", t->path);
    s_dialog_kind = DLG_DELETE_TRACK;
    snprintf(s_dialog.title, sizeof(s_dialog.title), "%s", L("¿Borrar la canción?"));
    snprintf(s_dialog.body, sizeof(s_dialog.body), L("\"%s\" se borra de la tarjeta SD. No se puede deshacer."), t->title);
    s_dialog.account_icon = false;
    snprintf(s_dialog.yes, sizeof(s_dialog.yes), "Borrar");
    snprintf(s_dialog.no, sizeof(s_dialog.no), "Cancelar");
    s_dialog_open = true;
}

// Borra el archivo confirmado, lo saca de favoritos y playlists y relee la biblioteca
static void delete_track_confirmed(void) {
    if (!s_delete_path[0]) return;
    bool was_playing = s_playing_src == SRC_LOCAL && s_local_playing >= 0 &&
                       strcmp(s_local_all[s_local_playing].path, s_delete_path) == 0;
    // Si es la que suena, se detiene para soltar el archivo
    if (was_playing) {
        local_stop_stream();
        audio_stop();
        s_playback.is_playing = false;
        s_list_ended = true;
    }
    u64 bg_key = bgstore_key_of_file(s_delete_path);   // antes de borrarlo: depende del tamaño
    if (remove(s_delete_path) != 0) {
        dlog("borrar: fallo remove(%s)", s_delete_path);
        set_status("No se pudo borrar la canción");
        s_delete_path[0] = 0;
        return;
    }
    dlog("borrar: %s", s_delete_path);
    if (bg_key && bgstore_has(bg_key)) bgstore_remove(bg_key);
    if (favorites_has(s_delete_path)) favorites_toggle(s_delete_path);
    for (int p = 0; p < playlists_count(); p++) playlists_remove(p, s_delete_path);
    local_remove_track(find_local_track(s_delete_path));   // desaparece ya; la búsqueda confirma después
    s_delete_path[0] = 0;
    set_status("Canción borrada");
    local_rescan();
}

static void handle_sheet_event(const UIEvent* ev) {
    SheetViewModel* sh = &s_sheet;
    switch (ev->type) {
        case UI_ACTION_SHEET_CLOSE: s_sheet_open = false; return;
        case UI_ACTION_CURSOR_UP: sh->cursor = sh->cursor > 0 ? sh->cursor - 1 : sh->count - 1; return;
        case UI_ACTION_CURSOR_DOWN: sh->cursor = sh->cursor + 1 < sh->count ? sh->cursor + 1 : 0; return;
        case UI_ACTION_PAGE_PREV: sh->cursor = sh->cursor >= SHEET_ROWS ? sh->cursor - SHEET_ROWS : 0; return;
        case UI_ACTION_PAGE_NEXT:
            sh->cursor = sh->cursor + SHEET_ROWS < sh->count ? sh->cursor + SHEET_ROWS : sh->count - 1;
            return;
        case UI_ACTION_SHEET_PICK: break;
        default: return;
    }
    int pick = ev->track_index;
    if (pick < 0 || pick >= sh->count) return;
    char msg[128];
    if (s_sheet_kind == SHEET_BG_PICK) {
        bg_pick_chosen(s_bgpick[pick]);
        return;
    }
    if (s_sheet_kind == SHEET_BG_MUSIC) {
        if (pick == 0) show_bg_album();
        else ask_bg_clear((BgDelete)s_bgmusic_opts[pick]);
        return;
    }
    if (pick == s_sheet_bg_item) {
        conv_begin_list();
        return;
    }
    if (pick == s_sheet_bg_del_item) {
        s_sheet_open = false;
        const LocalTrack* t = &s_local_all[s_sheet_track];
        bool ok = bgstore_remove(bgstore_key(t->path, t->file_size));
        s_marks_changed = true;
        set_status(ok ? "Versión de segundo plano borrada" : "Está sonando en segundo plano: no se pudo borrar");
        return;
    }
    if (s_sheet_kind == SHEET_ADD_TO) {
        if (pick == 0) {
            sheet_new_playlist();
            return;
        }
        if (pick == s_sheet_delete_item) {
            ask_delete_track();
            return;
        }
        int p = pick - 1;
        s_sheet_open = false;
        if (s_sheet_track < 0) return;
        const char* path = s_local_all[s_sheet_track].path;
        if (playlists_contains(p, path)) snprintf(msg, sizeof(msg), L("Ya estaba en %s"), playlists_name(p));
        else if (playlists_add(p, path)) snprintf(msg, sizeof(msg), L("Agregada a %s"), playlists_name(p));
        else snprintf(msg, sizeof(msg), "%s", L("No se pudo guardar la playlist"));
        set_status(msg);
        playlists_refresh(-1);
        return;
    }
    // Opciones de la playlist enfocada (sin canción elegida faltan las dos primeras)
    int opt = s_sheet_track >= 0 ? pick : pick + 2;
    int p = s_sheet_playlist;
    if (opt == 0) {
        s_sheet_open = false;
        if (playlists_remove(p, s_local_all[s_sheet_track].path)) {
            snprintf(msg, sizeof(msg), L("Quitada de %s"), playlists_name(p));
            set_status(msg);
        }
        playlists_refresh(p);
    } else if (opt == 1) {
        sheet_add_items();
    } else if (opt == 2) {
        s_sheet_open = false;
        char name[PLAYLIST_NAME_LEN];
        snprintf(name, sizeof(name), "%s", playlists_name(p));
        if (!ui_open_keyboard(name, sizeof(name), L("Nombre de la playlist"), false) || !name[0]) return;
        if (!playlists_rename(p, name)) {
            set_status("No se pudo renombrar (¿ya existe ese nombre?)");
            return;
        }
        // El orden es alfabético: buscar dónde quedó
        int np = -1;
        for (int i = 0; i < playlists_count(); i++)
            if (strcasecmp(playlists_name(i), name) == 0) np = i;
        playlists_refresh(np);
    } else if (opt == 3) {
        s_sheet_open = false;
        s_dialog_kind = DLG_DELETE_PLAYLIST;
        snprintf(s_dialog.title, sizeof(s_dialog.title), "%s", L("¿Borrar la playlist?"));
        snprintf(s_dialog.body, sizeof(s_dialog.body), L("Se borra la lista \"%s\". Las canciones siguen en la SD."),
                 playlists_name(p));
        s_dialog.account_icon = false;
        snprintf(s_dialog.yes, sizeof(s_dialog.yes), "Borrar");
        snprintf(s_dialog.no, sizeof(s_dialog.no), "Cancelar");
        s_dialog_open = true;
    } else if (opt == 4) {
        ask_delete_track();
    }
}

static void handle_event(const UIEvent* ev) {
    if (s_mode == MODE_MENU) {
        switch (ev->type) {
            // Cuadrícula de 2x2: arriba/abajo cambian de fila, izquierda/derecha de columna
            case UI_ACTION_CURSOR_UP:
            case UI_ACTION_CURSOR_DOWN:
                s_menu.cursor = (s_menu.cursor + 2) % MENU_ITEMS;
                break;
            case UI_ACTION_PAGE_PREV:
            case UI_ACTION_PAGE_NEXT:
                s_menu.cursor ^= 1;
                break;
            case UI_ACTION_CONFIRM:
                open_menu_item(s_menu.cursor);
                break;
            case UI_ACTION_MENU_SELECT:
                open_menu_item(ev->track_index);
                break;
            case UI_ACTION_OPEN_NOW_PLAYING:
                if (s_playing_src != SRC_NONE && s_playing_src != SRC_LOCAL) set_online_source(s_playing_source);
                if (s_playing_src != SRC_NONE) enter_mode(s_playing_src == SRC_LOCAL ? MODE_LOCAL : MODE_SOUNDCLOUD);
                // Volver a la pestaña de lo que suena
                if (s_playing_src == SRC_LIKES || s_playing_src == SRC_FEED) {
                    s_in_playlist = false;
                    s_sc_tab = s_playing_src == SRC_LIKES ? SC_TAB_LIKES : SC_TAB_FEED;
                } else if (s_playing_src == SRC_SOUNDCLOUD) {
                    s_in_playlist = false;
                    s_sc_tab = SC_TAB_SEARCH;
                    s_sc_kind = SC_KIND_TRACKS;
                }
                break;
            case UI_ACTION_TOGGLE_THEME:
                theme_toggle_next();
                settings_save();
                break;
            case UI_ACTION_OPEN_THEMES:
                open_themes();
                break;
            case UI_ACTION_OPEN_SETTINGS:
                s_settings_open = true;
                s_settings_vm.cursor = 0;
                break;
            default:
                break;
        }
        return;
    }

    // Pestañas de la cuenta (tocar la activa vuelve a cargar su lista)
    if (ev->type == UI_ACTION_TAB || ev->type == UI_ACTION_TAB_PREV || ev->type == UI_ACTION_TAB_NEXT) {
        int t = ev->type == UI_ACTION_TAB ? ev->track_index : ((int)s_sc_tab + (ev->type == UI_ACTION_TAB_NEXT ? 1 : 3)) % 4;
        set_sc_tab((ScTab)t, ev->type == UI_ACTION_TAB);
        return;
    }
    // Selector Canciones / Playlists
    if (ev->type == UI_ACTION_SEARCH_KIND) {
        s_sc_kind = ev->track_index == 1 ? SC_KIND_PLAYLISTS : SC_KIND_TRACKS;
        return;
    }
    if (ev->type == UI_ACTION_BACK && s_mode == MODE_SOUNDCLOUD && s_in_playlist) {
        s_in_playlist = false;   // de la playlist a los resultados
        return;
    }
    if (ev->type == UI_ACTION_DOWNLOAD_ALL || (ev->type == UI_ACTION_DOWNLOAD && s_source == NET_SOURCE_BANDCAMP)) {
        if (s_source == NET_SOURCE_BANDCAMP) set_status("Bandcamp es para escuchar: compra el álbum para tenerlo");
        else download_whole_playlist();
        return;
    }
    // Resultados de playlists: elegir una la abre
    if (showing_playlist_results()) {
        // La lista visible: resultados de la búsqueda o las playlists de la cuenta
        SearchViewModel* pv = shown_view();
        switch (ev->type) {
            case UI_ACTION_SEARCH_REQUEST: {
                char text[64] = {0};
                if (s_sc_tab == SC_TAB_PLAYLISTS) {
                    acc_list_request(ACC_LIST_PLAYLISTS, false);
                    return;
                }
                if (!pv->is_searching && ui_open_keyboard(text, sizeof(text), "Buscar playlists en SoundCloud", false)) {
                    snprintf(pv->query, sizeof(pv->query), "%s", text);
                    pv->is_searching = network_search_playlists_async(text);
                }
                return;
            }
            case UI_ACTION_SELECT_TRACK: open_playlist(pv->page * LIST_ROWS + ev->track_index); return;
            case UI_ACTION_CONFIRM:      open_playlist(pv->cursor); return;
            case UI_ACTION_CURSOR_UP:    move_cursor(pv, -1); return;
            case UI_ACTION_CURSOR_DOWN:  move_cursor(pv, 1); return;
            case UI_ACTION_PAGE_PREV:    change_page(pv, -1); return;
            case UI_ACTION_PAGE_NEXT:    change_page(pv, 1); return;
            case UI_ACTION_DOWNLOAD:     set_status("Abre la playlist para descargarla"); return;
            default: break;   // el resto (transporte, tema, volver...) como siempre
        }
    }

    TrackSource src = source_of_mode(s_mode);
    SearchViewModel* v = view_for(src);
    switch (ev->type) {
        case UI_ACTION_SEARCH_REQUEST: {
            char text[64] = {0};
            if (src == SRC_PLAYLIST) break;
            if (src == SRC_LIKES || src == SRC_FEED) {
                acc_list_request(src == SRC_LIKES ? ACC_LIST_LIKES : ACC_LIST_FEED, false);
                break;
            }
            if (src == SRC_SOUNDCLOUD) {
                if (!v->is_searching && ui_open_keyboard(text, sizeof(text), "Buscar en SoundCloud", false)) {
                    snprintf(v->query, sizeof(v->query), "%s", text);
                    v->is_searching = network_search_async(text);
                }
            } else if (ui_open_keyboard(text, sizeof(text), "Filtrar (vacio = todas)", true)) {
                local_apply_filter(text);
            }
            break;
        }

        case UI_ACTION_SELECT_TRACK:
            play_track(src, v->page * LIST_ROWS + ev->track_index);
            break;

        case UI_ACTION_CONFIRM:
            // (A) sobre otra pista la reproduce; sobre la que suena hace play/pausa
            if (v->cursor >= 0 && v->cursor < v->total_results &&
                !(s_playing_src == src && v->cursor == v->selected_index)) {
                play_track(src, v->cursor);
                break;
            }
            toggle_play_pause();
            break;

        case UI_ACTION_PLAY_PAUSE: toggle_play_pause(); break;
        case UI_ACTION_PREV:       play_relative(-1); break;
        case UI_ACTION_NEXT:       play_relative(1); break;
        case UI_ACTION_SHUFFLE:    toggle_shuffle(); break;
        case UI_ACTION_REPEAT:     cycle_repeat(); break;
        case UI_ACTION_FAVORITE:   toggle_favorite(); break;
        case UI_ACTION_SCRUB_DRAG: s_playback.scrub_preview = ev->seek_ratio; break;
        case UI_ACTION_SEEK:       seek_to(ev->seek_ratio); break;
        case UI_ACTION_LYRICS_SHIFT: lyrics_shift_add(ev->option * 100); break;
        case UI_ACTION_LYRICS:     s_lyrics_open = !s_lyrics_open; break;
        case UI_ACTION_CURSOR_UP:
            if (v->lyrics) gfx_lyrics_scroll(-34.0f, false);
            else move_cursor(v, -1);
            break;
        case UI_ACTION_CURSOR_DOWN:
            if (v->lyrics) gfx_lyrics_scroll(34.0f, false);
            else move_cursor(v, 1);
            break;
        case UI_ACTION_PAGE_PREV:  change_page(v, -1); break;
        case UI_ACTION_PAGE_NEXT:  change_page(v, 1); break;
        case UI_ACTION_TOGGLE_THEME: theme_toggle_next(); settings_save(); break;
        case UI_ACTION_OPEN_THEMES: open_themes(); break;
        case UI_ACTION_OPEN_SETTINGS:
            s_settings_open = true;
            s_settings_vm.cursor = 0;
            break;
        case UI_ACTION_TOGGLE_GAME:
            s_show_game = !s_show_game;
            if (s_show_game && game_is_rhythm()) {
                rhythm_tick(true, false, 0, 0, 0);
                rhythm_restart();
            } else if (s_show_game && g_settings.game == GAME_BREAKOUT) breakout_resume(&s_breakout);
            else if (s_show_game) game_resume(&s_game);
            break;
        case UI_ACTION_BACK:       s_mode = MODE_MENU; break;
        case UI_ACTION_ALBUM_PREV: local_change_album(-1); break;
        case UI_ACTION_ALBUM_NEXT: local_change_album(1); break;
        case UI_ACTION_PLAYLIST_MENU: open_playlist_sheet(); break;
        case UI_ACTION_DOWNLOAD: {
            if (v->total_results <= 0) break;
            if (src == SRC_PLAYLIST) {
                if (s_pl_loading) break;
                download_message(network_download_enqueue_from_playlist(&s_pl, v->cursor), s_pl.tracks[v->cursor].title,
                                 s_pl.title);
            } else if (src == SRC_SOUNDCLOUD || src == SRC_LIKES || src == SRC_FEED) {
                const SearchResultTrack* t = sc_track(src, v->cursor);
                char album[48];
                if (subsonic_is_stream_url(t->stream_endpoint)) subsonic_download_name(album, sizeof(album));
                else snprintf(album, sizeof(album), "%s", LOCAL_SC_ALBUM);
                download_message(network_download_enqueue(t), t->title, album);
            }
            break;
        }
        default: break;
    }
}

// Resultados de la búsqueda de SoundCloud en segundo plano
static void poll_search(void) {
    SearchViewModel* v = &s_sc_view;
    if (!v->is_searching) return;
    NetJobStatus st = network_poll_search(&s_sc_results);
    if (st == NET_JOB_RUNNING) return;

    v->is_searching = false;
    if (st != NET_JOB_DONE) {
        const char* err = network_get_search_error();
        set_status(err[0] ? err : "La busqueda fallo");
        return;
    }
    // Solo se muestra la lista; la reproducción empieza cuando el usuario elige una pista.
    // Lo que suena sigue sonando; siguiente/anterior pasan a usar la lista nueva.
    v->total_results = s_sc_results.count < MAX_LIST_ITEMS ? s_sc_results.count : MAX_LIST_ITEMS;
    v->selected_index = -1;
    v->page = 0;
    v->cursor = 0;
    int previews = 0;
    for (int i = 0; i < v->total_results; i++) {
        snprintf(v->result_titles[i], sizeof(v->result_titles[i]), "%s", s_sc_results.tracks[i].title);
        snprintf(v->result_artists[i], sizeof(v->result_artists[i]), "%s", s_sc_results.tracks[i].artist);
        v->result_preview[i] = s_sc_results.tracks[i].is_preview;
        if (s_sc_results.tracks[i].is_preview) previews++;
    }
    refresh_saved_marks();
    if (previews > 0) {
        char msg[64];
        snprintf(msg, sizeof(msg), L("%d de %d son previews de 30 s"), previews, v->total_results);
        set_status(msg);
    }
}

static void poll_playlist_search(void) {
    SearchViewModel* v = &s_plr_view;
    if (!v->is_searching) return;
    NetJobStatus st = network_poll_playlist_search(&s_plr_results);
    if (st == NET_JOB_RUNNING) return;
    v->is_searching = false;
    if (st != NET_JOB_DONE) {
        const char* err = network_get_playlist_error();
        set_status(err[0] ? err : "La busqueda fallo");
        return;
    }
    v->total_results = s_plr_results.count < MAX_LIST_ITEMS ? s_plr_results.count : MAX_LIST_ITEMS;
    v->selected_index = -1;
    v->page = 0;
    v->cursor = 0;
    for (int i = 0; i < v->total_results; i++) {
        const PlaylistResult* r = &s_plr_results.items[i];
        snprintf(v->result_titles[i], sizeof(v->result_titles[i]), "%s", r->title);
        snprintf(v->result_artists[i], sizeof(v->result_artists[i]), "%s", r->creator);
        snprintf(v->result_badge[i], sizeof(v->result_badge[i]), "%d", (r->track_count > 999 ? 999 : r->track_count) % 1000);
        v->result_preview[i] = false;
        v->result_saved[i] = false;
    }
}

static void poll_playlist(void) {
    if (!s_pl_loading) return;
    uint8_t* rgba = NULL;
    int w = 0, h = 0;
    NetJobStatus st = network_poll_playlist(&s_pl, &rgba, &w, &h);
    if (st == NET_JOB_RUNNING) return;
    s_pl_loading = false;
    s_pl_top.loading = false;
    SearchViewModel* v = &s_pl_view;
    if (st != NET_JOB_DONE) {
        const char* err = network_get_playlist_error();
        snprintf(v->empty_msg, sizeof(v->empty_msg), "%s", err[0] ? err : "No se pudo abrir la playlist");
        set_status(v->empty_msg);
        return;
    }
    if (rgba) {
        gfx_set_playlist_cover_rgba(rgba, w, h);
        network_free_artwork(rgba);
    }
    snprintf(s_pl_top.title, sizeof(s_pl_top.title), "%s", s_pl.title);
    snprintf(s_pl_top.creator, sizeof(s_pl_top.creator), "%s", s_pl.creator);
    s_pl_top.track_count = s_pl.count;
    s_pl_top.unavailable = s_pl.unavailable;
    s_pl_top.total_ms = s_pl.total_ms;
    v->total_results = s_pl.count < MAX_LIST_ITEMS ? s_pl.count : MAX_LIST_ITEMS;
    v->selected_index = -1;
    v->page = 0;
    v->cursor = 0;
    v->show_dl_all = v->total_results > 0 && s_source != NET_SOURCE_BANDCAMP;
    int previews = 0;
    for (int i = 0; i < v->total_results; i++) {
        snprintf(v->result_titles[i], sizeof(v->result_titles[i]), "%s", s_pl.tracks[i].title);
        snprintf(v->result_artists[i], sizeof(v->result_artists[i]), "%s", s_pl.tracks[i].artist);
        v->result_preview[i] = s_pl.tracks[i].is_preview;
        v->result_saved[i] = false;
        v->result_badge[i][0] = '\0';
        if (s_pl.tracks[i].is_preview) previews++;
    }
    s_pl_marks_page = -1;
    if (previews > 0) {
        char msg[64];
        snprintf(msg, sizeof(msg), L("%d de %d son previews de 30 s"), previews, v->total_results);
        set_status(msg);
    }
}

static void handle_dialog_event(const UIEvent* ev) {
    bool yes = ev->type == UI_ACTION_DIALOG_YES, no = ev->type == UI_ACTION_DIALOG_NO;
    switch (s_dialog_kind) {
        case DLG_BG_BUSY: return;   // se cierra solo al terminar
        case DLG_CONV:
            if (yes) {
                s_dialog_open = false;
                set_status("Sigue preparando: ve el avance con Y en Local");
            } else if (no) {
                open_dialog(DLG_CONV_CANCEL, "¿Cancelar la preparación?", "Lo ya convertido queda guardado para otra vez.", "Sí, cancelar", "Seguir");
            }
            return;
        case DLG_CONV_CANCEL:
            if (yes) {
                bgconv_cancel();
                s_dialog_open = false;
            } else if (no) {
                conv_open_progress();
            }
            return;
        case DLG_CONV_DONE:
            if (yes || no) s_dialog_open = false;
            if (yes) bg_toggle(true);
            return;
        case DLG_CONV_RESUME:
            if (yes || no) s_dialog_open = false;
            if (yes && bgconv_resume()) conv_open_progress();
            else if (no) bgconv_discard();
            return;
        case DLG_BG_BETA:
            if (ev->type == UI_ACTION_DIALOG_CHECK) s_dialog.checked = !s_dialog.checked;
            if (yes || no) s_dialog_open = false;
            if (yes) {
                if (s_dialog.checked) {
                    g_settings.bg_warned = true;
                    settings_save();
                }
                bg_op_start(true);
            }
            return;
        case DLG_BG_BLOCKS:
            if (yes || no) s_dialog_open = false;
            if (yes) bg_op_start(false);
            else if (no) s_pending_play = PEND_NONE;
            return;
        case DLG_BG_CLEAR:
            if (yes || no) s_dialog_open = false;
            if (yes) bg_clear_confirmed();
            return;
        default: break;
    }
    if (s_dialog_kind == DLG_DELETE_TRACK) {
        if (ev->type == UI_ACTION_DIALOG_YES || ev->type == UI_ACTION_DIALOG_NO) s_dialog_open = false;
        if (ev->type == UI_ACTION_DIALOG_YES) delete_track_confirmed();
        return;
    }
    if (s_dialog_kind == DLG_DELETE_PLAYLIST) {
        if (ev->type == UI_ACTION_DIALOG_YES && playlists_delete(s_sheet_playlist)) {
            set_status("Playlist borrada");
            playlists_refresh(-1);
        }
        if (ev->type == UI_ACTION_DIALOG_YES || ev->type == UI_ACTION_DIALOG_NO) s_dialog_open = false;
        return;
    }
    if (s_dialog_kind == DLG_DISCONNECT_BANDCAMP) {
        if (ev->type == UI_ACTION_DIALOG_YES) {
            bandcamp_disconnect();
            bandcamp_account_changed();
            set_status("Bandcamp desconectado");
        }
        if (ev->type == UI_ACTION_DIALOG_YES || ev->type == UI_ACTION_DIALOG_NO) s_dialog_open = false;
        return;
    }
    if (s_dialog_kind == DLG_DISCONNECT_SERVER) {
        if (ev->type == UI_ACTION_DIALOG_YES) {
            subsonic_disconnect();
            if (s_server) {
                set_online_source(NET_SOURCE_SOUNDCLOUD);
                if (s_mode == MODE_SOUNDCLOUD) s_mode = MODE_MENU;
            }
            set_status("Servidor desconectado");
        }
        if (ev->type == UI_ACTION_DIALOG_YES || ev->type == UI_ACTION_DIALOG_NO) s_dialog_open = false;
        return;
    }
    if (s_dialog_kind == DLG_DISCONNECT) {
        if (ev->type == UI_ACTION_DIALOG_YES) {
            account_disconnect();
            set_status("Cuenta de SoundCloud desconectada");
        }
        if (ev->type == UI_ACTION_DIALOG_YES || ev->type == UI_ACTION_DIALOG_NO) s_dialog_open = false;
        return;
    }
    if (ev->type == UI_ACTION_DIALOG_YES) {
        network_download_resume();
        set_status("Reanudando descargas");
        s_dialog_open = false;
    } else if (ev->type == UI_ACTION_DIALOG_NO) {
        network_download_discard();
        set_status("Descargas descartadas");
        s_dialog_open = false;
    }
}

#ifdef SOUND3DS_AUTOTEST
// Prueba automática en el emulador (solo en la compilación de prueba): lee
// sdmc:/3ds/sound3ds/autotest.txt = "consulta|índice de resultado|descargar(0/1)"
// y recorre búsqueda de playlists -> abrir -> descargar sin tocar la pantalla.
static void autotest_step(void) {
    static int stage = 0;
    static u64 t0 = 0, t_stage = 0;
    static char query[64] = "";
    static int pick = 0, dl = 0;
    u64 now = osGetTime();
    if (stage == 0) {
        FILE* f = fopen("sdmc:/3ds/sound3ds/autotest.txt", "r");
        char line[128] = "";
        if (!f) { stage = 99; return; }
        if (!fgets(line, sizeof(line), f)) line[0] = 0;
        fclose(f);
        char* a = strtok(line, "|\r\n");
        char* b = strtok(NULL, "|\r\n");
        char* c = strtok(NULL, "|\r\n");
        snprintf(query, sizeof(query), "%s", a ? a : "lofi");
        pick = b ? atoi(b) : 0;
        dl = c ? atoi(c) : 0;
        t0 = now;
        stage = 1;
        dlog("autotest: %s|%d|%d", query, pick, dl);
        return;
    }
    // "local": abre Local en el álbum de la playlist descargada
    if (strcmp(query, "local") == 0) {
        if (stage == 1 && s_dialog_open && now - t0 > 2000) {
            UIEvent ev = { .type = UI_ACTION_DIALOG_NO };
            handle_dialog_event(&ev);
        }
        if (stage == 1 && !s_dialog_open && now - t0 > 3000) {
            enter_mode(MODE_LOCAL);
            for (int i = 0; i < s_vis_count; i++)
                if (s_vis_albums[i] >= 0 && strcmp(library_album(s_vis_albums[i])->name, "Lofi Chill Vietnam") == 0) s_cf_index = i;
            local_fill_album_view();
            stage = 99;
        }
        return;
    }
    // "gapless" / "gaplessflac": toca el álbum de prueba de seno continuo (resultado en debug.log)
    if (strcmp(query, "gapless") == 0 || strcmp(query, "gaplessflac") == 0) {
        const char* album = strcmp(query, "gapless") == 0 ? "Gapless Test" : "Gapless FLAC";
        if (stage == 1 && now - t0 > 2500) {
            if (s_dialog_open) s_dialog_open = false;
            enter_mode(MODE_LOCAL);
            for (int i = 0; i < s_vis_count; i++)
                if (s_vis_albums[i] >= 0 && strcmp(library_album(s_vis_albums[i])->name, album) == 0) s_cf_index = i;
            local_fill_album_view();
            play_track(SRC_LOCAL, 0);
            t_stage = now;
            stage = 2;
        } else if (stage == 2 && now - t_stage > 1000) {
            t_stage = now;
            dlog("autotest gapless: pos=%d '%s' %lu/%lu ms playing=%d", s_local_queue_pos, s_playback.title,
                 (unsigned long)s_playback.elapsed_ms, (unsigned long)s_playback.duration_ms, (int)s_playback.is_playing);
        }
        return;
    }
    // "localart": reproduce la primera canción de Local y pasa a SoundCloud (carátula)
    if (strcmp(query, "localart") == 0) {
        if (stage == 1 && now - t0 > 2500) {
            if (s_dialog_open && s_dialog_kind == DLG_PENDING_DOWNLOADS) s_dialog_open = false;
            enter_mode(MODE_LOCAL);
            play_track(SRC_LOCAL, 0);
            t_stage = now;
            stage = 2;
        } else if (stage == 2 && now - t_stage > 3000) {
            enter_mode(MODE_SOUNDCLOUD);
            stage = 99;
        }
        return;
    }
    // "cola|0/1" (en orden / aleatorio): toca Todas en Local y avanza una canción cada 1,3 s
    // mientras la biblioteca se lee y se reordena; anota si la cola o lo que suena cambian solos
    if (strcmp(query, "cola") == 0) {
        static char last[LOCAL_PATH_MAX];
        static u32 hist[64];
        static int steps, bad, dup, sets;
        static const LocalTrack* list;
        if (stage == 1 && now - t0 > 1500 && s_local_scanned && s_local_count > 40) {
            s_dialog_open = false;
            enter_mode(MODE_LOCAL);
            s_cf_index = 0;
            local_fill_album_view();
            g_settings.shuffle = pick != 0;
            play_track(SRC_LOCAL, 40);
            if (s_local_playing < 0) return;
            list = s_local_all;
            snprintf(last, sizeof(last), "%s", s_local_all[s_local_playing].path);
            hist[steps++] = s_local_all[s_local_playing].key;
            dlog("autotest cola: %d canciones, posicion %d", s_local_queue_n, s_local_queue_pos);
            t_stage = now;
            stage = 2;
        } else if (stage == 2) {
            if (s_local_all != list) {
                list = s_local_all;
                sets++;
                u8* seen = (u8*)calloc(LOCAL_MAX_TRACKS, 1);
                int wrong = 0, played = 0, sorted = 1;
                for (int i = 0; seen && i < s_local_queue_n; i++) {
                    int v = s_local_queue[i];
                    if (v < 0 || v >= s_local_count || seen[v]++) wrong++;
                    if (i && s_local_queue[i - 1] > v) sorted = 0;
                    played += s_shuf_played[i];
                }
                free(seen);
                dlog("autotest cola: lista %d, %d en la cola, malas=%d en_orden=%d tocadas=%d de %d", sets,
                     s_local_queue_n, wrong, sorted, played, steps);
            }
            bool ok = s_local_playing >= 0 && s_local_queue[s_local_queue_pos] == s_local_playing &&
                      strcmp(last, s_local_all[s_local_playing].path) == 0;
            if (!ok && bad++ < 5) dlog("autotest cola: MAL suena=%d posicion=%d, era %s", s_local_playing, s_local_queue_pos, last);
            if (now - t_stage > 1300 && steps < 64) {
                t_stage = now;
                play_relative(1);
                u32 key = s_local_playing >= 0 ? s_local_all[s_local_playing].key : 0;
                for (int i = 0; i < steps; i++) dup += hist[i] == key;
                hist[steps++] = key;
                if (s_local_playing >= 0) snprintf(last, sizeof(last), "%s", s_local_all[s_local_playing].path);
                if (steps % 8 == 0) dlog("autotest cola: pasos=%d repetidas=%d malas=%d listas=%d", steps, dup, bad, sets);
            }
        }
        return;
    }
    // "biglist": Local, "Todas las canciones" en la última página (cuando termina el escaneo)
    if (strcmp(query, "biglist") == 0) {
        if (stage == 1 && now - t0 > 2500) {
            if (s_dialog_open && s_dialog_kind == DLG_PENDING_DOWNLOADS) s_dialog_open = false;
            enter_mode(MODE_LOCAL);
            stage = 2;
        } else if (stage == 2 && s_local_scanned && s_local_count > 500) {
            s_cf_index = 0;
            local_fill_album_view();
            SearchViewModel* v = &s_local_view;
            v->cursor = v->total_results - 1;
            v->page = v->cursor / LIST_ROWS;
            dlog("autotest biglist: filas=%d", v->total_results);
            stage = 99;
        }
        return;
    }
    // "server": servidor propio -> buscar `pick`... (query fija "Alice"), reproducir, abrir Álbumes y un álbum
    if (strcmp(query, "server") == 0) {
        static int step = 0;
        if (stage == 1 && now - t0 > 2500) {
            if (s_dialog_open && s_dialog_kind == DLG_PENDING_DOWNLOADS) s_dialog_open = false;
            open_menu_item(2);
            dlog("autotest server: configurado=%d modo=%d", (int)subsonic_configured(), (int)s_mode);
            network_search_async("Alice");
            s_sc_view.is_searching = true;
            snprintf(s_sc_view.query, sizeof(s_sc_view.query), "Alice");
            t_stage = now;
            stage = 2;
        } else if (stage == 2 && now - t_stage > 1500 && step == 0) {
            dlog("autotest server: resultados=%d", s_sc_view.total_results);
            if (s_sc_view.total_results > 0) play_track(SRC_SOUNDCLOUD, 0);
            step = 1;
            t_stage = now;
        } else if (stage == 2 && step == 1 && now - t_stage > 5000) {
            dlog("autotest server: suena=%d pos=%lu", (int)audio_is_playing(), (unsigned long)s_playback.elapsed_ms);
            set_sc_tab(SC_TAB_PLAYLISTS, false);
            step = 2;
            t_stage = now;
        } else if (stage == 2 && step == 2 && now - t_stage > 2500) {
            dlog("autotest server: albumes=%d", s_acc[ACC_LIST_PLAYLISTS].view.total_results);
            if (s_acc[ACC_LIST_PLAYLISTS].view.total_results > 1) open_playlist(1);
            step = 3;
            t_stage = now;
        } else if (stage == 2 && step == 3 && now - t_stage > 3000) {
            dlog("autotest server: album abierto=%d canciones=%d", (int)s_in_playlist, s_pl_view.total_results);
            stage = 99;
        }
        return;
    }
    // "bandcamp": buscar y reproducir, adelantar, abrir un álbum destacado y Populares
    if (strcmp(query, "bandcamp") == 0) {
        static int step = 0;
        if (stage == 1 && now - t0 > 2500) {
            if (s_dialog_open && s_dialog_kind == DLG_PENDING_DOWNLOADS) s_dialog_open = false;
            open_menu_item(3);
            network_search_async("lofi");
            s_sc_view.is_searching = true;
            snprintf(s_sc_view.query, sizeof(s_sc_view.query), "lofi");
            t_stage = now;
            stage = 2;
        } else if (stage == 2 && step == 0 && now - t_stage > 3000) {
            dlog("autotest bandcamp: resultados=%d primero=%s", s_sc_view.total_results,
                 s_sc_view.total_results ? s_sc_results.tracks[0].stream_endpoint : "-");
            if (s_sc_view.total_results > 0) play_track(SRC_SOUNDCLOUD, 0);
            step = 1;
            t_stage = now;
        } else if (stage == 2 && step == 1 && now - t_stage > 6000) {
            dlog("autotest bandcamp: suena=%d pos=%lu dur=%lu err=%s", (int)audio_is_playing(),
                 (unsigned long)s_playback.elapsed_ms, (unsigned long)s_playback.duration_ms, network_get_stream_error());
            seek_to(0.5f);
            step = 2;
            t_stage = now;
        } else if (stage == 2 && step == 2 && now - t_stage > 5000) {
            dlog("autotest bandcamp: tras adelantar pos=%lu suena=%d", (unsigned long)s_playback.elapsed_ms,
                 (int)audio_is_playing());
            set_sc_tab(SC_TAB_PLAYLISTS, false);
            step = 3;
            t_stage = now;
        } else if (stage == 2 && step == 3 && now - t_stage > 4000) {
            dlog("autotest bandcamp: destacados=%d", s_acc[ACC_LIST_PLAYLISTS].view.total_results);
            if (s_acc[ACC_LIST_PLAYLISTS].view.total_results > 0) open_playlist(0);
            step = 4;
            t_stage = now;
        } else if (stage == 2 && step == 4 && now - t_stage > 4000) {
            dlog("autotest bandcamp: album abierto=%d canciones=%d", (int)s_in_playlist, s_pl_view.total_results);
            if (s_pl_view.total_results > 0) play_track(SRC_PLAYLIST, 0);
            step = 5;
            t_stage = now;
        } else if (stage == 2 && step == 5 && now - t_stage > 5000) {
            dlog("autotest bandcamp: album suena=%d pos=%lu dur=%lu", (int)audio_is_playing(),
                 (unsigned long)s_playback.elapsed_ms, (unsigned long)s_playback.duration_ms);
            set_sc_tab(SC_TAB_LIKES, false);
            step = 6;
            t_stage = now;
        } else if (stage == 2 && step == 6 && now - t_stage > 4000) {
            dlog("autotest bandcamp: populares=%d", s_acc[ACC_LIST_LIKES].view.total_results);
            stage = 99;
        }
        return;
    }
    // "bccol": pestaña Tu colección de Bandcamp (con bandcamp.json en la SD) y Configuración
    if (strcmp(query, "bccol") == 0) {
        static int step = 0;
        if (stage == 1 && now - t0 > 2500) {
            if (s_dialog_open && s_dialog_kind == DLG_PENDING_DOWNLOADS) s_dialog_open = false;
            open_menu_item(3);
            set_sc_tab(SC_TAB_PLAYLISTS, false);
            dlog("autotest bccol: conectada=%d", (int)bandcamp_connected());
            t_stage = now;
            stage = 2;
        } else if (stage == 2 && step == 0 && now - t_stage > 4000) {
            AccList* L = &s_acc[ACC_LIST_PLAYLISTS];
            dlog("autotest bccol: coleccion=%d titulo=%s siguiente=%d", L->view.total_results, L->view.header_title,
                 (int)(L->next[0] != 0));
            if (L->view.total_results > 0) open_playlist(0);
            step = 1;
            t_stage = now;
        } else if (stage == 2 && step == 1 && now - t_stage > 4000) {
            dlog("autotest bccol: abierto=%d canciones=%d", (int)s_in_playlist, s_pl_view.total_results);
            if (s_pl_view.total_results > 0) play_track(SRC_PLAYLIST, 0);
            step = 2;
            t_stage = now;
        } else if (stage == 2 && step == 2 && now - t_stage > 5000) {
            dlog("autotest bccol: suena=%d pos=%lu", (int)audio_is_playing(), (unsigned long)s_playback.elapsed_ms);
            s_settings_open = true;
            stage = 99;
        }
        return;
    }
    // "srvdl": descargar una canción suelta y un álbum entero del servidor
    if (strcmp(query, "srvdl") == 0) {
        static int step = 0;
        if (stage == 1 && now - t0 > 2500) {
            if (s_dialog_open && s_dialog_kind == DLG_PENDING_DOWNLOADS) s_dialog_open = false;
            open_menu_item(2);
            network_search_async("Alice");
            s_sc_view.is_searching = true;
            snprintf(s_sc_view.query, sizeof(s_sc_view.query), "Alice");
            t_stage = now;
            stage = 2;
        } else if (stage == 2 && step == 0 && now - t_stage > 2000) {
            if (s_sc_view.total_results > 0)
                download_message(network_download_enqueue(&s_sc_results.tracks[0]), s_sc_results.tracks[0].title, "srv");
            set_sc_tab(SC_TAB_PLAYLISTS, false);
            step = 1;
            t_stage = now;
        } else if (stage == 2 && step == 1 && now - t_stage > 2500) {
            if (s_acc[ACC_LIST_PLAYLISTS].view.total_results > 1) open_playlist(1);
            step = 2;
            t_stage = now;
        } else if (stage == 2 && step == 2 && now - t_stage > 3000) {
            int skipped = 0;
            int n = s_in_playlist ? network_download_enqueue_playlist(&s_pl, &skipped) : -1;
            dlog("autotest srvdl: album=%s en cola=%d saltadas=%d", s_pl.title, n, skipped);
            step = 3;
            t_stage = now;
        } else if (stage == 2 && step == 3 && now - t_stage > 15000) {
            char title[96];
            int pct = 0, queued = 0;
            bool busy = network_download_status(title, sizeof(title), &pct, &queued);
            dlog("autotest srvdl: descargando=%d pendientes=%d", (int)busy, queued);
            stage = 99;
        }
        return;
    }
    // "delete": en Local, favorito + playlist con la primera canción, se reproduce, se
    // pide borrarla (queda el diálogo unos segundos) y se confirma
    if (strcmp(query, "delete") == 0) {
        if (stage == 1 && now - t0 > 3000 && s_local_scanned && s_local_count > 0) {
            if (s_dialog_open && s_dialog_kind == DLG_PENDING_DOWNLOADS) s_dialog_open = false;
            enter_mode(MODE_LOCAL);
            int al = library_album_of_track(0);
            for (int i = 0; i < s_vis_count; i++)
                if (s_vis_albums[i] == al) s_cf_index = i;
            s_cf_pos = (float)s_cf_index;
            local_fill_album_view();
            s_local_view.cursor = 0;
            int p = playlists_create("Borrar");
            if (p >= 0) playlists_add(p, s_local_all[0].path);
            if (!favorites_has(s_local_all[0].path)) favorites_toggle(s_local_all[0].path);
            play_track(SRC_LOCAL, 0);
            open_playlist_sheet();
            dlog("autotest delete: canciones=%d menu=%d fila_borrar=%d de %d", s_local_count, (int)s_sheet_open,
                 s_sheet_delete_item, s_sheet.count);
            t_stage = now;
            stage = 2;
        } else if (stage == 2 && now - t_stage > 4000) {
            UIEvent ev = { .type = UI_ACTION_SHEET_PICK, .track_index = s_sheet_delete_item };
            handle_sheet_event(&ev);
            dlog("autotest delete: dialogo=%d ruta=%s", (int)(s_dialog_open && s_dialog_kind == DLG_DELETE_TRACK), s_delete_path);
            t_stage = now;
            stage = 3;
        } else if (stage == 3 && now - t_stage > 5000) {
            char path[256];
            snprintf(path, sizeof(path), "%s", s_delete_path);
            UIEvent ev = { .type = UI_ACTION_DIALOG_YES };
            handle_dialog_event(&ev);
            FILE* f = fopen(path, "rb");
            if (f) fclose(f);
            dlog("autotest delete: existe=%d favorito=%d sonando=%d", (int)(f != NULL), (int)favorites_has(path),
                 (int)audio_is_playing());
            t_stage = now;
            stage = 4;
        } else if (stage == 4 && now - t_stage > 4000 && !s_scan_thread) {
            int in_pl = 0;
            for (int i = 0; i < playlists_count(); i++)
                if (strcmp(playlists_name(i), "Borrar") == 0) { in_pl = playlists_size(i); playlists_delete(i); }
            dlog("autotest delete: canciones=%d en_playlist=%d suena_idx=%d", s_local_count, in_pl, s_local_playing);
            stage = 99;
        }
        return;
    }
    // "sleep": temporizador para dormir. Por tiempo (acortado a 8 s, se oye el fundido) y
    // al terminar la canción (la siguiente queda en pausa)
    // "rhythm|dificultad|tema": juega solo la primera canción, desde el botón del mando
    // "jump|dificultad|tema" y "breakout|_|tema": lo mismo con los otros dos
    if (strcmp(query, "rhythm") == 0 || strcmp(query, "jump") == 0 || strcmp(query, "breakout") == 0) {
        static u64 log_at = 0;
        if (stage == 1 && now - t0 > 3000 && s_local_scanned && s_local_count > 0) {
            if (s_dialog_open && s_dialog_kind == DLG_PENDING_DOWNLOADS) s_dialog_open = false;
            enter_mode(MODE_LOCAL);
            int al = library_album_of_track(0);
            for (int i = 0; i < s_vis_count; i++) if (s_vis_albums[i] == al) s_cf_index = i;
            s_cf_pos = (float)s_cf_index;
            local_fill_album_view();
            theme_set((ThemeId)dl);
            g_settings.game = query[0] == 'r' ? GAME_RHYTHM : query[0] == 'j' ? GAME_JUMP : GAME_BREAKOUT;
            g_settings.rh_level = pick;
            s_rhythm_bot = true;
            play_track(SRC_LOCAL, 0);
            t_stage = now;
            stage = 2;
        } else if (stage == 2 && now - t_stage > 2500) {
            UIEvent ev = { .type = UI_ACTION_TOGGLE_GAME };
            handle_event(&ev);
            t_stage = now;
            stage = 3;
        } else if (stage >= 3 && now - log_at > 1000) {
            log_at = now;
            int seen = 0;
            float far = 0;
            for (int i = 0; i < RHYTHM_MAX_NOTES; i++)
                if (s_rhythm.notes[i].used && !s_rhythm.notes[i].judge) {
                    seen++;
                    if (s_rhythm.notes[i].t > far) far = s_rhythm.notes[i].t;
                }
            dlog("autotest rhythm: fase=%d reloj=%d pos=%lu listo=%d notas=%d hasta=%d p/b/f=%d/%d/%d puntos=%d err=%d carga=%d bpm=%d",
                 (int)s_rhythm.phase, (int)s_rhythm.clock, (unsigned long)audio_get_position_ms(), (int)audio_ahead_ready(), seen,
                 (int)far, s_rhythm.perfect, s_rhythm.good, s_rhythm.miss, s_rhythm.score,
                 s_rhythm.err_n ? (int)(s_rhythm.err_sum / s_rhythm.err_n) : 0, audio_get_decode_load_percent(), chart_bpm_x1000());
            if (query[0] == 'b') {
                int left = 0;
                for (int r = 0; r < BK_ROWS; r++) for (int c = 0; c < BK_COLS; c++) left += s_breakout.hp[r][c] != 0;
                if (stage == 3 && now - t_stage > 45000) {   // ver Configuración, con el juego en pausa
                    s_settings_open = true;
                    s_settings_vm.cursor = SETTINGS_ROW_GAME;
                    stage = 4;
                }
                dlog("autotest breakout: fase=%d nivel=%d quedan=%d vidas=%d puntos=%d cadena=%d energia=%d", (int)s_breakout.phase,
                     s_breakout.stage, left, s_breakout.lives, s_breakout.score, s_breakout.chain, (int)(s_mascot.energy * 100));
                return;
            }
            static bool ended = false;
            ended = ended || s_rhythm.phase == RH_RESULT;
            if (stage < 7 && ended && s_rhythm.phase == RH_PLAY && s_rhythm.clock > 5000) {   // salir a mitad, y volver
                s_show_game = false;
                dlog("autotest rhythm: salir");
                t_stage = now;
                stage = 7;
            } else if (stage == 7 && now - t_stage > 5000) {
                UIEvent ev = { .type = UI_ACTION_TOGGLE_GAME };
                handle_event(&ev);
                stage = 8;
            } else if (stage == 3 && s_rhythm.phase == RH_PLAY && now - t_stage > 22000) {   // pausa por un menú, y seguir
                s_settings_open = true;
                s_settings_vm.cursor = SETTINGS_ROW_GAME;
                t_stage = now;
                stage = 4;
            } else if (stage == 4 && now - t_stage > 5000) {
                s_settings_open = false;
                t_stage = now;
                stage = 5;
            } else if (stage == 5 && now - t_stage > 4000) {
                toggle_play_pause();
                stage = 6;
            }
        }
        return;
    }
    // "welcome" / "welcome|1": recorre la bienvenida (tiene que faltar settings.ini) y la reabre desde Configuración
    if (strcmp(query, "welcome") == 0) {
        if (stage >= 1 && stage <= 9 && now - t0 > 4000 && now - t_stage > 4000) {
            static const UIActionType steps[9] = { UI_ACTION_CURSOR_DOWN, UI_ACTION_WELCOME_NEXT, UI_ACTION_PAGE_NEXT, UI_ACTION_WELCOME_NEXT,
                                                   UI_ACTION_CURSOR_DOWN, UI_ACTION_CURSOR_DOWN, UI_ACTION_CURSOR_DOWN,
                                                   UI_ACTION_WELCOME_NEXT, UI_ACTION_WELCOME_NEXT };
            UIEvent ev = { .type = steps[stage - 1], .track_index = -1 };
            dlog("autotest welcome: abierta=%d pagina=%d cursor=%d idioma=%d tema=%d", (int)s_welcome_open, s_welcome.page,
                 s_welcome.cursor, (int)g_settings.lang, (int)theme_get_current_id());
            // "welcome|1": en inglés, y abre y cierra el lector de QR desde la página de música
            if (pick == 1 && stage == 1) ev.type = UI_ACTION_NONE;
            if (pick == 1 && stage == 7) open_scan();
            if (pick == 1 && stage == 8) {
                UIEvent back = { .type = UI_ACTION_SCAN_CLOSE };
                dlog("autotest welcome: qr=%d", (int)s_scan_open);
                handle_scan_event(&back);
                dlog("autotest welcome: qr=%d abierta=%d pagina=%d", (int)s_scan_open, (int)s_welcome_open, s_welcome.page);
            }
            handle_welcome_event(&ev);
            t_stage = now;
            stage++;
        } else if (stage == 10 && now - t_stage > 4000) {
            dlog("autotest welcome: abierta=%d", (int)s_welcome_open);
            s_settings_open = true;
            s_settings_vm.cursor = SETTINGS_ROW_WELCOME;
            t_stage = now;
            stage = 11;
        } else if (stage == 11 && now - t_stage > 4000) {
            UIEvent ev = { .type = UI_ACTION_SETTINGS_TOGGLE, .track_index = -1 };
            handle_settings_event(&ev);
            dlog("autotest welcome: reabierta=%d", (int)s_welcome_open);
            stage = 99;
        }
        return;
    }
    // "viz|tema|captura": reproduce, y recorre los diseños (o los temas con su propio diseño)
    if (strcmp(query, "viz") == 0) {
        if (stage == 1 && now - t0 > 3000 && s_local_scanned && s_local_count > 0) {
            if (s_dialog_open && s_dialog_kind == DLG_PENDING_DOWNLOADS) s_dialog_open = false;
            enter_mode(MODE_LOCAL);
            int al = library_album_of_track(0);
            for (int i = 0; i < s_vis_count; i++)
                if (s_vis_albums[i] == al) s_cf_index = i;
            s_cf_pos = (float)s_cf_index;
            local_fill_album_view();
            g_settings.local_viz = true;
            g_settings.viz = 0;
            theme_set((ThemeId)pick);
            play_track(SRC_LOCAL, 0);
            seek_to(0.45f);
            t_stage = now;
            stage = 2;
        } else if (stage >= 2 && stage < 2 + THEME_COUNT - 1 && now - t_stage > 5000) {
            if (dl) g_settings.viz = 1 + (stage - 1) % (VIZ_COUNT - 1);   // un solo tema, todos los diseños
            else theme_set((ThemeId)(stage - 1));
            t_stage = now;
            stage++;
        } else if (stage == 2 + THEME_COUNT - 1 && now - t_stage > 5000) {
            theme_set((ThemeId)0);
            s_settings_open = true;
            s_settings_vm.cursor = SETTINGS_ROW_VIZ;
            UIEvent ev = { .type = UI_ACTION_SETTINGS_TOGGLE, .track_index = SETTINGS_ROW_VIZ, .option = VIZ_WAVE + 1 };
            handle_settings_event(&ev);
            stage = 99;
        }
        return;
    }
    if (strcmp(query, "fx") == 0) {
        if (stage == 1 && now - t0 > 3000 && s_local_scanned && s_local_count > 1) {
            if (s_dialog_open && s_dialog_kind == DLG_PENDING_DOWNLOADS) s_dialog_open = false;
            enter_mode(MODE_LOCAL);
            int al = library_album_of_track(0);
            for (int i = 0; i < s_vis_count; i++)
                if (s_vis_albums[i] == al) s_cf_index = i;
            s_cf_pos = (float)s_cf_index;
            local_fill_album_view();
            play_track(SRC_LOCAL, 0);
            s_settings_open = true;
            s_settings_vm.cursor = SETTINGS_ROW_EQ;
            t_stage = now;
            stage = 2;
        } else if (stage >= 2 && g_settings.norm && pick == 1) {
            // "fx" con acción 1: solo anotar cada 3 s mientras avanza el álbum
            if (now - t_stage > 3000) {
                t_stage = now;
                dlog("autotest fx: pista %d %lu s %+.2f dB", s_local_queue_pos, (unsigned long)s_playback.elapsed_ms / 1000,
                     (double)fx_norm_db());
            }
        } else if (stage >= 2 && stage < 10 && now - t_stage > 4000) {
            dlog("autotest fx: eq=%d norm=%d %+.2f dB, carga %d%%, pista %d, %s", g_settings.eq, (int)g_settings.norm,
                 (double)fx_norm_db(), audio_get_decode_load_percent(), s_local_queue_pos, audio_get_backend_name());
            UIEvent ev = { .type = UI_ACTION_SETTINGS_TOGGLE, .track_index = SETTINGS_ROW_EQ };
            if (stage == 2) ev.track_index = SETTINGS_ROW_NORM;
            handle_settings_event(&ev);
            t_stage = now;
            stage++;
        }
        return;
    }
    if (strcmp(query, "sleep") == 0) {
        if (stage == 1 && now - t0 > 3000 && s_local_scanned && s_local_count > 1) {
            if (s_dialog_open && s_dialog_kind == DLG_PENDING_DOWNLOADS) s_dialog_open = false;
            enter_mode(MODE_LOCAL);
            int al = library_album_of_track(0);
            for (int i = 0; i < s_vis_count; i++)
                if (s_vis_albums[i] == al) s_cf_index = i;
            s_cf_pos = (float)s_cf_index;
            local_fill_album_view();
            play_track(SRC_LOCAL, 0);
            s_settings_open = true;
            s_settings_vm.cursor = 0;
            UIEvent pg = { .type = UI_ACTION_SETTINGS_PAGE, .track_index = -1 };
            handle_settings_event(&pg);
            UIEvent ev = { .type = UI_ACTION_SETTINGS_TOGGLE, .track_index = SETTINGS_ROW_SLEEP, .option = 2 };
            handle_settings_event(&ev);
            dlog("autotest sleep: fila=%d opcion=%d quedan=%d s", s_settings_vm.cursor, s_sleep_opt, sleep_left_s());
            t_stage = now;
            stage = 2;
        } else if (stage == 2 && now - t_stage > 5000) {
            s_sleep_deadline = now + 8000;
            t_stage = now;
            stage = 3;
        } else if (stage == 3 && now - t_stage > 9000) {
            dlog("autotest sleep: por tiempo -> sonando=%d opcion=%d pos=%d", (int)audio_is_playing(), s_sleep_opt,
                 s_local_queue_pos);
            toggle_play_pause();
            UIEvent ev = { .type = UI_ACTION_SETTINGS_TOGGLE, .track_index = SETTINGS_ROW_SLEEP, .option = SLEEP_OPT_END + 1 };
            handle_settings_event(&ev);
            dlog("autotest sleep: reanudado=%d opcion=%d", (int)audio_is_playing(), s_sleep_opt);
            t_stage = now;
            stage = 4;
        } else if (stage == 4 && now - t_stage > 14000) {
            dlog("autotest sleep: fin de cancion -> sonando=%d opcion=%d pos=%d", (int)audio_is_playing(), s_sleep_opt,
                 s_local_queue_pos);
            s_settings_open = false;
            toggle_play_pause();
            t_stage = now;
            stage = 5;
        } else if (stage == 5 && now - t_stage > 3000) {
            dlog("autotest sleep: play de nuevo -> sonando=%d pos=%d ms=%lu", (int)audio_is_playing(), s_local_queue_pos,
                 (unsigned long)s_playback.elapsed_ms);
            stage = 99;
        }
        return;
    }
    // "bg": Configuración -> Reproducción y la fila del modo segundo plano (en el emulador
    // no hay Luma: debe avisar sin colgarse)
    if (strcmp(query, "bg") == 0) {
        if (stage == 1 && now - t0 > 3000) {
            if (s_dialog_open && s_dialog_kind == DLG_PENDING_DOWNLOADS) s_dialog_open = false;
            s_settings_open = true;
            s_settings_vm.cursor = SETTINGS_ROW_BG;
            UIEvent ev = { .type = UI_ACTION_SETTINGS_TOGGLE, .track_index = SETTINGS_ROW_BG };
            handle_settings_event(&ev);
            dlog("autotest bg: disponible=%d corriendo=%d ocupado=%d", (int)bg_available(), (int)bg_running(), (int)bg_op_busy());
            stage = 99;
        }
        return;
    }
    // "bgui": avisos del segundo plano (el emulador no corre el módulo: se simula activo)
    if (strcmp(query, "bgui") == 0) {
        static u64 at = 0;
        if (stage == 1 && now - t0 > 4000 && s_local_scanned) {
            bg_toggle(true);
            dlog("autotest bgui: sin musica -> dialogo=%d (%s)", (int)s_dialog_open, s_playback.status_msg);
            u64 key = bgstore_key(s_local_all[0].path, s_local_all[0].file_size);
            bgstore_add(key, 1);
            bgstore_queue_save(&key, 1);
            bg_toggle(true);
            stage = 2; at = now;
        } else if (stage == 2 && now - at > 5000) {
            UIEvent ev = { .type = UI_ACTION_DIALOG_CHECK };
            handle_dialog_event(&ev);
            stage = 3; at = now;
        } else if (stage == 3 && now - at > 4000) {
            UIEvent ev = { .type = UI_ACTION_DIALOG_YES };
            handle_dialog_event(&ev);
            dlog("autotest bgui: activar ocupado=%d no_mostrar=%d", (int)bg_op_busy(), (int)g_settings.bg_warned);
            stage = 4; at = now;
        } else if (stage == 4 && !bg_op_busy() && now - at > 1000) {
            s_fake_bg = true;
            enter_mode(MODE_LOCAL);
            play_track(SRC_LOCAL, 0);
            dlog("autotest bgui: bloquea=%d sonando=%d", (int)(s_dialog_open && s_dialog_kind == DLG_BG_BLOCKS), (int)audio_is_playing());
            stage = 5; at = now;
        } else if (stage == 5 && now - at > 5000) {
            s_fake_bg = false;
            UIEvent ev = { .type = UI_ACTION_DIALOG_YES };
            handle_dialog_event(&ev);
            stage = 6; at = now;
        } else if (stage == 6 && now - at > 4000) {
            dlog("autotest bgui: tras detener sonando=%d (%s)", (int)audio_is_playing(), s_playback.title);
            toggle_play_pause();
            s_fake_bg = true;
            toggle_play_pause();
            dlog("autotest bgui: reanudar bloquea=%d sonando=%d", (int)(s_dialog_open && s_dialog_kind == DLG_BG_BLOCKS), (int)audio_is_playing());
            g_settings.bg_warned = false;
            settings_save();
            stage = 99;
        }
        return;
    }
    // "lyrics": letra con tiempos (tono1.lrc) y sin ellos (tono2.lrc)
    if (strcmp(query, "lyrics") == 0) {
        static u64 at = 0;
        static u32 worst = 0;
        static u64 prev = 0;
        if (prev && stage >= 2 && now - at > 200 && now - prev > worst) worst = (u32)(now - prev);
        prev = now;
        int song[3] = { -1, -1, -1 };
        for (int i = 0; i < s_local_count; i++)
            for (int k = 0; k < 3; k++) {
                char name[16];
                snprintf(name, sizeof(name), "tono%d.mp3", k + 1);
                if (strstr(s_local_all[i].path, name)) song[k] = i;
            }
        #define LY_PLAY(k) do { s_local_queue[0] = song[k]; s_local_queue_n = 1; play_local(0); at = now; stage++; } while (0)
        if (stage == 1 && now - t0 > 4000 && s_local_scanned) {
            enter_mode(MODE_LOCAL);
            LY_PLAY(0);
        } else if (stage == 2 && now - at > 4000) {
            dlog("autotest lyrics: boton=%d lineas=%d tiempos=%d", (int)s_local_view.lyrics_btn,
                 s_lyrics_vm.ly ? s_lyrics_vm.ly->count : 0, s_lyrics_vm.ly ? (int)s_lyrics_vm.ly->synced : 0);
            UIEvent ev = { .type = UI_ACTION_LYRICS };
            handle_event(&ev);
            stage++; at = now;
        } else if (stage == 3 && now - at > 500 && now - at < 4500) {
            // Cuánto se aparta la posición del reloj (debería avanzar parejo)
            static s64 lo = INT64_MAX, hi = INT64_MIN;
            static bool told = false;
            s64 d = (s64)audio_get_position_ms() - (s64)osGetTime();
            if (d < lo) lo = d;
            if (d > hi) hi = d;
            if (now - at > 4000 && !told) {
                told = true;
                dlog("autotest lyrics: %s, la posicion oscila %ld ms", audio_get_backend_name(), (long)(hi - lo));
            }
        } else if (stage == 3 && now - at > 5000) {
            UIEvent ev = { .type = UI_ACTION_LYRICS_SHIFT, .option = 1 };
            handle_event(&ev);
            handle_event(&ev);
            seek_to(0.75f);
            stage++; at = now;
        } else if (stage == 4 && now - at > 4000) {
            dlog("autotest lyrics: %lu ms, linea %d", (unsigned long)s_playback.elapsed_ms,
                 lyrics_line_at(s_lyrics_vm.ly, s_playback.elapsed_ms));
            LY_PLAY(1);
        } else if (stage == 5 && now - at > 3000) {
            UIEvent ev = { .type = UI_ACTION_CURSOR_DOWN };
            handle_event(&ev);
            handle_event(&ev);
            stage++; at = now;
        } else if (stage == 6 && now - at > 3000) {
            LY_PLAY(2);
        } else if (stage == 7 && now - at > 3000) {
            dlog("autotest lyrics: sin letra=%d, cuadro mas lento %lu ms", (int)(s_lyrics_vm.ly == NULL), (unsigned long)worst);
            stage = 99;
        }
        #undef LY_PLAY
        return;
    }
    // "bgpick": iniciar desde Configuración eligiendo entre lo preparado
    if (strcmp(query, "bgpick") == 0) {
        static u64 at = 0;
        if (stage == 1 && now - t0 > 4000 && s_local_scanned) {
            s_settings_open = true;
            UIEvent row = { .type = UI_ACTION_SETTINGS_TOGGLE, .track_index = SETTINGS_ROW_BG };
            handle_settings_event(&row);
            dlog("autotest bgpick: vacio abierto=%d (%s)", (int)s_sheet_open, s_playback.status_msg);
            for (int i = 0; i < s_local_count; i++)
                if (i != 1) bgstore_add(bgstore_key(s_local_all[i].path, s_local_all[i].file_size), 1);
            handle_settings_event(&row);
            for (int i = 0; i < s_sheet.count; i++) dlog("autotest bgpick: fila %d: %s", i, s_sheet.items[i]);
            stage = 2; at = now;
        } else if (stage == 2 && now - at > 6000) {
            for (int k = 0; k < s_sheet.count && k < 3; k++) {
                int what = s_bgpick[k], total;
                static u64 a[BG_QUEUE_MAX], b[BG_QUEUE_MAX];
                int n = bg_pick_keys(what, a, BG_QUEUE_MAX, &total);
                bgstore_queue_save(a, n);
                int m = bgstore_queue_load(b, BG_QUEUE_MAX);
                dlog("autotest bgpick: fila %d guarda %d lee %d iguales=%d", k, n, m, (int)(n == m && memcmp(a, b, (size_t)n * 8) == 0));
            }
            UIEvent ev = { .type = UI_ACTION_SHEET_PICK, .track_index = 0 };
            handle_sheet_event(&ev);
            dlog("autotest bgpick: elegido, aviso=%d", (int)(s_dialog_open && s_dialog_kind == DLG_BG_BETA));
            stage = 99;
        }
        return;
    }
    // "bgstore": recorre el almacén (Configuración, menú, vista en Local) y vuelve a usar
    // un álbum ya convertido, que no debe convertir nada
    if (strcmp(query, "bgstore") == 0) {
        static u64 at = 0;
        if (stage == 1 && now - t0 > 4000 && s_local_scanned) {
            u64 bytes, q[BG_QUEUE_MAX];
            int n = bgstore_count(&bytes);
            dlog("autotest bgstore: %d guardadas, %lu KB, lista=%d, dialogo=%d (%s)", n, (unsigned long)(bytes >> 10),
                 bgstore_queue_load(q, BG_QUEUE_MAX), (int)s_dialog_open, s_dialog.body);
            if (s_dialog_open) { UIEvent ev = { .type = UI_ACTION_DIALOG_NO }; handle_dialog_event(&ev); }
            s_settings_open = true;
            s_settings_vm.cursor = SETTINGS_ROW_BGMUSIC;
            stage = 2; at = now;
        } else if (stage == 2 && now - at > 5000) {
            open_bg_music_sheet();
            for (int i = 0; i < s_sheet.count; i++) dlog("autotest bgstore: menu %s", s_sheet.items[i]);
            stage = 3; at = now;
        } else if (stage == 3 && now - at > 5000) {
            show_bg_album();
            dlog("autotest bgstore: vista=%d de %d", s_local_view.total_results, s_local_count);
            stage = 4; at = now;
        } else if (stage == 4 && now - at > 5000) {
            open_playlist_sheet();
            stage = 5; at = now;
        } else if (stage == 5 && now - at > 5000) {
            UIEvent ev = { .type = UI_ACTION_SHEET_PICK, .track_index = s_sheet_bg_item };
            handle_sheet_event(&ev);
            stage = 6; at = now;
        } else if (stage == 6 && !bgconv_busy()) {
            u64 q[BG_QUEUE_MAX];
            dlog("autotest bgstore: reusar tardo %llu ms, lista=%d (%s)", (unsigned long long)(now - at),
                 bgstore_queue_load(q, BG_QUEUE_MAX), s_dialog.body);
            stage = 7; at = now;
        } else if (stage == 7 && now - at > 5000) {
            s_dialog_open = false;
            ask_bg_clear(BGDEL_ALL);
            stage = 8; at = now;
        } else if (stage == 8 && now - at > 5000) {
            UIEvent ev = { .type = UI_ACTION_DIALOG_YES };
            handle_dialog_event(&ev);
            dlog("autotest bgstore: tras borrar quedan %d, canciones en Local %d", bgstore_count(NULL), s_local_count);
            stage = 99;
        }
        return;
    }
    // "bgconv": prepara el primer álbum para el segundo plano; "bgconvdiag": solo mira el
    // diálogo de reanudar y acepta (tras cortar una preparación a la mitad)
    if (strcmp(query, "bgconv") == 0 || strcmp(query, "bgconvdiag") == 0) {
        static u64 worst = 0, prev = 0;
        if (prev && stage == 2 && now - prev > worst) worst = now - prev;
        prev = now;
        if (stage == 1 && now - t0 > 3000 && s_local_scanned && s_local_count > 0) {
            if (query[6]) {
                UIEvent ev = { .type = UI_ACTION_DIALOG_YES };
                if (now - t0 < 9000) return;
                dlog("autotest bgconv: reanudar=%d", (int)(s_dialog_open && s_dialog_kind == DLG_CONV_RESUME));
                handle_dialog_event(&ev);
            } else {
                if (s_dialog_open) { UIEvent ev = { .type = UI_ACTION_DIALOG_NO }; handle_dialog_event(&ev); }
                enter_mode(MODE_LOCAL);
                open_playlist_sheet();
                UIEvent ev = { .type = UI_ACTION_SHEET_PICK, .track_index = s_sheet_bg_item };
                dlog("autotest bgconv: fila=%d de %d, lista=%d", s_sheet_bg_item, s_sheet.count, s_local_view.total_results);
                handle_sheet_event(&ev);
            }
            stage = 2;
        } else if (stage == 2 && !bgconv_busy()) {
            dlog("autotest bgconv: listo=%d cuadro mas lento=%llu ms", (int)(s_dialog_open && s_dialog_kind == DLG_CONV_DONE),
                 (unsigned long long)worst);
            stage = 99;
        }
        return;
    }
    // "plist": playlist propia "Prueba" con dos canciones; se reproduce y se abre su menú
    if (strcmp(query, "plist") == 0) {
        if (stage == 1 && now - t0 > 3000 && s_local_scanned) {
            if (s_dialog_open && s_dialog_kind == DLG_PENDING_DOWNLOADS) s_dialog_open = false;
            enter_mode(MODE_LOCAL);
            for (int i = 0; i < playlists_count(); i++)
                if (strcmp(playlists_name(i), "Prueba") == 0) playlists_delete(i);
            int p = playlists_create("Prueba");
            bool a1 = playlists_add(p, s_local_all[s_local_count - 1].path);
            bool a2 = playlists_add(p, s_local_all[0].path);
            bool dup = playlists_add(p, s_local_all[0].path);
            playlists_refresh(p);
            dlog("autotest plist: p=%d add=%d,%d repetida=%d vis=%d foco=%d filas=%d", p, a1, a2, dup, s_vis_count,
                 s_vis_albums[s_cf_index], s_local_view.total_results);
            play_track(SRC_LOCAL, 0);
            dlog("autotest plist: cola=%d desde=%d suena=%s", s_local_queue_n, s_local_from_all,
                 s_local_playing >= 0 ? s_local_all[s_local_playing].title : s_playback.title);
            open_playlist_sheet();
            dlog("autotest plist: menu abierto=%d opciones=%d", (int)s_sheet_open, s_sheet.count);
            // En el álbum de la primera canción: el menú de agregar, con la marca de "ya está"
            s_sheet_open = false;
            int al = library_album_of_track(0);
            for (int i = 0; i < s_vis_count; i++)
                if (s_vis_albums[i] == al) s_cf_index = i;
            s_cf_pos = (float)s_cf_index;
            local_fill_album_view();
            s_local_view.cursor = 0;
            open_playlist_sheet();
            dlog("autotest plist: agregar opciones=%d marcada=%d", s_sheet.count, (int)s_sheet.checked[1]);
            stage = 99;
        }
        return;
    }
    // "fav": estrella en Local (álbum Favoritos) y en el servidor; vuelta del cover flow
    if (strcmp(query, "fav") == 0) {
        static int step = 0;
        if (stage == 1 && now - t0 > 3000 && s_local_scanned) {
            if (s_dialog_open && s_dialog_kind == DLG_PENDING_DOWNLOADS) s_dialog_open = false;
            enter_mode(MODE_LOCAL);
            int before = s_vis_count;
            local_change_album(-1);
            dlog("autotest fav: vuelta del cover flow -> %d de %d", s_cf_index, before);
            play_track(SRC_LOCAL, 0);
            toggle_favorite();
            dlog("autotest fav: local favorita=%d albumes=%d primero=%d segundo=%d", playing_favorite_state(),
                 s_vis_count, s_vis_albums[0], s_vis_albums[1]);
            stage = 2;
            t_stage = now;
        } else if (stage == 2 && step == 0 && now - t_stage > 1500) {
            open_menu_item(2);
            network_search_async("Alice");
            s_sc_view.is_searching = true;
            snprintf(s_sc_view.query, sizeof(s_sc_view.query), "Alice");
            step = 1;
            t_stage = now;
        } else if (stage == 2 && step == 1 && now - t_stage > 2000) {
            if (s_sc_view.total_results > 0) play_track(SRC_SOUNDCLOUD, 0);
            toggle_favorite();
            dlog("autotest fav: servidor favorita=%d id=%s", playing_favorite_state(), s_playing_id);
            step = 2;
            t_stage = now;
        } else if (stage == 2 && step == 2 && now - t_stage > 2500) {
            dlog("autotest fav: lista marcada=%d", (int)s_sc_results.tracks[0].starred);
            stage = 99;
        }
        return;
    }
    // "temas|k": abre el selector y aplica el tema k (captura de pantalla)
    if (strcmp(query, "temas") == 0) {
        if (stage == 1 && now - t0 > 2500) {
            if (s_dialog_open) s_dialog_open = false;
            open_themes();
            UIEvent ev = { .type = UI_ACTION_THEME_PICK, .track_index = pick };
            handle_themes_event(&ev);
            stage = 99;
        }
        return;
    }
    // "radio": Local, playlist "Radio prueba", primera fila (resultado en debug.log)
    if (strcmp(query, "radio") == 0) {
        if (stage == 1 && now - t0 > 3000 && s_local_scanned) {
            if (s_dialog_open && s_dialog_kind == DLG_PENDING_DOWNLOADS) s_dialog_open = false;
            enter_mode(MODE_LOCAL);
            for (int i = 0; i < s_vis_count; i++)
                if (LIB_IS_PL(s_vis_albums[i]) && strcmp(playlists_name(LIB_PL_INDEX(s_vis_albums[i])), "Radio prueba") == 0)
                    s_cf_index = i;
            local_fill_album_view();
            play_track(SRC_LOCAL, pick);
            t_stage = now;
            stage = 2;
        } else if ((stage == 2 || stage == 3) && now - t_stage > 6000) {
            dlog("autotest radio: suena=%d vivo=%d pos=%lu titulo=%s / %s err=%s", (int)audio_is_playing(),
                 (int)s_playback.is_live, (unsigned long)s_playback.elapsed_ms, s_playback.title, s_playback.artist,
                 network_get_stream_error());
            t_stage = now;
            stage++;
        }
        return;
    }
    // "flac": Local, álbum "Prueba FLAC", canción <índice>; adelanta a la mitad (resultado en debug.log)
    if (strcmp(query, "flac") == 0) {
        if (stage == 1 && now - t0 > 3000 && s_local_scanned) {
            if (s_dialog_open && s_dialog_kind == DLG_PENDING_DOWNLOADS) s_dialog_open = false;
            enter_mode(MODE_LOCAL);
            for (int i = 0; i < s_vis_count; i++)
                if (s_vis_albums[i] >= 0 && strcmp(library_album(s_vis_albums[i])->name, "Prueba FLAC") == 0) s_cf_index = i;
            local_fill_album_view();
            play_track(SRC_LOCAL, pick);
            dlog("autotest flac: canciones=%d pista=%d dur=%lu", s_local_view.total_results, pick,
                 (unsigned long)s_playback.duration_ms);
            t_stage = now;
            stage = 2;
        } else if (stage == 2 && now - t_stage > 5000) {
            dlog("autotest flac: suena=%d pos=%lu carga=%d%% buffer=%d%% err=%s", (int)audio_is_playing(),
                 (unsigned long)s_playback.elapsed_ms, audio_get_decode_load_percent(), audio_get_buffer_fill_percent(),
                 local_get_error());
            seek_to(0.5f);
            t_stage = now;
            stage = 3;
        } else if (stage == 3 && now - t_stage > 4000) {
            dlog("autotest flac: tras adelantar pos=%lu suena=%d carga=%d%%", (unsigned long)s_playback.elapsed_ms,
                 (int)audio_is_playing(), audio_get_decode_load_percent());
            stage = 99;
        }
        return;
    }
    // "settings": abre Configuración
    if (strcmp(query, "settings") == 0) {
        if (stage == 1 && now - t0 > 2500) {
            if (s_dialog_open && s_dialog_kind == DLG_PENDING_DOWNLOADS) s_dialog_open = false;
            s_settings_open = true;
            stage = 99;
        }
        return;
    }
    // "modes": aleatorio y repetir en Local (resultado en debug.log)
    if (strcmp(query, "modes") == 0) {
        static int step = 0;
        if (stage == 1 && now - t0 > 3000) {
            if (s_dialog_open && s_dialog_kind == DLG_PENDING_DOWNLOADS) s_dialog_open = false;
            enter_mode(MODE_LOCAL);
            g_settings.shuffle = true;
            g_settings.repeat = REPEAT_ALL;
            play_track(SRC_LOCAL, 0);
            dlog("autotest modes: cola=%d pos=%d", s_local_queue_n, s_local_queue_pos);
            t_stage = now;
            stage = 2;
        } else if (stage == 2 && now - t_stage > 700) {
            t_stage = now;
            step++;
            if (step <= 6) {
                play_relative(1);
                dlog("autotest modes: aleatorio +1 -> pos=%d", s_local_queue_pos);
            } else if (step <= 8) {
                play_relative(-1);
                dlog("autotest modes: aleatorio -1 -> pos=%d", s_local_queue_pos);
            } else if (step == 9) {
                g_settings.repeat = REPEAT_ONE;
                int before = s_local_queue_pos;
                play_step(1, true);
                dlog("autotest modes: repetir cancion %d -> %d", before, s_local_queue_pos);
            } else if (step == 10) {
                toggle_shuffle();
                g_settings.repeat = REPEAT_OFF;
                dlog("autotest modes: sin aleatorio cola=%d pos=%d", s_local_queue_n, s_local_queue_pos);
                play_at(SRC_LOCAL, s_local_queue_n - 1);
                play_step(1, true);
                dlog("autotest modes: fin de lista ended=%d playing=%d", (int)s_list_ended,
                     (int)s_playback.is_playing);
            } else if (step == 11) {
                toggle_play_pause();
                dlog("autotest modes: play tras el fin -> pos=%d playing=%d", s_local_queue_pos,
                     (int)s_playback.is_playing);
                g_settings.shuffle = false;
                g_settings.repeat = REPEAT_OFF;
                stage = 99;
            }
        }
        return;
    }
    // "scan": abre Recibir desde el PC y simula leer el QR de qr_autotest.txt
    if (strcmp(query, "scan") == 0) {
        if (stage == 1 && now - t0 > 2500) {
            if (s_dialog_open && s_dialog_kind == DLG_PENDING_DOWNLOADS) s_dialog_open = false;
            open_scan();
            t_stage = now;
            stage = 2;
        } else if (stage == 2 && now - t_stage > (u64)(pick > 0 ? pick * 1000 : 2500)) {
            char qr[1024] = "";
            FILE* f = fopen("sdmc:/3ds/sound3ds/qr_autotest.txt", "r");
            if (f) {
                if (!fgets(qr, sizeof(qr), f)) qr[0] = 0;
                fclose(f);
            }
            qr[strcspn(qr, "\r\n")] = 0;
            qrscan_inject(qr);
            stage = 99;
        }
        return;
    }
    // "tab": pestaña <índice> de la cuenta; acción 1 = abrir/reproducir el primero,
    // 2 = descargar el primero
    if (strcmp(query, "tab") == 0) {
        if (stage == 1 && now - t0 > 3000) {
            if (s_dialog_open && s_dialog_kind == DLG_PENDING_DOWNLOADS) s_dialog_open = false;
            enter_mode(MODE_SOUNDCLOUD);
            set_sc_tab((ScTab)pick, false);
            stage = 2;
        } else if (stage == 2 && s_acc[tab_list((ScTab)pick)].loaded && !s_acc[tab_list((ScTab)pick)].loading) {
            t_stage = now;
            stage = 3;
        } else if (stage == 3 && now - t_stage > 2000) {
            if (dl == 1 && pick == SC_TAB_PLAYLISTS) open_playlist(0);
            else if (dl == 1) play_track(pick == SC_TAB_LIKES ? SRC_LIKES : SRC_FEED, 0);
            else if (dl == 3) s_acc[tab_list((ScTab)pick)].view.result_repost[0] = true;   // ver la marca
            else if (dl == 2) {
                UIEvent ev = { .type = UI_ACTION_DOWNLOAD };
                handle_event(&ev);
            }
            stage = 99;
        }
        return;
    }
    // "account": abre Configuración en la fila de la cuenta; "disconnect" además
    // abre el diálogo de Desconectar y lo acepta
    if (strcmp(query, "account") == 0 || strcmp(query, "disconnect") == 0) {
        if (stage == 1 && now - t0 > 3000) {
            if (s_dialog_open && s_dialog_kind == DLG_PENDING_DOWNLOADS) s_dialog_open = false;
            s_settings_open = true;
            s_settings_vm.cursor = SETTINGS_ROW_ACCOUNT;
            t_stage = now;
            stage = 2;
        } else if (stage == 2 && strcmp(query, "disconnect") == 0 && now - t_stage > 6000) {
            UIEvent ev = { .type = UI_ACTION_SETTINGS_TOGGLE, .track_index = SETTINGS_ROW_ACCOUNT };
            handle_settings_event(&ev);
            t_stage = now;
            stage = 3;
        } else if (stage == 3 && now - t_stage > 5000) {
            UIEvent ev = { .type = UI_ACTION_DIALOG_YES };
            handle_dialog_event(&ev);
            stage = 99;
        }
        return;
    }
    // "resume": solo acepta el diálogo de descargas pendientes tras unos segundos
    if (strcmp(query, "resume") == 0) {
        if (stage == 1 && s_dialog_open && now - t0 > 5000) {
            UIEvent ev = { .type = UI_ACTION_DIALOG_YES };
            handle_dialog_event(&ev);
            enter_mode(MODE_SOUNDCLOUD);
            stage = 99;
        }
        return;
    }
    if (stage == 1 && now - t0 > 2500 && !s_dialog_open) {
        enter_mode(MODE_SOUNDCLOUD);
        s_sc_kind = SC_KIND_PLAYLISTS;
        snprintf(s_plr_view.query, sizeof(s_plr_view.query), "%s", query);
        s_plr_view.is_searching = network_search_playlists_async(query);
        stage = 2;
    } else if (stage == 2 && !s_plr_view.is_searching && s_plr_view.total_results > 0) {
        t_stage = now;
        stage = 3;
    } else if (stage == 3 && now - t_stage > 3000) {
        open_playlist(pick < s_plr_view.total_results ? pick : 0);
        stage = 4;
    } else if (stage == 4 && !s_pl_loading) {
        t_stage = now;
        stage = 5;
    } else if (stage == 5 && now - t_stage > 4000) {
        if (dl == 1) download_whole_playlist();
        if (dl == 2 || dl == 4) play_track(SRC_PLAYLIST, 1);   // reproducir la segunda canción
        if (dl == 4) g_settings.repeat = REPEAT_ONE;           // caché: repetir al terminar (sin guardar)
        t_stage = now;
        stage = 6;
    } else if (dl == 4 && stage >= 6 && stage < 99) {
        // Caché en RAM: medir cuánto tarda en sonar al repetir y al adelantar
        static u64 t_req = 0;
        static bool waiting = false;
        if (stage == 6 && now - t_stage > 1000) {
            t_stage = now;
            dlog("autotest cache: %lu/%lu ms red=%d", (unsigned long)s_playback.elapsed_ms,
                 (unsigned long)s_playback.duration_ms, (int)network_is_streaming());
            if (s_playback.duration_ms > 0 && s_playback.elapsed_ms + 3000 < s_playback.duration_ms &&
                s_playback.elapsed_ms > 0 && s_playback.elapsed_ms < 2000 && now - t0 > 30000) {
                t_req = now;   // ya se repitió
                waiting = true;
                stage = 7;
            }
        } else if (stage == 7 && now - t_stage > 4000) {
            t_req = now;
            waiting = true;
            seek_to(0.5f);
            dlog("autotest cache: adelantar a la mitad");
            t_stage = now;
            stage = 8;
        } else if (stage == 8 && now - t_stage > 3000) {
            dlog("autotest cache: %lu ms tras adelantar", (unsigned long)s_playback.elapsed_ms);
            stage = 99;
        }
        if (waiting && audio_get_position_ms() > 0) {
            waiting = false;
            dlog("autotest cache: suena (etapa %d)", stage);
        }
        (void)t_req;
    }
}
#endif

static bool shell_is_closed(void) {
    u8 state = 1;
    return s_ptmu_ok && R_SUCCEEDED(PTMU_GetShellState(&state)) && state == 0;
}

// gsp::Lcd se abre y cierra en cada uso (como ftpd): el menú HOME también lo necesita
static void set_backlight(bool on) {
    if (R_FAILED(gspLcdInit())) return;
    if (on) GSPLCD_PowerOnBacklight(GSPLCD_SCREEN_BOTH);
    else GSPLCD_PowerOffBacklight(GSPLCD_SCREEN_BOTH);
    gspLcdExit();
}

static const char* apt_hook_name(APT_HookType h) {
    switch (h) {
        case APTHOOK_ONSUSPEND: return "suspend";
        case APTHOOK_ONRESTORE: return "restore";
        case APTHOOK_ONSLEEP:   return "sleep";
        case APTHOOK_ONWAKEUP:  return "wakeup";
        case APTHOOK_ONEXIT:    return "exit";
        default:                return "?";
    }
}

static void apt_hook(APT_HookType hook, void* param) {
    (void)param;
    dlog("apt %s", apt_hook_name(hook));
    // Si la app deja el primer plano con las pantallas apagadas, encenderlas o el
    // menú HOME quedaría a oscuras
    if ((hook == APTHOOK_ONSUSPEND || hook == APTHOOK_ONSLEEP) && s_lid_closed) set_backlight(true);
    // Recibir desde el PC: la cámara se apaga en HOME o en reposo y vuelve al regresar
    if (hook == APTHOOK_ONSUSPEND || hook == APTHOOK_ONSLEEP) qrscan_suspend();
    else if (hook == APTHOOK_ONRESTORE || hook == APTHOOK_ONWAKEUP) qrscan_resume();
}

// Si la consola puede suspenderse: no mientras suena música ni mientras esté cerrada
// con la app en reposo (para poder reanudar con (A) sin abrirla)
static void update_sleep_policy(void) {
    bool allowed = !s_playback.is_playing && !s_lid_closed && !bgconv_busy() && !bg_op_busy();
    if (aptIsSleepAllowed() != allowed) aptSetSleepAllowed(allowed);
}

// Qué hace la mascota según lo que pasa en la app
static void update_mascot(u64 last_input, const uint8_t bands[16]) {
    u64 now = osGetTime();
    MascotState st;
    // Cargando: desde que se elige la pista (o se adelanta) hasta el primer audio, y si el
    // stream se queda sin datos a mitad de la canción
    if (s_waiting_audio && audio_get_position_ms() > 0) s_waiting_audio = false;
    bool loading = s_playback.is_playing && !s_playback.stream_error &&
                   (s_waiting_audio || (source_streaming() && audio_is_starved()));

    if (s_sc_view.is_searching || s_plr_view.is_searching || s_pl_loading) st = MASCOT_SEARCH;
    else if (loading) st = MASCOT_LOADING;
    else if (s_playback.is_playing) st = MASCOT_DANCE;
    else if (now - last_input > MASCOT_SLEEP_MS) st = MASCOT_SLEEP;
    else if (s_mode == MODE_MENU) {
        static const MascotState by_card[MENU_ITEMS] = { MASCOT_CLOUD, MASCOT_LOCAL, MASCOT_SERVER, MASCOT_BANDCAMP };
        st = by_card[s_menu.cursor];
    }
    else st = MASCOT_AWAKE;

    if (st != s_mascot.state) {
        s_mascot.state = st;
        s_mascot.state_since = now;
    }
    float bass = (bands[0] + bands[1] + bands[2] + bands[3]) / (4.0f * 255.0f);
    s_mascot.energy = s_mascot.energy * 0.8f + bass * 0.2f;
}

int main(int argc, char* argv[]) {
#ifdef SOUND3DS_DEV
    dev_before_log();
#endif
    dlog_init();
    dlog("inicio");
    settings_load();
    if (!gfx_init()) {
        dlog_exit();
        return 1;
    }
    theme_init();
    ui_init();
    fft_init();
    audio_init();
    network_init();
    account_init();
    // La biblioteca local se prepara en segundo plano desde el inicio
    gfx_set_library_scanning(0);
    local_rescan();
    s_ptmu_ok = R_SUCCEEDED(ptmuInit());
    static aptHookCookie apt_cookie;
    aptHook(&apt_cookie, apt_hook, NULL);
    audio_remember_output_route();
    headset_init();
    favorites_init();
    playlists_init();
    srand((unsigned)osGetTime());
    game_init(&s_game);
    rhythm_init(&s_rhythm);
    breakout_init(&s_breakout);
    welcome_first_start();

    // Volumen de la app al máximo: el nivel lo fija el deslizador físico de la consola
    s_playback.volume = 1.0f;
    audio_set_volume(1.0f);
    s_playback.scrub_preview = -1.0f;
    snprintf(s_playback.title, sizeof(s_playback.title), "Nada sonando");

    snprintf(s_sc_view.placeholder, sizeof(s_sc_view.placeholder), "search");
    snprintf(s_sc_view.empty_msg, sizeof(s_sc_view.empty_msg), "Toca la lupa para buscar");
    s_sc_view.selected_index = -1;
    snprintf(s_local_view.placeholder, sizeof(s_local_view.placeholder), "filtrar");
    s_local_view.row_text = local_row_text;
    s_local_view.row_bg = local_row_bg;
    s_local_view.show_playlist_btn = true;
    s_sc_view.show_download = true;
    s_sc_view.show_selector = true;
    s_sc_view.search_kind = SC_KIND_TRACKS;
    s_local_view.selected_index = -1;
    snprintf(s_plr_view.placeholder, sizeof(s_plr_view.placeholder), "playlists");
    snprintf(s_plr_view.empty_msg, sizeof(s_plr_view.empty_msg), "Toca la lupa para buscar playlists");
    s_plr_view.selected_index = -1;
    s_plr_view.show_selector = true;
    s_plr_view.search_kind = SC_KIND_PLAYLISTS;
    s_pl_view.selected_index = -1;
    s_pl_view.playlist_header = true;
    {
        static const char* titles[3] = { "Tus likes", "Tus playlists", "Feed" };
        for (int k = 0; k < 3; k++) {
            SearchViewModel* av = &s_acc[k].view;
            av->selected_index = -1;
            av->title_header = true;
            av->show_download = k != ACC_LIST_PLAYLISTS;
            s_acc[k].marks_page = -1;
            snprintf(av->header_title, sizeof(av->header_title), "%s", titles[k]);
            snprintf(av->empty_msg, sizeof(av->empty_msg), "Toca el título para cargar");
        }
    }
    s_pl_view.show_download = true;

    // Descargas que quedaron pendientes de una sesión anterior
    {
        char summary[96];
        if (network_download_pending(summary, sizeof(summary)) > 0) {
            snprintf(s_dialog.title, sizeof(s_dialog.title), "Descargas pendientes");
            snprintf(s_dialog.body, sizeof(s_dialog.body), L("Hay una descarga sin terminar: %s. ¿Quieres reanudarla?"), summary);
            snprintf(s_dialog.yes, sizeof(s_dialog.yes), "Reanudar");
            snprintf(s_dialog.no, sizeof(s_dialog.no), "Descartar");
            s_dialog_kind = DLG_PENDING_DOWNLOADS;
            s_dialog.account_icon = false;
            s_dialog_open = true;
        }
    }

    // Música para el segundo plano: qué hay convertido, y ofrecer seguir una preparación
    // que quedó a medias (se apagó la consola o se cerró la app)
    bgstore_init();
    {
        int done = 0, total = 0;
        bool pending = !s_dialog_open && bgconv_unfinished(&done, &total);
        if (pending && done == total) bgconv_resume();   // solo faltaba guardar la lista
        else if (pending) {
            char body[128];
            snprintf(body, sizeof(body), L("Van %d de %d canciones para el segundo plano. ¿Quieres seguir?"), done, total);
            open_dialog(DLG_CONV_RESUME, "Preparación a medias", body, "Seguir", "No seguir");
        }
    }

    uint8_t bands[16] = {0};
    uint8_t peaks[16] = {0};
    static int16_t pcm_samples[FFT_POINTS * 2];
    u64 last_input = osGetTime();
    u64 lid_changed_at = 0, last_route_check = 0;
    u64 tap_at = 0;
    u64 last_game_ms = osGetTime();
    u64 last_cpad_step = 0;
    bool cpad_held = false;
    bool game_was_visible = false;
    u32 tap_key = 0;
    u32 seek_key = 0;      // gatillo que sigue apretado desde su toque
    u64 seek_at = 0, seek_step_at = 0;
    bool seeking = false;
    int seek_steps = 0;
    u32 hold_keys = 0;
    u64 hold_at = 0;
    bool hold_done = false;

    while (aptMainLoop()) {
#ifdef SOUND3DS_DEV
        dev_tick();
        dev_frame(s_lid_closed ? NULL : s_settings_open ? "config" : s_mode != MODE_LOCAL ? "otros modos"
                  : s_scan_thread ? "local leyendo" : "local");
#endif
        hidScanInput();
        u32 kDown = hidKeysDown();
        u32 kHeld = hidKeysHeld();
        if (kHeld) s_last_input_ms = osGetTime();
        const u32 pressed = kDown;
        touchPosition touch;
        hidTouchRead(&touch);

        // Tapa cerrada: si la consola no se suspendió es porque hay música; apagar pantallas
        bool closed = shell_is_closed();
        if (closed != s_lid_closed) {
            s_lid_closed = closed;
            dlog("tapa %s", closed ? "cerrada" : "abierta");
            set_backlight(!closed);
            if (!closed) last_input = osGetTime();
            lid_changed_at = osGetTime();
            tap_key = 0;
            seek_key = 0;
            seeking = false;
        }

        // Salida de audio: con la tapa cerrada el códec silencia los parlantes; se
        // revisa cada medio segundo mientras está cerrada y un rato después de abrirla
        u64 now_ms = osGetTime();
        if ((s_lid_closed || now_ms - lid_changed_at < 3000) && now_ms - last_route_check >= 500) {
            last_route_check = now_ms;
            audio_route_for_lid(s_lid_closed);
        }

        switch (headset_poll(now_ms)) {
            case HEADSET_TOGGLE: toggle_play_pause(); break;
            case HEADSET_NEXT:   play_relative(1); break;
            case HEADSET_PREV:   play_relative(-1); break;
            default: break;
        }

        if (s_lid_closed) {
            audio_keep_dsp_awake();
            // En reposo: un toque de L o R = pausa/reanuda; doble toque de L = anterior,
            // de R = siguiente. La pausa espera a que pase la ventana del doble toque.
            // (A) también pausa si el sistema la entrega con la consola cerrada.
            u32 kUp = hidKeysUp();
            if (kDown || kUp) dlog("reposo teclas down=%08lX up=%08lX held=%08lX",
                                   (unsigned long)kDown, (unsigned long)kUp, (unsigned long)kHeld);
            if (kDown & KEY_A) toggle_play_pause();
            if (g_settings.lid_keys == LID_KEYS_TAP || g_settings.lid_keys == LID_KEYS_SEEK) {
                u32 tap = kDown & (KEY_L | KEY_R);
                if (tap == (KEY_L | KEY_R)) tap = KEY_R; // ambos en el mismo cuadro: uno solo
                if (tap) {
                    seek_key = tap;
                    seek_at = now_ms;
                    seeking = false;
                    if (tap_key == tap && now_ms - tap_at <= DOUBLE_TAP_MS) {
                        play_relative(tap == KEY_L ? -1 : 1);
                        tap_key = 0;
                        seek_key = 0; // el segundo toque ya cambió de canción
                    } else {
                        if (tap_key) toggle_play_pause(); // toque previo del otro gatillo
                        tap_key = tap;
                        tap_at = now_ms;
                    }
                } else if (tap_key && now_ms - tap_at > DOUBLE_TAP_MS &&
                           (g_settings.lid_keys != LID_KEYS_SEEK || !(kHeld & tap_key))) {
                    toggle_play_pause();
                    tap_key = 0;
                }
                // Modo Buscar, mantener apretado: L retrocede y R adelanta, a saltos, hasta soltar.
                // Entre salto y salto suena un momento, para saber por dónde va.
                if (g_settings.lid_keys == LID_KEYS_SEEK && seek_key && (kHeld & seek_key)) {
                    if (!seeking && now_ms - seek_at >= LID_SEEK_HOLD_MS) {
                        seeking = true;
                        seek_steps = 0;
                        seek_step_at = 0;
                        tap_key = 0; // no era un toque: no pausar al soltar
                    }
                    u64 since = now_ms - seek_step_at;
                    if (seeking && since >= LID_SEEK_STEP_MS && (!s_waiting_audio || since >= LID_SEEK_SLOW_MS)) {
                        lid_seek_step(seek_key == KEY_L ? -1 : 1, seek_steps++);
                        seek_step_at = osGetTime();
                    }
                } else {
                    seek_key = 0;
                    seeking = false;
                }
            } else if (g_settings.lid_keys == LID_KEYS_HOLD) {
                // Mantener: L anterior, R siguiente, L+R juntos pausa. Un roce no hace nada.
                u32 lr = kHeld & (KEY_L | KEY_R);
                if (lr != hold_keys) {
                    hold_keys = lr;
                    hold_at = now_ms;
                    hold_done = false;
                } else if (lr && !hold_done && now_ms - hold_at >= LID_HOLD_MS) {
                    hold_done = true;
                    if (lr == (KEY_L | KEY_R)) toggle_play_pause();
                    else play_relative(lr == KEY_L ? -1 : 1);
                }
            }
        } else {
            bool overlay = overlay_open();
            if (!overlay) kDown = rhythm_keys(kDown);
            if ((kDown & KEY_START) && !bg_op_busy()) break;
            if (kDown || (kHeld & KEY_TOUCH)) last_input = osGetTime();

            UIEvent event;
            sync_account_tabs();
            if (s_dialog_open) {
                if (ui_update_dialog(kDown, touch, s_dialog.note_count > 0, &event)) handle_dialog_event(&event);
            } else if (s_sheet_open) {
                if (ui_update_sheet(kDown, touch, &s_sheet, &event)) handle_sheet_event(&event);
            } else if (s_scan_open) {
                bool done = s_scan_vm.state == SCAN_DONE || s_scan_vm.state == SCAN_ERROR;
                if (ui_update_scan(kDown, touch, done, &event)) handle_scan_event(&event);
            } else if (s_welcome_open) {
                if (ui_update_welcome(kDown, touch, s_welcome.page, &event)) handle_welcome_event(&event);
            } else if (s_themes_open) {
                if (ui_update_themes(kDown, touch, &event)) handle_themes_event(&event);
            } else if (s_settings_open) {
                if (ui_update_settings(kDown, touch, &event)) handle_settings_event(&event);
            } else if (ui_update(kDown, kHeld, touch, s_mode, s_show_game, shown_view(), &event)) {
                handle_event(&event);
            }

            if (s_mode == MODE_LOCAL && !overlay_open()) {
                static u64 ly_at = 0;
                float dt = ly_at ? (float)(now_ms - ly_at) / 1000.0f : 0.0f;
                ly_at = now_ms;
                local_top_input();
                lyrics_input(kDown, kHeld, touch, dt > 0.1f ? 0.1f : dt);
            }

            // Local: el analógico también recorre los álbumes (con repetición al mantenerlo)
            if (s_mode == MODE_LOCAL && !s_show_game) {
                circlePosition cp;
                hidCircleRead(&cp);
                int dir = cp.dx > 90 ? 1 : (cp.dx < -90 ? -1 : 0);
                if (dir != 0 && osGetTime() - last_cpad_step > (cpad_held ? 160u : 0u)) {
                    local_change_album(dir);
                    last_cpad_step = osGetTime();
                    last_input = last_cpad_step;
                }
                cpad_held = dir != 0;
            }
        }

#ifdef SOUND3DS_AUTOTEST
        autotest_step();
#endif
        // Cuenta: renovación de la sesión en segundo plano y avisos (sesión vencida)
        account_poll();
        {
            char acc_msg[96];
            if (account_take_message(acc_msg, sizeof(acc_msg))) set_status(acc_msg);
        }
        sleep_tick();
        bg_poll();
        {
            static u64 last_scan_ms = 0;
            u64 t = osGetTime();
            update_scan(last_scan_ms ? (t - last_scan_ms) / 1000.0f : 0.0f);
            last_scan_ms = t;
        }
        local_rescan_poll();
        lyrics_tick();
        if (s_scan_thread && !s_local_scanned) {
            int found = 0;
            local_scan_progress(&found, NULL);
            gfx_set_library_scanning(found);
        }
        update_local_artwork();
        poll_search();
        poll_account_list();
        poll_star();
        acc_list_autoload();
        acc_list_marks();
        poll_playlist_search();
        poll_playlist();
        refresh_playlist_marks();

        // Descargas: avance en el botón, avisos al terminar y biblioteca desactualizada
        {
            int pct = 0, queued = 0;
            bool dl_active = network_download_status(NULL, 0, &pct, &queued);
            s_sc_view.download_active = s_pl_view.download_active = dl_active;
            s_sc_view.download_percent = s_pl_view.download_percent = pct;
            // Avance de la playlist abierta si se está bajando
            int done = 0, total = 0;
            if (s_in_playlist && network_download_group_progress(s_pl.id, &done, &total)) {
                snprintf(s_pl_view.dl_all_label, sizeof(s_pl_view.dl_all_label), "%d/%d", done, total);
                snprintf(s_pl_top.download_status, sizeof(s_pl_top.download_status), L("Descargando %d de %d"), done, total);
            } else {
                s_pl_view.dl_all_label[0] = '\0';
                s_pl_top.download_status[0] = '\0';
            }
            char dl_msg[96];
            if (network_download_take_message(dl_msg, sizeof(dl_msg))) {
                if (queued > 0) {
                    size_t len = strlen(dl_msg);
                    snprintf(dl_msg + len, sizeof(dl_msg) - len, L(" (%d en cola)"), queued);
                }
                set_status(dl_msg);
            }
            if (network_download_take_lyrics_changed()) lyrics_reload();
            if (network_download_take_playlists_changed()) {
                playlists_init();
                if (s_mode == MODE_LOCAL && s_local_scanned) playlists_refresh(-1);
            }
            if (network_download_take_library_changed()) {
                s_marks_gen++;
                refresh_saved_marks();
                s_local_dirty = true;
                if (s_mode == MODE_LOCAL) local_rescan();   // en segundo plano; varias seguidas se juntan
            }
        }

        // Carátula descargada en segundo plano: subirla a la GPU desde el hilo principal
        if (s_playback.artwork_loading) {
            uint8_t* rgba = NULL;
            int w = 0, h = 0;
            NetJobStatus st = network_poll_artwork(&rgba, &w, &h);
            if (st != NET_JOB_RUNNING) {
                s_playback.artwork_loading = false;
                if (st == NET_JOB_DONE) {
                    gfx_set_artwork_rgba(rgba, w, h);
                    network_free_artwork(rgba);
                }
            }
        }

        // Bandcamp no da la duración en las búsquedas: llega al resolver el stream
        if (s_playing_src != SRC_NONE && s_playing_src != SRC_LOCAL && s_playback.duration_ms == 0)
            s_playback.duration_ms = network_stream_duration_ms();

        // Radio: el título de lo que suena llega intercalado en el stream
        s_playback.is_live = s_radio_k >= 0;
        if (s_radio_k >= 0) {
            char now[128], name[64];
            network_live_info(now, sizeof(now), name, sizeof(name));
            const char* label = playlists_song_label(s_radio_pl, s_radio_k);
            const char* station = label[0] ? label : (name[0] ? name : playlists_song(s_radio_pl, s_radio_k));
            if (now[0]) {
                snprintf(s_playback.title, sizeof(s_playback.title), "%s", now);
                snprintf(s_playback.artist, sizeof(s_playback.artist), "%s", station);
            } else {
                snprintf(s_playback.title, sizeof(s_playback.title), "%s", station);
                snprintf(s_playback.artist, sizeof(s_playback.artist), "%s", L("Radio en vivo"));
            }
        }

        // Tiempo transcurrido segun las muestras realmente enviadas al hardware
        uint32_t pos_ms = s_playing_src != SRC_NONE ? s_seek_base_ms + audio_get_position_ms() : 0;
        // Gapless en Local: encadenar la siguiente y cambiar la pantalla cuando se oiga
        gapless_answer();
        if (s_playing_src == SRC_LOCAL && audio_track_changes() != s_gapless_seen) {
            gapless_heard();
            pos_ms = audio_get_position_ms();
        }
        s_playback.elapsed_ms = pos_ms;

        // Fin de la pista: la fuente terminó y el decodificador ya no tiene datos
        if (s_rhythm_on && s_playback.is_playing && !source_streaming() && audio_is_starved() && s_radio_k < 0 &&
            (s_rhythm.phase == RH_RESULT || (s_rhythm.phase == RH_PLAY && pos_ms >= 1000))) {
            rhythm_finish(&s_rhythm);   // el resultado queda a la vista; de ahí se pasa a la siguiente
        } else if (s_playback.is_playing && !source_streaming() && audio_is_starved() && s_radio_k >= 0) {
            // La radio no volvió tras varios intentos: detenerse (no pasar a la siguiente)
            audio_pause();
            s_playback.is_playing = false;
            s_playback.stream_error = true;
            set_status(pos_ms < 1000 ? "No se pudo conectar a la radio" : "La radio se cortó");
        } else if (s_playback.is_playing && !source_streaming() && audio_is_starved()) {
            if (pos_ms < 1000 && s_playing_src == SRC_LOCAL && local_last_too_heavy() &&
                s_heavy_skips < s_local_queue_n) {
                // FLAC demasiado pesado: se salta con aviso (sin dar vueltas si la lista entera lo es)
                s_heavy_skips++;
                char msg[64];
                snprintf(msg, sizeof(msg), "%s", local_get_error());
                play_step(1, true);
                set_status(msg);
            } else if (pos_ms < 1000) {
                // No llegó audio: no saltar en cadena por toda la lista
                audio_pause();
                s_playback.is_playing = false;
                s_playback.stream_error = true;
                const char* err = s_playing_src == SRC_LOCAL ? local_get_error() : network_get_stream_error();
                set_status(err[0] ? err : "No llego audio");
            } else if (s_gapless_pos >= 0) {
                // El lector no pudo encadenar la que ya se había elegido: tocarla igual
                int pos = s_gapless_pos, cur = s_local_queue_pos;
                s_heavy_skips = 0;
                note_step(1, true, cur, pos);
                play_at(SRC_LOCAL, pos);
            } else {
                s_heavy_skips = 0;
                play_step(1, true);
            }
        }

        // Configuración > Pantalla: arriba se ve el visualizador en vivo mientras se elige
        bool viz_preview = !s_scan_open && ((s_settings_open && SETTINGS_PAGE_OF(s_settings_vm.cursor) == 2) ||
                                             (s_welcome_open && s_welcome.page == WELCOME_THEME));
        {
            static u64 last_tick = 0;
            u64 tick = svcGetSystemTick();
            float viz_dt = last_tick ? (float)((double)(tick - last_tick) / SYSCLOCK_ARM11) : 0.016f;
            last_tick = tick;
            int rate = s_playback.is_playing ? audio_get_playing_samples(pcm_samples, FFT_POINTS) : 0;
            if (viz_preview && !s_playback.is_playing) fft_demo((float)(osGetTime() % 3600000) / 1000.0f, viz_dt);
            else fft_process(rate > 0 ? pcm_samples : NULL, rate, viz_dt); // sin música las barras caen a cero
        }
        fft_get_bands(bands);
        fft_get_peaks(peaks);

        if (s_playback.status_msg[0] && osGetTime() > s_playback.status_until) s_playback.status_msg[0] = '\0';
        s_playback.buffer_percent = audio_get_buffer_fill_percent();
        s_playback.is_buffering = network_is_streaming() && (s_playback.buffer_percent < 20);

        // Minijuego: solo se actualiza si se está viendo (reproductor, consola abierta)
        {
            bool overlay = overlay_open();
            bool vis = s_show_game && game_is_rhythm() && s_mode != MODE_MENU && !s_lid_closed;
            rhythm_tick(vis, overlay, (float)(now_ms - last_game_ms) / 1000.0f, overlay ? 0 : pressed, overlay ? 0 : kHeld);
        }
        bool game_visible = s_show_game && g_settings.game == GAME_CUBE && s_mode != MODE_MENU && !s_lid_closed;
        if (game_visible) {
            circlePosition cp;
            hidCircleRead(&cp);
            float dt = (float)(now_ms - last_game_ms) / 1000.0f;
            game_update(&s_game, dt, cp.dx / 150.0f, -cp.dy / 150.0f, kDown, s_mascot.energy);
        } else if (game_was_visible) {
            game_resume(&s_game); // al volver a verlo, cuenta corta antes de seguir
        }
        {
            static bool was = false;
            bool vis = s_show_game && g_settings.game == GAME_BREAKOUT && s_mode != MODE_MENU && !s_lid_closed;
            // Con un menú encima queda en pausa
            if (vis && !overlay_open()) {
                circlePosition cp;
                hidCircleRead(&cp);
                float stick = cp.dx / 150.0f;
#ifdef SOUND3DS_AUTOTEST
                if (s_rhythm_bot) {   // sigue al disco más bajo
                    const BreakoutBall* low = NULL;
                    for (int i = 0; i < BK_BALLS; i++)
                        if (s_breakout.balls[i].alive && (!low || s_breakout.balls[i].y > low->y)) low = &s_breakout.balls[i];
                    if (low) stick = (low->x + 14 * sinf(s_breakout.phase_t * 3) - s_breakout.px) / 12.0f;
                }
#endif
                breakout_update(&s_breakout, (float)(now_ms - last_game_ms) / 1000.0f, stick, kDown, s_mascot.energy);
            } else if (was && !vis) {
                breakout_resume(&s_breakout);
            }
            was = vis;
        }
        game_was_visible = game_visible;
        // El cover flow se desliza hacia el álbum enfocado
        {
            float dt = (float)(now_ms - last_game_ms) / 1000.0f;
            float k = dt * 11.0f;
            if (k > 1.0f) k = 1.0f;
            s_cf_pos += ((float)s_cf_index - s_cf_pos) * k;
            if (fabsf((float)s_cf_index - s_cf_pos) < 0.002f) s_cf_pos = (float)s_cf_index;
        }
        last_game_ms = now_ms;

        // LED de notificación en arcoíris mientras suena música (si está activado)
        led_set_rainbow(g_settings.led_rgb && s_playback.is_playing);

        update_sleep_policy();
        update_mascot(last_input, bands);
        s_menu.has_track = s_playing_src != SRC_NONE;
        s_menu.is_playing = s_playback.is_playing;
        snprintf(s_menu.now_playing, sizeof(s_menu.now_playing), "%s - %s", s_playback.title, s_playback.artist);

        // Con las pantallas apagadas no se dibuja: el bucle solo atiende botones.
        // svcSleepThread y no gspWaitForVBlank, que podría no llegar con la tapa cerrada.
        if (s_lid_closed) {
            svcSleepThread(16 * 1000 * 1000LL);
            continue;
        }

        gfx_frame_begin();
        bool touching = (kHeld & KEY_TOUCH) != 0;
        s_settings_vm.lang_en = g_settings.lang == LANG_EN;
        s_settings_vm.led_rgb = g_settings.led_rgb;
        s_settings_vm.lid_keys = g_settings.lid_keys;
        s_settings_vm.sleep_opt = s_sleep_opt;
        s_settings_vm.game = g_settings.game;
        s_settings_vm.rh_level = g_settings.rh_level;
        s_settings_vm.rh_records = rhythm_record_count();
        s_settings_vm.cube_best = s_game.best;
        s_settings_vm.breakout_best = s_breakout.best;
        s_settings_vm.eq = g_settings.eq;
        s_settings_vm.viz = g_settings.viz;
        s_settings_vm.local_viz = g_settings.local_viz;
        s_settings_vm.norm = g_settings.norm;
        s_settings_vm.norm_db = audio_is_playing() ? fx_norm_db() : 0.0f;
        s_settings_vm.sleep_left_s = sleep_left_s();
        s_settings_vm.bg_available = bg_available();
        if (s_settings_open) {
            u64 bytes;
            s_settings_vm.bg_songs = bgstore_count(&bytes);
            s_settings_vm.bg_mb = (int)((bytes + (1 << 20) - 1) >> 20);
        }
        subsonic_label(s_menu.server, sizeof(s_menu.server));
        snprintf(s_settings_vm.server, sizeof(s_settings_vm.server), "%s", s_menu.server);
        bandcamp_label(s_settings_vm.bandcamp, sizeof(s_settings_vm.bandcamp));
        s_playback.favorite = playing_favorite_state();
        s_playback.shuffle = g_settings.shuffle;
        s_playback.repeat = g_settings.repeat;
        account_username(s_settings_vm.account, sizeof(s_settings_vm.account));
        s_settings_vm.account_expired = account_expired();
        snprintf(s_playback.account, sizeof(s_playback.account), "%s", s_settings_vm.account);
        if (s_scan_open) {
            const u16* frame;
            if (qrscan_lock_new_frame(&frame)) {
                gfx_scan_upload(frame);
                qrscan_unlock_frame();
            }
            gfx_render_scan_top(&s_scan_vm, &s_playback);
            if (s_dialog_open) gfx_render_dialog_bottom(&s_dialog, touching, touch.px, touch.py);
            else gfx_render_scan_bottom(&s_scan_vm, touching, touch.px, touch.py);
        } else if (s_welcome_open) {
            welcome_refresh();
            if (viz_preview) gfx_render_top(&s_playback, bands, peaks, &s_mascot);
            else gfx_render_welcome_top(&s_playback, &s_welcome, &s_mascot);
            if (s_dialog_open) gfx_render_dialog_bottom(&s_dialog, touching, touch.px, touch.py);
            else if (s_sheet_open) gfx_render_sheet_bottom(&s_sheet, touching, touch.px, touch.py);
            else gfx_render_welcome_bottom(&s_welcome, touching, touch.px, touch.py);
        } else if (s_mode == MODE_MENU) {
            if (viz_preview) gfx_render_top(&s_playback, bands, peaks, &s_mascot);
            else gfx_render_menu_top(&s_playback, &s_mascot);
            if (s_dialog_open) gfx_render_dialog_bottom(&s_dialog, touching, touch.px, touch.py);
            else if (s_sheet_open) gfx_render_sheet_bottom(&s_sheet, touching, touch.px, touch.py);
            else if (s_themes_open) gfx_render_themes_bottom(s_theme_cursor, touching, touch.px, touch.py);
            else if (s_settings_open) gfx_render_settings_bottom(&s_settings_vm, touching, touch.px, touch.py);
            else gfx_render_menu_bottom(&s_menu, touching, touch.px, touch.py);
        } else {
            if (s_show_game && g_settings.game == GAME_RHYTHM) gfx_render_rhythm_top(&s_playback, &s_rhythm, &s_mascot);
            else if (s_show_game && g_settings.game == GAME_JUMP) gfx_render_jump_top(&s_playback, &s_rhythm, &s_mascot);
            else if (s_show_game && g_settings.game == GAME_BREAKOUT) gfx_render_breakout_top(&s_playback, &s_breakout, s_mascot.energy);
            else if (s_show_game) gfx_render_game_top(&s_playback, &s_game, s_mascot.energy);
            else if (viz_preview) gfx_render_top(&s_playback, bands, peaks, &s_mascot);
            else if (s_mode == MODE_SOUNDCLOUD && s_in_playlist) gfx_render_playlist_top(&s_pl_top, &s_playback, &s_mascot);
            else if (s_mode == MODE_LOCAL && !local_shows_player()) gfx_render_coverflow_top(&s_playback, s_vis_albums, s_vis_count, s_cf_pos,
                                                                  local_playing_vis());
            else gfx_render_top(&s_playback, bands, peaks, &s_mascot);
            if (s_dialog_open) gfx_render_dialog_bottom(&s_dialog, touching, touch.px, touch.py);
            else if (s_sheet_open) gfx_render_sheet_bottom(&s_sheet, touching, touch.px, touch.py);
            else if (s_themes_open) gfx_render_themes_bottom(s_theme_cursor, touching, touch.px, touch.py);
            else if (s_settings_open) gfx_render_settings_bottom(&s_settings_vm, touching, touch.px, touch.py);
            else gfx_render_bottom(&s_playback, shown_view(), s_show_game, touching, touch.px, touch.py);
        }
        gfx_frame_end();
    }

    {
        BgResult r;
        unsigned long code;
        bg_op_take(true, &r, &code);
        bgconv_shutdown();   // lo convertido queda guardado para seguir después
    }
    dlog("salida: fuentes");
    stop_sources();
    aptSetSleepAllowed(true);
    set_backlight(true);
    if (s_ptmu_ok) ptmuExit();
    library_exit();
    led_exit();
    headset_exit();
    lyrics_exit();
    close_scan();
    if (s_scan_thread) {
        threadJoin(s_scan_thread, U64_MAX);
        threadFree(s_scan_thread);
        s_scan_thread = NULL;
    }
#ifdef SOUND3DS_DEV
    dev_exit();
#endif
    dlog("salida: red");
    account_exit();
    network_exit();
    dlog("salida: audio");
    loudness_exit();
    audio_exit();
    dlog("salida: gfx");
    gfx_exit();
    dlog("salida: fin");
    dlog_exit();
    return 0;
}
