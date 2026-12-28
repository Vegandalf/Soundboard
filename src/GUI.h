#pragma once

#include <lvgl.h>

namespace gui {
void initGui(lv_event_cb_t padClickedCallback);
// Liefert zu einem Pad-Ereignis den Index des Pads auf der sichtbaren Seite.
int getEventPadIndex(lv_event_t* event);
// Regelmaessig aufrufen: markiert spielende Pads und zeigt den Fortschritt.
void updatePlayback();
// Nach "Tauschen" oder "Kopieren" waehlt der naechste Druck das Ziel-Pad.
bool isSelectingTarget();
void selectTarget(int padIndex);
void showAudioSelection(int padIndex, bool returnToSettings = false);
void showPadSettings(int padIndex);
}
