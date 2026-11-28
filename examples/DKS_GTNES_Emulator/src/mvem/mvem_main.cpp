//*******************************************************************************************************
//*******************************************************************************************************
//
//      Name:       Main.C
//      Purpose:    Main program.
//      Author:     Paul Robson
//      Date:       1st January 2014
//
//*******************************************************************************************************
//*******************************************************************************************************

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "mvem_general.h"
#include "mvem_hardware.h"
#include "mvem_core11.h"
#include "mvem_system.h"
#include "mvem_main.h"//shared
#include "Arduino.h"
#include "../../tft_driver.h"
#if BLOCK_BUSTER_240
    #include "../../Block_Buster_240.h"
#else
    #include "../../Block_Buster.h"
#endif
#include "../../osd.h"

volatile bool mv_frame_in_flight = false;
//extern "C" void osd_init_fast_adc(void);
extern TFTDriver tft;

//*******************************************************************************************************
//                                              Main Program
//*******************************************************************************************************
namespace microvision{

mvem_t microvision_console;
#if MVEM_PIEZO_SIMULATE
const int samples_per_frame = AUDIO_SAMPLE_RATE / 30;
#endif

int microvision_main(void)
{
    BOOL quit = FALSE;
    int w = 0, h = 0;
    mv_frame_in_flight = false;

// #if !MVEM_PIEZO_SIMULATE
//     IF_Initialise(w, h);
// #endif
    if (osd_gametank_init_sound() != 0) Serial.println("[OSD] Microvision Sound Init FAILED"); 
#if MVEM_PIEZO_SIMULATE
    piezo.init(AUDIO_SAMPLE_RATE);
#endif
    IF_SetSound(TRUE);

    const char *file = microvision_console.filename;
    if (file == nullptr || file[0] == '\0') {
        Serial.println("[MVEM] Error: microvision_console.filename is empty");
        IF_Terminate();
        return -1;
    }

    BOOL bDebug = (file[0] == '@');
    SYS_SetMode(bDebug);
    if (bDebug) file++;
    //load overlay here
    #if BLOCK_BUSTER_240
    tft.drawRGBBitmap(40,0,Block_Buster_240,240,240);
    #else
    tft.drawRGBBitmap(0, 0, Block_Buster, 320, 240);
    #endif
    C11_LoadAndReorganise(file);
    int checksum = C11_ROMCheckSum();
    Serial.printf("[MVEM] ROM Checksum: 0x%04X\n", checksum);
    C11_DetectHardware();
    C11_Reset();
    //::osd_init_fast_adc(); //redundant
    tft.init_gametank_dma_buffers();
    while (!quit)
    {
        IF_ProcessRotaryControl();
#if MVEM_PIEZO_SIMULATE
        piezo.beginFrame(samples_per_frame);
#endif
        quit = IF_Render(SYS_Process());
#if MVEM_PIEZO_SIMULATE
        piezo.endFrame();
#endif
    }

    IF_Terminate();
    mv_frame_in_flight = false;
    return 0;
}

}
/*

    Fixes:

    8-1-14     1    Released.
    8-1-14     2    Fixed bug where sound not turned off if < 2 transitions to speaker line in a frame.
    9-1-14     3    Uprated speed to 500Khz Clock. Fixed overflow bug in sound frequency.
    11-1-14    4    Fixed to load LFSR-ordered binaries. Fixed LDX and BIT operand problem.
    13-1-14    5    Fixed Keypad wiring. Added checksum to detect cartridge variations.
    14-1-14    6    Added Rotary Control support.
    16-1-14    7    Fixed so handles column/row write, with adjustable rendering and latency row/colum switching.
    18-1-14    8    Added ASSERT() checking to attempt to fix wierd Windows problem.
    23-1-14    9    Removed switchable rendering, it doesn't work. Added Bowling Checksum.
    23-1-14    10   Added Pixel-based Latency stuff.
    24-1-14    11   Added Pinball Checksum (uses Rotary control). Added Mouse Control of Paddle. Changed non-debug display. Added overlays. 
                    Added Pinball-compatible rotary control.
    18-3-14    13   Added checksums for all known cartridges. 
                    Fixed Sea Duel opening display (no updating of latches in a frame)
                    Memory assumed clear on start by Sea Duel
                    Latency not reduced when no transfers from address latches to output latches in a frame.
                    Added variable speed, primarily for Sea Duel
                    Added paddle controls for those carts known to use them.
                    Now starts in run mode, @ switches to debugger on start up.
                    Added option to change screen size
                    Set up Paddle variables for paddle games.

    TODO: Mouse support in Windows does not work.

*/