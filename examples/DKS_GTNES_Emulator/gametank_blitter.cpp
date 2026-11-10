#include "gametank_blitter.h"
#include "gametank_gte.h"

namespace gametank {

QueueHandle_t blitterQueue = NULL;
SystemState* core0_system_state_ptr = nullptr; 

// --- CONSUMER TASK (Runs on Core 0) ---
void IRAM_ATTR blitter_task_core0(void* pvParameters) {
    BlitCmd cmd;

    while (1) {
        if (xQueueReceive(blitterQueue, &cmd, portMAX_DELAY) == pdTRUE) {
            if (core0_system_state_ptr != nullptr) {
                Blitter::executeBlit(cmd, core0_system_state_ptr);
            }
        }
    }
}

// --- INITIALIZER ---
void Blitter::initRTOS() {
    if (blitterQueue == NULL) {
        blitterQueue = xQueueCreate(256, sizeof(BlitCmd));

        xTaskCreatePinnedToCore(
            blitter_task_core0,
            "BlitterCore0",
            4096,
            NULL,
            5,
            NULL,
            0 // Core 0
        );
    }
}

// --- PRODUCER TRIGGER (Called from SetParam on Core 1) ---
void IRAM_ATTR Blitter::triggerFrom6502() {
    if (blitterQueue == NULL) {
        return; // Prevents crash if 6502 triggers a blit before initRTOS completes
    }

    BlitCmd cmd;

    for(int i = 0; i < DMA_PARAMS_COUNT; i++) {
        cmd.params[i] = params[i];
    }
    cmd.dma_control = system_state->dma_control;
    cmd.banking = system_state->banking;

    core0_system_state_ptr = system_state;

    xQueueSend(blitterQueue, &cmd, 0);
}

void Blitter::SetParam(uint8_t address, uint8_t value) {
    if((address % DMA_PARAMS_COUNT) == PARAM_TRIGGER) {
        trigger = value & 1;
        irq = false;
        cpu_core->ClearIRQ();
        if(trigger) {
            uint32_t cycles = ((params[Blitter::PARAM_HEIGHT] & 0x7F) * (params[Blitter::PARAM_WIDTH] & 0x7F));
            cpu_core->ScheduleIRQ(cycles, &(system_state->dma_control_irq));
            triggerFrom6502(); 
        }
    } else {
        params[address % DMA_PARAMS_COUNT] = value;
    }
}

#define GCARRY(val) ((cmd.dma_control & DMA_GCARRY_BIT) ? val+1 : ((val & 0xF0) | ((val+1) & 0x0F)))
#define XDIR (!!(cmd.params[PARAM_WIDTH] & 0x80))
#define YDIR (!!(cmd.params[PARAM_HEIGHT] & 0x80))

void IRAM_ATTR Blitter::executeBlit(const BlitCmd& cmd, SystemState* state) {
    uint8_t cW = cmd.params[PARAM_WIDTH] & 0x7F;
    uint8_t cH = cmd.params[PARAM_HEIGHT] & 0x7F;
    uint8_t cVX = cmd.params[PARAM_VX];
    uint8_t cVY = cmd.params[PARAM_VY];
    uint8_t cGX = cmd.params[PARAM_GX];
    uint8_t cGY = cmd.params[PARAM_GY];
    uint8_t colorbus;

    while (cH > 0 || cW > 0) {
        cGX = XDIR ? ~cGX : cGX;
        cGY = YDIR ? ~cGY : cGY;

        if (cmd.dma_control & DMA_COLORFILL_ENABLE_BIT) {
            colorbus = ~(cmd.params[PARAM_COLOR]);
        } else {
            uint32_t gOffset = ((cmd.banking & BANK_GRAM_MASK) << 16) + 
                               (!!(cGY & 0x80) << 15) +
                               (!!(cGX & 0x80) << 14);
            colorbus = state->gram[((cGY & 0x7F) << 7) | (cGX & 0x7F) | gOffset];
        }

        cGX = XDIR ? ~cGX : cGX;
        cGY = YDIR ? ~cGY : cGY;

        if (cmd.dma_control & DMA_COPY_ENABLE_BIT) {
            if (((cmd.dma_control & DMA_TRANSPARENCY_BIT) || (colorbus != 0))
                && !((cVX & 0x80) && (cmd.banking & BANK_WRAPX_MASK))
                && !((cVY & 0x80) && (cmd.banking & BANK_WRAPY_MASK))) 
            {
                int yShift = (cmd.banking & BANK_VRAM_MASK) ? 128 : 0;
                int vOffset = yShift << 7;
                uint8_t target_x = cVX & 0x7F;
                uint8_t target_y = (cVY & 0x7F) + yShift;

                state->vram[(((cVY & 0x7F) << 7) | target_x) | vOffset] = colorbus;
                put_pixel32(target_x, target_y, Palette::ConvertColor(nullptr, colorbus));
            }
        }

        if (cW > 0) cW--;

        cVX++;
        cGX = GCARRY(cGX);

        if (cW == 0) {
            if (cH > 0) {
                cVY++;
                cGY = GCARRY(cGY);
                cH--;
                if (cH > 0) {
                    cW = cmd.params[PARAM_WIDTH] & 0x7F;
                    cVX = cmd.params[PARAM_VX];
                    cGX = cmd.params[PARAM_GX];
                }
            }
        }
    }
}

void IRAM_ATTR Blitter::sync() {
    if (blitterQueue != NULL) {
        while (uxQueueMessagesWaiting(blitterQueue) > 0) {
            esp_rom_delay_us(5); // Sub-millisecond spin yield
        }
    }
}

extern "C" {
    uint32_t get_pixel32(ScreenBuffer *surface, int x, int y) {
        uint32_t *pixels = (uint32_t *)surface->pixels;
        return pixels[(y * surface->w) + x];
    }

    void IRAM_ATTR put_pixel32(uint16_t x, uint16_t y, uint16_t rgb565_color) {
        if (!frame_buffer) return;

    #if RENDER_SCALE_2X
        if (y < 4 || y > 123 || x > 127) return;

        uint16_t swapped_color = (rgb565_color >> 8) | (rgb565_color << 8);
        uint32_t color32 = (swapped_color << 16) | swapped_color;

        uint32_t* fb32 = (uint32_t*)frame_buffer;
        int base_idx_32 = ((y - 4) * 256) + x;

        fb32[base_idx_32] = color32;
        fb32[base_idx_32 + 128] = color32;
    #else
        if (y >= GT_HEIGHT || x >= GT_WIDTH) return;

        uint16_t swapped_color = (rgb565_color >> 8) | (rgb565_color << 8);
        uint16_t* fb16 = (uint16_t*)frame_buffer;
        
        int base_idx_16 = (y * GT_WIDTH) + x;
        fb16[base_idx_16] = swapped_color;
    #endif
    }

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

uint8_t get_pixel8(ScreenBuffer *surface, int x, int y) {
    int row_stride = (surface->pitch > 0) ? surface->pitch : surface->w;
    return surface->pixels[(y * row_stride) + x];
}

void put_pixel8(ScreenBuffer *surface, int x, int y, uint8_t pixel) {
    int row_stride = (surface->pitch > 0) ? surface->pitch : surface->w;
    surface->pixels[(y * row_stride) + x] = pixel;
}

} // namespace gametank