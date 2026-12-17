/*
 * Anbernic RG34XX-SP (Allwinner H700 / H616 family) machine:
 * the Mali-G31 GPU, as far as the Linux panfrost driver drives it.
 *
 *   TYPE_RG_GPU   gpu@1800000, compatible "allwinner,sun50i-h616-mali",
 *                 "arm,mali-bifrost" (sun50i-h616.dtsi), interrupts "job",
 *                 "mmu", "gpu" = GIC SPI 95, 96, 97.
 *
 * The block exists only with -M rg34xxsp,gpu=on. The default is off, which
 * leaves the address range an unimplemented device exactly as before: this
 * model executes no shader, so a guest that renders through it shows clear
 * colours and nothing else (see "What is not here").
 *
 * What is here, each written from the code that uses it:
 *   - GPU control: ID and feature registers, soft/hard reset, the power
 *     registers of the shader cores, tiler and L2 cache, cache-clean and
 *     performance-counter commands (completion only), cycle counter and
 *     timestamp, the GPU interrupt group.
 *       Linux drivers/gpu/drm/panfrost/panfrost_gpu.c, panfrost_regs.h
 *   - MMU: eight address spaces (TRANSTAB, MEMATTR, LOCKADDR, COMMAND,
 *     FAULTSTATUS, FAULTADDRESS, STATUS, TRANSCFG), a walker for the page
 *     tables panfrost builds, page faults that stall the job until the
 *     driver has mapped the page or switched the address space off.
 *       panfrost_mmu.c, drivers/iommu/io-pgtable-arm.c (ARM_MALI_LPAE)
 *   - Job manager: three job slots with HEAD/TAIL/AFFINITY/CONFIG/COMMAND/
 *     STATUS and the _NEXT set, start, soft stop, hard stop, the JOB
 *     interrupt group and JS_STATE. A started chain is walked through GPU
 *     memory header by header.
 *       panfrost_job.c
 *   - Jobs: "null", "write value" and "cache flush" are carried out.
 *     A "fragment" job writes the clear colour of every render target whose
 *     descriptor asks for untouched tiles to be written (linear or 16x16
 *     u-interleaved layout, 8-bit RGBA family). Descriptor layouts were read
 *     from Mesa (MIT), src/panfrost/genxml/v7.xml and src/panfrost/lib/
 *     pan_desc.c, pan_clear.c of release 25.2.8 (the version in the image);
 *     no Mesa text or table is copied, the offsets are restated as
 *     constants below.
 *
 * What is not here:
 *   - No shader ever runs. Vertex, tiler, compute, geometry and fused jobs
 *     complete as DONE without touching memory; a fragment job draws no
 *     geometry and runs no pre-frame (preload) shader. The counters
 *     "jobs-not-executed", "frames-geometry-dropped" and
 *     "frames-preload-dropped" say how often that happened.
 *   - No AFBC: AFBC_FEATURES reports the option as absent (see there).
 *   - No depth/stencil writeback, no CRC (transaction elimination) buffer,
 *     no performance counter dump, no protected mode, no real timing.
 *   - The block ignores its clock gate, reset line and power domain: the
 *     driver soft-resets the GPU after every runtime resume anyway
 *     (panfrost_device_runtime_resume() -> panfrost_device_reset()).
 *
 * Written from the driver at torvalds/linux 97d73c8. "inferred:" marks what
 * no open source states and says what it was deduced from. Desk work:
 * nothing here was compared with real hardware.
 *
 * Copyright (c) 2026 The ReduxOS project
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/bitops.h"
#include "qemu/bswap.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "hw/core/boards.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/resettable.h"
#include "hw/core/sysbus.h"
#include "hw/misc/unimp.h"
#include "migration/vmstate.h"
#include "system/address-spaces.h"
#include "system/dma.h"
#include "system/cpu-timers.h"
#include "system/runstate.h"
#include "exec/icount.h"
#include "hw/arm/rg34xxsp.h"
#include "rg34xxsp-gpu-render.h"

OBJECT_DECLARE_SIMPLE_TYPE(RgGpuState, RG_GPU)

#define RG_GPU_BASE             0x01800000  /* reg = <0x1800000 0x40000> */
#define RG_GPU_MMIO_SIZE        0x40000
#define RG_GPU_SPI_JOB          95          /* interrupts, "job" */
#define RG_GPU_SPI_MMU          96          /* "mmu" */
#define RG_GPU_SPI_GPU          97          /* "gpu" */

/* ---- registers: panfrost_regs.h ---- */

#define GPU_ID                  0x000
#define GPU_L2_FEATURES         0x004
#define GPU_CORE_FEATURES       0x008
#define GPU_TILER_FEATURES      0x00c
#define GPU_MEM_FEATURES        0x010
#define GPU_MMU_FEATURES        0x014
#define GPU_AS_PRESENT          0x018
#define GPU_JS_PRESENT          0x01c
#define GPU_INT_RAWSTAT         0x020
#define GPU_INT_CLEAR           0x024
#define GPU_INT_MASK            0x028
#define GPU_INT_STAT            0x02c
#define   GPU_IRQ_FAULT                 BIT(0)
#define   GPU_IRQ_RESET_COMPLETED       BIT(8)
#define   GPU_IRQ_POWER_CHANGED         BIT(9)
#define   GPU_IRQ_POWER_CHANGED_ALL     BIT(10)
#define   GPU_IRQ_PERFCNT_SAMPLE_COMPLETED BIT(16)
#define   GPU_IRQ_CLEAN_CACHES_COMPLETED BIT(17)
#define GPU_CMD                 0x030
#define   GPU_CMD_SOFT_RESET            1
#define   GPU_CMD_HARD_RESET            2
#define   GPU_CMD_PERFCNT_CLEAR         3
#define   GPU_CMD_PERFCNT_SAMPLE        4
#define   GPU_CMD_CYCLE_COUNT_START     5
#define   GPU_CMD_CYCLE_COUNT_STOP      6
#define   GPU_CMD_CLEAN_CACHES          7
#define   GPU_CMD_CLEAN_INV_CACHES      8
#define GPU_STATUS              0x034
#define GPU_LATEST_FLUSH_ID     0x038
#define GPU_FAULT_STATUS        0x03c
#define GPU_FAULT_ADDRESS_LO    0x040
#define GPU_FAULT_ADDRESS_HI    0x044
#define GPU_AFBC_FEATURES       0x04c
#define GPU_PWR_KEY             0x050
#define GPU_PWR_OVERRIDE0       0x054
#define GPU_PWR_OVERRIDE1       0x058
#define GPU_PERFCNT_BASE_LO     0x060
#define GPU_PRFCNT_MMU_L2_EN    0x07c
#define GPU_CYCLE_COUNT_LO      0x090
#define GPU_CYCLE_COUNT_HI      0x094
#define GPU_TIMESTAMP_LO        0x098
#define GPU_TIMESTAMP_HI        0x09c
#define GPU_THREAD_MAX_THREADS  0x0a0
#define GPU_THREAD_MAX_WORKGROUP_SIZE 0x0a4
#define GPU_THREAD_MAX_BARRIER_SIZE 0x0a8
#define GPU_THREAD_FEATURES     0x0ac
#define GPU_TEXTURE_FEATURES0   0x0b0
#define GPU_TEXTURE_FEATURES3   0x0bc
#define GPU_JS_FEATURES0        0x0c0
#define GPU_SHADER_PRESENT_LO   0x100
#define GPU_TILER_PRESENT_LO    0x110
#define GPU_L2_PRESENT_LO       0x120
#define SHADER_READY_LO         0x140
#define TILER_READY_LO          0x150
#define L2_READY_LO             0x160
#define SHADER_PWRON_LO         0x180
#define TILER_PWRON_LO          0x190
#define L2_PWRON_LO             0x1a0
#define SHADER_PWROFF_LO        0x1c0
#define TILER_PWROFF_LO         0x1d0
#define L2_PWROFF_LO            0x1e0
#define SHADER_PWRTRANS_LO      0x200
#define L2_PWRTRANS_HI          0x224
#define SHADER_PWRACTIVE_LO     0x240
#define TILER_PWRACTIVE_LO      0x250
#define L2_PWRACTIVE_LO         0x260
#define GPU_COHERENCY_FEATURES  0x300
#define GPU_COHERENCY_ENABLE    0x304
#define GPU_THREAD_TLS_ALLOC    0x310
#define GPU_JM_CONFIG           0xf00
#define GPU_SHADER_CONFIG       0xf04
#define GPU_TILER_CONFIG        0xf08
#define GPU_L2_MMU_CONFIG       0xf0c

#define JOB_INT_RAWSTAT         0x1000
#define JOB_INT_CLEAR           0x1004
#define JOB_INT_MASK            0x1008
#define JOB_INT_STAT            0x100c
#define JOB_INT_JS_STATE        0x1010
#define JOB_INT_THROTTLE        0x1014
#define JS_BASE                 0x1800
#define JS_SLOT_STRIDE          0x80
#define   JS_HEAD_LO            0x00
#define   JS_HEAD_HI            0x04
#define   JS_TAIL_LO            0x08
#define   JS_TAIL_HI            0x0c
#define   JS_AFFINITY_LO        0x10
#define   JS_AFFINITY_HI        0x14
#define   JS_CONFIG             0x18
#define   JS_XAFFINITY          0x1c
#define   JS_COMMAND            0x20
#define   JS_STATUS             0x24
#define   JS_HEAD_NEXT_LO       0x40
#define   JS_HEAD_NEXT_HI       0x44
#define   JS_AFFINITY_NEXT_LO   0x50
#define   JS_AFFINITY_NEXT_HI   0x54
#define   JS_CONFIG_NEXT        0x58
#define   JS_XAFFINITY_NEXT     0x5c
#define   JS_COMMAND_NEXT       0x60
#define   JS_FLUSH_ID_NEXT      0x70
#define JS_CONFIG_JOB_CHAIN_FLAG        BIT(11)
#define JS_CONFIG_DISABLE_DESCRIPTOR_WR_BK BIT(15)
#define JS_COMMAND_NOP          0
#define JS_COMMAND_START        1
#define JS_COMMAND_SOFT_STOP    2
#define JS_COMMAND_HARD_STOP    3
#define JS_COMMAND_SOFT_STOP_0  4
#define JS_COMMAND_HARD_STOP_0  5
#define JS_COMMAND_SOFT_STOP_1  6
#define JS_COMMAND_HARD_STOP_1  7

#define MMU_INT_RAWSTAT         0x2000
#define MMU_INT_CLEAR           0x2004
#define MMU_INT_MASK            0x2008
#define MMU_INT_STAT            0x200c
#define MMU_BASE                0x2400
#define MMU_AS_STRIDE           0x40
#define   AS_TRANSTAB_LO        0x00
#define   AS_TRANSTAB_HI        0x04
#define   AS_MEMATTR_LO         0x08
#define   AS_MEMATTR_HI         0x0c
#define   AS_LOCKADDR_LO        0x10
#define   AS_LOCKADDR_HI        0x14
#define   AS_COMMAND            0x18
#define   AS_FAULTSTATUS        0x1c
#define   AS_FAULTADDRESS_LO    0x20
#define   AS_FAULTADDRESS_HI    0x24
#define   AS_STATUS             0x28
#define   AS_TRANSCFG_LO        0x30
#define   AS_TRANSCFG_HI        0x34
#define   AS_FAULTEXTRA_LO      0x38
#define   AS_FAULTEXTRA_HI      0x3c
#define AS_COMMAND_NOP          0
#define AS_COMMAND_UPDATE       1
#define AS_COMMAND_LOCK         2
#define AS_COMMAND_UNLOCK       3
#define AS_COMMAND_FLUSH_PT     4
#define AS_COMMAND_FLUSH_MEM    5
#define AS_TRANSTAB_LPAE_ADRMODE_IDENTITY 2
#define AS_TRANSTAB_LPAE_ADRMODE_TABLE  3
#define AS_TRANSCFG_ADRMODE_LEGACY      0
#define AS_TRANSCFG_ADRMODE_UNMAPPED    1
#define AS_TRANSCFG_ADRMODE_IDENTITY    2
#define AS_TRANSCFG_ADRMODE_AARCH64_4K  6
#define AS_FAULTSTATUS_ACCESS_TYPE_READ  (2 << 8)
#define AS_FAULTSTATUS_ACCESS_TYPE_WRITE (3 << 8)

