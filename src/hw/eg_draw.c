/*
 * 2D drawing on the Evergreen 3D engine, after xf86-video-ati evergreen_exa.c
 * (MIT): EVERGREENPrepareSolid/Solid, EVERGREENDoPrepareCopy/AppendCopyVertex,
 * the overlapping-copy path through a temporary surface, and finish_op.
 * State emission is the copied evergreen_accel.c (src/hw/xati).
 *
 * Byte order: vertices and pens are written by the 68k as native longs; the
 * vertex fetch swaps 8-in-32, the colour buffer of a fill swaps 8-in-16 /
 * 8-in-32 like X on big-endian hosts. Copies need no swap: texture fetch and
 * colour write use the same format, so the bits round-trip unchanged.
 * Shader words and ALU constants are little-endian only: written swapped.
 */
#include "xati/xati_compat.h"
#include "eg_draw.h"
#include "eg_layout.h"
#include "eg_unorm.h"

#define SOLID_VS 0
#define SOLID_PS 512
#define COPY_VS  1024
#define COPY_PS  1536
#define EXPAND_PS 2048
#define PATTERN_PS 2560
#define LINE_PS 3072

static BOOL Expand(struct EgDraw *d, const struct EgSurf *s, WORD x, WORD y,
                   WORD w, WORD h, ULONG mono, ULONG pitchBits, ULONG texW,
                   ULONG texH, const ULONG tc[4], ULONG fg, ULONG bg,
                   BOOL transparent, UBYTE rop3, UBYTE pipe);

/* d->TexBase when resource 0 holds the mono region */
#define EG_TEX_MONO 0xfffffffeUL
#define SHADER_BYTES 2560

const UBYTE eg_bitrev[256] = {
    0x00, 0x80, 0x40, 0xc0, 0x20, 0xa0, 0x60, 0xe0, 0x10, 0x90, 0x50, 0xd0, 0x30, 0xb0, 0x70, 0xf0,
    0x08, 0x88, 0x48, 0xc8, 0x28, 0xa8, 0x68, 0xe8, 0x18, 0x98, 0x58, 0xd8, 0x38, 0xb8, 0x78, 0xf8,
    0x04, 0x84, 0x44, 0xc4, 0x24, 0xa4, 0x64, 0xe4, 0x14, 0x94, 0x54, 0xd4, 0x34, 0xb4, 0x74, 0xf4,
    0x0c, 0x8c, 0x4c, 0xcc, 0x2c, 0xac, 0x6c, 0xec, 0x1c, 0x9c, 0x5c, 0xdc, 0x3c, 0xbc, 0x7c, 0xfc,
    0x02, 0x82, 0x42, 0xc2, 0x22, 0xa2, 0x62, 0xe2, 0x12, 0x92, 0x52, 0xd2, 0x32, 0xb2, 0x72, 0xf2,
    0x0a, 0x8a, 0x4a, 0xca, 0x2a, 0xaa, 0x6a, 0xea, 0x1a, 0x9a, 0x5a, 0xda, 0x3a, 0xba, 0x7a, 0xfa,
    0x06, 0x86, 0x46, 0xc6, 0x26, 0xa6, 0x66, 0xe6, 0x16, 0x96, 0x56, 0xd6, 0x36, 0xb6, 0x76, 0xf6,
    0x0e, 0x8e, 0x4e, 0xce, 0x2e, 0xae, 0x6e, 0xee, 0x1e, 0x9e, 0x5e, 0xde, 0x3e, 0xbe, 0x7e, 0xfe,
    0x01, 0x81, 0x41, 0xc1, 0x21, 0xa1, 0x61, 0xe1, 0x11, 0x91, 0x51, 0xd1, 0x31, 0xb1, 0x71, 0xf1,
    0x09, 0x89, 0x49, 0xc9, 0x29, 0xa9, 0x69, 0xe9, 0x19, 0x99, 0x59, 0xd9, 0x39, 0xb9, 0x79, 0xf9,
    0x05, 0x85, 0x45, 0xc5, 0x25, 0xa5, 0x65, 0xe5, 0x15, 0x95, 0x55, 0xd5, 0x35, 0xb5, 0x75, 0xf5,
    0x0d, 0x8d, 0x4d, 0xcd, 0x2d, 0xad, 0x6d, 0xed, 0x1d, 0x9d, 0x5d, 0xdd, 0x3d, 0xbd, 0x7d, 0xfd,
    0x03, 0x83, 0x43, 0xc3, 0x23, 0xa3, 0x63, 0xe3, 0x13, 0x93, 0x53, 0xd3, 0x33, 0xb3, 0x73, 0xf3,
    0x0b, 0x8b, 0x4b, 0xcb, 0x2b, 0xab, 0x6b, 0xeb, 0x1b, 0x9b, 0x5b, 0xdb, 0x3b, 0xbb, 0x7b, 0xfb,
    0x07, 0x87, 0x47, 0xc7, 0x27, 0xa7, 0x67, 0xe7, 0x17, 0x97, 0x57, 0xd7, 0x37, 0xb7, 0x77, 0xf7,
    0x0f, 0x8f, 0x4f, 0xcf, 0x2f, 0xaf, 0x6f, 0xef, 0x1f, 0x9f, 0x5f, 0xdf, 0x3f, 0xbf, 0x7f, 0xff,
};

/* int -> IEEE single (exact below 2^24); the leading-one search is one
 * BFFFO on the 68020+ instead of a bit loop (~15 rounds per coordinate) */
static ULONG I2F(LONG n)
{
    ULONG s = 0, m, top;
    if (n == 0)
        return 0;
    if (n < 0) {
        s = 0x80000000UL;
        n = -n;
    }
    m = (ULONG)n;
    top = 31 - (ULONG)__builtin_clz(m);          /* bit index of the leading one */
    m = top <= 23 ? m << (23 - top) : m >> (top - 23);
    return s | ((top + 127) << 23) | (m & 0x007fffffUL);
}

/* n / 2^shift as a float (exact: only the exponent moves) */
static ULONG I2FShift(LONG n, UBYTE shift)
{
    ULONG f = I2F(n);
    return f ? f - ((ULONG)shift << 23) : 0;
}

static RADEONInfoPtr Info(struct EgDraw *d)
{
    return (RADEONInfoPtr)d->Info;
}

UBYTE eg_minterm_rop3(UBYTE m)
{
    /* rtg.library passes the minterm's significant nibble in bits 3..0:
     * bit 3 = S&D, 2 = S&~D, 1 = ~S&D, 0 = ~S&~D - the ROP3 layout for
     * (S, D) at P = 0 and P = 1 (GeForce7200.chip uses the same formula) */
    return (UBYTE)((m & 0x0f) * 0x11);
}

void eg_draw_invalidate(struct EgDraw *d);

