/*
 * egstats - Evergreen.chip's per-hook counters, and a quick 2D benchmark.
 *
 *   egstats [RESET]          print (then zero) the hardware/software counters
 *   egstats BENCH [SECS=2] [DEPTH=16]
 *                            open a 1024x768 screen and time the calls
 *                            P96Speed times, counters per test
 *
 * Quick A/B between driver builds; P96Speed itself stays the reference.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <exec/execbase.h>
#include <dos/dos.h>
#include <graphics/gfxmacros.h>
#include <graphics/displayinfo.h>
#include <intuition/screens.h>
#include <devices/timer.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/graphics.h>
#include <proto/intuition.h>
#include <proto/timer.h>

#include "chip.h"
#include "eg_layout.h"
#include "eg_regs.h"

struct IntuitionBase *IntuitionBase;
struct GfxBase *GfxBase;
struct Device *TimerBase;

static struct EgBoard *Board;
static ULONG Last[EG_STAT_COUNT], LastOps, LastOverlaps, LastWaits, LastDwords, LastIdles, LastIdleWaits;

static const char *const StatNames[EG_STAT_COUNT] = EG_STAT_NAMES;

static void PrintStats(const char *tag, BOOL delta)
{
    ULONG k;
    printf("%-14s", tag);
    for (k = 0; k < EG_STAT_COUNT; ++k) {
        ULONG v = Board->Stat[k] - (delta ? Last[k] : 0);
        if (v)
            printf(" %s=%lu", StatNames[k], (unsigned long)v);
        Last[k] = Board->Stat[k];
    }
    for (k = 0; k < EG_T_COUNT; ++k) {
        static const char *const tn[EG_T_COUNT] = EG_T_NAMES;
        static ULONG lastT[EG_T_COUNT];
        ULONG v = Board->Time[k] - (delta ? lastT[k] : 0);
        if (v)
            printf(" t%s=%lums", tn[k], (unsigned long)(v / 709));
        lastT[k] = Board->Time[k];
    }
    for (k = 0; k < 6; ++k) {
        static const char *const pn[6] = { "state", "vtx", "finish", "fence", "commit", "empty" };
        static ULONG lastP[6];
        ULONG v = Board->Draw.Prof[k] - (delta ? lastP[k] : 0);
        if (v)
            printf(" p%s=%lums", pn[k], (unsigned long)(v / 709));
        lastP[k] = Board->Draw.Prof[k];
    }
    printf(" ops=%lu overlaps=%lu\n", (unsigned long)(Board->Draw.Ops - (delta ? LastOps : 0)),
           (unsigned long)(Board->Draw.Overlaps - (delta ? LastOverlaps : 0)));
    printf("%14s waits=%lu dwords=%lu idles=%lu idlewaits=%lu\n", "",
           (unsigned long)(Board->Cp.Waits - (delta ? LastWaits : 0)),
           (unsigned long)(Board->Cp.Dwords - (delta ? LastDwords : 0)),
           (unsigned long)(Board->Cp.Idles - (delta ? LastIdles : 0)),
           (unsigned long)(Board->Cp.IdleWaits - (delta ? LastIdleWaits : 0)));
    printf("%14s wraps=%lu\n", "", (unsigned long)Board->Draw.Wraps);
    LastIdles = Board->Cp.Idles;
    LastIdleWaits = Board->Cp.IdleWaits;
    LastWaits = Board->Cp.Waits;
    LastDwords = Board->Cp.Dwords;
    LastOps = Board->Draw.Ops;
    LastOverlaps = Board->Draw.Overlaps;
}

static ULONG Ticks(void)
{
    struct DateStamp ds;
    DateStamp(&ds);
    return (ULONG)ds.ds_Minute * 3000UL + (ULONG)ds.ds_Tick;
}

static UWORD Pattern[8] = { 0xf0f0, 0xf0f0, 0xf0f0, 0xf0f0,
                            0x0f0f, 0x0f0f, 0x0f0f, 0x0f0f };

enum { T_NOP, T_PIXELSAME, T_FILL1PEN, T_FILLTINY, T_FILL, T_FILLPAT, T_PIXEL, T_LINE, T_LINEHV, T_SCROLLX, T_SCROLLY,
       T_TEXT, T_BLIT, T_COUNT };
static const char *const TestNames[T_COUNT] = {
    "(empty loop)", "WritePixel1pen", "RectFill1pen", "RectFill4x4", "RectFill", "RectFillPat", "WritePixel", "Draw", "DrawHorVer",
    "ScrollRasterX", "ScrollRasterY", "Text", "BltBitMap" };

static ULONG Rnd = 12345;
static UWORD R(UWORD n) { Rnd = Rnd * 1103515245UL + 12345UL; return (UWORD)((Rnd >> 16) % n); }

static void Op(struct RastPort *rp, int t)
{
    WORD x = (WORD)R(800), y = (WORD)R(600);
    switch (t) {
    case T_NOP:
        break;
    case T_PIXELSAME:
        WritePixel(rp, x, y); break;
    case T_FILL1PEN:
        RectFill(rp, x, y, x + R(200), y + R(150)); break;
    case T_FILLTINY:
        RectFill(rp, x, y, x + 3, y + 3); break;
    case T_FILL:
        SetAPen(rp, R(256)); RectFill(rp, x, y, x + R(200), y + R(150)); break;
    case T_FILLPAT:
        SetAPen(rp, 1); SetBPen(rp, 2); SetAfPt(rp, Pattern, 3); SetDrMd(rp, JAM2);
        RectFill(rp, x, y, x + R(200), y + R(150));
        SetAfPt(rp, NULL, 0); break;
    case T_PIXEL:
        SetAPen(rp, R(256)); WritePixel(rp, x, y); break;
    case T_LINE:
        SetAPen(rp, R(256)); Move(rp, x, y); Draw(rp, R(1000), R(750)); break;
    case T_LINEHV:
        SetAPen(rp, R(256)); Move(rp, x, y);
        if (R(2)) Draw(rp, x + R(200), y); else Draw(rp, x, y + R(150)); break;
    case T_SCROLLX:
        ScrollRaster(rp, 1, 0, 100, 100, 699, 499); break;
    case T_SCROLLY:
        ScrollRaster(rp, 0, 1, 100, 100, 699, 499); break;
    case T_TEXT:
        SetAPen(rp, 1); SetDrMd(rp, JAM2); Move(rp, x, y + 10); Text(rp, (CONST_STRPTR)"P96Speed", 8); break;
    case T_BLIT:
        BltBitMap(rp->BitMap, x, y, rp->BitMap, R(800), R(600), 1 + R(200), 1 + R(150),
                  0xc0, 0xff, NULL); break;
    }
}

static void Bench(ULONG secs, ULONG depth)
{
    ULONG id = BestModeID(BIDTAG_NominalWidth, 1024, BIDTAG_NominalHeight, 768,
                          BIDTAG_Depth, depth, TAG_DONE);
    struct Screen *s;
    int t;

    if (id == (ULONG)INVALID_ID) {
        printf("no 1024x768x%lu mode\n", (unsigned long)depth);
        return;
    }
    s = OpenScreenTags(NULL, SA_DisplayID, id, SA_Width, 1024, SA_Height, 768,
                       SA_Depth, depth, SA_Quiet, TRUE, SA_ShowTitle, FALSE,
                       SA_Title, (ULONG)"egstats", TAG_DONE);
    if (!s) {
        printf("cannot open 1024x768x%lu\n", (unsigned long)depth);
        return;
    }
    printf("1024x768x%lu mode %08lx, %lu s per test\n", (unsigned long)depth,
           (unsigned long)id, (unsigned long)secs);
    SetTaskPri(FindTask(NULL), 5);   /* tfdbgd polls at 0 */
    PrintStats("before", FALSE);
    for (t = 0; t < T_COUNT; ++t) {
        ULONG n = 0, t0 = Ticks(), end = t0 + secs * 50UL, now;
        do {
            int k;
            for (k = 0; k < 256; ++k)
                Op(&s->RastPort, t);
            n += 256;   /* DateStamp costs ~0.5 ms */
            now = Ticks();
        } while (now < end && !(SetSignal(0, 0) & SIGBREAKF_CTRL_C));
        /* a CPU read waits for the engine, so queued work is counted; it
         * costs ~4 ms, so once per test, not per batch */
        ReadPixel(&s->RastPort, 0, 0);
        now = Ticks();
        printf("%-14s %7lu op/s  ", TestNames[t],
               (unsigned long)(n * 50UL / (now - t0 ? now - t0 : 1)));
        PrintStats("", TRUE);
        if (SetSignal(0, SIGBREAKF_CTRL_C) & SIGBREAKF_CTRL_C)
            break;
    }
    CloseScreen(s);
}


