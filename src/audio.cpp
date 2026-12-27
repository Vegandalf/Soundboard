#include <Arduino.h>
#include <SPI.h>
#include <SD.h>
#include <Preferences.h>
#include <ESP_I2S.h>
#include <esp_heap_caps.h>
#include <atomic>

#include "board_pins.h"
#include "audio.h"
#include "audio_file.h"

namespace audio {

namespace {

I2SClass i2s(I2S_NUM_0);
Preferences preferences;
bool sdReady = false;

struct Pad {
  char file[128];
  char name[PAD_NAME_BUFFER_SIZE];
  PadColor color;
  PadTrim trim;
};

// Jede Seite belegt gut 4 KB und liegt im reichlich vorhandenen PSRAM.
Pad* pages[MAX_PAGES] = {};
int pageCount = 0;

// Auftrag an den Audio-Task. Der Pfad wird kopiert, damit der Task nicht auf
// die Pads zugreift, waehrend die GUI eine Zuordnung aendert.
struct PlayRequest {
  int padIndex;  // -1 stoppt nur die laufende Wiedergabe.
  char path[128];
  PadTrim trim;
};

// Der DMA-Puffer von ESP_I2S fasst 6 Deskriptoren mit je 240 Frames.
constexpr size_t I2S_DMA_FRAMES = 6 * 240;
constexpr uint32_t AUDIO_TASK_STACK_SIZE = 10240;
constexpr UBaseType_t AUDIO_TASK_PRIORITY = 5;
// Die Arduino-Schleife mit der GUI laeuft auf Kern 1.
constexpr BaseType_t AUDIO_TASK_CORE = 0;

QueueHandle_t playQueue = nullptr;
std::atomic<int> playingPad{-1};
// Fuer die Fortschrittsanzeige; geschrieben nur vom Audio-Task.
std::atomic<uint32_t> playedFrames{0};
std::atomic<uint32_t> totalFrames{0};

// Ab hier: Zustand, den nach dem Start nur noch der Audio-Task verwendet.
AudioFile activeFile;
size_t remainingFrames = 0;
size_t remainingSilence = 0;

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
    const uint8_t color = preferences.getUChar(colorKey, 0);
    if (color < PAD_COLOR_COUNT) pad.color = static_cast<PadColor>(color);
    PadTrim trim = {};
    if (preferences.isKey(trimKey) &&
        preferences.getBytes(trimKey, &trim, sizeof(trim)) == sizeof(trim) &&
        isValidTrim(trim)) {
      pad.trim = trim;
    }
    found = found || pad.file[0] != '\0' || pad.name[0] != '\0' ||
            pad.color != PadColor::Magenta;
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

void stopPlayback() {
  activeFile.close();
  remainingFrames = 0;
  remainingSilence = 0;
  i2s.end();
  playingPad = -1;
}

void startPlayback(const PlayRequest& request) {
  stopPlayback();
  if (request.padIndex < 0) return;

  if (!activeFile.open(request.path)) {
    Serial0.printf("Audio: unable to play %s\n", request.path);
    return;
  }

  const uint32_t sampleRate = activeFile.sampleRate();
  const uint16_t channels = activeFile.channels();
  const uint64_t frameCount = activeFile.frameCount();
  const auto toFrame = [&](uint32_t ms) {
    return min(static_cast<uint64_t>(ms) * sampleRate / 1000, frameCount);
  };
  uint64_t start = toFrame(request.trim.startMs);
  // Ohne festgelegtes Ende wird gelesen, bis die Datei wirklich zu Ende ist.
  uint64_t end = request.trim.endMs == 0 ? UINT32_MAX : toFrame(request.trim.endMs);
  // Passt der Ausschnitt nicht mehr, weil die Datei auf der Karte durch eine
  // kuerzere ersetzt wurde, wird sie ganz abgespielt.
  if (start >= min(end, frameCount)) {
    start = 0;
    end = UINT32_MAX;
  }
  if (!activeFile.seek(start)) {
    Serial0.printf("Audio: seek failed in %s\n", request.path);
    stopPlayback();
    return;
  }

  i2s.setPins(I2S_BCK_PIN, I2S_LCK_PIN, I2S_DIN_PIN);
  if (!i2s.begin(
          I2S_MODE_STD,
          sampleRate,
          I2S_DATA_BIT_WIDTH_16BIT,
          channels == 2 ? I2S_SLOT_MODE_STEREO : I2S_SLOT_MODE_MONO)) {
    Serial0.println("Audio: I2S initialization failed");
    stopPlayback();
    return;
  }

  remainingFrames = end - start;
  playedFrames = 0;
  totalFrames = min(end, frameCount) - start;
  // Stille in Groesse des DMA-Puffers schiebt am Ende die letzten Samples
  // hinaus, bevor I2S beendet wird.
  remainingSilence = I2S_DMA_FRAMES;
  playingPad = request.padIndex;
  Serial0.printf("Audio: playing %s at %lu Hz\n",
                 request.path, static_cast<unsigned long>(sampleRate));
}

// Gibt den naechsten Block aus. i2s.write blockiert, bis Platz im DMA-Puffer
// ist, und gibt damit den Takt vor.
void streamNextBlock() {
  static int16_t buffer[2048];
  const size_t frameBytes = activeFile.channels() * sizeof(int16_t);
  const size_t bufferFrames = sizeof(buffer) / frameBytes;
  size_t frames = 0;

  if (remainingFrames > 0) {
    frames = activeFile.read(buffer, min(remainingFrames, bufferFrames));
    remainingFrames = frames == 0 ? 0 : remainingFrames - frames;
    if (frames == 0) return;
    playedFrames += frames;
  } else if (remainingSilence > 0) {
    frames = min(remainingSilence, bufferFrames);
    memset(buffer, 0, frames * frameBytes);
    remainingSilence -= frames;
  } else {
    stopPlayback();
    return;
  }

  if (i2s.write(reinterpret_cast<uint8_t*>(buffer), frames * frameBytes) == 0) {
    Serial0.println("Audio: I2S write failed");
    stopPlayback();
  }
}

// Eigener Task, damit lange Zeichenvorgaenge der GUI den Ton nicht unterbrechen.
void audioTask(void*) {
  PlayRequest request;
  while (true) {
    // Ohne laufenden Sound schlaeft der Task bis zum naechsten Auftrag.
    const TickType_t waitTime = playingPad < 0 ? portMAX_DELAY : 0;
    if (xQueueReceive(playQueue, &request, waitTime) == pdTRUE) {
      startPlayback(request);
    }
    if (playingPad >= 0) streamNextBlock();
  }
}

} // namespace

void initAudio() {
  // Bloecke bis 10 KB zuerst im internen RAM anlegen (Standard: 4 KB). Dort
  // arbeitet der MP3-Decoder schneller als im PSRAM; ist er voll, wird weiterhin
  // auf den PSRAM ausgewichen.
  heap_caps_malloc_extmem_enable(10 * 1024);

  // SD-CS liegt am Portexpander und ist seit dem Displaystart aktiv.
  SPI.setHwCs(false);
  SPI.begin(SD_SCK_PIN, SD_MISO_PIN, SD_MOSI_PIN, -1);
  sdReady = SD.begin(-1, SPI, 40000000);

  if (sdReady && !SD.exists(AUDIO_FOLDER)) {
    SD.mkdir(AUDIO_FOLDER);
  }

  loadPages();

  playQueue = xQueueCreate(1, sizeof(PlayRequest));
  if (playQueue == nullptr ||
      xTaskCreatePinnedToCore(audioTask, "audio", AUDIO_TASK_STACK_SIZE, nullptr,
                              AUDIO_TASK_PRIORITY, nullptr,
                              AUDIO_TASK_CORE) != pdPASS) {
    Serial0.println("Audio: task creation failed");
  }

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

int getPlayingPad() {
  return playingPad;
}

int getPlayingProgress(int steps) {
  const uint64_t total = totalFrames;
  if (total == 0) return 0;
  // Die Gesamtlaenge ist bei manchen MP3s nur geschaetzt.
  const uint64_t played = min<uint64_t>(playedFrames, total);
  return static_cast<int>(played * steps / total);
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
  Pad* pad = findPad(padIndex);
  if (pad == nullptr || static_cast<size_t>(color) >= PAD_COLOR_COUNT ||
      !openStorage()) {
    return false;
  }

  const size_t written =
      preferences.putUChar(
          PadKey("color", padIndex), static_cast<uint8_t>(color));
  preferences.end();
  if (written == 0) return false;

  pad->color = color;
  return true;
}

bool triggerPad(int padIndex) {
  if (padIndex >= 0 && playingPad == padIndex) {
    PlayRequest request = {};
    request.padIndex = -1;
    return xQueueOverwrite(playQueue, &request) == pdTRUE;
  }
  return previewPad(padIndex, getPadTrim(padIndex));
}

bool previewPad(int padIndex, PadTrim trim) {
  if (playQueue == nullptr || !isValidTrim(trim) || !hasPadAudio(padIndex)) {
    return false;
  }

  PlayRequest request = {};
  request.padIndex = padIndex;
  request.trim = trim;
  strncpy(request.path, findPad(padIndex)->file, sizeof(request.path) - 1);
  // Ein noch nicht begonnener aelterer Auftrag wird ersetzt.
  return xQueueOverwrite(playQueue, &request) == pdTRUE;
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
      if (isAudioFileName(name)) {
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