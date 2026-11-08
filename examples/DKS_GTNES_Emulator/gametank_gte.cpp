#include <iostream>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <cmath>
#include <time.h>
#include <fstream>
#include <cstring>
#include <filesystem>
#include <vector>
#include <thread>
#include <algorithm>
//#include "tinyfd/tinyfiledialogs.h"
#include "gametank_joystick_adapter.h"
#include "gametank_audio_coprocessor.h"
#include "gametank_blitter.h"
#include "gametank_palette.h"
#include "gametank_gametank_palette.h"


#include "gametank_timekeeper.h"
#include "gametank_system_state.h"
//#include "emulator_config.h"
//#include "game_config.h"

#include "gametank_mos6502.h"
#include "gametank_memory_map.h"
#include "gametank_source_map.h"
//#include "devtools/memory_map.h"
//#include "devtools/breakpoints.h"
//#include "devtools/source_map.h"

//#include "ui/ui_utils.h"
//#include "devtools/profiler.h"
//#include "devtools/disassembler.h"
//#include "paddle.h"

#include "gametank_gte.h"
#include <stddef.h>
#include <SD.h>
#include <FS.h>
#include <Arduino.h>
#include "tft_driver.h"
#include "osd.h"

using namespace std;
extern TFTDriver tft;
extern uint8_t g_paddle_requested;
extern "C" int get_gamepad_state();
extern "C" uint8_t read_internal_adc_vaus();

