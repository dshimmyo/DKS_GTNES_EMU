#include "gametank_mos6502.h"

// If IRAM_ATTR causes compile errors, comment this out.
#define GT_IRAM

#ifdef GT_IRAM
  #include <esp_attr.h>
  #define GT_HOT IRAM_ATTR
#else
  #define GT_HOT
#endif

namespace gametank {

// ---------------------------------------------------------------------------
// CONSTRUCTOR / FAST-PAGE SETUP
// ---------------------------------------------------------------------------

mos6502::mos6502(BusRead r, BusWrite w, CPUEvent stp, BusRead sync,
                 const FastRAMConfig* cfg)
{
    Read = r; Write = w; Stopped = stp; Sync = sync;
    irq_timer = 0;
    irq_gate = NULL;
    irq_line = false;

    // Default: no fast paths (everything goes through Read/Write).
    for (int i = 0; i < 256; i++) {
        fast_read_page[i]  = NULL;
        fast_write_page[i] = NULL;
    }

    if (cfg == NULL) {
        Reset();
        return;
    }

    // ---- main-CPU style RAM mapping ----
    if (cfg->ram_main) {
        for (int i = 0x00; i < 0x20; i++) {
            fast_read_page[i]  = cfg->ram_main + i * 256;
            fast_write_page[i] = cfg->ram_main + i * 256;
        }
    }
    if (cfg->ram_audio) {
        for (int i = 0; i < 16; i++) {
            fast_read_page[0x30 + i]  = cfg->ram_audio + i * 256;
            fast_write_page[0x30 + i] = cfg->ram_audio + i * 256;
        }
    }

    // ---- ACP / fully-mirrored RAM ----
    // Writes to pages 0x80-0xFF still go through Write() because the
    // ACP's write handler intercepts address & 0x8000 to update the DAC.
    if (cfg->ram_mirror && cfg->mirror_size > 0) {
        uint16_t mask = cfg->mirror_size - 1;   // mirror_size must be pow2
        for (int i = 0; i < 256; i++) {
            uint16_t off = ((uint16_t)(i * 256)) & mask;
            fast_read_page[i] = cfg->ram_mirror + off;
            if (i < 0x80) {
                fast_write_page[i] = cfg->ram_mirror + off;
            }
            // pages 0x80-0xFF: fast_write_page stays NULL
        }
    }

    Reset();
}

// ---------------------------------------------------------------------------
// STACK
// ---------------------------------------------------------------------------
// Page 1 is always RAM. Use the fast page table; fall back to Write if not
// configured (unusual, but keeps us safe).

inline void mos6502::StackPush(uint8_t byte)
{
    uint8_t* p = fast_write_page[0x01];
    if (p) p[sp] = byte;
    else   Write(0x0100 + sp, byte);
    sp--;
}

inline uint8_t mos6502::StackPop()
{
    sp++;
    uint8_t* p = fast_read_page[0x01];
    if (p) return p[sp];
    return Read(0x0100 + sp);
}

inline uint8_t mos6502::fast_read(uint16_t addr) {
    uint8_t* p = fast_read_page[addr >> 8];
    return p ? p[addr & 0xFF] : Read(addr);
}

inline void mos6502::fast_write(uint16_t addr, uint8_t v) {
    uint8_t* p = fast_write_page[addr >> 8];
    if (p) { p[addr & 0xFF] = v; }
    else { Write(addr, v); }
}

// ---------------------------------------------------------------------------
// RESET / IRQ / NMI
// ---------------------------------------------------------------------------

void mos6502::Reset()
{
    A = 0x00; Y = 0x00; X = 0x00;
    pc = (Read(rstVectorH) << 8) + Read(rstVectorL);
    sp = 0xFD;
    status = CONSTANT;
    illegalOpcode = false;
    waiting = false;
}

void mos6502::IRQ()
{
    irq_line = true;
    waiting = false;
    if (!(status & INTERRUPT)) {
        uint8_t old = status;
        status &= ~BREAK;
        StackPush((pc >> 8) & 0xFF);
        StackPush(pc & 0xFF);
        StackPush(status);
        status |= INTERRUPT;
        pc = (Read(irqVectorH) << 8) + Read(irqVectorL);
        (void)old;
    }
}

void mos6502::ScheduleIRQ(uint32_t cycles, bool* gate)
{
    irq_timer = cycles;
    irq_gate  = gate;
    if (cycles == 0) {
        if (irq_gate == NULL || *irq_gate) IRQ();
    }
}

void mos6502::ClearIRQ()
{
    irq_line = false;
    irq_timer = 0;
}

void mos6502::NMI()
{
    waiting = false;
    status &= ~BREAK;
    StackPush((pc >> 8) & 0xFF);
    StackPush(pc & 0xFF);
    StackPush(status);
    status |= INTERRUPT;
    pc = (Read(nmiVectorH) << 8) + Read(nmiVectorL);
}

void mos6502::Freeze() { freeze = true; }

// ---------------------------------------------------------------------------
// MAIN RUN LOOP
// ---------------------------------------------------------------------------
//
// Architecture notes:
//   * A, X, Y, sp, pc are locals; flushed back at loop exit.
//   * Status flags are locals; packed only when needed (PHP/PLP/RTI/BRK/IRQ).
//   * No per-instruction function call. All 256 opcodes in one switch.
//   * Memory access is a single pointer-deref for pages covered by the
//     fast page table; callback otherwise.

#define RD(addr) fast_read(addr)
#define WR(addr, v) fast_write((addr), (v))

// Pack current flags into a status byte (used by PHP, BRK, IRQ push).
#define PACK_STATUS() ( \
    (uint8_t)((fN ? NEGATIVE : 0) | (fV ? OVERFLOW : 0) | CONSTANT | \
              (fD ? DECIMAL : 0) | (fI ? INTERRUPT : 0) | \
              (fZ ? ZERO : 0) | (fC ? CARRY : 0)) )

// Unpack a status byte into flags.
#define UNPACK_STATUS(s) do { \
    fN = ((s) & NEGATIVE)  ? 1 : 0; \
    fV = ((s) & OVERFLOW)  ? 1 : 0; \
    fD = ((s) & DECIMAL)   ? 1 : 0; \
    fI = ((s) & INTERRUPT) ? 1 : 0; \
    fZ = ((s) & ZERO)      ? 1 : 0; \
    fC = ((s) & CARRY)     ? 1 : 0; \
} while (0)

