#include "audio_file.h"

#include <mp3dec.h>
#include <string>
#include <strings.h>

namespace audio {

namespace {

// Groesster MP3-Block (Layer III): 320 kbit/s bei 32 kHz plus Fuellbyte.
constexpr size_t MP3_MAX_BLOCK_BYTES = 1441;
constexpr size_t MP3_MAX_BLOCK_FRAMES = 1152;
constexpr size_t MP3_HEADER_BYTES = 4;
// So weit wird am Dateianfang hoechstens nach dem ersten Block gesucht.
constexpr size_t MP3_SYNC_SEARCH_BYTES = 64 * 1024;
// MP3-Bloecke greifen auf Daten ihrer Vorgaenger zurueck. Nach einem Sprung
// werden daher einige Bloecke vor dem Ziel dekodiert und verworfen.
constexpr uint32_t MP3_PREROLL_BLOCKS = 10;

struct Mp3Header {
  uint32_t bitrate;
  uint32_t sampleRate;
  uint16_t channels;
  uint16_t frames;  // Frames je Block
  bool mpeg1;
  size_t bytes;     // Groesse des ganzen Blocks
};

uint32_t littleEndian(const uint8_t* data, int bytes) {
  uint32_t value = 0;
  for (int i = bytes - 1; i >= 0; --i) value = (value << 8) | data[i];
  return value;
}

uint32_t bigEndian32(const uint8_t* data) {
  return (static_cast<uint32_t>(data[0]) << 24) | (data[1] << 16) |
         (data[2] << 8) | data[3];
}

bool parseMp3Header(const uint8_t* data, Mp3Header& header) {
  static constexpr uint16_t BITRATES_MPEG1[] = {
      0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320};
  static constexpr uint16_t BITRATES_MPEG2[] = {
      0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160};
  static constexpr uint16_t SAMPLE_RATES[] = {44100, 48000, 32000};

  if (data[0] != 0xFF || (data[1] & 0xE0) != 0xE0) return false;
  // 3: MPEG1, 2: MPEG2. MPEG2.5 (unter 16 kHz) kann der Decoder nicht.
  const int version = (data[1] >> 3) & 3;
  const int layer = (data[1] >> 1) & 3;  // 1: Layer III
  const int bitrateIndex = data[2] >> 4;
  const int sampleRateIndex = (data[2] >> 2) & 3;
  if (version < 2 || layer != 1 || bitrateIndex == 0 || bitrateIndex == 15 ||
      sampleRateIndex == 3) {
    return false;
  }

  header.mpeg1 = version == 3;
  header.bitrate = 1000 * (header.mpeg1 ? BITRATES_MPEG1[bitrateIndex]
                                        : BITRATES_MPEG2[bitrateIndex]);
  header.sampleRate = SAMPLE_RATES[sampleRateIndex] / (header.mpeg1 ? 1 : 2);
  header.channels = (data[3] >> 6) == 3 ? 1 : 2;
  header.frames = header.mpeg1 ? 1152 : 576;
  header.bytes = header.frames / 8 * header.bitrate / header.sampleRate +
                 ((data[2] >> 1) & 1);
  return true;
}

// So viele Bloecke werden beim Springen je Schritt gelesen (rund 25 KB).
constexpr uint32_t MP3_SEEK_STEP_BLOCKS = 64;

// Merkt sich gefundene Sprungziele. Bei variabler Bitrate muessen dafuer alle
// Bloecke davor gelesen werden; das soll nicht bei jedem Druck passieren.
// Wird nur vom lesenden Audio-Task verwendet, da nur er in Dateien springt.
struct SeekCacheEntry {
  std::string path;
  size_t fileSize = 0;
  uint32_t block = 0;
  size_t position = 0;
};
SeekCacheEntry seekCache[16];
size_t nextSeekCacheEntry = 0;

}  // namespace

struct AudioFile::Mp3State {
  std::string path;
  Mp3Header format = {};
  bool variableBitrate = false;

  HMP3Decoder decoder = nullptr;
  uint8_t input[4096];
  size_t inputStart = 0;
  size_t inputEnd = 0;
  int16_t pcm[MP3_MAX_BLOCK_FRAMES * 2];
  size_t pcmStart = 0;
  size_t pcmEnd = 0;
  // Nach einem Sprung noch zu verwerfende Frames.
  size_t framesToSkip = 0;
  // Laufender Sprung bei variabler Bitrate: Zielblock und noch zu lesende Bloecke.
  uint32_t seekBlock = 0;
  uint32_t seekBlocksLeft = 0;

  ~Mp3State() { resetDecoder(); }

  void resetDecoder() {
    if (decoder != nullptr) MP3FreeDecoder(decoder);
    decoder = nullptr;
    pcmStart = pcmEnd = framesToSkip = 0;
  }

