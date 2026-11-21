#ifndef R2EG_H
#define R2EG_H

/*
 * r2eg -- an R200 command stream on the Radeon HD 5450.
 *
 * Two MiniGL libraries end in the command stream of a Radeon 9200:
 * RadeonGL's core (six packet types, a whitelist of registers) and the PPC
 * DLL of R200_MiniGL_PPC. r2eg keeps the R200's 3D registers and TCL memory
 * as a virtual chip (this file's R2Vchip), walks such a stream and hands
 * every draw, with the state it finds in the virtual chip, to a back end
 * that emits Evergreen commands (docs/05-r200-translator.md).
 *
 * OS-free C like the rest of src/hw: built for the chip's tools, for the GL
 * libraries and for the host tests.
 *
 * Byte order: an R200 stream is either stored as the CPU holds its dwords,
 * or byte-reversed by the CPU for the little-endian chip (RadeonGL's
 * "swap", its default). The walker is told which; values in the virtual
 * chip are always logical. Data the stream carries for the GPU to read
 * (immediate vertices) is NOT converted: the back end gets a pointer to the
 * stored dwords and the same swap flag.
 */

#include "eg_types.h"
#include "r200reg.h"
#include "r2pm4.h"

/* Registers 0x0000..0x33ff by (offset >> 2): the 3D state is below 0x3300 */
#define R2V_REG_WORDS   (0x3400UL / 4UL)
/* TCL vector memory: 0x200 vectors of 4 dwords (float bit patterns);
 * scalar memory: 0x200 dwords */
#define R2V_VEC_WORDS   (0x200UL * 4UL)
#define R2V_SCAL_WORDS  0x200UL
#define R2V_MAX_AOS     12UL

/* What changed since the back end last looked (R2Vchip.dirty). A write that
 * stores the value a register already has changes nothing. */
#define R2D_TARGET      0x0001UL    /* colour target address, pitch, format */
#define R2D_DEPTH       0x0002UL    /* depth target, test, write */
#define R2D_BLEND       0x0004UL    /* blend enable and functions, plane mask */
#define R2D_ALPHA       0x0008UL    /* alpha test */
#define R2D_VIEWPORT    0x0010UL    /* SE_VPORT_n, SE_VTE_CNTL */
#define R2D_SCISSOR     0x0020UL    /* RE_TOP_LEFT, RE_WIDTH_HEIGHT, RE_CNTL */
#define R2D_RASTER      0x0040UL    /* shading, culling, offset, point, line */
#define R2D_VSKEY       0x0080UL    /* vertex format, TCL control: the vertex shader's choice */
#define R2D_PSKEY       0x0100UL    /* unit enables, combiner: the pixel shader's choice */
#define R2D_VEC         0x0200UL    /* TCL vector memory (matrices, lights) */
#define R2D_SCAL        0x0400UL    /* TCL scalar memory */
#define R2D_CONST       0x0800UL    /* PP_TFACTOR_n, fog colour: pixel constants */
#define R2D_TEX         0x1000UL    /* a texture unit's registers: see tex_dirty */
#define R2D_ALL         0x1fffUL

struct R2Aos
{
    ULONG comps;        /* dwords per vertex in this array */
    ULONG stride;       /* dwords from one vertex to the next */
    ULONG gpu;          /* R200 GPU address of vertex 0 */
};

/* The virtual Radeon 9200: what its registers and TCL memory hold. It
 * outlives a stream, as the chip's own state does between two flushes. */
struct R2Vchip
{
    ULONG reg[R2V_REG_WORDS];
    ULONG vec[R2V_VEC_WORDS];
    ULONG scal[R2V_SCAL_WORDS];
    ULONG vec_addr;             /* the vector data port's next dword */
    ULONG scal_addr;            /* the scalar data port's next dword */
    ULONG dirty;                /* R2D_* */
    ULONG tex_dirty;            /* bit n: unit n */
    ULONG aos_n;                /* 3D_LOAD_VBPNTR's arrays */
    struct R2Aos aos[R2V_MAX_AOS];
    ULONG pend_cntl;            /* a 3D_DRAW_INDX_2 waits for its INDX_BUFFER */
    ULONG pend;
};

#define R2V_REG(v, r)   ((v)->reg[(r) >> 2])

#define R2DRAW_IMMD     1UL     /* vertices in the packet */
#define R2DRAW_VBUF     2UL     /* vertices 0..n-1 of the arrays */
#define R2DRAW_INDX     3UL     /* 16-bit indices into the arrays */

struct R2Draw
{
    ULONG kind;
    ULONG cntl;                 /* the control dword, logical */
    ULONG prim;                 /* R_VF_PRIM_* */
    ULONG count;                /* vertices; for R2DRAW_INDX: indices */
    ULONG vtx_dw;               /* dwords one vertex takes in the current format */
    const ULONG *immd;          /* R2DRAW_IMMD: count * vtx_dw dwords, as stored */
    ULONG swap;                 /* ... and whether they are stored byte-reversed */
    ULONG idx_gpu;              /* R2DRAW_INDX: R200 GPU address of the index list */
};

/* The walker's results. Negative values stop the walk. */
#define R2EG_OK         0L
#define R2EG_ETRUNC     (-1L)   /* a packet runs past the end of the stream */
#define R2EG_EPACKET    (-2L)   /* a packet type or opcode this stream may not contain */
#define R2EG_EREG       (-3L)   /* a register outside the virtual chip */
#define R2EG_ESTATE     (-4L)   /* INDX_BUFFER without its draw, a draw with no arrays */
#define R2EG_ESINK      (-5L)   /* the back end refused */

/* The back end the walker feeds. Each returns R2EG_OK or a negative value,
 * which stops the walk and becomes its result. */
struct R2Sink
{
    LONG (*draw)(void *ud, struct R2Vchip *v, const struct R2Draw *d);
    /* a sequence number written to a scratch register: the stream's fence */
    LONG (*fence)(void *ud, struct R2Vchip *v, ULONG scratch_reg, ULONG seq);
    /* WAIT_UNTIL: R_WAIT_CRTC_VLINE with CRTC_GUI_TRIG_VLINE set before it,
     * or the idle waits of a fence */
    LONG (*wait)(void *ud, struct R2Vchip *v, ULONG wait_until);
    void *ud;
};

/* A chip as R2E_TclDefaults and R2E_RasterDefaults would find it after a
 * reset: all zero, everything dirty. */
void R2V_Reset(struct R2Vchip *v);

/* Walk ndw dwords. swap: the stream is stored byte-reversed. */
LONG R2V_Walk(struct R2Vchip *v, const ULONG *stream, ULONG ndw, ULONG swap,
              const struct R2Sink *sink);

/* Dwords one vertex takes in formats fmt0/fmt1 (SE_VTX_FMT_0/1). */
ULONG R2V_VtxDwords(ULONG fmt0, ULONG fmt1);

/* The dirty group(s) a register belongs to; for a texture unit's register
 * *unit is set to the unit, else to ~0. 0: a register with no state behind
 * it for the back end (cache flushes, the data ports). */
ULONG R2V_Group(ULONG reg, ULONG *unit);

static __inline__ ULONG R2V_Swap32(ULONG v)
{
    return (v >> 24) | ((v >> 8) & 0xff00UL) | ((v << 8) & 0xff0000UL) | (v << 24);
}

#endif