static void WriteShaders(struct EgDraw *d, ULONG off)
{
    uint32_t buf[128];
    volatile ULONG *dst = (volatile ULONG *)(d->Hw->Vram + off);
    static const int place[7] = { SOLID_VS, SOLID_PS, COPY_VS, COPY_PS, EXPAND_PS,
                                  PATTERN_PS, LINE_PS };
    int k, i, n;

    for (k = 0; k < 7; ++k) {
        memset(buf, 0, sizeof(buf));
        switch (k) {
        case 0: n = evergreen_solid_vs(CHIP_FAMILY_CEDAR, buf); break;
        case 1: n = evergreen_solid_ps(CHIP_FAMILY_CEDAR, buf); break;
        case 2: n = evergreen_copy_vs(CHIP_FAMILY_CEDAR, buf); break;
        case 3: n = evergreen_copy_ps(CHIP_FAMILY_CEDAR, buf); break;
        case 4: n = evergreen_expand_ps(CHIP_FAMILY_CEDAR, buf); break;
        case 5: n = evergreen_pattern_ps(CHIP_FAMILY_CEDAR, buf); break;
        default: n = evergreen_line_ps(CHIP_FAMILY_CEDAR, buf); break;
        }
        /* buf holds cpu_to_le32() words: on the 68k a long write puts them
         * in memory little-endian, as the shader fetch expects */
        for (i = 0; i < n && i < 128; ++i)
            dst[place[k] / 4 + i] = buf[i];
    }
}

BOOL eg_draw_init(struct EgDraw *d, struct EgHw *hw, struct EgCp *cp,
                  ULONG shaderOff, ULONG streamOff, ULONG streamSize,
                  ULONG tempOff, ULONG tempSize)
{
    RADEONInfoPtr info;
    struct radeon_accel_state *st;

    if (sizeof(RADEONInfoRec) > sizeof(d->InfoMem) ||
        sizeof(struct radeon_accel_state) > sizeof(d->StateMem))
        return FALSE;
    memset(d, 0, sizeof(*d));
    d->Hw = hw;
    d->Cp = cp;
    d->Info = d->InfoMem;
    d->State = d->StateMem;
    info = Info(d);
    st = (struct radeon_accel_state *)d->State;
    info->cs = cp;
    info->accel_state = st;
    info->ChipFamily = CHIP_FAMILY_CEDAR;
    info->num_banks = 4;
    st->vbo.vb_start_op = -1;
    st->cbuf.vb_start_op = -1;
    d->ShaderGpu = hw->VramGpuBase + shaderOff;
    d->StreamOff = streamOff;
    d->StreamSize = streamSize;
    d->StreamPos = 0;
    d->TempOff = tempOff;
    d->TempSize = tempSize;
    {
        /* banks: MC_ARB_RAMCFG NOOFBANK (bits 0:1): 4/8/16 */
        ULONG ramcfg = eg_rd32(hw, 0x2760);
        static const int banks[4] = { 4, 8, 16, 16 };
        info->num_banks = banks[ramcfg & 3];
    }
    if (shaderOff + SHADER_BYTES > hw->ApertureLimit ||
        streamOff + streamSize > hw->ApertureLimit)
        return FALSE;
    WriteShaders(d, shaderOff);
    eg_draw_invalidate(d);
    d->Ready = cp->Ready;
    return d->Ready;
}

void eg_draw_invalidate(struct EgDraw *d)
{
    ((struct radeon_accel_state *)d->State)->XInited3D = 0;
    d->Pipe = 0;
    d->RtBase = d->TexBase = 0xffffffffUL;
    d->ConstGpu = 0;
    d->ExpGpu = 0;
    d->CbDirty = 1;
    d->VtxStride = 0;
    d->BaseVtx = 0xffffffffUL;
    d->DrawState = 0;
    d->ConstSyncGen = 0xffffffffUL;
    d->ConstSizeOk = 0;
}

/* space in the stream area (vertices, constants), 256-byte aligned */
static volatile ULONG *Stream(struct EgDraw *d, ULONG bytes, ULONG *gpu)
{
    ULONG pos = (d->StreamPos + 255) & ~255UL;

    if (pos + bytes > d->StreamSize) {
        /* wrap: everything that read the old contents must be done */
        d->Wraps++;
        eg_cp_idle(d->Cp);
        pos = 0;
        d->StreamGen++;
        /* a texture bound from the stream (patterns) is overwritten now */
        if (d->TexBase - (d->Hw->VramGpuBase + d->StreamOff) < d->StreamSize)
            d->TexBase = 0xffffffffUL;
    }
    d->StreamPos = pos + bytes;
    *gpu = d->Hw->VramGpuBase + d->StreamOff + pos;
    return (volatile ULONG *)(d->Hw->Vram + d->StreamOff + pos);
}

/* Place a surface for the engine: a 256-byte aligned base, the x bias of
 * the surface start, its pitch in pixels and the rows the operation needs.
 * The whole surface keeps one base (cached render target); a rectangle
 * that does not fit next to the bias gets a base of its own. */
static BOOL Place(struct EgDraw *d, const struct EgSurf *s, WORD x, WORD y,
                  WORD w, WORD h, ULONG *base, ULONG *xoff, LONG *yoff,
                  ULONG *pitch, ULONG *rows)
{
    ULONG a, p, sh = s->Bpp >> 1;      /* bpp 1, 2, 4 -> shift 0, 1, 2 */

    if (!s->Bpp || (s->BytesPerRow & ((8UL << sh) - 1)) || x < 0 || y < 0 ||
        w <= 0 || h <= 0 || x + w > s->Width || y + h > s->Height)
        return FALSE;
    p = s->BytesPerRow >> sh;
    if (p > 16384)
        return FALSE;
    *pitch = p;
    a = s->Offset;
    if (!(a & (s->Bpp - 1)) &&
        ((a & 255UL) >> sh) + (ULONG)x + (ULONG)w <= p && (ULONG)y + h <= 8192) {
        *base = d->Hw->VramGpuBase + (a & ~255UL);
        *xoff = (a & 255UL) >> sh;
        *yoff = 0;
        /* the whole surface: one height per surface keeps the render target
         * cached (a height per rectangle re-emitted it on most calls) */
        *rows = s->Height > 8192 ? 8192 : s->Height;
        return TRUE;
    }
    a = s->Offset + (ULONG)y * s->BytesPerRow + ((ULONG)x << sh);
    *base = d->Hw->VramGpuBase + (a & ~255UL);
    *xoff = ((a & 255UL) >> sh) - (ULONG)x;     /* plus x gives the column */
    *yoff = -(LONG)y;
    *rows = (ULONG)h;
    if ((a & (s->Bpp - 1)) || ((a & 255UL) >> sh) + (ULONG)w > p ||
        (ULONG)h > 16384)
        return FALSE;
    return TRUE;
}

