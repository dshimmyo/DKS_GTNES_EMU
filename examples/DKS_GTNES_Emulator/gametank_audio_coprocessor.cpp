#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fstream>
#include <Arduino.h>
#include "gametank_audio_coprocessor.h"

namespace gametank {

ACPState* AudioCoprocessor::singleton_acp_state = nullptr;

uint8_t ACP_MemoryRead(uint16_t address) {
    return AudioCoprocessor::singleton_acp_state->ram[address & 0xFFF];
}

uint8_t ACP_CPUSync(uint16_t address) {
    uint8_t opcode = ACP_MemoryRead(address);
    if (opcode == 0x40) { // RTI instruction
        AudioCoprocessor::singleton_acp_state->last_irq_cycles = 
            AudioCoprocessor::singleton_acp_state->cycle_counter;
    }
    return opcode;
}

void ACP_MemoryWrite(uint16_t address, uint8_t value) {
    AudioCoprocessor::singleton_acp_state->ram[address & 0xFFF] = value;
    if (address & 0x8000) {
        AudioCoprocessor::singleton_acp_state->dacReg = value;
    }
}

void ACP_CPUStopped() {
}

AudioCoprocessor::AudioCoprocessor() {
    AudioCoprocessor::singleton_acp_state = &state;

    gametank::mos6502::FastRAMConfig acpCfg = {
        nullptr,                        // ram_main
        nullptr,                        // ram_audio
        state.ram,                      // ram_mirror (audio RAM, 4KB)
        4096                            // mirror_size
    };
    state.cpu = new mos6502(ACP_MemoryRead, ACP_MemoryWrite, ACP_CPUStopped, ACP_CPUSync, &acpCfg);

    state.irqCounter = 0;
    state.irqRate = 0;
    state.resetting = false;
    state.running = false;
    state.clksPerHostSample = 0;
    state.cycles_per_sample = 1024;
    state.samples_per_frame = 233;
    state.last_irq_cycles = 0;
    state.volume = 256;
    state.isMuted = false;
    state.isEmulationPaused = false;
    state.clkMult = 4;

    for (int i = 0; i < AUDIO_RAM_SIZE; i++) {
        state.ram[i] = rand() % 256;
    }

    Init(44100);
}

void AudioCoprocessor::Mute() {
    state.isMuted = true;
}
void AudioCoprocessor::Init(uint32_t sampleRate) {
    state.clksPerHostSample = 315000000 / (88 * sampleRate);
}

void AudioCoprocessor::generateAudioBuffer(int16_t* buffer, int sampleCount) {
    if (state.isEmulationPaused) {
        memset(buffer, 0, sampleCount * sizeof(int16_t));
        return;
    }

    for (int i = 0; i < sampleCount; i++) {
        int16_t sample = state.dacReg;
        sample -= 128;
        sample *= state.volume;
        sample *= state.isMuted ? 0 : 1;
        
        buffer[i] = sample;

        // Tick the audio CPU core timing
        state.irqCounter -= state.clksPerHostSample;
        if (state.irqCounter < 0) {
            if (state.resetting) {
                state.resetting = false;
                state.cpu->Reset();
            }
            state.irqCounter += state.irqRate;
            state.cycle_counter = 0;
            if (state.running) {
                state.cpu->IRQ();
                state.cpu->ClearIRQ();
                state.cpu->Run(state.cycles_per_sample, state.cycle_counter);
            }
        }
    }
}

void AudioCoprocessor::fill_audio(void *udata, uint8_t *stream, int len) {
    ACPState *st = (ACPState*) udata;
    if (!st || !stream) return;

    int sampleCount = len / sizeof(int16_t);
    int16_t *stream16 = (int16_t*) stream;

    // if (st->isEmulationPaused) {
    //     memset(stream, 0, len);
    //     return;
    // }

    for (int i = 0; i < sampleCount; i++) {
        int16_t sample = st->dacReg;
        sample -= 128;
        sample *= st->volume;
        sample *= st->isMuted ? 0 : 1;

        stream16[i] = sample;

        st->irqCounter -= st->clksPerHostSample;
        if (st->irqCounter < 0) {
            if (st->resetting) {
                st->resetting = false;
                st->cpu->Reset();
            }
            st->irqCounter += st->irqRate;
            st->cycle_counter = 0;
            if (st->running) {
                st->cpu->IRQ();
                st->cpu->ClearIRQ();
                st->cpu->Run(st->cycles_per_sample, st->cycle_counter);
            }
        }
    }
}

void AudioCoprocessor::ram_write(uint16_t address, uint8_t value) {
    state.ram[address & 0xFFF] = value;
}

uint8_t AudioCoprocessor::ram_read(uint16_t address) {
    return state.ram[address & 0xFFF];
}

void IRAM_ATTR AudioCoprocessor::register_write(uint16_t address, uint8_t value) {
    switch (address & 7) {
        case ACP_RESET:
            state.resetting = true;
            state.irqCounter = 255;
            break;
        case ACP_NMI:
            state.cpu->NMI();
            state.cpu->Run(state.cycles_per_sample, state.cycle_counter);
            break;
        case ACP_RATE:
            state.irqRate = (((value << 1) & 0xFE) | (value & 1));
            state.running = (value & 0x80) != 0;
            state.cycles_per_sample = state.irqRate * state.clkMult;
            state.samples_per_frame = 315000000 / (88 * 256 * 60);
            break;
        default:
            break;
    }
}

void AudioCoprocessor::dump_ram(const char* filename) {
    std::ofstream dumpfile(filename, std::ios::out | std::ios::binary);
    if (dumpfile.is_open()) {
        dumpfile.write((char*) state.ram, AUDIO_RAM_SIZE);
        dumpfile.close();
    }
}

uint16_t AudioCoprocessor::get_irq_cycle_count() {
    return state.last_irq_cycles;
}

} // namespace gametank