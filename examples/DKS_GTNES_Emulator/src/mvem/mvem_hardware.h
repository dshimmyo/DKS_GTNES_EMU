
//*******************************************************************************************************
//*******************************************************************************************************
//
//      Name:       Hardware.H
//      Purpose:    Hardware Interface Headers
//      Author:     Paul Robson
//      Date:       1st January 2014
//
//*******************************************************************************************************
//*******************************************************************************************************

#include "mvem_general.h"
#include <stdint.h>
#include <math.h>

#ifndef _HARDWARE_H
#define _HARDWARE_H

namespace microvision {

void IF_Initialise(int w,int h);
BOOL IF_Render(BOOL debugMode);
void IF_Terminate(void);
//void IF_Write(int x,int y,char ch,int colour);
BOOL IF_KeyPressed(char ch);
void IF_SetSound(BOOL isOn);
void IF_SetPitch(int frequency);
int  IF_GetTime(void);
void IF_RenderScreen(BOOL debugMode); 
void IF_ProcessRotaryControl();
// void IF_LoadOverlay(char *binFile);
struct ScreenBuffer {
    uint8_t* pixels; // Or uint16_t* depending on your color depth (e.g., RGB565)
    int w;
    int h;
    int pitch;
};

class MicrovisionPiezoSynth {
public:
    void init(uint32_t sampleRate);
    void beginFrame(int numSamples);
    void advanceToSample(int targetSample);
    inline void setDifferentialState(int8_t diffState) {
        current_level = (int32_t)diffState * 16384;
    }
    void endFrame();

private:
    static constexpr int MAX_FRAME_SAMPLES = 1024;
    int16_t frame_buf[MAX_FRAME_SAMPLES];
    int32_t b0_q14 = 0, a1_q14 = 0, a2_q14 = 0;
    int32_t x1 = 0, x2 = 0;
    int32_t y1 = 0, y2 = 0;
    int32_t current_level = 0;
    int sample_cursor = 0;
    int frame_samples = 0;
};

extern MicrovisionPiezoSynth piezo;

}//namespace microvision
extern "C" void mv_piezo_set_pins(int pinA, int pinB);
extern "C" void mv_piezo_sync_cycle(int elapsed_cycles, int total_cycles_per_frame, int samples_per_frame);
extern "C" void mv_piezo_edge(int level, int64_t microseconds);

#endif
