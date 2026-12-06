/*
 * eguvd - UVD 2.2 bring-up on the Radeon HD 5450 (Cedar), Gate 3B of the
 * PowerVLC plan: UVD clocks, firmware, VCPU start, ring test, and a
 * create/destroy session message answered through a memory fence.
 *
 *   eguvd [FW=DEVS:Firmware/CYPRESS_uvd.bin] [VCLK=53300] [DCLK=40000]
 *
 * Runs beside the Picasso96 driver as an Evergreen.chip client
 * (Eg3DGetInfo: registers and the RESERVEVRAM block; nothing else of the
 * card is touched). Needs RESERVEVRAM=4 (MB) or more in the Evergreen
 * monitor's ToolTypes, or uses the 2 MB 3D scratch block: UVD's firmware, heap, stack, ring, messages and
 * fences must be CPU-written and lie in one 256 MB segment.
 *
 * The sequences are Linux's radeon driver (MIT): evergreen.c
 * evergreen_set_uvd_clocks, radeon_uvd.c (dividers, create/destroy
 * messages), uvd_v2_2.c resume and uvd_v1_0.c start, ring test and fence,
 * with the big-endian byte swaps (UVD_LMI_SWAP_CNTL 8-in-32 for the ring
 * and IBs; messages and fences little-endian).
 *
 * The firmware (CYPRESS_uvd.bin, linux-firmware radeon/) is AMD's and is
 * loaded from a file at run time; it is not part of this program.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <exec/types.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include "evergreen3d.h"

struct Library *Eg3DBase;

/* registers (Linux r600d.h, rv770d.h, evergreend.h) */
#define SRBM_SOFT_RESET          0x0e60
#define  SOFT_RESET_UVD          (1UL << 18)
#define CG_UPLL_FUNC_CNTL        0x0718
#define  UPLL_RESET_MASK         0x00000001UL
#define  UPLL_SLEEP_MASK         0x00000002UL
#define  UPLL_BYPASS_EN_MASK     0x00000004UL
#define  UPLL_CTLREQ_MASK        0x00000008UL
#define  UPLL_VCO_MODE_MASK      0x00000200UL
#define  UPLL_REF_DIV_MASK       0x003F0000UL
#define  UPLL_CTLACK_MASK        0x40000000UL
#define  UPLL_CTLACK2_MASK       0x80000000UL
#define CG_UPLL_FUNC_CNTL_2      0x071c
#define  UPLL_PDIV_A(x)          ((ULONG)(x) << 0)
#define  UPLL_PDIV_A_MASK        0x0000007FUL
#define  UPLL_PDIV_B(x)          ((ULONG)(x) << 8)
#define  UPLL_PDIV_B_MASK        0x00007F00UL
#define  VCLK_SRC_SEL(x)         ((ULONG)(x) << 20)
#define  VCLK_SRC_SEL_MASK       0x01F00000UL
#define  DCLK_SRC_SEL(x)         ((ULONG)(x) << 25)
#define  DCLK_SRC_SEL_MASK       0x3E000000UL
#define CG_UPLL_FUNC_CNTL_3      0x0720
#define  UPLL_FB_DIV(x)          ((ULONG)(x) << 0)
#define  UPLL_FB_DIV_MASK        0x01FFFFFFUL
#define CG_UPLL_FUNC_CNTL_4      0x0854
#define  UPLL_SPARE_ISPARE9      0x00020000UL
#define CG_UPLL_SPREAD_SPECTRUM  0x079c
#define  SSEN_MASK               0x00000001UL

