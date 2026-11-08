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

    for (int i = 0; i < 256; i++) {
        fast_read_page[i]  = NULL;
        fast_write_page[i] = NULL;
    }

    if (cfg == NULL) {
        Reset();
        return;
    }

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
    if (cfg->ram_mirror && cfg->mirror_size > 0) {
        uint16_t mask = cfg->mirror_size - 1;
        for (int i = 0; i < 256; i++) {
            uint16_t off = ((uint16_t)(i * 256)) & mask;
            fast_read_page[i] = cfg->ram_mirror + off;
            if (i < 0x80) {
                fast_write_page[i] = cfg->ram_mirror + off;
            }
        }
    }

    Reset();
}

// ---------------------------------------------------------------------------
// STACK
// ---------------------------------------------------------------------------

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
        status &= ~BREAK;
        StackPush((pc >> 8) & 0xFF);
        StackPush(pc & 0xFF);
        StackPush(status);
        status |= INTERRUPT;
        pc = (Read(irqVectorH) << 8) + Read(irqVectorL);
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
// HELPER: addressesSamePage (used by BBR/BBS, preserves original bug)
// ---------------------------------------------------------------------------
static inline bool addressesSamePage(uint16_t a, uint16_t b)
{
    return ((a & 0xFF00) == (b & 0xFF00));
}

// ---------------------------------------------------------------------------
// MAIN RUN LOOP — computed-goto dispatch
// ---------------------------------------------------------------------------
//
// Design:
//   * A, X, Y, sp, pc, status are locals.
//   * Flags are bit tests on `status` (packed).
//   * Memory macros RD()/WR() capture fast_read_page/fast_write_page/Read/Write
//     as locals — the compiler can inline them fully.
//   * Computed goto for dispatch — one indirect jump per instruction.
//   * irq_timer/irq_line/waiting/freeze/illegalOpcode cached in locals.

// Fast-read macros — use LOCAL variables declared inside Run().
// Note: `sr`, `sw`, `frp`, `fwp`, `rd_fn`, `wr_fn` are locals in Run().
#define RD(a) ({ \
    uint16_t _addr = (a); \
    uint8_t* _p = frp[_addr >> 8]; \
    (_p ? _p[_addr & 0xFF] : rd_fn(_addr)); \
})
#define WR(a, v) do { \
    uint16_t _addr = (a); \
    uint8_t _v = (v); \
    uint8_t* _p = fwp[_addr >> 8]; \
    if (_p) _p[_addr & 0xFF] = _v; \
    else    wr_fn(_addr, _v); \
} while (0)

// Flag test/set shortcuts
#define F_NEG()   ((status & NEGATIVE) != 0)
#define F_OVF()   ((status & OVERFLOW) != 0)
#define F_DEC()   ((status & DECIMAL) != 0)
#define F_INT()   ((status & INTERRUPT) != 0)
#define F_ZER()   ((status & ZERO) != 0)
#define F_CAR()   ((status & CARRY) != 0)
#define SET_NZ(v) do { \
    if ((v) & 0x80) status |= NEGATIVE; else status &= ~NEGATIVE; \
    if ((uint8_t)(v) == 0) status |= ZERO; else status &= ~ZERO; \
} while (0)

