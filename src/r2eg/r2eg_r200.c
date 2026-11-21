/*
 * r2eg_r200.c -- the R200 side of the translator: the packet walker and the
 * virtual chip's register file (r2eg.h).
 *
 * The packet rules are those of RadeonGL's checker and simulator
 * (src/r200/r2check.c, test/host/r200sim.c): type 0 register writes (to
 * consecutive registers or all to one), type 2 fillers, and the type 3
 * packets NOP, 3D_LOAD_VBPNTR, INDX_BUFFER, 3D_DRAW_VBUF_2, 3D_DRAW_IMMD_2
 * and 3D_DRAW_INDX_2. Anything else ends the walk: a stream that needs more
 * is a stream this translator would draw wrongly.
 */
#include "r2eg.h"

void R2V_Reset(struct R2Vchip *v)
{
    ULONG i;

    for (i = 0; i < R2V_REG_WORDS; ++i)
        v->reg[i] = 0;
    for (i = 0; i < R2V_VEC_WORDS; ++i)
        v->vec[i] = 0;
    for (i = 0; i < R2V_SCAL_WORDS; ++i)
        v->scal[i] = 0;
    v->vec_addr = 0;
    v->scal_addr = 0;
    v->aos_n = 0;
    v->pend = 0;
    v->pend_cntl = 0;
    v->dirty = R2D_ALL;
    v->tex_dirty = 0x3fUL;
}

ULONG R2V_VtxDwords(ULONG fmt0, ULONG fmt1)
{
    ULONG n = 2, i, c;

    if (fmt0 & R_VTX_Z0) ++n;
    if (fmt0 & R_VTX_W0) ++n;
    n += (fmt0 >> R_VTX_WEIGHT_COUNT_SHIFT) & 7UL;
    if (fmt0 & R_VTX_PV_MATRIX_SEL) ++n;
    if (fmt0 & R_VTX_N0) n += 3;
    if (fmt0 & R_VTX_POINT_SIZE) ++n;
    if (fmt0 & R_VTX_DISCRETE_FOG) ++n;
    if (fmt0 & R_VTX_SHININESS_0) ++n;
    if (fmt0 & R_VTX_SHININESS_1) ++n;
    for (i = 0; i < 8; ++i) {
        c = (fmt0 >> (R_VTX_COLOR_0_SHIFT + 2 * i)) & 3UL;
        if (c == R_VTX_PK_RGBA) n += 1;
        else if (c == R_VTX_FP_RGB) n += 3;
        else if (c == R_VTX_FP_RGBA) n += 4;
    }
    if (fmt0 & R_VTX_XY1) n += 2;
    if (fmt0 & R_VTX_Z1) ++n;
    if (fmt0 & R_VTX_W1) ++n;
    if (fmt0 & R_VTX_N1) n += 3;
    for (i = 0; i < 6; ++i) {
        c = (fmt1 >> (3 * i)) & 7UL;
        if (c <= 4)
            n += c;
    }
    return n;
}

