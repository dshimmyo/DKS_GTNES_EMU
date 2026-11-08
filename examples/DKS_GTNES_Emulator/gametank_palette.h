#pragma once
//#include "SDL_inc.h"
#include <Arduino.h>
#include <stdint.h>

namespace gametank {
#ifndef NUM_PALLETS
#define NUM_PALLETS 4
#endif
#define PALETTE_SELECT_OLD 0
#define PALETTE_SELECT_CAPTURE 256
#define PALETTE_SELECT_SCALED 512
#define PALETTE_SELECT_HDMI 768

extern uint8_t gt_palette_vals[768 * NUM_PALLETS];

struct ScreenBuffer {
    uint8_t* pixels; // Or uint16_t* depending on your color depth (e.g., RGB565)
    int w;
    int h;
    int pitch;
};

extern int palette_select;
extern uint16_t current_palette_lut[];

typedef struct RGB_Color {
	uint8_t r, g, b;
} RGB_Color;

// class Palette {
// public:
//     static uint16_t ConvertColor(ScreenBuffer* target, uint8_t index);
// };

//struct Palette {
//class Palette {
    //static uint16_t ConvertColor(ScreenBuffer* target, uint8_t index);
    namespace Palette {
    inline uint16_t ConvertColor(ScreenBuffer* target, uint8_t index) {
		return current_palette_lut[index];
    }
    }
//};
}