static void Begin(struct EgDraw *d)
{
    RADEONInfoPtr info = Info(d);
    struct radeon_accel_state *st = (struct radeon_accel_state *)d->State;

    if (!st->XInited3D) {
        evergreen_set_default_state(info);
        evergreen_set_generic_scissor(info, 0, 0, 16384, 16384);
        evergreen_set_screen_scissor(info, 0, 0, 16384, 16384);
        evergreen_set_window_scissor(info, 0, 0, 16384, 16384);
        d->Pipe = 0;
        d->ShSynced = 0;
        d->SampWrap = 0;
        d->RtBase = d->TexBase = 0xffffffffUL;
        d->ConstGpu = 0;
        d->ExpGpu = 0;
        d->VtxStride = 0;
        d->BaseVtx = 0xffffffffUL;
        d->DrawState = 0;
        d->ConstSyncGen = 0xffffffffUL;
        d->ConstSizeOk = 0;
    }
}

static void Target(struct EgDraw *d, ULONG base, ULONG pitch, ULONG h,
                   UBYTE bpp, UBYTE rop3)
{
    RADEONInfoPtr info = Info(d);
    cb_config_t cb;

    if (base == d->RtBase && pitch == d->RtPitch && h == d->RtH &&
        bpp == d->RtBpp && rop3 == d->RtRop)
        return;
    CLEAR(cb);
    cb.id = 0;
    cb.w = pitch;
    cb.h = h;
    cb.base = base;
    /* pixels are 68k-native: 8-in-16 / 8-in-32 swap on the way to memory
     * (texture fetches swap back, so copies keep the bytes) */
    if (bpp == 1) {
        cb.format = COLOR_8;
        cb.comp_swap = 3;
    } else if (bpp == 2) {
        cb.format = COLOR_5_6_5;
        cb.comp_swap = 2;
        cb.endian = ENDIAN_8IN16;
    } else {
        cb.format = COLOR_8_8_8_8;
        cb.comp_swap = 1;
        cb.endian = ENDIAN_8IN32;
    }
    cb.source_format = EXPORT_4C_16BPC;
    cb.blend_clamp = 1;
    cb.pmask = 0xf;
    cb.rop = rop3;
    /* linear aligned (64-pixel pitch) renders faster than linear general */
    cb.array_mode = (pitch & 63) ? 0 : 1;
    cb.non_disp_tiling = 1;
    /* the first target after a state reset sets everything */
    cb.lean = d->RtBase != 0xffffffffUL;
    evergreen_set_render_target(info, &cb, RADEON_GEM_DOMAIN_VRAM);
    d->RtBase = base;
    d->RtPitch = pitch;
    d->RtH = h;
    d->RtBpp = bpp;
    d->RtRop = rop3;
}

static void Shaders(struct EgDraw *d, UBYTE pipe)
{
    RADEONInfoPtr info = Info(d);
    shader_config_t vs_conf, ps_conf;

    UBYTE old = d->Pipe, vsBit = pipe == 1 ? 1 : 2, psBit = (UBYTE)(1U << (pipe + 1));

    if (old == pipe)
        return;
    /* Only what differs from the pipe set now (a fill between two texts sent
     * all of it twice, ~45 dwords each way): the kill bit, the vertex shader
     * and interpolant (solid against the rest), the pixel shader, the
     * sampler's wrap mode; each shader's cache flush once per state reset. */
    if (!old || (old >= 3) != (pipe >= 3)) {
        ScrnInfoPtr pScrn = info;
        /* the expand shader kills transparent pixels */
        BEGIN_BATCH(3);
        EREG(DB_SHADER_CONTROL, (EARLY_Z_THEN_LATE_Z << Z_ORDER_shift) |
                                DUAL_EXPORT_ENABLE_bit |
                                (pipe >= 3 ? KILL_ENABLE_bit : 0));
        END_BATCH();
    }
    CLEAR(vs_conf);
    CLEAR(ps_conf);
    if (!old || (old == 1) != (pipe == 1)) {
    vs_conf.no_sync = (d->ShSynced & vsBit) != 0;
    vs_conf.shader_addr = d->ShaderGpu + (pipe == 1 ? SOLID_VS : COPY_VS);
    vs_conf.shader_size = 512;
    vs_conf.num_gprs = 2;
    vs_conf.stack_size = 0;
    evergreen_vs_setup(info, &vs_conf, RADEON_GEM_DOMAIN_VRAM);
    evergreen_set_spi(info, 0, pipe == 1 ? 0 : 1);
    }
    ps_conf.no_sync = (d->ShSynced & psBit) != 0;
    d->ShSynced |= vsBit | psBit;
    ps_conf.shader_addr = d->ShaderGpu + (pipe == 1 ? SOLID_PS : pipe == 2 ? COPY_PS :
                                          pipe == 3 ? EXPAND_PS : pipe == 4 ? PATTERN_PS :
                                          LINE_PS);
    ps_conf.shader_size = 512;
    ps_conf.num_gprs = pipe >= 3 ? 2 : 1;
    ps_conf.stack_size = 0;
    ps_conf.clamp_consts = 0;
    ps_conf.export_mode = 2;
    evergreen_ps_setup(info, &ps_conf, RADEON_GEM_DOMAIN_VRAM);
    /* the sampler and the texcoord interpolant belong to the textured
     * pipes (they used to be set for the solid pipe only, so copies and
     * expands ran with whatever a 3D client had left in sampler 0) */
    if (pipe != 1 && d->SampWrap != (pipe == 4 ? 2 : 1)) {
        /* resource 0 is not touched by a pipe change: d->TexBase stays */
        tex_sampler_t samp;
        d->SampWrap = pipe == 4 ? 2 : 1;
        CLEAR(samp);
        samp.id = 0;
        /* pattern: normalized coordinates, the 16 x 2^n texture repeats */
        samp.clamp_x = pipe == 4 ? SQ_TEX_WRAP : SQ_TEX_CLAMP_LAST_TEXEL;
        samp.clamp_y = pipe == 4 ? SQ_TEX_WRAP : SQ_TEX_CLAMP_LAST_TEXEL;
        samp.clamp_z = SQ_TEX_WRAP;
        samp.xy_mag_filter = SQ_TEX_XY_FILTER_POINT;
        samp.xy_min_filter = SQ_TEX_XY_FILTER_POINT;
        samp.mc_coord_truncate = 1;
        samp.z_filter = SQ_TEX_Z_FILTER_NONE;
        samp.mip_filter = 0;
        evergreen_set_tex_sampler(info, &samp);
    }
    d->Pipe = pipe;
}

#ifdef EG_PROFILE_DRAW
#define PT(d) ((d)->Clock ? (d)->Clock((d)->ClockArg) : 0)
#define PADD(d, k, t0) do { ULONG t1_ = PT(d); (d)->Prof[k] += t1_ - (t0); (t0) = t1_; } while (0)
#else
#define PT(d) 0
#define PADD(d, k, t0) do { (void)(t0); } while (0)
#endif

/*
 * End of every operation: draw the RECTLIST at vbGpu, fence, commit.
 * Leaner than xati's evergreen_finish_op (27 dwords): the vertex resource
 * spans the whole stream area and is bound once per stride and stream
 * generation (with the texture-cache flush the vertex fetch needs, Cedar
 * fetches vertices through TC); each draw only moves SQ_VTX_BASE_VTX_LOC
 * (MiniGL expects it 0 when it takes the ring: eg_draw_handoff). Primitive
 * and index type are set once. 6 dwords per draw, then the fence.
 */
