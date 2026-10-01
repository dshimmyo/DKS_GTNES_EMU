#ifndef HW_CONFIG_H
#define HW_CONFIG_H

// Set to 1 to enable sound, 0 to disable
#define ENABLE_SOUND 1

// Onboard SD Card Pins for ESP32-S3-CAM
#define SD_CS   42//41
#define SD_SCK  39//42
#define SD_MOSI 38//2
#define SD_MISO 40//1

// I2S Audio Pins (MAX98357A or similar DAC)
#define I2S_DO 4   // DIN on MAX98357A
#define I2S_BCK 5  // BCLK on MAX98357A
#define I2S_WS 6   // LRC on MAX98357A

// TFT Display Pins (ST7789)
#define HW_TFT_MOSI 11   // Data In
#define HW_TFT_SCK 12    // Clock
#define HW_TFT_CS 10     // Chip Select
#define HW_TFT_DC 8//15     // Data/Command
#define HW_TFT_RST 9     // Reset
#define HW_TFT_INVERT 1     // depends on the screen

// Controller/Button Pins (Active LOW with internal pullup)
// //None of these are used. They have been moved to a NES style shift register circuit
// #define BTN_UP 2//13
// #define BTN_DOWN 3//14
// #define BTN_LEFT 13//8
// #define BTN_RIGHT 1//17
// #define BTN_A 45
// #define BTN_B 17//21
// #define BTN_START 18//47
// #define BTN_SELECT 14//7 //or 16   // Remapped from 39 to resolve SD_SCK conflict

#define POT_X 7

//avilable pins for shift register test
//35,36,37
//35 clock
//36 latch
//37 data

// Temporary CD4021 Pin Definitions for S3-CAM DevKit
//#define SHIFT_REG_CLOCK  35  // CD4021 Pin 10 (CLK)
//#define SHIFT_REG_LATCH  36  // CD4021 Pin 9 (P/S)
//#define SHIFT_REG_DATA   37  // CD4021 Pin 3 (Q8)

#define SHIFT_REG_DATA   1   // CD4021 Pin 3 (Q8)
#define SHIFT_REG_LATCH  2   // CD4021 Pin 9 (P/S)
#define SHIFT_REG_CLOCK  42  // CD4021 Pin 10 (CLK)

#endif
