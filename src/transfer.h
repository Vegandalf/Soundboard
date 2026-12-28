#pragma once

// Eigenes WLAN, ueber das der Soundordner als Netzlaufwerk erreichbar ist.
// Waehrend es laeuft, darf nichts abgespielt werden: FATFS schuetzt geoeffnete
// Dateien nicht davor, geloescht oder ersetzt zu werden.
namespace transfer {

constexpr char NETWORK_NAME[] = "Soundboard";

// Stoppt die Wiedergabe und schaltet das WLAN ein.
bool start();
void stop();
bool isRunning();
// Passwort des WLANs; wird beim ersten Start erzeugt und gespeichert.
const char* getPassword();
int getDeviceCount();
int getFilesReceived();
// Laufender Upload in Prozent oder -1.
int getUploadPercent();

}  // namespace transfer
