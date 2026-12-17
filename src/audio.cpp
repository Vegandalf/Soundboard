#include <Arduino.h>
#include <SPI.h>
#include <SD.h>
#include <Preferences.h>
#include <ESP_I2S.h>
#include <esp_io_expander.hpp>

#include "board_pins.h"
#include "audio.h"

namespace audio {

namespace {

esp_expander::CH422G* expander = nullptr;
I2SClass i2s(I2S_NUM_0);
Preferences preferences;
bool sdReady = false;
bool i2sReady = false;
char padFiles[PAD_COUNT][128] = {};
char padNames[PAD_COUNT][PAD_NAME_BUFFER_SIZE] = {};
audio::PadColor padColors[PAD_COUNT] = {};
File activeFile;
size_t remainingBytes = 0;
uint32_t activeSampleRate = 0;

uint32_t readLittleEndian32(File& file) {
  uint32_t value = 0;
  value |= static_cast<uint32_t>(file.read());
  value |= static_cast<uint32_t>(file.read()) << 8;
  value |= static_cast<uint32_t>(file.read()) << 16;
  value |= static_cast<uint32_t>(file.read()) << 24;
  return value;
}

uint16_t readLittleEndian16(File& file) {
  uint16_t value = 0;
  value |= static_cast<uint16_t>(file.read());
  value |= static_cast<uint16_t>(file.read()) << 8;
  return value;
}

bool startsWith(const char* value, const char* prefix) {
  while (*prefix != '\0') {
    if (*value++ != *prefix++) return false;
  }
  return true;
}

bool isWavFileName(const char* name) {
  const int length = strlen(name);
  return length >= 4 &&
         name[length - 4] == '.' &&
         (name[length - 3] == 'w' || name[length - 3] == 'W') &&
         (name[length - 2] == 'a' || name[length - 2] == 'A') &&
         (name[length - 1] == 'v' || name[length - 1] == 'V');
}

void loadPadAssignments() {
  preferences.begin("soundboard", false);
  for (int i = 0; i < PAD_COUNT; ++i) {
    char key[8];
    snprintf(key, sizeof(key), "pad%d", i);
    String stored = preferences.getString(key, "");
    if (stored.length() > 0 && stored.length() < sizeof(padFiles[i])) {
      stored.toCharArray(padFiles[i], sizeof(padFiles[i]));
    }

    snprintf(key, sizeof(key), "name%d", i);
    stored = preferences.getString(key, "");
    if (stored.length() < sizeof(padNames[i])) {
      stored.toCharArray(padNames[i], sizeof(padNames[i]));
    }

    snprintf(key, sizeof(key), "color%d", i);
    const uint8_t storedColor = preferences.getUChar(key, 0);
    if (storedColor < audio::PAD_COLOR_COUNT) {
      padColors[i] = static_cast<audio::PadColor>(storedColor);
    }
  }
  preferences.end();
}

bool openWav(const char* path, uint32_t& sampleRate, size_t& dataOffset,
             size_t& dataSize, uint16_t& channels, uint16_t& bitsPerSample) {
  if (!sdReady) return false;

  activeFile = SD.open(path);
  if (!activeFile) return false;

  char riffHeader[12] = {};
  if (activeFile.read(reinterpret_cast<uint8_t*>(riffHeader), sizeof(riffHeader)) != sizeof(riffHeader)) {
    activeFile.close();
    return false;
  }
  if (!startsWith(riffHeader, "RIFF") || !startsWith(riffHeader + 8, "WAVE")) {
    activeFile.close();
    return false;
  }

  bool foundFormat = false;
  bool foundData = false;
  channels = 0;
  bitsPerSample = 0;
  sampleRate = 0;
  dataOffset = 0;
  dataSize = 0;

  while (activeFile.available()) {
    char chunkId[4] = {};
    if (activeFile.read(reinterpret_cast<uint8_t*>(chunkId), 4) != 4) break;
    uint32_t chunkSize = readLittleEndian32(activeFile);

    if (startsWith(chunkId, "fmt ")) {
      uint16_t audioFormat = readLittleEndian16(activeFile);
      channels = readLittleEndian16(activeFile);
      sampleRate = readLittleEndian32(activeFile);
      activeFile.seek(activeFile.position() + 6);
      bitsPerSample = readLittleEndian16(activeFile);
      foundFormat = audioFormat == 1;
      if (chunkSize > 16) activeFile.seek(activeFile.position() + chunkSize - 16);
    } else if (startsWith(chunkId, "data")) {
      dataOffset = activeFile.position();
      dataSize = chunkSize;
      foundData = true;
      break;
    } else {
      activeFile.seek(activeFile.position() + chunkSize);
    }
  }

  if (!foundFormat || !foundData || channels == 0 || channels > 2 ||
      bitsPerSample != 16 || sampleRate == 0) {
    activeFile.close();
    return false;
  }

  activeFile.seek(dataOffset);
  return true;
}

void stopActivePlayback() {
  if (activeFile) activeFile.close();
  remainingBytes = 0;
  if (i2sReady) i2s.end();
  i2sReady = false;
}

} // namespace

void initAudio() {
  expander = new esp_expander::CH422G(
      TOUCH_SCL_PIN, TOUCH_SDA_PIN, ESP_IO_EXPANDER_I2C_CH422G_ADDRESS);
  const bool expanderReady =
      expander->configHostSkipInit(true) &&
      expander->init() &&
      expander->begin() &&
      expander->enableAllIO_Output();
  if (!expanderReady) {
    Serial0.println("Audio: CH422G initialization failed");
  } else if (!expander->digitalWrite(SD_CS_EXPANDER_PIN, LOW) ||
             !expander->digitalWrite(USB_CAN_EXPANDER_PIN, LOW)) {
    Serial0.println("Audio: CH422G output configuration failed");
  }

  SPI.setHwCs(false);
  SPI.begin(SD_SCK_PIN, SD_MISO_PIN, SD_MOSI_PIN, -1);
  sdReady = SD.begin(-1, SPI, 40000000);

  if (sdReady && !SD.exists(AUDIO_FOLDER)) {
    SD.mkdir(AUDIO_FOLDER);
  }

  loadPadAssignments();
  Serial0.printf("Audio: SD %s, folder %s\n",
                 sdReady ? "ready" : "not found", AUDIO_FOLDER);
}

void update() {
  if (!sdReady || remainingBytes == 0 || !activeFile) return;

  uint8_t buffer[4096];
  size_t bytesToRead = remainingBytes < sizeof(buffer)
                           ? remainingBytes
                           : sizeof(buffer);
  if (bytesToRead & 1) --bytesToRead;
  if (bytesToRead == 0) {
    stopActivePlayback();
    return;
  }

  size_t bytesRead = activeFile.read(buffer, bytesToRead);
  if (bytesRead == 0) {
    stopActivePlayback();
    return;
  }

  i2s.write(buffer, bytesRead);
  remainingBytes -= bytesRead;
  if (remainingBytes == 0) stopActivePlayback();
}

bool isReady() {
  return sdReady;
}

bool hasPadAudio(int padIndex) {
  if (padIndex < 0 || padIndex >= PAD_COUNT) return false;
  if (padFiles[padIndex][0] == '\0') return false;
  return sdReady && SD.exists(padFiles[padIndex]);
}

bool getPadAudioName(int padIndex, char* buffer, size_t bufferSize) {
  if (buffer == nullptr || bufferSize == 0) return false;
  buffer[0] = '\0';
  if (padIndex < 0 || padIndex >= PAD_COUNT ||
      padFiles[padIndex][0] == '\0') {
    return false;
  }

  const char* fileName = strrchr(padFiles[padIndex], '/');
  fileName = fileName == nullptr ? padFiles[padIndex] : fileName + 1;
  const int written = snprintf(buffer, bufferSize, "%s", fileName);
  return written >= 0 && static_cast<size_t>(written) < bufferSize;
}

bool getPadName(int padIndex, char* buffer, size_t bufferSize) {
  if (buffer == nullptr || bufferSize == 0) return false;
  buffer[0] = '\0';
  if (padIndex < 0 || padIndex >= PAD_COUNT) return false;

  const char* name = padNames[padIndex];
  if (name[0] == '\0') {
    char defaultName[16];
    snprintf(defaultName, sizeof(defaultName), "PAD %02d", padIndex + 1);
    name = defaultName;
    const int written = snprintf(buffer, bufferSize, "%s", name);
    return written >= 0 && static_cast<size_t>(written) < bufferSize;
  }

  const int written = snprintf(buffer, bufferSize, "%s", name);
  return written >= 0 && static_cast<size_t>(written) < bufferSize;
}

bool setPadName(int padIndex, const char* name) {
  if (padIndex < 0 || padIndex >= PAD_COUNT || name == nullptr ||
      strlen(name) >= sizeof(padNames[padIndex])) {
    return false;
  }

  if (!preferences.begin("soundboard", false)) return false;
  char key[8];
  snprintf(key, sizeof(key), "name%d", padIndex);
  const size_t written = preferences.putString(key, name);
  preferences.end();
  if (written == 0) return false;

  strncpy(padNames[padIndex], name, sizeof(padNames[padIndex]) - 1);
  padNames[padIndex][sizeof(padNames[padIndex]) - 1] = '\0';
  return true;
}

audio::PadColor getPadColor(int padIndex) {
  if (padIndex < 0 || padIndex >= PAD_COUNT) return audio::PadColor::Magenta;
  return padColors[padIndex];
}

bool setPadColor(int padIndex, audio::PadColor color) {
  if (padIndex < 0 || padIndex >= PAD_COUNT ||
      static_cast<size_t>(color) >= audio::PAD_COLOR_COUNT) {
    return false;
  }

  if (!preferences.begin("soundboard", false)) return false;
  char key[8];
  snprintf(key, sizeof(key), "color%d", padIndex);
  const size_t written =
      preferences.putUChar(key, static_cast<uint8_t>(color));
  preferences.end();
  if (written == 0) return false;

  padColors[padIndex] = color;
  return true;
}

bool triggerPad(int padIndex) {
  if (!hasPadAudio(padIndex)) return false;

  stopActivePlayback();

  uint32_t sampleRate = 0;
  size_t dataOffset = 0;
  size_t dataSize = 0;
  uint16_t channels = 0;
  uint16_t bitsPerSample = 0;
  if (!openWav(padFiles[padIndex], sampleRate, dataOffset, dataSize,
               channels, bitsPerSample)) {
    Serial0.printf("Audio: unable to play %s\n", padFiles[padIndex]);
    return false;
  }

  i2s.setPins(I2S_BCK_PIN, I2S_LCK_PIN, I2S_DIN_PIN);
  i2sReady = i2s.begin(
      I2S_MODE_STD,
      sampleRate,
      I2S_DATA_BIT_WIDTH_16BIT,
      channels == 2 ? I2S_SLOT_MODE_STEREO : I2S_SLOT_MODE_MONO);
  if (!i2sReady) {
    Serial0.println("Audio: I2S initialization failed");
    activeFile.close();
    return false;
  }

  activeSampleRate = sampleRate;
  remainingBytes = dataSize;
  Serial0.printf("Audio: playing %s at %lu Hz\n",
                 padFiles[padIndex], static_cast<unsigned long>(sampleRate));
  return true;
}

bool assignPad(int padIndex, const char* fileName) {
  if (padIndex < 0 || padIndex >= PAD_COUNT || fileName == nullptr ||
      fileName[0] == '\0' || !isWavFileName(fileName)) {
    return false;
  }

  char path[128];
  snprintf(path, sizeof(path), "%s/%s", AUDIO_FOLDER, fileName);
  if (!sdReady || !SD.exists(path)) return false;

  strncpy(padFiles[padIndex], path, sizeof(padFiles[padIndex]) - 1);
  padFiles[padIndex][sizeof(padFiles[padIndex]) - 1] = '\0';

  preferences.begin("soundboard", false);
  char key[8];
  snprintf(key, sizeof(key), "pad%d", padIndex);
  preferences.putString(key, padFiles[padIndex]);
  preferences.end();
  return true;
}

int listAudioFiles(char* buffer, int bufferSize) {
  if (buffer == nullptr || bufferSize < 2) return 0;
  buffer[0] = '\0';
  if (!sdReady) return 0;

  File folder = SD.open(AUDIO_FOLDER);
  if (!folder) return 0;

  int count = 0;
  int used = 0;
  while (true) {
    File file = folder.openNextFile();
    if (!file) break;
    if (!file.isDirectory()) {
      const char* name = file.name();
      const char* slash = strrchr(name, '/');
      if (slash != nullptr) name = slash + 1;
      if (isWavFileName(name)) {
        int nameLength = strlen(name);
        if (used + nameLength + 1 < bufferSize) {
          if (used > 0) buffer[used++] = '\n';
          memcpy(buffer + used, name, nameLength);
          used += nameLength;
          buffer[used] = '\0';
          ++count;
        }
      }
    }
    file.close();
  }
  folder.close();
  return count;
}

} // namespace audio