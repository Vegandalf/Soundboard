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
// Index des gerade spielenden Pads oder -1.
int getPlayingPad();
// Fortschritt des laufenden Sounds von 0 bis steps. Bei zugeschnittenen Sounds
// zaehlt nur der Ausschnitt.
int getPlayingProgress(int steps);
// Startet den Sound im Audio-Task und ersetzt einen laufenden. Spielt das Pad
// bereits, wird es stattdessen gestoppt. Liefert false, wenn dem Pad keine
// vorhandene Datei zugewiesen ist.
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
// Dateinamen der WAV- und MP3-Dateien, durch Zeilenumbrueche getrennt.
std::string listAudioFiles();
}