static void FinishPrim(struct EgDraw *d, ULONG vbGpu, ULONG vbBytes, ULONG vtxSize,
                       UBYTE prim)
{
    RADEONInfoPtr info = Info(d);
    ScrnInfoPtr pScrn = info;
    ULONG streamGpu = d->Hw->VramGpuBase + d->StreamOff, base;
    ULONG t = PT(d);

    if (d->VtxStride != vtxSize || d->VtxGen != d->StreamGen) {
        BEGIN_BATCH(5 + 10);
        PACK3(IT_SURFACE_SYNC, 4);
        E32(TC_ACTION_ENA_bit);
        E32((d->StreamSize + 255) >> 8);
        E32(streamGpu >> 8);
        E32(10);
        PACK0(SQ_FETCH_RESOURCE + SQ_FETCH_RESOURCE_vs * SQ_FETCH_RESOURCE_offset, 8);
        E32(streamGpu);                                   /* BASE_ADDRESS */
        E32(d->StreamSize - 1);                           /* SIZE (bytes - 1) */
        E32((vtxSize << SQ_VTX_CONSTANT_WORD2_0__STRIDE_shift) |
            ((ULONG)SQ_ENDIAN_8IN32 << SQ_VTX_CONSTANT_WORD2_0__ENDIAN_SWAP_shift));
        E32(((ULONG)SQ_SEL_X << SQ_VTX_CONSTANT_WORD3_0__DST_SEL_X_shift) |
            ((ULONG)SQ_SEL_Y << SQ_VTX_CONSTANT_WORD3_0__DST_SEL_Y_shift) |
            ((ULONG)SQ_SEL_Z << SQ_VTX_CONSTANT_WORD3_0__DST_SEL_Z_shift) |
            ((ULONG)SQ_SEL_W << SQ_VTX_CONSTANT_WORD3_0__DST_SEL_W_shift));
        E32(0);
        E32(0);
        E32(0);
        E32((ULONG)SQ_TEX_VTX_VALID_BUFFER << SQ_VTX_CONSTANT_WORD7_0__TYPE_shift);
        END_BATCH();
        d->VtxStride = vtxSize;
        d->VtxGen = d->StreamGen;
    }
    /* DrawState: the primitive type set now, 0 unknown */
    if (!d->DrawState) {
        BEGIN_BATCH(4);
        PACK3(IT_INDEX_TYPE, 1);
        E32(IT_INDEX_TYPE_SWAP_MODE(ENDIAN_8IN32) | DI_INDEX_SIZE_16_BIT);
        PACK3(IT_NUM_INSTANCES, 1);
        E32(1);
        END_BATCH();
    }
    if (d->DrawState != prim) {
        BEGIN_BATCH(3);
        EREG(VGT_PRIMITIVE_TYPE, prim);
        END_BATCH();
        d->DrawState = prim;
    }
    base = (vbGpu - streamGpu) >> (vtxSize == 16 ? 4 : 3);   /* strides 8, 16 */
    BEGIN_BATCH(6);
    if (base != d->BaseVtx) {
        EREG(SQ_VTX_BASE_VTX_LOC, base);
        d->BaseVtx = base;
    }
    PACK3(IT_DRAW_INDEX_AUTO, 2);
    E32(vbBytes >> (vtxSize == 16 ? 4 : 3));
    E32(DI_SRC_SEL_AUTO_INDEX);
    END_BATCH();
    PADD(d, 2, t);
    eg_cp_fence_emit_eop(d->Cp); /* WaitBlitter reads it (eg_cp_sync) */
    PADD(d, 3, t);
    eg_cp_commit(d->Cp);
    PADD(d, 4, t);
    PADD(d, 5, t);
    d->CbDirty = 1;
    d->Ops++;
}

static void Finish(struct EgDraw *d, ULONG vbGpu, ULONG vbBytes, ULONG vtxSize)
{
    FinishPrim(d, vbGpu, vbBytes, vtxSize, DI_PT_RECTLIST);
}

/* Before a 3D client takes the ring: the state it expects from us */
void eg_draw_handoff(struct EgDraw *d)
{
    RADEONInfoPtr info = Info(d);
    ScrnInfoPtr pScrn = info;

    /* only when a 2D draw moved it: after a 3D client (BaseVtx unknown,
     * ~0) it is still 0 by the client's own contract. This ran on every
     * Eg3DLock and cost GLQuake 13% (demo1 30.0 -> 26.0 fps) until
     * 2026-12-18. No commit: the client's submission follows at once. */
    if (!d->Ready || d->Cp->Dead || d->BaseVtx == 0 || d->BaseVtx == 0xffffffffUL)
        return;
    BEGIN_BATCH(3);
    EREG(SQ_VTX_BASE_VTX_LOC, 0);
    END_BATCH();
    d->BaseVtx = 0;
}

/* pen as raw pixel bits -> the target format's channel fields (r, g, b, a
 * in constant order) and their widths in bits */
static void PenFields(ULONG pen, UBYTE bpp, ULONG f[4], UBYTE bits[4])
{
    if (bpp == 1) {
        f[0] = f[1] = f[2] = 0;
        f[3] = pen & 0xff;
        bits[0] = bits[1] = bits[2] = bits[3] = 8;
    } else if (bpp == 2) {
        f[0] = (pen >> 11) & 31; f[1] = (pen >> 5) & 63; f[2] = pen & 31; f[3] = 1;
        bits[0] = 5; bits[1] = 6; bits[2] = 5; bits[3] = 0;   /* a = 1.0 */
    } else {
        f[0] = (pen >> 16) & 0xff; f[1] = (pen >> 8) & 0xff; f[2] = pen & 0xff;
        f[3] = (pen >> 24) & 0xff;
        bits[0] = bits[1] = bits[2] = bits[3] = 8;
    }
}

/* n / (2^bits - 1) as an IEEE float, n may be negative */
static ULONG UnormF(LONG n, UBYTE bits)
{
    ULONG s = n < 0 ? 0x80000000UL : 0, m = (ULONG)(n < 0 ? -n : n), v;
    if (bits == 0)
        return n ? 0x3f800000UL | s : 0;
    v = bits == 5 ? eg_unorm5[m & 31] : bits == 6 ? eg_unorm6[m & 63] : eg_unorm8[m & 0xff];
    return v ? v | s : 0;
}

/*
 * Bind the pixel shader's constant buffer at cgpu (a fresh 256-byte block of
 * the stream area). Stream addresses only move forward until a wrap and a
 * block is one constant-cache line, so a fresh block cannot be cached: the
 * shader-cache sync is needed once per stream generation, not per upload;
 * the buffer size is set once (a 3D client resets both). 3 dwords instead of
 * 13 for every new pen.
 */
