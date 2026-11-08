//============================================================================
// Name        : mos6502 (optimized for ESP32-S3, computed-goto dispatch)
// Based on    : Gianluca Ghettini's mos6502, adapted by Clyde for GameTank
// Optimized   : computed goto, packed status, macro-memory, locals
//============================================================================

#pragma once
#include <stdint.h>
#include <stddef.h>

namespace gametank {

#define NEGATIVE  0x80
#define OVERFLOW  0x40
#define CONSTANT  0x20
#define BREAK     0x10
#define DECIMAL   0x08
#define INTERRUPT 0x04
#define ZERO      0x02
#define CARRY     0x01

class mos6502
{
public:
    typedef void (*CPUEvent)(void);
    typedef void (*BusWrite)(uint16_t, uint8_t);
    typedef uint8_t (*BusRead)(uint16_t);

    struct FastRAMConfig {
        uint8_t* ram_main;
        uint8_t* ram_audio;
        uint8_t* ram_mirror;
        uint16_t mirror_size;
    };

    bool freeze = false;
    bool illegalOpcode = false;
    bool waiting = false;
    uint16_t illegalOpcodeSrc = 0;

    uint8_t A = 0;
    uint8_t X = 0;
    uint8_t Y = 0;
    uint8_t sp = 0;
    uint16_t pc = 0;
    uint8_t status = CONSTANT;

    enum CycleMethod { INST_COUNT, CYCLE_COUNT };

    mos6502(BusRead r, BusWrite w, CPUEvent stp, BusRead sync = NULL,
            const FastRAMConfig* cfg = NULL);
    void NMI();
    void IRQ();
    void ScheduleIRQ(uint32_t cycles, bool *gate);
    void ClearIRQ();
    void Reset();
    void Run(int32_t cycles, uint64_t& cycleCount,
             CycleMethod cycleMethod = CYCLE_COUNT);
    void Freeze();

    uint8_t* fast_read_page[256];
    uint8_t* fast_write_page[256];

private:
    static const uint16_t irqVectorH = 0xFFFF;
    static const uint16_t irqVectorL = 0xFFFE;
    static const uint16_t rstVectorH = 0xFFFD;
    static const uint16_t rstVectorL = 0xFFFC;
    static const uint16_t nmiVectorH = 0xFFFB;
    static const uint16_t nmiVectorL = 0xFFFA;

    BusRead Read;
    BusWrite Write;
    CPUEvent Stopped;
    BusRead Sync;

    uint32_t irq_timer = 0;
    bool irq_line = false;
    bool* irq_gate = NULL;

    inline void StackPush(uint8_t byte);
    inline uint8_t StackPop();
};
}