  const uint8_t* data() const { return input + inputStart; }
  size_t available() const { return inputEnd - inputStart; }

  // Sorgt fuer mindestens `bytes` zusammenhaengende Bytes im Eingabepuffer.
  bool ensure(File& file, size_t dataEnd, size_t bytes) {
    if (available() >= bytes) return true;
    memmove(input, data(), available());
    inputEnd = available();
    inputStart = 0;
    while (inputEnd < bytes) {
      const size_t position = file.position();
      if (position >= dataEnd) return false;
      const size_t count = file.read(
          input + inputEnd, min(sizeof(input) - inputEnd, dataEnd - position));
      if (count == 0) return false;
      inputEnd += count;
    }
    return true;
  }

  void jumpTo(File& file, size_t position) {
    file.seek(position);
    inputStart = inputEnd = 0;
  }

  size_t position(File& file) { return file.position() - available(); }

  bool matchesFormat(const Mp3Header& header) const {
    return format.sampleRate == 0 ||
           (header.sampleRate == format.sampleRate &&
            header.channels == format.channels &&
            header.mpeg1 == format.mpeg1);
  }

  // Stellt den Eingabepuffer auf den naechsten vollstaendigen Block. Schliesst
  // er nicht direkt an, muss zur Sicherheit auch der Folgeblock passen, denn
  // das Sync-Muster kann zufaellig in beliebigen Daten vorkommen.
  bool findBlock(File& file, size_t dataEnd, size_t searchLimit,
                 bool confirm, Mp3Header& header) {
    for (size_t skipped = 0; skipped <= searchLimit; ++skipped) {
      if (!ensure(file, dataEnd, MP3_HEADER_BYTES)) return false;
      if (parseMp3Header(data(), header) && matchesFormat(header) &&
          ensure(file, dataEnd, header.bytes)) {
        if (!confirm && skipped == 0) return true;
        Mp3Header next = {};
        if (!ensure(file, dataEnd, header.bytes + MP3_HEADER_BYTES)) {
          // Letzter Block der Datei.
          return true;
        }
        if (parseMp3Header(data() + header.bytes, next) &&
            next.sampleRate == header.sampleRate &&
            next.channels == header.channels && next.mpeg1 == header.mpeg1) {
          return true;
        }
      }
      ++inputStart;
    }
    return false;
  }
};

bool isAudioFileName(const char* name) {
  const char* extension = strrchr(name, '.');
  return extension != nullptr && (strcasecmp(extension, ".wav") == 0 ||
                                  strcasecmp(extension, ".mp3") == 0);
}

AudioFile::AudioFile() = default;

AudioFile::~AudioFile() {
  close();
}

bool AudioFile::open(const char* path) {
  close();
  file_ = SD.open(path);
  if (!file_) return false;

  // Der Inhalt entscheidet, nicht die Endung.
  uint8_t magic[4] = {};
  const bool isRiff = file_.read(magic, sizeof(magic)) == sizeof(magic) &&
                      memcmp(magic, "RIFF", 4) == 0;
  file_.seek(0);
  if (isRiff ? openWav() : openMp3(path)) return true;
  close();
  return false;
}

void AudioFile::close() {
  if (file_) file_.close();
  mp3_.reset();
  sampleRate_ = 0;
  channels_ = 0;
  frameCount_ = 0;
  dataStart_ = 0;
  dataEnd_ = 0;
}

void AudioFile::seek(uint32_t frame) {
  if (mp3_) {
    seekMp3(frame);
    return;
  }
  file_.seek(dataStart_ + static_cast<size_t>(min(frame, frameCount_)) *
                                     channels_ * sizeof(int16_t));
}

size_t AudioFile::read(int16_t* samples, size_t maxFrames) {
  if (!file_) return 0;
  if (mp3_) return readMp3(samples, maxFrames);

  const size_t frameBytes = channels_ * sizeof(int16_t);
  const size_t position = file_.position();
  if (position >= dataEnd_) return 0;
  const size_t frames = min(maxFrames, (dataEnd_ - position) / frameBytes);
  if (frames == 0) return 0;
  return file_.read(reinterpret_cast<uint8_t*>(samples), frames * frameBytes) /
         frameBytes;
}

bool AudioFile::openWav() {
  uint8_t riffHeader[12];
  if (file_.read(riffHeader, sizeof(riffHeader)) != sizeof(riffHeader) ||
      memcmp(riffHeader + 8, "WAVE", 4) != 0) {
    return false;
  }

  bool foundFormat = false;
  uint8_t chunkHeader[8];
  while (file_.read(chunkHeader, sizeof(chunkHeader)) == sizeof(chunkHeader)) {
    const size_t chunkSize = littleEndian(chunkHeader + 4, 4);
    const size_t chunkStart = file_.position();
    const size_t bytesLeft = file_.size() - chunkStart;

    if (memcmp(chunkHeader, "data", 4) == 0) {
      if (!foundFormat) return false;
      dataStart_ = chunkStart;
      // Die Groessenangabe kann bei abgeschnittenen Dateien zu gross sein.
      dataEnd_ = chunkStart + min(chunkSize, bytesLeft);
      frameCount_ = (dataEnd_ - dataStart_) / (channels_ * sizeof(int16_t));
      return true;
    }
    if (memcmp(chunkHeader, "fmt ", 4) == 0) {
      uint8_t format[16];
      if (chunkSize < sizeof(format) ||
          file_.read(format, sizeof(format)) != sizeof(format)) {
        return false;
      }
      channels_ = littleEndian(format + 2, 2);
      sampleRate_ = littleEndian(format + 4, 4);
      // Unterstuetzt wird nur unkomprimiertes PCM mit 16 Bit.
      if (littleEndian(format, 2) != 1 || littleEndian(format + 14, 2) != 16 ||
          channels_ == 0 || channels_ > 2 || sampleRate_ == 0) {
        return false;
      }
      foundFormat = true;
    }

    // Beschaedigte Groessenangaben duerfen nicht hinter das Dateiende fuehren.
    if (chunkSize >= bytesLeft) return false;
    // Auf Chunks mit ungerader Laenge folgt laut RIFF-Format ein Fuellbyte.
    file_.seek(chunkStart + chunkSize + (chunkSize & 1));
  }
  return false;
}

bool AudioFile::openMp3(const char* path) {
  mp3_.reset(new (std::nothrow) Mp3State);
  if (!mp3_) return false;
  mp3_->path = path;
  dataEnd_ = file_.size();

  // Metadaten am Ende (ID3v1) gehoeren nicht zu den Audiodaten.
  uint8_t tag[10];
  if (dataEnd_ > 128) {
    file_.seek(dataEnd_ - 128);
    if (file_.read(tag, 3) == 3 && memcmp(tag, "TAG", 3) == 0) dataEnd_ -= 128;
  }
  // Metadaten am Anfang (ID3v2) enthalten oft ein Titelbild und werden
  // uebersprungen. Die Laenge ist mit 7 Bit je Byte angegeben.
  size_t position = 0;
  while (file_.seek(position) && file_.read(tag, sizeof(tag)) == sizeof(tag) &&
         memcmp(tag, "ID3", 3) == 0) {
    position += sizeof(tag) + ((tag[6] & 0x7F) << 21 | (tag[7] & 0x7F) << 14 |
                               (tag[8] & 0x7F) << 7 | (tag[9] & 0x7F));
    if (tag[5] & 0x10) position += 10;
  }
  if (position >= dataEnd_) return false;

  mp3_->jumpTo(file_, position);
  Mp3Header header = {};
  if (!mp3_->findBlock(file_, dataEnd_, MP3_SYNC_SEARCH_BYTES, true, header)) {
    return false;
  }
  mp3_->format = header;
  sampleRate_ = header.sampleRate;
  channels_ = header.channels;
  dataStart_ = mp3_->position(file_);

  // Der erste Block kann statt Ton die Zahl der Bloecke enthalten.
  const uint8_t* block = mp3_->data();
  const size_t infoOffset =
      MP3_HEADER_BYTES + (header.mpeg1 ? (channels_ == 1 ? 17 : 32)
                                       : (channels_ == 1 ? 9 : 17));
  constexpr size_t vbriOffset = MP3_HEADER_BYTES + 32;
  uint32_t blockCount = 0;
  bool hasInfoBlock = false;
  if (header.bytes >= infoOffset + 12 &&
      (memcmp(block + infoOffset, "Xing", 4) == 0 ||
       memcmp(block + infoOffset, "Info", 4) == 0)) {
    hasInfoBlock = true;
    mp3_->variableBitrate = block[infoOffset] == 'X';
    if (block[infoOffset + 7] & 1) blockCount = bigEndian32(block + infoOffset + 8);
  } else if (header.bytes >= vbriOffset + 18 &&
             memcmp(block + vbriOffset, "VBRI", 4) == 0) {
    hasInfoBlock = true;
    mp3_->variableBitrate = true;
    blockCount = bigEndian32(block + vbriOffset + 14);
  }
  if (hasInfoBlock) {
    dataStart_ += header.bytes;
    // Der Info-Block selbst kann eine andere Bitrate haben als der Ton.
    mp3_->jumpTo(file_, dataStart_);
    if (!mp3_->findBlock(file_, dataEnd_, MP3_SYNC_SEARCH_BYTES, true, header)) {
      return false;
    }
    mp3_->format = header;
  }

  if (blockCount == 0) {
    blockCount = static_cast<uint64_t>(dataEnd_ - dataStart_) * 8 *
                 sampleRate_ / header.bitrate / header.frames;
  }
  frameCount_ = blockCount * header.frames;
  seekMp3(0);
  return true;
}

void AudioFile::seekMp3(uint32_t frame) {
  Mp3State& mp3 = *mp3_;
  const Mp3Header& format = mp3.format;
  mp3.resetDecoder();

  const uint32_t targetBlock = frame / format.frames;
  const uint32_t block =
      targetBlock > MP3_PREROLL_BLOCKS ? targetBlock - MP3_PREROLL_BLOCKS : 0;
  mp3.framesToSkip = frame - block * format.frames;
  mp3.seekBlocksLeft = 0;
  mp3.jumpTo(file_, dataStart_);
  if (block == 0) return;

  Mp3Header header = {};
  if (!mp3.variableBitrate) {
    // Bei konstanter Bitrate laesst sich die Position berechnen. Zwei Bytes
    // Vorlauf gleichen unterschiedlich verteilte Fuellbytes aus.
    const uint64_t offset = static_cast<uint64_t>(block) * format.frames / 8 *
                            format.bitrate / format.sampleRate;
    mp3.jumpTo(file_, min<uint64_t>(dataStart_ + offset - 2, dataEnd_));
    mp3.findBlock(file_, dataEnd_, MP3_MAX_BLOCK_BYTES * 2, true, header);
    return;
  }

  for (const SeekCacheEntry& entry : seekCache) {
    if (entry.block == block && entry.fileSize == file_.size() &&
        entry.path == mp3.path) {
      mp3.jumpTo(file_, entry.position);
      return;
    }
  }
  mp3.seekBlock = mp3.seekBlocksLeft = block;
}

bool AudioFile::advanceSeek() {
  if (!mp3_ || mp3_->seekBlocksLeft == 0) return true;

  Mp3State& mp3 = *mp3_;
  Mp3Header header = {};
  for (uint32_t i = 0; i < MP3_SEEK_STEP_BLOCKS && mp3.seekBlocksLeft > 0; ++i) {
    if (!mp3.findBlock(file_, dataEnd_, MP3_SYNC_SEARCH_BYTES, false, header)) {
      // Die Datei ist kuerzer als angegeben; read meldet dann das Ende.
      mp3.seekBlocksLeft = 0;
      return true;
    }
    mp3.inputStart += header.bytes;
    --mp3.seekBlocksLeft;
  }
  if (mp3.seekBlocksLeft > 0) return false;

  seekCache[nextSeekCacheEntry] = {
      mp3.path, file_.size(), mp3.seekBlock, mp3.position(file_)};
  nextSeekCacheEntry =
      (nextSeekCacheEntry + 1) % (sizeof(seekCache) / sizeof(seekCache[0]));
  return true;
}

size_t AudioFile::readMp3(int16_t* samples, size_t maxFrames) {
  while (!advanceSeek()) {}

  Mp3State& mp3 = *mp3_;
  if (mp3.decoder == nullptr) {
    mp3.decoder = MP3InitDecoder();
    if (mp3.decoder == nullptr) {
      Serial0.println("Audio: not enough memory for MP3 decoder");
      return 0;
    }
  }

  while (mp3.pcmStart == mp3.pcmEnd) {
    Mp3Header header = {};
    if (!mp3.findBlock(file_, dataEnd_, MP3_SYNC_SEARCH_BYTES, false, header)) {
      return 0;
    }
    unsigned char* input = mp3.input + mp3.inputStart;
    int bytesLeft = header.bytes;
    // Nicht dekodierbare Bloecke werden zu Stille, damit die Zeiten stimmen.
    // Direkt nach einem Sprung ist das normal, weil Vorgaengerdaten fehlen.
    if (MP3Decode(mp3.decoder, &input, &bytesLeft, mp3.pcm, 0) != ERR_MP3_NONE) {
      memset(mp3.pcm, 0, sizeof(mp3.pcm));
    }
    mp3.inputStart += header.bytes;

    const size_t skipped = min(mp3.framesToSkip, static_cast<size_t>(header.frames));
    mp3.framesToSkip -= skipped;
    mp3.pcmStart = skipped;
    mp3.pcmEnd = header.frames;
  }

  const size_t frames = min(maxFrames, mp3.pcmEnd - mp3.pcmStart);
  memcpy(samples, mp3.pcm + mp3.pcmStart * channels_,
         frames * channels_ * sizeof(int16_t));
  mp3.pcmStart += frames;
  return frames;
}

}  // namespace audio
