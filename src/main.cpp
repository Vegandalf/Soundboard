/*
 * Flashing / Start:
 *   cd /home/linkolas/Codedex/Soundboard/Soundboard
 *   /home/linkolas/.platformio/penv/bin/pio run -t upload -e waveshare_esp32_s3_touch_lcd_7
 *
 * Serial monitor:
 *   cd /home/linkolas/Codedex/Soundboard/Soundboard
 *   /home/linkolas/.platformio/penv/bin/pio device monitor -e waveshare_esp32_s3_touch_lcd_7
 *
 * Port: /dev/ttyACM0. Beim Flashen darf kein Serial-Monitor oder anderes Programm
 * den Port verwenden. Monitor mit Strg+C beenden, danach hochladen.
 * Bei Verbindungsproblemen: BOOT halten, RESET tippen, BOOT loslassen.
 *
 * Kurz: Nach Änderungen zuerst uploaden, danach monitor starten.
 */

#include <Arduino.h>
#include <HardwareSerial.h>
#include "board_pins.h"
#include "engine.h"

void setup() {
  Serial0.begin(115200, SERIAL_8N1, 44, 43);
  delay(300);

  Serial0.println("BOOT: setup started");
  Serial0.println("Waveshare ESP32-S3-Touch-LCD-7 / Soundboard");
  Serial0.printf("CPU MHz: %lu\n", (unsigned long)getCpuFrequencyMhz());
  Serial0.printf("Flash MB: %lu\n", (unsigned long)(ESP.getFlashChipSize() / 1024 / 1024));
  Serial0.printf("PSRAM MB: %lu\n", (unsigned long)(ESP.getPsramSize() / 1024 / 1024));

  Serial0.println("RGB LCD:");
  Serial0.printf("  HSYNC=%d VSYNC=%d DE=%d PCLK=%d DISP=%d\n",
                LCD_HSYNC_PIN, LCD_VSYNC_PIN, LCD_DE_PIN, LCD_PCLK_PIN, LCD_DISP_PIN);

  Serial0.println("Touch and IO expander:");
  Serial0.printf("  I2C SDA=%d SCL=%d IRQ=%d CH422G=0x%02X\n",
                TOUCH_SDA_PIN, TOUCH_SCL_PIN, TOUCH_IRQ_PIN, CH422G_ADDRESS);

  Serial0.println("microSD SPI:");
  Serial0.printf("  MOSI=%d MISO=%d SCK=%d CS via CH422G EXIO4\n",
                SD_MOSI_PIN, SD_MISO_PIN, SD_SCK_PIN);

  Serial0.println("PCM5102A I2S:");
  Serial0.printf("  BCK=%d LCK=%d DIN=%d SCK to GND FMT to GND XMT to 3V3\n",
                I2S_BCK_PIN, I2S_LCK_PIN, I2S_DIN_PIN);

  Serial0.println("Engine: initEngine");
  engine::initEngine();
}

void loop() {
  engine::update();
}