#define UVD_GPCOM_VCPU_CMD       0xef0c
#define UVD_GPCOM_VCPU_DATA0     0xef10
#define UVD_GPCOM_VCPU_DATA1     0xef14
#define UVD_NO_OP                0xeffc
#define UVD_RB_ARB_CTRL          0xf480
#define UVD_LMI_EXT40_ADDR       0xf498
#define UVD_CGC_GATE             0xf4a8
#define UVD_VCPU_CHIP_ID         0xf4d4     /* rv770d.h: UVD 2.2 */
#define UVD_VCPU_CACHE_OFFSET0   0xf4d8
#define UVD_VCPU_CACHE_SIZE0     0xf4dc
#define UVD_VCPU_CACHE_OFFSET1   0xf4e0
#define UVD_VCPU_CACHE_SIZE1     0xf4e4
#define UVD_VCPU_CACHE_OFFSET2   0xf4e8
#define UVD_VCPU_CACHE_SIZE2     0xf4ec
#define UVD_LMI_CTRL2            0xf4f4
#define UVD_MASTINT_EN           0xf500
#define UVD_LMI_ADDR_EXT         0xf594
#define UVD_LMI_CTRL             0xf598
#define UVD_LMI_SWAP_CNTL        0xf5b4
#define UVD_MP_SWAP_CNTL         0xf5bc
#define UVD_MPC_SET_MUXA0        0xf5e4
#define UVD_MPC_SET_MUXA1        0xf5e8
#define UVD_MPC_SET_MUXB0        0xf5ec
#define UVD_MPC_SET_MUXB1        0xf5f0
#define UVD_MPC_SET_MUX          0xf5f4
#define UVD_MPC_SET_ALU          0xf5f8
#define UVD_VCPU_CNTL            0xf660
#define UVD_SOFT_RESET           0xf680
#define  RBC_SOFT_RESET          (1UL << 0)
#define  LBSI_SOFT_RESET         (1UL << 1)
#define  LMI_SOFT_RESET          (1UL << 2)
#define  VCPU_SOFT_RESET         (1UL << 3)
#define  CSM_SOFT_RESET          (1UL << 5)
#define  CXW_SOFT_RESET          (1UL << 6)
#define  TAP_SOFT_RESET          (1UL << 7)
#define  LMI_UMC_SOFT_RESET      (1UL << 13)
#define UVD_RBC_IB_BASE          0xf684
#define UVD_RBC_IB_SIZE          0xf688
#define UVD_RBC_RB_BASE          0xf68c
#define UVD_RBC_RB_RPTR          0xf690
#define UVD_RBC_RB_WPTR          0xf694
#define UVD_RBC_RB_WPTR_CNTL     0xf698
#define UVD_RBC_RB_CNTL          0xf6a4
#define UVD_STATUS               0xf6bc
#define UVD_CONTEXT_ID           0xf6f4

#define PACKET0(reg, n)  ((((ULONG)(reg) >> 2) & 0xFFFFUL) | (((ULONG)(n) & 0x3FFFUL) << 16))

/* the block (RESERVEVRAM), offsets */
#define UVD_HEAP_SIZE    (256UL * 1024)
#define UVD_STACK_SIZE   (200UL * 1024)
#define UVD_SESSION_SIZE (50UL * 1024)
#define UVD_HANDLES      10UL
#define RING_BYTES       4096UL

static volatile ULONG *Mmio;
static UBYTE *Blk;          /* CPU address of the block */
static ULONG BlkGpu;        /* its GPU address */
static ULONG BlkOff, BlkSize;

static ULONG Swap(ULONG v)
{
    return (v >> 24) | ((v >> 8) & 0xff00UL) | ((v << 8) & 0xff0000UL) | (v << 24);
}

/* registers are little-endian */
static ULONG Rd(ULONG reg) { return Swap(Mmio[reg >> 2]); }
static void Wr(ULONG reg, ULONG v) { Mmio[reg >> 2] = Swap(v); }
static void WrP(ULONG reg, ULONG v, ULONG keep) { Wr(reg, (Rd(reg) & keep) | (v & ~keep)); }

/* milliseconds: DOS ticks are 20 ms; short waits busy-poll a register */
static void Ms(ULONG ms)
{
    if (ms >= 20)
        Delay((ms + 19) / 20);
    else
        for (ULONG i = 0; i < ms * 400; i++)
            (void)Rd(UVD_STATUS);
}

