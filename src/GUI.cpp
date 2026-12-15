#include <lvgl.h>
#include "GUI.h"
#include "audio.h"

namespace gui {

namespace {

// Anzeigegeometrie und Raster beschreiben, wie die Elemente auf dem Panel
// angeordnet werden. Die Engine verwendet dieselbe Aufloesung fuer Touchgrenzen.
constexpr int SCREEN_WIDTH = 800;
constexpr int SCREEN_HEIGHT = 480;
constexpr int PAD_COLUMNS = 4;
constexpr int PAD_ROWS = 4;
constexpr int PAD_COUNT = PAD_COLUMNS * PAD_ROWS;

// Farben beschreiben ausschliesslich den sichtbaren Zustand der Oberflaeche:
// Hintergrund, normale Pad-Farbe, Textfarbe und optische Klick-Rueckmeldung.
constexpr uint32_t COLOR_BACKGROUND = 0x101820;
constexpr uint32_t COLOR_MAGENTA = 0xFF00CC;
constexpr uint32_t COLOR_WHITE = 0xF1F3E8;
constexpr uint32_t COLOR_PAD_TRIGGERED = 0xA30083;

// Der Hauptbildschirm und die einzelnen Buttons bleiben gespeichert, damit
// spaetere Engine-Aktionen gezielt deren Darstellung aendern koennen.
lv_obj_t* mainScreen = nullptr;
lv_obj_t* padButtons[PAD_COUNT] = {};
lv_obj_t* audioSelection = nullptr;
lv_obj_t* audioDropdown = nullptr;
lv_obj_t* audioSelectionCloseLayer = nullptr;
int audioSelectionPadIndex = -1;

// Erzeugt ein Pad-Element samt Layout und Beschriftung.
// Der Callback wird vom Engine-Modul bereitgestellt, damit die GUI keine
// Entscheidung darueber trifft, was ein Pad-Klick bewirken soll.
lv_obj_t* createPadButton(lv_obj_t* parent, int index, lv_event_cb_t callback) {
  // Einheitliche Abmessungen und Abstaende fuer das vier-mal-vier-Raster.
  constexpr int gap = 10;
  constexpr int padWidth = 180;
  constexpr int padHeight = 96;
  constexpr int startX = 20;
  constexpr int startY = 33;

  // Der lineare Index wird in Spalte und Zeile umgerechnet. Damit kann dieselbe
  // Erstellungsfunktion jedes Pad an seiner passenden Rasterposition platzieren.
  const int column = index % PAD_COLUMNS;
  const int row = index / PAD_COLUMNS;
  // Button als Kind des Bildschirms erstellen und Position/Groesse festlegen.
  lv_obj_t* button = lv_btn_create(parent);

  lv_obj_set_pos(
      button,
      startX + column * (padWidth + gap),
      startY + row * (padHeight + gap));
  lv_obj_set_size(button, padWidth, padHeight);

  // Normalfarbe, gedrueckte Farbe, Eckenradius und Rand des Buttons.
  lv_obj_set_style_bg_color(button, lv_color_hex(COLOR_MAGENTA), LV_PART_MAIN);
  lv_obj_set_style_bg_color(button, lv_color_hex(COLOR_PAD_TRIGGERED), LV_STATE_PRESSED);
  lv_obj_set_style_radius(button, 8, LV_PART_MAIN);
  lv_obj_set_style_border_width(button, 0, LV_PART_MAIN);

  // Beschriftung mit einbasierter, zweistelliger Padnummer erzeugen und
  // horizontal sowie vertikal mittig im Button ausrichten.
  lv_obj_t* label = lv_label_create(button);
  lv_label_set_text_fmt(label, "PAD %02d", index + 1);
  lv_obj_set_style_text_color(label, lv_color_hex(COLOR_WHITE), 0);
  lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_center(label);

  // Verknuepft den Klick mit dem vom Engine-Modul gelieferten Callback.
  // Der nullbasierte Index wird als Event-Nutzdatum gespeichert und spaeter
  // von der Engine wieder ausgelesen.
  lv_obj_add_event_cb(
      button,
      callback,
      LV_EVENT_CLICKED,
      reinterpret_cast<void*>(static_cast<intptr_t>(index)));

  // Rueckgabe ermoeglicht, den Button fuer spaetere Updates zu speichern.
  return button;
}

} // namespace

void handleAudioSelection(lv_event_t* event) {
  lv_obj_t* dropdown = lv_event_get_target(event);
  char selectedName[128] = {};
  lv_dropdown_get_selected_str(dropdown, selectedName, sizeof(selectedName));

  if (strcmp(selectedName, "Abbrechen") != 0 &&
      audioSelectionPadIndex >= 0) {
    if (audio::assignPad(audioSelectionPadIndex, selectedName)) {
      gui::showPadTriggered(audioSelectionPadIndex);
    }
  }

  if (audioSelection != nullptr) {
    lv_obj_del(audioSelection);
    audioSelection = nullptr;
    audioDropdown = nullptr;
  }
  if (audioSelectionCloseLayer != nullptr) {
    lv_obj_del(audioSelectionCloseLayer);
    audioSelectionCloseLayer = nullptr;
  }
  audioSelectionPadIndex = -1;
}

void closeAudioSelection() {
  if (audioSelection != nullptr) {
    lv_obj_del(audioSelection);
    audioSelection = nullptr;
    audioDropdown = nullptr;
  }
  if (audioSelectionCloseLayer != nullptr) {
    lv_obj_del(audioSelectionCloseLayer);
    audioSelectionCloseLayer = nullptr;
  }
  audioSelectionPadIndex = -1;
}

void handleAudioSelectionClosed(lv_event_t* event) {
  (void)event;
  closeAudioSelection();
}

void initGui(lv_event_cb_t padClickedCallback) {
  // Erstellt den sichtbaren Hauptbildschirm und setzt dessen Hintergrund.
  mainScreen = lv_obj_create(nullptr);
  lv_obj_set_size(mainScreen, SCREEN_WIDTH, SCREEN_HEIGHT);
  lv_obj_set_style_bg_color(
      mainScreen, lv_color_hex(COLOR_BACKGROUND), LV_PART_MAIN);
  // Bildschirmhintergrund deckend zeichnen und den Bildschirm aktivieren.
  lv_obj_set_style_bg_opa(mainScreen, LV_OPA_COVER, LV_PART_MAIN);
  lv_scr_load(mainScreen);

  // Die Pad-Anzahl und ihre Anordnung ergeben sich aus dem Raster.
  for (int i = 0; i < PAD_COUNT; ++i) {
    padButtons[i] = createPadButton(mainScreen, i, padClickedCallback);
  }

  // Zeigt den neu angelegten Bildschirm direkt an.
  lv_refr_now(lv_disp_get_default());
}

// Aktualisiert nur die Darstellung eines Pads; die Ausloeselogik liegt in engine.
void showPadTriggered(int padIndex) {
  // Ungueltige Indizes oder noch nicht angelegte Buttons duerfen nicht
  // fuer einen Arrayzugriff verwendet werden.
  if (padIndex < 0 || padIndex >= PAD_COUNT || padButtons[padIndex] == nullptr) {
    return;
  }

  // Vor jedem Klick wird die bisherige Auswahl entfernt. Wird dasselbe Pad
  // erneut angeklickt, wird es in diesem Schritt wieder aktiv angewählt.
  for (int i = 0; i < PAD_COUNT; ++i) {
    if (padButtons[i] != nullptr) {
      lv_obj_set_style_bg_color(
          padButtons[i], lv_color_hex(COLOR_MAGENTA), LV_PART_MAIN);
    }
  }

  // Die Engine meldet einen ausgeloesten Pad-Index; hier wird nur die Farbe
  // der entsprechenden Schaltflaeche als visuelle Rueckmeldung geaendert.
  lv_obj_set_style_bg_color(
      padButtons[padIndex], lv_color_hex(COLOR_PAD_TRIGGERED), LV_PART_MAIN);
}

void showAudioSelection(int padIndex) {
  if (padIndex < 0 || padIndex >= PAD_COUNT) return;

  if (audioSelection != nullptr) {
    lv_obj_del(audioSelection);
    audioSelection = nullptr;
    audioDropdown = nullptr;
  }
  if (audioSelectionCloseLayer != nullptr) {
    lv_obj_del(audioSelectionCloseLayer);
    audioSelectionCloseLayer = nullptr;
  }

  char fileOptions[1024] = "Abbrechen";
  char fileList[1024] = {};
  int fileCount = audio::listAudioFiles(fileList, sizeof(fileList));
  if (fileCount > 0) {
    strncat(fileOptions, "\n", sizeof(fileOptions) - strlen(fileOptions) - 1);
    strncat(fileOptions, fileList, sizeof(fileOptions) - strlen(fileOptions) - 1);
  }

  audioSelectionPadIndex = padIndex;
  audioSelectionCloseLayer = lv_obj_create(mainScreen);
  lv_obj_set_pos(audioSelectionCloseLayer, 0, 0);
  lv_obj_set_size(audioSelectionCloseLayer, SCREEN_WIDTH, SCREEN_HEIGHT);
  lv_obj_set_style_bg_opa(audioSelectionCloseLayer, LV_OPA_TRANSP, LV_PART_MAIN);
  lv_obj_set_style_border_width(audioSelectionCloseLayer, 0, LV_PART_MAIN);
  lv_obj_add_event_cb(
      audioSelectionCloseLayer,
      handleAudioSelectionClosed,
      LV_EVENT_CLICKED,
      nullptr);

  audioSelection = lv_obj_create(mainScreen);
  lv_obj_set_size(audioSelection, 360, 150);
  lv_obj_center(audioSelection);
  lv_obj_set_style_bg_color(
      audioSelection, lv_color_hex(COLOR_BACKGROUND), LV_PART_MAIN);
  lv_obj_set_style_border_width(audioSelection, 2, LV_PART_MAIN);
  lv_obj_set_style_border_color(
      audioSelection, lv_color_hex(COLOR_MAGENTA), LV_PART_MAIN);

  lv_obj_t* label = lv_label_create(audioSelection);
  lv_label_set_text_fmt(label, "Audio fuer PAD %02d waehlen", padIndex + 1);
  lv_obj_set_style_text_color(label, lv_color_hex(COLOR_WHITE), 0);
  lv_obj_align(label, LV_ALIGN_TOP_MID, 0, 10);

  lv_obj_t* closeButton = lv_btn_create(audioSelection);
  lv_obj_set_size(closeButton, 32, 32);
  lv_obj_align(closeButton, LV_ALIGN_TOP_RIGHT, -6, 6);
  lv_obj_set_style_bg_color(
      closeButton, lv_color_hex(COLOR_MAGENTA), LV_PART_MAIN);
  lv_obj_add_event_cb(
      closeButton,
      handleAudioSelectionClosed,
      LV_EVENT_CLICKED,
      nullptr);

  lv_obj_t* closeLabel = lv_label_create(closeButton);
  lv_label_set_text(closeLabel, "X");
  lv_obj_set_style_text_color(closeLabel, lv_color_hex(COLOR_WHITE), 0);
  lv_obj_center(closeLabel);

  audioDropdown = lv_dropdown_create(audioSelection);
  lv_dropdown_set_options(audioDropdown, fileOptions);
  lv_dropdown_set_dir(audioDropdown, LV_DIR_BOTTOM);
  lv_obj_set_size(audioDropdown, 320, 42);
  lv_obj_align(audioDropdown, LV_ALIGN_BOTTOM_MID, 0, -20);
  lv_obj_set_style_bg_color(
      audioDropdown, lv_color_hex(COLOR_MAGENTA), LV_PART_MAIN);
  lv_obj_add_event_cb(
      audioDropdown,
      handleAudioSelection,
      LV_EVENT_VALUE_CHANGED,
      nullptr);
}

} // namespace gui