// NZ shortcut used by many ops
#define SET_NZ(v) do { \
    fN = ((v) & 0x80) ? 1 : 0; \
    fZ = ((uint8_t)(v) == 0) ? 1 : 0; \
} while (0)
// ---------------------------------------------------------------------------
// Helper: page comparison used by BBR/BBS macros.
// Kept as a private static inline to match original semantics.
// ---------------------------------------------------------------------------
static inline bool addressesSamePage(uint16_t a, uint16_t b)
{
    return ((a & 0xFF00) == (b & 0xFF00));
}

void GT_HOT mos6502::Run(int32_t cyclesRemaining, uint64_t& cycleCount,
                         CycleMethod cycleMethod)
{
    if (freeze) return;

    // ---- local copies of CPU state ----
    uint8_t  A  = this->A;
    uint8_t  X  = this->X;
    uint8_t  Y  = this->Y;
    uint8_t  sp = this->sp;
    uint16_t pc = this->pc;
    uint8_t  st = this->status;

    // split flags — 1 or 0 each, stored in registers
    uint8_t fN = (st & NEGATIVE)  ? 1 : 0;
    uint8_t fV = (st & OVERFLOW)  ? 1 : 0;
    uint8_t fD = (st & DECIMAL)   ? 1 : 0;
    uint8_t fI = (st & INTERRUPT) ? 1 : 0;
    uint8_t fZ = (st & ZERO)      ? 1 : 0;
    uint8_t fC = (st & CARRY)     ? 1 : 0;

    // ---- local cycle accumulator for the current instruction ----
    uint8_t  elapsed = 0;
    uint8_t  opcode  = 0;
    uint16_t addr    = 0;
    uint16_t base    = 0;
    uint8_t  m       = 0;
    unsigned tmp     = 0;

    while ((cyclesRemaining > 0) && !illegalOpcode)
    {
        // ---- wait / IRQ handling (matches original) ----
        if (waiting) {
            if (irq_line) {
                waiting = false;
                // do IRQ inline (needs packed status)
                if (!fI) {
                    this->A = A; this->X = X; this->Y = Y; this->sp = sp;
                    this->pc = pc; this->status = PACK_STATUS();
                    IRQ();
                    A = this->A; X = this->X; Y = this->Y; sp = this->sp;
                    pc = this->pc;
                    st = this->status;
                    UNPACK_STATUS(st);
                }
            } else if (irq_timer > 0) {
                if ((uint32_t)cyclesRemaining >= irq_timer) {
                    cycleCount      += irq_timer;
                    cyclesRemaining -= irq_timer;
                    irq_timer        = 0;
                    if (irq_gate == NULL || *irq_gate) {
                        // do IRQ inline
                        this->A = A; this->X = X; this->Y = Y; this->sp = sp;
                        this->pc = pc; this->status = PACK_STATUS();
                        IRQ();
                        A = this->A; X = this->X; Y = this->Y; sp = this->sp;
                        pc = this->pc;
                        st = this->status;
                        UNPACK_STATUS(st);
                    }
                } else {
                    irq_timer       -= cyclesRemaining;
                    cycleCount      += cyclesRemaining;
                    cyclesRemaining  = 0;
                    break;
                }
            } else {
                break;
            }
        } else if (irq_line) {
            // deferred IRQ
            this->A = A; this->X = X; this->Y = Y; this->sp = sp;
            this->pc = pc; this->status = PACK_STATUS();
            IRQ();
            A = this->A; X = this->X; Y = this->Y; sp = this->sp;
            pc = this->pc;
            st = this->status;
            UNPACK_STATUS(st);
        }

        // ---- fetch ----
        opcode = (Sync != NULL) ? Sync(pc++) : RD(pc++);
        if (freeze) {
            --pc;
            cyclesRemaining = 0;
            break;
        }

        elapsed = 0;

        // ---- execute ----
        switch (opcode)
        {
        // =========================================================
        //  LOAD/STORE  (the hottest opcodes — written out first)
        // =========================================================

        case 0xA9: // LDA #imm
            A = RD(pc++); SET_NZ(A); elapsed = 2; break;

        case 0xA5: // LDA zp
            addr = RD(pc++); A = RD(addr); SET_NZ(A); elapsed = 3; break;

        case 0xB5: // LDA zp,X
            addr = (uint8_t)(RD(pc++) + X); A = RD(addr); SET_NZ(A); elapsed = 4; break;

        case 0xAD: // LDA abs
            base = RD(pc++); base |= RD(pc++) << 8;
            A = RD(base); SET_NZ(A); elapsed = 4; break;

        case 0xBD: // LDA abs,X
            base = RD(pc++); base |= RD(pc++) << 8;
            addr = base + X;
            A = RD(addr); SET_NZ(A); elapsed = 4 + ((addr ^ base) >> 8 & 1); break;

        case 0xB9: // LDA abs,Y
            base = RD(pc++); base |= RD(pc++) << 8;
            addr = base + Y;
            A = RD(addr); SET_NZ(A); elapsed = 4 + ((addr ^ base) >> 8 & 1); break;

        case 0xA1: // LDA (zp,X)
            m = (uint8_t)(RD(pc++) + X);
            addr = RD(m) | (RD((uint8_t)(m + 1)) << 8);
            A = RD(addr); SET_NZ(A); elapsed = 6; break;

        case 0xB1: // LDA (zp),Y
            m = RD(pc++);
            base = RD(m) | (RD((uint8_t)(m + 1)) << 8);
            addr = base + Y;
            A = RD(addr); SET_NZ(A); elapsed = 5 + ((addr ^ base) >> 8 & 1); break;

        case 0xB2: // LDA (zp)
            m = RD(pc++);
            addr = RD(m) | (RD((uint8_t)(m + 1)) << 8);
            A = RD(addr); SET_NZ(A); elapsed = 5; break;

        case 0xA2: // LDX #imm
            X = RD(pc++); SET_NZ(X); elapsed = 2; break;
        case 0xA6: // LDX zp
            addr = RD(pc++); X = RD(addr); SET_NZ(X); elapsed = 3; break;
        case 0xB6: // LDX zp,Y
            addr = (uint8_t)(RD(pc++) + Y); X = RD(addr); SET_NZ(X); elapsed = 4; break;
        case 0xAE: // LDX abs
            base = RD(pc++); base |= RD(pc++) << 8;
            X = RD(base); SET_NZ(X); elapsed = 4; break;
        case 0xBE: // LDX abs,Y
            base = RD(pc++); base |= RD(pc++) << 8;
            addr = base + Y;
            X = RD(addr); SET_NZ(X); elapsed = 4 + ((addr ^ base) >> 8 & 1); break;

        case 0xA0: // LDY #imm
            Y = RD(pc++); SET_NZ(Y); elapsed = 2; break;
        case 0xA4: // LDY zp
            addr = RD(pc++); Y = RD(addr); SET_NZ(Y); elapsed = 3; break;
        case 0xB4: // LDY zp,X
            addr = (uint8_t)(RD(pc++) + X); Y = RD(addr); SET_NZ(Y); elapsed = 4; break;
        case 0xAC: // LDY abs
            base = RD(pc++); base |= RD(pc++) << 8;
            Y = RD(base); SET_NZ(Y); elapsed = 4; break;
        case 0xBC: // LDY abs,X
            base = RD(pc++); base |= RD(pc++) << 8;
            addr = base + X;
            Y = RD(addr); SET_NZ(Y); elapsed = 4 + ((addr ^ base) >> 8 & 1); break;

        case 0x85: // STA zp
            addr = RD(pc++); WR(addr, A); elapsed = 3; break;
        case 0x95: // STA zp,X
            addr = (uint8_t)(RD(pc++) + X); WR(addr, A); elapsed = 4; break;
        case 0x8D: // STA abs
            base = RD(pc++); base |= RD(pc++) << 8; WR(base, A); elapsed = 4; break;
        case 0x9D: // STA abs,X
            base = RD(pc++); base |= RD(pc++) << 8;
            WR(base + X, A); elapsed = 5; break;
        case 0x99: // STA abs,Y
            base = RD(pc++); base |= RD(pc++) << 8;
            WR(base + Y, A); elapsed = 5; break;
        case 0x81: // STA (zp,X)
            m = (uint8_t)(RD(pc++) + X);
            addr = RD(m) | (RD((uint8_t)(m + 1)) << 8);
            WR(addr, A); elapsed = 6; break;
        case 0x91: // STA (zp),Y
            m = RD(pc++);
            base = RD(m) | (RD((uint8_t)(m + 1)) << 8);
            WR(base + Y, A); elapsed = 6; break;
        case 0x92: // STA (zp)
            m = RD(pc++);
            addr = RD(m) | (RD((uint8_t)(m + 1)) << 8);
            WR(addr, A); elapsed = 5; break;

        case 0x86: // STX zp
            addr = RD(pc++); WR(addr, X); elapsed = 3; break;
        case 0x96: // STX zp,Y
            addr = (uint8_t)(RD(pc++) + Y); WR(addr, X); elapsed = 4; break;
        case 0x8E: // STX abs
            base = RD(pc++); base |= RD(pc++) << 8; WR(base, X); elapsed = 4; break;

        case 0x84: // STY zp
            addr = RD(pc++); WR(addr, Y); elapsed = 3; break;
        case 0x94: // STY zp,X
            addr = (uint8_t)(RD(pc++) + X); WR(addr, Y); elapsed = 4; break;
        case 0x8C: // STY abs
            base = RD(pc++); base |= RD(pc++) << 8; WR(base, Y); elapsed = 4; break;

        case 0x64: // STZ zp
            addr = RD(pc++); WR(addr, 0); elapsed = 3; break;
        case 0x74: // STZ zp,X
            addr = (uint8_t)(RD(pc++) + X); WR(addr, 0); elapsed = 4; break;
        case 0x9C: // STZ abs
            base = RD(pc++); base |= RD(pc++) << 8; WR(base, 0); elapsed = 4; break;
        case 0x9E: // STZ abs,X
            base = RD(pc++); base |= RD(pc++) << 8;
            WR(base + X, 0); elapsed = 5; break;

        // =========================================================
        //  TRANSFERS
        // =========================================================
        case 0xAA: X = A; SET_NZ(X); elapsed = 2; break; // TAX
        case 0xA8: Y = A; SET_NZ(Y); elapsed = 2; break; // TAY
        case 0x8A: A = X; SET_NZ(A); elapsed = 2; break; // TXA
        case 0x98: A = Y; SET_NZ(A); elapsed = 2; break; // TYA
        case 0xBA: X = sp; SET_NZ(X); elapsed = 2; break; // TSX
        case 0x9A: sp = X; elapsed = 2; break;            // TXS

        // =========================================================
        //  STACK
        // =========================================================
        case 0x48: { // PHA
            uint8_t* p = fast_write_page[0x01];
            if (p) p[sp] = A; else Write(0x0100 + sp, A);
            sp--; elapsed = 3; break;
        }
        case 0x08: { // PHP
            uint8_t sv = PACK_STATUS() | BREAK;
            uint8_t* p = fast_write_page[0x01];
            if (p) p[sp] = sv; else Write(0x0100 + sp, sv);
            sp--; elapsed = 3; break;
        }
        case 0xDA: { // PHX
            uint8_t* p = fast_write_page[0x01];
            if (p) p[sp] = X; else Write(0x0100 + sp, X);
            sp--; elapsed = 3; break;
        }
        case 0x5A: { // PHY
            uint8_t* p = fast_write_page[0x01];
            if (p) p[sp] = Y; else Write(0x0100 + sp, Y);
            sp--; elapsed = 3; break;
        }
        case 0x68: { // PLA
            sp++;
            uint8_t* p = fast_read_page[0x01];
            A = p ? p[sp] : Read(0x0100 + sp);
            SET_NZ(A); elapsed = 4; break;
        }
        case 0x28: { // PLP
            sp++;
            uint8_t* p = fast_read_page[0x01];
            st = p ? p[sp] : Read(0x0100 + sp);
            UNPACK_STATUS(st);
            // force CONSTANT; flag as such (fD, fI etc. read from stack)
            elapsed = 4; break;
        }
        case 0xFA: { // PLX
            sp++;
            uint8_t* p = fast_read_page[0x01];
            X = p ? p[sp] : Read(0x0100 + sp);
            SET_NZ(X); elapsed = 4; break;
        }
        case 0x7A: { // PLY
            sp++;
            uint8_t* p = fast_read_page[0x01];
            Y = p ? p[sp] : Read(0x0100 + sp);
            SET_NZ(Y); elapsed = 4; break;
        }

        // =========================================================
        //  JUMPS / BRANCHES
        // =========================================================
        case 0x4C: // JMP abs
            base = RD(pc++); base |= RD(pc++) << 8;
            pc = base; elapsed = 3; break;

        case 0x6C: { // JMP (abs)
            base = RD(pc++); base |= RD(pc++) << 8;
            uint8_t lo = RD(base);
            // W65C02 has the "correct" indirect jump (no page-wrap bug)
            uint8_t hi = RD(base + 1);
            pc = lo | (hi << 8); elapsed = 5; break;
        }

        case 0x7C: { // JMP (abs,X)
            base = RD(pc++); base |= RD(pc++) << 8;
            base += X;
            uint8_t lo = RD(base);
            uint8_t hi = RD(base + 1);
            pc = lo | (hi << 8); elapsed = 6; break;
        }

        case 0x20: // JSR
            base = RD(pc++); base |= RD(pc++) << 8;
            pc--;
            {
                uint8_t* p = fast_write_page[0x01];
                uint8_t hi = (pc >> 8) & 0xFF, lo = pc & 0xFF;
                if (p) { p[sp] = hi; sp--; p[sp] = lo; sp--; }
                else   { Write(0x0100 + sp, hi); sp--; Write(0x0100 + sp, lo); sp--; }
            }
            pc = base; elapsed = 6; break;

        case 0x60: { // RTS
            sp++;
            uint8_t* p = fast_read_page[0x01];
            uint8_t lo = p ? p[sp] : Read(0x0100 + sp);
            sp++;
            uint8_t hi = p ? p[sp] : Read(0x0100 + sp);
            pc = ((hi << 8) | lo) + 1;
            elapsed = 6; break;
        }

        case 0x40: { // RTI
            sp++;
            uint8_t* p = fast_read_page[0x01];
            st = p ? p[sp] : Read(0x0100 + sp);
            UNPACK_STATUS(st);
            sp++;
            uint8_t lo = p ? p[sp] : Read(0x0100 + sp);
            sp++;
            uint8_t hi = p ? p[sp] : Read(0x0100 + sp);
            pc = (hi << 8) | lo;
            elapsed = 6; break;
        }

        case 0x00: { // BRK
            pc++;
            uint8_t* p = fast_write_page[0x01];
            uint8_t sv = PACK_STATUS() | BREAK;
            if (p) { p[sp] = (pc >> 8) & 0xFF; sp--; p[sp] = pc & 0xFF; sp--; p[sp] = sv; sp--; }
            else   { Write(0x0100 + sp, (pc >> 8) & 0xFF); sp--; Write(0x0100 + sp, pc & 0xFF); sp--; Write(0x0100 + sp, sv); sp--; }
            fI = 1;
            pc = (Read(irqVectorH) << 8) + Read(irqVectorL);
            elapsed = 7; break;
        }

        // Relative branches — factor common logic with macros
#define BRANCH(cond) do { \
    int8_t off = (int8_t)RD(pc++); \
    elapsed = 2; \
    if (cond) { \
        uint16_t oldpc = pc; \
        pc += off; \
        elapsed = 3 + (((oldpc ^ pc) & 0x0100) ? 1 : 0); \
    } \
} while (0)

        case 0x90: BRANCH(!fC); break;  // BCC
        case 0xB0: BRANCH( fC); break;  // BCS
        case 0xF0: BRANCH( fZ); break;  // BEQ
        case 0xD0: BRANCH(!fZ); break;  // BNE
        case 0x30: BRANCH( fN); break;  // BMI
        case 0x10: BRANCH(!fN); break;  // BPL
        case 0x50: BRANCH(!fV); break;  // BVC
        case 0x70: BRANCH( fV); break;  // BVS
        case 0x80: { // BRA
            int8_t off = (int8_t)RD(pc++);
            uint16_t oldpc = pc;
            pc += off;
            elapsed = 3 + (((oldpc ^ pc) & 0x0100) ? 1 : 0);
            break;
        }
#undef BRANCH

        // =========================================================
        //  LOGIC (AND/ORA/EOR)
        // =========================================================
        case 0x29: A &= RD(pc++); SET_NZ(A); elapsed = 2; break; // AND #
        case 0x25: addr = RD(pc++); A &= RD(addr); SET_NZ(A); elapsed = 3; break;
        case 0x35: addr = (uint8_t)(RD(pc++) + X); A &= RD(addr); SET_NZ(A); elapsed = 4; break;
        case 0x2D: base = RD(pc++); base |= RD(pc++) << 8; A &= RD(base); SET_NZ(A); elapsed = 4; break;
        case 0x3D: base = RD(pc++); base |= RD(pc++) << 8; addr = base + X; A &= RD(addr); SET_NZ(A); elapsed = 4 + ((addr ^ base) >> 8 & 1); break;
        case 0x39: base = RD(pc++); base |= RD(pc++) << 8; addr = base + Y; A &= RD(addr); SET_NZ(A); elapsed = 4 + ((addr ^ base) >> 8 & 1); break;
        case 0x21: m = (uint8_t)(RD(pc++) + X); addr = RD(m) | (RD((uint8_t)(m+1)) << 8); A &= RD(addr); SET_NZ(A); elapsed = 6; break;
        case 0x31: m = RD(pc++); base = RD(m) | (RD((uint8_t)(m+1)) << 8); addr = base + Y; A &= RD(addr); SET_NZ(A); elapsed = 5 + ((addr ^ base) >> 8 & 1); break;
        case 0x32: m = RD(pc++); addr = RD(m) | (RD((uint8_t)(m+1)) << 8); A &= RD(addr); SET_NZ(A); elapsed = 5; break;

        case 0x09: A |= RD(pc++); SET_NZ(A); elapsed = 2; break; // ORA #
        case 0x05: addr = RD(pc++); A |= RD(addr); SET_NZ(A); elapsed = 3; break;
        case 0x15: addr = (uint8_t)(RD(pc++) + X); A |= RD(addr); SET_NZ(A); elapsed = 4; break;
        case 0x0D: base = RD(pc++); base |= RD(pc++) << 8; A |= RD(base); SET_NZ(A); elapsed = 4; break;
        case 0x1D: base = RD(pc++); base |= RD(pc++) << 8; addr = base + X; A |= RD(addr); SET_NZ(A); elapsed = 4 + ((addr ^ base) >> 8 & 1); break;
        case 0x19: base = RD(pc++); base |= RD(pc++) << 8; addr = base + Y; A |= RD(addr); SET_NZ(A); elapsed = 4 + ((addr ^ base) >> 8 & 1); break;
        case 0x01: m = (uint8_t)(RD(pc++) + X); addr = RD(m) | (RD((uint8_t)(m+1)) << 8); A |= RD(addr); SET_NZ(A); elapsed = 6; break;
        case 0x11: m = RD(pc++); base = RD(m) | (RD((uint8_t)(m+1)) << 8); addr = base + Y; A |= RD(addr); SET_NZ(A); elapsed = 5 + ((addr ^ base) >> 8 & 1); break;
        case 0x12: m = RD(pc++); addr = RD(m) | (RD((uint8_t)(m+1)) << 8); A |= RD(addr); SET_NZ(A); elapsed = 5; break;

        case 0x49: A ^= RD(pc++); SET_NZ(A); elapsed = 2; break; // EOR #
        case 0x45: addr = RD(pc++); A ^= RD(addr); SET_NZ(A); elapsed = 3; break;
        case 0x55: addr = (uint8_t)(RD(pc++) + X); A ^= RD(addr); SET_NZ(A); elapsed = 4; break;
        case 0x4D: base = RD(pc++); base |= RD(pc++) << 8; A ^= RD(base); SET_NZ(A); elapsed = 4; break;
        case 0x5D: base = RD(pc++); base |= RD(pc++) << 8; addr = base + X; A ^= RD(addr); SET_NZ(A); elapsed = 4 + ((addr ^ base) >> 8 & 1); break;
        case 0x59: base = RD(pc++); base |= RD(pc++) << 8; addr = base + Y; A ^= RD(addr); SET_NZ(A); elapsed = 4 + ((addr ^ base) >> 8 & 1); break;
        case 0x41: m = (uint8_t)(RD(pc++) + X); addr = RD(m) | (RD((uint8_t)(m+1)) << 8); A ^= RD(addr); SET_NZ(A); elapsed = 6; break;
        case 0x51: m = RD(pc++); base = RD(m) | (RD((uint8_t)(m+1)) << 8); addr = base + Y; A ^= RD(addr); SET_NZ(A); elapsed = 5 + ((addr ^ base) >> 8 & 1); break;
        case 0x52: m = RD(pc++); addr = RD(m) | (RD((uint8_t)(m+1)) << 8); A ^= RD(addr); SET_NZ(A); elapsed = 5; break;

        // =========================================================
        //  ARITHMETIC (ADC / SBC)  — decimal included
        // =========================================================
#define DO_ADC(m) do { \
    if (fD) { \
        elapsed += 1; \
        unsigned lo = (A & 0x0F) + ((m) & 0x0F) + fC; \
        if (lo > 9) lo += 6; \
        unsigned hi = (A >> 4) + ((m) >> 4) + (lo > 0x0F ? 1 : 0); \
        fZ = (((hi << 4) | (lo & 0x0F)) & 0xFF) == 0; \
        fN = (hi & 0x08) != 0; \
        fV = (((A ^ (hi << 4)) & 0x80) && !((A ^ (m)) & 0x80)); \
        if (hi > 9) hi += 6; \
        fC = hi > 0x0F; \
        A = (uint8_t)(((hi << 4) | (lo & 0x0F)) & 0xFF); \
    } else { \
        unsigned s = A + (m) + fC; \
        fV = (~(A ^ (m)) & (A ^ s) & 0x80) ? 1 : 0; \
        fC = (s > 0xFF) ? 1 : 0; \
        A = (uint8_t)s; \
        SET_NZ(A); \
    } \
} while (0)

        case 0x69: m = RD(pc++); DO_ADC(m); elapsed += 2; break;
        case 0x65: addr = RD(pc++); m = RD(addr); DO_ADC(m); elapsed += 3; break;
        case 0x75: addr = (uint8_t)(RD(pc++) + X); m = RD(addr); DO_ADC(m); elapsed += 4; break;
        case 0x6D: base = RD(pc++); base |= RD(pc++) << 8; m = RD(base); DO_ADC(m); elapsed += 4; break;
        case 0x7D: base = RD(pc++); base |= RD(pc++) << 8; addr = base + X; m = RD(addr); DO_ADC(m); elapsed += 4 + ((addr ^ base) >> 8 & 1); break;
        case 0x79: base = RD(pc++); base |= RD(pc++) << 8; addr = base + Y; m = RD(addr); DO_ADC(m); elapsed += 4 + ((addr ^ base) >> 8 & 1); break;
        case 0x61: m = (uint8_t)(RD(pc++) + X); addr = RD(m) | (RD((uint8_t)(m+1)) << 8); m = RD(addr); DO_ADC(m); elapsed += 6; break;
        case 0x71: m = RD(pc++); base = RD(m) | (RD((uint8_t)(m+1)) << 8); addr = base + Y; m = RD(addr); DO_ADC(m); elapsed += 5 + ((addr ^ base) >> 8 & 1); break;
        case 0x72: m = RD(pc++); addr = RD(m) | (RD((uint8_t)(m+1)) << 8); m = RD(addr); DO_ADC(m); elapsed += 5; break;
#undef DO_ADC

#define DO_SBC(m) do { \
    unsigned s = A - (m) - (fC ? 0 : 1); \
    fV = ((A ^ s) & 0x80) && ((A ^ (m)) & 0x80); \
    fC = ((int)s >= 0) ? 1 : 0; \
    if (fD) { \
        elapsed += 1; \
        int lo = (A & 0x0F) - ((m) & 0x0F) - (fC ? 0 : 1); \
        if (lo < 0) lo -= 6; \
        int hi = (A >> 4) - ((m) >> 4) - (lo < 0 ? 1 : 0); \
        if (hi < 0) hi -= 6; \
        A = (uint8_t)(((hi << 4) | (lo & 0x0F)) & 0xFF); \
    } else { \
        A = (uint8_t)s; \
    } \
    SET_NZ(A); \
} while (0)

        case 0xE9: m = RD(pc++); DO_SBC(m); elapsed += 2; break;
        case 0xE5: addr = RD(pc++); m = RD(addr); DO_SBC(m); elapsed += 3; break;
        case 0xF5: addr = (uint8_t)(RD(pc++) + X); m = RD(addr); DO_SBC(m); elapsed += 4; break;
        case 0xED: base = RD(pc++); base |= RD(pc++) << 8; m = RD(base); DO_SBC(m); elapsed += 4; break;
        case 0xFD: base = RD(pc++); base |= RD(pc++) << 8; addr = base + X; m = RD(addr); DO_SBC(m); elapsed += 4 + ((addr ^ base) >> 8 & 1); break;
        case 0xF9: base = RD(pc++); base |= RD(pc++) << 8; addr = base + Y; m = RD(addr); DO_SBC(m); elapsed += 4 + ((addr ^ base) >> 8 & 1); break;
        case 0xE1: m = (uint8_t)(RD(pc++) + X); addr = RD(m) | (RD((uint8_t)(m+1)) << 8); m = RD(addr); DO_SBC(m); elapsed += 6; break;
        case 0xF1: m = RD(pc++); base = RD(m) | (RD((uint8_t)(m+1)) << 8); addr = base + Y; m = RD(addr); DO_SBC(m); elapsed += 5 + ((addr ^ base) >> 8 & 1); break;
        case 0xF2: m = RD(pc++); addr = RD(m) | (RD((uint8_t)(m+1)) << 8); m = RD(addr); DO_SBC(m); elapsed += 5; break;
