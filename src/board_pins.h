#pragma once

#include <Arduino.h>

// Waveshare ESP32-S3-Touch-LCD-7
constexpr uint8_t LCD_VSYNC_PIN = 3;
constexpr uint8_t LCD_HSYNC_PIN = 46;
constexpr uint8_t LCD_DE_PIN = 5;
constexpr uint8_t LCD_PCLK_PIN = 7;
constexpr int LCD_DISP_PIN = -1;

// 16-bit RGB565 mapping from B3..B7, G2..G7 and R3..R7
constexpr uint8_t LCD_B0_PIN = 14;
constexpr uint8_t LCD_B1_PIN = 38;
constexpr uint8_t LCD_B2_PIN = 18;
constexpr uint8_t LCD_B3_PIN = 17;
constexpr uint8_t LCD_B4_PIN = 10;
constexpr uint8_t LCD_G0_PIN = 39;
constexpr uint8_t LCD_G1_PIN = 0;
constexpr uint8_t LCD_G2_PIN = 45;
constexpr uint8_t LCD_G3_PIN = 48;
constexpr uint8_t LCD_G4_PIN = 47;
constexpr uint8_t LCD_G5_PIN = 21;
constexpr uint8_t LCD_R0_PIN = 1;
constexpr uint8_t LCD_R1_PIN = 2;
constexpr uint8_t LCD_R2_PIN = 42;
constexpr uint8_t LCD_R3_PIN = 41;
constexpr uint8_t LCD_R4_PIN = 40;

constexpr uint8_t TOUCH_SDA_PIN = 8;
constexpr uint8_t TOUCH_SCL_PIN = 9;
constexpr uint8_t TOUCH_IRQ_PIN = 4;
constexpr uint8_t TOUCH_RST_EXPANDER_PIN = 1;

constexpr uint8_t LCD_BACKLIGHT_EXPANDER_PIN = 2;
constexpr uint8_t LCD_RESET_EXPANDER_PIN = 3;
constexpr uint8_t SD_CS_EXPANDER_PIN = 4;
constexpr uint8_t USB_CAN_EXPANDER_PIN = 5;
// Der CH422G belegt je Register eine eigene I2C-Adresse.
constexpr uint8_t CH422G_ADDRESS = 0x24;         // Betriebsart
constexpr uint8_t CH422G_OPEN_DRAIN_ADDRESS = 0x23;  // Ausgaenge OC0 bis OC3
constexpr uint8_t CH422G_OUTPUT_ADDRESS = 0x38;  // Ausgaenge EXIO0 bis EXIO7

constexpr uint8_t SD_MOSI_PIN = 11;
constexpr uint8_t SD_MISO_PIN = 13;
constexpr uint8_t SD_SCK_PIN = 12;

// Stecker UART2 (TXD und RXD) und Sensor AD. GPIO 15 und 16 sind ungeeignet: Dort
// haengt der RS485-Baustein, der auf GPIO 15 selbst sendet.
// In der TXD-Leitung sitzt auf dem Board ein Widerstand mit 499 Ohm, daher liegt
// der schnelle Takt BCK auf RXD.
constexpr uint8_t I2S_BCK_PIN = 44;
constexpr uint8_t I2S_LCK_PIN = 43;
constexpr uint8_t I2S_DIN_PIN = 6;
