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

## Audio auf den Pads

Die MicroSD-Karte muss mit FAT32 formatiert sein. Im Ordner `/soundboard` werden
diese Dateien mit einem oder zwei Kanaelen unterstuetzt:

- `.wav`: unkomprimiertes PCM mit 16 Bit
- `.mp3`: MPEG Layer III mit konstanter oder variabler Bitrate, ab 16 kHz
  Abtastrate

Beim kurzen Druecken eines noch nicht belegten Pads erscheint die Auswahl der
Audiodateien in diesem Ordner. Dieselbe Datei kann mehreren Pads zugewiesen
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

Bei belegten Pads oeffnet **Zuschneiden** in den Einstellungen einen Dialog, in
dem sich Start und Ende des Sounds festlegen lassen: grob ueber den Schieberegler,
fein ueber die Plus- und Minustasten (10 ms, gehalten 100 ms). **Anhoeren** spielt
den Ausschnitt zur Probe, uebernommen wird er erst mit **Speichern**. Die Datei auf
der Karte bleibt unveraendert; der Ausschnitt gilt nur fuer dieses Pad und wird
zurueckgesetzt, sobald dem Pad eine andere Datei zugewiesen wird.

Wischen nach links blaettert zur naechsten Seite mit 16 weiteren Pads; auf der
letzten Seite entsteht dabei eine neue. Wischen nach rechts blaettert zurueck.
Moeglich sind bis zu 3 Seiten. Eine neue Seite bleibt nur dann ueber einen
Neustart hinweg bestehen, wenn mindestens eines ihrer Pads eingerichtet wurde.

Waehrend ein Sound laeuft, zeigt ein Balken unten auf dem Pad den Fortschritt, bei
zugeschnittenen Sounds bezogen auf den Ausschnitt. Darueber steht die Restzeit, bei
einer Schleife stattdessen "Schleife".

**Alles stopp** unten links blendet alle Sounds innerhalb von 0,3 Sekunden aus.

Bis zu vier Sounds spielen gleichzeitig. Pausierte zaehlen mit. Beim
fuenften endet zuerst ein pausierter, sonst der aelteste. Werden
mehrere laute Sounds zusammen zu laut, senkt die Firmware die Lautstaerke kurz ab,
statt zu verzerren.

Der **Modus** in den Pad-Einstellungen legt fest, was ein erneuter kurzer Druck auf
ein spielendes Pad bewirkt; jeder Druck auf die Schaltflaeche waehlt den naechsten:

- **Stopp**: beendet den Sound.
- **Neustart**: spielt ihn von vorn.
- **Schleife**: Der Sound wiederholt sich endlos, bis er durch einen Druck endet.
- **Pause**: haelt den Sound an; der naechste Druck spielt an derselben Stelle weiter.
  **Alles stopp** beendet auch pausierte Sounds, danach beginnt das Pad von vorn.

Die **Blende** (aus, 1 s oder 3 s) blendet den Sound am Anfang ein sowie am Ende und
beim Stoppen aus. Auch ohne Blende wird beim Stoppen und an Schnittkanten einige
Millisekunden lang geglaettet, damit es nicht knackt.

Die **Lautstaerke** laesst sich je Pad von 10 bis 200 % einstellen, auch waehrend der
Sound laeuft. Ueber 100 % werden laute Stellen bei Bedarf begrenzt.

**Tauschen** und **Kopieren** schliessen das Menue; der naechste kurze Druck waehlt das
Ziel-Pad, auch auf einer anderen Seite. Laufende Sounds spielen beim Tauschen weiter.
Ein belegtes Ziel wird beim Kopieren erst nach einem zweiten Druck ueberschrieben. Ein
Druck auf das urspruengliche Pad bricht ab.

**Leeren** setzt nach einer Rueckfrage alle Einstellungen des Pads zurueck. Die Datei
auf der Karte bleibt erhalten.

### Sounds per WLAN uebertragen

**WLAN** unten rechts schaltet ein eigenes Funknetz "Soundboard" ein und zeigt das
Passwort an; es wird beim ersten Mal zufaellig erzeugt und bleibt danach gleich. Der
Ordner `/soundboard` der Karte ist dann als Netzlaufwerk (WebDAV) erreichbar:

- Linux: im Dateimanager `webdav://192.168.4.1` (KDE) oder `dav://192.168.4.1` (GNOME)
- Windows: im Explorer "Netzlaufwerk verbinden" mit `http://192.168.4.1`
- Mac: im Finder "Mit Server verbinden" mit `http://192.168.4.1`

Dateien lassen sich dort hinzufuegen, ersetzen, umbenennen und loeschen, Unterordner
gibt es nicht. Namen duerfen hoechstens 115 Bytes lang sein (Umlaute zaehlen doppelt).
Windows uebertraegt ohne Umstellung nur Dateien bis etwa 50 MB. Wird eine Datei
umbenannt, muss sie dem Pad neu zugewiesen werden.

Solange das WLAN laeuft, spielt das Soundboard nichts ab. **Beenden** schaltet das
WLAN wieder aus und bricht einen laufenden Upload ab.

### Namen

Dateinamen und Pad-Namen koennen Umlaute, ß und westeuropaeische Akzente enthalten.

Die Ausgabe ist mono: Linker und rechter Kanal werden gemischt und liegen auf beiden
Ausgaengen des DAC. So genuegt es, nur einen davon anzuschliessen.

### PCM5102A-DAC anschliessen

Die Firmware gibt die folgende I2S-Belegung fuer den externen PCM5102A aus:

| ESP32-S3-Touch-LCD-7 | PCM5102A-Modul |
| --- | --- |
| UART2, RXD (GPIO 44, I2S BCK) | BCK / BCLK |
| UART2, TXD (GPIO 43, I2S LCK) | LCK / LRCK / WS |
| Sensor AD, AD (GPIO 6, I2S DIN) | DIN |
| GND | GND |
| GND | SCK |
| GND | FMT |
| 3.3 V | XMT / XSMT |

Der UART-Schalter auf dem Board muss zum Abspielen auf **UART2** stehen, zum
Flashen auf **UART1**. Nach dem ersten abgespielten Sound endet das Protokoll ueber
USB bis zum naechsten Neustart, weil der Ton dieselben Pins verwendet. GPIO 15 und
16 sind ungeeignet, weil dort der RS485-Baustein des Boards angeschlossen ist.

Die Versorgungsspannung des DAC-Moduls ist nicht in der Firmware festgelegt;
hierfuer die Spezifikation des verwendeten PCM5102A-Moduls beachten.
