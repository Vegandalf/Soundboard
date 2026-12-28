#include "transfer.h"

#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>

#include "audio.h"
#include "webdav.h"

namespace transfer {

namespace {

constexpr int PASSWORD_LENGTH = 10;
constexpr uint16_t HTTP_PORT = 80;

char password[PASSWORD_LENGTH + 1] = {};
std::atomic<bool> stopRequested{false};
std::atomic<bool> serverActive{false};
bool running = false;
webdav::Status status;

void runServer(void*) {
  // Die SD-Karte ist im Dateisystem unter "/sd" eingehaengt.
  const std::string folder = std::string("/sd") + audio::AUDIO_FOLDER;
  if (!webdav::serve(folder.c_str(), HTTP_PORT, stopRequested, status)) {
    Serial0.println("Transfer: server failed");
  }
  serverActive = false;
  vTaskDelete(nullptr);
}

void loadPassword() {
  if (password[0] != '\0') return;
  Preferences preferences;
  const bool opened = preferences.begin("soundboard", false);
  const String stored = opened ? preferences.getString("wlan", "") : String();
  if (stored.length() == PASSWORD_LENGTH) {
    strlcpy(password, stored.c_str(), sizeof(password));
  } else {
    // Ohne leicht verwechselbare Zeichen wie l, 1, o und 0. Das Funkmodul ist
    // hier schon an und liefert damit echte Zufallszahlen.
    constexpr char characters[] = "abcdefghijkmnpqrstuvwxyz23456789";
    for (int i = 0; i < PASSWORD_LENGTH; ++i) {
      password[i] = characters[esp_random() % (sizeof(characters) - 1)];
    }
    if (opened) preferences.putString("wlan", password);
  }
  preferences.end();
}

}  // namespace

bool start() {
  if (running) return true;
  if (!audio::isStorageReady()) return false;
  audio::stopAll();

  WiFi.persistent(false);
  if (!WiFi.mode(WIFI_AP)) return false;
  loadPassword();
  if (!WiFi.softAP(NETWORK_NAME, password)) {
    WiFi.mode(WIFI_OFF);
    return false;
  }

  stopRequested = false;
  status.filesReceived = 0;
  status.uploadPercent = -1;
  serverActive = true;
  // Kern 1 wie die Oberflaeche; auf Kern 0 arbeitet der WLAN-Treiber.
  if (xTaskCreatePinnedToCore(runServer, "webdav", 8192, nullptr, 1, nullptr, 1) !=
      pdPASS) {
    serverActive = false;
    WiFi.mode(WIFI_OFF);
    return false;
  }
  running = true;
  return true;
}

void stop() {
  if (!running) return;
  // Ein laufender Upload bricht ab; der Server merkt das nach hoechstens 250 ms.
  stopRequested = true;
  while (serverActive) delay(10);
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_OFF);
  running = false;
}

bool isRunning() {
  return running;
}

const char* getPassword() {
  return password;
}

int getDeviceCount() {
  return WiFi.softAPgetStationNum();
}

int getFilesReceived() {
  return status.filesReceived;
}

int getUploadPercent() {
  return status.uploadPercent;
}

}  // namespace transfer
