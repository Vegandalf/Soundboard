#include "mixer.h"

#include <Arduino.h>
#include <ESP_I2S.h>
#include <atomic>
#include <esp_heap_caps.h>

#include "audio_file.h"
#include "board_pins.h"

namespace audio::mixer {

namespace {

// Alles wird in diesem Format gemischt; andere Abtastraten werden umgerechnet.
constexpr uint32_t OUTPUT_RATE = 44100;
// Entspricht einem DMA-Deskriptor von ESP_I2S. So wird immer ein ganzer gefuellt.
constexpr size_t BLOCK_FRAMES = 240;
// Vorrat je Stimme (186 ms). Er ueberbrueckt das Oeffnen und Springen in Dateien.
constexpr uint32_t FIFO_FRAMES = 8192;
constexpr size_t SOURCE_FRAMES = 1152;
// Erst mit so viel Vorrat beginnt eine Stimme. Der leere DMA-Puffer nimmt beim
// Start sofort bis zu 1440 Frames auf; der Rest deckt die Zeit zum Nachladen.
constexpr uint32_t START_FRAMES = 2 * SOURCE_FRAMES;
// Kurze Blende gegen Knacken beim Stoppen und an Schnittstellen.
constexpr uint32_t QUICK_FADE_FRAMES = OUTPUT_RATE * 8 / 1000;
// Zwei Reservestimmen, damit ausklingende Sounds den naechsten nicht aufhalten.
constexpr int VOICE_COUNT = MAX_PLAYING + 2;

// Beide Tasks laufen auf Kern 0, die Oberflaeche auf Kern 1. Der Mischer hat
// Vorrang, weil er alle 5 ms einen Block liefern muss.
constexpr BaseType_t TASK_CORE = 0;
constexpr UBaseType_t MIXER_PRIORITY = 6;
constexpr UBaseType_t READER_PRIORITY = 5;

// Free -> Requested (Oberflaeche) -> Playing (Leser) -> Done (Mischer)
//      -> Free (Leser). Jeder Zustand hat genau einen Task, der ihn beendet;
// daher genuegen einfache atomare Variablen ohne Sperren.
enum class State : uint8_t { Free, Requested, Playing, Done };

struct Voice {
  std::atomic<State> state{State::Free};

  // Von der Oberflaeche vor dem Wechsel zu Requested gesetzt.
  int padIndex = -1;
  char path[128] = {};
  PadTrim trim = {};
  bool loop = false;
  uint32_t fadeFrames = 0;
  uint32_t order = 0;
  // Laenge der gewuenschten Ausblendung; 0, solange nicht gestoppt wurde.
  std::atomic<uint32_t> stopFrames{0};
  // Darf sich waehrend der Wiedergabe aendern.
  std::atomic<float> volume{1};
  std::atomic<bool> paused{false};

  // Ringpuffer mit Stereo-Samples im Ausgabeformat, Leser -> Mischer.
  int16_t* fifo = nullptr;
  std::atomic<uint32_t> written{0};
  std::atomic<uint32_t> consumed{0};
  std::atomic<bool> sourceEnded{false};

  // Laenge und Position des Ausschnitts in Ausgabe-Frames.
  std::atomic<uint32_t> total{0};
  std::atomic<uint32_t> played{0};

  // Nur Leser.
  AudioFile file;
  bool opened = false;
  bool seeking = false;
  uint32_t startFrame = 0;
  uint32_t clipFrames = 0;
  uint32_t remaining = 0;
  int16_t* source = nullptr;
  size_t sourcePosition = 0;
  size_t sourceCount = 0;
  // Die letzten vier Eingangs-Frames und die Position zwischen ihnen.
  float history[4][2] = {};
  uint64_t phase = 0;

