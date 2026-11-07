#pragma once
#include <cstdint>
#include <Arduino.h>

namespace gametank {

const int RAMSIZE = 32768;
const int CARTRAMSIZE = 32768;
const int FRAME_BUFFER_SIZE = 16384;

#define VRAM_BUFFER_SIZE (FRAME_BUFFER_SIZE*2)
#define GRAM_BUFFER_SIZE (FRAME_BUFFER_SIZE*32)

#define BANK_GRAM_MASK  0b00000111
#define BANK_VRAM_MASK  0b00001000
#define BANK_WRAPX_MASK 0b00010000
#define BANK_WRAPY_MASK 0b00100000
#define BANK_RAM_MASK   0b11000000
#define NUM_BANKS 256
#define BANK_SIZE 16384 // $4000 bytes
enum RomType {
	UNKNOWN,
	EEPROM8K,
	EEPROM32K,
	FLASH2M,
	FLASH2M_RAM32K,
};

struct SystemState {
    uint8_t dma_control;
    bool dma_control_irq;
    uint8_t banking;

    // Converted from arrays to pointers
    uint8_t* ram;
    bool* ram_initialized;
    uint8_t* vram;
    uint8_t* gram;
    
    uint8_t VIA_regs[16];
};

struct CartridgeState
{
    int size;
    uint8_t *rom;          // Points dynamically to the *currently active* 16KB bank window
    uint8_t bank_shifter;
    uint32_t bank_mask;

    uint8_t save_ram[CARTRAMSIZE];
    bool write_mode;
    
    // Internal additions for SD streaming / caching
    //uint8_t *banks[256];   // Cache slots for loaded 16KB banks
    uint8_t *ff_bank;      // Fallback for unmapped slots
    uint8_t *active_bank_internal;
    uint8_t* fixed_bank_internal;  // 16KB, cached copy of bank 127


    uint8_t* banks[NUM_BANKS]; // Table of pointers to individual 16KB PSRAM blocks
    uint8_t* current_bank;       // Direct pointer to currently active bank
    uint8_t active_bank_num;
    bool bank_loaded[NUM_BANKS];
};

extern CartridgeState* cartridge_state;

}
