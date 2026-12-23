#include "gametank_blitter.h"
#include "gametank_gte.h"
#include "gametank_prof.h"
#include <Arduino.h>

namespace gametank {

uint32_t get_pixel32( ScreenBuffer *surface, int x, int y )
{
    //Convert the pixels to 32 bit
    uint32_t *pixels = (uint32_t *)surface->pixels;
    
    //Get the requested pixel
    return pixels[ ( y * surface->w ) + x ];
}

// Add IRAM_ATTR to run this from fast internal RAM instead of Flash
// Define scaling mode: 1 for 2x upscale, 0 for native resolution
void IRAM_ATTR put_pixel32(uint16_t x, uint16_t y, uint16_t rgb565_color) {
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
#if GT_PROFILE
    if (running || init) {
        ++g_gt_prof.blit_mid_param_writes;
    }
#endif
    if((address % DMA_PARAMS_COUNT) == PARAM_TRIGGER) {
        trigger = value & 1;
        irq = false;
        cpu_core->ClearIRQ();
        if(trigger) {
            uint32_t cycles = ((params[Blitter::PARAM_HEIGHT] & 0x7F) * (params[Blitter::PARAM_WIDTH] & 0x7F));
#if GT_PROFILE
            ++g_gt_prof.blit_triggers;
            g_gt_prof.blit_trig_area += cycles;
#endif
            cpu_core->ScheduleIRQ(cycles, &(system_state->dma_control_irq));
            if(instant_mode) {
#if GT_PROFILE
                g_gt_prof.catchup_src = GT_CS_TRIG;
#endif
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

void Blitter::CatchUp(uint64_t cycles) {
#if GT_PROFILE
    uint32_t prof_c0 = xthal_get_ccount();
    uint8_t prof_src = g_gt_prof.catchup_src;
    if (prof_src >= GT_CS_COUNT) prof_src = GT_CS_LOOP;
    g_gt_prof.catchup_src = GT_CS_LOOP;
    ++g_gt_prof.blit_calls;
#endif
    if(cycles == 0) {
        cycles = timekeeper->totalCyclesCount - last_updated_cycle;
    }
    last_updated_cycle = timekeeper->totalCyclesCount;
#if GT_PROFILE
    if (cycles == 0) {
        ++g_gt_prof.blit_zero_calls;
        return;
    }
    uint64_t prof_stepped = cycles;
    bool prof_was_idle = (!running && !init && !trigger);
    uint64_t loc_act = 0, loc_fill = 0, loc_gram = 0;
    uint64_t loc_pix = 0, loc_trans = 0, loc_clip = 0;
    uint64_t loc_fx = 0, loc_fy = 0;
    uint32_t loc_irq = 0;
#endif
    uint8_t colorbus;
    while(cycles--) {
        // PHASE 0
            if(running) {
                --counterW;
            }
            if(init) {
                counterW = params[PARAM_WIDTH] & 0x7F;
            }

        // PHASE 1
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
#if GT_PROFILE
                if (running && system_state->dma_control_irq) ++loc_irq;
#endif
                running = false;
                irq = true;
            }

        // PHASE 2
            running = running || init;
            if(ROWCOMPLETE) counterW = params[PARAM_WIDTH] & 0x7F;

        // PHASE 3
            init = trigger;
            trigger = trigger && !init;

            if(running) {
#if GT_PROFILE
                ++loc_act;
                if (XDIR) ++loc_fx;
                if (YDIR) ++loc_fy;
#endif
                counterGX = XDIR ? ~counterGX : counterGX;
                counterGY = YDIR ? ~counterGY : counterGY;
                gram_mid_bits = (!!(counterGY & 0x80) * 2) + (!!(counterGX & 0x80) * 1);
                if(system_state->dma_control & DMA_COLORFILL_ENABLE_BIT) {
                    colorbus = ~(params[PARAM_COLOR]);
#if GT_PROFILE
                    ++loc_fill;
#endif
                } else {
                    uint32_t gOffset = ((system_state->banking & BANK_GRAM_MASK) << 16) +
                            (!!(counterGY & 0x80) << 15) +
                            (!!(counterGX & 0x80) << 14);
                    colorbus = system_state->gram[((counterGY & 0x7F) << 7) | (counterGX & 0x7F) | gOffset];
#if GT_PROFILE
                    ++loc_gram;
#endif
                }
                counterGX = XDIR ? ~counterGX : counterGX;
                counterGY = YDIR ? ~counterGY : counterGY;

                if(system_state->dma_control & DMA_COPY_ENABLE_BIT) {
                    bool not_trans = (system_state->dma_control & DMA_TRANSPARENCY_BIT) || (colorbus != 0);
                    bool in_bounds = !((counterVX & 0x80) && (system_state->banking & BANK_WRAPX_MASK))
                                  && !((counterVY & 0x80) && (system_state->banking & BANK_WRAPY_MASK));
                    if(not_trans && in_bounds) {
                        int yShift = (system_state->banking & BANK_VRAM_MASK) ? 128 : 0;
                        int vOffset = yShift << 7;
                        uint8_t target_x = counterVX & 0x7F;
                        uint8_t target_y = (counterVY & 0x7F) + yShift;

                        system_state->vram[(((counterVY & 0x7F) << 7) | target_x) | vOffset] = colorbus;
                        put_pixel32(target_x, target_y, Palette::ConvertColor(nullptr, colorbus));
#if GT_PROFILE
                        ++loc_pix;
#endif
                    }
#if GT_PROFILE
                    else if (!not_trans) {
                        ++loc_trans;
                    } else {
                        ++loc_clip;
                    }
#endif
                    ++pixels_this_frame;
                }
            }
    }
#if GT_PROFILE
    uint32_t prof_dt = xthal_get_ccount() - prof_c0;
    g_gt_prof.blit_host_cyc_total += prof_dt;
    if (prof_dt > g_gt_prof.blit_max_call_host_cyc) {
        g_gt_prof.blit_max_call_host_cyc = prof_dt;
    }
    if (g_gt_prof.in_cpu_run) {
        g_gt_prof.blit_in_cpu_host_cyc += prof_dt;
    } else {
        g_gt_prof.blit_in_loop_host_cyc += prof_dt;
    }
    if (prof_was_idle) {
        g_gt_prof.blit_idle_host_cyc += prof_dt;
        g_gt_prof.blit_idle_6502_cyc += prof_stepped;
    } else {
        g_gt_prof.blit_active_host_cyc += prof_dt;
        g_gt_prof.blit_active_6502_cyc += prof_stepped;
    }
    ++g_gt_prof.blit_src_calls[prof_src];
    g_gt_prof.blit_src_host_cyc[prof_src] += prof_dt;

    g_gt_prof.blit_active_6502_cyc += (prof_was_idle ? 0 : 0); // already accounted above
    g_gt_prof.blit_colorfill_cyc += loc_fill;
    g_gt_prof.blit_gram_copy_cyc += loc_gram;
    g_gt_prof.blit_pix_written   += loc_pix;
    g_gt_prof.blit_trans_skip    += loc_trans;
    g_gt_prof.blit_clipped       += loc_clip;
    g_gt_prof.blit_flip_x_cyc    += loc_fx;
    g_gt_prof.blit_flip_y_cyc    += loc_fy;
    g_gt_prof.blit_irq_count     += loc_irq;
    // Note: loc_act holds exact cycles with running==true (vs prof_stepped which includes setup/tail)
    (void)loc_act;
#endif
}


}//namespace
