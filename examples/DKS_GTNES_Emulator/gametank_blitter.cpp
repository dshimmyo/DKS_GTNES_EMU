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

void put_pixel32(uint16_t x, uint16_t y, uint16_t rgb565_color) {
    if (!frame_buffer) return;

    // Swap the bytes from the emulator (Little-Endian) for the TFT (Big-Endian)
    uint16_t swapped_color = (rgb565_color >> 8) | (rgb565_color << 8);
    // Force everything the blitter touches to Green (0x07E0 swapped for SPI = 0xE007)
    //uint16_t swapped_color = 0xE007;


    // Scale 128x128 to 256x256, shift up by 8 to crop overscan to 240 height
    int scaled_x = x * 2;
    int scaled_y = (y * 2) - 8; 

    // Draw the 2x2 pixel block directly into the DMA buffer
    for (int dy = 0; dy < 2; dy++) {
        int draw_y = scaled_y + dy;
        if (draw_y < 0 || draw_y >= 240) continue; 

        for (int dx = 0; dx < 2; dx++) {
            int draw_x = scaled_x + dx;
            if (draw_x >= 0 && draw_x < 256) {
                frame_buffer[(draw_y * 256) + draw_x] = swapped_color;
            }
        }
    }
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

void Blitter::SetParam(uint16_t address, uint8_t value) {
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
