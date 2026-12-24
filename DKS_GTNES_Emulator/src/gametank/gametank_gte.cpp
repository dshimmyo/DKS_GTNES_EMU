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
#include "gametank_prof.h"
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <esp_memory_utils.h>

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
#include "../../tft_driver.h"
#include "../../osd.h"


using namespace std;
extern TFTDriver tft;
extern uint8_t g_paddle_requested; //start by pressing B to request paddle
extern int hw_controller_state;
extern "C" uint8_t read_internal_adc_vaus();
volatile bool gt_frame_in_flight = false;

namespace gametank {

#define BLITTER_DEBUG 0

#if GT_PROFILE
GtProf g_gt_prof = {};
#endif

const int GT_WIDTH = 128;
const int GT_HEIGHT = 128;
const int VIEWPORT_ASPECT_W = 4;
const int VIEWPORT_ASPECT_H = 3;
const int MIN_DISPLAY_SCALE = 2;
int display_scale = 4;

File romFile;
uint16_t *frame_buffer = nullptr;
// static uint16_t *gt_frame_buffers[2] = {nullptr, nullptr};
// static uint8_t gt_buf_index = 0;

//prototypes
uint8_t* get_rom_bank(uint8_t bank_index);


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

int resetQueued = 0;
#define MUTE_SOURCE_MANUAL 1
#define MUTE_SOURCE_MENU 2
int muteMask = 0;
bool mouse_paddle_enabled = false;
bool paddle_touch_mode = false;

gte_t gametank_console;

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

uint32_t rmask, gmask, bmask, amask;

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
  #if GT_PROFILE
  ++g_gt_prof.mem_vdma_reads;
  g_gt_prof.catchup_src = GT_CS_VDMA_R;
  #endif
	blitter->CatchUp();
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
  #if GT_PROFILE
  ++g_gt_prof.mem_vdma_writes;
  g_gt_prof.catchup_src = GT_CS_VDMA_W;
  #endif
  blitter->CatchUp();//needed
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
    // Fixed upper bank ($C000 - $FFFF): GameTank 2MB uses Bank 127 (or Bank 255)
    if (address >= 0xC000) {
        uint8_t *fixed_bank = get_rom_bank(127);
        return fixed_bank ? fixed_bank[address & 0x3FFF] : 0xFF;
    }
    
