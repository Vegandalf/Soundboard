# Soundboard

PlatformIO-Projekt fuer das Waveshare ESP32-S3-Touch-LCD-7 mit Arduino.

## Voraussetzungen

- VS Code mit den empfohlenen Erweiterungen PlatformIO IDE und C/C++.
- ESP32-S3-Touch-LCD-7 per USB angeschlossen.

PlatformIO installiert beim ersten Build die benoetigte ESP32-Plattform und das
Arduino-Framework. In VS Code lassen sich danach die PlatformIO-Befehle **Build**,
**Upload** und **Monitor** ueber die Kommando-Palette (`Ctrl+Shift+P`) starten.
Falls der Upload-Port nicht automatisch erkannt wird, kann er in `platformio.ini`
als `upload_port` eingetragen werden.

## Board-Konfiguration

Die Konfiguration verwendet den ESP32-S3 mit 16 MB Flash und aktiviert den
OPI-PSRAM-Modus des Boards. `src/main.cpp` startet die Engine; diese initialisiert
das RGB-Display, den Touchcontroller und die LVGL-Oberflaeche.

## LVGL-Simulation im Browser

Die Simulation rendert die tatsaechliche Oberflaeche aus `src/GUI.cpp` mit LVGL
als WebAssembly. Dafuer werden CMake und Emscripten benoetigt. Im aktivierten
Emscripten-Terminal:

```sh
emcmake cmake -S simulator -B simulator/build
cmake --build simulator/build
python3 -m http.server 8000 --directory simulator/dist
```

Danach `http://localhost:8000` im Browser oeffnen. WAV-Dateien koennen ueber
**WAV-Dateien laden** ausgewaehlt und den Pads zugewiesen werden. Die
Audioausgabe der Simulation erfolgt ueber den Browser; die Micro-SD- und
I2S-Hardware der Firmware wird dabei nicht verwendet.

## Audio auf den Pads

Auf der MicroSD-Karte werden aktuell nur unkomprimierte PCM-WAV-Dateien mit
16 Bit und einem oder zwei Kanaelen im Ordner `/soundboard` unterstuetzt.
MP3-Dateien werden weder in der Dateiauswahl angezeigt noch dekodiert.

Beim kurzen Druecken eines noch nicht belegten Pads erscheint die Auswahl der
WAV-Dateien in diesem Ordner. Dieselbe Datei kann mehreren Pads zugewiesen
werden; jede Pad-Zuordnung wird unabhaengig gespeichert und bleibt nach einem
Neustart erhalten. Bereits belegte Pads spielen beim kurzen Druecken direkt
ihren Sound ab. Ein langer Druck oeffnet die Pad-Einstellungen: Dort lassen
sich Pad-Name (bis zu 31 Zeichen) und Audiodatei aendern. Die Schaltflaeche
mit dem Dateinamen oeffnet die vorhandene Dateiauswahl. Namen und Zuordnungen
bleiben nach einem Neustart erhalten. Pro Pad kann ausserdem die Farbe
Magenta, Rot, Gelb, Gruen, Blau oder Weiss gewaehlt werden; auch diese Auswahl
bleibt gespeichert. Die Farbe wird ueber sechs nebeneinander angeordnete,
unbeschriftete Farbfelder ausgewaehlt; das aktive Feld ist kontrastreich
umrandet. Beide Dialoge schliessen sich bei einem Klick ausserhalb.
Es wird jeweils nur ein Sound gleichzeitig abgespielt.

### PCM5102A-DAC anschliessen

Die Firmware gibt die folgende I2S-Belegung fuer den externen PCM5102A aus:

| ESP32-S3-Touch-LCD-7 | PCM5102A-Modul |
| --- | --- |
| GPIO 15 (I2S BCK) | BCK / BCLK |
| GPIO 16 (I2S LCK) | LCK / LRCK / WS |
| GPIO 6 (I2S DIN) | DIN |
| GND | GND |
| GND | SCK |
| GND | FMT |
| 3.3 V | XMT / XSMT |

Die Versorgungsspannung des DAC-Moduls ist nicht in der Firmware festgelegt;
hierfuer die Spezifikation des verwendeten PCM5102A-Moduls beachten.