/* panfrost_device.h enum drm_panfrost_exception_type */
#define EXC_DONE                0x01
#define EXC_STOPPED             0x03
#define EXC_TERMINATED          0x04
#define EXC_ACTIVE              0x08
#define EXC_JOB_CONFIG_FAULT    0x40
#define EXC_DATA_INVALID_FAULT  0x58
#define EXC_TRANSLATION_FAULT_0 0xc0
#define EXC_PERM_FAULT_0        0xc8

/*
 * ---- what the model answers as a Mali-G31 ----
 *
 * GPU_ID: product in bits 31:16, revision in 15:0 (panfrost_gpu_init_features()).
 * The driver's table has g31 as 0x7003 and compares under the mask 0xf00f for
 * Bifrost (gpu_models[], panfrost_model_cmp()); Mesa has the same 0x7003
 * (src/panfrost/lib/pan_props.c, BIFROST_MODEL(0x7003, "G31")).
 * inferred: the masked-out middle bits 0x09, giving 0x7093, and revision 0
 * (r0p0), are taken from memory of publicly posted panfrost boot lines for
 * G31 boards ("mali-g31 id 0x7093 major 0x0 minor 0x0 status 0x0"); no such
 * log could be fetched from here to cite. The driver and Mesa do not care.
 */
#define RG_GPU_ID_VALUE         0x70930000
/*
 * inferred: L2, tiler, memory and MMU features are the values remembered from
 * the same public G31 boot lines ("Features: L2:0x07110206 Shader:0x00000000
 * Tiler:0x00000209 Mem:0x1 MMU:0x00002821 AS:0xff JS:0x7"), uncited.
 * What depends on them: MMU bits 15:8 = 40 physical address bits becomes the
 * DMA mask (panfrost_gpu_init()), bits 7:0 = 33 virtual bits the page-table
 * input size (panfrost_mmu_ctx_create()); tiler bits 11:8 = 2 hierarchy
 * levels, which Mesa requires to be at least 2 (pan_jm.c
 * jm_emit_tiler_desc()). AS_PRESENT 0xff: eight address spaces. JS_PRESENT
 * 0x7: the three slots the driver uses (NUM_JOB_SLOTS).
 */
#define RG_GPU_L2_FEATURES      0x07110206
#define RG_GPU_TILER_FEATURES   0x00000209
#define RG_GPU_MEM_FEATURES     0x00000001
#define RG_GPU_MMU_FEATURES     0x00002821
#define RG_GPU_NUM_AS           8
#define RG_GPU_NUM_JS           3
/*
 * Present masks. inferred: two shader cores, because the H616 family's GPU is
 * commonly described as a Mali-G31 MP2 (remembered, uncited); one tiler and one
 * L2 cache, the only arrangement the driver handles without its "core
 * group" path (panfrost_get_core_mask()). No core stacks.
 */
#define RG_GPU_SHADER_PRESENT   0x3
#define RG_GPU_TILER_PRESENT    0x1
#define RG_GPU_L2_PRESENT       0x1
/*
 * Thread registers. THREAD_MAX_THREADS 512: Mesa's comment "G31 is 512"
 * (src/panfrost/lib/kmod/panfrost_kmod.c, where it supplies defaults for
 * GPUs whose register reads 0). inferred: work-group and barrier size the
 * same; THREAD_FEATURES and THREAD_TLS_ALLOC 0, for which Mesa takes its own
 * defaults (same file, pan_props.c pan_query_thread_tls_alloc()).
 */
#define RG_GPU_MAX_THREADS      512
/*
 * TEXTURE_FEATURES0: one bit per compressed format the hardware samples
 * (Mesa pan_props.c pan_query_compressed_formats()). inferred: 0x00fe001e
 * (ETC2/EAC and ASTC LDR, no S3TC/BPTC) is a remembered value, uncited. The
 * model samples no texture at all, so the value only shapes what Mesa
 * offers. Registers 1 to 3 read 0; Mesa does not use them.
 */
#define RG_GPU_TEXTURE_FEATURES0 0x00fe001e
/*
 * AFBC_FEATURES: a non-zero value means the AFBC option is absent (Mesa
 * pan_props.c pan_query_afbc()). A real G31 may well have it; the model has
 * no AFBC encoder, so it reports the option as absent and Mesa then never
 * hands it an AFBC render target. A deliberate difference from hardware.
 */
#define RG_GPU_AFBC_FEATURES    0x1
/*
 * JS_FEATURES: job types each slot takes. The driver only stores them
 * (panfrost_gpu_init_features()). inferred: 0x20e / 0x1fe / 0x7e, remembered
 * from dumps of other Mali job managers, uncited: bit n = job type n, slot 0
 * takes fragment jobs (type 9), slot 1 the vertex/tiler/compute family, which
 * is how the driver assigns them (panfrost_job_get_slot()).
 */
static const uint32_t rg_gpu_js_features[RG_GPU_NUM_JS] = { 0x20e, 0x1fe, 0x7e };
/* COHERENCY_FEATURES: BIT(COHERENCY_ACE_LITE), the driver's own default for GPUs without the register */
#define RG_GPU_COHERENCY_FEATURES 0x1

/* ---- descriptor layouts: Mesa 25.2.8 src/panfrost/genxml/v7.xml (word = 32 bits) ---- */

/* "Job Header": word 0 exception status, word 4 bit 0 "Is 64b", bits 7:1 type, words 6-7 next */
#define JOB_HDR_EXCEPTION       0x00
#define JOB_HDR_FLAGS           0x10
#define JOB_HDR_NEXT            0x18
#define JOB_HDR_SIZE            0x20
enum {
    JOB_TYPE_NOT_STARTED = 0, JOB_TYPE_NULL = 1, JOB_TYPE_WRITE_VALUE = 2,
    JOB_TYPE_CACHE_FLUSH = 3, JOB_TYPE_COMPUTE = 4, JOB_TYPE_VERTEX = 5,
    JOB_TYPE_GEOMETRY = 6, JOB_TYPE_TILER = 7, JOB_TYPE_FUSED = 8,
    JOB_TYPE_FRAGMENT = 9, JOB_TYPE_INDEXED_VERTEX = 10, JOB_TYPE_COUNT
};
/* "Write Value Job Payload" after the header: address, type, immediate */
#define WV_ADDRESS              0x20
#define WV_TYPE                 0x28
#define WV_IMMEDIATE            0x30
enum {
    WV_CYCLE_COUNTER = 1, WV_SYSTEM_TIMESTAMP = 2, WV_ZERO = 3,
    WV_IMMEDIATE8 = 4, WV_IMMEDIATE16 = 5, WV_IMMEDIATE32 = 6, WV_IMMEDIATE64 = 7,
};
/*
 * "Fragment Job Payload" after the header: bounds in 16-pixel tiles
 * (pan_desc.c pan_emit_fragment_job_payload(), MALI_TILE_SHIFT 4), then the
 * framebuffer descriptor's address with tag bits in the low six bits (the
 * descriptor is 64-byte aligned).
 */
#define FRAG_BOUND_MIN          0x20
#define FRAG_BOUND_MAX          0x24
#define FRAG_FRAMEBUFFER        0x28
#define FBD_TAG_MASK            0x3fULL
/* "Framebuffer Parameters" (64 bytes) + "Framebuffer Padding" (64 bytes) */
#define FBD_W0                  0x00    /* pre frame 0 [2:0], pre frame 1 [5:3], post frame [8:6] */
#define FBD_SIZE                0x20    /* width - 1 [15:0], height - 1 [31:16] */
#define FBD_W11                 0x2c    /* render target count - 1 [22:19] */
#define FBD_W12                 0x30    /* has ZS/CRC extension [21] */
#define FBD_TILER               0x38
#define FBD_BYTES               0x80
#define FBD_ZS_CRC_EXT_BYTES    0x40
/* "RGB Render Target" (64 bytes) */
#define RT_W0                   0x00    /* YUV enable [24], internal format [31:26] */
#define RT_W1                   0x04    /* write enable [0], writeback format [7:3], block format
                                           [11:8], MSAA [13:12], swizzle [27:16], clean pixel write [31] */
#define RT_BASE                 0x20
#define RT_ROW_STRIDE           0x28
#define RT_CLEAR0               0x30
#define RT_BYTES                0x40
#define RT_INTERNAL_R8G8B8A8    1       /* "Color Buffer Internal Format" */
#define RT_WRITEBACK_R8G8B8A8   19      /* "Color Format" */
#define RT_BLOCK_TILED_U        1       /* "Block Format": 16x16 block u-interleaved */
#define RT_BLOCK_LINEAR         2
#define RT_MSAA_SINGLE          0
#define RT_MSAA_AVERAGE         1

typedef struct RgGpuSlot {
    uint64_t head, tail, affinity;
    uint32_t config, xaffinity, status;
    uint64_t head_next, affinity_next;
    uint32_t config_next, xaffinity_next, command_next, flush_id_next;
    bool active;                /* a chain is in the slot (JS_STATE bit js) */
    bool stalled;               /* ... waiting for the driver after a page fault */
    bool hung;                  /* ... and will never finish (test property "hang-jobs") */
    bool finish_due;            /* the chain ran; it ends when the timer fires (finish_status) */
    uint32_t finish_status;
    QEMUTimer *timer;
    RgGpuState *gpu;
} RgGpuSlot;

typedef struct RgGpuAs {
    uint64_t transtab, memattr, lockaddr, transcfg;     /* as written */
    uint64_t cur_transtab, cur_transcfg;                /* as of the last AS_COMMAND_UPDATE */
    uint32_t faultstatus;
    uint64_t faultaddress;
} RgGpuAs;

#define RG_GPU_CENSUS_SHADERS    32
#define RG_GPU_CENSUS_TEXTURES   16
#define RG_GPU_CENSUS_EQUATIONS  8

typedef struct RgGpuShaderSeen {
    uint64_t va, first[2];      /* where it was last seen, and its first 16 bytes (the first clause's start) */
    uint32_t uses;
    uint16_t attributes, varyings, textures, samplers;
    bool fragment;
} RgGpuShaderSeen;

typedef struct RgGpuTextureSeen {
    uint32_t word0, word2, uses;        /* "Texture" words 0 and 2: dimension, format, layout, levels */
    uint16_t width, height;             /* the largest seen */
} RgGpuTextureSeen;

struct RgGpuState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    MemoryRegion *dma_mr;
    AddressSpace dma_as;
    qemu_irq irq_job, irq_mmu, irq_gpu;

    uint32_t gpu_rawstat, gpu_mask;
    uint32_t job_rawstat, job_mask, job_throttle;
    uint32_t mmu_rawstat, mmu_mask;
    uint32_t shader_ready, tiler_ready, l2_ready;
    uint32_t pwr_override[2];
    uint32_t perfcnt[8];        /* 0x60 .. 0x7c: storage */
    uint32_t config[4];         /* 0xf00 .. 0xf0c: storage */
    uint32_t coherency_enable;
    uint32_t flush_id;
    bool cycle_running;
    int64_t cycle_start_ns;     /* virtual time the counter was last started */
    uint64_t cycle_base;        /* cycles counted before that */
    RgGpuSlot slot[RG_GPU_NUM_JS];
    RgGpuAs as[RG_GPU_NUM_AS];

    /* properties */
    uint32_t job_ns;
    uint32_t clock_hz;
    uint32_t hang_jobs;
    bool freeze_clock;          /* guest time stands still while a chain runs */
    uint32_t job_time_max_ms;   /* ... and the chain then takes its host time, at most this, of guest time */
    uint32_t host_delay_us;     /* test aid: host time each chain takes on top */
    bool render_on;             /* property "render": execute draw calls (rg34xxsp-gpu-decode.c and friends) */
    RgGpuRender *render;

    /* counters for a test, not hardware (QOM, read only) */
    uint32_t stat_resets;
    uint32_t stat_started[RG_GPU_NUM_JS], stat_done[RG_GPU_NUM_JS], stat_faulted[RG_GPU_NUM_JS];
    uint32_t stat_stopped[RG_GPU_NUM_JS];
    uint32_t stat_jobs[JOB_TYPE_COUNT];
    uint32_t stat_not_executed, stat_hung;
    uint32_t stat_mmu_faults, stat_pages_walked, stat_as_updates;
    uint32_t stat_frames, stat_frames_cleared, stat_frames_geometry, stat_frames_preload;
    uint32_t stat_rt_unsupported, stat_clear_pixels_lo, stat_feature_reads;
    uint32_t last_rt_base, last_rt_info, last_clear;

    /* what the dropped draw calls asked for: QOM "census" (rg_gpu_census_draw()) */
    bool probing;               /* a census read: a missing page raises nothing */
    uint32_t census_mode[16], census_index[4], census_blend[4];
    uint64_t census_indices;
    RgGpuShaderSeen census_shader[RG_GPU_CENSUS_SHADERS];
    RgGpuTextureSeen census_texture[RG_GPU_CENSUS_TEXTURES];
    uint32_t census_equation[RG_GPU_CENSUS_EQUATIONS];
};

