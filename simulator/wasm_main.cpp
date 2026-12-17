#include <cstdint>

#include <emscripten.h>
#include <lvgl.h>

#include "GUI.h"
#include "audio.h"

namespace {

constexpr int SCREEN_WIDTH = 800;
constexpr int SCREEN_HEIGHT = 480;
constexpr int DRAW_BUFFER_LINES = 40;

lv_disp_draw_buf_t drawBuffer;
lv_color_t drawPixels[SCREEN_WIDTH * DRAW_BUFFER_LINES];
double previousFrameTime = 0;

EM_JS(void, bindCanvasPointer, (), {
  const canvas = document.getElementById("display-canvas");
  const pointer = window.soundboardPointer = { x: 0, y: 0, down: false };
  const updatePosition = (event) => {
    const bounds = canvas.getBoundingClientRect();
    pointer.x = Math.max(0, Math.min(799,
      Math.floor((event.clientX - bounds.left) * 800 / bounds.width)));
    pointer.y = Math.max(0, Math.min(479,
      Math.floor((event.clientY - bounds.top) * 480 / bounds.height)));
  };

  canvas.addEventListener("pointerdown", (event) => {
    canvas.setPointerCapture(event.pointerId);
    updatePosition(event);
    pointer.down = true;
  });
  canvas.addEventListener("pointermove", updatePosition);
  canvas.addEventListener("pointerup", (event) => {
    updatePosition(event);
    pointer.down = false;
  });
  canvas.addEventListener("pointercancel", () => { pointer.down = false; });
});

EM_JS(int, canvasPointerX, (), {
  return window.soundboardPointer ? window.soundboardPointer.x : 0;
});

EM_JS(int, canvasPointerY, (), {
  return window.soundboardPointer ? window.soundboardPointer.y : 0;
});

EM_JS(int, canvasPointerDown, (), {
  return window.soundboardPointer && window.soundboardPointer.down ? 1 : 0;
});

EM_JS(void, drawCanvasPixels,
      (const uint16_t* pixels, int x, int y, int width, int height), {
  const canvas = document.getElementById("display-canvas");
  const context = canvas.getContext("2d");
  const image = context.createImageData(width, height);
  const start = pixels >> 1;
  const source = HEAPU16.subarray(start, start + width * height);

  for (let i = 0; i < source.length; i++) {
    const color = source[i];
    image.data[i * 4] = ((color >> 11) & 0x1f) * 255 / 31;
    image.data[i * 4 + 1] = ((color >> 5) & 0x3f) * 255 / 63;
    image.data[i * 4 + 2] = (color & 0x1f) * 255 / 31;
    image.data[i * 4 + 3] = 255;
  }

  context.putImageData(image, x, y);
});

void flushDisplay(lv_disp_drv_t* driver, const lv_area_t* area,
                  lv_color_t* colorMap) {
  drawCanvasPixels(
      reinterpret_cast<const uint16_t*>(colorMap),
      area->x1,
      area->y1,
      area->x2 - area->x1 + 1,
      area->y2 - area->y1 + 1);
  lv_disp_flush_ready(driver);
}

void readPointer(lv_indev_drv_t* driver, lv_indev_data_t* data) {
  (void)driver;
  data->point.x = canvasPointerX();
  data->point.y = canvasPointerY();
  data->state = canvasPointerDown() ? LV_INDEV_STATE_PRESSED
                                    : LV_INDEV_STATE_RELEASED;
}

void handlePadClicked(lv_event_t* event) {
  const intptr_t padIndex = reinterpret_cast<intptr_t>(
      lv_event_get_user_data(event));
  if (padIndex < 0 || padIndex >= audio::PAD_COUNT) return;

  if (lv_event_get_code(event) == LV_EVENT_LONG_PRESSED) {
    gui::showPadSettings(static_cast<int>(padIndex));
    return;
  }
  if (lv_event_get_code(event) != LV_EVENT_SHORT_CLICKED) return;

  if (audio::hasPadAudio(static_cast<int>(padIndex))) {
    if (audio::triggerPad(static_cast<int>(padIndex))) {
      gui::showPadTriggered(static_cast<int>(padIndex));
    }
  } else {
    gui::showAudioSelection(static_cast<int>(padIndex));
  }
}

void runLvglFrame() {
  const double now = emscripten_get_now();
  if (previousFrameTime == 0) previousFrameTime = now;
  lv_tick_inc(static_cast<uint32_t>(now - previousFrameTime));
  previousFrameTime = now;
  lv_timer_handler();
}

}

int main() {
  lv_init();

  lv_disp_draw_buf_init(
      &drawBuffer, drawPixels, nullptr, SCREEN_WIDTH * DRAW_BUFFER_LINES);
  static lv_disp_drv_t displayDriver;
  lv_disp_drv_init(&displayDriver);
  displayDriver.hor_res = SCREEN_WIDTH;
  displayDriver.ver_res = SCREEN_HEIGHT;
  displayDriver.flush_cb = flushDisplay;
  displayDriver.draw_buf = &drawBuffer;
  lv_disp_drv_register(&displayDriver);

  static lv_indev_drv_t pointerDriver;
  lv_indev_drv_init(&pointerDriver);
  pointerDriver.type = LV_INDEV_TYPE_POINTER;
  pointerDriver.read_cb = readPointer;
  lv_indev_drv_register(&pointerDriver);

  bindCanvasPointer();
  gui::initGui(handlePadClicked);
  emscripten_set_main_loop(runLvglFrame, 0, 1);
  return 0;
}