/* BUS: raw costs of what an engine operation is made of, with the driver's
 * own data (its ring, its draw state) under its engine lock. */
static ULONG EFreq;
/* nanoseconds per item */
static unsigned long Ns(struct EClockVal *a, struct EClockVal *b, ULONG items)
{
    unsigned long long t0 = ((unsigned long long)a->ev_hi << 32) | a->ev_lo;
    unsigned long long t1 = ((unsigned long long)b->ev_hi << 32) | b->ev_lo;
    return (unsigned long)((t1 - t0) * 1000000000ULL / EFreq / items);
}

static void Bus(void)
{
    struct EgHw *hw = &Board->Hw;
    volatile ULONG *vram = (volatile ULONG *)(hw->Vram + Board->PrivOffset + EG_PRIV_UPLOAD);
    struct EgSurf s = { Board->PrivOffset + EG_PRIV_UPLOAD, 512, 256, 256, 2, {0} };
    struct EClockVal a, b;
    volatile ULONG sink = 0;
    ULONG i, n;

    if (!Board->AccelReady) {
        printf("acceleration is off\n");
        return;
    }
    ObtainSemaphore(&Board->EngineLock);
    eg_cp_idle(&Board->Cp);
    EFreq = ReadEClock(&a);
    for (i = 0; i < 16384; ++i)
        vram[i] = i;
    ReadEClock(&b);
    printf("VRAM write        %7lu ns/long\n", Ns(&a, &b, 16384));
    ReadEClock(&a);
    for (i = 0; i < 4096; ++i)
        sink += vram[i];
    ReadEClock(&b);
    printf("VRAM read         %7lu ns/long\n", Ns(&a, &b, 4096));
    ReadEClock(&a);
    for (i = 0; i < 4096; ++i)
        sink += eg_fast_rd32(hw, GRBM_STATUS);
    ReadEClock(&b);
    printf("register read     %7lu ns\n", Ns(&a, &b, 4096));
    ReadEClock(&a);
    for (i = 0; i < 4096; ++i)
        eg_fast_wr32(hw, 0x8500 /* SCRATCH_REG0 */, i);
    ReadEClock(&b);
    printf("register write    %7lu ns (scratch)\n", Ns(&a, &b, 4096));
    ReadEClock(&a);
    for (i = 0; i < 4096; ++i)
        eg_fast_wr32(hw, 0x5480 /* HDP_MEM_FLUSH */, 1);
    ReadEClock(&b);
    printf("register write    %7lu ns (HDP flush)\n", Ns(&a, &b, 4096));
    ReadEClock(&a);
    for (i = 0; i < 4096; ++i) {     /* as a commit: VRAM write, read-back, register write */
        vram[i & 1023] = i;
        sink += vram[i & 1023];
        eg_fast_wr32(hw, 0x8500, i);
    }
    ReadEClock(&b);
    printf("write+readback+regwrite %7lu ns\n", Ns(&a, &b, 4096));
    ReadEClock(&a);
    for (i = 0; i < 4096; ++i) {     /* a write right after a register write */
        eg_fast_wr32(hw, 0x8500, i);
        vram[i & 1023] = i;
    }
    ReadEClock(&b);
    printf("regwrite+VRAM write %7lu ns\n", Ns(&a, &b, 4096));
    {
        struct ExecBase *SysBase = *(struct ExecBase **)4UL;
        ReadEClock(&a);
        for (i = 0; i < 4096; ++i) {
            if (AttemptSemaphore(&Board->EngineLock))
                ReleaseSemaphore(&Board->EngineLock);
        }
        ReadEClock(&b);
        printf("Attempt+ReleaseSemaphore %7lu ns\n", Ns(&a, &b, 4096));
    }
    {
        /* the bus accesses of one queued fill and nothing else: 13 ring
         * longs in sequence, 6 vertex longs in a fresh 256-byte block, the
         * ring read-back, two register writes */
        volatile ULONG *ring = vram, *stream = vram + 0x20000;
        ULONG w = 0, k;
        ReadEClock(&a);
        for (i = 0; i < 1000; ++i) {
            volatile ULONG *v = stream + ((i & 1023) << 6);
            for (k = 0; k < 6; ++k)
                v[k] = i;
            for (k = 0; k < 13; ++k) {
                ring[w] = i;
                w = (w + 1) & 16383;
            }
            w = (w + 3) & 16383;
            sink += ring[(w - 1) & 16383];
            eg_fast_wr32(hw, 0x8500, 1);
            eg_fast_wr32(hw, 0x8500, w);
        }
        ReadEClock(&b);
        printf("bus accesses of a fill %7lu ns\n", Ns(&a, &b, 1000));
        /* the same with every access spaced by a dummy read of fast RAM */
        ReadEClock(&a);
        for (i = 0; i < 1000; ++i) {
            volatile ULONG *v = stream + ((i & 1023) << 6);
            for (k = 0; k < 6; ++k)
                v[k] = i;
            for (k = 0; k < 13; ++k) {
                ring[w] = i;
                w = (w + 1) & 16383;
            }
            w = (w + 3) & 16383;
            eg_fast_wr32(hw, 0x8500, 1);
            eg_fast_wr32(hw, 0x8500, w);
        }
        ReadEClock(&b);
        printf("the same, no read-back %7lu ns\n", Ns(&a, &b, 1000));
    }
    ReadEClock(&a);
    for (i = 0; i < 1000; ++i)
        eg_cp_idle(&Board->Cp);
    ReadEClock(&b);
    printf("idle (no work)    %7lu ns\n", Ns(&a, &b, 1000));
    for (n = 0; n < 2; ++n) {
        ULONG d0 = Board->Cp.Dwords;
        ReadEClock(&a);
        for (i = 0; i < 1000; ++i) {
            eg_draw_fill(&Board->Draw, &s, (WORD)(i & 63), 0, 4, 4, n ? i : 0x1234, 0xCC);
            if (n)
                eg_cp_sync(&Board->Cp);   /* what WaitBlitter does */
        }
        ReadEClock(&b);
        if (!n)
            printf("4x4 fill queued: CPU alone %7lu ns (the rest is the GPU catching up)\n",
                   Ns(&a, &b, 1000));
        eg_cp_idle(&Board->Cp);
        ReadEClock(&b);
        printf("4x4 fill %s %7lu ns, %lu dwords\n",
               n ? "+sync, new pen" : "queued, one pen",
               Ns(&a, &b, 1000), (unsigned long)((Board->Cp.Dwords - d0) / 1000));
    }
    {
        /* GPU fill speed: 1000x900 at 16 bits in the upload area (1.8 MB) */
        static const UBYTE bpps[3] = { 1, 2, 4 };
        int q;
        for (q = 0; q < 3; ++q) {
            /* 1024 x 512 pixels fit the 2 MB upload area at 32 bits */
            struct EgSurf big = { Board->PrivOffset + EG_PRIV_UPLOAD, 1024UL * bpps[q],
                                  1024, 512, bpps[q], {0} };
            ReadEClock(&a);
            for (i = 0; i < 50; ++i) {
                eg_draw_fill(&Board->Draw, &big, 0, 0, 1024, 512, i, 0xCC);
                eg_cp_sync(&Board->Cp);
            }
            ReadEClock(&b);
            printf("1024x512 fill+sync %u bpp %7lu ns (%lu Mpix/s)\n", bpps[q] * 8,
                   Ns(&a, &b, 50), (unsigned long)(524288000UL / (Ns(&a, &b, 50) / 1000)));
        }
    }
    {
        /* GPU pattern fill speed: 1024x512 at 16 bits, an 8-row pattern */
        struct EgSurf big = { Board->PrivOffset + EG_PRIV_UPLOAD, 2048, 1024, 512, 2, {0} };
        ULONG gpu, r;
        volatile ULONG *m = (volatile ULONG *)eg_draw_upload(&Board->Draw, 8 * 64, &gpu);
        for (r = 0; r < 8; ++r)
            m[r * 16] = (r & 1) ? 0x0f0f0000UL : 0xf0f00000UL;
        ReadEClock(&a);
        for (i = 0; i < 50; ++i) {
            eg_draw_pattern(&Board->Draw, &big, 0, 0, 1024, 512, gpu, 3, 0, 0, i, ~i,
                            FALSE, 0xCC);
            eg_cp_sync(&Board->Cp);
        }
        ReadEClock(&b);
        printf("1024x512 pattern+sync %7lu ns\n", Ns(&a, &b, 50));
        {
            ULONG d0 = Board->Cp.Dwords;
            ReadEClock(&a);
            for (i = 0; i < 1000; ++i) {
                eg_draw_pattern(&Board->Draw, &big, (WORD)(i & 63), 0, 4, 4, gpu, 3, 0, 0, i,
                                ~i, FALSE, 0xCC);
                eg_cp_sync(&Board->Cp);
            }
            ReadEClock(&b);
            printf("4x4 pattern+sync, new pens %7lu ns, %lu dwords\n", Ns(&a, &b, 1000),
                   (unsigned long)((Board->Cp.Dwords - d0) / 1000));
            ReadEClock(&a);
            for (i = 0; i < 1000; ++i)
                eg_draw_pattern(&Board->Draw, &big, (WORD)(i & 63), 0, 4, 4, gpu, 3, 0, 0, 1,
                                2, FALSE, 0xCC);
            ReadEClock(&b);
            eg_cp_idle(&Board->Cp);
            printf("4x4 pattern queued, same pens: CPU alone %7lu ns\n", Ns(&a, &b, 1000));
        }
    }
    {
        /* a P96Speed Draw: lines of ~880 pixels, slope ~0.6, new pen each */
        struct EgSurf big = { Board->PrivOffset + EG_PRIV_UPLOAD, 2048, 1024, 900, 2, {0} };
        ULONG d0 = Board->Cp.Dwords;
        ReadEClock(&a);
        for (i = 0; i < 500; ++i) {
            /* x-major from (10, 10): len 880, minor 528, sD 528, lD 880 */
            eg_draw_line(&Board->Draw, &big, 10, 10, 880, 528, TRUE, 1, 1,
                         2 * 528, 880, 2 * 880, i, 0xCC);
            eg_cp_sync(&Board->Cp);
        }
        ReadEClock(&b);
        printf("880px line+sync    %7lu ns, %lu dwords\n", Ns(&a, &b, 500),
               (unsigned long)((Board->Cp.Dwords - d0) / 500));
    }
    {
        /* a Text() template: 64x8 bits, same pens; then the same with a wait
         * only every 8th (what the GPU alone needs) */
        struct EgSurf big = { Board->PrivOffset + EG_PRIV_UPLOAD, 2048, 1024, 512, 2, {0} };
        int pass;
        for (pass = 0; pass < 2; ++pass) {
            ULONG d0 = Board->Cp.Dwords;
            ReadEClock(&a);
            for (i = 0; i < 1000; ++i) {
                struct EgMono mono;
                volatile ULONG *m = eg_draw_mono(&Board->Draw, 8, 8, &mono);
                ULONG r;
                for (r = 0; r < 8; ++r) {
                    m[r * (mono.PitchBits >> 5)] = 0xaa55aa55UL;
                    m[r * (mono.PitchBits >> 5) + 1] = 0x55aa55aaUL;
                }
                eg_draw_expand_mono(&Board->Draw, &big, (WORD)(i & 511), 20, 64, 8, &mono, 0,
                                    1, 2, FALSE, 0xCC);
                if (!pass || (i & 7) == 7)
                    eg_cp_sync(&Board->Cp);
            }
            ReadEClock(&b);
            printf("64x8 template%s %7lu ns, %lu dwords\n", pass ? ", sync/8" : "+sync  ",
                   Ns(&a, &b, 1000), (unsigned long)((Board->Cp.Dwords - d0) / 1000));
        }
    }
    {
        /* a blit within one screen-sized surface (texture = target, 8 MB) */
        struct EgSurf scr = { Board->PrivOffset + EG_PRIV_UPLOAD, 2048, 1024, 4096, 2, {0} };
        int pass;
        for (pass = 0; pass < 2; ++pass) {
            ULONG d0 = Board->Cp.Dwords;
            ReadEClock(&a);
            for (i = 0; i < 1000; ++i) {
                eg_draw_copy(&Board->Draw, &scr, 0, 0, &scr, (WORD)(i & 511), 200, 64, 64, 0xCC);
                if (!pass || (i & 7) == 7)
                    eg_cp_sync(&Board->Cp);
            }
            ReadEClock(&b);
            printf("64x64 same-surface copy%s %7lu ns, %lu dwords\n", pass ? ", sync/8" : "+sync  ",
                   Ns(&a, &b, 1000), (unsigned long)((Board->Cp.Dwords - d0) / 1000));
        }
    }
    {
        /* a P96Speed BltBitMap: 64x64 from one bitmap onto another */
        struct EgSurf src = { Board->PrivOffset + EG_PRIV_UPLOAD, 128, 64, 64, 2, {0} };
        struct EgSurf dst = { Board->PrivOffset + EG_PRIV_UPLOAD + 0x100000, 2048, 1024, 256,
                              2, {0} };
        ULONG d0 = Board->Cp.Dwords;
        ReadEClock(&a);
        for (i = 0; i < 1000; ++i) {
            eg_draw_copy(&Board->Draw, &src, 0, 0, &dst, (WORD)(i & 511), 64, 64, 64, 0xCC);
            eg_cp_sync(&Board->Cp);
        }
        ReadEClock(&b);
        printf("64x64 copy+sync    %7lu ns, %lu dwords\n", Ns(&a, &b, 1000),
               (unsigned long)((Board->Cp.Dwords - d0) / 1000));
    }
    {
        /* GPU copy speed: 1000x440 within the upload area */
        struct EgSurf big = { Board->PrivOffset + EG_PRIV_UPLOAD, 2048, 1024, 900, 2, {0} };
        ReadEClock(&a);
        for (i = 0; i < 100; ++i) {
            eg_draw_copy(&Board->Draw, &big, 0, 0, &big, 8, 450, 1000, 440, 0xCC);
            eg_cp_sync(&Board->Cp);
        }
        ReadEClock(&b);
        printf("1000x440 copy+sync %7lu ns\n", Ns(&a, &b, 100));
    }
    ReleaseSemaphore(&Board->EngineLock);
    (void)sink;
}

