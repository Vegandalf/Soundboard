#pragma once

#include <stddef.h>
#include <stdint.h>

namespace audio {
constexpr int PAD_COUNT = 16;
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

void initAudio();
void update();
bool isReady();
bool hasPadAudio(int padIndex);
bool triggerPad(int padIndex);
bool assignPad(int padIndex, const char* fileName);
bool getPadAudioName(int padIndex, char* buffer, size_t bufferSize);
bool getPadName(int padIndex, char* buffer, size_t bufferSize);
bool setPadName(int padIndex, const char* name);
PadColor getPadColor(int padIndex);
bool setPadColor(int padIndex, PadColor color);
int listAudioFiles(char* buffer, int bufferSize);
}