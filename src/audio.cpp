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

// Alle Stimmen des Mischers samt Reserve, dazu Zugriffe der Oberflaeche.
constexpr uint8_t MAX_OPEN_FILES = 10;

struct Pad {
  char file[128];
  char name[PAD_NAME_BUFFER_SIZE];
  PadColor color;
  PadMode mode;
  uint8_t fade;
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

// Ohne Ausschnitt wird kein Eintrag gespeichert.
bool storeTrim(int padIndex, PadTrim trim) {
  Pad* pad = findPad(padIndex);
  if (pad == nullptr || !openStorage()) return false;
  const PadKey key("trim", padIndex);
  const bool saved =
      trim.startMs == 0 && trim.endMs == 0
          ? !preferences.isKey(key) || preferences.remove(key)
          : preferences.putBytes(key, &trim, sizeof(trim)) == sizeof(trim);
  preferences.end();
  if (saved) pad->trim = trim;
  return saved;
}

// Farbe, Modus und Blende teilen sich ein Byte: Bit 0-2, 3-4 und 5-6. Unter dem
// Schluessel "color" gespeicherte aeltere Werte enthalten nur die Farbe und
// bleiben dadurch gueltig.
bool storeOptions(int padIndex, PadColor color, PadMode mode, int fade) {
  Pad* pad = findPad(padIndex);
  if (pad == nullptr || !openStorage()) return false;
  const uint8_t packed = static_cast<uint8_t>(color) |
                         static_cast<uint8_t>(mode) << 3 | fade << 5;
  const size_t written = preferences.putUChar(PadKey("color", padIndex), packed);
  preferences.end();
  if (written == 0) return false;

  pad->color = color;
  pad->mode = mode;
  pad->fade = fade;
  return true;
}

void loadOptions(Pad& pad, uint8_t packed) {
  const int color = packed & 7;
  const int mode = (packed >> 3) & 3;
  const int fade = (packed >> 5) & 3;
  if (color < static_cast<int>(PAD_COLOR_COUNT)) pad.color = static_cast<PadColor>(color);
  if (mode < PAD_MODE_COUNT) pad.mode = static_cast<PadMode>(mode);
  if (fade < FADE_COUNT) pad.fade = fade;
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
    const PadKey colorKey("color", i);
    const PadKey trimKey("trim", i);

    String stored = preferences.getString(fileKey, "");
    if (stored.length() < sizeof(pad.file)) {
      stored.toCharArray(pad.file, sizeof(pad.file));
    }
    stored = preferences.getString(nameKey, "");
    if (stored.length() < sizeof(pad.name)) {
      stored.toCharArray(pad.name, sizeof(pad.name));
    }
    const uint8_t options = preferences.getUChar(colorKey, 0);
    loadOptions(pad, options);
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
  Pad* pad = findPad(padIndex);
  if (pad == nullptr || name == nullptr || strlen(name) >= sizeof(pad->name) ||
      !openStorage()) {
    return false;
  }

  const PadKey key("name", padIndex);
  // putString liefert auch bei erfolgreich gespeichertem leerem Text 0. Ein
  // leerer Name loescht daher den Eintrag; das Pad zeigt wieder "PAD xx".
  const bool saved = name[0] == '\0'
                         ? !preferences.isKey(key) || preferences.remove(key)
                         : preferences.putString(key, name) > 0;
  preferences.end();
  if (!saved) return false;

  strcpy(pad->name, name);
  return true;
}

PadColor getPadColor(int padIndex) {
  const Pad* pad = findPad(padIndex);
  return pad == nullptr ? PadColor::Magenta : pad->color;
}

bool setPadColor(int padIndex, PadColor color) {
  return static_cast<size_t>(color) < PAD_COLOR_COUNT &&
         storeOptions(padIndex, color, getPadMode(padIndex), getPadFade(padIndex));
}

PadMode getPadMode(int padIndex) {
  const Pad* pad = findPad(padIndex);
  return pad == nullptr ? PadMode::Stop : pad->mode;
}

bool setPadMode(int padIndex, PadMode mode) {
  return static_cast<int>(mode) < PAD_MODE_COUNT &&
         storeOptions(padIndex, getPadColor(padIndex), mode, getPadFade(padIndex));
}

int getPadFade(int padIndex) {
  const Pad* pad = findPad(padIndex);
  return pad == nullptr ? 0 : pad->fade;
}

bool setPadFade(int padIndex, int fade) {
  return fade >= 0 && fade < FADE_COUNT &&
         storeOptions(padIndex, getPadColor(padIndex), getPadMode(padIndex), fade);
}

bool clearPad(int padIndex) {
  Pad* pad = findPad(padIndex);
  if (pad == nullptr || !openStorage()) return false;
  bool cleared = true;
  for (const char* prefix : {"pad", "name", "color", "trim"}) {
    const PadKey key(prefix, padIndex);
    if (preferences.isKey(key) && !preferences.remove(key)) cleared = false;
  }
  preferences.end();
  if (!cleared) return false;

  mixer::stop(padIndex, 0);
  *pad = {};
  return true;
}

bool triggerPad(int padIndex) {
  const PadMode mode = getPadMode(padIndex);
  const uint32_t fadeMs = FADE_TIMES_MS[getPadFade(padIndex)];
  if (mode != PadMode::Restart && getPadProgress(padIndex, 1) >= 0) {
    mixer::stop(padIndex, fadeMs);
    return true;
  }
  if (!hasPadAudio(padIndex)) return false;
  mixer::play(padIndex, findPad(padIndex)->file, getPadTrim(padIndex),
              mode == PadMode::Loop, fadeMs);
  return true;
}

bool previewPad(int padIndex, PadTrim trim) {
  if (!isValidTrim(trim) || !hasPadAudio(padIndex)) return false;
  mixer::play(padIndex, findPad(padIndex)->file, trim, false, 0);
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
  return isValidTrim(trim) && storeTrim(padIndex, trim);
}

bool assignPad(int padIndex, const char* fileName) {
  Pad* pad = findPad(padIndex);
  if (pad == nullptr || fileName == nullptr ||
      fileName[0] == '\0' || !isAudioFileName(fileName)) {
    return false;
  }

  char path[128];
  snprintf(path, sizeof(path), "%s/%s", AUDIO_FOLDER, fileName);
  if (!sdReady || !SD.exists(path)) return false;

  // Zuerst zuruecksetzen, damit der alte Ausschnitt nie fuer die neue Datei gilt.
  if (strcmp(path, pad->file) != 0 && !storeTrim(padIndex, {})) {
    return false;
  }

  if (!openStorage()) return false;
  const size_t written = preferences.putString(PadKey("pad", padIndex), path);
  preferences.end();
  if (written == 0) return false;

  strcpy(pad->file, path);
  return true;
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