static void BindConst(struct EgDraw *d, ULONG cgpu)
{
    RADEONInfoPtr info = Info(d);
    ScrnInfoPtr pScrn = info;

    if (d->ConstSyncGen != d->StreamGen) {
        BEGIN_BATCH(5);
        PACK3(IT_SURFACE_SYNC, 4);
        E32(SH_ACTION_ENA_bit);
        E32((d->StreamSize + 255) >> 8);
        E32((d->Hw->VramGpuBase + d->StreamOff) >> 8);
        E32(10);
        END_BATCH();
        d->ConstSyncGen = d->StreamGen;
    }
    if (!d->ConstSizeOk) {
        BEGIN_BATCH(3);
        EREG(SQ_ALU_CONST_BUFFER_SIZE_PS_0, 1);
        END_BATCH();
        d->ConstSizeOk = 1;
    }
    BEGIN_BATCH(3);
    EREG(SQ_ALU_CONST_CACHE_PS_0, cgpu >> 8);
    END_BATCH();
}

/* pen as raw pixel bits -> r, g, b, a floats in the target format's fields
 * (ALU constants are read little-endian) */
static void PenConst(volatile ULONG *c, ULONG pen, UBYTE bpp)
{
    ULONG r, g, b, a;
    if (bpp == 1) {
        r = g = b = 0;
        a = eg_unorm8[pen & 0xff];
    } else if (bpp == 2) {
        r = eg_unorm5[(pen >> 11) & 31];
        g = eg_unorm6[(pen >> 5) & 63];
        b = eg_unorm5[pen & 31];
        a = 0x3f800000UL;
    } else {
        a = eg_unorm8[(pen >> 24) & 0xff];
        r = eg_unorm8[(pen >> 16) & 0xff];
        g = eg_unorm8[(pen >> 8) & 0xff];
        b = eg_unorm8[pen & 0xff];
    }
    c[0] = eg_swap32(r);
    c[1] = eg_swap32(g);
    c[2] = eg_swap32(b);
    c[3] = eg_swap32(a);
}

BOOL eg_draw_fill(struct EgDraw *d, const struct EgSurf *s, WORD x, WORD y,
                  WORD w, WORD h, ULONG pen, UBYTE rop3)
{
    ULONG base, xoff, pitch, rows, vgpu;
    LONG yoff;
    volatile ULONG *v;

    ULONG pt, w0;
    BOOL plain, newPen = FALSE;

    if (!d->Ready || d->Cp->Dead ||
        !Place(d, s, x, y, w, h, &base, &xoff, &yoff, &pitch, &rows))
        return FALSE;
    pt = PT(d);
    /* Nothing changed since the last fill but the rectangle and perhaps the
     * pen (same target, vertex binding): its ring block again with a new
     * vertex base, constant block and fence sequence, instead of going
     * through the emitters (36 -> 28 us on the 68060; the bus accesses
     * alone are 18) */
    if (d->Pipe == 1 && ((struct radeon_accel_state *)d->State)->XInited3D &&
        base == d->RtBase && pitch == d->RtPitch && rows == d->RtH &&
        s->Bpp == d->RtBpp && rop3 == d->RtRop &&
        d->VtxStride == 8 && d->VtxGen == d->StreamGen &&
        d->DrawState == DI_PT_RECTLIST && !(d->Cp->Wptr & 15) &&
        ((d->StreamPos + 255) & ~255UL) + 256 + 24 <= d->StreamSize) {
        BOOL same = d->ConstGpu && pen == d->ConstPen && s->Bpp == d->ConstBpp &&
                    d->ConstGen == d->StreamGen;
        if ((same ? (d->FillTmplOk & 1)
                  : (d->FillTmplOk & 2) && d->ConstSyncGen == d->StreamGen && d->ConstSizeOk) &&
            eg_cp_begin(d->Cp, 16)) {
            ULONG x0 = I2F((LONG)(xoff + x)), y1 = I2F(y + yoff + h), cgpu = 0;
            if (!same) {
                PenConst(Stream(d, 256, &cgpu), pen, s->Bpp);
                d->ConstGpu = cgpu;
                d->ExpGpu = 0;
                d->ConstPen = pen;
                d->ConstBpp = s->Bpp;
                d->ConstGen = d->StreamGen;
            }
            v = Stream(d, 24, &vgpu);
            v[0] = x0;                        v[1] = I2F(y + yoff);
            v[2] = x0;                        v[3] = y1;
            v[4] = I2F((LONG)(xoff + x + w)); v[5] = y1;
            d->BaseVtx = (vgpu - (d->Hw->VramGpuBase + d->StreamOff)) >> 3;
            if (same)
                eg_cp_block16(d->Cp, d->FillTmpl[0], 13, 2, d->BaseVtx, 2, d->BaseVtx, 10);
            else
                eg_cp_block16(d->Cp, d->FillTmpl[1], 16, 2, cgpu >> 8, 5, d->BaseVtx, 13);
            d->CbDirty = 1;
            d->Ops++;
            return TRUE;
        }
    }
    Begin(d);
    Shaders(d, 1);
    Target(d, base, pitch, rows, s->Bpp, rop3);
    w0 = d->Cp->Wptr;
    plain = !(w0 & 15) && w0 == d->Cp->Committed && d->VtxStride == 8 &&
            d->VtxGen == d->StreamGen && d->DrawState == DI_PT_RECTLIST &&
            d->FillTmplOk != 3;
    if (!d->ConstGpu || pen != d->ConstPen || s->Bpp != d->ConstBpp ||
        d->ConstGen != d->StreamGen) {
        newPen = d->ConstSyncGen == d->StreamGen && d->ConstSizeOk;
        plain = plain && newPen;
        ULONG cgpu;
        volatile ULONG *c;
        c = Stream(d, 256, &cgpu);
        PenConst(c, pen, s->Bpp);
        /* constant buffer (evergreen_set_alu_consts without its in-place swap) */
        BindConst(d, cgpu);
        d->ConstGpu = cgpu;
        d->ExpGpu = 0;
        d->ConstPen = pen;
        d->ConstBpp = s->Bpp;
        d->ConstGen = d->StreamGen;
    }
    PADD(d, 0, pt);
    v = Stream(d, 24, &vgpu);
    v[0] = I2F((LONG)(xoff + x));     v[1] = I2F(y + yoff);
    v[2] = I2F((LONG)(xoff + x));     v[3] = I2F(y + yoff + h);
    v[4] = I2F((LONG)(xoff + x + w)); v[5] = I2F(y + yoff + h);
    PADD(d, 1, pt);
    {
        /* a fill that needed no state is exactly one 16-dword block (draw 6,
         * fence 6, pad), with a new pen 15 dwords and a 1-dword pad: kept as
         * the templates (their contents do not depend on the fill) */
        ULONG k, f = d->Cp->FenceWptr - w0;
        Finish(d, vgpu, 24, 8);
        f = d->Cp->FenceWptr - w0;
        if (plain && !d->Cp->Dead &&
            d->Cp->Committed == ((w0 + 16) & (d->Cp->RingDw - 1)) &&
            (f == 12 || (f == 15 && newPen))) {
            ULONG *t = d->FillTmpl[f == 15];
            for (k = 0; k < 16; ++k)
                t[k] = d->Cp->Ring[w0 + k];
            d->FillTmplOk |= f == 15 ? 2 : 1;
        }
    }
    return !d->Cp->Dead;
}

