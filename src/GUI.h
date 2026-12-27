#pragma once

#include <lvgl.h>

namespace gui {
void initGui(lv_event_cb_t padClickedCallback);
// Liefert zu einem Pad-Ereignis den Index des Pads auf der sichtbaren Seite.
int getEventPadIndex(lv_event_t* event);
// Regelmaessig aufrufen: markiert das spielende Pad und zeigt den Fortschritt.
void updatePlayback();
void showAudioSelection(int padIndex, bool returnToSettings = false);
void showPadSettings(int padIndex);
}
