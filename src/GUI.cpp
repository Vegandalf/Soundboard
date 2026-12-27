#include <lvgl.h>
#include <cstdio>
#include <cstring>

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
constexpr lv_style_selector_t PRESSED_MAIN_SELECTOR =
    static_cast<lv_style_selector_t>(LV_PART_MAIN) |
    static_cast<lv_style_selector_t>(LV_STATE_PRESSED);

// Farben beschreiben Hintergrund, Text und die sechs Pad-Farboptionen.
constexpr uint32_t COLOR_BACKGROUND = 0x101820;
constexpr uint32_t COLOR_MAGENTA = 0xFF00CC;
constexpr uint32_t COLOR_WHITE = 0xF1F3E8;
constexpr uint32_t PAD_COLOR_VALUES[] = {
    COLOR_MAGENTA, 0xE53935, 0xFDD835, 0x43A047, 0x1E88E5, 0xFFFFFF};

// Der Hauptbildschirm und die einzelnen Buttons bleiben gespeichert, damit
// spaetere Engine-Aktionen gezielt deren Darstellung aendern koennen.
lv_obj_t* mainScreen = nullptr;
lv_obj_t* padButtons[PAD_COUNT] = {};
lv_obj_t* padLabels[PAD_COUNT] = {};
lv_obj_t* padColorButtons[audio::PAD_COLOR_COUNT] = {};
lv_obj_t* audioSelection = nullptr;
lv_obj_t* audioSelectionCloseLayer = nullptr;
lv_obj_t* padSettings = nullptr;
lv_obj_t* nameTextArea = nullptr;
lv_obj_t* nameKeyboard = nullptr;
lv_obj_t* nameStatusLabel = nullptr;
int activeDialogPadIndex = -1;
int highlightedPadIndex = -1;
bool selectionReturnsToSettings = false;

void updatePadLabel(int padIndex) {
  if (padIndex < 0 || padIndex >= PAD_COUNT || padLabels[padIndex] == nullptr) {
    return;
  }

  char name[audio::PAD_NAME_BUFFER_SIZE] = {};
  if (audio::getPadName(padIndex, name, sizeof(name))) {
    lv_label_set_text(padLabels[padIndex], name);
  }
}

lv_color_t padColorValue(audio::PadColor color) {
  const size_t index = static_cast<size_t>(color);
  return lv_color_hex(
      PAD_COLOR_VALUES[index < audio::PAD_COLOR_COUNT ? index : 0]);
}

uint32_t padLabelColor(audio::PadColor color) {
  return color == audio::PadColor::Yellow || color == audio::PadColor::White
             ? COLOR_BACKGROUND
             : COLOR_WHITE;
}