static void EmptyHook(void);

/* RECORD: call counts and average sizes per hook while another program
 * runs (P96Speed): assembly stubs add w*h (or the line length) and jump
 * on to the real hook */
ULONG RecCnt[6], RecArea[6];
APTR RecOrig[6];
#define REC_STUB(n, wreg, hreg) \
    "\t.globl _RecHook" #n "\n_RecHook" #n ":\n" \
    "\tmovem.l d0-d1,-(sp)\n\taddq.l #1,_RecCnt+" #n "*4\n" \
    "\tmoveq #0,d0\n\tmove.w " wreg ",d0\n\tmoveq #0,d1\n\tmove.w " hreg ",d1\n" \
    "\tmulu.l d1,d0\n\tadd.l d0,_RecArea+" #n "*4\n" \
    "\tmovem.l (sp)+,d0-d1\n\tmove.l _RecOrig+" #n "*4,-(sp)\n\trts\n"
__asm__(REC_STUB(0, "d2", "d3")     /* FillRect: w d2, h d3 */
        REC_STUB(1, "d4", "d5")     /* BlitRect: w d4, h d5 */
        REC_STUB(2, "d4", "d5")     /* BlitRectNoMaskComplete */
        REC_STUB(3, "d2", "d3")     /* BlitTemplate */
        REC_STUB(4, "d2", "d3")     /* BlitPattern */
        "\t.globl _RecHook5\n_RecHook5:\n"   /* DrawLine: Length at 4(a2) */
        "\tmove.l d0,-(sp)\n\taddq.l #1,_RecCnt+20\n\tmoveq #0,d0\n"
        "\tmove.w 4(a2),d0\n\tadd.l d0,_RecArea+20\n\tmove.l (sp)+,d0\n"
        "\tmove.l _RecOrig+20,-(sp)\n\trts\n");
