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
    if (y >= 120 || x >= GT_WIDTH) return;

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

static uint16_t s_gt_pal_bswap[256];
static bool s_gt_pal_ready = false;

static inline void ensure_gt_pal_lut() {
    if (__builtin_expect(!s_gt_pal_ready, 0)) {
        for (int i = 0; i < 256; ++i) {
            uint16_t c = Palette::ConvertColor(nullptr, (uint8_t)i);
            s_gt_pal_bswap[i] = (uint16_t)((c >> 8) | (c << 8));
        }
        s_gt_pal_ready = true;
    }
}

static inline void fill_fb16_span(uint16_t* dst, uint32_t count, uint16_t px) {
    if (count == 0) return;
    if ((uintptr_t)dst & 2) {
        *dst++ = px;
        --count;
    }
    uint32_t px32 = ((uint32_t)px << 16) | px;
    uint32_t* dst32 = (uint32_t*)dst;
    uint32_t pairs = count >> 1;
    while (pairs--) {
        *dst32++ = px32;
    }
    if (count & 1) {
        *((uint16_t*)dst32) = px;
    }
}

void Blitter::CatchUp(uint64_t cycles) {
#if GT_PROFILE
    uint32_t prof_c0 = xthal_get_ccount();
    uint8_t prof_src = g_gt_prof.catchup_src;
    if (prof_src >= GT_CS_COUNT) prof_src = GT_CS_LOOP;
    g_gt_prof.catchup_src = GT_CS_LOOP;
    ++g_gt_prof.blit_calls;
#endif
    if (cycles == 0) {
        cycles = timekeeper->totalCyclesCount - last_updated_cycle;
    }
    last_updated_cycle = timekeeper->totalCyclesCount;

    if (cycles == 0) {
#if GT_PROFILE
        ++g_gt_prof.blit_zero_calls;
#endif
        return;
    }

    if (!running && !init && !trigger) {
#if GT_PROFILE
        uint32_t prof_dt = xthal_get_ccount() - prof_c0;
        g_gt_prof.blit_host_cyc_total += prof_dt;
        if (prof_dt > g_gt_prof.blit_max_call_host_cyc) g_gt_prof.blit_max_call_host_cyc = prof_dt;
        if (g_gt_prof.in_cpu_run) g_gt_prof.blit_in_cpu_host_cyc += prof_dt;
        else g_gt_prof.blit_in_loop_host_cyc += prof_dt;
        g_gt_prof.blit_idle_host_cyc += prof_dt;
        g_gt_prof.blit_idle_6502_cyc += cycles;
        ++g_gt_prof.blit_src_calls[prof_src];
        g_gt_prof.blit_src_host_cyc[prof_src] += prof_dt;
#endif
        return;
    }

#if GT_PROFILE
    uint64_t prof_stepped = cycles;
    uint64_t loc_act = 0, loc_fill = 0, loc_gram = 0;
    uint64_t loc_pix = 0, loc_trans = 0, loc_clip = 0;
    uint64_t loc_fx = 0, loc_fy = 0;
    uint32_t loc_irq = 0;
#endif

    ensure_gt_pal_lut();

    const uint8_t  dma_ctrl     = system_state->dma_control;
    const uint8_t  banking      = system_state->banking;
    const bool     gcarry_full  = (dma_ctrl & DMA_GCARRY_BIT) != 0;
    const bool     fill_en      = (dma_ctrl & DMA_COLORFILL_ENABLE_BIT) != 0;
    const bool     copy_en      = (dma_ctrl & DMA_COPY_ENABLE_BIT) != 0;
    const bool     opaque       = (dma_ctrl & DMA_TRANSPARENCY_BIT) != 0;
    const bool     x_flip       = XDIR;
    const bool     y_flip       = YDIR;
    const bool     wrap_x       = (banking & BANK_WRAPX_MASK) != 0;
    const bool     wrap_y       = (banking & BANK_WRAPY_MASK) != 0;
    const int      yShift       = (banking & BANK_VRAM_MASK) ? 128 : 0;
    const int      vOffset      = yShift << 7;
    const uint32_t gBankBase    = (uint32_t)(banking & BANK_GRAM_MASK) << 16;
    uint8_t* const vram         = system_state->vram;
    const uint8_t* const gram   = system_state->gram;
    uint16_t* const fb16        = (uint16_t*)frame_buffer;

    const uint8_t  width_param  = params[PARAM_WIDTH] & 0x7F;
    const uint8_t  height_param = params[PARAM_HEIGHT] & 0x7F;
    const uint8_t  fill_color   = (uint8_t)~params[PARAM_COLOR];
    const uint16_t fill_bswap   = s_gt_pal_bswap[fill_color];

    while (cycles > 0) {
        if (!running && !init && !trigger) {
            break;
        }

        // Fast horizontal interior span: no ROWCOMPLETE, XRELOAD, COPYDONE, init, or trigger
        if (running && !init && !trigger && counterW > 1 && counterH >= 1) {
            uint64_t avail = (uint64_t)(counterW - 1);
            uint32_t span = (cycles < avail) ? (uint32_t)cycles : (uint32_t)avail;

            uint8_t vx = counterVX;
            uint8_t gx = counterGX;
            const uint8_t vy = counterVY;
            const uint8_t gy = counterGY;
            const uint8_t gy_eff = y_flip ? (uint8_t)~gy : gy;

#if GT_PROFILE
            loc_act += span;
            if (x_flip) loc_fx += span;
            if (y_flip) loc_fy += span;
#endif

            if (!copy_en) {
                vx = (uint8_t)(vx + span);
                if (gcarry_full) gx = (uint8_t)(gx + span);
                else gx = (uint8_t)((gx & 0xF0) | ((gx + span) & 0x0F));
            } else {
                const bool y_clipped = wrap_y && ((vy & 0x80) != 0);
                const uint8_t target_y = (uint8_t)((vy & 0x7F) + yShift);
                uint8_t* const vram_row = vram + (vOffset | ((uint32_t)(vy & 0x7F) << 7));
#if !RENDER_SCALE_2X
                uint16_t* const fb_row = (fb16 && target_y < 120) ? (fb16 + ((uint32_t)target_y << 7)) : nullptr;
#endif
                pixels_this_frame += span;

                if (fill_en) {
#if GT_PROFILE
                    loc_fill += span;
#endif
                    if (y_clipped) {
#if GT_PROFILE
                        if (!opaque && fill_color == 0) loc_trans += span;
                        else loc_clip += span;
#endif
                    } else if (!opaque && fill_color == 0) {
#if GT_PROFILE
                        loc_trans += span;
#endif
                    } else {
                        uint32_t rem = span;
                        uint8_t cur_vx = vx;
                        while (rem > 0) {
                            uint8_t vx_next = (uint8_t)(cur_vx + 1);
                            uint8_t tx = vx_next & 0x7F;
                            uint32_t run = 128U - tx;
                            if (run > rem) run = rem;

                            if (wrap_x && (vx_next & 0x80)) {
#if GT_PROFILE
                                loc_clip += run;
#endif
                            } else {
                                memset(vram_row + tx, fill_color, run);
#if !RENDER_SCALE_2X
                                if (fb_row) fill_fb16_span(fb_row + tx, run, fill_bswap);
#else
                                uint16_t c565 = Palette::ConvertColor(nullptr, fill_color);
                                for (uint32_t k = 0; k < run; ++k) put_pixel32(tx + k, target_y, c565);
#endif
#if GT_PROFILE
                                loc_pix += run;
#endif
                            }
                            cur_vx = (uint8_t)(vx_next + run - 1);
                            rem -= run;
                        }
                    }
                    vx = (uint8_t)(vx + span);
                    if (gcarry_full) gx = (uint8_t)(gx + span);
                    else gx = (uint8_t)((gx & 0xF0) | ((gx + span) & 0x0F));
                } else {
#if GT_PROFILE
                    loc_gram += span;
#endif
                    const uint32_t g_row_base = gBankBase
                        | ((uint32_t)(gy_eff & 0x80) << 8)
                        | ((uint32_t)(gy_eff & 0x7F) << 7);

                    if (gcarry_full) {
                        for (uint32_t i = 0; i < span; ++i) {
                            ++vx;
                            ++gx;
                            uint8_t gx_eff = x_flip ? (uint8_t)~gx : gx;
                            uint8_t c = gram[g_row_base | ((uint32_t)(gx_eff & 0x80) << 7) | (gx_eff & 0x7F)];
                            if (opaque || c != 0) {
                                if (!y_clipped && !(wrap_x && (vx & 0x80))) {
                                    uint8_t tx = vx & 0x7F;
                                    vram_row[tx] = c;
#if !RENDER_SCALE_2X
                                    if (fb_row) fb_row[tx] = s_gt_pal_bswap[c];
#else
                                    put_pixel32(tx, target_y, Palette::ConvertColor(nullptr, c));
#endif
#if GT_PROFILE
                                    ++loc_pix;
#endif
                                }
#if GT_PROFILE
                                else {
                                    ++loc_clip;
                                }
#endif
                            }
#if GT_PROFILE
                            else {
                                ++loc_trans;
                            }
#endif
                        }
                    } else {
                        const uint8_t gx_hi = gx & 0xF0;
                        const uint8_t gx_eff_hi = x_flip ? (uint8_t)~gx_hi : gx_hi;
                        const uint8_t* const gram_tile = gram + (g_row_base
                            | ((uint32_t)(gx_eff_hi & 0x80) << 7)
                            | (gx_eff_hi & 0x70));

                        for (uint32_t i = 0; i < span; ++i) {
                            ++vx;
                            gx = gx_hi | ((gx + 1) & 0x0F);
                            uint8_t c = gram_tile[x_flip ? ((uint8_t)~gx & 0x0F) : (gx & 0x0F)];
                            if (opaque || c != 0) {
                                if (!y_clipped && !(wrap_x && (vx & 0x80))) {
                                    uint8_t tx = vx & 0x7F;
                                    vram_row[tx] = c;
#if !RENDER_SCALE_2X
                                    if (fb_row) fb_row[tx] = s_gt_pal_bswap[c];
#else
                                    put_pixel32(tx, target_y, Palette::ConvertColor(nullptr, c));
#endif
#if GT_PROFILE
                                    ++loc_pix;
#endif
                                }
#if GT_PROFILE
                                else {
                                    ++loc_clip;
                                }
#endif
                            }
#if GT_PROFILE
                            else {
                                ++loc_trans;
                            }
#endif
                        }
                    }
                }
            }

            uint8_t gx_eff_end = x_flip ? (uint8_t)~gx : gx;
            gram_mid_bits = (uint8_t)((!!(gy_eff & 0x80) * 2) + (!!(gx_eff_end & 0x80)));
            counterVX = vx;
            counterGX = gx;
            counterW -= (uint8_t)span;
            cycles -= span;
            continue;
        }

        // Exact single-cycle 4-phase fallback for trigger/init startup, row ends, and copy completion
        --cycles;

        // PHASE 0
        if (running) {
            --counterW;
        }
        if (init) {
            counterW = width_param;
        }

        // PHASE 1
        if (running) {
            ++counterVX;
            counterGX = GCARRY(counterGX);
            if (ROWCOMPLETE) {
                ++counterVY;
                counterGY = GCARRY(counterGY);
                --counterH;
            }
        }
        if (XRELOAD) {
            counterVX = params[PARAM_VX];
            counterGX = params[PARAM_GX];
        }
        if (init) {
            counterVY = params[PARAM_VY];
            counterGY = params[PARAM_GY];
            counterH = height_param;
        }
        if (COPYDONE) {
#if GT_PROFILE
            if (running && system_state->dma_control_irq) ++loc_irq;
#endif
            running = false;
            irq = true;
        }

        // PHASE 2
        running = running || init;
        if (ROWCOMPLETE) counterW = width_param;

        // PHASE 3
        init = trigger;
        trigger = trigger && !init;

        if (running) {
#if GT_PROFILE
            ++loc_act;
            if (x_flip) ++loc_fx;
            if (y_flip) ++loc_fy;
#endif
            uint8_t gx_eff = x_flip ? (uint8_t)~counterGX : counterGX;
            uint8_t gy_eff = y_flip ? (uint8_t)~counterGY : counterGY;
            gram_mid_bits = (uint8_t)((!!(gy_eff & 0x80) * 2) + (!!(gx_eff & 0x80)));

            uint8_t colorbus;
            if (fill_en) {
                colorbus = fill_color;
#if GT_PROFILE
                ++loc_fill;
#endif
            } else {
                uint32_t gOffset = gBankBase
                    | ((uint32_t)(gy_eff & 0x80) << 8)
                    | ((uint32_t)(gx_eff & 0x80) << 7);
                colorbus = gram[((uint32_t)(gy_eff & 0x7F) << 7) | (gx_eff & 0x7F) | gOffset];
#if GT_PROFILE
                ++loc_gram;
#endif
            }

            if (copy_en) {
                bool not_trans = opaque || (colorbus != 0);
                bool in_bounds = !(wrap_x && (counterVX & 0x80))
                              && !(wrap_y && (counterVY & 0x80));
                if (not_trans && in_bounds) {
                    uint8_t target_x = counterVX & 0x7F;
                    uint8_t target_y = (uint8_t)((counterVY & 0x7F) + yShift);
                    vram[(((uint32_t)(counterVY & 0x7F) << 7) | target_x) | vOffset] = colorbus;
#if !RENDER_SCALE_2X
                    if (fb16 && target_y < 120) {
                        fb16[((uint32_t)target_y << 7) | target_x] = s_gt_pal_bswap[colorbus];
                    }
#else
                    put_pixel32(target_x, target_y, Palette::ConvertColor(nullptr, colorbus));
#endif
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
    g_gt_prof.blit_active_host_cyc += prof_dt;
    g_gt_prof.blit_active_6502_cyc += prof_stepped;
    ++g_gt_prof.blit_src_calls[prof_src];
    g_gt_prof.blit_src_host_cyc[prof_src] += prof_dt;

    g_gt_prof.blit_colorfill_cyc += loc_fill;
    g_gt_prof.blit_gram_copy_cyc += loc_gram;
    g_gt_prof.blit_pix_written   += loc_pix;
    g_gt_prof.blit_trans_skip    += loc_trans;
    g_gt_prof.blit_clipped       += loc_clip;
    g_gt_prof.blit_flip_x_cyc    += loc_fx;
    g_gt_prof.blit_flip_y_cyc    += loc_fy;
    g_gt_prof.blit_irq_count     += loc_irq;
    (void)loc_act;
#endif
}

}//namespace