  // Vom Leser vor dem Wechsel zu Playing gesetzt, danach nur Mischer.
  uint32_t fadeOutFrames = 0;
  float level = 1;
  float levelStep = 0;
  float currentVolume = 1;
  // Faellt beim Pausieren auf 0; dann haelt die Stimme an.
  float pauseLevel = 1;
  uint32_t appliedStop = 0;
  uint32_t underruns = 0;
};

Voice voices[VOICE_COUNT];
uint32_t nextOrder = 0;
I2SClass i2s(I2S_NUM_0);
TaskHandle_t readerTask = nullptr;
TaskHandle_t mixerTask = nullptr;

bool isRunning(const Voice& voice) {
  const State state = voice.state;
  return state == State::Requested || state == State::Playing;
}

bool isActive(const Voice& voice) {
  return isRunning(voice) && voice.stopFrames == 0;
}

Voice* findActive(int padIndex) {
  for (Voice& voice : voices) {
    if (isActive(voice) && voice.padIndex == padIndex) return &voice;
  }
  return nullptr;
}

void requestStop(Voice& voice, uint32_t frames) {
  voice.stopFrames = frames;
  // Sind alle Stimmen pausiert, schlaeft der Mischer.
  xTaskNotifyGive(mixerTask);
}

// ---------------------------------------------------------------- Leser

void closeVoice(Voice& voice) {
  if (voice.underruns > 0) {
    Serial0.printf("Audio: %u gaps while playing %s\n",
                   static_cast<unsigned>(voice.underruns), voice.path);
    voice.underruns = 0;
  }
  voice.file.close();
  voice.opened = false;
  voice.state = State::Free;
}

bool openVoice(Voice& voice) {
  // Der MP3-Decoder arbeitet im internen RAM schneller. Wird es knapp, kommen
  // seine groesseren Bloecke in den PSRAM.
  constexpr size_t reserve = 100 * 1024;
  heap_caps_malloc_extmem_enable(
      heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > reserve ? 10 * 1024 : 4096);

  if (!voice.file.open(voice.path)) {
    Serial0.printf("Audio: unable to play %s\n", voice.path);
    return false;
  }

  const uint32_t rate = voice.file.sampleRate();
  const uint32_t frameCount = voice.file.frameCount();
  const auto toFrame = [&](uint32_t ms) {
    return static_cast<uint32_t>(
        min<uint64_t>(static_cast<uint64_t>(ms) * rate / 1000, frameCount));
  };
  uint32_t start = toFrame(voice.trim.startMs);
  // Ohne festgelegtes Ende wird gelesen, bis die Datei wirklich zu Ende ist.
  uint32_t end = voice.trim.endMs == 0 ? UINT32_MAX : toFrame(voice.trim.endMs);
  // Passt der Ausschnitt nicht mehr, weil die Datei auf der Karte durch eine
  // kuerzere ersetzt wurde, wird sie ganz abgespielt.
  if (start >= min(end, frameCount)) {
    start = 0;
    end = UINT32_MAX;
  }

  voice.startFrame = start;
  voice.clipFrames = voice.remaining = end - start;
  voice.sourcePosition = voice.sourceCount = 0;
  memset(voice.history, 0, sizeof(voice.history));
  voice.phase = 0;
  voice.file.seek(start);
  voice.seeking = true;
  voice.opened = true;

  const uint32_t total =
      static_cast<uint64_t>(min(end, frameCount) - start) * OUTPUT_RATE / rate;
  voice.total = total;
  // Ganze Dateien bleiben unveraendert; nur Schnittstellen werden geglaettet.
  const uint32_t slowFade = min(voice.fadeFrames, total / 2);
  const uint32_t quickFade = min(QUICK_FADE_FRAMES, total / 2);
  const uint32_t fadeIn = slowFade > 0 ? slowFade : start > 0 ? quickFade : 0;
  voice.fadeOutFrames =
      voice.loop ? 0 : slowFade > 0 ? slowFade : end != UINT32_MAX ? quickFade : 0;
  voice.level = fadeIn > 0 ? 0 : 1;
  voice.levelStep = fadeIn > 0 ? 1.0f / fadeIn : 0;
  voice.appliedStop = 0;
  voice.currentVolume = voice.volume;
  voice.pauseLevel = 1;
  return true;
}

// Uebertraegt gelesene Samples in den Ringpuffer und wandelt sie dabei in Stereo
// mit 44,1 kHz um.
void convertSource(Voice& voice, uint32_t space) {
  const uint32_t rate = voice.file.sampleRate();
  const bool stereo = voice.file.channels() == 2;
  uint32_t position = voice.written;
  const auto put = [&](int16_t left, int16_t right) {
    int16_t* frame = voice.fifo + (position++ % FIFO_FRAMES) * 2;
    frame[0] = left;
    frame[1] = right;
    --space;
  };
  const auto next = [&](int16_t& left, int16_t& right) {
    const int16_t* samples =
        voice.source + voice.sourcePosition++ * (stereo ? 2 : 1);
    left = samples[0];
    right = samples[stereo ? 1 : 0];
  };

  int16_t left = 0;
  int16_t right = 0;
  if (rate == OUTPUT_RATE) {
    while (space > 0 && voice.sourcePosition < voice.sourceCount) {
      next(left, right);
      put(left, right);
    }
  } else {
    constexpr uint64_t ONE = 1ULL << 32;
    const uint64_t step = (static_cast<uint64_t>(rate) << 32) / OUTPUT_RATE;
    while (space > 0) {
      while (voice.phase >= ONE && voice.sourcePosition < voice.sourceCount) {
        next(left, right);
        memmove(voice.history[0], voice.history[1], sizeof(voice.history[0]) * 3);
        voice.history[3][0] = left;
        voice.history[3][1] = right;
        voice.phase -= ONE;
      }
      if (voice.phase >= ONE) break;

      // Kubische Interpolation (Hermite) zwischen den mittleren beiden Frames.
      const float t = static_cast<float>(static_cast<uint32_t>(voice.phase)) *
                      (1.0f / 4294967296.0f);
      int16_t result[2];
      for (int channel = 0; channel < 2; ++channel) {
        const float a = voice.history[0][channel];
        const float b = voice.history[1][channel];
        const float c = voice.history[2][channel];
        const float d = voice.history[3][channel];
        const float c1 = 0.5f * (c - a);
        const float c2 = a - 2.5f * b + 2.0f * c - 0.5f * d;
        const float c3 = 0.5f * (d - a) + 1.5f * (b - c);
        const float value = ((c3 * t + c2) * t + c1) * t + b;
        result[channel] = static_cast<int16_t>(constrain(value, -32768.0f, 32767.0f));
      }
      put(result[0], result[1]);
      voice.phase += step;
    }
  }
  voice.written = position;
}

// Erledigt einen kleinen Arbeitsschritt, damit alle Stimmen reihum drankommen.
// Liefert false, wenn gerade nichts zu tun ist.
bool fillVoice(Voice& voice) {
  if (voice.sourceEnded) return false;
  const uint32_t space = FIFO_FRAMES - (voice.written - voice.consumed);
  if (space < SOURCE_FRAMES) return false;

  if (voice.seeking) {
    voice.seeking = !voice.file.advanceSeek();
    return true;
  }
  if (voice.sourcePosition == voice.sourceCount) {
    voice.sourcePosition = 0;
    voice.sourceCount = voice.file.read(
        voice.source, min<size_t>(voice.remaining, SOURCE_FRAMES));
    voice.remaining -= voice.sourceCount;
    if (voice.sourceCount == 0) {
      // Eine Schleife, die nichts liefert, wuerde sonst endlos springen.
      const bool producedSound = voice.remaining != voice.clipFrames;
      if (voice.loop && producedSound) {
        voice.remaining = voice.clipFrames;
        voice.file.seek(voice.startFrame);
        voice.seeking = true;
      } else {
        voice.sourceEnded = true;
      }
      return true;
    }
  }
  convertSource(voice, space);
  return true;
}

// Bearbeitet eine Stimme. Liefert true, wenn sie sofort weitere Arbeit hat.
bool serviceVoice(Voice& voice) {
  switch (voice.state) {
    case State::Requested:
      if (voice.stopFrames != 0 || (!voice.opened && !openVoice(voice))) {
        closeVoice(voice);
        return false;
      }
      fillVoice(voice);
      if (voice.written >= START_FRAMES ||
          (voice.sourceEnded && voice.written > 0)) {
        voice.state = State::Playing;
        xTaskNotifyGive(mixerTask);
      } else if (voice.sourceEnded) {
        closeVoice(voice);
      }
      return true;
    case State::Playing:
      return fillVoice(voice);
    case State::Done:
      closeVoice(voice);
      return false;
    default:
      return false;
  }
}

void runReader(void*) {
  uint32_t lastPause = millis();
  while (true) {
    bool busy = false;
    bool open = false;
    for (Voice& voice : voices) {
      busy = serviceVoice(voice) || busy;
      open = open || voice.state != State::Free;
    }
    if (!busy) {
      ulTaskNotifyTake(pdTRUE, open ? pdMS_TO_TICKS(5) : portMAX_DELAY);
      lastPause = millis();
    } else if (millis() - lastPause > 100) {
      // Auch unter Volllast muss der Leerlauf-Task fuer den Watchdog laufen.
      vTaskDelay(1);
      lastPause = millis();
    }
  }
}

// --------------------------------------------------------------- Mischer

// Addiert einen Block der Stimme zur Summe. Liefert false, wenn sie pausiert ist.
bool mixVoice(Voice& voice, int32_t* sum) {
  const bool paused = voice.paused;
  if (paused && voice.pauseLevel == 0) {
    if (voice.stopFrames != 0) voice.state = State::Done;
    return false;
  }

  // Reihenfolge wichtig: erst das Ende, dann den Fuellstand lesen.
  const bool sourceEnded = voice.sourceEnded;
  uint32_t position = voice.consumed;
  const uint32_t available = voice.written - position;
  uint32_t frames = min<uint32_t>(available, BLOCK_FRAMES);
  const bool underrun = frames < BLOCK_FRAMES && !sourceEnded;
  const uint32_t total = voice.total;
  uint32_t played = voice.played;

  const uint32_t stopFrames = voice.stopFrames;
  if (stopFrames != voice.appliedStop) {
    voice.appliedStop = stopFrames;
    voice.levelStep = -1.0f / stopFrames;
  } else if (voice.fadeOutFrames > 0 && voice.appliedStop == 0) {
    // Natuerliches Ende: so ausblenden, dass die Stille genau dort erreicht ist.
    const uint32_t left = total > played ? total - played : 1;
    if (left <= voice.fadeOutFrames + BLOCK_FRAMES) {
      voice.levelStep = -voice.level / left;
      voice.fadeOutFrames = 0;
    }
  }

  // Aenderungen der Lautstaerke verteilen sich auf den Block, damit nichts knackt.
  const float volume = voice.volume;
  const float volumeStep = (volume - voice.currentVolume) / BLOCK_FRAMES;
  float currentVolume = voice.currentVolume;
  voice.currentVolume = volume;
  float pauseStep = 0;
  if (paused || voice.pauseLevel < 1) {
    pauseStep = 1.0f / max(voice.fadeFrames, QUICK_FADE_FRAMES);
    if (paused) pauseStep = -pauseStep;
  }
  const bool unchanged = volume == 1 && volumeStep == 0 && pauseStep == 0;

  bool silent = false;
  for (uint32_t i = 0; i < frames; ++i, ++position) {
    const int16_t* frame = voice.fifo + (position % FIFO_FRAMES) * 2;
    if (voice.levelStep == 0 && unchanged) {
      sum[i * 2] += frame[0];
      sum[i * 2 + 1] += frame[1];
      continue;
    }
    currentVolume += volumeStep;
    const float gain = voice.level * currentVolume * voice.pauseLevel;
    sum[i * 2] += static_cast<int32_t>(frame[0] * gain);
    sum[i * 2 + 1] += static_cast<int32_t>(frame[1] * gain);
    if (pauseStep != 0) {
      voice.pauseLevel = constrain(voice.pauseLevel + pauseStep, 0.0f, 1.0f);
      if (voice.pauseLevel == 0) {
        // Genau hier geht es spaeter weiter.
        frames = i + 1;
        break;
      }
    }
    voice.level += voice.levelStep;
    if (voice.level >= 1) {
      voice.level = 1;
      voice.levelStep = 0;
    } else if (voice.level <= 0) {
      silent = true;
      break;
    }
  }

  voice.consumed = voice.consumed + frames;
  played += frames;
  if (voice.loop && total > 0) played %= total;
  voice.played = played;

  if (underrun) ++voice.underruns;
  if (silent || (sourceEnded && frames == available) ||
      (voice.appliedStop != 0 && frames == 0)) {
    voice.state = State::Done;
  }
  return true;
}

// Der Ausgang ist nur mit dem linken Kanal verbunden. Beide Kanaele erhalten daher
// den Mittelwert, damit bei Stereo-Dateien nichts fehlt. Mono bleibt unveraendert.
void makeMono(int32_t* sum) {
  for (size_t i = 0; i < BLOCK_FRAMES * 2; i += 2) {
    sum[i] = sum[i + 1] = (sum[i] + sum[i + 1]) / 2;
  }
}

// Senkt die Summe kurzzeitig ab, wenn mehrere laute Sounds zusammen uebersteuern
// wuerden. Ein einzelner Sound bleibt dadurch unveraendert.
// gain gilt ueber mehrere Bloecke hinweg.
void limitBlock(const int32_t* sum, int16_t* output, float& gain) {
  int32_t peak = 0;
  // -32768 ist noch erlaubt und zaehlt daher wie 32767.
  for (size_t i = 0; i < BLOCK_FRAMES * 2; ++i) {
    peak = max(peak, sum[i] < 0 ? -1 - sum[i] : sum[i]);
  }

  const float target = peak > 32767 ? 32767.0f / peak : 1.0f;
  // Sofort leiser, aber nur langsam wieder lauter, damit es nicht pumpt.
  gain = target < gain ? target : min(target, gain + 0.01f);
  for (size_t i = 0; i < BLOCK_FRAMES * 2; ++i) {
    output[i] = gain == 1 ? sum[i] : static_cast<int32_t>(sum[i] * gain);
  }
}

// BCK und LCK teilen sich die Pins mit dem Protokoll ueber USB. Die Ausgabe
// startet daher erst mit dem ersten Sound; ab dann gibt es kein Protokoll mehr.
void startOutput() {
  Serial0.println("Audio: output starts, log ends");
  Serial0.flush();
  Serial0.end();
  i2s.setPins(I2S_BCK_PIN, I2S_LCK_PIN, I2S_DIN_PIN);
  i2s.begin(I2S_MODE_STD, OUTPUT_RATE, I2S_DATA_BIT_WIDTH_16BIT,
            I2S_SLOT_MODE_STEREO);
}

void runMixer(void*) {
  static int32_t sum[BLOCK_FRAMES * 2];
  static int16_t output[BLOCK_FRAMES * 2];
  float gain = 1;
  ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
  startOutput();
  while (true) {
    bool playing = false;
    memset(sum, 0, sizeof(sum));
    for (Voice& voice : voices) {
      if (voice.state != State::Playing) continue;
      playing = mixVoice(voice, sum) || playing;
    }
    if (!playing) {
      // I2S laeuft weiter und gibt selbststaendig Stille aus.
      gain = 1;
      ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
      continue;
    }
    makeMono(sum);
    limitBlock(sum, output, gain);
    if (i2s.write(reinterpret_cast<uint8_t*>(output), sizeof(output)) == 0) {
      // Ohne diese Pause wuerde ein Fehler den Kern blockieren.
      vTaskDelay(1);
    }
  }
}

}  // namespace

bool begin() {
  for (Voice& voice : voices) {
    voice.fifo = static_cast<int16_t*>(ps_malloc(FIFO_FRAMES * 2 * sizeof(int16_t)));
    voice.source =
        static_cast<int16_t*>(ps_malloc(SOURCE_FRAMES * 2 * sizeof(int16_t)));
    if (voice.fifo == nullptr || voice.source == nullptr) return false;
  }
  return xTaskCreatePinnedToCore(runMixer, "mixer", 4096, nullptr, MIXER_PRIORITY,
                                 &mixerTask, TASK_CORE) == pdPASS &&
         xTaskCreatePinnedToCore(runReader, "reader", 10240, nullptr,
                                 READER_PRIORITY, &readerTask, TASK_CORE) == pdPASS;
}

void play(int padIndex, const char* path, PadTrim trim, bool loop, uint32_t fadeMs,
          float volume) {
  if (readerTask == nullptr) return;
  stop(padIndex, 0);

  // Platz schaffen: zuerst weicht ein ausklingender Sound, dann ein pausierter,
  // sonst der aelteste.
  const auto rank = [](const Voice& voice) {
    return voice.stopFrames != 0 ? 2 : voice.paused ? 1 : 0;
  };
  int running = 0;
  Voice* oldest = nullptr;
  Voice* unused = nullptr;
  for (Voice& voice : voices) {
    if (voice.state == State::Free) {
      if (unused == nullptr) unused = &voice;
    } else if (isRunning(voice) && voice.stopFrames != QUICK_FADE_FRAMES) {
      ++running;
      if (oldest == nullptr || rank(voice) > rank(*oldest) ||
          (rank(voice) == rank(*oldest) && voice.order < oldest->order)) {
        oldest = &voice;
      }
    }
  }
  if (running >= MAX_PLAYING) requestStop(*oldest, QUICK_FADE_FRAMES);
  if (unused == nullptr) {
    Serial0.println("Audio: too many sounds at once");
    return;
  }

  Voice& voice = *unused;
  voice.padIndex = padIndex;
  strlcpy(voice.path, path, sizeof(voice.path));
  voice.trim = trim;
  voice.loop = loop;
  voice.volume = volume;
  voice.paused = false;
  voice.fadeFrames = fadeMs * (OUTPUT_RATE / 100) / 10;
  voice.order = nextOrder++;
  voice.stopFrames = 0;
  voice.written = 0;
  voice.consumed = 0;
  voice.sourceEnded = false;
  voice.total = 0;
  voice.played = 0;
  voice.state = State::Requested;
  xTaskNotifyGive(readerTask);
}

void stop(int padIndex, uint32_t fadeMs) {
  Voice* voice = findActive(padIndex);
  if (voice == nullptr) return;
  requestStop(*voice, max(fadeMs * (OUTPUT_RATE / 100) / 10, QUICK_FADE_FRAMES));
}

void setPaused(int padIndex, bool paused) {
  Voice* voice = findActive(padIndex);
  if (voice == nullptr) return;
  voice->paused = paused;
  xTaskNotifyGive(mixerTask);
}

bool isPaused(int padIndex) {
  const Voice* voice = findActive(padIndex);
  return voice != nullptr && voice->paused;
}

void fadeOutAll(uint32_t fadeMs) {
  const uint32_t frames = max(fadeMs * (OUTPUT_RATE / 100) / 10, QUICK_FADE_FRAMES);
  for (Voice& voice : voices) {
    // Was ohnehin schneller ausklingt, bleibt unberuehrt.
    if (isRunning(voice) && (voice.stopFrames == 0 || voice.stopFrames > frames)) {
      requestStop(voice, frames);
    }
  }
}

void setVolume(int padIndex, float volume) {
  Voice* voice = findActive(padIndex);
  if (voice != nullptr) voice->volume = volume;
}

void swapPads(int first, int second) {
  // padIndex wird nur vom Task der Oberflaeche verwendet.
  for (Voice& voice : voices) {
    if (voice.padIndex == first) {
      voice.padIndex = second;
    } else if (voice.padIndex == second) {
      voice.padIndex = first;
    }
  }
}

void stopAll() {
  for (Voice& voice : voices) {
    if (isRunning(voice)) requestStop(voice, QUICK_FADE_FRAMES);
  }
  // Danach ist keine Datei mehr geoeffnet. Die Grenze gilt nur fuer den Fall,
  // dass die Tonausgabe klemmt.
  for (int i = 0; i < 100; ++i) {
    bool open = false;
    for (const Voice& voice : voices) open = open || voice.state != State::Free;
    if (!open) return;
    delay(10);
  }
}

int getProgress(int padIndex, int steps) {
  const Voice* voice = findActive(padIndex);
  if (voice == nullptr) return -1;
  const uint64_t total = voice->total;
  if (total == 0) return 0;
  // Die Gesamtlaenge ist bei manchen MP3s nur geschaetzt.
  return static_cast<int>(min<uint64_t>(voice->played, total) * steps / total);
}

int32_t getRemainingMs(int padIndex) {
  const Voice* voice = findActive(padIndex);
  if (voice == nullptr || voice->total == 0) return -1;
  const uint32_t total = voice->total;
  const uint32_t played = min<uint32_t>(voice->played, total);
  return static_cast<int32_t>(static_cast<uint64_t>(total - played) * 1000 / OUTPUT_RATE);
}

}  // namespace audio::mixer