void GT_HOT mos6502::Run(int32_t cyclesRemaining, uint64_t& cycleCount,
                         CycleMethod cycleMethod)
{
    if (freeze) return;

    // ---- local captures ----
    uint8_t  A  = this->A;
    uint8_t  X  = this->X;
    uint8_t  Y  = this->Y;
    uint8_t  sp = this->sp;
    uint16_t pc = this->pc;
    uint8_t  status = this->status;

    uint8_t** const frp = fast_read_page;
    uint8_t** const fwp = fast_write_page;
    BusRead  const rd_fn = Read;
    BusWrite const wr_fn = Write;
    BusRead  const sync_fn = Sync;

    // loop state
    bool illegal = false;
    bool local_waiting = waiting;
    bool local_irq_line = irq_line;
    uint32_t local_irq_timer = irq_timer;
    bool* local_irq_gate = irq_gate;

    uint8_t  elapsed = 0;
    uint8_t  opcode = 0;
    uint16_t addr = 0;
    uint16_t base = 0;
    uint8_t  m    = 0;
    unsigned tmp  = 0;

    // ---- dispatch table ----
    static const void* const op_table[256] = {
        &&op_00, &&op_01, &&op_02, &&op_03, &&op_04, &&op_05, &&op_06, &&op_07,
        &&op_08, &&op_09, &&op_0A, &&op_0B, &&op_0C, &&op_0D, &&op_0E, &&op_0F,
        &&op_10, &&op_11, &&op_12, &&op_13, &&op_14, &&op_15, &&op_16, &&op_17,
        &&op_18, &&op_19, &&op_1A, &&op_1B, &&op_1C, &&op_1D, &&op_1E, &&op_1F,
        &&op_20, &&op_21, &&op_22, &&op_23, &&op_24, &&op_25, &&op_26, &&op_27,
        &&op_28, &&op_29, &&op_2A, &&op_2B, &&op_2C, &&op_2D, &&op_2E, &&op_2F,
        &&op_30, &&op_31, &&op_32, &&op_33, &&op_34, &&op_35, &&op_36, &&op_37,
        &&op_38, &&op_39, &&op_3A, &&op_3B, &&op_3C, &&op_3D, &&op_3E, &&op_3F,
        &&op_40, &&op_41, &&op_42, &&op_43, &&op_44, &&op_45, &&op_46, &&op_47,
        &&op_48, &&op_49, &&op_4A, &&op_4B, &&op_4C, &&op_4D, &&op_4E, &&op_4F,
        &&op_50, &&op_51, &&op_52, &&op_53, &&op_54, &&op_55, &&op_56, &&op_57,
        &&op_58, &&op_59, &&op_5A, &&op_5B, &&op_5C, &&op_5D, &&op_5E, &&op_5F,
        &&op_60, &&op_61, &&op_62, &&op_63, &&op_64, &&op_65, &&op_66, &&op_67,
        &&op_68, &&op_69, &&op_6A, &&op_6B, &&op_6C, &&op_6D, &&op_6E, &&op_6F,
        &&op_70, &&op_71, &&op_72, &&op_73, &&op_74, &&op_75, &&op_76, &&op_77,
        &&op_78, &&op_79, &&op_7A, &&op_7B, &&op_7C, &&op_7D, &&op_7E, &&op_7F,
        &&op_80, &&op_81, &&op_82, &&op_83, &&op_84, &&op_85, &&op_86, &&op_87,
        &&op_88, &&op_89, &&op_8A, &&op_8B, &&op_8C, &&op_8D, &&op_8E, &&op_8F,
        &&op_90, &&op_91, &&op_92, &&op_93, &&op_94, &&op_95, &&op_96, &&op_97,
        &&op_98, &&op_99, &&op_9A, &&op_9B, &&op_9C, &&op_9D, &&op_9E, &&op_9F,
        &&op_A0, &&op_A1, &&op_A2, &&op_A3, &&op_A4, &&op_A5, &&op_A6, &&op_A7,
        &&op_A8, &&op_A9, &&op_AA, &&op_AB, &&op_AC, &&op_AD, &&op_AE, &&op_AF,
        &&op_B0, &&op_B1, &&op_B2, &&op_B3, &&op_B4, &&op_B5, &&op_B6, &&op_B7,
        &&op_B8, &&op_B9, &&op_BA, &&op_BB, &&op_BC, &&op_BD, &&op_BE, &&op_BF,
        &&op_C0, &&op_C1, &&op_C2, &&op_C3, &&op_C4, &&op_C5, &&op_C6, &&op_C7,
        &&op_C8, &&op_C9, &&op_CA, &&op_CB, &&op_CC, &&op_CD, &&op_CE, &&op_CF,
        &&op_D0, &&op_D1, &&op_D2, &&op_D3, &&op_D4, &&op_D5, &&op_D6, &&op_D7,
        &&op_D8, &&op_D9, &&op_DA, &&op_DB, &&op_DC, &&op_DD, &&op_DE, &&op_DF,
        &&op_E0, &&op_E1, &&op_E2, &&op_E3, &&op_E4, &&op_E5, &&op_E6, &&op_E7,
        &&op_E8, &&op_E9, &&op_EA, &&op_EB, &&op_EC, &&op_ED, &&op_EE, &&op_EF,
        &&op_F0, &&op_F1, &&op_F2, &&op_F3, &&op_F4, &&op_F5, &&op_F6, &&op_F7,
        &&op_F8, &&op_F9, &&op_FA, &&op_FB, &&op_FC, &&op_FD, &&op_FE, &&op_FF
    };

    // ---- macros for branch timing, ADC/SBC, etc. ----
    // (defined once, expanded per-case)

    while ((cyclesRemaining > 0) && !illegal)
    {
        // ---- wait / IRQ handling ----
        if (local_waiting) {
            if (local_irq_line) {
                local_waiting = false;
                if (!F_INT()) {
                    this->A = A; this->X = X; this->Y = Y; this->sp = sp;
                    this->pc = pc; this->status = status;
                    this->irq_line = local_irq_line;
                    this->irq_timer = local_irq_timer;
                    IRQ();
                    A = this->A; X = this->X; Y = this->Y; sp = this->sp;
                    pc = this->pc; status = this->status;
                    local_irq_line = this->irq_line;
                    local_irq_timer = this->irq_timer;
                }
            } else if (local_irq_timer > 0) {
                if ((uint32_t)cyclesRemaining >= local_irq_timer) {
                    cycleCount      += local_irq_timer;
                    cyclesRemaining -= local_irq_timer;
                    local_irq_timer  = 0;
                    if (local_irq_gate == NULL || *local_irq_gate) {
                        this->A = A; this->X = X; this->Y = Y; this->sp = sp;
                        this->pc = pc; this->status = status;
                        this->irq_line = local_irq_line;
                        this->irq_timer = local_irq_timer;
                        IRQ();
                        A = this->A; X = this->X; Y = this->Y; sp = this->sp;
                        pc = this->pc; status = this->status;
                        local_irq_line = this->irq_line;
                        local_irq_timer = this->irq_timer;
                    }
                } else {
                    local_irq_timer -= cyclesRemaining;
                    cycleCount      += cyclesRemaining;
                    cyclesRemaining  = 0;
                    break;
                }
            } else {
                break;
            }
        } else if (local_irq_line) {
            this->A = A; this->X = X; this->Y = Y; this->sp = sp;
            this->pc = pc; this->status = status;
            this->irq_line = local_irq_line;
            this->irq_timer = local_irq_timer;
            IRQ();
            A = this->A; X = this->X; Y = this->Y; sp = this->sp;
            pc = this->pc; status = this->status;
            local_irq_line = this->irq_line;
            local_irq_timer = this->irq_timer;
        }

        // ---- fetch ----
        opcode = sync_fn ? sync_fn(pc++) : RD(pc++);
        if (freeze) {
            --pc;
            cyclesRemaining = 0;
            break;
        }

        elapsed = 0;
        goto *op_table[opcode];

        // =========================================================
        //  OPCODE HANDLERS
        // =========================================================
        // ---- ILLEGAL / UNUSED opcodes ----
        op_02: op_03: op_0B: op_13: op_1B: op_22: op_23:
        op_2B: op_33: op_3B: op_42: op_43: op_44: op_4B:
        op_53: op_54: op_5B: op_5C: op_62: op_63: op_6B:
        op_73: op_7B: op_82: op_83: op_8B: op_93: op_9B: op_A3:
        op_AB: op_B3: op_BB: op_C2: op_C3: op_D3: op_D4: op_DC:
        op_E2: op_E3: op_EB: op_F3: op_F4: op_FB: op_FC:
            illegal = true;
            illegalOpcodeSrc = opcode;
            elapsed = 2;
            goto next_instr;

        // ---- BRK / ORA ----
        op_00: // BRK
            pc++;
            WR(0x0100 + sp, (pc >> 8) & 0xFF); sp--;
            WR(0x0100 + sp, pc & 0xFF); sp--;
            WR(0x0100 + sp, status | BREAK); sp--;
            status |= INTERRUPT;
            pc = (rd_fn(irqVectorH) << 8) + rd_fn(irqVectorL);
            elapsed = 7; goto next_instr;

        op_01: // ORA (zp,X)
            m = (uint8_t)(RD(pc++) + X);
            addr = RD(m) | (RD((uint8_t)(m+1)) << 8);
            A |= RD(addr); SET_NZ(A); elapsed = 6; goto next_instr;

        op_04: // TSB zp
            addr = RD(pc++); m = RD(addr);
            if ((m & A) == 0) status |= ZERO; else status &= ~ZERO;
            m |= A; WR(addr, m); elapsed = 5; goto next_instr;

        op_05: // ORA zp
            addr = RD(pc++); A |= RD(addr); SET_NZ(A); elapsed = 3; goto next_instr;

        op_06: // ASL zp
            addr = RD(pc++); m = RD(addr);
            if (m & 0x80) status |= CARRY; else status &= ~CARRY;
            m = (uint8_t)(m << 1); SET_NZ(m); WR(addr, m); elapsed = 5; goto next_instr;

        op_07: // RMB0 zp
            addr = RD(pc++); m = RD(addr) & ~0x01; WR(addr, m); elapsed = 5; goto next_instr;

        op_08: // PHP
            WR(0x0100 + sp, status | BREAK); sp--; elapsed = 3; goto next_instr;

        op_09: // ORA #imm
            A |= RD(pc++); SET_NZ(A); elapsed = 2; goto next_instr;

        op_0A: // ASL A
            if (A & 0x80) status |= CARRY; else status &= ~CARRY;
            A = (uint8_t)(A << 1); SET_NZ(A); elapsed = 2; goto next_instr;

        op_0C: // TSB abs
            base = RD(pc++); base |= RD(pc++) << 8;
            m = RD(base);
            if ((m & A) == 0) status |= ZERO; else status &= ~ZERO;
            m |= A; WR(base, m); elapsed = 6; goto next_instr;

        op_0D: // ORA abs
            base = RD(pc++); base |= RD(pc++) << 8;
            A |= RD(base); SET_NZ(A); elapsed = 4; goto next_instr;

        op_0E: // ASL abs
            base = RD(pc++); base |= RD(pc++) << 8;
            m = RD(base);
            if (m & 0x80) status |= CARRY; else status &= ~CARRY;
            m = (uint8_t)(m << 1); SET_NZ(m); WR(base, m); elapsed = 6; goto next_instr;

        op_0F: // BBR0
            addr = RD(pc++); m = RD(addr);
            {
                int8_t off = (int8_t)RD(pc++);
                elapsed = 5;
                if ((m & 0x01) == 0) {
                    uint16_t oldpc = pc; pc += off; elapsed += 1;
                    if (addressesSamePage(oldpc, pc)) elapsed += 1;
                }
            }
            goto next_instr;

        op_10: // BPL
            {
                int8_t off = (int8_t)RD(pc++);
                elapsed = 2;
                if (!F_NEG()) { uint16_t o = pc; pc += off; elapsed = 3 + (((o ^ pc) & 0x0100) ? 1 : 0); }
            }
            goto next_instr;

        op_11: // ORA (zp),Y
            m = RD(pc++);
            base = RD(m) | (RD((uint8_t)(m+1)) << 8);
            addr = base + Y;
            A |= RD(addr); SET_NZ(A);
            elapsed = 5 + ((addr ^ base) >> 8 & 1); goto next_instr;

        op_12: // ORA (zp)
            m = RD(pc++);
            addr = RD(m) | (RD((uint8_t)(m+1)) << 8);
            A |= RD(addr); SET_NZ(A); elapsed = 5; goto next_instr;

        op_14: // TRB zp
            addr = RD(pc++); m = RD(addr);
            if ((m & A) == 0) status |= ZERO; else status &= ~ZERO;
            m &= ~A; WR(addr, m); elapsed = 5; goto next_instr;

        op_15: // ORA zp,X
            addr = (uint8_t)(RD(pc++) + X); A |= RD(addr); SET_NZ(A); elapsed = 4; goto next_instr;

        op_16: // ASL zp,X
            addr = (uint8_t)(RD(pc++) + X); m = RD(addr);
            if (m & 0x80) status |= CARRY; else status &= ~CARRY;
            m = (uint8_t)(m << 1); SET_NZ(m); WR(addr, m); elapsed = 6; goto next_instr;

        op_17: // RMB1 zp
            addr = RD(pc++); m = RD(addr) & ~0x02; WR(addr, m); elapsed = 5; goto next_instr;

        op_18: // CLC
            status &= ~CARRY; elapsed = 2; goto next_instr;

        op_19: // ORA abs,Y
            base = RD(pc++); base |= RD(pc++) << 8;
            addr = base + Y;
            A |= RD(addr); SET_NZ(A);
            elapsed = 4 + ((addr ^ base) >> 8 & 1); goto next_instr;

        op_1A: // INC A
            A++; SET_NZ(A); elapsed = 2; goto next_instr;

        op_1C: // TRB abs
            base = RD(pc++); base |= RD(pc++) << 8;
            m = RD(base);
            if ((m & A) == 0) status |= ZERO; else status &= ~ZERO;
            m &= ~A; WR(base, m); elapsed = 6; goto next_instr;

        op_1D: // ORA abs,X
            base = RD(pc++); base |= RD(pc++) << 8;
            addr = base + X;
            A |= RD(addr); SET_NZ(A);
            elapsed = 4 + ((addr ^ base) >> 8 & 1); goto next_instr;

        op_1E: // ASL abs,X
            base = RD(pc++); base |= RD(pc++) << 8;
            addr = base + X; m = RD(addr);
            if (m & 0x80) status |= CARRY; else status &= ~CARRY;
            m = (uint8_t)(m << 1); SET_NZ(m); WR(addr, m); elapsed = 6; goto next_instr;

        op_1F: // BBR1
            addr = RD(pc++); m = RD(addr);
            {
                int8_t off = (int8_t)RD(pc++);
                elapsed = 5;
                if ((m & 0x02) == 0) {
                    uint16_t oldpc = pc; pc += off; elapsed += 1;
                    if (addressesSamePage(oldpc, pc)) elapsed += 1;
                }
            }
            goto next_instr;

        op_20: // JSR
            base = RD(pc++); base |= RD(pc++) << 8;
            pc--;
            WR(0x0100 + sp, (pc >> 8) & 0xFF); sp--;
            WR(0x0100 + sp, pc & 0xFF); sp--;
            pc = base; elapsed = 6; goto next_instr;

        op_21: // AND (zp,X)
            m = (uint8_t)(RD(pc++) + X);
            addr = RD(m) | (RD((uint8_t)(m+1)) << 8);
            A &= RD(addr); SET_NZ(A); elapsed = 6; goto next_instr;

        op_24: // BIT zp
            addr = RD(pc++); m = RD(addr);
            if ((m & A) == 0) status |= ZERO; else status &= ~ZERO;
            if (m & 0x80) status |= NEGATIVE; else status &= ~NEGATIVE;
            if (m & 0x40) status |= OVERFLOW; else status &= ~OVERFLOW;
            elapsed = 3; goto next_instr;

        op_25: // AND zp
            addr = RD(pc++); A &= RD(addr); SET_NZ(A); elapsed = 3; goto next_instr;

        op_26: // ROL zp
            addr = RD(pc++); m = RD(addr);
            tmp = ((unsigned)m << 1) | (F_CAR() ? 1 : 0);
            if (tmp > 0xFF) status |= CARRY; else status &= ~CARRY;
            m = (uint8_t)tmp; SET_NZ(m); WR(addr, m); elapsed = 5; goto next_instr;

        op_27: // RMB2 zp
            addr = RD(pc++); m = RD(addr) & ~0x04; WR(addr, m); elapsed = 5; goto next_instr;

        op_28: // PLP
            sp++;
            status = (fast_read_page[0x01] ? fast_read_page[0x01][sp] : rd_fn(0x0100 + sp));
            status |= CONSTANT;
            elapsed = 4; goto next_instr;

        op_29: // AND #imm
            A &= RD(pc++); SET_NZ(A); elapsed = 2; goto next_instr;

        op_2A: // ROL A
            tmp = ((unsigned)A << 1) | (F_CAR() ? 1 : 0);
            if (tmp > 0xFF) status |= CARRY; else status &= ~CARRY;
            A = (uint8_t)tmp; SET_NZ(A); elapsed = 2; goto next_instr;

        op_2C: // BIT abs
            base = RD(pc++); base |= RD(pc++) << 8;
            m = RD(base);
            if ((m & A) == 0) status |= ZERO; else status &= ~ZERO;
            if (m & 0x80) status |= NEGATIVE; else status &= ~NEGATIVE;
            if (m & 0x40) status |= OVERFLOW; else status &= ~OVERFLOW;
            elapsed = 4; goto next_instr;

        op_2D: // AND abs
            base = RD(pc++); base |= RD(pc++) << 8;
            A &= RD(base); SET_NZ(A); elapsed = 4; goto next_instr;

        op_2E: // ROL abs
            base = RD(pc++); base |= RD(pc++) << 8;
            m = RD(base);
            tmp = ((unsigned)m << 1) | (F_CAR() ? 1 : 0);
            if (tmp > 0xFF) status |= CARRY; else status &= ~CARRY;
            m = (uint8_t)tmp; SET_NZ(m); WR(base, m); elapsed = 6; goto next_instr;

        op_2F: // BBR2
            addr = RD(pc++); m = RD(addr);
            {
                int8_t off = (int8_t)RD(pc++);
                elapsed = 5;
                if ((m & 0x04) == 0) {
                    uint16_t oldpc = pc; pc += off; elapsed += 1;
                    if (addressesSamePage(oldpc, pc)) elapsed += 1;
                }
            }
            goto next_instr;

        op_30: // BMI
            {
                int8_t off = (int8_t)RD(pc++);
                elapsed = 2;
                if (F_NEG()) { uint16_t o = pc; pc += off; elapsed = 3 + (((o ^ pc) & 0x0100) ? 1 : 0); }
            }
            goto next_instr;

        op_31: // AND (zp),Y
            m = RD(pc++);
            base = RD(m) | (RD((uint8_t)(m+1)) << 8);
            addr = base + Y;
            A &= RD(addr); SET_NZ(A);
            elapsed = 5 + ((addr ^ base) >> 8 & 1); goto next_instr;

        op_32: // AND (zp)
            m = RD(pc++);
            addr = RD(m) | (RD((uint8_t)(m+1)) << 8);
            A &= RD(addr); SET_NZ(A); elapsed = 5; goto next_instr;

        op_34: // BIT zp,X
            addr = (uint8_t)(RD(pc++) + X); m = RD(addr);
            if ((m & A) == 0) status |= ZERO; else status &= ~ZERO;
            if (m & 0x80) status |= NEGATIVE; else status &= ~NEGATIVE;
            if (m & 0x40) status |= OVERFLOW; else status &= ~OVERFLOW;
            elapsed = 4; goto next_instr;

        op_35: // AND zp,X
            addr = (uint8_t)(RD(pc++) + X); A &= RD(addr); SET_NZ(A); elapsed = 4; goto next_instr;

        op_36: // ROL zp,X
            addr = (uint8_t)(RD(pc++) + X); m = RD(addr);
            tmp = ((unsigned)m << 1) | (F_CAR() ? 1 : 0);
            if (tmp > 0xFF) status |= CARRY; else status &= ~CARRY;
            m = (uint8_t)tmp; SET_NZ(m); WR(addr, m); elapsed = 6; goto next_instr;

        op_37: // RMB3 zp
            addr = RD(pc++); m = RD(addr) & ~0x08; WR(addr, m); elapsed = 5; goto next_instr;

        op_38: // SEC
            status |= CARRY; elapsed = 2; goto next_instr;

        op_39: // AND abs,Y
            base = RD(pc++); base |= RD(pc++) << 8;
            addr = base + Y;
            A &= RD(addr); SET_NZ(A);
            elapsed = 4 + ((addr ^ base) >> 8 & 1); goto next_instr;

        op_3A: // DEC A
            A--; SET_NZ(A); elapsed = 2; goto next_instr;

        op_3C: // BIT abs,X
            base = RD(pc++); base |= RD(pc++) << 8;
            addr = base + X; m = RD(addr);
            if ((m & A) == 0) status |= ZERO; else status &= ~ZERO;
            if (m & 0x80) status |= NEGATIVE; else status &= ~NEGATIVE;
            if (m & 0x40) status |= OVERFLOW; else status &= ~OVERFLOW;
            elapsed = 4; goto next_instr;

        op_3D: // AND abs,X
            base = RD(pc++); base |= RD(pc++) << 8;
            addr = base + X;
            A &= RD(addr); SET_NZ(A);
            elapsed = 4 + ((addr ^ base) >> 8 & 1); goto next_instr;

        op_3E: // ROL abs,X
            base = RD(pc++); base |= RD(pc++) << 8;
            addr = base + X; m = RD(addr);
            tmp = ((unsigned)m << 1) | (F_CAR() ? 1 : 0);
            if (tmp > 0xFF) status |= CARRY; else status &= ~CARRY;
            m = (uint8_t)tmp; SET_NZ(m); WR(addr, m); elapsed = 6; goto next_instr;

        op_3F: // BBR3
            addr = RD(pc++); m = RD(addr);
            {
                int8_t off = (int8_t)RD(pc++);
                elapsed = 5;
                if ((m & 0x08) == 0) {
                    uint16_t oldpc = pc; pc += off; elapsed += 1;
                    if (addressesSamePage(oldpc, pc)) elapsed += 1;
                }
            }
            goto next_instr;

        op_40: { // RTI
            sp++; status = (fast_read_page[0x01] ? fast_read_page[0x01][sp] : rd_fn(0x0100 + sp));
            sp++; uint8_t lo = (fast_read_page[0x01] ? fast_read_page[0x01][sp] : rd_fn(0x0100 + sp));
            sp++; uint8_t hi = (fast_read_page[0x01] ? fast_read_page[0x01][sp] : rd_fn(0x0100 + sp));
            pc = (hi << 8) | lo;
            elapsed = 6; goto next_instr;
        }

        op_41: // EOR (zp,X)
            m = (uint8_t)(RD(pc++) + X);
            addr = RD(m) | (RD((uint8_t)(m+1)) << 8);
            A ^= RD(addr); SET_NZ(A); elapsed = 6; goto next_instr;

        op_45: // EOR zp
            addr = RD(pc++); A ^= RD(addr); SET_NZ(A); elapsed = 3; goto next_instr;

        op_46: // LSR zp
            addr = RD(pc++); m = RD(addr);
            if (m & 0x01) status |= CARRY; else status &= ~CARRY;
            m >>= 1; SET_NZ(m); WR(addr, m); elapsed = 5; goto next_instr;

        op_47: // RMB4 zp
            addr = RD(pc++); m = RD(addr) & ~0x10; WR(addr, m); elapsed = 5; goto next_instr;

        op_48: // PHA
            WR(0x0100 + sp, A); sp--; elapsed = 3; goto next_instr;

        op_49: // EOR #imm
            A ^= RD(pc++); SET_NZ(A); elapsed = 2; goto next_instr;

        op_4A: // LSR A
            if (A & 0x01) status |= CARRY; else status &= ~CARRY;
            A >>= 1; SET_NZ(A); elapsed = 2; goto next_instr;

        op_4C: // JMP abs
            base = RD(pc++); base |= RD(pc++) << 8;
            pc = base; elapsed = 3; goto next_instr;

        op_4D: // EOR abs
            base = RD(pc++); base |= RD(pc++) << 8;
            A ^= RD(base); SET_NZ(A); elapsed = 4; goto next_instr;

        op_4E: // LSR abs
            base = RD(pc++); base |= RD(pc++) << 8;
            m = RD(base);
            if (m & 0x01) status |= CARRY; else status &= ~CARRY;
            m >>= 1; SET_NZ(m); WR(base, m); elapsed = 6; goto next_instr;

        op_4F: // BBR4
            addr = RD(pc++); m = RD(addr);
            {
                int8_t off = (int8_t)RD(pc++);
                elapsed = 5;
                if ((m & 0x10) == 0) {
                    uint16_t oldpc = pc; pc += off; elapsed += 1;
                    if (addressesSamePage(oldpc, pc)) elapsed += 1;
                }
            }
            goto next_instr;

        op_50: // BVC
            {
                int8_t off = (int8_t)RD(pc++);
                elapsed = 2;
                if (!F_OVF()) { uint16_t o = pc; pc += off; elapsed = 3 + (((o ^ pc) & 0x0100) ? 1 : 0); }
            }
            goto next_instr;

        op_51: // EOR (zp),Y
            m = RD(pc++);
            base = RD(m) | (RD((uint8_t)(m+1)) << 8);
            addr = base + Y;
            A ^= RD(addr); SET_NZ(A);
            elapsed = 5 + ((addr ^ base) >> 8 & 1); goto next_instr;

        op_52: // EOR (zp)
            m = RD(pc++);
            addr = RD(m) | (RD((uint8_t)(m+1)) << 8);
            A ^= RD(addr); SET_NZ(A); elapsed = 5; goto next_instr;

        op_55: // EOR zp,X
            addr = (uint8_t)(RD(pc++) + X); A ^= RD(addr); SET_NZ(A); elapsed = 4; goto next_instr;

        op_56: // LSR zp,X
            addr = (uint8_t)(RD(pc++) + X); m = RD(addr);
            if (m & 0x01) status |= CARRY; else status &= ~CARRY;
            m >>= 1; SET_NZ(m); WR(addr, m); elapsed = 6; goto next_instr;

        op_57: // RMB5 zp
            addr = RD(pc++); m = RD(addr) & ~0x20; WR(addr, m); elapsed = 5; goto next_instr;

        op_58: // CLI
            status &= ~INTERRUPT; elapsed = 2; goto next_instr;

        op_59: // EOR abs,Y
            base = RD(pc++); base |= RD(pc++) << 8;
            addr = base + Y;
            A ^= RD(addr); SET_NZ(A);
            elapsed = 4 + ((addr ^ base) >> 8 & 1); goto next_instr;

        op_5A: // PHY
            WR(0x0100 + sp, Y); sp--; elapsed = 3; goto next_instr;

        op_5D: // EOR abs,X
            base = RD(pc++); base |= RD(pc++) << 8;
            addr = base + X;
            A ^= RD(addr); SET_NZ(A);
            elapsed = 4 + ((addr ^ base) >> 8 & 1); goto next_instr;

        op_5E: // LSR abs,X
            base = RD(pc++); base |= RD(pc++) << 8;
            addr = base + X; m = RD(addr);
            if (m & 0x01) status |= CARRY; else status &= ~CARRY;
            m >>= 1; SET_NZ(m); WR(addr, m); elapsed = 6; goto next_instr;

        op_5F: // BBR5
            addr = RD(pc++); m = RD(addr);
            {
                int8_t off = (int8_t)RD(pc++);
                elapsed = 5;
                if ((m & 0x20) == 0) {
                    uint16_t oldpc = pc; pc += off; elapsed += 1;
                    if (addressesSamePage(oldpc, pc)) elapsed += 1;
                }
            }
            goto next_instr;

        op_60: { // RTS
            sp++; uint8_t lo = (fast_read_page[0x01] ? fast_read_page[0x01][sp] : rd_fn(0x0100 + sp));
            sp++; uint8_t hi = (fast_read_page[0x01] ? fast_read_page[0x01][sp] : rd_fn(0x0100 + sp));
            pc = ((hi << 8) | lo) + 1;
            elapsed = 6; goto next_instr;
        }

        op_61: // ADC (zp,X)
            m = (uint8_t)(RD(pc++) + X);
            addr = RD(m) | (RD((uint8_t)(m+1)) << 8);
            m = RD(addr);
            goto adc_common;

        op_64: // STZ zp
            addr = RD(pc++); WR(addr, 0); elapsed = 3; goto next_instr;

        op_65: // ADC zp
            addr = RD(pc++); m = RD(addr); goto adc_common;

        op_66: // ROR zp
            addr = RD(pc++); m = RD(addr);
            tmp = (unsigned)m | (F_CAR() ? 0x100 : 0);
            if (tmp & 1) status |= CARRY; else status &= ~CARRY;
            m = (uint8_t)(tmp >> 1); SET_NZ(m); WR(addr, m); elapsed = 5; goto next_instr;

        op_67: // RMB6 zp
            addr = RD(pc++); m = RD(addr) & ~0x40; WR(addr, m); elapsed = 5; goto next_instr;

        op_68: // PLA
            sp++; A = (fast_read_page[0x01] ? fast_read_page[0x01][sp] : rd_fn(0x0100 + sp));
            SET_NZ(A); elapsed = 4; goto next_instr;

        op_69: // ADC #imm
            m = RD(pc++); goto adc_common;

        op_6A: // ROR A
            tmp = (unsigned)A | (F_CAR() ? 0x100 : 0);
            if (tmp & 1) status |= CARRY; else status &= ~CARRY;
            A = (uint8_t)(tmp >> 1); SET_NZ(A); elapsed = 2; goto next_instr;

        op_6C: { // JMP (abs)
            base = RD(pc++); base |= RD(pc++) << 8;
            uint8_t lo = RD(base);
            uint8_t hi = RD(base + 1);
            pc = lo | (hi << 8); elapsed = 5; goto next_instr;
        }

        op_6D: // ADC abs
            base = RD(pc++); base |= RD(pc++) << 8;
            m = RD(base); goto adc_common;

        op_6E: // ROR abs
            base = RD(pc++); base |= RD(pc++) << 8;
            m = RD(base);
            tmp = (unsigned)m | (F_CAR() ? 0x100 : 0);
            if (tmp & 1) status |= CARRY; else status &= ~CARRY;
            m = (uint8_t)(tmp >> 1); SET_NZ(m); WR(base, m); elapsed = 6; goto next_instr;

        op_6F: // BBR6
            addr = RD(pc++); m = RD(addr);
            {
                int8_t off = (int8_t)RD(pc++);
                elapsed = 5;
                if ((m & 0x40) == 0) {
                    uint16_t oldpc = pc; pc += off; elapsed += 1;
                    if (addressesSamePage(oldpc, pc)) elapsed += 1;
                }
            }
            goto next_instr;

        op_70: // BVS
            {
                int8_t off = (int8_t)RD(pc++);
                elapsed = 2;
                if (F_OVF()) { uint16_t o = pc; pc += off; elapsed = 3 + (((o ^ pc) & 0x0100) ? 1 : 0); }
            }
            goto next_instr;

        op_71: // ADC (zp),Y
            m = RD(pc++);
            base = RD(m) | (RD((uint8_t)(m+1)) << 8);
            addr = base + Y;
            m = RD(addr);
            elapsed = 5 + ((addr ^ base) >> 8 & 1);
            goto adc_common_keep_cycles;

        op_72: // ADC (zp)
            m = RD(pc++);
            addr = RD(m) | (RD((uint8_t)(m+1)) << 8);
            m = RD(addr); elapsed = 5; goto adc_common_keep_cycles;

        op_74: // STZ zp,X
            addr = (uint8_t)(RD(pc++) + X); WR(addr, 0); elapsed = 4; goto next_instr;

        op_75: // ADC zp,X
            addr = (uint8_t)(RD(pc++) + X); m = RD(addr); elapsed = 4; goto adc_common_keep_cycles;

        op_76: // ROR zp,X
            addr = (uint8_t)(RD(pc++) + X); m = RD(addr);
            tmp = (unsigned)m | (F_CAR() ? 0x100 : 0);
            if (tmp & 1) status |= CARRY; else status &= ~CARRY;
            m = (uint8_t)(tmp >> 1); SET_NZ(m); WR(addr, m); elapsed = 6; goto next_instr;

        op_77: // RMB7 zp
            addr = RD(pc++); m = RD(addr) & ~0x80; WR(addr, m); elapsed = 5; goto next_instr;

        op_78: // SEI
            status |= INTERRUPT; elapsed = 2; goto next_instr;

        op_79: // ADC abs,Y
            base = RD(pc++); base |= RD(pc++) << 8;
            addr = base + Y;
            m = RD(addr);
            elapsed = 4 + ((addr ^ base) >> 8 & 1);
            goto adc_common_keep_cycles;

        op_7A: // PLY
            sp++; Y = (fast_read_page[0x01] ? fast_read_page[0x01][sp] : rd_fn(0x0100 + sp));
            SET_NZ(Y); elapsed = 4; goto next_instr;

        op_7C: { // JMP (abs,X)
            base = RD(pc++); base |= RD(pc++) << 8;
            base += X;
            uint8_t lo = RD(base); uint8_t hi = RD(base + 1);
            pc = lo | (hi << 8); elapsed = 6; goto next_instr;
        }

        op_7D: // ADC abs,X
            base = RD(pc++); base |= RD(pc++) << 8;
            addr = base + X;
            m = RD(addr);
            elapsed = 4 + ((addr ^ base) >> 8 & 1);
            goto adc_common_keep_cycles;

        op_7E: // ROR abs,X
            base = RD(pc++); base |= RD(pc++) << 8;
            addr = base + X; m = RD(addr);
            tmp = (unsigned)m | (F_CAR() ? 0x100 : 0);
            if (tmp & 1) status |= CARRY; else status &= ~CARRY;
            m = (uint8_t)(tmp >> 1); SET_NZ(m); WR(addr, m); elapsed = 6; goto next_instr;

        op_7F: // BBR7
            addr = RD(pc++); m = RD(addr);
            {
                int8_t off = (int8_t)RD(pc++);
                elapsed = 5;
                if ((m & 0x80) == 0) {
                    uint16_t oldpc = pc; pc += off; elapsed += 1;
                    if (addressesSamePage(oldpc, pc)) elapsed += 1;
                }
            }
            goto next_instr;

        op_80: // BRA
            {
                int8_t off = (int8_t)RD(pc++);
                uint16_t o = pc; pc += off;
                elapsed = 3 + (((o ^ pc) & 0x0100) ? 1 : 0);
            }
            goto next_instr;

        op_81: // STA (zp,X)
            m = (uint8_t)(RD(pc++) + X);
            addr = RD(m) | (RD((uint8_t)(m+1)) << 8);
            WR(addr, A); elapsed = 6; goto next_instr;

        op_84: // STY zp
            addr = RD(pc++); WR(addr, Y); elapsed = 3; goto next_instr;

        op_85: // STA zp
            addr = RD(pc++); WR(addr, A); elapsed = 3; goto next_instr;

        op_86: // STX zp
            addr = RD(pc++); WR(addr, X); elapsed = 3; goto next_instr;

        op_87: // SMB0 zp
            addr = RD(pc++); m = RD(addr) | 0x01; WR(addr, m); elapsed = 5; goto next_instr;

        op_88: // DEY
            Y--; SET_NZ(Y); elapsed = 2; goto next_instr;

        op_89: // BIT #imm — bug-compatible (sets N/V)
            addr = pc++; m = RD(addr);
            if ((m & A) == 0) status |= ZERO; else status &= ~ZERO;
            if (m & 0x80) status |= NEGATIVE; else status &= ~NEGATIVE;
            if (m & 0x40) status |= OVERFLOW; else status &= ~OVERFLOW;
            elapsed = 2; goto next_instr;

        op_8A: // TXA
            A = X; SET_NZ(A); elapsed = 2; goto next_instr;

        op_8C: // STY abs
            base = RD(pc++); base |= RD(pc++) << 8; WR(base, Y); elapsed = 4; goto next_instr;

        op_8D: // STA abs
            base = RD(pc++); base |= RD(pc++) << 8; WR(base, A); elapsed = 4; goto next_instr;

        op_8E: // STX abs
            base = RD(pc++); base |= RD(pc++) << 8; WR(base, X); elapsed = 4; goto next_instr;

        op_8F: // BBS0
            addr = RD(pc++); m = RD(addr);
            {
                int8_t off = (int8_t)RD(pc++);
                elapsed = 5;
                if ((m & 0x01) != 0) {
                    uint16_t oldpc = pc; pc += off; elapsed += 1;
                    if (addressesSamePage(oldpc, pc)) elapsed += 1;
                }
            }
            goto next_instr;

        op_90: // BCC
            {
                int8_t off = (int8_t)RD(pc++);
                elapsed = 2;
                if (!F_CAR()) { uint16_t o = pc; pc += off; elapsed = 3 + (((o ^ pc) & 0x0100) ? 1 : 0); }
            }
            goto next_instr;

        op_91: // STA (zp),Y
            m = RD(pc++);
            base = RD(m) | (RD((uint8_t)(m+1)) << 8);
            WR(base + Y, A); elapsed = 6; goto next_instr;

        op_92: // STA (zp)
            m = RD(pc++);
            addr = RD(m) | (RD((uint8_t)(m+1)) << 8);
            WR(addr, A); elapsed = 5; goto next_instr;

        op_94: // STY zp,X
            addr = (uint8_t)(RD(pc++) + X); WR(addr, Y); elapsed = 4; goto next_instr;

        op_95: // STA zp,X
            addr = (uint8_t)(RD(pc++) + X); WR(addr, A); elapsed = 4; goto next_instr;

        op_96: // STX zp,Y
            addr = (uint8_t)(RD(pc++) + Y); WR(addr, X); elapsed = 4; goto next_instr;

        op_97: // SMB1 zp
            addr = RD(pc++); m = RD(addr) | 0x02; WR(addr, m); elapsed = 5; goto next_instr;

        op_98: // TYA
            A = Y; SET_NZ(A); elapsed = 2; goto next_instr;

        op_99: // STA abs,Y
            base = RD(pc++); base |= RD(pc++) << 8;
            WR(base + Y, A); elapsed = 5; goto next_instr;

        op_9A: // TXS
            sp = X; elapsed = 2; goto next_instr;

        op_9C: // STZ abs
            base = RD(pc++); base |= RD(pc++) << 8; WR(base, 0); elapsed = 4; goto next_instr;

        op_9D: // STA abs,X
            base = RD(pc++); base |= RD(pc++) << 8;
            WR(base + X, A); elapsed = 5; goto next_instr;

        op_9E: // STZ abs,X
            base = RD(pc++); base |= RD(pc++) << 8;
            WR(base + X, 0); elapsed = 5; goto next_instr;

        op_9F: // BBS1
            addr = RD(pc++); m = RD(addr);
            {
                int8_t off = (int8_t)RD(pc++);
                elapsed = 5;
                if ((m & 0x02) != 0) {
                    uint16_t oldpc = pc; pc += off; elapsed += 1;
                    if (addressesSamePage(oldpc, pc)) elapsed += 1;
                }
            }
            goto next_instr;

        op_A0: // LDY #imm
            Y = RD(pc++); SET_NZ(Y); elapsed = 2; goto next_instr;

        op_A1: // LDA (zp,X)
            m = (uint8_t)(RD(pc++) + X);
            addr = RD(m) | (RD((uint8_t)(m+1)) << 8);
            A = RD(addr); SET_NZ(A); elapsed = 6; goto next_instr;

        op_A2: // LDX #imm
            X = RD(pc++); SET_NZ(X); elapsed = 2; goto next_instr;

        op_A4: // LDY zp
            addr = RD(pc++); Y = RD(addr); SET_NZ(Y); elapsed = 3; goto next_instr;

        op_A5: // LDA zp
            addr = RD(pc++); A = RD(addr); SET_NZ(A); elapsed = 3; goto next_instr;

        op_A6: // LDX zp
            addr = RD(pc++); X = RD(addr); SET_NZ(X); elapsed = 3; goto next_instr;

        op_A7: // SMB2 zp
            addr = RD(pc++); m = RD(addr) | 0x04; WR(addr, m); elapsed = 5; goto next_instr;

        op_A8: // TAY
            Y = A; SET_NZ(Y); elapsed = 2; goto next_instr;

        op_A9: // LDA #imm
            A = RD(pc++); SET_NZ(A); elapsed = 2; goto next_instr;

        op_AA: // TAX
            X = A; SET_NZ(X); elapsed = 2; goto next_instr;

        op_AC: // LDY abs
            base = RD(pc++); base |= RD(pc++) << 8;
            Y = RD(base); SET_NZ(Y); elapsed = 4; goto next_instr;

        op_AD: // LDA abs
            base = RD(pc++); base |= RD(pc++) << 8;
            A = RD(base); SET_NZ(A); elapsed = 4; goto next_instr;

        op_AE: // LDX abs
            base = RD(pc++); base |= RD(pc++) << 8;
            X = RD(base); SET_NZ(X); elapsed = 4; goto next_instr;

        op_AF: // BBS2
            addr = RD(pc++); m = RD(addr);
            {
                int8_t off = (int8_t)RD(pc++);
                elapsed = 5;
                if ((m & 0x04) != 0) {
                    uint16_t oldpc = pc; pc += off; elapsed += 1;
                    if (addressesSamePage(oldpc, pc)) elapsed += 1;
                }
            }
            goto next_instr;

        op_B0: // BCS
            {
                int8_t off = (int8_t)RD(pc++);
                elapsed = 2;
                if (F_CAR()) { uint16_t o = pc; pc += off; elapsed = 3 + (((o ^ pc) & 0x0100) ? 1 : 0); }
            }
            goto next_instr;

        op_B1: // LDA (zp),Y
            m = RD(pc++);
            base = RD(m) | (RD((uint8_t)(m+1)) << 8);
            addr = base + Y;
            A = RD(addr); SET_NZ(A);
            elapsed = 5 + ((addr ^ base) >> 8 & 1); goto next_instr;

        op_B2: // LDA (zp)
            m = RD(pc++);
            addr = RD(m) | (RD((uint8_t)(m+1)) << 8);
            A = RD(addr); SET_NZ(A); elapsed = 5; goto next_instr;

        op_B4: // LDY zp,X
            addr = (uint8_t)(RD(pc++) + X); Y = RD(addr); SET_NZ(Y); elapsed = 4; goto next_instr;

        op_B5: // LDA zp,X
            addr = (uint8_t)(RD(pc++) + X); A = RD(addr); SET_NZ(A); elapsed = 4; goto next_instr;

        op_B6: // LDX zp,Y
            addr = (uint8_t)(RD(pc++) + Y); X = RD(addr); SET_NZ(X); elapsed = 4; goto next_instr;

        op_B7: // SMB3 zp
            addr = RD(pc++); m = RD(addr) | 0x08; WR(addr, m); elapsed = 5; goto next_instr;

        op_B8: // CLV
            status &= ~OVERFLOW; elapsed = 2; goto next_instr;

        op_B9: // LDA abs,Y
            base = RD(pc++); base |= RD(pc++) << 8;
            addr = base + Y;
            A = RD(addr); SET_NZ(A);
            elapsed = 4 + ((addr ^ base) >> 8 & 1); goto next_instr;

        op_BA: // TSX
            X = sp; SET_NZ(X); elapsed = 2; goto next_instr;

        op_BC: // LDY abs,X
            base = RD(pc++); base |= RD(pc++) << 8;
            addr = base + X;
            Y = RD(addr); SET_NZ(Y);
            elapsed = 4 + ((addr ^ base) >> 8 & 1); goto next_instr;

        op_BD: // LDA abs,X
            base = RD(pc++); base |= RD(pc++) << 8;
            addr = base + X;
            A = RD(addr); SET_NZ(A);
            elapsed = 4 + ((addr ^ base) >> 8 & 1); goto next_instr;

        op_BE: // LDX abs,Y
            base = RD(pc++); base |= RD(pc++) << 8;
            addr = base + Y;
            X = RD(addr); SET_NZ(X);
            elapsed = 4 + ((addr ^ base) >> 8 & 1); goto next_instr;

        op_BF: // BBS3
            addr = RD(pc++); m = RD(addr);
            {
                int8_t off = (int8_t)RD(pc++);
                elapsed = 5;
                if ((m & 0x08) != 0) {
                    uint16_t oldpc = pc; pc += off; elapsed += 1;
                    if (addressesSamePage(oldpc, pc)) elapsed += 1;
                }
            }
            goto next_instr;

        op_C0: // CPY #imm
            m = RD(pc++);
            tmp = Y - m;
            if (tmp < 0x100) status |= CARRY; else status &= ~CARRY;
            if ((tmp & 0xFF) == 0) status |= ZERO; else status &= ~ZERO;
            if (tmp & 0x80) status |= NEGATIVE; else status &= ~NEGATIVE;
            elapsed = 2; goto next_instr;

        op_C1: // CMP (zp,X)
            m = (uint8_t)(RD(pc++) + X);
            addr = RD(m) | (RD((uint8_t)(m+1)) << 8);
            m = RD(addr); goto cmp_common;

        op_C4: // CPY zp
            addr = RD(pc++); m = RD(addr); goto cpy_common;

        op_C5: // CMP zp
            addr = RD(pc++); m = RD(addr); goto cmp_common;

        op_C6: // DEC zp
            addr = RD(pc++); m = RD(addr) - 1; SET_NZ(m); WR(addr, m); elapsed = 5; goto next_instr;

        op_C7: // SMB4 zp
            addr = RD(pc++); m = RD(addr) | 0x10; WR(addr, m); elapsed = 5; goto next_instr;

        op_C8: // INY
            Y++; SET_NZ(Y); elapsed = 2; goto next_instr;

        op_C9: // CMP #imm
            m = RD(pc++); goto cmp_common;

        op_CA: // DEX
            X--; SET_NZ(X); elapsed = 2; goto next_instr;

        op_CB: // WAI
            local_waiting = true; elapsed = 3; goto next_instr;

        op_CC: // CPY abs
            base = RD(pc++); base |= RD(pc++) << 8;
            m = RD(base); goto cpy_common_keep;

        op_CD: // CMP abs
            base = RD(pc++); base |= RD(pc++) << 8;
            m = RD(base); goto cmp_common;

        op_CE: // DEC abs
            base = RD(pc++); base |= RD(pc++) << 8;
            m = RD(base) - 1; SET_NZ(m); WR(base, m); elapsed = 6; goto next_instr;

        op_CF: // BBS4
            addr = RD(pc++); m = RD(addr);
            {
                int8_t off = (int8_t)RD(pc++);
                elapsed = 5;
                if ((m & 0x10) != 0) {
                    uint16_t oldpc = pc; pc += off; elapsed += 1;
                    if (addressesSamePage(oldpc, pc)) elapsed += 1;
                }
            }
            goto next_instr;

        op_D0: // BNE
            {
                int8_t off = (int8_t)RD(pc++);
                elapsed = 2;
                if (!F_ZER()) { uint16_t o = pc; pc += off; elapsed = 3 + (((o ^ pc) & 0x0100) ? 1 : 0); }
            }
            goto next_instr;

        op_D1: // CMP (zp),Y
            m = RD(pc++);
            base = RD(m) | (RD((uint8_t)(m+1)) << 8);
            addr = base + Y;
            m = RD(addr);
            elapsed = 5 + ((addr ^ base) >> 8 & 1);
            goto cmp_common_keep;

        op_D2: // CMP (zp)
            m = RD(pc++);
            addr = RD(m) | (RD((uint8_t)(m+1)) << 8);
            m = RD(addr); elapsed = 5; goto cmp_common_keep;

        op_D5: // CMP zp,X
            addr = (uint8_t)(RD(pc++) + X); m = RD(addr); elapsed = 4; goto cmp_common_keep;

        op_D6: // DEC zp,X
            addr = (uint8_t)(RD(pc++) + X); m = RD(addr) - 1; SET_NZ(m); WR(addr, m); elapsed = 6; goto next_instr;

        op_D7: // SMB5 zp
            addr = RD(pc++); m = RD(addr) | 0x20; WR(addr, m); elapsed = 5; goto next_instr;

        op_D8: // CLD
            status &= ~DECIMAL; elapsed = 2; goto next_instr;

        op_D9: // CMP abs,Y
            base = RD(pc++); base |= RD(pc++) << 8;
            addr = base + Y;
            m = RD(addr);
            elapsed = 4 + ((addr ^ base) >> 8 & 1);
            goto cmp_common_keep;

        op_DA: // PHX
            WR(0x0100 + sp, X); sp--; elapsed = 3; goto next_instr;

        op_DB: // STP
            illegal = true; Stopped(); elapsed = 3; goto next_instr;

        op_DD: // CMP abs,X
            base = RD(pc++); base |= RD(pc++) << 8;
            addr = base + X;
            m = RD(addr);
            elapsed = 4 + ((addr ^ base) >> 8 & 1);
            goto cmp_common_keep;

        op_DE: // DEC abs,X
            base = RD(pc++); base |= RD(pc++) << 8;
            addr = base + X; m = RD(addr) - 1; SET_NZ(m); WR(addr, m); elapsed = 7; goto next_instr;

        op_DF: // BBS5
            addr = RD(pc++); m = RD(addr);
            {
                int8_t off = (int8_t)RD(pc++);
                elapsed = 5;
                if ((m & 0x20) != 0) {
                    uint16_t oldpc = pc; pc += off; elapsed += 1;
                    if (addressesSamePage(oldpc, pc)) elapsed += 1;
                }
            }
            goto next_instr;

        op_E0: // CPX #imm
            m = RD(pc++);
            tmp = X - m;
            if (tmp < 0x100) status |= CARRY; else status &= ~CARRY;
            if ((tmp & 0xFF) == 0) status |= ZERO; else status &= ~ZERO;
            if (tmp & 0x80) status |= NEGATIVE; else status &= ~NEGATIVE;
            elapsed = 2; goto next_instr;

        op_E1: // SBC (zp,X)
            m = (uint8_t)(RD(pc++) + X);
            addr = RD(m) | (RD((uint8_t)(m+1)) << 8);
            m = RD(addr); goto sbc_common;

        op_E4: // CPX zp
            addr = RD(pc++); m = RD(addr); goto cpx_common;

        op_E5: // SBC zp
            addr = RD(pc++); m = RD(addr); goto sbc_common;

        op_E6: // INC zp
            addr = RD(pc++); m = RD(addr) + 1; SET_NZ(m); WR(addr, m); elapsed = 5; goto next_instr;

        op_E7: // SMB6 zp
            addr = RD(pc++); m = RD(addr) | 0x40; WR(addr, m); elapsed = 5; goto next_instr;

        op_E8: // INX
            X++; SET_NZ(X); elapsed = 2; goto next_instr;

        op_E9: // SBC #imm
            m = RD(pc++); goto sbc_common;

        op_EA: // NOP
            elapsed = 2; goto next_instr;

        op_EC: // CPX abs
            base = RD(pc++); base |= RD(pc++) << 8;
            m = RD(base); goto cpx_common_keep;

        op_ED: // SBC abs
            base = RD(pc++); base |= RD(pc++) << 8;
            m = RD(base); goto sbc_common;

        op_EE: // INC abs
            base = RD(pc++); base |= RD(pc++) << 8;
            m = RD(base) + 1; SET_NZ(m); WR(base, m); elapsed = 6; goto next_instr;

        op_EF: // BBS6
            addr = RD(pc++); m = RD(addr);
            {
                int8_t off = (int8_t)RD(pc++);
                elapsed = 5;
                if ((m & 0x40) != 0) {
                    uint16_t oldpc = pc; pc += off; elapsed += 1;
                    if (addressesSamePage(oldpc, pc)) elapsed += 1;
                }
            }
            goto next_instr;

        op_F0: // BEQ
            {
                int8_t off = (int8_t)RD(pc++);
                elapsed = 2;
                if (F_ZER()) { uint16_t o = pc; pc += off; elapsed = 3 + (((o ^ pc) & 0x0100) ? 1 : 0); }
            }
            goto next_instr;

        op_F1: // SBC (zp),Y
            m = RD(pc++);
            base = RD(m) | (RD((uint8_t)(m+1)) << 8);
            addr = base + Y;
            m = RD(addr);
            elapsed = 5 + ((addr ^ base) >> 8 & 1);
            goto sbc_common_keep_cycles;

        op_F2: // SBC (zp)
            m = RD(pc++);
            addr = RD(m) | (RD((uint8_t)(m+1)) << 8);
            m = RD(addr); elapsed = 5; goto sbc_common_keep_cycles;

        op_F5: // SBC zp,X
            addr = (uint8_t)(RD(pc++) + X); m = RD(addr); elapsed = 4; goto sbc_common_keep_cycles;

        op_F6: // INC zp,X
            addr = (uint8_t)(RD(pc++) + X); m = RD(addr) + 1; SET_NZ(m); WR(addr, m); elapsed = 6; goto next_instr;

        op_F7: // SMB7 zp
            addr = RD(pc++); m = RD(addr) | 0x80; WR(addr, m); elapsed = 5; goto next_instr;

        op_F8: // SED
            status |= DECIMAL; elapsed = 2; goto next_instr;

        op_F9: // SBC abs,Y
            base = RD(pc++); base |= RD(pc++) << 8;
            addr = base + Y;
            m = RD(addr);
            elapsed = 4 + ((addr ^ base) >> 8 & 1);
            goto sbc_common_keep_cycles;

        op_FA: // PLX
            sp++; X = (fast_read_page[0x01] ? fast_read_page[0x01][sp] : rd_fn(0x0100 + sp));
            SET_NZ(X); elapsed = 4; goto next_instr;

        op_FD: // SBC abs,X
            base = RD(pc++); base |= RD(pc++) << 8;
            addr = base + X;
            m = RD(addr);
            elapsed = 4 + ((addr ^ base) >> 8 & 1);
            goto sbc_common_keep_cycles;

        op_FE: // INC abs,X
            base = RD(pc++); base |= RD(pc++) << 8;
            addr = base + X; m = RD(addr) + 1; SET_NZ(m); WR(addr, m); elapsed = 7; goto next_instr;

        op_FF: // BBS7
            addr = RD(pc++); m = RD(addr);
            {
                int8_t off = (int8_t)RD(pc++);
                elapsed = 5;
                if ((m & 0x80) != 0) {
                    uint16_t oldpc = pc; pc += off; elapsed += 1;
                    if (addressesSamePage(oldpc, pc)) elapsed += 1;
                }
            }
            goto next_instr;

        // ---- helper labels ----

        // ADC: `m` already set; `elapsed` may already be partially set.
        adc_common:
            elapsed = 2;  // overridden by callers that pre-set elapsed
            goto adc_common_keep_cycles;
        adc_common_keep_cycles:
            if (F_DEC()) {
                elapsed += 1;
                unsigned lo = (A & 0x0F) + (m & 0x0F) + (F_CAR() ? 1 : 0);
                if (lo > 9) lo += 6;
                unsigned hi = (A >> 4) + (m >> 4) + ((lo > 0x0F) ? 1 : 0);
                if (hi > 9) hi += 6;
                A = (uint8_t)(((hi << 4) | (lo & 0x0F)) & 0xFF);
                if (hi > 0x0F) status |= CARRY; else status &= ~CARRY;
                if (hi & 0x08) status |= NEGATIVE; else status &= ~NEGATIVE;
                if (A == 0) status |= ZERO; else status &= ~ZERO;
                if ((~(A ^ m) & (A ^ (hi << 4)) & 0x80)) status |= OVERFLOW; else status &= ~OVERFLOW;
            } else {
                unsigned s = A + m + (F_CAR() ? 1 : 0);
                if (s > 0xFF) status |= CARRY; else status &= ~CARRY;
                A = (uint8_t)s;
                SET_NZ(A);
                if ((~(A ^ m) & (A ^ s) & 0x80)) status |= OVERFLOW; else status &= ~OVERFLOW;
            }
            goto next_instr;

        // SBC: same pattern.
        sbc_common:
            elapsed = 2;
            goto sbc_common_keep_cycles;
        sbc_common_keep_cycles:
            {
                unsigned s = A - m - (F_CAR() ? 0 : 1);
                if ((A ^ s) & (A ^ m) & 0x80) status |= OVERFLOW; else status &= ~OVERFLOW;
                if ((int)s >= 0) status |= CARRY; else status &= ~CARRY;
                if (F_DEC()) {
                    elapsed += 1;
                    int lo = (A & 0x0F) - (m & 0x0F) - (F_CAR() ? 0 : 1);
                    if (lo < 0) lo -= 6;
                    int hi = (A >> 4) - (m >> 4) - (lo < 0 ? 1 : 0);
                    if (hi < 0) hi -= 6;
                    A = (uint8_t)(((hi << 4) | (lo & 0x0F)) & 0xFF);
                } else {
                    A = (uint8_t)s;
                }
                SET_NZ(A);
            }
            goto next_instr;

        cmp_common:
            elapsed = 2;
            goto cmp_common_keep;
        cmp_common_keep:
            tmp = A - m;
            if (tmp < 0x100) status |= CARRY; else status &= ~CARRY;
            if ((tmp & 0xFF) == 0) status |= ZERO; else status &= ~ZERO;
            if (tmp & 0x80) status |= NEGATIVE; else status &= ~NEGATIVE;
            goto next_instr;

        cpy_common:
            elapsed = 3;
            goto cpy_common_keep;
        cpy_common_keep:
            tmp = Y - m;
            if (tmp < 0x100) status |= CARRY; else status &= ~CARRY;
            if ((tmp & 0xFF) == 0) status |= ZERO; else status &= ~ZERO;
            if (tmp & 0x80) status |= NEGATIVE; else status &= ~NEGATIVE;
            goto next_instr;

        cpx_common:
            elapsed = 3;
            goto cpx_common_keep;
        cpx_common_keep:
            tmp = X - m;
            if (tmp < 0x100) status |= CARRY; else status &= ~CARRY;
            if ((tmp & 0xFF) == 0) status |= ZERO; else status &= ~ZERO;
            if (tmp & 0x80) status |= NEGATIVE; else status &= ~NEGATIVE;
            goto next_instr;

        // ---- common instruction epilogue ----
        next_instr:
            cycleCount      += elapsed;
            cyclesRemaining -= (cycleMethod == CYCLE_COUNT) ? elapsed : 1;

            if (local_irq_timer > 0) {
                if (local_irq_timer < elapsed) {
                    local_irq_timer = 0;
                } else {
                    local_irq_timer -= elapsed;
                }
                if (local_irq_timer == 0) {
                    if (local_irq_gate == NULL || *local_irq_gate) {
                        local_irq_line = true;
                    }
                }
            }

            if (illegal) break;
            // loop
    }

    // ---- flush locals ----
    this->A  = A;
    this->X  = X;
    this->Y  = Y;
    this->sp = sp;
    this->pc = pc;
    this->status = status;
    this->waiting = local_waiting;
    this->illegalOpcode = illegal;
    this->illegalOpcodeSrc = opcode;  // only meaningful if illegal
    this->irq_line = local_irq_line;
    this->irq_timer = local_irq_timer;
}

#undef RD
#undef WR
#undef F_NEG
#undef F_OVF
#undef F_DEC
#undef F_INT
#undef F_ZER
#undef F_CAR
#undef SET_NZ

}