    // Switchable bank window ($8000 - $BFFF)
    if (address >= 0x8000) {
        #if GT_PROFILE
        uint8_t slot = cartridge_state->bank_shifter & 0x7F;
        if (slot != g_gt_prof.last_rom_bank_seen) {
            g_gt_prof.last_rom_bank_seen = slot;
            ++g_gt_prof.rom_bank_switches;
        }
        #endif
        uint8_t *active_bank = get_rom_bank(cartridge_state->bank_shifter & 0x7F);
        return active_bank ? active_bank[address & 0x3FFF] : 0xFF;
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
#if GT_PROFILE
    ++g_gt_prof.mem_read_cnt;
#endif
    
    if(address & 0x8000) { // $8000 to $FFFF (ROM Space)
#if GT_PROFILE
        ++g_gt_prof.mem_rom_reads;
#endif
        switch(loadedRomType) {
            case RomType::EEPROM8K:
                // This perfectly mirrors Cubicle Knight 4 times across the 32K window!
                //return cartridge_state->active_bank_internal[address & 0x1FFF];//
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
#if GT_PROFILE
        ++g_gt_prof.mem_acp_reads;
#endif
        return soundcard->ram_read(address);
    } else if((address >= 0x2800) && (address <= 0x2FFF)) {
        return system_state->VIA_regs[address & 0xF];
    } else if(address < 0x2000) {
#if GT_PROFILE
        ++g_gt_prof.mem_ram_reads;
#endif
        return *GetRAM(address);
    } else if (address == 0x2008) {
        // Player 1 Controller Read
        return joysticks ? joysticks->read(0, stateful) : 0xFF;
    } else if (address == 0x2009) {
        // Player 2 Controller Read
        return joysticks ? joysticks->read(1, stateful) : 0xFF;
    }
#if GT_PROFILE
    ++g_gt_prof.mem_open_bus;
#endif
    return open_bus();
}


uint8_t MemoryRead(uint16_t address) {
	return MemoryReadResolve(address, true);
}

uint8_t MemorySync(uint16_t address) {
#if GT_PROFILE
    ++g_gt_prof.mem_sync_cnt;
#endif
    if(timekeeper.clock_mode == CLOCKMODE_NORMAL) {
        uint8_t opcode = MemoryReadResolve(address, false);
        if(opcode == 0x20) { //JSR
#if GT_PROFILE
            ++g_gt_prof.mem_sync_jsr_cnt;
#endif
            uint16_t jsr_dest = MemoryReadResolve(address+1, false) | (MemoryReadResolve(address+2, false) << 8);
        } else if(opcode == 0x60) { //RTS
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
#if GT_PROFILE
    ++g_gt_prof.mem_acp_writes;
#endif
    soundcard->ram_write(address, value);
  } else if((address & 0x2000)) {
    if(address & 0x800) {
#if GT_PROFILE
      ++g_gt_prof.mem_via_writes;
#endif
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
#if GT_PROFILE
        ++g_gt_prof.mem_ctrl_writes;
        g_gt_prof.catchup_src = GT_CS_CTRL;
        if (blitter->IsBusy()) ++g_gt_prof.blit_mid_ctrl_writes;
#endif
        blitter->CatchUp();
        system_state->dma_control = value;
        system_state->dma_control_irq = (system_state->dma_control & DMA_COPY_IRQ_BIT) != 0;
      } else if((address & 0x000F) == 0x0005) {
#if GT_PROFILE
        ++g_gt_prof.mem_bank_writes;
        g_gt_prof.catchup_src = GT_CS_BANK;
        if (blitter->IsBusy()) ++g_gt_prof.blit_mid_bank_writes;
#endif
        blitter->CatchUp();
        system_state->banking = value;
      } else {
        soundcard->register_write(address, value);
      }
    }
  }
  else if(address < 0x2000) {
#if GT_PROFILE
    ++g_gt_prof.mem_ram_writes;
#endif
    //system_state->ram_initialized[FULL_RAM_ADDRESS(address & 0x1FFF)] = true;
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
        #if GT_PROFILE
        ++g_gt_prof.rom_sd_lazy_loads;
        #endif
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

// inline void switch_rom_bank(uint8_t bank_num) {
//     cartridge_state->active_bank_num = bank_num;
//     if (cartridge_state->banks[bank_num] != nullptr) {
//         cartridge_state->current_bank = cartridge_state->banks[bank_num];
//     } else {
//         // Safe fallback: points to 0xFF buffer instead of crashing on NULL
//         cartridge_state->current_bank = dummy_ff_bank; 
//     }
// }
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
        memcpy(cartridge_state->active_bank_internal, cartridge_state->rom, 8192);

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

void init_gametank_framebuffer(void) {
  Serial.println("*** allocating frame_buffer");
  size_t fb_size = 128 * 120 * sizeof(uint16_t); // 30,720 bytes

  if (!frame_buffer) {
    frame_buffer = (uint16_t *)heap_caps_malloc(fb_size, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    if (!frame_buffer) {
      Serial.println("FATAL: Failed to allocate GameTank frame_buffer!");
      vTaskDelete(NULL);
      return;
    }
  }
  memset(frame_buffer, 0, fb_size);
  gt_frame_in_flight = false;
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
}

void gt_pushImageQueue(int x, int y, int w, int h) {
  if (!gt_frame_in_flight && uxQueueMessagesWaiting(hardwareQueue) == 0) {
    FramePayload payload = {};
    payload.buffer   = (uint8_t *)frame_buffer;
    payload.x        = x;
    payload.y        = y;
    payload.width    = w;
    payload.height   = h;
    payload.is_12bit = false;

    gt_frame_in_flight = true;
    if (xQueueSend(hardwareQueue, &payload, 0) != pdTRUE) {
      gt_frame_in_flight = false;
    }
  }
}

void gt_vid_flush() {
    static unsigned long last_display_update = 0;
    unsigned long now = micros();
    
    if (now - last_display_update >= 16666) {
        if (frame_buffer) {
            int x_offset = (DISPLAY_WIDTH - 128) / 2;
            int y_offset = (DISPLAY_HEIGHT - 120) / 2;
            //::tft.pushImage(x_offset, y_offset, 128, 120, frame_buffer);
            gt_pushImageQueue(32, 0, 128, 120);
#if GT_PROFILE
            ++g_gt_prof.flushes_sent;
#endif
        }
        last_display_update = now;
    }
#if GT_PROFILE
    else {
        ++g_gt_prof.flushes_throttled;
    }
#endif
}

void update_inputs() {
    // Read hardware shift register (active high bits from get_gamepad_state)
    int hw_buttons = hw_controller_state;//get_gamepad_state();
    uint16_t mask = 0;

    // Map NES bit flags to GameTank 16-bit mask constants
    if (hw_buttons & NES_UP)     mask |= GameTankButtons::UP;
    if (hw_buttons & NES_DOWN)   mask |= GameTankButtons::DOWN;
    if (hw_buttons & NES_LEFT)   mask |= GameTankButtons::LEFT;
    if (hw_buttons & NES_RIGHT)  mask |= GameTankButtons::RIGHT;
    if (hw_buttons & NES_A)      mask |= GameTankButtons::A;//mapped left to right from select, start, B,A to Start, C, B, A (keeping A intact prioritizing the paddle button)
    if (hw_buttons & NES_B)      mask |= GameTankButtons::B;
    if (hw_buttons & NES_SELECT) mask |= GameTankButtons::START;     // Map SELECT -> GameTank START
    if (hw_buttons & NES_START)  mask |= GameTankButtons::C;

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

#if GT_PROFILE
// GtProf g_gt_prof = {};

static void gt_prof_log_memory_map() {
    auto tag = [](const void *p) { return p ? (esp_ptr_internal(p) ? "INT" : "PSRAM") : "NULL"; };
    auto ftag = [](const void *p) { return esp_ptr_in_iram(p) ? "IRAM" : "FLASH"; };

    Serial.printf("[GT_MEM] cpu_mhz=%u rom_type=%d rom_size=%u\n",
                  (unsigned)getCpuFrequencyMhz(), (int)loadedRomType,
                  cartridge_state ? (unsigned)cartridge_state->size : 0);
    Serial.printf("[GT_MEM] sizes: RAM=%u VRAM=%u GRAM=%u BANK=%u SysState=%u CartState=%u ACP=%u\n",
                  (unsigned)RAMSIZE, (unsigned)VRAM_BUFFER_SIZE, (unsigned)GRAM_BUFFER_SIZE,
                  (unsigned)BANK_SIZE, (unsigned)sizeof(SystemState),
                  (unsigned)sizeof(CartridgeState), (unsigned)sizeof(AudioCoprocessor));
    Serial.printf("[GT_MEM] system_state=%p(%s) ram=%p(%s) vram=%p(%s) gram=%p(%s) ram_init=%p(%s)\n",
                  system_state, tag(system_state),
                  system_state->ram, tag(system_state->ram),
                  system_state->vram, tag(system_state->vram),
                  system_state->gram, tag(system_state->gram),
                  system_state->ram_initialized, tag(system_state->ram_initialized));
    Serial.printf("[GT_MEM] fb=%p(%s) soundcard=%p(%s) cart=%p(%s) active_bank=%p(%s) cur_bank=%p(%s) ff=%p(%s)\n",
                  frame_buffer, tag(frame_buffer),
                  soundcard, tag(soundcard),
                  cartridge_state, tag(cartridge_state),
                  cartridge_state->active_bank_internal, tag(cartridge_state->active_bank_internal),
                  cartridge_state->current_bank, tag(cartridge_state->current_bank),
                  cartridge_state->ff_bank, tag(cartridge_state->ff_bank));
    Serial.printf("[GT_MEM] bank[0]=%p(%s) bank[127]=%p(%s) vRAM_Surf=%p(%s) gRAM_Surf=%p(%s)\n",
                  cartridge_state->banks[0], tag(cartridge_state->banks[0]),
                  cartridge_state->banks[127], tag(cartridge_state->banks[127]),
                  vRAM_Surface ? vRAM_Surface->pixels : nullptr, tag(vRAM_Surface ? vRAM_Surface->pixels : nullptr),
                  gRAM_Surface ? gRAM_Surface->pixels : nullptr, tag(gRAM_Surface ? gRAM_Surface->pixels : nullptr));
    Serial.printf("[GT_MEM] code: MemRead=%s MemWrite=%s Flash2M=%s VDMA_R=%s VDMA_W=%s put_px32=%s\n",
                  ftag((const void*)&MemoryReadResolve),
                  ftag((const void*)&MemoryWrite),
                  ftag((const void*)&MemoryRead_Flash2M),
                  ftag((const void*)&VDMA_Read),
                  ftag((const void*)&VDMA_Write),
                  ftag((const void*)&put_pixel32));
    Serial.printf("[GT_MEM] int_free=%u largest_dma=%u psram_free=%u\n",
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA),
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

static void gt_prof_dump_and_reset(int64_t window_us) {
    GtProf &p = g_gt_prof;
    uint32_t mhz = getCpuFrequencyMhz();
    if (mhz == 0) mhz = 240;

    uint32_t cpu_incl_us    = (uint32_t)(p.cpu_incl_host_cyc / mhz);
    uint32_t blit_tot_us    = (uint32_t)(p.blit_host_cyc_total / mhz);
    uint32_t blit_in_cpu_us = (uint32_t)(p.blit_in_cpu_host_cyc / mhz);
    uint32_t blit_in_lp_us  = (uint32_t)(p.blit_in_loop_host_cyc / mhz);
    uint32_t blit_idle_us   = (uint32_t)(p.blit_idle_host_cyc / mhz);
    uint32_t blit_act_us    = (uint32_t)(p.blit_active_host_cyc / mhz);
    uint32_t blit_max_us    = p.blit_max_call_host_cyc / mhz;
    uint32_t cpu_excl_us    = (cpu_incl_us >= blit_in_cpu_us) ? (cpu_incl_us - blit_in_cpu_us) : 0;
    uint32_t avg_loop_us    = p.loop_cnt ? (uint32_t)(p.loop_us_sum / p.loop_cnt) : 0;
    uint32_t avg_px         = p.blit_triggers ? (uint32_t)(p.blit_trig_area / p.blit_triggers) : 0;

    Serial.printf("[GT_DIAG] win=%lldus loops=%lu push=%lu thr=%lu loop_avg=%lu max=%lu emu_cyc=%llu | int_free=%u lrg=%u\n",
                  (long long)window_us, (unsigned long)p.loop_cnt,
                  (unsigned long)p.flushes_sent, (unsigned long)p.flushes_throttled,
                  (unsigned long)avg_loop_us, (unsigned long)p.loop_us_max,
                  (unsigned long long)p.cpu_emu_cyc_sum,
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA));
    Serial.printf("[GT_TIME] cpu_incl=%luus cpu_excl=%luus blit_tot=%luus (in_cpu=%lu in_lp=%lu | act=%lu idle=%lu max=%lu) wait_c0=%llu(max=%lu) in=%llu flsh=%llu\n",
                  (unsigned long)cpu_incl_us, (unsigned long)cpu_excl_us,
                  (unsigned long)blit_tot_us, (unsigned long)blit_in_cpu_us,
                  (unsigned long)blit_in_lp_us, (unsigned long)blit_act_us,
                  (unsigned long)blit_idle_us, (unsigned long)blit_max_us,
                  (unsigned long long)p.wait_c0_us_sum, (unsigned long)p.wait_c0_us_max,
                  (unsigned long long)p.input_us_sum, (unsigned long long)p.flush_call_us_sum);
    Serial.printf("[GT_BLIT] calls=%lu zero=%lu trig=%lu avg_px=%lu | act_cyc=%llu idle_cyc=%llu fill=%llu gram=%llu pix_w=%llu trans=%llu clip=%llu fx=%llu fy=%llu irq=%lu | mid(p/b/c)=%lu/%lu/%lu\n",
                  (unsigned long)p.blit_calls, (unsigned long)p.blit_zero_calls,
                  (unsigned long)p.blit_triggers, (unsigned long)avg_px,
                  (unsigned long long)p.blit_active_6502_cyc, (unsigned long long)p.blit_idle_6502_cyc,
                  (unsigned long long)p.blit_colorfill_cyc, (unsigned long long)p.blit_gram_copy_cyc,
                  (unsigned long long)p.blit_pix_written, (unsigned long long)p.blit_trans_skip,
                  (unsigned long long)p.blit_clipped, (unsigned long long)p.blit_flip_x_cyc,
                  (unsigned long long)p.blit_flip_y_cyc, (unsigned long)p.blit_irq_count,
                  (unsigned long)p.blit_mid_param_writes, (unsigned long)p.blit_mid_bank_writes,
                  (unsigned long)p.blit_mid_ctrl_writes);
    Serial.printf("[GT_BSRC] lp=%lu(%luus) vr=%lu(%luus) vw=%lu(%luus) ct=%lu(%luus) bk=%lu(%luus) tr=%lu(%luus)\n",
                  (unsigned long)p.blit_src_calls[GT_CS_LOOP],   (unsigned long)(p.blit_src_host_cyc[GT_CS_LOOP] / mhz),
                  (unsigned long)p.blit_src_calls[GT_CS_VDMA_R], (unsigned long)(p.blit_src_host_cyc[GT_CS_VDMA_R] / mhz),
                  (unsigned long)p.blit_src_calls[GT_CS_VDMA_W], (unsigned long)(p.blit_src_host_cyc[GT_CS_VDMA_W] / mhz),
                  (unsigned long)p.blit_src_calls[GT_CS_CTRL],   (unsigned long)(p.blit_src_host_cyc[GT_CS_CTRL] / mhz),
                  (unsigned long)p.blit_src_calls[GT_CS_BANK],   (unsigned long)(p.blit_src_host_cyc[GT_CS_BANK] / mhz),
                  (unsigned long)p.blit_src_calls[GT_CS_TRIG],   (unsigned long)(p.blit_src_host_cyc[GT_CS_TRIG] / mhz));
    Serial.printf("[GT_BUS] sync=%lu jsr=%lu rd=%lu rom=%lu ram_r=%lu ram_w=%lu vdma_r=%lu vdma_w=%lu acp_r=%lu acp_w=%lu bank_w=%lu ctrl_w=%lu via_w=%lu open=%lu bsw=%lu sd=%lu\n",
                  (unsigned long)p.mem_sync_cnt, (unsigned long)p.mem_sync_jsr_cnt,
                  (unsigned long)p.mem_read_cnt, (unsigned long)p.mem_rom_reads,
                  (unsigned long)p.mem_ram_reads, (unsigned long)p.mem_ram_writes,
                  (unsigned long)p.mem_vdma_reads, (unsigned long)p.mem_vdma_writes,
                  (unsigned long)p.mem_acp_reads, (unsigned long)p.mem_acp_writes,
                  (unsigned long)p.mem_bank_writes, (unsigned long)p.mem_ctrl_writes,
                  (unsigned long)p.mem_via_writes, (unsigned long)p.mem_open_bus,
                  (unsigned long)p.rom_bank_switches, (unsigned long)p.rom_sd_lazy_loads);
    if (soundcard) soundcard->printProfIfReady();
    uint8_t saved_bank = p.last_rom_bank_seen;
    memset(&p, 0, sizeof(p));
    p.last_rom_bank_seen = saved_bank;
}
#endif


#if DEBUG
uint32_t frame_count = 0;
uint32_t last_fps_time = 0;
#endif

int gametank_main(void) {
    Serial.println("*** gametank_main start");
    gametank_console.refresh_rate = 60;
    gametank_console.quit = false;

    // Allocate the tiny struct shell itself in internal RAM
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

    // Allocate 6502 main memory FIRST (Will easily grab the 32KB internal block)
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

    // Initialize Audio Coprocessor and I2S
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
    if (osd_gametank_init_sound() != 0) Serial.println("[OSD] Sound Init FAILED"); 
    //osd_init_fast_adc(); //redundant paddle input
    #if !GAMETANK_AUDIO
    Serial.println("*** AudioCoprocessor Muted");
    //AudioCoprocessor::fill_audio(AudioCoprocessor::singleton_acp_state, NULL, AudioCoprocessor::singleton_acp_state->samples_per_frame); //does nothing? overridden by something?
    soundcard->Mute();
    #endif

    // NOW Allocate the Framebuffer
    gametank::init_gametank_framebuffer();

    // Bind the display hardware (frame_buffer physically exists now)
    Serial.println("*** Set display to 16-bit mode");
    update_palette_lut();
    #if USE_12BIT
    ::tft.gametank_set_16bit_mode();
    #endif
    ::tft.init_gametank_dma_buffers();

    // Allocate Video RAM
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

    // Allocate massive Graphics RAM strictly to PSRAM
    #if GAMETANK_GRAM_HACK //reduced size for testing internal ram
    system_state->gram = (uint8_t *)heap_caps_malloc((FRAME_BUFFER_SIZE * 8), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    #else
    system_state->gram = (uint8_t *)heap_caps_malloc(GRAM_BUFFER_SIZE, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    #endif
    if (!system_state->gram) {
        Serial.println("WARNING: Insufficient Internal RAM for GRAM! Falling back to PSRAM.");
        system_state->gram = (uint8_t *)heap_caps_malloc(GRAM_BUFFER_SIZE, MALLOC_CAP_SPIRAM);
        if (!system_state->gram) {
          Serial.println("FATAL: Failed to allocate GRAM in PSRAM!");
          vTaskDelete(NULL);
        }
    }
    memset(system_state->gram, 0, GRAM_BUFFER_SIZE);

    // Allocate initialization tracker to PSRAM
    system_state->ram_initialized = (bool *)heap_caps_malloc(RAMSIZE, MALLOC_CAP_SPIRAM);
    if (system_state->ram_initialized) memset(system_state->ram_initialized, 0, RAMSIZE);

    Serial.println("*** system_state memory successfully split and allocated!");

    // Clean Cartridge State Initialization (No Duplicates)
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

    // Load the ROM file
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
    // Strict Readiness Check BEFORE CPU Init
    if (!system_state || !cartridge_state || !cartridge_state->ff_bank) {
        Serial.println("Error: System or Cartridge state not ready before CPU init!");
        return -1;
    }

    Serial.println("*** cpu_core Initializing");
    cpu_core = new mos6502(MemoryRead, MemoryWrite, CPUStopped, NULL);//MemorySync);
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

    Serial.println("*** GameTank runtime execution loop start");

    Serial.printf("CPU init: pc=%04X sp=%02X status=%02X A=%02X X=%02X Y=%02X\n",
              cpu_core->pc, cpu_core->sp, cpu_core->status, cpu_core->A, cpu_core->X, cpu_core->Y);

    gt_prof_log_memory_map();
    int64_t gt_prof_last_us = esp_timer_get_time();
    // Runtime execution loop
    while (!gametank_console.quit) {
        // Check for requested system switch using strcmp
        if (gametank_console.nextfilename && gametank_console.filename &&
            strcmp(gametank_console.nextfilename, gametank_console.filename) != 0) {
            gametank_console.filename = gametank_console.nextfilename;
            LoadRomFile(gametank_console.filename);
        }
#if GT_PROFILE
                int64_t lp_t0 = esp_timer_get_time();
#endif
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
#if GT_PROFILE
            int64_t in_t0 = esp_timer_get_time();
#endif
            update_inputs();
#if GT_PROFILE
            g_gt_prof.input_us_sum += (esp_timer_get_time() - in_t0);
#endif
            // if (!gt_frame_in_flight) { //this never executes
            //   update_inputs();
            // }
            if(intended_cycles) {
#if GT_PROFILE
                g_gt_prof.in_cpu_run = true;
                uint32_t cpu_c0 = xthal_get_ccount();
                uint64_t emu_c0 = timekeeper.totalCyclesCount;
#endif
                cpu_core->Run(intended_cycles, timekeeper.totalCyclesCount);
#if GT_PROFILE
                g_gt_prof.cpu_incl_host_cyc += (xthal_get_ccount() - cpu_c0);
                g_gt_prof.cpu_emu_cyc_sum += (timekeeper.totalCyclesCount - emu_c0);
                g_gt_prof.in_cpu_run = false;
#endif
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
#if GT_PROFILE
          g_gt_prof.catchup_src = GT_CS_LOOP;
#endif
          #if BLITTER_DEBUG
          uint32_t t0 = micros();
          uint32_t c0 = xthal_get_ccount();
          blitter->CatchUp();
          uint32_t t1 = micros();
          uint32_t c1 = xthal_get_ccount();
          if ((t1 - t0) > 500) {  // >500 µs is suspicious
              Serial.printf("CatchUp: %u us, %u cycles\n", t1-t0, c1-c0);
          }
          #else
            blitter->CatchUp();
          #endif
        }
#if GT_PROFILE
        int64_t wc0_t0 = esp_timer_get_time();
#endif
        // Wait only if Core 0 is still clocking out the previous frame_buffer over SPI
        while (gt_frame_in_flight) {
            vTaskDelay(1);
        }
#if GT_PROFILE
        uint32_t wc0_dt = (uint32_t)(esp_timer_get_time() - wc0_t0);
        g_gt_prof.wait_c0_us_sum += wc0_dt;
        if (wc0_dt > g_gt_prof.wait_c0_us_max) g_gt_prof.wait_c0_us_max = wc0_dt;

        int64_t fl_t0 = esp_timer_get_time();
#endif
        gt_vid_flush(); // Push pixels over SPI only on allowed frames
#if GT_PROFILE
        g_gt_prof.flush_call_us_sum += (esp_timer_get_time() - fl_t0);

        int64_t lp_now = esp_timer_get_time();
        uint32_t lp_dt = (uint32_t)(lp_now - lp_t0);
        g_gt_prof.loop_us_sum += lp_dt;
        if (lp_dt > g_gt_prof.loop_us_max) g_gt_prof.loop_us_max = lp_dt;
        ++g_gt_prof.loop_cnt;

        if (lp_now - gt_prof_last_us >= GT_PROFILE_INTERVAL_US) {
            gt_prof_dump_and_reset(lp_now - gt_prof_last_us);
            gt_prof_last_us = lp_now;
        }
#endif
#if DEBUG
        frame_count++;
        uint32_t current_time = millis();
        if (current_time - last_fps_time >= 1000) {
            Serial.printf("FPS: %d\n", frame_count);
            frame_count = 0;
            last_fps_time = current_time;
        }
#endif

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

}//namespace