#undef DO_SBC

        // =========================================================
        //  COMPARE
        // =========================================================
#define DO_CMP(reg, m) do { \
    unsigned r = (reg) - (m); \
    fC = (r < 0x100) ? 1 : 0; \
    fZ = ((r & 0xFF) == 0) ? 1 : 0; \
    fN = (r & 0x80) ? 1 : 0; \
} while (0)

        case 0xC9: m = RD(pc++); DO_CMP(A, m); elapsed = 2; break;
        case 0xC5: addr = RD(pc++); m = RD(addr); DO_CMP(A, m); elapsed = 3; break;
        case 0xD5: addr = (uint8_t)(RD(pc++) + X); m = RD(addr); DO_CMP(A, m); elapsed = 4; break;
        case 0xCD: base = RD(pc++); base |= RD(pc++) << 8; m = RD(base); DO_CMP(A, m); elapsed = 4; break;
        case 0xDD: base = RD(pc++); base |= RD(pc++) << 8; addr = base + X; m = RD(addr); DO_CMP(A, m); elapsed = 4 + ((addr ^ base) >> 8 & 1); break;
        case 0xD9: base = RD(pc++); base |= RD(pc++) << 8; addr = base + Y; m = RD(addr); DO_CMP(A, m); elapsed = 4 + ((addr ^ base) >> 8 & 1); break;
        case 0xC1: m = (uint8_t)(RD(pc++) + X); addr = RD(m) | (RD((uint8_t)(m+1)) << 8); m = RD(addr); DO_CMP(A, m); elapsed = 6; break;
        case 0xD1: m = RD(pc++); base = RD(m) | (RD((uint8_t)(m+1)) << 8); addr = base + Y; m = RD(addr); DO_CMP(A, m); elapsed = 5 + ((addr ^ base) >> 8 & 1); break;
        case 0xD2: m = RD(pc++); addr = RD(m) | (RD((uint8_t)(m+1)) << 8); m = RD(addr); DO_CMP(A, m); elapsed = 5; break;

        case 0xE0: m = RD(pc++); DO_CMP(X, m); elapsed = 2; break;
        case 0xE4: addr = RD(pc++); m = RD(addr); DO_CMP(X, m); elapsed = 3; break;
        case 0xEC: base = RD(pc++); base |= RD(pc++) << 8; m = RD(base); DO_CMP(X, m); elapsed = 4; break;

        case 0xC0: m = RD(pc++); DO_CMP(Y, m); elapsed = 2; break;
        case 0xC4: addr = RD(pc++); m = RD(addr); DO_CMP(Y, m); elapsed = 3; break;
        case 0xCC: base = RD(pc++); base |= RD(pc++) << 8; m = RD(base); DO_CMP(Y, m); elapsed = 4; break;
