//*******************************************************************************************************
//*******************************************************************************************************
//
//      Name:       Hardware.C
//      Purpose:    Hardware Interface Layer (modified for SDL2)
//      Author:     Paul Robson
//      Date:       1st January 2014
//
//*******************************************************************************************************
//*******************************************************************************************************

#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include "mvem_hardware.h"
#include "mvem_hwinterface.h"
#include <cstring>
#include "mvem_font.h"                                                                       // 5 x 7 font data.
#include "../../osd.h"
#include "../../hw_config.h"
#include "Arduino.h"

extern volatile bool mv_frame_in_flight;
extern int hw_controller_state;
extern "C" uint8_t read_internal_adc_vaus();
volatile int mv_piezo_hz = 0;


namespace microvision {

#define SOUND                                                                           // Sound enabled in this SDL interface

#define WIDTH   (320)//800
#define HEIGHT  (240)//600

static BOOL isSoundOn = TRUE;                                                          // Sound status.
int  pitch = 440;                                                                       // Current sound pitch
static int cyclePos;
// static SDL_Window *window;                                                              // Window
// static SDL_Renderer* renderer;                                                          // Accelerated Renderer.
static int64_t mv_piezo_hold_until_us = 0;


//for 320x240 screen and overlay 160x160 preserves the overlay
//224x224 best for 2px gaps
//240x240 full height unframed
#define LCD_DISPLAY_SIZE 224  // Test 160 (with overlay), 224 (2 px gaps), or 240 (full height)
static int widthDisplay = LCD_DISPLAY_SIZE;//WIDTH/2;
static int heightDisplay = LCD_DISPLAY_SIZE;//HEIGHT/2;

#define KEYCOUNT    (36)                                                                // 0-9 A-Z

static BOOL isKeyPressed[KEYCOUNT];                                                     // 36 key check values.
static int rotaryControl = 0;                                                           // Rotary Control position (0-100)
static int lastRotaryTimeCheck = 0;                                                     // Time of last check

// static SDL_Surface *overlay;  
static ScreenBuffer *overlay;                                                          // Overlay bitmap
// static SDL_Texture *overlayTexture;                                                     // as a texture

static void audioCallback(void *_beeper, uint8_t *_stream, int _length);

//*******************************************************************************************************
//                          Initialise the Interface Layer
//*******************************************************************************************************

void IF_Initialise(int w,int h)
{
    /*
    char buffer[64];
    if (SDL_Init(SDL_INIT_VIDEO|SDL_INIT_AUDIO)<0)                                     // Initialise SDL
        exit(fprintf(stderr, "Unable to init SDL: %s\n", SDL_GetError() ));
    atexit(IF_Terminate);                                                               // Call terminate on the way out.
    snprintf(buffer, sizeof(buffer), "Microvision Emulator (TMS1100) : Build %d", BUILD);
    window = SDL_CreateWindow(buffer, SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, WIDTH, HEIGHT,0);
    renderer = SDL_CreateRenderer(window, -1, 0);    
    SDL_SetRelativeMouseMode(SDL_TRUE);                                                     // Grab mouse events.
    overlay = NULL;                                                                     // No overlay.

    if (w != 0 && h != 0) {                                                             // Set display size if nonzero
        widthDisplay = w;heightDisplay = h;
    }

    #ifdef SOUND
    SDL_AudioSpec desiredSpec;                                                          // Create an SDL Audio Specification.
    desiredSpec.freq = 44100;
    desiredSpec.format = AUDIO_S16SYS;
    desiredSpec.channels = 1;
    desiredSpec.samples = 2048;
    desiredSpec.callback = audioCallback;
    SDL_AudioSpec obtainedSpec;                                                         // Request the specification.
    SDL_OpenAudio(&desiredSpec, &obtainedSpec);
    isSoundOn = FALSE;
    IF_SetSound(FALSE);                                                                 // Sound off.
    #endif
    */

}

//*******************************************************************************************************
//                      Render the interface layer - in debug mode, or not
//*******************************************************************************************************

static inline uint8 map_range(uint32_t val, uint32_t in_min, uint32_t in_max, uint8 out_min, uint8 out_max)
{
   if (val <= in_min) return out_min;
   if (val >= in_max) return out_max;

   return out_min + (uint8)(((val - in_min) * (out_max - out_min)) / (in_max - in_min));
}

// Keypad  Col 0   Col 1   Col 2
// Row 0   1 ([1]) 2 ([2]) 3 ([3])
// Row 1   Q ([26])W ([32])E ([14])
// Row 2   A ([10])S ([28])D ([13])
// Row 3   Z ([35])X ([33])C ([12])
static const char * _keys[] = { "1QAZ","2WSX","3EDC" };

BOOL IF_Render(BOOL debugMode)
{
    IF_RenderScreen(debugMode);
    int hw_buttons = hw_controller_state;//gamepad is always polled by osd
    uint16_t mask = 0;
    uint8_t paddle_val = map_range(read_internal_adc_vaus(), 64, 192, 0, 100 );//inMin and inMax are 8-bit
    //uint8_t scaled_paddle = paddle_val;//(paddle_val * 100) / 256;
    //if (scaled_paddle < 0) scaled_paddle = 0;
    //if (scaled_paddle > 100) scaled_paddle = 100;
    rotaryControl = paddle_val;//scaled_paddle;
    isKeyPressed[33] = (hw_buttons & (NES_A | NES_B)) ? TRUE : FALSE;     // Keypad '1' (1-ball / serve)
    //isKeyPressed[33] = (hw_buttons & NES_B) ? TRUE : FALSE;     // Keypad '2'
    isKeyPressed[26] = (hw_buttons & NES_LEFT) ? TRUE : FALSE; // Keypad '3'
    isKeyPressed[32] = (hw_buttons & (NES_UP | NES_DOWN)) ? TRUE : FALSE; // Keypad '3'
    //isKeyPressed[32] = (hw_buttons & NES_DOWN) ? TRUE : FALSE; // Keypad '3'
    isKeyPressed[14] = (hw_buttons & NES_RIGHT) ? TRUE : FALSE; // Keypad '3'

    // if (hw_buttons & NES_START) Serial.println("Start");
    // if (hw_buttons & NES_A) Serial.println("A");
    // if (hw_buttons & NES_B) Serial.println("B");
    // Map NES bit flags to GameTank 16-bit mask constants

    // if (hw_buttons & NES_UP)     mask |= GameTankButtons::UP;
    // if (hw_buttons & NES_DOWN)   mask |= GameTankButtons::DOWN;
    // if (hw_buttons & NES_LEFT)   mask |= GameTankButtons::LEFT;
    // if (hw_buttons & NES_RIGHT)  mask |= GameTankButtons::RIGHT;
    // if (hw_buttons & NES_A)      mask |= GameTankButtons::A;//mapped left to right from select, start, B,A to Start, C, B, A (keeping A intact prioritizing the paddle button)
    // if (hw_buttons & NES_B)      mask |= GameTankButtons::B;
    // if (hw_buttons & NES_SELECT) mask |= GameTankButtons::START;     // Map SELECT -> GameTank START
    // if (hw_buttons & NES_START)  mask |= GameTankButtons::C;

    return FALSE;
}

//*******************************************************************************************************
//                                Load overlay if there is one.
//*******************************************************************************************************

void IF_LoadOverlay(char *binFile) {
    char buffer[128];
    if (strlen(binFile) < 5) return;                                                    // Must be something.bin at least !
    strcpy(buffer,binFile);strcpy(buffer+strlen(buffer)-3,"bmp");                       // Create a .bmp file name
    overlay = NULL;//SDL_LoadBMP(buffer);                                                      // Try to load it.
    //if (overlay != NULL)
        //overlayTexture = SDL_CreateTextureFromSurface(renderer,overlay);
}

//*******************************************************************************************************
//                                          Render Screen
//*******************************************************************************************************

static uint16_t mv_fb[16 * 16];

void IF_RenderScreen(unsigned char mode) {
    if (mv_frame_in_flight) return;

    const uint16_t pixel_on  = __builtin_bswap16(0x0000);
    const uint16_t pixel_off = __builtin_bswap16(0xBDF7);

    for (int row = 0; row < 16; row++) {
        uint16_t bits = HWIReadLCDRow(row);
        for (int col = 0; col < 16; col++) {
            bool on = (bits & (1 << (15 - col))) != 0;
            mv_fb[row * 16 + col] = on ? pixel_on : pixel_off;
        }
    }

    FramePayload payload = {};
    payload.buffer   = (uint8_t *)mv_fb;
    payload.x        = 40; // Center 240x240 image on 320x240 TFT
    payload.y        = 0;
    payload.width    = 16;
    payload.height   = 16;
    payload.is_12bit = false;

    mv_frame_in_flight = true;
    if (xQueueSend(hardwareQueue, &payload, 0) != pdTRUE) {
        mv_frame_in_flight = false;
    }
}

//*******************************************************************************************************
//                      Write Character to screen square (x,y) - 32 x 24
//*******************************************************************************************************

void IF_Write(int x,int y,char ch,int colour)
{
    /*
    int xCSize = WIDTH / 32;                                                            // Work out character box size.
    int yCSize = HEIGHT / 23;
    SDL_Rect rc;
    rc.x = xCSize * x;rc.y = yCSize * y;                                                // Erase character background.
    rc.w = xCSize;rc.h = yCSize;
    SDL_SetRenderDrawColor(renderer,0,0,64,255);
    SDL_RenderFillRect(renderer,&rc);
    if (ch <= ' ' || ch > 127) return;                                                  // Don't render control and space.
    unsigned char *byteData = fontdata + (int)((ch - ' ') * 5);                         // point to the font data
    int xp,yp,pixel;
    rc.w = xCSize * 16 / 100;                                                           // Work out pixel sizes
    rc.h = yCSize * 12 / 100;
    SDL_SetRenderDrawColor(renderer,(colour & 1) ? 255:0,(colour & 2) ? 255:0,(colour & 4) ? 255:0,255);
    for (xp = 0;xp < 5;xp++)                                                            // Font data is stored vertically
    {
        rc.x = xp * rc.w + x * xCSize;                                                  // Horizontal value
        pixel = *byteData++;                                                            // Pixel data for vertical line.
        for (yp = 0;yp < 7;yp++)                                                        // Work through pixels.
        {
            if (pixel & (1 << yp))                                                      // Bit 0 is the top pixel, if set.
            {
                rc.y = yp * rc.h + y * yCSize;                                          // Vertical value
                SDL_RenderFillRect(renderer,&rc);                                       // Draw Cell.
            }
        }
    }
    */
}

//*******************************************************************************************************
//                              Terminate the interface layer
//*******************************************************************************************************

void IF_Terminate(void)
{
    mv_piezo_hz = 0;
    mv_piezo_hold_until_us = 0;
    /*
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    */
}

//*******************************************************************************************************
//                              Check to see if a key is pressed
//*******************************************************************************************************

BOOL IF_KeyPressed(char ch)
{
    if (!isalnum(ch)) return FALSE;
    if (isdigit(ch)) return isKeyPressed[ch - '0'];
    return isKeyPressed[toupper(ch)-'A'+10];
}

//*******************************************************************************************************
//                                    Control sound.
//*******************************************************************************************************

// void IF_SetSound(BOOL isOn)
// {
//     if (isSoundOn == isOn) return;                                                      // No status change.
//     isSoundOn = isOn;                                                                   // Update status
//     #ifdef SOUND
//     //SDL_PauseAudio(isOn == 0);                                                          // If sound built in, turn on/off.
//     #endif
// }

// void IF_SetPitch(int frequency)
// {
//     pitch = frequency;
//     mv_piezo_hz = pitch;
// }

void IF_SetSound(BOOL soundOn)
{
    if (!soundOn) {
        mv_piezo_hz = 0;
    }
}

// void IF_SetPitch(int frequency)
// {

//     int64_t now = esp_timer_get_time();
//     if (frequency > 0) {
//         pitch = frequency;
//         mv_piezo_hz = frequency;
//         mv_piezo_hold_until_us = now + 25000; // Minimum 25 ms blip duration
//     } else if (now >= mv_piezo_hold_until_us) {
//         pitch = 0;
//         mv_piezo_hz = 0;
//     }

// }


//*******************************************************************************************************
//                              Audio Callback Function
//*******************************************************************************************************

static void audioCallback(void *_beeper, uint8_t *_stream, int _length)
{
    //Sint16 *stream = (Sint16*) _stream;                                                 // Pointer to audio data
    uint16_t *stream = ( uint16_t*) _stream;                                                 // Pointer to audio data
    int length = _length / 2;                                                           // Length of audio data
    int i;
    for (i = 0;i < length;i++)                                                          // Fill buffer with data
    {
        stream[i] = (cyclePos > 22050 ? -32767:32767);                                  // Square Wave 
        cyclePos = (cyclePos + pitch) % 44100;                                  
    }
}

//*******************************************************************************************************
//                  Get Tick Timer - needs about a 20Hz minimum granularity.
//*******************************************************************************************************
volatile uint64_t mv_emu_sub_us = 0;
volatile uint32_t mv_sub_us_per_inst = (10 << 16); // Initial ~10 us/instruction (100 kHz)
volatile uint32_t mv_frame_inst_count = 0;

int IF_GetTime(void)
{
    //return 0;//SDL_GetTicks();
    //return (int)(esp_timer_get_time() / 1000);
    //return (long)(mv_emu_sub_us >> 16);
    //return (int)((mv_emu_sub_us >> 16) / 1000);
    return (int)(esp_timer_get_time() / 1000);

}

//*******************************************************************************************************
//                                 Process Rotary Control moves every frame
//*******************************************************************************************************

void IF_ProcessRotaryControl() {
    int currentTime = IF_GetTime();                                                     // Current ms time
    int elapsed = currentTime - lastRotaryTimeCheck;                                    // Time since last check.
    lastRotaryTimeCheck = currentTime;                                                  // Update last check.
    if (elapsed > 100) elapsed = 100;                                                   // If paused for some reason.

    elapsed = elapsed / 10;
    if (IF_KeyPressed('O')) rotaryControl -= elapsed;
    if (IF_KeyPressed('P')) rotaryControl += elapsed;

    if (rotaryControl > 100) rotaryControl = 100;                                       // Force into range
    if (rotaryControl < 0) rotaryControl = 0;
}

//*******************************************************************************************************
//                                          Synchronise system.
//*******************************************************************************************************

// static int lastSync = 0;

// void XHWISynchronise(int milliseconds) {
//     int syncTime = lastSync + milliseconds;                                             // Synchronise to this time.
//     while (IF_GetTime() < syncTime) {}                                                  // Wait for time out.
//     lastSync = IF_GetTime();                                                            // Remember time of last sync.
// }

void XHWISynchronise(int delay_ms) {
    static int64_t next_frame_us = 0;
    int64_t now = esp_timer_get_time();
    if (next_frame_us == 0) next_frame_us = now;

    int64_t remaining_us = next_frame_us - now;
    if (remaining_us > 1000) {
        vTaskDelay(pdMS_TO_TICKS(remaining_us / 1000));
    } else {
        taskYIELD();
    }
    next_frame_us += (int64_t)delay_ms * 1000;
    if (next_frame_us < esp_timer_get_time()) {
        next_frame_us = esp_timer_get_time();
    }
}

//*******************************************************************************************************
//                                          Test status of a key
//*******************************************************************************************************


BYTE8 XHWIReadKeypad(int col,int row) {
    return IF_KeyPressed(_keys[col][row]);
}

//*******************************************************************************************************
//                                          Set Sound Pitch, 0 = Off
//*******************************************************************************************************

//volatile int mv_piezo_hz = 0;



void XHWISetPitch(int freq)
{
    static int last_logged_hz = -1;
    int64_t now = esp_timer_get_time();

    if (freq > 0) {
        pitch = freq;
        mv_piezo_hz = freq;
        mv_piezo_hold_until_us = now + 35000; // Bridge single-frame LCD refresh gaps
    } else if (now >= mv_piezo_hold_until_us) {
        pitch = 0;
        mv_piezo_hz = 0;
    }

    if (mv_piezo_hz != last_logged_hz) {
        //Serial.printf("[MVEM PITCH] in=%d mv_piezo_hz=%d\n", freq, mv_piezo_hz);
        last_logged_hz = mv_piezo_hz;
    }
}
// void XHWISetPitch(int freq)
// {
//     if (freq == 0) 
//         IF_SetSound(FALSE);
//     else {
//         IF_SetPitch(freq);
//         IF_SetSound(TRUE);
//     }
// }

// void XHWISetPitch(int freq) {
//     if (freq == 0) 
//         IF_SetSound(FALSE);
//     else {
//         IF_SetPitch(freq);
//         IF_SetSound(TRUE);
//     }
// }

//*******************************************************************************************************
//                              Get Rotary Control Value (-1 if not supported)
//*******************************************************************************************************

int XHWIGetRotaryControl(void) {
    return rotaryControl;
}

}//namespace