/* ---- interrupts ---- */

static void rg_gpu_update_irq(RgGpuState *s)
{
    qemu_set_irq(s->irq_gpu, !!(s->gpu_rawstat & s->gpu_mask));
    qemu_set_irq(s->irq_job, !!(s->job_rawstat & s->job_mask));
    qemu_set_irq(s->irq_mmu, !!(s->mmu_rawstat & s->mmu_mask));
}

/* ---- cycle counter and timestamp ---- */

/*
 * panfrost_cycle_counter_get()/_put() start and stop the counter with
 * GPU_CMD; panfrost_cycle_counter_read() reads HI, LO, HI.
 * inferred: the counter advances at the GPU core clock; the model uses the
 * fixed "clock-hz" property (default 648 MHz, the top entry of the board DT's
 * GPU operating points) over virtual time and does not follow the clock unit.
 */
static uint64_t rg_gpu_cycles(RgGpuState *s)
{
    uint64_t c = s->cycle_base;

    if (s->cycle_running) {
        c += muldiv64(qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) - s->cycle_start_ns,
                      s->clock_hz, NANOSECONDS_PER_SECOND);
    }
    return c;
}

/* inferred: TIMESTAMP runs always, at the same rate (panfrost_timestamp_read() only reads it) */
static uint64_t rg_gpu_timestamp(RgGpuState *s)
{
    return muldiv64(qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL), s->clock_hz, NANOSECONDS_PER_SECOND);
}

/* ---- MMU: translation and GPU-virtual memory access ---- */

enum { RG_GPU_MEM_OK, RG_GPU_MEM_FAULT, RG_GPU_MEM_DEAD };

static bool rg_gpu_phys_read64(RgGpuState *s, uint64_t pa, uint64_t *val)
{
    uint64_t v;

    if (dma_memory_read(&s->dma_as, pa, &v, 8, MEMTXATTRS_UNSPECIFIED) != MEMTX_OK) {
        return false;
    }
    *val = le64_to_cpu(v);
    return true;
}

/*
 * Record a page fault as panfrost_mmu_irq_handler_thread() reads it:
 * AS_FAULTSTATUS bits 7:0 exception type ("(exception_type & 0xF8) == 0xC0"
 * is a translation fault, the only kind the driver tries to resolve), bits
 * 9:8 access type, bits 31:16 source id; AS_FAULTADDRESS the address;
 * MMU_INT_RAWSTAT bit <as> ("page fault"; bit <as + 16> would be a bus
 * error, which the model never raises).
 * inferred: the low bits of the type are the table level the walk stopped
 * at (the names DRM_PANFROST_EXCEPTION_TRANSLATION_FAULT_0.._3); source id 0.
 */
static void rg_gpu_mmu_fault(RgGpuState *s, unsigned as, uint64_t va, uint32_t type, bool write)
{
    if (s->probing) {
        return;
    }
    s->as[as].faultstatus = type | (write ? AS_FAULTSTATUS_ACCESS_TYPE_WRITE
                                          : AS_FAULTSTATUS_ACCESS_TYPE_READ);
    s->as[as].faultaddress = va;
    s->mmu_rawstat |= BIT(as);
    s->stat_mmu_faults++;
    rg_gpu_update_irq(s);
}

/*
 * One page of GPU virtual address space -> bus address.
 *
 * The tables are the ones drivers/iommu/io-pgtable-arm.c builds for
 * ARM_MALI_LPAE (panfrost_mmu_ctx_create() without the AARCH64 quirk, which
 * the "allwinner,sun50i-h616-mali" entry does not set):
 *   - AS_TRANSTAB = table address | READ_INNER | ADRMODE_TABLE (3 in bits 1:0)
 *     (arm_mali_lpae_alloc_pgtable()); AS_TRANSCFG = ADRMODE_LEGACY
 *     (mmu_cfg_init_mali_lpae()), so the mode comes from TRANSTAB;
 *   - always four levels of 512 entries from level 0, 4 KiB granule ("Mali
 *     seems to need a full 4-level table regardless of IAS");
 *   - entry bits 1:0: 3 = table (levels 0 to 2), 1 = block or page at ANY
 *     level including the last (iopte_leaf(), arm_lpae_init_pte());
 *     address in bits 47:12 (ARM_LPAE_PTE_ADDR_MASK);
 *   - bit 6 read permission, bit 7 write permission (arm_lpae_prot_to_pte(),
 *     ARM_LPAE_PTE_HAP_READ/WRITE).
 * The AArch64 format (TRANSCFG mode 6, used by the driver only with
 * GPU_QUIRK_FORCE_AARCH64_PGTABLE) differs in the last-level type (3) and the
 * permission bits and is not modelled: such an address space reads as
 * unmapped and is reported once per update.
 * The registers take effect at AS_COMMAND_UPDATE (panfrost_mmu_enable()
 * writes them and then the command), so the walk uses the latched copies.
 */
static int rg_gpu_translate(RgGpuState *s, unsigned as, uint64_t va, bool write, uint64_t *pa)
{
    RgGpuAs *a = &s->as[as];
    unsigned mode = a->cur_transcfg & 0xf;
    uint64_t table, pte;
    int lvl;

    if (mode == AS_TRANSCFG_ADRMODE_LEGACY) {
        mode = a->cur_transtab & 3;
        if (mode == AS_TRANSTAB_LPAE_ADRMODE_IDENTITY) {
            *pa = va;
            return RG_GPU_MEM_OK;
        }
        if (mode != AS_TRANSTAB_LPAE_ADRMODE_TABLE) {
            return RG_GPU_MEM_DEAD;     /* panfrost_mmu_disable(): TRANSTAB 0 */
        }
    } else if (mode == AS_TRANSCFG_ADRMODE_IDENTITY) {
        *pa = va;
        return RG_GPU_MEM_OK;
    } else {
        return RG_GPU_MEM_DEAD;         /* UNMAPPED, or a format that is not modelled */
    }

    if (va >> 48) {
        rg_gpu_mmu_fault(s, as, va, EXC_TRANSLATION_FAULT_0, write);
        return RG_GPU_MEM_FAULT;
    }
    table = a->cur_transtab & 0x0000fffffffff000ULL;
    for (lvl = 0; lvl < 4; lvl++) {
        unsigned idx = (va >> (39 - 9 * lvl)) & 0x1ff;

        if (!rg_gpu_phys_read64(s, table + idx * 8, &pte)) {
            pte = 0;
        }
        if ((pte & 3) == 1) {
            uint64_t span = 1ULL << (39 - 9 * lvl);

            if (!(pte & (write ? BIT(7) : BIT(6)))) {
                rg_gpu_mmu_fault(s, as, va, EXC_PERM_FAULT_0 + lvl, write);
                return RG_GPU_MEM_FAULT;
            }
            *pa = ((pte & 0x0000fffffffff000ULL) & ~(span - 1)) | (va & (span - 1));
            s->stat_pages_walked++;
            return RG_GPU_MEM_OK;
        }
        if ((pte & 3) != 3 || lvl == 3) {
            break;
        }
        table = pte & 0x0000fffffffff000ULL;
    }
    rg_gpu_mmu_fault(s, as, va, EXC_TRANSLATION_FAULT_0 + lvl, write);
    return RG_GPU_MEM_FAULT;
}

static int rg_gpu_mem_rw(RgGpuState *s, unsigned as, uint64_t va, void *buf, size_t len, bool write)
{
    uint8_t *p = buf;

    while (len) {
        size_t n = MIN(len, 0x1000 - (va & 0xfff));
        uint64_t pa;
        int r = rg_gpu_translate(s, as, va, write, &pa);

        if (r != RG_GPU_MEM_OK) {
            return r;
        }
        if (dma_memory_rw(&s->dma_as, pa, p, n, write ? DMA_DIRECTION_FROM_DEVICE : DMA_DIRECTION_TO_DEVICE,
                          MEMTXATTRS_UNSPECIFIED) != MEMTX_OK) {
            /* a table entry that points outside memory: the guest's error */
            qemu_log_mask(LOG_GUEST_ERROR, "rg34xxsp-gpu: AS%u VA 0x%" PRIx64 " maps to bad bus address 0x%"
                          PRIx64 "\n", as, va, pa);
            if (!write) {
                memset(p, 0, n);
            }
        }
        va += n;
        p += n;
        len -= n;
    }
    return RG_GPU_MEM_OK;
}

/* ---- jobs ---- */

/*
 * A fragment job. The model has no rasteriser, so the only thing it can do
 * truthfully is what the hardware does with a tile no primitive touches:
 * the tile buffer holds the clear value, and the tile is written back only
 * when the render target's "Clean Pixel Write Enable" is set (pan_desc.c
 * rt_clean_pixel_write(): set when the attachment is cleared). Tiles of a
 * target without that bit are left as they are.
 *   - the clear value is the tile-buffer word Mesa packs in pan_clear.c
 *     pan_pack_color(): for internal format R8G8B8A8, red in bits 7:0, green
 *     15:8, blue 23:16, alpha 31:24;
 *   - writeback format R8G8B8A8 stores four bytes per pixel; the 12-bit
 *     swizzle names, three bits per stored byte from byte 0 up, which
 *     channel goes there (0 R, 1 G, 2 B, 3 A, 4 zero, 5 one: v7.xml "Channel",
 *     get_rt_formats() with pan_invert_swizzle()).
 *     inferred: that reading of the swizzle is deduced from how Mesa fills
 *     it for B8G8R8A8/B8G8R8X8, the formats of this board's planes;
 *   - "Linear": pixel (x, y) at base + y * row stride + 4 * x.
 *     "Tiled U-Interleaved": 16x16 blocks stored one after the other, a row of
 *     blocks every "row stride" bytes, pixels reordered inside a block
 *     (src/panfrost/shared/pan_tiling.c); a uniform block needs no
 *     reordering, whole blocks are written.
 * Anything else (other formats, AFBC, YUV, layered MSAA) is counted in
 * "rt-unsupported", logged with -d unimp and not written. Depth/stencil
 * targets and the CRC buffer are not written. A frame whose descriptor has a
 * tiler context has geometry the model drops ("frames-geometry-dropped");
 * one with a pre-frame shader (Mesa's preload of an uncleared target) has
 * that dropped ("frames-preload-dropped").
 */
