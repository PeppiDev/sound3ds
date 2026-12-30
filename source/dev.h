#ifndef DEV_H
#define DEV_H

// Compilaciones de prueba (scripts/build_test_cia.sh): pestaña Dev en Configuración, que
// envía los registros al PC de desarrollo. La versión publicada no trae nada de esto.
//   SOUND3DS_DEV       nombre de la prueba, sin comillas (1.1.0-t1)
//   SOUND3DS_DEV_HOST  PC que recibe, sin comillas (192.168.1.5:8001)

#ifdef SOUND3DS_DEV
#include <stdbool.h>

void dev_before_log(void);         // antes de dlog_init: guarda los registros anteriores
void dev_frame(const char* where); // una vez por cuadro; NULL = no medir (tapa cerrada)
void dev_send(void);               // empieza a enviar, en un hilo
void dev_reindex(void);            // el próximo inicio lee la biblioteca desde cero
void dev_tick(void);               // recoge el hilo cuando termina
void dev_exit(void);
const char* dev_send_status(void);
bool dev_reindex_set(void);
const char* dev_name(void);
#endif

#endif // DEV_H
