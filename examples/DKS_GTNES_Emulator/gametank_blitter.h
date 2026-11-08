#include <cstdint>
#include "gametank_timekeeper.h"
#include "gametank_system_state.h"
//#include "SDL_inc.h"
#include "gametank_mos6502.h"
#include "gametank_palette.h"
#include "gametank_gte.h"

namespace gametank {

#define DMA_PARAMS_COUNT 8

#define DMA_COPY_ENABLE_BIT 1
#define DMA_VID_OUT_PAGE_BIT 2
#define DMA_VSYNC_NMI_BIT 4
#define DMA_COLORFILL_ENABLE_BIT 8
#define DMA_GCARRY_BIT 16
#define DMA_CPU_TO_VRAM 32
#define DMA_COPY_IRQ_BIT 64
#define DMA_TRANSPARENCY_BIT 128


extern "C" {
    uint32_t get_pixel32( ScreenBuffer *surface, int x, int y );
    // void put_pixel32(uint16_t x, uint16_t y, uint16_t rgb565_color);
    
    // Add IRAM_ATTR to run this from fast internal RAM instead of Flash
    // Define scaling mode: 1 for 2x upscale, 0 for native resolution
    inline void IRAM_ATTR put_pixel32(uint16_t x, uint16_t y, uint16_t rgb565_color) {
        if (!frame_buffer) return;

    #if RENDER_SCALE_2X
        // --- 2X SCALING PATH ---
        if (y < 4 || y > 123 || x > 127) return;

        uint16_t swapped_color = (rgb565_color >> 8) | (rgb565_color << 8);
        uint32_t color32 = (swapped_color << 16) | swapped_color;

        uint32_t* fb32 = (uint32_t*)frame_buffer;
        int base_idx_32 = ((y - 4) * 256) + x;

        fb32[base_idx_32] = color32;
        fb32[base_idx_32 + 128] = color32; // Vertical duplication

    #else
        // --- NATIVE 1:1 PATH ---
        // Assuming native dimensions (e.g., 128x120 or standard GameTank native width)
        if (y >= GT_HEIGHT || x >= GT_WIDTH) return;

        uint16_t swapped_color = (rgb565_color >> 8) | (rgb565_color << 8);
        uint16_t* fb16 = (uint16_t*)frame_buffer;
        
        int base_idx_16 = (y * GT_WIDTH) + x;
        fb16[base_idx_16] = swapped_color;
    #endif
    }

    void put_pixel16(ScreenBuffer *surface, int x, int y, uint16_t pixel);
    uint16_t get_pixel16(ScreenBuffer *surface, int x, int y);
}

uint8_t get_pixel8(ScreenBuffer *surface, int x, int y);
void put_pixel8(ScreenBuffer *surface, int x, int y, uint8_t pixel);

class Blitter {
private:
    mos6502*& cpu_core;
    Timekeeper* timekeeper;
    SystemState* system_state;

    uint8_t counterVX;
    uint8_t counterVY;
    uint8_t counterGX;
    uint8_t counterGY;
    uint8_t counterW;
    uint8_t counterH;

    uint8_t params[DMA_PARAMS_COUNT];

    bool trigger;
    bool init;
    bool irq;
    bool running;

    uint64_t last_updated_cycle = 0;

public:
    static const uint8_t PARAM_VX      = 0;
    static const uint8_t PARAM_VY      = 1;
    static const uint8_t PARAM_GX      = 2;
    static const uint8_t PARAM_GY      = 3;
    static const uint8_t PARAM_WIDTH   = 4;
    static const uint8_t PARAM_HEIGHT  = 5;
    static const uint8_t PARAM_TRIGGER = 6;
    static const uint8_t PARAM_COLOR   = 7;

    bool instant_mode = false;
    uint64_t pixels_this_frame = 0;
    
    uint8_t gram_mid_bits;

    Blitter(mos6502*& cpu_core, Timekeeper* timekeeper, SystemState* system_state) 
        : cpu_core(cpu_core), timekeeper(timekeeper), system_state(system_state) {};

    void SetParam(uint8_t address, uint8_t value);
    void CatchUp(uint64_t cycles=0);
};
}