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

## Display-Vorschau am Laptop

Die aktuelle LVGL-Oberflaeche laesst sich ohne angeschlossenes Board im Browser
ansehen: `simulator/index.html` direkt oeffnen. Die Vorschau bildet das
800×480-Layout mit den 16 Pads nach. Pad-Layout und Farben in der HTML-Vorschau
muessen mit `src/GUI.cpp` synchron gehalten werden; die Vorschau rendert den
LVGL-Code nicht direkt. Ein Klick markiert ein Pad; **Vorschau zuruecksetzen**
setzt die Markierungen zurueck.

Die Vorschau bildet nur die Darstellung und Pad-Rueckmeldung ab. Sie fuehrt
weder die ESP32-Firmware noch die Audio- oder Touch-Hardware aus.

## Audio auf den Pads

PCM-WAV-Dateien 16-Bit koennen auf die Mikro-SD-Karte in den Ordner
`/soundboard` kopiert werden. Beim Druecken eines noch nicht belegten Pads
erscheint eine Auswahl der dort gefundenen WAV-Dateien. Die Zuordnung bleibt
nach einem Neustart erhalten.