void RecHook0(void); void RecHook1(void); void RecHook2(void);
void RecHook3(void); void RecHook4(void); void RecHook5(void);

static void Record(ULONG secs)
{
    struct BoardInfo *bi = ((struct EgChipBase *)Board->Base)->BoardInfo;
    APTR *slot[6] = { (APTR *)&bi->FillRect, (APTR *)&bi->BlitRect,
                      (APTR *)&bi->BlitRectNoMaskComplete, (APTR *)&bi->BlitTemplate,
                      (APTR *)&bi->BlitPattern, (APTR *)&bi->DrawLine };
    static void (*const stub[6])(void) = { RecHook0, RecHook1, RecHook2, RecHook3,
                                           RecHook4, RecHook5 };
    static const char *const name[6] = { "FillRect", "BlitRect", "BlitRectNoMaskComplete",
                                         "BlitTemplate", "BlitPattern", "DrawLine (length)" };
    int k;

    Forbid();
    for (k = 0; k < 6; ++k) {
        RecOrig[k] = *slot[k];
        *slot[k] = (APTR)stub[k];
    }
    Permit();
    PrintStats("before", FALSE);
    Delay(secs * 50);
    Forbid();
    for (k = 0; k < 6; ++k)
        *slot[k] = RecOrig[k];
    Permit();
    /* a caller may have fetched a stub address just before the restore:
     * the stubs must stay in memory until it has gone through (a quick
     * exit here crashed the machine during P96Speed's Text test) */
    Delay(100);
    for (k = 0; k < 6; ++k)
        if (RecCnt[k])
            printf("%-24s %7lu calls, %6lu/s, average %lu\n", name[k],
                   (unsigned long)RecCnt[k], (unsigned long)(RecCnt[k] / secs),
                   (unsigned long)(RecArea[k] / RecCnt[k]));
    PrintStats("during", TRUE);
}