static ULONG PostDiv(ULONG vco, ULONG target, ULONG pd_min, ULONG pd_even)
{
    ULONG d = vco / target;
    if (d < pd_min) d = pd_min;
    if (vco / d > target) d++;
    if (d > pd_even && (d & 1)) d++;
    return d;
}

static int UpllDividers(ULONG ref, ULONG vclk, ULONG dclk, ULONG *fb, ULONG *vd, ULONG *dd)
{
    ULONG vco, best = ~0UL;
    ULONG vco_min = 125000, vco_max = 250000;

    if (vclk > vco_min) vco_min = vclk;
    if (dclk > vco_min) vco_min = dclk;
    for (vco = vco_min; vco <= vco_max; vco += 100) {
        /* fb_div = vco * 16384 / ref, without 64-bit maths on the 68k */
        ULONG fbd = (ULONG)(((unsigned long long)vco * 16384ULL) / ref);
        ULONG a, b, score;
        if (fbd > 0x03FFFFFFUL)
            break;
        a = PostDiv(vco, vclk, 0, 5);
        if (a > 128) break;
        b = PostDiv(vco, dclk, 0, 5);
        if (b > 128) break;
        score = vclk - vco / a + dclk - vco / b;
        if (score < best) {
            *fb = fbd; *vd = a; *dd = b; best = score;
            if (!score) break;
        }
    }
    return best != ~0UL;
}

static int CtlReq(void)
{
    ULONG i, m = UPLL_CTLACK_MASK | UPLL_CTLACK2_MASK;

    WrP(CG_UPLL_FUNC_CNTL, 0, ~UPLL_CTLREQ_MASK);
    Ms(10);
    WrP(CG_UPLL_FUNC_CNTL, UPLL_CTLREQ_MASK, ~UPLL_CTLREQ_MASK);
    for (i = 0; i < 100; i++) {
        if ((Rd(CG_UPLL_FUNC_CNTL) & m) == m)
            break;
        Ms(10);
    }
    WrP(CG_UPLL_FUNC_CNTL, 0, ~UPLL_CTLREQ_MASK);
    return i < 100;
}

static int SetClocks(ULONG ref, ULONG vclk, ULONG dclk)
{
    ULONG fb = 0, vd = 0, dd = 0;

    WrP(CG_UPLL_FUNC_CNTL_2, VCLK_SRC_SEL(1) | DCLK_SRC_SEL(1),
        ~(VCLK_SRC_SEL_MASK | DCLK_SRC_SEL_MASK));
    WrP(CG_UPLL_FUNC_CNTL, UPLL_BYPASS_EN_MASK, ~UPLL_BYPASS_EN_MASK);
    if (!UpllDividers(ref, vclk, dclk, &fb, &vd, &dd)) {
        printf("no UPLL dividers for VCLK %lu DCLK %lu\n", vclk, dclk);
        return 0;
    }
    printf("UPLL: ref %lu, fb_div %lu, vclk_div %lu, dclk_div %lu\n", ref, fb, vd, dd);
    WrP(CG_UPLL_FUNC_CNTL, UPLL_VCO_MODE_MASK, ~UPLL_VCO_MODE_MASK);
    WrP(CG_UPLL_FUNC_CNTL, UPLL_SLEEP_MASK, ~UPLL_SLEEP_MASK);
    WrP(CG_UPLL_FUNC_CNTL, 0, ~UPLL_SLEEP_MASK);
    WrP(CG_UPLL_FUNC_CNTL, 0, ~UPLL_RESET_MASK);
    Ms(1);
    if (!CtlReq()) { printf("UPLL CTLREQ 1 timed out\n"); return 0; }
    WrP(CG_UPLL_FUNC_CNTL, UPLL_RESET_MASK, ~UPLL_RESET_MASK);
    WrP(CG_UPLL_SPREAD_SPECTRUM, 0, ~SSEN_MASK);
    WrP(CG_UPLL_FUNC_CNTL_3, UPLL_FB_DIV(fb), ~UPLL_FB_DIV_MASK);
    WrP(CG_UPLL_FUNC_CNTL, 0, ~UPLL_REF_DIV_MASK);
    WrP(CG_UPLL_FUNC_CNTL_4, fb < 307200 ? 0 : UPLL_SPARE_ISPARE9, ~UPLL_SPARE_ISPARE9);
    WrP(CG_UPLL_FUNC_CNTL_2, UPLL_PDIV_A(vd) | UPLL_PDIV_B(dd),
        ~(UPLL_PDIV_A_MASK | UPLL_PDIV_B_MASK));
    Ms(15);
    WrP(CG_UPLL_FUNC_CNTL, 0, ~UPLL_RESET_MASK);
    Ms(15);
    WrP(CG_UPLL_FUNC_CNTL, 0, ~UPLL_BYPASS_EN_MASK);
    if (!CtlReq()) { printf("UPLL CTLREQ 2 timed out\n"); return 0; }
    WrP(CG_UPLL_FUNC_CNTL_2, VCLK_SRC_SEL(2) | DCLK_SRC_SEL(2),
        ~(VCLK_SRC_SEL_MASK | DCLK_SRC_SEL_MASK));
    Ms(100);
    return 1;
}