ULONG R2V_Group(ULONG reg, ULONG *unit)
{
    *unit = (ULONG)~0UL;
    /* texture units: TXFILTER..TXMULTI_CTL at 0x2c00 + 0x20 n,
     * TXOFFSET and the cube faces at 0x2d00 + 0x18 n */
    if (reg >= R_PP_TXFILTER_0 && reg < R_PP_TXFILTER_0 + 6 * R_PP_TXUNIT_STRIDE) {
        *unit = (reg - R_PP_TXFILTER_0) / R_PP_TXUNIT_STRIDE;
        /* the format carries the coordinate route and the cube switch,
         * which the shaders are chosen by */
        if (((reg - R_PP_TXFILTER_0) % R_PP_TXUNIT_STRIDE) == 4 ||
            ((reg - R_PP_TXFILTER_0) % R_PP_TXUNIT_STRIDE) == 8)
            return R2D_TEX | R2D_PSKEY | R2D_VSKEY;
        return R2D_TEX;
    }
    if (reg >= R_PP_TXOFFSET_0 && reg < R_PP_TXOFFSET_0 + 6 * R_PP_TXOFFSET_STRIDE) {
        *unit = (reg - R_PP_TXOFFSET_0) / R_PP_TXOFFSET_STRIDE;
        return R2D_TEX;
    }
    if (reg >= R_PP_TFACTOR_0 && reg < R_PP_TFACTOR_0 + 8 * R_PP_TFACTOR_STRIDE)
        return R2D_CONST;
    if (reg >= R_PP_TXCBLEND_0 && reg < R_PP_TXCBLEND_0 + 8 * R_PP_TXBLEND_STRIDE)
        return R2D_PSKEY;
    if (reg >= R_SE_VPORT_XSCALE && reg <= R_SE_VPORT_ZOFFSET)
        return R2D_VIEWPORT;
    if (reg >= R_SE_TCL_MATRIX_SEL_0 && reg <= R_SE_TCL_MATRIX_SEL_4)
        return R2D_VSKEY;
    if (reg >= R_SE_TCL_INPUT_VTX_VECTOR_ADDR_0 && reg <= R_SE_TCL_INPUT_VTX_VECTOR_ADDR_3)
        return R2D_VSKEY;
    if (reg >= R_SE_TCL_LIGHT_MODEL_CTL_0 && reg <= R_SE_TCL_PER_LIGHT_CTL_0 + 12)
        return R2D_VSKEY;
    if (reg >= R_SE_TCL_TEX_PROC_CTL_2 && reg <= R_SE_TC_TEX_CYL_WRAP_CTL)
        return R2D_VSKEY;
    switch (reg) {
    case R_RB3D_COLOROFFSET:
    case R_RB3D_COLORPITCH:
        return R2D_TARGET;
    case R_RB3D_CNTL:           /* format, blend, depth and plane-mask switches */
        return R2D_TARGET | R2D_DEPTH | R2D_BLEND;
    case R_RB3D_DEPTHOFFSET:
    case R_RB3D_DEPTHPITCH:
    case R_RB3D_ZSTENCILCNTL:
    case R_RB3D_DEPTHXY_OFFSET:
    case R_RB3D_STENCILREFMASK:
        return R2D_DEPTH;
    case R_RB3D_BLENDCNTL:
    case R_RB3D_ABLENDCNTL:
    case R_RB3D_CBLENDCNTL:
    case R_RB3D_BLENDCOLOR:
    case R_RB3D_PLANEMASK:
    case R_RB3D_ROPCNTL:
        return R2D_BLEND;
    case R_PP_MISC:
        return R2D_ALPHA;
    case R_PP_CNTL:             /* unit and stage enables, alpha test enable */
        return R2D_ALPHA | R2D_PSKEY | R2D_VSKEY;
    case R_PP_CNTL_X:
        return R2D_PSKEY;
    case R_PP_FOG_COLOR:
    case R_RE_SOLID_COLOR:
        return R2D_CONST;
    case R_SE_VTE_CNTL:
        return R2D_VIEWPORT | R2D_VSKEY;
    case R_RE_TOP_LEFT:
    case R_RE_WIDTH_HEIGHT:
    case R_RE_AUX_SCISSOR_CNTL:
        return R2D_SCISSOR;
    case R_RE_CNTL:             /* scissor enable; the texture coordinates' q */
        return R2D_SCISSOR | R2D_PSKEY;
    case R_SE_CNTL:
    case R_SE_ZBIAS_FACTOR:
    case R_SE_ZBIAS_CONSTANT:
    case R_SE_LINE_WIDTH:
    case R_RE_POINTSIZE:
    case R_RE_MISC:
    case R_SE_TCL_POINT_SPRITE_CNTL:
        return R2D_RASTER;
    case R_SE_TCL_UCP_VERT_BLEND_CTL:   /* culling; user clip planes */
        return R2D_RASTER | R2D_VSKEY;
    case R_SE_VAP_CNTL:
    case R_SE_VAP_CNTL_STATUS:
    case R_SE_VTX_FMT_0:
    case R_SE_VTX_FMT_1:
    case R_SE_TCL_OUTPUT_VTX_FMT_0:
    case R_SE_TCL_OUTPUT_VTX_FMT_1:
    case R_SE_TCL_OUTPUT_VTX_COMP_SEL:
    case R_SE_VTX_STATE_CNTL:
        return R2D_VSKEY;
    }
    return 0;
}

