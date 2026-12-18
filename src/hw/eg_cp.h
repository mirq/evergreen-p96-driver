#ifndef EG_CP_H
#define EG_CP_H

#include "eg_hw.h"

extern const ULONG eg_pfp_ucode[1120];
extern const ULONG eg_me_ucode[1376];

/*
 * Command processor with its ring in VRAM. BUF_SWAP_32BIT makes the CP
 * fetch the ring as big-endian dwords, so the 68k writes plain longs.
 * Indirect buffers get the same swap (address bits 1:0 = 2). Nothing is
 * written back to system memory (RB_NO_UPDATE): the read pointer comes from
 * CP_RB_RPTR and fences are EOP writes into VRAM.
 */
struct EgCp {
    struct EgHw *Hw;
    volatile ULONG *Ring;   /* CPU pointer into the aperture */
    ULONG RingGpu;          /* GPU address (256-byte aligned) */
    ULONG RingDw;           /* size in dwords (power of 2) */
    ULONG Wptr;             /* next dword to write */
    ULONG Committed;        /* last WPTR given to the CP */
    ULONG LastRptr;         /* read pointer at the last check */
    volatile ULONG *Fence;  /* CPU pointer to the fence dword (VRAM) */
    ULONG FenceGpu;
    ULONG Seq;              /* last emitted fence */
    UBYTE Ready;
    UBYTE Dead;
    UWORD Pad;
    ULONG Timeouts;
    ULONG Waits;            /* 100 us sleeps for ring space (GPU behind) */
    ULONG Dwords;           /* dwords committed */
    ULONG Idles;            /* eg_cp_idle calls */
    ULONG IdleWaits;        /* 100 us sleeps waiting for a fence */
    ULONG FenceWptr;        /* Wptr right after the last fence packets */
    UBYTE Fenced;           /* the last commit ended with a fence */
    UBYTE FencePad[3];
};

/* GPU engine set-up for Cedar (Linux evergreen_gpu_init) */
void eg_gpu_init(struct EgHw *hw);
/* Load microcode, start the ring at VRAM offset ringOff (ringBytes, power
 * of two >= 4 KB), fence dword at fenceOff; ring test. */
BOOL eg_cp_init(struct EgCp *cp, struct EgHw *hw, ULONG ringOff,
                ULONG ringBytes, ULONG fenceOff);
void eg_cp_stop(struct EgCp *cp);

/* Reserve n dwords (waits for space, bounded); FALSE when the CP is dead */
BOOL eg_cp_begin(struct EgCp *cp, ULONG n);
#ifdef EG_CP_MIRROR
/* MiniGL builds: a buffer staged in fast RAM can be written through to its
 * VRAM home as it is built (EgCpMirror, NULL: off), so the bus writes
 * overlap the emitter's work instead of a copy loop afterwards. */
extern volatile ULONG *EgCpMirror;
#endif
/* One whole operation as a 16-dword block: t[0..n-1] as an earlier commit
 * put them on the ring (state, draw, EOP fence, pad header), t[i1] and
 * t[i2] replaced, the fence sequence at t[iseq] renewed; committed. The
 * ring must be at a 16-dword boundary with room (eg_cp_begin(cp, 16)). */
void eg_cp_block16(struct EgCp *cp, const ULONG *t, ULONG n, ULONG i1, ULONG v1,
                   ULONG i2, ULONG v2, ULONG iseq);
static __inline__ void eg_cp_out(struct EgCp *cp, ULONG v)
{
    cp->Ring[cp->Wptr] = v;
#ifdef EG_CP_MIRROR
    if (EgCpMirror)
        EgCpMirror[cp->Wptr] = v;
#endif
    cp->Wptr = (cp->Wptr + 1) & (cp->RingDw - 1);
}
/* Hand everything written so far to the CP */
void eg_cp_commit(struct EgCp *cp);
/* Emit a fence after all previous work; returns its sequence number */
ULONG eg_cp_fence(struct EgCp *cp);
ULONG eg_cp_fence_emit(struct EgCp *cp);
ULONG eg_cp_fence_emit_eop(struct EgCp *cp);
BOOL eg_cp_sync(struct EgCp *cp);
BOOL eg_cp_fence_done(struct EgCp *cp, ULONG seq);
/* Wait for a fence (bounded); FALSE on timeout */
BOOL eg_cp_wait(struct EgCp *cp, ULONG seq);
/* Wait until the CP has consumed the ring and the GPU is idle */
BOOL eg_cp_idle(struct EgCp *cp);
/* Execute an indirect buffer at VRAM offset ibOff, ndw dwords */
BOOL eg_cp_ib(struct EgCp *cp, ULONG ibOff, ULONG ndw);
/* Register writes through the ring */
void eg_cp_set_config(struct EgCp *cp, ULONG reg, ULONG v);
void eg_cp_set_context(struct EgCp *cp, ULONG reg, ULONG n);

/* soft reset of the gfx block; the CP must be re-initialised afterwards */
void eg_gfx_reset(struct EgHw *hw);

#endif
