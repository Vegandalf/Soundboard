#pragma once

#include <lvgl.h>

namespace gui {
void initGui(lv_event_cb_t padClickedCallback);
// Liefert zu einem Pad-Ereignis den Index des Pads auf der sichtbaren Seite.
int getEventPadIndex(lv_event_t* event);
// Markiert das spielende Pad; -1 entfernt die Markierung.
void showPlayingPad(int padIndex);
void showAudioSelection(int padIndex, bool returnToSettings = false);
void showPadSettings(int padIndex);
}