#undef DO_CMP

        // =========================================================
        //  INC / DEC
        // =========================================================
        case 0xE6: addr = RD(pc++); m = RD(addr) + 1; WR(addr, m); SET_NZ(m); elapsed = 5; break;
        case 0xF6: addr = (uint8_t)(RD(pc++) + X); m = RD(addr) + 1; WR(addr, m); SET_NZ(m); elapsed = 6; break;
        case 0xEE: base = RD(pc++); base |= RD(pc++) << 8; m = RD(base) + 1; WR(base, m); SET_NZ(m); elapsed = 6; break;
        case 0xFE: base = RD(pc++); base |= RD(pc++) << 8; addr = base + X; m = RD(addr) + 1; WR(addr, m); SET_NZ(m); elapsed = 7; break;
        case 0x1A: A++; SET_NZ(A); elapsed = 2; break; // INC A
        case 0xE8: X++; SET_NZ(X); elapsed = 2; break;
        case 0xC8: Y++; SET_NZ(Y); elapsed = 2; break;

        case 0xC6: addr = RD(pc++); m = RD(addr) - 1; WR(addr, m); SET_NZ(m); elapsed = 5; break;
        case 0xD6: addr = (uint8_t)(RD(pc++) + X); m = RD(addr) - 1; WR(addr, m); SET_NZ(m); elapsed = 6; break;
        case 0xCE: base = RD(pc++); base |= RD(pc++) << 8; m = RD(base) - 1; WR(base, m); SET_NZ(m); elapsed = 6; break;
        case 0xDE: base = RD(pc++); base |= RD(pc++) << 8; addr = base + X; m = RD(addr) - 1; WR(addr, m); SET_NZ(m); elapsed = 7; break;
        case 0x3A: A--; SET_NZ(A); elapsed = 2; break; // DEC A
        case 0xCA: X--; SET_NZ(X); elapsed = 2; break;
        case 0x88: Y--; SET_NZ(Y); elapsed = 2; break;

        // =========================================================
        //  SHIFTS / ROTATES
        // =========================================================