namespace gametank {

const int GT_WIDTH = 128;
const int GT_HEIGHT = 128;
const int VIEWPORT_ASPECT_W = 4;
const int VIEWPORT_ASPECT_H = 3;
const int MIN_DISPLAY_SCALE = 2;
int display_scale = 4;

File romFile;
uint16_t *frame_buffer = nullptr;
static uint32_t blitter_calls = 0;

//prototypes
uint8_t* get_rom_bank(uint8_t bank_index);




int viewport_width(int scale) {
	return (GT_HEIGHT * scale * VIEWPORT_ASPECT_W + VIEWPORT_ASPECT_H - 1) / VIEWPORT_ASPECT_H;
}

int viewport_height(int scale) {
	return GT_HEIGHT * scale;
}

RomType loadedRomType;

mos6502 *cpu_core;
Blitter *blitter;
AudioCoprocessor *soundcard;
JoystickAdapter *joysticks;
// EXT_RAM_ATTR SystemState system_state;
// EXT_RAM_ATTR CartridgeState cartridge_state;
SystemState *system_state = nullptr;
CartridgeState *cartridge_state = nullptr;

RGB_Color *palette;

MemoryMap* loadedMemoryMap;
//GameConfig* gameconfig;
std::string currentRomFilePath;
std::string nvramFileFullPath;
std::string flashFileFullPath;

bool vsyncProfileArmed = false;
bool vsyncProfileRunning = false;

bool showMenu = false;
bool menuOpening = false;
// #define GRID_NONE 0
// #define GRID_25   1
// #define GRID_50   2
// #define GRID_FULL 3
// int grid_mode = GRID_NONE;
int resetQueued = 0;
#define MUTE_SOURCE_MANUAL 1
#define MUTE_SOURCE_MENU 2
int muteMask = 0;
bool mouse_paddle_enabled = false;
bool paddle_touch_mode = false;

gte_t gametank_console;

// #if defined(__OPTIMIZE_SIZE__)
// Serial.println("*** -Os ***");
// #elif defined(__OPTIMIZE__)
// Serial.println("*** -O1/-O2/-O3 ***");
// #else
// Serial.println("*** NO OPTIMIZATION ***");
// #endif

void SaveNVRAM() {
	fstream file;
	if(loadedRomType != RomType::FLASH2M_RAM32K) return;
	printf("SAVING %s\n", nvramFileFullPath.c_str());
	file.open(nvramFileFullPath.c_str(), ios_base::out | ios_base::binary | ios_base::trunc);
	file.write((char*) cartridge_state->save_ram, CARTRAMSIZE);
	file.close();
}

void LoadNVRAM() {
	fstream file;
	if(loadedRomType != RomType::FLASH2M_RAM32K) return;
	printf("LOADING %s\n", nvramFileFullPath.c_str());
	file.open(nvramFileFullPath.c_str(), ios_base::in | ios_base::binary);
	file.read((char*) cartridge_state->save_ram, CARTRAMSIZE);
	file.close();
}

std::thread savingThread;

void SaveModifiedFlash() {
	//if(EmulatorConfig::noSave) return;
	fstream file_out, file_in;
	uint8_t* rom_cursor = cartridge_state->rom;
	uint8_t buf[256];
	file_in.open(currentRomFilePath, ios_base::in | ios_base::binary);
	file_out.open(flashFileFullPath.c_str(), ios_base::out | ios_base::binary | ios_base::trunc);
	while(file_in) {
		file_in.read((char*) buf, 256);
		size_t bytesRead = file_in.gcount();
		if(bytesRead) {
			for(int i = 0; i < bytesRead; ++i) {
				buf[i] ^= *(rom_cursor++);
			}
			file_out.write((char*) buf, bytesRead);
		}
	}
	file_in.close();
	file_out.close();
}

fstream orig_rom, xor_file;
void LoadModifiedFlash() {
	uint8_t* rom_cursor = cartridge_state->rom;
	uint8_t buf[256];
	uint8_t bufx[256];
	size_t bytes_read = 0;
	std::cout << "opening " << currentRomFilePath << " and " << flashFileFullPath << "\n";
	orig_rom.open(currentRomFilePath, ios_base::in | ios_base::binary);
	xor_file.open(flashFileFullPath, ios_base::in | ios_base::binary);
	std::cout << "XORing files together... \n";
	while(orig_rom && xor_file) {
		orig_rom.read((char*) buf, 256);
		xor_file.read((char*) bufx, 256); 
		for(int i = 0; i < orig_rom.gcount(); ++i) {
			*(rom_cursor++) = buf[i] ^ bufx[i];
		}
		bytes_read += 256;
	}
	std::cout << bytes_read << " bytes read from xor file\n";
	orig_rom.close();
	xor_file.close();
}

const uint8_t VIA_ORB    = 0x0;
const uint8_t VIA_ORA    = 0x1;
const uint8_t VIA_DDRB   = 0x2;
const uint8_t VIA_DDRA   = 0x3;
const uint8_t VIA_T1CL   = 0x4;
const uint8_t VIA_T1CH   = 0x5;
const uint8_t VIA_T1LL   = 0x6;
const uint8_t VIA_T1LH   = 0x7;
const uint8_t VIA_T2CL   = 0x8;
const uint8_t VIA_T2CH   = 0x9;
const uint8_t VIA_SR     = 0xA;
const uint8_t VIA_ACR    = 0xB;
const uint8_t VIA_PCR    = 0xC;
const uint8_t VIA_IFR    = 0xD;
const uint8_t VIA_IER    = 0xE;
const uint8_t VIA_ORA_NH = 0xF;

//Pins of VIA Port A used for Serial comms (or other misc cartridge use)
const uint8_t VIA_SPI_BIT_CLK  = 0b00000001;
const uint8_t VIA_SPI_BIT_MOSI = 0b00000010;
const uint8_t VIA_SPI_BIT_CS   = 0b00000100;
const uint8_t VIA_SPI_BIT_MISO = 0b10000000;

#define RAM_HIGHBITS_SHIFT 7

#define FULL_RAM_ADDRESS(x) (((system_state->banking & BANK_RAM_MASK) << RAM_HIGHBITS_SHIFT) | (x))

extern unsigned char font_map[];

Timekeeper timekeeper;
//Profiler profiler(timekeeper);

ScreenBuffer* gRAM_Surface = NULL;
ScreenBuffer* vRAM_Surface = NULL;

// SDL_Window* mainWindow = NULL;
// SDL_Window* buffers_window = NULL;
uint32_t rmask, gmask, bmask, amask;

// ImGuiContext* main_imgui_ctx;
// ImPlotContext* main_implot_ctx;

// std::vector<BaseWindow*> toolWindows;

// SDL_Renderer* mainRenderer = NULL;
// SDL_Texture* framebufferTexture = NULL;
//SDL_Texture* gridOverlayTexture = NULL;
//int gridOverlayScale = 0;

// void rebuildGridOverlay(int scale) {
// 	if(gridOverlayTexture && gridOverlayScale == scale) {
// 		return;
// 	}

// 	if(gridOverlayTexture) {
// 		SDL_DestroyTexture(gridOverlayTexture);
// 		gridOverlayTexture = NULL;
// 	}

// 	int w = GT_WIDTH * scale;
// 	int h = GT_HEIGHT * scale;
// 	gridOverlayTexture = SDL_CreateTexture(mainRenderer, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_TARGET, w, h);
// 	SDL_SetTextureBlendMode(gridOverlayTexture, SDL_BLENDMODE_BLEND);

// 	SDL_Texture* prev_target = SDL_GetRenderTarget(mainRenderer);
// 	SDL_SetRenderTarget(mainRenderer, gridOverlayTexture);
// 	SDL_SetRenderDrawBlendMode(mainRenderer, SDL_BLENDMODE_NONE);
// 	SDL_SetRenderDrawColor(mainRenderer, 0, 0, 0, 0);
// 	SDL_RenderClear(mainRenderer);
// 	SDL_SetRenderDrawColor(mainRenderer, 0, 0, 0, 255);

// 	SDL_Rect line;
// 	for(int i = 0; i < GT_WIDTH; ++i) {
// 		line.x = i * scale;
// 		line.y = 0;
// 		line.w = 1;
// 		line.h = h;
// 		SDL_RenderFillRect(mainRenderer, &line);
// 	}
// 	for(int i = 1; i < GT_HEIGHT; ++i) {
// 		line.x = 0;
// 		line.y = i * scale;
// 		line.w = w;
// 		line.h = 1;
// 		SDL_RenderFillRect(mainRenderer, &line);
// 	}

// 	SDL_SetRenderTarget(mainRenderer, prev_target);
// 	SDL_SetTextureScaleMode(gridOverlayTexture, SDL_ScaleModeNearest);
// 	gridOverlayScale = scale;
// }

bool isFullScreen = false;

bool profiler_open = false;
bool buffers_open = false;
int profiler_x_axis = 0;

uint8_t open_bus() {
	return rand() % 256;
}

int palette_select = 256;//PALETTE_SELECT_CAPTURE;
// 256 entry lookup table for the currently selected palette
static uint16_t current_palette_lut[256];

void update_palette_lut() {
    for (int i = 0; i < 256; i++) {
        // Compute raw RGB565 for this color index
        int offset = (palette_select * 3) + (i * 3);

        uint8_t r = gt_palette_vals[offset];
        uint8_t g = gt_palette_vals[offset + 1];
        uint8_t b = gt_palette_vals[offset + 2];

        uint16_t r5 = (r >> 3) & 0x1F;
        uint16_t g6 = (g >> 2) & 0x3F;
        uint16_t b5 = (b >> 3) & 0x1F;

        uint16_t rgb565 = (r5 << 11) | (g6 << 5) | b5;
				current_palette_lut[i] = rgb565;
        // Store pre-swapped byte order for SPI DMA flush
        //current_palette_lut[i] = (rgb565 >> 8) | (rgb565 << 8);
    }
}

uint16_t Palette::ConvertColor(ScreenBuffer* target, uint8_t index) {
		return current_palette_lut[index];
}

uint8_t VDMA_Read(uint16_t address) {
	blitter->CatchUp();
  blitter_calls++;
	if(system_state->dma_control & DMA_COPY_ENABLE_BIT) {
		return open_bus();
	} else {
		uint8_t* bufPtr;
		uint32_t offset = 0;
		if(system_state->dma_control & DMA_CPU_TO_VRAM) {
			bufPtr = system_state->vram;
			if(system_state->banking & BANK_VRAM_MASK) {
				offset = 0x4000;
			}
		} else {
			bufPtr = system_state->gram;
			offset = (((system_state->banking & BANK_GRAM_MASK) << 2) | (blitter->gram_mid_bits)) << 14;
		}
		return bufPtr[(address & 0x3FFF) | offset];
	}
}

void VDMA_Write(uint16_t address, uint8_t value) {
  blitter->CatchUp();
  blitter_calls++;
  if(system_state->dma_control & DMA_COPY_ENABLE_BIT) {
    blitter->SetParam(address, value);
  } else {
    uint8_t* bufPtr = nullptr;
    uint32_t offset = 0;
    uint32_t yShift = 0;
    
    if(system_state->dma_control & DMA_CPU_TO_VRAM) {
      bufPtr = system_state->vram;
      if(system_state->banking & BANK_VRAM_MASK) {
        offset = 0x4000;
        yShift = 128; // Matches the vertical row page offset
      }
    } else {
      bufPtr = system_state->gram;
      yShift = (((system_state->banking & BANK_GRAM_MASK) << 2) | (blitter->gram_mid_bits)) * 128;
      offset = (((system_state->banking & BANK_GRAM_MASK) << 2) | (blitter->gram_mid_bits)) << 14;
    }
    
    if (bufPtr) {
      bufPtr[(address & 0x3FFF) | offset] = value;
    }

    uint8_t x = address & 127;
    uint8_t y = (address >> 7) & 127;
    
    // Write directly into our 16-bit DMA frame buffer
		put_pixel32(x, y + yShift, Palette::ConvertColor(nullptr, value));
  }
	
}

void UpdateFlashShiftRegister(uint8_t nextVal) {
	//TODO: Care about DDR bits
	//For now assuming that if we're using Flash2M hardware we're behaving ourselves
	uint8_t oldVal = system_state->VIA_regs[VIA_ORA];
	uint8_t risingBits = nextVal & ~oldVal;
	if(risingBits & VIA_SPI_BIT_CLK) {
		cartridge_state->bank_shifter = cartridge_state->bank_shifter << 1;
		cartridge_state->bank_shifter &= 0xFE;
		cartridge_state->bank_shifter |= !!(oldVal & VIA_SPI_BIT_MOSI);
	} else if(risingBits & VIA_SPI_BIT_CS) {
		//flash cart CS is connected to latch clock
		if((cartridge_state->bank_mask ^ cartridge_state->bank_shifter) & 0x80) {
			SaveNVRAM();
		}
		cartridge_state->bank_mask = cartridge_state->bank_shifter;
		if(loadedRomType != RomType::FLASH2M_RAM32K) {
			cartridge_state->bank_mask |= 0x80;
		}
		//printf("Flash highbits set to %x\n", cartridge_state->bank_mask);
	}
}

uint8_t MemoryRead_Flash2M(uint16_t address) {
    uint8_t* bank_ptr;
    if (address >= 0xC000) {
        // Fixed upper bank — use bank 127 from PSRAM, but also cache it
        bank_ptr = get_rom_bank(127);
        return bank_ptr ? bank_ptr[address & 0x3FFF] : 0xFF;
    }
    // if (address >= 0xC000) {
    // return cartridge_state->fixed_bank_internal
    //     ? cartridge_state->fixed_bank_internal[address & 0x3FFF]
    //     : (get_rom_bank(127)[address & 0x3FFF]);
    // }
    
    if (address >= 0x8000) {
        // Switchable bank — use the internal cached copy
        uint8_t bank_num = cartridge_state->bank_shifter & 0x7F;
        if (bank_num != cartridge_state->active_bank_num) {
            // Bank switch: reload the internal cache
            uint8_t* psram_bank = get_rom_bank(bank_num);
            if (psram_bank) {
                memcpy(cartridge_state->active_bank_internal,
                       psram_bank, BANK_SIZE);
                cartridge_state->active_bank_num = bank_num;
                cartridge_state->current_bank = cartridge_state->active_bank_internal;
            } else {
                return 0xFF;
            }
        }
        return cartridge_state->active_bank_internal[address & 0x3FFF];
    }
    
    return 0xFF;
}

uint8_t MemoryRead_Unknown(uint16_t address) {
	//If cartridge_state->size is smaller than unbanked ROM range, align end with 0xFFFF and wrap
	//If cartridge_state->size is bigger than unbanked ROM range, access mainWindow at end of file.
	//TODO: Decide if unknown ROM type should just terminate emulator :P
	if(cartridge_state->size <= 32768) {
		return cartridge_state->rom[((address & 0x7FFF) + 32768 - cartridge_state->size) % cartridge_state->size];
	} else {
		return cartridge_state->rom[((address & 0x7FFF) + cartridge_state->size - 32768)];
	}
}

uint8_t* GetRAM(const uint16_t address) {
	return &(system_state->ram[FULL_RAM_ADDRESS(address & 0x1FFF)]);
}

uint8_t MemoryReadResolve(const uint16_t address, bool stateful) {
    // DO NOT use Serial.print or Serial.flush() here during normal execution!
    
    if(address & 0x8000) { // $8000 to $FFFF (ROM Space)
        switch(loadedRomType) {
            case RomType::EEPROM8K:
                // This perfectly mirrors Cubicle Knight 4 times across the 32K window!
                return cartridge_state->rom[address & 0x1FFF];
                
            case RomType::EEPROM32K:
                return cartridge_state->rom[address & 0x7FFF];
                
            case RomType::FLASH2M:
            case RomType::FLASH2M_RAM32K:
                // Brick Game goes here
                return MemoryRead_Flash2M(address);
                
            case RomType::UNKNOWN:
                return 0; // Fallback
        }
    } else if(address & 0x4000) {
        return VDMA_Read(address);
    } else if((address >= 0x3000) && (address <= 0x3FFF)) {
        return soundcard->ram_read(address);
    } else if((address >= 0x2800) && (address <= 0x2FFF)) {
        return system_state->VIA_regs[address & 0xF];
    } else if(address < 0x2000) {
        return *GetRAM(address);
		} else if (address == 0x2008) {
        // Player 1 Controller Read
        return joysticks ? joysticks->read(0, stateful) : 0xFF;
    } else if (address == 0x2009) {
        // Player 2 Controller Read
        return joysticks ? joysticks->read(1, stateful) : 0xFF;
    }
    return open_bus();
}


uint8_t MemoryRead(uint16_t address) {
	return MemoryReadResolve(address, true);
}

uint8_t MemorySync(uint16_t address) {
	if(timekeeper.clock_mode == CLOCKMODE_NORMAL) {
		// if(Breakpoints::checkBreakpoint(address, cartridge_state->bank_mask)) {
		// 	timekeeper.clock_mode = CLOCKMODE_STOPPED;
		// 	Disassembler::Decode(MemoryReadResolve, loadedMemoryMap, address, 32);
		// 	cpu_core->Freeze();
		// }
		uint8_t opcode = MemoryReadResolve(address, false);
		// if (address >= 0xF79A && address <= 0xF79C) { //testing while porting to esp32s3
    // 	Serial.printf("PC Fetch at %04X: Value = %02X\n", address, opcode);
		// }
		if(opcode == 0x20) { //JSR
			uint16_t jsr_dest = MemoryReadResolve(address+1, false) | (MemoryReadResolve(address+2, false) << 8);
			// profiler.LogJSR(address, cartridge_state->bank_mask, jsr_dest);
		} else if(opcode == 0x60) { //RTS
			// profiler.LogRTS(address, cartridge_state->bank_mask);
		}
	}
	return MemoryRead(address);
}

void MemoryWrite(uint16_t address, uint8_t value) {
  if(address & 0x8000) {
    if(loadedRomType == RomType::FLASH2M_RAM32K) {
      if(!(address & 0x4000)) {
        if(!(cartridge_state->bank_mask & 0x80)) {
          cartridge_state->save_ram[(address & 0x3FFF) | ((cartridge_state->bank_mask & 0x40) << 8)] = value;
        }
      }
    }
    if(loadedRomType == RomType::FLASH2M) {
      if(cartridge_state->write_mode) {
        // Determine bank index: Upper 16KB is Bank 255, lower is derived from bank_mask
        uint8_t bank_idx = (address & 0x4000) ? 255 : (0x80 | (cartridge_state->bank_mask & 0x7F));
        uint8_t *bank_ptr = get_rom_bank(bank_idx);
        uint8_t *location = &(bank_ptr[address & 0x3FFF]);
        
        *location &= value;
        cartridge_state->write_mode = false;
      } else {
        if(value == 0x10) {
          // Chip Erase: Reset all cached ROM banks to 0xFF
          for(int b = 128; b <= 255; ++b) {
            if(cartridge_state->banks[b] && cartridge_state->banks[b] != cartridge_state->ff_bank) {
              memset(cartridge_state->banks[b], 0xFF, BANK_SIZE);
            }
          }
        } else if (value == 0x30) {
          // Sector Erase: Map absolute flash offsets to bank cache slots
          uint8_t sectorBits = ((address & (1 << 13)) >> 13) | ((cartridge_state->bank_mask & 0x7F) << 1);
          uint8_t sectorNum = sectorBits >> 3;
          
          uint32_t start_x = 0;
          uint32_t num_bytes = 0;

          if(sectorNum < 31) {
            start_x = sectorNum << 16;
            num_bytes = 1 << 16;
          } else if((sectorBits & 4) == 0) {
            start_x = 0x1F0000;
            num_bytes = 1 << 15;
          } else if(sectorBits == 0b11111100) {
            start_x = 0x1F8000;
            num_bytes = 1 << 13;
          } else if(sectorBits == 0b11111101) {
            start_x = 0x1FA000;
            num_bytes = 1 << 13;
          } else if((sectorBits >> 1) == 0b1111111) {
            start_x = 0x1FC000;
            num_bytes = 1 << 14;
          }

          if (num_bytes > 0) {
            for(uint32_t i = 0; i < num_bytes; ++i) {
              uint32_t x = start_x + i;
              uint8_t bank_idx = 128 + (x >> 14);
              uint16_t local_offset = x & 0x3FFF;
              
              if(bank_idx <= 255) {
                uint8_t *bank_ptr = get_rom_bank(bank_idx);
                if(bank_ptr && bank_ptr != cartridge_state->ff_bank) {
                  bank_ptr[local_offset] = 0xFF;
                }
              }
            }
          }
        } else if(value == 0xA0) {
          cartridge_state->write_mode = true;
        } else if(value == 0x90) {
          if(savingThread.joinable()) {
            savingThread.join();
          }
          savingThread = std::thread(SaveModifiedFlash);
        }
      }
    }
  }
  else if(address & 0x4000) {
    VDMA_Write(address, value);
  } else if(address >= 0x3000 && address <= 0x3FFF) {
    soundcard->ram_write(address, value);
  } else if((address & 0x2000)) {
    if(address & 0x800) {
      if(loadedRomType == RomType::FLASH2M) {
        if((address & 0xF) == VIA_ORA) {
          UpdateFlashShiftRegister(value);
        }
      }
      if((address & 0xF) == VIA_ORB) {
        if((system_state->VIA_regs[VIA_ORB] & 0x80) && !(value & 0x80)) {
          if(value & 0x40) {
            // report duration
          } else {
            // store timestamp
          }
        }
      }
      system_state->VIA_regs[address & 0xF] = value;
    } else {
      if((address & 0x000F) == 0x0007) {
        blitter->CatchUp();
        blitter_calls++;
        system_state->dma_control = value;
        system_state->dma_control_irq = (system_state->dma_control & DMA_COPY_IRQ_BIT) != 0;
      } else if((address & 0x000F) == 0x0005) {
        blitter->CatchUp();
        blitter_calls++;
        system_state->banking = value;
      } else {
        soundcard->register_write(address, value);
      }
    }
  }
  else if(address < 0x2000) {
    system_state->ram_initialized[FULL_RAM_ADDRESS(address & 0x1FFF)] = true;
    system_state->ram[FULL_RAM_ADDRESS(address & 0x1FFF)] = value;
  }
}

//SDL_Event e;
bool running = true;
bool gofast = false;
bool paused = true;
bool lshift = false;
bool rshift = false;

void randomize_vram() {
    if (!system_state) return;

    if (vRAM_Surface) {
        for(int i = 0; i < VRAM_BUFFER_SIZE; i++) {
            system_state->vram[i] = rand() % 256;
            put_pixel16(vRAM_Surface, i & 127, i >> 7, Palette::ConvertColor(vRAM_Surface, system_state->vram[i]));
        }
    }
    
    if (gRAM_Surface) {
        for(int i = 0; i < GRAM_BUFFER_SIZE; i++) {
            system_state->gram[i] = rand() % 256;
            put_pixel16(gRAM_Surface, i & 127, i >> 7, Palette::ConvertColor(gRAM_Surface, system_state->gram[i]));
        }
    }
}

void randomize_memory() {
	for(int i = 0; i < RAMSIZE; i++) {
		system_state->ram[i] = rand() % 256;
		system_state->ram_initialized[i] = false;
	}

	for(int i = 0; i < VRAM_BUFFER_SIZE; i++) {
		system_state->vram[i] = rand() % 256;	
	}

	for(int i = 0; i < GRAM_BUFFER_SIZE; i++) {
		system_state->gram[i] = rand() % 256;	
	}
	
	system_state->dma_control = rand() % 256;
	system_state->dma_control_irq = (system_state->dma_control & DMA_COPY_IRQ_BIT) != 0;
	system_state->banking = rand() % 256;
	blitter->gram_mid_bits = rand() % 4;
}

extern "C" {
	void PauseEmulation() {
		paused = true;

		AudioCoprocessor::singleton_acp_state->isEmulationPaused = true;
	}

	void ResumeEmulation() {
		paused = false;

		AudioCoprocessor::singleton_acp_state->isEmulationPaused = false;
	}
}

void CPUStopped() {
	PauseEmulation();
	printf("CPU stopped");
}

const char * open_rom_dialog() {
	char const * lFilterPatterns[1] = {"*.gtr"};
	return "game.gtr";
}


extern "C" {
	void SetButtons(int buttonMask) {
		if(joysticks != NULL) {
			joysticks->SetHeldButtons(buttonMask);
		}
	}

}
// template <typename T>
// void closeToolByType() {
//     toolWindows.erase(
//         std::remove_if(
//             toolWindows.begin(),
//             toolWindows.end(),
//             [](BaseWindow* window) {
//                 if(dynamic_cast<T*>(window) != nullptr) {
// 					delete window;
// 					return true;
// 				}
// 				return false;
//             }
//         ),
//         toolWindows.end()
//     );
// }

// template <typename T>
// bool toolTypeIsOpen() {
//     for (const auto& window : toolWindows) {
//         if (dynamic_cast<T*>(window) != nullptr) {
//             return true;
//         }
//     }
//     return false;
// }

// void toggleProfilerWindow() {
// 	if(!toolTypeIsOpen<ProfilerWindow>()) {
// 		toolWindows.push_back(new ProfilerWindow(profiler));
// 	} else {
// 		closeToolByType<ProfilerWindow>();
// 	}
// }

// void toggleMemBrowserWindow() {
// 	if(!toolTypeIsOpen<MemBrowserWindow>()) {
// 		toolWindows.push_back(new MemBrowserWindow(loadedMemoryMap, MemoryReadResolve, GetRAM, *gameconfig));
// 	} else {
// 		closeToolByType<MemBrowserWindow>();
// 	}
// }

// void toggleVRAMWindow() {
// 	if(!toolTypeIsOpen<VRAMWindow>()) {
// 		toolWindows.push_back(new VRAMWindow(vRAM_Surface, gRAM_Surface,
// 			&system_state, cpu_core, &cartridge_state));
// 	} else {
// 		closeToolByType<VRAMWindow>();
// 	}
// }

// void toggleSteppingWindow() {
// 	if(!toolTypeIsOpen<SteppingWindow>()) {
// 		toolWindows.push_back(new SteppingWindow(timekeeper, loadedMemoryMap, cpu_core, *gameconfig, cartridge_state));
// 	} else {
// 		closeToolByType<SteppingWindow>();
// 	}
// }

// void togglePatchingWindow() {
// 	if(!toolTypeIsOpen<PatchingWindow>()) {
// 		toolWindows.push_back(new PatchingWindow(loadedMemoryMap, gameconfig));
// 	} else {
// 		closeToolByType<PatchingWindow>();
// 	}
// }

void doRamDump() {
	soundcard->dump_ram("audio_debug.dat");
	ofstream dumpfile ("ram_debug.dat", ios::out | ios::binary);
	dumpfile.write((char*) system_state->ram, RAMSIZE);
	dumpfile.close();
}




#ifndef EM_BOOL
#define EM_BOOL int
#endif

int currentPaddleRawValue = 0;//could be used for esp32s3 , remap raw value (-32768 to 32767) to be 0 to 65535

void refreshScreen() {//builds graphical pane using framebuffer texture

}

char titlebuf[256];
int32_t intended_cycles = 0;

EM_BOOL mainloop(double time, void* userdata) {

// if (mouse_paddle_enabled) {
// 	if (paddle_touch_mode){ //touch / absolute
// 		int mx, my, winW, winH;
// 		SDL_GetMouseState(&mx, &my);
// 		SDL_GetWindowSize(mainWindow, &winW, &winH);
// 		joysticks->UpdatePaddleFromCursorPos(0, mx, winW);
// 	} else { //mouse mode delta
// 		if (showMenu) {
// 			if (SDL_GetRelativeMouseMode()) SDL_SetRelativeMouseMode(SDL_FALSE);
// 		} else {
// 			if (!SDL_GetRelativeMouseMode()) SDL_SetRelativeMouseMode(SDL_TRUE);
// 			int dx, dy;
// 			SDL_GetRelativeMouseState(&dx, &dy);
// 			joysticks->UpdatePaddleFromMouse(0, dx);
// 		}
// 	}
// }//mouse paddle emulation
//else 
//if (joystick_paddle_enabled) {
		// We treat the full joystick range as our "Window Width"
		// Logical range of SDL Axis is 65535 units wide
		const int virtualWidth = 65535;
		// Offset the raw value (-32768 to 32767) to be 0 to 65535
		int normalizedX = currentPaddleRawValue + 32768;
		joysticks->UpdatePaddleFromCursorPos(0, normalizedX, virtualWidth);
//} 
	
	if(!paused) {
			timekeeper.actual_cycles = timekeeper.totalCyclesCount;
//#ifndef WASM_BUILD
			switch(timekeeper.clock_mode) {
				case CLOCKMODE_NORMAL:
					cpu_core->freeze = false;
					intended_cycles = timekeeper.cycles_per_vsync;
					break;
				case CLOCKMODE_SINGLE:
					cpu_core->freeze = false;
					// Disassembler::Decode(MemoryReadResolve, loadedMemoryMap, cpu_core->pc, 32);
					intended_cycles = 1;
					timekeeper.clock_mode = CLOCKMODE_STOPPED;
					break;
				case CLOCKMODE_STOPPED:
					intended_cycles = 0;
					break;
			}
			if(intended_cycles) {
				cpu_core->Run(intended_cycles, timekeeper.totalCyclesCount);
			}

			timekeeper.actual_cycles = timekeeper.totalCyclesCount - timekeeper.actual_cycles;
			if(cpu_core->illegalOpcode) {
				printf("Hit illegal opcode %x\npc = %x\n", cpu_core->illegalOpcodeSrc, cpu_core->pc);
				PauseEmulation();
			} else if((timekeeper.clock_mode == CLOCKMODE_NORMAL) && (timekeeper.actual_cycles == 0)) {
				// profiler.zeroConsec++;
				// if(profiler.zeroConsec == 10) {
				// 	printf("(Got stuck at 0x%x)\n", cpu_core->pc);
				// 	PauseEmulation();
				// }
				timekeeper.totalCyclesCount += intended_cycles;
			} else {
				// profiler.zeroConsec = 0;
			}

			//SDL_Delay(timekeeper.time_scaling * intended_cycles/timekeeper.system_clock);
			delay(timekeeper.time_scaling * intended_cycles/timekeeper.system_clock);

			timekeeper.currentTicks = 0;//SDL_GetTicks();

			if(timekeeper.clock_mode == CLOCKMODE_NORMAL) {
				if(timekeeper.lastTicks != 0) {
					int time_error = (timekeeper.currentTicks - timekeeper.lastTicks) - (1000 * intended_cycles/timekeeper.system_clock);
					if(timekeeper.frameCount == 100) {
					  //sprintf(titlebuf, "%s | %s | s: %.1f inc: %.1f err: %d\n", WINDOW_TITLE, currentRomFilePath.c_str(), timekeeper.time_scaling, timekeeper.scaling_increment, time_error);
						//SDL_SetWindowTitle(mainWindow, titlebuf);
						//profiler.fps = profiler.bufferFlipCount * 60 / 100;
						timekeeper.frameCount = 0;
						//profiler.bufferFlipCount = 0;
					}
					bool overlong = time_error > 0;

					if(overlong == timekeeper.prev_overlong) {
						//scaling_increment = 1;
					} else if(timekeeper.scaling_increment > 1) {
						timekeeper.scaling_increment -= 1;
					}
					if((timekeeper.scaling_increment > 1) || (abs(time_error) > 2)) {
						if(overlong) {
							timekeeper.time_scaling -= timekeeper.scaling_increment;
						} else {
							timekeeper.time_scaling += timekeeper.scaling_increment;
						}
					}
					timekeeper.prev_overlong = overlong;

					if(timekeeper.time_scaling < 100) {
						timekeeper.time_scaling = 100;
					} else if(timekeeper.time_scaling > 2000) {
						timekeeper.time_scaling = 2000;
					}
				}
				timekeeper.lastTicks = timekeeper.currentTicks;
				timekeeper.frameCount++;
			}
			timekeeper.totalCyclesCount -= timekeeper.actual_cycles;
			timekeeper.totalCyclesCount += intended_cycles;
			timekeeper.cycles_since_vsync += intended_cycles;
			if(timekeeper.cycles_since_vsync >= timekeeper.cycles_per_vsync) {
				timekeeper.cycles_since_vsync -= timekeeper.cycles_per_vsync;
				if(system_state->dma_control & DMA_VSYNC_NMI_BIT) {
					cpu_core->NMI();
					// if(vsyncProfileArmed) {
					// 	profiler.DeepProfileStart();
					// 	vsyncProfileArmed = false;
					// 	vsyncProfileRunning = true;
					// } else if(vsyncProfileRunning) {
					// 	profiler.DeepProfileStop(loadedMemoryMap, SourceMap::singleton);
					// 	vsyncProfileRunning = false;
					// }
				}
				// if(!profiler.measure_by_frameflip) {
				// 	profiler.ResetTimers();
				// 	profiler.last_blitter_activity = blitter->pixels_this_frame;
				// 	blitter->pixels_this_frame = 0;
				// }
			}
		} else {
				delay(16);//SDL_Delay(16);

		}
		blitter->CatchUp();
		

		// if(EmulatorConfig::noSound) {
		// 	AudioCoprocessor::fill_audio(AudioCoprocessor::singleton_acp_state, NULL, AudioCoprocessor::singleton_acp_state->samples_per_frame);
		// }

		//while( SDL_PollEvent( &e ) != 0 )
    //     {

		// 	if(SDL_GetMouseFocus() == mainWindow) {
		// 		ImGui::SetCurrentContext(main_imgui_ctx);
		// 		ImPlot::SetCurrentContext(main_implot_ctx);
		// 		ImGui_ImplSDL2_ProcessEvent(&e);
		// 	}
		// 	for (auto toolWindow : toolWindows) {
		// 		toolWindow->HandleEvent(e);
		// 	}

		// 	ImGui::SetCurrentContext(main_imgui_ctx);
		// 	ImPlot::SetCurrentContext(main_implot_ctx);

		// 	if(ImGui::GetIO().WantCaptureKeyboard && ((e.type == SDL_KEYDOWN) || (e.type == SDL_KEYUP))) {
		// 		continue;
		// 	}
    //         //User requests quit
    //         if( e.type == SDL_QUIT )
    //         {
    //            running = false;
    //         } else if(e.type == SDL_WINDOWEVENT)
		// 	{
		// 		if(e.window.event == SDL_WINDOWEVENT_CLOSE) {
		// 			SDL_Window* closedWindow = SDL_GetWindowFromID(e.window.windowID);
		// 			if(closedWindow == mainWindow) {
		// 				running = false;
		// 			}
		// 		}
		// 		else if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
		// 			SDL_SetRelativeMouseMode(SDL_FALSE);
		// 		} 
		// 		else if (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
		// 			if (mouse_paddle_enabled && !paddle_touch_mode) {
		// 				SDL_SetRelativeMouseMode(SDL_TRUE);
		// 			}
		// 		}

		// 	} 
		// 	//else if((e.type == SDL_KEYDOWN) || (e.type == SDL_KEYUP)) {
		// 		//if(e.key.repeat == 0) {
		// 			//if((e.type == SDL_KEYUP)) {
		// 				//switch(e.key.keysym.sym) {
		// 					// case SDLK_LSHIFT:
		// 					// 	lshift = (e.type == SDL_KEYDOWN);
		// 					// 	break;
		// 					// case SDLK_RSHIFT:
		// 					// 	rshift = (e.type == SDL_KEYDOWN);
		// 					// 	break;							
		// 					// case SDLK_ESCAPE:
		// 					// 	if(e.type == SDL_KEYDOWN) {
		// 					// 		showMenu = !showMenu;
		// 					// 		menuOpening = showMenu;

		// 					// 	}
		// 					// 	break;
		// 					// case SDLK_BACKQUOTE:
		// 					// 	gofast = (e.type == SDL_KEYDOWN);
		// 					// 	break;
		// 					// case SDLK_r:
		// 					// 	//TODO add menu item for reset
		// 					// 	if(e.type == SDL_KEYDOWN) {
		// 					// 		if(lshift || rshift) {
		// 					// 			resetQueued = 2;
		// 					// 		} else {
		// 					// 			resetQueued = 1;
		// 					// 		}
		// 					// 	}
		// 					// 	break;
		// 					// case SDLK_o:
		// 					// 	if(e.type == SDL_KEYDOWN) {
		// 					// 		const char* rom_file_name = open_rom_dialog();
		// 					// 		if(rom_file_name) {
		// 					// 			//LoadRomFile(rom_file_name);
		// 					// 		} else {

		// 					// 		}
		// 					// 	}
		// 					// 	break;
		// 					// default:
		// 					// 	joysticks->update(&e, showMenu || resetQueued);
		// 					// 	break;
		// 				//}
		// 			//}
		// 		//}
    //   //      }
		// 	else if (e.type == SDL_JOYAXISMOTION) {
		// 		if (paddleDetected && e.jaxis.axis == 0) {
		// 			if ( e.jaxis.which == paddle_instanceID) {
		// 				currentPaddleRawValue = e.jaxis.value;
		// 			}               
		// 		}
    //         } else if (e.type == SDL_JOYBUTTONDOWN || e.type == SDL_JOYBUTTONUP) {
    //             if (paddleDetected && e.jbutton.button == 0) {
		// 			bool isDown = (e.type == SDL_JOYBUTTONDOWN);
		// 			joysticks->SetPaddleAButtonDirect(isDown);
    //             }
		// 	 } else if (e.type == SDL_JOYDEVICEREMOVED) {
		// 		if (paddleDetected && e.jdevice.which == paddle_instanceID) {
		// 			paddleDetected = false;
		// 			paddle_instanceID = -1; // Reset it
		// 			printf("Paddle/JoyStick Disconnected\n");
		// 		}
		// 		PaddleInit();
		// 	} else if (e.type == SDL_JOYDEVICEADDED) {
		// 		PaddleInit();
    //         } 
		// 	 else {
		// 		joysticks->update(&e, showMenu || resetQueued);
		// 	}
    // }

		// if(joysticks->CheckSystemButtonPressed()) {
		// 							showMenu = !showMenu;
		// 							menuOpening = showMenu;
		// }

		refreshScreen();
		//SDL_UpdateWindowSurface(mainWindow);

		// for (auto& window : toolWindows) {
		// 	if(window->IsOpen()) {
		// 		window->Draw();
		// 	}
		// }

		// auto const to_be_removed = std::partition(begin(toolWindows), end(toolWindows), [](auto w){ return w->IsOpen(); });
		// std::for_each(to_be_removed, end(toolWindows), [](auto w) {
		// 	delete w;
		// });
		// toolWindows.erase(to_be_removed, end(toolWindows));
		
	// if(!running) {
	// 	for (auto& window : toolWindows) {
	// 		delete window;
	// 	}
	// 	toolWindows.clear();

	// 	ImGui::SetCurrentContext(main_imgui_ctx);
	// 	ImPlot::SetCurrentContext(main_implot_ctx);
	// 	ImPlot::DestroyContext(main_implot_ctx);
	// 	ImGui_ImplSDLRenderer2_Shutdown();
  //   	ImGui_ImplSDL2_Shutdown();
  //   	ImGui::DestroyContext(main_imgui_ctx);
  //   	SDL_DestroyRenderer(mainRenderer);
	// 	SDL_DestroyWindow(mainWindow);
	// }

	// if(resetQueued) {
	// 	ResumeEmulation();
	// 	if(lshift || rshift || (resetQueued == 2)) {
	// 		randomize_memory();
	// 		randomize_vram();
	// 	}
	// 	cpu_core->Reset();
	// 	cartridge_state->write_mode = false;
	// 	joysticks->SetHeldButtons(0);//clear paddle bits before reset
	// 	joysticks->Reset();
	// 	resetQueued = 0;
	// 	currentPaddleRawValue = 0;
	// }
	return running;
}


void init_cartridge_banks() {
    // Allocate fallback FF bank
    cartridge_state->ff_bank = (uint8_t*)heap_caps_malloc(BANK_SIZE, MALLOC_CAP_SPIRAM);
    memset(cartridge_state->ff_bank, 0xFF, BANK_SIZE);

    for (int i = 0; i < NUM_BANKS; i++) {
        cartridge_state->banks[i] = nullptr;
    }
}

uint8_t* get_rom_bank(uint8_t bank_index) {
    // Clamp to 2MB boundary (128 banks of 16KB)
    uint8_t bank_slot = bank_index & 0x7F;

    if (cartridge_state->banks[bank_slot] != nullptr) {
        return cartridge_state->banks[bank_slot];
    }

    uint8_t *bank_ptr = (uint8_t*)heap_caps_malloc(BANK_SIZE, MALLOC_CAP_SPIRAM);
    if (!bank_ptr) {
        return cartridge_state->ff_bank; // Fallback to dummy 0xFF page
    }

    size_t file_offset = (size_t)bank_slot * BANK_SIZE;

    if (romFile) {
        romFile.seek(file_offset);
        romFile.read(bank_ptr, BANK_SIZE);
    } else {
        memset(bank_ptr, 0xFF, BANK_SIZE);
    }

    cartridge_state->banks[bank_slot] = bank_ptr;
    return bank_ptr;
}

void switch_bank(uint8_t new_bank_index) {
    cartridge_state->bank_shifter = new_bank_index;
    cartridge_state->rom = get_rom_bank(new_bank_index);
}

// Static fallback buffer initialized once in setup/main
static uint8_t* dummy_ff_bank = nullptr;

void init_dummy_bank() {
    if (!dummy_ff_bank) {
        dummy_ff_bank = (uint8_t*)heap_caps_malloc(BANK_SIZE, MALLOC_CAP_SPIRAM);
        if (dummy_ff_bank) {
            memset(dummy_ff_bank, 0xFF, BANK_SIZE);
        }
    }
}

inline void switch_rom_bank(uint8_t bank_num) {
    cartridge_state->active_bank_num = bank_num;
    
    uint8_t* source_bank = cartridge_state->banks[bank_num];
    if (!source_bank) {
        source_bank = cartridge_state->ff_bank; // Fallback
    }

    // Copy the 16KB bank from PSRAM into fast Internal SRAM
    if (cartridge_state->active_bank_internal) {
        memcpy(cartridge_state->active_bank_internal, source_bank, BANK_SIZE);
        cartridge_state->current_bank = cartridge_state->active_bank_internal;
    } else {
        // Fallback if internal allocation completely failed
        cartridge_state->current_bank = source_bank;
    }
}

// Inside 6502 memory read dispatcher for address 0x8000 - 0xBFFF:
inline uint8_t read_cartridge_rom(uint16_t address) {
    // Offset into the 16KB active bank window
    return cartridge_state->current_bank[address & 0x3FFF]; 
}

uint8_t read_rom(uint16_t address, uint8_t current_bank) {
    uint16_t offset = address & 0x1FFF; // 8KB offset mask
    uint8_t *bank = get_rom_bank(current_bank);
    return bank[offset];
}

int LoadRomFile(const char* filename) {
    currentRomFilePath = filename;
    
    std::string basepath(filename);
    size_t lastDot = basepath.find_last_of('.');
    if (lastDot != std::string::npos) {
        basepath = basepath.substr(0, lastDot);
    }
    
    nvramFileFullPath = basepath + ".sav";
    flashFileFullPath = basepath + ".xor";

    printf("Loading ROM: %s\n", filename);
    
    if (romFile) {
        romFile.close();
    }
    
    romFile = SD.open(filename, FILE_READ);
    if (!romFile) {
        printf("Unable to open file: %s\n", filename);
        return -1;
    }

    cartridge_state->size = romFile.size();
    cartridge_state->write_mode = false;

    switch (cartridge_state->size) {
        case 8192:
            loadedRomType = RomType::EEPROM8K;
            printf("Detected 8K (EEPROM)\n");
            break;
        case 32768:
            loadedRomType = RomType::EEPROM32K;
            printf("Detected 32K (EEPROM)\n");
            break;
        case 2097152:
            loadedRomType = RomType::FLASH2M;
            printf("Detected 2M (Flash)\n");
            break;
        default:
            loadedRomType = RomType::UNKNOWN;
            printf("Unknown ROM type: Size is %d bytes\n", cartridge_state->size);
            break;
    }

    for (int i = 0; i < NUM_BANKS; i++) {
        if (cartridge_state->banks[i] && cartridge_state->banks[i] != cartridge_state->ff_bank) {
            heap_caps_free(cartridge_state->banks[i]);
						Serial.printf("[DEBUG] LoadRomFile found bank %d\n", i);
        }
        cartridge_state->banks[i] = nullptr;
    }

		if (loadedRomType == RomType::EEPROM8K || loadedRomType == RomType::EEPROM32K) {
        // Flat load for small non-banked ROMs
        cartridge_state->rom = (uint8_t *)heap_caps_malloc(cartridge_state->size, MALLOC_CAP_SPIRAM);
        romFile.seek(0);
        romFile.read(cartridge_state->rom, cartridge_state->size);
        cartridge_state->bank_shifter = 0; // Not used, but clean to init
        
    } else {
        // Bank 255 boot for 2MB Flash ROMs
        uint8_t boot_bank = 255;
        cartridge_state->rom = get_rom_bank(boot_bank);
        cartridge_state->bank_shifter = boot_bank;
    }


    // uint8_t boot_bank = 255;
    // cartridge_state->rom = get_rom_bank(boot_bank);
    // cartridge_state->bank_shifter = boot_bank;

    if (cpu_core) {
        ResumeEmulation();
        cpu_core->Reset();
        cartridge_state->write_mode = false;
    }

    if (loadedRomType == RomType::FLASH2M) {
        if (SD.exists(flashFileFullPath.c_str())) {
            printf("Loading flash save from %s\n", flashFileFullPath.c_str());
            LoadModifiedFlash();
        } else {
            printf("Couldn't find %s\n", flashFileFullPath.c_str());
        }

        uint8_t magic[4] = {0};
        romFile.seek(0x1FFFF0);
        romFile.read(magic, 4);

        if ((magic[0] == 'S') &&
            (magic[1] == 'A') &&
            (magic[2] == 'V') &&
            (magic[3] == 'E')) {
            loadedRomType = RomType::FLASH2M_RAM32K;
            if (SD.exists(nvramFileFullPath.c_str())) {
                LoadNVRAM();
            }
        }
    }

    return 0;
}

ScreenBuffer* allocate_screen_buffer(int width, int height) {
    ScreenBuffer* buffer = (ScreenBuffer*)malloc(sizeof(ScreenBuffer));
    if (!buffer) return nullptr;
    
    buffer->w = width;
    buffer->h = height;
    buffer->pitch = width;
    
    // 16-bit per pixel (RGB565) to match the SPI display
    size_t buffer_size = width * height * sizeof(uint16_t);
    
    buffer->pixels = (uint8_t*)heap_caps_malloc(buffer_size, MALLOC_CAP_SPIRAM);
    if (!buffer->pixels) {
        buffer->pixels = (uint8_t*)malloc(buffer_size); // Fallback
    }
    
    if (!buffer->pixels) {
        free(buffer);
        return nullptr;
    }
    
    memset(buffer->pixels, 0, buffer_size);
    return buffer;
}

// void init_gametank_framebuffer(void) {
//     // Allocate for the SCALED 256x240 size, not 128x128
// 		Serial.println("*** allocating frame_buffer");

//     size_t fb_size = 256 * 240 * sizeof(uint16_t);
//     if (!frame_buffer) {
//         frame_buffer = (uint16_t *)heap_caps_malloc(fb_size, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
//         if (!frame_buffer) {
//             Serial.println("Failed to allocate GameTank frame_buffer in DMA RAM!");
//         } else {
//             memset(frame_buffer, 0, fb_size);
//         }
//     }
// }
void init_gametank_framebuffer(void) {
  Serial.println("*** allocating frame_buffer");
    #if RENDER_SCALE_2X
    size_t fb_size = 256 * 240 * sizeof(uint16_t);
    #else
    size_t fb_size = 128 * 120 * sizeof(uint16_t);
    #endif
    if (!frame_buffer) {
        // Change from MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA to MALLOC_CAP_SPIRAM
        frame_buffer = (uint16_t *)heap_caps_malloc(fb_size, MALLOC_CAP_SPIRAM);//gives priority to vram
        if (!frame_buffer) {
            Serial.println("FATAL: Failed to allocate GameTank frame_buffer in PSRAM!");
            vTaskDelete(NULL);
        } else {
            memset(frame_buffer, 0, fb_size);
        }
    }
}

inline uint16_t convert_gt_color_to_rgb565(uint8_t index, uint16_t palette_select) {
    // Each palette has 768 bytes (256 colors * 3 channels: R, G, B)
    int offset = (palette_select * 768) + (index * 3);
    
    uint8_t r = gt_palette_vals[offset];
    uint8_t g = gt_palette_vals[offset + 1];
    uint8_t b = gt_palette_vals[offset + 2];
    
    // Scale 8-bit channels to 5-6-5 bits
    uint16_t r5 = (r >> 3) & 0x1F;
    uint16_t g6 = (g >> 2) & 0x3F;
    uint16_t b5 = (b >> 3) & 0x1F;
    uint16_t rgb565 = (r5 << 11) | (g6 << 5) | b5;
    
    // Byte-swap to match the SPI display's expected endianness
    return (rgb565 >> 8) | (rgb565 << 8);
}

void IRAM_ATTR gametank_osd_blit(ScreenBuffer *surface, uint16_t current_palette_select) {
    if (!surface || !frame_buffer) return;

    uint8_t *src_pixels = surface->pixels;

#if RENDER_SCALE_2X
    // 2X SCALING PATH: Target is 256x240 (512 bytes / 128 uint32_t words per row)
    uint32_t *dst32 = (uint32_t *)frame_buffer;

    for (int y = 0; y < GT_HEIGHT; y++) {
        // Skip off-screen vertical lines if matching the put_pixel32 early cull
        if (y < 4 || y > 123) continue;

        // Calculate base index for row y (2 rows per source line, 128 words wide)
        int base_row_word = (y - 4) * 256; 

        for (int x = 0; x < GT_WIDTH; x++) {
            uint16_t raw_color = convert_gt_color_to_rgb565(src_pixels[y * GT_WIDTH + x], current_palette_select);
            uint16_t swapped = (raw_color >> 8) | (raw_color << 8);
            
            // Duplicate pixel horizontally into a 32-bit word (2 pixels wide)
            uint32_t color32 = (swapped << 16) | swapped;

            // Write 2x2 block
            dst32[base_row_word + x] = color32;       // Top 2 pixels
            dst32[base_row_word + x + 128] = color32; // Bottom 2 pixels (stride 128 words)
        }
    }

#else
    // NATIVE 1:1 PATH: Target is 128x128 (256 bytes / 64 uint32_t words per row)
    uint32_t *dst32 = (uint32_t *)frame_buffer;

    for (int y = 0; y < GT_HEIGHT; y++) {
        for (int x = 0; x < GT_WIDTH; x += 2) {
            uint16_t p0 = convert_gt_color_to_rgb565(src_pixels[y * GT_WIDTH + x], current_palette_select);
            uint16_t p1 = convert_gt_color_to_rgb565(src_pixels[y * GT_WIDTH + x + 1], current_palette_select);

            // Byte swap for SPI display controller
            p0 = (p0 >> 8) | (p0 << 8);
            p1 = (p1 >> 8) | (p1 << 8);

            *dst32++ = p0 | ((uint32_t)p1 << 16);
        }
    }
#endif
}

void gt_vid_flush() {
    static unsigned long last_display_update = 0;
    unsigned long now = micros();
    
    if (now - last_display_update >= 16666) {
        if (frame_buffer) {
          #if RENDER_SCALE_2X
            // Center the 256x240 image on your 320x240 display
            int x_offset = (DISPLAY_WIDTH - 256) / 2;
            int y_offset = (DISPLAY_HEIGHT - 240) / 2;
            
            // Push 256 and 240 instead of GT_WIDTH/GT_HEIGHT
            ::tft.pushImageGameTank(x_offset, y_offset, 256, 240, frame_buffer);
          #else
            int x_offset = (DISPLAY_WIDTH - 128) / 2;
            int y_offset = (DISPLAY_HEIGHT - 120) / 2;
            ::tft.pushImageGameTank(x_offset, y_offset, 128, 120, frame_buffer);
          #endif
        }
        last_display_update = now;
    }
}

void update_inputs() {
    // Read hardware shift register (active high bits from get_gamepad_state)
    int hw_buttons = get_gamepad_state();

    uint16_t mask = 0;

    // Map NES bit flags to GameTank 16-bit mask constants
    if (hw_buttons & NES_UP)     mask |= GameTankButtons::UP;
    if (hw_buttons & NES_DOWN)   mask |= GameTankButtons::DOWN;
    if (hw_buttons & NES_LEFT)   mask |= GameTankButtons::LEFT;
    if (hw_buttons & NES_RIGHT)  mask |= GameTankButtons::RIGHT;
    if (hw_buttons & NES_A)      mask |= GameTankButtons::A;
    if (hw_buttons & NES_B)      mask |= GameTankButtons::B;
    if (hw_buttons & NES_SELECT) mask |= GameTankButtons::C;     // Map SELECT -> GameTank C button
    if (hw_buttons & NES_START)  mask |= GameTankButtons::START;

    // Apply button state to the adapter
    joysticks->SetHeldButtons(mask);
 		//if (hw_buttons & NES_A) Serial.println("Gametank A pressed");
    
    if (g_paddle_requested){
		// Read paddle position and route to GameTank paddle encoder
    uint8_t paddle_val = read_internal_adc_vaus();
    joysticks->SetPaddleBitsDirect(paddle_val);
    } 
    // Synchronize fire button with A
    // bool a_pressed = (hw_buttons & NES_A) != 0;
    // joysticks.SetPaddleAButtonDirect(a_pressed);
}

bool load_full_rom_to_psram(const char* filepath) {
    File romFile = SD.open(filepath, FILE_READ);
    if (!romFile) {
        Serial.println("Failed to open ROM file!");
        return false;
    }

    size_t fileSize = romFile.size();
    if (fileSize == 0) {
        romFile.close();
        return false;
    }

    int banks_needed = (fileSize + BANK_SIZE - 1) / BANK_SIZE;
    if (banks_needed < 1) banks_needed = 1;
    if (banks_needed > NUM_BANKS) banks_needed = NUM_BANKS;

    // Clean up previous allocations
    for (int i = 0; i < NUM_BANKS; i++) {
        if (cartridge_state->banks[i] != nullptr && cartridge_state->banks[i] != cartridge_state->banks[0]) {
            heap_caps_free(cartridge_state->banks[i]);
        }
        cartridge_state->banks[i] = nullptr;
        cartridge_state->bank_loaded[i] = false;
    }

    // Allocate strictly required banks
    for (int b = 0; b < banks_needed; b++) {
        cartridge_state->banks[b] = (uint8_t*)heap_caps_malloc(BANK_SIZE, MALLOC_CAP_SPIRAM);
        if (!cartridge_state->banks[b]) {
            Serial.printf("FATAL: Bank %d failed to allocate!\n", b);
            romFile.close();
            return false;
        }

        memset(cartridge_state->banks[b], 0xFF, BANK_SIZE);
        size_t bytesRead = romFile.read(cartridge_state->banks[b], BANK_SIZE);

        // 8KB EEPROM Mirroring ($E000-$FFFF)
        if (fileSize == 8192 && bytesRead == 8192) {
            memcpy(cartridge_state->banks[b] + 8192, cartridge_state->banks[b], 8192);
        }

        cartridge_state->bank_loaded[b] = true;
    }

    romFile.close();

    // Map upper unallocated bank slots to bank 0 to prevent NULL pointers
    for (int i = banks_needed; i < NUM_BANKS; i++) {
        cartridge_state->banks[i] = cartridge_state->banks[0];
    }

    cartridge_state->active_bank_num = 0;
    cartridge_state->current_bank = cartridge_state->banks[0];
    return true;
}

uint32_t frame_count = 0;
uint32_t last_fps_time = 0;
uint32_t coreTime = 0;
static uint32_t coreCycles = 0;


int gametank_main(void) {
    Serial.println("*** gametank_main start");

#if defined(__OPTIMIZE_SIZE__)
    Serial.println("*** COMPILER: -Os (SIZE OPTIMIZED) ***");
#elif defined(__OPTIMIZE__)
    Serial.println("*** COMPILER: -O1/-O2/-O3 ***");
#else
    Serial.println("*** COMPILER: NO OPTIMIZATION ***");
#endif


    gametank_console.refresh_rate = 60;
    gametank_console.quit = false;

    // 1. Allocate the tiny struct shell itself in internal RAM
    system_state = (SystemState *)heap_caps_malloc(sizeof(SystemState), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!system_state) {
      Serial.println("*** SystemState falling back to slow SPIRAM");
      system_state = (SystemState *)heap_caps_malloc(sizeof(SystemState), MALLOC_CAP_SPIRAM);
    }
    if (!system_state) {
        Serial.println("FATAL: Failed to allocate SystemState shell anywhere!");
        vTaskDelete(NULL);
    }
    memset(system_state, 0, sizeof(SystemState));

    Serial.printf("Internal Free (Before 6502): %d bytes\n", heap_caps_get_free_size(MALLOC_CAP_INTERNAL));

    // 2. Allocate 6502 main memory FIRST (Will easily grab the 32KB internal block)
    system_state->ram = (uint8_t *)heap_caps_malloc(RAMSIZE, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!system_state->ram) {
        Serial.println("WARNING: Internal RAM full! Falling back to PSRAM for 6502 RAM.");
        system_state->ram = (uint8_t *)heap_caps_malloc(RAMSIZE, MALLOC_CAP_SPIRAM);
    }
    if (!system_state->ram) {
        Serial.println("FATAL: Failed to allocate 6502 RAM anywhere!");
        vTaskDelete(NULL);
    }
    memset(system_state->ram, 0, RAMSIZE);

    // 3. Initialize Audio Coprocessor and I2S
    void* acp_memory = heap_caps_malloc(sizeof(AudioCoprocessor), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!acp_memory) {
        Serial.println("WARNING: Internal RAM full! Falling back to PSRAM for AudioCoprocessor.");
        acp_memory = heap_caps_malloc(sizeof(AudioCoprocessor), MALLOC_CAP_SPIRAM);
    }
    
    if (acp_memory) {
        soundcard = new (acp_memory) AudioCoprocessor(); 
    } else {
        Serial.println("FATAL: Failed to allocate AudioCoprocessor anywhere!");
        vTaskDelete(NULL);
    }
    Serial.println("*** AudioCoprocessor Initialized");
    if (osd_init_sound() != 0) Serial.println("[OSD] Sound Init FAILED"); 
    osd_init_fast_adc();//for paddle controller
    #if !GAMETANK_AUDIO
    Serial.println("*** AudioCoprocessor Muted");
    soundcard->Mute();
    #endif

    // 4. NOW Allocate the Framebuffer
    gametank::init_gametank_framebuffer();

    // 5. Bind the display hardware (frame_buffer physically exists now)
    Serial.println("*** Set display to 16-bit mode");
    update_palette_lut();
    ::tft.gametank_set_16bit_mode();
    ::tft.init_gametank_dma_buffers();

    // 6. Allocate Video RAM
    system_state->vram = (uint8_t *)heap_caps_malloc(VRAM_BUFFER_SIZE, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!system_state->vram) {
        Serial.println("WARNING: Internal RAM full! Falling back to PSRAM for VRAM.");
        system_state->vram = (uint8_t *)heap_caps_malloc(VRAM_BUFFER_SIZE, MALLOC_CAP_SPIRAM);
    }
    if (!system_state->vram) {
        Serial.println("FATAL: Failed to allocate VRAM anywhere!");
        vTaskDelete(NULL);
    }
    memset(system_state->vram, 0, VRAM_BUFFER_SIZE);

    // 7. Allocate massive Graphics RAM strictly to PSRAM
    system_state->gram = (uint8_t *)heap_caps_malloc(GRAM_BUFFER_SIZE, MALLOC_CAP_SPIRAM);
    if (!system_state->gram) {
        Serial.println("FATAL: Failed to allocate GRAM in PSRAM!");
        vTaskDelete(NULL);
    }
    memset(system_state->gram, 0, GRAM_BUFFER_SIZE);

    // 8. Allocate initialization tracker to PSRAM
    system_state->ram_initialized = (bool *)heap_caps_malloc(RAMSIZE, MALLOC_CAP_SPIRAM);
    if (system_state->ram_initialized) memset(system_state->ram_initialized, 0, RAMSIZE);

    Serial.println("*** system_state memory successfully split and allocated!");

    // 9. Clean Cartridge State Initialization (No Duplicates)
    cartridge_state = (CartridgeState*)heap_caps_malloc(sizeof(CartridgeState), MALLOC_CAP_SPIRAM);
    if (!cartridge_state) {
        Serial.println("FATAL: Failed to allocate cartridge_state shell!");
        return -1;
    }
    memset(cartridge_state, 0, sizeof(CartridgeState));

    Serial.println("*** Initialize fallback 0xFF bank");
    cartridge_state->ff_bank = (uint8_t*)heap_caps_malloc(BANK_SIZE, MALLOC_CAP_SPIRAM);
    if (cartridge_state->ff_bank) {
        memset(cartridge_state->ff_bank, 0xFF, BANK_SIZE);
    }

    Serial.println("*** Initialize active bank");
    cartridge_state->active_bank_internal = (uint8_t*)heap_caps_malloc(BANK_SIZE, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!cartridge_state->active_bank_internal) {
        Serial.println("WARNING: Internal RAM full for active bank! Falling back to PSRAM.");
        cartridge_state->active_bank_internal = (uint8_t*)heap_caps_malloc(BANK_SIZE, MALLOC_CAP_SPIRAM);
    }

    // Safely point all unused banks to the 0xFF buffer by default
    for (int i = 0; i < NUM_BANKS; i++) {
        cartridge_state->banks[i] = cartridge_state->ff_bank;
        cartridge_state->bank_loaded[i] = false;
    }
    Serial.println("*** cartridge_state allocated");

    // 10. Load the ROM file
    if (!gametank_console.filename || gametank_console.filename[0] == '\0') {
        gametank_console.filename = "/brickgame.gtr";
        Serial.printf("Warning: filename was empty, defaulting to %s\n", gametank_console.filename);
    }

    Serial.printf("Attempting to open: [%s]\n", gametank_console.filename);
    
    // Core Subsystems & ROM Loading
    srand(time(NULL));

    // LoadRomFile should now contain the dynamic PSRAM allocation logic we discussed previously
    LoadRomFile(gametank_console.filename);
    switch_rom_bank(0);

// Now cache EEPROM8K in internal SRAM
if (loadedRomType == RomType::EEPROM8K && cartridge_state->rom) {
    uint8_t* internal_rom = (uint8_t*)heap_caps_malloc(8192, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (internal_rom) {
        memcpy(internal_rom, cartridge_state->rom, 8192);
        cartridge_state->rom = internal_rom;
        Serial.println("*** EEPROM8K cached in internal SRAM");
    } else {
        Serial.println("*** WARNING: Could not cache EEPROM8K — staying in PSRAM");
    }
}

    cartridge_state->fixed_bank_internal = (uint8_t*)heap_caps_malloc(BANK_SIZE, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (cartridge_state->fixed_bank_internal) {
        uint8_t* p = get_rom_bank(127);
        memcpy(cartridge_state->fixed_bank_internal, p, BANK_SIZE);
    }

    // 11. Strict Readiness Check BEFORE CPU Init
    if (!system_state || !cartridge_state || !cartridge_state->ff_bank) {
        Serial.println("Error: System or Cartridge state not ready before CPU init!");
        return -1;
    }

    Serial.println("*** cpu_core Initializing");
    //cpu_core = new mos6502(MemoryRead, MemoryWrite, CPUStopped, MemorySync);
    gametank::mos6502::FastRAMConfig mainCfg = {
        system_state->ram,                                       // 8KB at $0000
        AudioCoprocessor::singleton_acp_state
            ? AudioCoprocessor::singleton_acp_state->ram : nullptr, // 4KB at $3000
        nullptr,
        0
    };
    //cpu_core = new mos6502(MemoryRead, MemoryWrite, CPUStopped, MemorySync, &mainCfg);    
    cpu_core = new mos6502(MemoryRead, MemoryWrite, CPUStopped, nullptr, &mainCfg);

    Serial.println("*** cpu_core Resetting");

    cpu_core->Reset();

    cartridge_state->write_mode = false;
    Serial.println("*** cpu_core Initialized");

    Serial.println("*** Blitter Initializing");
    blitter = new Blitter(cpu_core, &timekeeper, system_state);
    Serial.println("*** Blitter Initialized");

    Serial.println("*** Allocating Graphics Surfaces");
    vRAM_Surface = allocate_screen_buffer(GT_WIDTH, GT_HEIGHT * 2);
    gRAM_Surface = allocate_screen_buffer(GT_WIDTH, GT_HEIGHT * 32);

    if (!vRAM_Surface || !gRAM_Surface) {
        Serial.println("ERROR: Failed to allocate VRAM or GRAM surfaces in PSRAM!");
    }
    
    Serial.println("*** Instantiate JoystickAdapter");
    joysticks = new JoystickAdapter();

    Serial.println("*** Randomize Memory");
    randomize_memory();
    Serial.println("*** Randomize VRAM");
    randomize_vram();

    // Emulation state control
    if (gametank_console.filename) {
        ResumeEmulation();
    } else {
        PauseEmulation();
    }
    // Frame skip configuration
    const int target_frame_skip = 0; // 0 = render every frame, 1 = skip every other frame, etc.
    int frame_skip_tracker = 0;

    Serial.println("*** GameTank runtime execution loop start");

    Serial.printf("CPU init: pc=%04X sp=%02X status=%02X A=%02X X=%02X Y=%02X\n",
              cpu_core->pc, cpu_core->sp, cpu_core->status, cpu_core->A, cpu_core->X, cpu_core->Y);
    Serial.printf("ram=%p rom=%p audio_ram=%p\n",
    system_state->ram,
    cartridge_state->rom,
    AudioCoprocessor::singleton_acp_state->ram);
    // Runtime execution loop
    while (!gametank_console.quit) {
        // Check for requested system switch using strcmp
        if (gametank_console.nextfilename && gametank_console.filename &&
            strcmp(gametank_console.nextfilename, gametank_console.filename) != 0) {
            gametank_console.filename = gametank_console.nextfilename;
            LoadRomFile(gametank_console.filename);
        }

        if (!paused) {
            timekeeper.actual_cycles = timekeeper.totalCyclesCount;
            uint32_t intended_cycles = 0;

            switch(timekeeper.clock_mode) {
                case CLOCKMODE_NORMAL:
                    cpu_core->freeze = false;
                    intended_cycles = timekeeper.cycles_per_vsync;
                    break;
                case CLOCKMODE_SINGLE:
                    cpu_core->freeze = false;
                    intended_cycles = 1;
                    timekeeper.clock_mode = CLOCKMODE_STOPPED;
                    break;
                case CLOCKMODE_STOPPED:
                    intended_cycles = 0;
                    break;
            }
            update_inputs();
            if(intended_cycles) {
                uint32_t t0 = xthal_get_ccount();
                cpu_core->Run(intended_cycles, timekeeper.totalCyclesCount);
                uint32_t t1 = xthal_get_ccount();
                coreCycles += t1 - t0;
                coreTime = t1 - t0;
                //timekeeper.totalCyclesCount += intended_cycles;  // keep frame timing intact
            }

            timekeeper.actual_cycles = timekeeper.totalCyclesCount - timekeeper.actual_cycles;

            if(cpu_core->illegalOpcode) {
                Serial.printf("Hit illegal opcode %x pc = %x\n", cpu_core->illegalOpcodeSrc, cpu_core->pc);
                PauseEmulation();
            } else if((timekeeper.clock_mode == CLOCKMODE_NORMAL) && (timekeeper.actual_cycles == 0)) {
                timekeeper.totalCyclesCount += intended_cycles;
            }

            // Cycle accounting & VSYNC NMI trigger
            timekeeper.totalCyclesCount -= timekeeper.actual_cycles;
            timekeeper.totalCyclesCount += intended_cycles;
            timekeeper.cycles_since_vsync += intended_cycles;
            
            if(timekeeper.cycles_since_vsync >= timekeeper.cycles_per_vsync) {
                timekeeper.cycles_since_vsync -= timekeeper.cycles_per_vsync;
                if(system_state->dma_control & DMA_VSYNC_NMI_BIT) {
                    cpu_core->NMI();
                }
            }
        } else {
            delay(16);
        }

        // Always update blitter state even if skipping visual flush
        if (blitter) {
            blitter_calls++;
            blitter->CatchUp();
        }

        // --- FRAME SKIPPING LOGIC ---
        if (frame_skip_tracker >= target_frame_skip) {
            gt_vid_flush(); // Push pixels over SPI only on allowed frames
            frame_skip_tracker = 0;
        } else {
            frame_skip_tracker++; // Skip video output this frame to reclaim CPU time for audio/logic
        }
        frame_count++;
        uint32_t current_time = millis();
        if (current_time - last_fps_time >= 1000) {
            Serial.printf("FPS: %d , Core time: %d, Core cycles: %u\n", frame_count, coreTime, coreCycles);
            Serial.printf("Blitter calls/sec: %u\n", blitter_calls);
            blitter_calls = 0;
            coreCycles = 0;
            frame_count = 0;
            last_fps_time = current_time;
        }

        // Remove vTaskDelay(1) entirely from hot loop to prevent artificial throttling
    }

    Serial.println("*** GameTank runtime execution loop end");

    // Cleanup on exit
    delete soundcard;
    delete cpu_core;
    delete blitter;
    heap_caps_free(cartridge_state->rom);

    return 0;
}

int main(int argC, char* argV[]) {
	srand(time(NULL));
	cartridge_state->rom = new uint8_t[1 << 21];

	const char* rom_file_name = NULL;

	// for(int argIdx = 1; argIdx < argC; ++argIdx) {
	// 	if((argV[argIdx])[0] == '-') {
	// 		EmulatorConfig::parseArg(argV[argIdx]);
	// 	} else if(!rom_file_name) {
	// 		rom_file_name = argV[argIdx];
	// 	}
	// }

	//****NEED ROM FILE ASSIGNED

		for(int i = 0; i < cartridge_state->size; i++) {
			cartridge_state->rom[i] = 0;
		}
	
	soundcard = new AudioCoprocessor();
	cpu_core = new mos6502(MemoryRead, MemoryWrite, CPUStopped, MemorySync);
	cpu_core->Reset();
	cartridge_state->write_mode = false;
	blitter = new Blitter(cpu_core, &timekeeper, system_state);
	randomize_memory();
	
	// SDL_Init(SDL_INIT_VIDEO);
	// SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
	// atexit(SDL_Quit);

	// bmpFont = SDL_CreateRGBSurfaceFrom(font_map, 128, 128, 32, 4 * 128, rmask, gmask, bmask, amask);

	// vRAM_Surface = SDL_CreateRGBSurface(0, GT_WIDTH, GT_HEIGHT * 2, 32, rmask, gmask, bmask, amask);
	// gRAM_Surface = SDL_CreateRGBSurface(0, GT_WIDTH, GT_HEIGHT * 32, 32, rmask, gmask, bmask, amask);

	// SDL_SetColorKey(vRAM_Surface, SDL_FALSE, 0);
	// SDL_SetColorKey(gRAM_Surface, SDL_FALSE, 0);

	// mainWindow = SDL_CreateWindow(WINDOW_TITLE, SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, viewport_width(display_scale), viewport_height(display_scale), SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
	// SDL_SetWindowMinimumSize(mainWindow, viewport_width(MIN_DISPLAY_SCALE), viewport_height(MIN_DISPLAY_SCALE));
	// mainRenderer = SDL_CreateRenderer(mainWindow, -1, EmulatorConfig::defaultRendererFlags);
	// framebufferTexture = SDL_CreateTexture(mainRenderer, SDL_PIXELFORMAT_RGB888, SDL_TEXTUREACCESS_STREAMING, GT_WIDTH, GT_HEIGHT * 2);
	// SDL_SetTextureScaleMode(framebufferTexture, SDL_ScaleModeNearest);

	// main_imgui_ctx = ImGui::CreateContext();
	// main_implot_ctx = ImPlot::CreateContext();
	// ImGuiIO& io = ImGui::GetIO(); (void)io;
	// io.ConfigViewportsNoAutoMerge = true;
	// io.IniFilename = NULL;
	// io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
	// io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
	// io.Fonts->Flags |= ImFontAtlasFlags_NoBakedLines;
	// ImGui::StyleColorsDark();
	// ImGui_ImplSDL2_InitForSDLRenderer(mainWindow, mainRenderer);
	// ImGui_ImplSDL2_SetGamepadMode(ImGui_ImplSDL2_GamepadMode_Manual);
	// ImGui_ImplSDLRenderer2_Init(mainRenderer);

	//Init joystick handler AFTER init imgui
	//joysticks = new JoystickAdapter();

	#if SDL_BYTEORDER == SDL_BIG_ENDIAN
	    rmask = 0xff000000;
	    gmask = 0x00ff0000;
	    bmask = 0x0000ff00;
	    amask = 0x000000ff;
	#else
	    rmask = 0x000000ff;
	    gmask = 0x0000ff00;
	    bmask = 0x00ff0000;
	    amask = 0xff000000;
	#endif

	randomize_vram();

	if(!rom_file_name || LoadRomFile(rom_file_name) == -1) {
		PauseEmulation();
	} else {
		ResumeEmulation();
	}

	//PaddleInit();
	//SDL_RaiseWindow(mainWindow);
	while(running) {
		mainloop(0, NULL);
	}
	joysticks->SaveBindings();
	return 0;
}

}//namespace
