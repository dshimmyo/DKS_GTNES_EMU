#ifndef HW_CONFIG_H
#define HW_CONFIG_H

#define NES_SCREEN_WIDTH 256
#define NES_SCREEN_HEIGHT 240

#define USE_HYBRID_ADC_VAUS false //new vaus using adc + daisy-chained shift register
#define DEBUG_PADDLE 0
// Analog Input
#define PADDLE_ADC_PIN 7 //will be made redundant by adc shift register update
#define PADDLE_ADC_CHAN ADC_CHANNEL_6 // GPIO 7 corresponds to ADC1 Channel 6 on ESP32-S3

#define DEBUG 1
//#define ENABLE_SOUND 1
#define BLIT_INTERLACE true
#define USE_12BIT true //16bit is default
#define PINGPONG_BUFFERS_ENABLED 0
#define TEST_PATTERN 0
#define CLOCK_SPEEDZ 80000000

#define NEW_PUSH_MODE 1


// i2s audio
// for normal use: use 8 buffers, 256 length for 60fps
//4 256 should be ideal
// 44100 Hz / 60 FPS = 735 samples. Add margin for timing jitter.
#define AUDIO_SAMPLE_RATE 44100 //44100//22050 //16000
#define AUDIO_VOLUME 200 //up to 200
#define DMA_BUFFER_COUNT 8//4
#define DMA_BUFFER_LENGTH (AUDIO_SAMPLE_RATE/60) + 128 //799//512//256

#define NES_A 0x01
#define NES_B 0x02
#define NES_SELECT 0x04
#define NES_START 0x08
#define NES_UP 0x10
#define NES_DOWN 0x20
#define NES_LEFT 0x40
#define NES_RIGHT 0x80
#define IN_GAME_MENU_COMBO (NES_DOWN | NES_START)//start + down 20, 40
// experimental analog pwm audio - don't use this, the fps was tanking and the audio was inaudible

#define IS_GMT028 true //2.8 screen //overrides invert and handles some indents
// +20 offset looks good universally

//display settings
#define HW_TFT_INVERT 1 //on by default because ST7789V3 was my first display
#if IS_GMT028
  #define HW_TFT_DISPLAY_WIDTH 320 //280
  #define HW_TFT_DISPLAY_XOFFSET 0//-20
  #define HW_NES_XOFFSET 0//-20
#else
  #define HW_TFT_DISPLAY_WIDTH 280
  #define HW_TFT_DISPLAY_XOFFSET 20
  #define HW_NES_XOFFSET 20//-20
#endif
#define HW_TFT_DISPLAY_HEIGHT 240
#define HW_TFT_DISPLAY_YOFFSET 0//-20
#define HW_NES_YOFFSET -4//-20

// Common ST7789 MADCTL Orientation Values (assuming standard RGB color order)
#define MADCTL_PORTRAIT        0x00 // Standard 0° (240x320)
#define MADCTL_LANDSCAPE       0x70 // Rotated 90° clockwise (320x240) was 0x60
#define MADCTL_PORTRAIT_FLIP   0xC0 // Rotated 180° (240x320)
#define MADCTL_LANDSCAPE_FLIP  0xA0 // Rotated 270° clockwise (320x240)
#define MADCTL_ORIENTATION MADCTL_LANDSCAPE
//#define DISPLAY_AUTODETECT false //no longer useful if I'm going to add a BLK pin to the gmt028

//video optimization
//to test overall performance bypass alternating chunks 1 disable rolling chunks
//for best performance do not bypass alternating chunks, can turn on rolling chunks
#define ENABLE_FRAME_SKIP true
#define BYPASS_SPRITE_LIMIT_CHECKING false //made things even worse
#define OVER_SCAN_BORDER 12//8,12, experimental, not supported with rolling, 

#define LINES_PER_CHUNK 60//54//56//60 //rolling has hard-coded chunks
#define BYPASS_ALTERNATING_CHUNKS 1//should bypass all partial frame rendering, relies on frame skipping
#define ROLLING_CHUNKS 0//theoretically better for animation
//#define FIVE_CHUNKS_3ON_2OFF 0//more work, theoretically smoother

#define DOWNSCALE_BLIT false //half res default
#define DOWNSCALE_THREE_QUARTERS false


//paddle settings

//paddle ranges:

//Target_Angle_degrees * 13.6533 = ADC Span
//To keep it centered, subtract half the span from 2048 for INMIN, and add half to 2048 for INMAX.


// wide open - native potentiometer values 300-ish degrees rotation
// #define PADDLE_INMIN 0
// #define PADDLE_INMAX 4096

// minor remapped adjustment 225 degrees
// #define PADDLE_INMIN 512 //0
// #define PADDLE_INMAX 3584 //4096

//180 degrees maybe 150
// #define PADDLE_INMIN 1024//1280//0
// #define PADDLE_INMAX 3072//2816//4096

//?? 146?
// #define PADDLE_INMIN 1152//1280//0
// #define PADDLE_INMAX 2944//2816//4096

//112.5 degrees
#define PADDLE_INMIN 1280//0
#define PADDLE_INMAX 2816//4096

//90 degrees
// #define PADDLE_INMIN 1433//1024//1280//0
// #define PADDLE_INMAX 2662//3072//2816//4096

//arkanoid vaus values
#define PADDLE_OUTMIN 0x62//0x00//0x62//
#define PADDLE_OUTMAX 0xF0//0xFF//0xF0//

#define ESP32S3_ZERO 1
#define USE_SD_MMC 0 //doesn't work with esp32s3_zero

//pin assignments:
#if ESP32S3_ZERO //plan on moving pins
  #define SD_CS   13// 42 switch to pin 13 //cs supposedly needs a pullup ***
  #define SD_MOSI 15// //CMD
  #define SD_SCK  14// //
  #define SD_MISO 16////D0
  // #define SD_CS   13// pin 13 is available now that Analog Audio is out
  // #define SD_MOSI 11// //CMD , shared with tft to free up pad 15
  // #define SD_SCK  12// shared with tft to free up pad 14
  // #define SD_MISO 43// switch to TX pin to free up pad 16

#else
  // Onboard SD Card Pins for ESP32-S3-CAM 
  #define SD_CS   42//
  #define SD_MOSI 38// //CMD //shared
  #define SD_SCK  39// shared
  #define SD_MISO 40// //D0 //shared
#endif

// Handles powering on the backlight, but uses a PNP transistor so auto-detect no longer works
#define TFT_BLK_PIN 44//44 RX PIN!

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
//#define AUDIO_PWM_PIN    13   // Single GPIO pin to passive RC filter & LM358

// TFT Display Pins (ST7789)
#define HW_TFT_MOSI 11   // Data In (no mosi)
#define HW_TFT_SCK 12    // Clock
#define HW_TFT_CS 10     // Chip Select
#define HW_TFT_DC 3//8//15     // Data/Command
#define HW_TFT_RST 9     // Reset

// Temporary CD4021 Pin Definitions for S3-CAM DevKit
#define GPAD_SHIFT_REG_DATA   1   // CD4021 Pin 3 (Q8)
#define GPAD_SHIFT_REG_LATCH  2   // CD4021 Pin 9 (P/S)
#define GPAD_SHIFT_REG_CLOCK  8//3//42  // CD4021 Pin 10 (CLK)


#endif
