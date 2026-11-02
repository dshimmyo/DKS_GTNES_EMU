#include "gametank_palette.h"
#include "gametank_gametank_palette.h"
#include <Arduino.h>

namespace gametank {
//Offset into palette multi table
// 0 - old inaccurate table
// 256 - straight from capture card
// 512 - scaled capture
int palette_select = PALETTE_SELECT_CAPTURE;

// uint32_t Palette::ConvertColor(ScreenBuffer* target, uint8_t index) {
//     //if(index == 0) return SDL_MapRGB(target->format, 0, 0, 0);
// 	RGB_Color c = ((RGB_Color*)gt_palette_vals)[index + palette_select];
// 	uint32_t res = SDL_MapRGB(target->format, c.r, c.g, c.b);
// 	if(res == SDL_MapRGB(target->format, 0, 0, 0))
// 		return SDL_MapRGB(target->format, 1, 1, 1);
// 	return res;
// }

// Helper macro to pack 8-bit RGB channels into 16-bit RGB565
    #define RGB_TO_565(r, g, b) (((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3))

    uint16_t Palette::ConvertColor(ScreenBuffer* target, uint8_t index) {
        RGB_Color c = ((RGB_Color*)gt_palette_vals)[index + palette_select];
        
        uint16_t res = RGB_TO_565(c.r, c.g, c.b);
        
        // Preserve the original safeguard against pure black (0x0000)
        if (res == 0) {
            return RGB_TO_565(1, 1, 1);
        }
        
        return res;
    }

}
