#include <cstring>
#include <cstdio>

#include <emscripten.h>

#include "audio.h"
#include "audio_stub.h"

namespace {

char availableFiles[1024] = {};
char assignedFiles[audio::PAD_COUNT][128] = {};
char assignedNames[audio::PAD_COUNT][audio::PAD_NAME_BUFFER_SIZE] = {};
audio::PadColor assignedColors[audio::PAD_COUNT] = {};

EM_JS(void, playBrowserAudio, (const char* fileName), {
  const name = UTF8ToString(fileName);
  const file = window.soundboardAudioFiles?.get(name);
  if (!file) return;

  const url = URL.createObjectURL(file);
  const player = new Audio(url);
  player.addEventListener("ended", () => URL.revokeObjectURL(url), { once: true });
  player.play().catch(() => URL.revokeObjectURL(url));
});

}

namespace simulator {

void setAudioFiles(const char* fileNames) {
  std::strncpy(availableFiles, fileNames, sizeof(availableFiles) - 1);
  availableFiles[sizeof(availableFiles) - 1] = '\0';
}

}

namespace audio {

void initAudio() {}
void update() {}
bool isReady() { return true; }

bool hasPadAudio(int padIndex) {
  return padIndex >= 0 && padIndex < PAD_COUNT &&
         assignedFiles[padIndex][0] != '\0';
}

bool triggerPad(int padIndex) {
  if (!hasPadAudio(padIndex)) return false;
  playBrowserAudio(assignedFiles[padIndex]);
  return true;
}

bool assignPad(int padIndex, const char* fileName) {
  if (padIndex < 0 || padIndex >= PAD_COUNT || fileName == nullptr ||
      fileName[0] == '\0') {
    return false;
  }

  const char* current = availableFiles;
  const size_t requestedLength = std::strlen(fileName);
  while (*current != '\0') {
    const char* lineEnd = std::strchr(current, '\n');
    const size_t lineLength = lineEnd == nullptr
                                  ? std::strlen(current)
                                  : static_cast<size_t>(lineEnd - current);
    if (lineLength == requestedLength &&
        std::strncmp(current, fileName, lineLength) == 0) {
      std::strncpy(assignedFiles[padIndex], fileName,
                   sizeof(assignedFiles[padIndex]) - 1);
      assignedFiles[padIndex][sizeof(assignedFiles[padIndex]) - 1] = '\0';
      return true;
    }
    if (lineEnd == nullptr) break;
    current = lineEnd + 1;
  }
  return false;
}

bool getPadAudioName(int padIndex, char* buffer, size_t bufferSize) {
  if (buffer == nullptr || bufferSize == 0) return false;
  buffer[0] = '\0';
  if (padIndex < 0 || padIndex >= PAD_COUNT ||
      assignedFiles[padIndex][0] == '\0') {
    return false;
  }

  std::strncpy(buffer, assignedFiles[padIndex], bufferSize - 1);
  buffer[bufferSize - 1] = '\0';
  return true;
}

bool getPadName(int padIndex, char* buffer, size_t bufferSize) {
  if (buffer == nullptr || bufferSize == 0) return false;
  buffer[0] = '\0';
  if (padIndex < 0 || padIndex >= PAD_COUNT) return false;

  if (assignedNames[padIndex][0] != '\0') {
    std::strncpy(buffer, assignedNames[padIndex], bufferSize - 1);
    buffer[bufferSize - 1] = '\0';
    return true;
  }

  std::snprintf(buffer, bufferSize, "PAD %02d", padIndex + 1);
  return true;
}

bool setPadName(int padIndex, const char* name) {
  if (padIndex < 0 || padIndex >= PAD_COUNT || name == nullptr ||
      std::strlen(name) >= sizeof(assignedNames[padIndex])) {
    return false;
  }

  std::strncpy(
      assignedNames[padIndex], name, sizeof(assignedNames[padIndex]) - 1);
  assignedNames[padIndex][sizeof(assignedNames[padIndex]) - 1] = '\0';
  return true;
}

PadColor getPadColor(int padIndex) {
  if (padIndex < 0 || padIndex >= PAD_COUNT) return PadColor::Magenta;
  return assignedColors[padIndex];
}

bool setPadColor(int padIndex, PadColor color) {
  if (padIndex < 0 || padIndex >= PAD_COUNT ||
      static_cast<size_t>(color) >= PAD_COLOR_COUNT) {
    return false;
  }

  assignedColors[padIndex] = color;
  return true;
}

int listAudioFiles(char* buffer, int bufferSize) {
  if (buffer == nullptr || bufferSize <= 0) return 0;
  std::strncpy(buffer, availableFiles, static_cast<size_t>(bufferSize) - 1);
  buffer[bufferSize - 1] = '\0';
  if (buffer[0] == '\0') return 0;

  int count = 1;
  for (const char* current = buffer; *current != '\0'; ++current) {
    if (*current == '\n') ++count;
  }
  return count;
}

}

extern "C" {

EMSCRIPTEN_KEEPALIVE void simulator_set_audio_files(const char* fileNames) {
  simulator::setAudioFiles(fileNames);
}

}