/* NULLHOOKS: every drawing hook an empty function for SECS seconds (the
 * screen shows garbage): what another program scores with a driver that
 * takes no time at all, the ceiling on this machine */
static void NullHooks(ULONG secs)
{
    struct BoardInfo *bi = ((struct EgChipBase *)Board->Base)->BoardInfo;
    APTR *slot[7] = { (APTR *)&bi->FillRect, (APTR *)&bi->BlitRect,
                      (APTR *)&bi->BlitRectNoMaskComplete, (APTR *)&bi->BlitTemplate,
                      (APTR *)&bi->BlitPattern, (APTR *)&bi->DrawLine,
                      (APTR *)&bi->InvertRect };
    APTR old[7];
    int k;

    Forbid();
    for (k = 0; k < 7; ++k) {
        old[k] = *slot[k];
        *slot[k] = (APTR)EmptyHook;
    }
    Permit();
    Delay(secs * 50);
    Forbid();
    for (k = 0; k < 7; ++k)
        *slot[k] = old[k];
    Permit();
    printf("hooks restored after %lu s\n", (unsigned long)secs);
}

/* CALLERS: where WaitBlitter is called from while the BENCH tests run
 * (return addresses, and whether the driver had engine work pending) */
#define CALLER_SLOTS 32
ULONG CallerPc[CALLER_SLOTS], CallerCnt[CALLER_SLOTS], CallerBusy[CALLER_SLOTS];
APTR OrigWaitHook;
ULONG *PendingFlag;     /* &Board->AccelPending as a long-aligned address */
__asm__(
    "\t.globl _RecWaitHook\n"
    "_RecWaitHook:\n"
    "\tmovem.l d0-d2/a1,-(sp)\n"
    "\tmove.l 16(sp),d0\n"          /* return address */
    "\tlea _CallerPc,a1\n"
    "\tmoveq #31,d1\n"
    "1:\ttst.l (a1)\n"
    "\tbeq.s 2f\n"
    "\tcmp.l (a1),d0\n"
    "\tbeq.s 3f\n"
    "\taddq.l #4,a1\n"
    "\tdbra d1,1b\n"
    "\tbra.s 4f\n"
    "2:\tmove.l d0,(a1)\n"
    "3:\tmove.l a1,d2\n"
    "\tsub.l #_CallerPc,d2\n"
    "\tlea _CallerCnt,a1\n"
    "\taddq.l #1,0(a1,d2.l)\n"
    "\tmove.l _PendingFlag,a1\n"
    "\ttst.b (a1)\n"
    "\tbeq.s 4f\n"
    "\tlea _CallerBusy,a1\n"
    "\taddq.l #1,0(a1,d2.l)\n"
    "4:\tmovem.l (sp)+,d0-d2/a1\n"
    "\tmove.l _OrigWaitHook,-(sp)\n"
    "\trts\n");
void RecWaitHook(void);

static void Callers(ULONG secs, ULONG depth)
{
    struct BoardInfo *bi = ((struct EgChipBase *)Board->Base)->BoardInfo;
    int k;
    PendingFlag = (ULONG *)&Board->AccelPending;
    OrigWaitHook = (APTR)bi->WaitBlitter;
    Forbid();
    bi->WaitBlitter = (void *)RecWaitHook;
    Permit();
    Bench(secs, depth);
    Forbid();
    bi->WaitBlitter = OrigWaitHook;
    Permit();
    Delay(100);
    printf("WaitBlitter callers (return address, calls, with engine work pending):\n");
    for (k = 0; k < CALLER_SLOTS && CallerPc[k]; ++k)
        printf("  %08lx %8lu %8lu\n", (unsigned long)CallerPc[k],
               (unsigned long)CallerCnt[k], (unsigned long)CallerBusy[k]);
}

