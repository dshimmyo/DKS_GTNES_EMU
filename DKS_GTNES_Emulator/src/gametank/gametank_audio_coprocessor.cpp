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
    uint8_t dac;
    int vol;
    uint8_t mute;
    uint8_t run;
    uint8_t ill;
    uint8_t ill_op;
    uint8_t frz;
    uint8_t wait;
};

static AcpProfSnap s_acp_snap = {};
static volatile bool s_acp_snap_ready = false;

void AudioCoprocessor::printProfIfReady() {
    if (!s_acp_snap_ready) return;
    __sync_synchronize();
    AcpProfSnap s = s_acp_snap;
    s_acp_snap_ready = false;
    printf("[GT_ACP] chunks=%lu n=%d rate=%u cps=%llu irqs=%lu acp_cyc=%llu hit_cap=%lu waits=%lu last_irq=%u pc=%04X op=%02X dac=%u vol=%u m=%u run=%u ill=%u(%02X) f=%u w=%u\n",
           s.chunks, s.sample_count, s.rate, s.cps,
           s.irqs, s.acp_cyc, s.hit_cap, s.waits,
           s.last_irq, s.pc, s.op,
           s.dac, s.vol, s.mute, s.run, s.ill, s.ill_op, s.frz, s.wait);
}

static void acp_run_fast(ACPState& st, uint64_t max_cycles) {
    mos6502* cpu = st.cpu;
    if (!cpu || cpu->freeze || cpu->illegalOpcode || cpu->waiting || max_cycles == 0) return;

    uint8_t* const ram = st.ram;
    const uint64_t limit = max_cycles;
    uint64_t cyc = st.cycle_counter;

    uint16_t pc = cpu->pc;
    uint8_t a = cpu->A, x = cpu->X, y = cpu->Y, sp = cpu->sp, p = cpu->status;

    auto rd16_pc = [&]() -> uint16_t {
        uint16_t lo = ram[pc++ & 0xFFF];
        uint16_t hi = ram[pc++ & 0xFFF];
        return (uint16_t)(lo | (hi << 8));
    };
    auto wr = [&](uint16_t addr, uint8_t val) {
        ram[addr & 0xFFF] = val;
        if (addr & 0x8000) st.dacReg = val;
    };
    auto push = [&](uint8_t v) { ram[0x100 | sp] = v; --sp; };
    auto pop  = [&]() -> uint8_t { return ram[0x100 | (++sp)]; };

    auto set_nz = [&](uint8_t v) {
        p = (uint8_t)((p & ~0x82) | (v & 0x80) | (v == 0 ? 0x02 : 0));
    };
    auto do_cmp = [&](uint8_t reg, uint8_t m) {
        unsigned int t = (unsigned int)reg - m;
        p = (uint8_t)((p & ~0x83) | (t & 0x80) | ((t & 0xFF) == 0 ? 0x02 : 0) | (t < 0x100 ? 0x01 : 0));
    };
    auto do_bit = [&](uint8_t m) {
        p = (uint8_t)((p & ~0xC2) | (m & 0xC0) | ((m & a) == 0 ? 0x02 : 0));
    };
    auto do_adc = [&](uint8_t m) {
        uint32_t cin = p & 0x01;
        uint32_t t = (uint32_t)a + m + cin;
        if (p & 0x08) {
            ++cyc;
            if (((a & 0x0F) + (m & 0x0F) + cin) > 9) t += 6;
            uint8_t ov = (!((a ^ m) & 0x80) && ((a ^ t) & 0x80)) ? 0x40 : 0;
            uint8_t n  = (uint8_t)(t & 0x80);
            if (t > 0x99) { t += 96; p |= 0x01; } else { p &= (uint8_t)~0x01; }
            a = (uint8_t)t;
            p = (uint8_t)((p & ~0xC2) | n | ov | (a == 0 ? 0x02 : 0));
        } else {
            uint8_t ov = (!((a ^ m) & 0x80) && ((a ^ t) & 0x80)) ? 0x40 : 0;
            a = (uint8_t)t;
            p = (uint8_t)((p & ~0xC3) | (a & 0x80) | ov | (a == 0 ? 0x02 : 0) | (t > 0xFF ? 0x01 : 0));
        }
    };
    auto do_sbc = [&](uint8_t m) {
        uint32_t bor = (p & 0x01) ? 0 : 1;
        uint32_t t = (uint32_t)a - m - bor;
        uint8_t ov = (((a ^ t) & 0x80) && ((a ^ m) & 0x80)) ? 0x40 : 0;
        uint8_t n  = (uint8_t)(t & 0x80);
        uint8_t z  = ((t & 0xFF) == 0) ? 0x02 : 0;
        uint8_t c  = (t < 0x100) ? 0x01 : 0;
        if (p & 0x08) {
            ++cyc;
            if (((int)(a & 0x0F) - (int)bor) < (int)(m & 0x0F)) t -= 6;
            if (t > 0x99) t -= 0x60;
        }
        a = (uint8_t)t;
        p = (uint8_t)((p & ~0xC3) | n | ov | z | c);
    };
    auto do_asl = [&](uint8_t v) -> uint8_t {
        uint8_t c = (v >> 7);
        v <<= 1;
        p = (uint8_t)((p & ~0x83) | (v & 0x80) | (v == 0 ? 0x02 : 0) | c);
        return v;
    };
    auto do_lsr = [&](uint8_t v) -> uint8_t {
        uint8_t c = (v & 1);
        v >>= 1;
        p = (uint8_t)((p & ~0x83) | (v == 0 ? 0x02 : 0) | c);
        return v;
    };
    auto do_rol = [&](uint8_t v) -> uint8_t {
        uint16_t t = ((uint16_t)v << 1) | (p & 1);
        v = (uint8_t)t;
        p = (uint8_t)((p & ~0x83) | (v & 0x80) | (v == 0 ? 0x02 : 0) | (t >> 8));
        return v;
    };
    auto do_ror = [&](uint8_t v) -> uint8_t {
        uint8_t c = (v & 1);
        v = (uint8_t)((v >> 1) | ((p & 1) << 7));
        p = (uint8_t)((p & ~0x83) | (v & 0x80) | (v == 0 ? 0x02 : 0) | c);
        return v;
    };
    auto do_br = [&](bool take) {
        int8_t off = (int8_t)ram[pc++ & 0xFFF];
        cyc += 2;
        if (take) {
            uint16_t dst = (uint16_t)(pc + off);
            cyc += 1 + (((pc & 0xFF00) != (dst & 0xFF00)) ? 1 : 0);
            pc = dst;
        }
    };

    auto zp_a  = [&]() -> uint8_t  { return ram[pc++ & 0xFFF]; };
    auto zpx_a = [&]() -> uint8_t  { return (uint8_t)(ram[pc++ & 0xFFF] + x); };
    auto zpy_a = [&]() -> uint8_t  { return (uint8_t)(ram[pc++ & 0xFFF] + y); };
    auto inx_a = [&]() -> uint16_t { uint8_t z = zpx_a(); return (uint16_t)ram[z] | ((uint16_t)ram[(uint8_t)(z + 1)] << 8); };
    auto zpi_a = [&]() -> uint16_t { uint8_t z = zp_a();  return (uint16_t)ram[z] | ((uint16_t)ram[(uint8_t)(z + 1)] << 8); };
    auto iny_r = [&]() -> uint16_t { uint16_t b = zpi_a(); uint16_t r = (uint16_t)(b + y); if ((b & 0xFF00) != (r & 0xFF00)) ++cyc; return r; };
    auto iny_w = [&]() -> uint16_t { return (uint16_t)(zpi_a() + y); };
    auto abx_r = [&]() -> uint16_t { uint16_t b = rd16_pc(); uint16_t r = (uint16_t)(b + x); if ((b & 0xFF00) != (r & 0xFF00)) ++cyc; return r; };
    auto abx_w = [&]() -> uint16_t { return (uint16_t)(rd16_pc() + x); };
    auto aby_r = [&]() -> uint16_t { uint16_t b = rd16_pc(); uint16_t r = (uint16_t)(b + y); if ((b & 0xFF00) != (r & 0xFF00)) ++cyc; return r; };
    auto aby_w = [&]() -> uint16_t { return (uint16_t)(rd16_pc() + y); };

    while (cyc < limit) {
        uint16_t op_pc = pc;
        uint8_t op = ram[pc++ & 0xFFF];

        if ((op & 0x0F) == 0x07) { // RMB0..7 / SMB0..7
            uint8_t z = zp_a();
            uint8_t bit = (uint8_t)(1u << ((op >> 4) & 7));
            if (op & 0x80) ram[z] |= bit; else ram[z] &= (uint8_t)~bit;
            cyc += 5;
            continue;
        }
        if ((op & 0x0F) == 0x0F) { // BBR0..7 / BBS0..7
            uint8_t z = zp_a();
            int8_t off = (int8_t)ram[pc++ & 0xFFF];
            uint8_t bit = (uint8_t)(1u << ((op >> 4) & 7));
            bool set = (ram[z] & bit) != 0;
            bool take = (op & 0x80) ? set : !set;
            cyc += 5;
            if (take) {
                uint16_t dst = (uint16_t)(pc + off);
                cyc += 1 + (((pc & 0xFF00) != (dst & 0xFF00)) ? 1 : 0);
                pc = dst;
            }
            continue;
        }

        switch (op) {
            case 0x00: ++pc; push((uint8_t)(pc >> 8)); push((uint8_t)pc); push(p | 0x10); p |= 0x04; pc = (uint16_t)ram[0xFFE] | ((uint16_t)ram[0xFFF] << 8); cyc += 7; break;
            case 0x01: a |= ram[inx_a() & 0xFFF]; set_nz(a); cyc += 6; break;
            case 0x04: { uint8_t z = zp_a(); uint8_t m = ram[z]; p = (uint8_t)((p & ~0x02) | ((m & a) == 0 ? 0x02 : 0)); ram[z] = m | a; cyc += 5; break; }
            case 0x05: a |= ram[zp_a()]; set_nz(a); cyc += 3; break;
            case 0x06: { uint8_t z = zp_a(); ram[z] = do_asl(ram[z]); cyc += 5; break; }
            case 0x08: push(p | 0x10); cyc += 3; break;
            case 0x09: a |= ram[pc++ & 0xFFF]; set_nz(a); cyc += 2; break;
            case 0x0A: a = do_asl(a); cyc += 2; break;
            case 0x0C: { uint16_t ad = rd16_pc(); uint8_t m = ram[ad & 0xFFF]; p = (uint8_t)((p & ~0x02) | ((m & a) == 0 ? 0x02 : 0)); wr(ad, m | a); cyc += 6; break; }
            case 0x0D: a |= ram[rd16_pc() & 0xFFF]; set_nz(a); cyc += 4; break;
            case 0x0E: { uint16_t ad = rd16_pc(); wr(ad, do_asl(ram[ad & 0xFFF])); cyc += 6; break; }

            case 0x10: do_br(!(p & 0x80)); break;
            case 0x11: a |= ram[iny_r() & 0xFFF]; set_nz(a); cyc += 5; break;
            case 0x12: a |= ram[zpi_a() & 0xFFF]; set_nz(a); cyc += 5; break;
            case 0x14: { uint8_t z = zp_a(); uint8_t m = ram[z]; p = (uint8_t)((p & ~0x02) | ((m & a) == 0 ? 0x02 : 0)); ram[z] = m & (uint8_t)~a; cyc += 5; break; }
            case 0x15: a |= ram[zpx_a()]; set_nz(a); cyc += 4; break;
            case 0x16: { uint8_t z = zpx_a(); ram[z] = do_asl(ram[z]); cyc += 6; break; }
            case 0x18: p &= (uint8_t)~0x01; cyc += 2; break;
            case 0x19: a |= ram[aby_r() & 0xFFF]; set_nz(a); cyc += 4; break;
            case 0x1A: ++a; set_nz(a); cyc += 2; break;
            case 0x1C: { uint16_t ad = rd16_pc(); uint8_t m = ram[ad & 0xFFF]; p = (uint8_t)((p & ~0x02) | ((m & a) == 0 ? 0x02 : 0)); wr(ad, m & (uint8_t)~a); cyc += 6; break; }
            case 0x1D: a |= ram[abx_r() & 0xFFF]; set_nz(a); cyc += 4; break;
            case 0x1E: { uint16_t ad = abx_r(); wr(ad, do_asl(ram[ad & 0xFFF])); cyc += 6; break; }

            case 0x20: { uint16_t dst = rd16_pc(); uint16_t ret = (uint16_t)(pc - 1); push((uint8_t)(ret >> 8)); push((uint8_t)ret); pc = dst; cyc += 6; break; }
            case 0x21: a &= ram[inx_a() & 0xFFF]; set_nz(a); cyc += 6; break;
            case 0x24: do_bit(ram[zp_a()]); cyc += 3; break;
            case 0x25: a &= ram[zp_a()]; set_nz(a); cyc += 3; break;
            case 0x26: { uint8_t z = zp_a(); ram[z] = do_rol(ram[z]); cyc += 5; break; }
            case 0x28: p = pop() | 0x20; cyc += 4; break;
            case 0x29: a &= ram[pc++ & 0xFFF]; set_nz(a); cyc += 2; break;
            case 0x2A: a = do_rol(a); cyc += 2; break;
            case 0x2C: do_bit(ram[rd16_pc() & 0xFFF]); cyc += 4; break;
            case 0x2D: a &= ram[rd16_pc() & 0xFFF]; set_nz(a); cyc += 4; break;
            case 0x2E: { uint16_t ad = rd16_pc(); wr(ad, do_rol(ram[ad & 0xFFF])); cyc += 6; break; }

            case 0x30: do_br((p & 0x80) != 0); break;
            case 0x31: a &= ram[iny_r() & 0xFFF]; set_nz(a); cyc += 5; break;
            case 0x32: a &= ram[zpi_a() & 0xFFF]; set_nz(a); cyc += 5; break;
            case 0x34: do_bit(ram[zpx_a()]); cyc += 4; break;
            case 0x35: a &= ram[zpx_a()]; set_nz(a); cyc += 4; break;
            case 0x36: { uint8_t z = zpx_a(); ram[z] = do_rol(ram[z]); cyc += 6; break; }
            case 0x38: p |= 0x01; cyc += 2; break;
            case 0x39: a &= ram[aby_r() & 0xFFF]; set_nz(a); cyc += 4; break;
            case 0x3A: --a; set_nz(a); cyc += 2; break;
            case 0x3C: do_bit(ram[abx_r() & 0xFFF]); cyc += 4; break;
            case 0x3D: a &= ram[abx_r() & 0xFFF]; set_nz(a); cyc += 4; break;
            case 0x3E: { uint16_t ad = abx_r(); wr(ad, do_rol(ram[ad & 0xFFF])); cyc += 6; break; }

            case 0x40: {
                st.last_irq_cycles = (uint16_t)cyc;
                p = pop() | 0x20;
                uint8_t lo = pop();
                uint8_t hi = pop();
                pc = (uint16_t)(lo | (hi << 8));
                cyc += 6;
                break;
            }
            case 0x41: a ^= ram[inx_a() & 0xFFF]; set_nz(a); cyc += 6; break;
            case 0x45: a ^= ram[zp_a()]; set_nz(a); cyc += 3; break;
            case 0x46: { uint8_t z = zp_a(); ram[z] = do_lsr(ram[z]); cyc += 5; break; }
            case 0x48: push(a); cyc += 3; break;
            case 0x49: a ^= ram[pc++ & 0xFFF]; set_nz(a); cyc += 2; break;
            case 0x4A: a = do_lsr(a); cyc += 2; break;
            case 0x4C: {
                uint16_t dst = rd16_pc();
                cyc += 3;
                pc = dst;
                break;
            }
            case 0x4D: a ^= ram[rd16_pc() & 0xFFF]; set_nz(a); cyc += 4; break;
            case 0x4E: { uint16_t ad = rd16_pc(); wr(ad, do_lsr(ram[ad & 0xFFF])); cyc += 6; break; }

            case 0x50: do_br(!(p & 0x40)); break;
            case 0x51: a ^= ram[iny_r() & 0xFFF]; set_nz(a); cyc += 5; break;
            case 0x52: a ^= ram[zpi_a() & 0xFFF]; set_nz(a); cyc += 5; break;
            case 0x55: a ^= ram[zpx_a()]; set_nz(a); cyc += 4; break;
            case 0x56: { uint8_t z = zpx_a(); ram[z] = do_lsr(ram[z]); cyc += 6; break; }
            case 0x58: p &= (uint8_t)~0x04; cyc += 2; break;
            case 0x59: a ^= ram[aby_r() & 0xFFF]; set_nz(a); cyc += 4; break;
            case 0x5A: push(y); cyc += 3; break;
            case 0x5D: a ^= ram[abx_r() & 0xFFF]; set_nz(a); cyc += 4; break;
            case 0x5E: { uint16_t ad = abx_r(); wr(ad, do_lsr(ram[ad & 0xFFF])); cyc += 6; break; }

            case 0x60: { uint8_t lo = pop(); uint8_t hi = pop(); pc = (uint16_t)((lo | (hi << 8)) + 1); cyc += 6; break; }
            case 0x61: do_adc(ram[inx_a() & 0xFFF]); cyc += 6; break;
            case 0x64: ram[zp_a()] = 0; cyc += 3; break;
            case 0x65: do_adc(ram[zp_a()]); cyc += 3; break;
            case 0x66: { uint8_t z = zp_a(); ram[z] = do_ror(ram[z]); cyc += 5; break; }
            case 0x68: a = pop(); set_nz(a); cyc += 4; break;
            case 0x69: do_adc(ram[pc++ & 0xFFF]); cyc += 2; break;
            case 0x6A: a = do_ror(a); cyc += 2; break;
            case 0x6C: { uint16_t ptr = rd16_pc(); pc = (uint16_t)ram[ptr & 0xFFF] | ((uint16_t)ram[(ptr + 1) & 0xFFF] << 8); cyc += 5; break; }
            case 0x6D: do_adc(ram[rd16_pc() & 0xFFF]); cyc += 4; break;
            case 0x6E: { uint16_t ad = rd16_pc(); wr(ad, do_ror(ram[ad & 0xFFF])); cyc += 6; break; }

            case 0x70: do_br((p & 0x40) != 0); break;
            case 0x71: do_adc(ram[iny_r() & 0xFFF]); cyc += 6; break;
            case 0x72: do_adc(ram[zpi_a() & 0xFFF]); cyc += 6; break;
            case 0x74: ram[zpx_a()] = 0; cyc += 4; break;
            case 0x75: do_adc(ram[zpx_a()]); cyc += 4; break;
            case 0x76: { uint8_t z = zpx_a(); ram[z] = do_ror(ram[z]); cyc += 6; break; }
            case 0x78: p |= 0x04; cyc += 2; break;
            case 0x79: do_adc(ram[aby_r() & 0xFFF]); cyc += 4; break;
            case 0x7A: y = pop(); set_nz(y); cyc += 4; break;
            case 0x7C: { uint16_t ptr = (uint16_t)(rd16_pc() + x); pc = (uint16_t)ram[ptr & 0xFFF] | ((uint16_t)ram[(ptr + 1) & 0xFFF] << 8); cyc += 6; break; }
            case 0x7D: do_adc(ram[abx_r() & 0xFFF]); cyc += 4; break;
            case 0x7E: { uint16_t ad = abx_r(); wr(ad, do_ror(ram[ad & 0xFFF])); cyc += 6; break; }

            case 0x80: {
                int8_t off = (int8_t)ram[pc++ & 0xFFF];
                if ((uint8_t)off == 0xFE) {
                    pc = op_pc;
                    cyc = limit;
                    break;
                }
                uint16_t dst = (uint16_t)(pc + off);
                cyc += 3 + (((pc & 0xFF00) != (dst & 0xFF00)) ? 1 : 0);
                pc = dst;
                break;
            }
            case 0x81: wr(inx_a(), a); cyc += 6; break;
            case 0x84: ram[zp_a()] = y; cyc += 3; break;
            case 0x85: ram[zp_a()] = a; cyc += 3; break;
            case 0x86: ram[zp_a()] = x; cyc += 3; break;
            case 0x88: --y; set_nz(y); cyc += 2; break;
            case 0x89: {
                uint8_t m = ram[pc++ & 0xFFF];
                p = (uint8_t)((p & ~0x02) | ((m & a) == 0 ? 0x02 : 0));
                cyc += 2;
                break;
            }
            case 0x8A: a = x; set_nz(a); cyc += 2; break;
            case 0x8C: wr(rd16_pc(), y); cyc += 4; break;
            case 0x8D: wr(rd16_pc(), a); cyc += 4; break;
            case 0x8E: wr(rd16_pc(), x); cyc += 4; break;

            case 0x90: do_br(!(p & 0x01)); break;
            case 0x91: wr(iny_w(), a); cyc += 6; break;
            case 0x92: wr(zpi_a(), a); cyc += 5; break;
            case 0x94: ram[zpx_a()] = y; cyc += 4; break;
            case 0x95: ram[zpx_a()] = a; cyc += 4; break;
            case 0x96: ram[zpy_a()] = x; cyc += 4; break;
            case 0x98: a = y; set_nz(a); cyc += 2; break;
            case 0x99: wr(aby_w(), a); cyc += 5; break;
            case 0x9A: sp = x; cyc += 2; break;
            case 0x9C: wr(rd16_pc(), 0); cyc += 4; break;
            case 0x9D: wr(abx_w(), a); cyc += 5; break;
            case 0x9E: wr(abx_w(), 0); cyc += 5; break;

            case 0xA0: y = ram[pc++ & 0xFFF]; set_nz(y); cyc += 2; break;
            case 0xA1: a = ram[inx_a() & 0xFFF]; set_nz(a); cyc += 6; break;
            case 0xA2: x = ram[pc++ & 0xFFF]; set_nz(x); cyc += 2; break;
            case 0xA4: y = ram[zp_a()]; set_nz(y); cyc += 3; break;
            case 0xA5: a = ram[zp_a()]; set_nz(a); cyc += 3; break;
            case 0xA6: x = ram[zp_a()]; set_nz(x); cyc += 3; break;
            case 0xA8: y = a; set_nz(y); cyc += 2; break;
            case 0xA9: a = ram[pc++ & 0xFFF]; set_nz(a); cyc += 2; break;
            case 0xAA: x = a; set_nz(x); cyc += 2; break;
            case 0xAC: y = ram[rd16_pc() & 0xFFF]; set_nz(y); cyc += 4; break;
            case 0xAD: a = ram[rd16_pc() & 0xFFF]; set_nz(a); cyc += 4; break;
            case 0xAE: x = ram[rd16_pc() & 0xFFF]; set_nz(x); cyc += 4; break;

            case 0xB0: do_br((p & 0x01) != 0); break;
            case 0xB1: a = ram[iny_r() & 0xFFF]; set_nz(a); cyc += 5; break;
            case 0xB2: a = ram[zpi_a() & 0xFFF]; set_nz(a); cyc += 5; break;
            case 0xB4: y = ram[zpx_a()]; set_nz(y); cyc += 4; break;
            case 0xB5: a = ram[zpx_a()]; set_nz(a); cyc += 4; break;
            case 0xB6: x = ram[zpy_a()]; set_nz(x); cyc += 4; break;
            case 0xB8: p &= (uint8_t)~0x40; cyc += 2; break;
            case 0xB9: a = ram[aby_r() & 0xFFF]; set_nz(a); cyc += 4; break;
            case 0xBA: x = sp; set_nz(x); cyc += 2; break;
            case 0xBC: y = ram[abx_r() & 0xFFF]; set_nz(y); cyc += 4; break;
            case 0xBD: a = ram[abx_r() & 0xFFF]; set_nz(a); cyc += 4; break;
            case 0xBE: x = ram[aby_r() & 0xFFF]; set_nz(x); cyc += 4; break;

            case 0xC0: do_cmp(y, ram[pc++ & 0xFFF]); cyc += 2; break;
            case 0xC1: do_cmp(a, ram[inx_a() & 0xFFF]); cyc += 6; break;
            case 0xC4: do_cmp(y, ram[zp_a()]); cyc += 3; break;
            case 0xC5: do_cmp(a, ram[zp_a()]); cyc += 3; break;
            case 0xC6: { uint8_t z = zp_a(); uint8_t v = (uint8_t)(ram[z] - 1); ram[z] = v; set_nz(v); cyc += 5; break; }
            case 0xC8: ++y; set_nz(y); cyc += 2; break;
            case 0xC9: do_cmp(a, ram[pc++ & 0xFFF]); cyc += 2; break;
            case 0xCA: --x; set_nz(x); cyc += 2; break;
            case 0xCB: cpu->waiting = true; cyc = limit; break; // WAI
            case 0xCC: do_cmp(y, ram[rd16_pc() & 0xFFF]); cyc += 4; break;
            case 0xCD: do_cmp(a, ram[rd16_pc() & 0xFFF]); cyc += 4; break;
            case 0xCE: { uint16_t ad = rd16_pc(); uint8_t v = (uint8_t)(ram[ad & 0xFFF] - 1); wr(ad, v); set_nz(v); cyc += 6; break; }

            case 0xD0: do_br(!(p & 0x02)); break;
            case 0xD1: do_cmp(a, ram[iny_r() & 0xFFF]); cyc += 5; break;
            case 0xD2: do_cmp(a, ram[zpi_a() & 0xFFF]); cyc += 5; break;
            case 0xD5: do_cmp(a, ram[zpx_a()]); cyc += 4; break;
            case 0xD6: { uint8_t z = zpx_a(); uint8_t v = (uint8_t)(ram[z] - 1); ram[z] = v; set_nz(v); cyc += 6; break; }
            case 0xD8: p &= (uint8_t)~0x08; cyc += 2; break;
            case 0xD9: do_cmp(a, ram[aby_r() & 0xFFF]); cyc += 4; break;
            case 0xDA: push(x); cyc += 3; break;
            case 0xDB: cpu->illegalOpcode = true; cpu->illegalOpcodeSrc = op; goto done; // STP
            case 0xDD: do_cmp(a, ram[abx_r() & 0xFFF]); cyc += 4; break;
            case 0xDE: { uint16_t ad = abx_r(); uint8_t v = (uint8_t)(ram[ad & 0xFFF] - 1); wr(ad, v); set_nz(v); cyc += 7; break; }

            case 0xE0: do_cmp(x, ram[pc++ & 0xFFF]); cyc += 2; break;
            case 0xE1: do_sbc(ram[inx_a() & 0xFFF]); cyc += 6; break;
            case 0xE4: do_cmp(x, ram[zp_a()]); cyc += 3; break;
            case 0xE5: do_sbc(ram[zp_a()]); cyc += 3; break;
            case 0xE6: { uint8_t z = zp_a(); uint8_t v = (uint8_t)(ram[z] + 1); ram[z] = v; set_nz(v); cyc += 5; break; }
            case 0xE8: ++x; set_nz(x); cyc += 2; break;
            case 0xE9: do_sbc(ram[pc++ & 0xFFF]); cyc += 2; break;
            case 0xEA: cyc += 2; break;
            case 0xEC: do_cmp(x, ram[rd16_pc() & 0xFFF]); cyc += 4; break;
            case 0xED: do_sbc(ram[rd16_pc() & 0xFFF]); cyc += 4; break;
            case 0xEE: { uint16_t ad = rd16_pc(); uint8_t v = (uint8_t)(ram[ad & 0xFFF] + 1); wr(ad, v); set_nz(v); cyc += 6; break; }

            case 0xF0: do_br((p & 0x02) != 0); break;
            case 0xF1: do_sbc(ram[iny_r() & 0xFFF]); cyc += 6; break;
            case 0xF2: do_sbc(ram[zpi_a() & 0xFFF]); cyc += 6; break;
            case 0xF5: do_sbc(ram[zpx_a()]); cyc += 4; break;
            case 0xF6: { uint8_t z = zpx_a(); uint8_t v = (uint8_t)(ram[z] + 1); ram[z] = v; set_nz(v); cyc += 6; break; }
            case 0xF8: p |= 0x08; cyc += 2; break;
            case 0xF9: do_sbc(ram[aby_r() & 0xFFF]); cyc += 4; break;
            case 0xFA: x = pop(); set_nz(x); cyc += 4; break;
            case 0xFD: do_sbc(ram[abx_r() & 0xFFF]); cyc += 4; break;
            case 0xFE: { uint16_t ad = abx_r(); uint8_t v = (uint8_t)(ram[ad & 0xFFF] + 1); wr(ad, v); set_nz(v); cyc += 7; break; }

            default:
                cpu->illegalOpcode = true;
                cpu->illegalOpcodeSrc = op;
                goto done;
        }
    }
done:
    cpu->A = a; cpu->X = x; cpu->Y = y; cpu->sp = sp; cpu->pc = pc; cpu->status = p;
    st.cycle_counter = cyc;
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
            //state.cpu->Run(state.cycles_per_sample, state.cycle_counter);
            acp_run_fast(state, state.cycles_per_sample);
        }

        int16_t sample = state.dacReg;
        sample -= 128;
        sample *= state.volume;
        sample *= state.isMuted ? 0 : 1;
        buffer[i] = sample;

        state.irqCounter -= state.clksPerHostSample;
        while (state.irqCounter < 0) {
            if (state.resetting) {
                state.resetting = false;
                state.cpu->Reset();
            }
            if (state.irqRate == 0) {
                state.irqCounter = 0;
                break;
            }
            state.irqCounter += state.irqRate;
            state.cycle_counter = 0;
            if (state.running) {
                ++acp_irqs;
                state.cpu->IRQ();
                state.cpu->ClearIRQ();
                //acp_run_fast(state, state.cycles_per_sample);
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
        s_acp_snap.dac    = state.dacReg;
        s_acp_snap.vol    = state.volume;
        s_acp_snap.mute   = state.isMuted ? 1 : 0;
        s_acp_snap.run    = state.running ? 1 : 0;
        s_acp_snap.ill    = state.cpu->illegalOpcode ? 1 : 0;
        s_acp_snap.ill_op = state.cpu->illegalOpcodeSrc;
        s_acp_snap.frz    = state.cpu->freeze ? 1 : 0;
        s_acp_snap.wait   = state.cpu->waiting ? 1 : 0;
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