void updatePadColorButtonStyles(audio::PadColor selectedColor) {
  for (size_t i = 0; i < audio::PAD_COLOR_COUNT; ++i) {
    if (padColorButtons[i] == nullptr) continue;

    const audio::PadColor color = static_cast<audio::PadColor>(i);
    const bool selected = color == selectedColor;
    const lv_color_t borderColor = lv_color_hex(
        selected ? padLabelColor(color) : COLOR_BACKGROUND);
    lv_obj_set_style_border_width(
        padColorButtons[i], selected ? 3 : 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(
        padColorButtons[i], borderColor, LV_PART_MAIN);
  }
}

void updatePadStyle(int padIndex) {
  if (padIndex < 0 || padIndex >= PAD_COUNT || padButtons[padIndex] == nullptr) {
    return;
  }

  const audio::PadColor color = audio::getPadColor(padIndex);
  lv_obj_set_style_bg_color(
      padButtons[padIndex], padColorValue(color), LV_PART_MAIN);
  lv_obj_set_style_bg_color(
      padButtons[padIndex], padColorValue(color),
      PRESSED_MAIN_SELECTOR);
  lv_obj_set_style_border_width(
      padButtons[padIndex], highlightedPadIndex == padIndex ? 3 : 0,
      LV_PART_MAIN);
  if (padLabels[padIndex] != nullptr) {
    lv_obj_set_style_text_color(
        padLabels[padIndex], lv_color_hex(padLabelColor(color)), 0);
  }
}

void closeDialogs() {
  if (nameKeyboard != nullptr) {
    lv_obj_del(nameKeyboard);
    nameKeyboard = nullptr;
  }
  nameTextArea = nullptr;
  nameStatusLabel = nullptr;
  if (audioSelection != nullptr) {
    lv_obj_del(audioSelection);
    audioSelection = nullptr;
  }
  if (padSettings != nullptr) {
    lv_obj_del(padSettings);
    padSettings = nullptr;
  }
  for (size_t i = 0; i < audio::PAD_COLOR_COUNT; ++i) {
    padColorButtons[i] = nullptr;
  }
  if (audioSelectionCloseLayer != nullptr) {
    lv_obj_del(audioSelectionCloseLayer);
    audioSelectionCloseLayer = nullptr;
  }
  activeDialogPadIndex = -1;
  selectionReturnsToSettings = false;
}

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

  // Pad-Farbe sowie Form und Rand der Schaltflaeche.
  const audio::PadColor color = audio::getPadColor(index);
  lv_obj_set_style_bg_color(button, padColorValue(color), LV_PART_MAIN);
  lv_obj_set_style_bg_color(
      button, padColorValue(color), PRESSED_MAIN_SELECTOR);
  lv_obj_set_style_radius(button, 8, LV_PART_MAIN);
  lv_obj_set_style_border_width(button, 0, LV_PART_MAIN);
  lv_obj_set_style_border_width(button, 2, LV_STATE_PRESSED);
  lv_obj_set_style_border_color(
      button, lv_color_hex(COLOR_BACKGROUND), LV_PART_MAIN);
  lv_obj_set_style_border_color(
      button, lv_color_hex(COLOR_BACKGROUND), LV_STATE_PRESSED);

  // Zeigt den gespeicherten Namen oder die Standard-Padnummer an.
  lv_obj_t* label = lv_label_create(button);
  char name[audio::PAD_NAME_BUFFER_SIZE] = {};
  if (!audio::getPadName(index, name, sizeof(name))) {
    snprintf(name, sizeof(name), "PAD %02d", index + 1);
  }
  lv_label_set_text(label, name);
  lv_obj_set_width(label, padWidth - 16);
  lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
  lv_obj_set_style_text_color(label, lv_color_hex(padLabelColor(color)), 0);
  lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_center(label);
  padLabels[index] = label;

  // Verknuepft kurze und lange Druecke mit getrennten LVGL-Ereignissen.
  // Der nullbasierte Index wird als Event-Nutzdatum gespeichert und spaeter
  // von der Engine wieder ausgelesen.
  lv_obj_add_event_cb(
      button,
      callback,
      LV_EVENT_SHORT_CLICKED,
      reinterpret_cast<void*>(static_cast<intptr_t>(index)));
  lv_obj_add_event_cb(
      button,
      callback,
      LV_EVENT_LONG_PRESSED,
      reinterpret_cast<void*>(static_cast<intptr_t>(index)));

  // Rueckgabe ermoeglicht, den Button fuer spaetere Updates zu speichern.
  return button;
}

} // namespace

void handleAudioSelection(lv_event_t* event) {
  lv_obj_t* dropdown = lv_event_get_target(event);
  char selectedName[128] = {};
  lv_dropdown_get_selected_str(dropdown, selectedName, sizeof(selectedName));

  const int padIndex = activeDialogPadIndex;
  const bool returnToSettings = selectionReturnsToSettings;
  const bool selectedFile =
      padIndex >= 0 && strcmp(selectedName, "Abbrechen") != 0;
  const bool assigned =
      selectedFile && audio::assignPad(padIndex, selectedName);

  closeDialogs();
  if (padIndex >= 0 && assigned) updatePadLabel(padIndex);
  if (returnToSettings && padIndex >= 0) {
    showPadSettings(padIndex);
  } else if (assigned) {
    showPadTriggered(padIndex);
  }
}

void handleDialogClosed(lv_event_t* event) {
  (void)event;
  closeDialogs();
}