/* plain long copies into VRAM (no MOVE16 on this bridge); bytes keep their
 * order, as the VCPU reads the little-endian firmware image */
static void ToVram(ULONG off, const UBYTE *src, ULONG bytes)
{
    volatile ULONG *d = (volatile ULONG *)(Blk + off);
    const ULONG *s = (const ULONG *)src;
    for (ULONG i = 0; i < (bytes + 3) / 4; i++)
        d[i] = s[i];
}

static ULONG Wptr, RingOff, RingDw = RING_BYTES / 4;

static void RingOut(ULONG v)
{
    ((volatile ULONG *)(Blk + RingOff))[Wptr] = v;   /* 8-in-32 swapped by LMI */
    Wptr = (Wptr + 1) & (RingDw - 1);
}

static void RingCommit(void)
{
    Wr(UVD_RBC_RB_WPTR, Wptr);
}

static ULONG FenceOff, FenceSeq;

static ULONG FenceRead(void)
{
    /* the VCPU writes it little-endian */
    return Swap(*(volatile ULONG *)(Blk + FenceOff));
}

static int Fence(ULONG timeout_ms)
{
    ULONG seq = ++FenceSeq, t;

    RingOut(PACKET0(UVD_GPCOM_VCPU_DATA0, 0)); RingOut(BlkGpu + FenceOff);
    RingOut(PACKET0(UVD_GPCOM_VCPU_DATA1, 0)); RingOut(seq);
    RingOut(PACKET0(UVD_GPCOM_VCPU_CMD, 0));   RingOut(0);
    RingOut(PACKET0(UVD_GPCOM_VCPU_DATA0, 0)); RingOut(0);
    RingOut(PACKET0(UVD_GPCOM_VCPU_DATA1, 0)); RingOut(0);
    RingOut(PACKET0(UVD_GPCOM_VCPU_CMD, 0));   RingOut(2);
    RingCommit();
    for (t = 0; t < timeout_ms; t += 20) {
        if (FenceRead() == seq)
            return 1;
        Delay(1);
    }
    printf("fence %lu timed out: memory %08lx, rptr %lu wptr %lu, status %08lx\n",
           seq, FenceRead(), Rd(UVD_RBC_RB_RPTR), Wptr, Rd(UVD_STATUS));
    return 0;
}

