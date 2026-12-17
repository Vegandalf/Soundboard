#include <Arduino.h>
#include <HardwareSerial.h>
#include <Wire.h>
#include <esp_heap_caps.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_rgb.h>

#include "GUI.h"
#include "audio.h"
#include "board_pins.h"
#include "engine.h"

namespace engine {

namespace {

// Aufloesung muss mit dem Panel und den GUI-Abmessungen uebereinstimmen.
constexpr int SCREEN_WIDTH = 800;
constexpr int SCREEN_HEIGHT = 480;
constexpr int PAD_COUNT = 16;

// Hardware- und LVGL-Zustand bleibt im Engine-Modul gekapselt.
esp_lcd_panel_handle_t rgbPanel = nullptr;
lv_disp_draw_buf_t drawBuffer;
lv_color_t* lvBuffer = nullptr;
lv_disp_drv_t displayDriver;
lv_indev_drv_t touchDriver;
bool initialized = false;

bool readTouch(uint16_t& x, uint16_t& y) {
  // GT911-Module koennen unter einer von zwei gaengigen I2C-Adressen antworten.
  static constexpr uint8_t addresses[] = {0x14, 0x5D};

  auto clearStatus = [](uint8_t address) {
    Wire.beginTransmission(address);
    Wire.write(0x81);
    Wire.write(0x4E);
    Wire.write(0);
    Wire.endTransmission();
  };

  for (uint8_t address : addresses) {
    // Register 0x814E enthaelt den Touch-Status. Die Adresse wird als zwei
    // Bytes geschrieben; repeated-start haelt den I2C-Zugriff fuer das Lesen offen.
    Wire.beginTransmission(address);
    Wire.write(0x81);
    Wire.write(0x4E);
    if (Wire.endTransmission(false) != 0) continue;

    // Bit 7 signalisiert einen neuen, vom GT911 bereitgestellten Datenblock.
    if (Wire.requestFrom(address, static_cast<uint8_t>(1)) != 1) continue;
    const uint8_t status = Wire.read();
    if ((status & 0x80) == 0) return false;

    // Die unteren vier Bits melden die Anzahl der vom Controller erkannten Punkte.
    const uint8_t points = status & 0x0F;
    if (points == 0) {
      clearStatus(address);
      return false;
    }

    // Der erste Touchpunkt beginnt bei 0x8150.
    // 0x814F enthält die Track-ID; X low/high stehen bei 0x8150/0x8151,
    // Y low/high bei 0x8152/0x8153.
    Wire.beginTransmission(address);
    Wire.write(0x81);
    Wire.write(0x50);
    if (Wire.endTransmission(false) != 0) continue;

    // Jede Koordinate besteht aus einem Low- und einem High-Byte.
    if (Wire.requestFrom(address, static_cast<uint8_t>(4)) != 4) continue;
    const uint8_t lowX = Wire.read();
    const uint8_t highX = Wire.read();
    const uint8_t lowY = Wire.read();
    const uint8_t highY = Wire.read();

    // Die Registerbytes werden zu den 16-Bit-Pixelkoordinaten zusammengesetzt.
    x = static_cast<uint16_t>(lowX | (highX << 8));
    y = static_cast<uint16_t>(lowY | (highY << 8));

    // Das Statusregister nach dem Lesen der Punktdaten immer quittieren.
    clearStatus(address);

    // Ungueltige oder ausserhalb des Panels liegende Werte werden nicht an LVGL
    // weitergegeben.
    if (x >= SCREEN_WIDTH || y >= SCREEN_HEIGHT) return false;
    return true;
  }

  // Keine der bekannten I2C-Adressen lieferte einen gueltigen Touchstatus.
  return false;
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

  uint16_t x = 0;
  uint16_t y = 0;
  // Eine gueltige Beruehrung setzt Punkt und Zustand; ansonsten meldet der
  // Callback den losgelassenen Zustand an LVGL.
  if (readTouch(x, y)) {
    data->point.x = x;
    data->point.y = y;
    data->state = LV_INDEV_STATE_PRESSED;
  } else {
    data->state = LV_INDEV_STATE_RELEASED;
  }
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

  // Board-spezifische Initialisierungsbefehle fuer den Portexpander.
  Wire.beginTransmission(CH422G_ADDRESS);
  Wire.write(0x01);
  Wire.endTransmission();

  // Initialisierungssequenz fuer das Touch-/Board-Modul an Adresse 0x38.
  // Die Pausen geben dem Controller Zeit, die jeweiligen Einstellungen zu uebernehmen.
  Wire.beginTransmission(0x38);
  Wire.write(0x2C);
  Wire.endTransmission();
  delay(100);

  Wire.beginTransmission(0x38);
  Wire.write(0x2E);
  Wire.endTransmission();
  delay(200);

  Wire.beginTransmission(0x38);
  Wire.write(0x1E);
  Wire.endTransmission();
  delay(100);

  // Nach dem Reset die IRQ-Leitung freigeben; vorher lag sie auf Low und
  // waehlt damit die GT911-Standardadresse 0x14 fuer die Einschaltsequenz.
  pinMode(TOUCH_IRQ_PIN, INPUT);
  delay(50);

  bool touchAddressFound = false;
  for (uint8_t address : {0x14, 0x5D}) {
    Wire.beginTransmission(address);
    Wire.write(0x81);
    Wire.write(0x4E);
    if (Wire.endTransmission(false) == 0 &&
        Wire.requestFrom(address, static_cast<uint8_t>(1)) == 1) {
      (void)Wire.read();
      Serial0.printf("Engine: GT911 found at 0x%02X\n", address);
      touchAddressFound = true;
      break;
    }
  }
  if (!touchAddressFound) {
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

  // LVGL-Zeichenpuffer fuer 100 Zeilen. Interner DMA-faehiger Speicher wird
  // benoetigt, damit LVGL-Teilbereiche direkt an den Panel-Treiber uebergeben werden.
  lvBuffer = static_cast<lv_color_t*>(heap_caps_malloc(
      SCREEN_WIDTH * 100 * sizeof(lv_color_t),
      MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
  if (lvBuffer == nullptr) {
    Serial0.println("Engine: LVGL draw buffer allocation failed");
    return false;
  }

  // Verknuepft den Speicher mit LVGL und registriert den Anzeigetreiber samt
  // Aufloesung und Callback, der fertige Bildbereiche an das Panel sendet.
  lv_disp_draw_buf_init(&drawBuffer, lvBuffer, nullptr, SCREEN_WIDTH * 100);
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
  if (padIndex < 0 || padIndex >= PAD_COUNT) return;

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
}

void update() {
  // Haelt LVGL-Timer und Eingabeereignisse am Laufen, sofern die Initialisierung
  // erfolgreich war. Die kurze Pause verhindert eine unnoetige CPU-Dauerschleife.
  if (initialized) {
    lv_timer_handler();
    audio::update();
  }
  delay(5);
}

} // namespace engine