static LONG OnReg(struct R2Vchip *v, ULONG reg, ULONG val, const struct R2Sink *sink)
{
    ULONG unit, group;
    LONG r;

    if (reg >= R2V_REG_WORDS * 4UL)
        return R2EG_EREG;
    switch (reg) {
    case R_SE_TCL_VECTOR_INDX_REG:
        v->vec_addr = (val & 0xffffUL) * 4UL;
        R2V_REG(v, reg) = val;
        return R2EG_OK;
    case R_SE_TCL_VECTOR_DATA_REG:
        if (v->vec_addr < R2V_VEC_WORDS && v->vec[v->vec_addr] != val) {
            v->vec[v->vec_addr] = val;
            v->dirty |= R2D_VEC;
        }
        ++v->vec_addr;
        return R2EG_OK;
    case R_SE_TCL_SCALAR_INDX_REG:
        v->scal_addr = val & 0xffffUL;
        R2V_REG(v, reg) = val;
        return R2EG_OK;
    case R_SE_TCL_SCALAR_DATA_REG:
        if (v->scal_addr < R2V_SCAL_WORDS && v->scal[v->scal_addr] != val) {
            v->scal[v->scal_addr] = val;
            v->dirty |= R2D_SCAL;
        }
        ++v->scal_addr;
        return R2EG_OK;
    case R_WAIT_UNTIL:
        R2V_REG(v, reg) = val;
        if (sink && sink->wait && (r = sink->wait(sink->ud, v, val)) < 0)
            return r;
        return R2EG_OK;
    case R_SCRATCH_REG0: case R_SCRATCH_REG1: case R_SCRATCH_REG2:
    case R_SCRATCH_REG3: case R_SCRATCH_REG4: case R_SCRATCH_REG5:
        R2V_REG(v, reg) = val;
        if (sink && sink->fence && (r = sink->fence(sink->ud, v, reg, val)) < 0)
            return r;
        return R2EG_OK;
    }
    group = R2V_Group(reg, &unit);
    if (R2V_REG(v, reg) != val) {
        R2V_REG(v, reg) = val;
        v->dirty |= group;
        if (unit < 6)
            v->tex_dirty |= 1UL << unit;
    }
    return R2EG_OK;
}

static LONG Draw(struct R2Vchip *v, const struct R2Sink *sink, ULONG kind, ULONG cntl,
                 const ULONG *immd, ULONG immd_dw, ULONG swap, ULONG idx_gpu)
{
    struct R2Draw d;
    LONG r;

    d.kind = kind;
    d.cntl = cntl;
    d.prim = cntl & R_VF_PRIM_MASK;
    d.count = cntl >> R_VF_VERTEX_NUMBER_SHIFT;
    d.vtx_dw = R2V_VtxDwords(R2V_REG(v, R_SE_VTX_FMT_0), R2V_REG(v, R_SE_VTX_FMT_1));
    d.immd = immd;
    d.swap = swap;
    d.idx_gpu = idx_gpu;
    if (d.count == 0)
        return R2EG_OK;
    if (kind == R2DRAW_IMMD) {
        if (d.vtx_dw == 0 || d.count * d.vtx_dw != immd_dw)
            return R2EG_ESTATE;
    } else if (v->aos_n == 0)
        return R2EG_ESTATE;
    if (sink && sink->draw && (r = sink->draw(sink->ud, v, &d)) < 0)
        return r;
    return R2EG_OK;
}

