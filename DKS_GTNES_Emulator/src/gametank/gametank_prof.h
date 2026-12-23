#pragma once
#include <stdint.h>

#define GT_PROFILE 1
#define GT_PROFILE_INTERVAL_US 1000000LL

#if GT_PROFILE
namespace gametank {

enum GtCatchupSrc : uint8_t {
    GT_CS_LOOP   = 0,
    GT_CS_VDMA_R = 1,
    GT_CS_VDMA_W = 2,
    GT_CS_CTRL   = 3,
    GT_CS_BANK   = 4,
    GT_CS_TRIG   = 5,
    GT_CS_COUNT  = 6
};

struct GtProf {
    // Context flags (Core 1 only)
    bool in_cpu_run;
    uint8_t catchup_src;
    uint8_t last_rom_bank_seen;

    // Loop & frame pacing (Core 1)
    uint32_t loop_cnt;
    uint64_t loop_us_sum;
    uint32_t loop_us_max;
    uint64_t input_us_sum;
    uint64_t cpu_incl_host_cyc;
    uint64_t cpu_emu_cyc_sum;
    uint64_t wait_c0_us_sum;
    uint32_t wait_c0_us_max;
    uint64_t flush_call_us_sum;
    uint32_t flushes_sent;
    uint32_t flushes_throttled;

    // Blitter timing (Core 1)
    uint32_t blit_calls;
    uint32_t blit_zero_calls;
    uint64_t blit_host_cyc_total;
    uint64_t blit_in_cpu_host_cyc;
    uint64_t blit_in_loop_host_cyc;
    uint64_t blit_idle_host_cyc;
    uint64_t blit_active_host_cyc;
    uint32_t blit_max_call_host_cyc;
    uint32_t blit_src_calls[GT_CS_COUNT];
    uint64_t blit_src_host_cyc[GT_CS_COUNT];

    // Blitter workload & async-viability counters (Core 1)
    uint64_t blit_idle_6502_cyc;
    uint64_t blit_active_6502_cyc;
    uint32_t blit_triggers;
    uint64_t blit_trig_area;
    uint64_t blit_colorfill_cyc;
    uint64_t blit_gram_copy_cyc;
    uint64_t blit_pix_written;
    uint64_t blit_trans_skip;
    uint64_t blit_clipped;
    uint64_t blit_flip_x_cyc;
    uint64_t blit_flip_y_cyc;
    uint32_t blit_irq_count;
    uint32_t blit_mid_param_writes;
    uint32_t blit_mid_bank_writes;
    uint32_t blit_mid_ctrl_writes;

    // Bus / memory access counts (Core 1)
    uint32_t mem_sync_cnt;
    uint32_t mem_sync_jsr_cnt;
    uint32_t mem_read_cnt;
    uint32_t mem_rom_reads;
    uint32_t mem_ram_reads;
    uint32_t mem_ram_writes;
    uint32_t mem_vdma_reads;
    uint32_t mem_vdma_writes;
    uint32_t mem_acp_reads;
    uint32_t mem_acp_writes;
    uint32_t mem_bank_writes;
    uint32_t mem_ctrl_writes;
    uint32_t mem_via_writes;
    uint32_t mem_open_bus;
    uint32_t rom_bank_switches;
    uint32_t rom_sd_lazy_loads;
};

extern GtProf g_gt_prof;

} // namespace gametank
#endif
