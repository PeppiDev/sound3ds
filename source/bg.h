#ifndef BG_H
#define BG_H

// Modo segundo plano (experimental): un módulo de sistema aparte (bg/module) que sigue
// tocando música mientras corre otro juego o el menú HOME. La app lo copia a
// sdmc:/luma/sysmodules/ y le pide a Luma3DS que lo lance. Necesita Luma3DS 12 o
// posterior con "Enable loading external FIRMs and modules" activado.

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    BG_OK = 0,
    BG_ALREADY,      // ya estaba corriendo
    BG_STOPPED,      // se detuvo (bg_op_*)
    BG_STOP_FAILED,  // no respondió al pedirle que se detenga
    BG_NO_MODULE,    // esta compilación no trae el módulo
    BG_NO_LUMA,      // no es Luma3DS (o es el emulador)
    BG_WRITE_FAILED, // no se pudo copiar el módulo a la SD
    BG_LAUNCH_FAILED // Luma no lo lanzó (lo más probable: falta activar la opción)
} BgResult;

// La compilación trae el módulo embebido
bool bg_available(void);
// El módulo está corriendo ahora
bool bg_running(void);
// Instala (si hace falta) y lanza el módulo. `code` recibe el código de error del sistema.
BgResult bg_start(unsigned long* code);

// Detiene el módulo (equivale a SELECT + B). false si no respondió en unos segundos.
bool bg_stop(void);

// Cambió la lista (bg/queue.txt): si el módulo está tocando, que la empiece (tarda ~2 s)
void bg_reload(void);

// Lo mismo en un hilo aparte (tarda hasta unos 20 s: revisa los juegos instalados). El
// texto del avance es una clave de i18n; steps = 0 si no se sabe cuánto falta.
bool bg_op_begin(bool start);
bool bg_op_busy(void);
void bg_op_progress(const char** text, int* step, int* steps);
// Entrega el resultado al terminar, una sola vez. wait: esperar a que termine.
bool bg_op_take(bool wait, BgResult* r, unsigned long* code);

// Juegos de memoria extendida que quedaron preparados en el último bg_start (en Old
// 3DS/2DS reinician la consola: el módulo se agrega como dependencia para que vuelva
// con ellos). -1 si no se pudo consultar al sistema.
extern int bg_last_prepared;
// Juegos de memoria extendida que se dejaron sin preparar por tener una actualización
// instalada (todavía no compatibles)
extern int bg_last_skipped;
// El menú HOME quedó con el módulo como dependencia (1), no se intentó (0) o falló (-1)
extern int bg_last_menu;

#ifdef BG_DIAG
// Compilación de diagnóstico: envía debug.log y bg.log al PC de desarrollo
bool bg_send_diag(void);
#endif

#endif // BG_H
