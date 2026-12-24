#ifndef BGCONV_H
#define BGCONV_H

// Prepara música para el modo segundo plano: convierte canciones de la SD a WAV IMA ADPCM
// (4 bits por muestra), que el módulo (bg/module) toca casi sin gastar procesador.
//
// Corre en un hilo de la menor prioridad, así que la app sigue respondiendo. Cada canción se
// convierte una sola vez y queda en el almacén (bgstore.h); al terminar, la lista pasa a ser
// la que toca el módulo. A prueba de apagones: cada una se escribe como .tmp y se renombra al
// quedar completa, y bg/job.txt recuerda la lista para seguir (bgconv_unfinished).

#include <stdbool.h>
#include <stdint.h>

#define BGCONV_MAX 200

typedef enum {
    BGCONV_IDLE = 0,
    BGCONV_WORKING,
    BGCONV_DONE,
    BGCONV_NO_SPACE,
    BGCONV_WRITE_ERROR,
    BGCONV_NONE_OK,     // ninguna canción se pudo leer
    BGCONV_CANCELLED
} BgConvState;

typedef struct {
    BgConvState state;
    int songs;          // canciones de la lista
    int index, total;   // la que se convierte (desde 0) y cuántas faltaban
    int converted;      // las que se convirtieron (las demás ya estaban listas)
    int failed;         // las que no se pudieron leer
    float fraction;     // avance total, 0..1
    int eta_s;          // segundos que faltan (-1: todavía no se sabe)
    char title[96];
} BgConvStatus;

// Arma la lista por convertir (en el hilo principal) y la empieza
void bgconv_list_clear(void);
bool bgconv_list_add(const char* path, const char* title, uint64_t key);
bool bgconv_start(void);

bool bgconv_busy(void);
void bgconv_get_status(BgConvStatus* out);
// Terminó (bien o mal): entrega el resultado una sola vez
bool bgconv_take_result(BgConvStatus* out);

// Cancela; las canciones ya convertidas se conservan. No bloquea: el resultado llega por bgconv_take_result.
void bgconv_cancel(void);
// Al cerrar la app: detiene el hilo y conserva lo hecho para seguir después
void bgconv_shutdown(void);

// Lista a medio convertir de una sesión anterior: cuántas canciones están listas
bool bgconv_unfinished(int* done, int* total);
bool bgconv_resume(void);
void bgconv_discard(void);

#endif // BGCONV_H
