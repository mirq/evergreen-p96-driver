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
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/graphics.h>
#include <proto/intuition.h>

#include "chip.h"

struct IntuitionBase *IntuitionBase;
struct GfxBase *GfxBase;

static struct EgBoard *Board;
static ULONG Last[EG_STAT_COUNT], LastOps, LastOverlaps;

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
    printf(" ops=%lu overlaps=%lu\n", (unsigned long)(Board->Draw.Ops - (delta ? LastOps : 0)),
           (unsigned long)(Board->Draw.Overlaps - (delta ? LastOverlaps : 0)));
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

enum { T_FILL, T_FILLPAT, T_PIXEL, T_LINE, T_LINEHV, T_SCROLLX, T_SCROLLY,
       T_TEXT, T_BLIT, T_COUNT };
static const char *const TestNames[T_COUNT] = {
    "RectFill", "RectFillPat", "WritePixel", "Draw", "DrawHorVer",
    "ScrollRasterX", "ScrollRasterY", "Text", "BltBitMap" };

static ULONG Rnd = 12345;
static UWORD R(UWORD n) { Rnd = Rnd * 1103515245UL + 12345UL; return (UWORD)((Rnd >> 16) % n); }

static void Op(struct RastPort *rp, int t)
{
    WORD x = (WORD)R(800), y = (WORD)R(600);
    switch (t) {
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
    PrintStats("before", FALSE);
    for (t = 0; t < T_COUNT; ++t) {
        ULONG n = 0, t0 = Ticks(), end = t0 + secs * 50UL, now;
        do {
            int k;
            for (k = 0; k < 16; ++k)
                Op(&s->RastPort, t);
            n += 16;
            /* a CPU read waits for the engine, so queued work is counted */
            ReadPixel(&s->RastPort, 0, 0);
            now = Ticks();
        } while (now < end && !(SetSignal(0, 0) & SIGBREAKF_CTRL_C));
        printf("%-14s %7lu op/s  ", TestNames[t],
               (unsigned long)(n * 50UL / (now - t0 ? now - t0 : 1)));
        PrintStats("", TRUE);
        if (SetSignal(0, SIGBREAKF_CTRL_C) & SIGBREAKF_CTRL_C)
            break;
    }
    CloseScreen(s);
}

int main(void)
{
    static const char tmpl[] = "RESET/S,BENCH/S,SECS/N,DEPTH/N";
    LONG args[4] = { 0 };
    struct RDArgs *rd = ReadArgs((CONST_STRPTR)tmpl, args, NULL);
    struct Library *chip;
    int rc = RETURN_FAIL;

    if (!rd) {
        printf("usage: egstats [RESET] [BENCH] [SECS=n] [DEPTH=8|16|32]\n");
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
    if (args[1])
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
    if (chip)
        CloseLibrary(chip);
    if (GfxBase)
        CloseLibrary((struct Library *)GfxBase);
    if (IntuitionBase)
        CloseLibrary((struct Library *)IntuitionBase);
    FreeArgs(rd);
    return rc;
}