static int rg_gpu_fragment_job(RgGpuState *s, unsigned as, uint64_t job)
{
    uint32_t bounds[2], fb[FBD_BYTES / 4], rt[RT_BYTES / 4];
    uint64_t fbd, rtd;
    unsigned width, height, rt_count, i, wrote = 0;
    unsigned x0, y0, x1, y1;
    bool rendered = false;
    int r;

    r = rg_gpu_mem_rw(s, as, job + FRAG_BOUND_MIN, bounds, sizeof(bounds), false);
    if (r == RG_GPU_MEM_OK) {
        r = rg_gpu_mem_rw(s, as, job + FRAG_FRAMEBUFFER, &fbd, sizeof(fbd), false);
    }
    if (r != RG_GPU_MEM_OK) {
        return r;
    }
    fbd = le64_to_cpu(fbd) & ~FBD_TAG_MASK;
    r = rg_gpu_mem_rw(s, as, fbd, fb, sizeof(fb), false);
    if (r != RG_GPU_MEM_OK) {
        return r;
    }
    for (i = 0; i < ARRAY_SIZE(fb); i++) {
        fb[i] = le32_to_cpu(fb[i]);
    }
    width = extract32(fb[FBD_SIZE / 4], 0, 16) + 1;
    height = extract32(fb[FBD_SIZE / 4], 16, 16) + 1;
    rt_count = extract32(fb[FBD_W11 / 4], 19, 4) + 1;
    rtd = fbd + FBD_BYTES + (fb[FBD_W12 / 4] & BIT(21) ? FBD_ZS_CRC_EXT_BYTES : 0);
    /* tile bounds, inclusive, 12 bits each */
    x0 = extract32(le32_to_cpu(bounds[0]), 0, 12) * 16;
    y0 = extract32(le32_to_cpu(bounds[0]), 16, 12) * 16;
    x1 = MIN((extract32(le32_to_cpu(bounds[1]), 0, 12) + 1) * 16, width);
    y1 = MIN((extract32(le32_to_cpu(bounds[1]), 16, 12) + 1) * 16, height);

    /*
     * Geometry: the primitives the vertex/tiler jobs left for this tiler
     * context are rasterised and the target written by the renderer
     * (rg34xxsp-gpu-raster.c). RG_RENDER_NONE: nothing was kept (every draw
     * dropped, or "render" off) or the target is one it cannot write; then
     * the clear path below applies as before.
     */
    if (s->render_on) {     /* also without a tiler context: a cleared depth/stencil target (raster.c) */
        r = rg_gpu_render_frame(s->render, as, job);
        if (r == RG_RENDER_OK) {
            rendered = true;
        } else if (r != RG_RENDER_NONE) {
            return r;
        }
    }

    for (i = 0; i < rt_count && !rendered; i++) {
        uint32_t w0, w1, clear, swz, stride, pixel;
        uint8_t ch[8], px[4];
        unsigned block, msaa, y, k;
        uint64_t base;
        g_autofree uint32_t *row = NULL;

        r = rg_gpu_mem_rw(s, as, rtd + i * RT_BYTES, rt, sizeof(rt), false);
        if (r != RG_GPU_MEM_OK) {
            return r;
        }
        w0 = le32_to_cpu(rt[RT_W0 / 4]);
        w1 = le32_to_cpu(rt[RT_W1 / 4]);
        if (!(w1 & BIT(0)) || !(w1 & BIT(31))) {
            continue;           /* no writeback, or untouched tiles are not written */
        }
        block = extract32(w1, 8, 4);
        msaa = extract32(w1, 12, 2);
        base = le32_to_cpu(rt[RT_BASE / 4]) | (uint64_t)le32_to_cpu(rt[RT_BASE / 4 + 1]) << 32;
        stride = le32_to_cpu(rt[RT_ROW_STRIDE / 4]);
        clear = le32_to_cpu(rt[RT_CLEAR0 / 4]);
        s->last_rt_base = base;
        s->last_rt_info = w1;
        if ((w0 & BIT(24)) || extract32(w0, 26, 6) != RT_INTERNAL_R8G8B8A8 ||
            extract32(w1, 3, 5) != RT_WRITEBACK_R8G8B8A8 ||
            (block != RT_BLOCK_LINEAR && block != RT_BLOCK_TILED_U) ||
            (msaa != RT_MSAA_SINGLE && msaa != RT_MSAA_AVERAGE) || x1 <= x0 || y1 <= y0) {
            s->stat_rt_unsupported++;
            qemu_log_mask(LOG_UNIMP, "rg34xxsp-gpu: render target %u not written: word0 0x%08x word1 0x%08x "
                          "bounds %u,%u-%u,%u\n", i, w0, w1, x0, y0, x1, y1);
            continue;
        }
        swz = extract32(w1, 16, 12);
        ch[0] = clear;
        ch[1] = clear >> 8;
        ch[2] = clear >> 16;
        ch[3] = clear >> 24;
        ch[4] = 0;
        ch[5] = 0xff;
        ch[6] = ch[7] = 0;      /* swizzle values 6 and 7 are not defined */
        for (k = 0; k < 4; k++) {
            px[k] = ch[(swz >> (3 * k)) & 7];
        }
        memcpy(&pixel, px, 4);
        s->last_clear = ldl_le_p(px);

        if (block == RT_BLOCK_LINEAR) {
            unsigned n = x1 - x0;

            row = g_new(uint32_t, n);
            for (k = 0; k < n; k++) {
                row[k] = pixel;
            }
            for (y = y0; y < y1; y++) {
                r = rg_gpu_mem_rw(s, as, base + (uint64_t)y * stride + 4 * x0, row, 4 * n, true);
                if (r != RG_GPU_MEM_OK) {
                    return r;
                }
            }
            s->stat_clear_pixels_lo += n * (y1 - y0);
        } else {
            /* whole 16x16 blocks, also at the right and bottom edge */
            unsigned tx0 = x0 / 16, tx1 = (x1 + 15) / 16, ty;
            unsigned n = (tx1 - tx0) * 256;

            row = g_new(uint32_t, n);
            for (k = 0; k < n; k++) {
                row[k] = pixel;
            }
            for (ty = y0 / 16; ty < (y1 + 15) / 16; ty++) {
                r = rg_gpu_mem_rw(s, as, base + (uint64_t)ty * stride + 4 * 256 * tx0, row, 4 * n, true);
                if (r != RG_GPU_MEM_OK) {
                    return r;
                }
                s->stat_clear_pixels_lo += n;
            }
        }
        wrote++;
    }

    s->stat_frames++;
    if (wrote) {
        s->stat_frames_cleared++;
    }
    if ((fb[FBD_TILER / 4] | fb[FBD_TILER / 4 + 1]) && !rendered) {
        s->stat_frames_geometry++;
    }
    if (fb[FBD_W0 / 4] & 0x3f) {
        s->stat_frames_preload++;
    }
    return RG_GPU_MEM_OK;
}

/*
 * A "write value" job (v7.xml "Write Value Job Payload", "Write Value Type").
 * inferred: "Zero" writes a 32-bit zero. The type list does not give its
 * width; Mesa only uses it on older GPUs to zero the 32-bit start of a
 * polygon list.
 */
static int rg_gpu_write_value_job(RgGpuState *s, unsigned as, uint64_t job)
{
    uint64_t p[3], v;
    size_t len;
    int r = rg_gpu_mem_rw(s, as, job + WV_ADDRESS, p, sizeof(p), false);

    if (r != RG_GPU_MEM_OK) {
        return r;
    }
    v = le64_to_cpu(p[2]);
    switch ((uint32_t)le64_to_cpu(p[1])) {
    case WV_CYCLE_COUNTER:
        v = rg_gpu_cycles(s);
        len = 8;
        break;
    case WV_SYSTEM_TIMESTAMP:
        v = rg_gpu_timestamp(s);
        len = 8;
        break;
    case WV_ZERO:
        v = 0;
        len = 4;
        break;
    case WV_IMMEDIATE8:
        len = 1;
        break;
    case WV_IMMEDIATE16:
        len = 2;
        break;
    case WV_IMMEDIATE32:
        len = 4;
        break;
    case WV_IMMEDIATE64:
        len = 8;
        break;
    default:
        return -EXC_JOB_CONFIG_FAULT;
    }
    v = cpu_to_le64(v);
    return rg_gpu_mem_rw(s, as, le64_to_cpu(p[0]), &v, len, true);
}

/*
 * ---- census of the draw calls the model drops ----
 *
 * The first step towards executing them: the descriptors of a vertex, tiler
 * or indexed-vertex job are followed far enough to record what a renderer
 * would have to implement for the guest's real programs. Nothing is drawn
 * and nothing is written to the guest; a page that is not mapped ends the
 * look quietly (a real GPU would fault only on what it really reads).
 * Layouts, Mesa 25.2.8 src/panfrost/genxml/v7.xml:
 *   "Tiler Job" / "Indexed Vertex Job": "Primitive" at +40 (draw mode bits
 *   7:0, index type bits 10:8 of word 0; index count - 1 in word 3), a
 *   "Draw" at +128 (fragment side) and, indexed-vertex only, at +256 (vertex
 *   side); "Compute Job" (also used for vertex jobs): "Draw" at +64.
 *   "Draw": textures at +32, "State" at +56 = address of a "Renderer State".
 *   "Renderer State": shader address in words 0-1, sampler / texture count
 *   in word 2, attribute / varying count in word 3; one "Blend" per render
 *   target follows at +64 (gallium pan_cmdstream.c: RENDERER_STATE +
 *   BLEND array), equation in word 1, "Blend Mode" in bits 1:0 of word 2.
 *   "Texture" (32 bytes): dimension bits 5:4 and format bits 31:10 of word
 *   0, width - 1 / height - 1 in word 1, layout bits 15:12 of word 2.
 */
static int rg_gpu_render_mem(void *opaque, unsigned as, uint64_t va, void *buf, size_t len, bool write)
{
    return rg_gpu_mem_rw(opaque, as, va, buf, len, write);
}

static void rg_gpu_census_state(RgGpuState *s, unsigned as, uint64_t draw, bool fragment)
{
    uint64_t ptr[4], state, textures;
    uint32_t rs[24];
    RgGpuShaderSeen *sh = NULL;
    uint64_t code[2];
    unsigned i, ntex;

    if (rg_gpu_mem_rw(s, as, draw + 32, ptr, sizeof(ptr), false) != RG_GPU_MEM_OK) {
        return;
    }
    textures = le64_to_cpu(ptr[0]);
    state = le64_to_cpu(ptr[3]);
    if (!state || rg_gpu_mem_rw(s, as, state, rs, fragment ? 80 : 16, false) != RG_GPU_MEM_OK) {
        return;
    }
    if (rg_gpu_mem_rw(s, as, (le32_to_cpu(rs[0]) | (uint64_t)le32_to_cpu(rs[1]) << 32) & ~0xfULL,
                      code, sizeof(code), false) != RG_GPU_MEM_OK) {
        return;
    }
    for (i = 0; i < RG_GPU_CENSUS_SHADERS; i++) {
        sh = &s->census_shader[i];
        if (!sh->uses || (sh->fragment == fragment && sh->first[0] == code[0] && sh->first[1] == code[1])) {
            break;
        }
    }
    if (i == RG_GPU_CENSUS_SHADERS) {
        sh = &s->census_shader[RG_GPU_CENSUS_SHADERS - 1];      /* table full: the last entry collects the rest */
    } else if (!sh->uses) {
        sh->fragment = fragment;
        sh->first[0] = code[0];
        sh->first[1] = code[1];
    }
    sh->uses++;
    sh->va = le32_to_cpu(rs[0]) | (uint64_t)le32_to_cpu(rs[1]) << 32;
    sh->samplers = extract32(le32_to_cpu(rs[2]), 0, 16);
    sh->textures = ntex = extract32(le32_to_cpu(rs[2]), 16, 16);
    sh->attributes = extract32(le32_to_cpu(rs[3]), 0, 16);
    sh->varyings = extract32(le32_to_cpu(rs[3]), 16, 16);
    if (!fragment) {
        return;
    }
    s->census_blend[le32_to_cpu(rs[18]) & 3]++;
    for (i = 0; i < RG_GPU_CENSUS_EQUATIONS; i++) {
        if (!s->census_equation[i] || s->census_equation[i] == le32_to_cpu(rs[17])) {
            s->census_equation[i] = le32_to_cpu(rs[17]);
            break;
        }
    }
    for (i = 0; i < MIN(ntex, 8); i++) {
        uint32_t tex[4];
        unsigned k;

        if (rg_gpu_mem_rw(s, as, textures + 32 * i, tex, sizeof(tex), false) != RG_GPU_MEM_OK) {
            return;
        }
        for (k = 0; k < RG_GPU_CENSUS_TEXTURES; k++) {
            RgGpuTextureSeen *ts = &s->census_texture[k];

            if (!ts->uses || (ts->word0 == le32_to_cpu(tex[0]) &&
                              (ts->word2 & 0xffff) == (le32_to_cpu(tex[2]) & 0xffff))) {
                ts->word0 = le32_to_cpu(tex[0]);
                ts->word2 = le32_to_cpu(tex[2]);
                ts->width = MAX(ts->width, extract32(le32_to_cpu(tex[1]), 0, 16) + 1);
                ts->height = MAX(ts->height, extract32(le32_to_cpu(tex[1]), 16, 16) + 1);
                ts->uses++;
                break;
            }
        }
    }
}