void handleNameTextArea(lv_event_t* event) {
  (void)event;
  if (nameKeyboard == nullptr || nameTextArea == nullptr) return;

  lv_keyboard_set_textarea(nameKeyboard, nameTextArea);
  lv_obj_clear_flag(nameKeyboard, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_foreground(nameKeyboard);
}

void handleNameKeyboard(lv_event_t* event) {
  const lv_event_code_t code = lv_event_get_code(event);
  if (code != LV_EVENT_READY && code != LV_EVENT_CANCEL) return;
  if (nameKeyboard == nullptr) return;

  lv_keyboard_set_textarea(nameKeyboard, nullptr);
  lv_obj_add_flag(nameKeyboard, LV_OBJ_FLAG_HIDDEN);
}

void handlePadSettingsSave(lv_event_t* event) {
  (void)event;
  if (activeDialogPadIndex < 0 || nameTextArea == nullptr ||
      nameStatusLabel == nullptr) {
    return;
  }

  if (!audio::setPadName(
          activeDialogPadIndex, lv_textarea_get_text(nameTextArea))) {
    lv_label_set_text(nameStatusLabel, "Name konnte nicht gespeichert werden");
    return;
  }

  updatePadLabel(activeDialogPadIndex);
  lv_label_set_text(nameStatusLabel, "");
}

void handlePadColorSelected(lv_event_t* event) {
  if (activeDialogPadIndex < 0 || nameStatusLabel == nullptr) return;

  const intptr_t selected = reinterpret_cast<intptr_t>(
      lv_event_get_user_data(event));
  if (selected < 0 || selected >= audio::PAD_COLOR_COUNT) {
    lv_label_set_text(nameStatusLabel, "Ungueltige Farbe");
    return;
  }

  const audio::PadColor color = static_cast<audio::PadColor>(selected);
  if (!audio::setPadColor(activeDialogPadIndex, color)) {
    updatePadColorButtonStyles(
        audio::getPadColor(activeDialogPadIndex));
    lv_label_set_text(nameStatusLabel, "Farbe konnte nicht gespeichert werden");
    return;
  }

  updatePadStyle(activeDialogPadIndex);
  updatePadColorButtonStyles(color);
  lv_label_set_text(nameStatusLabel, "");
}

void handleAudioFileButton(lv_event_t* event) {
  (void)event;
  if (activeDialogPadIndex >= 0) {
    showAudioSelection(activeDialogPadIndex, true);
  }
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

  highlightedPadIndex = padIndex;
  for (int i = 0; i < PAD_COUNT; ++i) {
    updatePadStyle(i);
  }
}

void showAudioSelection(int padIndex, bool returnToSettings) {
  if (padIndex < 0 || padIndex >= PAD_COUNT) return;

  closeDialogs();

  char fileOptions[1024] = "Abbrechen";
  char fileList[1024] = {};
  int fileCount = audio::listAudioFiles(fileList, sizeof(fileList));
  if (fileCount > 0) {
    strncat(fileOptions, "\n", sizeof(fileOptions) - strlen(fileOptions) - 1);
    strncat(fileOptions, fileList, sizeof(fileOptions) - strlen(fileOptions) - 1);
  }

  activeDialogPadIndex = padIndex;
  selectionReturnsToSettings = returnToSettings;
  audioSelectionCloseLayer = lv_obj_create(mainScreen);
  lv_obj_set_pos(audioSelectionCloseLayer, 0, 0);
  lv_obj_set_size(audioSelectionCloseLayer, SCREEN_WIDTH, SCREEN_HEIGHT);
  lv_obj_set_style_bg_opa(audioSelectionCloseLayer, LV_OPA_TRANSP, LV_PART_MAIN);
  lv_obj_set_style_border_width(audioSelectionCloseLayer, 0, LV_PART_MAIN);
  lv_obj_add_event_cb(
      audioSelectionCloseLayer,
      handleDialogClosed,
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
      handleDialogClosed,
      LV_EVENT_CLICKED,
      nullptr);

  lv_obj_t* closeLabel = lv_label_create(closeButton);
  lv_label_set_text(closeLabel, "X");
  lv_obj_set_style_text_color(closeLabel, lv_color_hex(COLOR_WHITE), 0);
  lv_obj_center(closeLabel);

  lv_obj_t* audioDropdown = lv_dropdown_create(audioSelection);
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

void showPadSettings(int padIndex) {
  if (padIndex < 0 || padIndex >= PAD_COUNT) return;

  closeDialogs();
  activeDialogPadIndex = padIndex;

  audioSelectionCloseLayer = lv_obj_create(mainScreen);
  lv_obj_set_pos(audioSelectionCloseLayer, 0, 0);
  lv_obj_set_size(audioSelectionCloseLayer, SCREEN_WIDTH, SCREEN_HEIGHT);
  lv_obj_set_style_bg_opa(audioSelectionCloseLayer, LV_OPA_TRANSP, LV_PART_MAIN);
  lv_obj_set_style_border_width(audioSelectionCloseLayer, 0, LV_PART_MAIN);
  lv_obj_add_event_cb(
      audioSelectionCloseLayer,
      handleDialogClosed,
      LV_EVENT_CLICKED,
      nullptr);

  padSettings = lv_obj_create(mainScreen);
  lv_obj_set_size(padSettings, 440, 280);
  lv_obj_align(padSettings, LV_ALIGN_TOP_MID, 0, 0);
  lv_obj_set_style_bg_color(
      padSettings, lv_color_hex(COLOR_BACKGROUND), LV_PART_MAIN);
  lv_obj_set_style_border_width(padSettings, 2, LV_PART_MAIN);
  lv_obj_set_style_border_color(
      padSettings, lv_color_hex(COLOR_MAGENTA), LV_PART_MAIN);

  lv_obj_t* title = lv_label_create(padSettings);
  lv_label_set_text_fmt(title, "PAD %02d bearbeiten", padIndex + 1);
  lv_obj_set_style_text_color(title, lv_color_hex(COLOR_WHITE), 0);
  lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 10);

  lv_obj_t* closeButton = lv_btn_create(padSettings);
  lv_obj_set_size(closeButton, 32, 32);
  lv_obj_align(closeButton, LV_ALIGN_TOP_RIGHT, -6, 6);
  lv_obj_set_style_bg_color(
      closeButton, lv_color_hex(COLOR_MAGENTA), LV_PART_MAIN);
  lv_obj_add_event_cb(
      closeButton, handleDialogClosed, LV_EVENT_CLICKED, nullptr);

  lv_obj_t* closeLabel = lv_label_create(closeButton);
  lv_label_set_text(closeLabel, "X");
  lv_obj_set_style_text_color(closeLabel, lv_color_hex(COLOR_WHITE), 0);
  lv_obj_center(closeLabel);

  nameTextArea = lv_textarea_create(padSettings);
  lv_obj_set_size(nameTextArea, 390, 36);
  lv_obj_align(nameTextArea, LV_ALIGN_TOP_MID, 0, 40);
  lv_textarea_set_one_line(nameTextArea, true);
  lv_textarea_set_max_length(nameTextArea, audio::PAD_NAME_MAX_LENGTH);
  lv_textarea_set_placeholder_text(nameTextArea, "Pad-Name");
  char currentName[audio::PAD_NAME_BUFFER_SIZE] = {};
  audio::getPadName(padIndex, currentName, sizeof(currentName));
  lv_textarea_set_text(nameTextArea, currentName);
  lv_obj_add_event_cb(
      nameTextArea, handleNameTextArea, LV_EVENT_CLICKED, nullptr);

  lv_obj_t* saveButton = lv_btn_create(padSettings);
  lv_obj_set_size(saveButton, 180, 34);
  lv_obj_align(saveButton, LV_ALIGN_TOP_MID, 0, 82);
  lv_obj_set_style_bg_color(
      saveButton, lv_color_hex(COLOR_MAGENTA), LV_PART_MAIN);
  lv_obj_add_event_cb(
      saveButton, handlePadSettingsSave, LV_EVENT_CLICKED, nullptr);

  lv_obj_t* saveLabel = lv_label_create(saveButton);
  lv_label_set_text(saveLabel, "Namen speichern");
  lv_obj_set_style_text_color(saveLabel, lv_color_hex(COLOR_WHITE), 0);
  lv_obj_center(saveLabel);

  nameStatusLabel = lv_label_create(padSettings);
  lv_label_set_text(nameStatusLabel, "");
  lv_obj_set_style_text_color(nameStatusLabel, lv_color_hex(COLOR_WHITE), 0);
  lv_obj_align(nameStatusLabel, LV_ALIGN_TOP_MID, 0, 120);

  constexpr int colorButtonSize = 42;
  constexpr int colorButtonGap = 8;
  constexpr int colorButtonRowWidth =
      audio::PAD_COLOR_COUNT * colorButtonSize +
      (audio::PAD_COLOR_COUNT - 1) * colorButtonGap;
  const audio::PadColor padColor = audio::getPadColor(padIndex);
  for (size_t i = 0; i < audio::PAD_COLOR_COUNT; ++i) {
    const audio::PadColor color = static_cast<audio::PadColor>(i);
    lv_obj_t* colorButton = lv_btn_create(padSettings);
    padColorButtons[i] = colorButton;
    lv_obj_set_size(colorButton, colorButtonSize, 32);
    lv_obj_set_pos(
        colorButton,
        (440 - colorButtonRowWidth) / 2 +
            static_cast<int>(i) * (colorButtonSize + colorButtonGap),
        150);
    lv_obj_set_style_bg_color(
        colorButton, padColorValue(color), LV_PART_MAIN);
    lv_obj_set_style_bg_color(
        colorButton, padColorValue(color), PRESSED_MAIN_SELECTOR);
    lv_obj_set_style_radius(colorButton, 5, LV_PART_MAIN);
    lv_obj_set_style_border_width(colorButton, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(
        colorButton, lv_color_hex(COLOR_BACKGROUND), LV_PART_MAIN);
    lv_obj_add_event_cb(
        colorButton,
        handlePadColorSelected,
        LV_EVENT_CLICKED,
        reinterpret_cast<void*>(static_cast<intptr_t>(i)));
  }
  updatePadColorButtonStyles(padColor);

  lv_obj_t* audioCaption = lv_label_create(padSettings);
  lv_label_set_text(audioCaption, "Audiodatei");
  lv_obj_set_style_text_color(audioCaption, lv_color_hex(COLOR_WHITE), 0);
  lv_obj_align(audioCaption, LV_ALIGN_TOP_LEFT, 16, 203);

  lv_obj_t* audioButton = lv_btn_create(padSettings);
  lv_obj_set_size(audioButton, 390, 42);
  lv_obj_align(audioButton, LV_ALIGN_TOP_MID, 0, 222);
  lv_obj_set_style_bg_color(
      audioButton, lv_color_hex(COLOR_MAGENTA), LV_PART_MAIN);
  lv_obj_add_event_cb(
      audioButton, handleAudioFileButton, LV_EVENT_CLICKED, nullptr);

  char fileName[128] = {};
  lv_obj_t* audioLabel = lv_label_create(audioButton);
  lv_label_set_text(
      audioLabel,
      audio::getPadAudioName(padIndex, fileName, sizeof(fileName))
          ? fileName
          : "Keine Audiodatei");
  lv_obj_set_size(audioLabel, 360, 22);
  lv_label_set_long_mode(audioLabel, LV_LABEL_LONG_DOT);
  lv_obj_set_style_text_color(audioLabel, lv_color_hex(COLOR_WHITE), 0);
  lv_obj_center(audioLabel);

  nameKeyboard = lv_keyboard_create(mainScreen);
  lv_obj_set_size(nameKeyboard, SCREEN_WIDTH, 200);
  lv_obj_align(nameKeyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_obj_add_flag(nameKeyboard, LV_OBJ_FLAG_HIDDEN);
  lv_obj_add_event_cb(
      nameKeyboard, handleNameKeyboard, LV_EVENT_READY, nullptr);
  lv_obj_add_event_cb(
      nameKeyboard, handleNameKeyboard, LV_EVENT_CANCEL, nullptr);
}

} // namespace gui