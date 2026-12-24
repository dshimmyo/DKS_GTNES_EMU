#ifndef GAMETANK_AUDIO_COPROCESSOR_H
#define GAMETANK_AUDIO_COPROCESSOR_H

#include <stdint.h>
#include <stddef.h>
#include "gametank_mos6502.h"

namespace gametank {

#define ACP_RESET 0
#define ACP_NMI   1
#define ACP_RATE  6

#define AUDIO_RAM_SIZE 4096

typedef struct ACPState {
    uint8_t ram[AUDIO_RAM_SIZE];
    mos6502 *cpu;
    int16_t irqCounter;
    uint8_t irqRate;
    bool running;
    bool resetting;
    uint8_t dacReg;
    uint16_t clksPerHostSample;
    uint64_t cycles_per_sample;
    uint32_t samples_per_frame;
    uint8_t clkMult;
    uint16_t last_irq_cycles;
    uint64_t cycle_counter;
    int volume;
    bool isMuted;
    bool isEmulationPaused;
    volatile bool nmi_pending;
} ACPState;

class AudioCoprocessor {
private:
    ACPState state;
    void capture_snapshot();

public:
    static ACPState* singleton_acp_state;
    
    AudioCoprocessor();
    void Init(uint32_t sampleRate = 44100);
    void ram_write(uint16_t address, uint8_t value);
    uint8_t ram_read(uint16_t address);
    void register_write(uint16_t address, uint8_t value);
    void dump_ram(const char* filename);
    uint16_t get_irq_cycle_count();
    
    // Primary audio rendering method
    void generateAudioBuffer(int16_t* buffer, int sampleCount);
    
    // Legacy callback wrapper
    static void fill_audio(void *udata, uint8_t *stream, int len);

    void Mute(); 
    void printProfIfReady();
    
};

} // namespace gametank

#endif // GAMETANK_AUDIO_COPROCESSOR_H