static void rg_gpu_census_draw(RgGpuState *s, unsigned as, uint64_t job, unsigned type)
{
    uint32_t prim[4];

    s->probing = true;
    if (type == JOB_TYPE_TILER || type == JOB_TYPE_INDEXED_VERTEX) {
        if (rg_gpu_mem_rw(s, as, job + 40, prim, sizeof(prim), false) == RG_GPU_MEM_OK) {
            s->census_mode[le32_to_cpu(prim[0]) & 0xf]++;
            s->census_index[extract32(le32_to_cpu(prim[0]), 8, 2)]++;
            s->census_indices += (uint64_t)le32_to_cpu(prim[3]) + 1;
        }
        rg_gpu_census_state(s, as, job + 128, true);
        if (type == JOB_TYPE_INDEXED_VERTEX) {
            rg_gpu_census_state(s, as, job + 256, false);
        }
    } else if (type == JOB_TYPE_VERTEX || type == JOB_TYPE_COMPUTE) {
        rg_gpu_census_state(s, as, job + 64, false);
    }
    s->probing = false;
}

/* QOM "census" (read only, for whoever builds the renderer; not hardware) */
static char *rg_gpu_get_census(Object *obj, Error **errp)
{
    RgGpuState *s = RG_GPU(obj);
    GString *g = g_string_new(NULL);
    unsigned i;

    g_string_append_printf(g, "indices=%" PRIu64 " draw-modes:", s->census_indices);
    for (i = 0; i < 16; i++) {
        if (s->census_mode[i]) {
            g_string_append_printf(g, " %u=%u", i, s->census_mode[i]);
        }
    }
    g_string_append_printf(g, "; index-types none/u8/u16/u32: %u/%u/%u/%u; blend shader/opaque/fixed/off: %u/%u/%u/%u;"
                           " equations:", s->census_index[0], s->census_index[1], s->census_index[2],
                           s->census_index[3], s->census_blend[0], s->census_blend[1], s->census_blend[2],
                           s->census_blend[3]);
    for (i = 0; i < RG_GPU_CENSUS_EQUATIONS && s->census_equation[i]; i++) {
        g_string_append_printf(g, " 0x%08x", s->census_equation[i]);
    }
    g_string_append(g, "; shaders:");
    for (i = 0; i < RG_GPU_CENSUS_SHADERS && s->census_shader[i].uses; i++) {
        RgGpuShaderSeen *sh = &s->census_shader[i];

        g_string_append_printf(g, " [%s uses=%u attr=%u var=%u tex=%u smp=%u va=0x%" PRIx64 " start=%016" PRIx64
                               "%016" PRIx64 "]", sh->fragment ? "frag" : "vert", sh->uses, sh->attributes,
                               sh->varyings, sh->textures, sh->samplers, sh->va, le64_to_cpu(sh->first[1]),
                               le64_to_cpu(sh->first[0]));
    }
    g_string_append(g, "; textures:");
    for (i = 0; i < RG_GPU_CENSUS_TEXTURES && s->census_texture[i].uses; i++) {
        RgGpuTextureSeen *ts = &s->census_texture[i];

        g_string_append_printf(g, " [format=0x%x dim=%u layout=%u levels=%u max=%ux%u uses=%u]",
                               extract32(ts->word0, 10, 22), extract32(ts->word0, 4, 2),
                               extract32(ts->word2, 12, 4), extract32(ts->word2, 16, 5) + 1, ts->width,
                               ts->height, ts->uses);
    }
    return g_string_free(g, false);
}

/*
 * Run one job of a chain. Returns RG_GPU_MEM_OK (done), RG_GPU_MEM_FAULT (a
 * page fault was raised: stall), RG_GPU_MEM_DEAD (the address space is
 * switched off), or minus an exception code.
 * inferred: a job type outside the list ends the chain with
 * JOB_CONFIG_FAULT, from the name of that code.
 */
static int rg_gpu_run_job(RgGpuState *s, unsigned js, uint64_t job, uint64_t *next)
{
    unsigned as = s->slot[js].config & 0xf;     /* panfrost_job_hw_submit(): cfg = AS number | ... */
    uint32_t hdr[JOB_HDR_SIZE / 4];
    unsigned type;
    int r;

    if (as >= RG_GPU_NUM_AS) {
        return -EXC_JOB_CONFIG_FAULT;
    }
    r = rg_gpu_mem_rw(s, as, job, hdr, sizeof(hdr), false);
    if (r != RG_GPU_MEM_OK) {
        return r;
    }
    type = extract32(le32_to_cpu(hdr[JOB_HDR_FLAGS / 4]), 1, 7);
    *next = le32_to_cpu(hdr[JOB_HDR_NEXT / 4]);
    if (le32_to_cpu(hdr[JOB_HDR_FLAGS / 4]) & BIT(0)) {         /* "Is 64b" */
        *next |= (uint64_t)le32_to_cpu(hdr[JOB_HDR_NEXT / 4 + 1]) << 32;
    }

    switch (type) {
    case JOB_TYPE_NULL:
    case JOB_TYPE_CACHE_FLUSH:
        break;
    case JOB_TYPE_WRITE_VALUE:
        r = rg_gpu_write_value_job(s, as, job);
        break;
    case JOB_TYPE_FRAGMENT:
        r = rg_gpu_fragment_job(s, as, job);
        break;
    case JOB_TYPE_VERTEX:
    case JOB_TYPE_TILER:
    case JOB_TYPE_INDEXED_VERTEX:
        rg_gpu_census_draw(s, as, job, type);
        if (s->render_on) {
            /* vertex shading and primitive keeping: rg34xxsp-gpu-decode.c */
            r = rg_gpu_render_draw_job(s->render, as, job, type);
            break;
        }
        s->stat_not_executed++;
        break;
    case JOB_TYPE_COMPUTE:
    case JOB_TYPE_GEOMETRY:
    case JOB_TYPE_FUSED:
        /* would run a shader: not executed, memory untouched */
        s->stat_not_executed++;
        rg_gpu_census_draw(s, as, job, type);
        break;
    default:
        return -EXC_JOB_CONFIG_FAULT;
    }
    if (r != RG_GPU_MEM_OK) {
        return r;
    }
    s->stat_jobs[type]++;
    /*
     * inferred: the finished job's "Exception Status" word receives DONE
     * unless JS_CONFIG_DISABLE_DESCRIPTOR_WR_BK is set (the bit's name; the
     * driver never sets it). A fault on this write stalls like any other.
     */
    if (!(s->slot[js].config & JS_CONFIG_DISABLE_DESCRIPTOR_WR_BK)) {
        uint32_t st = cpu_to_le32(EXC_DONE);

        r = rg_gpu_mem_rw(s, as, job + JOB_HDR_EXCEPTION, &st, 4, true);
    }
    return r;
}

static void rg_gpu_slot_try_start(RgGpuState *s, unsigned js);

/* The chain in a slot ends: "done" raises bit js, anything else bit js + 16 (panfrost_jm_handle_irq()) */
static void rg_gpu_slot_finish(RgGpuState *s, unsigned js, uint32_t status)
{
    RgGpuSlot *sl = &s->slot[js];

    timer_del(sl->timer);
    sl->active = sl->stalled = sl->hung = sl->finish_due = false;
    sl->status = status;
    if (status == EXC_DONE) {
        s->job_rawstat |= BIT(js);
        s->stat_done[js]++;
    } else {
        s->job_rawstat |= BIT(js + 16);
        if (status == EXC_STOPPED || status == EXC_TERMINATED) {
            s->stat_stopped[js]++;
        } else {
            s->stat_faulted[js]++;
        }
    }
    s->flush_id++;
    rg_gpu_slot_try_start(s, js);
    rg_gpu_update_irq(s);
}

/*
 * The slot's timer fired: walk the chain from JS_TAIL.
 * inferred: JS_HEAD holds the job being worked on and JS_TAIL the point a
 * stopped chain resumes from; panfrost_job_handle_err() reads JS_TAIL into
 * job->jc for exactly that, and prints both. Jobs are run in list order;
 * the header's dependency fields are not looked at (the list Mesa builds is
 * already in a valid order: pan_jc.h pan_jc_add_job()).
 */
static int64_t rg_gpu_slot_run_chain(RgGpuSlot *sl);

/*
 * The renderer runs a chain inside this timer callback, with QEMU's big lock
 * held, and a frame can take a second of host time (720x480 with every pixel
 * shaded). Were guest time to go on meanwhile, it would pass panfrost's 500 ms
 * job timeout (panfrost_job.c JOB_TIMEOUT_MS): the driver then finds the chain
 * DONE but its interrupt not yet taken, prints "gpu sched timeout" and resets
 * the GPU. So the model stops the guest's clock while it works (as vm_stop()
 * does: cpu_disable_ticks()) and then lets the chain end after the host time it
 * took, but at most "job-time-max-ms" (default 100) of guest time. Frames still
 * cost the guest time as before, short of the timeout. inferred: 100 ms is far
 * above what the hardware needs for such a frame and far below the timeout.
 * "freeze-clock" (default on) switches this; under icount the clock follows
 * instructions and is left alone.
 */
static void rg_gpu_slot_run(void *opaque)
{
    RgGpuSlot *sl = opaque;
    RgGpuState *s = sl->gpu;
    unsigned js = sl - s->slot;
    bool freeze = s->freeze_clock && !icount_enabled() && runstate_is_running();
    int64_t t0, status, took_ns;

    if (!sl->active || sl->hung) {
        return;
    }
    if (sl->finish_due) {
        sl->finish_due = false;
        rg_gpu_slot_finish(s, js, sl->finish_status);
        return;
    }
    t0 = get_clock();
    if (freeze) {
        cpu_disable_ticks();
    }
    if (s->host_delay_us) {
        g_usleep(s->host_delay_us);
    }
    status = rg_gpu_slot_run_chain(sl);
    if (freeze) {
        cpu_enable_ticks();
    }
    if (status < 0) {
        return;         /* stalled: the driver's answer to the fault resumes it */
    }
    took_ns = MIN(get_clock() - t0, (int64_t)s->job_time_max_ms * SCALE_MS);
    if (!freeze || took_ns <= 0) {
        rg_gpu_slot_finish(s, js, status);
        return;
    }
    sl->finish_due = true;
    sl->finish_status = status;
    timer_mod(sl->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + took_ns);
}

static int64_t rg_gpu_slot_run_chain(RgGpuSlot *sl)
{
    RgGpuState *s = sl->gpu;
    unsigned js = sl - s->slot, n = 0;

    sl->stalled = false;
    while (sl->tail) {
        uint64_t next = 0;
        int r;

        sl->head = sl->tail;
        r = n++ < 0x10000 ? rg_gpu_run_job(s, js, sl->tail, &next) : -EXC_DATA_INVALID_FAULT;
        if (r == RG_GPU_MEM_FAULT) {
            /* the driver maps the page (a growable heap) or switches the address space off */
            sl->stalled = true;
            return -1;
        }
        if (r != RG_GPU_MEM_OK) {
            /*
             * inferred: a chain whose address space was switched off under
             * it (panfrost_mmu_irq_handler_thread(): "Disable the MMU to
             * kill jobs on this AS") ends with DATA_INVALID_FAULT. The
             * driver treats every code above 0x3f alike
             * (panfrost_exception_is_fault()).
             */
            return r == RG_GPU_MEM_DEAD ? EXC_DATA_INVALID_FAULT : -r;
        }
        sl->tail = next;
    }
    return EXC_DONE;
}

