#ifndef HW_CONFIG_H
#define HW_CONFIG_H

#define NES_SCREEN_WIDTH 256
#define NES_SCREEN_HEIGHT 240

#define DEBUG 1

#define ENABLE_SOUND 1
// i2s audio
// for normal use: use 8 buffers, 256 length for 60fps
//12 512 made it much worse
//4 512 also sucks
//8 128 sounds like going thru a fan
//4 256 should be ideal
#define AUDIO_SAMPLE_RATE 22050 //44100//22050 //16000
#define AUDIO_VOLUME 200 //up to 200
#define DMA_BUFFER_COUNT 8//4
#define DMA_BUFFER_LENGTH 512//256
// experimental analog pwm audio
#define USE_ANALOG_AUDIO 0

//display settings
#define HW_TFT_INVERT 1     // depends on the screen
#define HW_TFT_DISPLAY_WIDTH 320 //280
#define HW_TFT_DISPLAY_HEIGHT 240
#define HW_TFT_DISPLAY_XOFFSET 0//-20
#define OVER_SCAN_BORDER 0//8,12, experimental, not supported with rolling, 

// Common ST7789 MADCTL Orientation Values (assuming standard RGB color order)
#define MADCTL_PORTRAIT        0x00 // Standard 0° (240x320)
#define MADCTL_LANDSCAPE       0x70 // Rotated 90° clockwise (320x240) was 0x60
#define MADCTL_PORTRAIT_FLIP   0xC0 // Rotated 180° (240x320)
#define MADCTL_LANDSCAPE_FLIP  0xA0 // Rotated 270° clockwise (320x240)
#define MADCTL_ORIENTATION MADCTL_LANDSCAPE

//video optimization
//to test overall performance bypass alternating chunks 1 disable rolling chunks
//for best performance do not bypass alternating chunks, can turn on rolling chunks
#define ENABLE_FRAME_SKIP true
#define DOWNSCALE_BLIT false //half res default
#define DOWNSCALE_THREE_QUARTERS false
#define LINES_PER_CHUNK 60//54//56//60 //rolling has hard-coded chunks
#define BYPASS_ALTERNATING_CHUNKS 0//should bypass all partial frame rendering, relies on frame skipping
#define BYPASS_SPRITE_LIMIT_CHECKING true
//#define ASYNC_MODE 1 //now supports rolling chunks and non-rolling chunks, and bypass
#define USE_12BIT true

#define ROLLING_CHUNKS 0//theoretically better for animation
//#define FIVE_CHUNKS_3ON_2OFF 0//more work, theoretically smoother

//paddle settings
#define DEBUG_PADDLE 0
//#define PADDLE_VAUS_OFFSET 0x52
#define PADDLE_INMIN 1024//1280//0
#define PADDLE_INMAX 3072//2816//4096
#define PADDLE_OUTMIN 0x62
#define PADDLE_OUTMAX 0xF0

#define ESP32S3_ZERO 1
#define USE_SD_MMC 0 //don't use with esp32s3_zero

//pin assignments:
#if ESP32S3_ZERO

  #define SD_CS   42//41
  #define SD_SCK  14//42
  #define SD_MOSI 15//2 //CMD need pullup
  #define SD_MISO 16//1 //D0 //need pullup
#else
  // Onboard SD Card Pins for ESP32-S3-CAM 
  #define SD_CS   42//41
  #define SD_SCK  39//42
  #define SD_MOSI 38//2 //CMD need pullup
  #define SD_MISO 40//1 //D0 //need pullup
#endif

// I2S Audio Pins (MAX98357A or similar DAC)
#define I2S_DO 4   // DIN on MAX98357A
#define I2S_BCK 5  // BCLK on MAX98357A
#define I2S_WS 6   // LRC on MAX98357A

//if using analog audio, opportunity to get as many exposed pins as possible
//reassign for esp32-s3-zero - assume also removing I2S audio pins
// #define SD_MOSI 4
// #define SD_MISO 5
// #define SD_SCK  6
// #define SD_CS   14

// Analog Audio (PWM replacing I2S)
#define AUDIO_PWM_PIN    13   // Single GPIO pin to passive RC filter & LM358

// TFT Display Pins (ST7789)
#define HW_TFT_MOSI 11   // Data In
#define HW_TFT_SCK 12    // Clock
#define HW_TFT_CS 10     // Chip Select
#define HW_TFT_DC 3//8//15     // Data/Command
#define HW_TFT_RST 9     // Reset

// Temporary CD4021 Pin Definitions for S3-CAM DevKit
#define GPAD_SHIFT_REG_DATA   1   // CD4021 Pin 3 (Q8)
#define GPAD_SHIFT_REG_LATCH  2   // CD4021 Pin 9 (P/S)
#define GPAD_SHIFT_REG_CLOCK  8//3//42  // CD4021 Pin 10 (CLK)

// Analog Input
#define PADDLE_ADC_PIN 7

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

#endif
