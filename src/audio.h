#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string>

namespace audio {
constexpr int PADS_PER_PAGE = 16;
constexpr int MAX_PAGES = 3;
constexpr char AUDIO_FOLDER[] = "/soundboard";
constexpr size_t PAD_NAME_BUFFER_SIZE = 128;
constexpr int PAD_NAME_MAX_LENGTH = 31;

enum class PadColor : uint8_t {
  Magenta,
  Red,
  Yellow,
  Green,
  Blue,
  White,
};
constexpr size_t PAD_COLOR_COUNT = 6;

// Was ein erneuter Druck auf ein spielendes Pad bewirkt. Loop wiederholt den Sound
// endlos und wird ebenfalls durch einen Druck gestoppt. Pause haelt ihn an und spielt
// beim naechsten Druck an derselben Stelle weiter.
enum class PadMode : uint8_t {
  Stop,
  Restart,
  Loop,
  Pause,
};
constexpr int PAD_MODE_COUNT = 4;

// Auswaehlbare Ein- und Ausblendzeiten.
constexpr uint32_t FADE_TIMES_MS[] = {0, 1000, 3000};
constexpr int FADE_COUNT = 3;

// Lautstaerke eines Pads in Prozent.
constexpr int VOLUME_STEP = 10;
constexpr int VOLUME_MAX = 200;
constexpr int VOLUME_DEFAULT = 100;

// So viele Sounds koennen gleichzeitig spielen.
constexpr int MAX_PLAYING = 4;

// Abgespielter Ausschnitt einer Datei. endMs == 0 bedeutet: bis zum Dateiende.
struct PadTrim {
  uint32_t startMs;
  uint32_t endMs;
};

// Pads sind ueber alle Seiten fortlaufend nummeriert, beginnend bei 0.
void initAudio();
int getPageCount();
// Haengt eine leere Seite an. Dauerhaft bleibt sie erst, wenn eines ihrer Pads
// eingerichtet wird. Liefert false, wenn die Hoechstzahl erreicht ist.
bool addPage();
// Fortschritt eines Pads von 0 bis steps oder -1, wenn es nicht spielt. Bei
// zugeschnittenen Sounds zaehlt nur der Ausschnitt.
int getPadProgress(int padIndex, int steps);
// Restzeit in Millisekunden oder -1, wenn das Pad nicht spielt oder noch laedt.
int32_t getPadRemainingMs(int padIndex);
bool isPadPaused(int padIndex);
// Reagiert auf einen kurzen Druck: startet den Sound zusaetzlich zu laufenden oder
// stoppt das Pad je nach Modus. Liefert false, wenn dem Pad keine vorhandene Datei
// zugewiesen ist.
bool triggerPad(int padIndex);
// Spielt einen noch nicht gespeicherten Ausschnitt zur Probe ab.
bool previewPad(int padIndex, PadTrim trim);
// Laenge der ganzen Datei; 0, wenn sie fehlt oder nicht lesbar ist.
uint32_t getPadDurationMs(int padIndex);
PadTrim getPadTrim(int padIndex);
bool setPadTrim(int padIndex, PadTrim trim);
// Eine andere Datei setzt den Ausschnitt des Pads zurueck.
bool assignPad(int padIndex, const char* fileName);
bool getPadAudioName(int padIndex, char* buffer, size_t bufferSize);
bool getPadName(int padIndex, char* buffer, size_t bufferSize);
// Ein leerer Name stellt den Standardnamen wieder her.
bool setPadName(int padIndex, const char* name);
PadColor getPadColor(int padIndex);
bool setPadColor(int padIndex, PadColor color);
PadMode getPadMode(int padIndex);
bool setPadMode(int padIndex, PadMode mode);
// Index in FADE_TIMES_MS.
int getPadFade(int padIndex);
bool setPadFade(int padIndex, int fade);
// Vielfaches von VOLUME_STEP bis VOLUME_MAX.
int getPadVolume(int padIndex);
bool setPadVolume(int padIndex, int percent);
// Aendert nur einen gerade laufenden Sound, ohne zu speichern.
void previewPadVolume(int padIndex, int percent);
// Stoppt das Pad und setzt alle seine Einstellungen zurueck.
bool clearPad(int padIndex);
// Liefert, ob das Pad Einstellungen hat, die beim Ueberschreiben verloren gingen.
bool isPadUsed(int padIndex);
// Vertauscht zwei Pads samt laufender Sounds.
bool swapPads(int first, int second);
// Ueberschreibt target mit allen Einstellungen von source.
bool copyPad(int source, int target);
// Blendet alle Sounds zuegig aus.
void fadeOutAll();
bool isStorageReady();
// Stoppt alle Sounds und wartet, bis ihre Dateien geschlossen sind.
void stopAll();
// Dateinamen der WAV- und MP3-Dateien, durch Zeilenumbrueche getrennt.
std::string listAudioFiles();
}