/*
 * Move the _NEXT registers into the slot when it is free.
 * panfrost_job_hw_submit() writes HEAD_NEXT, AFFINITY_NEXT, CONFIG_NEXT,
 * FLUSH_ID_NEXT and then COMMAND_NEXT = START, and expects COMMAND_NEXT to
 * read 0 before the next submission; up to two chains are queued per slot.
 * "When the current job doesn't fail, the JM dequeues the next job without
 * waiting for an ACK" (panfrost_jm_handle_irq()); after a failure the driver
 * first cancels _NEXT with a NOP, so:
 * inferred: after a failed or stopped chain the next one waits until the
 * driver has cleared that slot's failure bit in JOB_INT_CLEAR.
 * inferred: how long a chain takes. The model runs it "job-ns" (default
 * 50 us) of virtual time after the start so that the slot is observably
 * busy; it is not a measure of anything.
 */
static void rg_gpu_slot_try_start(RgGpuState *s, unsigned js)
{
    RgGpuSlot *sl = &s->slot[js];

    if (sl->active || sl->command_next != JS_COMMAND_START || (s->job_rawstat & BIT(js + 16))) {
        return;
    }
    sl->command_next = JS_COMMAND_NOP;
    sl->head = sl->tail = sl->head_next;
    sl->affinity = sl->affinity_next;
    sl->config = sl->config_next;
    sl->xaffinity = sl->xaffinity_next;
    sl->status = EXC_ACTIVE;
    sl->active = true;
    sl->stalled = false;
    s->stat_started[js]++;
    if (s->hang_jobs) {
        /* test aid: this chain never finishes, as a hung GPU; the driver's timeout must deal with it */
        s->hang_jobs--;
        s->stat_hung++;
        sl->hung = true;
        return;
    }
    sl->hung = false;
    timer_mod(sl->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + s->job_ns);
}

/*
 * JS_COMMAND. panfrost_reset() soft-stops every slot and then expects
 * JS_STATE to go idle; panfrost_job_handle_err() takes STOPPED (resume from
 * JS_TAIL) and TERMINATED (cancelled) from JS_STATUS in the failure path.
 * The _0/_1 forms act only on a chain whose JS_CONFIG_JOB_CHAIN_FLAG has
 * that value (panfrost_regs.h comments).
 */
static void rg_gpu_slot_command(RgGpuState *s, unsigned js, uint32_t cmd)
{
    RgGpuSlot *sl = &s->slot[js];
    bool flag = sl->config & JS_CONFIG_JOB_CHAIN_FLAG;

    switch (cmd) {
    case JS_COMMAND_SOFT_STOP_0:
    case JS_COMMAND_HARD_STOP_0:
        if (flag) {
            return;
        }
        cmd -= 2;
        break;
    case JS_COMMAND_SOFT_STOP_1:
    case JS_COMMAND_HARD_STOP_1:
        if (!flag) {
            return;
        }
        cmd -= 4;
        break;
    case JS_COMMAND_SOFT_STOP:
    case JS_COMMAND_HARD_STOP:
        break;
    default:
        return;         /* NOP; START is only meaningful in COMMAND_NEXT */
    }
    if (sl->active) {
        rg_gpu_slot_finish(s, js, cmd == JS_COMMAND_SOFT_STOP ? EXC_STOPPED : EXC_TERMINATED);
    }
}

/* ---- reset ---- */

/*
 * GPU_CMD_SOFT_RESET / HARD_RESET: panfrost_gpu_soft_reset() polls
 * GPU_INT_RAWSTAT for RESET_COMPLETED, then reprograms every mask, powers
 * the cores on again (panfrost_gpu_power_on()) and re-enables the address
 * spaces. So a reset clears everything, with all cores off.
 */
static void rg_gpu_do_reset(RgGpuState *s)
{
    unsigned i;

    for (i = 0; i < RG_GPU_NUM_JS; i++) {
        RgGpuSlot *sl = &s->slot[i];
        QEMUTimer *t = sl->timer;

        timer_del(t);
        memset(sl, 0, sizeof(*sl));
        sl->timer = t;
        sl->gpu = s;
    }
    memset(s->as, 0, sizeof(s->as));
    s->gpu_rawstat = s->gpu_mask = 0;
    s->job_rawstat = s->job_mask = s->job_throttle = 0;
    s->mmu_rawstat = s->mmu_mask = 0;
    s->shader_ready = s->tiler_ready = s->l2_ready = 0;
    memset(s->pwr_override, 0, sizeof(s->pwr_override));
    memset(s->perfcnt, 0, sizeof(s->perfcnt));
    memset(s->config, 0, sizeof(s->config));
    s->coherency_enable = 0;
    s->cycle_running = false;
    s->cycle_base = 0;
    rg_gpu_render_reset(s->render);     /* primitives kept for frames that will never come */
}

static void rg_gpu_reset_hold(Object *obj, ResetType type)
{
    RgGpuState *s = RG_GPU(obj);

    rg_gpu_do_reset(s);
    s->flush_id = 0;
    rg_gpu_update_irq(s);
}

/* ---- register access ---- */

static uint64_t rg_gpu_read(void *opaque, hwaddr offset, unsigned size)
{
    RgGpuState *s = opaque;
    uint32_t v = 0;
    unsigned i;

    if (offset >= JS_BASE && offset < JS_BASE + RG_GPU_NUM_JS * JS_SLOT_STRIDE) {
        RgGpuSlot *sl = &s->slot[(offset - JS_BASE) / JS_SLOT_STRIDE];

        switch (offset & (JS_SLOT_STRIDE - 1)) {
        case JS_HEAD_LO:
            return (uint32_t)sl->head;
        case JS_HEAD_HI:
            return sl->head >> 32;
        case JS_TAIL_LO:
            return (uint32_t)sl->tail;
        case JS_TAIL_HI:
            return sl->tail >> 32;
        case JS_AFFINITY_LO:
            return (uint32_t)sl->affinity;
        case JS_AFFINITY_HI:
            return sl->affinity >> 32;
        case JS_CONFIG:
            return sl->config;
        case JS_XAFFINITY:
            return sl->xaffinity;
        case JS_STATUS:
            return sl->status;
        case JS_HEAD_NEXT_LO:
            return (uint32_t)sl->head_next;
        case JS_HEAD_NEXT_HI:
            return sl->head_next >> 32;
        case JS_AFFINITY_NEXT_LO:
            return (uint32_t)sl->affinity_next;
        case JS_AFFINITY_NEXT_HI:
            return sl->affinity_next >> 32;
        case JS_CONFIG_NEXT:
            return sl->config_next;
        case JS_XAFFINITY_NEXT:
            return sl->xaffinity_next;
        case JS_COMMAND_NEXT:
            return sl->command_next;    /* panfrost_job_hw_submit(): WARN_ON(non-zero) */
        case JS_FLUSH_ID_NEXT:
            return sl->flush_id_next;
        default:
            return 0;                   /* JS_COMMAND is write-only */
        }
    }
    if (offset >= MMU_BASE && offset < MMU_BASE + RG_GPU_NUM_AS * MMU_AS_STRIDE) {
        RgGpuAs *a = &s->as[(offset - MMU_BASE) / MMU_AS_STRIDE];

        switch (offset & (MMU_AS_STRIDE - 1)) {
        case AS_TRANSTAB_LO:
            return (uint32_t)a->transtab;
        case AS_TRANSTAB_HI:
            return a->transtab >> 32;
        case AS_MEMATTR_LO:
            return (uint32_t)a->memattr;
        case AS_MEMATTR_HI:
            return a->memattr >> 32;
        case AS_LOCKADDR_LO:
            return (uint32_t)a->lockaddr;
        case AS_LOCKADDR_HI:
            return a->lockaddr >> 32;
        case AS_FAULTSTATUS:
            return a->faultstatus;
        case AS_FAULTADDRESS_LO:
            return (uint32_t)a->faultaddress;
        case AS_FAULTADDRESS_HI:
            return a->faultaddress >> 32;
        case AS_STATUS:
            /* wait_ready() polls AS_STATUS_AS_ACTIVE; every command completes with its write */
            return 0;
        case AS_TRANSCFG_LO:
            return (uint32_t)a->transcfg;
        case AS_TRANSCFG_HI:
            return a->transcfg >> 32;
        default:
            return 0;
        }
    }

    switch (offset) {
    /* panfrost_gpu_init_features() */
    case GPU_ID:
        s->stat_feature_reads++;
        return RG_GPU_ID_VALUE;
    case GPU_L2_FEATURES:
        return RG_GPU_L2_FEATURES;
    case GPU_CORE_FEATURES:
        return 0;
    case GPU_TILER_FEATURES:
        return RG_GPU_TILER_FEATURES;
    case GPU_MEM_FEATURES:
        return RG_GPU_MEM_FEATURES;
    case GPU_MMU_FEATURES:
        return RG_GPU_MMU_FEATURES;
    case GPU_AS_PRESENT:
        return MAKE_64BIT_MASK(0, RG_GPU_NUM_AS);
    case GPU_JS_PRESENT:
        return MAKE_64BIT_MASK(0, RG_GPU_NUM_JS);
    case GPU_AFBC_FEATURES:
        return RG_GPU_AFBC_FEATURES;
    case GPU_THREAD_MAX_THREADS:
    case GPU_THREAD_MAX_WORKGROUP_SIZE:
    case GPU_THREAD_MAX_BARRIER_SIZE:
        return RG_GPU_MAX_THREADS;
    case GPU_THREAD_FEATURES:
    case GPU_THREAD_TLS_ALLOC:
        return 0;
    case GPU_TEXTURE_FEATURES0:
        return RG_GPU_TEXTURE_FEATURES0;
    case GPU_JS_FEATURES0 ... GPU_JS_FEATURES0 + 4 * RG_GPU_NUM_JS - 1:
        return rg_gpu_js_features[(offset - GPU_JS_FEATURES0) / 4];
    case GPU_COHERENCY_FEATURES:
        return RG_GPU_COHERENCY_FEATURES;
    case GPU_COHERENCY_ENABLE:
        return s->coherency_enable;
    case GPU_SHADER_PRESENT_LO:
        return RG_GPU_SHADER_PRESENT;
    case GPU_TILER_PRESENT_LO:
        return RG_GPU_TILER_PRESENT;
    case GPU_L2_PRESENT_LO:
        return RG_GPU_L2_PRESENT;

    /* interrupt groups: RAWSTAT, MASK, STAT = RAWSTAT & MASK (the three irq handlers) */
    case GPU_INT_RAWSTAT:
        return s->gpu_rawstat;
    case GPU_INT_MASK:
        return s->gpu_mask;
    case GPU_INT_STAT:
        return s->gpu_rawstat & s->gpu_mask;
    case JOB_INT_RAWSTAT:
        return s->job_rawstat;
    case JOB_INT_MASK:
        return s->job_mask;
    case JOB_INT_STAT:
        return s->job_rawstat & s->job_mask;
    case JOB_INT_JS_STATE:
        /*
         * panfrost_jm_handle_irq(), panfrost_reset(): bit js = a chain is in
         * the slot, bit js + 16 = one waits in _NEXT.
         */
        for (i = 0; i < RG_GPU_NUM_JS; i++) {
            v |= s->slot[i].active ? BIT(i) : 0;
            v |= s->slot[i].command_next == JS_COMMAND_START ? BIT(i + 16) : 0;
        }
        return v;
    case JOB_INT_THROTTLE:
        return s->job_throttle;
    case MMU_INT_RAWSTAT:
        return s->mmu_rawstat;
    case MMU_INT_MASK:
        return s->mmu_mask;
    case MMU_INT_STAT:
        return s->mmu_rawstat & s->mmu_mask;

    case GPU_STATUS:
        /* GPU_STATUS_PRFCNT_ACTIVE (bit 2) never: a sample completes at once. inferred: other bits 0. */
        return 0;
    case GPU_LATEST_FLUSH_ID:
        /*
         * panfrost_gpu_get_latest_flush_id(), handed to user space and back
         * in JS_FLUSH_ID_NEXT. inferred: a count of cache flushes; the model
         * counts finished chains and cache-clean commands.
         */
        return s->flush_id;
    case GPU_FAULT_STATUS:
    case GPU_FAULT_ADDRESS_LO:
    case GPU_FAULT_ADDRESS_HI:
        return 0;               /* the model raises no GPU fault */
    case GPU_PWR_OVERRIDE0:
    case GPU_PWR_OVERRIDE1:
        return s->pwr_override[(offset - GPU_PWR_OVERRIDE0) / 4];
    case GPU_PERFCNT_BASE_LO ... GPU_PRFCNT_MMU_L2_EN:
        return s->perfcnt[(offset - GPU_PERFCNT_BASE_LO) / 4];
    case GPU_CYCLE_COUNT_LO:
        return (uint32_t)rg_gpu_cycles(s);
    case GPU_CYCLE_COUNT_HI:
        return rg_gpu_cycles(s) >> 32;
    case GPU_TIMESTAMP_LO:
        return (uint32_t)rg_gpu_timestamp(s);
    case GPU_TIMESTAMP_HI:
        return rg_gpu_timestamp(s) >> 32;

    /* panfrost_gpu_power_on()/_off() poll READY for the mask and PWRTRANS for 0 */
    case SHADER_READY_LO:
        return s->shader_ready;
    case TILER_READY_LO:
        return s->tiler_ready;
    case L2_READY_LO:
        return s->l2_ready;
    case SHADER_PWRTRANS_LO ... L2_PWRTRANS_HI:
        return 0;               /* inferred: a transition completes with the write */
    case SHADER_PWRACTIVE_LO:
        /* inferred: cores count as active while a chain is in a slot */
        for (i = 0; i < RG_GPU_NUM_JS; i++) {
            v |= s->slot[i].active ? s->shader_ready : 0;
        }
        return v;
    case TILER_PWRACTIVE_LO:
    case L2_PWRACTIVE_LO:
        return 0;
    case GPU_JM_CONFIG ... GPU_L2_MMU_CONFIG:
        /* panfrost_gpu_init_quirks() reads TILER_CONFIG back and writes the others */
        return s->config[(offset - GPU_JM_CONFIG) / 4];
    default:
        /* the high words of the 64-bit masks, write-only registers, TEXTURE_FEATURES1..3, stack registers */
        return 0;
    }
}