/* a message (little-endian longs) at msgOff, executed through an IB */
static int SendMsg(ULONG msgOff, ULONG ibOff)
{
    volatile ULONG *ib = (volatile ULONG *)(Blk + ibOff);
    ULONG i;

    ib[0] = PACKET0(UVD_GPCOM_VCPU_DATA0, 0); ib[1] = BlkGpu + msgOff;
    ib[2] = PACKET0(UVD_GPCOM_VCPU_DATA1, 0); ib[3] = 0;
    ib[4] = PACKET0(UVD_GPCOM_VCPU_CMD, 0);   ib[5] = 0;
    for (i = 6; i < 16; i += 2) {
        ib[i] = PACKET0(UVD_NO_OP, 0);
        ib[i + 1] = 0;
    }
    RingOut(PACKET0(UVD_RBC_IB_BASE, 0)); RingOut(BlkGpu + ibOff);
    RingOut(PACKET0(UVD_RBC_IB_SIZE, 0)); RingOut(16);
    return Fence(2000);
}

static void UvdMsg(ULONG off, const ULONG *words, ULONG n)
{
    volatile ULONG *m = (volatile ULONG *)(Blk + off);
    for (ULONG i = 0; i < 1024; i++)
        m[i] = i < n ? Swap(words[i]) : 0;
}

static const char *Arg(int argc, char **argv, const char *key, const char *def)
{
    size_t k = strlen(key);
    for (int i = 1; i < argc; i++)
        if (!strncasecmp(argv[i], key, k) && argv[i][k] == '=')
            return argv[i] + k + 1;
    return def;
}

