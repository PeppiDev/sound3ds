#ifndef BGSTORE_H
#define BGSTORE_H

// Almacén de versiones livianas (WAV IMA ADPCM) para el modo segundo plano.
//
// Cada canción se convierte una sola vez y queda en bg/store/<clave>.wav; la clave sale de
// la ruta y el tamaño del original, así que un archivo cambiado cuenta como otro. Local no
// lee esa carpeta: el usuario solo ve sus canciones normales, con una marca.
// bg/queue.txt es la lista que toca el módulo: nombres de archivo del almacén, en orden.

#include <stdbool.h>
#include <stdint.h>

#define BG_QUEUE_MAX 200        // igual que MAX_TRACKS en bg/module

uint64_t bgstore_key(const char* path, uint32_t size);
uint64_t bgstore_key_of_file(const char* path);     // 0 si el archivo no existe
void bgstore_path(char* out, int n, uint64_t key);

// Al abrir la app: pasa al almacén lo convertido por versiones anteriores y lee qué hay
void bgstore_init(void);
// Solo la primera parte. No hace nada mientras el módulo toca (tiene archivos abiertos).
void bgstore_migrate(void);

bool bgstore_has(uint64_t key);
void bgstore_add(uint64_t key, uint32_t bytes);     // el archivo ya está en la SD
bool bgstore_remove(uint64_t key);                  // borra el archivo
int  bgstore_count(uint64_t* bytes);
int  bgstore_keys(uint64_t* out, int max);

bool bgstore_queue_save(const uint64_t* keys, int n);
int  bgstore_queue_load(uint64_t* out, int max);

#endif // BGSTORE_H
