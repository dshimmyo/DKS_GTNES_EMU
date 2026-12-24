#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fstream>
#include <Arduino.h>
#include "gametank_audio_coprocessor.h"
#include <esp_timer.h>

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

    state.cpu = new mos6502(ACP_MemoryRead, ACP_MemoryWrite, ACP_CPUStopped, ACP_CPUSync);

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
    state.nmi_pending = false;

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

struct AcpProfSnap {
    unsigned long chunks;
    int sample_count;
    uint8_t rate;
    unsigned long long cps;
    unsigned long irqs;
    unsigned long long acp_cyc;
    unsigned long hit_cap;
    unsigned long waits;
    uint16_t last_irq;
    uint16_t pc;
    uint8_t op;
};

static AcpProfSnap s_acp_snap = {};
static volatile bool s_acp_snap_ready = false;

void AudioCoprocessor::printProfIfReady() {
    if (!s_acp_snap_ready) return;
    __sync_synchronize();
    AcpProfSnap s = s_acp_snap;
    s_acp_snap_ready = false;
    printf("[GT_ACP] chunks=%lu n=%d rate=%u cps=%llu irqs=%lu acp_cyc=%llu hit_cap=%lu waits=%lu last_irq=%u pc=%04X op=%02X\n",
           s.chunks, s.sample_count, s.rate, s.cps,
           s.irqs, s.acp_cyc, s.hit_cap, s.waits,
           s.last_irq, s.pc, s.op);
}

void AudioCoprocessor::generateAudioBuffer(int16_t* buffer, int sampleCount) {
    if (state.isEmulationPaused) {
        memset(buffer, 0, sampleCount * sizeof(int16_t));
        return;
    }

    static int64_t  acp_win_t0 = 0;
    static uint32_t acp_irqs = 0, acp_hit_cap = 0, acp_waits = 0, acp_chunks = 0;
    static uint64_t acp_cyc = 0;
    if (acp_win_t0 == 0) acp_win_t0 = esp_timer_get_time();
    ++acp_chunks;

    for (int i = 0; i < sampleCount; i++) {
        if (state.nmi_pending) {
            state.nmi_pending = false;
            state.cpu->NMI();
            state.cycle_counter = 0;
            state.cpu->Run(state.cycles_per_sample, state.cycle_counter);
        }

        int16_t sample = state.dacReg;
        sample -= 128;
        sample *= state.volume;
        sample *= state.isMuted ? 0 : 1;
        buffer[i] = sample;

        state.irqCounter -= state.clksPerHostSample;
        if (state.irqCounter < 0) {
            if (state.resetting) {
                state.resetting = false;
                state.cpu->Reset();
            }
            state.irqCounter += state.irqRate;
            state.cycle_counter = 0;
            if (state.running) {
                ++acp_irqs;
                state.cpu->IRQ();
                state.cpu->ClearIRQ();
                state.cpu->Run(state.cycles_per_sample, state.cycle_counter);
                acp_cyc += state.cycle_counter;
                if (state.cycle_counter >= state.cycles_per_sample) ++acp_hit_cap;
                if (state.cpu->waiting) ++acp_waits;
            }
        }
    }

    int64_t now = esp_timer_get_time();
    if (now - acp_win_t0 >= 1000000) {
        uint16_t pc = state.cpu->pc;
        s_acp_snap.chunks       = (unsigned long)acp_chunks;
        s_acp_snap.sample_count = sampleCount;
        s_acp_snap.rate         = state.irqRate;
        s_acp_snap.cps          = (unsigned long long)state.cycles_per_sample;
        s_acp_snap.irqs         = (unsigned long)acp_irqs;
        s_acp_snap.acp_cyc      = (unsigned long long)acp_cyc;
        s_acp_snap.hit_cap      = (unsigned long)acp_hit_cap;
        s_acp_snap.waits        = (unsigned long)acp_waits;
        s_acp_snap.last_irq     = state.last_irq_cycles;
        s_acp_snap.pc           = pc;
        s_acp_snap.op           = state.ram[pc & 0xFFF];
        __sync_synchronize();
        s_acp_snap_ready = true;

        acp_win_t0 = now;
        acp_irqs = acp_hit_cap = acp_waits = acp_chunks = 0;
        acp_cyc = 0;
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
            // state.cpu->NMI();
            // state.cpu->Run(state.cycles_per_sample, state.cycle_counter);
            state.nmi_pending = true;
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