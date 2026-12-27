#include <Arduino.h>
#include <HardwareSerial.h>
#include <Wire.h>
#include <esp_heap_caps.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_rgb.h>
#include <algorithm>

#include "GUI.h"
#include "audio.h"
#include "board_pins.h"
#include "engine.h"

namespace engine {

namespace {

// Aufloesung muss mit dem Panel und den GUI-Abmessungen uebereinstimmen.
constexpr int SCREEN_WIDTH = 800;
constexpr int SCREEN_HEIGHT = 480;

// Hardware- und LVGL-Zustand bleibt im Engine-Modul gekapselt.
esp_lcd_panel_handle_t rgbPanel = nullptr;
lv_disp_draw_buf_t drawBuffer;
lv_color_t* lvBuffer = nullptr;
lv_disp_drv_t displayDriver;
lv_indev_drv_t touchDriver;
bool initialized = false;
// I2C-Adresse des Touchcontrollers. Wird beim Start ermittelt; antwortet er dort
// noch nicht, bleibt es bei der auf diesem Board ueblichen Adresse.
uint8_t touchAddress = 0x5D;

// Jede Zeile belegt 1,6 KB des knappen internen RAMs. Mehr Zeilen beschleunigen
// das Zeichnen kaum, weil das Bild ohnehin in den PSRAM kopiert wird.
constexpr int DRAW_BUFFER_LINES = 40;

enum class TouchStatus { Pressed, Released, NoNewData };

bool writeI2c(uint8_t address, std::initializer_list<uint8_t> data) {
  Wire.beginTransmission(address);
  Wire.write(data.begin(), data.size());
  return Wire.endTransmission() == 0;
}

// Liest ab einem Register des GT911. Die Registeradresse hat zwei Bytes;
// repeated-start haelt den I2C-Zugriff fuer das Lesen offen.
bool readTouchRegister(uint8_t address, uint16_t reg, uint8_t* data, uint8_t size) {
  Wire.beginTransmission(address);
  Wire.write(static_cast<uint8_t>(reg >> 8));
  Wire.write(static_cast<uint8_t>(reg));
  return Wire.endTransmission(false) == 0 &&
         Wire.requestFrom(address, size) == size &&
         Wire.readBytes(data, size) == size;
}

TouchStatus readTouch(uint16_t& x, uint16_t& y) {
  // Register 0x814E enthaelt den Touch-Status. Bit 7 signalisiert einen neuen
  // Datenblock, die unteren vier Bits die Anzahl der erkannten Punkte.
  uint8_t status = 0;
  if (!readTouchRegister(touchAddress, 0x814E, &status, 1)) {
    return TouchStatus::Released;
  }
  if ((status & 0x80) == 0) return TouchStatus::NoNewData;

  // Der erste Punkt beginnt bei 0x8150: X low/high, danach Y low/high.
  uint8_t point[4];
  const bool pressed = (status & 0x0F) != 0 &&
                       readTouchRegister(touchAddress, 0x8150, point, sizeof(point));
  // Erst nach dem Quittieren stellt der Controller neue Daten bereit.
  writeI2c(touchAddress, {0x81, 0x4E, 0});
  if (!pressed) return TouchStatus::Released;

  x = static_cast<uint16_t>(point[0] | (point[1] << 8));
  y = static_cast<uint16_t>(point[2] | (point[3] << 8));
  // Werte ausserhalb des Panels werden nicht an LVGL weitergegeben.
  return x < SCREEN_WIDTH && y < SCREEN_HEIGHT ? TouchStatus::Pressed
                                               : TouchStatus::Released;
}

void flushDisplay(lv_disp_drv_t* driver, const lv_area_t* area, lv_color_t* colorMap) {
  // Uebertraegt einen von LVGL gezeichneten Ausschnitt auf das RGB-Panel.
  if (rgbPanel != nullptr) {
    esp_lcd_panel_draw_bitmap(
        rgbPanel,
        area->x1, area->y1,
        // LVGL beschreibt das Ende als inklusive Koordinate, die Panel-API
        // erwartet fuer die rechte und untere Grenze den ersten Pixel danach.
        area->x2 + 1, area->y2 + 1,
        colorMap);
  }
  // Signalisiert LVGL, dass der Zeichenpuffer wiederverwendet werden darf.
  lv_disp_flush_ready(driver);
}

void readTouchInput(lv_indev_drv_t* driver, lv_indev_data_t* data) {
  // Der Eingabetreiber benoetigt hier keine zusaetzlichen Treiberdaten.
  (void)driver;

  static uint16_t x = 0;
  static uint16_t y = 0;
  static bool pressed = false;

  // Liegt noch kein neuer Messwert vor, gilt der letzte Zustand weiter. Sonst
  // wuerde ein gehaltener Finger kurzzeitig als losgelassen gemeldet.
  const TouchStatus status = readTouch(x, y);
  if (status != TouchStatus::NoNewData) {
    pressed = status == TouchStatus::Pressed;
  }

  data->point.x = x;
  data->point.y = y;
  data->state = pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

bool initDisplayAndTouch() {
  // Initialisiert I2C-Peripherie, Panel, Zeichenpuffer sowie LVGL-Ein- und Ausgabe.
  Serial0.println("Engine: starting CH422G / GT911");
  // Der IRQ-Pin wird waehrend der Einschaltsequenz als Ausgang auf Low gehalten.
  pinMode(TOUCH_IRQ_PIN, OUTPUT);
  digitalWrite(TOUCH_IRQ_PIN, LOW);

  // I2C verbindet Touchcontroller und CH422G-Portexpander.
  Wire.begin(TOUCH_SDA_PIN, TOUCH_SCL_PIN, 400000);
  delay(10);

  // Schaltet die Anschluesse des Portexpanders als Ausgaenge.
  writeI2c(CH422G_ADDRESS, {0x01});

  // Display einschalten und dabei den Touchcontroller zuruecksetzen (Reset Low,
  // danach High). Zum Schluss SD-CS auf High und USB/CAN-Umschalter auf Low.
  constexpr uint8_t displayOn =
      (1 << LCD_BACKLIGHT_EXPANDER_PIN) | (1 << LCD_RESET_EXPANDER_PIN);
  constexpr uint8_t touchRunning = 1 << TOUCH_RST_EXPANDER_PIN;
  constexpr uint8_t usbCanSelect = 1 << USB_CAN_EXPANDER_PIN;
  constexpr uint8_t sdDeselected = 1 << SD_CS_EXPANDER_PIN;

  writeI2c(CH422G_OUTPUT_ADDRESS, {displayOn | usbCanSelect});
  delay(100);
  writeI2c(CH422G_OUTPUT_ADDRESS, {displayOn | usbCanSelect | touchRunning});
  delay(200);
  writeI2c(CH422G_OUTPUT_ADDRESS, {displayOn | touchRunning | sdDeselected});
  delay(100);

  // Nach dem Reset die IRQ-Leitung freigeben; vorher lag sie auf Low und
  // waehlt damit die GT911-Standardadresse 0x14 fuer die Einschaltsequenz.
  pinMode(TOUCH_IRQ_PIN, INPUT);
  delay(50);

  // GT911-Module koennen unter einer von zwei gaengigen I2C-Adressen antworten.
  bool touchFound = false;
  for (uint8_t address : {0x14, 0x5D}) {
    uint8_t status = 0;
    if (readTouchRegister(address, 0x814E, &status, 1)) {
      touchAddress = address;
      touchFound = true;
      break;
    }
  }
  if (touchFound) {
    Serial0.printf("Engine: GT911 found at 0x%02X\n", touchAddress);
  } else {
    Serial0.println("Engine: GT911 I2C address not found");
  }

  // Horizontales und vertikales Timing des RGB-Panels. Die Aufloesung wird
  // mit der GUI abgestimmt; Porch- und Sync-Werte sind boardabhaengig.
  esp_lcd_rgb_timing_t timing = {};
  // Pixeltakt: 16 MHz.
  timing.pclk_hz = 16 * 1000 * 1000;
  timing.h_res = SCREEN_WIDTH;
  timing.v_res = SCREEN_HEIGHT;
  // Horizontaler Synchronisationsimpuls und Austastbereiche.
  timing.hsync_pulse_width = 4;
  timing.hsync_back_porch = 8;
  timing.hsync_front_porch = 8;
  // Vertikaler Synchronisationsimpuls und Austastbereiche.
  timing.vsync_pulse_width = 4;
  timing.vsync_back_porch = 8;
  timing.vsync_front_porch = 8;
  // Das Panel liest die RGB-Daten auf der negativen Pixeltaktflanke ein.
  timing.flags.pclk_active_neg = 1;

  // Pinbelegung der 16 RGB-Datenbits in der Reihenfolge, die der Panel-Treiber
  // erwartet. Nicht benutzte Eintraege werden explizit als nicht verbunden markiert.
  gpio_num_t dataGpio[24] = {
      static_cast<gpio_num_t>(LCD_B0_PIN), static_cast<gpio_num_t>(LCD_B1_PIN),
      static_cast<gpio_num_t>(LCD_B2_PIN), static_cast<gpio_num_t>(LCD_B3_PIN),
      static_cast<gpio_num_t>(LCD_B4_PIN), static_cast<gpio_num_t>(LCD_G0_PIN),
      static_cast<gpio_num_t>(LCD_G1_PIN), static_cast<gpio_num_t>(LCD_G2_PIN),
      static_cast<gpio_num_t>(LCD_G3_PIN), static_cast<gpio_num_t>(LCD_G4_PIN),
      static_cast<gpio_num_t>(LCD_G5_PIN), static_cast<gpio_num_t>(LCD_R0_PIN),
      static_cast<gpio_num_t>(LCD_R1_PIN), static_cast<gpio_num_t>(LCD_R2_PIN),
      static_cast<gpio_num_t>(LCD_R3_PIN), static_cast<gpio_num_t>(LCD_R4_PIN),
      GPIO_NUM_NC, GPIO_NUM_NC, GPIO_NUM_NC, GPIO_NUM_NC,
      GPIO_NUM_NC, GPIO_NUM_NC, GPIO_NUM_NC, GPIO_NUM_NC
  };

  // RGB-Panel-Konfiguration fuer das 16-Bit-RGB565-Signal.
  esp_lcd_rgb_panel_config_t panelConfig = {};
  panelConfig.clk_src = LCD_CLK_SRC_PLL160M;
  panelConfig.timings = timing;
  panelConfig.data_width = 16;
  panelConfig.in_color_format = LCD_COLOR_FMT_RGB565;
  panelConfig.out_color_format = LCD_COLOR_FMT_RGB565;
  // Ein Framebuffer im PSRAM plus Bounce-Buffer fuer die laufende DMA-Ausgabe.
  panelConfig.num_fbs = 1;
  panelConfig.bounce_buffer_size_px = SCREEN_WIDTH * 10;
  panelConfig.flags.fb_in_psram = 1;
  panelConfig.flags.double_fb = 0;
  // Die Synchronisations- und Datenleitungen werden dem Board-Pinmapping zugeordnet.
  panelConfig.hsync_gpio_num = static_cast<gpio_num_t>(LCD_HSYNC_PIN);
  panelConfig.vsync_gpio_num = static_cast<gpio_num_t>(LCD_VSYNC_PIN);
  panelConfig.de_gpio_num = static_cast<gpio_num_t>(LCD_DE_PIN);
  panelConfig.pclk_gpio_num = static_cast<gpio_num_t>(LCD_PCLK_PIN);
  panelConfig.disp_gpio_num = static_cast<gpio_num_t>(LCD_DISP_PIN);
  // Uebertraegt die vorbereitete Pinliste in die Konfiguration des ESP-IDF-Treibers.
  for (int i = 0; i < 24; ++i) {
    panelConfig.data_gpio_nums[i] = dataGpio[i];
  }

  // Panelobjekt erstellen und Fehlerstatus ausgeben, bevor weitere Schritte folgen.
  esp_err_t result = esp_lcd_new_rgb_panel(&panelConfig, &rgbPanel);
  Serial0.printf("RGB panel create: %s (0x%X)\n", esp_err_to_name(result),
                 static_cast<unsigned int>(result));
  if (result != ESP_OK) return false;

  // Panel in definierte Ausgangslage versetzen und anschliessend starten.
  result = esp_lcd_panel_reset(rgbPanel);
  Serial0.printf("RGB panel reset: %s\n", esp_err_to_name(result));
  if (result != ESP_OK) return false;

  result = esp_lcd_panel_init(rgbPanel);
  Serial0.printf("RGB panel init: %s\n", esp_err_to_name(result));
  if (result != ESP_OK) return false;

  // Display einschalten. Wie zuvor wird der Rueckgabewert nicht als
  // Initialisierungsabbruch gewertet, da nicht jedes Panel diesen Aufruf
  // als separate Hardwarefunktion implementiert.
  esp_lcd_panel_disp_on_off(rgbPanel, true);

  // Zum Schluss alle Ausgaenge einschalten und nur SD-CS sowie den
  // USB/CAN-Umschalter auf Low legen. Die SD-Karte bleibt so dauerhaft gewaehlt.
  constexpr uint8_t lowOutputs = sdDeselected | usbCanSelect;
  if (!writeI2c(CH422G_OPEN_DRAIN_ADDRESS, {0x0F}) ||
      !writeI2c(CH422G_OUTPUT_ADDRESS, {static_cast<uint8_t>(~lowOutputs)})) {
    Serial0.println("Engine: CH422G output configuration failed");
  }

  // LVGL-Zeichenpuffer. Interner DMA-faehiger Speicher wird
  // benoetigt, damit LVGL-Teilbereiche direkt an den Panel-Treiber uebergeben werden.
  lvBuffer = static_cast<lv_color_t*>(heap_caps_malloc(
      SCREEN_WIDTH * DRAW_BUFFER_LINES * sizeof(lv_color_t),
      MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
  if (lvBuffer == nullptr) {
    Serial0.println("Engine: LVGL draw buffer allocation failed");
    return false;
  }

  // Verknuepft den Speicher mit LVGL und registriert den Anzeigetreiber samt
  // Aufloesung und Callback, der fertige Bildbereiche an das Panel sendet.
  lv_disp_draw_buf_init(&drawBuffer, lvBuffer, nullptr, SCREEN_WIDTH * DRAW_BUFFER_LINES);
  lv_disp_drv_init(&displayDriver);
  displayDriver.hor_res = SCREEN_WIDTH;
  displayDriver.ver_res = SCREEN_HEIGHT;
  displayDriver.flush_cb = flushDisplay;
  displayDriver.draw_buf = &drawBuffer;
  lv_disp_drv_register(&displayDriver);

  // Registriert den Touchcontroller als LVGL-Zeigeraet. LVGL ruft den
  // Lese-Callback regelmaessig auf, um Koordinaten und Druckzustand abzufragen.
  lv_indev_drv_init(&touchDriver);
  touchDriver.type = LV_INDEV_TYPE_POINTER;
  touchDriver.read_cb = readTouchInput;
  lv_indev_drv_register(&touchDriver);

  Serial0.println("Engine: RGB display and touch initialized");
  return true;
}

void handlePadClicked(lv_event_t* event) {
  // Pad-ID aus den beim Anlegen des Buttons uebergebenen Eventdaten lesen.
  const intptr_t padIndex = reinterpret_cast<intptr_t>(
      lv_event_get_user_data(event));
  // Schuetzt vor ungueltigen Eventdaten, bevor die Pad-Aktion ausgefuehrt wird.
  if (padIndex < 0 || padIndex >= audio::PAD_COUNT) return;

  if (lv_event_get_code(event) == LV_EVENT_LONG_PRESSED) {
    gui::showPadSettings(static_cast<int>(padIndex));
    return;
  }
  if (lv_event_get_code(event) != LV_EVENT_SHORT_CLICKED) return;

  // Ohne abspielbare Datei wird die Auswahl geoeffnet.
  if (!audio::triggerPad(static_cast<int>(padIndex))) {
    gui::showAudioSelection(static_cast<int>(padIndex));
  }
}

} // namespace

void initEngine() {
  // LVGL wird vor der Registrierung seiner Anzeige- und Eingabetreiber gestartet.
  lv_init();
  // Bei einem Hardwarefehler wird die GUI nicht aufgebaut und der normale
  // Update-Zyklus bleibt inaktiv.
  if (!initDisplayAndTouch()) {
    Serial0.println("Engine: display or touch initialization failed");
    return;
  }

  // Laedt gespeicherte Pad-Namen, bevor die GUI ihre Beschriftungen erstellt.
  audio::initAudio();
  // Die GUI erhaelt den Engine-Callback fuer kurze und lange Pad-Druecke.
  gui::initGui(handlePadClicked);
  initialized = true;

  Serial0.printf("Engine: internal RAM free %u, lowest %u, largest block %u\n",
                 heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                 heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
}

void update() {
  if (!initialized) {
    delay(1000);
    return;
  }

  // Die Markierung folgt der tatsaechlichen Wiedergabe.
  static int shownPad = -1;
  const int playingPad = audio::getPlayingPad();
  if (playingPad != shownPad) {
    shownPad = playingPad;
    gui::showPlayingPad(playingPad);
  }

  // LVGL meldet, wann es wieder etwas zu tun gibt. Bis dahin schlaeft der Task,
  // hoechstens aber so kurz, dass die Markierung unmerklich verzoegert ist.
  const uint32_t idleMs = lv_timer_handler();
  delay(std::clamp<uint32_t>(idleMs, 1, 10));
}

} // namespace engine