/* MOVEWIN: what a window move costs and which hooks it uses */
static void MoveWin(ULONG secs)
{
    ULONG id = BestModeID(BIDTAG_NominalWidth, 1024, BIDTAG_NominalHeight, 768,
                          BIDTAG_Depth, 16, TAG_DONE);
    struct Screen *sc = OpenScreenTags(NULL, SA_DisplayID, id, SA_Width, 1024,
                                       SA_Height, 768, SA_Depth, 16, SA_Quiet, TRUE,
                                       SA_ShowTitle, FALSE, TAG_DONE);
    struct Window *w;
    ULONG n = 0, t0, now;
    WORD d = 1;

    if (!sc)
        return;
    SetTaskPri(FindTask(NULL), 5);
    w = OpenWindowTags(NULL, WA_CustomScreen, (ULONG)sc, WA_Left, 100, WA_Top, 100,
                       WA_Width, 400, WA_Height, 300, WA_SmartRefresh, TRUE,
                       WA_DragBar, TRUE, WA_Title, (ULONG)"egstats", TAG_DONE);
    if (w) {
        struct BoardInfo *bi = ((struct EgChipBase *)Board->Base)->BoardInfo;
        int pass;
        SetAPen(w->RPort, 2);
        RectFill(w->RPort, 20, 20, 380, 280);
        PrintStats("before", FALSE);
        for (pass = 0; pass < 2; ++pass) {
            APTR f = (APTR)bi->FillRect, b = (APTR)bi->BlitRect,
                 c = (APTR)bi->BlitRectNoMaskComplete;
            if (pass) {             /* the same moves without the driver's work */
                Forbid();
                bi->FillRect = (void *)EmptyHook;
                bi->BlitRect = (void *)EmptyHook;
                bi->BlitRectNoMaskComplete = (void *)EmptyHook;
                Permit();
            }
            n = 0;
            t0 = Ticks();
            do {
                MoveWindow(w, d, d);
                d = -d;
                ++n;
                if ((n & 15) == 0)
                    WaitTOF();   /* let intuition catch up, as a drag does */
                now = Ticks();
            } while (now < t0 + secs * 50);
            if (pass) {
                Forbid();
                bi->FillRect = f;
                bi->BlitRect = b;
                bi->BlitRectNoMaskComplete = c;
                Permit();
            }
            printf("MoveWindow %s %7lu op/s  ", pass ? "empty" : "real ",
                   (unsigned long)(n * 50UL / (now - t0)));
            PrintStats("", TRUE);
        }
        CloseWindow(w);
    }
    CloseScreen(sc);
}

/* LINES: what rtg.library hands DrawLine for known lines, next to the
 * pixels its software routine sets (semantics of struct Line) */
struct Line LineCopy;
ULONG LineCalls;
APTR OrigLineHook;
__asm__(
    "\t.globl _RecLineHook\n"
    "_RecLineHook:\n"
    "\tmovem.l d0/a0-a1,-(sp)\n"
    "\tlea _LineCopy,a0\n"
    "\tmove.l a2,a1\n"
    "\tmoveq #8,d0\n"
    "1:\tmove.l (a1)+,(a0)+\n"
    "\tdbra d0,1b\n"
    "\taddq.l #1,_LineCalls\n"
    "\tmovem.l (sp)+,d0/a0-a1\n"
    "\tmove.l _OrigLineHook,-(sp)\n"
    "\trts\n");
void RecLineHook(void);

static void Lines(void)
{
    static const WORD l[][4] = {
        { 10, 10, 20, 13 }, { 20, 13, 10, 10 }, { 10, 10, 13, 20 }, { 13, 20, 10, 10 },
        { 10, 10, 20, 10 }, { 10, 10, 10, 20 }, { 10, 10, 20, 20 }, { 10, 20, 20, 10 },
        { 10, 10, 21, 12 }, { 10, 10, 17, 14 }, { 10, 10, 11, 10 }, { 10, 10, 10, 10 } };
    struct BoardInfo *bi = ((struct EgChipBase *)Board->Base)->BoardInfo;
    ULONG id = BestModeID(BIDTAG_NominalWidth, 640, BIDTAG_NominalHeight, 480,
                          BIDTAG_Depth, 8, TAG_DONE);
    struct Screen *sc = OpenScreenTags(NULL, SA_DisplayID, id, SA_Width, 640,
                                       SA_Height, 480, SA_Depth, 8, SA_Quiet, TRUE,
                                       SA_ShowTitle, FALSE, TAG_DONE);
    struct RastPort *rp;
    unsigned k;

    if (!sc)
        return;
    rp = &sc->RastPort;
    OrigLineHook = (APTR)bi->DrawLine;
    Forbid();
    bi->DrawLine = (void *)RecLineHook;
    Permit();
    for (k = 0; k < sizeof(l) / sizeof(l[0]); ++k) {
        WORD x, y;
        ULONG before = LineCalls;
        SetAPen(rp, 0);
        RectFill(rp, 0, 0, 40, 40);
        SetAPen(rp, 1);
        Move(rp, l[k][0], l[k][1]);
        Draw(rp, l[k][2], l[k][3]);
        WaitBlit();
        printf("(%d,%d)-(%d,%d): ", l[k][0], l[k][1], l[k][2], l[k][3]);
        if (LineCalls != before)
            printf("X=%d Y=%d Len=%u dX=%d dY=%d sD=%d lD=%d 2SD-LD=%d ptrn=%04x shift=%u "
                   "hor=%d mode=%u org=%u,%u\n   ", LineCopy.X, LineCopy.Y, LineCopy.Length,
                   LineCopy.dX, LineCopy.dY, LineCopy.sDelta, LineCopy.lDelta,
                   LineCopy.twoSDminusLD, LineCopy.LinePtrn, LineCopy.PatternShift,
                   LineCopy.Horizontal, LineCopy.DrawMode, LineCopy.Xorigin, LineCopy.Yorigin);
        else
            printf("no DrawLine call\n   ");
        for (y = 9; y <= 21; ++y)
            for (x = 9; x <= 21; ++x)
                if (ReadPixel(rp, x, y) == 1)
                    printf(" %d,%d", x, y);
        printf("\n");
    }
    {
        /* clipped: the window's layer cuts the lines at its left/top edge */
        static const WORD c[][4] = { { -5, 3, 25, 12 }, { 3, -5, 12, 25 }, { -7, 20, 25, 9 } };
        struct Window *w = OpenWindowTags(NULL, WA_CustomScreen, (ULONG)sc, WA_Left, 100,
                                          WA_Top, 100, WA_Width, 60, WA_Height, 60,
                                          WA_Borderless, TRUE, WA_SimpleRefresh, TRUE,
                                          TAG_DONE);
        if (w) {
            for (k = 0; k < sizeof(c) / sizeof(c[0]); ++k) {
                WORD x, y;
                ULONG before = LineCalls;
                SetAPen(w->RPort, 0);
                RectFill(w->RPort, 0, 0, 59, 59);
                SetAPen(w->RPort, 1);
                Move(w->RPort, c[k][0], c[k][1]);
                Draw(w->RPort, c[k][2], c[k][3]);
                WaitBlit();
                printf("window (%d,%d)-(%d,%d): ", c[k][0], c[k][1], c[k][2], c[k][3]);
                if (LineCalls != before)
                    printf("X=%d Y=%d Len=%u dX=%d dY=%d sD=%d lD=%d 2SD-LD=%d hor=%d org=%u,%u\n   ",
                           LineCopy.X, LineCopy.Y, LineCopy.Length, LineCopy.dX, LineCopy.dY,
                           LineCopy.sDelta, LineCopy.lDelta, LineCopy.twoSDminusLD,
                           LineCopy.Horizontal, LineCopy.Xorigin, LineCopy.Yorigin);
                for (y = 0; y < 30; ++y)
                    for (x = 0; x < 30; ++x)
                        if (ReadPixel(w->RPort, x, y) == 1)
                            printf(" %d,%d", x + 100, y + 100);
                printf("\n");
            }
            CloseWindow(w);
        }
    }
    Forbid();
    bi->DrawLine = OrigLineHook;
    Permit();
    CloseScreen(sc);
}

