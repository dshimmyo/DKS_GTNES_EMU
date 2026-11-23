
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
#include "../../hw_config.h"

#ifndef _HARDWARE_H
#define _HARDWARE_H

namespace microvision {

//void IF_Initialise(int w,int h);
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
    void advanceBy(int deltaSamples);
    inline void setDifferentialState(int8_t diffState) {
        current_level = (int32_t)diffState * MVEM_PIEZO_LEVEL;//12288;//8192;//16384;//4096
    }
    void endFrame();
    void sendAudioSlice(int startSample, int count);

private:
    static constexpr int MAX_FRAME_SAMPLES = 2048;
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
extern "C" void mv_piezo_edge(int level, int64_t microseconds);

#endif