#define DO_ASL(v) do { \
    fC = ((v) & 0x80) ? 1 : 0; \
    (v) = (uint8_t)((v) << 1); \
    SET_NZ(v); \
} while (0)
#define DO_LSR(v) do { \
    fC = (v) & 1; \
    (v) = (uint8_t)((v) >> 1); \
    SET_NZ(v); \
} while (0)
#define DO_ROL(v) do { \
    unsigned r = ((unsigned)(v) << 1) | fC; \
    fC = (r > 0xFF) ? 1 : 0; \
    (v) = (uint8_t)r; \
    SET_NZ(v); \
} while (0)
#define DO_ROR(v) do { \
    unsigned r = ((unsigned)(v) | (fC << 8)); \
    fC = r & 1; \
    (v) = (uint8_t)(r >> 1); \
    SET_NZ(v); \
} while (0)

        case 0x0A: DO_ASL(A); elapsed = 2; break;
        case 0x06: addr = RD(pc++); m = RD(addr); DO_ASL(m); WR(addr, m); elapsed = 5; break;
        case 0x16: addr = (uint8_t)(RD(pc++) + X); m = RD(addr); DO_ASL(m); WR(addr, m); elapsed = 6; break;
        case 0x0E: base = RD(pc++); base |= RD(pc++) << 8; m = RD(base); DO_ASL(m); WR(base, m); elapsed = 6; break;
        case 0x1E: base = RD(pc++); base |= RD(pc++) << 8; addr = base + X; m = RD(addr); DO_ASL(m); WR(addr, m); elapsed = 6; break;

        case 0x4A: DO_LSR(A); elapsed = 2; break;
        case 0x46: addr = RD(pc++); m = RD(addr); DO_LSR(m); WR(addr, m); elapsed = 5; break;
        case 0x56: addr = (uint8_t)(RD(pc++) + X); m = RD(addr); DO_LSR(m); WR(addr, m); elapsed = 6; break;
        case 0x4E: base = RD(pc++); base |= RD(pc++) << 8; m = RD(base); DO_LSR(m); WR(base, m); elapsed = 6; break;
        case 0x5E: base = RD(pc++); base |= RD(pc++) << 8; addr = base + X; m = RD(addr); DO_LSR(m); WR(addr, m); elapsed = 6; break;

        case 0x2A: DO_ROL(A); elapsed = 2; break;
        case 0x26: addr = RD(pc++); m = RD(addr); DO_ROL(m); WR(addr, m); elapsed = 5; break;
        case 0x36: addr = (uint8_t)(RD(pc++) + X); m = RD(addr); DO_ROL(m); WR(addr, m); elapsed = 6; break;
        case 0x2E: base = RD(pc++); base |= RD(pc++) << 8; m = RD(base); DO_ROL(m); WR(base, m); elapsed = 6; break;
        case 0x3E: base = RD(pc++); base |= RD(pc++) << 8; addr = base + X; m = RD(addr); DO_ROL(m); WR(addr, m); elapsed = 6; break;

        case 0x6A: DO_ROR(A); elapsed = 2; break;
        case 0x66: addr = RD(pc++); m = RD(addr); DO_ROR(m); WR(addr, m); elapsed = 5; break;
        case 0x76: addr = (uint8_t)(RD(pc++) + X); m = RD(addr); DO_ROR(m); WR(addr, m); elapsed = 6; break;
        case 0x6E: base = RD(pc++); base |= RD(pc++) << 8; m = RD(base); DO_ROR(m); WR(base, m); elapsed = 6; break;
        case 0x7E: base = RD(pc++); base |= RD(pc++) << 8; addr = base + X; m = RD(addr); DO_ROR(m); WR(addr, m); elapsed = 6; break;