/* TMPL: what a Text() template is and what its parts cost: the wrapper
 * times a copy of the template's rows (as the driver reads them) and the
 * driver's hook. */
static void ASM (*TmplOrig)(__REGA0(struct BoardInfo *), __REGA1(struct RenderInfo *),
                            __REGA2(struct Template *), __REGD0(WORD), __REGD1(WORD),
                            __REGD2(WORD), __REGD3(WORD), __REGD4(UBYTE), __REGD7(RGBFTYPE));
static ULONG TmplCalls, TmplReadTicks, TmplHookTicks, TmplClockTicks;
static struct Template TmplFirst;
static WORD TmplW, TmplH;
static volatile ULONG TmplSink;

static void ASM TmplHook(__REGA0(struct BoardInfo *bi), __REGA1(struct RenderInfo *ri),
                         __REGA2(struct Template *t), __REGD0(WORD x), __REGD1(WORD y),
                         __REGD2(WORD w), __REGD3(WORD h), __REGD4(UBYTE mask),
                         __REGD7(RGBFTYPE format))
{
    struct EClockVal a, b, c, d;
    ULONG nl = (((ULONG)(t->XOffset & 7) + (UWORD)w + 7) >> 3) + 3, r, i, sum = 0;
    const UBYTE *mem = (const UBYTE *)t->Memory + (t->XOffset >> 3);

    nl >>= 2;
    if (!TmplCalls) {
        TmplFirst = *t;
        TmplW = w;
        TmplH = h;
    }
    ReadEClock(&a);
    for (r = 0; r < (ULONG)h; ++r) {
        const ULONG *src = (const ULONG *)(mem + r * (UWORD)t->BytesPerRow);
        for (i = 0; i < nl; ++i)
            sum += src[i];
    }
    ReadEClock(&b);
    TmplOrig(bi, ri, t, x, y, w, h, mask, format);
    ReadEClock(&c);
    ReadEClock(&d);
    TmplSink += sum;
    TmplReadTicks += b.ev_lo - a.ev_lo;
    TmplHookTicks += c.ev_lo - b.ev_lo;
    TmplClockTicks += d.ev_lo - c.ev_lo;
    ++TmplCalls;
}

static void Tmpl(void)
{
    struct BoardInfo *bi = ((struct EgChipBase *)Board->Base)->BoardInfo;
    ULONG id = BestModeID(BIDTAG_NominalWidth, 1024, BIDTAG_NominalHeight, 768,
                          BIDTAG_Depth, 16, TAG_DONE);
    struct Screen *sc = OpenScreenTags(NULL, SA_DisplayID, id, SA_Width, 1024,
                                       SA_Height, 768, SA_Depth, 16, SA_Quiet, TRUE,
                                       SA_ShowTitle, FALSE, TAG_DONE);
    struct EClockVal e;
    ULONG f, k;

    if (!sc)
        return;
    f = ReadEClock(&e);
    TmplOrig = bi->BlitTemplate;
    Forbid();
    bi->BlitTemplate = TmplHook;
    Permit();
    for (k = 0; k < 2000; ++k)
        Op(&sc->RastPort, T_TEXT);
    WaitBlit();
    Forbid();
    bi->BlitTemplate = TmplOrig;
    Permit();
    Delay(25);
    CloseScreen(sc);
    if (!TmplCalls)
        return;
    printf("%lu templates: memory %08lx, %d bytes/row, xoffset %u, mode %u, %d x %d\n",
           (unsigned long)TmplCalls, (unsigned long)TmplFirst.Memory, TmplFirst.BytesPerRow,
           TmplFirst.XOffset, TmplFirst.DrawMode, TmplW, TmplH);
    printf("per call: reading the rows %lu ns, the hook %lu ns (clock read %lu ns)\n",
           (unsigned long)((unsigned long long)TmplReadTicks * 1000000ULL / f * 1000ULL / TmplCalls),
           (unsigned long)((unsigned long long)TmplHookTicks * 1000000ULL / f * 1000ULL / TmplCalls),
           (unsigned long)((unsigned long long)TmplClockTicks * 1000000ULL / f * 1000ULL / TmplCalls));
}

/* STUB: rtg.library's own cost per call: the same RectFill / BltBitMap /
 * Text with the board's hook replaced by an empty function */
static void EmptyHook(void) { }

static ULONG Rate(struct Screen *sc, int t)
{
    ULONG n = 0, t0 = Ticks(), now;
    do {
        int k;
        for (k = 0; k < 256; ++k)
            Op(&sc->RastPort, t);
        n += 256;
        now = Ticks();
    } while (now < t0 + 50);
    WaitBlit();
    now = Ticks();
    return n * 50UL / (now - t0);
}

