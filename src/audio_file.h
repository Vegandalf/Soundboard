#pragma once

#include <Arduino.h>
#include <SD.h>
#include <memory>

namespace audio {

// Prueft nur die Dateiendung (.wav oder .mp3).
bool isAudioFileName(const char* name);

// Einheitlicher Lesezugriff auf WAV- und MP3-Dateien. Geliefert werden immer
// 16-Bit-Samples; ein Frame besteht aus einem Sample je Kanal.
class AudioFile {
 public:
  AudioFile();
  ~AudioFile();
  AudioFile(const AudioFile&) = delete;
  AudioFile& operator=(const AudioFile&) = delete;

  bool open(const char* path);
  void close();
  // Springt zu einem Frame. In MP3s mit variabler Bitrate kann das dauern;
  // advanceSeek erledigt es in kleinen Schritten und liefert true, sobald gelesen
  // werden kann. Ohne diese Aufrufe holt read den Rest auf einmal nach.
  void seek(uint32_t frame);
  bool advanceSeek();
  // Liefert die Zahl gelesener Frames; 0 am Ende oder bei einem Fehler.
  size_t read(int16_t* samples, size_t maxFrames);

  uint32_t sampleRate() const { return sampleRate_; }
  uint16_t channels() const { return channels_; }
  // Bei MP3 mit konstanter Bitrate ohne Info-Block aus der Groesse berechnet.
  uint32_t frameCount() const { return frameCount_; }

 private:
  struct Mp3State;

  bool openWav();
  bool openMp3(const char* path);
  void seekMp3(uint32_t frame);
  size_t readMp3(int16_t* samples, size_t maxFrames);

  File file_;
  std::unique_ptr<Mp3State> mp3_;
  uint32_t sampleRate_ = 0;
  uint16_t channels_ = 0;
  uint32_t frameCount_ = 0;
  // Bereich der Audiodaten innerhalb der Datei.
  size_t dataStart_ = 0;
  size_t dataEnd_ = 0;
};

}  // namespace audio
