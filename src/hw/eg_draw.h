#ifndef EG_DRAW_H
#define EG_DRAW_H

#include "eg_hw.h"
#include "eg_cp.h"

/*
 * 2D operations on the 3D engine (no 2D engine on Evergreen), after the
 * xf86-video-ati EXA code: solid fill = RECTLIST with a constant colour,
 * copy = textured RECTLIST with point sampling; raster operations through
 * CB_COLOR_CONTROL ROP3. Surfaces are linear, 68k-native byte order.
 */
struct EgSurf {
    ULONG Offset;       /* VRAM offset of pixel (0,0) */
    ULONG BytesPerRow;  /* multiple of 8 pixels */
    UWORD Width, Height;
    UBYTE Bpp;          /* 1, 2, 4 */
    UBYTE Pad[3];
};

struct XatiInfo;
struct EgDraw {
    struct EgHw *Hw;
    struct EgCp *Cp;
    void *Info;             /* struct XatiInfo */
    void *State;            /* struct radeon_accel_state */
    ULONG ShaderGpu;        /* GPU address of the shader block */
    ULONG StreamOff, StreamSize, StreamPos;
    ULONG TempOff, TempSize;/* GPU-only temporary surface */
    ULONG Ops;
    ULONG Overlaps;     /* copies that went through the temp surface */
    ULONG Wraps;        /* stream area wrapped (waits for the engine) */
    UBYTE Ready;
    UBYTE Pipe;             /* 0 unknown, 1 solid, 2 copy */
    UBYTE FillTmplOk;       /* bit 0: FillTmpl[0] holds a fill's ring block, bit 1: [1] one with a new pen */
    ULONG FillTmpl[2][16];
    UBYTE ShSynced;         /* shader cache flushed: bit 0 solid vs, 1 copy vs, 1 << (pipe + 1) ps */
    UBYTE SampWrap;         /* sampler 0: 0 unknown, 1 clamp, 2 wrap */
    UBYTE CbDirty;          /* colour buffer written since the last flush */
    UBYTE Pad;
    /* state cache (what the engine has now) */
    ULONG RtBase, RtPitch, RtH;
    UBYTE RtBpp, RtRop, TexBpp, Pad2;
    ULONG TexBase, TexPitch, TexH;
    ULONG ConstGpu, ConstPen, ConstGen;
    UBYTE ConstBpp, Pad3[3];
    ULONG StreamGen;        /* bumped when the stream area wraps */
    ULONG MonoEndian;       /* SQ_TEX ENDIAN_SWAP for 1-bit textures */
    ULONG ExpGpu, ExpFg, ExpBg, ExpGen;  /* expand constants bound now (ExpGpu 0: none) */
    UBYTE ExpBpp, ExpTransp, Pad4[2];
    /* lean draw (Finish): the vertex resource spans the stream area, each
     * draw moves SQ_VTX_BASE_VTX_LOC; 0 unknown / ~0 unknown */
    ULONG VtxStride, VtxGen, BaseVtx;
    ULONG ConstSyncGen;     /* stream generation the shader cache was synced for */
    UBYTE ConstSizeOk, ConstPad[3];
    /* 1-bit rows for templates and planar blits (eg_draw_mono): one
     * texture over the whole region, so a draw only moves the row */
    ULONG MonoOff, MonoRows, MonoRow, MonoGen, MonoBoundGen;
    UBYTE DrawState, Pad5[3];
    /* EG_PROFILE: section times of eg_draw_fill (state, vertices,
     * finish_op, fence, commit, empty), clock set by the chip */
    ULONG (*Clock)(void *arg);
    void *ClockArg;
    ULONG Prof[6];
    UBYTE InfoMem[64];
    UBYTE StateMem[160];
};

/* Upload shaders and prepare state. Offsets are VRAM offsets. */
BOOL eg_draw_init(struct EgDraw *d, struct EgHw *hw, struct EgCp *cp,
                  ULONG shaderOff, ULONG streamOff, ULONG streamSize,
                  ULONG tempOff, ULONG tempSize);