static void Stub(void)
{
    struct BoardInfo *bi = ((struct EgChipBase *)Board->Base)->BoardInfo;
    ULONG id = BestModeID(BIDTAG_NominalWidth, 1024, BIDTAG_NominalHeight, 768,
                          BIDTAG_Depth, 16, TAG_DONE);
    struct Screen *sc = OpenScreenTags(NULL, SA_DisplayID, id, SA_Width, 1024,
                                       SA_Height, 768, SA_Depth, 16, SA_Quiet, TRUE,
                                       SA_ShowTitle, FALSE, TAG_DONE);
    static const int tests[] = { T_FILLTINY, T_FILL1PEN, T_FILLPAT, T_TEXT, T_BLIT, T_LINE };
    unsigned i;

    if (!sc)
        return;
    SetTaskPri(FindTask(NULL), 5);
    for (i = 0; i < sizeof(tests) / sizeof(tests[0]); ++i) {
        APTR *hook = tests[i] == T_TEXT ? (APTR *)&bi->BlitTemplate :
                     tests[i] == T_BLIT ? (APTR *)&bi->BlitRectNoMaskComplete :
                     tests[i] == T_LINE ? (APTR *)&bi->DrawLine :
                     tests[i] == T_FILLPAT ? (APTR *)&bi->BlitPattern :
                                          (APTR *)&bi->FillRect;
        APTR old = *hook, oldWait = (APTR)bi->WaitBlitter;
        ULONG real = Rate(sc, tests[i]), empty, nowait, none = Rate(sc, T_NOP);
        /* the real hook, nobody waits for the engine (nothing reads VRAM here) */
        Forbid();
        bi->WaitBlitter = (void *)EmptyHook;
        Permit();
        nowait = Rate(sc, tests[i]);
        Forbid();
        bi->WaitBlitter = oldWait;
        Permit();
        WaitBlit();
        Forbid();
        *hook = (APTR)EmptyHook;
        Permit();
        empty = Rate(sc, tests[i]);
        Forbid();
        *hook = old;
        Permit();
        {
            /* microseconds per call, the test loop's own time taken off */
            ULONG l = 1000000UL / none, tr = 1000000UL / real - l,
                  tn = 1000000UL / nowait - l, te = 1000000UL / empty - l;
            printf("%-14s %4lu us: OS %3lu, hook %3lu, waiting %3lu\n", TestNames[tests[i]],
                   (unsigned long)tr, (unsigned long)te, (unsigned long)(tn - te),
                   (unsigned long)(tr - tn));
        }
    }
    CloseScreen(sc);
}

/* DUMP: the ring dwords one graphics.library RectFill produces (twice: the
 * second shows what stays when the state is cached) */
static void Dump(void)
{
    ULONG id = BestModeID(BIDTAG_NominalWidth, 1024, BIDTAG_NominalHeight, 768,
                          BIDTAG_Depth, 16, TAG_DONE);
    struct Screen *s = OpenScreenTags(NULL, SA_DisplayID, id, SA_Width, 1024,
                                      SA_Height, 768, SA_Depth, 16, SA_Quiet, TRUE,
                                      SA_ShowTitle, FALSE, TAG_DONE);
    int pass;

    if (!s) {
        printf("cannot open the screen\n");
        return;
    }
    SetAPen(&s->RastPort, 3);
    RectFill(&s->RastPort, 0, 0, 63, 63);
    WaitBlit();
    for (pass = 0; pass < 2; ++pass) {
        ULONG w0 = Board->Cp.Wptr, w1, i, mask = Board->Cp.RingDw - 1;
        RectFill(&s->RastPort, 10 + pass, 10, 13 + pass, 13);
        w1 = Board->Cp.Wptr;
        printf("pass %d: %lu dwords\n", pass, (unsigned long)((w1 - w0) & mask));
        for (i = w0; i != w1; i = (i + 1) & mask)
            printf("%08lx%s", (unsigned long)Board->Cp.Ring[i],
                   ((i - w0 + 1) & 7) ? " " : "\n");
        printf("\n");
    }
    CloseScreen(s);
}

int main(void)
{
    static const char tmpl[] = "RESET/S,BENCH/S,SECS/N,DEPTH/N,BUS/S,DUMP/S,STUB/S,LINES/S,MOVEWIN/S,RECORD/S,NULLHOOKS/S,CALLERS/S,TMPL/S";
    LONG args[13] = { 0 };
    struct timerequest tr;
    struct RDArgs *rd = ReadArgs((CONST_STRPTR)tmpl, args, NULL);
    struct Library *chip;
    int rc = RETURN_FAIL;

    if (!rd) {
        printf("usage: egstats [RESET] [BENCH] [SECS=n] [DEPTH=8|16|32] [BUS]\n");
        return RETURN_FAIL;
    }
    IntuitionBase = (struct IntuitionBase *)OpenLibrary((CONST_STRPTR)"intuition.library", 39);
    GfxBase = (struct GfxBase *)OpenLibrary((CONST_STRPTR)"graphics.library", 39);
    chip = OpenLibrary((CONST_STRPTR)"Evergreen.chip", 1);
    if (!IntuitionBase || !GfxBase || !chip ||
        !((struct EgChipBase *)chip)->BoardInfo ||
        !(Board = EgGetBoard(((struct EgChipBase *)chip)->BoardInfo))) {
        printf("Evergreen.chip is not driving a board\n");
        goto done;
    }
    if (Board->StatVersion != EG_STAT_VERSION) {
        printf("Evergreen.chip counters are version %lu, egstats wants %u\n",
               (unsigned long)Board->StatVersion, EG_STAT_VERSION);
        goto done;
    }
    memset(&tr, 0, sizeof(tr));
    if (OpenDevice((CONST_STRPTR)"timer.device", UNIT_ECLOCK, (struct IORequest *)&tr, 0) == 0)
        TimerBase = tr.tr_node.io_Device;
    if (args[12] && TimerBase)
        Tmpl();
    else if (args[11])
        Callers(args[2] ? *(ULONG *)args[2] : 1UL, args[3] ? *(ULONG *)args[3] : 16UL);
    else if (args[10])
        NullHooks(args[2] ? *(ULONG *)args[2] : 15UL);
    else if (args[9])
        Record(args[2] ? *(ULONG *)args[2] : 13UL);
    else if (args[8])
        MoveWin(args[2] ? *(ULONG *)args[2] : 2UL);
    else if (args[7])
        Lines();
    else if (args[6])
        Stub();
    else if (args[5])
        Dump();
    else if (args[4] && TimerBase)
        Bus();
    else if (args[1])
        Bench(args[2] ? *(ULONG *)args[2] : 2UL, args[3] ? *(ULONG *)args[3] : 16UL);
    else
        PrintStats("total", FALSE);
    if (args[0]) {
        Forbid();
        memset(Board->Stat, 0, sizeof(Board->Stat));
        Permit();
    }
    rc = RETURN_OK;
done:
    if (TimerBase)
        CloseDevice((struct IORequest *)&tr);
    if (chip)
        CloseLibrary(chip);
    if (GfxBase)
        CloseLibrary((struct Library *)GfxBase);
    if (IntuitionBase)
        CloseLibrary((struct Library *)IntuitionBase);
    FreeArgs(rd);
    return rc;
}
