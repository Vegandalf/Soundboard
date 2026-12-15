#pragma once

namespace audio {
constexpr int PAD_COUNT = 16;
constexpr char AUDIO_FOLDER[] = "/soundboard";

void initAudio();
void update();
bool isReady();
bool hasPadAudio(int padIndex);
bool triggerPad(int padIndex);
bool assignPad(int padIndex, const char* fileName);
int listAudioFiles(char* buffer, int bufferSize);
}