static void Texture(struct EgDraw *d, ULONG base, ULONG pitch, ULONG h, UBYTE bpp)
{
    RADEONInfoPtr info = Info(d);
    ScrnInfoPtr pScrn = info;
    tex_resource_t tex;

    /* data the engine wrote must reach memory before the texture reads it */
    if (d->CbDirty) {
        BEGIN_BATCH(7);
        PACK3(IT_SURFACE_SYNC, 4);
        E32(CB_ACTION_ENA_bit | CB0_DEST_BASE_ENA_bit);
        E32(0xffffffffUL);
        E32(0);
        E32(10);
        END_BATCH();
        d->CbDirty = 0;
    }
    /* the same texture as bound now: only its cache needs invalidating
     * (screen-to-screen copies; saves the 12-dword resource) */
    if (base == d->TexBase && pitch == d->TexPitch && h == d->TexH && bpp == d->TexBpp) {
        BEGIN_BATCH(5);
        PACK3(IT_SURFACE_SYNC, 4);
        E32(TC_ACTION_ENA_bit);
        E32((pitch * h * bpp + 255) >> 8);
        E32(base >> 8);
        E32(10);
        END_BATCH();
        return;
    }
    CLEAR(tex);
    tex.id = 0;
    tex.w = pitch;
    tex.h = h;
    tex.pitch = pitch;
    tex.depth = 0;
    tex.dim = SQ_TEX_DIM_2D;
    tex.base = base;
    tex.mip_base = base;
    tex.size = pitch * h * bpp;
    if (bpp == 1) {
        tex.format = FMT_8;
        tex.dst_sel_x = SQ_SEL_1;
        tex.dst_sel_y = SQ_SEL_1;
        tex.dst_sel_z = SQ_SEL_1;
        tex.dst_sel_w = SQ_SEL_X;
    } else if (bpp == 2) {
        tex.format = FMT_5_6_5;
        tex.dst_sel_x = SQ_SEL_Z;
        tex.dst_sel_y = SQ_SEL_Y;
        tex.dst_sel_z = SQ_SEL_X;
        tex.dst_sel_w = SQ_SEL_1;
        tex.endian = SQ_ENDIAN_8IN16;
    } else {
        tex.format = FMT_8_8_8_8;
        tex.dst_sel_x = SQ_SEL_Z;
        tex.dst_sel_y = SQ_SEL_Y;
        tex.dst_sel_z = SQ_SEL_X;
        tex.dst_sel_w = SQ_SEL_W;
        tex.endian = SQ_ENDIAN_8IN32;
    }
    tex.array_mode = 0;    /* linear aligned measured slower for copy sources */
    /* carries the texture cache invalidation */
    evergreen_set_tex_resource(info, &tex, RADEON_GEM_DOMAIN_VRAM);
    d->TexBase = base;
    d->TexPitch = pitch;
    d->TexH = h;
    d->TexBpp = bpp;
}

static BOOL CopyOnce(struct EgDraw *d, ULONG sbase, LONG sx, LONG sy,
                     ULONG spitch, ULONG sh, ULONG dbase, LONG dx, LONG dy,
                     ULONG dpitch, ULONG dh, WORD w, WORD h, UBYTE bpp, UBYTE rop3)
{
    ULONG vgpu;
    volatile ULONG *v;

    Begin(d);
    Shaders(d, 2);
    Texture(d, sbase, spitch, sh, bpp);
    Target(d, dbase, dpitch, dh, bpp, rop3);
    v = Stream(d, 48, &vgpu);
    v[0] = I2F(dx);         v[1] = I2F(dy);
    v[2] = I2F(sx);         v[3] = I2F(sy);
    v[4] = I2F(dx);         v[5] = I2F(dy + h);
    v[6] = I2F(sx);         v[7] = I2F(sy + h);
    v[8] = I2F(dx + w);     v[9] = I2F(dy + h);
    v[10] = I2F(sx + w);    v[11] = I2F(sy + h);
    Finish(d, vgpu, 48, 16);
    return !d->Cp->Dead;
}

BOOL eg_draw_copy(struct EgDraw *d, const struct EgSurf *src, WORD sx, WORD sy,
                  const struct EgSurf *dst, WORD dx, WORD dy, WORD w, WORD h,
                  UBYTE rop3)
{
    ULONG sb, sxo, sp, sr, db, dxo, dp, dr, s0, s1, d0, d1;
    LONG syo, dyo;

    if (!d->Ready || d->Cp->Dead || src->Bpp != dst->Bpp ||
        !Place(d, src, sx, sy, w, h, &sb, &sxo, &syo, &sp, &sr) ||
        !Place(d, dst, dx, dy, w, h, &db, &dxo, &dyo, &dp, &dr))
        return FALSE;
    /* byte ranges touched: overlapping copies go through the temp surface
     * (the engine gives no ordering guarantee between texels and pixels) */
    s0 = src->Offset + (ULONG)sy * src->BytesPerRow;
    s1 = s0 + (ULONG)(h - 1) * src->BytesPerRow + (ULONG)(sx + w) * src->Bpp;
    s0 += (ULONG)sx * src->Bpp;
    d0 = dst->Offset + (ULONG)dy * dst->BytesPerRow;
    d1 = d0 + (ULONG)(h - 1) * dst->BytesPerRow + (ULONG)(dx + w) * dst->Bpp;
    d0 += (ULONG)dx * dst->Bpp;
    if (s0 < d1 && d0 < s1) {
        ULONG tp = (((ULONG)w + 63) & ~63UL);
        ULONG tbase = d->Hw->VramGpuBase + d->TempOff;
        if (tp * (ULONG)h * src->Bpp > d->TempSize)
            return FALSE;
        d->Overlaps++;
        if (!CopyOnce(d, sb, (LONG)(sxo + sx), sy + syo, sp, sr, tbase, 0, 0, tp,
                      ((ULONG)h + 255) & ~255UL, w, h, src->Bpp, 0xCC))
            return FALSE;
        /* the second pass reads what the first wrote (Texture() flushes) */
        return CopyOnce(d, tbase, 0, 0, tp, ((ULONG)h + 255) & ~255UL, db,
                        (LONG)(dxo + dx), dy + dyo, dp, dr, w, h, src->Bpp, rop3);
    }
    return CopyOnce(d, sb, (LONG)(sxo + sx), sy + syo, sp, sr, db,
                    (LONG)(dxo + dx), dy + dyo, dp, dr, w, h, src->Bpp, rop3);
}

