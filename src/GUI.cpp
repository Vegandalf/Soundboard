#include <lvgl.h>
#include <cstdio>
#include <cstring>
#include <string>

#include "GUI.h"
#include "audio.h"
#include "transfer.h"

namespace gui {

namespace {

// Anzeigegeometrie und Raster beschreiben, wie die Elemente auf dem Panel
// angeordnet werden. Die Engine verwendet dieselbe Aufloesung fuer Touchgrenzen.
constexpr int SCREEN_WIDTH = 800;
constexpr int SCREEN_HEIGHT = 480;
constexpr int PAD_COLUMNS = 4;
constexpr int PAD_ROWS = 4;
constexpr int PAD_COUNT = PAD_COLUMNS * PAD_ROWS;
static_assert(PAD_COUNT == audio::PADS_PER_PAGE);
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
// Dieselben 16 Buttons zeigen nacheinander die Pads aller Seiten.
int currentPage = 0;
lv_obj_t* pageLabel = nullptr;
lv_obj_t* padButtons[PAD_COUNT] = {};
lv_obj_t* padLabels[PAD_COUNT] = {};
lv_obj_t* padColorButtons[audio::PAD_COLOR_COUNT] = {};
// Bildschirmfuellende Ebene hinter dem offenen Dialog; enthaelt all seine Elemente.
lv_obj_t* dialogLayer = nullptr;
lv_obj_t* nameTextArea = nullptr;
lv_obj_t* nameKeyboard = nullptr;
lv_obj_t* nameStatusLabel = nullptr;
lv_obj_t* trimSlider = nullptr;
lv_obj_t* trimStartLabel = nullptr;
lv_obj_t* trimEndLabel = nullptr;
lv_obj_t* trimStatusLabel = nullptr;
// Fortschrittsbalken der sichtbaren Pads. Ein Pad hat nur einen, solange es spielt.
constexpr int PROGRESS_WIDTH = 156;
lv_obj_t* progressBars[PAD_COUNT] = {};
// Darueber steht die Restzeit; shownSeconds vermeidet unnoetiges Neuzeichnen.
lv_obj_t* timeLabels[PAD_COUNT] = {};
int shownSeconds[PAD_COUNT] = {};
int activeDialogPadIndex = -1;
// Der erste Druck auf "Pad leeren" fragt nur nach.
bool clearRequested = false;
lv_obj_t* volumeLabel = nullptr;
int editedVolume = audio::VOLUME_DEFAULT;

// Laufendes Tauschen oder Kopieren: Quelle und beim Kopieren das belegte Ziel, das
// ein zweiter Druck ueberschreibt.
enum class PadAction { None, Swap, Copy };
PadAction padAction = PadAction::None;
int actionSource = -1;
int overwriteTarget = -1;
bool selectionReturnsToSettings = false;
lv_timer_t* transferTimer = nullptr;

// Der Zuschnitt wird in Schritten von 10 ms bearbeitet.
constexpr int TRIM_STEP_MS = 10;
constexpr int TRIM_MIN_STEPS = 5;
// Schrittweite, solange eine Plus- oder Minustaste gehalten wird.
constexpr int TRIM_HOLD_STEPS = 10;
int trimLength = 0;
int trimStart = 0;
int trimEnd = 0;

// Gemeinsame Akzentfarbe der Dialoge. Sie folgt der Farbe des bearbeiteten Pads;
// Beschriftungen erben die Textfarbe von ihrer Schaltflaeche.
lv_style_t accentStyle;
lv_style_t accentBorderStyle;

// Deutsche Tastatur; die Sondertasten entsprechen der Tastatur von LVGL.
const char* KEYBOARD_LOWER[] = {
    "1#", "q", "w", "e", "r", "t", "z", "u", "i", "o", "p", "ü", LV_SYMBOL_BACKSPACE, "\n",
    "ABC", "a", "s", "d", "f", "g", "h", "j", "k", "l", "ö", "ä", LV_SYMBOL_NEW_LINE, "\n",
    "_", "-", "y", "x", "c", "v", "b", "n", "m", "ß", ".", ",", ":", "\n",
    LV_SYMBOL_KEYBOARD, LV_SYMBOL_LEFT, " ", LV_SYMBOL_RIGHT, LV_SYMBOL_OK, ""};
const char* KEYBOARD_UPPER[] = {
    "1#", "Q", "W", "E", "R", "T", "Z", "U", "I", "O", "P", "Ü", LV_SYMBOL_BACKSPACE, "\n",
    "abc", "A", "S", "D", "F", "G", "H", "J", "K", "L", "Ö", "Ä", LV_SYMBOL_NEW_LINE, "\n",
    "_", "-", "Y", "X", "C", "V", "B", "N", "M", "ß", ".", ",", ":", "\n",
    LV_SYMBOL_KEYBOARD, LV_SYMBOL_LEFT, " ", LV_SYMBOL_RIGHT, LV_SYMBOL_OK, ""};
// Tastenbreiten; Sondertasten sind hervorgehoben und wiederholen sich nicht.
constexpr lv_btnmatrix_ctrl_t KEY_SPECIAL = LV_KEYBOARD_CTRL_BTN_FLAGS;
constexpr lv_btnmatrix_ctrl_t KEY_MARKED = LV_BTNMATRIX_CTRL_CHECKED;
constexpr lv_btnmatrix_ctrl_t KEYBOARD_KEYS[] = {
    KEY_SPECIAL | 5, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, KEY_MARKED | 7,
    KEY_SPECIAL | 6, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, KEY_MARKED | 7,
    KEY_MARKED | 1, KEY_MARKED | 1, 1, 1, 1, 1, 1, 1, 1, 1,
    KEY_MARKED | 1, KEY_MARKED | 1, KEY_MARKED | 1,
    KEY_SPECIAL | 2, KEY_MARKED | 2, 6, KEY_MARKED | 2, KEY_SPECIAL | 2};

// Position eines Pads auf der sichtbaren Seite oder -1.
int visibleSlot(int padIndex) {
  const int slot = padIndex - currentPage * PAD_COUNT;
  return padIndex >= 0 && slot >= 0 && slot < PAD_COUNT ? slot : -1;
}

void updatePadLabel(int padIndex) {
  const int slot = visibleSlot(padIndex);
  if (slot < 0) return;

  char name[audio::PAD_NAME_BUFFER_SIZE] = {};
  if (audio::getPadName(padIndex, name, sizeof(name))) {
    lv_label_set_text(padLabels[slot], name);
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

void updateDialogAccent(audio::PadColor color) {
  lv_style_set_bg_color(&accentStyle, padColorValue(color));
  lv_style_set_text_color(&accentStyle, lv_color_hex(padLabelColor(color)));
  lv_style_set_border_color(&accentBorderStyle, padColorValue(color));
  // Aktualisiert bereits geoeffnete Dialoge.
  lv_obj_report_style_change(&accentStyle);
  lv_obj_report_style_change(&accentBorderStyle);
}

void updatePadStyle(int padIndex) {
  const int slot = visibleSlot(padIndex);
  if (slot < 0) return;

  lv_obj_t* button = padButtons[slot];
  const audio::PadColor color = audio::getPadColor(padIndex);
  lv_obj_set_style_bg_color(button, padColorValue(color), LV_PART_MAIN);
  lv_obj_set_style_bg_color(button, padColorValue(color), PRESSED_MAIN_SELECTOR);
  lv_obj_set_style_border_width(
      button, progressBars[slot] != nullptr ? 3 : 0, LV_PART_MAIN);
  const lv_color_t labelColor = lv_color_hex(padLabelColor(color));
  lv_obj_set_style_text_color(padLabels[slot], labelColor, 0);
  if (progressBars[slot] != nullptr) {
    lv_obj_set_style_bg_color(progressBars[slot], labelColor, LV_PART_MAIN);
    lv_obj_set_style_bg_color(progressBars[slot], labelColor, LV_PART_INDICATOR);
    lv_obj_set_style_text_color(timeLabels[slot], labelColor, 0);
  }
}

void showRemainingTime(int slot) {
  const int padIndex = currentPage * PAD_COUNT + slot;
  constexpr int loopText = -2;
  constexpr int pauseText = -3;
  const int32_t remainingMs = audio::getPadRemainingMs(padIndex);
  const int seconds = audio::isPadPaused(padIndex) ? pauseText
                      : audio::getPadMode(padIndex) == audio::PadMode::Loop ? loopText
                      : remainingMs < 0 ? -1
                                        : (remainingMs + 999) / 1000;
  if (seconds == shownSeconds[slot]) return;
  shownSeconds[slot] = seconds;

  lv_obj_t* label = timeLabels[slot];
  if (seconds == loopText) {
    lv_label_set_text(label, "Schleife");
  } else if (seconds == pauseText) {
    lv_label_set_text(label, LV_SYMBOL_PAUSE " Pause");
  } else if (seconds < 0) {
    lv_label_set_text(label, "");
  } else if (seconds < 3600) {
    lv_label_set_text_fmt(label, "noch %d:%02d", seconds / 60, seconds % 60);
  } else {
    lv_label_set_text_fmt(label, "noch %d:%02d:%02d", seconds / 3600,
                          seconds / 60 % 60, seconds % 60);
  }
}

// Zeigt Rand, Restzeit und Fortschrittsbalken eines spielenden Pads oder entfernt sie.
// progress ist -1, wenn das Pad nicht spielt.
void updatePadProgress(int slot, int progress) {
  lv_obj_t*& bar = progressBars[slot];
  if ((progress >= 0) != (bar != nullptr)) {
    if (bar != nullptr) {
      lv_obj_del(bar);
      lv_obj_del(timeLabels[slot]);
      bar = timeLabels[slot] = nullptr;
    } else {
      // Ein Schritt je Pixel: Neu gezeichnet wird nur bei sichtbarer Aenderung.
      bar = lv_bar_create(padButtons[slot]);
      lv_obj_set_size(bar, PROGRESS_WIDTH, 8);
      lv_obj_align(bar, LV_ALIGN_BOTTOM_MID, 0, 0);
      lv_bar_set_range(bar, 0, PROGRESS_WIDTH);
      lv_obj_set_style_bg_opa(bar, LV_OPA_30, LV_PART_MAIN);
      // Beruehrungen gehen an das Pad darunter.
      lv_obj_clear_flag(bar, LV_OBJ_FLAG_CLICKABLE);
      timeLabels[slot] = lv_label_create(padButtons[slot]);
      lv_label_set_text(timeLabels[slot], "");
      lv_obj_align(timeLabels[slot], LV_ALIGN_TOP_MID, 0, 0);
      shownSeconds[slot] = -1;
    }
    updatePadStyle(currentPage * PAD_COUNT + slot);
  }
  if (bar != nullptr) {
    lv_bar_set_value(bar, progress, LV_ANIM_OFF);
    showRemainingTime(slot);
  }
}

// Zeigt unten die Seite oder, solange ein Ziel gesucht wird, was zu tun ist.
void updateFooter() {
  if (padAction == PadAction::None) {
    lv_label_set_text_fmt(
        pageLabel, "Seite %d / %d", currentPage + 1, audio::getPageCount());
  } else if (overwriteTarget >= 0) {
    lv_label_set_text_fmt(
        pageLabel, "PAD %02d ist belegt.\nZum Überschreiben nochmal antippen.",
        overwriteTarget + 1);
  } else {
    lv_label_set_text_fmt(
        pageLabel, "%s: Ziel für PAD %02d antippen.\nPAD %02d selbst bricht ab.",
        padAction == PadAction::Swap ? "Tauschen" : "Kopieren", actionSource + 1,
        actionSource + 1);
  }
}

void setPadAction(PadAction action, int source) {
  padAction = action;
  actionSource = source;
  overwriteTarget = -1;
  updateFooter();
}

void showPage(int page) {
  currentPage = page;
  for (int slot = 0; slot < PAD_COUNT; ++slot) {
    lv_obj_clear_state(padButtons[slot], LV_STATE_PRESSED);
    updatePadLabel(page * PAD_COUNT + slot);
    updatePadStyle(page * PAD_COUNT + slot);
  }
  updateFooter();
  updatePlayback();
}

// Nach links wischen blaettert vor und legt nach der letzten Seite eine neue an,
// nach rechts wischen blaettert zurueck.
void handleSwipe(lv_event_t*) {
  // Wischen in Dialogen, etwa am Schieberegler, blaettert nicht.
  if (dialogLayer != nullptr) return;

  lv_indev_t* touch = lv_indev_get_act();
  const lv_dir_t direction = lv_indev_get_gesture_dir(touch);
  if (direction != LV_DIR_LEFT && direction != LV_DIR_RIGHT) return;
  // Das Pad, auf dem das Wischen begann, soll beim Loslassen nicht ausloesen.
  lv_indev_wait_release(touch);

  const int page = currentPage + (direction == LV_DIR_LEFT ? 1 : -1);
  if (page < 0 || (page == audio::getPageCount() && !audio::addPage())) return;
  showPage(page);
}

void closeDialogs() {
  if (transferTimer != nullptr) lv_timer_del(transferTimer);
  transferTimer = nullptr;
  transfer::stop();
  if (dialogLayer != nullptr) lv_obj_del(dialogLayer);
  dialogLayer = nullptr;
  nameTextArea = nullptr;
  nameKeyboard = nullptr;
  nameStatusLabel = nullptr;
  trimSlider = nullptr;
  trimStartLabel = nullptr;
  trimEndLabel = nullptr;
  trimStatusLabel = nullptr;
  volumeLabel = nullptr;
  for (lv_obj_t*& button : padColorButtons) button = nullptr;
  activeDialogPadIndex = -1;
  selectionReturnsToSettings = false;
  clearRequested = false;
}

void handleDialogClosed(lv_event_t*) {
  closeDialogs();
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
  constexpr int startY = 8;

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

  // Form und Rand der Schaltflaeche.
  lv_obj_set_style_radius(button, 8, LV_PART_MAIN);
  lv_obj_set_style_border_width(button, 0, LV_PART_MAIN);
  lv_obj_set_style_border_width(button, 2, LV_STATE_PRESSED);
  lv_obj_set_style_border_color(
      button, lv_color_hex(COLOR_BACKGROUND), LV_PART_MAIN);
  lv_obj_set_style_border_color(
      button, lv_color_hex(COLOR_BACKGROUND), LV_STATE_PRESSED);

  // Text und Farbe setzt showPage.
  lv_obj_t* label = lv_label_create(button);
  lv_obj_set_width(label, padWidth - 16);
  lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_center(label);
  padLabels[index] = label;

  // Verknuepft kurze und lange Druecke mit getrennten LVGL-Ereignissen.
  // Die Position auf der Seite wird als Event-Nutzdatum gespeichert und in
  // getEventPadIndex wieder ausgelesen.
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

// Zeigt nur die benoetigten Einheiten, zum Beispiel "1 min 3 s 450 ms".
void setTrimTimeLabel(lv_obj_t* label, int steps) {
  const int ms = steps * TRIM_STEP_MS;
  const struct {
    int value;
    const char* unit;
  } parts[] = {
      {ms / 3600000, "h"},
      {ms / 60000 % 60, "min"},
      {ms / 1000 % 60, "s"},
      {ms % 1000, "ms"},
  };

  std::string text;
  for (const auto& part : parts) {
    if (part.value == 0) continue;
    if (!text.empty()) text += ' ';
    text += std::to_string(part.value) + ' ' + part.unit;
  }
  lv_label_set_text(label, text.empty() ? "0 ms" : text.c_str());
}

// Uebernimmt neue Grenzen. Die gerade nicht bewegte Grenze bleibt stehen; die
// bewegte haelt den Mindestabstand ein.
void setTrimRange(int start, int end) {
  const int minimum = LV_MIN(TRIM_MIN_STEPS, trimLength);
  if (start != trimStart) {
    trimStart = LV_CLAMP(0, start, trimEnd - minimum);
  } else {
    trimEnd = LV_CLAMP(trimStart + minimum, end, trimLength);
  }

  // Der linke Wert darf den rechten nie ueberholen, daher zuerst auf 0.
  lv_slider_set_left_value(trimSlider, 0, LV_ANIM_OFF);
  lv_slider_set_value(trimSlider, trimEnd, LV_ANIM_OFF);
  lv_slider_set_left_value(trimSlider, trimStart, LV_ANIM_OFF);
  setTrimTimeLabel(trimStartLabel, trimStart);
  setTrimTimeLabel(trimEndLabel, trimEnd);
  lv_label_set_text(trimStatusLabel, "");
}

audio::PadTrim currentTrim() {
  audio::PadTrim trim = {};
  trim.startMs = trimStart * TRIM_STEP_MS;
  // Am rechten Anschlag bis zum exakten Dateiende spielen.
  trim.endMs = trimEnd == trimLength ? 0 : trimEnd * TRIM_STEP_MS;
  return trim;
}

lv_obj_t* createTextButton(lv_obj_t* parent, const char* text, int x, int y,
                           int width, int height, lv_event_cb_t callback) {
  lv_obj_t* button = lv_btn_create(parent);
  lv_obj_set_pos(button, x, y);
  lv_obj_set_size(button, width, height);
  lv_obj_add_style(button, &accentStyle, LV_PART_MAIN);
  if (callback != nullptr) {
    lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, nullptr);
  }
  lv_obj_t* label = lv_label_create(button);
  lv_label_set_text(label, text);
  lv_obj_center(label);
  return button;
}

// Ersetzt den offenen Dialog durch einen leeren mit Titel und Schliessen-Taste.
// Ein Druck neben den Dialog schliesst ihn ebenfalls.
lv_obj_t* createDialog(int padIndex, int width, int height, lv_align_t align,
                       const char* titleFormat) {
  closeDialogs();
  if (padAction != PadAction::None) setPadAction(PadAction::None, -1);
  activeDialogPadIndex = padIndex;
  updateDialogAccent(audio::getPadColor(padIndex));

  dialogLayer = lv_obj_create(mainScreen);
  lv_obj_remove_style_all(dialogLayer);
  lv_obj_set_size(dialogLayer, SCREEN_WIDTH, SCREEN_HEIGHT);
  lv_obj_clear_flag(dialogLayer, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(
      dialogLayer, handleDialogClosed, LV_EVENT_CLICKED, nullptr);

  lv_obj_t* dialog = lv_obj_create(dialogLayer);
  lv_obj_set_size(dialog, width, height);
  lv_obj_align(dialog, align, 0, 0);
  // Positionen beziehen sich auf die volle Dialogflaeche.
  lv_obj_set_style_pad_all(dialog, 0, LV_PART_MAIN);
  lv_obj_clear_flag(dialog, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_color(dialog, lv_color_hex(COLOR_BACKGROUND), LV_PART_MAIN);
  lv_obj_set_style_text_color(dialog, lv_color_hex(COLOR_WHITE), LV_PART_MAIN);
  lv_obj_set_style_border_width(dialog, 2, LV_PART_MAIN);
  lv_obj_add_style(dialog, &accentBorderStyle, LV_PART_MAIN);

  lv_obj_t* title = lv_label_create(dialog);
  lv_label_set_text_fmt(title, titleFormat, padIndex + 1);
  lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 10);

  createTextButton(dialog, "X", width - 42, 6, 32, 32, handleDialogClosed);
  return dialog;
}

} // namespace

void showTrimDialog(int padIndex, uint32_t durationMs);

void handleTrimButton(lv_event_t* event) {
  (void)event;
  if (activeDialogPadIndex < 0 || nameStatusLabel == nullptr) return;

  const uint32_t durationMs = audio::getPadDurationMs(activeDialogPadIndex);
  if (durationMs < TRIM_STEP_MS) {
    lv_label_set_text(nameStatusLabel, "Audiodatei nicht lesbar");
    return;
  }
  showTrimDialog(activeDialogPadIndex, durationMs);
}

void handleTrimSlider(lv_event_t* event) {
  (void)event;
  setTrimRange(
      lv_slider_get_left_value(trimSlider), lv_slider_get_value(trimSlider));
}

// Die Nutzdaten enthalten die Richtung: +-1 bewegt den Start, +-2 das Ende.
void handleTrimStep(lv_event_t* event) {
  const intptr_t action = reinterpret_cast<intptr_t>(
      lv_event_get_user_data(event));
  int steps = action > 0 ? 1 : -1;
  if (lv_event_get_code(event) == LV_EVENT_LONG_PRESSED_REPEAT) {
    steps *= TRIM_HOLD_STEPS;
  }
  if (action == 1 || action == -1) {
    setTrimRange(trimStart + steps, trimEnd);
  } else {
    setTrimRange(trimStart, trimEnd + steps);
  }
}

void handleTrimPreview(lv_event_t* event) {
  (void)event;
  if (!audio::previewPad(activeDialogPadIndex, currentTrim())) {
    lv_label_set_text(trimStatusLabel, "Abspielen nicht möglich");
  }
}

void handleTrimReset(lv_event_t* event) {
  (void)event;
  setTrimRange(0, trimEnd);
  setTrimRange(trimStart, trimLength);
}

void handleTrimSave(lv_event_t* event) {
  (void)event;
  const int padIndex = activeDialogPadIndex;
  if (!audio::setPadTrim(padIndex, currentTrim())) {
    lv_label_set_text(trimStatusLabel, "Zuschnitt konnte nicht gespeichert werden");
    return;
  }
  showPadSettings(padIndex);
}

void handleAudioSelection(lv_event_t* event) {
  lv_obj_t* dropdown = lv_event_get_target(event);
  char selectedName[128] = {};
  lv_dropdown_get_selected_str(dropdown, selectedName, sizeof(selectedName));

  const int padIndex = activeDialogPadIndex;
  const bool returnToSettings = selectionReturnsToSettings;
  const bool selectedFile =
      padIndex >= 0 && strcmp(selectedName, "Abbrechen") != 0;
  if (selectedFile) audio::assignPad(padIndex, selectedName);

  closeDialogs();
  if (returnToSettings && padIndex >= 0) showPadSettings(padIndex);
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
    lv_label_set_text(nameStatusLabel, "Ungültige Farbe");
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
  updateDialogAccent(color);
  lv_label_set_text(nameStatusLabel, "");
}

void handleAudioFileButton(lv_event_t* event) {
  (void)event;
  if (activeDialogPadIndex >= 0) {
    showAudioSelection(activeDialogPadIndex, true);
  }
}

void setButtonText(lv_obj_t* button, const char* text) {
  lv_label_set_text(lv_obj_get_child(button, 0), text);
}

void showModeText(lv_obj_t* button, int padIndex) {
  const char* const texts[] = {
      "Modus: Stopp", "Modus: Neustart", "Modus: Schleife", "Modus: Pause"};
  setButtonText(button, texts[static_cast<int>(audio::getPadMode(padIndex))]);
}

void showFadeText(lv_obj_t* button, int padIndex) {
  const uint32_t seconds =
      audio::FADE_TIMES_MS[audio::getPadFade(padIndex)] / 1000;
  setButtonText(
      button, seconds == 0
                  ? "Blende: aus"
                  : ("Blende: " + std::to_string(seconds) + " s").c_str());
}

// Modus und Blende wechseln bei jedem Druck zur naechsten Auswahl.
void handleModeButton(lv_event_t* event) {
  const int next = (static_cast<int>(audio::getPadMode(activeDialogPadIndex)) + 1) %
                   audio::PAD_MODE_COUNT;
  const bool saved = audio::setPadMode(
      activeDialogPadIndex, static_cast<audio::PadMode>(next));
  lv_label_set_text(
      nameStatusLabel, saved ? "" : "Modus konnte nicht gespeichert werden");
  showModeText(lv_event_get_target(event), activeDialogPadIndex);
}

void handleFadeButton(lv_event_t* event) {
  const int next =
      (audio::getPadFade(activeDialogPadIndex) + 1) % audio::FADE_COUNT;
  const bool saved = audio::setPadFade(activeDialogPadIndex, next);
  lv_label_set_text(
      nameStatusLabel, saved ? "" : "Blende konnte nicht gespeichert werden");
  showFadeText(lv_event_get_target(event), activeDialogPadIndex);
}

void showVolume() {
  lv_label_set_text_fmt(volumeLabel, "Lautstärke: %d %%", editedVolume);
}

// Die Nutzdaten enthalten die Richtung. Laufende Sounds folgen sofort, gespeichert
// wird erst beim Loslassen.
void handleVolumeButton(lv_event_t* event) {
  const lv_event_code_t code = lv_event_get_code(event);
  if (code == LV_EVENT_PRESSED || code == LV_EVENT_LONG_PRESSED_REPEAT) {
    const int direction = static_cast<int>(
        reinterpret_cast<intptr_t>(lv_event_get_user_data(event)));
    editedVolume = LV_CLAMP(audio::VOLUME_STEP,
                            editedVolume + direction * audio::VOLUME_STEP,
                            audio::VOLUME_MAX);
    audio::previewPadVolume(activeDialogPadIndex, editedVolume);
    showVolume();
  } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
    const bool saved = audio::setPadVolume(activeDialogPadIndex, editedVolume);
    lv_label_set_text(
        nameStatusLabel, saved ? "" : "Lautstärke konnte nicht gespeichert werden");
  }
}

void handleSwapButton(lv_event_t*) {
  const int padIndex = activeDialogPadIndex;
  closeDialogs();
  setPadAction(PadAction::Swap, padIndex);
}

void handleCopyButton(lv_event_t*) {
  const int padIndex = activeDialogPadIndex;
  closeDialogs();
  setPadAction(PadAction::Copy, padIndex);
}

void handleStopAll(lv_event_t*) {
  audio::fadeOutAll();
}

// Schaltflaeche am unteren Bildschirmrand.
lv_obj_t* createFooterButton(const char* text, uint32_t color, int x, int width) {
  constexpr int height = 46;
  lv_obj_t* button = lv_btn_create(mainScreen);
  lv_obj_set_size(button, width, height);
  lv_obj_set_pos(button, x, SCREEN_HEIGHT - height - 6);
  lv_obj_set_style_radius(button, 8, LV_PART_MAIN);
  lv_obj_set_style_bg_color(button, lv_color_hex(color), LV_PART_MAIN);
  lv_obj_t* label = lv_label_create(button);
  lv_label_set_text(label, text);
  lv_obj_center(label);
  return button;
}

void handleClearButton(lv_event_t* event) {
  if (!clearRequested) {
    clearRequested = true;
    setButtonText(lv_event_get_target(event), "Wirklich?");
    return;
  }

  const int padIndex = activeDialogPadIndex;
  if (!audio::clearPad(padIndex)) {
    lv_label_set_text(nameStatusLabel, "Pad konnte nicht geleert werden");
    return;
  }
  closeDialogs();
  updatePadLabel(padIndex);
  updatePadStyle(padIndex);
}

void updateTransferStatus(lv_timer_t* timer) {
  lv_obj_t* label = static_cast<lv_obj_t*>(timer->user_data);
  const int percent = transfer::getUploadPercent();
  const int files = transfer::getFilesReceived();
  const int devices = transfer::getDeviceCount();
  if (percent >= 0) {
    lv_label_set_text_fmt(label, "Datei wird empfangen: %d %%", percent);
  } else if (files > 0) {
    lv_label_set_text_fmt(
        label, files == 1 ? "%d Datei empfangen" : "%d Dateien empfangen", files);
  } else {
    lv_label_set_text(
        label, devices > 0 ? "Gerät verbunden" : "Warte auf ein Gerät ...");
  }
}

void showTransferDialog(lv_event_t*) {
  constexpr int width = 480;
  lv_obj_t* dialog = createDialog(
      -1, width, 330, LV_ALIGN_CENTER, "Sounds per WLAN übertragen");
  // Ein versehentlicher Druck daneben soll keinen Upload abbrechen.
  lv_obj_remove_event_cb(dialogLayer, handleDialogClosed);

  lv_obj_t* text = lv_label_create(dialog);
  lv_obj_set_width(text, width - 60);
  lv_obj_align(text, LV_ALIGN_TOP_MID, 0, 56);
  createTextButton(dialog, "Beenden", 140, 268, 200, 44, handleDialogClosed);
  if (!transfer::start()) {
    lv_label_set_text(
        text, "Das WLAN konnte nicht gestartet werden.\n"
              "Steckt eine lesbare SD-Karte im Board?");
    return;
  }
  lv_label_set_text_fmt(
      text,
      "1. Mit diesem WLAN verbinden:\n"
      "    Name:  %s\n"
      "    Passwort:  %s\n\n"
      "2. Im Dateimanager diese Adresse öffnen:\n"
      "    Linux:  webdav://192.168.4.1\n"
      "    Windows, Mac:  http://192.168.4.1",
      transfer::NETWORK_NAME, transfer::getPassword());

  lv_obj_t* status = lv_label_create(dialog);
  lv_obj_align(status, LV_ALIGN_TOP_MID, 0, 222);
  transferTimer = lv_timer_create(updateTransferStatus, 300, status);
  lv_timer_ready(transferTimer);
}

void initGui(lv_event_cb_t padClickedCallback) {
  lv_style_init(&accentStyle);
  lv_style_init(&accentBorderStyle);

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

  pageLabel = lv_label_create(mainScreen);
  lv_obj_set_style_text_color(pageLabel, lv_color_hex(COLOR_WHITE), 0);
  lv_obj_set_width(pageLabel, 380);
  lv_obj_set_style_text_align(pageLabel, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_align(pageLabel, LV_ALIGN_CENTER, 0, 211);

  // Reagiert schon beim Beruehren, nicht erst beim Loslassen.
  lv_obj_add_event_cb(
      createFooterButton(LV_SYMBOL_STOP " Alles stopp", 0xB71C1C, 20, 180),
      handleStopAll, LV_EVENT_PRESSED, nullptr);
  lv_obj_add_event_cb(
      createFooterButton(LV_SYMBOL_WIFI " WLAN", 0x37474F, 660, 110),
      showTransferDialog, LV_EVENT_CLICKED, nullptr);

  lv_obj_clear_flag(mainScreen, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(mainScreen, handleSwipe, LV_EVENT_GESTURE, nullptr);
  showPage(0);

  // Zeigt den neu angelegten Bildschirm direkt an.
  lv_refr_now(lv_disp_get_default());
}

int getEventPadIndex(lv_event_t* event) {
  const intptr_t slot = reinterpret_cast<intptr_t>(lv_event_get_user_data(event));
  return currentPage * PAD_COUNT + static_cast<int>(slot);
}

void updatePlayback() {
  for (int slot = 0; slot < PAD_COUNT; ++slot) {
    updatePadProgress(
        slot,
        audio::getPadProgress(currentPage * PAD_COUNT + slot, PROGRESS_WIDTH));
  }
}

bool isSelectingTarget() {
  return padAction != PadAction::None;
}

void selectTarget(int padIndex) {
  const int source = actionSource;
  if (padIndex != source) {
    if (padAction == PadAction::Copy && padIndex != overwriteTarget &&
        audio::isPadUsed(padIndex)) {
      overwriteTarget = padIndex;
      updateFooter();
      return;
    }
    const bool done = padAction == PadAction::Swap
                          ? audio::swapPads(source, padIndex)
                          : audio::copyPad(source, padIndex);
    if (!done) {
      setPadAction(PadAction::None, -1);
      lv_label_set_text(pageLabel, "Speichern nicht möglich");
      return;
    }
    for (const int changed : {source, padIndex}) {
      updatePadLabel(changed);
      updatePadStyle(changed);
    }
  }
  setPadAction(PadAction::None, -1);
}

void showAudioSelection(int padIndex, bool returnToSettings) {
  std::string fileOptions = "Abbrechen";
  const std::string fileList = audio::listAudioFiles();
  if (!fileList.empty()) fileOptions += "\n" + fileList;

  lv_obj_t* dialog = createDialog(
      padIndex, 360, 150, LV_ALIGN_CENTER, "Audio für PAD %02d wählen");
  selectionReturnsToSettings = returnToSettings;

  lv_obj_t* audioDropdown = lv_dropdown_create(dialog);
  lv_dropdown_set_options(audioDropdown, fileOptions.c_str());
  lv_dropdown_set_dir(audioDropdown, LV_DIR_BOTTOM);
  lv_obj_set_size(audioDropdown, 320, 42);
  lv_obj_align(audioDropdown, LV_ALIGN_BOTTOM_MID, 0, -34);
  lv_obj_add_style(audioDropdown, &accentStyle, LV_PART_MAIN);
  // Auch der ausgewaehlte Eintrag der aufgeklappten Liste nutzt die Pad-Farbe.
  lv_obj_add_style(
      lv_dropdown_get_list(audioDropdown), &accentStyle,
      static_cast<lv_style_selector_t>(LV_PART_SELECTED) |
          static_cast<lv_style_selector_t>(LV_STATE_CHECKED));
  lv_obj_add_event_cb(
      audioDropdown,
      handleAudioSelection,
      LV_EVENT_VALUE_CHANGED,
      nullptr);
}

void showPadSettings(int padIndex) {
  lv_obj_t* dialog = createDialog(
      padIndex, 440, 440, LV_ALIGN_TOP_MID, "PAD %02d bearbeiten");

  nameTextArea = lv_textarea_create(dialog);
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

  createTextButton(
      dialog, "Namen speichern", 128, 82, 180, 34, handlePadSettingsSave);

  nameStatusLabel = lv_label_create(dialog);
  lv_label_set_text(nameStatusLabel, "");
  lv_obj_align(nameStatusLabel, LV_ALIGN_TOP_MID, 0, 120);

  constexpr int colorButtonSize = 42;
  constexpr int colorButtonGap = 8;
  constexpr int colorButtonRowWidth =
      audio::PAD_COLOR_COUNT * colorButtonSize +
      (audio::PAD_COLOR_COUNT - 1) * colorButtonGap;
  const audio::PadColor padColor = audio::getPadColor(padIndex);
  for (size_t i = 0; i < audio::PAD_COLOR_COUNT; ++i) {
    const audio::PadColor color = static_cast<audio::PadColor>(i);
    lv_obj_t* colorButton = lv_btn_create(dialog);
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

  lv_obj_t* audioCaption = lv_label_create(dialog);
  lv_label_set_text(audioCaption, "Audiodatei");
  lv_obj_align(audioCaption, LV_ALIGN_TOP_LEFT, 23, 203);

  char fileName[128] = {};
  const bool hasFile =
      audio::getPadAudioName(padIndex, fileName, sizeof(fileName));

  // Mit zugewiesener Datei teilt sich die Zeile in Dateiname und Zuschneiden.
  const int audioButtonWidth = hasFile ? 252 : 390;
  lv_obj_t* audioButton = createTextButton(
      dialog, hasFile ? fileName : "Keine Audiodatei", 23, 222,
      audioButtonWidth, 42, handleAudioFileButton);
  lv_obj_t* audioLabel = lv_obj_get_child(audioButton, 0);
  lv_obj_set_size(audioLabel, audioButtonWidth - 30, 16);
  lv_label_set_long_mode(audioLabel, LV_LABEL_LONG_DOT);

  if (hasFile) {
    createTextButton(
        dialog, "Zuschneiden", 283, 222, 130, 42, handleTrimButton);
  }

  editedVolume = audio::getPadVolume(padIndex);
  volumeLabel = lv_label_create(dialog);
  lv_obj_align(volumeLabel, LV_ALIGN_TOP_MID, 0, 289);
  showVolume();
  for (const int direction : {-1, 1}) {
    lv_obj_t* button = createTextButton(
        dialog, direction < 0 ? LV_SYMBOL_MINUS : LV_SYMBOL_PLUS,
        direction < 0 ? 23 : 323, 276, 90, 42, nullptr);
    for (const lv_event_code_t code :
         {LV_EVENT_PRESSED, LV_EVENT_LONG_PRESSED_REPEAT, LV_EVENT_RELEASED,
          LV_EVENT_PRESS_LOST}) {
      lv_obj_add_event_cb(button, handleVolumeButton, code,
                          reinterpret_cast<void*>(static_cast<intptr_t>(direction)));
    }
  }

  showModeText(
      createTextButton(dialog, "", 23, 330, 191, 42, handleModeButton), padIndex);
  showFadeText(
      createTextButton(dialog, "", 222, 330, 191, 42, handleFadeButton), padIndex);
  createTextButton(dialog, "Tauschen", 23, 384, 124, 42, handleSwapButton);
  createTextButton(dialog, "Kopieren", 156, 384, 124, 42, handleCopyButton);
  createTextButton(dialog, "Leeren", 289, 384, 124, 42, handleClearButton);

  nameKeyboard = lv_keyboard_create(dialogLayer);
  lv_keyboard_set_map(
      nameKeyboard, LV_KEYBOARD_MODE_TEXT_LOWER, KEYBOARD_LOWER, KEYBOARD_KEYS);
  lv_keyboard_set_map(
      nameKeyboard, LV_KEYBOARD_MODE_TEXT_UPPER, KEYBOARD_UPPER, KEYBOARD_KEYS);
  lv_obj_set_size(nameKeyboard, SCREEN_WIDTH, 200);
  lv_obj_align(nameKeyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_obj_add_flag(nameKeyboard, LV_OBJ_FLAG_HIDDEN);
  lv_obj_add_event_cb(
      nameKeyboard, handleNameKeyboard, LV_EVENT_READY, nullptr);
  lv_obj_add_event_cb(
      nameKeyboard, handleNameKeyboard, LV_EVENT_CANCEL, nullptr);
}

void showTrimDialog(int padIndex, uint32_t durationMs) {
  constexpr int dialogWidth = 640;
  constexpr int dialogHeight = 300;
  lv_obj_t* dialog = createDialog(
      padIndex, dialogWidth, dialogHeight, LV_ALIGN_CENTER,
      "PAD %02d zuschneiden");

  trimLength = static_cast<int>(durationMs / TRIM_STEP_MS);
  trimSlider = lv_slider_create(dialog);
  lv_obj_set_size(trimSlider, dialogWidth - 80, 14);
  lv_obj_align(trimSlider, LV_ALIGN_TOP_MID, 0, 72);
  // Groessere Trefferflaeche fuer die Bedienung mit dem Finger.
  lv_obj_set_ext_click_area(trimSlider, 16);
  lv_slider_set_mode(trimSlider, LV_SLIDER_MODE_RANGE);
  lv_slider_set_range(trimSlider, 0, trimLength);
  lv_obj_add_style(trimSlider, &accentStyle, LV_PART_INDICATOR);
  lv_obj_add_style(trimSlider, &accentStyle, LV_PART_KNOB);
  lv_obj_add_event_cb(
      trimSlider, handleTrimSlider, LV_EVENT_VALUE_CHANGED, nullptr);

  // Zwei gleich aufgebaute Gruppen: links der Start, rechts das Ende.
  lv_obj_t** const timeLabels[] = {&trimStartLabel, &trimEndLabel};
  const char* const captions[] = {"Start", "Ende"};
  for (int i = 0; i < 2; ++i) {
    const int left = 40 + i * 300;
    lv_obj_t* caption = lv_label_create(dialog);
    lv_label_set_text(caption, captions[i]);
    lv_obj_set_pos(caption, left, 112);

    for (int direction : {-1, 1}) {
      lv_obj_t* button = createTextButton(
          dialog, direction < 0 ? LV_SYMBOL_MINUS : LV_SYMBOL_PLUS,
          direction < 0 ? left : left + 200, 134, 60, 48, nullptr);
      void* action = reinterpret_cast<void*>(
          static_cast<intptr_t>(direction * (i + 1)));
      lv_obj_add_event_cb(
          button, handleTrimStep, LV_EVENT_SHORT_CLICKED, action);
      lv_obj_add_event_cb(
          button, handleTrimStep, LV_EVENT_LONG_PRESSED_REPEAT, action);
    }

    lv_obj_t* timeLabel = lv_label_create(dialog);
    lv_obj_set_width(timeLabel, 130);
    // Mittig zu den Tasten, auch wenn lange Zeiten zwei Zeilen brauchen.
    lv_obj_align(timeLabel, LV_ALIGN_LEFT_MID, left + 65, 158 - dialogHeight / 2);
    lv_obj_set_style_text_align(timeLabel, LV_TEXT_ALIGN_CENTER, 0);
    *timeLabels[i] = timeLabel;
  }

  trimStatusLabel = lv_label_create(dialog);
  lv_obj_align(trimStatusLabel, LV_ALIGN_TOP_MID, 0, 198);

  createTextButton(dialog, "Anhören", 40, 230, 176, 46, handleTrimPreview);
  createTextButton(dialog, "Zurücksetzen", 232, 230, 176, 46, handleTrimReset);
  createTextButton(dialog, "Speichern", 424, 230, 176, 46, handleTrimSave);

  // Gespeicherten Ausschnitt laden. Passt er nicht mehr zur Datei, gilt wie bei
  // der Wiedergabe die ganze Datei.
  const audio::PadTrim saved = audio::getPadTrim(padIndex);
  const int savedStart = static_cast<int>(saved.startMs / TRIM_STEP_MS);
  const int savedEnd = static_cast<int>(saved.endMs / TRIM_STEP_MS);
  trimStart = 0;
  trimEnd = trimLength;
  if (savedStart < trimLength) {
    if (savedEnd > 0) setTrimRange(trimStart, savedEnd);
    setTrimRange(savedStart, trimEnd);
  } else {
    setTrimRange(trimStart, trimEnd);
  }
}

} // namespace gui