/* SHADER/TILER/L2 _PWRON and _PWROFF: READY follows at once and POWER_CHANGED(_ALL) is raised */
static void rg_gpu_power(RgGpuState *s, uint32_t *ready, uint32_t present, uint32_t val, bool on)
{
    uint32_t old = *ready;

    *ready = on ? (old | (val & present)) : (old & ~val);
    if (*ready != old) {
        /*
         * inferred: both power interrupts. The driver masks them
         * (panfrost_gpu_soft_reset() enables faults, perfcnt and cache-clean
         * only) and polls the READY registers instead.
         */
        s->gpu_rawstat |= GPU_IRQ_POWER_CHANGED | GPU_IRQ_POWER_CHANGED_ALL;
    }
}

static void rg_gpu_as_retry(RgGpuState *s, unsigned as)
{
    unsigned i;

    for (i = 0; i < RG_GPU_NUM_JS; i++) {
        RgGpuSlot *sl = &s->slot[i];

        if (sl->active && sl->stalled && (sl->config & 0xf) == as) {
            timer_mod(sl->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
        }
    }
}

static void rg_gpu_write(void *opaque, hwaddr offset, uint64_t val64, unsigned size)
{
    RgGpuState *s = opaque;
    uint32_t val = val64;
    unsigned i;

    if (offset >= JS_BASE && offset < JS_BASE + RG_GPU_NUM_JS * JS_SLOT_STRIDE) {
        unsigned js = (offset - JS_BASE) / JS_SLOT_STRIDE;
        RgGpuSlot *sl = &s->slot[js];

        switch (offset & (JS_SLOT_STRIDE - 1)) {
        case JS_COMMAND:
            rg_gpu_slot_command(s, js, val);
            break;
        case JS_HEAD_NEXT_LO:
            sl->head_next = deposit64(sl->head_next, 0, 32, val);
            break;
        case JS_HEAD_NEXT_HI:
            sl->head_next = deposit64(sl->head_next, 32, 32, val);
            break;
        case JS_AFFINITY_NEXT_LO:
            sl->affinity_next = deposit64(sl->affinity_next, 0, 32, val);
            break;
        case JS_AFFINITY_NEXT_HI:
            sl->affinity_next = deposit64(sl->affinity_next, 32, 32, val);
            break;
        case JS_CONFIG_NEXT:
            sl->config_next = val;
            break;
        case JS_XAFFINITY_NEXT:
            sl->xaffinity_next = val;
            break;
        case JS_COMMAND_NEXT:
            /* START queues the chain; NOP takes a queued one back (panfrost_jm_handle_irq(), panfrost_reset()) */
            sl->command_next = val == JS_COMMAND_START ? JS_COMMAND_START : JS_COMMAND_NOP;
            rg_gpu_slot_try_start(s, js);
            break;
        case JS_FLUSH_ID_NEXT:
            sl->flush_id_next = val;
            break;
        default:
            break;              /* the current-chain registers are read-only */
        }
        rg_gpu_update_irq(s);
        return;
    }
    if (offset >= MMU_BASE && offset < MMU_BASE + RG_GPU_NUM_AS * MMU_AS_STRIDE) {
        unsigned as = (offset - MMU_BASE) / MMU_AS_STRIDE;
        RgGpuAs *a = &s->as[as];

        switch (offset & (MMU_AS_STRIDE - 1)) {
        case AS_TRANSTAB_LO:
            a->transtab = deposit64(a->transtab, 0, 32, val);
            break;
        case AS_TRANSTAB_HI:
            a->transtab = deposit64(a->transtab, 32, 32, val);
            break;
        case AS_MEMATTR_LO:
            a->memattr = deposit64(a->memattr, 0, 32, val);
            break;
        case AS_MEMATTR_HI:
            a->memattr = deposit64(a->memattr, 32, 32, val);
            break;
        case AS_LOCKADDR_LO:
            a->lockaddr = deposit64(a->lockaddr, 0, 32, val);
            break;
        case AS_LOCKADDR_HI:
            a->lockaddr = deposit64(a->lockaddr, 32, 32, val);
            break;
        case AS_TRANSCFG_LO:
            a->transcfg = deposit64(a->transcfg, 0, 32, val);
            break;
        case AS_TRANSCFG_HI:
            a->transcfg = deposit64(a->transcfg, 32, 32, val);
            break;
        case AS_COMMAND:
            /*
             * panfrost_mmu.c write_cmd(): UPDATE makes TRANSTAB, MEMATTR and
             * TRANSCFG take effect (panfrost_mmu_enable()/_disable()); LOCK,
             * UNLOCK, FLUSH_PT and FLUSH_MEM bracket page-table changes
             * (mmu_hw_do_operation_locked()) and need nothing here, since
             * the model keeps no TLB.
             * inferred: a chain stalled on a page fault of this address
             * space tries again after UPDATE, UNLOCK or FLUSH_PT: the
             * driver issues FLUSH_PT after mapping the faulting heap page
             * (panfrost_mmu_map_fault_addr() -> mmu_map_sg() ->
             * panfrost_mmu_flush_range()) and UPDATE after switching the
             * address space off.
             */
            switch (val) {
            case AS_COMMAND_UPDATE:
                a->cur_transtab = a->transtab;
                a->cur_transcfg = a->transcfg;
                s->stat_as_updates++;
                if ((a->transcfg & 0xf) == AS_TRANSCFG_ADRMODE_AARCH64_4K) {
                    qemu_log_mask(LOG_UNIMP, "rg34xxsp-gpu: AS%u uses the AArch64 page-table format, "
                                  "which is not modelled\n", as);
                }
                rg_gpu_as_retry(s, as);
                break;
            case AS_COMMAND_UNLOCK:
            case AS_COMMAND_FLUSH_PT:
                rg_gpu_as_retry(s, as);
                break;
            default:
                break;
            }
            break;
        default:
            break;
        }
        return;
    }

    switch (offset) {
    case GPU_INT_CLEAR:
        s->gpu_rawstat &= ~val;
        break;
    case GPU_INT_MASK:
        s->gpu_mask = val;
        break;
    case GPU_CMD:
        switch (val) {
        case GPU_CMD_SOFT_RESET:
        case GPU_CMD_HARD_RESET:
            rg_gpu_do_reset(s);
            s->stat_resets++;
            s->gpu_rawstat = GPU_IRQ_RESET_COMPLETED;
            break;
        case GPU_CMD_PERFCNT_SAMPLE:
            /*
             * panfrost_perfcnt.c waits for this interrupt. The model keeps no
             * counters and writes no dump: the buffer stays as the driver
             * prepared it.
             */
            s->gpu_rawstat |= GPU_IRQ_PERFCNT_SAMPLE_COMPLETED;
            break;
        case GPU_CMD_CYCLE_COUNT_START:
            if (!s->cycle_running) {
                s->cycle_running = true;
                s->cycle_start_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
            }
            break;
        case GPU_CMD_CYCLE_COUNT_STOP:
            s->cycle_base = rg_gpu_cycles(s);
            s->cycle_running = false;
            break;
        case GPU_CMD_CLEAN_CACHES:
        case GPU_CMD_CLEAN_INV_CACHES:
            /* panfrost_perfcnt.c waits for CLEAN_CACHES_COMPLETED; there is no cache */
            s->flush_id++;
            s->gpu_rawstat |= GPU_IRQ_CLEAN_CACHES_COMPLETED;
            break;
        default:
            break;              /* PERFCNT_CLEAR and NOP */
        }
        break;
    case GPU_PWR_KEY:
        break;                  /* write-only unlock key (panfrost_gpu_amlogic_quirk(), not used for this SoC) */
    case GPU_PWR_OVERRIDE0:
    case GPU_PWR_OVERRIDE1:
        s->pwr_override[(offset - GPU_PWR_OVERRIDE0) / 4] = val;
        break;
    case GPU_PERFCNT_BASE_LO ... GPU_PRFCNT_MMU_L2_EN:
        s->perfcnt[(offset - GPU_PERFCNT_BASE_LO) / 4] = val;
        break;
    case GPU_COHERENCY_ENABLE:
        s->coherency_enable = val;
        break;
    case SHADER_PWRON_LO:
        rg_gpu_power(s, &s->shader_ready, RG_GPU_SHADER_PRESENT, val, true);
        break;
    case TILER_PWRON_LO:
        rg_gpu_power(s, &s->tiler_ready, RG_GPU_TILER_PRESENT, val, true);
        break;
    case L2_PWRON_LO:
        rg_gpu_power(s, &s->l2_ready, RG_GPU_L2_PRESENT, val, true);
        break;
    case SHADER_PWROFF_LO:
        rg_gpu_power(s, &s->shader_ready, RG_GPU_SHADER_PRESENT, val, false);
        break;
    case TILER_PWROFF_LO:
        rg_gpu_power(s, &s->tiler_ready, RG_GPU_TILER_PRESENT, val, false);
        break;
    case L2_PWROFF_LO:
        rg_gpu_power(s, &s->l2_ready, RG_GPU_L2_PRESENT, val, false);
        break;
    case GPU_JM_CONFIG ... GPU_L2_MMU_CONFIG:
        s->config[(offset - GPU_JM_CONFIG) / 4] = val;
        break;

    case JOB_INT_CLEAR:
        s->job_rawstat &= ~val;
        /* a slot whose failure was acknowledged may take its queued chain (rg_gpu_slot_try_start()) */
        for (i = 0; i < RG_GPU_NUM_JS; i++) {
            rg_gpu_slot_try_start(s, i);
        }
        break;
    case JOB_INT_MASK:
        s->job_mask = val;
        break;
    case JOB_INT_THROTTLE:
        s->job_throttle = val;
        break;
    case MMU_INT_CLEAR:
        s->mmu_rawstat &= ~val;
        break;
    case MMU_INT_MASK:
        s->mmu_mask = val;
        break;
    default:
        break;                  /* high words of the power registers (no core above bit 31), read-only registers */
    }
    rg_gpu_update_irq(s);
}

static const MemoryRegionOps rg_gpu_ops = {
    .read = rg_gpu_read,
    .write = rg_gpu_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

/* ---- QOM ---- */

static int rg_gpu_post_load(void *opaque, int version_id)
{
    RgGpuState *s = opaque;
    unsigned i;

    /* a chain that was in flight is run again from its resume point; every job the model runs is repeatable */
    for (i = 0; i < RG_GPU_NUM_JS; i++) {
        if (s->slot[i].active && !s->slot[i].stalled && !s->slot[i].hung) {
            timer_mod(s->slot[i].timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + s->job_ns);
        }
    }
    rg_gpu_update_irq(s);
    return 0;
}

static const VMStateDescription vmstate_rg_gpu_slot = {
    .name = "rg34xxsp-gpu-slot",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT64(head, RgGpuSlot),
        VMSTATE_UINT64(tail, RgGpuSlot),
        VMSTATE_UINT64(affinity, RgGpuSlot),
        VMSTATE_UINT32(config, RgGpuSlot),
        VMSTATE_UINT32(xaffinity, RgGpuSlot),
        VMSTATE_UINT32(status, RgGpuSlot),
        VMSTATE_UINT64(head_next, RgGpuSlot),
        VMSTATE_UINT64(affinity_next, RgGpuSlot),
        VMSTATE_UINT32(config_next, RgGpuSlot),
        VMSTATE_UINT32(xaffinity_next, RgGpuSlot),
        VMSTATE_UINT32(command_next, RgGpuSlot),
        VMSTATE_UINT32(flush_id_next, RgGpuSlot),
        VMSTATE_BOOL(active, RgGpuSlot),
        VMSTATE_BOOL(stalled, RgGpuSlot),
        VMSTATE_BOOL(hung, RgGpuSlot),
        VMSTATE_BOOL(finish_due, RgGpuSlot),
        VMSTATE_UINT32(finish_status, RgGpuSlot),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_rg_gpu_as = {
    .name = "rg34xxsp-gpu-as",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT64(transtab, RgGpuAs),
        VMSTATE_UINT64(memattr, RgGpuAs),
        VMSTATE_UINT64(lockaddr, RgGpuAs),
        VMSTATE_UINT64(transcfg, RgGpuAs),
        VMSTATE_UINT64(cur_transtab, RgGpuAs),
        VMSTATE_UINT64(cur_transcfg, RgGpuAs),
        VMSTATE_UINT32(faultstatus, RgGpuAs),
        VMSTATE_UINT64(faultaddress, RgGpuAs),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_rg_gpu = {
    .name = TYPE_RG_GPU,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = rg_gpu_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(gpu_rawstat, RgGpuState),
        VMSTATE_UINT32(gpu_mask, RgGpuState),
        VMSTATE_UINT32(job_rawstat, RgGpuState),
        VMSTATE_UINT32(job_mask, RgGpuState),
        VMSTATE_UINT32(job_throttle, RgGpuState),
        VMSTATE_UINT32(mmu_rawstat, RgGpuState),
        VMSTATE_UINT32(mmu_mask, RgGpuState),
        VMSTATE_UINT32(shader_ready, RgGpuState),
        VMSTATE_UINT32(tiler_ready, RgGpuState),
        VMSTATE_UINT32(l2_ready, RgGpuState),
        VMSTATE_UINT32_ARRAY(pwr_override, RgGpuState, 2),
        VMSTATE_UINT32_ARRAY(perfcnt, RgGpuState, 8),
        VMSTATE_UINT32_ARRAY(config, RgGpuState, 4),
        VMSTATE_UINT32(coherency_enable, RgGpuState),
        VMSTATE_UINT32(flush_id, RgGpuState),
        VMSTATE_BOOL(cycle_running, RgGpuState),
        VMSTATE_INT64(cycle_start_ns, RgGpuState),
        VMSTATE_UINT64(cycle_base, RgGpuState),
        VMSTATE_UINT32(hang_jobs, RgGpuState),
        VMSTATE_UINT32(host_delay_us, RgGpuState),
        VMSTATE_STRUCT_ARRAY(slot, RgGpuState, RG_GPU_NUM_JS, 1, vmstate_rg_gpu_slot, RgGpuSlot),
        VMSTATE_STRUCT_ARRAY(as, RgGpuState, RG_GPU_NUM_AS, 1, vmstate_rg_gpu_as, RgGpuAs),
        VMSTATE_END_OF_LIST()
    },
};

static void rg_gpu_realize(DeviceState *dev, Error **errp)
{
    RgGpuState *s = RG_GPU(dev);
    unsigned i;

    if (!s->dma_mr) {
        error_setg(errp, TYPE_RG_GPU " 'dma-memory' link not set");
        return;
    }
    /* gpu@1800000 has no iommus property: what its page tables hold are plain bus addresses */
    address_space_init(&s->dma_as, s->dma_mr, "rg34xxsp-gpu");
    for (i = 0; i < RG_GPU_NUM_JS; i++) {
        s->slot[i].gpu = s;
        s->slot[i].timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, rg_gpu_slot_run, &s->slot[i]);
    }
}

static void rg_gpu_init(Object *obj)
{
    RgGpuState *s = RG_GPU(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);
    static const char * const job_names[JOB_TYPE_COUNT] = {
        [JOB_TYPE_NULL] = "null", [JOB_TYPE_WRITE_VALUE] = "write-value",
        [JOB_TYPE_CACHE_FLUSH] = "cache-flush", [JOB_TYPE_COMPUTE] = "compute",
        [JOB_TYPE_VERTEX] = "vertex", [JOB_TYPE_GEOMETRY] = "geometry", [JOB_TYPE_TILER] = "tiler",
        [JOB_TYPE_FUSED] = "fused", [JOB_TYPE_FRAGMENT] = "fragment",
        [JOB_TYPE_INDEXED_VERTEX] = "indexed-vertex",
    };
    const struct {
        const char *name;
        uint32_t *p;
    } stats[] = {
        { "resets", &s->stat_resets },
        { "jobs-not-executed", &s->stat_not_executed },
        { "jobs-hung", &s->stat_hung },
        { "mmu-faults", &s->stat_mmu_faults },
        { "pages-walked", &s->stat_pages_walked },
        { "as-updates", &s->stat_as_updates },
        { "frames", &s->stat_frames },
        { "frames-cleared", &s->stat_frames_cleared },
        { "frames-geometry-dropped", &s->stat_frames_geometry },
        { "frames-preload-dropped", &s->stat_frames_preload },
        { "rt-unsupported", &s->stat_rt_unsupported },
        { "clear-pixels", &s->stat_clear_pixels_lo },
        { "id-reads", &s->stat_feature_reads },
        { "last-rt-base", &s->last_rt_base },
        { "last-rt-word1", &s->last_rt_info },
        { "last-clear-pixel", &s->last_clear },
    };
    unsigned i;

    memory_region_init_io(&s->iomem, obj, &rg_gpu_ops, s, TYPE_RG_GPU, RG_GPU_MMIO_SIZE);
    sysbus_init_mmio(sbd, &s->iomem);
    sysbus_init_irq(sbd, &s->irq_job);
    sysbus_init_irq(sbd, &s->irq_mmu);
    sysbus_init_irq(sbd, &s->irq_gpu);

    /* counters and read-outs for a test, not hardware; "clear-pixels" wraps at 2^32 */
    for (i = 0; i < ARRAY_SIZE(stats); i++) {
        object_property_add_uint32_ptr(obj, stats[i].name, stats[i].p, OBJ_PROP_FLAG_READ);
    }
    for (i = 0; i < RG_GPU_NUM_JS; i++) {
        g_autofree char *a = g_strdup_printf("js%u-started", i);
        g_autofree char *b = g_strdup_printf("js%u-done", i);
        g_autofree char *c = g_strdup_printf("js%u-faulted", i);
        g_autofree char *d = g_strdup_printf("js%u-stopped", i);

        object_property_add_uint32_ptr(obj, a, &s->stat_started[i], OBJ_PROP_FLAG_READ);
        object_property_add_uint32_ptr(obj, b, &s->stat_done[i], OBJ_PROP_FLAG_READ);
        object_property_add_uint32_ptr(obj, c, &s->stat_faulted[i], OBJ_PROP_FLAG_READ);
        object_property_add_uint32_ptr(obj, d, &s->stat_stopped[i], OBJ_PROP_FLAG_READ);
    }
    for (i = 0; i < JOB_TYPE_COUNT; i++) {
        if (job_names[i]) {
            g_autofree char *n = g_strdup_printf("jobs-%s", job_names[i]);

            object_property_add_uint32_ptr(obj, n, &s->stat_jobs[i], OBJ_PROP_FLAG_READ);
        }
    }
    object_property_add_str(obj, "census", rg_gpu_get_census, NULL);
    s->render = rg_gpu_render_new(s, rg_gpu_render_mem);
    rg_gpu_render_add_props(s->render, obj);
    /* test aid, run time: the next <n> chains that start never finish (a hung GPU) */
    object_property_add_uint32_ptr(obj, "hang-jobs", &s->hang_jobs, OBJ_PROP_FLAG_READWRITE);
    object_property_add_uint32_ptr(obj, "host-delay-us", &s->host_delay_us, OBJ_PROP_FLAG_READWRITE);
}

static const Property rg_gpu_props[] = {
    DEFINE_PROP_LINK("dma-memory", RgGpuState, dma_mr, TYPE_MEMORY_REGION, MemoryRegion *),
    DEFINE_PROP_UINT32("job-ns", RgGpuState, job_ns, 50000),
    DEFINE_PROP_UINT32("clock-hz", RgGpuState, clock_hz, 648000000),
    DEFINE_PROP_BOOL("render", RgGpuState, render_on, true),
    DEFINE_PROP_BOOL("freeze-clock", RgGpuState, freeze_clock, true),
    DEFINE_PROP_UINT32("job-time-max-ms", RgGpuState, job_time_max_ms, 100),
};

static void rg_gpu_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = rg_gpu_realize;
    dc->vmsd = &vmstate_rg_gpu;
    rc->phases.hold = rg_gpu_reset_hold;
    device_class_set_props(dc, rg_gpu_props);
}

static const TypeInfo rg_gpu_types[] = {
    {
        .name = TYPE_RG_GPU,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(RgGpuState),
        .instance_init = rg_gpu_init,
        .class_init = rg_gpu_class_init,
    },
};

DEFINE_TYPES(rg_gpu_types)

/* ---- board glue (declared in include/hw/arm/rg34xxsp.h) ---- */

static bool rg_gpu_enabled;

static bool rg_gpu_get_enabled(Object *obj, Error **errp)
{
    return rg_gpu_enabled;
}

static void rg_gpu_set_enabled(Object *obj, bool value, Error **errp)
{
    rg_gpu_enabled = value;
}

void rg34xxsp_gpu_class_props(ObjectClass *machine_class)
{
    object_class_property_add_bool(machine_class, "gpu", rg_gpu_get_enabled, rg_gpu_set_enabled);
    object_class_property_set_description(machine_class, "gpu",
        "Mali-G31 register, MMU and job-manager model (default off: no GPU, panfrost fails to probe and "
        "frontends render in software; on: panfrost binds, but no shader runs, so GL shows clear colours only)");
}

void rg34xxsp_gpu_create(MachineState *machine, DeviceState *gic)
{
    DeviceState *dev;

    if (!rg_gpu_enabled) {
        return;                 /* the "gpu" background region of the machine stays: reads 0, as before */
    }
    dev = qdev_new(TYPE_RG_GPU);
    object_property_add_child(OBJECT(machine), "mali", OBJECT(dev));   /* "gpu" is the machine switch */
    object_property_set_link(OBJECT(dev), "dma-memory", OBJECT(get_system_memory()), &error_fatal);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(dev), 0, RG_GPU_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(dev), 0, qdev_get_gpio_in(gic, RG_GPU_SPI_JOB));
    sysbus_connect_irq(SYS_BUS_DEVICE(dev), 1, qdev_get_gpio_in(gic, RG_GPU_SPI_MMU));
    sysbus_connect_irq(SYS_BUS_DEVICE(dev), 2, qdev_get_gpio_in(gic, RG_GPU_SPI_GPU));
}