/*
 * A line of len+1 pixels from (x, y) as rtg.library's Bresenham sets them
 * (line ps): the bounding box is drawn and the shader keeps the pixels with
 * 0 <= r0 + 2a*twoS/2 - 2b*twoL/2 < twoL, a = steps along the major axis
 * (dx/dy its direction), b = steps along the minor axis, minor = the minor
 * steps over the whole line. Values must stay below 2^24 (caller checks).
 */
BOOL eg_draw_line(struct EgDraw *d, const struct EgSurf *s, WORD x, WORD y,
                  WORD len, WORD minor, BOOL xMajor, WORD sx, WORD sy,
                  ULONG twoS, ULONG r0, ULONG twoL, ULONG pen, UBYTE rop3)
{
    WORD x1 = xMajor ? x + sx * len : x + sx * minor;
    WORD y1 = xMajor ? y + sy * minor : y + sy * len;
    WORD left = x < x1 ? x : x1, top = y < y1 ? y : y1;
    WORD w = (WORD)((x < x1 ? x1 - x : x - x1) + 1);
    WORD h = (WORD)((y < y1 ? y1 - y : y - y1) + 1);
    ULONG base, xoff, pitch, rows, vgpu, cgpu, k;
    LONG yoff;
    volatile ULONG *v, *c;

    if (!d->Ready || d->Cp->Dead ||
        !Place(d, s, left, top, w, h, &base, &xoff, &yoff, &pitch, &rows))
        return FALSE;
    Begin(d);
    Shaders(d, 5);
    Target(d, base, pitch, rows, s->Bpp, rop3);
    c = Stream(d, 256, &cgpu);
    PenConst(c, pen, s->Bpp);
    c[4] = eg_swap32(I2F((LONG)twoS));
    c[5] = eg_swap32(I2F((LONG)r0));
    c[6] = eg_swap32(I2F(-(LONG)twoL));
    c[7] = eg_swap32(I2F((LONG)twoL));
    BindConst(d, cgpu);
    d->ConstGpu = 0;            /* fill and expand constants are not bound now */
    d->ExpGpu = 0;
    /* The shader keeps exactly the line's pixels, so it only has to run
     * near the line: a strip 2 steps wide around it (Bresenham's pixel
     * centres lie within half a step of the ideal line) instead of the box
     * (P96Speed's lines average 883 pixels: ~1800 shaded pixels instead of
     * a 300k box). In step space, 1/256 fixed point: a along the major axis
     * from 0 to len+1, the centre line f(a) = (r0 + (a - 1/2)*twoS) / twoL. */
    {
        LONG A1 = ((LONG)len + 1) * 256, F0, F1, q, rr;
        static const UBYTE ca[4] = { 0, 0, 1, 1 };
        static const BYTE cb[4] = { -1, 1, -1, 1 };
        F0 = (((LONG)r0 * 2 - (LONG)twoS) * 128) / (LONG)twoL;
        q = (LONG)(((ULONG)len + 1) * twoS / twoL);
        rr = (LONG)(((ULONG)len + 1) * twoS % twoL);
        F1 = F0 + q * 256 + (rr * 256) / (LONG)twoL;
        v = Stream(d, 64, &vgpu);
        for (k = 0; k < 4; ++k) {
            LONG a = ca[k] ? A1 : 0, b = (ca[k] ? F1 : F0) + cb[k] * 256;
            LONG ma = xMajor ? a : b, mb = xMajor ? b : a;    /* along x, along y */
            LONG X = sx > 0 ? x * 256L + ma : (x + 1) * 256L - ma;
            LONG Y = sy > 0 ? y * 256L + mb : (y + 1) * 256L - mb;
            v[k * 4 + 0] = I2FShift((LONG)xoff * 256 + X, 8);
            v[k * 4 + 1] = I2FShift(yoff * 256 + Y, 8);
            v[k * 4 + 2] = I2FShift(a, 8);
            v[k * 4 + 3] = I2FShift(b, 8);
        }
    }
    FinishPrim(d, vgpu, 64, 16, DI_PT_TRISTRIP);
    return !d->Cp->Dead;
}

void eg_draw_mono_region(struct EgDraw *d, ULONG off, ULONG size)
{
    d->MonoOff = off;
    d->MonoRows = size / EG_MONO_PITCH;
    d->MonoRow = 0;
    d->MonoGen++;
}

volatile ULONG *eg_draw_mono(struct EgDraw *d, ULONG nb, ULONG rows, struct EgMono *m)
{
    ULONG pitch;

    if (!d->Ready || d->Cp->Dead || !rows)
        return NULL;
    if (d->MonoRows && nb <= EG_MONO_PITCH && rows <= d->MonoRows) {
        if (d->MonoRow + rows > d->MonoRows) {
            /* reuse: everything that read the old rows must be done */
            eg_cp_idle(d->Cp);
            d->MonoRow = 0;
            d->MonoGen++;
        }
        m->Region = 1;
        m->Gpu = 0;
        m->Row0 = d->MonoRow;
        m->PitchBits = EG_MONO_PITCH * 8;
        d->MonoRow += rows;
        return (volatile ULONG *)(d->Hw->Vram + d->MonoOff + m->Row0 * EG_MONO_PITCH);
    }
    pitch = (nb + 63) & ~63UL;                          /* 512-bit multiple */
    if (pitch * rows > d->StreamSize / 4)
        return NULL;
    m->Region = 0;
    m->Row0 = 0;
    m->PitchBits = pitch * 8;
    return Stream(d, pitch * rows, &m->Gpu);
}

BOOL eg_draw_expand_mono(struct EgDraw *d, const struct EgSurf *s, WORD x, WORD y,
                         WORD w, WORD h, const struct EgMono *m, WORD tx, ULONG fg,
                         ULONG bg, BOOL transparent, UBYTE rop3)
{
    ULONG tc[4];
    if (!m->Region)
        return eg_draw_expand(d, s, x, y, w, h, m->Gpu, m->PitchBits, (ULONG)tx + (UWORD)w,
                              (ULONG)h, tx, 0, fg, bg, transparent, rop3);
    {
        /* the texture cache may hold these rows from before they were
         * written (2x2 quads of the previous draw reach one row past it) */
        RADEONInfoPtr info = Info(d);
        ScrnInfoPtr pScrn = info;
        BEGIN_BATCH(5);
        PACK3(IT_SURFACE_SYNC, 4);
        E32(TC_ACTION_ENA_bit);
        E32(((ULONG)h * EG_MONO_PITCH + 255) >> 8);
        E32((d->Hw->VramGpuBase + d->MonoOff + m->Row0 * EG_MONO_PITCH) >> 8);
        E32(10);
        END_BATCH();
    }
    tc[0] = I2F(tx);
    tc[1] = I2F((LONG)m->Row0);
    tc[2] = I2F(tx + w);
    tc[3] = I2F((LONG)m->Row0 + h);
    return Expand(d, s, x, y, w, h, 0, 0, 0, 0, tc, fg, bg, transparent, rop3, 3);
}

volatile UBYTE *eg_draw_upload(struct EgDraw *d, ULONG bytes, ULONG *gpu)
{
    if (!d->Ready || d->Cp->Dead || bytes > d->StreamSize / 4)
        return NULL;
    return (volatile UBYTE *)Stream(d, bytes, gpu);
}

