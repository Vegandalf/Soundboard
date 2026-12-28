#include <Arduino.h>
#include <SPI.h>
#include <SD.h>
#include <Preferences.h>

#include "board_pins.h"
#include "audio.h"
#include "audio_file.h"
#include "mixer.h"

namespace audio {

namespace {

Preferences preferences;
bool sdReady = false;

constexpr uint32_t STOP_ALL_FADE_MS = 300;

// Alle Stimmen des Mischers samt Reserve, dazu Zugriffe der Oberflaeche.
constexpr uint8_t MAX_OPEN_FILES = 10;

struct Pad {
  char file[128];
  char name[PAD_NAME_BUFFER_SIZE];
  PadColor color;
  PadMode mode;
  uint8_t fade;
  // In Schritten von VOLUME_STEP; 0 steht fuer VOLUME_DEFAULT.
  uint8_t volume;
  PadTrim trim;
};

// Jede Seite belegt gut 4 KB und liegt im reichlich vorhandenen PSRAM.
Pad* pages[MAX_PAGES] = {};
int pageCount = 0;

Pad* findPad(int padIndex) {
  if (padIndex < 0 || padIndex >= pageCount * PADS_PER_PAGE) return nullptr;
  return &pages[padIndex / PADS_PER_PAGE][padIndex % PADS_PER_PAGE];
}

bool openStorage() {
  return preferences.begin("soundboard", false);
}

// Schluessel eines Pads im Einstellungsspeicher, zum Beispiel "color12".
struct PadKey {
  char text[12];
  PadKey(const char* prefix, int padIndex) {
    snprintf(text, sizeof(text), "%s%d", prefix, padIndex);
  }
  operator const char*() const { return text; }
};

bool isValidTrim(PadTrim trim) {
  return trim.endMs == 0 || trim.endMs > trim.startMs;
}

bool isSameTrim(PadTrim a, PadTrim b) {
  return a.startMs == b.startMs && a.endMs == b.endMs;
}

// Farbe, Modus, Blende und Lautstaerke teilen sich einen Eintrag:
// Bit 0-2, 3-4, 5-6 und 7-11.
uint16_t packOptions(const Pad& pad) {
  return static_cast<uint8_t>(pad.color) | static_cast<uint8_t>(pad.mode) << 3 |
         pad.fade << 5 | pad.volume << 7;
}

void unpackOptions(Pad& pad, uint16_t packed) {
  const int color = packed & 7;
  const int mode = (packed >> 3) & 3;
  const int fade = (packed >> 5) & 3;
  const int volume = (packed >> 7) & 31;
  if (color < static_cast<int>(PAD_COLOR_COUNT)) pad.color = static_cast<PadColor>(color);
  if (mode < PAD_MODE_COUNT) pad.mode = static_cast<PadMode>(mode);
  if (fade < FADE_COUNT) pad.fade = fade;
  if (volume <= VOLUME_MAX / VOLUME_STEP) pad.volume = volume;
}

bool removeKey(const char* key) {
  return !preferences.isKey(key) || preferences.remove(key);
}

// putString liefert auch bei erfolgreich gespeichertem leerem Text 0. Standardwerte
// belegen daher keinen Eintrag.
bool writeText(const char* key, const char* text) {
  return text[0] == '\0' ? removeKey(key) : preferences.putString(key, text) > 0;
}

bool writeTrim(const char* key, PadTrim trim) {
  return isSameTrim(trim, {})
             ? removeKey(key)
             : preferences.putBytes(key, &trim, sizeof(trim)) == sizeof(trim);
}

bool writeOptions(int padIndex, uint16_t options) {
  const PadKey key("opt", padIndex);
  // Aeltere Versionen speicherten alles ausser der Lautstaerke unter "color".
  return (options == 0 ? removeKey(key) : preferences.putUShort(key, options) > 0) &&
         removeKey(PadKey("color", padIndex));
}

// Speichert, was sich von previous zu next aendert. Der Ausschnitt kommt vor der
// Datei, damit ein alter nie fuer eine neue Datei gilt.
bool writeChanges(int padIndex, const Pad& previous, const Pad& next) {
  return (isSameTrim(previous.trim, next.trim) ||
          writeTrim(PadKey("trim", padIndex), next.trim)) &&
         (strcmp(previous.file, next.file) == 0 ||
          writeText(PadKey("pad", padIndex), next.file)) &&
         (strcmp(previous.name, next.name) == 0 ||
          writeText(PadKey("name", padIndex), next.name)) &&
         (packOptions(previous) == packOptions(next) ||
          writeOptions(padIndex, packOptions(next)));
}

// Speichert ein Pad dauerhaft und uebernimmt es erst dann.
bool storePad(int padIndex, const Pad& next) {
  Pad* pad = findPad(padIndex);
  if (pad == nullptr || !openStorage()) return false;
  const bool stored = writeChanges(padIndex, *pad, next);
  // Bei vollem Speicher den alten Stand so weit wie moeglich wiederherstellen.
  if (!stored) writeChanges(padIndex, next, *pad);
  preferences.end();
  if (stored) *pad = next;
  return stored;
}

float volumeFactor(int percent) {
  return percent / 100.0f;
}

bool hasPadAudio(int padIndex) {
  const Pad* pad = findPad(padIndex);
  return pad != nullptr && pad->file[0] != '\0' && sdReady &&
         SD.exists(pad->file);
}

// Liefert, ob auf der letzten Seite etwas gespeichert ist.
bool loadLastPage() {
  const int firstPad = (pageCount - 1) * PADS_PER_PAGE;
  if (!openStorage()) return false;

  bool found = false;
  for (int i = firstPad; i < firstPad + PADS_PER_PAGE; ++i) {
    Pad& pad = *findPad(i);
    const PadKey fileKey("pad", i);
    const PadKey nameKey("name", i);
    const PadKey optionsKey("opt", i);
    const PadKey trimKey("trim", i);

    String stored = preferences.getString(fileKey, "");
    if (stored.length() < sizeof(pad.file)) {
      stored.toCharArray(pad.file, sizeof(pad.file));
    }
    stored = preferences.getString(nameKey, "");
    if (stored.length() < sizeof(pad.name)) {
      stored.toCharArray(pad.name, sizeof(pad.name));
    }
    const uint16_t options = preferences.isKey(optionsKey)
                                 ? preferences.getUShort(optionsKey, 0)
                                 : preferences.getUChar(PadKey("color", i), 0);
    unpackOptions(pad, options);
    PadTrim trim = {};
    if (preferences.isKey(trimKey) &&
        preferences.getBytes(trimKey, &trim, sizeof(trim)) == sizeof(trim) &&
        isValidTrim(trim)) {
      pad.trim = trim;
    }
    found = found || pad.file[0] != '\0' || pad.name[0] != '\0' ||
            options != 0;
  }
  preferences.end();
  return found;
}

void loadPages() {
  // Leere Seiten am Ende fallen weg, leere dazwischen bleiben.
  int lastUsedPage = 0;
  while (addPage()) {
    if (loadLastPage()) lastUsedPage = pageCount - 1;
  }
  while (pageCount > lastUsedPage + 1) {
    --pageCount;
    free(pages[pageCount]);
    pages[pageCount] = nullptr;
  }
}

} // namespace

void initAudio() {
  // SD-CS liegt am Portexpander und ist seit dem Displaystart aktiv.
  SPI.setHwCs(false);
  SPI.begin(SD_SCK_PIN, SD_MISO_PIN, SD_MOSI_PIN, -1);
  sdReady = SD.begin(-1, SPI, 40000000, "/sd", MAX_OPEN_FILES);

  if (sdReady && !SD.exists(AUDIO_FOLDER)) {
    SD.mkdir(AUDIO_FOLDER);
  }

  loadPages();

  if (!mixer::begin()) Serial0.println("Audio: output initialization failed");

  Serial0.printf("Audio: SD %s, folder %s\n",
                 sdReady ? "ready" : "not found", AUDIO_FOLDER);
}

int getPageCount() {
  return pageCount;
}

bool addPage() {
  if (pageCount >= MAX_PAGES) return false;
  Pad* page = static_cast<Pad*>(ps_calloc(PADS_PER_PAGE, sizeof(Pad)));
  if (page == nullptr) return false;
  pages[pageCount++] = page;
  return true;
}

int getPadProgress(int padIndex, int steps) {
  return mixer::getProgress(padIndex, steps);
}

int32_t getPadRemainingMs(int padIndex) {
  return mixer::getRemainingMs(padIndex);
}

bool isPadPaused(int padIndex) {
  return mixer::isPaused(padIndex);
}

bool getPadAudioName(int padIndex, char* buffer, size_t bufferSize) {
  if (buffer == nullptr || bufferSize == 0) return false;
  buffer[0] = '\0';
  const Pad* pad = findPad(padIndex);
  if (pad == nullptr || pad->file[0] == '\0') return false;

  const char* fileName = strrchr(pad->file, '/');
  fileName = fileName == nullptr ? pad->file : fileName + 1;
  const int written = snprintf(buffer, bufferSize, "%s", fileName);
  return written >= 0 && static_cast<size_t>(written) < bufferSize;
}

bool getPadName(int padIndex, char* buffer, size_t bufferSize) {
  if (buffer == nullptr || bufferSize == 0) return false;
  buffer[0] = '\0';
  const Pad* pad = findPad(padIndex);
  if (pad == nullptr) return false;

  const char* name = pad->name;
  const int written =
      name[0] == '\0'
          ? snprintf(buffer, bufferSize, "PAD %02d", padIndex + 1)
          : snprintf(buffer, bufferSize, "%s", name);
  return written >= 0 && static_cast<size_t>(written) < bufferSize;
}

bool setPadName(int padIndex, const char* name) {
  const Pad* pad = findPad(padIndex);
  if (pad == nullptr || name == nullptr || strlen(name) >= sizeof(pad->name)) {
    return false;
  }
  // Der vorgegebene Name "PAD xx" wird nicht gespeichert, sonst wuerde er beim
  // Tauschen auf ein anderes Pad mitwandern.
  char defaultName[16];
  snprintf(defaultName, sizeof(defaultName), "PAD %02d", padIndex + 1);
  Pad next = *pad;
  strcpy(next.name, strcmp(name, defaultName) == 0 ? "" : name);
  return storePad(padIndex, next);
}

PadColor getPadColor(int padIndex) {
  const Pad* pad = findPad(padIndex);
  return pad == nullptr ? PadColor::Magenta : pad->color;
}

bool setPadColor(int padIndex, PadColor color) {
  const Pad* pad = findPad(padIndex);
  if (pad == nullptr || static_cast<size_t>(color) >= PAD_COLOR_COUNT) return false;
  Pad next = *pad;
  next.color = color;
  return storePad(padIndex, next);
}

PadMode getPadMode(int padIndex) {
  const Pad* pad = findPad(padIndex);
  return pad == nullptr ? PadMode::Stop : pad->mode;
}

bool setPadMode(int padIndex, PadMode mode) {
  const Pad* pad = findPad(padIndex);
  if (pad == nullptr || static_cast<int>(mode) >= PAD_MODE_COUNT) return false;
  Pad next = *pad;
  next.mode = mode;
  return storePad(padIndex, next);
}

int getPadFade(int padIndex) {
  const Pad* pad = findPad(padIndex);
  return pad == nullptr ? 0 : pad->fade;
}

bool setPadFade(int padIndex, int fade) {
  const Pad* pad = findPad(padIndex);
  if (pad == nullptr || fade < 0 || fade >= FADE_COUNT) return false;
  Pad next = *pad;
  next.fade = fade;
  return storePad(padIndex, next);
}

int getPadVolume(int padIndex) {
  const Pad* pad = findPad(padIndex);
  return pad == nullptr || pad->volume == 0 ? VOLUME_DEFAULT
                                            : pad->volume * VOLUME_STEP;
}

bool setPadVolume(int padIndex, int percent) {
  const Pad* pad = findPad(padIndex);
  if (pad == nullptr || percent < VOLUME_STEP || percent > VOLUME_MAX) return false;
  Pad next = *pad;
  next.volume = percent == VOLUME_DEFAULT ? 0 : percent / VOLUME_STEP;
  previewPadVolume(padIndex, percent);
  return storePad(padIndex, next);
}

void previewPadVolume(int padIndex, int percent) {
  mixer::setVolume(padIndex, volumeFactor(percent));
}

bool clearPad(int padIndex) {
  if (!storePad(padIndex, {})) return false;
  mixer::stop(padIndex, 0);
  return true;
}

bool isPadUsed(int padIndex) {
  const Pad* pad = findPad(padIndex);
  return pad != nullptr && (pad->file[0] != '\0' || pad->name[0] != '\0' ||
                            packOptions(*pad) != 0);
}

bool swapPads(int first, int second) {
  const Pad* firstPad = findPad(first);
  const Pad* secondPad = findPad(second);
  if (firstPad == nullptr || secondPad == nullptr) return false;
  if (first == second) return true;

  const Pad oldFirst = *firstPad;
  const Pad oldSecond = *secondPad;
  if (!storePad(first, oldSecond)) return false;
  if (!storePad(second, oldFirst)) {
    storePad(first, oldFirst);
    return false;
  }
  mixer::swapPads(first, second);
  return true;
}

bool copyPad(int source, int target) {
  const Pad* pad = findPad(source);
  if (pad == nullptr) return false;
  if (source == target) return true;
  if (!storePad(target, *pad)) return false;
  mixer::stop(target, 0);
  return true;
}

void fadeOutAll() {
  mixer::fadeOutAll(STOP_ALL_FADE_MS);
}

bool triggerPad(int padIndex) {
  const PadMode mode = getPadMode(padIndex);
  const uint32_t fadeMs = FADE_TIMES_MS[getPadFade(padIndex)];
  if (mode == PadMode::Pause && getPadProgress(padIndex, 1) >= 0) {
    mixer::setPaused(padIndex, !mixer::isPaused(padIndex));
    return true;
  }
  if (mode != PadMode::Restart && getPadProgress(padIndex, 1) >= 0) {
    mixer::stop(padIndex, fadeMs);
    return true;
  }
  if (!hasPadAudio(padIndex)) return false;
  mixer::play(padIndex, findPad(padIndex)->file, getPadTrim(padIndex),
              mode == PadMode::Loop, fadeMs, volumeFactor(getPadVolume(padIndex)));
  return true;
}

bool previewPad(int padIndex, PadTrim trim) {
  if (!isValidTrim(trim) || !hasPadAudio(padIndex)) return false;
  mixer::play(padIndex, findPad(padIndex)->file, trim, false, 0,
              volumeFactor(getPadVolume(padIndex)));
  return true;
}

uint32_t getPadDurationMs(int padIndex) {
  if (!hasPadAudio(padIndex)) return 0;

  AudioFile file;
  if (!file.open(findPad(padIndex)->file)) return 0;
  return static_cast<uint64_t>(file.frameCount()) * 1000 / file.sampleRate();
}

PadTrim getPadTrim(int padIndex) {
  const Pad* pad = findPad(padIndex);
  return pad == nullptr ? PadTrim{} : pad->trim;
}

bool setPadTrim(int padIndex, PadTrim trim) {
  const Pad* pad = findPad(padIndex);
  if (pad == nullptr || !isValidTrim(trim)) return false;
  Pad next = *pad;
  next.trim = trim;
  return storePad(padIndex, next);
}

bool assignPad(int padIndex, const char* fileName) {
  const Pad* pad = findPad(padIndex);
  if (pad == nullptr || fileName == nullptr ||
      fileName[0] == '\0' || !isAudioFileName(fileName)) {
    return false;
  }

  char path[128];
  snprintf(path, sizeof(path), "%s/%s", AUDIO_FOLDER, fileName);
  if (!sdReady || !SD.exists(path)) return false;

  Pad next = *pad;
  // Der Ausschnitt gilt nur fuer die Datei, fuer die er festgelegt wurde.
  if (strcmp(path, next.file) != 0) next.trim = {};
  strcpy(next.file, path);
  return storePad(padIndex, next);
}

bool isStorageReady() {
  return sdReady;
}

void stopAll() {
  mixer::stopAll();
}

std::string listAudioFiles() {
  std::string names;
  if (!sdReady) return names;

  File folder = SD.open(AUDIO_FOLDER);
  if (!folder) return names;

  while (true) {
    File file = folder.openNextFile();
    if (!file) break;
    if (!file.isDirectory()) {
      const char* name = file.name();
      const char* slash = strrchr(name, '/');
      if (slash != nullptr) name = slash + 1;
      // macOS legt zu jeder Datei eine Begleitdatei "._name" an.
      if (name[0] != '.' && isAudioFileName(name)) {
        if (!names.empty()) names += '\n';
        names += name;
      }
    }
    file.close();
  }
  folder.close();
  return names;
}

} // namespace audio