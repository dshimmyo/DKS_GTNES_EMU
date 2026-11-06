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

// Add IRAM_ATTR to run this from fast internal RAM instead of Flash
void IRAM_ATTR put_pixel32(uint16_t x, uint16_t y, uint16_t rgb565_color) {
    if (!frame_buffer) return;

    // Early Cull: Since y maps to (y*2)-8, y=0,1,2,3 and y=124,125,126,127 
    // are entirely off the 240px screen. Drop them immediately.
    // Also protect against out-of-bounds X.
    if (y < 4 || y > 123 || x > 127) return;

    // Endian swap
    uint16_t swapped_color = (rgb565_color >> 8) | (rgb565_color << 8);

    // 32-bit write trick: Pack two 16-bit pixels into a single 32-bit variable
    // This allows us to draw two horizontal pixels at exactly the same time.
    uint32_t color32 = (swapped_color << 16) | swapped_color;

    // Direct Memory Offset Math (No Loops)
    // Cast frame_buffer to 32-bit so each index moves by 2 pixels
    uint32_t* fb32 = (uint32_t*)frame_buffer;
    
    // (y - 4) shifts the starting Y down to 0.
    // * 256 moves down by rows (in 32-bit indexing, 256 is exactly 2 rows of 256 pixels)
    int base_idx_32 = ((y - 4) * 256) + x;

    // Write top 2 pixels
    fb32[base_idx_32] = color32;
    // Write bottom 2 pixels (stride is 128 32-bit words for a 256-pixel width row)
    fb32[base_idx_32 + 128] = color32;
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
    uint8_t colorbus;
    while(cycles--) {
        //PHASE 0
            //Decrement Width Counter
            //or Load if INIT
            if(running) {
                --counterW;
            }

            if(init) {
                counterW = params[PARAM_WIDTH] & 0x7F;
            }

        //PHASE 1
            //Decrement Height counter or load if INIT
            //Increment counterVX, counterVY, GX, GY counters or load if INIT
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

            if(COPYDONE) {
                running = false;
                irq = true;
            }

        //PHASE 2
            //Reload width counter if it ran out
            //Set RUNNING and reset TRIGGER if TRIGGER is set
            running = running || init;
            if(ROWCOMPLETE) counterW = params[PARAM_WIDTH] & 0x7F;

        //PHASE 3
            //Framebuffer write strobe
            //Depending on spritecolor, transen, offscr_x/y, wrap_x/y
            //Set INIT if TRIGGER, else reset INIT
            init = trigger;
            trigger = trigger && !init;

            if(running) {
                counterGX = XDIR ? ~counterGX : counterGX;
                counterGY = YDIR ? ~counterGY : counterGY;
                gram_mid_bits = (!!(counterGY & 0x80) * 2) + (!!(counterGX & 0x80) * 1);
                if(system_state->dma_control & DMA_COLORFILL_ENABLE_BIT) {
                    colorbus = ~(params[PARAM_COLOR]);
                } else {
                    uint32_t gOffset = ((system_state->banking & BANK_GRAM_MASK) << 16) + 
                            (!!(counterGY & 0x80) << 15) +
                            (!!(counterGX & 0x80) << 14);
                    colorbus = system_state->gram[((counterGY & 0x7F) << 7) | (counterGX & 0x7F) | gOffset];
                }
                counterGX = XDIR ? ~counterGX : counterGX;
                counterGY = YDIR ? ~counterGY : counterGY;

                if(system_state->dma_control & DMA_COPY_ENABLE_BIT) {
                    if(((system_state->dma_control & DMA_TRANSPARENCY_BIT) || (colorbus != 0))
                        && !((counterVX & 0x80) && (system_state->banking & BANK_WRAPX_MASK))
                        && !((counterVY & 0x80) && system_state->banking & BANK_WRAPY_MASK)) 
                    {
                        int yShift = (system_state->banking & BANK_VRAM_MASK) ? 128 : 0;
                        int vOffset = yShift << 7;
                        uint8_t target_x = counterVX & 0x7F;
                        uint8_t target_y = (counterVY & 0x7F) + yShift;

                        // Update internal vram array
                        system_state->vram[(((counterVY & 0x7F) << 7) | target_x) | vOffset] = colorbus;

                        // Render directly into our 16-bit display frame buffer
                        //put_pixel32(target_x, target_y, Palette::ConvertColor(nullptr, colorbus));
                        put_pixel32(target_x, target_y, Palette::ConvertColor(nullptr, colorbus));
                    }
                    ++pixels_this_frame;
                }
            }

    }
}
}//namespace
