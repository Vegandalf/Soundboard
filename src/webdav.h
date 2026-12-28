#pragma once

#include <atomic>
#include <stddef.h>
#include <stdint.h>

// Kleiner WebDAV-Server, der die Dateien genau eines Ordners als Netzlaufwerk
// freigibt. Unterordner werden nicht angezeigt und lassen sich nicht anlegen.
namespace webdav {

struct Status {
  std::atomic<uint32_t> filesReceived{0};
  // Laufender Upload in Prozent oder -1.
  std::atomic<int> uploadPercent{-1};
};

// Bedient Anfragen, bis stop gesetzt wird. Liefert false, wenn der Port nicht
// geoeffnet werden kann.
bool serve(const char* folder, uint16_t port, const std::atomic<bool>& stop,
           Status& status);

}  // namespace webdav