int main(int argc, char **argv)
{
    struct Eg3DInfo info;
    const char *fwname = Arg(argc, argv, "FW", "DEVS:Firmware/CYPRESS_uvd.bin");
    ULONG vclk = strtoul(Arg(argc, argv, "VCLK", "53300"), NULL, 10);
    ULONG dclk = strtoul(Arg(argc, argv, "DCLK", "40000"), NULL, 10);
    ULONG ref = strtoul(Arg(argc, argv, "REF", "2700"), NULL, 10);
    ULONG fwSize, vcpuSize, off, size, i, rc = 20;
    UBYTE *fw = NULL;
    BPTR fh;

    Eg3DBase = OpenLibrary((CONST_STRPTR)"Evergreen.chip", 1);
    if (!Eg3DBase) {
        printf("Evergreen.chip not loaded\n");
        return 20;
    }
    memset(&info, 0, sizeof(info));
    info.Version = EG3D_VERSION;
    info.StructSize = sizeof(info);
    if (!Eg3DGetInfo(&info)) {
        printf("Eg3DGetInfo failed\n");
        goto out;
    }
    Mmio = (volatile ULONG *)info.Registers;
    /* the RESERVEVRAM block if there is one, else the 3D client's scratch
     * block (2 MB; nothing else may be using Evergreen.chip meanwhile) */
    if (info.ReserveSize >= info.ScratchSize) {
        BlkOff = info.ReserveOffset;
        BlkSize = info.ReserveSize;
    } else {
        BlkOff = info.ScratchOffset;
        BlkSize = info.ScratchSize;
    }
    printf("device %04x, registers %p, block VRAM +%08lx (%lu KB, %s)\n", info.DeviceId,
           info.Registers, BlkOff, BlkSize >> 10,
           BlkOff == info.ReserveOffset ? "RESERVEVRAM" : "scratch");
    Blk = (UBYTE *)info.Aperture + BlkOff;
    BlkGpu = info.VramGpuBase + BlkOff;

    /* firmware */
    fh = Open((STRPTR)fwname, MODE_OLDFILE);
    if (!fh) {
        printf("cannot open %s\n", fwname);
        goto out;
    }
    Seek(fh, 0, OFFSET_END);
    fwSize = (ULONG)Seek(fh, 0, OFFSET_BEGINNING);
    fw = AllocVec(fwSize + 8, MEMF_ANY | MEMF_CLEAR);
    if (!fw || Read(fh, fw, fwSize) != (LONG)fwSize) {
        Close(fh);
        printf("cannot read %s\n", fwname);
        goto out;
    }
    Close(fh);
    printf("firmware %s: %lu bytes\n", fwname, fwSize);

    /* layout: [fw | heap | stack+sessions] [ring] [fence] [IB] [message] */
    size = (fwSize + 4 + 4095) & ~4095UL;
    vcpuSize = size + UVD_HEAP_SIZE + UVD_STACK_SIZE + UVD_SESSION_SIZE * UVD_HANDLES;
    RingOff = (vcpuSize + 4095) & ~4095UL;
    FenceOff = RingOff + RING_BYTES;
    if (FenceOff + 3 * 4096 > BlkSize) {
        printf("VRAM block too small: %lu bytes needed\n", FenceOff + 3 * 4096);
        goto out;
    }
    ToVram(0, fw, fwSize);
    /* radeon_uvd_resume: everything after the image is zero (heap, stack,
     * sessions); here also the ring, fence, IB and message pages */
    for (i = fwSize & ~3UL; i < FenceOff + 3 * 4096; i += 4)
        *(volatile ULONG *)(Blk + i) = 0;
    ToVram(0, fw, fwSize);
    {
        const ULONG *f = (const ULONG *)fw;
        volatile ULONG *v = (volatile ULONG *)Blk;
        printf("firmware in VRAM: %08lx %08lx (file %08lx %08lx), last %08lx (%08lx)\n",
               v[0], v[1], f[0], f[1], v[fwSize / 4 - 1], f[fwSize / 4 - 1]);
    }

    /* UVD's memory client goes through the MD L1 TLBs; the Picasso96 driver
     * never programs them (no GART). Linux (evergreen_pcie_gart_enable /
     * evergreen_agp_enable) enables them with system-aperture pass-through. */
    printf("MC: MD TLB %08lx %08lx %08lx, MB TLB0 %08lx, VM_L2_CNTL %08lx, FB_LOCATION %08lx,"
           " SYS_APERTURE %08lx-%08lx\n", Rd(0x2654), Rd(0x2658), Rd(0x265c), Rd(0x2234),
           Rd(0x1400), Rd(0x2024), Rd(0x2034), Rd(0x2038));
    if (!Arg(argc, argv, "NOTLB", NULL)) {
        ULONG tlb = (1UL << 0) | (1UL << 1) | (3UL << 3) | (5UL << 15) | (5UL << 18);
        Wr(0x2654, tlb);
        Wr(0x2658, tlb);
        Wr(0x265c, tlb);
        Wr(0x2698, tlb);                    /* MD TLB3 (Evergreen) */
    }

    /* clocks */
    if (!SetClocks(ref, vclk, dclk))
        goto out;

    /* uvd_v2_2_resume: the VCPU cache windows, the chip */
    off = BlkGpu >> 3;
    size = ((fwSize + 4 + 4095) & ~4095UL) >> 3;
    Wr(UVD_VCPU_CACHE_OFFSET0, off);
    Wr(UVD_VCPU_CACHE_SIZE0, size);
    off += size;
    size = UVD_HEAP_SIZE >> 3;
    Wr(UVD_VCPU_CACHE_OFFSET1, off);
    Wr(UVD_VCPU_CACHE_SIZE1, size);
    off += size;
    size = (UVD_STACK_SIZE + UVD_SESSION_SIZE * UVD_HANDLES) >> 3;
    Wr(UVD_VCPU_CACHE_OFFSET2, off);
    Wr(UVD_VCPU_CACHE_SIZE2, size);
    off = (BlkGpu >> 28) & 0xF;
    Wr(UVD_LMI_ADDR_EXT, (off << 12) | off);
    Wr(UVD_LMI_EXT40_ADDR, 0 | (0x9UL << 16) | (0x1UL << 31));
    Wr(UVD_VCPU_CHIP_ID, 0x0100000bUL);     /* CHIP_CEDAR */
    Wr(0x5480, 1);                          /* HDP_MEM_COHERENCY_FLUSH_CNTL */
    (void)Rd(0x5480);
    printf("clocks: DCLK_CNTL %08lx DCLK_STATUS %08lx VCLK_CNTL %08lx VCLK_STATUS %08lx\n",
           Rd(0x610), Rd(0x614), Rd(0x618), Rd(0x61c));
    printf("read back: CACHE_OFFSET0 %08lx (wrote %08lx) SIZE0 %08lx CHIP_ID %08lx"
           " LMI_ADDR_EXT %08lx\n", Rd(UVD_VCPU_CACHE_OFFSET0), BlkGpu >> 3,
           Rd(UVD_VCPU_CACHE_SIZE0), Rd(UVD_VCPU_CHIP_ID), Rd(UVD_LMI_ADDR_EXT));
    printf("SRBM_SOFT_RESET %08lx SRBM_STATUS %08lx UPLL %08lx %08lx %08lx\n",
           Rd(SRBM_SOFT_RESET), Rd(0x0e50), Rd(CG_UPLL_FUNC_CNTL),
           Rd(CG_UPLL_FUNC_CNTL_2), Rd(CG_UPLL_FUNC_CNTL_3));

    /* uvd_v1_0_start */
    Wr(UVD_CGC_GATE, 0);
    WrP(UVD_MASTINT_EN, 0, ~(1UL << 1));
    WrP(UVD_LMI_CTRL2, 1UL << 8, ~(1UL << 8));
    WrP(UVD_RB_ARB_CTRL, 1UL << 3, ~(1UL << 3));
    Ms(1);
    Wr(UVD_SOFT_RESET, LMI_SOFT_RESET | VCPU_SOFT_RESET | LBSI_SOFT_RESET |
       RBC_SOFT_RESET | CSM_SOFT_RESET | CXW_SOFT_RESET | TAP_SOFT_RESET |
       LMI_UMC_SOFT_RESET);
    Ms(5);
    WrP(SRBM_SOFT_RESET, 0, ~SOFT_RESET_UVD);
    Ms(5);
    Wr(UVD_LMI_CTRL, 0x40 | (1UL << 8) | (1UL << 13) | (1UL << 21) | (1UL << 9) | (1UL << 20));
    Wr(UVD_LMI_SWAP_CNTL, 0xa);            /* big-endian host: 8-in-32 RB and IB */
    Wr(UVD_MP_SWAP_CNTL, 0);
    Wr(UVD_MPC_SET_MUXA0, 0x40c2040);
    Wr(UVD_MPC_SET_MUXA1, 0);
    Wr(UVD_MPC_SET_MUXB0, 0x40c2040);
    Wr(UVD_MPC_SET_MUXB1, 0);
    Wr(UVD_MPC_SET_ALU, 0);
    Wr(UVD_MPC_SET_MUX, 0x88);
    Wr(UVD_SOFT_RESET, VCPU_SOFT_RESET);
    Ms(5);
    Wr(UVD_VCPU_CNTL, 1UL << 9);
    WrP(UVD_LMI_CTRL2, 0, ~(1UL << 8));
    WrP(UVD_RB_ARB_CTRL, 0, ~(1UL << 3));
    Wr(UVD_SOFT_RESET, 0);
    Ms(10);

    for (i = 0; i < 10; i++) {
        ULONG j, st = 0;
        for (j = 0; j < 100; j++) {
            st = Rd(UVD_STATUS);
            if (st & 2)
                break;
            Ms(10);
        }
        if (st & 2)
            break;
        printf("UVD not responding (status %08lx), resetting the VCPU\n", st);
        WrP(UVD_SOFT_RESET, VCPU_SOFT_RESET, ~VCPU_SOFT_RESET);
        Ms(10);
        WrP(UVD_SOFT_RESET, 0, ~VCPU_SOFT_RESET);
        Ms(10);
    }
    if (i == 10) {
        printf("UVD did not start: status %08lx, SOFT_RESET %08lx VCPU_CNTL %08lx"
               " LMI_CTRL %08lx LMI_SWAP %08lx SRBM_SOFT_RESET %08lx\n",
               Rd(UVD_STATUS), Rd(UVD_SOFT_RESET), Rd(UVD_VCPU_CNTL), Rd(UVD_LMI_CTRL),
               Rd(UVD_LMI_SWAP_CNTL), Rd(SRBM_SOFT_RESET));
        goto stop;
    }
    printf("VCPU running: status %08lx\n", Rd(UVD_STATUS));

    /* ring: 4 KB, polled (no interrupts) */
    Wr(UVD_RBC_RB_CNTL, 0x11010101UL);
    Wr(UVD_RBC_RB_WPTR_CNTL, 0);
    Wr(UVD_LMI_EXT40_ADDR, 0 | (0x7UL << 16) | (0x1UL << 31));
    Wr(UVD_RBC_RB_RPTR, 0);
    Wptr = Rd(UVD_RBC_RB_RPTR);
    Wr(UVD_RBC_RB_WPTR, Wptr);
    Wr(UVD_RBC_RB_BASE, BlkGpu + RingOff);
    WrP(UVD_RBC_RB_CNTL, (1UL << 8) | 10 /* log2(1024 dwords) */, ~0x11f1fUL);

    /* ring test */
    Wr(UVD_CONTEXT_ID, 0xCAFEDEADUL);
    RingOut(PACKET0(UVD_CONTEXT_ID, 0));
    RingOut(0xDEADBEEFUL);
    RingCommit();
    for (i = 0; i < 100 && Rd(UVD_CONTEXT_ID) != 0xDEADBEEFUL; i++)
        Ms(1);
    printf("ring test: context id %08lx (%s)\n", Rd(UVD_CONTEXT_ID),
           Rd(UVD_CONTEXT_ID) == 0xDEADBEEFUL ? "ok" : "FAILED");
    if (Rd(UVD_CONTEXT_ID) != 0xDEADBEEFUL)
        goto stop;

    /* session create and destroy (radeon_uvd_get_create/destroy_msg) */
    {
        static const ULONG create[11] = {
            0x00000de4, 0, 1 /* handle */, 0, 0, 0, 0,
            0x00000780, 0x00000440, 0, 0x01b37000 };
        static const ULONG destroy[3] = { 0x00000de4, 0x00000002, 1 };
        ULONG ib = FenceOff + 4096, msg = FenceOff + 8192;

        UvdMsg(msg, create, 11);
        printf("create message: %s\n", SendMsg(msg, ib) ? "answered" : "NO ANSWER");
        UvdMsg(msg, destroy, 3);
        printf("destroy message: %s\n", SendMsg(msg, ib) ? "answered" : "NO ANSWER");
        if (FenceSeq == 2 && FenceRead() == 2)
            rc = 0;
    }
    printf("%s\n", rc ? "GATE 3B FAILED" : "GATE 3B PASSED: UVD answers messages");

stop:
    /* stop the VCPU and put the clocks to sleep again */
    Wr(UVD_RBC_RB_CNTL, 0x11010101UL);
    Wr(UVD_VCPU_CNTL, 0);
    Wr(UVD_SOFT_RESET, VCPU_SOFT_RESET | LMI_SOFT_RESET);
    WrP(CG_UPLL_FUNC_CNTL, UPLL_BYPASS_EN_MASK, ~UPLL_BYPASS_EN_MASK);
    WrP(CG_UPLL_FUNC_CNTL, UPLL_SLEEP_MASK, ~UPLL_SLEEP_MASK);
out:
    if (fw)
        FreeVec(fw);
    CloseLibrary(Eg3DBase);
    return (int)rc;
}