#undef DO_ASL
#undef DO_LSR
#undef DO_ROL
#undef DO_ROR

        // =========================================================
        //  FLAG OPS
        // =========================================================
        case 0x18: fC = 0; elapsed = 2; break; // CLC
        case 0x38: fC = 1; elapsed = 2; break; // SEC
        case 0x58: fI = 0; elapsed = 2; break; // CLI
        case 0x78: fI = 1; elapsed = 2; break; // SEI
        case 0xB8: fV = 0; elapsed = 2; break; // CLV
        case 0xD8: fD = 0; elapsed = 2; break; // CLD
        case 0xF8: fD = 1; elapsed = 2; break; // SED

        case 0x24: // BIT zp
        case 0x2C: // BIT abs
        case 0x34: // BIT zp,X
        case 0x3C: // BIT abs,X
        case 0x89: // BIT #imm (W65C02)
        {
            // Resolve operand + cycles per mode
            uint8_t cyclesBase = 0;
            if (opcode == 0x24) { addr = RD(pc++); cyclesBase = 3; }
            else if (opcode == 0x2C) { base = RD(pc++); base |= RD(pc++) << 8; addr = base; cyclesBase = 4; }
            else if (opcode == 0x34) { addr = (uint8_t)(RD(pc++) + X); cyclesBase = 4; }
            else if (opcode == 0x3C) { base = RD(pc++); base |= RD(pc++) << 8; addr = base + X; cyclesBase = 4; }
            else { addr = pc++; cyclesBase = 2; } // 0x89
            m = RD(addr);
            uint8_t res = m & A;
            fZ = (res == 0) ? 1 : 0;
#ifdef W65C02_BITIMM_CORRECT
            if (opcode != 0x89) {
                fN = (m & 0x80) ? 1 : 0;
                fV = (m & 0x40) ? 1 : 0;
            }
#else
            // bug-compatible with original (sets N/V even for #imm)
            fN = (m & 0x80) ? 1 : 0;
            fV = (m & 0x40) ? 1 : 0;
#endif
            elapsed = cyclesBase; break;
        }

        // =========================================================
        //  WAI / STP / NOP
        // =========================================================
        case 0xEA: elapsed = 2; break; // NOP
        case 0xCB: waiting = true; elapsed = 3; break; // WAI
        case 0xDB: // STP
            illegalOpcode = true; Stopped(); elapsed = 3; break;

        // =========================================================
        //  TSB / TRB (65C02)
        // =========================================================
        case 0x04: { // TSB zp
            addr = RD(pc++); m = RD(addr);
            fZ = ((m & A) == 0) ? 1 : 0;
            m |= A; WR(addr, m); elapsed = 5; break;
        }
        case 0x0C: { // TSB abs
            base = RD(pc++); base |= RD(pc++) << 8;
            m = RD(base);
            fZ = ((m & A) == 0) ? 1 : 0;
            m |= A; WR(base, m); elapsed = 6; break;
        }
        case 0x14: { // TRB zp
            addr = RD(pc++); m = RD(addr);
            fZ = ((m & A) == 0) ? 1 : 0;
            m &= ~A; WR(addr, m); elapsed = 5; break;
        }
        case 0x1C: { // TRB abs
            base = RD(pc++); base |= RD(pc++) << 8;
            m = RD(base);
            fZ = ((m & A) == 0) ? 1 : 0;
            m &= ~A; WR(base, m); elapsed = 6; break;
        }

        // =========================================================
        //  RMB / SMB (65C02)
        // =========================================================
