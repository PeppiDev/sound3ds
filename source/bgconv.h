#ifndef BGCONV_H
#define BGCONV_H

// Prepara música para el modo segundo plano: convierte canciones de la SD a WAV IMA ADPCM
// (4 bits por muestra), que el módulo (bg/module) toca casi sin gastar procesador.
//
// Corre en un hilo de la menor prioridad, así que la app sigue respondiendo. A prueba de
// apagones: se trabaja en bg/new/, cada canción se escribe como .tmp y se renombra al
// quedar completa, y la lista que ya estaba (bg/music/) no se toca hasta tener la nueva
// entera. Si se corta, bgconv_unfinished lo detecta y se sigue desde la última lista.

#include <stdbool.h>
#include <stdint.h>

#define BGCONV_MAX 200

typedef enum {
    BGCONV_IDLE = 0,
    BGCONV_WORKING,
    BGCONV_INSTALLING,  // reemplazando la lista anterior
    BGCONV_DONE,
    BGCONV_NO_SPACE,
    BGCONV_WRITE_ERROR,
    BGCONV_NONE_OK,     // ninguna canción se pudo leer
    BGCONV_MODULE_BUSY, // lista guardada, pero el módulo no se detuvo: se instala al abrir la app
    BGCONV_CANCELLED
} BgConvState;

typedef struct {
    BgConvState state;
    int index, total;   // canción actual (desde 0)
    int failed;         // las que no se pudieron leer
    float fraction;     // avance total, 0..1
    int eta_s;          // segundos que faltan (-1: todavía no se sabe)
    char title[96];
} BgConvStatus;

// Arma la lista por convertir (en el hilo principal) y la empieza
void bgconv_list_clear(void);
bool bgconv_list_add(const char* path, const char* title);
bool bgconv_start(void);

bool bgconv_busy(void);
void bgconv_get_status(BgConvStatus* out);
// Terminó (bien o mal): entrega el resultado una sola vez
bool bgconv_take_result(BgConvStatus* out);

// Cancela y borra lo hecho. No bloquea: el resultado llega por bgconv_take_result.
void bgconv_cancel(void);
// Al cerrar la app: detiene el hilo y conserva lo hecho para seguir después
void bgconv_shutdown(void);

// Al abrir la app: termina un reemplazo que quedó a medias
void bgconv_recover(void);
// Lista a medio convertir de una sesión anterior: cuántas canciones están listas
bool bgconv_unfinished(int* done, int* total);
bool bgconv_resume(void);
void bgconv_discard(void);

#endif // BGCONV_H
