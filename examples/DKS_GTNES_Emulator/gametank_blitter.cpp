#include "gametank_blitter.h"
#include "gametank_gte.h"
namespace gametank {

uint32_t get_pixel32( ScreenBuffer *surface, int x, int y )
{
    //Convert the pixels to 32 bit
    uint32_t *pixels = (uint32_t *)surface->pixels;
    
    //Get the requested pixel
    return pixels[ ( y * surface->w ) + x ];
}

uint8_t get_pixel8(ScreenBuffer *surface, int x, int y) {
    // Use pitch if defined, otherwise fall back to width
    int row_stride = (surface->pitch > 0) ? surface->pitch : surface->w;
    return surface->pixels[(y * row_stride) + x];
}

void put_pixel8(ScreenBuffer *surface, int x, int y, uint8_t pixel) {
    int row_stride = (surface->pitch > 0) ? surface->pitch : surface->w;
    surface->pixels[(y * row_stride) + x] = pixel;
}
extern "C" {
    uint16_t get_pixel16(ScreenBuffer *surface, int x, int y) {
        if (!surface || !surface->pixels) return 0;
        uint16_t *pixels = (uint16_t *)surface->pixels;
        int row_stride = (surface->pitch > 0) ? surface->pitch : surface->w;
        return pixels[(y * row_stride) + x];
    }

    void put_pixel16(ScreenBuffer *surface, int x, int y, uint16_t pixel) {
        if (!surface || !surface->pixels) return;
        uint16_t *pixels = (uint16_t *)surface->pixels;
        int row_stride = (surface->pitch > 0) ? surface->pitch : surface->w;
        pixels[(y * row_stride) + x] = pixel;
    }
}

void Blitter::SetParam(uint8_t address, uint8_t value) {
    if((address % DMA_PARAMS_COUNT) == PARAM_TRIGGER) {
        trigger = value & 1;
        irq = false;
        cpu_core->ClearIRQ();
        if(trigger) {
            uint32_t cycles = ((params[Blitter::PARAM_HEIGHT] & 0x7F) * (params[Blitter::PARAM_WIDTH] & 0x7F));
            cpu_core->ScheduleIRQ(cycles, &(system_state->dma_control_irq));
            if(instant_mode) {
                CatchUp(cycles);
            }
        }
    } else {
        params[address % DMA_PARAMS_COUNT] = value;
    }
}

#define ROWCOMPLETE (counterW == 0)
#define XRELOAD (ROWCOMPLETE || init)
#define COPYDONE (counterH == 0)
#define XDIR (!!(params[PARAM_WIDTH] & 0x80))
#define YDIR (!!(params[PARAM_HEIGHT] & 0x80))
#define GCARRY(val) ((system_state->dma_control & DMA_GCARRY_BIT) ? val+1 : ((val & 0xF0) | ((val+1) & 0x0F)))

//void Blitter::CatchUp(uint64_t cycles) {
void Blitter::CatchUp(uint64_t cycles) {
    if(cycles == 0) {
        cycles = timekeeper->totalCyclesCount - last_updated_cycle;
    }
    last_updated_cycle = timekeeper->totalCyclesCount;
    
    // ---- HOIST: constants that don't change per pixel ----
    const uint16_t* palette = current_palette_lut;
    uint32_t* fb32 = (uint32_t*)frame_buffer;
    
    const bool colorfill_en = system_state->dma_control & DMA_COLORFILL_ENABLE_BIT;
    const bool copy_en    = system_state->dma_control & DMA_COPY_ENABLE_BIT;
    const bool trans_en   = system_state->dma_control & DMA_TRANSPARENCY_BIT;
    const bool wrapx     = system_state->banking & BANK_WRAPX_MASK;
    const bool wrapy     = system_state->banking & BANK_WRAPY_MASK;
    const int yShift     = (system_state->banking & BANK_VRAM_MASK) ? 128 : 0;
    const int vOffset    = yShift << 7;
    const uint32_t gBaseOffset = (system_state->banking & BANK_GRAM_MASK) << 16;
    
    uint8_t* vram = system_state->vram;
    const uint8_t* gram = system_state->gram;
    
    while(cycles--) {
        // ===== PHASE 0 =====
        if(running) --counterW;
        if(init) counterW = params[PARAM_WIDTH] & 0x7F;
        
        // ===== PHASE 1 =====
        if(running) {
            ++counterVX;
            counterGX = GCARRY(counterGX);
            if(ROWCOMPLETE) {
                ++counterVY;
                counterGY = GCARRY(counterGY);
                --counterH;
            }
        }
        if(XRELOAD) {
            counterVX = params[PARAM_VX];
            counterGX = params[PARAM_GX];
        }
        if(init) {
            counterVY = params[PARAM_VY];
            counterGY = params[PARAM_GY];
            counterH = params[PARAM_HEIGHT] & 0x7F;
        }
        if(COPYDONE) { running = false; irq = true; }
        
        // ===== PHASE 2 =====
        running = running || init;
        if(ROWCOMPLETE) counterW = params[PARAM_WIDTH] & 0x7F;
        
        // ===== PHASE 3 =====
        init = trigger;
        trigger = trigger && !init;
        
        if(running) {
            // ---- Apply direction negation for G coordinate ----
            // (this affects the GRAM page selection — DO NOT REMOVE)
            counterGX = XDIR ? ~counterGX : counterGX;
            counterGY = YDIR ? ~counterGY : counterGY;
            
            // Compute middle bits (page selector) from negated values
            uint32_t gram_mid_bits = (!!(counterGY & 0x80) * 2) + (!!(counterGX & 0x80) * 1);
            
            // Determine color
            uint8_t colorbus;
            if(colorfill_en) {
                colorbus = ~(params[PARAM_COLOR]);
            } else {
                uint32_t gOffset = gBaseOffset + (gram_mid_bits << 14);
                colorbus = gram[((counterGY & 0x7F) << 7) | (counterGX & 0x7F) | gOffset];
            }
            
            // ---- Un-negate before blit write ----
            counterGX = XDIR ? ~counterGX : counterGX;
            counterGY = YDIR ? ~counterGY : counterGY;
            
            if(copy_en) {
                // Transparency + wrap bounds check (matches original)
                bool ok = true;
                if(!trans_en && colorbus == 0) ok = false;
                if(ok && wrapx && (counterVX & 0x80)) ok = false;
                if(ok && wrapy && (counterVY & 0x80)) ok = false;
                
                if(ok) {
                    uint8_t tx = counterVX & 0x7F;
                    uint8_t ty_raw = counterVY & 0x7F;
                    
                    // vram write
                    vram[(ty_raw << 7) | tx | vOffset] = colorbus;
                    
                    // Framebuffer write (2x scaled)
                    #if RENDER_SCALE_2X
                    if ((unsigned)(ty_raw - 4) < 120) {
                        uint16_t rgb = palette[colorbus];
                        uint16_t swapped = (rgb >> 8) | (rgb << 8);
                        uint32_t color32 = ((uint32_t)swapped << 16) | swapped;
                        int idx = (ty_raw - 4) * 256 + tx;
                        fb32[idx] = color32;
                        fb32[idx + 128] = color32;
                    }
                    #else
                    if (ty_raw < 120 && tx < 128) {
                        uint16_t rgb = palette[colorbus];
                        uint16_t swapped = (rgb >> 8) | (rgb << 8);
                        uint16_t* fb16 = (uint16_t*)frame_buffer;
                        fb16[ty_raw * 128 + tx] = swapped;
                    }
                    #endif
                }
                ++pixels_this_frame;
            }
        }
    }
}
}//namespace