#define DO_RMB(mask) do { \
    addr = RD(pc++); m = RD(addr); m &= (uint8_t)~(mask); WR(addr, m); elapsed = 5; \
} while (0)
#define DO_SMB(mask) do { \
    addr = RD(pc++); m = RD(addr); m |= (mask); WR(addr, m); elapsed = 5; \
} while (0)
        case 0x07: DO_RMB(0x01); break;
        case 0x17: DO_RMB(0x02); break;
        case 0x27: DO_RMB(0x04); break;
        case 0x37: DO_RMB(0x08); break;
        case 0x47: DO_RMB(0x10); break;
        case 0x57: DO_RMB(0x20); break;
        case 0x67: DO_RMB(0x40); break;
        case 0x77: DO_RMB(0x80); break;
        case 0x87: DO_SMB(0x01); break;
        case 0x97: DO_SMB(0x02); break;
        case 0xA7: DO_SMB(0x04); break;
        case 0xB7: DO_SMB(0x08); break;
        case 0xC7: DO_SMB(0x10); break;
        case 0xD7: DO_SMB(0x20); break;
        case 0xE7: DO_SMB(0x40); break;
        case 0xF7: DO_SMB(0x80); break;
#undef DO_RMB
#undef DO_SMB

        // =========================================================
        //  BBR / BBS (65C02)
        // =========================================================
        // Notes: matches ORIGINAL code behavior, including its
        // page-cross cycle bug (cycles added on *non*-cross).
        // To fix, change `if (!addressesSamePage)` → `if (addressesSamePage)`.



