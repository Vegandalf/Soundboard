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

PCM-WAV-Dateien 16-Bit koennen auf die Mikro-SD-Karte in den Ordner
`/soundboard` kopiert werden. Beim Druecken eines noch nicht belegten Pads
erscheint eine Auswahl der dort gefundenen WAV-Dateien. Die Zuordnung bleibt
nach einem Neustart erhalten.