static void MonoTexture(struct EgDraw *d, ULONG base, ULONG pitchBits, ULONG w, ULONG h)
{
    RADEONInfoPtr info = Info(d);
    tex_resource_t tex;

    CLEAR(tex);
    tex.id = 0;
    tex.w = w;
    tex.h = h;
    tex.pitch = pitchBits;
    tex.depth = 0;
    tex.dim = SQ_TEX_DIM_2D;
    tex.base = base;
    tex.mip_base = base;
    tex.size = pitchBits / 8 * h;
    tex.format = FMT_1;
    tex.dst_sel_x = SQ_SEL_X;
    tex.dst_sel_y = SQ_SEL_X;
    tex.dst_sel_z = SQ_SEL_X;
    tex.dst_sel_w = SQ_SEL_X;
    tex.endian = d->MonoEndian;
    tex.array_mode = 0;
    evergreen_set_tex_resource(info, &tex, RADEON_GEM_DOMAIN_VRAM);
    d->TexBase = 0xffffffffUL;   /* the copy path must re-emit its texture */
}

static BOOL Expand(struct EgDraw *d, const struct EgSurf *s, WORD x, WORD y,
                   WORD w, WORD h, ULONG mono, ULONG pitchBits, ULONG texW,
                   ULONG texH, const ULONG tc[4], ULONG fg, ULONG bg,
                   BOOL transparent, UBYTE rop3, UBYTE pipe)
{
    ULONG base, xoff, pitch, rows, vgpu, cgpu, ff[4], bf[4];
    UBYTE bits[4];
    LONG yoff, dx, dy;
    volatile ULONG *v, *c;
    int k;

    if (!d->Ready || d->Cp->Dead || (mono & 255UL) ||
        !Place(d, s, x, y, w, h, &base, &xoff, &yoff, &pitch, &rows))
        return FALSE;
    Begin(d);
    Shaders(d, pipe);
    /* the expand shader mirrors bits within each byte: whole bytes, or the
     * mirrored index of the last partial byte would be clamped */
    if (pipe == 3)
        texW = (texW + 7) & ~7UL;
    /* the texture is CPU-written: no colour buffer flush needed here */
    if (!mono) {
        /* the mono region: bound once per region generation (the rebind
         * carries the texture-cache flush the reused rows need) */
        if (d->TexBase != EG_TEX_MONO || d->MonoBoundGen != d->MonoGen) {
            MonoTexture(d, d->Hw->VramGpuBase + d->MonoOff, EG_MONO_PITCH * 8,
                        EG_MONO_PITCH * 8, d->MonoRows);
            d->TexBase = EG_TEX_MONO;
            d->MonoBoundGen = d->MonoGen;
        }
    } else if (d->TexBase != mono) {
        /* a pattern drawn again from the same upload keeps its binding */
        MonoTexture(d, mono, pitchBits, texW, texH);
        d->TexBase = mono;
    }
    Target(d, base, pitch, rows, s->Bpp, rop3);
    /* constants: C0 = fg - bg, C1 = bg, C2.x = kill threshold; kept while
     * the pens, mode and target depth stay the same (text runs) */
    if (!d->ExpGpu || d->ExpFg != fg || d->ExpBg != bg || d->ExpBpp != s->Bpp ||
        d->ExpTransp != (UBYTE)transparent || d->ExpGen != d->StreamGen) {
        PenFields(fg, s->Bpp, ff, bits);
        PenFields(bg, s->Bpp, bf, bits);
        c = Stream(d, 256, &cgpu);
        for (k = 0; k < 4; ++k) {
            c[k] = eg_swap32(UnormF((LONG)ff[k] - (LONG)bf[k], bits[k]));
            c[4 + k] = eg_swap32(UnormF((LONG)bf[k], bits[k]));
            c[8 + k] = 0;
        }
        if (s->Bpp == 2)
            c[3] = 0, c[7] = eg_swap32(0x3f800000UL);
        c[8] = eg_swap32(transparent ? 0x3f000000UL : 0xbf800000UL);
        c[9] = eg_swap32(0x3e000000UL);     /* 0.125, 16, 7.5: the bit mirror */
        c[10] = eg_swap32(0x41800000UL);
        c[11] = eg_swap32(0x40f00000UL);
        BindConst(d, cgpu);
        d->ConstGpu = 0;         /* the fill's constants are no longer bound */
        d->ExpGpu = cgpu;
        d->ExpFg = fg;
        d->ExpBg = bg;
        d->ExpBpp = s->Bpp;
        d->ExpTransp = (UBYTE)transparent;
        d->ExpGen = d->StreamGen;
    }
    dx = (LONG)(xoff + x);
    dy = y + yoff;
    v = Stream(d, 48, &vgpu);
    v[0] = I2F(dx);         v[1] = I2F(dy);
    v[2] = tc[0];           v[3] = tc[1];
    v[4] = I2F(dx);         v[5] = I2F(dy + h);
    v[6] = tc[0];           v[7] = tc[3];
    v[8] = I2F(dx + w);     v[9] = I2F(dy + h);
    v[10] = tc[2];          v[11] = tc[3];
    Finish(d, vgpu, 48, 16);
    return !d->Cp->Dead;
}

BOOL eg_draw_expand(struct EgDraw *d, const struct EgSurf *s, WORD x, WORD y,
                    WORD w, WORD h, ULONG mono, ULONG pitchBits, ULONG texW,
                    ULONG texH, WORD tx, WORD ty, ULONG fg, ULONG bg,
                    BOOL transparent, UBYTE rop3)
{
    ULONG tc[4];
    tc[0] = I2F(tx);
    tc[1] = I2F(ty);
    tc[2] = I2F(tx + w);
    tc[3] = I2F(ty + h);
    return Expand(d, s, x, y, w, h, mono, pitchBits, texW, texH, tc, fg, bg,
                  transparent, rop3, 3);
}


BOOL eg_draw_pattern(struct EgDraw *d, const struct EgSurf *s, WORD x, WORD y,
                     WORD w, WORD h, ULONG mono, UBYTE sizeLog2, UWORD xoff,
                     UWORD yoff, ULONG fg, ULONG bg, BOOL transparent, UBYTE rop3)
{
    ULONG tc[4];
    /* pixel i, j of the rectangle shows texel (xoff + i) & 15,
     * (yoff + j) & (2^size - 1): normalized and wrapped by the sampler */
    xoff &= 15;
    yoff &= (UWORD)((1U << sizeLog2) - 1);
    tc[0] = I2FShift(xoff, 4);
    tc[1] = I2FShift(yoff, sizeLog2);
    tc[2] = I2FShift((LONG)xoff + w, 4);
    tc[3] = I2FShift((LONG)yoff + h, sizeLog2);
    return Expand(d, s, x, y, w, h, mono, 512, 16, 1UL << sizeLog2, tc, fg, bg,
                  transparent, rop3, 4);
}
