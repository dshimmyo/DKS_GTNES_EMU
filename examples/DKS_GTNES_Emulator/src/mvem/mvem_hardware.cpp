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

static ScreenBuffer *overlay;                                                          // Overlay bitmap

#if !MVEM_PIEZO_SIMULATE
static void audioCallback(void *_beeper, uint8_t *_stream, int _length);
#endif

//*******************************************************************************************************
//                          Initialise the Interface Layer
//*******************************************************************************************************

// void IF_Initialise(int w,int h)
// {

// }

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
    uint8_t paddle_val = map_range(read_internal_adc_vaus(), MICROVISION_PADDLE_INMIN, MICROVISION_PADDLE_INMAX, 0, 100 );//inMin and inMax are 8-bit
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

// void IF_LoadOverlay(char *binFile) {
//     char buffer[128];
//     if (strlen(binFile) < 5) return;                                                    // Must be something.bin at least !
//     strcpy(buffer,binFile);strcpy(buffer+strlen(buffer)-3,"bmp");                       // Create a .bmp file name
//     overlay = NULL;//SDL_LoadBMP(buffer);                                                      // Try to load it.
//     //if (overlay != NULL)
//         //overlayTexture = SDL_CreateTextureFromSurface(renderer,overlay);
// }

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

// void IF_Write(int x,int y,char ch,int colour)
// {
// }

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

#if !MVEM_PIEZO_SIMULATE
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
#endif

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
#if MVEM_PIEZO_SIMULATE
    (void)delay_ms;
    taskYIELD();
#else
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
#endif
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



extern "C" StreamBufferHandle_t audioStreamBuffer;
extern "C" volatile int master_volume;

#if MVEM_PIEZO_SIMULATE
void XHWISetPitch(int freq)
{
    pitch = freq;
    mv_piezo_hz = 0; // Disabled so osd.cpp does not mix raw square waves over MicrovisionPiezoSynth
}
#else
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
#endif

MicrovisionPiezoSynth piezo;
static int64_t mv_last_edge_us = -1;
static int64_t mv_sample_rem = 0;

void MicrovisionPiezoSynth::init(uint32_t sampleRate) {
    // 2nd-order RBJ bandpass centered at 2600 Hz, Q = 2.5
    const float f0 = 2600.0f;
    const float Q  = 3.0f;//2.5f;//3.5;
    const float w0 = 2.0f * (float)M_PI * f0 / (float)sampleRate;
    const float alpha = sinf(w0) / (2.0f * Q);

    const float a0 = 1.0f + alpha;
    const float b0 = alpha / a0;
    const float a1 = (-2.0f * cosf(w0)) / a0;
    const float a2 = (1.0f - alpha) / a0;

    b0_q14 = (int32_t)lroundf(b0 * 16384.0f);
    a1_q14 = (int32_t)lroundf(a1 * 16384.0f);
    a2_q14 = (int32_t)lroundf(a2 * 16384.0f);

    x1 = x2 = 0;
    y1 = y2 = 0;
    current_level = 0;
    sample_cursor = 0;
    frame_samples = 0;
    mv_last_edge_us = -1;
    mv_sample_rem = 0;
}

void MicrovisionPiezoSynth::beginFrame(int numSamples) {
    if (numSamples > MAX_FRAME_SAMPLES) numSamples = MAX_FRAME_SAMPLES;
    frame_samples = numSamples;
    sample_cursor = 0;
    mv_last_edge_us = -1;
    mv_sample_rem = 0;
}

void MicrovisionPiezoSynth::advanceToSample(int targetSample) {
    if (targetSample > frame_samples) targetSample = frame_samples;
    if (targetSample <= sample_cursor) return;

    const int32_t vol = master_volume;
    const int32_t x0  = current_level;

    for (int i = sample_cursor; i < targetSample; i++) {
        int32_t y0 = (b0_q14 * (x0 - x2) - a1_q14 * y1 - a2_q14 * y2) >> 14;
        x2 = x1;
        x1 = x0;
        y2 = y1;
        y1 = y0;

        int32_t scaled = (y0 * vol) / 100;
        if (scaled >  32767) scaled =  32767;
        if (scaled < -32768) scaled = -32768;
        frame_buf[i] = (int16_t)scaled;
    }

    sample_cursor = targetSample;
}

void MicrovisionPiezoSynth::advanceBy(int deltaSamples) {
    if (deltaSamples <= 0) return;
    advanceToSample(sample_cursor + deltaSamples);
}

void MicrovisionPiezoSynth::endFrame() {
    if (frame_samples <= 0) return;
    advanceToSample(frame_samples);

    const uint8_t *ptr = (const uint8_t *)frame_buf;
    size_t remaining = (size_t)frame_samples * sizeof(int16_t);
    while (remaining > 0) {
        size_t chunk = (remaining > 256) ? 256 : remaining;
        size_t sent = xStreamBufferSend(audioStreamBuffer, ptr, chunk, portMAX_DELAY);
        if (sent == 0) break;
        ptr += sent;
        remaining -= sent;
    }
}
void MicrovisionPiezoSynth::sendAudioSlice(int startSample, int count) {
    const uint8_t *ptr = (const uint8_t *)(frame_buf + startSample);
    size_t remaining = (size_t)count * sizeof(int16_t);
    while (remaining > 0) {
        size_t chunk = (remaining > 256) ? 256 : remaining;
        size_t sent = xStreamBufferSend(audioStreamBuffer, ptr, chunk, portMAX_DELAY);
        if (sent == 0) break;
        ptr += sent;
        remaining -= sent;
    }
}

//*******************************************************************************************************
//                              Get Rotary Control Value (-1 if not supported)
//*******************************************************************************************************

int XHWIGetRotaryControl(void) {
    return rotaryControl;
}

}//namespace


extern "C" void mv_piezo_edge(int level, int64_t microseconds) {
    if (microvision::mv_last_edge_us >= 0 && microseconds > microvision::mv_last_edge_us) {
        int64_t dt_us = microseconds - microvision::mv_last_edge_us;
        if (dt_us < 50000LL) {
            int64_t num = dt_us * (int64_t)AUDIO_SAMPLE_RATE + microvision::mv_sample_rem;
            int delta_samples = (int)(num / 1000000LL);
            microvision::mv_sample_rem = num % 1000000LL;
            microvision::piezo.advanceBy(delta_samples);
        } else {
            microvision::mv_sample_rem = 0;
        }
    }
    microvision::mv_last_edge_us = microseconds;
    microvision::piezo.setDifferentialState(level ? 1 : 0);
}