static LONG LoadVbpntr(struct R2Vchip *v, const ULONG *p, ULONG cnt, ULONG swap)
{
#define DW(i) (swap ? R2V_Swap32(p[i]) : p[i])
    ULONG n = DW(0), k = 1, a, w;

    if (n == 0 || n > R2V_MAX_AOS || cnt != 1 + (n >> 1) * 3 + (n & 1) * 2)
        return R2EG_EPACKET;
    for (a = 0; a < n; a += 2) {
        w = DW(k);
        v->aos[a].comps = w & 0xffUL;
        v->aos[a].stride = (w >> 8) & 0x7fUL;
        v->aos[a].gpu = DW(k + 1);
        if (a + 1 < n) {
            v->aos[a + 1].comps = (w >> 16) & 0xffUL;
            v->aos[a + 1].stride = (w >> 24) & 0x7fUL;
            v->aos[a + 1].gpu = DW(k + 2);
            k += 3;
        } else
            k += 2;
    }
    v->aos_n = n;
    return R2EG_OK;
#undef DW
}

LONG R2V_Walk(struct R2Vchip *v, const ULONG *stream, ULONG ndw, ULONG swap,
              const struct R2Sink *sink)
{
    ULONG i = 0, h, cnt, k, reg, op;
    const ULONG *p;
    LONG r;

#define DW(x) (swap ? R2V_Swap32(x) : (x))
    while (i < ndw) {
        h = DW(stream[i]);
        if (R2_PKT_TYPE(h) == 2) {
            ++i;
            continue;
        }
        cnt = R2_PKT_COUNT(h) + 1;
        if (cnt > ndw - i - 1)
            return R2EG_ETRUNC;
        p = stream + i + 1;
        if (R2_PKT_TYPE(h) == 0) {
            reg = R2_PKT0_REG(h);
            for (k = 0; k < cnt; ++k) {
                r = OnReg(v, R2_PKT0_ONE_REG_WR(h) ? reg : reg + 4 * k, DW(p[k]), sink);
                if (r < 0)
                    return r;
            }
        } else if (R2_PKT_TYPE(h) == 3) {
            op = R2_PKT3_OPCODE(h);
            switch (op) {
            case R2_OP_NOP:
                break;
            case R2_OP_3D_LOAD_VBPNTR:
                if ((r = LoadVbpntr(v, p, cnt, swap)) < 0)
                    return r;
                break;
            case R2_OP_3D_DRAW_IMMD_2:
                if ((r = Draw(v, sink, R2DRAW_IMMD, DW(p[0]), p + 1, cnt - 1, swap, 0)) < 0)
                    return r;
                break;
            case R2_OP_3D_DRAW_VBUF_2:
                if (cnt != 1)
                    return R2EG_EPACKET;
                if ((r = Draw(v, sink, R2DRAW_VBUF, DW(p[0]), NULL, 0, swap, 0)) < 0)
                    return r;
                break;
            case R2_OP_3D_DRAW_INDX_2:
                if (cnt != 1)
                    return R2EG_EPACKET;
                v->pend_cntl = DW(p[0]);
                v->pend = 1;
                break;
            case R2_OP_INDX_BUFFER:
                if (cnt != 3 || !v->pend)
                    return R2EG_ESTATE;
                v->pend = 0;
                if ((r = Draw(v, sink, R2DRAW_INDX, v->pend_cntl, NULL, 0, swap, DW(p[1]))) < 0)
                    return r;
                break;
            default:
                return R2EG_EPACKET;
            }
        } else
            return R2EG_EPACKET;
        i += 1 + cnt;
    }
    return R2EG_OK;
#undef DW
}