#define DO_BBR(mask) do { \
    addr = RD(pc++); \
    m = RD(addr); \
    int8_t off = (int8_t)RD(pc++); \
    elapsed = 5; \
    if ((m & (mask)) == 0) { \
        uint16_t oldpc = pc; \
        pc += off; \
        elapsed += 1; \
        if (addressesSamePage(oldpc, pc)) elapsed += 1; /* original bug */ \
    } \
} while (0)
#define DO_BBS(mask) do { \
    addr = RD(pc++); \
    m = RD(addr); \
    int8_t off = (int8_t)RD(pc++); \
    elapsed = 5; \
    if ((m & (mask)) != 0) { \
        uint16_t oldpc = pc; \
        pc += off; \
        elapsed += 1; \
        if (addressesSamePage(oldpc, pc)) elapsed += 1; /* original bug */ \
    } \
} while (0)
        case 0x0F: DO_BBR(0x01); break;
        case 0x1F: DO_BBR(0x02); break;
        case 0x2F: DO_BBR(0x04); break;
        case 0x3F: DO_BBR(0x08); break;
        case 0x4F: DO_BBR(0x10); break;
        case 0x5F: DO_BBR(0x20); break;
        case 0x6F: DO_BBR(0x40); break;
        case 0x7F: DO_BBR(0x80); break;
        case 0x8F: DO_BBS(0x01); break;
        case 0x9F: DO_BBS(0x02); break;
        case 0xAF: DO_BBS(0x04); break;
        case 0xBF: DO_BBS(0x08); break;
        case 0xCF: DO_BBS(0x10); break;
        case 0xDF: DO_BBS(0x20); break;
        case 0xEF: DO_BBS(0x40); break;
        case 0xFF: DO_BBS(0x80); break;
#undef DO_BBR
#undef DO_BBS

        // =========================================================
        //  ILLEGAL / UNKNOWN
        // =========================================================
        default:
            illegalOpcode = true;
            illegalOpcodeSrc = opcode;
            elapsed = 2;
            break;
        }

        // ---- cycle bookkeeping ----
        cycleCount      += elapsed;
        cyclesRemaining -= (cycleMethod == CYCLE_COUNT) ? elapsed : 1;

        if (irq_timer > 0) {
            if (irq_timer < elapsed) {
                irq_timer = 0;
            } else {
                irq_timer -= elapsed;
            }
            if (irq_timer == 0) {
                if (irq_gate == NULL || *irq_gate) {
                    // deferred IRQ; needs a return trip through the loop
                    // to sync locals. Easiest: set irq_line and let the top
                    // of the loop handle it next iteration.
                    irq_line = true;
                }
            }
        }
    }

    // ---- flush locals back to members ----
    this->A  = A;
    this->X  = X;
    this->Y  = Y;
    this->sp = sp;
    this->pc = pc;
    this->status = PACK_STATUS();
}

#undef RD
#undef WR
#undef PACK_STATUS
#undef UNPACK_STATUS
#undef SET_NZ


}