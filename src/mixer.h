#pragma once

#include <stdint.h>

#include "audio.h"

// Spielt mehrere Dateien gleichzeitig ab. Alle Funktionen sind fuer den Task der
// Oberflaeche gedacht und kehren sofort zurueck.
namespace audio::mixer {

// Startet die beiden Audio-Tasks.
bool begin();

// Startet eine Datei fuer ein Pad. Spielt das Pad bereits, wird es ersetzt; sind
// schon MAX_PLAYING Sounds aktiv, weicht der aelteste. fadeMs blendet ein und aus,
// volume ist der Faktor der Lautstaerke.
void play(int padIndex, const char* path, PadTrim trim, bool loop, uint32_t fadeMs,
          float volume);

// Stoppt das Pad. Mit fadeMs == 0 nur so kurz ausgeblendet, dass es nicht knackt.
void stop(int padIndex, uint32_t fadeMs);

// Haelt ein Pad an oder setzt es fort. Es bleibt geladen und zaehlt weiter zu
// MAX_PLAYING, weicht aber vor laufenden Sounds.
void setPaused(int padIndex, bool paused);
bool isPaused(int padIndex);

// Blendet alle Sounds innerhalb von fadeMs aus.
void fadeOutAll(uint32_t fadeMs);

// Aendert die Lautstaerke eines spielenden Pads.
void setVolume(int padIndex, float volume);

// Ordnet laufende Sounds nach dem Tausch zweier Pads neu zu.
void swapPads(int first, int second);

// Stoppt alle Sounds sofort, auch gerade ausklingende.
void stopAll();

// Fortschritt von 0 bis steps oder -1, wenn das Pad nicht spielt. Ein Pad, das
// nach dem Stoppen noch ausklingt, gilt als gestoppt.
int getProgress(int padIndex, int steps);

// Restzeit in Millisekunden oder -1, wenn sie nicht bekannt ist.
int32_t getRemainingMs(int padIndex);

}  // namespace audio::mixer