/* the engine state is unknown (other user of the ring, reset) */
void eg_draw_invalidate(struct EgDraw *d);
/* the ring goes to a 3D client: put back what it expects (eg3d.c) */
void eg_draw_handoff(struct EgDraw *d);

/* rop3: CB ROP3 code (0xCC copy, 0x55 invert dst, 0x66 xor, ...);
 * mask: 8-bit plane mask (only 0xff accepted except at 8 bpp: 0 or 0xff) */
BOOL eg_draw_fill(struct EgDraw *d, const struct EgSurf *s, WORD x, WORD y,
                  WORD w, WORD h, ULONG pen, UBYTE rop3);
BOOL eg_draw_copy(struct EgDraw *d, const struct EgSurf *src, WORD sx, WORD sy,
                  const struct EgSurf *dst, WORD dx, WORD dy, WORD w, WORD h,
                  UBYTE rop3);
/* Space for CPU-written data the engine reads next (1-bit textures):
 * 256-byte aligned, valid until the stream area wraps (which waits for the
 * engine first). NULL if the engine is not usable. */
/* Picasso96 pattern: mono = GPU address of 2^sizeLog2 rows of 16 bits
 * (bit-reversed, 64-byte pitch), repeated from (xoff, yoff) */
BOOL eg_draw_pattern(struct EgDraw *d, const struct EgSurf *s, WORD x, WORD y,
                     WORD w, WORD h, ULONG mono, UBYTE sizeLog2, UWORD xoff,
                     UWORD yoff, ULONG fg, ULONG bg, BOOL transparent, UBYTE rop3);
/* rtg.library Bresenham line of len+1 pixels from (x, y); see eg_draw.c */
BOOL eg_draw_line(struct EgDraw *d, const struct EgSurf *s, WORD x, WORD y,
                  WORD len, WORD minor, BOOL xMajor, WORD sx, WORD sy,
                  ULONG twoS, ULONG r0, ULONG twoL, ULONG pen, UBYTE rop3);
volatile UBYTE *eg_draw_upload(struct EgDraw *d, ULONG bytes, ULONG *gpu);

/* Space for `rows` rows of `nb` bytes of 1-bit data (MSB first): in the mono
 * region if it is set up (eg_draw_mono_region) and the rows fit, else in the
 * stream area. Returns the CPU address of the first row, NULL if no space;
 * m->PitchBits tells the row pitch. */
struct EgMono {
    ULONG Gpu, PitchBits, Row0;
    UBYTE Region, Pad[3];
};
void eg_draw_mono_region(struct EgDraw *d, ULONG off, ULONG size);
volatile ULONG *eg_draw_mono(struct EgDraw *d, ULONG nb, ULONG rows, struct EgMono *m);
/* expand rows from eg_draw_mono: texel (tx, 0) of them lands on (x, y) */
BOOL eg_draw_expand_mono(struct EgDraw *d, const struct EgSurf *s, WORD x, WORD y,
                         WORD w, WORD h, const struct EgMono *m, WORD tx, ULONG fg,
                         ULONG bg, BOOL transparent, UBYTE rop3);
/* 1-bit texture (FMT_1, pitchBits per row, texW x texH texels) expanded
 * into w x h pixels at x,y: bit 1 = fg, bit 0 = bg or untouched
 * (transparent); texel (tx, ty) lands on pixel (x, y). Bytes are MSB-first
 * as on the Amiga (the shader mirrors the bit order); texW is rounded up to
 * whole bytes. */
BOOL eg_draw_expand(struct EgDraw *d, const struct EgSurf *s, WORD x, WORD y,
                    WORD w, WORD h, ULONG mono, ULONG pitchBits, ULONG texW,
                    ULONG texH, WORD tx, WORD ty, ULONG fg, ULONG bg,
                    BOOL transparent, UBYTE rop3);
/* bit-reversed bytes: the texture unit reads a 1-bit texel row LSB-first in
 * each byte, Amiga bitmaps are MSB-first */
extern const UBYTE eg_bitrev[256];
/* rtg.library minterm (significant nibble in bits 3..0) -> ROP3 */
UBYTE eg_minterm_rop3(UBYTE minterm);

#endif
