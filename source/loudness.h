#ifndef LOUDNESS_H
#define LOUDNESS_H

// Qué tan fuerte es cada canción, para el volumen normalizado: de su etiqueta ReplayGain
// o de lo que se midió al escucharla antes (sdmc:/3ds/sound3ds/loudness.bin).

// Avisa al motor de audio qué canción viene. Llamar antes de entregar sus datos (y de
// audio_begin_track). Se puede llamar desde el hilo de lectura.
void loudness_begin_file(const char* path);
// Canción de la red: no hay etiquetas que leer. id: algo que no cambie entre una vez y otra
void loudness_begin_stream(const char* id);

// Guarda lo medido de las canciones que terminaron (llamar en cada cuadro)
void loudness_poll(void);
// Al salir, con el audio detenido: guarda también la que sonaba
void loudness_exit(void);

#endif // LOUDNESS_H
