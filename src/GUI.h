#pragma once

#include <lvgl.h>

namespace gui {
void initGui(lv_event_cb_t padClickedCallback);
void showPadTriggered(int padIndex);
void showAudioSelection(int padIndex, bool returnToSettings = false);
void showPadSettings(int padIndex);
}
